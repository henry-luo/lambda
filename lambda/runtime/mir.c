#include <stdio.h>
#include <stdlib.h>
#include <uv.h>
#include "lib/memtrack.h"
#include "lib/host_paths.h"
#include "lib/mem_grow.h"
#include <string.h>
#include <stdarg.h>  // for va_list
#include <math.h>
#include "lib/log.h"
#include "lib/hashmap.h"    // for O(1) import resolution
#include "lib/hashmap_helpers.h"
#include "mir.h"
#include "mir-gen.h"
// reuse MIR's platform-specific executable mapping and protection callbacks.
#include "../mir/mir-alloc-default.c"
#include "../mir/mir-code-alloc-default.c"
#include "lambda/lambda.hpp"
#include "lambda-error.h"
#include "runtime-state.h"
#include "sys_func_registry.h"

// MIR linker diagnostics can emit once per module item and lookup.
#define log_debug(...) log_trace(__VA_ARGS__)

static bool g_mir_interp_diagnostic;

void lambda_mir_enable_interp_diagnostic(void) {
    g_mir_interp_diagnostic = true;
}

bool lambda_mir_interp_requested(void) {
    // Historical environment spelling. LambdaJS selects its own backend.
    const char* env = getenv("JS_MIR_INTERP");
    return g_mir_interp_diagnostic ||
        (env && (strcmp(env, "1") == 0 || strcmp(env, "true") == 0));
}

// ============================================================================
// O(1) Import Resolution via Hashmap
// ============================================================================
// Builds a hashmap from sys_func_defs[] + jit_runtime_imports[] at init time
// for O(1) symbol resolution instead of O(n) linear scan on every import.

static struct hashmap* func_map = NULL;
static uv_once_t func_map_once = UV_ONCE_INIT;
static __thread int g_lambda_lazy_mir = -1;

int lambda_mir_lazy_enabled(void) {
    if (g_lambda_lazy_mir < 0) {
        const char* flag = getenv("LAMBDA_LAZY_MIR");
        // MIR's lazy ABI is still experimental for Lambda Direct: document,
        // math, and PDF scripts can enter a generated thunk through a path
        // whose module lifetime has already ended. Keep the proven eager
        // linker as the default; performance captures can opt in explicitly.
        g_lambda_lazy_mir = flag && flag[0] && strcmp(flag, "0") != 0;
    }
    return g_lambda_lazy_mir;
}

HASHMAP_DEFINE_STRKEY(func_obj, JitImport, name)

static JitImportMetadata conservative_import_metadata(void) {
    JitImportMetadata metadata = {
        JIT_EFFECT_MAY_GC,
        JIT_REENTRY_UNKNOWN,
        JIT_VALUE_UNKNOWN,
        0,
    };
    return metadata;
}

static void init_func_map_once(void) {

#ifndef NDEBUG
    if (!jit_import_validate_no_gc_allowlist()) {
        log_error("jit-import-metadata: NO_GC allowlist validation failed");
        abort();
    }
#endif

    // Count core entries. Hosted descriptors are registered after this map is
    // initialized and stay valid because trusted modules are process-lifetime.
    size_t total = 0;
    for (int i = 0; i < sys_func_def_count; i++) {
        if (sys_func_defs[i].func_ptr) total++;
        if (sys_func_defs[i].native_func_ptr) total++;
    }
    total += (size_t)jit_runtime_import_count;

    func_map = func_obj_new(total * 2);

    // Insert sys_func_defs entries (c_func_name → func_ptr)
    for (int i = 0; i < sys_func_def_count; i++) {
        if (sys_func_defs[i].func_ptr) {
            JitImport entry = {sys_func_defs[i].c_func_name,
                sys_func_defs[i].func_ptr, conservative_import_metadata()};
            hashmap_set(func_map, &entry);
        }
        if (sys_func_defs[i].native_func_ptr) {
            JitImport entry = {sys_func_defs[i].native_c_name,
                sys_func_defs[i].native_func_ptr, conservative_import_metadata()};
            hashmap_set(func_map, &entry);
        }
    }

    // Insert jit_runtime_imports entries
    for (int i = 0; i < jit_runtime_import_count; i++) {
        hashmap_set(func_map, &jit_runtime_imports[i]);
    }
    log_info("func_map initialized: %zu runtime functions", total);
}

static void init_func_map(void) {
    // P2 satellites start on several pool workers. Publish the resolver only
    // after its complete immutable table is built (D8.2.6).
    uv_once(&func_map_once, init_func_map_once);
}

// Dynamic import table for cross-module function/variable resolution (O(1) hashmap)
// Thread-local: each compilation thread gets its own map for parallel module compilation.
static __thread struct hashmap* dynamic_import_map = NULL;

void ensure_jit_imports_initialized(void) {
    init_func_map();
}

bool jit_import_get_metadata(const char* name, JitImportMetadata* metadata) {
    if (!metadata) return false;
    *metadata = conservative_import_metadata();
    if (!name) return false;

    init_func_map();
    JitImport key = {.name = name, .func = NULL};
    const JitImport* found = (const JitImport*)hashmap_get(func_map, &key);
    if (!found) {
        // descriptor-backed modules use the same fixed Item ABI as their
        // exported system-function rows. Keep effects conservative, but let
        // metadata and address lookup recognize the same symbols (D7.6.1).
        const SysFuncInfo* info = find_dynamic_sys_func_info(name);
        if (!info) return false;
        metadata->ret_class = JIT_VALUE_BOXED_ITEM;
        metadata->flags |= JIT_IMPORT_SCALAR_RESULT(SCALAR_RETURN_DYNAMIC);
        // D7.6.3: a `var` position carries the address of a caller-owned home.
        // It is not a value, so the emitter must never root or rescan it.
        for (int i = 0; info->var_mask && i < info->arg_count && i < 8; i++) {
            metadata->arg_classes |= JIT_ARG_CLASS(i, sysfunc_arg_is_var(info, i)
                ? JIT_VALUE_RAW_NON_GC_POINTER : JIT_VALUE_BOXED_ITEM);
        }
        return true;
    }
    *metadata = found->metadata;
    if (metadata->ret_class == JIT_VALUE_UNKNOWN) {
        for (int i = 0; i < sys_func_def_count; i++) {
            const SysFuncInfo* info = &sys_func_defs[i];
            if (!info->c_func_name || strcmp(info->c_func_name, name) != 0) {
                continue;
            }
            switch (info->c_ret_type) {
            case C_RET_ITEM:
                metadata->ret_class = JIT_VALUE_BOXED_ITEM;
                // RV14a, type-driven: `C_RET_ITEM` says only "a boxed Item
                // comes back", which made every sys func pay the wide-scalar
                // adopt. The row already carries the DECLARED Lambda return
                // type, and a declaration that cannot be a wide scalar
                // (`null`, `bool`, `string`, a container, ...) proves the
                // result needs no rehoming. `print` is declared `null` and
                // returns `ItemNull` unconditionally, yet was 78 of the 101
                // remaining helper adopts across AWFY. Wide declarations
                // (int64/uint64/float) fall through and keep their adopt, so
                // this narrows by proof rather than by an audit promise.
                // A sys func declared `T | error` names ANY in `return_type`
                // to cover the error arm, which defeats the test on its own —
                // `take`, `sort`, `slice` all return containers yet declare
                // ANY. `success_type` describes the SUCCESSFUL result
                // specifically, and the error arm is an error Item, never a
                // wide scalar; so a non-wide success type proves the whole
                // result non-wide. This still narrows by PROOF, not by an
                // audit promise, and it is the same rule as before whenever
                // `success_type` is unset.
                Type* narrowing_type = info->success_type ? info->success_type
                    : info->return_type;
                if (narrowing_type) {
                    ScalarReturnClass scalar_class = jit_scalar_return_class_for_type(
                        narrowing_type->type_id);
                    metadata->flags |= JIT_IMPORT_SCALAR_RESULT(scalar_class);
                    if (scalar_class == SCALAR_RETURN_NONE)
                        metadata->flags |= JIT_IMPORT_RESULT_SCALAR_STABLE;
                }
                break;
            case C_RET_STRING:
            case C_RET_SYMBOL:
            case C_RET_TYPE_PTR:
            case C_RET_CONTAINER:
                metadata->ret_class = JIT_VALUE_RAW_GC_POINTER;
                break;
            default:
                metadata->ret_class = JIT_VALUE_NON_GC_SCALAR;
                break;
            }
            break;
        }
    }
    return true;
}

static void free_dynamic_import(void* item) {
    mem_free((void*)((JitImport*)item)->name);
}

void register_dynamic_import(const char *name, void *addr) {
    if (!dynamic_import_map) {
        dynamic_import_map = func_obj_new_with_free(64, free_dynamic_import);
    }
    log_debug("register dynamic import: %s -> %p", name, addr);
    // Dynamically linked generated functions can allocate and re-enter user
    // code, so they must never inherit a NO_GC classification by default.
    JitImport entry = {mem_strdup(name, MEM_CAT_EVAL), (fn_ptr)addr,
        {JIT_EFFECT_MAY_GC, JIT_REENTRY_YES, JIT_VALUE_UNKNOWN, 0}};
    if (!entry.name) return;
    const void* previous = hashmap_set(dynamic_import_map, &entry);
    if (previous) free_dynamic_import((void*)previous);
    else if (hashmap_oom(dynamic_import_map)) free_dynamic_import(&entry);
}

// A short-lived worker cannot reuse its TLS table after it exits.
void release_thread_dynamic_imports(void) {
    if (dynamic_import_map) hashmap_free(dynamic_import_map);
    dynamic_import_map = NULL;
}

void clear_dynamic_imports(void) {
    if (dynamic_import_map) {
        hashmap_clear(dynamic_import_map, false);
    }
}

void *import_resolver(const char *name) {
    log_debug("resolving name: %s", name);
    // Check dynamic imports first (cross-module functions/variables) — O(1) hashmap
    if (dynamic_import_map) {
        JitImport key = {.name = (char*)name, .func = NULL};
        const JitImport* found = (const JitImport*)hashmap_get(dynamic_import_map, &key);
        if (found) {
            log_debug("found dynamic import: %s at %p", name, found->func);
            return (void*)found->func;
        }
    }
    // Check static runtime function hashmap (O(1) lookup)
    JitImport key = {.name = (char*)name, .func = NULL};
    const JitImport* found = (const JitImport*)hashmap_get(func_map, &key);
    if (found) {
        log_debug("found function: %s at %p", name, found->func);
        return (void*)found->func;
    }
    fn_ptr dynamic_sys_func = find_dynamic_sys_func_import(name);
    if (dynamic_sys_func) {
        // Descriptor-backed native modules are registered after the static MIR
        // import map is built, so resolve them through the AST descriptor cache.
        log_debug("found dynamic sys func: %s at %p", name, dynamic_sys_func);
        return (void*)dynamic_sys_func;
    }
    log_error("failed to resolve native fn/pn: %s", name);
    return NULL;
}

static MIR_context_t jit_configure(MIR_context_t ctx, unsigned int optimize_level,
        bool native_codegen) {
    init_func_map();  // build O(1) import resolution hashmap
    if (!native_codegen) {
        log_info("MIR INTERPRETER mode (JIT compilation skipped)");
    } else {
        MIR_gen_init(ctx); // init the JIT generator
        // Level 0: Only register allocator and machine code generator (no inlining)
        // Level 1: Adds code selection (more compact/faster code)
        // Level 2: Adds CSE/GVN and constant propagation (default)
        // Level 3: Adds register renaming and loop invariant code motion
        // Note: MIR inlines CALL instructions for functions under 50 instructions at levels > 0
        log_info("MIR JIT optimization level: %u", optimize_level);
        MIR_gen_set_optimize_level(ctx, optimize_level);
        // Dump gen-internal MIR stages (post-simplify, per pass) when asked.
        // The finalized-MIR artifact shows PRE-simplify code only; simplify's
        // make_one_ret / value-numbering rewrites are invisible there, which
        // is exactly what hid the shape-4 ret collapse. Level 4 = full detail.
        const char* gen_dbg = getenv("LAMBDA_MIR_GEN_DEBUG");
        if (gen_dbg) {
            // A fresh-process code-size census needs every imported module's
            // lengths, not just the final MIR context's overwritten log.
            const char* append = getenv("LAMBDA_MIR_GEN_DEBUG_APPEND");
            FILE* f = fopen(host_path_dir(HOST_PATH_TEMP, "mir_gen_debug.txt"),
                append && append[0] && strcmp(append, "0") != 0 ? "a" : "w");
            if (f) {
                MIR_gen_set_debug_file(ctx, f);
                MIR_gen_set_debug_level(ctx, atoi(gen_dbg));
            }
        }
    }
    return ctx;
}

MIR_context_t jit_init(unsigned int optimize_level, bool native_codegen) {
    return jit_configure(MIR_init(), optimize_level, native_codegen);
}

typedef struct JitRegion {
    void* address;
    size_t length;  // zero for an allocator-owned data section
} JitRegion;

typedef struct JitImageStorage {
    struct MIR_alloc heap;
    struct MIR_code_alloc code;
    size_t map_count;
    size_t count;
    JitRegion* regions;
} JitImageStorage;

static void* snapshot_map(size_t length, void* user) {
    JitImageStorage* storage = user;
    void* address = MIR_mem_map(&default_code_alloc, length);
    if (address != MAP_FAILED) storage->map_count++;
    return address;
}

MIR_context_t jit_snapshot_init(unsigned int optimize_level, JitImageStorage** out) {
    JitImageStorage* storage = mem_calloc(1, sizeof(*storage), MEM_CAT_EVAL);
    if (!storage) return NULL;
    storage->heap = default_alloc;
    storage->heap.user_data = storage;
    storage->code = default_code_alloc;
    storage->code.user_data = storage;
    storage->code.mem_map = snapshot_map;
    *out = storage;
    return jit_configure(MIR_init2(&storage->heap, &storage->code), optimize_level, true);
}

// only MIR_finish sees these two callbacks. Eager thunks and code use the
// original section addresses, including mutable BSS and relocated constants.
static void snapshot_free_compiler(void* ptr, void* user) {
    JitImageStorage* storage = user;
    for (size_t i = 0; i < storage->count; i++) {
        if (storage->regions[i].address == ptr) return;
    }
    MIR_free(&default_alloc, ptr);
}

static int snapshot_keep_code(void* address, size_t length, void* user) {
    JitImageStorage* storage = user;
    storage->regions[storage->count++] = (JitRegion){address, length};
    return 0;
}

bool jit_snapshot_detach(MIR_context_t* context, JitImageStorage* storage) {
    if (!context || !*context || !storage || MIR_get_alloc(*context) != &storage->heap ||
            !storage->map_count) return false;
    // reserve every unmap before changing either callback. On allocation
    // failure the intact context still owns the whole image (D8.3.4).
    size_t capacity = 0, count = 0;
    void* buffer = NULL;
    if (!mem_grow_array_raw(&buffer, sizeof(JitRegion), &capacity,
            storage->map_count, 16, MEM_CAT_EVAL)) return false;
    for (MIR_module_t module = DLIST_HEAD(MIR_module_t, *MIR_get_module_list(*context));
            module; module = DLIST_NEXT(MIR_module_t, module)) {
        for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items); item;
                item = DLIST_NEXT(MIR_item_t, item)) {
            // anonymous data shares its section head. For reserved literals
            // MIR also embeds &data->u.els directly in native instructions.
            MIR_data_t data = item->item_type == MIR_data_item ? item->u.data : NULL;
            void* owners[] = {
                item->section_head_p ? item->addr : NULL,
                data && data->name && _MIR_reserved_ref_name_p(*context, data->name) ? data : NULL
            };
            for (size_t i = 0; i < sizeof(owners) / sizeof(owners[0]); i++) {
                if (!owners[i]) continue;
                if (!mem_grow_array_raw(&buffer, sizeof(JitRegion), &capacity,
                        storage->map_count + count + 1, 16, MEM_CAT_EVAL)) {
                    mem_free(buffer);
                    return false;
                }
                ((JitRegion*)buffer)[count++] = (JitRegion){owners[i], 0};
            }
        }
    }
    storage->regions = buffer;
    storage->count = count;
    storage->heap.free = snapshot_free_compiler;
    storage->code.mem_unmap = snapshot_keep_code;
    MIR_finish(*context);
    *context = NULL;
    return true;
}

void jit_snapshot_destroy(JitImageStorage* storage) {
    if (!storage) return;
    for (size_t i = 0; i < storage->count; i++) {
        JitRegion region = storage->regions[i];
        if (region.length) MIR_mem_unmap(&default_code_alloc, region.address, region.length);
        else MIR_free(&default_alloc, region.address);
    }
    mem_free(storage->regions);
    mem_free(storage);
}

void print_module_item(MIR_item_t mitem) {
    switch (mitem->item_type) {
    case MIR_func_item:
        // Function mitem->addr is the address to call the function
        log_debug("module item func: %d %s, addr %p, call addr %p",
            mitem->item_type, mitem->u.func->name, mitem->addr, mitem->u.func->call_addr);
        break;
    case MIR_proto_item:
        log_debug("module item proto: %d %s", mitem->item_type, mitem->u.proto->name);
        break;
    case MIR_import_item:
        log_debug("module item import: %d %s", mitem->item_type, mitem->u.import_id);
        break;
    case MIR_export_item:
        log_debug("module item export: %d %s", mitem->item_type, mitem->u.export_id);
        break;
    case MIR_forward_item:
        log_debug("module item forward: %d %s", mitem->item_type, mitem->u.forward_id);
        break;
    case MIR_data_item:
        log_debug("module item data: %d %s", mitem->item_type, mitem->u.data->name);
        break;
    case MIR_ref_data_item:
        log_debug("module item ref_data: %d %s", mitem->item_type, mitem->u.ref_data->name);
        break;
    case MIR_lref_data_item:
        log_debug("module item lref_data: %d %s", mitem->item_type, mitem->u.lref_data->name);
        break;
    case MIR_expr_data_item:
        log_debug("module item expr_data: %d %s", mitem->item_type, mitem->u.expr_data->name);
        break;
    case MIR_bss_item:
        log_debug("module item bss: %d %s", mitem->item_type, mitem->u.bss->name);
        break;
    }
}

void jit_log_code_addresses(MIR_context_t ctx) {
    // opt-in release diagnostics attribute anonymous JIT samples to generated functions.
    const char* log_addrs = getenv("LAMBDA_MIR_LOG_CODE_ADDR");
    if (log_addrs && log_addrs[0] && strcmp(log_addrs, "0") != 0) {
        for (MIR_module_t module = DLIST_HEAD(MIR_module_t, *MIR_get_module_list(ctx));
                module != NULL; module = DLIST_NEXT(MIR_module_t, module)) {
            for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items); item != NULL;
                    item = DLIST_NEXT(MIR_item_t, item)) {
                if (item->item_type != MIR_func_item || !item->u.func->machine_code) continue;
                log_notice("mir-code-addr: %s %p", item->u.func->name,
                    item->u.func->machine_code);
            }
        }
    }
}

// Free the MIR IR (insn lists + reg tables) of every generated function in ctx,
// keeping the published machine code callable through item->addr/call_addr.
// The IR's only post-generation consumers are re-generation (short-circuited
// once func->machine_code is set), link-time inlining (a sealed per-module ctx
// never runs MIR_link again), the MIR interpreter, and lazy generation — the
// machine_code gate below skips interp-interface and lazy-pending functions,
// whose IR is still live input. LAMBDA_MIR_KEEP_IR=1 disables for debugging.
size_t jit_release_generated_ir(MIR_context_t ctx) {
    const char* flag = getenv("LAMBDA_MIR_KEEP_IR");
    bool keep_ir = flag && flag[0] && strcmp(flag, "0") != 0;
    if (keep_ir || !ctx) return 0;
    size_t released = 0, bytes = 0;
    bool report_bytes = !log_is_disabled() && log_level_enabled(log_default_category, LOG_LEVEL_INFO);
    for (MIR_module_t module = DLIST_HEAD(MIR_module_t, *MIR_get_module_list(ctx)); module != NULL;
        module = DLIST_NEXT(MIR_module_t, module)) {
        for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items); item != NULL;
            item = DLIST_NEXT(MIR_item_t, item)) {
            if (item->item_type != MIR_func_item) continue;
            // machine_code == NULL: not generated (MIR-interp interface, or a
            // lazy-gen wrapper still pending) — that IR must stay.
            if (item->u.func->machine_code == NULL) continue;
            if (DLIST_HEAD(MIR_insn_t, item->u.func->insns) == NULL) continue;  // already released
            // Count instruction storage only when the release diagnostic is enabled.
            if (report_bytes) {
                for (MIR_insn_t insn = DLIST_HEAD(MIR_insn_t, item->u.func->insns); insn != NULL;
                    insn = DLIST_NEXT(MIR_insn_t, insn)) {
                    size_t nops = insn->nops;
                    bytes += sizeof(struct MIR_insn) + (nops > 1 ? (nops - 1) * sizeof(MIR_op_t) : 0);
                }
            }
            MIR_release_func_ir(ctx, item);
            released++;
        }
    }
    // log_info compiles to ((void)0) at higher log levels, which leaves `bytes`
    // set-but-unused and fails the release build's -Werror.
    (void)bytes;
    if (released && report_bytes) log_info("mir-release-ir: freed %zu KB of insns across %zu generated functions"
        " (reg tables freed additionally)", bytes / 1024, released);
    return released;
}

bool jit_seal_generated_context(MIR_context_t ctx, bool* generator_initialized) {
    const char* keep = getenv("LAMBDA_MIR_KEEP_IR");
    if (!ctx || !generator_initialized || !*generator_initialized ||
            (keep && keep[0] && strcmp(keep, "0") != 0)) return false;
    for (MIR_module_t module = DLIST_HEAD(MIR_module_t, *MIR_get_module_list(ctx)); module;
            module = DLIST_NEXT(MIR_module_t, module)) {
        for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items); item;
                item = DLIST_NEXT(MIR_item_t, item)) {
            // pending lazy/interpreter bodies still need their compiler state.
            if (item->item_type == MIR_func_item && !item->u.func->machine_code) return false;
        }
    }
    jit_release_generated_ir(ctx);
    MIR_gen_finish(ctx);
    *generator_initialized = false;
    return true;
}

MIR_item_t find_import(MIR_context_t ctx, const char *mod_name) {
    log_debug("finding import module:: %s, %p", mod_name, ctx);
    for (MIR_module_t module = DLIST_HEAD (MIR_module_t, *MIR_get_module_list(ctx)); module != NULL;
        module = DLIST_NEXT (MIR_module_t, module)) {
        MIR_item_t mitem = DLIST_HEAD (MIR_item_t, module->items);
        for (; mitem != NULL; mitem = DLIST_NEXT (MIR_item_t, mitem)) {
            if (mitem->item_type == MIR_bss_item && strcmp(mitem->u.bss->name, mod_name) == 0) {
                return mitem;
            }
        }
    }
    return NULL;
}

void* find_func(MIR_context_t ctx, const char *fn_name) {
    log_debug("finding function: %s, %p", fn_name, ctx);
    // A script planned for T0 never builds a MIR context, so callers that look
    // up a generated entry legitimately arrive with NULL. Answering "not
    // found" lets them fall back; dereferencing it segfaulted the cross-
    // language namespace builder the moment the AUTO tier interpreted a module.
    if (!ctx) return NULL;
    for (MIR_module_t module = DLIST_HEAD (MIR_module_t, *MIR_get_module_list(ctx)); module != NULL;
        module = DLIST_NEXT (MIR_module_t, module)) {
        log_debug("checking module: %s", module->name);
        MIR_item_t mitem = DLIST_HEAD (MIR_item_t, module->items);
        for (; mitem != NULL; mitem = DLIST_NEXT (MIR_item_t, mitem)) {
            print_module_item(mitem);
            if (mitem->item_type == MIR_func_item) {
                log_debug("checking fn item: %s", mitem->u.func->name);
                if (strcmp(mitem->u.func->name, fn_name) == 0)
                    return mitem->addr;
            }
        }
    }
    return NULL;
}


void* find_data(MIR_context_t ctx, const char *data_name) {
    log_debug("finding data: %s, %p", data_name, ctx);
    for (MIR_module_t module = DLIST_HEAD (MIR_module_t, *MIR_get_module_list(ctx)); module != NULL;
        module = DLIST_NEXT (MIR_module_t, module)) {
        log_debug("checking module: %s", module->name);
        MIR_item_t mitem = DLIST_HEAD (MIR_item_t, module->items);
        for (; mitem != NULL; mitem = DLIST_NEXT (MIR_item_t, mitem)) {
            print_module_item(mitem);
            if (mitem->item_type == MIR_data_item) {
                log_debug("checking data item: %s", mitem->u.data->name);
                if (strcmp(mitem->u.data->name, data_name) == 0)
                    return mitem->addr;
            }
        }
    }
    return NULL;
}

void jit_cleanup_mode(MIR_context_t ctx, int generator_initialized) {
    // Cleanup must follow the context's initialization path, not the current
    // process-global mode, because automatic O0 interpretation restores that
    // global before the compiled Script is eventually torn down.
    if (generator_initialized) MIR_gen_finish(ctx);
    MIR_finish(ctx);
}


static bool module_layout_bss_name(const char* name) {
    if (!name) return false;
    if (strcmp(name, "_mod_layout") == 0) return true;
    if (strncmp(name, "_sat_", 5) != 0) return false;
    const char* suffix = strrchr(name, '_');
    return suffix && strcmp(suffix, "_layout") == 0;
}

bool prepare_context_module_state(void* mir_ctx, void* consts, void* type_list) {
    if (!eval_context_tls_runtime() || !mir_ctx) return false;
    MIR_context_t ctx = (MIR_context_t)mir_ctx;
    bool prepared = false;
    for (MIR_module_t module = DLIST_HEAD(MIR_module_t, *MIR_get_module_list(ctx));
         module != NULL; module = DLIST_NEXT(MIR_module_t, module)) {
        for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items);
             item != NULL; item = DLIST_NEXT(MIR_item_t, item)) {
            if (item->item_type != MIR_bss_item || !item->u.bss->name || !item->addr ||
                    !module_layout_bss_name(item->u.bss->name)) continue;
            LambdaModuleLayout* layout = (LambdaModuleLayout*)item->addr;
            if (!lambda_module_state_prepare_layout(layout)) return false;
            if (!lambda_module_state_bind_static_for_unit(layout->module_id,
                    consts, type_list)) return false;
            prepared = true;
        }
    }
    if (!prepared) {
        log_error("module-state: sealed MIR module has no layout descriptor");
    }
    return prepared;
}


// ============================================================================
// Debug Info Table for Native Stack Walking
// ============================================================================
// This code is in mir.c because it uses MIR APIs (MIR_get_module_list)
// which are only linked into the main lambda executable.
//
// The lookup_debug_info() and free_debug_info_table() functions are in
// lambda-error.cpp since they don't use MIR APIs.

#include "lambda-error.h"
// note: hashmap.h already included at top of file

// Simple dynamic array for debug info (matches struct in lambda-error.cpp)
typedef struct {
    FuncDebugInfo** items;
    size_t length;
    size_t capacity;
} DebugInfoList;

// Comparator for sorting FuncDebugInfo by address
static int compare_debug_info(const void* a, const void* b) {
    FuncDebugInfo* fa = *(FuncDebugInfo**)a;
    FuncDebugInfo* fb = *(FuncDebugInfo**)b;
    if (fa->native_addr_start < fb->native_addr_start) return -1;
    if (fa->native_addr_start > fb->native_addr_start) return 1;
    return 0;
}

// Build debug info table from MIR-compiled functions
// This collects all function addresses, sorts them, and computes boundaries
// using address ordering (next func start = current func end)
// If func_name_map is provided, it maps MIR internal names to Lambda user-friendly names
void* build_debug_info_table(void* mir_ctx, void* func_name_map) {
    if (!mir_ctx) {
        log_debug("build_debug_info_table: mir_ctx is NULL");
        return NULL;
    }

    MIR_context_t ctx = (MIR_context_t)mir_ctx;
    struct hashmap* name_map = (struct hashmap*)func_name_map;

    // Create list to hold debug info entries
    DebugInfoList* debug_list = (DebugInfoList*)mem_alloc(sizeof(DebugInfoList), MEM_CAT_EVAL);
    if (!debug_list) {
        log_error("build_debug_info_table: failed to allocate debug_list");
        return NULL;
    }
    debug_list->capacity = 64;
    debug_list->length = 0;
    debug_list->items = (FuncDebugInfo**)mem_alloc(sizeof(FuncDebugInfo*) * debug_list->capacity, MEM_CAT_EVAL);
    if (!debug_list->items) {
        log_error("build_debug_info_table: failed to allocate debug_list items");
        mem_free(debug_list);
        return NULL;
    }

    // Iterate all modules and collect function addresses
    for (MIR_module_t module = DLIST_HEAD(MIR_module_t, *MIR_get_module_list(ctx));
         module != NULL;
         module = DLIST_NEXT(MIR_module_t, module)) {
        for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items);
             item != NULL;
             item = DLIST_NEXT(MIR_item_t, item)) {
            if (item->item_type == MIR_func_item && item->addr != NULL) {
                FuncDebugInfo* info = (FuncDebugInfo*)mem_calloc(1, sizeof(FuncDebugInfo), MEM_CAT_EVAL);
                if (!info) continue;

                // Use machine_code if available, otherwise addr
                void* code_addr = item->u.func->machine_code ? item->u.func->machine_code : item->addr;
                info->native_addr_start = code_addr;
                info->native_addr_end = NULL;  // computed later

                // Look up Lambda name from map, fall back to MIR name
                const char* mir_name = item->u.func->name;
                const char* lambda_name = mir_name;  // default to MIR name
                if (name_map) {
                    // map stores char*[2] = {mir_name, lambda_name}
                    const char** found = (const char**)hashmap_get(name_map, &mir_name);
                    if (found) {
                        lambda_name = found[1];  // second element is Lambda name
                        log_debug("build_debug_info_table: mapped MIR name '%s' -> Lambda name '%s'", mir_name, lambda_name);
                    }
                }
                // Debug info outlives transient transpiler maps in LambdaJS, so
                // own display names here instead of borrowing map/MIR strings.
                info->lambda_func_name = lambda_name ? mem_strdup(lambda_name, MEM_CAT_EVAL) : NULL;
                info->source_file = NULL;  // could be set from AST if available
                info->source_line = 0;

                log_debug("build_debug_info_table: func '%s' addr=%p machine_code=%p call_addr=%p",
                          lambda_name, item->addr, item->u.func->machine_code, item->u.func->call_addr);

                // grow list if needed
                if (debug_list->length >= debug_list->capacity) {
                    void* items = debug_list->items;
                    if (!mem_grow_array_raw(&items, sizeof(*debug_list->items),
                            &debug_list->capacity, debug_list->length + 1,
                            64, MEM_CAT_EVAL)) {
                        mem_free(info);
                        continue;
                    }
                    debug_list->items = (FuncDebugInfo**)items;
                }
                debug_list->items[debug_list->length++] = info;

                log_debug("build_debug_info_table: added func '%s' at %p",
                          info->lambda_func_name, info->native_addr_start);
            }
        }
    }

    if (debug_list->length == 0) {
        log_debug("build_debug_info_table: no functions found");
        mem_free(debug_list->items);
        mem_free(debug_list);
        return NULL;
    }

    // Sort by address
    qsort(debug_list->items, debug_list->length, sizeof(FuncDebugInfo*), compare_debug_info);

    // MIR publishes generated code sequentially; its next allocation address is
    // the exclusive bound for the final generated function (including padding).
    uint8_t* generated_code_end = _MIR_get_new_code_addr(ctx, 0);

    // Compute end addresses using next function's start.
    for (size_t i = 0; i < debug_list->length; i++) {
        FuncDebugInfo* info = debug_list->items[i];
        if (i + 1 < debug_list->length) {
            FuncDebugInfo* next = debug_list->items[i + 1];
            info->native_addr_end = next->native_addr_start;
        } else {
            // Never synthesize a size for the final function: a failed bound
            // loses only a diagnostic frame, while a guessed bound can label
            // unrelated native code as Lambda.
            info->native_addr_end = generated_code_end > (uint8_t*)info->native_addr_start
                ? generated_code_end : info->native_addr_start;
        }
        log_debug("build_debug_info_table: func '%s' range [%p, %p)",
                  info->lambda_func_name, info->native_addr_start, info->native_addr_end);
    }

    log_info("build_debug_info_table: built table with %zu functions", debug_list->length);
    return debug_list;
}
