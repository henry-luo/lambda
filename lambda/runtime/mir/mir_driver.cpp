#include "mir.hpp"
#include "../interp.hpp"
#include "../mir_emitter_shared.hpp"
#include "../mir_policy.hpp"
#include "../module_registry.h"
#include "../template_registry.h"
#include "../type_contract.hpp"
#include "../ast_build.hpp"
#include "lib/log.h"
#include "lib/memtrack.h"
#include "lib/mem_factory.h"
#include <mir-gen.h>
#include <pthread.h>
#include <string.h>
#include <time.h>
#ifdef _WIN32
#include <windows.h>
#endif

extern __thread EvalContext* context;
extern "C" {
    void* import_resolver(const char* name);
    int lambda_mir_lazy_enabled(void);
}

// MIR_link consumes the thread-local symbol names. Release them on every
// compiler exit, including failed links and the last module on a thread.
struct MirImportScope {
    ~MirImportScope() { release_thread_dynamic_imports(); }
};

// MIR's native generator initializes mutable process-global target patterns.
// Keep private satellite contexts isolated, but serialize their native passes.
static pthread_mutex_t g_mir_native_codegen_mutex = PTHREAD_MUTEX_INITIALIZER;

class MirNativeCodegenLock {
    bool locked_;

public:
    explicit MirNativeCodegenLock(bool native_codegen) : locked_(native_codegen) {
        if (locked_) pthread_mutex_lock(&g_mir_native_codegen_mutex);
    }

    ~MirNativeCodegenLock() {
        if (locked_) pthread_mutex_unlock(&g_mir_native_codegen_mutex);
    }

    MirNativeCodegenLock(const MirNativeCodegenLock&) = delete;
    MirNativeCodegenLock& operator=(const MirNativeCodegenLock&) = delete;
};

static int lambda_const_fold_compiler_pass(void* opaque) {
    Transpiler* tp = (Transpiler*)opaque;
    // const values are materialized before the folder runs, so the folder only
    // ever sees expressions (RC15).
    if (!lambda_const_materialize_script(tp)) return 0;
    return interp_const_fold_script(tp) ? 1 : 0;
}

typedef struct LambdaMirPipelinePassContext {
    MIR_context_t ctx;
    Transpiler* tp;
    ArrayList** property_keys;
    uint64_t* link_largest_function_instruction_count;
    uint64_t mir_module_count;
    uint64_t mir_function_count;
    uint64_t mir_instruction_count;
    LambdaMvpModule* mvp;
} LambdaMirPipelinePassContext;

static int lambda_mir_plan_compiler_pass(void* opaque) {
    LambdaMirPipelinePassContext* pass = (LambdaMirPipelinePassContext*)opaque;
    if (!pass || !pass->ctx || !pass->tp || !pass->tp->ast_root) return 0;
    pass->mvp = lambda_mvp_create(pass->tp, pass->ctx);
    return lambda_mvp_plan(pass->mvp);
}

static int lambda_mir_lower_compiler_pass(void* opaque) {
    LambdaMirPipelinePassContext* pass = (LambdaMirPipelinePassContext*)opaque;
    return pass && pass->mvp && lambda_mvp_lower(pass->mvp);
}

static int lambda_mir_finalize_compiler_pass(void* opaque) {
    LambdaMirPipelinePassContext* pass = (LambdaMirPipelinePassContext*)opaque;
    if (!pass || !pass->mvp) return 0;
    LambdaMvpStats stats = {};
    if (!lambda_mvp_finalize(pass->mvp, &stats, pass->property_keys)) return 0;
    pass->mir_module_count = 1;
    pass->mir_function_count = stats.functions;
    pass->mir_instruction_count = stats.instructions;
    if (pass->link_largest_function_instruction_count)
        *pass->link_largest_function_instruction_count = stats.largest_function;
    return 1;
}

// Each satellite owns distinct BSS symbols in its private MIR context. `find_import` is context-wide (not module-qualified), so using
// the eager module's `_mod_*` names would bind a later function to the first
// satellite's image after a relink. Stable names make every satellite retain
// its own immutable layout while all of them address the same EvalContext slab.
static bool make_satellite_module_names(NamePool* name_pool, uint32_t sequence,
        MirModuleNames* out) {
    if (!name_pool || !out) return false;
    char module[96];
    char consts[96];
    char layout[96];
    char types[96];
    char keys[96];
    snprintf(module, sizeof(module), "lambda_sat_%u", sequence);
    snprintf(consts, sizeof(consts), "_sat_%u_consts", sequence);
    snprintf(layout, sizeof(layout), "_sat_%u_layout", sequence);
    snprintf(types, sizeof(types), "_sat_%u_type_list", sequence);
    snprintf(keys, sizeof(keys), "_sat_%u_property_specs", sequence);
    String* module_name = name_pool_create_len(name_pool, module, strlen(module));
    String* consts_name = name_pool_create_len(name_pool, consts, strlen(consts));
    String* layout_name = name_pool_create_len(name_pool, layout, strlen(layout));
    String* types_name = name_pool_create_len(name_pool, types, strlen(types));
    String* keys_name = name_pool_create_len(name_pool, keys, strlen(keys));
    if (!module_name || !consts_name || !layout_name || !types_name || !keys_name) return false;
    out->module = module_name->chars;
    out->consts_bss = consts_name->chars;
    out->layout_bss = layout_name->chars;
    out->type_list_bss = types_name->chars;
    out->property_specs_bss = keys_name->chars;
    return true;
}

static void register_cross_lang_pub_fns(Runtime* runtime, AstImportNode* imp);

// Encode one satellite's local key table before appending it to the owner's
// context image. The MIR emitter indexes this exact order (D5.6.1).
static bool build_property_key_image(ArrayList* property_keys,
        PropertyKeySpec* specs, uint32_t capacity, uint32_t* out_bytes) {
    uint32_t count = property_keys ? (uint32_t)property_keys->length : 0;
    uint64_t header = (uint64_t)count * sizeof(PropertyKeySpec);
    if (!specs || !out_bytes || header > capacity || header > UINT32_MAX) return false;
    uint32_t bytes_size = (uint32_t)header;
    memset(specs, 0, capacity);
    for (uint32_t index = 0; index < count; index++) {
        MirPropertyKeyEntry* entry = (MirPropertyKeyEntry*)arraylist_get(
            property_keys, (int)index);
        if (!entry || !entry->name) return false;
        PropertyKeySpec* spec = &specs[index];
        spec->predefined_id = entry->predefined_id;
        if (entry->predefined_id == NAME_ID_NONE) {
            uint64_t need = (uint64_t)entry->name->len + 1;
            if (need > UINT32_MAX - bytes_size ||
                    bytes_size + need > capacity) return false;
            spec->name_offset = bytes_size;
            spec->name_length = entry->name->len;
            memcpy((uint8_t*)specs + bytes_size, entry->name->chars,
                entry->name->len);
            bytes_size += entry->name->len;
            ((uint8_t*)specs)[bytes_size++] = '\0';
        }
    }
    *out_bytes = bytes_size;
    return true;
}

// D8.3.3: the module-level definitions reachable from `target` through
// direct calls that a satellite may define beside it. Continuations may also
// specialize a compiled peer under the loop's incoming domains (D8.3.3).
typedef struct MirSatelliteClusterScan {
    AstScript* root;
    Script* script;
    const AstFuncNode** members;
    const char* skip;
    int count;
    int capacity;
    bool include_compiled;
    const AstFuncNode* leaf_caller;
} MirSatelliteClusterScan;

static bool mir_satellite_module_definition(AstScript* root, AstFuncNode* def) {
    if (!root || !def || !def->analysis) return false;
    NameEntry* decl = def->analysis->decl_entry;
    if (!decl || decl->node != (AstNode*)def ||
            decl->binding_storage != BINDING_STORAGE_MODULE) return false;
    for (NameEntry* entry = root->global_vars ? root->global_vars->first : NULL;
            entry; entry = entry->next) {
        if (entry == decl) return true;
    }
    return false;
}

static uint32_t mir_satellite_body_cost(const AstIndex* index, const AstFuncNode* fn);

// A queued or published function keeps its public promotion cell. A tiny
// leaf can also run privately in its caller's image (D8.3.2–D8.3.4).
static bool mir_satellite_private_leaf(const AstIndex* index, const AstFuncNode* fn) {
    if (mir_satellite_body_cost(index, fn) > 32) return false;
    for (AstNamedNode* p = fn->param; p; p = (AstNamedNode*)p->next) {
        TypeParam* type = lambda_type_param(p->type);
        if (!type || type->is_var_param || type->is_optional) return false;
    }
    AstNodeId start = ast_index_find(index, fn->body);
    AstNodeId end = ast_index_subtree_end(index, start);
    for (AstNodeId i = start; i < end; i++) {
        AstNode* n = index->nodes[i];
        switch (n->node_type) {
        case AST_NODE_IDENT: case AST_NODE_PRIMARY: case AST_NODE_LITERAL:
        case AST_NODE_CONTENT: case AST_NODE_RETURN_STAM: case AST_NODE_IF_EXPR:
        case AST_NODE_BINARY: case AST_NODE_INDEX_EXPR: case AST_NODE_MEMBER_EXPR:
        case AST_NODE_SYS_FUNC: break;
        case AST_NODE_CALL_EXPR: {
            AstNode* callee = ast_unwrap_primary_to_leaf(((LambdaAstCallNode*)n)->function);
            if (!callee || callee->node_type != AST_NODE_SYS_FUNC ||
                    ((AstSysFuncNode*)callee)->fn_info->fn != SYSFUNC_LEN) return false;
            break;
        }
        default: return false;
        }
    }
    return true;
}

static bool mir_satellite_repeated_leaf(MirSatelliteClusterScan* scan, AstFuncNode* fn) {
    const AstIndex* index = &scan->script->ast_index;
    if (!mir_satellite_private_leaf(index, fn)) return false;
    AstBindingId binding = ast_index_find_binding_entry(index, fn->analysis->decl_entry);
    uint32_t count = 0, hits = 0;
    const AstNodeId* calls = ast_index_callee_calls(index, binding, &count);
    for (uint32_t i = 0; i < count; i++) {
        AstFunctionId owner = index->owner_functions[calls[i]];
        if (owner < index->function_count && index->functions[owner].node == scan->leaf_caller &&
                ++hits == 2) return true;
    }
    return false;
}

static void mir_satellite_cluster_visit(AstNode* node, void* opaque) {
    MirSatelliteClusterScan* scan = (MirSatelliteClusterScan*)opaque;
    if (!node || scan->count == scan->capacity) return;
    switch (node->node_type) {
    case AST_NODE_FUNC: case AST_NODE_PROC: case AST_NODE_FUNC_EXPR:
    case AST_NODE_ARROW_FUNC:
        return;   // a nested definition's calls are its own
    case AST_NODE_CALL_EXPR: {
        AstFuncNode* direct = ast_direct_call_function((LambdaAstCallNode*)node);
        if (direct && mir_satellite_module_definition(scan->root, direct)) {
            bool seen = false;
            for (int i = 0; i < scan->count && !seen; i++) seen = scan->members[i] == direct;
            const char* skip = scan->skip;
            if (!seen && skip && direct->name) {
                const char* hit = strstr(skip, direct->name->chars);
                size_t len = direct->name->len;
                while (hit && !((hit == skip || hit[-1] == ',') &&
                        (hit[len] == '\0' || hit[len] == ','))) {
                    hit = strstr(hit + 1, direct->name->chars);
                }
                if (hit) seen = true;
            }
            if (!seen && (!scan->leaf_caller || mir_satellite_repeated_leaf(scan, direct))) {
                FnPromotionCell* cell = interp_promotion_cell(scan->script, direct);
                if (cell && (cell->state == FN_PROMOTION_INTERP ||
                        ((cell->state == FN_PROMOTION_COMPILED || cell->state == FN_PROMOTION_QUEUED) &&
                         (scan->include_compiled || mir_satellite_private_leaf(&scan->script->ast_index, direct)))) &&
                        interp_satellite_supported(scan->script, direct)) {
                    scan->members[scan->count++] = direct;
                }
            }
        }
        break;
    }
    default:
        break;
    }
    ast_visit_lambda_children(node, mir_satellite_cluster_visit, opaque);
}

// The indexed body size bounds compilation work before lowering. Do not
// expand through procedures, closures or synthetic (unindexed) bodies.
static uint32_t mir_satellite_body_cost(const AstIndex* index, const AstFuncNode* fn) {
    if (fn->node_type != AST_NODE_FUNC || fn->captures || fn->is_async || fn->is_generator)
        return UINT32_MAX;
    AstNodeId start = ast_index_find(index, fn->body);
    return start < index->count ? ast_index_subtree_end(index, start) - start : UINT32_MAX;
}

// D8.3.2: only the hot entry is published. Prefer a direct callee that
// calls it back, so a recursive walk stays inside one native image.
static bool mir_satellite_prioritize_cycle(MirSatelliteClusterScan* scan, uint32_t budget) {
    const AstIndex* index = &scan->script->ast_index;
    const AstFuncNode* target = scan->members[0];
    AstBindingId binding = ast_index_find_binding_entry(index, target->analysis->decl_entry);
    uint32_t count = 0;
    const AstNodeId* calls = ast_index_callee_calls(index, binding, &count);
    for (uint32_t i = 0; i < count; i++) {
        AstFunctionId owner = index->owner_functions[calls[i]];
        if (owner >= index->function_count) continue;
        const AstNode* caller = index->functions[owner].node;
        for (int j = 1; j < scan->count; j++) {
            const AstFuncNode* peer = scan->members[j];
            if (caller != peer || mir_satellite_body_cost(index, peer) > budget) continue;
            scan->members[j] = scan->members[1];
            scan->members[1] = peer;
            return true;
        }
    }
    return false;
}

int lambda_mvp_collect_satellite_members(Script* script, const AstFuncNode* target,
        const AstFuncNode** members, MirSatelliteKind kind) {
    // keep the two-definition policy for large dispatchers. Their cold
    // branches can delay every later publication on the codegen lock.
    uint32_t budget = 384;
    int capacity = kind == MIR_SATELLITE_SYNC ? INTERP_SATELLITE_CLUSTER_CAP :
        kind == MIR_SATELLITE_LOOP ? 3 : 2;
    if (kind == MIR_SATELLITE_ENTRY && target->analysis && target->analysis->decl_entry) {
        uint32_t cost = mir_satellite_body_cost(&script->ast_index, target);
        if (cost < budget) {
            budget -= cost;
            capacity = 8;
        }
    }
    // diagnostics: LAMBDA_SATELLITE_CLUSTER_CAP=N bounds the cluster (1 = the
    // old one-definition image); LAMBDA_SATELLITE_CLUSTER_SKIP=a,b keeps the
    // named definitions out of it (they stay dynamic targets)
    const char* cap_env = getenv("LAMBDA_SATELLITE_CLUSTER_CAP");
    int requested = cap_env ? atoi(cap_env) : 0;
    if (requested > 0 && requested < capacity) capacity = requested;
    MirSatelliteClusterScan scan = {(AstScript*)script->ast_root, script, members,
        getenv("LAMBDA_SATELLITE_CLUSTER_SKIP"), 0, capacity, kind == MIR_SATELLITE_LOOP, NULL};
    members[scan.count++] = target;
    // worklist: members appended while scanning are scanned in turn
    for (int i = 0; i < scan.count; i++) {
        int keep = scan.count;
        if (members[i]->body) mir_satellite_cluster_visit(members[i]->body, &scan);
        if (kind != MIR_SATELLITE_ENTRY || capacity <= 2) continue;
        if (i == 0 && !mir_satellite_prioritize_cycle(&scan, budget)) {
            if (scan.count > 2) scan.count = 2;
            break;
        }
        // charge newly discovered bodies once, before visiting their callees.
        for (int j = keep; j < scan.count; j++) {
            uint32_t cost = mir_satellite_body_cost(&script->ast_index, members[j]);
            if (cost > budget) continue;
            members[keep++] = members[j];
            budget -= cost;
        }
        scan.count = keep;
    }
    // A continuation can exhaust its ordinary budget on a chain of
    // procedures. Reserve at most one more slot for a repeated leaf in
    // the final peer, without recursively widening the cluster (D8.3.3).
    if ((kind == MIR_SATELLITE_LOOP || (kind == MIR_SATELLITE_ENTRY && capacity == 2)) &&
            scan.count == capacity && scan.count >= 2 && scan.count < INTERP_SATELLITE_CLUSTER_CAP &&
            (requested <= 0 || scan.count < requested)) {
        scan.leaf_caller = members[scan.count - 1];
        scan.capacity = scan.count + 1;
        mir_satellite_cluster_visit(scan.leaf_caller->body, &scan);
    }
    // keep source order stable for generated names and diagnostic receipts.
    for (int i = 1; i < scan.count; i++) {
        const AstFuncNode* key = members[i];
        int j = i - 1;
        while (j >= 0 && members[j]->source_span.start_byte > key->source_span.start_byte) {
            members[j + 1] = members[j];
            j--;
        }
        members[j + 1] = key;
    }
    return scan.count;
}

static bool finalize_module_property_key_specs(MIR_item_t property_specs_bss,
        LambdaModuleLayout* layout, ArrayList* property_keys);

static bool mvp_compile_function_image(Runtime* runtime, Script* script,
        const AstFuncNode* fn, uint32_t sequence, bool snapshot,
        const AstFuncNode* const* members, int member_count,
        const InterpLoopInput* loop_inputs,
        InterpSatelliteCancelProbe cancel_probe, void* cancel_context,
        InterpSatelliteImage** out_image) {
    if (out_image) *out_image = NULL;
    if (!runtime || !script || !fn || !fn->analysis || !out_image ||
            !interp_satellite_supported(script, fn) ||
            (cancel_probe && cancel_probe(cancel_context))) {
        return false;
    }
    MirImportScope imports;
    bool satellite_interp = lambda_mir_interp_requested();
    MirNativeCodegenLock codegen_lock(!satellite_interp);
    // Every satellite owns its code and BSS. Re-linking a published context
    // would invalidate live callable entries (D8.3.4).
    MIR_context_t satellite_context = NULL;
    JitImageStorage* storage = NULL;
    Pool* compile_pool = script->pool;
    NamePool* compile_name_pool = script->name_pool;
    ArrayList* compile_const_list = script->const_list;
    ArrayList* compile_type_list = script->type_list;
    Pool* snapshot_pool = NULL;
    NamePool* snapshot_name_pool = NULL;
    ArrayList* snapshot_const_list = NULL;
    ArrayList* snapshot_type_list = NULL;
    int source_const_count = script->const_list ? script->const_list->length : 0;
    int source_type_count = script->type_list ? script->type_list->length : 0;
    MirModuleNames names = {};
    AstFuncNode* copies = NULL;
    AstFuncNode* compiled_target = NULL;
    AstScript satellite_root = {};
    MirModuleArtifacts artifacts = {};
    ArrayList* property_keys = NULL;
    Transpiler mvp_tp = {};
    InterpSatelliteImage* image = NULL;
    void* entry = NULL;
#ifndef NDEBUG
    struct timespec image_t0 = {};
    struct timespec image_t1 = {};
#endif
    AstScript* source_root = NULL;
    StrBuf* entry_name = NULL;
#ifndef NDEBUG
    double image_ms = 0.0;
#endif
    LambdaModuleLayout* layout = NULL;
    ArrayList* image_consts = NULL;
    if (snapshot) {
        // Worker images never extend the Script's compiler-owned pools. A
        // rejected fallback allocation leaves the hot function in T0.
        if (script->cache_cross_lang_tainted) return false;
        snapshot_pool = mem_pool_create(NULL, MEM_ROLE_CODE, "interp.satellite.snapshot");
        // The snapshot owns compiler-generated symbols only. Source AST names
        // remain owned by the Script, so borrowing its pool would let worker
        // teardown release evaluator-owned storage (D8.3.4).
        snapshot_name_pool = snapshot_pool ? name_pool_create(snapshot_pool, NULL) : NULL;
        snapshot_const_list = arraylist_new(source_const_count > 0 ? source_const_count : 1);
        snapshot_type_list = arraylist_new(source_type_count > 0 ? source_type_count : 1);
        if (!snapshot_pool || !snapshot_name_pool || !snapshot_const_list ||
                !snapshot_type_list) goto fail;
        for (int index = 0; index < source_const_count; index++) {
            if (!arraylist_append(snapshot_const_list, script->const_list->data[index])) goto fail;
        }
        for (int index = 0; index < source_type_count; index++) {
            if (!arraylist_append(snapshot_type_list, script->type_list->data[index])) goto fail;
        }
        compile_pool = snapshot_pool;
        compile_name_pool = snapshot_name_pool;
        compile_const_list = snapshot_const_list;
        // Snapshot lowering cannot publish pool-owned descriptors into the
        // Script registry that concurrent workers later read (D8.3.4).
        compile_type_list = snapshot_type_list;
    }
    if (cancel_probe && cancel_probe(cancel_context)) goto fail;
    if (snapshot && !satellite_interp) {
        satellite_context = jit_snapshot_init(mir_cold_optimize_level(runtime->optimize_level),
            &storage);
    } else {
        satellite_context = jit_init(runtime->optimize_level, !satellite_interp);
    }
    if (!satellite_context) {
        log_error("interp-tier: could not create satellite MIR context");
        goto fail;
    }

    if (!make_satellite_module_names(compile_name_pool, sequence, &names)) {
        log_error("interp-tier: could not allocate satellite symbol names");
        goto fail;
    }
    if (cancel_probe && cancel_probe(cancel_context)) goto fail;

    // Only the definitions selected by the evaluator enter this image.
    // Rebuild their declaration chain without mutating the retained AST
    // (D8.3.3, D8.3.4).
    source_root = (AstScript*)script->ast_root;
    copies = (AstFuncNode*)mem_calloc((size_t)member_count,
        sizeof(AstFuncNode), MEM_CAT_EVAL);
    if (!copies) goto fail;
    for (int i = 0; i < member_count; i++) {
        copies[i] = *members[i];
        copies[i].next = i + 1 < member_count ? (AstNode*)&copies[i + 1] : NULL;
        if (members[i] == fn) compiled_target = &copies[i];

    }
    if (!compiled_target) goto fail;
    if (cancel_probe && cancel_probe(cancel_context)) goto fail;
    satellite_root.node_type = AST_SCRIPT;
    satellite_root.child = (AstNode*)&copies[0];
    satellite_root.global_vars = source_root ? source_root->global_vars : NULL;

    // A satellite links its own MIR module directly, so it must publish the
    // hosted JS export pointers that the ordinary module compiler registers
    // before MIR_link (D9.3.2).
    for (AstNode* child = source_root ? source_root->child : NULL;
            child; child = child->next) {
        if (child->node_type != AST_NODE_IMPORT) continue;
        AstImportNode* imp = (AstImportNode*)child;
        // A queued snapshot belongs to a worker and cannot mutate the shared
        // JS-export resolver.  A synchronous private image is built on the
        // evaluator, however, and must publish the same boxed import symbols
        // as the former shared-context path before it links (D9.3.2).
        if ((!snapshot || !cancel_probe) && imp->is_cross_lang && lambda_import_is_js(imp)) {
            register_cross_lang_pub_fns(runtime, imp);
        }
    }

#ifndef NDEBUG
    clock_gettime(CLOCK_MONOTONIC, &image_t0);
#endif
    // MVP keeps ABI and binding plans private; retained FnAnalysis is read-only.
    memcpy(&mvp_tp, script, sizeof(Script));
    mvp_tp.ast_index = {};
    mvp_tp.ast_root = (AstNode*)&satellite_root;
    mvp_tp.pool = compile_pool; mvp_tp.name_pool = compile_name_pool;
    mvp_tp.const_list = compile_const_list; mvp_tp.type_list = compile_type_list;
    mvp_tp.script_owner = script; mvp_tp.runtime = runtime;
    mvp_tp.compile_against_interp_slab = true;
    if (!lambda_mvp_compile_satellite(&mvp_tp, satellite_context,
            &names, &artifacts, &property_keys, snapshot ? compiled_target : NULL,
            loop_inputs)) goto fail;
    mem_free(copies);
    copies = NULL;
    if (cancel_probe && cancel_probe(cancel_context)) goto fail;
    // Follow the same mode branch the module compiler uses so a satellite
    // matches the interface its context actually carries.
    MIR_link(satellite_context, satellite_interp ? MIR_set_interp_interface :
        MIR_set_gen_interface, import_resolver);
    if (cancel_probe && cancel_probe(cancel_context)) goto fail;
    entry_name = strbuf_new_cap(96);
    write_fn_name_ex(entry_name, (AstFuncNode*)fn, NULL, "_b");
    // linking already publishes the entry; reloading would reset every module thunk.
    entry = entry_name ? find_func(satellite_context, entry_name->str) : NULL;
    if (!satellite_interp) jit_log_code_addresses(satellite_context);
    if (entry_name) strbuf_free(entry_name);
    if (cancel_probe && cancel_probe(cancel_context)) goto fail;
    if (!entry || !artifacts.consts_bss || !artifacts.consts_bss->addr ||
            !artifacts.type_list_bss || !artifacts.type_list_bss->addr ||
            !artifacts.layout_bss || !artifacts.layout_bss->addr) {
        log_error("interp-tier: satellite link did not publish its immutable BSS");
        goto fail;
    }
#ifndef NDEBUG
    clock_gettime(CLOCK_MONOTONIC, &image_t1);
    image_ms = (double)(image_t1.tv_sec - image_t0.tv_sec) * 1000.0 +
        (double)(image_t1.tv_nsec - image_t0.tv_nsec) / 1e6;
    log_debug("interp-tier: satellite image function='%s' members=%d compile_ms=%.1f",
        fn->name ? fn->name->chars : "<anonymous>", member_count, image_ms);
#endif

    // private descriptors cannot extend the running Script's type registry.
    if (snapshot && compile_type_list->length != source_type_count) {
        log_debug("interp-tier: snapshot rejected function='%s' reason=type-growth",
            fn->name ? fn->name->chars : "<anonymous>");
        goto fail;
    }
    // MVP addresses constants through its image BSS. Compiler-only boundary
    // names stay in this image's retained snapshot, never in the live T0 slab.
    image_consts = snapshot ? compile_const_list : script->const_list;
    *(void**)artifacts.consts_bss->addr = image_consts ? image_consts->data : NULL;
    *(void**)artifacts.type_list_bss->addr = script->type_list;
    layout = (LambdaModuleLayout*)artifacts.layout_bss->addr;
    memset(layout, 0, sizeof(*layout));
    layout->module_id = script_module_layout_id(script);
    // Satellites observe the exact T0 slab, including function-value slots.
    layout->var_count = script->interp_slab_count;
    // the key suffix is placed when publication links it (LR01-16)
    layout->reserved = LAMBDA_MODULE_LAYOUT_APPEND_PROPERTY_KEYS;
    if (!finalize_module_property_key_specs(artifacts.property_specs_bss,
            layout, property_keys)) {
        log_error("interp-tier: satellite property key image could not link");
        goto fail;
    }
    if (property_keys) arraylist_free(property_keys);
    property_keys = NULL;

    image = (InterpSatelliteImage*)mem_calloc(1, sizeof(InterpSatelliteImage),
        MEM_CAT_EVAL);
    if (!image) goto fail;
    image->context = satellite_context;
    image->storage = storage;
    image->mir_gen_initialized = !satellite_interp;
    image->module_layout = layout;
    image->compiler_pool = snapshot_pool;
    image->compiler_name_pool = snapshot_name_pool;
    image->compiler_const_list = snapshot_const_list;
    image->compiler_type_list = snapshot_type_list;
    image->target = fn;
    image->target_entry = entry;
    image->member_count = snapshot ? 0 : (uint32_t)member_count;
    for (uint32_t index = 0; index < image->member_count; index++) {
        image->members[index] = members[index];
        StrBuf* member_name = strbuf_new_cap(96);
        if (member_name) {
            write_fn_name_ex(member_name, (AstFuncNode*)members[index], NULL, "_b");
            image->member_entries[index] = find_func(satellite_context, member_name->str);
            strbuf_free(member_name);
        }
    }
    // the image's code and BSS survive; compilation scratch ends before publication.
    jit_seal_generated_context(satellite_context, &image->mir_gen_initialized);
    *out_image = image;
    return true;

fail:
    if (property_keys) arraylist_free(property_keys);
    if (copies) mem_free(copies);
    if (satellite_context) {
        jit_cleanup_mode(satellite_context, satellite_interp ? 0 : 1);
    }
    jit_snapshot_destroy(storage);
    if (snapshot_const_list) arraylist_free(snapshot_const_list);
    if (snapshot_type_list) arraylist_free(snapshot_type_list);
    if (snapshot_name_pool) name_pool_release(snapshot_name_pool);
    if (snapshot_pool) pool_destroy(snapshot_pool);
    return false;
}

void interp_satellite_image_destroy(InterpSatelliteImage* image) {
    if (!image) return;
    if (image->context) {
        jit_cleanup_mode(image->context, image->mir_gen_initialized ? 1 : 0);
        image->context = NULL;
    }
    jit_snapshot_destroy(image->storage);
    if (image->compiler_const_list) arraylist_free(image->compiler_const_list);
    if (image->compiler_type_list) arraylist_free(image->compiler_type_list);
    if (image->compiler_name_pool) name_pool_release(image->compiler_name_pool);
    if (image->compiler_pool) pool_destroy(image->compiler_pool);
    if (image->continuation_pool) pool_destroy(image->continuation_pool);
    mem_free(image);
}

bool lambda_mvp_compile_function_snapshot(Runtime* runtime, Script* script,
        const AstFuncNode* fn, uint32_t sequence,
        const AstFuncNode* const* members, int member_count,
        const InterpLoopInput* loop_inputs,
        InterpSatelliteCancelProbe cancel_probe, void* cancel_context,
        InterpSatelliteImage** out_image) {
    if (mvp_compile_function_image(runtime, script, fn, sequence, true,
            members, member_count, loop_inputs, cancel_probe, cancel_context, out_image)) return true;
    // An optional peer can exceed the image's compiler budget or require
    // a descriptor outside the snapshot. Still try the triggering body.
    return member_count > 1 && mvp_compile_function_image(runtime, script, fn,
        sequence, true, &fn, 1, loop_inputs, cancel_probe, cancel_context, out_image);
}

bool interp_satellite_image_prepare(Script* script, InterpSatelliteImage* image) {
    if (!script || !image || !image->context || !image->module_layout) return false;
    if (image->module_state_prepared) return true;
    LambdaModuleLayout* layout = image->module_layout;
    // The evaluator links the suffix and records property_key_base in this
    // private image; workers cannot derive a stable append position (D8.3.5).
    layout->reserved |= LAMBDA_MODULE_LAYOUT_APPEND_PROPERTY_KEYS;
    image->module_state_prepared = lambda_module_state_bind_static(script->module_state_id,
            script->const_list ? script->const_list->data : NULL,
            script->type_list) && prepare_context_module_state(image->context,
            script->const_list ? script->const_list->data : NULL,
            script->type_list);
    return image->module_state_prepared;
}

bool lambda_mvp_compile_function(Runtime* runtime, Script* script,
        const AstFuncNode* fn, void** out_boxed_entry) {
    if (out_boxed_entry) *out_boxed_entry = NULL;
    if (!runtime || !script || !fn || !out_boxed_entry) return false;

    InterpSatelliteImage* image = NULL;
    uint32_t sequence = ++script->interp_satellite_count;
    const AstFuncNode* members[INTERP_SATELLITE_CLUSTER_CAP];
    int member_count = lambda_mvp_collect_satellite_members(script, fn, members,
        MIR_SATELLITE_SYNC);
    if (!mvp_compile_function_image(runtime, script, fn, sequence,
            false, members, member_count, NULL, NULL, NULL, &image) || !image) {
        return false;
    }
    // Keep the first image as the Script's lookup/teardown anchor.  Later
    // satellites still force a new context above, so this pointer is never a
    // compile target and cannot have its BSS layout reinitialized by MIR_link.
    bool install_anchor = !script->jit_context;
    if (install_anchor) {
        script->jit_context = image->context;
        script->mir_gen_initialized = image->mir_gen_initialized;
    }
    // A synchronous task-context entry is otherwise a private image.
    // Re-linking the anchor would reinitialize its BSS layout, so retain every
    // later image independently before its closure becomes callable
    // (D8.3.5).
    if (!interp_satellite_image_prepare(script, image) ||
            (!install_anchor && !interp_satellite_image_retain(script, image))) {
        log_error("interp-tier: synchronous satellite module-state publish failed");
        if (install_anchor) {
            script->jit_context = NULL;
            script->mir_gen_initialized = false;
        }
        interp_satellite_image_destroy(image);
        return false;
    }
    for (uint32_t index = 0; index < image->member_count; index++) {
        if (image->members[index] != fn && image->member_entries[index]) {
            (void)interp_publish_satellite_member(script,
                (AstFuncNode*)image->members[index], image->member_entries[index]);
        }
    }
    *out_boxed_entry = image->target_entry;
    if (install_anchor) {
        image->context = NULL;
        interp_satellite_image_destroy(image);
    }
    log_debug("interp-tier: satellite compiled function='%s' image=%u",
        fn->name ? fn->name->chars : "<anonymous>", (unsigned)sequence);
    return true;
}

// ============================================================================
// Per-module MIR Direct compilation
// ============================================================================

// Registers all pub functions and pub variable BSS addresses from imp's already-compiled
// jit_context into the global dynamic_import_table so import_resolver can resolve them
// when MIR_link() is called for the module that imports this one.
static void register_module_pub_fns(AstImportNode* imp, Script* dependency) {
    if (!dependency) dependency = imp ? imp->script : NULL;
    if (!imp || !dependency || !dependency->jit_context) {
        log_error("mir cache: import '%.*s' has no compiled dependency context "
                  "dependency=%p jit=%p cache-template=%p imports=%d",
                  imp ? (int)imp->module.length : 0,
                  imp ? imp->module.str : "", dependency,
                  dependency ? dependency->jit_context : NULL,
                  dependency ? dependency->cache_template : NULL,
                  dependency && dependency->direct_imports
                      ? dependency->direct_imports->length : -1);
        assert(false && "MIR Direct import dependency must be compiled before importer");
        return;
    }
    AstNode* mod_node = dependency->ast_root;
    if (!mod_node || mod_node->node_type != AST_SCRIPT) return;

    log_info("mir: registering pub symbols from module '%.*s' (index=%d)",
        (int)imp->module.length, imp->module.str, dependency->index);

    AstNode* mod_child = ((AstScript*)mod_node)->child;
    while (mod_child) {
        if (mod_child->node_type == AST_NODE_CONTENT) {
            mod_child = ((AstListNode*)mod_child)->item;
            continue;
        }
        if (mod_child->node_type == AST_NODE_FUNC ||
            mod_child->node_type == AST_NODE_FUNC_EXPR ||
            mod_child->node_type == AST_NODE_PROC) {
            AstFuncNode* fn_node = (AstFuncNode*)mod_child;
            TypeFunc* fn_type = (TypeFunc*)fn_node->type;
            if (fn_type && fn_type->is_public) {
                // Register boxed wrapper (_b suffix) if the function needs one
                // (due to declared typed params OR inferred native params)
                // Use module-local name to find the function in its own MIR context,
                // then register with module-prefixed name for cross-module resolution.
                // This prevents name collisions when different modules have functions
                // with the same name at the same byte offset (e.g. fraction.ls and
                // style.ls both have pub fn render at byte 574 → _render_574).
                StrBuf* fn_name = strbuf_new_cap(64);
                write_fn_name_ex(fn_name, fn_node, NULL, "_b");
                void* fn_ptr = find_func(dependency->jit_context, fn_name->str);
                if (fn_ptr) {
                    StrBuf* reg_name = strbuf_new_cap(64);
                    write_fn_name_for_script_ex(reg_name, fn_node, dependency, "_b");
                    register_dynamic_import(reg_name->str, fn_ptr);
                    log_debug("mir: registered import wrapper fn: %s -> %p", reg_name->str, fn_ptr);
                    strbuf_free(reg_name);
                }
                strbuf_free(fn_name);
            }
        } else if (mod_child->node_type == AST_NODE_PUB_STAM) {
            // Register pub variable BSS addresses.
            // MIR Direct names BSS items "_gvar_<name>" (see prepass_create_global_vars).
            // The consumer imports "m<unit>._<name>" (mir_write_var_name), so a
            // name two dependencies both export stays two symbols.
            AstNode* declare = ((AstLetNode*)mod_child)->declare;
            while (declare) {
                LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)declare;
                if (named->name) {
                    // dependency-local name, for the lookup in its own context
                    StrBuf* local_key = strbuf_new_cap(64);
                    write_var_name(local_key, declare, NULL);  // e.g. "_pi"
                    // Import key (what the consumer's MIR_new_import uses)
                    StrBuf* import_key = strbuf_new_cap(64);
                    write_var_name_for_script(import_key, declare, dependency);  // e.g. "m2._pi"
                    // MIR Direct BSS name: "_gvar_<rawname>"
                    StrBuf* gvar = strbuf_create("_gvar_");
                    strbuf_append_str_n(gvar, named->name->chars, named->name->len);
                    MIR_item_t bss_item = find_import(dependency->jit_context, gvar->str);
                    strbuf_free(gvar);
                    if (!bss_item || !bss_item->addr) {
                        bss_item = find_import(dependency->jit_context, local_key->str);
                    }
                    if (bss_item && bss_item->addr) {
                        register_dynamic_import(import_key->str, bss_item->addr);
                        log_debug("mir: registered import var BSS: %s -> %p", import_key->str, bss_item->addr);
                    }
                    strbuf_free(import_key);
                    strbuf_free(local_key);
                }
                declare = declare->next;
            }
        }
        mod_child = mod_child->next;
    }

    // S11.4.11 (LR03-27): an importer calls an imported type's `that` predicate
    // function here, in its declaring module, whatever the function's own
    // visibility. The type list also holds layers other modules declared;
    // their owners export those.
    ArrayList* types = dependency->type_list;
    for (int i = 0; types && i < types->length; i++) {
        Type* type = (Type*)types->data[i];
        if (!lambda_type_is_constrained(type)) continue;
        TypeConstrained* layer = (TypeConstrained*)type;
        if (!layer->predicate_fn || (layer->module != dependency &&
                layer->module != dependency->cache_template)) continue;
        StrBuf* local_name = strbuf_new_cap(64);
        write_fn_name_ex(local_name, layer->predicate_fn, NULL, "_b");
        void* fn_ptr = find_func(dependency->jit_context, local_name->str);
        if (fn_ptr) {
            StrBuf* reg_name = strbuf_new_cap(64);
            write_fn_name_for_script_ex(reg_name, layer->predicate_fn, dependency, "_b");
            register_dynamic_import(reg_name->str, fn_ptr);
            strbuf_free(reg_name);
        }
        strbuf_free(local_name);
    }
}

// Register cross-language (e.g., JS) module exports for MIR import resolution.
// Unlike register_module_pub_fns which looks up compiled MIR functions from a jit_context,
// this reads native function pointers directly from the JS namespace object stored in the
// unified module registry, then registers them with module-prefixed names so that
// import_resolver() can resolve them during MIR_link().
static void register_cross_lang_pub_fns(Runtime* runtime, AstImportNode* imp) {
    if (!imp->script || !imp->script->reference) return;
    AstNode* mod_node = imp->script->ast_root;
    if (!mod_node || mod_node->node_type != AST_SCRIPT) return;

    ModuleDescriptor* desc = module_get_for_runtime(runtime, imp->script->reference);
    if (!desc) {
        log_error("mir: cross-lang module '%s' not found in registry", imp->script->reference);
        return;
    }
    log_debug("mir: registering cross-lang pub symbols from '%.*s' (index=%d)",
        (int)imp->module.length, imp->module.str, imp->script->index);

    AstNode* child = ((AstScript*)mod_node)->child;
    while (child) {
        if (child->node_type == AST_NODE_FUNC) {
            AstFuncNode* fn_node = (AstFuncNode*)child;
            TypeFunc* fn_type = (TypeFunc*)fn_node->type;
            if (fn_type && fn_type->is_public) {
                // The language-specific namespace membrane owns export lookup.
                const char* name_buf = fn_node->name->chars;
                Item fn_item = module_namespace_get(desc, name_buf);
                if (get_type_id(fn_item) == LMD_TYPE_FUNC) {
                    // JS exports must retain their JsFunction wrapper: it owns
                    // the defining module-vars array that a direct raw code
                    // pointer cannot restore for a Lambda-to-JS call.
                    bool is_js_export = lambda_import_is_js(imp);
                    void* fn_ptr = is_js_export ? (void*)fn_item.function
                        : module_namespace_function_ptr(desc, fn_item);
                    if (fn_ptr) {
                        // Register with module-prefixed name (e.g., "m2._add_1000000")
                        StrBuf* reg_name = strbuf_new_cap(64);
                        write_fn_name(reg_name, fn_node, imp);
                        register_dynamic_import(reg_name->str, fn_ptr);
                        strbuf_free(reg_name);
                    } else {
                        log_error("mir: cross-lang fn '%s' has null ptr", name_buf);
                    }
                } else {
                    log_error("mir: cross-lang fn '%s' not found in namespace (type=%d)",
                        name_buf, get_type_id(fn_item));
                }
            }
        }
        child = child->next;
    }
}

// Compile a module whose AST is already built (tp->ast_root set) via MIR Direct.
// Called by transpile_script() for both
// imported modules and the main script.  Depth-first import loading guarantees that
// all of this module's sub-imports are already compiled before we are called.
static bool finalize_module_property_key_specs(MIR_item_t property_specs_bss,
        LambdaModuleLayout* layout, ArrayList* property_keys) {
    if (!layout) return false;
    layout->property_key_count = property_keys ? (uint32_t)property_keys->length : 0;
    layout->property_key_bytes_size = 0;
    layout->property_key_specs = NULL;
    if (!property_keys || property_keys->length == 0) return true;
    if (!property_specs_bss || !property_specs_bss->addr) {
        log_error("module-key-link: property spec BSS missing after link");
        return false;
    }
    uint8_t* bytes = (uint8_t*)property_specs_bss->addr;
    PropertyKeySpec* specs = (PropertyKeySpec*)bytes;
    uint32_t capacity = 0;
    if (!em_module_property_key_image_size(property_keys, &capacity)) return false;
    uint32_t bytes_size = 0;
    if (!build_property_key_image(property_keys, specs, (uint32_t)capacity,
            &bytes_size)) {
        // The BSS size was computed from the same entries; a failure here is
        // an internal image-shape violation rather than a recoverable input.
        return false;
    }
    layout->property_key_bytes_size = bytes_size;
    layout->property_key_specs = specs;
    return true;
}

static void finalize_context_module_layout(MIR_context_t ctx, Script* script,
        ArrayList* property_keys,bool interp_slab) {
    if (!ctx || !script) return;
    uint32_t slot = 0;
    LambdaModuleLayout* layout = NULL;
    for (MIR_module_t module = DLIST_HEAD(MIR_module_t, *MIR_get_module_list(ctx));
         module != NULL; module = DLIST_NEXT(MIR_module_t, module)) {
        for (MIR_item_t item = DLIST_HEAD(MIR_item_t, module->items);
             item != NULL; item = DLIST_NEXT(MIR_item_t, item)) {
            if (item->item_type != MIR_bss_item || !item->u.bss->name || !item->addr) continue;
            if (strcmp(item->u.bss->name, "_mod_layout") == 0) {
                layout = (LambdaModuleLayout*)item->addr;
            } else if (strncmp(item->u.bss->name, "_gvar_", 6) == 0) {
                LambdaModuleVarRef* ref = (LambdaModuleVarRef*)item->addr;
                ref->module_id = script_module_layout_id(script);
                ref->slot = slot++;
            }
        }
    }
    if (!layout) {
        log_error("module-state: missing layout BSS for '%s'",
            script->reference ? script->reference : "<unknown>");
        return;
    }
    layout->module_id = script_module_layout_id(script);
    // native exports over a resident T0 module retain function slots and append their key suffix.
    layout->var_count = interp_slab?script->interp_slab_count:slot;
    layout->reserved = interp_slab?LAMBDA_MODULE_LAYOUT_APPEND_PROPERTY_KEYS:0;
    layout->property_key_base = 0;
    if (!finalize_module_property_key_specs(find_import(ctx,
            "_mod_property_specs"), layout, property_keys)) {
        log_error("module-key-link: failed to seal property keys for '%s'",
            script->reference ? script->reference : "<unknown>");
    }
}

typedef struct LambdaMirLinkPassContext {
    MIR_context_t ctx;
    Transpiler* tp;
    uint64_t mir_largest_function_instruction_count;
    bool use_interp;
    main_func_t main_func;
} LambdaMirLinkPassContext;

static int lambda_mir_link_compiler_pass(void* opaque) {
    LambdaMirLinkPassContext* pass = (LambdaMirLinkPassContext*)opaque;
    if (!pass || !pass->ctx || !pass->tp) return 0;
    unsigned int opt_level = pass->tp->runtime ? pass->tp->runtime->optimize_level : 2;
    // Bound optimization cost by the largest function, even when the module
    // contains many small exports (D8.3.1v3).
    unsigned int link_opt_level = mir_eager_optimize_level(
        pass->mir_largest_function_instruction_count, opt_level);
    // eager import graphs generate many functions before the entry can run.
    // standalone entry kernels retain the ordinary optimizer budget.
    if (!pass->tp->is_main ||
            (pass->tp->direct_imports && pass->tp->direct_imports->length > 0)) {
        link_opt_level = mir_cold_optimize_level(link_opt_level);
    }
    if (!pass->use_interp && link_opt_level != opt_level) {
        log_info("lambda-mir: compile policy selected opt=%u (was %u)",
            link_opt_level, opt_level);
        MIR_gen_set_optimize_level(pass->ctx, link_opt_level);
    }
    MIR_link(pass->ctx, pass->use_interp ? MIR_set_interp_interface :
        (lambda_mir_lazy_enabled() ? MIR_set_lazy_gen_interface : MIR_set_gen_interface),
        import_resolver);
    // the link pass owns publication; entry lookup must not load/link the module again.
    pass->main_func = (main_func_t)find_func(pass->ctx, "main");
    if (!pass->use_interp) jit_log_code_addresses(pass->ctx);
    return pass->main_func != NULL;
}

// Recreate execution-owned view/edit dispatch after loading a sealed MIR image.
void lambda_register_mir_view_templates(Script* script) {
    if (!script || !script->main_func || !script->ast_root || !script->jit_context) return;
    if (!g_template_registry) g_template_registry = template_registry_new();
    if (!g_template_registry) return;
    AstScript* ast_root = (AstScript*)script->ast_root;
    MIR_context_t ctx = script->jit_context;
    // Walk the sealed AST because the registry belongs to this execution.
    {
        // Walk through content block to find view/edit nodes
        AstNode* first_child = ast_root->child;
        AstNode* tmpl_child = first_child;
        // If the first child is a content block, walk its items
        if (tmpl_child && tmpl_child->node_type == AST_NODE_CONTENT) {
            tmpl_child = ((AstListNode*)tmpl_child)->item;
        }
        int view_idx = 0;
        while (tmpl_child) {
            AstNode* view_child = tmpl_child;
            AstNode* next_tmpl_child = tmpl_child->next;
            if (tmpl_child->node_type == AST_NODE_CONTENT) {
                view_child = ((AstListNode*)tmpl_child)->item;
            }
            while (view_child) {
                if (view_child->node_type == AST_NODE_VIEW) {
                    AstViewNode* view = (AstViewNode*)view_child;

                    // build the function name used during transpilation
                    char func_name[64];
                    snprintf(func_name, sizeof(func_name), "_view_%d", view_idx++);

                    void* func_ptr = find_func(ctx, func_name);
                    if (func_ptr) {
                        const char* tmpl_name = view->name ? view->name->chars : NULL;
                        template_registry_add(g_template_registry,
                            tmpl_name, view->is_edit, (fn_ptr)func_ptr,
                            TMPL_SPEC_CATCHALL, LMD_TYPE_ANY, NULL, 0, 0, 0);

                        // get the just-added entry (it's the last one)
                        TemplateEntry* tmpl_entry = g_template_registry->last;
                        template_registry_set_view_pattern(tmpl_entry, view);
                        template_registry_set_state_declarations(tmpl_entry, view);

                        // set template_ref for state store keying
                        // func_name is stack-local, so we need a persistent copy
                        if (tmpl_name) {
                            tmpl_entry->template_ref = tmpl_name;
                        } else {
                            // JIT handlers embed this interned pointer. On a
                            // hit, reuse it without mutating the cached pool.
                            String* ref = script->cache_template
                                ? name_pool_lookup_len(script->name_pool,
                                    func_name, strlen(func_name))
                                : name_pool_create_len(script->name_pool,
                                    func_name, strlen(func_name));
                            if (!ref) {
                                log_error("MIR template: missing compiled ref %s", func_name);
                            }
                            tmpl_entry->template_ref = ref ? ref->chars : NULL;
                        }

                        // register event handlers on the template entry
                        int hidx = 0;
                        for (AstEventHandler* h = view->handler; h; h = h->next_handler) {
                            char hname[64];
                            snprintf(hname, sizeof(hname), "%s_h%d", func_name, hidx++);
                            void* hptr = find_func(ctx, hname);
                            if (hptr) {
                                const char* ename = h->event ? h->event->chars : "unknown";
                                template_entry_add_handler(tmpl_entry, ename, (fn_ptr)hptr);
                            } else {
                                log_error("MIR Direct: handler function '%s' not found", hname);
                            }
                        }

                        log_debug("registered template '%s' func=%s spec=%d type=%d handlers=%d",
                            tmpl_name ? tmpl_name : "(anonymous)", func_name,
                            (int)tmpl_entry->specificity, (int)tmpl_entry->match_type_id, hidx);
                    } else {
                        log_error("MIR Direct: view function '%s' not found after JIT", func_name);
                    }
                }
                view_child = (tmpl_child->node_type == AST_NODE_CONTENT) ? view_child->next : NULL;
            }
            tmpl_child = next_tmpl_child;
        }
    }

}

void lambda_mvp_compile_script(Transpiler* tp, Script* script, const char* script_path,
                                   double* out_jit_init_ms,
                                   double* out_transpile_ms,
                                   double* out_mir_gen_ms,
                                   uint64_t* out_mir_module_count,
                                   uint64_t* out_mir_function_count,
                                   uint64_t* out_mir_instruction_count) {
    log_debug("MIR Direct: compiling module '%s'", script_path ? script_path : "<unknown>");
    // fallback compilation also needs the receiving execution's import
    // overlay; its temporary Transpiler does not inherit this field (D8.5.1).
    tp->script_owner = script;

    EvalContext* template_context = tp && tp->runtime
        ? runtime_get_eval_context(tp->runtime) : context;
    if (!template_context) {
        log_error("template-registry: MIR compilation has no canonical EvalContext");
        return;
    }
    // Compilation may initialize an otherwise idle eval thread, but it cannot
    // borrow a different live context and restore the caller afterward.
    if (!eval_context_init(template_context)) return;

    // Ensure template registry exists for post-JIT template registration
    if (!g_template_registry) {
        g_template_registry = template_registry_new();
    }

    bool timing = out_jit_init_ms || out_transpile_ms || out_mir_gen_ms;

    MirImportScope imports;
    AstScript* ast_root = (AstScript*)tp->ast_root;
    transpiler_clear_direct_imports(tp, script);
    tp->cache_cross_lang_tainted = false;
    AstNode* child = ast_root->child;
    while (child) {
        if (child->node_type == AST_NODE_IMPORT) {
            AstImportNode* imp = (AstImportNode*)child;
            if (imp->is_cross_lang) {
                tp->cache_cross_lang_tainted = true;
                register_cross_lang_pub_fns(tp->runtime, imp);
            } else {
                // D8.3.5: parser-owned import ASTs belong to the immutable
                // cache template, while this compilation must link the current
                // Runtime's cloned dependency and its module-state slab.
                Script* dependency = lambda_ast_overlay_import_script(script, imp);
                if (!tp->direct_imports) tp->direct_imports = arraylist_new(4);
                if (dependency) {
                    arraylist_append(tp->direct_imports, dependency);
                    if (dependency->cache_cross_lang_tainted) {
                        tp->cache_cross_lang_tainted = true;
                    }
                }
                register_module_pub_fns(imp, dependency);
            }
        }
        child = child->next;
    }

    // Profiling timestamps (only when profiling is requested)
#ifdef _WIN32
    LARGE_INTEGER pt0, pt1, pt2, pt3, pfreq;
    if (timing) { QueryPerformanceFrequency(&pfreq); QueryPerformanceCounter(&pt0); }
#else
    struct timespec pt0, pt1, pt2, pt3;
    if (timing) clock_gettime(CLOCK_MONOTONIC, &pt0);
#endif

    // Capture the diagnostic policy once for initialization, linking and
    // teardown. Another compilation can start while this image is lowering.
    unsigned int opt_level = tp->runtime ? tp->runtime->optimize_level : 2;
    const bool use_interp = lambda_mir_interp_requested();
    bool mir_gen_initialized = !use_interp;
    MirNativeCodegenLock codegen_lock(mir_gen_initialized);
    MIR_context_t ctx = jit_init(opt_level, mir_gen_initialized);

#ifdef _WIN32
    if (timing) QueryPerformanceCounter(&pt1);
#else
    if (timing) clock_gettime(CLOCK_MONOTONIC, &pt1);
#endif

    ArrayList* property_keys = NULL;
    LambdaMirLinkPassContext link_context = {ctx, tp, 0, use_interp, NULL};
    LambdaMirPipelinePassContext mir_context = {};
    mir_context.ctx = ctx;
    mir_context.tp = tp;
    mir_context.property_keys = &property_keys;
    mir_context.link_largest_function_instruction_count =
        &link_context.mir_largest_function_instruction_count;
    // Direct MIR resumes parser work; retained ASTs begin a fresh unit.
    CompilerPassManager* pass_manager = &tp->pass_manager;
    // D8.3.5: an AST-cache shell borrows the template's index. MIR fallback
    // may use the facts but cannot destroy them when it adopts its own image.
    if (script->cache_template) tp->preserve_ast_index = true;
    if (pass_manager->pass_count == 0) {
        compiler_pass_manager_init(pass_manager, COMPILER_FACT_FRONTEND |
            (tp->ast_index.graph_published ? COMPILER_FACT_INDEXED : 0));
    }
    AstIndexPassContext index_context = {&tp->ast_index, tp->ast_root, tp->profile};
    CompilerPassSpec index_pass = {"index", COMPILER_FACT_FRONTEND,
        COMPILER_FACT_INDEXED, ast_index_compiler_pass, &index_context};
    CompilerPassSpec const_fold_pass = {"const-fold", COMPILER_FACT_INDEXED,
        COMPILER_FACT_ANALYZED, lambda_const_fold_compiler_pass, tp};
    CompilerPassSpec plan_pass = {"mir-plan", COMPILER_FACT_ANALYZED,
        COMPILER_FACT_PLANNED, lambda_mir_plan_compiler_pass, &mir_context};
    CompilerPassSpec lower_pass = {"mir-lower",
        COMPILER_FACT_ANALYZED | COMPILER_FACT_PLANNED,
        COMPILER_FACT_MIR_LOWERED, lambda_mir_lower_compiler_pass, &mir_context};
    CompilerPassSpec finalize_pass = {"mir-finalize-load", COMPILER_FACT_MIR_LOWERED,
        COMPILER_FACT_FINALIZED, lambda_mir_finalize_compiler_pass, &mir_context};
    CompilerPassSpec link_pass = {"mir-link-entry", COMPILER_FACT_FINALIZED,
        COMPILER_FACT_LINKED, lambda_mir_link_compiler_pass, &link_context};
    if ((!tp->ast_index.graph_published && !compiler_pass_manager_add(pass_manager,
                &index_pass)) ||
            !compiler_pass_manager_add(pass_manager, &const_fold_pass) ||
            !compiler_pass_manager_add(pass_manager, &plan_pass) ||
            !compiler_pass_manager_add(pass_manager, &lower_pass) ||
            !compiler_pass_manager_add(pass_manager, &finalize_pass) ||
            !compiler_pass_manager_add(pass_manager, &link_pass) ||
            !compiler_pass_manager_run(pass_manager, NULL)) {
        log_error("mir-driver: pass manager rejected module '%s'",
            script_path ? script_path : "<unknown>");
        // finalization can hand off the key table before a later link failure.
        if (property_keys) arraylist_free(property_keys);
        lambda_mvp_destroy(mir_context.mvp);
        jit_cleanup_mode(ctx, mir_gen_initialized ? 1 : 0);
        return;
    }
    if ((pass_manager->facts & COMPILER_FACT_LINKED) == 0) {
        log_error("mir-driver: link pass did not publish module '%s'",
            script_path ? script_path : "<unknown>");
        if (property_keys) arraylist_free(property_keys);
        lambda_mvp_destroy(mir_context.mvp);
        jit_cleanup_mode(ctx, mir_gen_initialized ? 1 : 0);
        return;
    }
    uint64_t mir_module_count = mir_context.mir_module_count;
    uint64_t mir_function_count = mir_context.mir_function_count;
    uint64_t mir_instruction_count = mir_context.mir_instruction_count;


#ifdef _WIN32
    if (timing) QueryPerformanceCounter(&pt2);
#else
    if (timing) clock_gettime(CLOCK_MONOTONIC, &pt2);
#endif

    // Store results in the transpiler and propagate back to script
    tp->jit_context = ctx;
    tp->mir_gen_initialized = mir_gen_initialized;
    tp->main_func = link_context.main_func;

#ifdef _WIN32
    if (timing) QueryPerformanceCounter(&pt3);
#else
    if (timing) clock_gettime(CLOCK_MONOTONIC, &pt3);
#endif

    // Set per-module consts BSS AFTER jit_gen_func: jit_gen_func re-invokes MIR_link
    // which reallocates BSS memory, so any earlier write would be overwritten.
    // After jit_gen_func, BSS addresses are final.
    MIR_item_t consts_bss_item = find_import(ctx, "_mod_consts_ptr");
    if (consts_bss_item && consts_bss_item->addr) {
        *(void**)(consts_bss_item->addr) = tp->const_list ? tp->const_list->data : nullptr;
    } else {
        log_error("MIR Direct: _mod_consts_ptr BSS not found or no addr for '%s' (addr=%p)",
                  script_path ? script_path : "<unknown>",
                  consts_bss_item ? consts_bss_item->addr : nullptr);
    }

    // Set per-module type_list BSS (same timing: must be after jit_gen_func).
    MIR_item_t tl_bss_item = find_import(ctx, "_mod_type_list_ptr");
    if (tl_bss_item && tl_bss_item->addr) {
        *(void**)(tl_bss_item->addr) = tp->type_list;
    } else {
        log_error("MIR Direct: _mod_type_list_ptr BSS not found or no addr for '%s'",
                  script_path ? script_path : "<unknown>");
    }

    finalize_context_module_layout(ctx, script, property_keys,tp->compile_against_interp_slab);
    if (property_keys) arraylist_free(property_keys);

    // The same registration runs when a cached MIR graph enters a fresh Runtime.
    lambda_register_mir_view_templates(tp);
    lambda_mvp_destroy(mir_context.mvp);

    if (!tp->main_func) {
        log_error("MIR Direct: failed to generate 'main' for '%s'",
                  script_path ? script_path : "<unknown>");
        jit_cleanup_mode(ctx, mir_gen_initialized ? 1 : 0);
        tp->jit_context = NULL;
    }

    // After the final MIR_link the machine code of every
    // function is published and this sealed per-module ctx never links again,
    // so the MIR IR is dead weight — release it, keeping only the executable
    // code. MIR-interp scripts keep their IR: there it IS the executable.
    if (tp->jit_context && tp->main_func && !use_interp) {
        jit_seal_generated_context(ctx, &tp->mir_gen_initialized);
    }

    if (out_mir_module_count) *out_mir_module_count = mir_module_count;
    if (out_mir_function_count) *out_mir_function_count = mir_function_count;
    if (out_mir_instruction_count) *out_mir_instruction_count = mir_instruction_count;

    // Lambda MIR currently consumes the indexed AST during the compiler pass;
    // release its malloc-backed table before transferring the Script fields so
    // batch teardown never retains an index whose AST owner is already gone.
    if (!tp->preserve_ast_index) {
        ast_index_destroy(&tp->ast_index);
    }

    // Copy Script-sized portion of Transpiler back to the Script object
    script_adopt_transpiler(script, tp);
    script->jit_context = tp->jit_context;
    script->main_func   = tp->main_func;

    // Write out profiling results
    if (timing) {
#ifdef _WIN32
        double f = 1000.0 / (double)pfreq.QuadPart;
        if (out_jit_init_ms)  *out_jit_init_ms  = (double)(pt1.QuadPart - pt0.QuadPart) * f;
        if (out_transpile_ms) *out_transpile_ms = (double)(pt2.QuadPart - pt1.QuadPart) * f;
        if (out_mir_gen_ms)   *out_mir_gen_ms   = (double)(pt3.QuadPart - pt2.QuadPart) * f;
#else
        auto elapsed = [](struct timespec a, struct timespec b) -> double {
            long sec = b.tv_sec - a.tv_sec;
            long nsec = b.tv_nsec - a.tv_nsec;
            if (nsec < 0) { sec--; nsec += 1000000000L; }
            return sec * 1000.0 + nsec / 1e6;
        };
        if (out_jit_init_ms)  *out_jit_init_ms  = elapsed(pt0, pt1);
        if (out_transpile_ms) *out_transpile_ms = elapsed(pt1, pt2);
        if (out_mir_gen_ms)   *out_mir_gen_ms   = elapsed(pt2, pt3);
#endif
    }

    if (tp->main_func) {
        log_info("MIR Direct: compiled '%s' ctx=%p main=%p",
                 script_path ? script_path : "<unknown>", ctx, tp->main_func);
    }
}
