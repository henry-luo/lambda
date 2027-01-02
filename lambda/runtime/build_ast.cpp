#include "transpiler.hpp"
#include "lambda/core/lambda-decimal.hpp"
#include "lambda-number-types.hpp"
#include "lambda-error.h"
#include "type_contract.hpp"
#include "type_build.hpp"
#include "ast_build.hpp"
#include "ast_construct.hpp"
#include "write_set.hpp"
#include "parse_type_pattern.hpp"
#include "grammar/grammar.hpp"
#include "binary_schema.hpp"
#include "security_context.h"
#include "sysinfo.h"
#include "lib/time_util.h"
#ifndef SIMPLE_SCHEMA_PARSER
#include "module_registry.h"
#include "../jube/jube_registry.h"
#endif
#include "lib/hashmap_helpers.h"
#include "lib/datetime.h"
#include "lib/escape.h"
#include "lib/log.h"
#include "lib/memtrack.h"
#include "lib/mem_factory.h"
#ifndef LAMBDA_NO_TASKS
#include "lib/uv_loop.h"
#endif
#include <errno.h>
#include <stdlib.h>

// C16 ruling 9 (revised): an unsuffixed literal's type is LEXICAL, and an
// exponent makes it a float -- so an integer token is now only digits or hex,
// and the exponent scaling this used to perform is gone with the grammar rule
// that produced `10e1` as an integer token. Returns false when the value leaves the
// ingestion band (ruling 6).
static bool lambda_parse_int_literal(const char* text, int64_t* out) {
    char* endptr = NULL;
    errno = 0;
    int64_t mantissa = strtoll(text, &endptr, 0);
    if (errno == ERANGE) return false;
    *out = mantissa;
    return mantissa >= INT53_MIN && mantissa <= INT53_MAX;
}


#include "lib/str.h"
#include "lib/string.h"
#include "lib/strview.h"
#include "lib/arraylist.h"
#include "lib/file.h"
#include "lib/recursion_guard.hpp"
#include <errno.h>
#include <stdlib.h>

static StrView source_span_text(Transpiler* tp, SourceSpan span) {
    return (StrView){.str = tp->source + span.start_byte,
        .length = lambda_source_span_length(span)};
}

static StrView ast_node_source(Transpiler* tp, const AstNode* node) {
    SourceSpan span = node ? node->source_span : (SourceSpan){0, 0};
    return source_span_text(tp, span);
}

// keep fallible literal source copies in one checked path.
static char* ast_copy_source_text(Transpiler* tp, StrView source,
        SourceSpan diagnostic_span) {
    char* copy = mem_dup_n(source.str, source.length, MEM_CAT_AST);
    if (!copy) {
        record_semantic_error_span(tp, diagnostic_span, ERR_OUT_OF_MEMORY,
            "out of memory while reading literal source");
        // Literal construction may have already linked earlier nodes; make
        // the resolve pass reject that incomplete graph rather than publish it.
        tp->build_allocation_failed = true;
        return NULL;
    }
    return copy;
}

static LambdaSourcePoint resolve_source_point(Transpiler* tp, uint32_t offset);

static LambdaSourcePoint ast_node_start_point(Transpiler* tp, const AstNode* node) {
    SourceSpan span = node ? node->source_span : (SourceSpan){0, 0};
    return resolve_source_point(tp, span.start_byte);
}

static int source_span_start_line(Transpiler* tp, SourceSpan span) {
    return tp && tp->source
        ? (int)resolve_source_point(tp, span.start_byte).row + 1 : 0;
}

static StaticBoundaryResult static_boundary_relation(Type* source, Type* target);
static bool mark_call_borrow_outcomes(Transpiler* tp, LambdaAstCallNode* call);
static bool ordinary_outcome_has_error(Transpiler* tp, AstNode* node, int depth = 0);
static StaticBoundaryResult ast_value_boundary_relation(AstNode* source, Type* target,
    Type* proof_type, int depth, bool inspect_expression);
static Type* error_field_result_type(Transpiler* tp, AstNode* field, AstNodeType node_type);
static bool complete_outcome_facts(Transpiler* tp, AstScript* script);

// Forward declaration for imported module resolution
static const char* resolve_imported_module(Transpiler* tp, StrView* name);

// S16.6.8 operand guard; defined with the branch-homogeneity validators below.
static void reject_procedural_block_operand(Transpiler* tp, AstNode* operand,
        const char* position);

// Shared element namespace desugaring helpers used by the direct parser.
static AstNode* build_ns_attr_map_from_parts(Transpiler* tp, StrView attr_name,
        AstNode* val_expr, SourceSpan span);
static void merge_ns_attr_maps(Transpiler* tp, AstNode* dst_item, AstNode* src_item);
static AstNamedNode* find_existing_named_item(AstNode* first_item, String* name);

// Defined with the E228 traversal below; match construction uses the same
// pattern classification for the implicit-parameter dead-arm lint.
static bool match_arm_is_error_handler(AstMatchArm* arm);
static bool match_has_error_handler(AstMatchNode* match);


static TypeMethod* direct_lookup_object_method(Type* receiver_type,
        StrView name, bool* out_has_user_member);

// System function definitions — single source of truth in sys_func_registry.cpp
// See lambda/sys_func_registry.cpp for the complete table.
extern SysFuncInfo sys_func_defs[];
extern const int sys_func_def_count;

// ============================================================================
// O(1) System Function Lookup via Hashmap
// ============================================================================
// Two hashmaps:
//   1. sys_func_map: composite key (name, arg_count) → SysFuncInfo*
//      Used by get_sys_func_info() and get_sys_func_for_method()
//   2. sys_func_name_set: name-only key → callable value, if unambiguous
//      Used by is_sys_func_name()
// Both are lazily initialized on first access.

// Composite key for (name, arg_count) lookups
typedef struct {
    const char* name;
    int name_len;
    int arg_count;
    SysFuncInfo* info;
} SysFuncEntry;

// Name-only key for existence and first-class function lookup.
typedef struct {
    const char* name;
    int name_len;
    SysFuncInfo* value;
} SysFuncNameEntry;

static struct hashmap* sys_func_map = NULL;       // (name, arg_count) → SysFuncInfo*
static struct hashmap* sys_func_name_set = NULL;   // name → unambiguous value or NULL
// AST closure workers can reach this cold process-wide table concurrently.
#ifndef LAMBDA_NO_TASKS
static uv_once_t sys_func_maps_once = UV_ONCE_INIT;
#else
static bool sys_func_maps_initialized = false;
#endif

typedef struct JubeSysFuncRecord {
    SysFuncInfo info;
    char name[128];
    char c_func_name[128];
    Type* var_bounds[LAMBDA_MAX_FUNCTION_ARGS];  // D7.6.3 bounds, NULL = any
} JubeSysFuncRecord;

#ifndef SIMPLE_SCHEMA_PARSER
static JubeSysFuncRecord* jube_sys_func_records = NULL;
static int jube_sys_func_record_count = 0;
#endif

static uint64_t sys_func_hash(const void* item, uint64_t seed0, uint64_t seed1) {
    const SysFuncEntry* e = (const SysFuncEntry*)item;
    // hash the name and mix in arg_count
    uint64_t h = hashmap_hash_xxhash3_bytes(e->name, e->name_len, seed0, seed1);
    h ^= (uint64_t)(e->arg_count + 2) * 0x9E3779B97F4A7C15ULL;  // +2 to keep -1 distinct
    return h;
}

static int sys_func_compare(const void* a, const void* b, void* udata) {
    const SysFuncEntry* ea = (const SysFuncEntry*)a;
    const SysFuncEntry* eb = (const SysFuncEntry*)b;
    if (ea->arg_count != eb->arg_count) return ea->arg_count - eb->arg_count;
    if (ea->name_len != eb->name_len) return ea->name_len - eb->name_len;
    return strncmp(ea->name, eb->name, ea->name_len);
}

static uint64_t sys_func_name_hash(const void* item, uint64_t seed0, uint64_t seed1) {
    const SysFuncNameEntry* e = (const SysFuncNameEntry*)item;
    return hashmap_hash_xxhash3_bytes(e->name, e->name_len, seed0, seed1);
}

static int sys_func_name_compare(const void* a, const void* b, void* udata) {
    const SysFuncNameEntry* ea = (const SysFuncNameEntry*)a;
    const SysFuncNameEntry* eb = (const SysFuncNameEntry*)b;
    if (ea->name_len != eb->name_len) return ea->name_len - eb->name_len;
    return strncmp(ea->name, eb->name, ea->name_len);
}

static void register_sys_func_info(SysFuncInfo* info) {
    if (!info || !info->name) return;
    int name_len = (int)strlen(info->name);

    SysFuncEntry entry = {
        .name = info->name,
        .name_len = name_len,
        .arg_count = info->arg_count,
        .info = info
    };
    hashmap_set(sys_func_map, &entry);

    SysFuncNameEntry name_entry = {
        .name = info->name,
        .name_len = name_len,
        // Every overload counts, including compiler-only rows.
        .value = info->func_ptr ? info : NULL
    };
    if (hashmap_get(sys_func_name_set, &name_entry)) name_entry.value = NULL;
    hashmap_set(sys_func_name_set, &name_entry);
}

#ifndef SIMPLE_SCHEMA_PARSER
// A module declares its function's colour in the signature's leading keyword,
// as Lambda types do: `pn(...)` is a procedure (S12.1.1v2), `fn(...)` is not.
static bool jube_signature_is_proc(const char* signature) {
    if (!signature) return false;
    while (*signature == ' ' || *signature == '\t') signature++;
    return signature[0] == 'p' && signature[1] == 'n' &&
        (signature[2] == '(' || signature[2] == ' ');
}

static int jube_signature_arg_count(const char* signature) {
    if (!signature) return -1;
    const char* open = strchr(signature, '(');
    const char* close = open ? strchr(open, ')') : NULL;
    if (!open || !close || close < open) return -1;

    const char* p = open + 1;
    while (p < close && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (p >= close) return 0;

    int count = 1;
    while (p < close) {
        if (*p == ',') count++;
        p++;
    }
    return count;
}

static bool jube_type_name_matches(const char* text, const char* name) {
    size_t name_len = strlen(name);
    if (strncmp(text, name, name_len) != 0) return false;
    char next = text[name_len];
    return next == '\0' || next == ' ' || next == '\t' || next == '\n' ||
        next == '\r' || next == ',' || next == ')';
}

static TypeId jube_signature_type_id(const char* text) {
    if (!text) return LMD_TYPE_ANY;
    while (*text == ' ' || *text == '\t' || *text == '\n' || *text == '\r') text++;

    if (jube_type_name_matches(text, "null")) return LMD_TYPE_NULL;
    if (jube_type_name_matches(text, "bool")) return LMD_TYPE_BOOL;
    if (jube_type_name_matches(text, "int64")) return LMD_TYPE_INT64;
    if (jube_type_name_matches(text, "int")) return LMD_TYPE_INT;
    if (jube_type_name_matches(text, "float")) return LMD_TYPE_FLOAT;
    if (jube_type_name_matches(text, "complex")) return LMD_TYPE_COMPLEX;
    if (jube_type_name_matches(text, "string")) return LMD_TYPE_STRING;

    int module_count = jube_static_module_count();
    for (int i = 0; i < module_count; i++) {
        const JubeModuleDef* module = jube_static_module_at(i);
        if (!module || !module->types || module->type_count <= 0) continue;
        for (int j = 0; j < module->type_count; j++) {
            const JubeTypeDef* type = &module->types[j];
            if (type->name && jube_type_name_matches(text, type->name)) {
                return jube_carrier_type_id(type->carrier);
            }
        }
    }
    return LMD_TYPE_ANY;
}

static TypeId jube_signature_first_param_type_id(const char* signature) {
    if (!signature) return LMD_TYPE_ANY;
    const char* open = strchr(signature, '(');
    const char* close = open ? strchr(open, ')') : NULL;
    if (!open || !close || close < open) return LMD_TYPE_ANY;

    const char* p = open + 1;
    while (p < close && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    if (p >= close) return LMD_TYPE_ANY;

    const char* colon = p;
    while (colon < close && *colon != ':' && *colon != ',') colon++;
    if (colon >= close || *colon != ':') return LMD_TYPE_ANY;
    return jube_signature_type_id(colon + 1);
}

static Type* jube_type_from_type_id(TypeId type_id) {
    switch (type_id) {
    case LMD_TYPE_NULL: return &TYPE_NULL;
    case LMD_TYPE_BOOL: return &TYPE_BOOL;
    case LMD_TYPE_INT: return &TYPE_INT;
    case LMD_TYPE_INT64: return &TYPE_INT64;
    case LMD_TYPE_FLOAT: return &TYPE_FLOAT;
    case LMD_TYPE_COMPLEX: return &TYPE_COMPLEX;
    case LMD_TYPE_STRING: return &TYPE_STRING;
    default: return &TYPE_ANY;
    }
}

static Type* jube_signature_return_type(const char* signature) {
    if (!signature) return &TYPE_ANY;
    const char* arrow = strstr(signature, "->");
    if (!arrow) return &TYPE_ANY;
    return jube_type_from_type_id(jube_signature_type_id(arrow + 2));
}

static bool jube_extract_native_c_name(const char* native_signature, char* out, size_t out_size) {
    if (!native_signature || !out || out_size == 0) return false;
    const char* open = strchr(native_signature, '(');
    if (!open) return false;

    const char* end = open;
    while (end > native_signature && (*(end - 1) == ' ' || *(end - 1) == '\t')) end--;
    const char* start = end;
    while (start > native_signature) {
        char ch = *(start - 1);
        if ((ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') ||
            (ch >= '0' && ch <= '9') || ch == '_') {
            start--;
        } else {
            break;
        }
    }
    if (start == end) return false;

    size_t len = (size_t)(end - start);
    if (len >= out_size) len = out_size - 1;
    str_copy(out, out_size, start, len);
    return true;
}

// A signature's parameter list: the text between the first `(` and its `)`.
// Module signatures carry no nested parentheses (jube_signature_arg_count).
static bool jube_signature_params(const char* signature, const char** open,
        const char** close) {
    *open = signature ? strchr(signature, '(') : NULL;
    *close = *open ? strchr(*open, ')') : NULL;
    return *open && *close && *close > *open;
}

static bool jube_signature_effects(const char* signature, uint32_t* effects) {
    const char* open;
    const char* close;
    if (!jube_signature_params(signature, &open, &close)) return true;
    const char* marker = strrchr(close, '@');
    if (!marker) return true;
    const char* message = NULL;
    size_t size = strlen(marker);
    size_t consumed = 0;
    if (!jube_signature_is_proc(signature) ||
            !lambda_rd_parse_effect_clause(marker, size, effects, &consumed, &message)) return false;
    while (consumed < size && isspace((unsigned char)marker[consumed])) ++consumed;
    return consumed == size;
}

static const char* jube_skip_space(const char* p, const char* end) {
    while (p < end && (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')) p++;
    return p;
}

// the declared bound of a `var` position (S9.1.3v4); NULL accepts any value.
static Type* jube_var_bound(const char* text, const char* end) {
    text = jube_skip_space(text, end);
    if (text >= end || jube_type_name_matches(text, "any")) return NULL;
    if (jube_type_name_matches(text, "map")) return &TYPE_MAP;
    if (jube_type_name_matches(text, "array")) return (Type*)&TYPE_ARRAY;
    Type* scalar = jube_type_from_type_id(jube_signature_type_id(text));
    return scalar == &TYPE_ANY ? NULL : scalar;
}

// D7.6.3: a module procedure names each `var` position in its Lambda signature
// (`pn(var layer: map, ...)`) and takes the home address at the same position
// of its native signature (`Item* layer`). Any other spelling is refused, so a
// write can never be lost to value semantics.
static bool jube_signature_var_params(const JubeFuncDef* fn, int arg_count,
        uint32_t* mask, Type** bounds) {
    *mask = 0;
    const char *open, *close;
    if (!jube_signature_params(fn->signature, &open, &close)) return true;
    const char* p = open + 1;
    for (int index = 0; p < close; index++) {
        const char* end = p;
        while (end < close && *end != ',') end++;
        const char* text = jube_skip_space(p, end);
        if (end - text > 4 && strncmp(text, "var", 3) == 0 &&
                (text[3] == ' ' || text[3] == '\t')) {
            if (index >= 32 || index >= LAMBDA_MAX_FUNCTION_ARGS) return false;
            *mask |= 1u << index;
            const char* colon = text;
            while (colon < end && *colon != ':') colon++;
            bounds[index] = colon < end ? jube_var_bound(colon + 1, end) : NULL;
        }
        p = end < close ? end + 1 : close;
    }
    if (!*mask) return true;
    // T0 dispatches at most five arguments; MIR classifies the first eight. A
    // `var` position writes, so it cannot be declared read-only (D7.6.5).
    if (!jube_signature_is_proc(fn->signature) || (fn->flags & (JUBE_FN_VARARGS | JUBE_FN_READS_ARGS)) ||
            arg_count < 0 || arg_count > 5 || !fn->native_func) return false;
    if (!jube_signature_params(fn->native_signature, &open, &close)) return false;
    p = open + 1;
    for (int index = 0; p < close; index++) {
        const char* end = p;
        while (end < close && *end != ',') end++;
        const char* text = jube_skip_space(p, end);
        bool home = end - text > 4 && strncmp(text, "Item", 4) == 0 &&
            *jube_skip_space(text + 4, end) == '*';
        if (home != ((*mask & (1u << index)) != 0)) return false;
        p = end < close ? end + 1 : close;
    }
    return true;
}

static int jube_count_module_functions(void) {
    jube_register_builtin_modules();

    int count = 0;
    int module_count = jube_static_module_count();
    for (int i = 0; i < module_count; i++) {
        const JubeModuleDef* module = jube_static_module_at(i);
        if (!module || !module->functions || module->function_count <= 0) continue;
        count += module->function_count;
    }
    return count;
}

static void register_jube_sys_funcs(void) {
    if (jube_sys_func_records) return;

    int total = jube_count_module_functions();
    if (total <= 0) return;

    jube_sys_func_records = (JubeSysFuncRecord*)calloc((size_t)total, sizeof(JubeSysFuncRecord));
    if (!jube_sys_func_records) {
        log_error("JUBE_AST: failed to allocate %d descriptor sys-func records", total);
        return;
    }

    int out = 0;
    int module_count = jube_static_module_count();
    for (int i = 0; i < module_count; i++) {
        const JubeModuleDef* module = jube_static_module_at(i);
        if (!module || !module->name || !module->functions || module->function_count <= 0) continue;
        for (int j = 0; j < module->function_count; j++) {
            const JubeFuncDef* fn = &module->functions[j];
            if (!fn->name || (!fn->native_func && !fn->func)) continue;

            JubeSysFuncRecord* record = &jube_sys_func_records[out++];
            snprintf(record->name, sizeof(record->name), "%s_%s", module->name, fn->name);
            if (!jube_extract_native_c_name(fn->native_signature,
                    record->c_func_name, sizeof(record->c_func_name))) {
                snprintf(record->c_func_name, sizeof(record->c_func_name), "%s", record->name);
            }

            record->info.fn = SYSFUNC_JUBE_MODULE;
            record->info.name = record->name;
            record->info.arg_count = jube_signature_arg_count(fn->signature);
            record->info.return_type = jube_signature_return_type(fn->signature);
            record->info.is_proc = jube_signature_is_proc(fn->signature);
            record->info.is_overloaded = false;
            record->info.is_method_eligible = (fn->flags & JUBE_FN_METHOD_ELIGIBLE) != 0;
            record->info.reads_args = (fn->flags & JUBE_FN_READS_ARGS) != 0;
            record->info.first_param_type = jube_signature_first_param_type_id(fn->signature);
            record->info.can_raise = false;
            record->info.c_ret_type = C_RET_ITEM;
            record->info.c_arg_descs = NULL;
            record->info.c_func_name = record->c_func_name;
            record->info.func_ptr = fn->native_func ? fn->native_func : fn->func;
            record->info.native_c_name = NULL;
            record->info.native_func_ptr = NULL;
            record->info.native_returns_float = false;
            record->info.native_arg_count = 0;
            record->info.success_type = record->info.return_type;
            record->info.may_return_error = false;
            if (!jube_signature_effects(fn->signature, &record->info.declared_effects)) {
                log_error("JUBE_AST: %s: invalid procedure effect clause", record->name);
                memset(record, 0, sizeof(*record));
                out--;
                continue;
            }
            if (!jube_signature_var_params(fn, record->info.arg_count,
                    &record->info.var_mask, record->var_bounds)) {
                // D7.6.3: fail closed. An fn, a variadic entry or a value-typed
                // native slot cannot carry a `var` position.
                log_error("JUBE_AST: %s: a `var` position needs a pn signature and an Item* native slot",
                    record->name);
                memset(record, 0, sizeof(*record));
                out--;
                continue;
            }
            record->info.var_bounds = record->info.var_mask ? record->var_bounds : NULL;

            // Descriptor functions are registered as module-prefixed sys funcs
            // so legacy MIR call lowering sees the same metadata shape.
            register_sys_func_info(&record->info);
        }
    }
    jube_sys_func_record_count = out;
}
#endif

static void init_sys_func_maps_once() {
    const size_t count = (size_t)sys_func_def_count;

    struct hashmap* func_map = hashmap_new(sizeof(SysFuncEntry), count * 2,
        0, 0, sys_func_hash, sys_func_compare, NULL, NULL);
    struct hashmap* name_set = hashmap_new(sizeof(SysFuncNameEntry), count * 2,
        0, 0, sys_func_name_hash, sys_func_name_compare, NULL, NULL);
    if (!func_map || !name_set) {
        hashmap_free(func_map);
        hashmap_free(name_set);
        log_error("JUBE_AST: failed to initialize system-function maps");
        return;
    }
    sys_func_map = func_map;
    sys_func_name_set = name_set;

    for (size_t i = 0; i < count; i++) {
        register_sys_func_info(&sys_func_defs[i]);
    }

    int dynamic_count = 0;
#ifndef SIMPLE_SCHEMA_PARSER
    register_jube_sys_funcs();
    dynamic_count = jube_sys_func_record_count;
#endif

    // Release logging strips log_info arguments, so keep this counter observed under -Werror.
    (void)dynamic_count;
    log_info("sys_func maps initialized: %zu static entries, %d Jube entries, %zu unique names",
             count, dynamic_count, hashmap_count(sys_func_name_set));
}

static void init_sys_func_maps() {
#ifndef LAMBDA_NO_TASKS
    uv_once(&sys_func_maps_once, init_sys_func_maps_once);
#else
    // synchronous profiles have no concurrent AST workers.
    if (!sys_func_maps_initialized) {
        init_sys_func_maps_once();
        sys_func_maps_initialized = true;
    }
#endif
}

extern "C" const SysFuncInfo* find_dynamic_sys_func_info(const char* c_func_name) {
    if (!c_func_name) return NULL;
    init_sys_func_maps();
#ifndef SIMPLE_SCHEMA_PARSER
    for (int i = 0; i < jube_sys_func_record_count; i++) {
        SysFuncInfo* info = &jube_sys_func_records[i].info;
        if (info->c_func_name && strcmp(info->c_func_name, c_func_name) == 0) {
            return info;
        }
    }
#endif
    return NULL;
}

extern "C" fn_ptr find_dynamic_sys_func_import(const char* c_func_name) {
    const SysFuncInfo* info = find_dynamic_sys_func_info(c_func_name);
    return info ? info->func_ptr : NULL;
}

// Check if a name matches any system function (regardless of arg count)
// Returns true if the name is reserved for system functions
bool is_sys_func_name(const char* name, int name_len) {
    init_sys_func_maps();
    SysFuncNameEntry key = { .name = name, .name_len = name_len, .value = NULL };
    return hashmap_get(sys_func_name_set, &key) != NULL;
}

SysFuncInfo* get_sys_func_info(StrView* name, int arg_count) {
    init_sys_func_maps();

    SysFuncEntry key = {
        .name = name->str,
        .name_len = (int)name->length,
        .arg_count = arg_count,
        .info = NULL
    };
    const SysFuncEntry* found = (const SysFuncEntry*)hashmap_get(sys_func_map, &key);
    if (found) {
        return found->info;
    }

    // fallback: match variadic functions (arg_count == -1)
    key.arg_count = -1;
    found = (const SysFuncEntry*)hashmap_get(sys_func_map, &key);
    if (found) {
        return found->info;
    }

    return NULL;
}

static SysFuncInfo* get_unambiguous_sys_func_value(StrView* name) {
    init_sys_func_maps();
    if (!sys_func_name_set) return NULL;
    SysFuncNameEntry key = { .name = name->str, .name_len = (int)name->length,
        .value = NULL };
    const SysFuncNameEntry* found =
        (const SysFuncNameEntry*)hashmap_get(sys_func_name_set, &key);
    return found ? found->value : NULL;
}

// Look up a system function for method-style call: obj.method(args)
// This searches for a sys func where arg_count includes the object (+1)
// and validates that the function is method-eligible and type-compatible
SysFuncInfo* get_sys_func_for_method(StrView* method_name, int method_arg_count, TypeId obj_type_id) {
    init_sys_func_maps();

    // method_arg_count is the count of arguments in parentheses (not including obj)
    // sys func arg_count includes the object, so we add 1
    int total_arg_count = method_arg_count + 1;

    SysFuncEntry key = {
        .name = method_name->str,
        .name_len = (int)method_name->length,
        .arg_count = total_arg_count,
        .info = NULL
    };
    const SysFuncEntry* found = (const SysFuncEntry*)hashmap_get(sys_func_map, &key);
    if (!found) {
        return NULL;
    }

    SysFuncInfo* info = found->info;

    // Check if this function is method-eligible
    if (!info->is_method_eligible) {
        return NULL;
    }

    // Check type compatibility with first parameter
    if (info->first_param_type != LMD_TYPE_ANY && obj_type_id != LMD_TYPE_ANY) {
        if (info->first_param_type != obj_type_id) {
            bool type_compatible = false;
            if (!type_compatible) {
                return NULL;
            }
        }
    }

    return info;
}


Type* unwrap_simple_type_type(Type* type) {
    // Same walk as the header's: under `type_id == LMD_TYPE_TYPE`, the only
    // compact globals are the four meta-types, so the full
    // is_global_simple_type chain (~35 compares per step) bought nothing and
    // was ~8% of T0 time on typed loops.
    return type_field_unwrap_simple_decl(type);
}

static bool type_is_sized_integer(Type* type) {
    type = unwrap_simple_type_type(type);
    if (!type) return false;
    if (type->type_id == LMD_TYPE_UINT64) return true;
    if (type->type_id != LMD_TYPE_NUM_SIZED) return false;
    NumSizedType st = type_num_sized_kind(type);
    return st != NUM_FLOAT16 && st != NUM_FLOAT32;
}

static bool typed_array_element_compatible(Type* arg_elem, Type* expected_elem) {
    arg_elem = unwrap_simple_type_type(arg_elem);
    expected_elem = unwrap_simple_type_type(expected_elem);
    if (!arg_elem || !expected_elem) return true;

    TypeId arg_tid = arg_elem->type_id;
    if (arg_tid == LMD_TYPE_ANY || arg_tid == LMD_TYPE_TYPE) return true;
    LambdaNumericKind expected_numeric = lambda_numeric_kind_from_type(expected_elem);
    if (lambda_numeric_is_sized(expected_numeric)) {
        // A sized array annotation is an explicit destination conversion boundary,
        // just like an annotated scalar slot; its store performs the lane conversion.
        return lambda_numeric_kind_from_type(arg_elem) != LAMBDA_NUM_INVALID ||
               arg_tid == LMD_TYPE_BOOL;
    }
    switch (expected_elem->type_id) {
    case LMD_TYPE_INT:
        return is_integer_type_id(arg_tid) ||
               arg_tid == LMD_TYPE_BOOL || type_is_sized_integer(arg_elem);
    case LMD_TYPE_FLOAT:
        // Complex has no scalar float representation; accepting it here would
        // let a typed float array silently discard the imaginary component.
        return (arg_tid != LMD_TYPE_COMPLEX && is_numeric_type_id(arg_tid)) ||
               arg_tid == LMD_TYPE_BOOL;
    case LMD_TYPE_INT64:
    case LMD_TYPE_UINT64:
        return is_integer_type_id(arg_tid) ||
               arg_tid == LMD_TYPE_UINT64 || arg_tid == LMD_TYPE_BOOL ||
               type_is_sized_integer(arg_elem);
    default:
        // Named maps, nested arrays, and pointer-lane scalars are checked by
        // the same structural relation as a normal declared boundary. The
        // numeric cases above remain explicit because their admission may
        // convert carriers rather than merely compare contracts (D4.1.1).
        return lambda_type_contract_semantically_compatible(arg_elem,
            expected_elem);
    }
}

static bool ast_is_numeric_literal_syntax(AstNode* node) {
    while (node && node->node_type == AST_NODE_PRIMARY) {
        AstPrimaryNode* primary = (AstPrimaryNode*)node;
        if (!primary->expr) {
            return node->type && node->type->is_literal &&
                lambda_numeric_kind_from_type(node->type) != LAMBDA_NUM_INVALID;
        }
        // Identifier types can carry constant/literal metadata from their binding,
        // but the source expression itself is not a literal-zero diagnostic site.
        if (primary->expr->node_type == AST_NODE_IDENT) return false;
        node = primary->expr;
    }
    if (node && node->node_type == AST_NODE_UNARY) {
        AstUnaryNode* unary = (AstUnaryNode*)node;
        if (unary->op == OPERATOR_NEG || unary->op == OPERATOR_POS) {
            return ast_is_numeric_literal_syntax(unary->operand);
        }
    }
    return false;
}

static bool typed_array_annotation_compatible(Type* arg_type, Type* param_type) {
    arg_type = unwrap_simple_type_type(arg_type);
    param_type = unwrap_simple_type_type(param_type);
    if (!arg_type || !param_type) return false;

    LambdaArrayContractInfo expected_info = {};
    if (!lambda_array_contract_info(param_type, &expected_info)) return false;
    Type* expected_elem = expected_info.immediate_element;

    if (arg_type->type_id == LMD_TYPE_ARRAY_NUM) return true;
    if (arg_type->type_id != LMD_TYPE_ARRAY) return false;

    TypeArray* arr_type = (TypeArray*)arg_type;
    if (!arr_type->nested) return arr_type->length == 0;
    return typed_array_element_compatible(arr_type->nested, expected_elem);
}

static Type* typed_array_expected_element(Type* param_type) {
    LambdaArrayContractInfo info = {};
    return lambda_array_contract_info(param_type, &info)
        ? info.immediate_element : NULL;
}

static bool typed_array_argument_compatible(AstNode* arg, Type* param_type) {
    if (!arg || !arg->type) return true;

    Type* expected_elem = typed_array_expected_element(param_type);
    if (!expected_elem) return false;

    Type* arg_type = unwrap_simple_type_type(arg->type);
    if (!arg_type) return true;
    if (arg_type->type_id == LMD_TYPE_ARRAY_NUM) return true;
    if (arg_type->type_id != LMD_TYPE_ARRAY) return false;

    TypeArray* arr_type = (TypeArray*)arg_type;
    if (arr_type->nested) {
        return typed_array_element_compatible(arr_type->nested, expected_elem);
    }

    if (arg->node_type != AST_NODE_ARRAY) {
        return true;
    }

    AstNode* item = ((AstArrayNode*)arg)->item;
    while (item) {
        if (item->node_type != AST_NODE_VARIABLE_DECLARATOR &&
            item->type && item->type->type_id != LMD_TYPE_ANY &&
            !typed_array_element_compatible(item->type, expected_elem)) {
            return false;
        }
        item = item->next;
    }
    return true;
}

bool is_global_simple_type(const Type* type) {
    if (!type) return false;
    // The tag narrows the identity test to singletons with this header.
    switch (type->type_id) {
    case LMD_TYPE_TYPE: return type_is_global_meta_type(type);
    case LMD_TYPE_NULL: return type == &TYPE_NULL;
    case LMD_TYPE_BOOL: return type == &TYPE_BOOL;
    case LMD_TYPE_INT: return type == &TYPE_INT;
    case LMD_TYPE_INT64: return type == &TYPE_INT64;
    case LMD_TYPE_FLOAT: return type == &TYPE_FLOAT;
    case LMD_TYPE_COMPLEX: return type == &TYPE_COMPLEX;
    case LMD_TYPE_DECIMAL: return type == &TYPE_DECIMAL || type == &TYPE_INTEGER_VALUE;
    case LMD_TYPE_STRING: return type == &TYPE_STRING;
    case LMD_TYPE_SYMBOL: return type == &TYPE_SYMBOL;
    case LMD_TYPE_DTIME: return type == &TYPE_DTIME || type == &TYPE_DATE || type == &TYPE_TIME;
    case LMD_TYPE_BINARY: return type == &TYPE_BINARY;
    case LMD_TYPE_RANGE: return type == &TYPE_RANGE;
    case LMD_TYPE_ARRAY: return type == &TYPE_LIST || type == &TYPE_ARRAY;
    case LMD_TYPE_MAP: return type == &TYPE_MAP || type == &TYPE_OBJECT;
    case LMD_TYPE_ELEMENT: return type == &TYPE_ELMT;
    case LMD_TYPE_FUNC: return type == &TYPE_FUNC;
    case LMD_TYPE_ANY: return type == &TYPE_ANY || type == &TYPE_ANY_NO_ERROR ||
        type == &TYPE_ANY_NO_NULL || type == &TYPE_ANY_NO_ERROR_OR_NULL;
    case LMD_TYPE_ERROR: return type == &TYPE_ERROR;
    case LMD_TYPE_NUM_SIZED: return type == &TYPE_I8 || type == &TYPE_I16 ||
        type == &TYPE_I32 || type == &TYPE_U8 || type == &TYPE_U16 || type == &TYPE_U32 ||
        type == &TYPE_F16 || type == &TYPE_F32;
    case LMD_TYPE_UINT64: return type == &TYPE_UINT64;
    default: return type == &TYPE_ARRAY; // initialized with the other runtime types
    }
}

static inline void set_param_contract(TypeParam* parameter, Type* contract,
        bool is_explicit) {
    parameter->contract_type = contract;
    parameter->has_explicit_contract = is_explicit;
}

static Type* parameter_contract_for_declared(Transpiler* tp, Type* declared,
        bool optional, AstNode* default_value) {
    if (optional && !default_value) {
        // An omitted typed optional is the language-level null value. Keep the
        // scalar payload for the native lane, but publish the nullable contract
        // so ABI padding decodes null instead of silently becoming zero (D2.4.1).
        return lambda_type_nullable_normalized(tp->pool, declared);
    }
    return declared;
}

static inline Type* parameter_boundary_type(TypeParam* parameter) {
    if (!parameter) return &TYPE_ANY;
    // TypeParam repurposes `kind` for the ABI, so its compact prefix loses a
    // sized numeric discriminator such as i32. Boundary checks must use the
    // retained source contract rather than treating every sized type alike.
    if (parameter->contract_type) return parameter->contract_type;
    return parameter->full_type ? parameter->full_type : (Type*)parameter;
}

static inline void set_function_return_contract(TypeFunc* function, Type* contract,
        bool is_explicit) {
    function->return_contract = contract;
    function->has_explicit_return_contract = is_explicit;
}

static Type* function_success_result_type(TypeFunc* function) {
    if (!function) return &TYPE_ANY;
    // A written result annotation is the caller-visible success domain. An
    // unannotated function can retain its narrower inferred body result.
    if (function->has_explicit_return_contract && function->returned) {
        return function->returned;
    }
    return function->inferred_return ? function->inferred_return :
        function->returned ? function->returned : &TYPE_ANY;
}

static Type* function_call_result_type(Transpiler* tp, TypeFunc* function) {
    Type* success = function_success_result_type(function);
    if (!function || (!function->can_raise && !function->may_return_error)) {
        return success;
    }
    Type* error = function->error_type ? function->error_type : &TYPE_ERROR;
    return lambda_type_union_normalized(tp->pool, success, error);
}


static Type* known_array_element_type(Type* type);
static bool is_magnitude_numeric_type(TypeId type_id);

static AstNode* sys_func_argument_at(AstNode* arguments, AstNode* injected_argument,
        int index) {
    if (injected_argument) {
        if (index == 0) return injected_argument;
        index--;
    }
    for (AstNode* argument = arguments; argument; argument = argument->next) {
        if (index-- == 0) return argument;
    }
    return NULL;
}

static Type* sys_func_result_type_without_literal(Transpiler* tp, Type* type) {
    if (!type || type->type_id == LMD_TYPE_ANY) return NULL;
    if (type->is_literal || type->is_const) {
        return alloc_type(tp->pool, type->type_id, sizeof(Type));
    }
    return type;
}

static Type* sys_func_collection_result_type(Transpiler* tp, Type* source,
        bool preserve_binary, bool preserve_null) {
    bool source_nullable = false;
    Type* source_base = lambda_type_nullable_lane_base(source, &source_nullable);
    Type* result = sys_func_result_type_without_literal(tp, source_base);
    if (!result) return NULL;
    if (result->type_id == LMD_TYPE_ARRAY ||
            result->type_id == LMD_TYPE_ARRAY_NUM ||
            result->type_id == LMD_TYPE_STRING ||
            result->type_id == LMD_TYPE_SYMBOL ||
            (preserve_binary && result->type_id == LMD_TYPE_BINARY) ||
            (preserve_null && result->type_id == LMD_TYPE_NULL)) {
        // slice(null, ...) is null, so a nullable source keeps that absence
        // in the result instead of falling through to the generic array type.
        return preserve_null && source_nullable
            ? lambda_type_nullable_normalized(tp->pool, result) : result;
    }
    // Range transforms materialize an array; retaining range here would make
    // downstream calls infer a lazy carrier the runtime no longer returns.
    return (Type*)&TYPE_ARRAY;
}

static Type* sys_func_array_of_argument_type(Transpiler* tp, Type* element) {
    if (!element) return NULL;
    TypeArray* out = (TypeArray*)alloc_type(tp->pool, LMD_TYPE_ARRAY,
        sizeof(TypeArray));
    out->nested = element;
    out->type_index = -1;
    return (Type*)out;
}

static AstNode* ast_literal_map_field(AstNode* node, const char* name) {
    node = ast_unwrap_primary(node);
    if (!node || node->node_type != AST_NODE_MAP) return nullptr;
    for (AstNode* item = ((AstMapNode*)node)->item; item; item = item->next) {
        if (item->node_type != AST_NODE_KEY_EXPR) continue;
        AstNamedNode* named = (AstNamedNode*)item;
        if (named->name && named->name->len == strlen(name) &&
                memcmp(named->name->chars, name, named->name->len) == 0)
            return named->as;
    }
    return nullptr;
}


bool ast_static_literal_item(Transpiler* tp, AstNode* node, Item* out);

static Type* sys_func_success_shape_type(Transpiler* tp, SysFuncInfo* info,
        AstNode* arguments, AstNode* injected_argument) {
    Type* success = info && info->success_type ? info->success_type :
        info ? info->return_type : NULL;
    if (!info) return success ? success : &TYPE_ANY;

    if (info->result_kind == SYS_RESULT_FORMAT) {
        AstNode* source = sys_func_argument_at(arguments, injected_argument, 0);
        AstNode* selector = sys_func_argument_at(arguments, injected_argument, 1);
        Item literal = ItemNull;
        // datetime uses its second argument as a pattern even when it says "glb".
        if (source && source->type && source->type->type_id == LMD_TYPE_DTIME) return &TYPE_STRING;
        AstNode* map = selector ? ast_unwrap_primary(selector) : nullptr;
        if (map && map->node_type == AST_NODE_MAP) {
            bool fixed_keys = true; unsigned type_keys = 0;
            for (AstNode* item = ((AstMapNode*)map)->item; item; item = item->next) {
                if (item->node_type != AST_NODE_KEY_EXPR || !((AstNamedNode*)item)->name) {
                    fixed_keys = false; break;
                }
                auto* name = ((AstNamedNode*)item)->name;
                if (name->len == 4 && !memcmp(name->chars, "type", 4)) type_keys++;
            }
            if (fixed_keys && type_keys == 0) return &TYPE_STRING;
            if (fixed_keys && type_keys == 1) selector = ast_literal_map_field(map, "type");
        }
        if (selector && ast_static_literal_item(tp, selector, &literal)) {
            if (get_type_id(literal) == LMD_TYPE_NULL) return &TYPE_STRING;
            if (is_text_type_id(get_type_id(literal))) {
                bool binary = (literal.get_len() == 3 && !memcmp(literal.get_chars(), "glb", 3)) ||
                              (literal.get_len() == 4 && (!memcmp(literal.get_chars(), "usdz", 4) ||
                               !memcmp(literal.get_chars(), "usdc", 4)));
                if (!binary) return &TYPE_STRING;
                if (source && source->type && source->type->type_id == LMD_TYPE_ELEMENT) return &TYPE_BINARY;
            }
        }
        return lambda_type_union_normalized(tp->pool, &TYPE_STRING, &TYPE_BINARY);
    }

    // Search and ordinal operations have one optional scalar result: a valid
    // non-negative integer or no value. Their former -1 sentinel made the
    // public type look total and prevented Lambda's `value or default` idiom.
    if (sysfunc_returns_optional_int(info) || info->result_kind == SYS_RESULT_OPTIONAL) {
        return lambda_type_nullable_normalized(tp->pool,
            success ? success : (Type*)&TYPE_INT);
    }

    AstNode* selected_argument = sys_func_argument_at(arguments, injected_argument,
        info->result_arg_index);
    if (!selected_argument || !selected_argument->type) {
        return success ? success : &TYPE_ANY;
    }

    // Relational rows instantiate a declared result pattern from one selected
    // call argument. The registry owns the relation, so adding a third shape
    // cannot grow another SYSFUNC-specific inference switch (S11.4.9).
    Type* source = selected_argument->type;
    switch (info->result_kind) {
    case SYS_RESULT_SAME_AS_ARGUMENT:
        // A proven concrete argument keeps its carrier through the operation;
        // an open argument leaves the registry's declared type in force.
        // Literal-ness must NOT ride along: `slice("hello", 2)` is not the
        // literal `"hello"`, and handing back the literal type let consumers
        // treat the runtime result as a compile-time constant (observed as a
        // raw String* printed as a number, and `inf`, in slice_two_arg).
        if (Type* result = sys_func_result_type_without_literal(tp, source)) {
            return result;
        }
        break;
    case SYS_RESULT_ARGUMENT_NUMERIC:
        if (lambda_numeric_kind_from_type(source) != LAMBDA_NUM_INVALID) return source;
        break;
    case SYS_RESULT_TEXT_SAME_AS_ARGUMENT:
        if (info->invalid_returns_null) {
            bool nullable = false;
            Type* base = lambda_type_nullable_lane_base(source, &nullable);
            if (base && (base->type_id == LMD_TYPE_STRING || base->type_id == LMD_TYPE_SYMBOL)) {
                Type* result = sys_func_result_type_without_literal(tp, base);
                return nullable ? lambda_type_nullable_normalized(tp->pool, result) : result;
            }
            if (source->type_id == LMD_TYPE_NULL) return &TYPE_NULL;
            return lambda_type_union_normalized(tp->pool, &TYPE_STRING, &TYPE_SYMBOL);
        }
        if (source->type_id == LMD_TYPE_STRING || source->type_id == LMD_TYPE_SYMBOL) {
            return sys_func_result_type_without_literal(tp, source);
        }
        break;
    case SYS_RESULT_TEXT_SPLIT:
        // fn_split/fn_split3 build String parts on their text and null-source
        // paths. ArrayNum and open sources retain the generic array contract.
        if (AstNode* separator = sys_func_argument_at(arguments, injected_argument, 1);
                separator && separator->type && sysfunc_text_split_element_type_for_args(
                    info, source->type_id, separator->type->type_id) == LMD_TYPE_STRING) {
            TypeArray* out = (TypeArray*)alloc_type(tp->pool, LMD_TYPE_ARRAY,
                sizeof(TypeArray));
            out->nested = &TYPE_STRING;
            out->type_index = -1;
            return (Type*)out;
        }
        break;
    case SYS_RESULT_REAL_TO_FLOAT:
    case SYS_RESULT_REAL_TO_INT: {
        // Complex and vector arguments keep the row's open type: these builtins
        // are polymorphic and return the argument's own shape for them, and a
        // null argument makes the result null (S7.10.5v3). Every argument
        // decides, not only the selected one: `math.atan2(1, null)` is null.
        bool real = true;
        for (int i = 0; real; i++) {
            AstNode* argument = sys_func_argument_at(arguments, injected_argument, i);
            if (!argument) break;
            real = argument->type && argument->type->type_id != LMD_TYPE_COMPLEX &&
                is_magnitude_numeric_type(argument->type->type_id);
        }
        if (real) return info->result_kind == SYS_RESULT_REAL_TO_INT ? &TYPE_INT : &TYPE_FLOAT;
        break;
    }
    case SYS_RESULT_ELEM_OF_ARGUMENT: {
        // min/max select an element only when the elements are numeric (a
        // null element selects null): any other element makes the native
        // operation fail, so the relation is unproven and the row's open
        // result stands (D4.3.4). `min` of a `string?[]` was typed `string?`
        // and the JIT read the error Item back as a string pointer.
        Type* elem = known_array_element_type(source);
        bool nullable = false;
        Type* payload = elem ? lambda_type_nullable_lane_base(elem, &nullable) : NULL;
        if (elem && elem != source && elem->type_id != LMD_TYPE_ANY && payload &&
                (payload == &TYPE_NUMBER ||
                 lambda_numeric_kind_from_type(payload) != LAMBDA_NUM_INVALID)) return elem;
        break;
    }
    case SYS_RESULT_ARRAY_OF_ARGUMENT_ELEM: {
        Type* elem = known_array_element_type(source);
        if (elem && elem->type_id != LMD_TYPE_ANY) {
            return sys_func_array_of_argument_type(tp, elem);
        }
        break;
    }
    case SYS_RESULT_ARRAY_OF_ARGUMENT:
        // An open source cannot instantiate a concrete `T[]` relation; keep
        // the row's open result as required by S11.4.9. A list argument is
        // spliced, not wrapped (`fill(2, (1, 2))` is `[1, 2, 1, 2]`,
        // S2.5.7v2), so an argument that may be a list leaves the item type,
        // and with it the result, open.
        if (source->type_id != LMD_TYPE_ANY && !lambda_type_may_hold_list(source)) {
            if (Type* result = sys_func_array_of_argument_type(tp, source)) return result;
        }
        if (lambda_type_may_hold_list(source)) return set_type_any(tp, ANY_LIST);
        break;
    case SYS_RESULT_COLLECTION_TRANSFORM_ARGUMENT:
    case SYS_RESULT_SLICE_OF_ARGUMENT: {
        // S2.5.7v2: a function over a list returns an array, so a selection
        // that drops items keeps the source's collection type, never an item
        bool slice = info->result_kind == SYS_RESULT_SLICE_OF_ARGUMENT;
        if (Type* result = sys_func_collection_result_type(tp, source,
                slice || info->invalid_returns_null, slice || info->invalid_returns_null)) {
            return result;
        }
        break;
    }
    case SYS_RESULT_FIXED:
    default:
        break;
    }
    return success ? success : &TYPE_ANY;
}

static bool sys_query_call_cannot_return_null(Transpiler* tp, SysFuncInfo* info,
    AstNode* arguments, AstNode* injected_argument);

static Type* sys_func_success_result_type(Transpiler* tp, SysFuncInfo* info,
        AstNode* arguments, AstNode* injected_argument) {
    Type* success = sys_func_success_shape_type(tp, info, arguments, injected_argument);
    if (info && info->invalid_returns_null && success == &TYPE_ANY) success = &TYPE_ANY_NO_ERROR;
    // S7.10.7: invalid inputs add absence, while proven valid calls stay precise.
    return info && info->invalid_returns_null &&
        !sys_query_call_cannot_return_null(tp, info, arguments, injected_argument)
        ? lambda_type_nullable_normalized(tp->pool, success) : success;
}

static Type* sys_func_call_result_type(Transpiler* tp, SysFuncInfo* info,
        bool may_return_error, AstNode* arguments, AstNode* injected_argument) {
    if (!info) return set_type_any(tp, ANY_ERROR_RECOVERY);
    Type* success = sys_func_success_result_type(tp, info, arguments, injected_argument);
    // A row with no precise success type is the TIG4 gap, not a property of
    // the call site — census it here so IP2's row sweep has a metric.
    if (success == &TYPE_ANY) set_type_any(tp, ANY_SYSFUNC_ROW);
    return may_return_error
        ? lambda_type_union_normalized(tp->pool, success, &TYPE_ERROR) : success;
}

static bool sys_conversion_literal_is_error_free(Transpiler* tp, SysFuncInfo* info,
        AstNode* first_arg);

static bool sys_conversion_has_error_free_numeric_input(Type* type) {
    // Keep this proof deliberately narrower than the abstract `number` type:
    // it mirrors the concrete fn_int/fn_float/fn_decimal switch arms that never
    // reject a value. A union/error or a broad numeric abstraction retains the
    // registry effect and therefore its checked Item result lane.
    if (!type || lambda_type_accepts_error(type) || lambda_type_accepts_null(type)) return false;
    switch (type->type_id) {
    case LMD_TYPE_INT:
    case LMD_TYPE_INT64:
    case LMD_TYPE_UINT64:
    case LMD_TYPE_FLOAT:
    case LMD_TYPE_NUM_SIZED:
        return true;
    default:
        return false;
    }
}

static bool sys_split_text_call_cannot_return_null(Transpiler* tp, AstNode* arguments,
        AstNode* injected_argument) {
    AstNode* source = sys_func_argument_at(arguments, injected_argument, 0);
    AstNode* separator = sys_func_argument_at(arguments, injected_argument, 1);
    AstNode* keep = sys_func_argument_at(arguments, injected_argument, 2);
    if (!source || !separator || !source->type || !separator->type ||
            lambda_type_accepts_error(source->type) ||
            lambda_type_accepts_error(separator->type) ||
            (keep && (!keep->type || lambda_type_accepts_error(keep->type)))) {
        return false;
    }
    if (keep && keep->type->type_id != LMD_TYPE_BOOL &&
            keep->type->type_id != LMD_TYPE_NULL) return false;
    // An empty source still needs a valid selector (S7.10.7).
    if (source->type->type_id != LMD_TYPE_NULL && !is_text_type_id(source->type->type_id)) return false;
    if (keep && separator->type->type_id == LMD_TYPE_NULL &&
            keep->type->type_id != LMD_TYPE_NULL) {
        Item value;
        if (!ast_static_literal_item(tp, keep, &value) ||
                get_type_id(value) != LMD_TYPE_BOOL || it2b(value)) return false;
    }
    return separator->type->type_id == LMD_TYPE_NULL ||
        is_text_type_id(separator->type->type_id);
}

// Operand proofs for the `bool` rows below (any/all/is_view/contains/
// starts_with/ends_with), whose functions return an error for an error
// operand or one outside their domain (S7.9.3). Each proof must be exact: a
// call proven total publishes a native bool lane, which cannot hold an error.
static bool sys_operand_excludes_error(AstNode* operand) {
    return operand && operand->type && !lambda_type_accepts_error(operand->type);
}

// The payload of a clean operand; a nullable `T?` answers as T, since every
// row here handles null. NULL when unproven or a wider union.
static Type* sys_clean_operand_base(AstNode* operand) {
    if (!sys_operand_excludes_error(operand)) return NULL;
    bool nullable = false;
    return lambda_type_nullable_lane_base(operand->type, &nullable);
}

// Null, a string, or (when `symbol_ok`) a symbol: never the BOOL_ERROR branch
// of starts_with/ends_with (either text kind) or string contains (strings).
static bool sys_operand_is_clean_text_or_null(AstNode* operand, bool symbol_ok) {
    Type* base = sys_clean_operand_base(operand);
    if (!base) return false;
    TypeId type_id = base->type_id;
    return type_id == LMD_TYPE_NULL || type_id == LMD_TYPE_STRING ||
        (symbol_ok && type_id == LMD_TYPE_SYMBOL);
}

// A materialized sequence: a bracket literal or comprehension (a fresh
// array), an ArrayNum, or a lane-typed array contract. A plain `array` is no
// proof -- a virtual sequence (VARRAY) shares its public type, and
// vector_length and fn_contains reject it.
static bool sys_operand_is_materialized_sequence(AstNode* operand) {
    AstNode* root = ast_unwrap_primary(operand);
    if (root && root->node_type == AST_NODE_ARRAY) return true;
    Type* base = sys_clean_operand_base(operand);
    if (!base) return false;
    if (base->type_id == LMD_TYPE_ARRAY_NUM) return true;
    LambdaArrayContractInfo info = {};
    return lambda_array_contract_info(base, &info) && info.has_leaf_lane;
}

static bool sys_operand_base_is(AstNode* operand, TypeId type_id) {
    Type* base = sys_clean_operand_base(operand);
    return base && base->type_id == type_id;
}

static bool ast_constant_integer_value(Transpiler* tp, AstNode* node, int64_t* out);

// Every argument from `first` on is a constant integer. An `int` variable is no
// such proof: the domain includes inf and nan (S4.1.1), which offsets reject.
static bool sys_trailing_args_are_constant_ints(Transpiler* tp, AstNode* arguments,
        AstNode* injected_argument, int first) {
    for (int index = first; ; index++) {
        AstNode* arg = sys_func_argument_at(arguments, injected_argument, index);
        if (!arg) return true;
        int64_t value = 0;
        if (!ast_constant_integer_value(tp, arg, &value)) return false;
    }
}

static bool sys_query_call_cannot_return_null(Transpiler* tp, SysFuncInfo* info,
        AstNode* arguments, AstNode* injected_argument) {
    AstNode* source = sys_func_argument_at(arguments, injected_argument, 0);
    if (!source || !source->type) return false;
    switch (info->fn) {
    case SYSFUNC_SPLIT:
    case SYSFUNC_SPLIT3:
        return sys_split_text_call_cannot_return_null(tp, arguments, injected_argument);
    case SYSFUNC_FIND:
        return sys_operand_is_clean_text_or_null(source, true) &&
            sys_operand_is_clean_text_or_null(
                sys_func_argument_at(arguments, injected_argument, 1), true) &&
            !lambda_type_accepts_null(sys_func_argument_at(arguments, injected_argument, 1)->type);
    case SYSFUNC_SLICE:
    case SYSFUNC_TAKE:
    case SYSFUNC_DROP:
        if (!(sys_operand_is_clean_text_or_null(source, true) ||
                sys_operand_is_materialized_sequence(source) ||
                sys_operand_base_is(source, LMD_TYPE_RANGE) ||
                sys_operand_base_is(source, LMD_TYPE_BINARY)) ||
                sys_operand_base_is(source, LMD_TYPE_NULL) ||
                !sys_trailing_args_are_constant_ints(tp, arguments, injected_argument, 1)) return false;
        if (info->fn != SYSFUNC_SLICE) {
            int64_t count = 0;
            if (!ast_constant_integer_value(tp,
                    sys_func_argument_at(arguments, injected_argument, 1), &count) || count < 0) return false;
        }
        return true;
    case SYSFUNC_REPLACE:
        for (int i = 0; i < 3; i++) {
            AstNode* arg = sys_func_argument_at(arguments, injected_argument, i);
            if (!sys_operand_base_is(arg, LMD_TYPE_STRING) &&
                    !sys_operand_base_is(arg, LMD_TYPE_SYMBOL)) return false;
        }
        return true;
    default:
        return false;
    }
}

static bool sys_func_call_may_return_error(Transpiler* tp, SysFuncInfo* info,
        AstNode* arguments, AstNode* injected_argument) {
    if (!info || !info->may_return_error) return false;
    if (info->invalid_returns_null) {
        for (int i = 0; ; i++) {
            AstNode* arg = sys_func_argument_at(arguments, injected_argument, i);
            if (!arg) return false;
            // Open inference alone is not an error outcome (S7.5.1v6).
            if (ordinary_outcome_has_error(tp, arg)) return true;
        }
    }
    AstNode* first_arg = sys_func_argument_at(arguments, injected_argument, 0);
    if (!first_arg || !first_arg->type) return true;
    if (sys_conversion_literal_is_error_free(tp, info, first_arg)) return false;

    switch (info->fn) {
    case SYSFUNC_CONTENT: {
        // A literal's ordinary content face is infallible; host elements retain
        // the registry's lazy-read error lane.
        AstNode* root = ast_unwrap_primary(first_arg);
        return !root || root->node_type != AST_NODE_ELEMENT;
    }
    case SYSFUNC_INT:
        // S4.1.6: decimal/integer magnitudes also saturate rather than fail.
        return !sys_conversion_has_error_free_numeric_input(first_arg->type) &&
            (first_arg->type->type_id != LMD_TYPE_DECIMAL ||
             lambda_type_accepts_null(first_arg->type));
    case SYSFUNC_FLOAT:
    case SYSFUNC_DECIMAL:
        // Conversion effects depend on the source domain. For these concrete
        // numeric input lanes the runtime conversion has no rejection branch;
        // string/opaque inputs remain the registry-declared error-producing
        // calls that `or` must contain.
        return !sys_conversion_has_error_free_numeric_input(first_arg->type);
    case SYSFUNC_INT64:
        // int64(float) can signal its sentinel for an out-of-range value, so
        // only integral machine lanes prove this native conversion clean.
        return first_arg->type->type_id != LMD_TYPE_INT &&
            first_arg->type->type_id != LMD_TYPE_INT64 &&
            first_arg->type->type_id != LMD_TYPE_UINT64 &&
            first_arg->type->type_id != LMD_TYPE_NUM_SIZED;
    case SYSFUNC_BINARY:
        return first_arg->type->type_id != LMD_TYPE_BINARY;
    case SYSFUNC_ANY:
    case SYSFUNC_ALL:
        // every sequence vector_length walks, and null, answers
        return !(sys_operand_is_materialized_sequence(first_arg) ||
            sys_operand_base_is(first_arg, LMD_TYPE_RANGE) ||
            sys_operand_base_is(first_arg, LMD_TYPE_NULL));
    case SYSFUNC_IS_VIEW:
        return !sys_operand_excludes_error(first_arg);
    case SYSFUNC_STARTS_WITH:
    case SYSFUNC_ENDS_WITH:
        return !sys_operand_is_clean_text_or_null(first_arg, true) ||
            !sys_operand_is_clean_text_or_null(
                sys_func_argument_at(arguments, injected_argument, 1), true);
    case SYSFUNC_CONTAINS: {
        // string contains takes strings only; a materialized sequence or
        // null receiver answers for any clean needle (a range, or a static
        // map/element that may be virtual, takes the rejection branch)
        AstNode* needle = sys_func_argument_at(arguments, injected_argument, 1);
        if (sys_operand_is_clean_text_or_null(first_arg, false) &&
                sys_operand_is_clean_text_or_null(needle, false)) return false;
        return !(sys_operand_excludes_error(needle) &&
            (sys_operand_is_materialized_sequence(first_arg) ||
             sys_operand_base_is(first_arg, LMD_TYPE_NULL)));
    }
    case SYSFUNC_REAL:
    case SYSFUNC_IMAG:
        return !sys_operand_base_is(first_arg, LMD_TYPE_COMPLEX);
    case SYSFUNC_CHR:
    case SYSFUNC_NDIM:
        // an error operand is the only rejection (S7.10.4)
        return !sys_operand_excludes_error(first_arg);
    default:
        return true;
    }
}

static bool is_complex_component_type(TypeId type_id) {
    // Complex promotion is intentionally limited to binary64-preserving lanes;
    // exact decimal and full-width integer values require an explicit float().
    return type_id == LMD_TYPE_INT || type_id == LMD_TYPE_FLOAT ||
           type_id == LMD_TYPE_NUM_SIZED;
}

static inline bool is_param_full_type_id(TypeId type_id) {
    return type_id == LMD_TYPE_MAP ||
           type_id == LMD_TYPE_ELEMENT;
}

static bool types_compatible_with_full(Type* arg_type, Type* param_type, Type* param_full_type) {
    if (!arg_type || !param_type) return true;  // unknown types are compatible
    if (param_type->type_id == LMD_TYPE_ANY) return true;  // any accepts all
    if (arg_type->type_id == LMD_TYPE_ANY) return true;  // any arg can pass to typed param (runtime check)
    LambdaNumericKind arg_numeric = lambda_numeric_kind_from_type(arg_type);
    LambdaNumericKind param_numeric = lambda_numeric_kind_from_type(param_type);
    if (arg_numeric != LAMBDA_NUM_INVALID && param_numeric != LAMBDA_NUM_INVALID) {
        return lambda_numeric_kind_exactly_embeds(arg_numeric, param_numeric);
    }
    if (arg_type->type_id == param_type->type_id) return true;

    // handle union types (e.g., T | error from T^ syntax)
    // if param is a union type, check if arg matches either side
    // for TypeParam with complex types, use full_type if available
    Type* actual_param = param_full_type ? param_full_type : param_type;

    bool can_read_extended_kind = actual_param && !is_global_simple_type(actual_param);

    if (can_read_extended_kind && is_array_family_type_id(actual_param->type_id) &&
        typed_array_annotation_compatible(arg_type, actual_param)) {
        return true;
    }

    if (can_read_extended_kind && actual_param->kind == TYPE_KIND_BINARY) {
        TypeBinary* union_type = (TypeBinary*)actual_param;
        if (union_type->op == OPERATOR_UNION) {
            // unwrap TypeType if present
            Type* left = unwrap_simple_type_type(union_type->left);
            Type* right = unwrap_simple_type_type(union_type->right);
            // arg matches if compatible with either side of the union
            if (types_compatible_with_full(arg_type, left, NULL) ||
                types_compatible_with_full(arg_type, right, NULL)) {
                return true;
            }
        }
    }

    if (param_type == &TYPE_NUMBER) {
        // `number` is an abstract type keyword; no runtime TypeId carries it.
        if (IS_NUMERIC_ID(arg_type->type_id)) return true;
    }
    return false;
}

bool ast_static_literal_item(Transpiler* tp, AstNode* node, Item* out) {
    if (!tp || !node || !out) return false;
    node = ast_unwrap_primary_to_leaf(node);
    if (!node || !node->type || !node->type->is_literal) return false;

    if (static_literal_item_from_type(node->type, out)) return true;

    switch (node->type->type_id) {
    case LMD_TYPE_BOOL: {
        StrView text = ast_node_source(tp, node);
        out->item = b2it(strview_equal(&text, "true") ? BOOL_TRUE : BOOL_FALSE);
        return true;
    }
    case LMD_TYPE_INT: {
        // a value-bearing pooled int (hand-parsed patterns) carries its payload;
        // only the shared &LIT_INT type requires re-reading the source span —
        // the same dichotomy the transpiler's literal emitter uses
        if (node->type != (Type*)&LIT_INT) {
            out->item = i2it(((TypeInt64*)node->type)->int64_val);
            return true;
        }
        StrView source = ast_node_source(tp, node);
        char* num_str = ast_copy_source_text(tp, source, node->source_span);
        if (!num_str) return false;
        int64_t value = 0;
        lambda_parse_int_literal(num_str, &value);
        mem_free(num_str);
        out->item = i2it(value);
        return true;
    }
    case LMD_TYPE_DTIME:
        // Static containers cannot own a GC datetime.  Leave this expression
        // dynamic so its runtime path materializes a traced heap object.
        return false;
    default:
        return false;
    }
}

static bool sys_conversion_literal_is_error_free(Transpiler* tp, SysFuncInfo* info,
        AstNode* first_arg) {
    if (!info || !first_arg || !first_arg->type || !first_arg->type->is_literal) {
        return false;
    }

    // AST construction has no active heap context. Do not execute allocation-
    // capable conversion helpers here just to refine an effect; concrete
    // numeric literals already prove their conversion cannot return error.
    if (first_arg->type->type_id == LMD_TYPE_DECIMAL) {
        if (info->fn == SYSFUNC_FLOAT || info->fn == SYSFUNC_DECIMAL) return true;
        if (info->fn == SYSFUNC_INT) {
            Item literal;
            int64_t value = 0;
            // decimal_to_int64_exact is a read-only range proof; unlike
            // fn_int it does not materialize a temporary decimal on the
            // unavailable AST-build heap.
            return ast_static_literal_item(tp, first_arg, &literal) &&
                decimal_to_int64_exact(literal, &value);
        }
        return false;
    }
    if (!sys_conversion_has_error_free_numeric_input(first_arg->type)) {
        return false;
    }
    switch (info->fn) {
    case SYSFUNC_INT:
    case SYSFUNC_FLOAT:
    case SYSFUNC_DECIMAL:
        return true;
    default:
        return false;
    }
}

static bool ast_static_numeric_literal_is_zero(Transpiler* tp, AstNode* node) {
    if (!ast_is_numeric_literal_syntax(node)) return false;
    while (node && node->node_type == AST_NODE_PRIMARY &&
            ((AstPrimaryNode*)node)->expr) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    if (node && node->node_type == AST_NODE_UNARY) {
        node = ((AstUnaryNode*)node)->operand;
    }
    Item item;
    if (!ast_static_literal_item(tp, node, &item)) return false;
    switch (get_type_id(item)) {
    case LMD_TYPE_INT: return lambda_int_item_to_i64(item) == 0;
    case LMD_TYPE_INT64: return item.get_int64() == 0;
    case LMD_TYPE_UINT64: return item.get_uint64() == 0;
    case LMD_TYPE_FLOAT: return item.get_double() == 0.0;
    case LMD_TYPE_NUM_SIZED:
        return item.get_num_type() == NUM_FLOAT16 || item.get_num_type() == NUM_FLOAT32 ?
            item.get_num_sized_as_double() == 0.0 :
            item.get_num_sized_as_int64() == 0;
    case LMD_TYPE_DECIMAL: return decimal_item_is_zero(item);
    default: return false;
    }
}

// syntax_flags of a literal that is the operand of a prefix `-`. A signed
// decimal literal may spell 2^(b-1) only there (`-128i8`); bare, `128i8`
// overflows i8 (S4.1.5).
enum { LSF_LITERAL_NEGATED = 1u << 0 };

typedef enum SizedConstStatus {
    SIZED_CONST_NONE = 0,   // not a sized integer constant
    SIZED_CONST_OK,
    SIZED_CONST_OVERFLOW,   // a sub-expression overflowed; reported where it did
} SizedConstStatus;

static bool sized_lane_holds(LambdaNumericKind kind, __int128 value) {
    int bits = lambda_numeric_sized_bits(kind);
    if (bits <= 0) return false;
    if (lambda_numeric_sized_is_unsigned(kind)) {
        return value >= 0 && value <= (bits == 64 ? (__int128)UINT64_MAX :
            ((__int128)1 << bits) - 1);
    }
    __int128 bound = (__int128)1 << (bits - 1);
    return value >= -bound && value < bound;
}

// S4.1.5: the exact value and lane of a sized integer constant -- a sized
// literal, or a parenthesized, negated, or `+ - *` combination of them, in the
// lane S4.4.4 selects. Machine ints wrap only at run time; a constant that
// leaves its lane is a compile error, as `256u8` already is.
static SizedConstStatus ast_sized_constant(Transpiler* tp, AstNode* node,
        __int128* value, LambdaNumericKind* kind) {
    while (node && node->node_type == AST_NODE_PRIMARY &&
            ((AstPrimaryNode*)node)->expr) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    // the operator node being resolved has no type yet; only a leaf needs one
    if (!node) return SIZED_CONST_NONE;
    if (node->node_type == AST_NODE_UNARY) {
        AstUnaryNode* unary = (AstUnaryNode*)node;
        if (unary->op != OPERATOR_NEG) return SIZED_CONST_NONE;
        SizedConstStatus status = ast_sized_constant(tp, unary->operand, value, kind);
        if (status != SIZED_CONST_OK) return status;
        // a decimal 2^(b-1) operand was stored as its wrapped bits (`128i8`
        // reads -128) because only its negation is in range
        bool unsigned_lane = lambda_numeric_sized_is_unsigned(*kind);
        int bits = lambda_numeric_sized_bits(*kind);
        if (!unsigned_lane && *value == -((__int128)1 << (bits - 1))) {
            AstNode* operand = unary->operand;
            while (operand && operand->node_type == AST_NODE_PRIMARY &&
                    ((AstPrimaryNode*)operand)->expr) {
                operand = ((AstPrimaryNode*)operand)->expr;
            }
            if (operand && (lambda_ast_build_state(operand).syntax_flags & LSF_LITERAL_NEGATED)) *value = -*value;
        }
        *value = -*value;
        return sized_lane_holds(*kind, *value) ? SIZED_CONST_OK : SIZED_CONST_OVERFLOW;
    }
    if (node->node_type == AST_NODE_BINARY) {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        if (binary->op != OPERATOR_ADD && binary->op != OPERATOR_SUB &&
                binary->op != OPERATOR_MUL) return SIZED_CONST_NONE;
        __int128 left = 0, right = 0;
        LambdaNumericKind left_kind = LAMBDA_NUM_INVALID, right_kind = LAMBDA_NUM_INVALID;
        SizedConstStatus left_status = ast_sized_constant(tp, binary->left, &left, &left_kind);
        SizedConstStatus right_status = ast_sized_constant(tp, binary->right, &right, &right_kind);
        if (left_status == SIZED_CONST_OVERFLOW || right_status == SIZED_CONST_OVERFLOW) {
            return SIZED_CONST_OVERFLOW;
        }
        if (left_status != SIZED_CONST_OK || right_status != SIZED_CONST_OK) {
            return SIZED_CONST_NONE;
        }
        *kind = lambda_numeric_sized_integer_result(left_kind, right_kind);
        bool beyond = binary->op == OPERATOR_ADD ? __builtin_add_overflow(left, right, value) :
            binary->op == OPERATOR_SUB ? __builtin_sub_overflow(left, right, value) :
            __builtin_mul_overflow(left, right, value);
        return !beyond && sized_lane_holds(*kind, *value) ? SIZED_CONST_OK : SIZED_CONST_OVERFLOW;
    }
    if (node->node_type != AST_NODE_PRIMARY || !node->type || !node->type->is_literal) {
        return SIZED_CONST_NONE;
    }
    *kind = lambda_numeric_kind_from_type(node->type);
    if (!lambda_numeric_is_sized_integer(*kind)) return SIZED_CONST_NONE;
    Item item;
    if (!ast_static_literal_item(tp, node, &item)) return SIZED_CONST_NONE;
    switch (get_type_id(item)) {
    case LMD_TYPE_INT64:  *value = item.get_int64(); return SIZED_CONST_OK;
    case LMD_TYPE_UINT64: *value = item.get_uint64(); return SIZED_CONST_OK;
    case LMD_TYPE_NUM_SIZED: *value = item.get_num_sized_as_int64(); return SIZED_CONST_OK;
    default: return SIZED_CONST_NONE;
    }
}

// The diagnostic for a sized constant `node` whose own operation leaves its
// lane; silent when a sub-expression already overflowed (reported there).
static bool reject_sized_constant_overflow(Transpiler* tp, AstNode* node) {
    __int128 value = 0;
    LambdaNumericKind kind = LAMBDA_NUM_INVALID;
    if (ast_sized_constant(tp, node, &value, &kind) != SIZED_CONST_OVERFLOW) return false;
    // report only when every operand is itself a valid constant
    AstNode* operands[2] = {NULL, NULL};
    if (node->node_type == AST_NODE_UNARY) {
        operands[0] = ((AstUnaryNode*)node)->operand;
    } else if (node->node_type == AST_NODE_BINARY) {
        operands[0] = ((LambdaAstBinaryNode*)node)->left;
        operands[1] = ((LambdaAstBinaryNode*)node)->right;
    }
    for (AstNode* operand : operands) {
        __int128 ignored = 0;
        LambdaNumericKind operand_kind = LAMBDA_NUM_INVALID;
        if (operand && ast_sized_constant(tp, operand, &ignored, &operand_kind) ==
                SIZED_CONST_OVERFLOW) return true;
    }
    record_semantic_error_span(tp, node->source_span, ERR_INVALID_NUMBER,
        "sized integer constant expression overflows %c%d; machine integers wrap only at run time",
        lambda_numeric_sized_is_unsigned(kind) ? 'u' : 'i', lambda_numeric_sized_bits(kind));
    return true;
}

Type* ast_called_type_target(AstNode* function) {
    function = ast_unwrap_primary_to_leaf(function);
    if (!function || !function->type) return NULL;
    // Built-in annotations (`i32`, `u64`, ...) are represented directly by
    // AST_NODE_TYPE with their target type.  Named type values retain the
    // TypeType wrapper. Accept both forms so direct reductions enter the same
    // conversion lowering lane.
    if (function->type->type_id != LMD_TYPE_TYPE) {
        return function->node_type == AST_NODE_TYPE ? function->type : NULL;
    }
    Type* target = unwrap_simple_type_type(function->type);
    return target != function->type ? target : NULL;
}

static bool ast_called_function_signature_ready(AstNode* function) {
    function = ast_unwrap_primary_to_leaf(function);
    if (!function || function->node_type != AST_NODE_IDENT) return true;
    LambdaAstIdentNode* ident = (LambdaAstIdentNode*)function;
    AstNode* declaration = ident->entry ? ident->entry->node : NULL;
    if (!declaration || (declaration->node_type != AST_NODE_FUNC &&
            declaration->node_type != AST_NODE_PROC)) return true;
    // Top-level pass one publishes a function name before its parameters are
    // built.  That placeholder has a zero count, not a zero-argument contract.
    return ((AstFuncNode*)declaration)->body != NULL;
}

AstNode* ast_signed_literal_operand(AstNode* node, bool* negated) {
    if (negated) *negated = false;
    node = ast_unwrap_primary_to_leaf(node);
    if (node && node->node_type == AST_NODE_UNARY) {
        AstUnaryNode* unary = (AstUnaryNode*)node;
        if (unary->op == OPERATOR_NEG || unary->op == OPERATOR_POS) {
            if (negated) *negated = (unary->op == OPERATOR_NEG);
            node = unary->operand;
        }
    }
    return node;
}

static bool ast_constant_integer_value(Transpiler* tp, AstNode* node, int64_t* out) {
    bool negate = false;
    node = ast_signed_literal_operand(node, &negate);
    Item item;
    if (!ast_static_literal_item(tp, node, &item)) return false;
    TypeId type_id = get_type_id(item);
    int64_t value = 0;
    if (type_id == LMD_TYPE_INT) {
        value = lambda_int_item_to_i64(item);
    } else if (type_id == LMD_TYPE_INT64) {
        value = item.get_int64();
    } else if (type_id == LMD_TYPE_UINT64) {
        uint64_t u = item.get_uint64();
        if (u > (uint64_t)INT64_MAX) return false;
        value = (int64_t)u;
    } else if (type_id == LMD_TYPE_NUM_SIZED) {
        NumSizedType st = item.get_num_type();
        if (st == NUM_FLOAT16 || st == NUM_FLOAT32) return false;
        value = item.get_num_sized_as_int64();
    } else {
        return false;
    }
    *out = negate ? -value : value;
    return true;
}

static bool constant_fits_sized_integer(NumSizedType num_type, int64_t value) {
    switch (num_type) {
    case NUM_INT8:   return value >= INT8_MIN && value <= INT8_MAX;
    case NUM_INT16:  return value >= INT16_MIN && value <= INT16_MAX;
    case NUM_INT32:  return value >= INT32_MIN && value <= INT32_MAX;
    case NUM_UINT8:  return value >= 0 && value <= UINT8_MAX;
    case NUM_UINT16: return value >= 0 && value <= UINT16_MAX;
    case NUM_UINT32: return value >= 0 && (uint64_t)value <= UINT32_MAX;
    default:         return true;
    }
}

static Type* infer_bitwise_call_type(SysFunc fn, AstNode* first_arg, AstNode* second_arg) {
    Type* left = first_arg ? first_arg->type : NULL;
    Type* right = second_arg ? second_arg->type : NULL;
    switch (fn) {
    case SYSFUNC_BAND:
    case SYSFUNC_BOR:
    case SYSFUNC_BXOR: {
        LambdaNumericDecision decision = lambda_numeric_classify(
            LAMBDA_NUM_OP_BITWISE, lambda_numeric_kind_from_type(left),
            lambda_numeric_kind_from_type(right));
        return decision.valid ? lambda_numeric_type_from_kind(decision.result) : NULL;
    }
    case SYSFUNC_BNOT: {
        LambdaNumericKind kind = lambda_numeric_kind_from_type(left);
        if (lambda_numeric_is_sized_integer(kind)) return left;
        if (kind == LAMBDA_NUM_INT || kind == LAMBDA_NUM_INTEGER) {
            return lambda_numeric_type_from_kind(kind);
        }
        return NULL;
    }
    case SYSFUNC_SHL:
    case SYSFUNC_SHR: {
        LambdaNumericDecision decision = lambda_numeric_classify(
            LAMBDA_NUM_OP_SHIFT, lambda_numeric_kind_from_type(left),
            lambda_numeric_kind_from_type(right));
        return decision.valid ? lambda_numeric_type_from_kind(decision.result) : NULL;
    }
    case SYSFUNC_USHR: {
        LambdaNumericKind kind = lambda_numeric_kind_from_type(left);
        if (lambda_numeric_is_sized_integer(kind)) {
            return lambda_numeric_type_from_kind(lambda_numeric_sized_kind(
                1, lambda_numeric_sized_bits(kind)));
        }
        // Lambda's unsized int follows the documented ToUint32 lane.
        return kind == LAMBDA_NUM_INT ? &TYPE_U32 : NULL;
    }
    default:
        return NULL;
    }
}

// Assign `any` and record WHY [Type_Infer TI3]. Never bare-assign
// `node->type = &TYPE_ANY` in this file: the census is how later inference
// slices prove their effect, and an unclassified site hides a gap.
Type* set_type_any(Transpiler* tp, AnyReason reason) {
    if (tp && reason >= 0 && reason < ANY_REASON_COUNT) tp->any_census[reason]++;
    return &TYPE_ANY;
}

// Same for the literal-typed variant used by type-annotation positions.
Type* set_lit_type_any(Transpiler* tp, AnyReason reason) {
    if (tp && reason >= 0 && reason < ANY_REASON_COUNT) tp->any_census[reason]++;
    return (Type*)&LIT_TYPE_ANY;
}

// Operator paths pick a TypeId first and allocate the Type afterwards, so they
// record through the id rather than through a Type* [Type_Infer TI3].
TypeId census_any_type_id(Transpiler* tp, AnyReason reason) {
    if (tp && reason >= 0 && reason < ANY_REASON_COUNT) tp->any_census[reason]++;
    return LMD_TYPE_ANY;
}

// unbound names, non-structural cycles and repeated written keys stay invalid
// in relaxed mode (S16.10.4, S11.4.12v2, S2.3.1v2).
// Parse/syntax failures never reach here, so they are never downgraded.
static bool record_as_static_warning(Transpiler* tp, LambdaErrorCode code,
        LambdaError* error) {
    if (!tp->static_warning || !ERR_IS_SEMANTIC(code) ||
            code == ERR_UNDEFINED_VARIABLE || code == ERR_UNDEFINED_FUNCTION ||
            code == ERR_TYPE_CYCLE || code == ERR_DUPLICATE_KEY) return false;
    tp->warning_count++;
    if (!tp->warnings) tp->warnings = arraylist_new(8);
    arraylist_append(tp->warnings, error);
    return true;
}

// Record a typed semantic error and check if we should continue transpiling.
// Boundary sites select the specific public diagnostic code; E201 remains the
// generic declaration/assignment mismatch.
static void record_type_error_code(Transpiler* tp, int line, LambdaErrorCode code,
        const char* format, ...) {
    // Format error message
    char error_msg[512];
    va_list args;
    va_start(args, format);
    vsnprintf(error_msg, sizeof(error_msg), format, args);
    va_end(args);

    // Create structured error
    SourceLocation loc = src_loc(tp->reference, line, 1);
    loc.source = tp->source;
    LambdaError* error = err_create(code, error_msg, &loc);

    bool report = runtime_reports_diagnostics(tp->runtime);
    if (record_as_static_warning(tp, code, error)) {
        if (report) log_warn("static_warning[E%d] (line %d): %s", code, line, error_msg);
        return;
    }
    tp->error_count++;

    // Store in error list if available
    if (tp->errors) {
        arraylist_append(tp->errors, error);
    }

    // Also log for backward compatibility
    if (report) log_error("type_error[E%d] (line %d): %s", code, line, error_msg);

    // Check threshold
    if (report && tp->error_count >= tp->max_errors) {
        log_error("error_threshold: max errors (%d) reached", tp->max_errors);
    }
}

// Record a generic type mismatch. Keep this entry point for existing callers
// that do not describe a more specific source boundary.
void record_type_error(Transpiler* tp, int line, const char* format, ...) {
    va_list args;
    va_start(args, format);
    char error_msg[512];
    vsnprintf(error_msg, sizeof(error_msg), format, args);
    va_end(args);
    record_type_error_code(tp, line, ERR_TYPE_MISMATCH, "%s", error_msg);
}

static LambdaError* record_semantic_error_message(Transpiler* tp, SourceSpan span,
        LambdaErrorCode code, const char* error_msg) {
    LambdaSourcePoint start = resolve_source_point(tp, span.start_byte);
    LambdaSourcePoint end = resolve_source_point(tp, span.end_byte);

    // Create structured error with span
    SourceLocation loc = src_loc_span(tp->reference,
        start.row + 1, start.column + 1,
        end.row + 1, end.column + 1);
    loc.source = tp->source;
    LambdaError* error = err_create(code, error_msg, &loc);

    bool report = runtime_reports_diagnostics(tp->runtime);
    if (record_as_static_warning(tp, code, error)) {
        if (report) log_warn("static_warning[E%d] at %s:%u:%u: %s", code,
            tp->reference ? tp->reference : "<unknown>",
            start.row + 1, start.column + 1, error_msg);
        return error;
    }
    tp->error_count++;

    // Store in error list if available
    if (tp->errors) {
        arraylist_append(tp->errors, error);
    }

    // Also log for backward compatibility
    if (report) log_error("error[E%d] at %s:%u:%u: %s", code,
        tp->reference ? tp->reference : "<unknown>",
        start.row + 1, start.column + 1, error_msg);

    // Check threshold
    if (report && tp->error_count >= tp->max_errors) {
        log_error("error_threshold: max errors (%d) reached", tp->max_errors);
    }
    return error;
}

// Record a semantic error against a source span.
void record_semantic_error_span(Transpiler* tp, SourceSpan span,
        LambdaErrorCode code, const char* format, ...) {
    char error_msg[512];
    va_list args;
    va_start(args, format);
    vsnprintf(error_msg, sizeof(error_msg), format, args);
    va_end(args);
    record_semantic_error_message(tp, span, code, error_msg);
}

// Record an advisory warning against a source span. It joins the warnings the
// runner prints before any errors (err_print_warning) and never fails the
// compile; the grammar lint (GM9) is its first user.
void record_semantic_warning_span(Transpiler* tp, SourceSpan span,
        LambdaErrorCode code, const char* format, ...) {
    char warning_msg[512];
    va_list args;
    va_start(args, format);
    vsnprintf(warning_msg, sizeof(warning_msg), format, args);
    va_end(args);
    LambdaSourcePoint start = resolve_source_point(tp, span.start_byte);
    LambdaSourcePoint end = resolve_source_point(tp, span.end_byte);
    SourceLocation loc = src_loc_span(tp->reference,
        start.row + 1, start.column + 1, end.row + 1, end.column + 1);
    loc.source = tp->source;
    LambdaError* warning = err_create(code, warning_msg, &loc);
    tp->warning_count++;
    if (!tp->warnings) tp->warnings = arraylist_new(8);
    arraylist_append(tp->warnings, warning);
    if (runtime_reports_diagnostics(tp->runtime)) log_warn("warning[E%d] at %s:%u:%u: %s", code,
        tp->reference ? tp->reference : "<unknown>",
        start.row + 1, start.column + 1, warning_msg);
}

// Check if should continue transpiling based on error count
bool should_continue_transpiling(Transpiler* tp) {
    return tp->error_count < tp->max_errors;
}

static Type* boundary_unwrap_type(Type* type) {
    type = unwrap_simple_type_type(type);
    // S11.4.6v4 admits every constrained layer by its ultimate base.
    while (type && type->type_id == LMD_TYPE_TYPE &&
            type->kind == TYPE_KIND_CONSTRAINED && !type_is_global_meta_type(type)) {
        TypeConstrained* constrained = (TypeConstrained*)type;
        Type* base = unwrap_simple_type_type(constrained->base);
        if (base == type) break;
        type = base;
    }
    return type;
}

static bool boundary_type_is_extended(const Type* type, TypeKind kind) {
    // The compact Type header carries kind too. Only a matching kind needs
    // the singleton check before a caller can read an extended payload.
    return type && type->kind == kind && !is_global_simple_type(type);
}

static Type* boundary_binder_bound(Type* type) {
    if (boundary_type_is_extended(type, TYPE_KIND_BOUND_REF)) {
        Type* bound = ((TypeBoundRef*)type)->bound;
        // T:type selects the type value's payload, whose value domain is
        // unknown statically; a use of T does not require a type Item.
        return bound == &TYPE_TYPE ? &TYPE_ANY : bound;
    }
    if (boundary_type_is_extended(type, TYPE_KIND_BINDER))
        return ((TypeBinder*)type)->bound;
    return NULL;
}

// This is the static half of an annotated boundary.  It intentionally treats
// `any` and an unproven map shape as deferred rather than silently accepting
// them: the MIR/runtime boundary supplies the corresponding dynamic check.
// C16: within the numeric tower admission is decided by MEMBERSHIP, not by the
// static type. `int` is the float64-representable integers -- a subset of
// float, a superset of i32 -- so a value typed float can still be an int
// (`(a + 2) / 3 * 4` is typed float because `/` is, yet every value it produces
// there is one), and a value typed int can still be an i32. Neither direction
// is statically refutable, so the established runtime boundary owns the check
// and its soft out-of-range error. Widenings that ARE provable fall through to
// types_compatible_with_full and stay PROVEN.
bool boundary_numeric_admission_is_dynamic(TypeId source_id, TypeId target_id) {
    if (source_id == target_id) return false;
    switch (target_id) {
    case LMD_TYPE_INT: case LMD_TYPE_INT64:
    case LMD_TYPE_UINT64: case LMD_TYPE_NUM_SIZED:
        break;
    default:
        return false;
    }
    switch (source_id) {
    case LMD_TYPE_INT: case LMD_TYPE_INT64:
    case LMD_TYPE_UINT64: case LMD_TYPE_NUM_SIZED:
    case LMD_TYPE_FLOAT:
        return true;
    default:
        return false;
    }
}

static StaticBoundaryResult static_boundary_relation(Type* source, Type* target) {
    // An ordinary non-error carrier always fits the implicit clean contract.
    // Type descriptors can carry dependent and composite contracts.
    if (target == &TYPE_ANY_NO_ERROR && source &&
            source->type_id != LMD_TYPE_TYPE && source->type_id != LMD_TYPE_ANY &&
            source->type_id != LMD_TYPE_ERROR) return STATIC_BOUNDARY_PROVEN;
    if (source && source == target && source->type_id < LMD_TYPE_CONTAINER &&
            is_global_simple_type(source)) return STATIC_BOUNDARY_PROVEN;
    // wrappers may describe first-class type values; unwrapping loses that
    // fact, so a `type` destination must ask the runtime (LR03-45).
    bool source_may_be_type_value = source && source->type_id == LMD_TYPE_TYPE;
    source = boundary_unwrap_type(source);
    target = boundary_unwrap_type(target);
    if (target == &TYPE_ANY) return STATIC_BOUNDARY_PROVEN;
    if (lambda_type_is_union(target)) {
        TypeBinary* choice = (TypeBinary*)target;
        // S11.4.3/S7.4.2v3: any^ and equivalent top unions admit even an
        // unknown source. Reuse top normalization before declaring it deferred.
        if (lambda_type_union_normalized(NULL, choice->left, choice->right) == &TYPE_ANY)
            return STATIC_BOUNDARY_PROVEN;
    }
    if (target == &TYPE_TYPE && source_may_be_type_value) return STATIC_BOUNDARY_DEFERRED;
    if (!source || !target || (source->type_id == LMD_TYPE_ANY &&
            !type_is_any_without_error(source) && !type_is_any_without_null(source))) {
        return STATIC_BOUNDARY_DEFERRED;
    }
    // S11.1.7: a `none` source has no value: what arrives at run time is the
    // error its own contract produced, which the runtime check handles
    if (source == &TYPE_NONE) return STATIC_BOUNDARY_DEFERRED;
    Type* source_bound = boundary_binder_bound(source);
    Type* target_bound = boundary_binder_bound(target);
    if ((source_bound && source_bound != source) ||
            (target_bound && target_bound != target)) {
        // S11.4.8v2: bounds can prove rejection, not the invocation's selection.
        return static_boundary_relation(source_bound ? source_bound : source,
            target_bound ? target_bound : target) == STATIC_BOUNDARY_REJECTED
            ? STATIC_BOUNDARY_REJECTED : STATIC_BOUNDARY_DEFERRED;
    }
    if (target->type_id == LMD_TYPE_ANY) {
        if (target == &TYPE_ANY) return STATIC_BOUNDARY_PROVEN;
        if ((type_is_any_without_error(target) && lambda_type_accepts_error(source)) ||
                (type_is_any_without_null(target) && lambda_type_accepts_null(source))) {
            // An internal top is still unknown; its exclusions cannot prove rejection.
            return source->type_id == LMD_TYPE_ANY
                ? STATIC_BOUNDARY_DEFERRED : STATIC_BOUNDARY_REJECTED;
        }
        return STATIC_BOUNDARY_PROVEN;
    }
    // The internal tops establish only their error/null exclusions. They do
    // not prove a concrete carrier or structural contract, so leave those
    // boundaries for the runtime rather than accepting through TypeId ANY.
    if (type_is_any_without_error(source) || type_is_any_without_null(source)) {
        return STATIC_BOUNDARY_DEFERRED;
    }
    // S11.1.7: `none` admits no value, so a known source never crosses into it;
    // an unknown one is left to the runtime check above
    if (target == &TYPE_NONE) return STATIC_BOUNDARY_REJECTED;
    if (source == &TYPE_NUMBER || source == &TYPE_INTEGER) {
        // Abstract numeric success sets describe several concrete Item carriers.
        // They cannot reject a narrower destination statically; its established
        // runtime boundary owns the exact conversion/check instead.
        return STATIC_BOUNDARY_DEFERRED;
    }
    // C16: `int` is the float64-representable integers, so it is a SUBSET of
    // float rather than a disjoint carrier, and admission into it is decided by
    // membership -- is this float integral and in band -- not by the static
    // type. `(a + 2) / 3 * 4` is typed float because `/` is, yet every value it
    // can produce here is an int. Only the runtime boundary can tell, so a
    // float source against an int target defers exactly like the abstract
    // numeric sets above. (int -> float stays PROVEN below: every int, poison
    // included, is a float.)
    if (boundary_numeric_admission_is_dynamic(source->type_id, target->type_id)) {
        return STATIC_BOUNDARY_DEFERRED;
    }

    Type* source_left = NULL;
    Type* source_right = NULL;
    bool source_optional = false;
    if (boundary_type_is_extended(source, TYPE_KIND_BINARY)) {
        TypeBinary* source_binary = (TypeBinary*)source;
        if (source_binary->op == OPERATOR_UNION) {
            source_left = source_binary->left; source_right = source_binary->right;
        }
    } else if (boundary_type_is_extended(source, TYPE_KIND_UNARY) &&
            ((TypeUnary*)source)->op == OPERATOR_OPTIONAL) {
        source_left = ((TypeUnary*)source)->operand; source_right = &TYPE_NULL;
        source_optional = true;
    }
    if (source_left) {
        // S10.1.1v4: optional is a union with null. Test every source arm against
        // the whole target; even T? -> T? otherwise paid runtime admission.
        StaticBoundaryResult left = static_boundary_relation(source_left, target);
        StaticBoundaryResult right = static_boundary_relation(source_right, target);
        // an optional producer can still pass a narrower boundary at runtime;
        // preserve deferred admission unless both arms establish containment.
        if (source_optional && (left != STATIC_BOUNDARY_PROVEN || right != STATIC_BOUNDARY_PROVEN))
            return STATIC_BOUNDARY_DEFERRED;
        if (left == STATIC_BOUNDARY_REJECTED || right == STATIC_BOUNDARY_REJECTED)
            return STATIC_BOUNDARY_REJECTED;
        return left == STATIC_BOUNDARY_DEFERRED || right == STATIC_BOUNDARY_DEFERRED ?
            STATIC_BOUNDARY_DEFERRED : STATIC_BOUNDARY_PROVEN;
    }
    if (boundary_type_is_extended(source, TYPE_KIND_BINARY)) {
        TypeBinary* intersection = (TypeBinary*)source;
        if (intersection->op == OPERATOR_INTERSECT || intersection->op == OPERATOR_OR) {
            // Each intersection member is contained by either of its arms.
            if (static_boundary_relation(intersection->left, target) == STATIC_BOUNDARY_PROVEN ||
                    static_boundary_relation(intersection->right, target) == STATIC_BOUNDARY_PROVEN)
                return STATIC_BOUNDARY_PROVEN;
        }
    }
    if (boundary_type_is_extended(target, TYPE_KIND_BINARY)) {
        TypeBinary* target_binary = (TypeBinary*)target;
        if (target_binary->op == OPERATOR_UNION) {
            StaticBoundaryResult left = static_boundary_relation(source, target_binary->left);
            StaticBoundaryResult right = static_boundary_relation(source, target_binary->right);
            if (left == STATIC_BOUNDARY_PROVEN || right == STATIC_BOUNDARY_PROVEN) {
                return STATIC_BOUNDARY_PROVEN;
            }
            return left == STATIC_BOUNDARY_DEFERRED || right == STATIC_BOUNDARY_DEFERRED ?
                STATIC_BOUNDARY_DEFERRED : STATIC_BOUNDARY_REJECTED;
        }
        // `A & B` admits a source only if BOTH arms admit it. Without these two
        // arms an intersection or exclusion target fell through to the generic
        // tail and was rejected outright, so `let a: int & string` failed while
        // `x is (int & string)` worked (LR02-9). `OPERATOR_OR` is accepted as
        // the historical spelling of a type-level `&`.
        if (target_binary->op == OPERATOR_INTERSECT || target_binary->op == OPERATOR_OR) {
            StaticBoundaryResult left = static_boundary_relation(source, target_binary->left);
            StaticBoundaryResult right = static_boundary_relation(source, target_binary->right);
            if (left == STATIC_BOUNDARY_REJECTED || right == STATIC_BOUNDARY_REJECTED) {
                return STATIC_BOUNDARY_REJECTED;
            }
            return left == STATIC_BOUNDARY_PROVEN && right == STATIC_BOUNDARY_PROVEN ?
                STATIC_BOUNDARY_PROVEN : STATIC_BOUNDARY_DEFERRED;
        }
        // `A ! B` admits a source that fits A and is not B. Only the positive
        // arm is a static question; non-membership is decided on the value
        // unless the excluded arm is provably disjoint from the source.
        if (target_binary->op == OPERATOR_EXCLUDE) {
            StaticBoundaryResult keep = static_boundary_relation(source, target_binary->left);
            if (keep == STATIC_BOUNDARY_REJECTED) return STATIC_BOUNDARY_REJECTED;
            StaticBoundaryResult drop = static_boundary_relation(source, target_binary->right);
            if (keep == STATIC_BOUNDARY_PROVEN && drop == STATIC_BOUNDARY_REJECTED) {
                return STATIC_BOUNDARY_PROVEN;
            }
            return STATIC_BOUNDARY_DEFERRED;
        }
    }
    // S11.1.3: a range contract, like a literal one (S11.2.1), proves only its
    // members' domain. A source whose carrier fits the domain leaves
    // membership to the runtime check; one that cannot fit rejects. A range
    // source is never PROVEN either: its members keep their own carriers
    // (`3.0` is in `1 to 5`), so no native lane may skip admission. A pattern
    // (S11.1.2v3) is the same shape over text: its tag names the domain and
    // matching decides membership, so `let s: \(d+) = "12"` is no type value.
    if (Type* domain = lambda_member_test_type_domain(target)) {
        return static_boundary_relation(source, domain) == STATIC_BOUNDARY_REJECTED
            ? STATIC_BOUNDARY_REJECTED : STATIC_BOUNDARY_DEFERRED;
    }
    if (Type* domain = lambda_member_test_type_domain(source)) {
        // A source typed by a range or pattern is a member of it, except in a
        // `type` slot: there it may be that range or pattern as a type value
        // (`let t: type = \(d+)`), and only the value can tell which.
        if (target == &TYPE_TYPE) return STATIC_BOUNDARY_DEFERRED;
        return static_boundary_relation(domain, target) == STATIC_BOUNDARY_REJECTED
            ? STATIC_BOUNDARY_REJECTED : STATIC_BOUNDARY_DEFERRED;
    }
    // S7.7.2v2: the same array proof used by native boundary planning also
    // proves admission; otherwise safe typed arrays acquire spurious errors.
    if (lambda_array_contract_element(target)) {
        // S7.5.2v4/S7.8.2: an error in an element contract is distinct from
        // an error replacing the entire array; the latter cannot be admitted.
        if (source->type_id == LMD_TYPE_ERROR) return STATIC_BOUNDARY_REJECTED;
        if (lambda_array_contract_compatible(source, target, false))
            return STATIC_BOUNDARY_PROVEN;
    }
    // A parameter/member can carry an occurrence or optional wrapper as its
    // effective AST type. Its structural relation is not represented by the
    // compact Type prefix, so defer to the runtime matcher instead of
    // misdiagnosing a statically well-formed nullable container call.
    if (boundary_type_is_extended(source, TYPE_KIND_UNARY)) {
        return STATIC_BOUNDARY_DEFERRED;
    }
    if (boundary_type_is_extended(target, TYPE_KIND_UNARY)) {
        TypeUnary* target_unary = (TypeUnary*)target;
        if (target_unary->op == OPERATOR_OPTIONAL) {
            if (source->type_id == LMD_TYPE_NULL) return STATIC_BOUNDARY_PROVEN;
            return static_boundary_relation(source, target_unary->operand);
        }
        // Occurrence/array membership requires element information that can be
        // absent from a nonliteral source, so keep the dynamic path available.
        return STATIC_BOUNDARY_DEFERRED;
    }
    if (source->type_id == LMD_TYPE_MAP && target->type_id == LMD_TYPE_MAP &&
            source != target && target != &TYPE_MAP) {
        // S7.7.2v2: a complete field-domain inclusion proves admission, while
        // numeric narrowing and open/spread shapes still need the runtime check.
        if (lambda_type_is_concrete_attr_shape(source) &&
                !((TypeMap*)source)->has_spread && !((TypeMap*)source)->js_meta &&
                lambda_type_contract_is_subtype(source, target)) {
            return STATIC_BOUNDARY_PROVEN;
        }
        return STATIC_BOUNDARY_DEFERRED;
    }
    // S11.1.5 / S12.1.4v2(3): `function` admits both colours; a known colour
    // must match an `fn`/`pn` contract, and a `function`-typed source leaves
    // the colour to the runtime check.
    if (source->type_id == LMD_TYPE_FUNC && target->type_id == LMD_TYPE_FUNC &&
            target != &TYPE_FUNC) {
        if (source == &TYPE_FUNC) return STATIC_BOUNDARY_DEFERRED;
        TypeFunc* source_fn = lambda_type_func_signature(source);
        TypeFunc* target_fn = lambda_type_func_signature(target);
        // The final body walk establishes a colour-polymorphic value's own effects.
        if (source_fn && (source_fn->is_colour_poly || source_fn->effect_captures))
            return STATIC_BOUNDARY_DEFERRED;
        if (lambda_signature_value_is_proc(source_fn) != lambda_signature_value_is_proc(target_fn)) {
            return STATIC_BOUNDARY_REJECTED;
        }
        if (source_fn && target_fn && target_fn->declared_effects &&
                !lambda_procedure_effects_fit(source_fn->declared_effects, target_fn->declared_effects)) {
            return STATIC_BOUNDARY_REJECTED;
        }
    }
    // S11.2.1: a literal contract names one value, and a type proves only its
    // carrier: a carrier that fits leaves the value to the runtime check, one
    // that cannot fit rejects. Proving by TypeId let `x: 1 | 2` take any int
    // and let the JIT drop the check on `x: "a"` (LR03-11).
    Item target_literal;
    if (lambda_literal_contract_value(target, &target_literal)) {
        return types_compatible_with_full(source, target, target) ?
            STATIC_BOUNDARY_DEFERRED : STATIC_BOUNDARY_REJECTED;
    }
    return types_compatible_with_full(source, target, target) ?
        STATIC_BOUNDARY_PROVEN : STATIC_BOUNDARY_REJECTED;
}

// See type_contract.hpp. A proven relation is necessary but not sufficient:
// admission also converts. Requiring both sides to be unadorned global scalar
// carriers of the same TypeId makes admission provably the identity. A pure
// error alternative preserves that identity on each outcome; other unions,
// constraints, occurrences and named maps may convert or re-pack. Eliding on PROVEN
// alone and silently skipped the int->float widening in a `var x: float = <int>`
// declaration, which made mbrot/permute/nqueens compute wrong answers.
bool lambda_boundary_is_redundant(Type* source, Type* target) {
    if (!source || !target) return false;
    if (static_boundary_relation(source, target) != STATIC_BOUNDARY_PROVEN) return false;
    if (lambda_type_is_union(source)) {
        TypeBinary* outcomes = (TypeBinary*)source;
        return lambda_boundary_is_redundant(outcomes->left, target) &&
            lambda_boundary_is_redundant(outcomes->right, target);
    }
    if (lambda_type_is_union(target)) {
        TypeBinary* outcomes = (TypeBinary*)target;
        Type* normal = outcomes->left == &TYPE_ERROR ? outcomes->right
            : outcomes->right == &TYPE_ERROR ? outcomes->left : NULL;
        // S7.4.2v3: adding the broad error arm introduces no conversion.
        // Keep numeric-union choice, literal checks and reification intact.
        if (normal) return lambda_boundary_is_redundant(source,
            source->type_id == LMD_TYPE_ERROR ? &TYPE_ERROR : normal);
    }
    if (!is_global_simple_type(source) || !is_global_simple_type(target)) return false;
    return source->type_id == target->type_id;
}

// ---------------------------------------------------------------------------
// D7.1.3 (LR12-24): the conservative `may_defect` fact build_ast needs itself.
// A literal's slot representation is fixed here, before either tier runs, so a
// slot fed by a value that may be a contained defect -- an error its static
// type does not declare -- must be boxed here, or both tiers lay out a native
// lane the error cannot occupy (`{v: f(x)}` stored the error's pointer bits).
// It over-approximates the MIR solve (mir_solve_may_defect): a callee that has
// not completed yet is defect-capable, so no slot the JIT treats as a boxed
// join is laid out as a native lane.
// ---------------------------------------------------------------------------
static bool ast_boundary_cannot_fail(AstNode* source, Type* target) {
    return source && target &&
        lambda_ast_boundary_relation(source, target) == STATIC_BOUNDARY_PROVEN;
}

static StaticBoundaryResult ast_return_boundary_relation(AstFuncNode* function,
        AstNode* source, Type* target, Type* proof_type = NULL) {
    AstNode* value = ast_unwrap_primary(source);
    Type* expected = boundary_unwrap_type(target);
    if (function && value && value->node_type == AST_NODE_IDENT &&
            boundary_type_is_extended(expected, TYPE_KIND_BOUND_REF)) {
        NameEntry* entry = ((LambdaAstIdentNode*)value)->entry;
        for (AstNamedNode* param = function->param; entry && param;
                param = (AstNamedNode*)param->next) {
            if (entry->node != (AstNode*)param || entry->is_var_param ||
                    entry->admission_may_fail) continue;
            Type* contract = boundary_unwrap_type(parameter_boundary_type((TypeParam*)param->type));
            if (!boundary_type_is_extended(contract, TYPE_KIND_BINDER)) break;
            TypeBinder* binder = (TypeBinder*)contract;
            TypeBoundRef* reference = (TypeBoundRef*)expected;
            // S11.4.8v2: this unchanged parameter selected this invocation's T.
            // Parameter identity keeps equal slots in other functions unrelated.
            if (binder->bound != &TYPE_TYPE && binder->slot == reference->slot &&
                    binder->bound == reference->bound &&
                    !ast_body_may_write_entry(function->body, entry, true))
                return STATIC_BOUNDARY_PROVEN;
            break;
        }
    }
    return ast_value_boundary_relation(source, target, proof_type, 0, true);
}

static bool ast_call_may_defect(LambdaAstCallNode* call, AstFuncNode* self);
bool ast_expr_may_defect(AstNode* node, int depth);

static bool ast_call_defect_pred(LambdaAstCallNode* call, void* ctx) {
    (void)ctx;
    return ast_call_may_defect(call, NULL);
}

bool ast_expr_may_defect(AstNode* node, int depth) {
    return ast_value_may_carry_defect(node, ast_call_defect_pred, NULL, depth);
}

// a call's value may be a defect: its admission can fail (S7.7.3), it returns
// through an unverified contract, or its callee may defect -- a callee still
// incomplete here (a forward or mutual call) is defect-capable
static bool ast_call_may_defect(LambdaAstCallNode* call, AstFuncNode* self) {
    if (!call || call->propagate) return false;
    if (call->fn_colour_guard & LAMBDA_COLOUR_GUARD_ARGS) return true;
    AstNode* callee = ast_unwrap_primary_to_leaf(call->function);
    if (callee && callee->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        if (!info) return false;
        if (ast_call_may_force_virtual_content(call)) return true;
        if (sysfunc_originates_defect(info)) return true;
        // S11.4.3: a rejected error operand is the call's value (resolved with
        // the call); any other row passes an operand's error through (S7.9.3)
        if (call->rejected_error_flows) return true;
        if (sysfunc_observes_error(info)) return false;
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            if ((arg->type && lambda_type_has_proven_error(arg->type)) ||
                    ast_expr_may_defect(arg, 1)) return true;
        }
        return false;
    }
    AstFuncNode* target = ast_direct_call_function(call);
    if (!target) {
        // a dynamic call's result is checked only by its declared type
        Type* result = ((AstNode*)call)->type;
        return result && result->type_id != LMD_TYPE_ANY;
    }
    TypeFunc* signature = lambda_type_func_signature(((AstNode*)target)->type);
    if (target != self && (!signature || !signature->defect_known ||
            signature->may_defect)) return true;
    int source_count = ast_linked_node_count(call->argument);
    int count = source_count + (call->pipe_inject ? 1 : 0);
    AstNode* args[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    ast_resolve_call_arguments(call, target, source_count, args);
    TypeParam* parameter = signature ? signature->param : NULL;
    for (int i = 0; i < count && i < LAMBDA_MAX_FUNCTION_ARGS; i++,
            parameter = parameter ? parameter->next : NULL) {
        if (!args[i] || !args[i]->type) continue;
        if (parameter && parameter->has_explicit_contract && parameter->contract_type) {
            if (!ast_boundary_cannot_fail(args[i], parameter->contract_type)) return true;
            // S7.7.3: an argument's error is the call's value unless the
            // parameter admits it
            if (!lambda_type_accepts_error(parameter->contract_type) &&
                    ast_expr_may_defect(args[i], 1)) return true;
        } else if (lambda_type_has_proven_error(args[i]->type) ||
                ast_expr_may_defect(args[i], 1)) {
            return true;
        }
    }
    return false;
}

struct AstDefectScan {
    AstFuncNode* self;
    Type* return_contract;
    bool found;
};

static bool ast_find_defect_origin(AstNode* node, void* data) {
    AstDefectScan* scan = (AstDefectScan*)data;
    if (scan->found) return false;
    switch (node->node_type) {
    case AST_NODE_LET_STAM:
    case AST_NODE_VAR_STAM:
    case AST_NODE_PUB_STAM:
        for (AstNode* d = ((AstLetNode*)node)->declare; d; d = d->next) {
            if (d->node_type != AST_NODE_VARIABLE_DECLARATOR) continue;
            LambdaAstDeclaratorNode* declarator = (LambdaAstDeclaratorNode*)d;
            if (!declarator->declared_type || declarator->is_type_definition) continue;
            if (!declarator->init || !ast_boundary_cannot_fail(declarator->init,
                    declarator->declared_type)) scan->found = true;
        }
        break;
    case AST_NODE_ASSIGN_STAM: {
        AstAssignStamNode* assign = (AstAssignStamNode*)node;
        Type* declared = assign->target_entry ? assign->target_entry->declared_type : NULL;
        if (declared && (!assign->value ||
                !ast_boundary_cannot_fail(assign->value, declared))) scan->found = true;
        break;
    }
    case AST_NODE_RETURN_STAM: {
        AstNode* value = ((AstReturnNode*)node)->value;
        if (scan->return_contract && value && ast_return_boundary_relation(
                scan->self, value, scan->return_contract) != STATIC_BOUNDARY_PROVEN)
            scan->found = true;
        break;
    }
    case AST_NODE_CALL_EXPR:
        scan->found = ast_call_may_defect((LambdaAstCallNode*)node, scan->self);
        break;
    default:
        scan->found = ast_node_originates_defect(node);
        break;
    }
    return !scan->found;
}

// Calls with an error-capable argument have one extra control-flow edge: a
// parameter that excludes error returns that exact Item before its body starts.
// Compare only the successful union members here; the MIR caller guard owns
// the skipped error member, so it must not turn a valid `T | error` call into
// a static parameter mismatch.
static StaticBoundaryResult static_parameter_boundary_relation(Type* source, Type* target) {
    source = boundary_unwrap_type(source);
    // S7.7.3: errors take the caller's skip edge, including nested union members.
    if (source && source->type_id == LMD_TYPE_ERROR) return STATIC_BOUNDARY_PROVEN;
    if (source && source->type_id == LMD_TYPE_ANY && lambda_type_accepts_error(source)) {
        source = lambda_type_remove_error(NULL, source);
    }
    if (lambda_type_is_union(source)) {
        TypeBinary* binary = (TypeBinary*)source;
        StaticBoundaryResult left = static_parameter_boundary_relation(binary->left, target);
        StaticBoundaryResult right = static_parameter_boundary_relation(binary->right, target);
        if (left == STATIC_BOUNDARY_REJECTED || right == STATIC_BOUNDARY_REJECTED) {
            return STATIC_BOUNDARY_REJECTED;
        }
        return left == STATIC_BOUNDARY_PROVEN && right == STATIC_BOUNDARY_PROVEN
            ? STATIC_BOUNDARY_PROVEN : STATIC_BOUNDARY_DEFERRED;
    }
    return static_boundary_relation(source, target);
}

// See type_contract.hpp. The argument check below and the MIR call-site
// boundary both select the argument form through this one entry point.
StaticBoundaryResult lambda_static_boundary_relation(Type* source, Type* target,
        bool call_argument) {
    if (call_argument && source && (source->type_id == LMD_TYPE_TYPE ||
            source->type_id == LMD_TYPE_ANY || source->type_id == LMD_TYPE_ERROR) &&
            lambda_type_accepts_error(source)) return static_parameter_boundary_relation(source, target);
    return static_boundary_relation(source, target);
}

// S11.1.1v3: an empty literal vacuously meets an uncounted array contract.
// This proves admission success only; the runtime still reifies its storage.
static bool empty_array_contract_admits(Type* target) {
    target = unwrap_simple_type_type(target);
    if (lambda_type_is_union(target)) {
        TypeBinary* choice = (TypeBinary*)target;
        return empty_array_contract_admits(choice->left) ||
            empty_array_contract_admits(choice->right);
    }
    LambdaArrayContractInfo info;
    return lambda_array_contract_info(target, &info) &&
        info.array_contract == target && !info.counted_axes;
}

static bool propagated_fill_contract_admits(AstNode* value, Type* target) {
    if (!value || value->node_type != AST_NODE_CALL_EXPR) return false;
    LambdaAstCallNode* call = (LambdaAstCallNode*)value;
    if (!call->propagate || call->pipe_inject) return false;
    AstNode* callee = ast_unwrap_primary_to_leaf(call->function);
    SysFuncInfo* builtin = callee && callee->node_type == AST_NODE_SYS_FUNC
        ? ((AstSysFuncNode*)callee)->fn_info : NULL;
    AstNode* filler = call->argument ? call->argument->next : NULL;
    if (!builtin || builtin->fn != SYSFUNC_FILL || !filler || filler->next ||
            !ast_is_numeric_literal_syntax(filler)) return false;
    target = unwrap_simple_type_type(target);
    LambdaArrayContractInfo info;
    // S7.6.3v3 removes fill's count failure; a numeric literal fixes every
    // successful element. Counted shapes and nullable reads still validate.
    // This proves membership only: runtime admission still reifies storage.
    return lambda_array_contract_info(target, &info) &&
        info.array_contract == target && info.rank == 1 && !info.counted_axes &&
        static_boundary_relation(filler->type, info.immediate_element) ==
            STATIC_BOUNDARY_PROVEN;
}

struct MapFieldBoundaryProof {
    bool may_be_absent;
    StaticBoundaryResult present;
};

// S7.7.2v2: literal values retain their final contracts even when an early,
// conservative storage shape boxed a forward call or a spread (D7.1.3).
static MapFieldBoundaryProof ast_map_field_boundary(AstNode* source,
        ShapeEntry* expected, int depth) {
    MapFieldBoundaryProof proof = {true, STATIC_BOUNDARY_PROVEN};
    AstNode* value = ast_unwrap_primary_to_leaf(source);
    if (!value || depth > 64) return {true, STATIC_BOUNDARY_DEFERRED};
    if (value->node_type != AST_NODE_MAP) {
        Type* type = boundary_unwrap_type(value->type);
        if (!lambda_type_is_concrete_attr_shape(type) || type->type_id != LMD_TYPE_MAP ||
                ((TypeMap*)type)->has_spread) return {true, STATIC_BOUNDARY_DEFERRED};
        ShapeEntry* field = typemap_shape_lookup_last((TypeMap*)type,
            expected->name->str, (int)expected->name->length);
        // Declared records are open: an undeclared key can still be present.
        if (!field || field->ns) return {true, STATIC_BOUNDARY_DEFERRED};
        return {field->is_optional, lambda_type_contract_is_subtype(field->type, expected->type)
            ? STATIC_BOUNDARY_PROVEN : static_boundary_relation(field->type, expected->type)};
    }
    for (AstNode* item = ((AstMapNode*)value)->item; item; item = item->next) {
        AstNamedNode* named = item->node_type == AST_NODE_KEY_EXPR ? (AstNamedNode*)item : NULL;
        if (named && !named->is_spread) {
            if (named->key || !named->name) {
                proof.present = STATIC_BOUNDARY_DEFERRED;
            } else if (named->name->len == expected->name->length &&
                    memcmp(named->name->chars, expected->name->str, named->name->len) == 0) {
                proof = {false, ast_value_boundary_relation(named->as, expected->type, NULL, depth + 1, true)};
            }
        } else {
            MapFieldBoundaryProof spread = ast_map_field_boundary(named ? named->as : item,
                expected, depth + 1);
            // A later optional field can replace, or leave, the earlier value.
            if (!spread.may_be_absent) proof = spread;
            else if (spread.present != STATIC_BOUNDARY_PROVEN) proof.present = STATIC_BOUNDARY_DEFERRED;
        }
    }
    return proof;
}

static bool ast_map_construction_is_total(AstNode* source, int depth) {
    AstNode* value = ast_unwrap_primary_to_leaf(source);
    if (!value || depth > 64) return false;
    if (value->node_type != AST_NODE_MAP) {
        Type* type = boundary_unwrap_type(value->type);
        return type && (type->type_id == LMD_TYPE_MAP || type->type_id == LMD_TYPE_ELEMENT);
    }
    for (AstNode* item = ((AstMapNode*)value)->item; item; item = item->next) {
        AstNamedNode* named = item->node_type == AST_NODE_KEY_EXPR ? (AstNamedNode*)item : NULL;
        if (named && !named->is_spread) {
            Type* key = named->key ? boundary_unwrap_type(named->key->type) : NULL;
            if (named->key && (!key || !is_text_type_id(key->type_id))) return false;
        } else if (!ast_map_construction_is_total(named ? named->as : item, depth + 1)) {
            return false;
        }
    }
    return true;
}

static bool ast_map_boundary_is_proven(AstNode* source, Type* target, int depth) {
    target = boundary_unwrap_type(target);
    if (!target || depth > 64) return false;
    if (lambda_type_is_union(target)) {
        TypeBinary* choice = (TypeBinary*)target;
        return ast_map_boundary_is_proven(source, choice->left, depth + 1) ||
            ast_map_boundary_is_proven(source, choice->right, depth + 1);
    }
    if (boundary_type_is_extended(target, TYPE_KIND_UNARY) &&
            ((TypeUnary*)target)->op == OPERATOR_OPTIONAL)
        return ast_map_boundary_is_proven(source, ((TypeUnary*)target)->operand, depth + 1);
    if (target == &TYPE_MAP) return ast_map_construction_is_total(source, depth);
    if (target->type_id != LMD_TYPE_MAP || !lambda_type_is_concrete_attr_shape(target) ||
            type_nominal_record(target) || ((TypeMap*)target)->has_spread ||
            ((TypeMap*)target)->js_meta) return false;
    // Later fields cannot repair a failed spread or an invalid computed key.
    if (!ast_map_construction_is_total(source, depth)) return false;
    FOR_EACH_MAP_FIELD((TypeMap*)target, field) {
        if (!field->name || field->ns || field->key_kind != NAME_KEY_STRING) return false;
        MapFieldBoundaryProof proof = ast_map_field_boundary(source, field, depth + 1);
        if (proof.present != STATIC_BOUNDARY_PROVEN ||
                (proof.may_be_absent && !field->is_optional)) return false;
    }
    return true;
}

static bool ast_literal_boundary_is_proven(Type* source, Type* target, int depth) {
    target = boundary_unwrap_type(target);
    if (!target || depth > 64) return false;
    if (lambda_type_is_union(target)) {
        TypeBinary* choice = (TypeBinary*)target;
        return ast_literal_boundary_is_proven(source, choice->left, depth + 1) ||
            ast_literal_boundary_is_proven(source, choice->right, depth + 1);
    }
    Item value;
    // S11.2.1: prove exact literal arms without changing storage compatibility.
    return lambda_literal_contract_value(source, &value) &&
        lambda_literal_contract_value(target, &value) && lambda_type_repr_equal(source, target);
}

static StaticBoundaryResult ast_value_boundary_relation(AstNode* source, Type* target,
        Type* proof_type, int depth, bool inspect_expression) {
    // An enclosing return scan may have found a failed spread/call. Successful
    // field proofs must not erase that ordinary-error completion (S7.7.2v2).
    if (proof_type && lambda_type_has_proven_error(proof_type))
        return static_boundary_relation(proof_type, target);
    AstNode* value = ast_unwrap_primary_to_leaf(source);
    Type* expected = boundary_unwrap_type(target);
    // An any field admits a nested map without requiring a record layout.
    if (expected && ((expected->type_id == LMD_TYPE_ANY && lambda_type_accepts_error(expected)) ||
            (lambda_type_is_union(expected) &&
             static_boundary_relation(&TYPE_ANY, expected) == STATIC_BOUNDARY_PROVEN)))
        return static_boundary_relation(proof_type ? proof_type : value ? value->type : NULL, target);
    if (inspect_expression && value && depth < 64 && value->node_type == AST_NODE_CONTENT &&
            !((AstListNode*)value)->procedural_results) {
        if (AstNode* result = ast_content_single_value(((AstListNode*)value)->item))
            return ast_value_boundary_relation(result, target, proof_type, depth + 1, true);
    }
    if (inspect_expression && value && depth < 64 && value->node_type == AST_NODE_IF_EXPR) {
        AstIfNode* branch = (AstIfNode*)value;
        if (ast_value_boundary_relation(branch->then, target, NULL, depth + 1, true) == STATIC_BOUNDARY_PROVEN &&
                ast_value_boundary_relation(branch->otherwise, target, NULL, depth + 1, true) == STATIC_BOUNDARY_PROVEN)
            return STATIC_BOUNDARY_PROVEN;
    }
    if (value && value->node_type == AST_NODE_ARRAY &&
            !((AstListNode*)value)->item && empty_array_contract_admits(target)) {
        return STATIC_BOUNDARY_PROVEN;
    }
    if (propagated_fill_contract_admits(value, target)) return STATIC_BOUNDARY_PROVEN;
    if (value && value->node_type == AST_NODE_MAP && !lambda_type_accepts_error(target) &&
            !ast_map_construction_is_total(value, depth)) return STATIC_BOUNDARY_DEFERRED;
    if (inspect_expression && value && value->node_type == AST_NODE_MAP) {
        if (ast_map_boundary_is_proven(value, target, depth)) return STATIC_BOUNDARY_PROVEN;
        StaticBoundaryResult relation = static_boundary_relation(proof_type ? proof_type : value->type, target);
        // A recipe can still say 'map' after a nested builder failed. Only the
        // field-expression proof can certify the completed record value.
        return relation == STATIC_BOUNDARY_PROVEN ? STATIC_BOUNDARY_DEFERRED : relation;
    }
    if (value && ((inspect_expression && lambda_type_contract_is_subtype(value->type, target)) ||
            ast_literal_boundary_is_proven(value->type, target, depth))) return STATIC_BOUNDARY_PROVEN;
    if (value && value->node_type == AST_NODE_MAP &&
            (inspect_expression || ((TypeMap*)value->type)->has_spread) &&
            ast_map_boundary_is_proven(value, target, depth)) return STATIC_BOUNDARY_PROVEN;
    return static_boundary_relation(proof_type ? proof_type : source ? source->type : NULL,
        target);
}

StaticBoundaryResult lambda_ast_boundary_relation(AstNode* source, Type* target,
        Type* proof_type) {
    return ast_value_boundary_relation(source, target, proof_type, 0, false);
}

static void check_declared_map_literal(Transpiler* tp, LambdaAstDeclaratorNode* declaration,
        TypeMap* expected, int line) {
    AstNode* rhs = ast_unwrap_primary_to_leaf(declaration->init);
    if (!rhs || rhs->node_type != AST_NODE_MAP || !expected ||
            expected == (TypeMap*)&TYPE_MAP) return;
    TypeMap* actual = (TypeMap*)rhs->type;
    if (!actual) return;

    // Runtime-built literals keep spreads/computed keys in the AST, not slots.
    bool has_spread = actual->has_spread;
    FOR_EACH_MAP_FIELD(actual, entry) {
        if (!entry->name) {
            has_spread = true;
            break;
        }
    }
    FOR_EACH_MAP_FIELD(expected, expected_entry) {
        if (!expected_entry->name || !expected_entry->name->str) continue;
        ShapeEntry* actual_entry = typemap_shape_lookup_last(actual,
            expected_entry->name->str, (int)expected_entry->name->length);
        if (!actual_entry) {
            if (!has_spread && !expected_entry->is_optional) {
                record_semantic_error_span(tp, declaration->source_span, ERR_UNDEFINED_FIELD,
                    "map assigned to '%.*s' is missing required field '%.*s'",
                    (int)declaration->name->len, declaration->name->chars,
                    (int)expected_entry->name->length, expected_entry->name->str);
            }
            continue;
        }
        StaticBoundaryResult field_result = static_boundary_relation(actual_entry->type,
            expected_entry->type);
        if (field_result == STATIC_BOUNDARY_REJECTED) {
            char expected_name[128];
            char actual_name[128];
            lambda_type_format_name(expected_entry->type, expected_name, sizeof(expected_name));
            lambda_type_format_name(actual_entry->type, actual_name, sizeof(actual_name));
            record_type_error(tp, line,
                "field '%.*s' of '%.*s' expects %s, but got %s",
                (int)expected_entry->name->length, expected_entry->name->str,
                (int)declaration->name->len, declaration->name->chars,
                expected_name, actual_name);
        }
    }
}

// returns true when the declaration was statically REJECTED (diagnostic
// recorded) — relaxed mode uses that to drop the annotation contract so the
// binding keeps its inferred type instead of lying about its representation
// (SI14: emitting the declared carrier against a rejected value reinterprets
// bits — the observed symptom was a string pointer printed as an int).
static bool check_declaration_static_boundary(Transpiler* tp, LambdaAstDeclaratorNode* declaration,
        Type* expected, int line) {
    if (!declaration || !declaration->init || !expected) return false;
    Type* actual = declaration->init->type;
    StaticBoundaryResult result = static_boundary_relation(actual, expected);
    if (result == STATIC_BOUNDARY_REJECTED) {
        Type* actual_type = boundary_unwrap_type(actual);
        Type* expected_type = boundary_unwrap_type(expected);
        char expected_name[128];
        char actual_name[128];
        lambda_type_format_name(expected_type, expected_name, sizeof(expected_name));
        lambda_type_format_name(actual_type, actual_name, sizeof(actual_name));
        record_type_error(tp, line, "cannot initialize '%.*s' of type %s with %s",
            (int)declaration->name->len, declaration->name->chars,
            expected_name, actual_name);
        return true;
    }
    Type* expected_type = boundary_unwrap_type(expected);
    if (expected_type && expected_type->type_id == LMD_TYPE_MAP) {
        check_declared_map_literal(tp, declaration, (TypeMap*)expected_type, line);
    }
    return false;
}

// Check if a name entry is defined in a scope or any of its descendant scopes (local to function)
// This includes variables declared in while blocks, if blocks, for loops, etc.
bool is_local_to_scope(NameEntry* entry, NameScope* fn_scope) {
    if (!entry) return false;

    // With the entry->scope field, we can now check if the entry's defining scope
    // is fn_scope itself or a descendant of fn_scope (nested block within the function).
    // If yes, the variable is local to this function; if no, it's a capture from outer scope.

    NameScope* entry_scope = entry->scope;
    if (!entry_scope) {
        // Fallback for entries without scope info (shouldn't happen for var/let)
        // Check if entry is directly in fn_scope
        NameEntry* e = fn_scope->first;
        while (e) {
            if (e == entry) return true;
            e = e->next;
        }
        return false;
    }

    // Check if entry_scope is fn_scope or a descendant of fn_scope
    NameScope* scope = entry_scope;
    while (scope) {
        if (scope == fn_scope) return true;
        scope = scope->parent;
    }

    return false;
}

// Check if a name entry is in global scope
bool is_global_entry(NameEntry* entry, NameScope* global_scope) {
    if (!global_scope) return false;
    // Every direct-builder binding records its defining scope. Capture
    // analysis runs once per function, so walking a large module list here
    // would make a chain of top-level functions quadratic.
    if (entry && entry->scope) return entry->scope == global_scope;
    NameEntry* e = global_scope->first;
    while (e) {
        if (e == entry) return true;
        e = e->next;
    }
    return false;
}

static bool is_object_field_entry(NameEntry* entry) {
    return entry && entry->node && entry->node->node_type == AST_NODE_KEY_EXPR;
}

// S8.2.4v3: a subscript key names one position when it is a number -- or a
// nullable one, since a null key reads as absent (S7.1.1v3) -- and then reads
// a single element; any other key may select a collection.
static bool ast_index_key_is_position(AstNode* key) {
    // a literal key is a primary that carries its value (no inner expr)
    AstNode* node = ast_unwrap_primary_to_leaf(key);
    Type* type = node ? node->type : NULL;
    if (type && boundary_type_is_extended(type, TYPE_KIND_UNARY) &&
            ((TypeUnary*)type)->op == OPERATOR_OPTIONAL) {
        type = ((TypeUnary*)type)->operand;
    }
    return type && is_numeric_type_id(type->type_id);
}

// Keys statically known to select a collection: several keys, or a range,
// mask, index array or type. A key typed only at run time is not included, so
// a write through it keeps the element contract and is checked at run time.
static bool ast_index_keys_select(AstNode* field) {
    if (!field) return false;
    if (field->next) return true;
    AstNode* key = ast_unwrap_primary_to_leaf(field);
    if (!key) return false;
    if (key->node_type == AST_NODE_BINARY && ((LambdaAstBinaryNode*)key)->op == OPERATOR_TO) {
        return true;
    }
    TypeId key_type = key->type ? key->type->type_id : LMD_TYPE_ANY;
    // A declared int member can carry a TYPE-tagged annotation in the AST;
    // it remains a positional key, not a type selection (S8.2.4v3).
    if (key_type == LMD_TYPE_TYPE) {
        Type* contract = declared_compound_destination_type(NULL, key, NULL);
        if (contract && is_integer_type_id(contract->type_id)) return false;
    }
    return key_type == LMD_TYPE_RANGE || key_type == LMD_TYPE_ARRAY ||
        key_type == LMD_TYPE_ARRAY_NUM || key_type == LMD_TYPE_TYPE;
}

// Resolve a statically named member/index path from an explicitly annotated
// root.  Inferred map shapes intentionally do not participate: an unannotated
// `var` remains free to evolve its value/shape, while `var p: Person` keeps the
// Person contract across every interior write.
Type* declared_compound_destination_type(Transpiler* tp, AstNode* node,
        const char** destination_label, bool* optional_field) {
    node = ast_unwrap_primary(node);
    if (!node) return NULL;
    if (node->node_type == AST_NODE_IDENT) {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)node;
        return ident->entry ? ident->entry->declared_type : NULL;
    }
    if (node->node_type == AST_NODE_MEMBER_EXPR) {
        LambdaAstFieldNode* member = (LambdaAstFieldNode*)node;
        Type* owner_type = declared_compound_destination_type(tp, member->object, NULL);
        owner_type = lambda_type_nonnull_map_contract(owner_type);
        if (!owner_type || owner_type->type_id != LMD_TYPE_MAP ||
                is_global_simple_type(owner_type) ||
                !member->field || member->field->node_type != AST_NODE_IDENT) {
            return NULL;
        }
        LambdaAstIdentNode* field_name = (LambdaAstIdentNode*)member->field;
        ShapeEntry* field = find_shape_field_by_name((TypeMap*)owner_type,
            field_name->name->chars, field_name->name->len);
        if (field && destination_label) *destination_label = "map member";
        if (field && optional_field) *optional_field = field->is_optional;
        return field ? boundary_unwrap_type(field->type) : NULL;
    }
    if (node->node_type == AST_NODE_INDEX_EXPR) {
        LambdaAstFieldNode* index = (LambdaAstFieldNode*)node;
        Type* owner_type = boundary_unwrap_type(
            declared_compound_destination_type(tp, index->object, NULL));
        if (owner_type && owner_type->type_id == LMD_TYPE_MAP &&
                !is_global_simple_type(owner_type) && index->field && !index->field->next) {
            Item key = ItemNull;
            AstNode* key_node = ast_unwrap_primary(index->field);
            bool literal_key = tp ? ast_static_literal_item(tp, index->field, &key)
                : static_literal_item_from_type(key_node ? key_node->type :
                    index->field->type, &key);
            if (literal_key &&
                    get_type_id(key) == LMD_TYPE_STRING) {
                String* field_name = it2s(key);
                ShapeEntry* field = find_shape_field_by_name((TypeMap*)owner_type,
                    field_name->chars, field_name->len);
                // A literal bracket key resolves to the same shaped field as dot syntax.
                if (field && destination_label) *destination_label = "map member";
                if (field && optional_field) *optional_field = field->is_optional;
                return field ? boundary_unwrap_type(field->type) : NULL;
            }
        }
        // a selection subscript names a collection, not the element (LR07-33)
        if (ast_index_keys_select(index->field)) return NULL;
        if (boundary_type_is_extended(owner_type, TYPE_KIND_UNARY)) {
            TypeUnary* occurrence = (TypeUnary*)owner_type;
            if (occurrence->op == OPERATOR_ARRAY) {
                return boundary_unwrap_type(occurrence->operand);
            }
        }
        if (!owner_type || owner_type->type_id != LMD_TYPE_ARRAY ||
                is_global_simple_type(owner_type)) {
            return NULL;
        }
        TypeArray* array_type = (TypeArray*)owner_type;
        return boundary_unwrap_type(array_type->nested);
    }
    return NULL;
}

static void check_compound_assignment_static_boundary(Transpiler* tp,
        SourceSpan span,
        AstNode* destination, AstNode* value, const char* label) {
    const char* destination_label = label;
    Type* expected = declared_compound_destination_type(tp, destination, &destination_label);
    if (!expected || !value || !value->type) return;
    // A value-producing conversion can return ItemError before this store. Its
    // lowering propagates that error and never mutates the destination, so the
    // assignment boundary must validate only the success constituents.
    Type* success_type = lambda_type_remove_error(tp->pool, value->type);
    if (!success_type || static_boundary_relation(success_type, expected) !=
            STATIC_BOUNDARY_REJECTED) return;
    char expected_name[128];
    char value_name[128];
    lambda_type_format_name(expected, expected_name, sizeof(expected_name));
    lambda_type_format_name(success_type, value_name, sizeof(value_name));
    record_semantic_error_span(tp, span, ERR_TYPE_MISMATCH,
        "cannot assign %s to typed %s of type %s",
        value_name, destination_label, expected_name);
}

static bool same_name_string(String* a, String* b) {
    return a == b || (a && b && a->len == b->len && memcmp(a->chars, b->chars, a->len) == 0);
}

static bool type_exact_match(Type* left, TypeParam* right) {
    if (!left || !right) return true;
    Type* right_full = parameter_boundary_type(right);
    if (!right_full) return true;
    if (right_full->type_id == LMD_TYPE_ANY) return true;
    if (left->type_id != right_full->type_id) return false;
    if (left->kind != right_full->kind) return false;
    if (left->kind == TYPE_KIND_UNARY) {
        TypeUnary* lu = (TypeUnary*)left;
        TypeUnary* ru = (TypeUnary*)right_full;
        Type* lo = lu->operand;
        Type* ro = ru->operand;
        if (lo && lo->type_id == LMD_TYPE_TYPE && lo->kind == TYPE_KIND_SIMPLE) lo = ((TypeType*)lo)->type;
        if (ro && ro->type_id == LMD_TYPE_TYPE && ro->kind == TYPE_KIND_SIMPLE) ro = ((TypeType*)ro)->type;
        return lo && ro && lo->type_id == ro->type_id;
    }
    return true;
}

// Add a capture to the list if not already present
void add_capture(Transpiler* tp, FnCapture** captures, String* name, NameEntry* entry) {
    // Check if already captured
    FnCapture* c = *captures;
    while (c) {
        // aliases can retain two outer binders with the same spelling;
        // capture identity follows their resolved declaration (S9.1.4v2).
        if (entry && c->entry ? c->entry == entry : c->lambda_name == name || (c->lambda_name && name &&
            c->lambda_name->len == name->len &&
            memcmp(c->lambda_name->chars, name->chars, name->len) == 0)) {
            return; // already captured
        }
        c = c->next;
    }

    // Add new capture
    FnCapture* capture = (FnCapture*)pool_calloc(tp->pool, sizeof(FnCapture));
    capture->lambda_name = name;
    capture->name = name ? name->chars : "";
    capture->scope_env_key = capture->name;
    capture->entry = entry;
    capture->scope_env_slot = -1;
    capture->grandparent_slot = -1;
    capture->parent_env_link_slot_override = -1;
    capture->is_mutable = false;
    capture->next = *captures;
    *captures = capture;
}

// Mark an existing capture as mutable (called when assignment to captured var is detected)
void mark_capture_mutable(FnCapture** captures, NameEntry* entry) {
    FnCapture* c = *captures;
    while (c) {
        if (c->entry == entry) {
            c->is_mutable = true;
            return;
        }
        c = c->next;
    }
}

// Records an indexed external binding unless Lambda owns it locally, globally,
// or as an implicit object field. The index has already resolved its identity.
static void capture_indexed_outer_binding(Transpiler* tp, AstFuncNode* fn_node,
        NameScope* global_scope, String* name, NameEntry* entry, bool is_mutable) {
    if (!entry || entry->import || is_object_field_entry(entry) ||
            is_local_to_scope(entry, fn_node->vars) ||
            is_global_entry(entry, global_scope)) return;
    add_capture(tp, &fn_node->captures, name, entry);
    if (is_mutable) mark_capture_mutable(&fn_node->captures, entry);
}

// Both tiers call a constrained type's predicate functions where `is` or a
// match arm names the type, reading each function's captures there, so a
// function naming a local constrained type from an enclosing scope captures
// each outer binding those predicates read (S10.1.7v2: bare names are
// lexical). Names a predicate binds itself stay put; a nested constrained
// type's own predicates are followed, each type once per function, so types
// that name each other cannot recurse without bound.
typedef struct PredicateCaptureScan {
    Transpiler* tp;
    AstFuncNode* fn_node;
    NameScope* global_scope;
    AstNodeId predicate_id;
    ArrayList* seen;          // TypeConstrained* already scanned; lazily made
} PredicateCaptureScan;

static void capture_constraint_reads(PredicateCaptureScan* scan, AstNode* named);

static bool capture_predicate_read_visit(const AstIndex* index, AstNodeId node_id,
        void* context) {
    PredicateCaptureScan* scan = (PredicateCaptureScan*)context;
    AstNode* node = index->nodes[node_id];
    if (!node || node->node_type != AST_NODE_IDENT) return true;
    NameEntry* entry = ast_index_binding(index, index->node_bindings[node_id]);
    AstNodeId definition = entry ? ast_index_find(index, entry->node)
        : AST_NODE_ID_INVALID;
    if (!entry || (definition != AST_NODE_ID_INVALID &&
            ast_index_node_descends(index, definition, scan->predicate_id))) {
        return true;
    }
    capture_indexed_outer_binding(scan->tp, scan->fn_node, scan->global_scope,
        entry->name, entry, false);
    capture_constraint_reads(scan, node);
    return true;
}

static void capture_constraint_reads(PredicateCaptureScan* scan, AstNode* named) {
    TypeConstrained* constrained = ast_constrained_type(named);
    if (!constrained) return;
    if (!scan->seen) scan->seen = arraylist_new(4);
    for (int i = 0; scan->seen && i < scan->seen->length; i++) {
        if (scan->seen->data[i] == constrained) return;
    }
    if (!scan->seen || !arraylist_append(scan->seen, constrained)) return;
    AstNode* predicates[LAMBDA_CONSTRAINT_CHAIN_MAX];
    int count = ast_constrained_type_predicates(constrained, predicates);
    AstIndex* index = &scan->tp->ast_index;
    AstNodeId saved_predicate = scan->predicate_id;
    for (int i = 0; i < count; i++) {
        // an imported type's predicate is not in this index; it reads only
        // its own module's names, which are never captures
        scan->predicate_id = ast_index_find(index, predicates[i]);
        if (scan->predicate_id == AST_NODE_ID_INVALID) continue;
        ast_index_visit_subtree(index, scan->predicate_id,
            capture_predicate_read_visit, scan);
    }
    scan->predicate_id = saved_predicate;
}

static void finish_capture_analysis(Transpiler* tp, AstFuncNode* fn_node) {
    if (!fn_node->analysis)
        fn_node->analysis = (FnAnalysis*)pool_calloc(tp->pool, sizeof(FnAnalysis));
    fn_node->analysis->captures = fn_node->captures;
    // publish the linked capture count before consumers read cached analysis.
    fn_node->analysis->capture_count = ast_capture_count(fn_node->captures);
}

// Analyze one closure from the shared owner-grouped reference table. Callers
// process functions from inner to outer so direct child captures propagate
// without walking a function body again (D8.2.4).
static bool analyze_captures(Transpiler* tp, AstFuncNode* fn_node,
        NameScope* global_scope) {
    if (!tp || !fn_node || !global_scope || !tp->ast_index.graph_published) return false;
    fn_node->captures = nullptr;
    AstIndex* index = &tp->ast_index;
    AstNodeId function_node_id = ast_index_find(index, (AstNode*)fn_node);
    if (function_node_id == AST_NODE_ID_INVALID) return false;
    AstFunctionId function_id = index->owner_functions[function_node_id];
    uint32_t reference_count = 0;
    const AstFunctionReference* references = ast_index_function_references(index,
        function_id, &reference_count);
    PredicateCaptureScan predicate_scan = {};
    predicate_scan.tp = tp;
    predicate_scan.fn_node = fn_node;
    predicate_scan.global_scope = global_scope;
    predicate_scan.predicate_id = AST_NODE_ID_INVALID;
    for (uint32_t i = 0; references && i < reference_count; i++) {
        const AstFunctionReference* reference = &references[i];
        if (!(reference->flags & AST_FUNCTION_REF_FREE)) continue;
        NameEntry* entry = ast_index_binding(index, reference->binding_id);
        capture_indexed_outer_binding(tp, fn_node, global_scope,
            entry ? entry->name : NULL, entry,
            (reference->flags & AST_FUNCTION_REF_WRITE) != 0);
        if (!(reference->flags & AST_FUNCTION_REF_WRITE)) {
            capture_constraint_reads(&predicate_scan, index->nodes[reference->node_id]);
        }
    }
    // annotations are not executable child edges. Their resolved lexical
    // reads still contribute immutable captures, including through aliases.
    for (AstBoundTypeUse* use = fn_node->vars ? fn_node->vars->bound_type_uses : NULL;
            use; use = use->next)
        capture_indexed_outer_binding(tp, fn_node, global_scope,
            use->binder->name, use->binder, false);
    if (predicate_scan.seen) arraylist_free(predicate_scan.seen);
    uint32_t child_count = 0;
    const AstFunctionId* children = ast_index_function_children(index, function_id,
        &child_count);
    for (uint32_t i = 0; children && i < child_count; i++) {
        AstFunctionId child_id = children[i];
        AstNode* child_node = child_id < index->function_count
            ? index->functions[child_id].node : NULL;
        if (!child_node || (child_node->node_type != AST_NODE_FUNC &&
                child_node->node_type != AST_NODE_FUNC_EXPR &&
                child_node->node_type != AST_NODE_PROC)) continue;
        for (FnCapture* capture = ((AstFuncNode*)child_node)->captures;
                capture; capture = capture->next) {
            capture_indexed_outer_binding(tp, fn_node, global_scope,
                capture->lambda_name, capture->entry, false);
        }
    }
    finish_capture_analysis(tp, fn_node);
    return tp->error_count == 0;
}

// S9.1.4v2/D7.2.3: one indexed value-flow graph decides capture mode for
// every tier. Function summaries separate returned values from retained ones.
struct LambdaClosureFlow {
    AstIndex* index;
    ArrayList** edges;
    uint32_t* seen;
    uint32_t* queue;
    uint32_t* returned;
    uint32_t* retained;
    uint8_t* terminates;
    AstNodeId* first_children;
    AstNodeId* next_siblings;
    uint32_t binding_base;
    uint32_t result_base;
    uint32_t rest_base;
    uint32_t sink;
    uint32_t epoch;
    bool failed;
};

static bool result_type_is_scalar(Type* type);

static uint32_t lambda_flow_node(LambdaClosureFlow* flow, AstNode* node) {
    return node ? ast_index_find(flow->index, node) : AST_NODE_ID_INVALID;
}

static uint32_t lambda_flow_binding(LambdaClosureFlow* flow, NameEntry* entry) {
    AstBindingId id = ast_index_find_binding_entry(flow->index, entry);
    return id == AST_BINDING_ID_INVALID ? AST_NODE_ID_INVALID
        : flow->binding_base + id;
}

static bool lambda_flow_edge(LambdaClosureFlow* flow, uint32_t from, uint32_t to) {
    if (from > flow->sink || to > flow->sink || flow->failed) return false;
    ArrayList* edges = flow->edges[from];
    if (!edges) flow->edges[from] = edges = arraylist_new(2);
    if (!edges) { flow->failed = true; return false; }
    void* encoded = (void*)(uintptr_t)(to + 1);
    for (int i = 0; i < edges->length; i++) {
        if (edges->data[i] == encoded) return false;
    }
    if (!arraylist_append(edges, encoded)) flow->failed = true;
    return true;
}

static void lambda_flow_value(LambdaClosureFlow* flow, AstNode* value, uint32_t to) {
    lambda_flow_edge(flow, lambda_flow_node(flow, value), to);
}

static void lambda_flow_reach(LambdaClosureFlow* flow, uint32_t source) {
    if (++flow->epoch == 0) {
        memset(flow->seen, 0, (flow->sink + 1) * sizeof(uint32_t));
        flow->epoch = 1;
    }
    if (source > flow->sink) return;
    uint32_t begin = 0, end = 0;
    flow->queue[end++] = source;
    flow->seen[source] = flow->epoch;
    while (begin < end) {
        ArrayList* edges = flow->edges[flow->queue[begin++]];
        for (int i = 0; edges && i < edges->length; i++) {
            uint32_t next = (uint32_t)(uintptr_t)edges->data[i] - 1;
            if (flow->seen[next] == flow->epoch) continue;
            flow->seen[next] = flow->epoch;
            flow->queue[end++] = next;
        }
    }
}

static bool lambda_flow_reached(LambdaClosureFlow* flow, uint32_t target) {
    return target <= flow->sink && flow->seen[target] == flow->epoch;
}

static AstFuncNode* lambda_capture_region(AstFuncNode* function) {
    for (NameScope* scope = function->vars ? function->vars->parent : NULL;
            scope; scope = scope->parent) {
        AstFuncNode* owner = scope->lambda_function;
        if (owner && owner->node_type != AST_NODE_PROC) return owner;
    }
    return NULL;
}

static void lambda_flow_children(LambdaClosureFlow* flow, uint32_t id,
        uint32_t destination) {
    for (AstNodeId child = flow->first_children[id];
            child != AST_NODE_ID_INVALID;
            child = flow->next_siblings[child]) {
        lambda_flow_edge(flow, child, destination);
    }
}

static void lambda_flow_build_node(LambdaClosureFlow* flow, uint32_t id) {
    AstIndex* index = flow->index;
    AstNode* node = index->nodes[id];
    AstFunctionId owner = index->owner_functions[id];
    uint32_t result = owner < index->function_count
        ? flow->result_base + owner : flow->sink;
    // children precede their parents in this reverse indexed pass. A block
    // that always exits cannot publish values collected before its return.
    bool terminates = ast_node_transfers_control(node) ||
        node->node_type == AST_NODE_BREAK_STAM ||
        node->node_type == AST_NODE_CONTINUE_STAM;
    if (node->node_type == AST_NODE_CONTENT || node->node_type == AST_NODE_LIST) {
        for (AstNode* item = ((AstListNode*)node)->item; item; item = item->next) {
            AstNodeId item_id = lambda_flow_node(flow, item);
            if (item_id != AST_NODE_ID_INVALID && flow->terminates[item_id])
                terminates = true;
        }
    } else if (node->node_type == AST_NODE_IF_EXPR) {
        AstIfNode* branch = (AstIfNode*)node;
        AstNodeId left = lambda_flow_node(flow, branch->then);
        AstNodeId right = lambda_flow_node(flow, branch->otherwise);
        terminates = left != AST_NODE_ID_INVALID && right != AST_NODE_ID_INVALID &&
            flow->terminates[left] && flow->terminates[right];
    }
    flow->terminates[id] = terminates;
    switch (node->node_type) {
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_PROC: {
        AstFuncNode* fn = (AstFuncNode*)node;
        lambda_flow_edge(flow, id, lambda_flow_binding(flow,
            fn->analysis ? fn->analysis->decl_entry : NULL));
        lambda_flow_value(flow, fn->body, result);
        for (FnCapture* cap = fn->captures; cap; cap = cap->next) {
            uint32_t source = lambda_flow_binding(flow, cap->entry);
            lambda_flow_edge(flow, source, id);
            // immutable fn captures cannot carry a live procedure home.
            if (node->node_type != AST_NODE_PROC)
                lambda_flow_edge(flow, source, flow->sink);
        }
        break;
    }
    case AST_NODE_IDENT:
        lambda_flow_edge(flow, lambda_flow_binding(flow,
            ((LambdaAstIdentNode*)node)->entry), id);
        break;
    case AST_NODE_OBJECT_TYPE:
        // a retained type/instance retains its methods, including pn captures;
        // declaration bodies alone do not prove confinement to the factory.
        lambda_flow_children(flow, id, id);
        lambda_flow_edge(flow, id, lambda_flow_binding(flow,
            ((AstObjectTypeNode*)node)->entry));
        break;
    case AST_NODE_OBJECT_LITERAL:
        lambda_flow_edge(flow, lambda_flow_binding(flow,
            ((AstObjectLiteralNode*)node)->type_entry), id);
        lambda_flow_children(flow, id, id);
        break;
    case AST_NODE_VARIABLE_DECLARATOR: {
        LambdaAstDeclaratorNode* decl = (LambdaAstDeclaratorNode*)node;
        lambda_flow_value(flow, decl->init, id);
        lambda_flow_edge(flow, id, lambda_flow_binding(flow, decl->entry));
        break;
    }
    case AST_NODE_DECOMPOSE: {
        AstDecomposeNode* dec = (AstDecomposeNode*)node;
        // projected values can carry closures just as ordinary aliases do.
        for (int i = 0; dec->entries && i < dec->name_count; i++)
            lambda_flow_value(flow, dec->as, lambda_flow_binding(flow, dec->entries[i]));
        break;
    }
    case AST_NODE_PARAM: {
        AstNamedNode* param = (AstNamedNode*)node;
        TypeParam* type = lambda_type_param(param->type);
        if (type) lambda_flow_value(flow, type->default_value,
            lambda_flow_binding(flow, param->entry));
        break;
    }
    case AST_NODE_RETURN_STAM:
        lambda_flow_value(flow, ((AstReturnNode*)node)->value, result);
        break;
    case AST_NODE_ASSIGN_STAM: case AST_NODE_MEMBER_ASSIGN_STAM:
    case AST_NODE_INDEX_ASSIGN_STAM: {
        LambdaAstAssignNode* assign = (LambdaAstAssignNode*)node;
        NameEntry* target = assign->target_entry;
        if (!target && assign->object) {
            AstIdentNode* root = ast_compound_root_ident(assign->object);
            target = root ? root->entry : NULL;
        }
        uint32_t destination = lambda_flow_binding(flow, target);
        lambda_flow_value(flow, assign->value, destination);
        AstFuncNode* current = owner < index->function_count
            ? (AstFuncNode*)index->functions[owner].node : NULL;
        AstFuncNode* region = current && current->node_type == AST_NODE_PROC
            ? lambda_capture_region(current) : current;
        if (!region) region = current;
        if (!target || target->is_var_param ||
                !region || !is_local_to_scope(target, region->vars))
            lambda_flow_value(flow, assign->value, flow->sink);
        break;
    }
    case AST_NODE_LIST: case AST_NODE_CONTENT: {
        if (terminates) break;
        bool proc = owner < index->function_count &&
            index->functions[owner].node->node_type == AST_NODE_PROC;
        AstNode* last = NULL;
        for (AstNode* item = ((AstListNode*)node)->item; item; item = item->next) {
            if (is_declaration_node(item) || ast_block_item_is_statement(item, proc))
                continue;
            if (!proc) lambda_flow_value(flow, item, id);
            last = item;
        }
        if (proc) lambda_flow_value(flow, last, id);
        break;
    }
    case AST_NODE_IF_EXPR:
        if (!ast_is_control_flow_statement(node)) {
            lambda_flow_value(flow, ((AstIfNode*)node)->then, id);
            lambda_flow_value(flow, ((AstIfNode*)node)->otherwise, id);
        }
        break;
    case AST_NODE_BINARY:
        if (!ast_binary_only_reads_operands(((LambdaAstBinaryNode*)node)->op) &&
                !result_type_is_scalar(node->type))
            lambda_flow_children(flow, id, id);
        break;
    case AST_NODE_UNARY:
        if (((AstUnaryNode*)node)->op != OPERATOR_NOT &&
                !result_type_is_scalar(node->type))
            lambda_flow_children(flow, id, id);
        break;
    case AST_NODE_CALL_EXPR:
        // argument edges are installed from summaries after the base graph.
        break;
    case AST_NODE_LOOP:
    case AST_NODE_LET_STAM: case AST_NODE_VAR_STAM: case AST_NODE_PUB_STAM:
    case AST_NODE_TYPE_STAM: case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM:
        break;
    case AST_NODE_START: case AST_NODE_CRUD_STAM: case AST_NODE_PIPE_FILE_STAM:
        lambda_flow_children(flow, id, flow->sink);
        break;
    default:
        if (!result_type_is_scalar(node->type)) lambda_flow_children(flow, id, id);
        break;
    }
}

static bool lambda_flow_calls(LambdaClosureFlow* flow) {
    bool changed = false;
    AstIndex* index = flow->index;
    for (AstNodeId id = 0; id < index->count; id++) {
        AstNode* node = index->nodes[id];
        if (node->node_type != AST_NODE_CALL_EXPR) continue;
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstFuncNode* target = ast_direct_call_function(call);
        AstNodeId target_id = lambda_flow_node(flow, (AstNode*)target);
        if (target_id != AST_NODE_ID_INVALID) {
            AstFunctionId function = index->owner_functions[target_id];
            AstNode* args[LAMBDA_MAX_FUNCTION_ARGS] = {};
            ast_resolve_call_args(call->argument, target,
                ast_linked_node_count(call->argument), args);
            int position = 0;
            for (AstNamedNode* param = target->param; param &&
                    position < LAMBDA_MAX_FUNCTION_ARGS;
                    param = (AstNamedNode*)param->next, position++) {
                uint32_t source = lambda_flow_node(flow, args[position]);
                uint32_t bit = UINT32_C(1) << position;
                if (flow->returned[function] & bit)
                    changed |= lambda_flow_edge(flow, source, id);
                if (flow->retained[function] & bit)
                    changed |= lambda_flow_edge(flow, source, flow->sink);
            }
            if (lambda_type_func_signature(target->type)->is_variadic) {
                // varg() reads an implicit rest input, not the final named param.
                uint32_t bit = UINT32_C(1) << LAMBDA_MAX_FUNCTION_ARGS;
                int argument = 0;
                for (AstNode* arg = call->argument; arg; arg = arg->next, argument++) {
                    if (argument < position) continue;
                    uint32_t source = lambda_flow_node(flow, arg);
                    if (flow->returned[function] & bit)
                        changed |= lambda_flow_edge(flow, source, id);
                    if (flow->retained[function] & bit)
                        changed |= lambda_flow_edge(flow, source, flow->sink);
                }
            }
            if (!result_type_is_scalar(node->type))
                changed |= lambda_flow_edge(flow, lambda_flow_node(flow,
                    call->function), id);
            continue;
        }
        AstNode* callee = ast_unwrap_primary(call->function);
        SysFuncInfo* info = callee && callee->node_type == AST_NODE_SYS_FUNC
            ? ((AstSysFuncNode*)callee)->fn_info : NULL;
        if (info && (info->fn == SYSFUNC_VARG0 || info->fn == SYSFUNC_VARG1)) {
            AstFunctionId owner = index->owner_functions[id];
            if (owner < index->function_count)
                changed |= lambda_flow_edge(flow, flow->rest_base + owner, id);
        }
        JitImportMetadata metadata = {};
        // T0-only builds omit MIR's audited import table. Retain the conservative
        // escape proof there rather than linking a backend into the sandbox.
#ifndef LAMBDA_NO_MIR
        bool audited = info && info->c_func_name &&
            jit_import_get_metadata(info->c_func_name, &metadata) &&
            metadata.reentry_effect == JIT_REENTRY_NO;
#else
        bool audited = false;
#endif
        if (!info) {
            // an unknown callable can return or retain itself as well as args.
            changed |= lambda_flow_edge(flow, lambda_flow_node(flow,
                call->function), flow->sink);
            changed |= lambda_flow_edge(flow, lambda_flow_node(flow,
                call->function), id);
        }
        int position = 0;
        for (AstNode* arg = call->argument; arg; arg = arg->next, position++) {
            uint32_t source = lambda_flow_node(flow, arg);
            JitArgEffect effect = jit_import_arg_effect(&metadata, position);
            if (effect == JIT_ARG_EFFECT_UNKNOWN &&
                    (metadata.flags & JIT_IMPORT_ARGS_BORROWED_AUDITED))
                effect = JIT_ARG_BORROWED;
            // only an explicit borrowed-argument contract proves non-retention.
            bool retained = !audited || effect != JIT_ARG_BORROWED;
            if (retained) changed |= lambda_flow_edge(flow, source, flow->sink);
            if (retained || !result_type_is_scalar(node->type))
                changed |= lambda_flow_edge(flow, source, id);
        }
    }
    return changed;
}

static bool lambda_analyze_capture_permissions(Transpiler* tp) {
    AstIndex* index = &tp->ast_index;
    bool needs_flow = false;
    for (AstFunctionId id = 0; id < index->function_count && !needs_flow; id++) {
        AstFuncNode* fn = (AstFuncNode*)index->functions[id].node;
        AstFuncNode* region = fn->node_type == AST_NODE_PROC
            ? lambda_capture_region(fn) : NULL;
        for (FnCapture* cap = region ? fn->captures : NULL; cap; cap = cap->next)
            if (cap->entry && cap->entry->is_mutable &&
                    ast_scope_function(cap->entry->scope) == region) needs_flow = true;
    }
    LambdaClosureFlow flow = {};
    flow.index = index;
    flow.binding_base = index->count;
    flow.result_base = flow.binding_base + index->binding_count;
    flow.rest_base = flow.result_base + index->function_count;
    flow.sink = flow.rest_base + index->function_count;
    if (needs_flow) {
        // Build the reverse insertion order used by the closure-flow pass
        // from the canonical parent edges. This adjacency dies with the pass.
        flow.first_children = (AstNodeId*)mem_calloc(index->count,
            sizeof(AstNodeId), MEM_CAT_TEMP);
        flow.next_siblings = (AstNodeId*)mem_calloc(index->count,
            sizeof(AstNodeId), MEM_CAT_TEMP);
        flow.edges = (ArrayList**)mem_calloc(flow.sink + 1, sizeof(ArrayList*), MEM_CAT_TEMP);
        flow.seen = (uint32_t*)mem_calloc(flow.sink + 1, sizeof(uint32_t), MEM_CAT_TEMP);
        flow.queue = (uint32_t*)mem_calloc(flow.sink + 1, sizeof(uint32_t), MEM_CAT_TEMP);
        flow.returned = (uint32_t*)mem_calloc(index->function_count, sizeof(uint32_t), MEM_CAT_TEMP);
        flow.retained = (uint32_t*)mem_calloc(index->function_count, sizeof(uint32_t), MEM_CAT_TEMP);
        flow.terminates = (uint8_t*)mem_calloc(index->count, sizeof(uint8_t), MEM_CAT_TEMP);
        flow.failed = !flow.edges || !flow.seen || !flow.queue || !flow.terminates ||
            !flow.first_children || !flow.next_siblings ||
            (index->function_count && (!flow.returned || !flow.retained));
        if (!flow.failed) {
            memset(flow.first_children, 0xff, sizeof(AstNodeId) * index->count);
            for (AstNodeId child = 0; child < index->count; child++) {
                AstNodeId parent = index->parent_ids[child];
                if (parent == AST_NODE_ID_INVALID) continue;
                flow.next_siblings[child] = flow.first_children[parent];
                flow.first_children[parent] = child;
            }
            for (uint32_t id = index->count; id-- > 0;) lambda_flow_build_node(&flow, id);
            bool changed;
            do {
                changed = lambda_flow_calls(&flow);
                for (AstFunctionId id = 0; id < index->function_count; id++) {
                    AstFuncNode* fn = (AstFuncNode*)index->functions[id].node;
                    int position = 0;
                    for (AstNamedNode* param = fn->param; param &&
                            position < LAMBDA_MAX_FUNCTION_ARGS;
                            param = (AstNamedNode*)param->next, position++) {
                        lambda_flow_reach(&flow, lambda_flow_binding(&flow, param->entry));
                        uint32_t bit = UINT32_C(1) << position;
                        if (lambda_flow_reached(&flow, flow.result_base + id) &&
                                !(flow.returned[id] & bit)) {
                            flow.returned[id] |= bit;
                            changed = true;
                        }
                        if ((lambda_flow_reached(&flow, flow.sink) ||
                                (param->entry && param->entry->is_var_param)) &&
                                !(flow.retained[id] & bit)) {
                            flow.retained[id] |= bit;
                            changed = true;
                        }
                    }
                    if (lambda_type_func_signature(fn->type)->is_variadic) {
                        lambda_flow_reach(&flow, flow.rest_base + id);
                        uint32_t bit = UINT32_C(1) << LAMBDA_MAX_FUNCTION_ARGS;
                        if (lambda_flow_reached(&flow, flow.result_base + id) &&
                                !(flow.returned[id] & bit)) {
                            flow.returned[id] |= bit;
                            changed = true;
                        }
                        if (lambda_flow_reached(&flow, flow.sink) &&
                                !(flow.retained[id] & bit)) {
                            flow.retained[id] |= bit;
                            changed = true;
                        }
                    }
                }
            } while (changed && !flow.failed);
        }
    }
    if (!flow.failed) for (AstFunctionId id = 0; id < index->function_count; id++) {
        AstFuncNode* fn = (AstFuncNode*)index->functions[id].node;
        AstFuncNode* region = lambda_capture_region(fn);
        bool confined = needs_flow && fn->node_type == AST_NODE_PROC && region;
        if (confined) {
            lambda_flow_reach(&flow, lambda_flow_node(&flow, (AstNode*)fn));
            AstNodeId region_id = lambda_flow_node(&flow, (AstNode*)region);
            uint32_t region_result = flow.result_base + index->owner_functions[region_id];
            confined = !lambda_flow_reached(&flow, flow.sink) &&
                !lambda_flow_reached(&flow, region_result);
            // a backedge through a live home would construct a reference cycle.
            for (FnCapture* cap = fn->captures; confined && cap; cap = cap->next)
                if (cap->entry && cap->entry->is_mutable &&
                        ast_scope_function(cap->entry->scope) == region &&
                        lambda_flow_reached(&flow, lambda_flow_binding(&flow, cap->entry)))
                    confined = false;
            // an escaping intermediate pn owns snapshots, so its descendants
            // cannot recover the original fn's live home through that boundary.
            for (NameScope* scope = fn->vars->parent; confined && scope;
                    scope = scope->parent) {
                AstFuncNode* ancestor = scope->lambda_function;
                if (ancestor == region) break;
                if (ancestor && ancestor->node_type == AST_NODE_PROC &&
                        !ancestor->analysis->lambda_confined_proc) confined = false;
            }
        }
        fn->analysis->lambda_confined_proc = confined;
        for (FnCapture* cap = fn->captures; cap; cap = cap->next) {
            AstFuncNode* owner = cap->entry ? ast_scope_function(cap->entry->scope) : NULL;
            cap->lambda_live_local = confined && owner == region &&
                cap->entry && cap->entry->is_mutable;
            if (cap->lambda_live_local) {
                cap->entry->lambda_shared_local = true;
                fn->analysis->lambda_uses_shared_homes = true;
                owner->analysis->lambda_uses_shared_homes = true;
            }
            if (cap->is_mutable && ((!cap->entry || !cap->entry->is_mutable) ||
                    (owner && owner->node_type != AST_NODE_PROC && !cap->lambda_live_local)))
                record_semantic_error_span(tp, fn->source_span, ERR_IMMUTABLE_ASSIGNMENT,
                    "cannot mutate captured binding '%.*s'. escaping closures capture immutable snapshots.",
                    (int)cap->lambda_name->len, cap->lambda_name->chars);
        }
    }
    if (flow.edges) for (uint32_t id = 0; id <= flow.sink; id++)
        if (flow.edges[id]) arraylist_free(flow.edges[id]);
    mem_free(flow.edges);
    mem_free(flow.seen);
    mem_free(flow.queue);
    mem_free(flow.returned);
    mem_free(flow.retained);
    mem_free(flow.terminates);
    mem_free(flow.first_children);
    mem_free(flow.next_siblings);
    if (flow.failed) record_semantic_error_span(tp, tp->ast_root->source_span,
        ERR_OUT_OF_MEMORY, "out of memory analyzing closure confinement");
    return !flow.failed && tp->error_count == 0;
}

static void* alloc_ast_storage(Transpiler* tp, size_t size) {
    // Retained nodes are retired together with the Input's pool and arena.
    size += sizeof(LambdaAstBuildState);
    void* bytes = tp->arena ? arena_calloc(tp->arena, size) : pool_calloc(tp->pool, size);
    if (!bytes) {
        tp->build_allocation_failed = true;
        return NULL;
    }
    return (char*)bytes + sizeof(LambdaAstBuildState);
}

AstNode* alloc_ast_node_from_span(Transpiler* tp, AstNodeType node_type,
        SourceSpan span, size_t size) {
    AstNode* node = (AstNode*)alloc_ast_storage(tp, size);
    if (node) ast_init_node(node, node_type, span);
    return node;
}

// A syntax node can carry child links its resolution consumes but the
// retained AST never holds (a declarator's annotation, a function's return
// patterns). They occupy pointer slots allocated past the node's struct.
static AstNode* alloc_syntax_node(Transpiler* tp, AstNodeType type,
        SourceSpan span, size_t size, LambdaSyntaxForm form, int tail_slots) {
    AstNode* node = alloc_ast_node_from_span(tp, type, span,
        size + (size_t)tail_slots * sizeof(void*));
    if (node) lambda_ast_build_state(node).syntax_form = form;
    return node;
}

static inline void** syntax_tail(AstNode* node, size_t size) {
    return (void**)((char*)node + size);
}

void* alloc_const(Transpiler* tp, size_t size) {
    void* bytes = pool_alloc(tp->pool, size);
    memset(bytes, 0, size);
    return bytes;
}

bool is_reserved_identifier_keyword(StrView name) {
    // S16.10.1v2: only capture-real words are barred — those that can begin a
    // construct, so a binding of that name could not be read back where the
    // construct starts. Before this bar, `let type = 1` silently read the base
    // type and `let if = 1` failed at every use. Clause words and infix word
    // operators stay legal; the lexer owns the classification.
    return lambda_lexer_word_bars_binding(name.str, name.length);
}

// S16.10.2 keeps data names open, so only true binding declarations are
// checked. Object-type field entries reach `push_name` as scope helpers for
// bare-field resolution, not as bindings, and `{type: int}` must stay legal.
static bool ast_node_declares_binding(AstNode* node) {
    return node && node->node_type != AST_NODE_KEY_EXPR;
}

NameEntry* lookup_name_in_current_scope(Transpiler* tp, String* name) {
    if (!tp || !tp->current_scope || !name) return NULL;
    return name_scope_lookup_name(tp->current_scope, name);
}

// The current-scope entry that binds exactly this declaration node, if any.
// A declaration is identified by its node, never by its source offset: a REPL
// entry is built with fragment-local spans, so two entries' `fn f` both start
// at byte 0 (S16.7.5), and in a file the offset test registered a duplicate
// `fn` twice and reported its E209 twice.
static NameEntry* lookup_declaration_in_current_scope(Transpiler* tp,
        String* name, const AstNode* node) {
    NameEntry* entry = lookup_name_in_current_scope(tp, name);
    if (!entry || !node) return NULL;
    if (entry->node == node) return entry;
    // the name has several entries only after an E209; scan for this node
    for (entry = tp->current_scope->first; entry; entry = entry->next) {
        if (entry->node == node) return entry;
    }
    return NULL;
}

static void binding_node_set_entry(AstNode* node, NameEntry* entry) {
    if (!node || !entry) return;
    if (node->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        LambdaAstDeclaratorNode* declarator = (LambdaAstDeclaratorNode*)node;
        declarator->entry = entry;
        if (declarator->id && declarator->id->node_type == AST_NODE_IDENT)
            ((LambdaAstIdentNode*)declarator->id)->entry = entry;
    } else if (node->node_type == AST_NODE_PARAM ||
            node->node_type == AST_NODE_KEY_EXPR ||
            node->node_type == AST_NODE_OBJECT_TYPE ||
            node->node_type == AST_NODE_FOR_INDEX) {
        // KEY_EXPR is an object type's field scope-helper (resolve_object_field
        // and the base-inheritance copy). Without the back-pointer its
        // `ShapeEntry::binding` stayed NULL, and MIR's method prologue — which
        // publishes that binding for the field locals it loads from self —
        // registered them under no binding at all. Identifier lowering matches
        // by binding identity, not spelling, so every implicit field read in a
        // method body fell through to "undefined variable" and evaluated as 0
        // on the JIT tier while T0, which resolves object fields by name
        // against `method_self`, returned the right value (LR07-15, SI3v2).
        // local nominal declarations also carry runtime lexical environments;
        // publish their canonical binding before capture/index analysis.
        ((AstNamedNode*)node)->entry = entry;
    }
}

static void function_binding_set_entry(Transpiler* tp, AstNode* node,
        NameEntry* entry) {
    if (!tp || !node || !entry ||
            (node->node_type != AST_NODE_FUNC &&
             node->node_type != AST_NODE_FUNC_EXPR &&
             node->node_type != AST_NODE_PROC)) return;
    AstFuncNode* fn = (AstFuncNode*)node;
    if (!fn->analysis) fn->analysis = (FnAnalysis*)pool_calloc(tp->pool,
        sizeof(FnAnalysis));
    if (fn->analysis) fn->analysis->decl_entry = entry;
}

static String* binding_node_name(AstNode* node) {
    return node->node_type == AST_NODE_VARIABLE_DECLARATOR
        ? ((LambdaAstDeclaratorNode*)node)->name : ((AstNamedNode*)node)->name;
}

static void invalidate_lexical_lookup(Transpiler* tp);

static void append_scope_binding(Transpiler* tp, NameEntry* entry) {
    if (!name_scope_append(tp->pool, tp->current_scope, entry)) {
        record_semantic_error_span(tp, entry->node->source_span, ERR_OUT_OF_MEMORY,
            "out of memory adding a lexical binding");
        return;
    }
    invalidate_lexical_lookup(tp);
}

static void push_name_with_spelling(Transpiler* tp, AstNode* node,
        String* name, AstImportNode* import) {
    if (!tp || !tp->name_pool || !name) return;
    // An imported declaration's AST belongs to its provider and its `String`
    // may therefore be interned in a different name pool. Re-intern the
    // spelling here so this scope's pointer-identity index sees the same key
    // that later identifier reads obtain from the importing pool.
    if (import) {
        name = name_pool_create_strview(tp->name_pool, {name->chars, name->len});
        if (!name) return;
    }
    StrView name_view = {name->chars, name->len};
    bool declares = ast_node_declares_binding(node);
    if (declares && is_reserved_identifier_keyword(name_view)) {
        int line = (int)ast_node_start_point(tp, node).row + 1;
        // S16.10.1: keywords never name bindings; no quoted escape exists,
        // since a quoted use site is a symbol and symbols never implicitly
        // read bindings (S2.4.3). `last` was the original single case.
        record_type_error(tp, line, "Error: '%.*s' is a reserved keyword and cannot be used as a name",
            (int)name_view.length, name_view.str);
    }
    // S12.3.7: a user binding shadows a same-named system function for this
    // module only. Legal and forward-compatible (a new sys func must never
    // change an existing program), but always warned so accidents surface.
    else if (declares && !import && !log_is_disabled() &&
            is_sys_func_name(name_view.str, (int)name_view.length)) {
        log_warn("lambda_shadow_lint: line %d: '%.*s' shadows a system function in this module; "
            "calls here resolve to your definition",
            (int)ast_node_start_point(tp, node).row + 1,
            (int)name_view.length, name_view.str);
    }

    NameEntry* existing = lookup_name_in_current_scope(tp, name);
    if (existing) {
        record_semantic_error_span(tp, node->source_span, ERR_DUPLICATE_DEFINITION,
            "duplicate definition of '%.*s' in the same scope",
            (int)name->len, name->chars);
        // continue anyway to allow further error checking
    }

    NameEntry* entry = lambda_name_entry_alloc(tp->pool);
    entry->name = name;
    entry->node = node;  entry->import = import;
    entry->scope = tp->current_scope;  // track which scope this variable belongs to
    if (node->node_type == AST_NODE_VARIABLE_DECLARATOR || node->node_type == AST_NODE_PARAM) {
        entry->declared_type = node->node_type == AST_NODE_VARIABLE_DECLARATOR
            ? ((LambdaAstDeclaratorNode*)node)->declared_type : ((AstNamedNode*)node)->declared_type;
        entry->has_type_annotation = entry->declared_type != NULL;
    }
    // The builder publishes the canonical declaration binding before any
    // interpreter or MIR pass can consume the function definition (D8.2.4).
    append_scope_binding(tp, entry);
    // An import publishes a local view of a declaration owned by another
    // script. The source AST is shared with that provider, so never rewrite
    // its declaration edge: doing so would redirect both its closure identity
    // and an exported value's module-slot store into the importing scope.
    if (!import) {
        binding_node_set_entry(node, entry);
        function_binding_set_entry(tp, node, entry);
    }
}

void push_name(Transpiler* tp, AstNode* node, AstImportNode* import) {
    push_name_with_spelling(tp, node, binding_node_name(node), import);
}

NameScope* lambda_ast_enter_scope_with_parent(Transpiler* tp,
        NameScope* parent, bool is_proc) {
    NameScope* scope = (NameScope*)pool_calloc(tp->pool, sizeof(NameScope));
    scope->parent = parent;
    scope->is_proc = is_proc;
    tp->current_scope = scope;
    return scope;
}

NameScope* lambda_ast_enter_scope(Transpiler* tp, bool is_proc) {
    return lambda_ast_enter_scope_with_parent(tp, tp->current_scope, is_proc);
}

void lambda_ast_leave_scope(Transpiler* tp, NameScope* scope) {
    if (!scope || tp->current_scope != scope) {
        // A parser lookahead must never mutate a scope. Refusing an unmatched
        // leave protects the parent chain if a future sink abandons a branch.
        log_error("lambda AST scope leave: unmatched scope");
        return;
    }
    tp->current_scope = scope->parent;
}

void lambda_ast_register_name(Transpiler* tp, AstNode* node) {
    push_name(tp, node, NULL);
}

// A function node carries its parameters, return and error patterns, body and
// full declaration span in its syntax tail (LSF_FUNCTION_*). The node itself
// stays the bare forward placeholder until its declaration completes, because
// a call resolved inside the body reads a published param/body as a finished
// signature.
enum {
    LSF_FUNCTION_RETURN, LSF_FUNCTION_ERROR, LSF_FUNCTION_PARAMS,
    LSF_FUNCTION_BODY, LSF_FUNCTION_SPAN, LSF_FUNCTION_TAIL
};

AstFuncNode* build_function_syntax(Transpiler* tp, SourceSpan span,
        StrView name, bool is_proc) {
    // An unnamed function is an arrow/closure: AST_NODE_FUNC_EXPR. Forward
    // declarations always carry a name, so keying on the
    // spelling is safe. Consumers group FUNC_EXPR with FUNC everywhere, so this
    // only restores the distinction the AST already models — it is not a
    // behaviour change.
    bool is_anonymous = name.length == 0;
    AstFuncNode* fn_node = (AstFuncNode*)alloc_syntax_node(tp,
        is_proc ? AST_NODE_PROC : is_anonymous ? AST_NODE_FUNC_EXPR : AST_NODE_FUNC,
        span, sizeof(AstFuncNode), LSF_FUNCTION, LSF_FUNCTION_TAIL);
    // an anonymous function has no name at all — an empty String would print
    // as `(name "")` and read as a named function.
    fn_node->name = is_anonymous ? NULL
        : name_pool_create_strview(tp->name_pool, name);
    return fn_node;
}

// The forward-visible function contract: every reference resolved before the
// body completes keeps the binding identity registered for this node, and
// completion fills these fields in place.
void init_function_placeholder(Transpiler* tp, AstFuncNode* fn_node) {
    bool is_anonymous = fn_node->name == NULL;
    bool is_proc = fn_node->node_type == AST_NODE_PROC;
    fn_node->type = alloc_type(tp->pool, LMD_TYPE_FUNC, sizeof(TypeFunc));
    TypeFunc* fn_type = (TypeFunc*)fn_node->type;
    fn_type->is_anonymous = is_anonymous;
    fn_type->has_effect_summary = true;
    fn_type->is_proc = is_proc;
    fn_type->declared_effects = fn_node->declared_effects;
    fn_type->param = NULL;
    fn_type->param_count = 0;
    fn_type->required_param_count = 0;
    fn_type->is_variadic = false;
    fn_type->error_type = NULL;
    fn_type->can_raise = false;
    fn_type->returned = &TYPE_ANY;
    set_function_return_contract(fn_type,
        is_proc ? &TYPE_ANY : &TYPE_ANY_NO_ERROR, false);
}

// The element type an array item contributes. A spread splices its operand's
// elements, so it contributes their type, never the operand container's: an
// array of two spread int arrays holds ints, not arrays. An operand that is
// not an array with a known element type leaves the array generic (NULL).
static Type* array_item_element_type(AstNode* item) {
    if (item->node_type != AST_NODE_SPREAD) return item->type;
    AstNode* operand = ((AstUnaryNode*)item)->operand;
    Type* container = operand ? operand->type : NULL;
    if (!container || (container->type_id != LMD_TYPE_ARRAY &&
            container->type_id != LMD_TYPE_ARRAY_NUM)) return NULL;
    return ((TypeArray*)container)->nested;
}

// Whether two items' types can share one element type. Array rows agree only
// when their own elements do: `[[1, 2], [3, 4.5]]` once took the first row's
// int elements for every row, so `r[1]` read 4.5 through an int lane.
static bool array_item_types_agree(Type* left, Type* right, int depth) {
    if (left == right) return true;
    if (!left || !right || left->type_id != right->type_id) return false;
    if (left->type_id == LMD_TYPE_NUM_SIZED) return type_num_sized_kind(left) == type_num_sized_kind(right);
    if (left->type_id != LMD_TYPE_ARRAY && left->type_id != LMD_TYPE_ARRAY_NUM) return true;
    // a global simple array type is a bare Type with no `nested`
    bool left_bare = is_global_simple_type(left), right_bare = is_global_simple_type(right);
    if (left_bare || right_bare) return left_bare && right_bare;
    return depth < 16 && array_item_types_agree(((TypeArray*)left)->nested, ((TypeArray*)right)->nested, depth + 1);
}

// An array node holds its item list from the syntax phase.
static void resolve_array(Transpiler* tp, AstArrayNode* ast_node) {
    AstNode* items = ast_node->item;
    for (AstNode* item = items; item; item = item->next) {
        reject_procedural_block_operand(tp, item, "an array element");
    }
    ast_node->type = alloc_type(tp->pool, LMD_TYPE_ARRAY, sizeof(TypeArray));
    TypeArray* type = (TypeArray*)ast_node->type;

    Type* nested_type = NULL;
    bool has_value_item = false;
    for (AstNode* item = items; item; item = item->next) {
        // Let bindings are transparent: they establish a local name but do
        // not occupy a runtime array slot in either parser front end.
        if (item->node_type == AST_NODE_VARIABLE_DECLARATOR) continue;
        Type* item_type = array_item_element_type(item);
        if (!has_value_item) {
            nested_type = item_type;
            has_value_item = true;
        }
        else if (nested_type && !array_item_types_agree(nested_type, item_type, 0)) {
            nested_type = NULL;
        }
        // D7.1.3/S7.8.1: a possible defect keeps the array generic
        if (ast_expr_may_defect(item, 0)) nested_type = NULL;
        type->length++;
    }
    type->nested = nested_type;
}

// Add a namespace binding to the transpiler context
static void add_namespace(Transpiler* tp, String* prefix, Target* target) {
    NamespaceEntry* entry = (NamespaceEntry*)pool_calloc(tp->pool, sizeof(NamespaceEntry));
    entry->prefix = prefix;
    entry->target = target;
    entry->next = tp->namespaces;
    tp->namespaces = entry;
}

// Lookup a namespace by prefix string
// returns the NamespaceEntry if found, NULL if not
static NamespaceEntry* lookup_namespace(Transpiler* tp, String* prefix) {
    NamespaceEntry* entry = tp->namespaces;
    while (entry) {
        if (entry->prefix->len == prefix->len &&
            memcmp(entry->prefix->chars, prefix->chars, prefix->len) == 0) {
            return entry;
        }
        entry = entry->next;
    }
    return NULL;
}

// The qualified symbol a namespace prefix denotes; its node is the member
// expression that spelled it, resolved in place.
static Type* namespace_symbol_type(Transpiler* tp, Target* target, String* field) {
    if (!tp || !field || !target) return NULL;
    size_t total_len = field->len;
    TypeString* sym_type = (TypeString*)alloc_type(tp->pool, LMD_TYPE_SYMBOL,
        sizeof(TypeString));
    sym_type->is_const = 1;
    sym_type->is_literal = 1;
    Symbol* symbol = (Symbol*)pool_alloc(tp->pool, sizeof(Symbol) + total_len + 1);
    symbol->kind = SYMBOL_LAMBDA_NAME;
    symbol->ns = target;
    symbol->len = total_len;
    str_copy(symbol->chars, total_len + 1, field->chars, field->len);
    sym_type->string = (String*)symbol;
    arraylist_append(tp->const_list, symbol);
    sym_type->const_index = tp->const_list->length - 1;
    return (Type*)sym_type;
}

// The same resolved namespace identity serves literal keys, tags and patterns.
Target* lambda_namespace_qualify(Transpiler* tp, StrView spelling, StrView* local) {
    if (!tp->namespaces) return NULL;
    const char* dot = (const char*)memchr(spelling.str, '.', spelling.length);
    if (!dot || dot == spelling.str || dot + 1 == spelling.str + spelling.length) return NULL;
    size_t prefix_length = (size_t)(dot - spelling.str);
    for (NamespaceEntry* entry = tp->namespaces; entry; entry = entry->next) {
        if (entry->prefix->len != prefix_length ||
                memcmp(entry->prefix->chars, spelling.str, prefix_length)) continue;
        if (local) *local = {dot + 1, spelling.length - prefix_length - 1};
        return entry->target;
    }
    return NULL;
}

static AstNode* namespace_key_expr(Transpiler* tp, Target* target, StrView local,
        SourceSpan span) {
    AstPrimaryNode* key = (AstPrimaryNode*)alloc_ast_node_from_span(tp,
        AST_NODE_PRIMARY, span, sizeof(AstPrimaryNode));
    key->type = namespace_symbol_type(tp, target,
        name_pool_create_strview(tp->name_pool, local));
    return (AstNode*)key;
}

static bool resolve_qualified_literal_keys(Transpiler* tp, AstNode* items) {
    if (!tp->namespaces) return false;
    bool computed = false;
    for (AstNode* item = items; item; item = item->next) {
        if (item->node_type != AST_NODE_KEY_EXPR) continue;
        AstNamedNode* named = (AstNamedNode*)item;
        if (!named->name || named->key || named->is_spread) continue;
        StrView source = source_span_text(tp, item->source_span);
        if (source.length && source.str[0] == '\'') continue; // quoted dots are ordinary name data
        StrView local = {};
        Target* target = lambda_namespace_qualify(tp,
            {named->name->chars, named->name->len}, &local);
        if (!target) continue;
        named->key = namespace_key_expr(tp, target, local, item->source_span);
        named->name = name_pool_create_strview(tp->name_pool, local);
        computed = true;
    }
    return computed;
}

static bool resolve_qualified_member_key(Transpiler* tp, AstNode** object,
        AstNode** key, SourceSpan span) {
    if (!tp->namespaces) return false;
    AstNode* receiver = ast_unwrap_primary(*object);
    AstNode* field = ast_unwrap_primary(*key);
    if (!receiver || receiver->node_type != AST_NODE_MEMBER_EXPR ||
            !field || field->node_type != AST_NODE_IDENT) return false;
    LambdaAstFieldNode* qualifier = (LambdaAstFieldNode*)receiver;
    AstNode* prefix = ast_unwrap_primary(qualifier->field);
    if (!prefix || prefix->node_type != AST_NODE_IDENT) return false;
    NamespaceEntry* entry = lookup_namespace(tp, ((LambdaAstIdentNode*)prefix)->name);
    if (!entry) return false;
    String* name = ((LambdaAstIdentNode*)field)->name;
    *object = qualifier->object;
    *key = namespace_key_expr(tp, entry->target, {name->chars, name->len}, span);
    return true;
}

// Forward declaration: check if AST node contains ~ (current_item) reference
bool has_current_item_ref(AstNode* node);

static bool pipe_source_is_sequence(TypeId source_id) {
    return is_sequence_text_type_id(source_id) || source_id == LMD_TYPE_ARRAY ||
        source_id == LMD_TYPE_ARRAY_NUM || source_id == LMD_TYPE_RANGE ||
        source_id == LMD_TYPE_VARRAY || is_map_family_type_id(source_id);
}


static bool strview_matches_string(StrView* view, String* str) {
    return view && str && view->length == str->len &&
        strncmp(view->str, str->chars, view->length) == 0;
}

static void add_jube_module_import(Transpiler* tp, String* module, String* alias) {
    JubeModuleImport* entry = (JubeModuleImport*)pool_calloc(tp->pool, sizeof(JubeModuleImport));
    entry->module = module;
    entry->alias = alias;
    entry->next = tp->jube_module_imports;
    tp->jube_module_imports = entry;
}

#ifndef SIMPLE_SCHEMA_PARSER
static void prepare_ast_jube_modules(Transpiler* tp);
#endif

static const char* registered_jube_module_name(Transpiler* tp, StrView name) {
#ifndef SIMPLE_SCHEMA_PARSER
    char module_name[128];
    if (name.length >= sizeof(module_name)) return NULL;
    str_copy(module_name, sizeof(module_name), name.str, name.length);
    prepare_ast_jube_modules(tp);
    const JubeModuleDef* module = jube_find_static_module(module_name);
    return module ? module->name : NULL;
#else
    (void)tp;
    (void)name;
    return NULL;
#endif
}

// D9.3.4: the built-in lambda.io.<leaf> modules. Each answers to its full
// path only, and its members are the io_<leaf>_* rows.
static const struct { const char* path; const char* module; } io_leaf_modules[] = {
    {"lambda.io.mail", "io_mail"},
    {"lambda.io.secret", "io_secret"},
    {"lambda.io.loopback", "io_loopback"},
    {"lambda.io.sqlite", "io_sqlite"},
    {"lambda.io.rdb", "io_rdb"},
    {"lambda.io.websocket", "io_websocket"},
    {"lambda.io.rtc", "io_rtc"},
    {"lambda.io.discovery", "io_discovery"},
    {"lambda.io.crypto", "io_crypto"},
    {"lambda.io.disk", "io_disk"},
};

static const char* io_leaf_module_path(const char* module) {
    for (const auto& leaf : io_leaf_modules) if (!strcmp(leaf.module, module)) return leaf.path;
    return NULL;
}

// Check if an identifier matches a built-in or descriptor-backed module name,
// or a registered alias for one. Returns the real module name if matched.
static const char* builtin_module_name(StrView name) {
    static const char* const modules[] = {"math", "io", "mcp"};
    if (name.length > 7 && !memcmp(name.str, "lambda.", 7)) {
        if (name.length > 10 && !memcmp(name.str + 7, "io.", 3)) {
            for (const auto& leaf : io_leaf_modules)
                if (strview_equal(&name, leaf.path)) return leaf.module;
        }
        name.str += 7;
        name.length -= 7;
    }
    for (const char* module : modules) if (strview_equal(&name, module)) return module;
    return NULL;
}

static const char* resolve_imported_module(Transpiler* tp, StrView* name) {
    if (const char* builtin = builtin_module_name(*name)) return builtin;
    // check aliases
    if (strview_matches_string(name, tp->builtin_alias_math)) return "math";
    if (strview_matches_string(name, tp->builtin_alias_io)) return "io";
    for (JubeModuleImport* import = tp->jube_module_imports; import; import = import->next) {
        if (import->alias && strview_matches_string(name, import->alias)) return import->module->chars;
    }
    return registered_jube_module_name(tp, *name);
}

// S17.2.1/D9.3.4: split a fully qualified built-in member without creating a
// parallel namespace object. The AST still carries the ordinary member chain;
// calls and constants resolve its complete spelling against the existing
// registry/module rows.
static bool resolve_builtin_module_member(StrView path, const char** module,
        StrView* member) {
    static const struct { StrView prefix; const char* module; } namespaces[] = {
        {{"sys.", 4}, "sys"}, {{"math.", 5}, "math"}, {{"io.", 3}, "io"}, {{"mcp.", 4}, "mcp"},
    };
    if (!path.str || path.length < 4 || !module || !member) return false;
    bool absolute = path.length > 7 && memcmp(path.str, "lambda.", 7) == 0;
    if (!absolute && path.str[0] != 'm' && path.str[0] != 'i') return false;
    while (path.length && (path.str[path.length - 1] == ' ' ||
            path.str[path.length - 1] == '\t' ||
            path.str[path.length - 1] == '\r' ||
            path.str[path.length - 1] == '\n')) {
        path.length--;
    }
    // lambda.io.<leaf>. precedes lambda.io.: a member of a leaf module (D9.3.4)
    if (absolute) {
        if (path.length > 10 && !memcmp(path.str + 7, "io.", 3)) {
            for (const auto& leaf : io_leaf_modules) {
                size_t leaf_len = strlen(leaf.path);
                if (path.length <= leaf_len + 1 || memcmp(path.str, leaf.path, leaf_len) != 0 ||
                        path.str[leaf_len] != '.') continue;
                StrView suffix = {path.str + leaf_len + 1, path.length - leaf_len - 1};
                if (memchr(suffix.str, '.', suffix.length)) return false;
                *module = leaf.module;
                *member = suffix;
                return true;
            }
        }
        path.str += 7;
        path.length -= 7;
    }
    for (const auto& ns : namespaces) {
        size_t prefix_len = ns.prefix.length;
        if (path.length <= prefix_len ||
                memcmp(path.str, ns.prefix.str, prefix_len) != 0) continue;
        StrView suffix = {path.str + prefix_len, path.length - prefix_len};
        // A second dot is a package/member chain, not a built-in export.
        if (memchr(suffix.str, '.', suffix.length)) return false;
        *module = ns.module;
        *member = suffix;
        return true;
    }
    return false;
}

static const char* resolve_builtin_import_module(StrView* module) {
    return builtin_module_name(*module);
}

static SysFuncInfo* lookup_module_prefixed_sys_func(const char* module, StrView* func_name, int arg_count, bool* known_name = NULL) {
    if (!module || !func_name) return NULL;
    char prefixed[128];
    snprintf(prefixed, sizeof(prefixed), "%s_%.*s",
        module, (int)func_name->length, func_name->str);
    StrView prefixed_view = strview_from_cstr(prefixed);
    if (known_name) *known_name = is_sys_func_name(prefixed, (int)prefixed_view.length);
    return arg_count < 0 ? get_unambiguous_sys_func_value(&prefixed_view)
        : get_sys_func_info(&prefixed_view, arg_count);
}

static SysFuncInfo* lookup_global_imported_sys_func(Transpiler* tp, StrView* func_name, int arg_count) {
    const char* modules[] = { NULL, NULL };
    int mod_count = 0;
    if (tp->builtin_import_math) modules[mod_count++] = "math";
    if (tp->builtin_import_io) modules[mod_count++] = "io";
    for (int mi = 0; mi < mod_count; mi++) {
        SysFuncInfo* info = lookup_module_prefixed_sys_func(modules[mi], func_name, arg_count);
        if (info) return info;
    }
    for (JubeModuleImport* import = tp->jube_module_imports; import; import = import->next) {
        if (import->alias) continue;
        SysFuncInfo* info = lookup_module_prefixed_sys_func(import->module->chars, func_name, arg_count);
        if (info) return info;
    }
    return NULL;
}

static SysFuncInfo* lookup_complex_math_builtin(StrView* func_name, int arg_count) {
    static const char* names[] = {"sqrt", "exp", "log", "sin", "cos", "tan"};
    for (int i = 0; i < (int)(sizeof(names) / sizeof(names[0])); i++) {
        if (!strview_equal(func_name, names[i])) continue;
        char qualified_name[16];
        snprintf(qualified_name, sizeof(qualified_name), "math_%s", names[i]);
        StrView qualified_view = strview_from_cstr(qualified_name);
        return get_sys_func_info(&qualified_view, arg_count);
    }
    return NULL;
}

static SysFuncInfo* lookup_builtin_module_member(const char* module,
        StrView* member, int arg_count, bool* known_name = NULL) {
    if (!module || !member) return NULL;
    if (strcmp(module, "sys") == 0) {
        if (known_name) *known_name = is_sys_func_name(member->str, (int)member->length);
        return arg_count < 0 ? get_unambiguous_sys_func_value(member)
            : get_sys_func_info(member, arg_count);
    }
    return lookup_module_prefixed_sys_func(module, member, arg_count, known_name);
}

// S17.8.1: an option name a system function does not define is a compile-time
// error where its options argument is a map literal at the call. Names the
// literal cannot show (a spread) are left to the function's run-time warning.
static void direct_check_literal_options(Transpiler* tp, SysFuncInfo* info,
        AstNode* arguments, int injected) {
    int index = -1;
    if (!sys_func_option_names(info->fn, &index) || index < 0 ||
            info->arg_count <= index) return;
    AstNode* arg = arguments;
    for (int i = injected; arg && i < index; i++) arg = arg->next;
    AstNode* root = ast_unwrap_primary(arg);
    if (!root || root->node_type != AST_NODE_MAP) return;
    // registry names spell a module member with '_' (io_grep is io.grep)
    const char* display = info->name;
    char dotted[64];
    if (strncmp(display, "io_", 3) == 0) {
        snprintf(dotted, sizeof(dotted), "io.%s", display + 3);
        display = dotted;
    }
    for (AstNode* item = ((AstMapNode*)root)->item; item; item = item->next) {
        if (item->node_type != AST_NODE_KEY_EXPR) continue;
        AstNamedNode* option = (AstNamedNode*)item;
        // a spread field (`*: options`) names no option; its keys are checked at run time
        bool spread = option->name && option->name->len == 1 && option->name->chars[0] == '*';
        if (!option->name || spread || sys_func_option_known(info->fn, option->name->chars,
                (size_t)option->name->len)) continue;
        record_semantic_error_span(tp, item->source_span, ERR_INVALID_OPERATION,
            "unknown option '%.*s' for %s (S17.8.1)",
            (int)option->name->len, option->name->chars, display);
    }
}

static bool start_option_name_is(AstNamedNode* option, const char* name) {
    size_t length = strlen(name);
    return option && option->name && option->name->len == (int)length &&
        memcmp(option->name->chars, name, length) == 0;
}

static const char* start_literal_symbol(AstNode* node) {
    while (node && node->node_type == AST_NODE_PRIMARY &&
            ((AstPrimaryNode*)node)->expr) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    if (!node || !node->type || node->type->type_id != LMD_TYPE_SYMBOL ||
            !node->type->is_literal) return NULL;
    Symbol* symbol = (Symbol*)((TypeSymbol*)node->type)->string;
    return symbol ? symbol->chars : NULL;
}

static bool parse_start_options_span(Transpiler* tp, AstNode* options,
        SourceSpan span, StartMode* mode, bool* document_owner) {
    *mode = START_MODE_TASK;
    *document_owner = false;
    if (!options) return true;
    AstNode* root = ast_unwrap_primary(options);
    if (!root || root->node_type != AST_NODE_MAP) {
        record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
            "`start` options must be a map literal");
        return false;
    }

    bool saw_mode = false;
    bool saw_owner = false;
    bool valid = true;
    for (AstNode* item = ((AstMapNode*)root)->item; item; item = item->next) {
        if (item->node_type != AST_NODE_KEY_EXPR) {
            record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                "`start` options cannot use spread fields");
            valid = false;
            continue;
        }
        AstNamedNode* option = (AstNamedNode*)item;
        if (start_option_name_is(option, "owner")) {
            // S13.3.1v2: the only owner a start site can name is the document
            const char* value = start_literal_symbol(option->as);
            if (saw_owner) {
                record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                    "duplicate `start` option 'owner'");
                valid = false;
            } else if (!value || strcmp(value, "document") != 0) {
                record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                    "`start` option 'owner' must be the literal symbol 'document'");
                valid = false;
            } else {
                *document_owner = true;
            }
            saw_owner = true;
            continue;
        }
        if (!start_option_name_is(option, "mode")) {
            record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                "unknown `start` option '%.*s'",
                option->name ? option->name->len : 0,
                option->name ? option->name->chars : "");
            valid = false;
            continue;
        }
        if (saw_mode) {
            record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                "duplicate `start` option 'mode'");
            valid = false;
            continue;
        }
        saw_mode = true;
        const char* value = start_literal_symbol(option->as);
        if (!value) {
            record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                "`start` option 'mode' must be the literal symbol 'task', 'thread', or 'process'");
            valid = false;
        } else if (strcmp(value, "task") == 0) {
            *mode = START_MODE_TASK;
        } else if (strcmp(value, "thread") == 0) {
            *mode = START_MODE_THREAD;
        } else if (strcmp(value, "process") == 0) {
            *mode = START_MODE_PROCESS;
        } else {
            record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                "invalid `start` mode '%s'; expected 'task', 'thread', or 'process'", value);
            valid = false;
        }
    }

    if (valid && *mode == START_MODE_PROCESS) {
        const char* value = "process";
        record_semantic_error_span(tp, span, ERR_NOT_IMPLEMENTED,
            "`start` mode '%s' is not implemented yet; use 'task'", value);
        valid = false;
    }
    return valid;
}

static bool start_has_named_arguments(AstNode* target) {
    for (AstNode* arg = target; arg; arg = arg->next) {
        if (arg->node_type == AST_NODE_NAMED_ARG) return true;
    }
    return false;
}

static void validate_start_parts(Transpiler* tp, AstStartNode* start,
        SourceSpan span, AstNode* target, AstNode* args, AstNode* options,
        LambdaAstCallNode* target_call) {
    TypeFunc* fn_type = target ? lambda_type_func_signature(target->type) : NULL;
    if (!fn_type || !fn_type->is_proc) {
        record_semantic_error_span(tp, span, ERR_INVALID_CALL,
            "`start` first argument must resolve to a procedure (pn)");
        start->type = &TYPE_ERROR;
    }
    if (args && (!args->type || args->type->type_id != LMD_TYPE_ARRAY)) {
        record_semantic_error_span(tp, span, ERR_ARGUMENT_TYPE_MISMATCH,
            "`start` second argument must be an argument array");
        start->type = &TYPE_ERROR;
    }
    if (!parse_start_options_span(tp, options, span, &start->mode, &start->document_owner)) {
        start->type = &TYPE_ERROR;
    }
    AstNode* args_root = args ? ast_unwrap_primary(args) : NULL;
    if (fn_type && args_root && args_root->node_type == AST_NODE_ARRAY) {
        AstArrayNode* literal_args = (AstArrayNode*)args_root;
        for (AstNode* item = literal_args->item; item; item = item->next) {
            if (item->node_type == AST_NODE_VARIABLE_DECLARATOR) {
                record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                    "`start` argument arrays cannot contain declarations");
                start->type = &TYPE_ERROR;
                return;
            }
        }
        LambdaAstCallNode validation_call = *target_call;
        validation_call.argument = literal_args->item;
        if (!lambda_ast_validate_call_arguments(tp, &validation_call, span,
                (int)((TypeArray*)literal_args->type)->length)) {
            start->type = &TYPE_ERROR;
        }
    }
}

static bool validate_lambda_argument_limit(Transpiler* tp,
        SourceSpan span,
        int count, const char* subject) {
    if (count <= LAMBDA_MAX_FUNCTION_ARGS) return true;
    record_semantic_error_span(tp, span, ERR_FUNCTION_ARGUMENT_LIMIT,
        "%s count %d exceeds Core Lambda limit %d; use a rest parameter or an array/map",
        subject, count, LAMBDA_MAX_FUNCTION_ARGS);
    return false;
}

static void direct_note_place_copy_var_borrow(Transpiler* tp, SourceSpan span, AstNode* argument);

static TypeBinder* static_contract_binder_site(Type* type, int depth = 0) {
    if (!type || depth > 64 || type->type_id != LMD_TYPE_TYPE) return NULL;
    if (type->kind == TYPE_KIND_BINDER) return (TypeBinder*)type;
    if (type->kind == TYPE_KIND_UNARY) {
        return static_contract_binder_site(((TypeUnary*)type)->operand, depth + 1);
    }
    if (type->kind == TYPE_KIND_CONSTRAINED) {
        return static_contract_binder_site(((TypeConstrained*)type)->base, depth + 1);
    }
    return NULL;
}

Type* lambda_ast_resolve_binder_contract(Type* type, Type** env, int depth) {
    if (!type || depth > 64 || type->type_id != LMD_TYPE_TYPE) return type;
    if (type->kind == TYPE_KIND_BINDER) return ((TypeBinder*)type)->bound;
    if (type->kind == TYPE_KIND_BOUND_REF) {
        TypeBoundRef* ref = (TypeBoundRef*)type;
        return env && env[ref->slot] ? env[ref->slot] : ref->bound;
    }
    return type;
}

static Type* static_binder_argument_type(AstNode* argument, TypeBinder* binder,
        bool* exact) {
    *exact = true;
    if (!argument || !argument->type || !binder) return NULL;
    Type* candidate = boundary_unwrap_type(argument->type);
    if (binder->bound == &TYPE_TYPE) {
        if (ast_is_explicit_type_value(argument)) return candidate;
        if (lambda_static_boundary_relation(argument->type, &TYPE_TYPE, true) == STATIC_BOUNDARY_REJECTED)
            return NULL;
        // the argument's category is type; its selected inner contract is
        // runtime data and cannot become an exact specialization key.
        *exact = false;
        return &TYPE_ANY;
    }
    // S11.4.8v2/S4.2.2: a value binder selects a type, not a scalar singleton.
    Item literal;
    if (lambda_literal_contract_value(candidate, &literal))
        candidate = lambda_binder_value_type(literal);
    else if (candidate && candidate->is_literal &&
            is_native_param_type_id(candidate->type_id))
        candidate = type_info[candidate->type_id].type;
    LaneStorageDesc admitted = {};
    if (candidate && (candidate->type_id == LMD_TYPE_ANY ||
            (is_native_param_type_id(candidate->type_id) &&
             lambda_type_lane_storage_desc(binder->bound, &admitted) &&
             admitted.base_contract &&
             admitted.base_contract->type_id != candidate->type_id))) {
        // Admission can change the kind before selection. Keep its bound as
        // the caller's approximation, never an exact raw-specialization key.
        *exact = false;
        return binder->bound;
    }
    return candidate;
}

static Type* static_binder_join(Type* left, Type* right) {
    if (!left || !right) return NULL;
    if (left == right) return left;
    LambdaNumericKind left_kind = lambda_numeric_kind_from_type(left);
    LambdaNumericKind right_kind = lambda_numeric_kind_from_type(right);
    if (left_kind != LAMBDA_NUM_INVALID && right_kind != LAMBDA_NUM_INVALID) {
        LambdaNumericKind joined = lambda_numeric_semantic_join(
            lambda_numeric_enter_semantic_domain(left_kind),
            lambda_numeric_enter_semantic_domain(right_kind));
        return joined == LAMBDA_NUM_INVALID ? NULL : lambda_numeric_type_from_kind(joined);
    }
    if (lambda_type_contract_semantically_compatible(right, left)) return left;
    if (lambda_type_contract_semantically_compatible(left, right)) return right;
    return NULL;
}

static bool static_bind_argument(Type** env, bool* written, TypeBinder* binder,
        AstNode* argument, bool require_exact = false, bool* deferred = NULL,
        bool nested_site = false) {
    if (!env || !written || !binder || binder->slot >= LAMBDA_MAX_FUNCTION_ARGS) {
        return false;
    }
    bool exact = false;
    // a nested site observes a subvalue, never the whole array/constraint.
    Type* candidate = nested_site ? binder->bound : static_binder_argument_type(argument, binder, &exact);
    if (!candidate || (require_exact && !exact)) return false;
    if (deferred && !exact) *deferred = true;
    if (!written[binder->slot]) {
        env[binder->slot] = candidate;
        written[binder->slot] = true;
        return true;
    }
    Type* joined = static_binder_join(env[binder->slot], candidate);
    if (!joined) return false;
    env[binder->slot] = joined;
    return true;
}

// A call whose named arguments leave out a required parameter (LR07-19).
// False when compilation stops here.
static bool report_missing_named_parameter(Transpiler* tp, LambdaAstCallNode* call,
        SourceSpan span, AstNamedNode* param) {
    record_semantic_error_span(tp, span, ERR_ARGUMENT_COUNT_MISMATCH,
        "the named arguments leave out required parameter '%.*s'",
        param->name ? (int)param->name->len : 0, param->name ? param->name->chars : "");
    if (should_continue_transpiling(tp)) return true;
    call->type = &TYPE_ERROR;
    return false;
}

static bool validate_duplicate_call_arguments(Transpiler* tp, LambdaAstCallNode* call,
        AstFuncNode* definition) {
    if (!definition || !definition->body) return true;
    bool supplied[LAMBDA_MAX_FUNCTION_ARGS] = {};
    int positional = call->pipe_inject ? 1 : 0;
    if (positional) supplied[0] = true;
    for (AstNode* arg = call->argument; arg; arg = arg->next) {
        int index = positional;
        AstNamedNode* parameter = definition->param;
        if (arg->node_type == AST_NODE_NAMED_ARG) {
            String* name = ((AstNamedNode*)arg)->name;
            for (index = 0; parameter; parameter = (AstNamedNode*)parameter->next, index++) {
                if (parameter->name && name && parameter->name->len == name->len &&
                        memcmp(parameter->name->chars, name->chars, name->len) == 0) break;
            }
            if (!parameter) continue;
        } else {
            // positional arguments fill the next unoccupied slot, as in the
            // shared resolver; named arguments alone can overwrite a slot.
            while (positional < LAMBDA_MAX_FUNCTION_ARGS && supplied[positional]) positional++;
            index = positional;
            for (int i = 0; parameter && i < index; i++) parameter = (AstNamedNode*)parameter->next;
            positional++;
        }
        if (index >= LAMBDA_MAX_FUNCTION_ARGS) continue;
        if (supplied[index]) {
            // normalization must not discard a previously supplied argument.
            record_semantic_error_span(tp, arg->source_span, ERR_ARGUMENT_COUNT_MISMATCH,
                "parameter '%.*s' is supplied more than once",
                parameter && parameter->name ? (int)parameter->name->len : 0,
                parameter && parameter->name ? parameter->name->chars : "");
            return false;
        }
        supplied[index] = true;
    }
    return true;
}

static AstFuncNode* named_call_definition(LambdaAstCallNode* call) {
    return ast_call_has_named_args(call) ? ast_direct_call_function(call) : NULL;
}

static int resolve_call_boundary_arguments(LambdaAstCallNode* call, AstNode* injected,
        AstNode** by_param, AstFuncNode* named_callee) {
    // Each parameter's argument, in parameter order. Named arguments bind by
    // name: walked by position, a direct call naming typed parameters out of
    // order was rejected with E207 (found with LR07-19). A parameter with no
    // argument, or a skipped one (ast_is_omitted_argument), has none to check.
    // S10.1.2v4: the pipe receiver fills slot zero outside the written argument list
    int slot_count = call->pipe_inject ? 1 : 0;
    if (slot_count) by_param[0] = injected;
    if (named_callee) {
        ast_resolve_call_args(call->argument, named_callee,
            ast_linked_node_count(call->argument), by_param, slot_count);
        slot_count = LAMBDA_MAX_FUNCTION_ARGS;
    } else {
        for (AstNode* a = call->argument; a && slot_count < LAMBDA_MAX_FUNCTION_ARGS;
                a = a->next) {
            by_param[slot_count++] = a;
        }
    }
    return slot_count;
}

static int resolve_call_boundary_arguments(LambdaAstCallNode* call, AstNode* injected,
        AstNode** by_param) {
    return resolve_call_boundary_arguments(call, injected, by_param, named_call_definition(call));
}

static bool parameter_short_circuits_argument_error(Transpiler* tp,
        TypeParam* parameter, AstNode* argument) {
    return parameter && argument && !ast_is_omitted_argument(argument) &&
        parameter->contract_type && !lambda_type_accepts_error(parameter->contract_type) &&
        (lambda_type_accepts_error(argument->type) || ordinary_outcome_has_error(tp, argument));
}

// S9.1.3v4: a `var` argument roots at a mutable local binding, and two `var`
// arguments of one call never share a root. Lambda and native procedures share
// these checks (D7.6.3). Returns false only when transpiling must stop.
static bool validate_var_argument_root(Transpiler* tp, SourceSpan diagnostic_span,
        AstNode* arg, int arg_index, NameEntry** roots, int* root_count) {
    AstIdentNode* root = ast_compound_root_ident(arg);
    if (!root || !root->entry || !root->entry->is_mutable) {
        record_semantic_error_span(tp, diagnostic_span, ERR_IMMUTABLE_ASSIGNMENT,
            "argument %d for `var` parameter must be a mutable `var` binding",
            arg_index + 1);
        return should_continue_transpiling(tp);
    }
    // CW31 face 4: a mutable view conflicts through its BASE, so
    // two subviews of one array (or a view and its base) reject at
    // the sanctioned whole-base granularity. Distinct bases stay
    // independent; region-precise checking is the ladder's later rung.
    NameEntry* effective_root = lambda_binding_fields(root->entry).view_base
        ? lambda_binding_fields(root->entry).view_base : root->entry;
    for (int i = 0; i < *root_count; i++) {
        if (roots[i] == effective_root) {
            record_semantic_error_span(tp, diagnostic_span, ERR_IMMUTABLE_ASSIGNMENT,
                roots[i] == root->entry
                    ? "argument %d overlaps another `var` parameter; pass distinct mutable bindings"
                    : "argument %d overlaps another `var` parameter through their shared view base; pass views of distinct arrays",
                arg_index + 1);
            break;
        }
    }
    if (*root_count < 64) roots[(*root_count)++] = effective_root;
    // A `var` call mutates this local root. Record a place-copy
    // root before lowering so both tiers bind an S9.1.2 snapshot.
    direct_note_place_copy_var_borrow(tp, diagnostic_span, arg);
    return true;
}

// D7.6.3 / S9.1.3v4: a plain argument must stay a snapshot while a callee
// writes a `var` place in place. Its value may share storage with the place when
// it reads a borrowed root, or calls a definition that might return one.
// The semantic walker enumerates sibling arguments at their parent even
// when this predicate stops at an identifier.
typedef struct VarAliasScan {
    NameEntry* const* roots;
    int root_count;
    bool found;
} VarAliasScan;

static void var_alias_scan_cb(AstNode* child, void* opaque) {
    VarAliasScan* scan = (VarAliasScan*)opaque;
    if (scan->found || !child) return;
    if (child->node_type == AST_NODE_IDENT) {
        for (int i = 0; i < scan->root_count; i++)
            if (((LambdaAstIdentNode*)child)->entry == scan->roots[i]) scan->found = true;
        return;
    }
    if (child->node_type == AST_NODE_CALL_EXPR) {
        AstNode* callee = ast_unwrap_primary(((LambdaAstCallNode*)child)->function);
        if (!callee || callee->node_type != AST_NODE_SYS_FUNC) {
            scan->found = true;
            return;
        }
    }
    ast_visit_lambda_children(child, var_alias_scan_cb, opaque);
}

static bool argument_may_alias_roots(AstNode* arg, NameEntry* const* roots, int count) {
    VarAliasScan scan = {roots, count, false};
    var_alias_scan_cb(arg, &scan);
    return scan.found;
}

// D7.6.3 / S9.1.3: the plain argument slots of a call with `var` arguments whose
// values may share storage with a borrowed root. A pipe receiver is evaluated
// outside the argument list and stays a snapshot. Native procedures mark these
// values shared before the borrow; a Lambda `pn` borrows a place in place only
// when no slot may alias (LR12-45).
static uint16_t var_alias_capture_mask(AstNode* const* args, const bool* is_var,
        int count, bool pipe_inject, TypeParam* parameter = NULL) {
    NameEntry* roots[LAMBDA_MAX_FUNCTION_ARGS];
    int root_count = 0;
    for (int i = 0; i < count; i++) {
        AstIdentNode* root = is_var[i] && args[i] ? ast_compound_root_ident(args[i]) : NULL;
        if (root && root->entry) roots[root_count++] = root->entry;
    }
    uint16_t mask = pipe_inject ? 1 : 0;
    for (int i = 0; i < count; i++, parameter = parameter ? parameter->next : NULL) {
        if (pipe_inject && !i) continue;
        // S9.1.3v4: a direct Lambda call admits its scalar parameters before
        // the body can write. Reading the same root to compute one cannot
        // expose a container alias, even when the read itself is untyped.
        if (parameter && result_type_is_scalar(parameter_boundary_type(parameter))) continue;
        if (!is_var[i] && args[i] && !ast_is_omitted_argument(args[i]) &&
                argument_may_alias_roots(args[i], roots, root_count))
            mask |= (uint16_t)(1u << i);
    }
    return mask;
}

// D7.6.3: a native procedure's `var` arguments pass the Lambda `pn` checks. The
// type rule is the bound of S9.1.3v4: the place's declared type must conform to
// the registered bound, and the native keeps the value in that type. Only
// places the borrow walker can name travel through a home.
static void validate_native_var_arguments(Transpiler* tp, SourceSpan span,
        LambdaAstCallNode* call, SysFuncInfo* info) {
    NameEntry* roots[64];
    int root_count = 0;
    int index = call->pipe_inject ? 1 : 0;
    if (call->pipe_inject && sysfunc_arg_is_var(info, 0)) {
        record_semantic_error_span(tp, span, ERR_IMMUTABLE_ASSIGNMENT,
            "argument 1 for `var` parameter cannot be a pipe receiver");
        return;
    }
    for (AstNode* arg = call->argument; arg; arg = arg->next, index++) {
        if (!sysfunc_arg_is_var(info, index)) continue;
        AstNode* place = ast_unwrap_primary(arg);
        AstCowPath path = {};
        bool named = place && (place->node_type == AST_NODE_IDENT ||
            (ast_collect_cow_path(&path, place) && path.count > 0 && path.root &&
             path.root->node_type == AST_NODE_IDENT));
        AstIdentNode* root = ast_compound_root_ident(arg);
        if (!named || !root || !root->entry || root->entry->import) {
            record_semantic_error_span(tp, span, ERR_IMMUTABLE_ASSIGNMENT,
                "argument %d for `var` parameter must be a local `var` binding or a member/index place of one",
                index + 1);
            if (!should_continue_transpiling(tp)) return;
            continue;
        }
        if (!validate_var_argument_root(tp, span, arg, index, roots, &root_count)) return;
        Type* bound = sysfunc_var_bound(info, index);
        if (!bound) continue;
        Type* declared = place->node_type == AST_NODE_IDENT ? arg->type :
            declared_compound_destination_type(tp, arg, NULL);
        if (!declared) declared = arg->type;
        if (declared && lambda_static_boundary_relation(declared, bound, true) ==
                STATIC_BOUNDARY_REJECTED) {
            char expected_name[128];
            char actual_name[128];
            lambda_type_format_name(bound, expected_name, sizeof(expected_name));
            lambda_type_format_name(declared, actual_name, sizeof(actual_name));
            record_type_error_code(tp, source_span_start_line(tp, span),
                ERR_ARGUMENT_TYPE_MISMATCH,
                "argument %d for `var` parameter must conform to %s, got %s",
                index + 1, expected_name, actual_name);
            if (!should_continue_transpiling(tp)) return;
        }
    }
    AstNode* slots[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    bool slot_is_var[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    int count = call->pipe_inject ? 1 : 0;
    for (AstNode* arg = call->argument; arg && count < LAMBDA_MAX_FUNCTION_ARGS; arg = arg->next, count++) {
        slots[count] = arg;
        slot_is_var[count] = sysfunc_arg_is_var(info, count);
    }
    call->var_alias_capture_mask = var_alias_capture_mask(slots, slot_is_var, count, call->pipe_inject);
    call->var_alias_proven = true;
}

bool lambda_ast_validate_call_arguments(Transpiler* tp, LambdaAstCallNode* call,
        SourceSpan diagnostic_span, int arg_count, AstNode* injected) {
    // Duplicate, ordering, and required-slot checks use the same definition.
    AstFuncNode* named_callee = named_call_definition(call);
    if (!validate_duplicate_call_arguments(tp, call, named_callee)) return false;
    // S7.5.4: a computed callee error is the call's outcome, before dispatch.
    bool callee_error = call && ordinary_outcome_has_error(tp, call->function);
    if (callee_error) {
        call->parameter_admission_may_fail = true;
        call->type = lambda_type_union_normalized(tp->pool, call->type, &TYPE_ERROR);
    }
    // An unknown callable's actual arity/parameter guards can fail at runtime
    // (S7.7.3), even when its open result normalizes to any.
    TypeFunc* func_type = call && call->function
        ? lambda_type_func_signature(call->function->type) : NULL;
    if (!func_type) {
        AstNode* callee = call ? ast_unwrap_primary(call->function) : NULL;
        if (callee && callee->node_type != AST_NODE_SYS_FUNC &&
                !ast_called_type_target(callee)) {
            call->parameter_admission_may_fail = true;
            call->type = lambda_type_union_normalized(tp->pool, call->type, &TYPE_ERROR);
        }
        return true;
    }
    TypeParam* expected_param = func_type->param;
    // Calls normally succeed. Source points scan from the input head, so only
    // recover this diagnostic value on a failing path (D8.2.4).
    int line = 0;
    NameEntry* var_arg_root_entries[64];
    int var_arg_root_count = 0;
    bool parameter_short_circuits_error = callee_error;
    Type* binder_env[LAMBDA_MAX_FUNCTION_ARGS] = {};
    bool binder_written[LAMBDA_MAX_FUNCTION_ARGS] = {};
    bool binder_deferred = false;
    AstNode* by_param[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    int slot_count = resolve_call_boundary_arguments(call, injected, by_param, named_callee);
    // LR12-45: a place borrow stays in place unless a plain argument may alias it.
    bool slot_is_var[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    bool has_var_slot = false;
    int var_slot = 0;
    for (TypeParam* p = func_type->param; p && var_slot < LAMBDA_MAX_FUNCTION_ARGS; p = p->next, var_slot++)
        has_var_slot |= slot_is_var[var_slot] = p->is_var_param;
    if (has_var_slot) {
        call->var_alias_capture_mask = var_alias_capture_mask(by_param, slot_is_var,
            slot_count < var_slot ? slot_count : var_slot, call->pipe_inject,
            ast_direct_call_function(call) ? func_type->param : NULL);
        call->var_alias_proven = true;
    }

    // Resolve every binder site before checking references. This makes a
    // same-name multi-site join independent of parameter order (TG13v2).
    TypeParam* binder_param = func_type->param;
    for (int binder_index = 0; binder_param && binder_index < slot_count;
            binder_param = binder_param->next, binder_index++) {
        AstNode* binder_arg = by_param[binder_index];
        if (!binder_arg || ast_is_omitted_argument(binder_arg)) continue;
        Type* contract = parameter_boundary_type(binder_param);
        TypeBinder* binder = binder_param->binder ? binder_param->binder :
            static_contract_binder_site(contract);
        if (!binder) continue;
        bool nested = !binder_param->binder && contract != (Type*)binder;
        if (!static_bind_argument(binder_env, binder_written, binder, binder_arg, false, &binder_deferred, nested)) {
            if (!line) line = source_span_start_line(tp, diagnostic_span);
            record_type_error_code(tp, line, ERR_ARGUMENT_TYPE_MISMATCH,
                binder->bound == &TYPE_TYPE
                    ? "argument %d must be an explicit type value"
                    : "argument %d cannot establish binder '%.*s'",
                binder_index + 1,
                binder->name && binder->name->name ? (int)binder->name->name->len : 0,
                binder->name && binder->name->name ? binder->name->name->chars : "");
            if (!should_continue_transpiling(tp)) {
                call->type = &TYPE_ERROR;
                return false;
            }
        }
    }

    // A statically resolved function cannot manufacture missing values. The
    // validator is shared by direct calls and start(pn, literal_args), keeping
    // launch syntax from weakening the ordinary call contract.
    if (ast_called_function_signature_ready(call->function) &&
            (arg_count < func_type->required_param_count ||
             (!func_type->is_variadic && arg_count > func_type->param_count))) {
        // Describe the accepted arity as a RANGE when optional parameters make
        // it one. Reporting only `required_param_count` said "expects 1
        // argument" for `fn g(a, b?)`, which is wrong in both directions — it
        // understates what the function takes and, since S12.3.6 makes optional
        // parameters the sanctioned answer to overloading, it is the shape
        // callers now hit most.
        char expected[64];
        int min_args = func_type->required_param_count;
        int max_args = func_type->param_count;
        if (func_type->is_variadic) {
            snprintf(expected, sizeof(expected), "%d or more arguments", min_args);
        } else if (min_args >= max_args) {
            snprintf(expected, sizeof(expected), "%d argument%s", min_args,
                min_args == 1 ? "" : "s");
        } else {
            snprintf(expected, sizeof(expected), "%d to %d arguments",
                min_args, max_args);
        }
        if (!line) line = source_span_start_line(tp, diagnostic_span);
        record_type_error_code(tp, line, ERR_ARGUMENT_COUNT_MISMATCH,
            "function expects %s, got %d", expected, arg_count);
        if (!should_continue_transpiling(tp)) {
            call->type = &TYPE_ERROR;
            return false;
        }
    }
    // ...nor can named arguments leave a required parameter out: the count
    // above holds when a named optional stands in for it, and the tiers then
    // split, T0 failing the parameter's null and the JIT binding a lane's zero
    AstNamedNode* named_param = named_callee ? named_callee->param : NULL;
    for (int index = 0; named_param && index < LAMBDA_MAX_FUNCTION_ARGS;
            named_param = (AstNamedNode*)((AstNode*)named_param)->next, index++) {
        TypeParam* parameter = (TypeParam*)named_param->type;
        if (by_param[index] || (call->pipe_inject && index == 0) ||
                !parameter || parameter->is_optional) continue;
        if (!report_missing_named_parameter(tp, call, diagnostic_span, named_param)) {
            return false;
        }
    }

    for (int arg_index = 0; expected_param && arg_index < slot_count;
            expected_param = expected_param->next, arg_index++) {
        AstNode* arg = by_param[arg_index];
        if (!arg || ast_is_omitted_argument(arg)) continue;
        if (expected_param->is_var_param) {
            if (!validate_var_argument_root(tp, diagnostic_span, arg, arg_index,
                    var_arg_root_entries, &var_arg_root_count)) {
                call->type = &TYPE_ERROR;
                return false;
            }
            // CW25/E207: a PLACE argument (`f(var m.rows[i])`) carries `any` as
            // its own node type -- a member/index read does not propagate its
            // field's declared type onto the expression (TIG1). Comparing that
            // `any` against an annotated `var` parameter rejected every
            // annotated path borrow. Resolve the declared type THROUGH the path
            // first, using the same walker the assignment side already uses for
            // annotated destinations. This is a resolution, not a relaxation:
            // an unresolvable path, or one whose declared type does not match,
            // still reports below. The exact-match rule stays intact because a
            // callee writes through a borrow and must not see a mismatched
            // representation.
            bool var_place_type_matches = type_exact_match(arg->type, expected_param);
            if (!var_place_type_matches) {
                Type* place_type = declared_compound_destination_type(tp, arg, NULL);
                var_place_type_matches = place_type &&
                    type_exact_match(place_type, expected_param);
            }
            if (!var_place_type_matches) {
                Type* full_type = parameter_boundary_type(expected_param);
                char expected_name[128];
                char actual_name[128];
                lambda_type_format_name(full_type, expected_name, sizeof(expected_name));
                lambda_type_format_name(arg->type, actual_name, sizeof(actual_name));
                if (!line) line = source_span_start_line(tp, diagnostic_span);
                record_type_error_code(tp, line, ERR_ARGUMENT_TYPE_MISMATCH,
                    "argument %d for `var` parameter must match exactly: expected %s, got %s; declare as any[] or use a value parameter",
                    arg_index + 1, expected_name, actual_name);
                if (!should_continue_transpiling(tp)) {
                    call->type = &TYPE_ERROR;
                    return false;
                }
            }
        }
        Type* contract = parameter_boundary_type(expected_param);
        Type* full_type = lambda_ast_resolve_binder_contract(contract, binder_env);
        if (!parameter_short_circuits_error &&
                parameter_short_circuits_argument_error(tp, expected_param, arg)) {
            parameter_short_circuits_error = true;
        }
        // a type-valued expression can supply a binder just like a literal;
        // only a known type literal proves admission without the type boundary.
        StaticBoundaryResult relation = expected_param->binder && ast_is_explicit_type_value(arg)
            ? STATIC_BOUNDARY_PROVEN
            : lambda_static_boundary_relation(arg->type, full_type, true);
        if (binder_deferred && relation == STATIC_BOUNDARY_PROVEN &&
                !expected_param->binder && !static_contract_binder_site(contract) &&
                lambda_type_contract_has_binder(contract, true))
            relation = STATIC_BOUNDARY_DEFERRED;
        if (expected_param->has_explicit_contract &&
                relation == STATIC_BOUNDARY_DEFERRED &&
                !ast_boundary_cannot_fail(arg, full_type)) {
            parameter_short_circuits_error = true;
        }
        bool compatible = relation != STATIC_BOUNDARY_REJECTED;
        if (!compatible) compatible = typed_array_argument_compatible(arg, full_type);
        if (arg->type && !compatible) {
            char expected_name[128];
            char actual_name[128];
            lambda_type_format_contract_name(full_type, expected_name, sizeof(expected_name));
            lambda_type_format_name(arg->type, actual_name, sizeof(actual_name));
            if (!line) line = source_span_start_line(tp, diagnostic_span);
            record_type_error_code(tp, line, ERR_ARGUMENT_TYPE_MISMATCH,
                "argument %d expected %s, got %s",
                arg_index + 1, expected_name, actual_name);
            if (!should_continue_transpiling(tp)) {
                call->type = &TYPE_ERROR;
                return false;
            }
        }
    }
    if (func_type->binder_count) {
        Type* result_contract = function_success_result_type(func_type);
        Type* resolved_result = lambda_ast_resolve_binder_contract(result_contract,
            binder_env);
        if (resolved_result && resolved_result != result_contract) {
            call->type = func_type->can_raise && func_type->error_type
                ? lambda_type_union_normalized(tp->pool, resolved_result,
                    func_type->error_type) : resolved_result;
        }
    }
    if (parameter_short_circuits_error) {
        call->parameter_admission_may_fail = true;
        call->type = lambda_type_union_normalized(tp->pool, call->type, &TYPE_ERROR);
    }
    return true;
}

static NameEntry* lookup_interned_name(Transpiler* tp, String* name);

NameEntry* lookup_name(Transpiler* tp, StrView var_name) {
    if (!tp || !tp->current_scope || !tp->name_pool) return NULL;
    return lookup_interned_name(tp, name_pool_lookup_strview(tp->name_pool, var_name));
}

// A name's resolution decides its node kind, so the resolve pass morphs the
// syntax node in place: the parent keeps its child pointer and the node its
// source span and sibling link. Every kind a node can resolve to must fit the
// allocation its syntax form made.
static void morph_ast_node(AstNode* node, AstNodeType type, size_t allocated) {
    memset((char*)node + sizeof(AstNode), 0, allocated - sizeof(AstNode));
    node->node_type = type;
}

static_assert(sizeof(LambdaAstFieldNode) <= sizeof(LambdaAstIdentNode),
    "an identifier must be able to become a `~.name` member read");
static_assert(sizeof(AstPrimaryNode) <= sizeof(LambdaAstIdentNode),
    "an identifier must be able to become a named constant");
static_assert(sizeof(AstSysFuncNode) <= sizeof(LambdaAstIdentNode),
    "an identifier must be able to become a system function value");
static_assert(sizeof(AstTypeNode) <= sizeof(LambdaAstIdentNode),
    "a base-type word must be able to hold its type node");

// qualified and bare builtin values must publish the same callable contract;
// a return-typed call callee is not a function value (D7.2.1, S12.3.7).
static void set_sys_func_value_type(Transpiler* tp, AstSysFuncNode* node) {
    SysFuncInfo* info = node->fn_info;
    TypeFunc* type = (TypeFunc*)alloc_type(tp->pool, LMD_TYPE_FUNC, sizeof(TypeFunc));
    type->is_variadic = info->arg_count < 0;
    type->param_count = type->is_variadic ? 0 : info->arg_count;
    type->required_param_count = type->is_variadic ? 0 : type->param_count;
    type->returned = info->return_type;
    type->inferred_return = sys_func_success_result_type(tp, info, NULL, NULL);
    set_function_return_contract(type, info->return_type, true);
    type->is_proc = info->is_proc;
    type->has_effect_summary = true;
    LambdaEffectMask bound = sys_func_effect_bound(info);
    type->declared_effects = bound == LAMBDA_EFFECT_UNRESTRICTED ? 0 : bound;
    type->may_acquire_resources = !info->is_proc && bound == LAMBDA_EFFECT_UNRESTRICTED;
    type->can_raise = info->can_raise;
    type->may_return_error = info->may_return_error;
    node->type = (Type*)type;
}

static void resolve_sys_func_value(Transpiler* tp, AstNode* node, size_t allocated,
        SysFuncInfo* info, bool direct_callee = false) {
    morph_ast_node(node, AST_NODE_SYS_FUNC, allocated);
    AstSysFuncNode* sys = (AstSysFuncNode*)node;
    sys->fn_info = info;
    if (direct_callee) node->type = NULL;
    else set_sys_func_value_type(tp, sys);
}

static void init_identifier_syntax(LambdaAstIdentNode* node, SourceSpan span, String* name) {
    ast_init_node(node, AST_NODE_IDENT, span);
    node->name = name;
    node->type = &TYPE_ANY;  // placeholder until the source-order lookup
    lambda_ast_build_state(node).syntax_form = LSF_IDENT;
}

static LambdaAstIdentNode* build_identifier_syntax(Transpiler* tp, SourceSpan span, String* name) {
    // The name already carries the atom's full span and effective type. Only
    // an explicit group needs a wrapper for its different span and scope.
    LambdaAstIdentNode* node = (LambdaAstIdentNode*)alloc_ast_storage(tp, sizeof(LambdaAstIdentNode));
    if (node) init_identifier_syntax(node, span, name);
    return node;
}

static void resolve_identifier(Transpiler* tp, LambdaAstIdentNode* ast_node, NameEntry* entry,
        bool direct_callee = false) {
    SourceSpan span = ast_node->source_span;
    StrView var_name = {ast_node->name->chars, (size_t)ast_node->name->len};

    if (!entry) {
        // Name resolution order for an unbound name: 1) `import math`
        // constants, 2) `~.name` in a body that leaves `~` implicit, 3) system
        // functions. The import is a binding, and S10.1.7v2 reads `~.name` only
        // when no binding claims the name, so `pi` in a match arm stays pi.
        // Global import: resolve math constants (pi, e) when `import math;` is active
        if (tp->builtin_import_math) {
            double const_val = 0.0;
            bool is_math_const = false;
            if (var_name.length == 2 && memcmp(var_name.str, "pi", 2) == 0) {
                const_val = 3.14159265358979323846;
                is_math_const = true;
            } else if (var_name.length == 1 && var_name.str[0] == 'e') {
                const_val = 2.71828182845904523536;
                is_math_const = true;
            }
            if (is_math_const) {
                TypeFloat* ft = (TypeFloat*)alloc_type(tp->pool, LMD_TYPE_FLOAT, sizeof(TypeFloat));
                ft->double_val = const_val;
                arraylist_append(tp->const_list, &ft->double_val);
                ft->const_index = tp->const_list->length - 1;
                ft->is_const = 1;  ft->is_literal = 1;
                morph_ast_node((AstNode*)ast_node, AST_NODE_PRIMARY,
                    sizeof(LambdaAstIdentNode));
                ast_node->type = (Type*)ft;
                return;
            }
        }
        // a bare field name in a body whose `~` may stay implicit reads
        // `~.name`, the innermost current item (S10.1.7v2)
        if (tp->in_that_clause) {
            // create ~ (current item) as the object
            AstNode* current_item = alloc_ast_node_from_span(tp,
                AST_NODE_CURRENT_ITEM, span, sizeof(AstNode));
            current_item->type = alloc_type(tp->pool, LMD_TYPE_ANY, sizeof(Type));
            // use the identifier as the field name (without scope lookup)
            LambdaAstIdentNode* field = (LambdaAstIdentNode*)alloc_ast_node_from_span(tp,
                AST_NODE_IDENT, span, sizeof(LambdaAstIdentNode));
            field->name = ast_node->name;
            field->type = set_type_any(tp, ANY_DYNAMIC_NAME);
            LambdaAstFieldNode* field_node = (LambdaAstFieldNode*)ast_node;
            morph_ast_node((AstNode*)field_node, AST_NODE_MEMBER_EXPR,
                sizeof(LambdaAstIdentNode));
            field_node->object = current_item;
            field_node->field = (AstNode*)field;
            field_node->type = set_type_any(tp, ANY_DYNAMIC_NAME);
            return;
        }
        SysFuncInfo* sys_value = get_unambiguous_sys_func_value(&var_name);
        if (sys_value) {
            resolve_sys_func_value(tp, ast_node, sizeof(LambdaAstIdentNode), sys_value, direct_callee);
            return;
        }
        // ident is used for member access, thus we return TYPE_ANY
        ast_node->type = set_type_any(tp, ANY_DYNAMIC_NAME);
    }
    else {
        // a later top-level alias resolves here, so this reference sees it complete
        if (entry->node && entry->node->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                ((LambdaAstDeclaratorNode*)entry->node)->is_type_definition) {
            lambda_ast_resolve_type_early(tp, entry->node);
            lambda_ast_note_type_reference(entry->node);
        }
        ast_node->entry = entry;
        if (entry->is_binder && lambda_binding_fields(entry).binder) {
            // A binder read is a first-class runtime type value. Its contained
            // type remains the written bound in type position (TG2/TG9), while
            // expression position exposes the `type` carrier from the frame.
            ast_node->type = &TYPE_TYPE;
            return;
        }
        // CW24v2 phase 2: every resolved use of a place-copy binding counts as
        // a read; mutation notes compensate their own target-root read below.
        if (entry->is_place_copy && lambda_binding_fields(entry).place_copy_reads < UINT16_MAX) {
            static_cast<LambdaNameEntry*>(entry)->place_copy_reads++;
        }
        if (entry->import && entry->node->type->type_id != LMD_TYPE_FUNC) {
            // clone and remove is_const flag
            // todo: full type clone
            if (entry->node->type->type_id == LMD_TYPE_TYPE) {
                // for imported type definitions (pub type T = ...), preserve the full TypeType wrapper
                ast_node->type = entry->node->type;
            } else {
                // For container types (array, list, map, element, etc.), use the
                // original type directly to preserve nested type info (e.g.
                // TypeArray::nested). Allocating a bare Type loses this info,
                // causing wrong accessor functions (e.g. array_get vs array_int_get).
                Type* orig = entry->node->type;
                TypeId tid = orig->type_id;
                if (is_container_type_id(tid) || tid == LMD_TYPE_TYPE ||
                        tid == LMD_TYPE_FUNC) {
                    ast_node->type = orig;
                } else {
                    ast_node->type = alloc_type(tp->pool, tid, sizeof(Type));
                    ast_node->type->is_const = 0;
                }
            }
        }
        else {
            ast_node->type = entry->node->type;
            TypeParam* pt = entry->node->node_type == AST_NODE_PARAM
                ? lambda_type_param(entry->node->type) : NULL;
            if (pt) {
                // The compact TypeParam prefix selects the call ABI, but it
                // hid an implicit `any \\ error` in recursive expression typing.
                // Reads must expose the retained source contract so `or` and
                // return inference cannot manufacture a meta-type union.
                ast_node->type = pt->contract_type ? pt->contract_type :
                    (pt->full_type ? pt->full_type : (Type*)pt);
                if (entry->admission_may_fail) {
                    ast_node->type = lambda_type_union_normalized(tp->pool,
                        ast_node->type, &TYPE_ERROR);
                }
            }
            if (!ast_node->type) {
                log_warn("Warning: entry->node->type is null for identifier %.*s, using TYPE_ANY",
                    (int)entry->name->len, entry->name->chars);
                ast_node->type = set_type_any(tp, ANY_LEGACY_UNCLASSIFIED);
            }
            // Special handling: if identifier refers to a type definition, wrap type in TypeType
            else if (entry->node->node_type == AST_NODE_TYPE_STAM) {
                TypeType* type_type = (TypeType*)alloc_type(tp->pool, LMD_TYPE_TYPE, sizeof(TypeType));
                type_type->type = entry->node->type;
                ast_node->type = (Type*)type_type;
            }
            // Handle string/symbol pattern definitions - wrap in TypeType for use in type expressions
            else if (entry->node->node_type == AST_NODE_STRING_PATTERN ||
                     entry->node->node_type == AST_NODE_SYMBOL_PATTERN) {
                TypeType* type_type = (TypeType*)alloc_type(tp->pool, LMD_TYPE_TYPE, sizeof(TypeType));
                type_type->type = entry->node->type;  // TypePattern*
                ast_node->type = (Type*)type_type;
            }
        }
    }
}

// Resolve-time construction (a callee spelled as a type word, a base-type
// word that names a builtin) binds a new name immediately.
AstNode* build_identifier_from_span(Transpiler* tp, SourceSpan span) {
    LambdaAstIdentNode* node = build_identifier_syntax(tp, span,
        name_pool_create_strview(tp->name_pool, source_span_text(tp, span)));
    if (!node) return NULL;
    lambda_ast_build_state(node).syntax_form = LSF_NONE;
    resolve_identifier(tp, node, lookup_interned_name(tp, node->name));
    return node;
}

// RC6/RC17v2: an expression-position string literal's value is a const-pool
// entry, so equal literals should share one `String` and one slot rather than
// allocating per occurrence. The Type keeps its payload — under RC17v2 that is
// the type's identity when the literal appears in type position — but two equal
// literals may point at the same immutable String.
typedef struct StringDedupEntry {
    const char* chars;
    uint32_t len;
    uint8_t is_symbol;
    String* str;
    uint32_t index;
} StringDedupEntry;

static int string_dedup_cmp(const void* a, const void* b, void* udata) {
    const StringDedupEntry* x = (const StringDedupEntry*)a;
    const StringDedupEntry* y = (const StringDedupEntry*)b;
    if (x->len != y->len || x->is_symbol != y->is_symbol) return 1;
    return memcmp(x->chars, y->chars, x->len) == 0 ? 0 : 1;
}

static uint64_t string_dedup_hash(const void* item, uint64_t seed0, uint64_t seed1) {
    const StringDedupEntry* entry = (const StringDedupEntry*)item;
    uint64_t h = hashmap_hash_bytes(entry->chars, entry->len, seed0, seed1);
    return entry->is_symbol ? h ^ UINT64_C(0x9E3779B97F4A7C15) : h;
}

static bool lambda_const_pool_intern_string(Transpiler* tp, String* str,
        bool is_symbol, String** out_str, uint32_t* out_index) {
    if (!tp || !tp->const_list || !str) return false;
    if (!tp->string_dedup) {
        tp->string_dedup = hashmap_new(sizeof(StringDedupEntry), 32, 0, 0,
            string_dedup_hash, string_dedup_cmp, NULL, NULL);
    }
    // A symbol is a `Symbol*` carried in a `String*` slot, and the two layouts
    // differ -- `Symbol` has `ns` where `String` has its flags, so `chars` sits
    // at a different offset. Reading a symbol through the String layout hashes
    // whatever follows `ns`, which silently mismatched and handed back the
    // wrong shared symbol.
    const char* chars = is_symbol ? ((Symbol*)str)->chars : str->chars;
    uint32_t len = is_symbol ? ((Symbol*)str)->len : (uint32_t)str->len;
    StringDedupEntry probe = {chars, len, (uint8_t)(is_symbol ? 1 : 0), NULL, 0};
    if (tp->string_dedup) {
        const StringDedupEntry* found =
            (const StringDedupEntry*)hashmap_get(tp->string_dedup, &probe);
        if (found) { *out_str = found->str; *out_index = found->index; return true; }
    }
    if (!arraylist_append(tp->const_list, str)) return false;
    *out_str = str;
    *out_index = (uint32_t)(tp->const_list->length - 1);
    if (tp->string_dedup) {
        probe.str = str;
        probe.index = *out_index;
        hashmap_set(tp->string_dedup, &probe);
    }
    return true;
}

// literal values and quoted NameKeys decode the same characters (S8.2.2v6).
static String* decode_quoted_content(Transpiler* tp, SourceSpan span,
        const char* content_start, int content_len) {
    StringBuf *str_buf = stringbuf_new(tp->pool);

    for (int i = 0; i < content_len; i++) {
        if (content_start[i] == '\\' && i + 1 < content_len) {
            char escape_char = content_start[i + 1];
            switch (escape_char) {
            case '"':
                stringbuf_append_char(str_buf, '"');
                i++;
                break;
            case '\'':
                stringbuf_append_char(str_buf, '\'');
                i++;
                break;
            case '\\':
                stringbuf_append_char(str_buf, '\\');
                i++;
                break;
            case '/':
                stringbuf_append_char(str_buf, '/');
                i++;
                break;
            case 'b':
                stringbuf_append_char(str_buf, '\b');
                i++;
                break;
            case 'f':
                stringbuf_append_char(str_buf, '\f');
                i++;
                break;
            case 'n':
                stringbuf_append_char(str_buf, '\n');
                i++;
                break;
            case 'r':
                stringbuf_append_char(str_buf, '\r');
                i++;
                break;
            case 't':
                stringbuf_append_char(str_buf, '\t');
                i++;
                break;
            case 'u':
                // Handle Unicode escape sequences: \uXXXX or \u{...}
                if (i + 5 < content_len && content_start[i + 2] != '{') {
                    uint32_t code_point = 0;
                    size_t consumed = 0;
                    if (escape_decode_utf16_escape(content_start + i + 2,
                            (size_t)content_len - (size_t)i - 2, true,
                            &code_point, &consumed)) {
                        stringbuf_append_utf8(str_buf, code_point);
                        i += (int)consumed + 1;  // skip \uXXXX and optional low surrogate
                    } else {
                        log_error("Invalid Unicode escape sequence");
                        stringbuf_append_char(str_buf, '\\');
                        stringbuf_append_char(str_buf, 'u');
                        i++;
                    }
                }
                else if (i + 3 < content_len && content_start[i + 2] == '{') {
                    // \u{...} format (variable length hex digits)
                    const char* hex_start = content_start + i + 3;
                    const char* hex_end = NULL;
                    for (const char* p = hex_start; p < content_start + content_len; p++) {
                        if (*p == '}') {
                            hex_end = p;
                            break;
                        }
                    }
                    if (hex_end && hex_end > hex_start) {
                        StrView hex_source = {hex_start,
                            (size_t)(hex_end - hex_start)};
                        char* hex_str = ast_copy_source_text(tp, hex_source, span);
                        if (!hex_str) return nullptr;
                        char* endptr;
                        uint32_t code_point = strtoul(hex_str, &endptr, 16);
                        if (endptr == hex_str + hex_source.length && code_point <= 0x10FFFF) {
                            stringbuf_append_utf8(str_buf, code_point);
                            i = (hex_end - content_start);  // position at '}'
                        } else {
                            log_error("Invalid Unicode escape: \\u{%s}", hex_str);
                            stringbuf_append_char(str_buf, '\\');
                            stringbuf_append_char(str_buf, 'u');
                            i++;
                        }
                        mem_free(hex_str);
                    } else {
                        log_error("Malformed Unicode escape sequence");
                        stringbuf_append_char(str_buf, '\\');
                        stringbuf_append_char(str_buf, 'u');
                        i++;
                    }
                } else {
                    log_error("Invalid Unicode escape sequence length");
                    stringbuf_append_char(str_buf, '\\');
                    stringbuf_append_char(str_buf, 'u');
                    i++;
                }
                break;
            default:
                // Unknown escape sequence, keep as-is
                log_warn("Unknown escape sequence: \\%c", escape_char);
                stringbuf_append_char(str_buf, '\\');
                stringbuf_append_char(str_buf, escape_char);
                i++;
                break;
            }
        } else {
            stringbuf_append_char(str_buf, content_start[i]);
        }
    }

    // Convert StringBuf to String
    String* str = stringbuf_to_string(str_buf);
    str->flags = 0;
    str->is_ascii = str_is_ascii(str->chars, str->len) ? 1 : 0;
    return str;
}

static Type* build_lit_string_from_span(Transpiler* tp, SourceSpan span,
        LambdaAstLiteralKind kind) {
    // Phase 3: empty strings are values; empty symbol/binary values remain absent.
    // With single-token strings/symbols, we parse the raw token text directly
    // Binary is now a single token: b'content'
    String* str;
    bool is_binary = kind == LAMBDA_AST_LITERAL_BINARY;
    bool is_symbol = kind == LAMBDA_AST_LITERAL_SYMBOL;

    // Handle binary separately — extract content between b' and '
    if (is_binary) {
        TypeBinaryConst* str_type = (TypeBinaryConst*)alloc_type(tp->pool, LMD_TYPE_BINARY, sizeof(TypeBinaryConst));
        str_type->is_const = 1;  str_type->is_literal = 1;

        const char* raw = tp->source + span.start_byte;
        int raw_len = (int)lambda_source_span_length(span);

        // Skip b' prefix (2 chars) and trailing ' (1 char)
        const char* content_start = raw + 2;
        int content_len = raw_len - 3;

        StrBuf* decoded = strbuf_new_cap((size_t)content_len + 1);
        int err_off = 0;
        int decoded_len = decoded ?
            str_binary_payload_decode(content_start, content_len, decoded, &err_off) : -1;
        if (decoded_len < 0) {
            // Binary constants must enter the runtime as bytes; retaining malformed
            // source text here makes every later length/print operation ambiguous.
            record_semantic_error_span(tp, span, ERR_SYNTAX_ERROR,
                "invalid binary literal payload at byte %d", err_off);
            if (decoded) strbuf_free(decoded);
            return &TYPE_ERROR;
        }
        if (decoded_len == 0) {
            strbuf_free(decoded);
            return &LIT_NULL;
        }

        Binary* binary = pool_binary_from_bytes(tp->pool, decoded->str, (size_t)decoded_len);
        str_type->binary = binary;
        strbuf_free(decoded);

        arraylist_append(tp->const_list, binary);
        str_type->const_index = tp->const_list->length - 1;
        return (Type*)str_type;
    }

    int raw_len = (int)lambda_source_span_length(span);
    const char* raw = tp->source + span.start_byte;

    // Determine quote character and content boundaries
    char quote_char = is_symbol ? '\'' : '"';  // symbols use single quotes

    // Skip opening quote
    if (raw_len < 2 || raw[0] != quote_char || raw[raw_len - 1] != quote_char) {
        log_error("Invalid string literal format: %.*s", raw_len, raw);
        return &LIT_NULL;
    }

    const char* content_start = raw + 1;
    int content_len = raw_len - 2;  // exclude both quotes

    // Empty symbol literals are rejected by grammar; keep a null fallback for generated/stale parsers.
    if (content_len == 0) {
        if (is_symbol) {
            return &LIT_NULL;
        }
    }

    TypeString* str_type = (TypeString*)alloc_type(tp->pool,
        is_symbol ? LMD_TYPE_SYMBOL : LMD_TYPE_STRING, sizeof(TypeString));
    str_type->is_const = 1;  str_type->is_literal = 1;

    // Check if there are any escape sequences in the content
    bool has_escape = false;
    for (int i = 0; i < content_len; i++) {
        if (content_start[i] == '\\') {
            has_escape = true;
            break;
        }
    }

    if (!has_escape) {
        // No escapes - simple copy
        if (is_symbol) {
            // Allocate as Symbol (has ns field before chars)
            Symbol* sym = (Symbol*)pool_alloc(tp->pool, sizeof(Symbol) + content_len + 1);
            sym->kind = SYMBOL_LAMBDA_NAME;
            sym->ns = NULL;
            str_copy(sym->chars, content_len + 1, content_start, content_len);
            sym->len = content_len;
            str = (String*)sym;  // store as String* in TypeString (const pool uses raw pointer)
        } else {
            // the quote check above makes content_len nonnegative for StrView.
            str = string_from_strview(strview_init(content_start, (size_t)content_len), tp->pool);
        }
        str_type->string = str;
    }
    else {
        str = decode_quoted_content(tp, span, content_start, content_len);
        if (!str) return &TYPE_ERROR;

        // Escapes can only produce empty solid values through generated/stale parsers.
        if (str->len == 0 && is_symbol) {
            return &LIT_NULL;
        }

        // For symbols, re-allocate as Symbol struct (different layout from String)
        if (is_symbol) {
            int slen = str->len;
            Symbol* sym = (Symbol*)pool_alloc(tp->pool, sizeof(Symbol) + slen + 1);
            sym->kind = SYMBOL_LAMBDA_NAME;
            sym->ns = NULL;
            str_copy(sym->chars, slen + 1, str->chars, slen);
            sym->len = slen;
            str = (String*)sym;  // store as String* in TypeString
        }
        str_type->string = str;
    }
    // share the String and its pool slot with an equal earlier literal (RC6)
    String* pooled = str;
    uint32_t pooled_index = 0;
    if (!lambda_const_pool_intern_string(tp, str, is_symbol, &pooled,
            &pooled_index)) {
        return &LIT_NULL;
    }
    str_type->string = pooled;
    str_type->const_index = (int)pooled_index;
    return (Type*)str_type;
}

static Type* build_lit_datetime_from_span(Transpiler* tp, SourceSpan span) {
    TypeDateTime* dt_type = (TypeDateTime*)alloc_type(tp->pool, LMD_TYPE_DTIME, sizeof(TypeDateTime));
    dt_type->is_const = 1;  dt_type->is_literal = 1;

    // Token is t'...' — skip the t' prefix and trailing '
    const char* raw = tp->source + span.start_byte;
    int raw_len = (int)lambda_source_span_length(span);
    const char* datetime_start = raw + 2;  // skip t'
    int datetime_len = raw_len - 3;        // exclude t' and trailing '

    // Skip leading/trailing whitespace inside the quotes
    while (datetime_len > 0 && *datetime_start == ' ') { datetime_start++; datetime_len--; }
    while (datetime_len > 0 && datetime_start[datetime_len - 1] == ' ') { datetime_len--; }

    // Parse the DateTime string directly using ast_pool
    char* parse_end = NULL;
    DateTime* dt = datetime_parse(tp->pool, datetime_start, DATETIME_PARSE_LAMBDA, &parse_end);

    // Check if parsing was successful
    // On success: dt != NULL and parse_end > datetime_start (parsing progressed)
    // On error: dt == NULL and parse_end == datetime_start (no progress)
    if (!dt || parse_end <= datetime_start) {
        // Fallback to default if parsing fails
        return NULL;
    }

    dt_type->datetime = *dt;

    // Add to const list
    arraylist_append(tp->const_list, &dt_type->datetime);
    dt_type->const_index = tp->const_list->length - 1;
    return (Type*)dt_type;
}

static bool n_literal_is_integer(const char* str);

static bool track_decimal_constant(Transpiler* tp, Decimal* decimal) {
    if (!tp || !decimal) return false;
    if (!tp->decimal_constants) {
        tp->decimal_constants = arraylist_new(4);
    }
    if (!tp->decimal_constants ||
            !arraylist_append(tp->decimal_constants, decimal)) {
        decimal_payload_release(decimal);
        return false;
    }
    return true;
}

static Type* build_lit_float_from_span(Transpiler* tp, SourceSpan span) {
    TypeFloat* item_type = (TypeFloat*)alloc_type(tp->pool, LMD_TYPE_FLOAT, sizeof(TypeFloat));
    // C supports inf and nan
    StrView source = source_span_text(tp, span);
    char* number_text = ast_copy_source_text(tp, source, span);
    if (!number_text) return &TYPE_ERROR;
    const char* num_str = number_text;
    // check if there's sign
    bool has_sign = false;
    if (num_str[0] == '-') { has_sign = true;  num_str++; } // skip the sign
    while (*num_str == ' ' || *num_str == '\t' || *num_str == '\n' || *num_str == '\r') { num_str++; } // skip leading spaces
    // str_to_double_default() does not handle 'inf', 'nan' — add special handling
    // add special handling for "inf", "-inf", "nan"
    if (str_istarts_with_const(num_str, strlen(num_str), "inf")) {
        item_type->double_val = INFINITY;
        if (has_sign) { item_type->double_val = -item_type->double_val; }
    }
    else if (str_istarts_with_const(num_str, strlen(num_str), "nan")) {
        item_type->double_val = NAN;
    }
    else { // normal float parsing
        item_type->double_val = str_to_double_default(num_str, strlen(num_str), 0.0);
        if (has_sign) { item_type->double_val = -item_type->double_val; }
    }
    arraylist_append(tp->const_list, &item_type->double_val);
    item_type->const_index = tp->const_list->length - 1;
    item_type->is_const = 1;  item_type->is_literal = 1;
    mem_free(number_text);
    return (Type*)item_type;
}

static Type* build_lit_decimal_poison_from_span(Transpiler* tp,
        SourceSpan span) {
    StrView source = source_span_text(tp, span);
    const char* spelling = strview_equal(&source, "decimal.inf") ? "Infinity" : "NaN";
    TypeDecimal* item_type = (TypeDecimal*)alloc_type(tp->pool, LMD_TYPE_DECIMAL,
        sizeof(TypeDecimal));
    Decimal* decimal = (Decimal*)pool_alloc(tp->pool, sizeof(Decimal));
    if (!decimal) return &TYPE_ERROR;
    mpd_t* value = decimal_parse_str(spelling, decimal_fixed_context());
    if (!decimal_take_mpd(decimal, DECIMAL_FIXED, value)) return &TYPE_ERROR;
    if (!track_decimal_constant(tp, decimal)) return &TYPE_ERROR;
    item_type->decimal = decimal;
    arraylist_append(tp->const_list, decimal);
    item_type->const_index = tp->const_list->length - 1;
    item_type->is_const = 1;
    item_type->is_literal = 1;
    return (Type*)item_type;
}

static Type* build_lit_named_value_from_span(Transpiler* tp,
        SourceSpan span) {
    StrView text = source_span_text(tp, span);
    if (strview_equal(&text, "true") || strview_equal(&text, "false")) return &LIT_BOOL;
    if (strview_equal(&text, "decimal.inf") || strview_equal(&text, "decimal.nan")) {
        return build_lit_decimal_poison_from_span(tp, span);
    }
    return build_lit_float_from_span(tp, span);
}

static Type* build_lit_imaginary_from_span(Transpiler* tp,
        SourceSpan span) {
    StrView source = source_span_text(tp, span);
    if (source.length < 2 || source.str[source.length - 1] != 'j') return &TYPE_ERROR;
    char* coefficient = mem_dup_n(source.str, source.length - 1, MEM_CAT_AST);
    if (!coefficient) return &TYPE_ERROR;

    double imag = 0.0;
    if (strcmp(coefficient, "inf") == 0) imag = INFINITY;
    else if (strcmp(coefficient, "nan") == 0) imag = NAN;
    else imag = str_to_double_default(coefficient, source.length - 1, 0.0);
    mem_free(coefficient);

    TypeComplex* item_type = (TypeComplex*)alloc_type(tp->pool, LMD_TYPE_COMPLEX, sizeof(TypeComplex));
    item_type->real = 0.0;
    item_type->imag = imag;
    item_type->is_const = 1;
    item_type->is_literal = 1;
    return (Type*)item_type;
}

static Type* build_lit_decimal_from_span(Transpiler* tp, SourceSpan span) {
    TypeDecimal* item_type = (TypeDecimal*)alloc_type(tp->pool, LMD_TYPE_DECIMAL, sizeof(TypeDecimal));
    StrView num_sv = source_span_text(tp, span);
    char* num_str = ast_copy_source_text(tp, num_sv, span);
    if (!num_str) return &TYPE_ERROR;
    char suffix_char = num_sv.str[num_sv.length - 1];
    if (suffix_char == 'N') {
        record_semantic_error_span(tp, span, ERR_INVALID_NUMBER,
            "decimal literal suffix 'N' has been retired; use 'm' for decimal or 'n' for integer");
        mem_free(num_str);
        return &TYPE_ERROR;
    }
    if (suffix_char == 'n' || suffix_char == 'm') {
        num_str[num_sv.length - 1] = '\0';  // clear the suffix
    }

    // A.5 suffix split (Lambda_Semantics_Number_Model.md): the suffix alone
    // names the type — 'n' is integer always, 'm' is decimal always. The old
    // lexical test survives only as the validity guard on 'n': a fractional
    // or negative-exponent spelling cannot be an integer.
    bool is_integer_literal = (suffix_char == 'n');
    if (is_integer_literal && !n_literal_is_integer(num_str)) {
        record_semantic_error_span(tp, span, ERR_INVALID_NUMBER,
            "'n' literal must be integer-valued; use the 'm' suffix for decimal (e.g. 1.5m)");
        mem_free(num_str);
        return &TYPE_ERROR;
    }

    // Allocate heap-allocated Decimal structure
    Decimal* decimal;
    decimal = (Decimal*)pool_alloc(tp->pool, sizeof(Decimal));
    item_type->decimal = decimal;

    bool needs_unlimited_decimal =
        str_decimal_significant_digits(num_str) > DECIMAL_FIXED_PRECISION;
    DecimalKind storage_kind = is_integer_literal ? DECIMAL_BIGINT :
        (needs_unlimited_decimal ? DECIMAL_EXTENDED : DECIMAL_FIXED);

    // literal digits are preserved exactly by selecting the necessary tier.
    // parse the literal without a precision context; the selected tier must
    // not round away source digits before runtime evaluation sees them.
    mpd_t* value = decimal_parse_str_exact(num_str);
    if (!decimal_take_mpd(decimal, storage_kind, value)) {
        log_error("Error: Failed to parse decimal: %s", num_str);
        mem_free(num_str);
        return &TYPE_ERROR;
    }

    if (!track_decimal_constant(tp, decimal)) {
        mem_free(num_str);
        return &TYPE_ERROR;
    }

    // Add to const list
    arraylist_append(tp->const_list, item_type->decimal);
    item_type->const_index = tp->const_list->length - 1;
    item_type->is_const = 1;  item_type->is_literal = 1;
    mem_free(num_str);
    return (Type*)item_type;
}

// Parse a sized integer suffix and return the NumSizedType and suffix length
// Returns -1 if no valid suffix found
static int parse_sized_int_suffix(const char* str, int len, NumSizedType* out_num_type) {
    // check from end of string for i8/i16/i32/i64/u8/u16/u32/u64
    if (len >= 2) {
        char c1 = str[len - 2], c2 = str[len - 1];
        if (c1 == 'i' && c2 == '8') { *out_num_type = NUM_INT8; return 2; }
        if (c1 == 'u' && c2 == '8') { *out_num_type = NUM_UINT8; return 2; }
    }
    if (len >= 3) {
        char c1 = str[len - 3], c2 = str[len - 2], c3 = str[len - 1];
        if (c1 == 'i' && c2 == '1' && c3 == '6') { *out_num_type = NUM_INT16; return 3; }
        if (c1 == 'i' && c2 == '3' && c3 == '2') { *out_num_type = NUM_INT32; return 3; }
        if (c1 == 'i' && c2 == '6' && c3 == '4') { *out_num_type = (NumSizedType)0xFF; return 3; } // i64 = existing INT64
        if (c1 == 'u' && c2 == '1' && c3 == '6') { *out_num_type = NUM_UINT16; return 3; }
        if (c1 == 'u' && c2 == '3' && c3 == '2') { *out_num_type = NUM_UINT32; return 3; }
        if (c1 == 'u' && c2 == '6' && c3 == '4') { *out_num_type = (NumSizedType)0xFE; return 3; } // u64 = UINT64
    }
    return -1;
}

static bool n_literal_is_integer(const char* str) {
    bool has_dot = false;
    bool has_negative_exponent = false;
    for (const char* p = str; *p; p++) {
        if (*p == '.') {
            has_dot = true;
        } else if (*p == 'e' || *p == 'E') {
            const char* exp = p + 1;
            if (*exp == '+' || *exp == '-') {
                has_negative_exponent = (*exp == '-');
            }
            break;
        }
    }
    return !has_dot && !has_negative_exponent;
}

static bool sized_literal_is_decimal(const char* str) {
    const char* p = str;
    if (*p == '+' || *p == '-') p++;
    return !(p[0] == '0' && (p[1] == 'x' || p[1] == 'X' ||
                             p[1] == 'o' || p[1] == 'O' ||
                             p[1] == 'b' || p[1] == 'B'));
}

static uint64_t sized_literal_limit(NumSizedType num_type, bool decimal_literal) {
    switch (num_type) {
        case NUM_INT8:   return decimal_literal ? 128ULL : 0xFFULL;
        case NUM_INT16:  return decimal_literal ? 32768ULL : 0xFFFFULL;
        case NUM_INT32:  return decimal_literal ? 2147483648ULL : 0xFFFFFFFFULL;
        case NUM_UINT8:  return 0xFFULL;
        case NUM_UINT16: return 0xFFFFULL;
        case NUM_UINT32: return 0xFFFFFFFFULL;
        // i64 (suffix sentinel 0xFF): a decimal literal had no limit, so
        // `18446744073709551615i64` read back as -1
        case 0xFF:       return decimal_literal ? 9223372036854775808ULL : UINT64_MAX;
        default:         return UINT64_MAX;
    }
}

// Build AST type for sized integer literal (e.g., 42i8, 255u16, 100i64);
// `negated` is set when the literal is the operand of a prefix `-`.
static Type* build_lit_sized_integer_from_span(Transpiler* tp,
        SourceSpan span, bool negated) {
    StrView source = source_span_text(tp, span);
    char* num_str = ast_copy_source_text(tp, source, span);
    if (!num_str) return &TYPE_ERROR;

    NumSizedType num_type;
    int suffix_len = parse_sized_int_suffix(num_str, source.length, &num_type);
    if (suffix_len < 0) {
        log_error("Invalid sized integer suffix: %s", num_str);
        mem_free(num_str);
        return &TYPE_ERROR;
    }
    num_str[source.length - suffix_len] = '\0';  // strip suffix

    char* endptr;
    errno = 0;
    bool source_negative = num_str[0] == '-';
    const char* magnitude = (source_negative || num_str[0] == '+') ? num_str + 1 : num_str;
    uint64_t raw_value = strtoull(magnitude, &endptr, 0);
    if (errno == ERANGE || endptr == magnitude || *endptr != '\0') {
        record_semantic_error_span(tp, span, ERR_INVALID_NUMBER,
            "invalid sized integer literal '%s'", num_str);
        mem_free(num_str);
        return &TYPE_ERROR;
    }
    bool decimal_literal = sized_literal_is_decimal(magnitude);
    uint64_t limit = sized_literal_limit(num_type, decimal_literal);
    // S4.1.5: a signed decimal limit is 2^(b-1), which only `-128i8` may
    // spell; a bare `128i8` had silently read back as -128
    bool signed_lane = num_type == NUM_INT8 || num_type == NUM_INT16 ||
        num_type == NUM_INT32 || num_type == 0xFF;
    if (raw_value > limit ||
            (decimal_literal && signed_lane && raw_value == limit && !negated && !source_negative)) {
        // sized constants are checked before packing so invalid source cannot silently truncate.
        // i64/u64 use suffix sentinels the sized-type name table does not know
        const char* lane_name = num_type == 0xFF ? "i64" : num_type == 0xFE ? "u64" :
            get_num_sized_type_name(num_type);
        record_semantic_error_span(tp, span, ERR_INVALID_NUMBER,
            "sized integer literal '%s' overflows %s", num_str, lane_name);
        mem_free(num_str);
        return &TYPE_ERROR;
    }
    // sized integer literals are fixed-width, so non-decimal input may still
    // denote raw bits, but decimal input is range-checked before packing.
    // type-position signed literals carry their sign in the source span.
    if (source_negative) raw_value = uint64_t(0) - raw_value;
    int64_t value;
    __builtin_memcpy(&value, &raw_value, sizeof(value));
    mem_free(num_str);

    // i64 suffix → use existing INT64 type
    if (num_type == 0xFF) {
        TypeInt64* item_type = (TypeInt64*)alloc_type(tp->pool, LMD_TYPE_INT64, sizeof(TypeInt64));
        item_type->int64_val = value;
        int64_t* heap_val = (int64_t*)pool_alloc(tp->pool, sizeof(int64_t));
        *heap_val = value;
        arraylist_append(tp->const_list, heap_val);
        item_type->const_index = tp->const_list->length - 1;
        item_type->is_const = 1;  item_type->is_literal = 1;
        return (Type*)item_type;
    }

    // u64 suffix → use UINT64 type
    if (num_type == 0xFE) {
        TypeUint64* item_type = (TypeUint64*)alloc_type(tp->pool, LMD_TYPE_UINT64, sizeof(TypeUint64));
        item_type->uint64_val = raw_value;
        uint64_t* heap_val = (uint64_t*)pool_alloc(tp->pool, sizeof(uint64_t));
        *heap_val = raw_value;
        arraylist_append(tp->const_list, heap_val);
        item_type->const_index = tp->const_list->length - 1;
        item_type->is_const = 1;  item_type->is_literal = 1;
        return (Type*)item_type;
    }

    // sized numeric: pack inline
    TypeNumSized* item_type = (TypeNumSized*)alloc_type(tp->pool, LMD_TYPE_NUM_SIZED, sizeof(TypeNumSized));
    item_type->num_type = num_type;
    // store raw 32-bit value based on sub-type
    switch (num_type) {
        case NUM_INT8:   item_type->raw_bits = (uint32_t)(uint8_t)raw_value; break;
        case NUM_INT16:  item_type->raw_bits = (uint32_t)(uint16_t)raw_value; break;
        case NUM_INT32:  item_type->raw_bits = (uint32_t)(uint32_t)raw_value; break;
        case NUM_UINT8:  item_type->raw_bits = (uint32_t)(uint8_t)raw_value; break;
        case NUM_UINT16: item_type->raw_bits = (uint32_t)(uint16_t)raw_value; break;
        case NUM_UINT32: item_type->raw_bits = (uint32_t)raw_value; break;
        default: item_type->raw_bits = 0; break;
    }
    item_type->is_const = 1;  item_type->is_literal = 1;
    return (Type*)item_type;
}

// Build AST type for sized float literal (e.g., 3.14f32, 0.5f16)
static Type* build_lit_sized_float_from_span(Transpiler* tp,
        SourceSpan span) {
    StrView source = source_span_text(tp, span);
    char* num_str = ast_copy_source_text(tp, source, span);
    if (!num_str) return &TYPE_ERROR;

    // detect suffix: f16, f32, f64
    NumSizedType num_type = NUM_FLOAT32;  // default
    int suffix_len = 3;

    if (source.length >= 3) {
        const char* suffix = num_str + source.length - 3;
        if (suffix[0] == 'f' && suffix[1] == '1' && suffix[2] == '6') {
            num_type = NUM_FLOAT16;
        } else if (suffix[0] == 'f' && suffix[1] == '3' && suffix[2] == '2') {
            num_type = NUM_FLOAT32;
        } else if (suffix[0] == 'f' && suffix[1] == '6' && suffix[2] == '4') {
            num_str[source.length - 3] = '\0';
            double dval = strtod(num_str, NULL);
            mem_free(num_str);
            // f64 is an alias for Lambda float; producing a distinct tag makes type() observable.
            TypeFloat* item_type = (TypeFloat*)alloc_type(tp->pool, LMD_TYPE_FLOAT, sizeof(TypeFloat));
            item_type->double_val = dval;
            double* heap_val = (double*)pool_alloc(tp->pool, sizeof(double));
            *heap_val = dval;
            arraylist_append(tp->const_list, heap_val);
            item_type->const_index = tp->const_list->length - 1;
            item_type->is_const = 1;  item_type->is_literal = 1;
            return (Type*)item_type;
        }
    }

    num_str[source.length - suffix_len] = '\0';
    double dval = strtod(num_str, NULL);
    mem_free(num_str);

    TypeNumSized* item_type = (TypeNumSized*)alloc_type(tp->pool, LMD_TYPE_NUM_SIZED, sizeof(TypeNumSized));
    item_type->num_type = num_type;
    if (num_type == NUM_FLOAT32) {
        item_type->raw_bits = f32_to_bits((float)dval);
    } else {
        item_type->raw_bits = (uint32_t)f32_to_f16_bits((float)dval);
    }
    item_type->is_const = 1;  item_type->is_literal = 1;
    return (Type*)item_type;
}

static Type* build_literal_type_from_span(Transpiler* tp,
        SourceSpan span, LambdaAstLiteralKind kind, AstPrimaryNode* literal) {
    switch (kind) {
    case LAMBDA_AST_LITERAL_STRING:
    case LAMBDA_AST_LITERAL_SYMBOL:
    case LAMBDA_AST_LITERAL_BINARY:
        return build_lit_string_from_span(tp, span, kind);
    case LAMBDA_AST_LITERAL_DATETIME:
        return build_lit_datetime_from_span(tp, span);
    case LAMBDA_AST_LITERAL_NAMED_VALUE: {
        Type* type = build_lit_named_value_from_span(tp, span);
        if (type == &LIT_BOOL && literal) {
            StrView source = source_span_text(tp, span);
            literal->literal_value = strview_equal(&source, "true") ? 1 : 0;
            literal->literal_value_kind = AST_PRIMARY_LITERAL_VALUE_BOOL;
        }
        return type;
    }
    case LAMBDA_AST_LITERAL_INTEGER: {
        StrView source = source_span_text(tp, span);
        char* number = ast_copy_source_text(tp, source, span);
        if (!number) return &TYPE_ERROR;
        int64_t value = 0;
        bool in_band = lambda_parse_int_literal(number, &value);
        mem_free(number);
        if (in_band) {
            if (literal) {
                literal->literal_value = value;
                literal->literal_value_kind = AST_PRIMARY_LITERAL_VALUE_INT;
            }
            return &LIT_INT;
        }
        record_semantic_error_span(tp, span, ERR_INVALID_NUMBER,
            "integer literal is outside compact int range; use an explicit suffix or decimal literal");
        return &TYPE_ERROR;
    }
    case LAMBDA_AST_LITERAL_FLOAT:
        return build_lit_float_from_span(tp, span);
    case LAMBDA_AST_LITERAL_DECIMAL:
        return build_lit_decimal_from_span(tp, span);
    case LAMBDA_AST_LITERAL_SIZED_INTEGER:
        return build_lit_sized_integer_from_span(tp, span,
            literal && (lambda_ast_build_state(literal).syntax_flags & LSF_LITERAL_NEGATED));
    case LAMBDA_AST_LITERAL_SIZED_FLOAT:
        return build_lit_sized_float_from_span(tp, span);
    case LAMBDA_AST_LITERAL_IMAGINARY:
        return build_lit_imaginary_from_span(tp, span);
    }
    return &TYPE_ERROR;
}

AstNode* build_literal_syntax(Transpiler* tp, SourceSpan span,
        LambdaAstLiteralKind kind) {
    AstPrimaryNode* ast_node = (AstPrimaryNode*)alloc_ast_node_from_span(tp,
        AST_NODE_PRIMARY, span, sizeof(AstPrimaryNode));
    lambda_ast_build_state(ast_node).syntax_form = LSF_LITERAL;
    lambda_ast_build_state(ast_node).syntax_aux = (uint16_t)kind;
    return (AstNode*)ast_node;
}

// the payload, its const-pool slot and any literal diagnostic
static void resolve_literal(Transpiler* tp, AstPrimaryNode* literal) {
    literal->type = build_literal_type_from_span(tp, literal->source_span,
        (LambdaAstLiteralKind)lambda_ast_build_state(literal).syntax_aux, literal);
}

Type* build_type_literal_from_span(Transpiler* tp, SourceSpan span,
        LambdaAstLiteralKind kind) {
    AstPrimaryNode literal = {};
    Type* type = build_literal_type_from_span(tp, span, kind, &literal);
    // shared value markers have no payload; singleton types must own theirs.
    if (type == &LIT_INT) {
        TypeInt64* integer = (TypeInt64*)alloc_type(tp->pool, LMD_TYPE_INT, sizeof(TypeInt64));
        integer->int64_val = literal.literal_value;
        integer->is_literal = integer->is_const = 1;
        arraylist_append(tp->const_list, &integer->int64_val);
        integer->const_index = tp->const_list->length - 1;
        return (Type*)integer;
    }
    if (type == &LIT_BOOL) {
        return literal.literal_value ? (Type*)&LIT_BOOL_TRUE : (Type*)&LIT_BOOL_FALSE;
    }
    return type;
}

// unknown type-name diagnostic with a conceptual-alias suggestion. Names like
// `int64` appear in docs/prose as concept names but are NOT Lambda annotation
// syntax (the defined names are the sized forms, e.g. `i64`); without this,
// the annotation silently became TYPE_ERROR and surfaced later as a confusing
// E201 "cannot initialize ... of type error".
// returns the defined syntax for a conceptual alias, or NULL when the name is
// not a known concept spelling.
const char* base_type_alias_suggestion(StrView type_name) {
    static const struct { const char* concept_name; const char* syntax; } alias_map[] = {
        {"int64", "i64"}, {"uint64", "u64"},
        {"int8", "i8"}, {"int16", "i16"}, {"int32", "i32"},
        {"uint8", "u8"}, {"uint16", "u16"}, {"uint32", "u32"},
        {"float32", "f32"}, {"float64", "f64"}, {"double", "float"},
    };
    for (size_t i = 0; i < sizeof(alias_map) / sizeof(alias_map[0]); i++) {
        if (strview_equal(&type_name, alias_map[i].concept_name)) {
            return alias_map[i].syntax;
        }
    }
    return NULL;
}

void record_unknown_base_type_span(Transpiler* tp, SourceSpan span,
        StrView type_name) {
    const char* suggestion = base_type_alias_suggestion(type_name);
    if (suggestion) {
        record_semantic_error_span(tp, span, ERR_UNDEFINED_TYPE,
            "unknown type '%.*s'; did you mean '%s'?",
            (int)type_name.length, type_name.str, suggestion);
        return;
    }
    record_semantic_error_span(tp, span, ERR_UNDEFINED_TYPE,
        "unknown type '%.*s'", (int)type_name.length, type_name.str);
}

// The parser already selected the infix token. Store its semantic operator
// on the syntax node so resolution needs no spelling lookup.
static bool assign_binary_operator(LambdaTokenKind kind, Operator* op) {
    switch (kind) {
    case LAMBDA_TOK_AND: *op = OPERATOR_AND; break;
    case LAMBDA_TOK_OR: *op = OPERATOR_OR; break;
    case LAMBDA_TOK_PLUS: *op = OPERATOR_ADD; break;
    case LAMBDA_TOK_PLUS_PLUS: *op = OPERATOR_JOIN; break;
    case LAMBDA_TOK_MINUS: *op = OPERATOR_SUB; break;
    case LAMBDA_TOK_STAR: *op = OPERATOR_MUL; break;
    case LAMBDA_TOK_STAR_STAR: *op = OPERATOR_POW; break;
    case LAMBDA_TOK_SLASH: *op = OPERATOR_DIV; break;
    case LAMBDA_TOK_DIV: *op = OPERATOR_IDIV; break;
    case LAMBDA_TOK_PERCENT: *op = OPERATOR_MOD; break;
    case LAMBDA_TOK_EQ_EQ: *op = OPERATOR_EQ; break;
    case LAMBDA_TOK_EQ_EQ_EQ: *op = OPERATOR_REF_EQ; break;
    case LAMBDA_TOK_BANG_EQ: *op = OPERATOR_NE; break;
    case LAMBDA_TOK_LT: *op = OPERATOR_LT; break;
    case LAMBDA_TOK_LT_EQ: *op = OPERATOR_LE; break;
    case LAMBDA_TOK_GT: *op = OPERATOR_GT; break;
    case LAMBDA_TOK_GT_EQ: *op = OPERATOR_GE; break;
    case LAMBDA_TOK_EQ_WORD: *op = OPERATOR_ELEM_EQ; break;
    case LAMBDA_TOK_NE_WORD: *op = OPERATOR_ELEM_NE; break;
    case LAMBDA_TOK_LT_WORD: *op = OPERATOR_ELEM_LT; break;
    case LAMBDA_TOK_LE_WORD: *op = OPERATOR_ELEM_LE; break;
    case LAMBDA_TOK_GT_WORD: *op = OPERATOR_ELEM_GT; break;
    case LAMBDA_TOK_GE_WORD: *op = OPERATOR_ELEM_GE; break;
    case LAMBDA_TOK_TO: *op = OPERATOR_TO; break;
    case LAMBDA_TOK_PIPE: *op = OPERATOR_UNION; break;
    case LAMBDA_TOK_PIPE_FORWARD: *op = OPERATOR_PIPE; break;
    case LAMBDA_TOK_PIPE_FILTER: *op = OPERATOR_FILTER; break;
    case LAMBDA_TOK_THAT: *op = OPERATOR_THAT; break;
    case LAMBDA_TOK_AMPERSAND: *op = OPERATOR_INTERSECT; break;
    case LAMBDA_TOK_BANG: *op = OPERATOR_EXCLUDE; break;
    case LAMBDA_TOK_IS: *op = OPERATOR_IS; break;
    case LAMBDA_TOK_SUBTYPE: *op = OPERATOR_SUBTYPE; break;
    case LAMBDA_TOK_IN: *op = OPERATOR_IN; break;
    case LAMBDA_TOK_AT: *op = OPERATOR_AT; break;
    case LAMBDA_TOK_OF: *op = OPERATOR_OF; break;
    default: return false;
    }
    return true;
}

static void resolve_unary(Transpiler* tp, AstUnaryNode* ast_node) {
    AstNode* operand = ast_node->operand;
    if (!operand) {
        log_error("build unary from parts: missing operand");
        ast_node->type = &TYPE_ERROR;
        return;
    }
    if (!operand->type) {
        log_error("build unary from parts: operand missing type information");
        ast_node->type = &TYPE_ERROR;
        return;
    }

    TypeId operand_type = operand->type->type_id;
    TypeId type_id;
    if (ast_node->op == OPERATOR_NOT) {
        // S3.4: retain an operand's error instead of narrowing it to bool.
        ast_node->type = lambda_type_has_proven_error(operand->type)
            ? lambda_type_union_normalized(tp->pool, &TYPE_BOOL, &TYPE_ERROR)
            : lambda_type_accepts_error(operand->type)
                ? set_type_any(tp, ANY_UNARY) : &TYPE_BOOL;
        return;
    }
    else if (operand_type == LMD_TYPE_NUM_SIZED || operand_type == LMD_TYPE_UINT64) {
        // S4.1.5: `-1u8` is a constant that leaves its lane
        if (ast_node->op == OPERATOR_NEG &&
                reject_sized_constant_overflow(tp, (AstNode*)ast_node)) {
            ast_node->type = &TYPE_ERROR;
            return;
        }
        ast_node->type = operand->type;
        return;
    }
    else if (IS_NUMERIC_ID(operand_type)) {
        // S4.1.5: negating the i64 minimum is a constant outside the lane
        if (operand_type == LMD_TYPE_INT64 && ast_node->op == OPERATOR_NEG &&
                reject_sized_constant_overflow(tp, (AstNode*)ast_node)) {
            ast_node->type = &TYPE_ERROR;
            return;
        }
        type_id = operand_type;
    }
    else if (operand_type != LMD_TYPE_ANY) {
        // Keep the shared constructor's result honest: a known non-number
        // cannot become `any` merely because it crosses a parser boundary.
        ast_node->type = lambda_type_union_normalized(tp->pool, &TYPE_NUMBER,
            &TYPE_ERROR);
        return;
    }
    else {
        type_id = census_any_type_id(tp, ANY_UNARY);
    }
    ast_node->type = alloc_type(tp->pool, type_id, sizeof(Type));
    return;
}

// Helper: check if operator is a relational comparison (<, <=, >, >=)
static inline bool is_relational_op(Operator op) {
    return op == OPERATOR_LT || op == OPERATOR_LE || op == OPERATOR_GT || op == OPERATOR_GE;
}

static inline bool is_elementwise_comparison_op(Operator op) {
    return op >= OPERATOR_ELEM_EQ && op <= OPERATOR_ELEM_GE;
}

static bool is_direct_elementwise_comparison(AstNode* node) {
    node = ast_unwrap_primary(node);
    return node && node->node_type == AST_NODE_BINARY &&
        is_elementwise_comparison_op(((LambdaAstBinaryNode*)node)->op);
}

static void lint_condition_span(Transpiler* tp, SourceSpan span, AstNode* cond,
        const char* context) {
    if (!cond || log_is_disabled()) return;

    // Locate the line only when the condition actually needs a diagnostic.
    if (is_direct_elementwise_comparison(cond)) {
        // masks are containers and therefore truthy; condition sites need an explicit scalar reduction.
        log_warn("lambda_condition_lint: line %d: elementwise comparison used as %s condition; use any(...), all(...), sum(mask), or a[mask] explicitly",
            source_span_start_line(tp, span), context);
        return;
    }

    Type* cond_contract = boundary_unwrap_type(cond->type);
    // An occurrence or union contract (`bool?` from a total indexed read,
    // `a[i] and b[j]`) carries the meta TypeId but describes a scalar value;
    // only a simple-kind container (or a type value) is always truthy.
    if (boundary_type_is_extended(cond_contract, TYPE_KIND_UNARY) ||
            boundary_type_is_extended(cond_contract, TYPE_KIND_BINARY)) return;
    TypeId cond_type = cond_contract ? cond_contract->type_id : LMD_TYPE_ANY;
    if (is_container_type_id(cond_type)) {
        // containers are truthy by design, so a container condition is almost always a missing scalar predicate.
        log_warn("lambda_condition_lint: line %d: %s condition has container type %s, which is always truthy; use len(...), any(...), all(...), or an explicit comparison",
            source_span_start_line(tp, span), context, get_type_name(cond_type));
    }
}

static bool is_magnitude_numeric_type(TypeId type_id) {
    return type_id != LMD_TYPE_COMPLEX && is_numeric_type_id(type_id);
}

static bool known_magnitude_comparable(TypeId left_type, TypeId right_type) {
    if (left_type == LMD_TYPE_ANY || right_type == LMD_TYPE_ANY) return true;
    if (left_type == LMD_TYPE_NULL || right_type == LMD_TYPE_NULL) return true;
    if (is_magnitude_numeric_type(left_type) && is_magnitude_numeric_type(right_type)) return true;
    if (left_type == LMD_TYPE_STRING && right_type == LMD_TYPE_STRING) return true;
    if (left_type == LMD_TYPE_DTIME && right_type == LMD_TYPE_DTIME) return true;
    return false;
}

static bool known_magnitude_comparable_type_set(Type* left, Type* right) {
    if (!left || !right) return false;
    if (left == &TYPE_NUMBER || left == &TYPE_INTEGER) {
        return right == &TYPE_NUMBER || right == &TYPE_INTEGER ||
            right->type_id == LMD_TYPE_ANY || right->type_id == LMD_TYPE_NULL ||
            is_magnitude_numeric_type(right->type_id);
    }
    if (right == &TYPE_NUMBER || right == &TYPE_INTEGER) {
        return left->type_id == LMD_TYPE_ANY || left->type_id == LMD_TYPE_NULL ||
            is_magnitude_numeric_type(left->type_id);
    }
    return known_magnitude_comparable(left->type_id, right->type_id);
}

static Type* known_array_element_type(Type* type) {
    LambdaArrayContractInfo info = {};
    return lambda_array_contract_info(type, &info) ? info.immediate_element : type;
}

static Type* binary_array_result_element_type(LambdaAstBinaryNode* ast_node) {
    if (!ast_node) return &TYPE_ANY;
    if (is_elementwise_comparison_op(ast_node->op)) return &TYPE_BOOL;

    LambdaNumericOpFamily family;
    switch (ast_node->op) {
    case OPERATOR_ADD: family = LAMBDA_NUM_OP_ADD; break;
    case OPERATOR_SUB: family = LAMBDA_NUM_OP_SUB; break;
    case OPERATOR_MUL: family = LAMBDA_NUM_OP_MUL; break;
    case OPERATOR_DIV: family = LAMBDA_NUM_OP_TRUE_DIV; break;
    case OPERATOR_IDIV: family = LAMBDA_NUM_OP_IDIV; break;
    case OPERATOR_MOD: family = LAMBDA_NUM_OP_MOD; break;
    default: return &TYPE_ANY;
    }

    Type* left = known_array_element_type(ast_node->left ? ast_node->left->type : NULL);
    Type* right = known_array_element_type(ast_node->right ? ast_node->right->type : NULL);
    LambdaNumericDecision decision = lambda_numeric_classify(family,
        lambda_numeric_kind_from_type(left), lambda_numeric_kind_from_type(right));
    return decision.valid ? lambda_numeric_type_from_kind(decision.result) : &TYPE_ANY;
}

static Type* alloc_array_num_result_type(Transpiler* tp, LambdaAstBinaryNode* ast_node) {
    TypeArray* type = (TypeArray*)alloc_type(tp->pool, LMD_TYPE_ARRAY_NUM,
        sizeof(TypeArray));
    // ArrayNum carries its runtime element lane; preserving that witness keeps
    // later indexing native and prevents a typed result from being treated as
    // a bare Type allocation (the exact allocator exposed the stale layout).
    type->nested = binary_array_result_element_type(ast_node);
    type->type_index = -1;
    return (Type*)type;
}


static bool ast_may_evaluate_to_type_value(AstNode* node) {
    node = ast_unwrap_primary_to_leaf(node);
    if (!node) return false;
    if (ast_is_explicit_type_value(node)) return true;
    Type* type = node->type;
    // A `type`-typed parameter/binder is checked at its call boundary. Open
    // values defer this same check to fn_subtype at runtime (S11.1.4).
    return type == &TYPE_TYPE || (type && type->type_id == LMD_TYPE_ANY);
}

static Type* ast_explicit_type_value_contract(AstNode* node) {
    node = ast_unwrap_primary_to_leaf(node);
    if (!node || !ast_is_explicit_type_value(node)) return NULL;
    return type_field_unwrap_simple_decl(node->type);
}

// `|`, `&` and `!` are all type-set operators when both operands are types.
static bool ast_binary_is_type_set_op(Operator op) {
    return op == OPERATOR_UNION || op == OPERATOR_INTERSECT ||
        op == OPERATOR_EXCLUDE;
}

static bool promote_type_union_expr(Transpiler* tp, LambdaAstBinaryNode* ast_node) {
    if (!ast_node || !ast_binary_is_type_set_op(ast_node->op) ||
        !ast_is_explicit_type_value(ast_node->left) ||
        !ast_is_explicit_type_value(ast_node->right)) {
        return false;
    }

    // Phase 6 makes `|` union in expression position too; type-valued operands
    // must build a first-class binary type instead of falling into runtime ops.
    // `&`/`!` reach here on the same footing: without the promotion an
    // annotation received a LMD_TYPE_TYPE-tagged *value* rather than a type,
    // which surfaced as "cannot initialize 'a' of type type with int" (LR02-9).
    ast_node->node_type = AST_NODE_BINARY_TYPE;
    Type* left = ((TypeType*)ast_node->left->type)->type;
    Type* right = ((TypeType*)ast_node->right->type)->type;
    if (reduce_binary_type_node(tp, ast_node, left, right)) return true;
    TypeType* node_type = (TypeType*)alloc_type(tp->pool, LMD_TYPE_TYPE, sizeof(TypeType));
    TypeBinary* type = (TypeBinary*)alloc_type_kind(tp->pool, TYPE_KIND_BINARY, sizeof(TypeBinary));
    node_type->type = (Type*)type;
    type->left = left;
    type->right = right;
    type->op = ast_node->op;
    ast_node->type = (Type*)node_type;
    arraylist_append(tp->type_list, ast_node->type);
    type->type_index = tp->type_list->length - 1;
    return true;
}

static bool chain_has_current_item_ref(AstNode* node) {
    for (; node; node = node->next) {
        if (has_current_item_ref(node)) return true;
    }
    return false;
}

// check if expression contains ~ or ~# references (pipe context references)
bool has_current_item_ref(AstNode* node) {
    if (!node) return false;

    switch (node->node_type) {
    case AST_NODE_CURRENT_ITEM:
    case AST_NODE_CURRENT_INDEX:
        return true;
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        // A handler keeps the outer `~`; its filter owns its pattern context.
        return has_current_item_ref(handler->operand) ||
            has_current_item_ref(handler->body);
    }
    case AST_NODE_PRIMARY:
        return has_current_item_ref(((AstPrimaryNode*)node)->expr);
    case AST_NODE_UNARY:
    case AST_NODE_SPREAD:
        return has_current_item_ref(((AstUnaryNode*)node)->operand);
    case AST_NODE_BINARY:
        return has_current_item_ref(((LambdaAstBinaryNode*)node)->left) ||
               has_current_item_ref(((LambdaAstBinaryNode*)node)->right);
    case AST_NODE_PIPE:
        // a nested `|>`, `|:` or `that` binds its own `~` for its right side
        // (S10.1.3), so only its operand can read the enclosing current item
        return has_current_item_ref(((LambdaAstBinaryNode*)node)->left);
    case AST_NODE_IF_EXPR: {
        AstIfNode* if_node = (AstIfNode*)node;
        return has_current_item_ref(if_node->cond) ||
               has_current_item_ref(if_node->then) ||
               has_current_item_ref(if_node->otherwise);
    }
    case AST_NODE_MATCH_EXPR:
        // Every arm, pattern and body alike, binds `~` to the matched value
        // (S11.2.1), so only
        // the scrutinee can read the enclosing current item. Counting arm
        // bodies (LR02-5) let an arm's `~` -- spelled, or a bare field name that
        // S10.1.7v2 reads as `~.name` -- turn an enclosing `|>` into a mapping.
        return has_current_item_ref(((AstMatchNode*)node)->scrutinee);
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        if (has_current_item_ref(call->function)) return true;
        AstNode* arg = call->argument;
        while (arg) {
            if (has_current_item_ref(arg)) return true;
            arg = arg->next;
        }
        return false;
    }
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
        return has_current_item_ref(((LambdaAstFieldNode*)node)->object) ||
               has_current_item_ref(((LambdaAstFieldNode*)node)->field);
    case AST_NODE_NAVIGATION_EXPR:
        return has_current_item_ref(((AstNavigationNode*)node)->object);
    case AST_NODE_PATH_INDEX_EXPR:
        // `d |> \.p[~]` maps: the path key reads the current item
        return has_current_item_ref(((AstPathIndexNode*)node)->base_path) ||
            has_current_item_ref(((AstPathIndexNode*)node)->segment_expr);
    case AST_NODE_ARRAY:
        return chain_has_current_item_ref(((AstArrayNode*)node)->item);
    case AST_NODE_MAP:
        return chain_has_current_item_ref(((AstMapNode*)node)->item);
    case AST_NODE_CONTENT:
    case AST_NODE_LIST: {
        // S10.1.3: a lexical block retains the pipe's current-item context,
        // including reads in its initializers. Nested binders stay barriers above.
        AstListNode* block = (AstListNode*)node;
        return chain_has_current_item_ref(block->declare) ||
            chain_has_current_item_ref(block->item);
    }
    case AST_NODE_LET_STAM:
    case AST_NODE_VAR_STAM:
    case AST_NODE_PUB_STAM:
        return chain_has_current_item_ref(((AstLetNode*)node)->declare);
    case AST_NODE_VARIABLE_DECLARATOR:
        return has_current_item_ref(((LambdaAstDeclaratorNode*)node)->init);
    case AST_NODE_KEY_EXPR:
        return has_current_item_ref(((AstNamedNode*)node)->key) ||
            has_current_item_ref(((AstNamedNode*)node)->as);
    default:
        return false;
    }
}

// `~` / `~key`: the current item or key of the enclosing pipe, filter or loop.
AstNode* build_current_item_syntax(Transpiler* tp, SourceSpan span,
        bool is_index) {
    AstNode* ast_node = alloc_ast_node_from_span(tp,
        is_index ? AST_NODE_CURRENT_INDEX : AST_NODE_CURRENT_ITEM,
        span, sizeof(AstNode));
    lambda_ast_build_state(ast_node).syntax_form = LSF_CURRENT_ITEM;
    return ast_node;
}

static AstNavigationNode* build_navigation_syntax(Transpiler* tp,
        SourceSpan span, AstNode* object, bool root) {
    AstNavigationNode* nav = (AstNavigationNode*)alloc_ast_node_from_span(tp,
        AST_NODE_NAVIGATION_EXPR, span, sizeof(AstNavigationNode));
    nav->object = object;
    nav->root = root;
    lambda_ast_build_state(nav).syntax_form = LSF_NAVIGATION;
    return nav;
}

// `~~`: the parent of the current item.
AstNode* build_current_parent_navigation_syntax(Transpiler* tp,
        SourceSpan span) {
    return (AstNode*)build_navigation_syntax(tp, span,
        build_current_item_syntax(tp, span, false), false);
}

AstNode* build_primary_wrapper_syntax(Transpiler* tp, SourceSpan span,
        AstNode* expr, LambdaSyntaxForm form) {
    AstPrimaryNode* primary = (AstPrimaryNode*)alloc_ast_node_from_span(tp,
        AST_NODE_PRIMARY, span, sizeof(AstPrimaryNode));
    primary->expr = expr;
    lambda_ast_build_state(primary).syntax_form = form;
    return (AstNode*)primary;
}

static void resolve_primary_wrapper(AstPrimaryNode* primary) {
    AstNode* expr = primary->expr;
    primary->type = expr && expr->type ? expr->type : &TYPE_ERROR;
}

// Build the handler-local current error reference (`^`).  The grammar admits
// the token as a primary so ordinary member/index builders can compose with it;
// semantic scope is enforced when it resolves rather than letting `^` become a
// global value.
AstNode* build_current_error_syntax(Transpiler* tp, SourceSpan span) {
    AstNode* ast_node = alloc_ast_node_from_span(tp, AST_NODE_CURRENT_ERROR,
        span, sizeof(AstNode));
    lambda_ast_build_state(ast_node).syntax_form = LSF_CURRENT_ERROR;
    return ast_node;
}

static void resolve_current_error(Transpiler* tp, AstNode* ast_node) {
    ast_node->type = tp->handler_subject_type ? tp->handler_subject_type : &TYPE_ERROR;
    if (!tp->building_handler_body) {
        // A direct parser cannot rely on a parser ancestor to enforce this scope;
        // the committed constructor owns the handler-body invariant for both paths.
        record_semantic_error_span(tp, ast_node->source_span, ERR_INVALID_EXPR_CONTEXT,
            "current error `^` is only valid inside an error-handler body");
    }
}

// Does this branch leave the expression rather than produce a value? Only
// `raise` qualifies today. A block diverges when its LAST item does, which is
// the only position whose value the block would yield.
static bool ast_branch_diverges(AstNode* node) {
    while (node) {
        switch (node->node_type) {
        case AST_NODE_RAISE_STAM:
        case AST_NODE_RAISE_EXPR:
            return true;
        case AST_NODE_PRIMARY: {
            AstNode* inner = ((AstPrimaryNode*)node)->expr;
            if (!inner) return false;
            node = inner;
            continue;
        }
        case AST_NODE_LIST:
        case AST_NODE_CONTENT: {
            AstNode* last = NULL;
            for (AstNode* it = ((AstListNode*)node)->item; it; it = it->next) last = it;
            if (!last) return false;
            node = last;
            continue;
        }
        default:
            return false;
        }
    }
    return false;
}

static Type* infer_if_result_type(Transpiler* tp, AstNode* then_branch,
        AstNode* else_branch) {
    // Each arm contributes a type to the join. A `raise` never yields a
    // value, so it contributes error rather than its raised payload.
    Type* then_contrib = ast_branch_diverges(then_branch)
        ? &TYPE_ERROR : then_branch->type;
    Type* else_contrib = !else_branch ? &TYPE_NULL
        : ast_branch_diverges(else_branch)
            ? &TYPE_ERROR : else_branch->type;
    TypeId then_type_id = then_contrib->type_id;
    TypeId else_type_id = else_contrib->type_id;

    LambdaNumericDecision numeric_join = lambda_numeric_classify(LAMBDA_NUM_OP_ADD,
        lambda_numeric_kind_from_type(then_contrib),
        lambda_numeric_kind_from_type(else_branch ? else_contrib : NULL));
    if (numeric_join.valid) {
        return lambda_numeric_type_from_kind(numeric_join.result);
    }
    if (then_type_id != else_type_id) {
        // keep the semantic alternatives; the carrier planner independently
        // selects a boxed join when the arms have different native lanes.
        return lambda_type_union_normalized(tp->pool, then_contrib, else_contrib);
    }
    // one branch's nominal record cannot certify the other branch (S11.3.1v2)
    if (type_nominal_record(then_contrib) != type_nominal_record(else_contrib))
        return lambda_type_union_normalized(tp->pool, then_contrib, else_contrib);
    // Reuse container types to retain their complete shape metadata.
    return then_contrib;
}

// S16.6.8/S16.6.9 for `match`. A `:` arm is a value arm and may not hold a
// procedural block; a braced arm is a control arm when its interior is
// procedural. The form must then be all-value or all-control — a mixture would
// make the match's value depend on which arm ran, which is exactly what
// `case 'click' { ... } default: null` silently did before.
static void validate_match_branch_homogeneity(Transpiler* tp, AstMatchNode* node,
        SourceSpan span) {
    bool saw_value = false, saw_control = false;
    SourceSpan control_span = span;
    for (AstMatchArm* arm = node->first_arm; arm; arm = (AstMatchArm*)arm->next) {
        AstBranchKind kind = ast_branch_kind(arm->body);
        bool procedural = arm->body && arm->body->node_type == AST_NODE_CONTENT &&
            kind == AST_BRANCH_CONTROL;
        if (procedural && !arm->body_braced) {
            record_semantic_error_span(tp, arm->source_span, ERR_INVALID_OPERATION,
                "a `case T:` arm is a value arm and takes an expression; this "
                "block contains statements - write `case T { ... }`");
            return;
        }
        if (procedural) { saw_control = true; control_span = arm->source_span; }
        else if (kind != AST_BRANCH_NEUTRAL) saw_value = true;
    }
    if (saw_value && saw_control) {
        record_semantic_error_span(tp, control_span, ERR_INVALID_OPERATION,
            "match arms must be all value arms or all control arms; this arm is "
            "a statement block while another arm yields a value");
    }
}

// A match node holds its scrutinee and arm list from the syntax phase.
static void resolve_match(Transpiler* tp, AstMatchNode* node) {
    SourceSpan span = node->source_span;
    AstNode* scrutinee = node->scrutinee;
    node->arm_count = 0;
    Type* result = NULL;
    bool mixed = false;
    for (AstMatchArm* arm = node->first_arm; arm;
            arm = (AstMatchArm*)arm->next) {
        node->arm_count++;
        Type* arm_type = arm->body && arm->body->type ? arm->body->type : &TYPE_ANY;
        if (!result) result = arm_type;
        else if (result->type_id != arm_type->type_id) mixed = true;
    }
    node->type = mixed ? set_type_any(tp, ANY_JOIN) :
        (result ? result : &TYPE_NULL);
    validate_match_branch_homogeneity(tp, node, span);
    AstNode* value = ast_unwrap_primary_to_leaf(scrutinee);
    if (value && value->node_type == AST_NODE_IDENT) {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)value;
        AstNode* binding = ident->entry ? ident->entry->node : NULL;
        TypeParam* parameter = binding && binding->node_type == AST_NODE_PARAM
            ? lambda_type_param(binding->type) : NULL;
        if (parameter && !parameter->has_explicit_contract && parameter->contract_type &&
                !lambda_type_accepts_error(parameter->contract_type) &&
                match_has_error_handler(node)) {
            LambdaSourcePoint point = resolve_source_point(tp, span.start_byte);
            // Implicit parameters short-circuit errors before a match body,
            // so a `case error` arm is unreachable without an explicit any.
            log_warn("lambda_match_lint: line %u: `case error:` is unreachable for implicit parameter '%.*s'; declare '%.*s: any' to accept error values",
                point.row + 1, ident->name ? (int)ident->name->len : 9,
                ident->name ? ident->name->chars : "parameter",
                ident->name ? (int)ident->name->len : 9,
                ident->name ? ident->name->chars : "parameter");
        }
    }
}

static LambdaAstDeclaratorNode* build_declarator_syntax(Transpiler* tp,
        SourceSpan span, String* name, LambdaSyntaxForm form, int tail_slots) {
    LambdaAstDeclaratorNode* declarator = (LambdaAstDeclaratorNode*)alloc_syntax_node(tp,
        AST_NODE_VARIABLE_DECLARATOR, span, sizeof(LambdaAstDeclaratorNode), form,
        tail_slots);
    declarator->name = name;
    LambdaAstIdentNode* id = (LambdaAstIdentNode*)alloc_ast_node_from_span(tp,
        AST_NODE_IDENT, span, sizeof(LambdaAstIdentNode));
    id->name = name;
    declarator->id = (AstNode*)id;
    return declarator;
}

static LambdaAstDeclaratorNode* build_declarator_from_name(Transpiler* tp,
        SourceSpan span, String* name) {
    return build_declarator_syntax(tp, span, name, LSF_NONE, 0);
}

// LSF_DECOMPOSE tail: a written annotation, which decomposition ignores but
// still resolves in its source position.
static AstDecomposeNode* build_decompose_syntax(Transpiler* tp,
        SourceSpan span, String** names, int name_count, AstNode* annotation,
        AstNode* value, bool is_named) {
    AstDecomposeNode* ast_node = (AstDecomposeNode*)alloc_syntax_node(tp,
        AST_NODE_DECOMPOSE, span, sizeof(AstDecomposeNode), LSF_DECOMPOSE, 1);
    ast_node->name_count = name_count;
    ast_node->is_named = is_named;
    ast_node->names = names;
    ast_node->as = value;
    syntax_tail((AstNode*)ast_node, sizeof(AstDecomposeNode))[0] = annotation;
    return ast_node;
}

static void resolve_decompose(Transpiler* tp, AstDecomposeNode* ast_node) {
    SourceSpan span = ast_node->source_span;
    int name_count = ast_node->name_count;
    bool is_named = ast_node->is_named;
    ast_node->entries = (NameEntry**)pool_calloc(tp->pool,
        sizeof(NameEntry*) * name_count);
    ast_node->type = set_type_any(tp, ANY_DECOMPOSE);

    // Project the source's shape onto each target where it is knowable [TIG15].
    // Positional decomposition of a homogeneous array binds the element type;
    // a named decomposition (`let a, b at m`) reads the map's shape by name.
    // Everything else stays open — a wrong projection here would be a binding
    // whose declared type is a lie (SI14), so only proven shapes are used.
    Type* source_type = ast_node->as ? ast_node->as->type : NULL;
    TypeMap* source_map = source_type && !is_global_simple_type(source_type) &&
        (source_type->type_id == LMD_TYPE_MAP)
        ? (TypeMap*)source_type : NULL;
    Type* source_elem = NULL;
    if (source_type && !is_global_simple_type(source_type) &&
            (source_type->type_id == LMD_TYPE_ARRAY ||
             source_type->type_id == LMD_TYPE_ARRAY_NUM)) {
        Type* nested = ((TypeArray*)source_type)->nested;
        // Container elements are boxed pointers on every path, so publishing
        // them cannot outrun the emitter the way a numeric lane would (TIG1).
        if (nested && (nested->type_id == LMD_TYPE_MAP ||
                nested->type_id == LMD_TYPE_ELEMENT)) {
            source_elem = nested;
        }
    }

    // Push all names to the name stack
    for (int i = 0; i < name_count; i++) {
        // Create a temporary named node for each variable
        LambdaAstDeclaratorNode* var_node = build_declarator_from_name(tp, span,
            ast_node->names[i]);
        Type* projected = NULL;
        if (is_named && source_map && source_map->shape) {
            FOR_EACH_MAP_FIELD(source_map, se) {
                if (se->name && (int)se->name->length == (int)var_node->name->len &&
                        strncmp(se->name->str, var_node->name->chars,
                            se->name->length) == 0) {
                    Type* ft = unwrap_simple_type_type(se->type);
                    if (ft && (ft->type_id == LMD_TYPE_MAP ||
                            ft->type_id == LMD_TYPE_ELEMENT)) {
                        projected = ft;
                    }
                    break;
                }
            }
        } else if (!is_named && source_elem) {
            projected = source_elem;
        }
        var_node->type = projected ? projected : set_type_any(tp, ANY_DECOMPOSE);
        var_node->init = nullptr;
        push_name(tp, var_node, NULL);
        // `AstDecomposeNode` has no AstNamedNode-compatible payload for a
        // target entry. Retain the entry created by the canonical name pass so
        // every consumer uses its planned storage rather than re-looking up a
        // shadowable source spelling at evaluation time.
        ast_node->entries[i] = tp->current_scope->declarations
            ? tp->current_scope->declarations->last : NULL;
        // each projection owns a value snapshot, including borrowed inputs.
        ast_node->entries[i]->cow_owned = true;
    }

}

AstNode* normalize_pattern_literal_set(AstNode* node) {
    if (!node) return NULL;
    if (node->node_type == AST_NODE_PRIMARY) {
        Type* type = node->type;
        return type && (type->type_id == LMD_TYPE_STRING ||
            type->type_id == LMD_TYPE_SYMBOL) && type->is_literal ? node : NULL;
    }
    // grouping must not change a literal-only island's type identity (S11.1.2v4).
    if (node->node_type == AST_NODE_LIST_TYPE) {
        return normalize_pattern_literal_set(((AstListNode*)node)->item);
    }
    if (node->node_type == AST_NODE_BINARY_TYPE || node->node_type == AST_NODE_BINARY) {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        if (binary->op != OPERATOR_UNION) return NULL;
        AstNode* left = normalize_pattern_literal_set(binary->left);
        AstNode* right = normalize_pattern_literal_set(binary->right);
        if (!left || !right) return NULL;
        binary->left = left;
        binary->right = right;
        return node;
    }
    return NULL;
}

// ==================== Namespace Attribute Desugaring ====================
// Desugar ns.attr: val → ns: {attr: val} at AST build time (v2 namespace design)

// Build a synthetic map node wrapping a single key-value pair: {attr_name: val_expr}
// Used for desugaring ns.attr: val → ns: {attr: val}
static AstNode* build_ns_attr_map_from_parts(Transpiler* tp, StrView attr_name,
        AstNode* val_expr, SourceSpan span) {
    AstMapNode* map_node = (AstMapNode*)alloc_ast_node_from_span(tp,
        AST_NODE_MAP, span, sizeof(AstMapNode));
    TypeMap* map_type = (TypeMap*)alloc_type(tp->pool, LMD_TYPE_MAP, sizeof(TypeMap));
    map_node->type = (Type*)map_type;

    // create key_expr: attr_name: val_expr
    AstNamedNode* key_node = (AstNamedNode*)alloc_ast_node_from_span(tp,
        AST_NODE_KEY_EXPR, span, sizeof(AstNamedNode));
    key_node->name = name_pool_create_strview(tp->name_pool, attr_name);
    key_node->as = val_expr;
    key_node->type = val_expr->type;
    map_node->item = (AstNode*)key_node;

    // create shape entry
    ShapeEntry* entry = (ShapeEntry*)pool_calloc(tp->pool, sizeof(ShapeEntry));
    StrView* name_view = (StrView*)pool_calloc(tp->pool, sizeof(StrView));
    name_view->str = key_node->name->chars;
    name_view->length = key_node->name->len;
    entry->name = name_view;
    shape_entry_set_type(entry, val_expr->type);
    entry->byte_offset = 0;

    map_type->shape = entry;
    map_type->length = 1;
    map_type->byte_size = entry->storage.byte_size;

    arraylist_append(tp->type_list, map_type);
    map_type->type_index = tp->type_list->length - 1;

    return (AstNode*)map_node;
}

// Merge two map AST nodes: append src map's items and shape entries to dst map
// Used when multiple ns.attr attrs share the same ns prefix
static void merge_ns_attr_maps(Transpiler* tp, AstNode* dst_item, AstNode* src_item) {
    if (!dst_item || !src_item) return;
    if (dst_item->type->type_id != LMD_TYPE_MAP || src_item->type->type_id != LMD_TYPE_MAP) return;

    AstMapNode* dst = (AstMapNode*)dst_item;
    AstMapNode* src = (AstMapNode*)src_item;
    TypeMap* dst_type = (TypeMap*)dst->type;
    TypeMap* src_type = (TypeMap*)src->type;

    // append src items to dst item linked list
    AstNode* last_item = dst->item;
    while (last_item && last_item->next) last_item = last_item->next;
    if (last_item) last_item->next = src->item;
    else dst->item = src->item;

    // append src shape entries to dst shape linked list
    ShapeEntry* last_entry = NULL;
    FOR_EACH_MAP_FIELD(dst_type, entry) last_entry = entry;
    ShapeEntry* src_last = NULL;
    FOR_EACH_MAP_FIELD(src_type, entry) src_last = entry;
    if (last_entry) {
        // update byte_offset for merged entries
        int byte_offset = last_entry->byte_offset + shape_entry_storage_size(last_entry);
        FOR_EACH_MAP_FIELD(src_type, src_entry) {
            src_entry->byte_offset = byte_offset;
            byte_offset += shape_entry_storage_size(src_entry);
        }
        last_entry->chain_next = src_type->shape;
    } else {
        dst_type->shape = src_type->shape;
    }
    // a type that tracks its last field keeps it at the joined tail: walks
    // stop there (D3.4.3)
    if (dst_type->last && src_last) dst_type->last = src_last;

    dst_type->length += src_type->length;
    dst_type->byte_size += src_type->byte_size;
}

// Find an existing named item (key_expr) in a linked list by key name
// Returns the AstNamedNode if found, NULL otherwise
static AstNamedNode* find_existing_named_item(AstNode* first_item, String* name) {
    AstNode* item = first_item;
    while (item) {
        if (item->node_type == AST_NODE_KEY_EXPR) {
            AstNamedNode* named = (AstNamedNode*)item;
            if (named->name && named->name->len == name->len &&
                memcmp(named->name->chars, name->chars, name->len) == 0) {
                return named;
            }
        }
        item = item->next;
    }
    return NULL;
}

// One source of truth for the base-type keywords. A table beats the former
// 30-branch if/else chain, and the hand parser uses the same mapping.
typedef struct { const char* name; Type* type; } BaseTypeName;
static const BaseTypeName BASE_TYPE_NAMES[] = {
    {"null", (Type*)&LIT_TYPE_NULL},      {"bool", (Type*)&LIT_TYPE_BOOL},
    {"int", (Type*)&LIT_TYPE_INT},        {"float", (Type*)&LIT_TYPE_FLOAT},
    {"complex", (Type*)&LIT_TYPE_COMPLEX},
    // f64 is accepted on input but canonicalizes to float.
    {"f64", (Type*)&LIT_TYPE_FLOAT},      {"decimal", (Type*)&LIT_TYPE_DECIMAL},
    {"integer", (Type*)&LIT_TYPE_INTEGER},{"number", (Type*)&LIT_TYPE_NUMBER},
    // S11.1.7: the empty type, the canonical form of every type that admits nothing
    {"none", (Type*)&LIT_TYPE_NONE},
    {"string", (Type*)&LIT_TYPE_STRING},  {"symbol", (Type*)&LIT_TYPE_SYMBOL},
    // PTH30: `path` is a scalar type disjoint from `symbol`, not a sub-symbol.
    // The runtime tag has always been separate (LMD_TYPE_PATH); this is the
    // annotation name, so `x is path` resolves instead of degrading to ANY.
    {"path", (Type*)&LIT_TYPE_PATH},
    // PTH30: the URI alias — `reference` = `symbol | path` (URN | URL).
    {"reference", (Type*)&LIT_TYPE_REFERENCE},
    {"datetime", (Type*)&LIT_TYPE_DTIME}, {"time", (Type*)&LIT_TYPE_TIME},
    {"date", (Type*)&LIT_TYPE_DATE},      {"binary", (Type*)&LIT_TYPE_BINARY},
    {"list", (Type*)&LIT_TYPE_LIST},      {"range", (Type*)&LIT_TYPE_RANGE},
    {"array", (Type*)&LIT_TYPE_ARRAY},    {"map", (Type*)&LIT_TYPE_MAP},
    {"element", (Type*)&LIT_TYPE_ELMT},   {"object", (Type*)&LIT_TYPE_OBJECT},
    {"function", (Type*)&LIT_TYPE_FUNC},  {"type", (Type*)&LIT_TYPE_TYPE},
    {"error", (Type*)&LIT_TYPE_ERROR},
    {"i8", (Type*)&LIT_TYPE_I8},          {"i16", (Type*)&LIT_TYPE_I16},
    {"i32", (Type*)&LIT_TYPE_I32},        {"i64", (Type*)&LIT_TYPE_INT64},
    {"u8", (Type*)&LIT_TYPE_U8},          {"u16", (Type*)&LIT_TYPE_U16},
    {"u32", (Type*)&LIT_TYPE_U32},        {"u64", (Type*)&LIT_TYPE_U64},
    {"f16", (Type*)&LIT_TYPE_F16},        {"f32", (Type*)&LIT_TYPE_F32},
};

// `any` sits past the table: it is the one entry that is not a constant,
// because it records whether the annotation spelled it explicitly.
static const int BASE_TYPE_ANY_INDEX =
    (int)(sizeof(BASE_TYPE_NAMES) / sizeof(BASE_TYPE_NAMES[0]));

int lambda_base_type_index(StrView name) {
    if (strview_equal(&name, "any")) return BASE_TYPE_ANY_INDEX;
    for (int i = 0; i < BASE_TYPE_ANY_INDEX; i++) {
        if (strview_equal(&name, BASE_TYPE_NAMES[i].name)) return i;
    }
    return -1;
}

Type* lambda_base_type_from_index(Transpiler* tp, int index) {
    if (index == BASE_TYPE_ANY_INDEX) return set_lit_type_any(tp, ANY_EXPLICIT);
    return index >= 0 && index < BASE_TYPE_ANY_INDEX ? BASE_TYPE_NAMES[index].type : NULL;
}

Type* lookup_base_type_name(Transpiler* tp, StrView name) {
    return lambda_base_type_from_index(tp, lambda_base_type_index(name));
}

static ShapeEntry* alloc_compiler_shape_entry(Pool* pool, String* name) {
    if (!name) return (ShapeEntry*)pool_calloc(pool, sizeof(ShapeEntry));
    // The field and its spelling view have the same script lifetime (D3.4.3).
    struct NamedShapeEntry { ShapeEntry field; StrView name; };
    auto* storage = (NamedShapeEntry*)pool_calloc(pool, sizeof(NamedShapeEntry));
    storage->name = {name->chars, name->len};
    storage->field.name = &storage->name;
    return &storage->field;
}

// Append one typed field to a shape under construction.
ShapeEntry* append_shape_entry_typed(Transpiler* tp, String* pooled_name, Type* field_type,
        ShapeEntry** shape, ShapeEntry** prev_entry, int byte_offset) {
    ShapeEntry* shape_entry = alloc_compiler_shape_entry(tp->pool, pooled_name);
    shape_entry_set_type(shape_entry, field_type);
    shape_entry->byte_offset = byte_offset;
    if (!*shape) *shape = shape_entry;
    else (*prev_entry)->chain_next = shape_entry;
    *prev_entry = shape_entry;
    return shape_entry;
}

void register_binary_type(Transpiler* tp, LambdaAstBinaryNode* binary) {
    Type* left = unwrap_simple_type_type(binary->left->type);
    Type* right = unwrap_simple_type_type(binary->right->type);
    if (reduce_binary_type_node(tp, binary, left, right)) return;
    binary->type = alloc_type(tp->pool, LMD_TYPE_TYPE, sizeof(TypeType));
    TypeBinary* type = (TypeBinary*)alloc_type_kind(tp->pool, TYPE_KIND_BINARY,
        sizeof(TypeBinary));
    ((TypeType*)binary->type)->type = (Type*)type;
    type->left = left;
    type->right = right;
    type->op = binary->op;
    arraylist_append(tp->type_list, binary->type);
    type->type_index = tp->type_list->length - 1;
}

// S11.1.6v2/S16.8.6v3: the counted occurrence is `T{n}` exactly, `T{n,m}`
// between, and `T{n+}` at least -- the open form echoes the bare `+` suffix
// rather than regex's trailing comma. The counted array is `T[n]` and a bare
// `T[]` is any length. `{n+}` and `[]` are unbounded above; the retired
// `[n+]`, `[n, m]` and `{n,}` never reach here -- the parser rejects each
// with its replacement.
void parse_occurrence_count(StrView op_str, int* min_count, int* max_count) {
    *min_count = 0;
    *max_count = -1;  // unbounded by default

    if (op_str.length < 2) { return; }
    char open = op_str.str[0];
    if (open != '[' && open != '{') { return; }
    char close = open == '[' ? ']' : '}';
    if (op_str.length == 2 && op_str.str[1] == close) { return; }

    const char* p = op_str.str + 1;
    const char* end = op_str.str + op_str.length;
    int first = 0;
    bool has_first = false;
    while (p < end && *p >= '0' && *p <= '9') {
        first = first * 10 + (*p - '0');
        p++;
        has_first = true;
    }
    if (!has_first) { return; }
    // a lone count is exact: `{2}` and `[2]` both mean exactly two
    *min_count = first;
    *max_count = first;

    while (p < end && (*p == ' ' || *p == '\t')) p++;
    if (p >= end) { return; }
    // `{n+}` leaves the upper bound open
    if (*p == '+') { *max_count = -1; return; }
    if (*p != ',') { return; }
    p++;
    while (p < end && (*p == ' ' || *p == '\t')) p++;
    int second = 0;
    bool has_second = false;
    while (p < end && *p >= '0' && *p <= '9') {
        second = second * 10 + (*p - '0');
        p++;
        has_second = true;
    }
    if (has_second) *max_count = second;
}

static ShapeEntry* build_map_shape_entry(Transpiler* tp, TypeMap* owner, AstNode* item,
                                         bool is_spread, bool normalize_type) {
    ShapeEntry* shape_entry = alloc_compiler_shape_entry(tp->pool,
        is_spread ? NULL : ((AstNamedNode*)item)->name);
    // a nameless slot makes owner->length stop counting fields; see TypeMap::has_spread
    if (is_spread && owner) owner->has_spread = true;
    Type* field_type = item->type;
    if (normalize_type && field_type && field_type->type_id == LMD_TYPE_TYPE) {
        bool is_type_value = !is_spread &&
            ast_is_explicit_type_value(((AstNamedNode*)item)->as);
        if (is_type_value) {
            field_type = &TYPE_TYPE;
        } else if (!type_is_global_meta_type(field_type) &&
                   field_type->kind == TYPE_KIND_SIMPLE) {
            field_type = ((TypeType*)field_type)->type;
        }
    }
    // D7.1.3/S7.8.1: a slot fed by a possible defect cannot be a native lane
    if (!is_spread && ast_expr_may_defect(((AstNamedNode*)item)->as, 0)) {
        field_type = &TYPE_ANY;
    }
    shape_entry_set_type(shape_entry, field_type);
    if (!shape_entry->name && !(field_type->type_id == LMD_TYPE_MAP ||
                                field_type->type_id == LMD_TYPE_ANY)) {
        if (normalize_type) {
            log_error("invalid map item type %s, should be map or any",
                get_type_name(field_type->type_id));
        } else {
        }
    }
    return shape_entry;
}

static bool ast_node_is_syntactic_spread_key(Transpiler* tp, AstNode* item) {
    if (!item || item->node_type != AST_NODE_KEY_EXPR) return false;
    if (((AstNamedNode*)item)->is_spread) return true;

    // A quoted `'*'` remains an ordinary key. The source spelling is retained
    // after the syntax sink has built the map item, so inspect it here
    // instead of collapsing name text into spread semantics.
    StrView source = ast_node_source(tp, item);
    return source.length > 0 && source.str[0] == '*';
}

// S2.3.1v2: check written names before namespace lowering or item relinking;
// computed keys and spread contents keep their runtime replacement semantics.
static bool validate_literal_keys(Transpiler* tp, AstNode* items) {
    struct WrittenKey { String* name; Target* ns; };
    WrittenKey local_keys[16];
    WrittenKey* seen = local_keys;
    size_t limit = sizeof(local_keys) / sizeof(local_keys[0]);
    size_t used = 0;
    bool dynamic = false;
    for (AstNode* item = items; item; item = item->next) {
        if (item->node_type != AST_NODE_KEY_EXPR) continue;
        AstNamedNode* named = (AstNamedNode*)item;
        named->is_spread = ast_node_is_syntactic_spread_key(tp, item);
        if (named->is_spread || named->key) { dynamic = true; continue; }
        if (!named->name) continue;
        String* name = named->name;
        Target* ns = NULL;
        if (tp->namespaces) {
            StrView source = ast_node_source(tp, item);
            if (!source.length || source.str[0] != '\'') {
                StrView local = {};
                ns = lambda_namespace_qualify(tp, {name->chars, name->len}, &local);
                if (ns) name = name_pool_create_strview(tp->name_pool, local);
            }
        }
        for (size_t i = 0; i < used; i++) {
            if (same_name_string(seen[i].name, name) && target_equal(seen[i].ns, ns)) {
                record_semantic_error_span(tp, item->source_span, ERR_DUPLICATE_KEY,
                    "duplicate explicit key '%.*s' in literal",
                    (int)named->name->len, named->name->chars);
                break;
            }
        }
        // Size the scratch table once if the literal outgrows the local array.
        if (used == limit) {
            limit += ast_linked_node_count(item);
            seen = (WrittenKey*)mem_alloc(limit * sizeof(WrittenKey), MEM_CAT_TEMP);
            if (!seen) { tp->build_allocation_failed = true; return dynamic; }
            memcpy(seen, local_keys, sizeof(local_keys));
        }
        seen[used++] = {name, ns};
    }
    if (seen != local_keys) mem_free(seen);
    return dynamic;
}

// A map node holds the raw item list its items were reduced into; resolution
// relinks it as the retained item chain.
static void resolve_map(Transpiler* tp, AstMapNode* ast_node) {
    AstNode* items = ast_node->item;
    bool dynamic = validate_literal_keys(tp, items);
    dynamic |= resolve_qualified_literal_keys(tp, items);
    ast_node->type = alloc_type(tp->pool, LMD_TYPE_MAP, sizeof(TypeMap));
    TypeMap* type = (TypeMap*)ast_node->type;
    // An AST literal site reuses this shape for every evaluation; retain it as
    // an immutable recipe so a field write cannot retag a sibling's layout (S1.6, S9.1.2).
    type->is_transition_shared_shape = true;

    if (dynamic) {
        // S16.8.9: source order, including spreads, reaches the runtime
        // builder intact because it owns computed-name replacement. A spread
        // can be a VMap, whose fields have no static raw-Map storage shape.
        ast_node->has_computed_key = true;
        type->has_spread = true;
        arraylist_append(tp->type_list, type);
        type->type_index = tp->type_list->length - 1;
        return;
    }

    ShapeEntry* prev_entry = NULL;
    int byte_offset = 0;
    for (AstNode* item = items; item; item = item->next) {
        ShapeEntry* shape_entry = build_map_shape_entry(tp, type, item, false, true);
        shape_entry->byte_offset = byte_offset;
        if (!prev_entry) { type->shape = shape_entry; }
        else { prev_entry->chain_next = shape_entry; }
        prev_entry = shape_entry;

        type->length++;
        byte_offset += shape_entry->storage.byte_size;
    }
    type->byte_size = byte_offset;

    arraylist_append(tp->type_list, type);
    type->type_index = tp->type_list->length - 1;
    return;
}

static TypeObject* lookup_object_type_for_tag(Transpiler* tp, StrView tag_name, NameEntry** declaration = NULL) {
    NameEntry* entry = lookup_name(tp, tag_name);
    if (declaration) *declaration = entry;
    if (!entry || !entry->node || !entry->node->type) return NULL;
    Type* resolved = entry->node->type;
    if (resolved->type_id != LMD_TYPE_TYPE) return NULL;
    Type* inner = ((TypeType*)resolved)->type;
    // D3.1.1 phase 2: a nominal type now wears its structural kind, so the
    // tag is recognised by its nominal record rather than by an object tag.
    return type_nominal_record(inner) ? (TypeObject*)inner : NULL;
}

// S11.4.10, S11.4.1v3: an object literal is a nominal binding, so each field
// meets its declared contract. A value that cannot fit is a compile error, and
// so is a required field left without a value; a value the compiler cannot
// prove is admitted at construction (deferred_fields). A spread supplies its
// fields at run time, so they are always deferred.
static void check_object_literal_fields(Transpiler* tp, AstObjectLiteralNode* object,
        String* type_name, TypeObject* object_type) {
    bool has_spread = ast_object_literal_spread_value(object) != NULL;
    int index = 0;
    for (ShapeEntry* field = object_type->shape; field && index < object_type->length;
            field = typemap_next_field(object_type, field), index++) {
        if (!field->name || !field->type) continue;
        AstNode* value = ast_object_literal_value_for_shape(object, field);
        AstNode* source = value ? value : has_spread ? NULL : field->default_value;
        StaticBoundaryResult relation;
        if (source) {
            relation = static_boundary_relation(source->type, field->type);
        } else if (has_spread) {
            relation = STATIC_BOUNDARY_DEFERRED;
        } else {
            // S16.9.5: nullable values do not permit omitting a required field.
            relation = field->is_optional
                ? STATIC_BOUNDARY_PROVEN : STATIC_BOUNDARY_REJECTED;
        }
        if (relation == STATIC_BOUNDARY_DEFERRED) {
            object->deferred_fields |= object_field_deferred_bit(index);
            continue;
        }
        if (relation != STATIC_BOUNDARY_REJECTED) continue;
        int line = (int)ast_node_start_point(tp, value ? value : (AstNode*)object).row + 1;
        if (!source) {
            record_type_error_code(tp, line, ERR_UNDEFINED_FIELD,
                "object '%.*s' is missing required field '%.*s'",
                (int)type_name->len, type_name->chars,
                (int)field->name->length, field->name->str);
            continue;
        }
        char expected_name[128];
        char actual_name[128];
        lambda_type_format_contract_name(field->type, expected_name, sizeof(expected_name));
        lambda_type_format_name(source->type, actual_name, sizeof(actual_name));
        record_type_error(tp, line, "field '%.*s' of object '%.*s' expects %s, but got %s",
            (int)field->name->length, field->name->str,
            (int)type_name->len, type_name->chars, expected_name, actual_name);
    }
}

static void fill_object_literal(Transpiler* tp, AstObjectLiteralNode* object,
        String* type_name, TypeObject* object_type, AstNode* children) {
    object->type_name = type_name;
    object->type = (Type*)object_type;
    object->item = NULL;
    object->content = NULL;
    object->deferred_fields = 0;

    AstNode* prev = NULL;
    for (AstNode* raw = children; raw;) {
        AstNode* next = raw->next;
        raw->next = NULL;
        if (raw->node_type == AST_NODE_CONTENT) {
            // S2.1.3: an object is a nominally-typed element, so its literal
            // carries content beside attributes. This arm used to fall through
            // and silently discard it.
            object->content = raw;
        } else {
            bool spread = raw->node_type == AST_NODE_KEY_EXPR &&
                ast_node_is_syntactic_spread_key(tp, raw);
            // optional constructors retain named spreads for the shared map builder.
            bool sparse = typemap_has_optional_fields(object_type);
            if (spread && sparse) ((AstNamedNode*)raw)->is_spread = true;
            AstNode* item = spread && !sparse ? ((AstNamedNode*)raw)->as : raw;
            if (item) {
                item->next = NULL;
                if (!object->item) object->item = item;
                else prev->next = item;
                prev = item;
            }
        }
        raw = next;
    }
    check_object_literal_fields(tp, object, type_name, object_type);
}

static bool join_expr_mentions_name(AstNode* node, String* name) {
    if (!node || !name) return false;
    while (node && node->node_type == AST_NODE_PRIMARY) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    if (!node) return false;

    switch (node->node_type) {
    case AST_NODE_IDENT: {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)node;
        return ident->name == name || (ident->name && ident->name->len == name->len &&
            memcmp(ident->name->chars, name->chars, name->len) == 0);
    }
    case AST_NODE_MEMBER_EXPR: {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
        // A field-name identifier is not a value binding; only the receiver can mention the loop var.
        return join_expr_mentions_name(field->object, name);
    }
    case AST_NODE_INDEX_EXPR:
    {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
        return join_expr_mentions_name(field->object, name) ||
               join_expr_mentions_name(field->field, name);
    }
    case AST_NODE_PATH_INDEX_EXPR: {
        AstPathIndexNode* path_idx = (AstPathIndexNode*)node;
        return join_expr_mentions_name(path_idx->base_path, name) ||
               join_expr_mentions_name(path_idx->segment_expr, name);
    }
    case AST_NODE_BINARY: {
        LambdaAstBinaryNode* bin = (LambdaAstBinaryNode*)node;
        return join_expr_mentions_name(bin->left, name) ||
               join_expr_mentions_name(bin->right, name);
    }
    case AST_NODE_UNARY:
    case AST_NODE_SPREAD: {
        AstUnaryNode* un = (AstUnaryNode*)node;
        return join_expr_mentions_name(un->operand, name);
    }
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        if (join_expr_mentions_name(call->function, name)) return true;
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            if (join_expr_mentions_name(arg, name)) return true;
        }
        return false;
    }
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        return join_expr_mentions_name(handler->operand, name) ||
            join_expr_mentions_name(handler->body, name) ||
            join_expr_mentions_name(handler->filter, name);
    }
    default:
        return false;
    }
}

static void append_join_key_spec(Transpiler* tp, AstLoopNode* loop, AstNode* prior_expr, AstNode* new_expr) {
    // Direct reductions have no parser node; the loop span is the shared
    // source anchor for both builders.
    AstJoinKey* spec = (AstJoinKey*)alloc_ast_node_from_span(tp,
        AST_NODE_JOIN_KEY, loop->source_span, sizeof(AstJoinKey));
    spec->prior_expr = prior_expr;
    spec->new_expr = new_expr;
    if (!loop->join_keys) {
        loop->join_keys = spec;
    } else {
        AstJoinKey* tail = loop->join_keys;
        while (tail->next) tail = (AstJoinKey*)tail->next;
        tail->next = (AstNode*)spec;
    }
    loop->join_key_count++;
}

static void build_join_key_specs(Transpiler* tp, AstLoopNode* loop, AstNode* on_expr) {
    AstNode* expr = on_expr;
    while (expr && expr->node_type == AST_NODE_PRIMARY) {
        expr = ((AstPrimaryNode*)expr)->expr;
    }
    // FC5/S14.1.3: a hash join executes only equality conjunctions; anything
    // else is a compile error, never a silent O(n*m) loop or an empty result.
    if (!expr || expr->node_type != AST_NODE_BINARY) {
        record_semantic_error_span(tp, on_expr->source_span, ERR_FOR_CLAUSE,
            "join `on` must be an equality or an `and` of equalities; put other conditions in `where`");
        return;
    }

    LambdaAstBinaryNode* bin = (LambdaAstBinaryNode*)expr;
    if (bin->op == OPERATOR_AND) {
        build_join_key_specs(tp, loop, bin->left);
        build_join_key_specs(tp, loop, bin->right);
        return;
    }
    if (bin->op != OPERATOR_EQ) {
        record_semantic_error_span(tp, expr->source_span, ERR_FOR_CLAUSE,
            "join `on` supports only equality tests; put other conditions in `where`");
        return;
    }

    bool left_new = join_expr_mentions_name(bin->left, loop->name);
    bool right_new = join_expr_mentions_name(bin->right, loop->name);
    if (left_new == right_new) {
        record_semantic_error_span(tp, expr->source_span, ERR_FOR_CLAUSE,
            "each join equality must mention the new source '%.*s' on exactly one side",
            (int)loop->name->len, loop->name->chars);
        return;
    }
    if (left_new) append_join_key_spec(tp, loop, bin->right, bin->left);
    else append_join_key_spec(tp, loop, bin->left, bin->right);
}

static String* infer_group_key_alias(Transpiler* tp, AstNode* key_expr) {
    AstNode* scan = key_expr;
    while (scan && scan->node_type == AST_NODE_PRIMARY) {
        scan = ((AstPrimaryNode*)scan)->expr;
    }
    if (!scan || scan->node_type != AST_NODE_MEMBER_EXPR) {
        return NULL;
    }
    AstNode* field = ((LambdaAstFieldNode*)scan)->field;
    while (field && field->node_type == AST_NODE_PRIMARY) {
        field = ((AstPrimaryNode*)field)->expr;
    }
    if (!field || field->node_type != AST_NODE_IDENT) {
        return NULL;
    }
    return ((LambdaAstIdentNode*)field)->name;
}

static void enter_for_group_scope(Transpiler* tp, AstForNode* for_node) {
    NameScope* row_scope = for_node->vars;
    NameScope* parent = row_scope ? row_scope->parent : tp->current_scope;
    bool is_proc = tp->current_scope && tp->current_scope->is_proc;
    // Grouping commits the row-scope boundary before aggregate clauses. The
    // post-group name can see the enclosing scope but never loop/let bindings.
    if (row_scope && tp->current_scope == row_scope) {
        lambda_ast_leave_scope(tp, row_scope);
    }
    lambda_ast_enter_scope_with_parent(tp, parent, is_proc);
}

// A TypeParam keeps its carrier's compact Type prefix -- the view native call
// lowering reads -- and TYPE_KIND_PARAM marks the record. Every AST_NODE_PARAM
// binding owns one, so its consumers never test `kind` on a plain Type.
TypeParam* alloc_type_param(Pool* pool, const Type* carrier) {
    TypeParam* param = (TypeParam*)alloc_type(pool, LMD_TYPE_ANY, sizeof(TypeParam));
    *(Type*)param = carrier ? *carrier : TYPE_ANY;
    param->kind = TYPE_KIND_PARAM;
    return param;
}

// Fold a declared type into a TypeParam: copy the compact Type prefix, restore
// the param-only flags, then choose the retained contract and full_type. Shared
// with the type-pattern hand parser, which builds `fn(a: T)` params from spans.
void apply_declared_param_type(Transpiler* tp, TypeParam* param_type, Type* declared) {
    bool was_optional = param_type->is_optional;
    bool was_var_param = param_type->is_var_param;
    AstNode* default_value = param_type->default_value;
    // Copy base Type fields
    *(Type*)param_type = *declared;
    param_type->kind = TYPE_KIND_PARAM;
    param_type->is_optional = was_optional;
    param_type->is_var_param = was_var_param;
    param_type->default_value = default_value;

    apply_param_contract(param_type, parameter_contract_for_declared(tp, declared,
        was_optional, default_value), true);
}

void apply_param_contract(TypeParam* param_type, Type* parameter_contract,
        bool is_explicit) {
    set_param_contract(param_type, parameter_contract, is_explicit);

    // For complex types (TypeBinary, TypeUnary) and named map/object types,
    // store pointer to full type so downstream code can reach the extended
    // fields (shape, struct_name, methods, ...).
    if (!is_global_simple_type(parameter_contract) &&
            (parameter_contract->kind == TYPE_KIND_BINARY ||
             parameter_contract->kind == TYPE_KIND_UNARY)) {
        param_type->full_type = parameter_contract;
    } else if (is_param_full_type_id(parameter_contract->type_id)) {
        param_type->full_type = parameter_contract;
    } else {
        param_type->full_type = NULL;
    }
}

// Wrapper over the static inline setter so the hand parser can declare a fn
// type's return contract without duplicating the field assignments.
void set_fn_return_contract(Transpiler* tp, TypeFunc* fn_type, Type* contract, bool is_explicit) {
    lambda_function_set_outcome_contract(tp->pool, fn_type, contract, is_explicit);
}

static AstNamedNode* build_named_argument_syntax(Transpiler* tp,
        SourceSpan span, StrView name, AstNode* value) {
    AstNamedNode* ast_node = (AstNamedNode*)alloc_syntax_node(tp,
        AST_NODE_NAMED_ARG, span, sizeof(AstNamedNode), LSF_NAMED_ARG, 0);
    ast_node->name = name_pool_create_strview(tp->name_pool, name);
    ast_node->as = value;
    return ast_node;
}

struct AliasReturnSites {
    ArrayList* values = NULL;
    bool collected = false;
    bool failed = false;
    ~AliasReturnSites() { if (values) arraylist_free(values); }

    void note(AstNode* value) {
        if (failed) return;
        if (!values) values = arraylist_new(4);
        if (!values || !arraylist_append(values, value)) failed = true;
    }
};

static bool collect_alias_return_site(AstNode* node, void* data) {
    if (node->node_type == AST_NODE_RETURN_STAM)
        ((AliasReturnSites*)data)->note(((AstReturnNode*)node)->value);
    return true;
}

struct CowParamRetentionSites {
    AstNode* local[48];
    int count = 0;
    ArrayList* overflow = NULL;
    bool failed = false;
    bool collected = false;
    ~CowParamRetentionSites() { if (overflow) arraylist_free(overflow); }
};

static bool collect_cow_retention_site(AstNode* node, void* data);

struct FunctionExitFacts {
    AliasReturnSites returns;
    CowParamRetentionSites retention;
    bool may_raise = false;
    bool may_exit = false;
    bool may_write_through = true;
};

struct FunctionDefectRetentionScan {
    AstDefectScan defect;
    CowParamRetentionSites* retention;
};

static bool collect_defects_and_retention(AstNode* node, void* opaque) {
    auto* scan = (FunctionDefectRetentionScan*)opaque;
    bool collect = collect_cow_retention_site(node, scan->retention);
    return ast_find_defect_origin(node, &scan->defect) || collect;
}

static void ast_note_function_defect(AstFuncNode* fn, TypeFunc* signature,
        FunctionExitFacts* exits) {
    AstDefectScan scan = {fn, signature->has_explicit_return_contract
        ? signature->return_contract : NULL, false};
    if (exits && fn->param && !exits->retention.collected) {
        // A return-contract visit may already own the retention census. If
        // it skipped the body, fill the census alongside defect discovery.
        FunctionDefectRetentionScan shared = {scan, &exits->retention};
        walk_lambda_ast(fn->body, collect_defects_and_retention, &shared, false);
        scan.found = shared.defect.found;
        exits->retention.collected = true;
    } else {
        walk_lambda_ast(fn->body, ast_find_defect_origin, &scan, false);
    }
    AstNode* body = ast_unwrap_primary_to_leaf(fn->body);
    if (!scan.found && scan.return_contract && body && body->node_type != AST_NODE_CONTENT &&
            ast_return_boundary_relation(fn, body, scan.return_contract) != STATIC_BOUNDARY_PROVEN) {
        scan.found = true;   // the tail is the value the declared return checks
    }
    signature->may_defect = scan.found;
    signature->defect_known = true;
}

typedef struct ReturnBoundaryScan {
    Transpiler* tp;
    Type* expected;
    String* function_name;
    AstFuncNode* function;
    bool admission_may_fail;
    AliasReturnSites* sites;
    CowParamRetentionSites* retention;
} ReturnBoundaryScan;

typedef struct ReturnErrorOriginScan {
    Transpiler* tp;
    LambdaAstCallNode* call;
} ReturnErrorOriginScan;

static bool find_first_return_error_call(AstNode* node, void* data) {
    ReturnErrorOriginScan* scan = (ReturnErrorOriginScan*)data;
    // a handler can contain an error before the return boundary.
    // stop after the first origin instead of overwriting it with later calls.
    if (scan->call || !node || (!ordinary_outcome_has_error(scan->tp, node) &&
            !lambda_type_comparison_may_error(node->type, true, false))) return false;
    if (node->node_type == AST_NODE_CALL_EXPR) {
        scan->call = (LambdaAstCallNode*)node;
        return false;
    }
    if (node->node_type == AST_NODE_HANDLER_EXPR) {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        walk_lambda_ast(handler->body, find_first_return_error_call, data, false);
        walk_lambda_ast(handler->filter, find_first_return_error_call, data, false);
        return false;
    }
    return true;
}

static bool error_call_name(Transpiler* tp, LambdaAstCallNode* call, const char** name, int* length) {
    if (!call || !name || !length) return false;
    AstNode* callee = call->function;
    while (callee && callee->node_type == AST_NODE_PRIMARY) {
        callee = ((AstPrimaryNode*)callee)->expr;
    }
    if (callee && callee->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        if (info && info->name) {
            *name = info->name;
            *length = (int)strlen(info->name);
            return true;
        }
    }
    if (callee && callee->node_type == AST_NODE_IDENT) {
        String* ident_name = ((LambdaAstIdentNode*)callee)->name;
        if (ident_name) {
            *name = ident_name->chars;
            *length = (int)ident_name->len;
            return true;
        }
    }
    if (callee && callee->node_type == AST_NODE_MEMBER_EXPR) {
        StrView member = ast_node_source(tp, callee);
        *name = member.str;
        *length = (int)member.length;
        return true;
    }
    return false;
}

static TypeFunc* call_function_signature(LambdaAstCallNode* call) {
    AstNode* function = call ? ast_unwrap_primary_to_leaf(call->function) : NULL;
    return function ? lambda_type_func_signature(function->type) : NULL;
}

static AstNode* describe_return_error_call(Transpiler* tp, LambdaAstCallNode* call, char* reason,
        size_t capacity, bool* argument_error) {
    TypeFunc* signature = call_function_signature(call);
    if (signature && signature->may_return_error &&
            !lambda_type_accepts_error(signature->return_contract)) {
        snprintf(reason, capacity, "callee's deferred return validation may fail");
    } else if (signature && call->can_raise) {
        snprintf(reason, capacity, "callee's return contract admits an error outcome");
    } else if (signature && !signature->may_return_error &&
            !lambda_type_has_proven_error(function_success_result_type(signature))) {
        // use the same slot binding and predicate as call validation (S7.7.3),
        // including named operands and the pipe's virtual first argument.
        AstNode* arguments[LAMBDA_MAX_FUNCTION_ARGS] = {0};
        int count = resolve_call_boundary_arguments(call, call->pipe_receiver, arguments);
        AstFuncNode* definition = ast_direct_call_function(call);
        AstNamedNode* named = definition ? definition->param : NULL;
        TypeParam* parameter = signature->param;
        for (int index = 0; parameter && index < count;
                index++, parameter = parameter->next,
                named = named ? (AstNamedNode*)named->next : NULL) {
            AstNode* argument = arguments[index];
            if (!parameter_short_circuits_argument_error(tp, parameter, argument)) continue;
            char actual_name[128], expected_name[128], parameter_name[128] = "";
            lambda_type_format_name(argument->type, actual_name, sizeof(actual_name));
            lambda_type_format_contract_name(parameter->contract_type,
                expected_name, sizeof(expected_name));
            if (named && named->name) {
                snprintf(parameter_name, sizeof(parameter_name), " ('%.*s')",
                    (int)named->name->len, named->name->chars);
            }
            snprintf(reason, capacity,
                "argument %d%s has type %s, which may contain error; parameter requires %s",
                index + 1, parameter_name, actual_name, expected_name);
            *argument_error = true;
            return argument;
        }
    }
    if (!reason[0]) {
        char result_name[128];
        lambda_type_format_name(call->type, result_name, sizeof(result_name));
        snprintf(reason, capacity, "call result has type %s", result_name);
    }
    return (AstNode*)call;
}

static void record_return_contract_error(Transpiler* tp, AstFuncNode* fn,
        AstNode* site, Type* expected, Type* actual, bool has_explicit_contract) {
    LambdaSourcePoint point = ast_node_start_point(tp, site ? site : (AstNode*)fn);
    ReturnErrorOriginScan origin = {tp, NULL};
    if (site) walk_lambda_ast(site, find_first_return_error_call, &origin, false);
    const char* call_name = NULL;
    int call_name_length = 0;
    // An admitted error arm cannot explain an incompatible normal alternative.
    if (lambda_type_has_proven_error(actual) &&
            !lambda_type_accepts_error(expected) && origin.call) {
        if (!error_call_name(tp, origin.call, &call_name, &call_name_length)) {
            call_name = "<function>";
            call_name_length = 10;
        }
        char reason[384] = "", message[768], help[768], contract[128];
        bool argument_error = false;
        AstNode* cause = describe_return_error_call(tp, origin.call, reason,
            sizeof(reason), &argument_error);
        snprintf(message, sizeof(message),
            "function '%.*s' may return error from call to '%.*s': %s",
            fn->name ? (int)fn->name->len : 10,
            fn->name ? fn->name->chars : "<function>", call_name_length, call_name, reason);
        lambda_type_format_contract_name(expected, contract, sizeof(contract));
        snprintf(help, sizeof(help),
            "The %s return contract `%s` excludes error. %s"
            "Recover with `call(...) ^ { default }`, or declare `T^` / `T | error` "
            "and retain the outcome or propagate with `call(...)^`.",
            has_explicit_contract ? "declared" : "implicit", contract,
            argument_error
                ? "Narrow the argument to an error-free type or handle its error before this call. " : "");
        LambdaError* error = record_semantic_error_message(tp, cause->source_span,
            ERR_RETURN_TYPE_MISMATCH, message);
        err_add_help(error, help);
        return;
    }
    char expected_name[128];
    char actual_name[128];
    lambda_type_format_name(expected, expected_name, sizeof(expected_name));
    lambda_type_format_name(actual, actual_name, sizeof(actual_name));
    if (has_explicit_contract) {
        // Keep the established declared-return wording for source-compatible
        // diagnostics; implicit fn firewalls identify their synthesized rule.
        record_type_error_code(tp, (int)point.row + 1, ERR_RETURN_TYPE_MISMATCH,
            "function '%.*s' body returns type %s, declared return type %s",
            fn->name ? (int)fn->name->len : 10,
            fn->name ? fn->name->chars : "<function>",
            actual_name, expected_name);
        return;
    }
    record_type_error_code(tp, (int)point.row + 1, ERR_RETURN_TYPE_MISMATCH,
        "function '%.*s' body returns type %s, implicit return contract is %s",
        fn->name ? (int)fn->name->len : 10,
        fn->name ? fn->name->chars : "<function>",
        actual_name, expected_name);
}

static void retain_call_propagation_errors(Transpiler* tp, LambdaAstCallNode* call) {
    if (!call->propagate) return;
    call->propagated_error_type = lambda_type_union_normalized(tp->pool,
        call->propagated_error_type, lambda_type_error_outcomes(tp->pool, call->type));
}

static Type* propagated_error_outcomes(Transpiler* tp, AstNode* node) {
    if (!node) return NULL;
    if (node->node_type == AST_NODE_CALL_EXPR) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        return call->propagate ? call->propagated_error_type : NULL;
    }
    if (node->node_type == AST_NODE_UNARY &&
            ((AstUnaryNode*)node)->op == OPERATOR_PROPAGATE) {
        return lambda_type_error_outcomes(tp->pool, ((AstUnaryNode*)node)->operand->type);
    }
    return NULL;
}

static Type* return_value_proof_type(Transpiler* tp, AstNode* value) {
    AstNode* node = ast_unwrap_primary_to_leaf(value);
    if (!node) return &TYPE_NULL;
    if (node->node_type == AST_NODE_CONTENT &&
            !((AstListNode*)node)->procedural_results) {
        AstNode* result = ast_content_single_value(((AstListNode*)node)->item);
        if (result) return return_value_proof_type(tp, result);
    } else if (node->node_type == AST_NODE_IF_EXPR) {
        AstIfNode* branch = (AstIfNode*)node;
        // S2.5.4v3/S3.5: branch blocks with one produced result retain that
        // proof; an uncertain condition must keep its possible error outcome.
        if (branch->cond && !lambda_type_accepts_error(branch->cond->type)) {
            return lambda_type_union_normalized(tp->pool,
                return_value_proof_type(tp, branch->then),
                return_value_proof_type(tp, branch->otherwise));
        }
    }
    return node->type ? node->type : &TYPE_ANY;
}

static bool procedural_body_exits(AstNode* node);

static bool validate_declared_return_boundary(AstNode* node, void* data) {
    ReturnBoundaryScan* scan = (ReturnBoundaryScan*)data;
    if (!node) return true;
    if (scan->retention) collect_cow_retention_site(node, scan->retention);
    Type* actual = NULL;
    if (node->node_type == AST_NODE_RETURN_STAM) {
        AstNode* value = ((AstReturnNode*)node)->value;
        if (scan->sites) scan->sites->note(value);
        actual = return_value_proof_type(scan->tp, value);
        if (!lambda_type_has_proven_error(actual) && !lambda_type_accepts_error(scan->expected) &&
                ordinary_outcome_has_error(scan->tp, value))
            actual = &TYPE_ERROR;
    } else if (node->node_type == AST_NODE_RAISE_EXPR || node->node_type == AST_NODE_RAISE_STAM) {
        AstNode* value = ((AstRaiseNode*)node)->value;
        actual = value && value->type && value->type->type_id == LMD_TYPE_ERROR
            ? value->type : &TYPE_ERROR;
    } else {
        actual = propagated_error_outcomes(scan->tp, node);
        if (!actual) return true;
    }
    // S11.4.2v3: raised and returned errors cross the same complete contract.
    StaticBoundaryResult relation = node->node_type == AST_NODE_RETURN_STAM
        ? ast_return_boundary_relation(scan->function,
            ((AstReturnNode*)node)->value, scan->expected, actual)
        : static_boundary_relation(actual, scan->expected);
    scan->admission_may_fail |= relation == STATIC_BOUNDARY_DEFERRED &&
        scan->expected != &TYPE_ANY_NO_ERROR;
    if (relation == STATIC_BOUNDARY_REJECTED) {
        LambdaSourcePoint point = ast_node_start_point(scan->tp, node);
        char expected_name[128];
        char actual_name[128];
        lambda_type_format_name(scan->expected, expected_name, sizeof(expected_name));
        lambda_type_format_name(actual, actual_name, sizeof(actual_name));
        record_type_error_code(scan->tp, (int)point.row + 1, ERR_RETURN_TYPE_MISMATCH,
            "return from '%.*s' expected %s, got %s",
            scan->function_name ? (int)scan->function_name->len : 10,
            scan->function_name ? scan->function_name->chars : "<function>",
            expected_name, actual_name);
    }
    bool descend = should_continue_transpiling(scan->tp);
    // On a diagnostic-limit prune the site collection may be incomplete.
    if (!descend && scan->sites) scan->sites->failed = true;
    if (!descend && scan->retention) scan->retention->failed = true;
    return descend;
}

static bool validate_explicit_return_boundaries(Transpiler* tp, AstFuncNode* fn,
        Type* expected, AliasReturnSites* sites = NULL,
        CowParamRetentionSites* retention = NULL) {
    if (!fn || !fn->body || !expected || expected == &TYPE_ANY) return false;
    ReturnBoundaryScan scan = {tp, expected, fn->name, fn, false, sites, retention};
    // Nested functions own their return contracts.
    walk_lambda_ast(fn->body, validate_declared_return_boundary, &scan, false);
    if (sites) sites->collected = true;
    if (retention) retention->collected = true;
    return scan.admission_may_fail;
}

static void validate_function_return_contract(Transpiler* tp, AstFuncNode* fn,
        TypeFunc* signature, FunctionExitFacts* exits = NULL) {
    if (!fn || !signature) return;
    Type* expected = signature->return_contract ? signature->return_contract :
        signature->returned;
    if (!expected || expected == &TYPE_ANY) return;
    Type* actual = signature->is_proc ? signature->inferred_return :
        return_value_proof_type(tp, fn->body);
    // S12.1.2v3: completed fn/pn bodies cross only their explicit exits;
    // a collected branch type is not an additional fallthrough boundary.
    bool checks_tail = !procedural_body_exits(fn->body);
    StaticBoundaryResult body_relation = actual && checks_tail
        ? ast_return_boundary_relation(fn, fn->body, expected, actual) : STATIC_BOUNDARY_PROVEN;
    if (checks_tail && body_relation != STATIC_BOUNDARY_REJECTED &&
            !(body_relation == STATIC_BOUNDARY_DEFERRED && lambda_type_contract_has_binder(expected, true)) &&
            !lambda_type_accepts_error(expected) && ordinary_outcome_has_error(tp, fn->body)) {
        // S7.5.1v6: widening an outcome to any does not erase a known error.
        actual = &TYPE_ERROR;
        body_relation = STATIC_BOUNDARY_REJECTED;
    }
    if (actual && body_relation == STATIC_BOUNDARY_REJECTED) {
        record_return_contract_error(tp, fn, fn->body, expected, actual,
            signature->has_explicit_return_contract);
    }
    // S11.4.1v5: a deferred return admission can itself produce an ordinary
    // error at the call, without weakening the declared successful-value target.
    // The default non-error top checks only ordinary-error evidence, already
    // diagnosed above; an open recursive inference is not a new producer.
    signature->may_return_error |= body_relation == STATIC_BOUNDARY_DEFERRED &&
        expected != &TYPE_ANY_NO_ERROR;
    if (!exits || exits->may_exit)
        signature->may_return_error |= validate_explicit_return_boundaries(tp, fn, expected,
            exits && !exits->returns.collected ? &exits->returns : NULL,
            exits && fn->param ? &exits->retention : NULL);
}

// E228 is a property of the enclosing expression, not of an AST build order.
// Validate after the body exists so only an immediate documented handler can
// consume an enforcing call; arbitrary wrappers must not hide the obligation.
static void record_unhandled_error_call(Transpiler* tp, LambdaAstCallNode* call) {
    if (!tp || !call) return;
    const char* name = "function";
    int name_length = 8;
    error_call_name(tp, call, &name, &name_length);
    record_semantic_error_span(tp, call->source_span, ERR_UNHANDLED_ERROR,
        "error from '%.*s' must be handled: retain it in a binding, use '%.*s(...)^' to propagate, "
        "or handle with '%.*s(...) ^ { ... }'",
        name_length, name, name_length, name, name_length, name);
}

static bool pattern_is_error_handler(AstNode* node, bool require_all_errors) {
    AstNode* pattern = ast_unwrap_primary_to_leaf(node);
    // A filter preserves unmatched errors; a match arm explicitly classifies them.
    if (require_all_errors && ast_constrained_type(pattern)) return false;
    if (!pattern || !pattern->type || pattern->type->type_id != LMD_TYPE_TYPE ||
            is_global_simple_type(pattern->type) ||
            pattern->type->kind != TYPE_KIND_SIMPLE) return false;
    // A named pattern has a TypePattern payload under the TYPE_TYPE meta-ID.
    // Only a simple TypeType owns the nested target below; treating a pattern
    // as that wrapper makes ordinary `case alias` dereference address 0x1.
    Type* type = ((TypeType*)pattern->type)->type;
    return type && boundary_unwrap_type(type)->type_id == LMD_TYPE_ERROR;
}

static bool match_arm_is_error_handler(AstMatchArm* arm) {
    return arm && pattern_is_error_handler(arm->pattern, false);
}

static bool match_has_error_handler(AstMatchNode* match) {
    if (!match) return false;
    for (AstMatchArm* arm = match->first_arm; arm; arm = (AstMatchArm*)arm->next) {
        if (match_arm_is_error_handler(arm)) return true;
    }
    return false;
}

// Explicit error-admitting parameter/container contracts keep their existing
// receiving policy; local bindings additionally admit inferred outcomes.
static bool contract_acknowledges_error(Type* contract) {
    // S7.5.1v6/S11.4.3: explicit any admits the same errors as any | error.
    return contract && lambda_type_accepts_error(contract);
}

// S7.5.2v4: inferred locals retain their outcome; explicit deferred admission
// warns but remains a checked, error-bearing binding rather than a control edge.
static bool binding_acknowledges_error(Type* declared) {
    return !declared || lambda_type_accepts_error(declared) ||
        static_boundary_relation(&TYPE_ERROR, declared) == STATIC_BOUNDARY_DEFERRED;
}

static bool parameter_is_error_acknowledgment(TypeParam* parameter) {
    return parameter && parameter->has_explicit_contract &&
        contract_acknowledges_error(parameter->contract_type);
}

typedef struct EnforcingCallWalk {
    Transpiler* tp;
    bool return_acknowledgment;
    AstNode* received_child;
    bool child_acknowledgment;
} EnforcingCallWalk;

static void validate_enforcing_calls_in_expression(Transpiler* tp, AstNode* node,
        bool immediate_acknowledgment, bool return_acknowledgment);
static void validate_view_return_contract(Transpiler* tp, AstViewNode* view);

// Any child that is not one of its parent's acknowledging positions. The
// generic traversal reaches every construct -- declarations, loops, views,
// queries -- so no statement form can hide an enforcing call (LR10-9).
static void validate_enforcing_child(AstNode* child, void* data) {
    EnforcingCallWalk* walk = (EnforcingCallWalk*)data;
    validate_enforcing_calls_in_expression(walk->tp, child,
        child == walk->received_child && walk->child_acknowledgment,
        walk->return_acknowledgment);
}

static void validate_enforcing_calls_in_list(Transpiler* tp, AstNode* items,
        bool tail_acknowledgment, bool return_acknowledgment) {
    for (AstNode* item = items; item; item = item->next) {
        // a block's value is its last item; the ones before it are statements
        validate_enforcing_calls_in_expression(tp, item,
            tail_acknowledgment && !item->next, return_acknowledgment);
    }
}

static bool outcome_requires_acknowledgment(Transpiler* tp, AstNode* node) {
    // Unknown inference alone is not evidence of an ordinary-error producer;
    // explicit fallible signatures and retained error alternatives are.
    bool may_error = ordinary_outcome_has_error(tp, node);
    switch (node->node_type) {
    case AST_NODE_CALL_EXPR:
        return !((LambdaAstCallNode*)node)->propagate &&
            (((LambdaAstCallNode*)node)->can_raise ||
             ((LambdaAstCallNode*)node)->parameter_admission_may_fail || may_error);
    // Bindings and caught subjects already retain an acknowledged outcome.
    // Their consumers still enforce their own admission contracts.
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
    case AST_NODE_UNARY:
        return may_error;
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM:
        // An unfiltered handler removes its operand's error. Any remaining
        // admission comes from recovery (or an unmatched filter), even when
        // the full outcome normalizes to any (S7.6.1v9/S7.6.9).
        return may_error;
    case AST_NODE_BINARY: {
        Operator op = ((LambdaAstBinaryNode*)node)->op;
        return op != OPERATOR_UNION && op != OPERATOR_INTERSECT &&
            op != OPERATOR_EXCLUDE && may_error;
    }
    default:
        return false;
    }
}

static void diagnose_clean_propagation(Transpiler* tp, SourceSpan span, Type* contract) {
    if (contract && !lambda_type_accepts_error(contract)) {
        record_semantic_error_span(tp, span, ERR_SEMANTIC_ERROR,
            "postfix `^` used on an expression whose explicit contract excludes error");
    } else {
        // S7.6.3v3: defensive propagation may outlive an inference proof.
        record_semantic_warning_span(tp, span, ERR_SEMANTIC_ERROR,
            "defensive postfix `^` on an expression inferred not to return errors");
    }
}

static void validate_enforcing_calls_in_expression(Transpiler* tp, AstNode* node,
        bool immediate_acknowledgment, bool return_acknowledgment) {
    node = ast_unwrap_primary_to_leaf(node);
    if (!node) return;

    if (!immediate_acknowledgment && outcome_requires_acknowledgment(tp, node)) {
        if (node->node_type == AST_NODE_CALL_EXPR) {
            record_unhandled_error_call(tp, (LambdaAstCallNode*)node);
        } else {
            ReturnErrorOriginScan origin = {tp, NULL};
            walk_lambda_ast(node, find_first_return_error_call, &origin, false);
            if (origin.call) {
                record_unhandled_error_call(tp, origin.call);
            } else {
                record_semantic_error_span(tp, node->source_span, ERR_UNHANDLED_ERROR,
                    "possible error outcome must be retained, handled, classified, or propagated");
            }
        }
        // Report one outcome at its receiver; unrelated nested statements still
        // have their own receiving contexts (S7.5.4/S7.5.5).
        immediate_acknowledgment = true;
    }

    switch (node->node_type) {
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        if (call->propagate) {
            // The source-order resolver has not yet seen every call outcome,
            // including S7.5.5v2 store exits and forward definitions.
            if (!call->can_raise && !call->parameter_admission_may_fail &&
                    !call->propagated_error_type) {
                TypeFunc* signature = call_function_signature(call);
                diagnose_clean_propagation(tp, call->source_span,
                    signature && signature->has_explicit_return_contract ? signature->return_contract : NULL);
            }
            if (!return_acknowledgment) {
                record_semantic_error_span(tp, call->source_span, ERR_UNHANDLED_ERROR,
                    "propagation requires an enclosing return contract that admits error");
            }
            immediate_acknowledgment = true;
        }
        // a computed callee error reaches this call's receiving context
        validate_enforcing_calls_in_expression(tp, call->function, immediate_acknowledgment,
            return_acknowledgment);
        TypeFunc* signature = call_function_signature(call);
        AstNode* callee = ast_unwrap_primary(call->function);
        SysFuncInfo* builtin = callee && callee->node_type == AST_NODE_SYS_FUNC
            ? ((AstSysFuncNode*)callee)->fn_info : NULL;
        TypeParam* parameter = signature ? signature->param : NULL;
        AstNode* by_param[LAMBDA_MAX_FUNCTION_ARGS] = {};
        int count = resolve_call_boundary_arguments(call, call->pipe_receiver, by_param);
        for (int i = 0; i < count; i++) {
            AstNode* argument = by_param[i];
            bool parameter_acknowledgment = parameter_is_error_acknowledgment(parameter);
            if (builtin || ast_called_type_target(call->function)) {
                // S7.9.1/S7.9.3: type observes errors; ordinary rows preserve
                // an encountered operand error in their returned outcome.
                parameter_acknowledgment = (builtin && sysfunc_observes_error(builtin)) ||
                    immediate_acknowledgment;
            }
            bool short_circuit_acknowledgment = immediate_acknowledgment &&
                (!signature || (parameter && parameter->contract_type &&
                 !lambda_type_accepts_error(parameter->contract_type)));
            // The direct caller returns an incoming error before entering an
            // error-excluding parameter. Its immediate handler therefore owns
            // that exact argument error, even through an implicit contract.
            // An unknown callee either admits it under its actual contract or
            // returns an admission error to this receiver (S7.5.1/S7.7.3).
            parameter_acknowledgment = parameter_acknowledgment || short_circuit_acknowledgment;
            validate_enforcing_calls_in_expression(tp, argument, parameter_acknowledgment,
                return_acknowledgment);
            if (parameter) parameter = parameter->next;
        }
        return;
    }
    case AST_NODE_START:
        // the task captures the launched call's outcome and `wait` carries
        // its channel, so the launch itself engages nothing
        validate_enforcing_calls_in_expression(tp, (AstNode*)((AstStartNode*)node)->call,
            true, return_acknowledgment);
        return;
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR: {
        LambdaAstFieldNode* access = (LambdaAstFieldNode*)node;
        validate_enforcing_calls_in_expression(tp, access->object,
            immediate_acknowledgment, return_acknowledgment);
        for (AstNode* key = access->field; key; key = key->next)
            validate_enforcing_calls_in_expression(tp, key,
                immediate_acknowledgment, return_acknowledgment);
        return;
    }
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        // The operand is the acknowledged error-producing boundary; errors
        // introduced by an arm still need their own acknowledgment, which an
        // arm's value has exactly where the handler's value is received.
        validate_enforcing_calls_in_expression(tp, handler->operand,
            !handler->filter || pattern_is_error_handler(handler->filter, true) ||
                immediate_acknowledgment, return_acknowledgment);
        validate_enforcing_calls_in_expression(tp, handler->filter, false,
            return_acknowledgment);
        validate_enforcing_calls_in_expression(tp, handler->body,
            immediate_acknowledgment, return_acknowledgment);
        return;
    }
    case AST_NODE_BINARY:
    case AST_NODE_PIPE: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        bool classification = binary->op == OPERATOR_IS &&
            lambda_type_has_proven_error(binary->right ? binary->right->type : NULL);
        // S10.1.2v4/S7.8.2: sequence mapping retains each body outcome in
        // its result slot. Scalar/open application still needs a receiver.
        bool collects_body = binary->op == OPERATOR_PIPE &&
            has_current_item_ref(binary->right) && binary->left &&
            pipe_source_is_sequence(binary->left->type ? binary->left->type->type_id : LMD_TYPE_ANY);
        // S7.5.4: error-preserving operators carry the obligation to their receiver.
        validate_enforcing_calls_in_expression(tp, binary->left,
            immediate_acknowledgment || classification, return_acknowledgment);
        validate_enforcing_calls_in_expression(tp, binary->right, immediate_acknowledgment || collects_body,
            return_acknowledgment);
        return;
    }
    case AST_NODE_MATCH_EXPR: {
        AstMatchNode* match = (AstMatchNode*)node;
        validate_enforcing_calls_in_expression(tp, match->scrutinee,
            immediate_acknowledgment || match_has_error_handler(match), return_acknowledgment);
        for (AstMatchArm* arm = match->first_arm; arm; arm = (AstMatchArm*)arm->next) {
            // an arm's value is the match's value, so it is received where
            // the match is (S7.5.1)
            validate_enforcing_calls_in_expression(tp, arm->body,
                immediate_acknowledgment, return_acknowledgment);
        }
        return;
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        validate_enforcing_calls_in_expression(tp, branch->cond, immediate_acknowledgment, return_acknowledgment);
        validate_enforcing_calls_in_expression(tp, branch->then,
            immediate_acknowledgment, return_acknowledgment);
        validate_enforcing_calls_in_expression(tp, branch->otherwise,
            immediate_acknowledgment, return_acknowledgment);
        return;
    }
    case AST_NODE_LET_STAM:
    case AST_NODE_VAR_STAM:
    case AST_NODE_PUB_STAM:
        // S7.5.2v4: each local binding admits its initializer independently.
        validate_enforcing_calls_in_list(tp, ((AstLetNode*)node)->declare, false,
            return_acknowledgment);
        return;
    case AST_NODE_VARIABLE_DECLARATOR: {
        LambdaAstDeclaratorNode* declarator = (LambdaAstDeclaratorNode*)node;
        validate_enforcing_calls_in_expression(tp, declarator->init,
            (declarator->entry && declarator->entry->admission_may_fail) ||
                binding_acknowledges_error(declarator->declared_type), return_acknowledgment);
        return;
    }
    case AST_NODE_KEY_EXPR: {
        AstNamedNode* named = (AstNamedNode*)node;
        bool binding_acknowledgment = !named->declared_type ||
            contract_acknowledges_error(named->declared_type);
        validate_enforcing_calls_in_expression(tp, named->key, binding_acknowledgment,
            return_acknowledgment);
        validate_enforcing_calls_in_expression(tp, named->as, binding_acknowledgment,
            return_acknowledgment);
        return;
    }
    case AST_NODE_NAMED_ARG: {
        AstNamedNode* named = (AstNamedNode*)node;
        validate_enforcing_calls_in_expression(tp, named->as,
            immediate_acknowledgment || contract_acknowledges_error(named->declared_type),
            return_acknowledgment);
        return;
    }
    case AST_NODE_RETURN_STAM:
        validate_enforcing_calls_in_expression(tp, ((AstReturnNode*)node)->value,
            return_acknowledgment, return_acknowledgment);
        return;
    case AST_NODE_RAISE_EXPR:
    case AST_NODE_RAISE_STAM:
        // S7.4.2v3: raise returns an admitted ordinary error early.
        validate_enforcing_calls_in_expression(tp, ((AstRaiseNode*)node)->value, true,
            return_acknowledgment);
        return;
    case AST_NODE_UNARY:
    case AST_NODE_SPREAD: {
        AstUnaryNode* unary = (AstUnaryNode*)node;
        validate_enforcing_calls_in_expression(tp, unary->operand,
            immediate_acknowledgment || unary->op == OPERATOR_PROPAGATE, return_acknowledgment);
        return;
    }
    case AST_NODE_ARRAY:
        // Inferred element destinations retain their complete outcomes.
        for (AstNode* item = ((AstArrayNode*)node)->item; item; item = item->next)
            validate_enforcing_calls_in_expression(tp, item, true, return_acknowledgment);
        return;
    case AST_NODE_ELEMENT: {
        AstElementNode* element = (AstElementNode*)node;
        validate_enforcing_calls_in_expression(tp, element->tag_expr, true, return_acknowledgment);
        validate_enforcing_calls_in_list(tp, element->item, false, return_acknowledgment);
        // S7.8.1: ordinary element content retains an error in its inferred
        // Item slot, including when the content has only one expression.
        validate_enforcing_calls_in_expression(tp, element->content, true, return_acknowledgment);
        return;
    }
    case AST_NODE_FOR_EXPR: {
        AstForNode* loop = (AstForNode*)node;
        // S7.8.2: value-for bodies retain each outcome in an inferred Item
        // slot. Sources and row consumers retain their own receiving rules.
        EnforcingCallWalk walk = {tp, return_acknowledgment, loop->then,
            !ast_for_discards_result(node)};
        ast_visit_lambda_children(node, validate_enforcing_child, &walk);
        return;
    }
    case AST_NODE_CONTENT:
    case AST_NODE_LIST: {
        AstListNode* block = (AstListNode*)node;
        validate_enforcing_calls_in_list(tp, block->declare, false,
            return_acknowledgment);
        bool procedural = block->procedural_results;
        int values = 0, declarations = 0, statements = 0;
        AstNode* last = ast_proc_block_last_value(block->item,
            &values, &declarations, &statements);
        bool retains_items = !procedural && values > 1;
        for (AstNode* item = block->item; item; item = item->next) {
            bool received = retains_items || (immediate_acknowledgment &&
                (!procedural || item == last));
            validate_enforcing_calls_in_expression(tp, item, received,
                return_acknowledgment);
        }
        return;
    }
    case AST_NODE_ASSIGN_STAM:
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM: {
        AstCompoundAssignNode* assign = (AstCompoundAssignNode*)node;
        validate_enforcing_calls_in_expression(tp, assign->object, false, return_acknowledgment);
        validate_enforcing_calls_in_list(tp, assign->key, false, return_acknowledgment);
        // a `var` declared to admit error receives the outcome as its
        // declaration does
        bool target_acknowledgment = node->node_type == AST_NODE_ASSIGN_STAM &&
            assign->target_entry &&
            (assign->target_entry->admission_may_fail ||
                binding_acknowledges_error(assign->target_entry->declared_type));
        validate_enforcing_calls_in_expression(tp, assign->value, target_acknowledgment,
            return_acknowledgment);
        return;
    }
    case AST_NODE_FUNC:
    case AST_NODE_PROC:
    case AST_NODE_FUNC_EXPR:
        // Nested functions are validated against their own return contract
        // by validate_function_enforcing_calls.
        return;
    case AST_NODE_VIEW: {
        AstViewNode* view = (AstViewNode*)node;
        validate_view_return_contract(tp, view);
        validate_enforcing_calls_in_expression(tp, view->pattern, false, false);
        for (AstEventHandler* handler = view->handler; handler; handler = handler->next_handler)
            validate_enforcing_calls_in_expression(tp, (AstNode*)handler, false, false);
        return;
    }
    case AST_NODE_EVENT_HANDLER: {
        AstEventHandler* handler = (AstEventHandler*)node;
        // S12.1.3: an event handler is its own pn activation with an Item
        // return. Its final outcome is received there; earlier results are not.
        validate_enforcing_calls_in_list(tp, (AstNode*)handler->param, false, false);
        validate_enforcing_calls_in_expression(tp, handler->body, true, true);
        return;
    }
    default: {
        EnforcingCallWalk walk = {tp, return_acknowledgment, NULL, false};
        ast_visit_lambda_children(node, validate_enforcing_child, &walk);
        return;
    }
    }
}

static void validate_top_level_enforcing_calls(Transpiler* tp, AstNode* node) {
    validate_enforcing_calls_in_expression(tp, node, false, true);
}

// S7.5.1 holds in every body, not only at the script's top level: the one
// receiving position a body has is its own declared return, which
// acknowledges its tail and `return` values when it is `T^` or admits error
// (LR10-9).
static bool validate_raise_channel(AstNode* node, void* data) {
    if (node->node_type == AST_NODE_RAISE_STAM || node->node_type == AST_NODE_RAISE_EXPR) {
        record_semantic_error_span((Transpiler*)data, node->source_span, ERR_INVALID_OPERATION,
            "raise requires a return contract that admits error, such as `T^` or `T | error`");
    }
    return true;
}

static void validate_function_enforcing_calls(Transpiler* tp, AstFuncNode* fn) {
    TypeFunc* signature = lambda_type_func_signature(((AstNode*)fn)->type);
    // a `that` predicate's answer admits an error, which fails the test
    // (S11.4.11), so its tail is received like a declared `| error` return
    bool returns_error = fn->is_that_predicate ||
        (signature && lambda_type_accepts_error(signature->return_contract));
    for (AstNamedNode* param = fn->param; param; param = (AstNamedNode*)param->next) {
        // S7.5.1v6/S7.6.3v3: a default has its parameter receiver and may
        // explicitly propagate through this callable's admitted return.
        validate_enforcing_calls_in_expression(tp, param->as,
            parameter_is_error_acknowledgment((TypeParam*)param->type), returns_error);
    }
    validate_enforcing_calls_in_expression(tp, fn->body, returns_error, returns_error);
}

static void validate_view_return_contract(Transpiler* tp, AstViewNode* view) {
    if (!view->signature) return;
    // S12.1.3v2: share function validation without publishing a synthetic
    // callable or changing the view's template/state identity.
    AstFuncNode body = {};
    body.node_type = AST_NODE_FUNC;
    body.source_span = view->source_span;
    body.type = (Type*)view->signature;
    body.name = view->name ? view->name : name_pool_create_len(tp->name_pool, "<view>", 6);
    body.param = view->param;
    body.body = view->body;
    int errors_before = tp->error_count;
    bool returns_error = lambda_type_accepts_error(view->signature->return_contract);
    for (AstStateEntry* state = view->state; state; state = state->next_state) {
        // S12.1.3v2/S7.6.3v3: state setup runs in this view activation;
        // explicit propagation uses its return contract, like an fn default.
        body.body = state->value;
        if (!returns_error) walk_lambda_ast(state->value, validate_raise_channel, tp, false);
        view->signature->may_return_error |= validate_explicit_return_boundaries(tp,
            &body, view->signature->return_contract);
        validate_enforcing_calls_in_expression(tp, state->value, false, returns_error);
    }
    body.body = view->body;
    if (!lambda_type_accepts_error(view->signature->return_contract))
        walk_lambda_ast(view->body, validate_raise_channel, tp, false);
    if (tp->error_count != errors_before) return;
    validate_function_return_contract(tp, &body, view->signature);
    if (tp->error_count != errors_before) return;
    validate_function_enforcing_calls(tp, &body);
}

// Cross-frame writes are deliberately a source-level invalidation, not a
// runtime aliasing rule: a caller may not read an outer `var` after a closure
// that can write it unless an explicit assignment re-establishes the binding.
typedef struct InvalidatedBindingState {
    Transpiler* tp;
    String* names[64];
    int count;
} InvalidatedBindingState;

static bool invalidated_binding_contains(InvalidatedBindingState* state,
        String* name) {
    if (!state || !name) return false;
    for (int i = 0; i < state->count; i++) {
        if (same_name_string(state->names[i], name)) return true;
    }
    return false;
}

static void invalidated_binding_add(InvalidatedBindingState* state, String* name) {
    if (!state || !name || invalidated_binding_contains(state, name)) return;
    if (state->count < 64) state->names[state->count++] = name;
}

static void invalidated_binding_remove(InvalidatedBindingState* state, String* name) {
    if (!state || !name) return;
    for (int i = 0; i < state->count; i++) {
        if (!same_name_string(state->names[i], name)) continue;
        state->names[i] = state->names[--state->count];
        return;
    }
}

static void invalidated_binding_union(InvalidatedBindingState* dst,
        const InvalidatedBindingState* left,
        const InvalidatedBindingState* right) {
    if (!dst) return;
    dst->count = 0;
    if (left) {
        for (int i = 0; i < left->count; i++) {
            invalidated_binding_add(dst, left->names[i]);
        }
    }
    if (right) {
        for (int i = 0; i < right->count; i++) {
            invalidated_binding_add(dst, right->names[i]);
        }
    }
}

static bool ast_reads_binding(AstNode* node, String* name);

static bool ast_reads_any_invalidated_binding(AstNode* node,
        InvalidatedBindingState* state, String** offending) {
    if (offending) *offending = NULL;
    if (!state) return false;
    for (int i = 0; i < state->count; i++) {
        if (ast_reads_binding(node, state->names[i])) {
            if (offending) *offending = state->names[i];
            return true;
        }
    }
    return false;
}

static bool ast_reads_binding(AstNode* node, String* name) {
    if (!node || !name) return false;
    if (node->node_type == AST_NODE_PRIMARY) {
        return ast_reads_binding(((AstPrimaryNode*)node)->expr, name);
    }
    switch (node->node_type) {
    case AST_NODE_IDENT:
        return same_name_string(((LambdaAstIdentNode*)node)->name, name);
    case AST_NODE_UNARY:
    case AST_NODE_SPREAD:
        return ast_reads_binding(((AstUnaryNode*)node)->operand, name);
    case AST_NODE_BINARY:
    case AST_NODE_PIPE: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        return ast_reads_binding(binary->left, name) ||
            ast_reads_binding(binary->right, name);
    }
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        // A direct callee name is a declaration reference, not a value read.
        AstNode* callee = ast_unwrap_primary_to_leaf(call->function);
        if (!callee || callee->node_type != AST_NODE_IDENT) {
            if (ast_reads_binding(call->function, name)) return true;
        }
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            if (ast_reads_binding(arg, name)) return true;
        }
        return false;
    }
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        return ast_reads_binding(handler->operand, name) ||
            ast_reads_binding(handler->body, name) ||
            ast_reads_binding(handler->filter, name);
    }
    case AST_NODE_MEMBER_EXPR: {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
        return ast_reads_binding(field->object, name);
    }
    case AST_NODE_INDEX_EXPR: {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
        return ast_reads_binding(field->object, name) ||
            ast_reads_binding(field->field, name);
    }
    case AST_NODE_PATH_INDEX_EXPR:
        return ast_reads_binding(((AstPathIndexNode*)node)->base_path, name) ||
            ast_reads_binding(((AstPathIndexNode*)node)->segment_expr, name);
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        return ast_reads_binding(branch->cond, name) ||
            ast_reads_binding(branch->then, name) ||
            ast_reads_binding(branch->otherwise, name);
    }
    case AST_NODE_MATCH_EXPR: {
        AstMatchNode* match = (AstMatchNode*)node;
        if (ast_reads_binding(match->scrutinee, name)) return true;
        for (AstMatchArm* arm = match->first_arm; arm; arm = (AstMatchArm*)arm->next) {
            if (ast_reads_binding(arm->body, name)) return true;
        }
        return false;
    }
    case AST_NODE_CONTENT:
    case AST_NODE_LIST:
    case AST_NODE_ARRAY:
    case AST_NODE_MAP:
    case AST_NODE_ELEMENT: {
        if (node->node_type == AST_NODE_ELEMENT &&
                ast_reads_binding(((AstElementNode*)node)->tag_expr, name)) return true;
        for (AstNode* item = ((AstArrayNode*)node)->item; item; item = item->next) {
            if (ast_reads_binding(item, name)) return true;
        }
        return false;
    }
    case AST_NODE_VARIABLE_DECLARATOR:
        return ast_reads_binding(((LambdaAstDeclaratorNode*)node)->init, name);
    case AST_NODE_KEY_EXPR: {
        AstNamedNode* named = (AstNamedNode*)node;
        return ast_reads_binding(named->key, name) ||
            ast_reads_binding(named->as, name);
    }
    case AST_NODE_NAMED_ARG:
        return ast_reads_binding(((AstNamedNode*)node)->as, name);
    case AST_NODE_ASSIGN_STAM:
        return ast_reads_binding(((AstAssignStamNode*)node)->value, name);
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM: {
        AstCompoundAssignNode* assign = (AstCompoundAssignNode*)node;
        return ast_reads_binding(assign->object, name) ||
            ast_reads_binding(assign->key, name) ||
            ast_reads_binding(assign->value, name);
    }
    case AST_NODE_RETURN_STAM:
        return ast_reads_binding(((AstReturnNode*)node)->value, name);
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_PROC: {
        AstFuncNode* fn = (AstFuncNode*)node;
        for (FnCapture* capture = fn->captures; capture; capture = capture->next) {
            if (same_name_string(capture->lambda_name, name)) return true;
        }
        return false;
    }
    default:
        return false;
    }
}

static AstFuncNode* direct_user_callable(LambdaAstCallNode* call) {
    AstNode* callee = call ? ast_unwrap_primary_to_leaf(call->function) : NULL;
    if (!callee || callee->node_type != AST_NODE_IDENT) return NULL;
    LambdaAstIdentNode* ident = (LambdaAstIdentNode*)callee;
    AstNode* target = ident->entry ? ident->entry->node : NULL;
    if (target && target->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        target = ast_unwrap_primary_to_leaf(((LambdaAstDeclaratorNode*)target)->init);
    }
    return target && (target->node_type == AST_NODE_FUNC ||
        target->node_type == AST_NODE_FUNC_EXPR || target->node_type == AST_NODE_PROC)
        ? (AstFuncNode*)target : NULL;
}

static void report_invalidated_read(InvalidatedBindingState* state,
        AstNode* node, String* name) {
    if (!state || !state->tp || !node || !name) return;
    record_semantic_error_span(state->tp, node->source_span, ERR_INVALIDATED_BINDING,
        "binding '%.*s' may have been changed invisibly by a previous call; "
        "assign the returned value back to '%.*s' before reading it",
        (int)name->len, name->chars, (int)name->len, name->chars);
}

static void scan_invalidated_bindings(InvalidatedBindingState* state, AstNode* node);

static void scan_invalidated_call(InvalidatedBindingState* state,
        LambdaAstCallNode* call) {
    if (!state || !call) return;
    AstFuncNode* callee = direct_user_callable(call);
    // Evaluate arguments before applying the callee's captured writes.
    for (AstNode* arg = call->argument; arg; arg = arg->next) {
        scan_invalidated_bindings(state, arg);
    }
    if (!callee) return;
    for (FnCapture* capture = callee->captures; capture; capture = capture->next) {
        if (!capture->lambda_name || !capture->entry) continue;
        if (invalidated_binding_contains(state, capture->lambda_name)) {
            report_invalidated_read(state, (AstNode*)call, capture->lambda_name);
        }
        if (capture->is_mutable && capture->entry->is_mutable) {
            invalidated_binding_add(state, capture->lambda_name);
        }
    }
}

static void scan_invalidated_bindings(InvalidatedBindingState* state, AstNode* node) {
    if (!state) return;
    while (node) {
        switch (node->node_type) {
        case AST_NODE_CONTENT:
        case AST_NODE_LIST:
        case AST_NODE_ARRAY:
        case AST_NODE_MAP:
            scan_invalidated_bindings(state, ((AstArrayNode*)node)->item);
            break;
        case AST_NODE_ELEMENT:
            scan_invalidated_bindings(state, ((AstElementNode*)node)->tag_expr);
            scan_invalidated_bindings(state, ((AstArrayNode*)node)->item);
            break;
        case AST_NODE_PRIMARY:
            scan_invalidated_bindings(state, ((AstPrimaryNode*)node)->expr);
            break;
        case AST_NODE_CALL_EXPR:
            scan_invalidated_call(state, (LambdaAstCallNode*)node);
            break;
        case AST_NODE_ASSIGN_STAM: {
            AstAssignStamNode* assign = (AstAssignStamNode*)node;
            scan_invalidated_bindings(state, assign->value);
            if (assign->target && invalidated_binding_contains(state, assign->target)) {
                if (ast_reads_binding(assign->value, assign->target)) {
                    report_invalidated_read(state, (AstNode*)assign, assign->target);
                } else {
                    // An explicit assignment is the only re-establishment edge.
                    invalidated_binding_remove(state, assign->target);
                }
            }
            break;
        }
        case AST_NODE_HANDLER_EXPR:
        case AST_NODE_HANDLER_STAM: {
            AstHandlerNode* handler = (AstHandlerNode*)node;
            scan_invalidated_bindings(state, handler->operand);
            InvalidatedBindingState operand_state = *state;
            InvalidatedBindingState body_state = *state;
            scan_invalidated_bindings(&body_state, handler->body);
            invalidated_binding_union(state, &operand_state, &body_state);
            break;
        }
        case AST_NODE_BINARY:
        case AST_NODE_PIPE: {
            LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
            scan_invalidated_bindings(state, binary->left);
            scan_invalidated_bindings(state, binary->right);
            break;
        }
        case AST_NODE_UNARY:
        case AST_NODE_SPREAD:
            scan_invalidated_bindings(state, ((AstUnaryNode*)node)->operand);
            break;
        case AST_NODE_IF_EXPR: {
            AstIfNode* branch = (AstIfNode*)node;
            scan_invalidated_bindings(state, branch->cond);
            InvalidatedBindingState then_state = *state;
            InvalidatedBindingState else_state = *state;
            scan_invalidated_bindings(&then_state, branch->then);
            scan_invalidated_bindings(&else_state, branch->otherwise);
            invalidated_binding_union(state, &then_state, &else_state);
            break;
        }
        case AST_NODE_MATCH_EXPR: {
            AstMatchNode* match = (AstMatchNode*)node;
            scan_invalidated_bindings(state, match->scrutinee);
            InvalidatedBindingState before_arms = *state;
            InvalidatedBindingState merged = before_arms;
            for (AstMatchArm* arm = match->first_arm; arm; arm = (AstMatchArm*)arm->next) {
                InvalidatedBindingState arm_state = before_arms;
                scan_invalidated_bindings(&arm_state, arm->pattern);
                scan_invalidated_bindings(&arm_state, arm->body);
                InvalidatedBindingState merged_before = merged;
                invalidated_binding_union(&merged, &merged_before, &arm_state);
            }
            *state = merged;
            break;
        }
        case AST_NODE_LOOP: {
            AstLoopControlNode* loop = (AstLoopControlNode*)node;
            if (loop->form == LOOP_FORM_DO_WHILE) {
                InvalidatedBindingState before_body = *state;
                scan_invalidated_bindings(state, loop->body);
                scan_invalidated_bindings(state, loop->cond);
                InvalidatedBindingState after_body = *state;
                invalidated_binding_union(state, &before_body, &after_body);
            } else {
                scan_invalidated_bindings(state, loop->cond);
                InvalidatedBindingState before_body = *state;
                InvalidatedBindingState body_state = before_body;
                scan_invalidated_bindings(&body_state, loop->body);
                // a while body may execute zero times, so retain both the
                // pre-loop state and every invalidation reachable from one pass.
                invalidated_binding_union(state, &before_body, &body_state);
            }
            break;
        }
        case AST_NODE_FOR_EXPR: {
            AstForNode* loop = (AstForNode*)node;
            for (AstNode* binding = loop->loop; binding; binding = binding->next) {
                AstLoopNode* loop_binding = (AstLoopNode*)binding;
                scan_invalidated_bindings(state, loop_binding->as);
                scan_invalidated_bindings(state, loop_binding->on);
            }
            scan_invalidated_bindings(state, loop->let_clause);
            scan_invalidated_bindings(state, loop->where);
            if (loop->group) {
                for (AstGroupKey* key = loop->group->keys; key; key = (AstGroupKey*)key->next) {
                    scan_invalidated_bindings(state, key->expr);
                }
            }
            scan_invalidated_bindings(state, loop->order);
            scan_invalidated_bindings(state, loop->limit);
            scan_invalidated_bindings(state, loop->offset);
            InvalidatedBindingState before_body = *state;
            InvalidatedBindingState body_state = before_body;
            scan_invalidated_bindings(&body_state, loop->then);
            invalidated_binding_union(state, &before_body, &body_state);
            break;
        }
        case AST_NODE_MEMBER_EXPR:
        case AST_NODE_INDEX_EXPR: {
            LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
            scan_invalidated_bindings(state, field->object);
            scan_invalidated_bindings(state, field->field);
            break;
        }
        case AST_NODE_PATH_INDEX_EXPR:
            scan_invalidated_bindings(state, ((AstPathIndexNode*)node)->base_path);
            scan_invalidated_bindings(state, ((AstPathIndexNode*)node)->segment_expr);
            break;
        case AST_NODE_VARIABLE_DECLARATOR:
            scan_invalidated_bindings(state, ((LambdaAstDeclaratorNode*)node)->init);
            break;
        case AST_NODE_KEY_EXPR: {
            AstNamedNode* named = (AstNamedNode*)node;
            scan_invalidated_bindings(state, named->key);
            scan_invalidated_bindings(state, named->as);
            break;
        }
        case AST_NODE_NAMED_ARG:
            scan_invalidated_bindings(state, ((AstNamedNode*)node)->as);
            break;
        case AST_NODE_INDEX_ASSIGN_STAM:
        case AST_NODE_MEMBER_ASSIGN_STAM: {
            AstCompoundAssignNode* assign = (AstCompoundAssignNode*)node;
            scan_invalidated_bindings(state, assign->object);
            scan_invalidated_bindings(state, assign->key);
            scan_invalidated_bindings(state, assign->value);
            break;
        }
        case AST_NODE_RETURN_STAM:
            scan_invalidated_bindings(state, ((AstReturnNode*)node)->value);
            break;
        case AST_NODE_FUNC:
        case AST_NODE_FUNC_EXPR:
        case AST_NODE_PROC: {
            AstFuncNode* fn = (AstFuncNode*)node;
            for (FnCapture* capture = fn->captures; capture; capture = capture->next) {
                if (capture->lambda_name && invalidated_binding_contains(state,
                        capture->lambda_name)) {
                    report_invalidated_read(state, node, capture->lambda_name);
                }
            }
            break;
        }
        default: {
            String* offending = NULL;
            if (ast_reads_any_invalidated_binding(node, state, &offending)) {
                report_invalidated_read(state, node, offending);
            }
            break;
        }
        }
        node = node->next;
    }
}

static void validate_cross_frame_binding_reads(Transpiler* tp, AstFuncNode* fn) {
    if (!tp || !fn || !fn->body) return;
    InvalidatedBindingState state = {tp, {0}, 0};
    scan_invalidated_bindings(&state, fn->body);
}

static void validate_top_level_cross_frame_binding_reads(Transpiler* tp,
        AstNode* node) {
    if (!tp || !node) return;
    InvalidatedBindingState state = {tp, {0}, 0};
    scan_invalidated_bindings(&state, node);
}

typedef struct ProcReturnTypeScan {
    Transpiler* tp;
    Type* result;
    bool may_return_error;
} ProcReturnTypeScan;

static bool collect_procedural_return_type(AstNode* node, void* data) {
    ProcReturnTypeScan* scan = (ProcReturnTypeScan*)data;
    if (!node) return true;
    Type* returned = NULL;
    if (node->node_type == AST_NODE_RETURN_STAM) {
        AstNode* value = ((AstReturnNode*)node)->value;
        returned = return_value_proof_type(scan->tp, value);
        scan->may_return_error |= ordinary_outcome_has_error(scan->tp, value);
    } else if (node->node_type == AST_NODE_RAISE_EXPR || node->node_type == AST_NODE_RAISE_STAM) {
        returned = &TYPE_ERROR;
        scan->may_return_error = true;
    } else {
        returned = propagated_error_outcomes(scan->tp, node);
        if (!returned) return true;
        scan->may_return_error = true;
    }
    scan->result = scan->result ? lambda_type_union_normalized(scan->tp->pool,
        scan->result, returned) : returned;
    return true;
}

static bool procedural_body_exits(AstNode* node) {
    node = ast_unwrap_primary_to_leaf(node);
    if (!node) return false;
    switch (node->node_type) {
    case AST_NODE_RETURN_STAM:
    case AST_NODE_RAISE_EXPR:
    case AST_NODE_RAISE_STAM:
    case AST_NODE_BREAK_STAM:
    case AST_NODE_CONTINUE_STAM:
        return true;
    case AST_NODE_CONTENT: {
        AstListNode* block = (AstListNode*)node;
        // A store failing at this inner block can skip its explicit return.
        if (block->lambda_store_error_outcome) return false;
        for (AstNode* item = block->item; item; item = item->next)
            if (procedural_body_exits(item)) return true;
        return false;
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        return branch->otherwise && procedural_body_exits(branch->then) &&
            procedural_body_exits(branch->otherwise);
    }
    default:
        return false;
    }
}

static Type* infer_procedural_return_type(Transpiler* tp, AstFuncNode* fn,
        bool may_exit = true) {
    ProcReturnTypeScan scan = {tp, NULL, fn->lambda_store_error_exit};
    // A pn keeps an Item ABI, but a terminal return proves its caller-visible
    // value set. Keep that inference separate from its ABI return carrier.
    if (may_exit) walk_lambda_ast(fn->body, collect_procedural_return_type, &scan, false);
    if (!procedural_body_exits(fn->body)) {
        Type* fallthrough = fn->body && fn->body->type ? fn->body->type : &TYPE_NULL;
        scan.result = lambda_type_union_normalized(tp->pool, scan.result, fallthrough);
        scan.may_return_error |= ordinary_outcome_has_error(tp, fn->body);
    }
    TypeFunc* signature = lambda_type_func_signature(fn->type);
    if (signature) signature->may_return_error = scan.may_return_error;
    return scan.result ? scan.result : &TYPE_NULL;
}

static bool handler_operand_is_proc(AstNode* operand) {
    // the postfix handler tier may wrap a procedure call in primary_expr;
    // classify the effective call so statement handlers keep their context.
    AstNode* effective_operand = ast_unwrap_primary_to_leaf(operand);
    if (!effective_operand || effective_operand->node_type != AST_NODE_CALL_EXPR) return false;
    LambdaAstCallNode* call = (LambdaAstCallNode*)effective_operand;
    AstNode* callee = ast_unwrap_primary_to_leaf(call->function);
    if (!callee) return false;
    if (callee->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        return info && info->is_proc;
    }
    return lambda_type_func_is_proc(callee->type);
}

static AstHandlerNode* build_handler_syntax(Transpiler* tp, SourceSpan span,
        AstNode* operand, AstNode* body) {
    AstHandlerNode* node = (AstHandlerNode*)alloc_syntax_node(tp,
        AST_NODE_HANDLER_EXPR, span, sizeof(AstHandlerNode), LSF_HANDLER, 0);
    node->operand = operand;
    node->body = body;
    return node;
}

// Whether a handler is a statement depends on its resolved operand.
static void resolve_handler(Transpiler* tp, AstHandlerNode* node) {
    AstNode* operand = node->operand;
    AstNode* body = node->body;
    bool is_statement = handler_operand_is_proc(operand);
    if (node->filter && node->filter->type &&
            node->filter->type->type_id != LMD_TYPE_TYPE &&
            node->filter->type->type_id != LMD_TYPE_ANY) {
        record_semantic_error_span(tp, node->filter->source_span, ERR_INVALID_OPERATION,
            "an error handler selector must name a type or pattern");
    }
    node->node_type = is_statement ? AST_NODE_HANDLER_STAM : AST_NODE_HANDLER_EXPR;
    node->is_statement = is_statement;
    // S7.6.1v9: effect/fault protection does not erase the selected result.
    Type* success = operand && operand->type ? operand->type : &TYPE_ANY;
    // A filter retains unmatched errors; never infer a falsely clean outcome.
    if (!node->filter || pattern_is_error_handler(node->filter, true))
        success = lambda_type_remove_error(tp->pool, success);
    // S7.6.8: null also selects recovery when nested in a union/optional.
    if (node->catches_falsy)
        success = lambda_type_remove_exclusions(tp->pool, success, LAMBDA_TYPE_EXCLUDE_NULL);
    if (!success) success = set_type_any(tp, ANY_ERROR_RECOVERY);
    Type* body_type = procedural_body_exits(body) ? &TYPE_NONE :
        body && body->type ? body->type : &TYPE_ANY;
    node->type = lambda_type_union_normalized(tp->pool, success, body_type);
}

// S7.5.1v6/S7.6.1v9: retain producer evidence when a join normalizes to any.
// Open inference alone is not evidence; declarations and actual value flow are.
static bool ordinary_outcome_has_error(Transpiler* tp, AstNode* node, int depth) {
    node = ast_unwrap_primary_to_leaf(node);
    if (!node || depth > 32 || ast_is_explicit_type_value(node)) return false;
    if (node->node_type == AST_NODE_RETURN_STAM ||
            node->node_type == AST_NODE_RAISE_EXPR || node->node_type == AST_NODE_RAISE_STAM)
        return false; // early outcomes are checked at their own return boundary
    if (node->node_type == AST_NODE_CALL_EXPR && ((LambdaAstCallNode*)node)->propagate)
        return false;
    if (node->node_type == AST_NODE_UNARY && ((AstUnaryNode*)node)->op == OPERATOR_PROPAGATE)
        return false;
    if (node->node_type == AST_NODE_BINARY && ast_binary_is_type_set_op(((LambdaAstBinaryNode*)node)->op))
        return false;
    if (lambda_type_has_proven_error(node->type)) return true;
    switch (node->node_type) {
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        return call->can_raise || call->parameter_admission_may_fail ||
            call->rejected_error_flows || call->fn_colour_guard;
    }
    case AST_NODE_CURRENT_ERROR:
        return lambda_type_accepts_error(node->type);
    case AST_NODE_IDENT: {
        NameEntry* entry = ((LambdaAstIdentNode*)node)->entry;
        if (!entry) return false;
        // a later borrow/write can widen the binding, but cannot change an
        // earlier clean read; loop refresh updates the read's own outcome.
        if (entry->admission_may_fail && lambda_type_accepts_error(node->type)) return true;
        AstNode* binding = entry->node;
        if (binding && binding->node_type == AST_NODE_PARAM) {
            TypeParam* parameter = lambda_type_param(binding->type);
            return parameter && parameter->has_explicit_contract &&
                lambda_type_accepts_error(parameter->contract_type);
        }
        return binding && binding->node_type == AST_NODE_VARIABLE_DECLARATOR &&
            !((LambdaAstDeclaratorNode*)binding)->is_type_definition &&
            ordinary_outcome_has_error(tp, ((LambdaAstDeclaratorNode*)binding)->init, depth + 1);
    }
    case AST_NODE_CONTENT:
    case AST_NODE_LIST: {
        AstListNode* block = (AstListNode*)node;
        if (block->lambda_store_error_outcome) return true;
        int values = 0, declarations = 0, statements = 0;
        AstNode* last = ast_proc_block_last_value(block->item, &values, &declarations, &statements);
        if (!block->procedural_results && values > 1) return false;
        return ordinary_outcome_has_error(tp, last, depth + 1);
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        return ordinary_outcome_has_error(tp, branch->cond, depth + 1) ||
            ordinary_outcome_has_error(tp, branch->then, depth + 1) ||
            ordinary_outcome_has_error(tp, branch->otherwise, depth + 1);
    }
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        return (handler->filter && !pattern_is_error_handler(handler->filter, true) &&
                ordinary_outcome_has_error(tp, handler->operand, depth + 1)) ||
            (!procedural_body_exits(handler->body) &&
             ordinary_outcome_has_error(tp, handler->body, depth + 1));
    }
    case AST_NODE_BINARY: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        return binary->op != OPERATOR_IS &&
            (ordinary_outcome_has_error(tp, binary->left, depth + 1) ||
             ordinary_outcome_has_error(tp, binary->right, depth + 1));
    }
    case AST_NODE_PIPE: {
        LambdaAstBinaryNode* pipe = (LambdaAstBinaryNode*)node;
        if (pipe->op != OPERATOR_PIPE) return false;
        bool collects_body = has_current_item_ref(pipe->right) && pipe->left &&
            pipe_source_is_sequence(pipe->left->type ? pipe->left->type->type_id : LMD_TYPE_ANY);
        return ordinary_outcome_has_error(tp, pipe->left, depth + 1) ||
            (!collects_body && ordinary_outcome_has_error(tp, pipe->right, depth + 1));
    }
    case AST_NODE_UNARY:
        return ordinary_outcome_has_error(tp, ((AstUnaryNode*)node)->operand, depth + 1);
    case AST_NODE_MATCH_EXPR:
        for (AstMatchArm* arm = ((AstMatchNode*)node)->first_arm; arm; arm = (AstMatchArm*)arm->next)
            if (ordinary_outcome_has_error(tp, arm->body, depth + 1)) return true;
        return false;
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR: {
        Type* contract = declared_compound_destination_type(tp, node, NULL);
        LambdaAstFieldNode* access = (LambdaAstFieldNode*)node;
        return (contract && lambda_type_accepts_error(contract)) ||
            (ordinary_outcome_has_error(tp, access->object, depth + 1) &&
             lambda_type_accepts_error(error_field_result_type(tp, access->field, node->node_type)));
    }
    default: return false;
    }
}

// push a name with a qualified alias prefix (alias.name) for aliased imports
static void push_qualified_name(Transpiler* tp, AstNode* node, AstImportNode* import, String* alias) {
    // create qualified name: alias.original_name
    size_t alias_len = alias->len;
    String* name = binding_node_name(node);
    size_t name_len = name->len;
    size_t total_len = alias_len + 1 + name_len;  // alias.name
    // Only the interned spelling survives import resolution (D5.6.2).
    char local[256];
    char* buf = total_len <= sizeof(local) ? local : (char*)mem_alloc(total_len, MEM_CAT_TEMP);
    if (!buf) { tp->build_allocation_failed = true; return; }
    memcpy(buf, alias->chars, alias_len);
    buf[alias_len] = '.';
    memcpy(buf + alias_len + 1, name->chars, name_len);
    String* qualified_name = name_pool_create_strview(tp->name_pool, {buf, total_len});
    if (buf != local) mem_free(buf);
    if (!qualified_name) { tp->build_allocation_failed = true; return; }

    NameEntry* entry = lambda_name_entry_alloc(tp->pool);
    entry->name = qualified_name;
    entry->node = node;  entry->import = import;
    entry->scope = tp->current_scope;
    append_scope_binding(tp, entry);
}

static void register_imported_object_type(Transpiler* tp, AstObjectTypeNode* obj_node) {
    Type* node_type = obj_node->type;
    if (!node_type || node_type->type_id != LMD_TYPE_TYPE) return;
    TypeType* tt = (TypeType*)node_type;
    TypeObject* obj_type = (TypeObject*)tt->type;
    arraylist_append(tp->type_list, (void*)tt);
    obj_type->type_index = tp->type_list->length - 1;
}

void declare_module_import(Transpiler* tp, AstImportNode* import_node) {
    if (!import_node->script) { log_error("Missing script");  return; }
    if (!import_node->script->ast_root) { log_error("Missing AST root");  return; }
    AstNode* node = import_node->script->ast_root;
    if (node->node_type != AST_SCRIPT) {
        log_error("Error: declare_module_import expected AST_SCRIPT but got node_type %d", node->node_type);
        return;
    }
    bool has_alias = (import_node->alias != nullptr);
    node = ((AstScript*)node)->child;
    while (node) {
        if (node->node_type == AST_NODE_CONTENT) {
            node = ((AstListNode*)node)->item;  // drill down
            continue;
        }
        else if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR || node->node_type == AST_NODE_PROC) {
            AstFuncNode* func_node = (AstFuncNode*)node;
            if (((TypeFunc*)func_node->type)->is_public) {
                if (has_alias) {
                    push_qualified_name(tp, (AstNode*)func_node, import_node, import_node->alias);
                } else {
                    push_name(tp, (AstNamedNode*)func_node, import_node);
                }
            }
        }
        else if (node->node_type == AST_NODE_PUB_STAM) {
            AstLetNode* pub_node = (AstLetNode*)node;
            AstNode* declare = pub_node->declare;
            while (declare) {
                if (declare->node_type == AST_NODE_OBJECT_TYPE) {
                    AstObjectTypeNode* obj_node = (AstObjectTypeNode*)declare;
                    // exported object type — register in importing script's type_list
                    register_imported_object_type(tp, obj_node);
                    if (has_alias) {
                        push_qualified_name(tp, (AstNode*)obj_node, import_node, import_node->alias);
                    } else {
                        push_name(tp, (AstNamedNode*)obj_node, import_node);
                    }
                } else {
                    AstNode* dec_node = declare;
                    if (has_alias) {
                        push_qualified_name(tp, dec_node, import_node, import_node->alias);
                    } else {
                        push_name(tp, dec_node, import_node);
                    }
                    // re-register type aliases in importing script's type_list
                    if (dec_node->type && dec_node->type->type_id == LMD_TYPE_TYPE) {
                        TypeType* tt = (TypeType*)dec_node->type;
                        Type* inner = tt->type;
                        if (inner && (inner->type_id == LMD_TYPE_MAP
                            || inner->type_id == LMD_TYPE_ARRAY)) {
                            arraylist_append(tp->type_list, (void*)tt);
                            ((TypeMap*)inner)->type_index = tp->type_list->length - 1;
                        }
                    }
                }
                declare = declare->next;
            }
        }
        else if (node->node_type == AST_NODE_OBJECT_TYPE) {
            // standalone pub object type (e.g. pub type Counter { ... })
            AstObjectTypeNode* obj_node = (AstObjectTypeNode*)node;
            if (obj_node->is_public) {
                register_imported_object_type(tp, obj_node);
                if (has_alias) {
                    push_qualified_name(tp, (AstNamedNode*)obj_node, import_node, import_node->alias);
                } else {
                    push_name(tp, (AstNamedNode*)obj_node, import_node);
                }
            }
        }
        node = node->next;
    }
}

void walk_lambda_ast(AstNode* node, LambdaAstVisitor visitor, void* data,
                            bool descend_functions) {
    if (!node || !visitor(node, data)) return;

    switch (node->node_type) {
    case AST_SCRIPT: {
        for (AstNode* child = ((AstScript*)node)->child; child; child = child->next) {
            walk_lambda_ast(child, visitor, data, descend_functions);
        }
        break;
    }
    case AST_NODE_PRIMARY:
        walk_lambda_ast(((AstPrimaryNode*)node)->expr, visitor, data, descend_functions);
        break;
    case AST_NODE_UNARY:
    case AST_NODE_SPREAD:
        walk_lambda_ast(((AstUnaryNode*)node)->operand, visitor, data, descend_functions);
        break;
    case AST_NODE_BINARY:
    case AST_NODE_PIPE: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        walk_lambda_ast(binary->left, visitor, data, descend_functions);
        walk_lambda_ast(binary->right, visitor, data, descend_functions);
        if (descend_functions && node->node_type == AST_NODE_PIPE)
            walk_lambda_ast((AstNode*)binary->shell_stage, visitor, data, true);
        break;
    }
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        walk_lambda_ast(call->function, visitor, data, descend_functions);
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            walk_lambda_ast(arg, visitor, data, descend_functions);
        }
        break;
    }
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        walk_lambda_ast(handler->operand, visitor, data, descend_functions);
        walk_lambda_ast(handler->body, visitor, data, descend_functions);
        walk_lambda_ast(handler->filter, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_START:
        walk_lambda_ast((AstNode*)((AstStartNode*)node)->call, visitor, data, descend_functions);
        break;
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        walk_lambda_ast(branch->cond, visitor, data, descend_functions);
        walk_lambda_ast(branch->then, visitor, data, descend_functions);
        walk_lambda_ast(branch->otherwise, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_MATCH_EXPR: {
        AstMatchNode* match = (AstMatchNode*)node;
        walk_lambda_ast(match->scrutinee, visitor, data, descend_functions);
        for (AstMatchArm* arm = match->first_arm; arm; arm = (AstMatchArm*)arm->next) {
            walk_lambda_ast(arm->pattern, visitor, data, descend_functions);
            walk_lambda_ast(arm->body, visitor, data, descend_functions);
        }
        break;
    }
    case AST_NODE_CONTENT:
    case AST_NODE_LIST:
    case AST_NODE_ARRAY:
    case AST_NODE_MAP:
    case AST_NODE_OBJECT_LITERAL:
    case AST_NODE_ELEMENT: {
        AstNode* item = ((AstArrayNode*)node)->item;
        for (; item; item = item->next) {
            walk_lambda_ast(item, visitor, data, descend_functions);
        }
        // element content is a separate edge after the resolver splits attributes.
        if (node->node_type == AST_NODE_ELEMENT) {
            walk_lambda_ast(((AstElementNode*)node)->tag_expr, visitor, data, descend_functions);
            walk_lambda_ast(((AstElementNode*)node)->content, visitor, data, descend_functions);
        }
        else if (node->node_type == AST_NODE_OBJECT_LITERAL)
            walk_lambda_ast(((AstObjectLiteralNode*)node)->content, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_VARIABLE_DECLARATOR:
        walk_lambda_ast(((LambdaAstDeclaratorNode*)node)->init, visitor, data, descend_functions);
        break;
    case AST_NODE_KEY_EXPR: {
        AstNamedNode* named = (AstNamedNode*)node;
        walk_lambda_ast(named->key, visitor, data, descend_functions);
        walk_lambda_ast(named->as, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_NAMED_ARG:
    case AST_NODE_PARAM:
        walk_lambda_ast(((AstNamedNode*)node)->as, visitor, data, descend_functions);
        break;
    case AST_NODE_ASSIGN_STAM:
        walk_lambda_ast(((AstAssignStamNode*)node)->value, visitor, data, descend_functions);
        break;
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM: {
        AstCompoundAssignNode* assign = (AstCompoundAssignNode*)node;
        walk_lambda_ast(assign->object, visitor, data, descend_functions);
        walk_lambda_ast(assign->key, visitor, data, descend_functions);
        walk_lambda_ast(assign->value, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR: {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
        walk_lambda_ast(field->object, visitor, data, descend_functions);
        walk_lambda_ast(field->field, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_PATH_INDEX_EXPR:
        walk_lambda_ast(((AstPathIndexNode*)node)->base_path, visitor, data, descend_functions);
        walk_lambda_ast(((AstPathIndexNode*)node)->segment_expr, visitor, data, descend_functions);
        break;
    case AST_NODE_LOOP: {
        // every clause of the one loop tag (D8.2.2) can hold a call or a write
        AstLoopControlNode* loop = (AstLoopControlNode*)node;
        walk_lambda_ast(loop->init, visitor, data, descend_functions);
        walk_lambda_ast(loop->cond, visitor, data, descend_functions);  // `test` aliases it
        walk_lambda_ast(loop->update, visitor, data, descend_functions);
        walk_lambda_ast(loop->body, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_BLOCK:
        for (AstNode* stmt = ((AstBlockNode*)node)->statements; stmt; stmt = stmt->next) {
            walk_lambda_ast(stmt, visitor, data, descend_functions);
        }
        break;
    case AST_NODE_SEQ:
        for (AstNode* item = ((AstArrayNode*)node)->item; item; item = item->next) {
            walk_lambda_ast(item, visitor, data, descend_functions);
        }
        break;
    case AST_NODE_CONDITIONAL_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        walk_lambda_ast(branch->cond, visitor, data, descend_functions);
        walk_lambda_ast(branch->then, visitor, data, descend_functions);
        walk_lambda_ast(branch->otherwise, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_FOR_EXPR: {
        AstForNode* loop = (AstForNode*)node;
        for (AstNode* binding = loop->loop; binding; binding = binding->next) {
            AstLoopNode* loop_binding = (AstLoopNode*)binding;
            walk_lambda_ast(loop_binding->as, visitor, data, descend_functions);
            walk_lambda_ast(loop_binding->on, visitor, data, descend_functions);
        }
        for (AstNode* binding = loop->let_clause; binding; binding = binding->next) {
            walk_lambda_ast(binding, visitor, data, descend_functions);
        }
        walk_lambda_ast(loop->where, visitor, data, descend_functions);
        if (loop->group) {
            for (AstGroupKey* key = loop->group->keys; key; key = (AstGroupKey*)key->next) {
                walk_lambda_ast(key->expr, visitor, data, descend_functions);
            }
        }
        for (AstNode* order = loop->order; order; order = order->next) {
            walk_lambda_ast(((AstOrderSpec*)order)->expr, visitor, data, descend_functions);
        }
        walk_lambda_ast(loop->limit, visitor, data, descend_functions);
        walk_lambda_ast(loop->offset, visitor, data, descend_functions);
        walk_lambda_ast(loop->then, visitor, data, descend_functions);
        break;
    }
    case AST_NODE_RETURN_STAM:
        walk_lambda_ast(((AstReturnNode*)node)->value, visitor, data, descend_functions);
        break;
    case AST_NODE_RAISE_STAM:
    case AST_NODE_RAISE_EXPR:
        walk_lambda_ast(((AstRaiseNode*)node)->value, visitor, data, descend_functions);
        break;
    case AST_NODE_LET_STAM:
    case AST_NODE_VAR_STAM:
    case AST_NODE_PUB_STAM: {
        for (AstNode* decl = ((AstLetNode*)node)->declare; decl; decl = decl->next) {
            walk_lambda_ast(decl, visitor, data, descend_functions);
        }
        break;
    }
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_PROC:
        if (descend_functions) {
            walk_lambda_ast(((AstFuncNode*)node)->body, visitor, data, descend_functions);
        }
        break;
    case AST_NODE_OBJECT_TYPE: {
        AstObjectTypeNode* object = (AstObjectTypeNode*)node;
        for (AstNode* method = object->methods; method; method = method->next) {
            walk_lambda_ast(method, visitor, data, descend_functions);
        }
        break;
    }
    default:
        break;
    }
}

// Module resolution creates the script-owned lexical graph (D8.2.4).
// Publish its existing identities when the complete tree is available.
typedef struct DirectBindContext {
    Transpiler* tp;
    AstFunctionId current_function;
    bool failed;
} DirectBindContext;

static uint32_t g_direct_bind_epoch;

static uint32_t direct_bind_next_epoch(void) {
    uint32_t epoch = __atomic_add_fetch(&g_direct_bind_epoch, 1,
        __ATOMIC_RELAXED);
    if (epoch == 0) epoch = __atomic_add_fetch(&g_direct_bind_epoch, 1,
        __ATOMIC_RELAXED);
    return epoch;
}

static bool direct_bind_mark_visited(DirectBindContext* bind, AstNode* node) {
    if (!bind || !node) return false;
    if (lambda_ast_build_state(node).last_bind_epoch == bind->tp->bind_epoch) return false;
    lambda_ast_build_state(node).last_bind_epoch = bind->tp->bind_epoch;
    return true;
}

static void direct_bind_visit_node(DirectBindContext* bind, AstNode* node,
        AstNode* parent);

static void direct_bind_visit_child(AstNode* child, AstNode* parent,
        void* opaque) {
    direct_bind_visit_node((DirectBindContext*)opaque, child, parent);
}

static void direct_bind_visit_extension_children(DirectBindContext* bind,
        AstNode* node) {
    switch (node->node_type) {
    case AST_NODE_LIST:
        // Parenthesized let groups retain declarations beside their result
        // item; the shared child visitor only sees the latter.
        direct_bind_visit_node(bind, ((AstListNode*)node)->declare, node);
        direct_bind_visit_node(bind, ((AstArrayNode*)node)->item, node);
        break;
    case AST_NODE_ELEMENT:
        direct_bind_visit_node(bind, ((AstElementNode*)node)->tag_expr, node);
        direct_bind_visit_node(bind, ((AstMapNode*)node)->item, node);
        direct_bind_visit_node(bind, ((AstElementNode*)node)->content, node);
        break;
    case AST_NODE_CONTENT:
        direct_bind_visit_node(bind, ((AstListNode*)node)->declare, node);
        break;
    case AST_NODE_FOR_EXPR: {
        AstForNode* loop = (AstForNode*)node;
        direct_bind_visit_node(bind, loop->loop, node);
        direct_bind_visit_node(bind, loop->let_clause, node);
        direct_bind_visit_node(bind, loop->where, node);
        if (loop->group) {
            direct_bind_visit_node(bind, (AstNode*)loop->group->keys, node);
        }
        direct_bind_visit_node(bind, loop->order, node);
        direct_bind_visit_node(bind, loop->limit, node);
        direct_bind_visit_node(bind, loop->offset, node);
        direct_bind_visit_node(bind, loop->then, node);
        break;
    }
    case AST_NODE_FOR_CLAUSE: {
        AstLoopNode* loop = (AstLoopNode*)node;
        direct_bind_visit_node(bind, loop->as, node);
        direct_bind_visit_node(bind, loop->on, node);
        direct_bind_visit_node(bind, (AstNode*)loop->join_keys, node);
        break;
    }
    case AST_NODE_GROUP_KEY:
        direct_bind_visit_node(bind, ((AstGroupKey*)node)->expr, node);
        break;
    case AST_NODE_JOIN_KEY: {
        AstJoinKey* key = (AstJoinKey*)node;
        direct_bind_visit_node(bind, key->prior_expr, node);
        direct_bind_visit_node(bind, key->new_expr, node);
        break;
    }
    case AST_NODE_ORDER_SPEC:
        direct_bind_visit_node(bind, ((AstOrderSpec*)node)->expr, node);
        break;
    case AST_NODE_VIEW: {
        AstViewNode* view = (AstViewNode*)node;
        direct_bind_visit_node(bind, view->pattern, node);
        direct_bind_visit_node(bind, (AstNode*)view->param, node);
        direct_bind_visit_node(bind, view->body, node);
        for (AstStateEntry* state = view->state; state; state = state->next_state) {
            direct_bind_visit_node(bind, state->value, node);
        }
        for (AstEventHandler* handler = view->handler; handler;
                handler = handler->next_handler) {
            direct_bind_visit_node(bind, (AstNode*)handler, node);
        }
        break;
    }
    case AST_NODE_EVENT_HANDLER: {
        AstEventHandler* handler = (AstEventHandler*)node;
        direct_bind_visit_node(bind, (AstNode*)handler->param, node);
        direct_bind_visit_node(bind, handler->body, node);
        break;
    }
    case AST_NODE_OBJECT_TYPE: {
        AstObjectTypeNode* object = (AstObjectTypeNode*)node;
        direct_bind_visit_node(bind, object->item, node);
        direct_bind_visit_node(bind, object->base_type, node);
        direct_bind_visit_node(bind, object->content, node);
        direct_bind_visit_node(bind, object->methods, node);
        direct_bind_visit_node(bind, object->constraints, node);
        break;
    }
    case AST_NODE_OBJECT_LITERAL:
        direct_bind_visit_node(bind, ((AstObjectLiteralNode*)node)->content, node);
        break;
    case AST_NODE_CONSTRAINED_TYPE: {
        AstConstrainedTypeNode* constrained = (AstConstrainedTypeNode*)node;
        direct_bind_visit_node(bind, constrained->base, node);
        direct_bind_visit_node(bind, constrained->constraint, node);
        break;
    }
    case AST_NODE_PATTERN_ISLAND:
        direct_bind_visit_node(bind, ((AstPatternIslandNode*)node)->pattern, node);
        break;
    case AST_NODE_PATTERN_RANGE: {
        AstPatternRangeNode* range = (AstPatternRangeNode*)node;
        direct_bind_visit_node(bind, range->start, node);
        direct_bind_visit_node(bind, range->end, node);
        break;
    }
    case AST_NODE_PATTERN_SEQ:
        direct_bind_visit_node(bind, ((AstPatternSeqNode*)node)->first, node);
        break;
    case AST_NODE_PATH_INDEX_EXPR: {
        AstPathIndexNode* index = (AstPathIndexNode*)node;
        direct_bind_visit_node(bind, index->base_path, node);
        direct_bind_visit_node(bind, index->segment_expr, node);
        break;
    }
    case AST_NODE_NAVIGATION_EXPR:
        direct_bind_visit_node(bind, ((AstNavigationNode*)node)->object, node);
        break;
    case AST_NODE_QUERY_EXPR: {
        AstQueryNode* query = (AstQueryNode*)node;
        direct_bind_visit_node(bind, query->object, node);
        direct_bind_visit_node(bind, query->query, node);
        break;
    }
    default:
        break;
    }
}

static void direct_bind_visit_node(DirectBindContext* bind, AstNode* node,
        AstNode* parent) {
    if (!node || !bind || bind->failed || !direct_bind_mark_visited(bind, node)) return;
    if (lambda_ast_build_state(node).syntax_form != LSF_NONE) {
        // The resolve pass clears every form it reaches; a node it missed is
        // still an unbound `any` and must not be published (D8.2.5).
        log_error("lambda bind: unresolved syntax form %d on node type %d at %u",
            (int)lambda_ast_build_state(node).syntax_form, (int)node->node_type,
            node->source_span.start_byte);
        bind->failed = true;
        return;
    }
    AstFunctionId previous_function = bind->current_function;
    AstFunctionId node_function = previous_function;
    if (!ast_index_bind_node(
            &bind->tp->ast_index, node, parent, previous_function,
            &node_function)) {
        bind->failed = true;
        return;
    }
    bind->current_function = node_function;
    ast_visit_core_children(node, direct_bind_visit_child, bind);
    direct_bind_visit_extension_children(bind, node);
    bind->current_function = previous_function;
}

static bool collect_lambda_function(AstNode* node, void* opaque) {
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC) {
        arraylist_append((ArrayList*)opaque, node);
    }
    return true;
}

static ArrayList* lambda_ast_indexed_functions(const AstIndex* index) {
    if (!index || !index->graph_published) return NULL;
    ArrayList* functions = arraylist_new((int)index->function_count);
    if (!functions) return NULL;
    for (AstFunctionId function_id = 0;
            function_id < index->function_count; function_id++) {
        AstNode* node = index->functions[function_id].node;
        if (!node || (node->node_type != AST_NODE_FUNC &&
                node->node_type != AST_NODE_FUNC_EXPR &&
                node->node_type != AST_NODE_PROC)) {
            continue;
        }
        if (!arraylist_append(functions, node)) {
            arraylist_free(functions);
            return NULL;
        }
    }
    return functions;
}

bool lambda_ast_publish_scope_graph(Transpiler* tp, AstScript* script,
        ArrayList** functions_out) {
    if (functions_out) *functions_out = NULL;
    if (!tp || !script || !script->global_vars ||
            !ast_index_prepare_binding(&tp->ast_index)) return false;
    tp->bind_epoch = direct_bind_next_epoch();
    DirectBindContext bind = {tp, AST_FUNCTION_ID_INVALID, false};
    direct_bind_visit_node(&bind, (AstNode*)script, NULL);
    if (bind.failed) return false;
    ast_index_mark_published(&tp->ast_index);
    if (!tp->ast_index.graph_published) return false;
    tp->current_scope = script->global_vars;
    if (functions_out) {
        *functions_out = lambda_ast_indexed_functions(&tp->ast_index);
        if (!*functions_out) return false;
    }
    return true;
}

static bool shift_source_span(AstNode* node, void* data) {
    uint32_t offset = *(uint32_t*)data;
    node->source_span.start_byte += offset;
    node->source_span.end_byte += offset;
    return true;
}

void lambda_ast_shift_source_spans(AstNode* root, uint32_t byte_offset) {
    if (!root || byte_offset == 0) return;
    walk_lambda_ast(root, shift_source_span, &byte_offset, true);
}

static AstFuncNode* direct_pn_callee(LambdaAstCallNode* call) {
    AstFuncNode* definition = ast_direct_call_function(call);
    return definition && definition->node_type == AST_NODE_PROC ? definition : NULL;
}

typedef struct MayAwaitScan {
    bool found;
    const char* cause;
} MayAwaitScan;

static bool call_may_await(LambdaAstCallNode* call, const char** cause) {
    AstNode* function = call ? ast_unwrap_primary(call->function) : NULL;
    if (function && function->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)function)->fn_info;
        if (info && info->is_async) {
            if (cause) *cause = info->name;
            return true;
        }
        return false;
    }
    if (!function || !lambda_type_func_is_proc(function->type)) return false;
    AstFuncNode* callee = direct_pn_callee(call);
    if (!callee) {
        if (cause) *cause = "indirect pn call";
        return true;
    }
    if (callee->analysis && callee->analysis->may_await) {
        if (cause) *cause = callee->name ? callee->name->chars : "anonymous pn";
        return true;
    }
    return false;
}

static bool scan_may_await_node(AstNode* node, void* data) {
    MayAwaitScan* scan = (MayAwaitScan*)data;
    if (scan->found) return false;
    if (node->node_type == AST_NODE_START) {
        AstStartNode* start = (AstStartNode*)node;
        // Creating a child is synchronous, but the owning block's implicit
        // structured join can suspend unless ownership escapes by return or
        // to the document (S13.3.1v2).
        if (!start->escapes && !start->document_owner) {
            scan->found = true;
            scan->cause = "implicit scoped-task join";
        }
        return false;
    }
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC) return false;
    if (node->node_type != AST_NODE_CALL_EXPR) return true;

    const char* cause = NULL;
    if (call_may_await((LambdaAstCallNode*)node, &cause)) {
        scan->found = true;
        scan->cause = cause;
    }
    return !scan->found;
}

// Record each body's syntax facts in one walk, then solve only the direct-call
// dependency edges of the may-await closure to a fixed point. Suspension needs
// no codegen (vibe/Lambda_Design_Runtime_Async.md RA1); the closure only
// serves the handler diagnostic and GC planning.
typedef struct ConcurrencyBodyFacts {
    AstFuncNode* function;
    ArrayList* calls;
    bool static_may_await;
    bool owns_task_scopes;
    bool failed;
    const char* cause;
} ConcurrencyBodyFacts;

static bool concurrency_record_node(ArrayList** nodes, AstNode* node) {
    if (!*nodes) *nodes = arraylist_new(4);
    return *nodes && arraylist_append(*nodes, node);
}

static bool scan_concurrency_body_node(AstNode* node, void* data) {
    ConcurrencyBodyFacts* facts = (ConcurrencyBodyFacts*)data;
    if (facts->failed) return false;
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC) return false;
    if (node->node_type == AST_NODE_START) {
        AstStartNode* start = (AstStartNode*)node;
        // A non-escaping child is joined when its block exits, so the body's
        // blocks enter task scopes (and the join can suspend). A
        // document-owned child is joined by its document instead.
        if (!start->escapes && !start->document_owner) {
            facts->owns_task_scopes = true;
            if (!facts->static_may_await) {
                facts->static_may_await = true;
                facts->cause = "implicit scoped-task join";
            }
        }
        return false;
    }
    if (node->node_type == AST_NODE_CALL_EXPR) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        if (!concurrency_record_node(&facts->calls, node)) {
            facts->failed = true;
            return false;
        }
        const char* cause = NULL;
        if (call_may_await(call, &cause) && !facts->static_may_await) {
            facts->static_may_await = true;
            facts->cause = cause;
        }
    }
    return true;
}

static bool concurrency_fact_calls_may_await(ConcurrencyBodyFacts* facts,
        const char** cause) {
    if (!facts || !facts->calls) return false;
    for (int i = 0; i < facts->calls->length; i++) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)facts->calls->data[i];
        AstFuncNode* callee = direct_pn_callee(call);
        if (callee && callee->analysis && callee->analysis->may_await) {
            if (cause) *cause = callee->name ? callee->name->chars : "anonymous pn";
            return true;
        }
    }
    return false;
}

bool lambda_ast_plan_body_concurrency(AstNode* body, FnAnalysis* analysis) {
    if (!analysis) return false;
    ConcurrencyBodyFacts facts = {};
    walk_lambda_ast(body, scan_concurrency_body_node, &facts, false);
    analysis->owns_task_scopes = facts.owns_task_scopes;
    const char* cause = facts.cause;
    analysis->may_await = facts.static_may_await ||
        concurrency_fact_calls_may_await(&facts, &cause);
    analysis->may_await_cause = cause;
    arraylist_free(facts.calls);
    return !facts.failed;
}

static void concurrency_body_facts_destroy(ConcurrencyBodyFacts* facts,
        int count) {
    for (int i = 0; facts && i < count; i++) {
        arraylist_free(facts[i].calls);
    }
    mem_free(facts);
}

typedef struct ConcurrencyValidation {
    Transpiler* tp;
} ConcurrencyValidation;

static AstStartNode* returned_start_node(AstNode* value) {
    value = ast_unwrap_primary(value);
    if (!value) return NULL;
    if (value->node_type == AST_NODE_START) return (AstStartNode*)value;
    if (value->node_type != AST_NODE_IDENT) return NULL;
    NameEntry* entry = ((LambdaAstIdentNode*)value)->entry;
    if (!entry || !entry->node || entry->node->node_type != AST_NODE_VARIABLE_DECLARATOR) return NULL;
    AstNode* assigned = ast_unwrap_primary(((LambdaAstDeclaratorNode*)entry->node)->init);
    return assigned && assigned->node_type == AST_NODE_START ? (AstStartNode*)assigned : NULL;
}

static bool validate_concurrency_node(AstNode* node, void* data) {
    ConcurrencyValidation* validation = (ConcurrencyValidation*)data;
    if (node->node_type == AST_NODE_RETURN_STAM) {
        AstStartNode* start = returned_start_node(((AstReturnNode*)node)->value);
        if (start) start->escapes = true;
        return true;
    }
    if (node->node_type != AST_NODE_START) return true;

    AstStartNode* start = (AstStartNode*)node;
    AstFuncNode* callee = direct_pn_callee(start->call);
    if (!callee) return false;
    for (FnCapture* capture = callee->captures; capture; capture = capture->next) {
        if (capture->entry && capture->entry->is_mutable) {
            // A spawned task may resume after its lexical parent moves on, so
            // borrowing an outer var by reference would create shared mutation.
            record_semantic_error_span(validation->tp, start->source_span, ERR_INVALID_EXPR_CONTEXT,
                "`start` cannot capture mutable var '%.*s'; copy it to a `let` value or use message passing",
                (int)capture->lambda_name->len, capture->lambda_name->chars);
        }
    }
    return false;
}

typedef struct HandlerAwaitValidation {
    Transpiler* tp;
} HandlerAwaitValidation;

static bool validate_handler_await_node(AstNode* node, void* data) {
    if (node->node_type != AST_NODE_HANDLER_EXPR &&
            node->node_type != AST_NODE_HANDLER_STAM) return true;
    HandlerAwaitValidation* validation = (HandlerAwaitValidation*)data;
    AstHandlerNode* handler = (AstHandlerNode*)node;
    MayAwaitScan scan = {};
    walk_lambda_ast(handler->operand, scan_may_await_node, &scan, false);
    bool proc_statement = handler->is_statement &&
        handler_operand_is_proc(handler->operand);
    if (scan.found && !proc_statement) {
        // S7.6.7v5: a pn handler may protect a call that parks in any
        // receiving position; the effect restriction still excludes fn use.
        record_semantic_error_span(validation->tp, node->source_span, ERR_INVALID_EXPR_CONTEXT,
            "error handler operand may suspend (%s); await before applying `^ { ... }`",
            scan.cause ? scan.cause : "possible await");
    }
    return true;
}

static void analyze_lambda_concurrency(Transpiler* tp, AstScript* script,
        ArrayList* functions) {
    for (int i = 0; i < functions->length; i++) {
        AstFuncNode* fn = (AstFuncNode*)functions->data[i];
        if (!fn->analysis) fn->analysis = (FnAnalysis*)pool_calloc(tp->pool, sizeof(FnAnalysis));
        fn->analysis->may_await = false;
        fn->analysis->owns_task_scopes = false;
        fn->analysis->may_await_cause = NULL;
    }

    // Escape marking must precede may-await closure inference because a
    // returned handle suppresses the birth block's implicit join.
    ConcurrencyValidation validation = {.tp = tp};
    walk_lambda_ast((AstNode*)script, validate_concurrency_node, &validation, true);

    // Durable may-await facts live on functions. The solving graph is scratch.
    ConcurrencyBodyFacts* facts = (ConcurrencyBodyFacts*)mem_calloc(
        functions->length, sizeof(ConcurrencyBodyFacts), MEM_CAT_TEMP);
    if (!facts && functions->length > 0) {
        log_error("concurrency planner could not allocate body facts");
        return;
    }
    for (int i = 0; i < functions->length; i++) {
        facts[i].function = (AstFuncNode*)functions->data[i];
        if (facts[i].function->node_type == AST_NODE_PROC) {
            walk_lambda_ast(facts[i].function->body, scan_concurrency_body_node,
                &facts[i], false);
            facts[i].function->analysis->owns_task_scopes = facts[i].owns_task_scopes;
        }
        if (facts[i].failed) {
            log_error("concurrency planner could not record procedure body facts");
            concurrency_body_facts_destroy(facts, functions->length);
            return;
        }
    }

    // The body pass produced a compact call graph. Solve it to a fixed point
    // so forward and recursive direct calls never require another AST walk.
    bool changed = true;
    while (changed) {
        changed = false;
        for (int i = 0; i < functions->length; i++) {
            AstFuncNode* fn = (AstFuncNode*)functions->data[i];
            if (fn->node_type != AST_NODE_PROC || fn->analysis->may_await) continue;
            const char* cause = facts[i].cause;
            if (facts[i].static_may_await || concurrency_fact_calls_may_await(
                    &facts[i], &cause)) {
                fn->analysis->may_await = true;
                fn->analysis->may_await_cause = cause;
                changed = true;
                if (cause && strcmp(cause, "implicit scoped-task join") == 0) {
                    log_debug("concurrency explain: pn %.*s suspends because it owns an %s",
                        fn->name ? (int)fn->name->len : 6,
                        fn->name ? fn->name->chars : "<anon>", cause);
                } else {
                    log_debug("concurrency explain: pn %.*s suspends because it calls %s",
                        fn->name ? (int)fn->name->len : 6,
                        fn->name ? fn->name->chars : "<anon>",
                        cause ? cause : "a suspend-capable procedure");
                }
            }
        }
    }

    HandlerAwaitValidation handler_validation = {.tp = tp};
    walk_lambda_ast((AstNode*)script, validate_handler_await_node,
        &handler_validation, true);

    concurrency_body_facts_destroy(facts, functions->length);
}

static bool reject_proc_method_value(AstNode* node, void* data) {
    if (!node || node->node_type != AST_NODE_MEMBER_EXPR) return true;
    LambdaAstFieldNode* member = (LambdaAstFieldNode*)node;
    if (!member->is_proc_method_reference) return true;
    Transpiler* tp = (Transpiler*)data;
    LambdaAstIdentNode* field = (LambdaAstIdentNode*)ast_unwrap_primary(member->field);
    record_semantic_error_span(tp, member->source_span, ERR_PROC_IN_FN,
        "procedure method '%.*s' cannot be used as a value; call it directly",
        field && field->name ? (int)field->name->len : 0,
        field && field->name ? field->name->chars : "");
    member->type = &TYPE_ERROR;
    return false;
}

static void lambda_ast_note_place_copy_place_writes(AstFuncNode* fn);
static void lambda_ast_lower_rmw_borrows(AstFuncNode* fn);
static void lambda_ast_plan_place_handles(Transpiler* tp, AstFuncNode* fn);
static void lambda_ast_note_var_root_sharing(ArrayList* functions);
static void lambda_ast_note_returned_params(ArrayList* functions);
static void lambda_ast_note_insertion_moves(AstFuncNode* fn);

// CW24v3 / CW34 / CW36: the place-copy and handle-borrow decisions read the
// `var` flags of every callee, and a procedure defined later in the module has
// none at its caller's FUNCTION_END. Decide them here, once the whole script
// is built and bound.
static void lambda_ast_note_fixed_array_lengths(Transpiler* tp, AstFuncNode* fn);

static void lambda_ast_decide_cow_borrows(Transpiler* tp, ArrayList* functions) {
    lambda_ast_note_returned_params(functions);
    lambda_ast_note_var_root_sharing(functions);
    for (int i = 0; i < functions->length; i++) {
        AstFuncNode* fn = (AstFuncNode*)functions->data[i];
        // the module is complete: its callers in other modules may rely on these facts
        if (fn) fn->cow_param_effects_final = true;
        lambda_ast_note_place_copy_place_writes(fn);
        lambda_ast_lower_rmw_borrows(fn);
        lambda_ast_plan_place_handles(tp, fn);
        lambda_ast_note_fixed_array_lengths(tp, fn);
        lambda_ast_note_insertion_moves(fn);
    }
}

// T28-7: fixed-length array locals. An index store never grows an array
// (fn_array_set raises past the end), so only a rebind, push/splice, or a
// callee that may resize its argument (a `var` parameter, an unknown callee,
// a method receiver) can change a local's length. The initializer fixes it:
// `fill(N, v)` with a constant N, or an array literal of N scalar-typed items
// (no spread, nothing a builder could flatten).
typedef struct FixedArrayScan {
    Transpiler* tp;
    NameEntry* candidates[32];
    int count;
} FixedArrayScan;

static bool fixed_array_scalar_item(AstNode* item) {
    AstNode* leaf = ast_unwrap_primary_to_leaf(item);
    if (!leaf || leaf->node_type == AST_NODE_SPREAD || !leaf->type) return false;
    switch (leaf->type->type_id) {
    case LMD_TYPE_INT: case LMD_TYPE_INT64: case LMD_TYPE_FLOAT:
    case LMD_TYPE_BOOL: case LMD_TYPE_NUM_SIZED:
        return true;
    default:
        return false;
    }
}

static bool fixed_array_init_length(Transpiler* tp, AstNode* init, int64_t* out) {
    AstNode* value = ast_unwrap_primary(init);
    if (!value) return false;
    if (value->node_type == AST_NODE_CALL_EXPR) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)value;
        AstNode* callee = ast_unwrap_primary(call->function);
        SysFuncInfo* info = callee && callee->node_type == AST_NODE_SYS_FUNC
            ? ((AstSysFuncNode*)callee)->fn_info : NULL;
        int64_t count = 0;
        if (!info || info->fn != SYSFUNC_FILL || !call->argument ||
                !call->argument->next || call->argument->next->next ||
                !ast_constant_integer_value(tp, call->argument, &count) ||
                count < 0 || count > INT32_MAX) return false;
        *out = count;
        return true;
    }
    if (value->node_type == AST_NODE_ARRAY) {
        int64_t count = 0;
        for (AstNode* item = ((AstArrayNode*)value)->item; item; item = item->next) {
            if (!fixed_array_scalar_item(item)) return false;
            count++;
        }
        *out = count;
        return true;
    }
    return false;
}

static void fixed_array_drop(FixedArrayScan* scan, NameEntry* entry) {
    for (int i = 0; i < scan->count; i++) {
        if (scan->candidates[i] == entry) entry->has_fixed_array_length = false;
    }
}

static bool fixed_array_collect_cb(AstNode* node, void* data) {
    FixedArrayScan* scan = (FixedArrayScan*)data;
    if (node->node_type != AST_NODE_VARIABLE_DECLARATOR) return true;
    LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)node;
    NameEntry* entry = named->entry;
    int64_t length = 0;
    if (!entry || entry->is_parameter || scan->count >= 32 ||
            !fixed_array_init_length(scan->tp, named->init, &length)) return true;
    entry->has_fixed_array_length = true;
    static_cast<LambdaNameEntry*>(entry)->fixed_array_length = length;
    scan->candidates[scan->count++] = entry;
    return true;
}

static bool fixed_array_invalidate_cb(AstNode* node, void* data) {
    FixedArrayScan* scan = (FixedArrayScan*)data;
    if (node->node_type == AST_NODE_ASSIGN_STAM) {
        fixed_array_drop(scan, ((AstAssignStamNode*)node)->target_entry);
        return true;
    }
    if (node->node_type == AST_NODE_PIPE) {
        // `a |> push(x)`-style injection hides the receiver from the call
        AstIdentNode* root = ast_compound_root_ident(((LambdaAstBinaryNode*)node)->left);
        if (root) fixed_array_drop(scan, root->entry);
        return true;
    }
    if (node->node_type != AST_NODE_CALL_EXPR) return true;
    LambdaAstCallNode* call = (LambdaAstCallNode*)node;
    AstNode* callee = ast_unwrap_primary(call->function);
    if (callee && (callee->node_type == AST_NODE_MEMBER_EXPR ||
            callee->node_type == AST_NODE_INDEX_EXPR)) {
        AstIdentNode* receiver = ast_compound_root_ident(callee);
        if (receiver) fixed_array_drop(scan, receiver->entry);
    }
    SysFuncInfo* sys = callee && callee->node_type == AST_NODE_SYS_FUNC
        ? ((AstSysFuncNode*)callee)->fn_info : NULL;
    AstFuncNode* target = NULL;
    if (callee && callee->node_type == AST_NODE_IDENT) {
        NameEntry* callee_entry = ((LambdaAstIdentNode*)callee)->entry;
        AstNode* declaration = callee_entry ? callee_entry->node : NULL;
        if (declaration && (declaration->node_type == AST_NODE_FUNC ||
                declaration->node_type == AST_NODE_PROC ||
                declaration->node_type == AST_NODE_FUNC_EXPR)) {
            target = (AstFuncNode*)declaration;
        }
    }
    AstNamedNode* param = target ? target->param : NULL;
    for (AstNode* arg = call->argument; arg; arg = arg->next) {
        AstIdentNode* root = ast_compound_root_ident(arg);
        TypeParam* pt = param ? (TypeParam*)((AstNode*)param)->type : NULL;
        // a pure builtin and a known plain parameter cannot resize (S9.1.3)
        bool keeps_length = (sys && !sys->is_proc) ||
            (target && pt && !pt->is_var_param);
        if (root && !keeps_length) fixed_array_drop(scan, root->entry);
        if (param) param = (AstNamedNode*)((AstNode*)param)->next;
    }
    return true;
}

static void lambda_ast_note_fixed_array_lengths(Transpiler* tp, AstFuncNode* fn) {
    if (!fn || !fn->body) return;
    FixedArrayScan scan = {tp, {}, 0};
    walk_lambda_ast(fn->body, fixed_array_collect_cb, &scan, false);
    if (!scan.count) return;
    // nested functions see the binding too, so their calls count
    walk_lambda_ast(fn->body, fixed_array_invalidate_cb, &scan, true);
}

// --- S12.1.4v7: call colours and effect bounds -----------------------------
// Resolved once every declaration is complete, so a forward or recursive
// callee's parameters are known. Diagnose known mismatches immediately and
// mark calls that need run-time checks with a shared guard word for both tiers.

typedef enum CallColour {
    CALL_COLOUR_FN,
    CALL_COLOUR_PN,
    CALL_COLOUR_UNKNOWN,
    // the enclosing `function`'s own polymorphic parameter: its colour is the
    // one its caller already resolved, so it is never checked again
    CALL_COLOUR_PASSTHROUGH,
} CallColour;

enum {
    LSF_CONTENT_BRANCH = 1u << 0,
    LSF_CONTENT_GENERATIVE = 1u << 1,
    LSF_CONTENT_GENERATIVE_VIEW = 1u << 2,
};

typedef struct CallColourWalk {
    Transpiler* tp;
    AstFuncNode* function;  // innermost enclosing function; NULL at module level
    // S16.7.6: a procedural REPL session's module level is a `pn` body
    bool module_is_proc;
    bool functional_element = false;
    LambdaEffectMask allowed_effects = 0;
    bool render_entry = false;
    bool restricted_resources = false;
} CallColourWalk;

static bool colour_walk_scoped_effects(const CallColourWalk* walk) {
    return walk->allowed_effects || walk->restricted_resources ||
        (walk->function && ((TypeFunc*)walk->function->type)->is_colour_poly);
}

static uint32_t colour_walk_guard_scope(const CallColourWalk* walk) {
    uint32_t guard = lambda_effect_guard_pack(walk->allowed_effects);
    if (colour_walk_scoped_effects(walk)) guard |= LAMBDA_EFFECT_GUARD_RESOURCES;
    return guard;
}

static NameEntry* polymorphic_callback_binding(AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node || node->node_type != AST_NODE_IDENT) return NULL;
    NameEntry* entry = ((LambdaAstIdentNode*)node)->entry;
    if (!entry || !entry->node || entry->node->node_type != AST_NODE_PARAM ||
            !lambda_type_param_is_colour_poly(lambda_type_param(entry->node->type))) return NULL;
    AstFuncNode* owner = ast_scope_function(entry->scope);
    return owner && ((TypeFunc*)owner->type)->is_colour_poly ? entry : NULL;
}

static bool colour_walk_is_passthrough(CallColourWalk* walk, AstNode* node) {
    if (walk->functional_element) return false;
    AstFuncNode* fn = walk->function;
    if (!fn) return false;
    NameEntry* entry = polymorphic_callback_binding(node);
    if (!entry) return false;
    if (ast_scope_function(entry->scope) == fn) return true;
    const uint8_t* effect_slot = ((TypeFunc*)fn->type)->effect_captures;
    if (effect_slot) {
        int slot = 1;
        for (FnCapture* capture = fn->captures; capture; capture = capture->next, ++slot) {
            if (slot == *effect_slot) {
                if (capture->entry == entry) return true;
                if (!*++effect_slot) break;
            }
        }
    }
    return false;
}

static Type* colour_walk_value_type(AstNode* value) {
    Type* type = value ? value->type : NULL;
    if (type && !is_global_simple_type(type) && type->kind == TYPE_KIND_PARAM) {
        TypeParam* param = (TypeParam*)type;
        type = param->contract_type ? param->contract_type :
            param->full_type ? param->full_type : type;
    }
    return boundary_unwrap_type(type);
}

static CallColour colour_walk_value(CallColourWalk* walk, AstNode* value) {
    if (colour_walk_is_passthrough(walk, value)) return CALL_COLOUR_PASSTHROUGH;
    Type* type = colour_walk_value_type(value);
    if (!type) return CALL_COLOUR_UNKNOWN;
    if (TypeFunc* signature = lambda_type_func_signature(type)) {
        if (signature->effect_captures || (colour_walk_scoped_effects(walk) && signature->may_acquire_resources))
            return CALL_COLOUR_UNKNOWN;
        return lambda_signature_value_is_proc(signature) ? CALL_COLOUR_PN : CALL_COLOUR_FN;
    }
    // `function`, `any` and composite types may hold a `pn`; anything else is
    // statically no function at all
    if (type->type_id == LMD_TYPE_FUNC || type->type_id == LMD_TYPE_ANY ||
            (!is_global_simple_type(type) && type->kind != TYPE_KIND_SIMPLE)) {
        return CALL_COLOUR_UNKNOWN;
    }
    return CALL_COLOUR_FN;
}

// a direct call to a `function` declaration: each polymorphic slot votes (C20-2)
static void colour_walk_poly_call(CallColourWalk* walk, LambdaAstCallNode* call,
        AstFuncNode* callee) {
    AstNode* resolved[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    int argc = 0;
    for (AstNode* arg = call->argument; arg; arg = arg->next) argc++;
    // a pipe-injected receiver fills slot 0, so the source arguments shift
    int shift = call->pipe_inject ? 1 : 0;
    ast_resolve_call_arguments(call, callee, argc, resolved);
    uint32_t guard = 0;
    int index = 0;
    for (AstNamedNode* param = callee->param; param && index < LAMBDA_MAX_FUNCTION_ARGS;
            param = (AstNamedNode*)((AstNode*)param)->next, index++) {
        TypeParam* contract = lambda_type_param(param->type);
        if (!lambda_type_param_is_colour_poly(contract)) continue;
        AstNode* value = resolved[index];
        if (!value && index >= shift) {
            if (contract->default_callback_effects & ~walk->allowed_effects)
                record_semantic_error_span(walk->tp, call->source_span, ERR_PROC_IN_FN,
                    "a default callback exceeds the caller's effect bound");
            continue;
        }
        CallColour colour = value ? colour_walk_value(walk, value) :
            (index < shift ? CALL_COLOUR_UNKNOWN : CALL_COLOUR_FN);
        if (colour == CALL_COLOUR_PN) {
            TypeFunc* signature = lambda_type_func_signature(colour_walk_value_type(value));
            if (signature && lambda_procedure_effects_fit(lambda_signature_procedure_bound(signature),
                    walk->allowed_effects)) continue;
            record_semantic_error_span(walk->tp, value->source_span, ERR_PROC_IN_FN,
                "passing a procedure (pn) to parameter '%.*s' makes this call of "
                "'%.*s' a pn call, which a function (fn) cannot make",
                param->name ? (int)param->name->len : 0,
                param->name ? param->name->chars : "",
                callee->name ? (int)callee->name->len : 0,
                callee->name ? callee->name->chars : "");
        } else if (colour == CALL_COLOUR_UNKNOWN && index < 16) {
            guard |= 1u << index;
        }
    }
    call->fn_colour_guard = guard ? guard | colour_walk_guard_scope(walk) : 0;
}

static void colour_walk_call(CallColourWalk* walk, LambdaAstCallNode* call) {
    AstNode* callee = ast_unwrap_primary(call->function);
    if (!callee) return;
    bool scoped_effects = colour_walk_scoped_effects(walk);
    if (callee->node_type == AST_NODE_SYS_FUNC) {
        // A built-in procedure (`print`, `output`, `today`) or a host-module
        // one (a `pn(...)` row such as a DOM effect) is a pn like any other
        // (S12.1.1v2). A system function resolves statically, and a name with
        // both colours (`call`) has already resolved to its `fn` row here, so
        // `is_proc` is the answer.
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        if (info && (info->fn == SYSFUNC_CALL || info->fn == SYSPROC_CALL)) {
            AstNode* target = call->pipe_inject ? call->pipe_receiver : call->argument;
            TypeFunc* signature = lambda_type_func_signature(colour_walk_value_type(target));
            if (signature && !lambda_signature_value_is_proc(signature) &&
                    !(scoped_effects && signature->may_acquire_resources) &&
                    !signature->is_colour_poly && !signature->effect_captures) return;
            if ((scoped_effects && signature && signature->may_acquire_resources) ||
                    (lambda_signature_value_is_proc(signature) && !lambda_procedure_effects_fit(
                    lambda_signature_procedure_bound(signature), walk->allowed_effects))) {
                record_semantic_error_span(walk->tp, call->source_span, ERR_PROC_IN_FN,
                    walk->allowed_effects ? "call: the procedure exceeds the caller's effect bound" :
                    "call: cannot call a procedure (pn) from a function (fn)");
            }
            bool passthrough = colour_walk_is_passthrough(walk, target);
            if (scoped_effects || passthrough) {
                call->fn_colour_guard = LAMBDA_COLOUR_GUARD_ARGS |
                    LAMBDA_EFFECT_GUARD_DEFAULTS | colour_walk_guard_scope(walk);
                if (!passthrough) call->fn_colour_guard |= LAMBDA_COLOUR_GUARD_CALLEE;
            }
            return;
        }
        if (info && (info->fn == SYSFUNC_INPUT1 || info->fn == SYSFUNC_INPUT2) &&
                (walk->allowed_effects & LAMBDA_EFFECT_URL_INPUT)) {
            call->input_url_only = true;
        } else if (info && (scoped_effects
                ? (sys_func_effect_bound(info) & ~walk->allowed_effects) != 0
                : info->is_proc)) {
            record_semantic_error_span(walk->tp, call->source_span, ERR_PROC_IN_FN,
                "'%s' is a procedure (pn) and cannot be called from a function (fn)",
                info->name ? info->name : "<system function>");
        }
        return;
    }
    if (AstFuncNode* direct = ast_direct_call_function(call)) {
        TypeFunc* signature = (TypeFunc*)direct->type;
        if (scoped_effects && signature->may_acquire_resources) {
            record_semantic_error_span(walk->tp, call->source_span, ERR_PROC_IN_FN,
                "this call acquires resources outside the current callable's effect bound");
            return;
        }
        if (lambda_signature_value_is_proc(signature) && !lambda_procedure_effects_fit(
                lambda_signature_procedure_bound(signature), walk->allowed_effects)) {
            record_semantic_error_span(walk->tp, call->source_span, ERR_PROC_IN_FN,
                "'%.*s' is a procedure (pn) and cannot be called from a function (fn)",
                direct->name ? (int)direct->name->len : 0,
                direct->name ? direct->name->chars : "");
        } else if (signature->is_colour_poly) {
            colour_walk_poly_call(walk, call, direct);
        }
        if (signature->effect_captures) {
            call->fn_colour_guard |= LAMBDA_COLOUR_GUARD_CALLEE | colour_walk_guard_scope(walk);
        }
        return;
    }
    // calling the enclosing `function`'s own polymorphic parameter is the
    // effect it is allowed (C20-3)
    if (colour_walk_is_passthrough(walk, callee)) return;
    CallColour callee_colour = colour_walk_value(walk, callee);
    TypeFunc* callee_signature = lambda_type_func_signature(colour_walk_value_type(callee));
    // This syntax also covers statically known conversions such as u64(x).
    // They have no callable parameters or guard-generated error outcome.
    if (!callee_signature && callee_colour == CALL_COLOUR_FN) return;
    // a dynamic callee's slots are unknown here, so every argument that may be
    // a `pn` is offered to the run-time check, which tests the real signature
    uint32_t guard = callee_colour == CALL_COLOUR_FN && !scoped_effects
        ? 0 : LAMBDA_COLOUR_GUARD_CALLEE;
    if (scoped_effects || !callee_signature || callee_signature->is_colour_poly)
        guard |= LAMBDA_EFFECT_GUARD_DEFAULTS;
    int index = 0;
    if (call->pipe_inject) guard |= 1u << index++;
    for (AstNode* arg = call->argument; arg && index < 16; arg = arg->next, index++) {
        CallColour colour = colour_walk_value(walk, arg);
        if (colour == CALL_COLOUR_PN || colour == CALL_COLOUR_UNKNOWN) guard |= 1u << index;
    }
    call->fn_colour_guard = guard ? guard | colour_walk_guard_scope(walk) : 0;
}

static void colour_walk_constraint(Transpiler* tp, AstNode* constraint);

static LambdaEffectMask known_callable_effects(TypeFunc* signature) {
    if (!lambda_signature_value_is_proc(signature)) return 0;
    LambdaEffectMask bound = lambda_signature_procedure_bound(signature);
    return bound ? bound : LAMBDA_EFFECT_UNRESTRICTED;
}

static LambdaEffectMask callback_default_effects(TypeParam* parameter) {
    if (!parameter->default_value) return 0;
    Type* type = colour_walk_value_type(parameter->default_value);
    TypeFunc* signature = lambda_type_func_signature(type);
    if (signature && !signature->effect_captures && !signature->may_acquire_resources)
        return known_callable_effects(signature);
    if (type && type->type_id == LMD_TYPE_NULL) return 0;
    // A value with a deferred callable contract cannot prove a tighter bound.
    return LAMBDA_EFFECT_UNRESTRICTED;
}

static AstNode* non_injected_pipe_target(AstNode* node) {
    if (node->node_type != AST_NODE_PIPE) return NULL;
    AstPipeNode* pipe = (AstPipeNode*)node;
    if (pipe->op != OPERATOR_PIPE || has_current_item_ref(pipe->right)) return NULL;
    AstNode* target = ast_unwrap_primary(pipe->right);
    return target && target->node_type != AST_NODE_CALL_EXPR ? target : NULL;
}

static LambdaEffectMask named_call_effects(LambdaAstCallNode* call) {
    AstNode* callee = ast_unwrap_primary(call->function);
    if (!callee) return 0;
    if (callee->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        if (info && (info->fn == SYSFUNC_CALL || info->fn == SYSPROC_CALL)) {
            AstNode* target = call->pipe_inject ? call->pipe_receiver : call->argument;
            return known_callable_effects(lambda_type_func_signature(colour_walk_value_type(target)));
        }
        return sys_func_effect_bound(info);
    }
    AstFuncNode* direct = ast_direct_call_function(call);
    TypeFunc* signature = direct ? (TypeFunc*)direct->type : call_function_signature(call);
    LambdaEffectMask effects = known_callable_effects(signature);
    if (!signature || !signature->is_colour_poly) return effects;
    // An explicitly supplied callback contributes its own known effects.
    // A pass-through parameter remains a dependency of the caller's signature.
    AstNode* resolved[LAMBDA_MAX_FUNCTION_ARGS] = {};
    resolve_call_boundary_arguments(call, call->pipe_receiver, resolved);
    int index = 0;
    for (TypeParam* param = signature->param; param && index < LAMBDA_MAX_FUNCTION_ARGS;
            param = param->next, ++index) {
        if (lambda_type_param_is_colour_poly(param)) {
            effects |= resolved[index]
                ? known_callable_effects(lambda_type_func_signature(colour_walk_value_type(resolved[index])))
                : callback_default_effects(param);
        }
    }
    return effects;
}

static bool collect_generative_effects(AstNode* node, void* data) {
    switch (node->node_type) {
    // A nested callable owns its effects. Pure literal positions are
    // validated separately and give the surrounding body no permission.
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_PROC:
    case AST_NODE_ELEMENT: case AST_NODE_OBJECT_LITERAL:
        return false;
    case AST_NODE_CALL_EXPR: {
        LambdaEffectMask effects = named_call_effects((LambdaAstCallNode*)node);
        if (effects != LAMBDA_EFFECT_UNRESTRICTED)
            *(LambdaEffectMask*)data |= effects;
        break;
    }
    case AST_NODE_PIPE: {
        AstNode* target = non_injected_pipe_target(node);
        LambdaEffectMask effects =
            known_callable_effects(lambda_type_func_signature(colour_walk_value_type(target)));
        if (effects != LAMBDA_EFFECT_UNRESTRICTED) *(LambdaEffectMask*)data |= effects;
        break;
    }
    default:
        break;
    }
    return true;
}

static bool collect_resource_calls(AstNode* node, void* data) {
    if (*(bool*)data) return false;
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC) return false;
    LambdaAstCallNode* call = node->node_type == AST_NODE_CALL_EXPR ? (LambdaAstCallNode*)node : NULL;
    AstNode* callee = call ? ast_unwrap_primary(call->function) : non_injected_pipe_target(node);
    if (!callee) return true;
    if (callee->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        if (info && !info->is_proc && sys_func_effect_bound(info) == LAMBDA_EFFECT_UNRESTRICTED)
            *(bool*)data = true;
        if (call && info && (info->fn == SYSFUNC_CALL || info->fn == SYSPROC_CALL))
            callee = call->pipe_inject ? call->pipe_receiver : call->argument;
        else return !*(bool*)data;
    }
    if (polymorphic_callback_binding(callee)) return true; // guarded by the caller
    AstFuncNode* definition = call ? ast_direct_call_function(call) : NULL;
    TypeFunc* signature = lambda_type_func_signature(
        definition ? definition->type : colour_walk_value_type(callee));
    // A legacy fn type alone cannot prove absence of resource input. An
    // opaque indirect call could invoke one of those readers in the helper's
    // own lexical context, beyond the restricted caller's dispatch guard.
    if (signature) {
        if (signature->may_acquire_resources || (!signature->is_proc &&
                !signature->has_effect_summary)) *(bool*)data = true;
    } else {
        CallColourWalk ordinary = {};
        if (colour_walk_value(&ordinary, callee) == CALL_COLOUR_UNKNOWN) *(bool*)data = true;
    }
    return !*(bool*)data;
}

typedef struct CallbackCaptureWalk {
    AstFuncNode* closure;
    bool slots[UINT8_MAX];
} CallbackCaptureWalk;

static void note_callback_capture(CallbackCaptureWalk* walk, AstNode* value) {
    NameEntry* entry = polymorphic_callback_binding(value);
    if (!entry) return;
    int slot = 0;
    for (FnCapture* capture = walk->closure->captures; capture && slot < UINT8_MAX;
            capture = capture->next, ++slot) {
        if (capture->entry == entry && !capture->lambda_live_local) {
            walk->slots[slot] = true;
            return;
        }
    }
}

static bool collect_callback_captures(AstNode* node, void* data) {
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC || node->node_type == AST_NODE_ELEMENT ||
            node->node_type == AST_NODE_OBJECT_LITERAL) return false;
    CallbackCaptureWalk* walk = (CallbackCaptureWalk*)data;
    if (node->node_type == AST_NODE_PIPE) note_callback_capture(walk, non_injected_pipe_target(node));
    if (node->node_type != AST_NODE_CALL_EXPR) return true;
    LambdaAstCallNode* call = (LambdaAstCallNode*)node;
    note_callback_capture(walk, call->function);
    AstNode* callee = ast_unwrap_primary(call->function);
    if (callee && callee->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        if (info && (info->fn == SYSFUNC_CALL || info->fn == SYSPROC_CALL))
            note_callback_capture(walk, call->pipe_inject ? call->pipe_receiver : call->argument);
    }
    TypeFunc* signature = call_function_signature(call);
    if (signature && signature->is_colour_poly) {
        AstNode* resolved[LAMBDA_MAX_FUNCTION_ARGS] = {};
        int count = resolve_call_boundary_arguments(call, call->pipe_receiver, resolved);
        int slot = 0;
        for (TypeParam* param = signature->param; param && slot < count;
                param = param->next, ++slot) {
            if (lambda_type_param_is_colour_poly(param)) note_callback_capture(walk, resolved[slot]);
        }
    }
    return true;
}

static void infer_callback_captures(Transpiler* tp, AstIndex* index) {
    for (AstFunctionId id = 0; id < index->function_count; ++id) {
        AstNode* node = index->functions[id].node;
        if (!node || (node->node_type != AST_NODE_FUNC && node->node_type != AST_NODE_FUNC_EXPR))
            continue;
        AstFuncNode* closure = (AstFuncNode*)node;
        if (!closure->captures) continue;
        CallbackCaptureWalk walk = {closure, {}};
        for (AstNamedNode* param = closure->param; param; param = (AstNamedNode*)param->next)
            walk_lambda_ast(param->as, collect_callback_captures, &walk, true);
        walk_lambda_ast(closure->body, collect_callback_captures, &walk, true);
        uint8_t indices[UINT8_MAX + 1];
        int count = 0;
        for (int i = 0; i < UINT8_MAX; ++i)
            if (walk.slots[i]) indices[count++] = (uint8_t)(i + 1);
        if (!count) continue;
        // A retained descriptor indexes the existing snapshot environment.
        // No separate capture or GC reference is required to check a call.
        indices[count++] = 0;
        uint8_t* retained = (uint8_t*)pool_alloc(tp->pool, (size_t)count);
        memcpy(retained, indices, (size_t)count);
        ((TypeFunc*)closure->type)->effect_captures = retained;
    }
}

static void infer_generative_effects(AstIndex* index) {
    bool changed;
    // The finite bounds only grow. Revisit recursive and forward calls
    // until every caller includes the effects of its resolved callees.
    do {
        changed = false;
        for (AstFunctionId id = 0; id < index->function_count; ++id) {
            AstNode* node = index->functions[id].node;
            if (!node || (node->node_type != AST_NODE_FUNC &&
                    node->node_type != AST_NODE_FUNC_EXPR)) continue;
            AstFuncNode* fn = (AstFuncNode*)node;
            TypeFunc* signature = (TypeFunc*)fn->type;
            if (!signature->may_acquire_resources) {
                for (AstNamedNode* param = fn->param;
                        param; param = (AstNamedNode*)param->next)
                    walk_lambda_ast(param->as, collect_resource_calls, &signature->may_acquire_resources, true);
                walk_lambda_ast(fn->body, collect_resource_calls, &signature->may_acquire_resources, true);
                changed |= signature->may_acquire_resources;
            }
            if (!signature->is_colour_poly) continue;
            LambdaEffectMask effects = signature->intrinsic_effects;
            for (AstNamedNode* param = fn->param; param;
                    param = (AstNamedNode*)param->next) {
                walk_lambda_ast(param->as, collect_generative_effects, &effects, true);
            }
            walk_lambda_ast(fn->body, collect_generative_effects, &effects, true);
            if (signature->intrinsic_effects != effects) {
                signature->intrinsic_effects = effects;
                changed = true;
            }
        }
    } while (changed);
    for (AstFunctionId id = 0; id < index->function_count; ++id) {
        AstNode* node = index->functions[id].node;
        if (!node || (node->node_type != AST_NODE_FUNC && node->node_type != AST_NODE_FUNC_EXPR))
            continue;
        TypeFunc* signature = (TypeFunc*)node->type;
        if (!signature->is_colour_poly) continue;
        for (TypeParam* param = signature->param; param; param = param->next)
            if (lambda_type_param_is_colour_poly(param))
                param->default_callback_effects = callback_default_effects(param);
    }
}

static bool bounded_body_writes_outside(AstNode* node, AstFuncNode* function) {
    NameEntry* binding = NULL;
    switch (node->node_type) {
    case AST_NODE_START:
    case AST_NODE_CRUD_STAM:
    case AST_NODE_OPEN_STAM:
    case AST_NODE_PIPE_FILE_STAM:
        return true;
    case AST_NODE_ASSIGN_STAM:
        binding = ((AstAssignStamNode*)node)->target_entry;
        break;
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM: {
        AstIdentNode* owner = ast_compound_root_ident(((AstCompoundAssignNode*)node)->object);
        binding = owner ? owner->entry : NULL;
        break;
    }
    default:
        return false;
    }
    // An inout binding writes through to its caller even if its name is local.
    return !binding || binding->is_var_param ||
        ast_scope_function(binding->scope) != function;
}

static bool colour_walk_visit(AstNode* node, void* data) {
    CallColourWalk* walk = (CallColourWalk*)data;
    if ((node->node_type == AST_NODE_ELEMENT || node->node_type == AST_NODE_OBJECT_LITERAL) &&
            !walk->functional_element) {
        // S12.1.1v3: construction stays pure even inside a procedural statement.
        CallColourWalk literal = *walk;
        literal.functional_element = true;
        literal.restricted_resources = colour_walk_scoped_effects(walk);
        literal.allowed_effects = 0;
        literal.render_entry = false;
        walk_lambda_ast(node, colour_walk_visit, &literal, true);
        return false;
    }
    if (node->node_type == AST_NODE_CONTENT && !walk->render_entry &&
            (lambda_ast_build_state(node).syntax_flags & (LSF_CONTENT_GENERATIVE | LSF_CONTENT_GENERATIVE_VIEW))) {
        // S16.7.7 grants effects to the block, not to its lexical neighbours.
        CallColourWalk block = *walk;
        block.module_is_proc = false;
        block.allowed_effects = (lambda_ast_build_state(node).syntax_flags & LSF_CONTENT_GENERATIVE_VIEW)
            ? LAMBDA_EFFECT_RENDER : LAMBDA_EFFECT_GENERATIVE;
        block.render_entry = true;
        walk_lambda_ast(node, colour_walk_visit, &block, true);
        return false;
    }
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC) {
        AstFuncNode* fn = (AstFuncNode*)node;
        CallColourWalk inner = {walk->tp, fn, false};
        inner.allowed_effects = lambda_signature_procedure_bound((TypeFunc*)fn->type);
        if (inner.allowed_effects) {
            for (AstNamedNode* param = fn->param; param;
                    param = (AstNamedNode*)param->next) {
                walk_lambda_ast(param->as, colour_walk_visit, &inner, true);
            }
        }
        walk_lambda_ast(fn->body, colour_walk_visit, &inner, true);
        return false;
    }
    if (node->node_type == AST_NODE_VIEW) {
        AstViewNode* view = (AstViewNode*)node;
        CallColourWalk body = {walk->tp, NULL, false};
        for (AstStateEntry* state = view->state; state; state = state->next_state)
            walk_lambda_ast(state->value, colour_walk_visit, &body, true);
        walk_lambda_ast(view->body, colour_walk_visit, &body, true);
        CallColourWalk handler = {walk->tp, NULL, true};
        for (AstEventHandler* event = view->handler; event; event = event->next_handler)
            walk_lambda_ast(event->body, colour_walk_visit, &handler, true);
        return false;
    }
    if (node->node_type == AST_NODE_OBJECT_TYPE) {
        for (AstNode* constraint = ((AstObjectTypeNode*)node)->constraints;
                constraint; constraint = constraint->next) {
            colour_walk_constraint(walk->tp, constraint);
        }
    }
    bool in_proc = !walk->allowed_effects && !walk->functional_element && (walk->function
        ? walk->function->node_type == AST_NODE_PROC : walk->module_is_proc);
    if (walk->allowed_effects && bounded_body_writes_outside(node, walk->function)) {
        record_semantic_error_span(walk->tp, node->source_span, ERR_PROC_IN_FN,
            "this side effect exceeds the current callable's effect bound");
        return false;
    }
    if (!in_proc) {
        if (AstNode* target = non_injected_pipe_target(node)) {
            LambdaEffectMask effects =
                known_callable_effects(lambda_type_func_signature(colour_walk_value_type(target)));
            if (effects & ~walk->allowed_effects) {
                record_semantic_error_span(walk->tp, node->source_span, ERR_PROC_IN_FN,
                    "the pipe target exceeds the current callable's effect bound");
            }
            ((AstPipeNode*)node)->pipe_effect_guard =
                1u | LAMBDA_EFFECT_GUARD_DEFAULTS | colour_walk_guard_scope(walk);
            if (!colour_walk_is_passthrough(walk, target))
                ((AstPipeNode*)node)->pipe_effect_guard |= LAMBDA_COLOUR_GUARD_CALLEE;
        }
    }
    if (node->node_type == AST_NODE_CALL_EXPR) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstNode* callee = ast_unwrap_primary(call->function);
        if (callee && callee->node_type == AST_NODE_SYS_FUNC) {
            SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
            if (info && (info->fn == SYSFUNC_APPLY1 || info->fn == SYSFUNC_APPLY2)) {
                call->template_effects = in_proc || walk->render_entry
                    ? LAMBDA_EFFECT_RENDER : walk->allowed_effects;
            }
        }
        if (!in_proc) colour_walk_call(walk, call);
    }
    return true;
}

// S12.1.1v2: a `that` constraint is `fn` context wherever it is written, a `pn`
// body included, because `is` runs it for any caller. The walk above never
// enters a type expression, so every constrained type this module resolved is
// walked from the type list, and an object type's own constraints where the
// walk meets the type.
static void colour_walk_constraint(Transpiler* tp, AstNode* constraint) {
    CallColourWalk walk = {tp, NULL, false};   // `that` is fn context everywhere
    walk_lambda_ast(constraint, colour_walk_visit, &walk, true);
}

static void colour_walk_constrained_types(Transpiler* tp) {
    for (int i = 0; tp->type_list && i < tp->type_list->length; i++) {
        Type* type = (Type*)tp->type_list->data[i];
        // an import re-registers some aliases here; its owner checked them
        if (!lambda_type_is_constrained(type) ||
                ((TypeConstrained*)type)->module != tp->script_owner) continue;
        colour_walk_constraint(tp, ((TypeConstrained*)type)->constraint);
    }
}

static bool lambda_ast_analyze_indexed_captures(Transpiler* tp, AstScript* script) {
    AstIndex* index = tp ? &tp->ast_index : NULL;
    if (!index || !script || !script->global_vars || !index->graph_published) return false;
    // Function IDs are structural preorder, so reverse order finalizes every
    // child closure before its parent imports the child's outer captures.
    for (AstFunctionId function_id = index->function_count; function_id-- > 0;) {
        AstNode* node = index->functions[function_id].node;
        if (!node || (node->node_type != AST_NODE_FUNC &&
                node->node_type != AST_NODE_FUNC_EXPR &&
                node->node_type != AST_NODE_PROC)) continue;
        if (!analyze_captures(tp, (AstFuncNode*)node, script->global_vars)) return false;
    }
    return lambda_analyze_capture_permissions(tp);
}

bool lambda_ast_finalize_script_with_functions(Transpiler* tp,
        AstScript* script, ArrayList* functions) {
    if (!tp || !script || !functions || tp->error_count != 0) return false;
    if (!lambda_ast_analyze_indexed_captures(tp, script)) return false;
    infer_callback_captures(tp, &tp->ast_index);
    infer_generative_effects(&tp->ast_index);
    if (!complete_outcome_facts(tp, script)) return false;
    // A pn member is bound by the runtime member lane so calls can lower it,
    // but S12.3.3v2/D3.1.4 forbid retaining that bound closure as a value.
    walk_lambda_ast((AstNode*)script, reject_proc_method_value, tp, true);
    if (tp->error_count != 0) return false;
    CallColourWalk colour_walk = {tp, NULL,
        script->global_vars && script->global_vars->is_proc};
    walk_lambda_ast((AstNode*)script, colour_walk_visit, &colour_walk, true);
    colour_walk_constrained_types(tp);
    if (tp->error_count != 0) return false;
    for (AstNode* item = script->child; item; item = item->next) {
        validate_top_level_enforcing_calls(tp, item);
        validate_top_level_cross_frame_binding_reads(tp, item);
    }
    for (AstFunctionId function_id = 0; function_id < tp->ast_index.function_count;
            function_id++) {
        AstNode* function_node = tp->ast_index.functions[function_id].node;
        if (!function_node || (function_node->node_type != AST_NODE_FUNC &&
                function_node->node_type != AST_NODE_FUNC_EXPR &&
                function_node->node_type != AST_NODE_PROC)) continue;
        validate_function_enforcing_calls(tp, (AstFuncNode*)function_node);
        // E231 runs here with the indexed captures of local and imported callees.
        validate_cross_frame_binding_reads(tp, (AstFuncNode*)function_node);
    }
    if (tp->error_count != 0) return false;
    // Suspend-capable procedures need their resumable state machine (D7.1.2).
    if (tp->error_count == 0) lambda_ast_decide_cow_borrows(tp, functions);
    if (tp->error_count == 0) analyze_lambda_concurrency(tp, script,
        functions);
    return tp->error_count == 0;
}

bool lambda_ast_finalize_script(Transpiler* tp, AstScript* script) {
    if (!tp || !script || tp->error_count) return false;
    // Fragment callers share one discovery walk with both late analyses.
    ArrayList* functions = arraylist_new(8);
    if (!functions) return false;
    walk_lambda_ast((AstNode*)script, collect_lambda_function, functions, true);
    bool finalized = lambda_ast_finalize_script_with_functions(tp, script, functions);
    arraylist_free(functions);
    return finalized;
}

// --- direct recursive-descent AST front end: shared state ------------------
// The syntax sink (below, after the shared constructors) allocates the
// retained nodes as the parser's productions complete; the resolve pass then
// walks the finished tree in production order and performs the semantic
// construction, so constants, type indices and diagnostics keep source order.

// What the syntax phase hands the resolve pass besides the tree.
struct LambdaSyntaxUnit {
    AstScript* root;
    size_t source_length;
    const uint32_t* line_starts;
    size_t line_count;
    size_t last_source_row;
    // top-level `fn`/`pn`, type alias and object type declarations in source
    // order: every body in the unit sees them, so they bind before the walk
    // starts (S11.4.12 for the types)
    ArrayList* predeclared;
    // subtrees the tree does not hold but whose construction still resolves,
    // and syntax diagnostics, each resolved where its host node resolves
    ArrayList* attachments;
    Arena* scratch;
};

// Scratch belongs to one parse/resolve unit, including during nested imports.
static void* syntax_scratch_alloc(LambdaSyntaxUnit* unit, size_t bytes) {
    if (!unit->scratch) {
        unit->scratch = mem_arena_create_sized(NULL, 1024, ARENA_MEDIUM_CHUNK_SIZE,
            MEM_ROLE_TEMP, "lambda.syntax");
    }
    return unit->scratch ? arena_alloc(unit->scratch, bytes) : NULL;
}

typedef enum LambdaSyntaxAttachKind : uint8_t {
    LSA_BEFORE,       // resolved before the host's children: parts it superseded
    LSA_AFTER,        // resolved after the host: clauses dropped behind it
    LSA_DIAGNOSTIC,   // a syntax error, reported after the host's children
} LambdaSyntaxAttachKind;

typedef struct LambdaSyntaxAttachment {
    AstNode* host;
    AstNode* node;
    LambdaSyntaxAttachKind kind;
    bool consumed;
    LambdaErrorCode code;
    SourceSpan span;
    const char* message;
} LambdaSyntaxAttachment;

// A host carries this bit so the walker looks attachments up only for it; no
// syntax form uses the bit for its own facts.
enum { LSF_FLAG_ATTACHED = 0x80 };

// The source order of a construct's parts where its retained node keeps them
// in separate lists: a `for` header's clauses, an object type's members.
typedef struct LambdaSyntaxPart {
    uint8_t kind;
    AstNode* node;
} LambdaSyntaxPart;

typedef struct LambdaSyntaxParts {
    uint32_t count;
    uint32_t capacity;
    LambdaSyntaxPart* items;
} LambdaSyntaxParts;

enum LambdaForPart : uint8_t {
    FOR_PART_BINDING, FOR_PART_LET, FOR_PART_WHERE, FOR_PART_GROUP,
    FOR_PART_ORDER, FOR_PART_LIMIT, FOR_PART_LIMIT_LAST, FOR_PART_OFFSET,
};

enum LambdaObjectPart : uint8_t {
    OBJECT_PART_FIELD, OBJECT_PART_METHOD, OBJECT_PART_CONSTRAINT,
    OBJECT_PART_CONTENT,
};

// Syntax-phase state: only the nodes a scope-opening production allocates
// before its body parses, so the productions inside can attach to them.
struct LambdaSyntaxSink {
    static constexpr size_t NAME_CACHE_SIZE = 256;
    Transpiler* tp;
    LambdaSyntaxUnit* unit;
    bool failed;
    HashMap* append_tails;
    String* recent_names[NAME_CACHE_SIZE];
    AstForNode* for_nodes[64];        // NULL for a `while`
    uint32_t loop_depth;
    AstFuncNode* function_nodes[64];
    uint32_t function_depth;
    AstViewNode* view_nodes[64];
    uint32_t view_depth;
    AstEventHandler* event_handlers[64];
    uint32_t event_handler_depth;
    // `open v = target { … }` (PTH68v3). PTH-O15 defers nesting, so the depth
    // never exceeds one in valid programs; the array keeps the checks uniform.
    LambdaAstDeclaratorNode* open_aliases[8];
    uint32_t open_depth;
    // object types being declared; members record into the innermost
    AstObjectTypeNode* object_nodes[64];
    uint16_t object_function_depth[64];
    uint32_t type_object_depth;
    AstObjectTypeNode* completed_object;
    LambdaAstDeclaratorNode* pending_type_alias;
    // the last CONTENT reduced: an `if` branch scope that closes right after
    // it marks it as that branch's body
    AstListNode* last_content;
    // depths that decide which `fn`/`pn` headers are top-level declarations
    uint32_t header_function_depth;
    uint32_t header_object_depth;
    uint32_t header_lexical_depth;
};

// Resolve-pass state: the scopes and flags the scope-opening productions
// establish around their bodies. The walker enters and leaves them at the
// points the parser reported them.
struct LambdaObjectResolutionState {
    AstObjectTypeNode* node;
    TypeObject* type;
    NameScope* scope;
    AstNode* field_tail;
    ShapeEntry* shape_tail;
    AstNode* method_tail;
    int byte_offset;
};

struct LexicalLookup {
    String* name;
    NameScope* scope;
    NameEntry* binding;
    size_t generation;
};

struct LambdaResolver {
    Transpiler* tp;
    LambdaSyntaxUnit* unit;
    AstScript* root;
    bool failed;
    bool jube_modules_prepared;
    bool handler_context[64];
    uint32_t handler_context_depth;
    bool that_context[64];
    uint32_t that_context_depth;
    NameScope* loop_scopes[64];
    AstForNode* for_nodes[64];
    uint32_t loop_scope_depth;
    NameScope* open_scopes[8];
    uint32_t open_scope_depth;
    NameScope* group_scopes[64];
    uint32_t group_scope_depth;
    NameScope* completed_group_scope;
    NameScope* branch_scopes[64];
    uint32_t branch_scope_depth;
    AstFuncNode* function_nodes[64];
    NameScope* function_scopes[64];
    uint32_t function_depth;
    size_t returns_seen;
    size_t raises_seen;
    size_t propagations_seen;
    size_t write_candidates_seen;
    AstViewNode* view_nodes[64];
    uint32_t view_depth;
    AstEventHandler* event_handlers[64];
    uint32_t event_handler_depth;
    uint32_t type_object_depth;
    LambdaObjectResolutionState object;
    // S11.4.12: every pre-bound alias and its pre-bound wrapper, by index, for
    // the cycle check and publication once the walk completes
    ArrayList* prebound_aliases;
    ArrayList* prebound_types;
    // each wrapper's first payload, the placeholder record
    ArrayList* prebound_placeholders;
    ArrayList* unresolved_names;
    ArrayList* failed_import_names;
    uint32_t suppress_unresolved;
    uint64_t qualified_import_prefixes;
    size_t binding_generation;
    LexicalLookup recent_lookups[64];
    // the module scope, where a top-level alias resolved early resolves
    NameScope* module_scope;
};

struct UnresolvedName {
    LambdaAstIdentNode* ident;
    bool called;
};

// Join predicates bind their new loop variable after resolving the predicate;
// defer diagnostics until those identities and call dispatch are complete.
static void resolver_note_unresolved(LambdaResolver* r, LambdaAstIdentNode* ident, bool called) {
    if (!ident || ident->node_type != AST_NODE_IDENT || ident->entry) return;
    UnresolvedName* name = (UnresolvedName*)syntax_scratch_alloc(r->unit, sizeof(UnresolvedName));
    if (!name || !arraylist_append(r->unresolved_names, name)) {
        r->tp->build_allocation_failed = true;
        return;
    }
    name->ident = ident;
    name->called = called;
}

static void resolver_reject_unresolved(LambdaResolver* r) {
    // Cross-language imports are intentionally deferred by AST prebuild; that
    // tainted template is never reused, and the execution compile resolves it.
    if (r->tp->runtime && r->tp->runtime->ast_prebuild_only &&
            r->tp->cache_cross_lang_tainted) return;
    for (int i = 0; r->unresolved_names && i < r->unresolved_names->length; i++) {
        UnresolvedName* pending = (UnresolvedName*)r->unresolved_names->data[i];
        LambdaAstIdentNode* ident = pending->ident;
        if (ident->node_type != AST_NODE_IDENT || ident->entry) continue;
        bool failed_import = false;
        for (int j = 0; r->failed_import_names && j < r->failed_import_names->length; j++) {
            if (same_name_string(ident->name, (String*)r->failed_import_names->data[j])) {
                failed_import = true;
                break;
            }
        }
        // The import diagnostic already explains why this alias is unavailable.
        if (failed_import) continue;
        record_semantic_error_span(r->tp, ident->source_span,
            pending->called ? ERR_UNDEFINED_FUNCTION : ERR_UNDEFINED_VARIABLE,
            "undefined %s '%.*s'", pending->called ? "function" : "name",
            (int)ident->name->len, ident->name->chars);
    }
}

// The resolver of the unit being resolved, for resolving a top-level alias at
// its first earlier reference (S11.4.12). An import compiles its module inside
// this one, so each resolve saves and restores it.
static thread_local LambdaResolver* active_resolver = NULL;

static void invalidate_lexical_lookup(Transpiler* tp) {
    LambdaResolver* r = active_resolver;
    if (r && r->tp == tp) r->binding_generation++;
}

static NameEntry* lookup_interned_name(Transpiler* tp, String* name) {
    if (!name) return NULL;
    LambdaResolver* r = active_resolver;
    NameScope* scope = tp->current_scope;
    if (!r || r->tp != tp) return name_scope_lookup_chain(scope, name);
    // The nearest binding wins. Scope identity and the insertion generation
    // cover shadowing, early alias resolution and nested module compilation.
    size_t key = ((uintptr_t)name >> 4) ^ ((uintptr_t)name >> 10);
    LexicalLookup& cached = r->recent_lookups[key % 64];
    if (cached.name == name && cached.scope == scope &&
            cached.generation == r->binding_generation) return cached.binding;
    NameEntry* binding = name_scope_lookup_chain(scope, name);
    cached = {name, scope, binding, r->binding_generation};
    return binding;
}

static uint64_t qualified_import_prefix_bit(StrView prefix) {
    // An ASCII prefix stays byte-identical on the pool's normalization path.
    // Unknown leading bytes leave the exact lookup enabled.
    if (!prefix.length) return UINT64_MAX;
    unsigned first = (unsigned char)prefix.str[0];
    unsigned second = prefix.length > 1 ? (unsigned char)prefix.str[1] : 0;
    unsigned third = prefix.length > 2 ? (unsigned char)prefix.str[2] : 0;
    if ((first | second | third) >= 0x80) return UINT64_MAX;
    return UINT64_C(1) << ((first * 17 + second * 7 + third) & 63);
}

#ifndef SIMPLE_SCHEMA_PARSER
static void prepare_ast_jube_modules(Transpiler* tp) {
    // Field resolution can probe the registry thousands of times in a unit.
    // Initialize its resident providers once and keep consulting the catalog.
    LambdaResolver* r = active_resolver;
    if (r && r->tp == tp && r->jube_modules_prepared) return;
    jube_register_builtin_modules();
    if (r && r->tp == tp) r->jube_modules_prepared = true;
}
#endif

static LambdaSourcePoint resolve_source_point(Transpiler* tp, uint32_t offset) {
    LambdaResolver* r = active_resolver;
    if (!r || r->tp != tp || offset > r->unit->source_length || !tp->source)
        return lambda_source_point_at(tp->source, offset);
    LambdaSyntaxUnit* unit = r->unit;
    // Resolver diagnostics and raise sites can visit spans out of order.
    // Index the source on first use and release it with the syntax scratch.
    if (!unit->line_starts) {
        const char* source = tp->source;
        size_t count = 1;
        for (size_t i = 0; i < unit->source_length; i++)
            count += source[i] == '\n';
        if (count > SIZE_MAX / sizeof(uint32_t))
            return lambda_source_point_at(source, offset);
        uint32_t* starts = (uint32_t*)syntax_scratch_alloc(unit,
            count * sizeof(uint32_t));
        if (!starts) return lambda_source_point_at(source, offset);
        starts[0] = 0;
        const char* line = source;
        const char* end = source + unit->source_length;
        for (size_t i = 1; i < count; i++) {
            line = (const char*)memchr(line, '\n', end - line) + 1;
            starts[i] = (uint32_t)(line - source);
        }
        unit->line_starts = starts;
        unit->line_count = count;
    }
    size_t low = unit->last_source_row;
    size_t high = unit->line_count;
    // Successive diagnostics and error constructors often share a source
    // line. Reuse that interval and narrow either side for out-of-order spans.
    if (offset < unit->line_starts[low]) {
        high = low;
        low = 0;
    } else if (low + 1 == high || offset < unit->line_starts[low + 1]) {
        return {(uint32_t)low, offset - unit->line_starts[low]};
    }
    while (high - low > 1) {
        size_t mid = low + (high - low) / 2;
        if (unit->line_starts[mid] <= offset) low = mid;
        else high = mid;
    }
    unit->last_source_row = low;
    return {(uint32_t)low, offset - unit->line_starts[low]};
}

static bool syntax_parts_add(LambdaSyntaxUnit* unit, LambdaSyntaxParts** parts_io,
        uint8_t kind, AstNode* node) {
    LambdaSyntaxParts* parts = *parts_io;
    if (!parts) {
        parts = (LambdaSyntaxParts*)syntax_scratch_alloc(unit, sizeof(LambdaSyntaxParts));
        if (!parts) return false;
        *parts = {};
        *parts_io = parts;
    }
    if (parts->count == parts->capacity) {
        uint32_t capacity = parts->capacity ? parts->capacity * 2 : 8;
        LambdaSyntaxPart* items = (LambdaSyntaxPart*)syntax_scratch_alloc(unit,
            sizeof(LambdaSyntaxPart) * capacity);
        if (!items) return false;
        if (parts->count) memcpy(items, parts->items, sizeof(LambdaSyntaxPart) * parts->count);
        parts->items = items;
        parts->capacity = capacity;
    }
    parts->items[parts->count++] = (LambdaSyntaxPart){kind, node};
    return true;
}

static bool syntax_attach(LambdaSyntaxSink* sink, AstNode* host,
        LambdaSyntaxAttachKind kind, AstNode* node, LambdaErrorCode code,
        SourceSpan span, const char* message) {
    if (!host) return false;
    LambdaSyntaxAttachment* attachment = (LambdaSyntaxAttachment*)syntax_scratch_alloc(
        sink->unit, sizeof(LambdaSyntaxAttachment));
    if (!attachment || !arraylist_append(sink->unit->attachments, attachment)) {
        sink->failed = true;
        return false;
    }
    *attachment = (LambdaSyntaxAttachment){host, node, kind, false, code, span, message};
    lambda_ast_build_state(host).syntax_flags |= LSF_FLAG_ATTACHED;
    return true;
}

// A production that supersedes a node carries the node's attachments along.
static void syntax_move_attachments(LambdaSyntaxSink* sink, AstNode* from,
        AstNode* to) {
    if (!from || !to || !(lambda_ast_build_state(from).syntax_flags & LSF_FLAG_ATTACHED)) return;
    ArrayList* list = sink->unit->attachments;
    for (int i = 0; i < list->length; i++) {
        LambdaSyntaxAttachment* attachment = (LambdaSyntaxAttachment*)list->data[i];
        if (attachment->host == from && !attachment->consumed) attachment->host = to;
    }
    lambda_ast_build_state(to).syntax_flags |= LSF_FLAG_ATTACHED;
}

// Declared records are immutable after their shape closes. Build their name
// index once for dynamic reads of otherwise trusted values; tiny records keep
// the cheaper chain walk and spread shapes retain source-order traversal.
static void direct_prepare_trusted_field_index(TypeMap* map, Pool* pool) {
    if (!map || !pool || !map->is_trusted_contract || map->has_spread ||
            map->length < 4 || map->field_index) return;
    FOR_EACH_MAP_FIELD(map, field) {
        if (!field->name || field->key_kind != NAME_KEY_STRING) return;
        for (ShapeEntry* earlier = typemap_first_field(map); earlier && earlier != field;
                earlier = typemap_next_field(map, earlier)) {
            // The shared hash uses NameId identity; byte-duplicate fields may
            // have distinct IDs, so keep their ordered walk authoritative.
            if (shape_field_name_equals(earlier, field->name->str,
                    field->name->length)) return;
        }
    }
    typemap_hash_build(map, pool);
}

// Closing a recursive union changes a forward field from a map pointer to
// an Item. Refresh its cached storage descriptor and any affected packed
// offsets before literals or native readers can consume the contract (D3.4.1).
static void direct_refresh_recursive_type_layout(Type* type, ArrayList* visited) {
    type = unwrap_simple_type_type(type);
    if (!type || is_global_simple_type(type)) return;
    for (int i = 0; i < visited->length; i++) {
        if (visited->data[i] == type) return;
    }
    arraylist_append(visited, type);
    if (type->type_id == LMD_TYPE_TYPE && type->kind == TYPE_KIND_BINARY) {
        TypeBinary* binary = (TypeBinary*)type;
        direct_refresh_recursive_type_layout(binary->left, visited);
        direct_refresh_recursive_type_layout(binary->right, visited);
    } else if (type->type_id == LMD_TYPE_TYPE && type->kind == TYPE_KIND_UNARY) {
        direct_refresh_recursive_type_layout(((TypeUnary*)type)->operand, visited);
    } else if ((type->type_id == LMD_TYPE_MAP && type != &TYPE_MAP) ||
            type->type_id == LMD_TYPE_ELEMENT) {
        TypeMap* map = (TypeMap*)type;
        // Every record arm reached from a named union alias is a declared
        // contract, just like a directly named record. Marking only the outer
        // union left compiler-constructed member carriers unable to certify
        // recursive admission (D4.2.5, D7.3.2-D7.3.3).
        if (type->type_id == LMD_TYPE_MAP) map->is_trusted_contract = true;
        // a declared element's content pattern can reach records whose fields
        // were laid out against the placeholder too
        TypeList* content = type->type_id == LMD_TYPE_ELEMENT ?
            ((TypeElmt*)type)->content_list : NULL;
        for (int64_t i = 0; content && content->item_is_type_pattern && i < content->length; i++) {
            if (content->item_is_type_pattern[i]) {
                direct_refresh_recursive_type_layout(content->item_patterns[i].type, visited);
            }
        }
        bool changed_width = false;
        FOR_EACH_MAP_FIELD(map, field) {
            direct_refresh_recursive_type_layout(field->type, visited);
            int old_width = shape_entry_storage_size(field);
            shape_entry_set_type(field, field->type);
            changed_width |= old_width != shape_entry_storage_size(field);
        }
        if (changed_width) {
            int64_t offset = 0;
            FOR_EACH_MAP_FIELD(map, field) {
                field->byte_offset = offset;
                offset += shape_entry_storage_size(field);
            }
            map->byte_size = offset;
        }
    }
}

// Recursive fields were built against the pre-registered placeholder map.
// Publish the completed shape through that same identity so function contracts
// and self-references cannot split into placeholder and final maps.
// `shared_definition` is set when the body is exactly another alias: its
// wrapper and type-list slot belong to that alias and are left as they are.
static void direct_adopt_pending_alias_map(Transpiler* tp, LambdaAstDeclaratorNode* alias,
        TypeType* pre_type, bool shared_definition) {
    TypeMap* pre_map = (TypeMap*)pre_type->type;
    Type* definition = alias->type;
    Type* actual = unwrap_simple_type_type(definition);
    if (type_nominal_record(actual) || lambda_type_is_union(actual) ||
            (actual && actual->type_id == LMD_TYPE_ELEMENT)) {
        // Pattern references retain pre_type, so publish the completed union
        // or element through that same wrapper rather than leaving an empty
        // map behind: `type S = <s S*>` matched its own children against `{}`.
        // a nominal alias keeps the declared descriptor, including its method
        // tail; copying only TypeMap would truncate TypeObject (S11.3.1v2).
        pre_type->type = actual;
        alias->type = (Type*)pre_type;
        ArrayList* visited = arraylist_new(8);
        direct_refresh_recursive_type_layout(actual, visited);
        arraylist_free(visited);
        return;
    }
    if (!actual || actual->type_id != LMD_TYPE_MAP || actual == &TYPE_MAP ||
            actual == (Type*)pre_map || !pre_map ||
            pre_map->type_id != LMD_TYPE_MAP) return;
    TypeMap* actual_map = (TypeMap*)actual;
    *pre_map = *actual_map;
    pre_map->struct_name = alias->name->chars;
    pre_map->is_trusted_contract = true;
    if (!shared_definition) {
        if (pre_map->type_index >= 0 && pre_map->type_index < tp->type_list->length &&
                tp->type_list->data[pre_map->type_index] == actual_map) {
            tp->type_list->data[pre_map->type_index] = pre_map;
        }
        if (definition->type_id == LMD_TYPE_TYPE) {
            ((TypeType*)definition)->type = (Type*)pre_map;
        }
    }
    alias->type = (Type*)pre_type;
}

static void direct_finalize_type_alias(Transpiler* tp, LambdaAstDeclaratorNode* alias) {
    if (!tp || !alias || !alias->type) return;
    Type* definition = alias->type;
    Type* actual = unwrap_simple_type_type(definition);
    if (actual && actual->type_id == LMD_TYPE_MAP && actual != &TYPE_MAP &&
            !type_nominal_record(actual) && alias->name) {
        // A named map contract carries its alias into runtime validators and
        // field lowering; anonymous `map` would lose both identities.
        TypeMap* map = (TypeMap*)actual;
        map->struct_name = alias->name->chars;
        map->is_trusted_contract = true;
        direct_prepare_trusted_field_index(map, tp->pool);
    }
    // S11.2.1: every literal is a type -- its value's singleton -- so a numeric
    // literal is wrapped like a string one. Only string and symbol literals
    // were, and `type T = 1` published the literal Type's address as an int
    // (LR03-30). A TypeType is already a type value (its singletons carry
    // is_literal too), so only a bare literal payload is wrapped here.
    bool literal_alias = definition->is_literal && definition->type_id != LMD_TYPE_TYPE;
    bool range_alias = lambda_type_is_range(definition);
    if (!literal_alias && !range_alias) return;

    // Named literal/range aliases are first-class type values. Keep the
    // payload under the same TypeType carrier and type-list identity; emitting
    // the raw value type makes `x is Alias` test data
    // storage rather than the alias contract (D2.2.2).
    TypeType* wrapper = (TypeType*)alloc_type(tp->pool, LMD_TYPE_TYPE,
        sizeof(TypeType));
    wrapper->type = definition;
    alias->type = (Type*)wrapper;
    arraylist_append(tp->type_list, alias->type);
}

static void direct_append_binder_name(Transpiler* tp, NameEntry* entry) {
    if (!tp || !tp->current_scope || !entry) return;
    append_scope_binding(tp, entry);
}

typedef struct DirectBinderForwardRef {
    String* name;
    bool found;
    int depth;
} DirectBinderForwardRef;

static void direct_find_forward_binder_ref(AstNode* node, AstNode* parent,
        void* opaque) {
    (void)parent;
    DirectBinderForwardRef* search = (DirectBinderForwardRef*)opaque;
    if (!node || !search || search->found || search->depth++ > 64) return;
    if (node->node_type == AST_NODE_IDENT) {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)node;
        if (!ident->entry && ident->name && search->name &&
                ident->name->len == search->name->len &&
                memcmp(ident->name->chars, search->name->chars,
                    ident->name->len) == 0) {
            search->found = true;
            return;
        }
    }
    ast_visit_core_children(node, direct_find_forward_binder_ref, search);
    search->depth--;
}

static bool direct_scope_has_forward_binder_ref(NameScope* scope, String* name) {
    if (!scope || !name) return false;
    for (NameEntry* entry = scope->first; entry; entry = entry->next) {
        if (!entry->node || entry->node->node_type != AST_NODE_PARAM) continue;
        TypeParam* parameter = lambda_type_param(entry->node->type);
        if (!parameter || !parameter->type_expr) continue;
        DirectBinderForwardRef search = {name, false, 0};
        direct_find_forward_binder_ref(parameter->type_expr, NULL, &search);
        if (search.found) return true;
    }
    return false;
}

AstNode* build_binder_type_syntax(Transpiler* tp, SourceSpan span,
        AstNode* base, StrView name) {
    AstNamedNode* site = (AstNamedNode*)alloc_ast_node_from_span(tp,
        AST_NODE_TYPE, span, sizeof(AstNamedNode));
    lambda_ast_build_state(site).syntax_form = LSF_BINDER;
    site->as = base;
    site->name = name.length ? name_pool_create_strview(tp->name_pool, name) : NULL;
    return (AstNode*)site;
}

void resolve_binder_type(Transpiler* tp, AstNode* node) {
    AstNamedNode* site = (AstNamedNode*)node;
    AstNode* base = site->as;
    String* pooled = site->name;
    // the retained node is a plain AST_NODE_TYPE; base and name were syntax
    site->as = NULL;
    site->name = NULL;
    SourceSpan span = node->source_span;
    StrView name = pooled ? (StrView){pooled->chars, (size_t)pooled->len}
        : (StrView){NULL, 0};
    // every rejection leaves the error type on the binder site
    node->type = (Type*)&LIT_TYPE_ERROR;
    Type* bound = base && base->type ? unwrap_simple_type_type(base->type) : NULL;
    if (!tp || !bound || !name.length) return;

    if (lookup_base_type_name(tp, name)) {
        record_semantic_error_span(tp, span, ERR_BINDER_COLLISION,
            "binder '%.*s' conflicts with a base type", (int)name.length, name.str);
        return;
    }

    NameEntry* prior = lookup_name_in_current_scope(tp, pooled);
    TypeBinder* canonical = NULL;
    if (prior) {
        if (!prior->is_binder || !lambda_binding_fields(prior).binder) {
            record_semantic_error_span(tp, span, ERR_BINDER_COLLISION,
                "binder '%.*s' conflicts with an existing name", (int)name.length,
                name.str);
            return;
        }
        canonical = lambda_binding_fields(prior).binder;
        if (!lambda_type_contract_semantically_compatible(canonical->bound, bound) ||
                !lambda_type_contract_semantically_compatible(bound, canonical->bound)) {
            record_semantic_error_span(tp, span, ERR_BINDER_BOUND_MISMATCH,
                "binder sites for '%.*s' must share one bound", (int)name.length,
                name.str);
            return;
        }
    }
    if (!canonical && direct_scope_has_forward_binder_ref(tp->current_scope, pooled)) {
        record_semantic_error_span(tp, span, ERR_BINDER_FORWARD_REF,
            "binder '%.*s' must be introduced before it is referenced",
            (int)name.length, name.str);
        return;
    }

    TypeBinder* binder = (TypeBinder*)alloc_type_kind(tp->pool,
        TYPE_KIND_BINDER, sizeof(TypeBinder));
    binder->bound = bound;
    binder->slot = canonical ? canonical->slot : tp->current_scope->binder_count++;
    binder->name = (Name*)pool_calloc(tp->pool, sizeof(Name));
    binder->name->name = pooled;

    if (!canonical) {
        NameEntry* entry = lambda_name_entry_alloc(tp->pool);
        entry->name = pooled;
        entry->scope = tp->current_scope;
        entry->is_binder = true;
        static_cast<LambdaNameEntry*>(entry)->binder_slot = binder->slot;
        static_cast<LambdaNameEntry*>(entry)->binder = binder;
        direct_append_binder_name(tp, entry);
    }
    node->type = (Type*)binder;
}

static Type* direct_open_binary_result_type(Transpiler* tp, AnyReason reason,
        Type* left, Type* right) {
    set_type_any(tp, reason);
    // Preserve an open operand's exclusion contract when an
    // operator's result remains `any`. Returning global `any` here lost
    // `any \\ error` and made later call boundaries invent errors.
    if (right->type_id == LMD_TYPE_ANY) return right;
    if (left->type_id == LMD_TYPE_ANY) return left;
    return &TYPE_ANY;
}

// S10.1.2v4: the mapping pipe returns an array for every sequence source, a
// list included (S2.5.7v2), and a `|:` filter takes that rule by reference
// (S10.1.6). A scalar source is one member (`5 |> ~ + 1` is 6, `5 |: p` is 5
// or null) and null has none, so only an open source leaves the result open.
static Type* pipe_collection_result_type(Transpiler* tp, Operator op,
        Type* source, Type* body) {
    TypeId source_id = source ? source->type_id : LMD_TYPE_ANY;
    if (source_id == LMD_TYPE_NULL) return &TYPE_NULL;
    if (source_id >= LMD_TYPE_BOOL && source_id <= LMD_TYPE_DTIME) {
        return op == OPERATOR_FILTER
            ? lambda_type_nullable_normalized(tp->pool, source) : body;
    }
    bool text = is_sequence_text_type_id(source_id);
    bool sequence = pipe_source_is_sequence(source_id);
    if (op == OPERATOR_FILTER) {
        // S2.5.8: a filter over text keeps that kind -- its items are the
        // source's own characters, so they always rebuild it. The canonical
        // kind, not the source type: a filtered literal is a different value.
        if (text) {
            return source_id == LMD_TYPE_STRING ? (Type*)&TYPE_STRING :
                source_id == LMD_TYPE_SYMBOL ? (Type*)&TYPE_SYMBOL : (Type*)&TYPE_BINARY;
        }
        // the survivors of any other sequence are an array, one the runtime
        // may pack (array_end), so it is typed as the generic array
        return sequence ? (Type*)&TYPE_ARRAY : set_type_any(tp, ANY_PIPE);
    }
    // S2.5.8: a mapping over text gives that kind only when every result item
    // belongs to it, and an array otherwise -- no static type decides which
    if (text || !sequence) return set_type_any(tp, ANY_PIPE);
    TypeArray* mapped = (TypeArray*)alloc_type(tp->pool, LMD_TYPE_ARRAY,
        sizeof(TypeArray));
    // a body that may yield a list splices it, opening the items
    mapped->nested = lambda_type_may_hold_list(body) ? &TYPE_ANY : body;
    mapped->type_index = -1;
    return (Type*)mapped;
}

// S10.1.5v3: a proviso answers with its left operand or null, so it is `T?`.
// An error-carrying `T` keeps its error arm, which the nullable form leaves
// alone, so the null arm is joined explicitly.
static Type* that_proviso_result_type(Transpiler* tp, Type* source) {
    if (source->type_id == LMD_TYPE_NULL) return &TYPE_NULL;
    Type* nullable = lambda_type_nullable_normalized(tp->pool, source);
    return lambda_type_accepts_null(nullable) ? nullable
        : lambda_type_union_normalized(tp->pool, nullable, &TYPE_NULL);
}

static Type* direct_binary_result_type(Transpiler* tp, Operator op,
        AstNode* left, AstNode* right) {
    Type* lt = left && left->type ? left->type : &TYPE_ANY;
    Type* rt = right && right->type ? right->type : &TYPE_ANY;
    if (op == OPERATOR_JOIN && lt->type_id == rt->type_id &&
            (lt->type_id == LMD_TYPE_STRING || lt->type_id == LMD_TYPE_SYMBOL ||
             lt->type_id == LMD_TYPE_BINARY)) {
        // S10.6.1: equal text kinds concatenate without ordinary failure.
        // Use the canonical kind, not an operand's literal singleton type.
        return lambda_canonical_type_for_id(lt->type_id);
    }
    if (op == OPERATOR_JOIN &&
            ((lt->type_id == LMD_TYPE_STRING && is_numeric_type_id(rt->type_id)) ||
             (rt->type_id == LMD_TYPE_STRING && is_numeric_type_id(lt->type_id)))) {
        // S10.6.1: concrete numbers render as text without ordinary failure.
        return &TYPE_STRING;
    }
    if (op == OPERATOR_TO) return &TYPE_RANGE;
    if (op == OPERATOR_EQ || op == OPERATOR_NE || op == OPERATOR_REF_EQ) {
        // S5.1.1v2/S5.1.2v2: null never visits container children; direct
        // error operands still propagate through the shallow proof below.
        bool deep = op != OPERATOR_REF_EQ && lt->type_id != LMD_TYPE_NULL &&
            rt->type_id != LMD_TYPE_NULL;
        if (lambda_type_comparison_may_error(lt, deep, false) ||
                lambda_type_comparison_may_error(rt, deep, false)) {
            return lambda_type_union_normalized(tp->pool, &TYPE_BOOL, &TYPE_ERROR);
        }
        return lambda_type_comparison_may_error(lt, deep, true) ||
            lambda_type_comparison_may_error(rt, deep, true)
            ? set_type_any(tp, ANY_COMPARE) : &TYPE_BOOL;
    }
    if (op == OPERATOR_IS || op == OPERATOR_SUBTYPE || op == OPERATOR_IN ||
            op == OPERATOR_AT || op == OPERATOR_OF) {
        return &TYPE_BOOL;
    }
    if (op == OPERATOR_LT || op == OPERATOR_LE || op == OPERATOR_GT ||
            op == OPERATOR_GE) {
        if (lambda_type_has_proven_error(lt) || lambda_type_has_proven_error(rt)) {
            return lambda_type_union_normalized(tp->pool, &TYPE_BOOL, &TYPE_ERROR);
        }
        // Dynamic magnitude comparisons retain an open result. Treating every
        // comparison as bool erased the Tree path's uncertainty and made a
        // later implicit fn boundary report a spurious E208 (S5.5.2).
        bool left_open = lt->type_id == LMD_TYPE_ANY || lt->type_id == LMD_TYPE_NULL;
        bool right_open = rt->type_id == LMD_TYPE_ANY || rt->type_id == LMD_TYPE_NULL;
        return !left_open && !right_open &&
            known_magnitude_comparable(lt->type_id, rt->type_id)
            ? &TYPE_BOOL : set_type_any(tp, ANY_COMPARE);
    }
    if (is_elementwise_comparison_op(op)) {
        return set_type_any(tp, ANY_COMPARE);
    }
    if (op == OPERATOR_AND) {
        return lambda_type_union_normalized(tp->pool, lt, rt);
    }
    if (op == OPERATOR_OR) {
        Type* present = lambda_type_remove_exclusions(tp->pool, lt,
            LAMBDA_TYPE_EXCLUDE_NULL);
        return lambda_type_union_normalized(tp->pool, present, rt);
    }
    if (op == OPERATOR_THAT) return that_proviso_result_type(tp, lt);
    if (op == OPERATOR_PIPE || op == OPERATOR_FILTER) {
        if (op == OPERATOR_PIPE && !has_current_item_ref(right)) return rt;
        return pipe_collection_result_type(tp, op, lt, rt);
    }
    if ((op == OPERATOR_ADD || op == OPERATOR_SUB || op == OPERATOR_MUL ||
            op == OPERATOR_DIV || op == OPERATOR_POW) &&
            (lt->type_id == LMD_TYPE_COMPLEX || rt->type_id == LMD_TYPE_COMPLEX)) {
        return &TYPE_COMPLEX;
    }
    // Power deliberately remains boxed: negative exponents and mixed numeric
    // domains are resolved by `fn_pow`, and the MIR native lane rejects an
    // inferred scalar type for this operator.
    if (op == OPERATOR_POW) return direct_open_binary_result_type(tp,
        ANY_JOIN_OP, lt, rt);
    if (op == OPERATOR_ADD || op == OPERATOR_SUB || op == OPERATOR_MUL ||
            op == OPERATOR_DIV || op == OPERATOR_IDIV || op == OPERATOR_MOD ||
            op == OPERATOR_POW) {
        LambdaNumericOpFamily family = op == OPERATOR_ADD ? LAMBDA_NUM_OP_ADD :
            op == OPERATOR_SUB ? LAMBDA_NUM_OP_SUB :
            op == OPERATOR_MUL ? LAMBDA_NUM_OP_MUL :
            op == OPERATOR_DIV ? LAMBDA_NUM_OP_TRUE_DIV :
            op == OPERATOR_IDIV ? LAMBDA_NUM_OP_IDIV : LAMBDA_NUM_OP_MOD;
        LambdaNumericDecision decision = lambda_numeric_classify(family,
            lambda_numeric_kind_from_type(lt), lambda_numeric_kind_from_type(rt));
        if (decision.valid) return lambda_numeric_type_from_kind(decision.result);
        return direct_open_binary_result_type(tp, ANY_ARITH_OPERAND, lt, rt);
    }
    return direct_open_binary_result_type(tp, ANY_JOIN_OP, lt, rt);
}

static bool direct_validate_relational_operands(Transpiler* tp,
        SourceSpan span, Operator op, AstNode* left, AstNode* right) {
    if (!is_relational_op(op)) return true;
    AstNode* left_value = ast_unwrap_primary(left);
    if (left_value && left_value->node_type == AST_NODE_BINARY &&
            is_relational_op(((LambdaAstBinaryNode*)left_value)->op)) {
        // A left-associated chain is normalized to two scalar predicates
        // below. Its temporary bool node is not an operand of the final
        // comparison, so validate after that normalization instead.
        return true;
    }
    Type* left_type = left && left->type ? lambda_type_remove_error_and_null(
        tp->pool, left->type) : NULL;
    Type* right_type = right && right->type ? lambda_type_remove_error_and_null(
        tp->pool, right->type) : NULL;
    if (!left_type || !right_type) return true;
    // Reuse the magnitude predicate instead of treating every `type` tag
    // as a container: abstract `number` is represented by that tag, and
    // conversions such as `int(value) < 0` are valid scalar comparisons.
    if (known_magnitude_comparable_type_set(left_type, right_type)) {
        return true;
    }
    record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
        "ordered comparison has no magnitude for these types; use sort() for total ordering");
    return false;
}

static AstNode* direct_promote_bare_pipe_callable(Transpiler* tp,
        AstNode* right) {
    AstNode* target = ast_unwrap_primary(right);
    if (!target || target->node_type == AST_NODE_CALL_EXPR) return NULL;
    StrView name = {0};
    bool callable = target->type && (target->type->type_id == LMD_TYPE_FUNC ||
        (target->type->type_id == LMD_TYPE_ANY &&
            (target->node_type == AST_NODE_IDENT || target->node_type == AST_NODE_MEMBER_EXPR ||
             target->node_type == AST_NODE_INDEX_EXPR)));
    if (target->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* current = ((AstSysFuncNode*)target)->fn_info;
        if (!current) return NULL;
        name = strview_from_cstr(current->name);
    } else if (target->node_type == AST_NODE_IDENT) {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)target;
        if (!ident->entry) name = strview_init(ident->name->chars, ident->name->len);
    }
    if (!callable && (!name.length || (!get_sys_func_info(&name, 1) &&
            !lookup_global_imported_sys_func(tp, &name, 1)))) return NULL;
    // S10.1.2v4/S7.7.3: bare application shares ordinary call admission and
    // outcome tracking, including user functions and erased callable values.
    int prior_pipe_inject = tp->pipe_inject_args;
    tp->pipe_inject_args = 1;
    AstNode* call = build_call_node_from_parts(tp, right->source_span,
        target, NULL, 0);
    tp->pipe_inject_args = prior_pipe_inject;
    return call;
}

static Type* direct_pipe_call_result_type(Transpiler* tp, AstNode* source,
        AstNode* right) {
    AstNode* target = ast_unwrap_primary(right);
    if (!target || target->node_type != AST_NODE_CALL_EXPR) return NULL;
    LambdaAstCallNode* call = (LambdaAstCallNode*)target;
    if (!call->pipe_inject) return NULL;
    call->pipe_receiver = source;
    AstNode* callee = ast_unwrap_primary(call->function);
    if (!callee || callee->node_type != AST_NODE_SYS_FUNC) {
        // validate the complete call once the aggregate pipe's receiver is known
        if (!lambda_ast_validate_call_arguments(tp, call, call->source_span,
                ast_linked_node_count(call->argument) + 1, source)) call->type = &TYPE_ERROR;
        return call->type;
    }
    SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
    if (!info) return NULL;

    // The piped source is call argument zero at runtime but is intentionally
    // absent from the parsed argument list. Give the registry relation that
    // virtual argument so it preserves source-dependent result contracts.
    bool may_error = sys_func_call_may_return_error(tp, info, call->argument, source);
    call->can_raise = info->can_raise || may_error;
    call->type = sys_func_call_result_type(tp, info, may_error, call->argument, source);
    // S11.4.3 (LR12-36): the piped source is the call's first operand, so a
    // rejected error it brings is the pipe's value
    call->rejected_error_flows = ast_sys_operands_error_may_reach(info, source,
        call->argument, ast_call_defect_pred, NULL);
    if (call->rejected_error_flows)
        call->type = lambda_type_union_normalized(tp->pool, call->type, &TYPE_ERROR);
    return call->type;
}

// A binary node holds its operands and operator spelling from the syntax phase.
static void resolve_binary(Transpiler* tp, LambdaAstBinaryNode* node) {
    SourceSpan span = node->source_span;
    StrView op_spelling = node->op_str;
    AstNode* left = node->left;
    AstNode* right = node->right;
    reject_procedural_block_operand(tp, left, "an operand");
    reject_procedural_block_operand(tp, right, "an operand");
    if (node->op == OPERATOR_PIPE || node->op == OPERATOR_FILTER ||
            node->op == OPERATOR_THAT) {
        node->node_type = AST_NODE_PIPE;
    }
    // S10.1.6: `|:` is single-mode. `|>` reads a body with no free `~` as
    // whole-value application, so the filter rejects that text instead of
    // reading it a second way; the test is the one the mapping pipe uses.
    if (node->op == OPERATOR_FILTER && !has_current_item_ref(right)) {
        record_semantic_error_span(tp, right ? right->source_span : span,
            ERR_FILTER_BODY_NO_CURRENT,
            "filter body must mention `~` (write `xs |: is_even(~)`, not `xs |: is_even`)");
        node->type = &TYPE_ERROR;
        return;
    }
    if (node->op == OPERATOR_PIPE && !has_current_item_ref(right)) {
        AstNode* promoted = direct_promote_bare_pipe_callable(tp, right);
        if (promoted) {
            node->right = right = promoted;
        }
        AstNode* target = ast_unwrap_primary_to_leaf(right);
        Type* target_type = target ? target->type : NULL;
        TypeId source_type = left && left->type ? left->type->type_id : LMD_TYPE_ANY;
        bool file_sink_possible = target_type && target_type->type_id == LMD_TYPE_PATH &&
            (source_type == LMD_TYPE_ANY || source_type == LMD_TYPE_VMAP);
        if (!file_sink_possible && target && target->node_type != AST_NODE_CALL_EXPR && target_type &&
                target_type->type_id != LMD_TYPE_FUNC &&
                target_type->type_id != LMD_TYPE_ANY &&
                target_type->type_id != LMD_TYPE_TYPE) {
            // S10.1.2v4: only a free `~` makes a value body a mapping.
            record_semantic_error_span(tp, target->source_span, ERR_INVALID_OPERATION,
                "pipe body without a free `~` must be callable");
            node->type = &TYPE_ERROR;
            return;
        }
    }
    if (ast_binary_is_type_set_op(node->op) && promote_type_union_expr(tp, node)) {
        return;
    }
    if (node->op == OPERATOR_OR && ast_is_explicit_type_value(left) &&
            ast_is_explicit_type_value(right)) {
        // `or` handles runtime error/null values; preserve the type-union
        // spelling check after the direct parser has already built both sides.
        record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
            "operator `or` cannot combine type values; use `|` to form a union type");
        node->type = &TYPE_ERROR;
        return;
    }
    if (node->op == OPERATOR_SUBTYPE &&
            (!ast_may_evaluate_to_type_value(left) ||
             !ast_may_evaluate_to_type_value(right))) {
        record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
            "operator `<:` requires type values");
        node->type = &TYPE_ERROR;
        return;
    }
    if (node->op == OPERATOR_SUBTYPE &&
            ((ast_explicit_type_value_contract(left) &&
              ast_explicit_type_value_contract(left)->type_id == LMD_TYPE_FUNC) ||
             (ast_explicit_type_value_contract(right) &&
              ast_explicit_type_value_contract(right)->type_id == LMD_TYPE_FUNC))) {
        record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
            "operator `<:` does not support function types until variance is specified");
        node->type = &TYPE_ERROR;
        return;
    }
    if ((node->op == OPERATOR_IDIV || node->op == OPERATOR_MOD) &&
            ast_static_numeric_literal_is_zero(tp, right)) {
        // Literal integral zero is a compile-time invalid operation, before
        // MIR lowering could obscure the source diagnostic (S3.3.4).
        record_semantic_error_span(tp, right->source_span, ERR_INVALID_OPERATION,
            "integral division or remainder by literal zero");
        node->type = &TYPE_ERROR;
        return;
    }
    // S4.1.5: `200u8 + 100u8` is a constant that leaves its lane, a compile
    // error as `256u8` is; only run-time values wrap
    if ((node->op == OPERATOR_ADD || node->op == OPERATOR_SUB ||
            node->op == OPERATOR_MUL) &&
            reject_sized_constant_overflow(tp, (AstNode*)node)) {
        node->type = &TYPE_ERROR;
        return;
    }
    if ((node->op == OPERATOR_ADD || node->op == OPERATOR_SUB ||
            node->op == OPERATOR_MUL || node->op == OPERATOR_DIV ||
            node->op == OPERATOR_POW) &&
            ((left && left->type && left->type->type_id == LMD_TYPE_COMPLEX) ||
             (right && right->type && right->type->type_id == LMD_TYPE_COMPLEX))) {
        TypeId left_type = left && left->type ? left->type->type_id : LMD_TYPE_ANY;
        TypeId right_type = right && right->type ? right->type->type_id : LMD_TYPE_ANY;
        bool left_valid = left_type == LMD_TYPE_COMPLEX ||
            is_complex_component_type(left_type);
        bool right_valid = right_type == LMD_TYPE_COMPLEX ||
            is_complex_component_type(right_type);
        if (!left_valid || !right_valid) {
            // Preserve the concrete complex arithmetic contract. Leaving this
            // pair as open any makes a typed call add
            // a spurious error arm for an expression that cannot fail here.
            record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                "operator '%.*s' is not defined for %s and %s",
                (int)op_spelling.length, op_spelling.str,
                get_type_name(left_type), get_type_name(right_type));
            node->type = &TYPE_ERROR;
            return;
        }
    }
    if (!direct_validate_relational_operands(tp, span, node->op, left, right)) {
        node->type = &TYPE_ERROR;
        return;
    }
    // The grammar parses relational chains left-associatively, but Lambda's
    // semantics are pairwise: `a < b < c` means `(a < b) and (b < c)`.
    // Preserve the shared AST shape here; otherwise the second comparison
    // consumes the first boolean and every chained comparison becomes an
    // invalid numeric operation (D2.2.2).
    AstNode* left_value = ast_unwrap_primary(left);
    if (is_relational_op(node->op) && left_value &&
            left_value->node_type == AST_NODE_BINARY &&
            is_relational_op(((LambdaAstBinaryNode*)left_value)->op)) {
        LambdaAstBinaryNode* left_cmp = (LambdaAstBinaryNode*)left_value;
        LambdaAstBinaryNode* right_cmp = (LambdaAstBinaryNode*)alloc_ast_node_from_span(tp,
            AST_NODE_BINARY,
            (SourceSpan){left_cmp->right->source_span.start_byte,
                span.end_byte}, sizeof(LambdaAstBinaryNode));
        right_cmp->left = left_cmp->right;
        right_cmp->right = right;
        right_cmp->op = node->op;
        right_cmp->op_str = op_spelling;
        right_cmp->type = direct_binary_result_type(tp, node->op,
            right_cmp->left, right_cmp->right);
        node->left = left;
        node->op = OPERATOR_AND;
        node->op_str = strview_from_cstr("and");
        node->right = (AstNode*)right_cmp;
        node->type = direct_binary_result_type(tp, OPERATOR_AND,
            node->left, node->right);
        return;
    }
    if (node->op == OPERATOR_IS && right && right->node_type == AST_NODE_PRIMARY) {
        AstPrimaryNode* primary = (AstPrimaryNode*)right;
        if (primary->type && primary->type->type_id == LMD_TYPE_FLOAT &&
                __builtin_isnan(((TypeFloat*)primary->type)->double_val)) {
            // `nan` is a value-pattern atom, not a type witness; retain the
            // dedicated runtime predicate so NaN payloads are recognized on
            // the direct path (S3.4.2).
            node->op = OPERATOR_IS_NAN;
            node->type = &TYPE_BOOL;
            return;
        }
    }
    node->type = direct_binary_result_type(tp, node->op, left, right);
    if (node->op == OPERATOR_PIPE) {
        if (Type* result = direct_pipe_call_result_type(tp, left, right)) {
            node->type = result;
        }
    }
    if (is_elementwise_comparison_op(node->op) &&
            ((left && is_array_family_type_id(left->type ? left->type->type_id : LMD_TYPE_ANY)) ||
             (right && is_array_family_type_id(right->type ? right->type->type_id : LMD_TYPE_ANY)))) {
        // Keyword comparisons over arrays produce a bool mask. Keeping the
        // scalar bool result here makes `a[a gt 0]` pass a bool to the indexer,
        // which then returns a raw pointer instead of a boxed selection.
        node->type = alloc_array_num_result_type(tp, node);
    }
    if (!node->type) node->type = &TYPE_ANY;
    return;
}

static Type* error_field_result_type(Transpiler* tp, AstNode* field, AstNodeType node_type) {
    // S7.1.1v3: computed indexing of an error is an absent read.
    if (node_type == AST_NODE_INDEX_EXPR) return &TYPE_NULL;
    // S7.4.4: metadata reads recover ordinary values; .source retains the
    // wrapped error, while an unknown member preserves the error itself.
    AstNode* key = ast_unwrap_primary(field);
    if (node_type == AST_NODE_MEMBER_EXPR && key && key->node_type == AST_NODE_IDENT) {
        String* name = ((LambdaAstIdentNode*)key)->name;
        StrView member = strview_init(name->chars, name->len);
        if (strview_equal(&member, "message")) return &TYPE_STRING;
        if (strview_equal(&member, "code")) return &TYPE_INT;
        if (strview_equal(&member, "source"))
            return lambda_type_nullable_normalized(tp->pool, &TYPE_ERROR);
        if (strview_equal(&member, "file"))
            return lambda_type_nullable_normalized(tp->pool, &TYPE_STRING);
        if (strview_equal(&member, "line") || strview_equal(&member, "column"))
            return lambda_type_nullable_normalized(tp->pool, &TYPE_INT);
    }
    return &TYPE_ERROR;
}

static Type* field_receiver_outcome_type(Transpiler* tp, Type* normal, Type* error_result) {
    // a total index read is already nullable; a duplicate null union would
    // turn deferred admission into a spurious incompatible union arm.
    if (error_result == &TYPE_NULL && lambda_type_accepts_null(normal)) return normal;
    return lambda_type_union_normalized(tp->pool, normal, error_result);
}

static Type* direct_field_result_type(Transpiler* tp, AstNode* object,
        AstNode* field, AstNodeType node_type) {
    if (!object || !object->type) return set_type_any(tp, ANY_MEMBER_SHAPE);
    Type* object_type = object->type;
    if (object_type->type_id == LMD_TYPE_ERROR)
        return error_field_result_type(tp, field, node_type);
    if (node_type == AST_NODE_INDEX_EXPR) {
        if (object_type->type_id == LMD_TYPE_ARRAY_NUM ||
                object_type->type_id == LMD_TYPE_ARRAY) {
            AstNode* object_base = ast_unwrap_primary(object);
            bool mutable_binding = object_base &&
                object_base->node_type == AST_NODE_IDENT &&
                ((LambdaAstIdentNode*)object_base)->entry &&
                (((LambdaAstIdentNode*)object_base)->entry->is_mutable ||
                 ((LambdaAstIdentNode*)object_base)->entry->type_widened);
            if (mutable_binding) return set_type_any(tp, ANY_INDEX_ELEM);
            // S8.2.4v3: only a key naming a position reads an element; a range,
            // mask, index array, type, or a key whose kind is known only at run
            // time may select a collection, and typing that as the element made
            // a surrounding map plan a native slot the array cannot fill
            // (LR07-33). Several keys step one axis each, as chained reads do,
            // so fewer keys than axes type as the row.
            Type* result = object_type;
            for (AstNode* key = field; key; key = key->next) {
                // a global simple array type is a bare Type with no `nested`
                if (!ast_index_key_is_position(key) || is_global_simple_type(result) ||
                        (result->type_id != LMD_TYPE_ARRAY_NUM &&
                         result->type_id != LMD_TYPE_ARRAY)) {
                    return set_type_any(tp, ANY_INDEX_ELEM);
                }
                result = ((TypeArray*)result)->nested;
                if (!result || result->type_id == LMD_TYPE_ANY) {
                    return set_type_any(tp, ANY_INDEX_ELEM);
                }
            }
            return lambda_type_nullable_normalized(tp->pool, result);
        }
        return set_type_any(tp, ANY_INDEX_ELEM);
    }
    if ((object_type->type_id == LMD_TYPE_MAP) &&
            !is_global_simple_type(object_type) && field &&
            field->node_type == AST_NODE_IDENT) {
        TypeMap* map = (TypeMap*)object_type;
        if (!map->struct_name || !map->shape) {
            // An inferred map literal is mutable and its field shape can
            // change after this read was built. Only named record/object
            // contracts may publish a native field lane; otherwise a later
            // map write is read back through the literal's stale slot type.
            return set_type_any(tp, ANY_MEMBER_SHAPE);
        }
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)field;
        Type* matched = NULL;
        bool optional_field = false;
        FOR_EACH_MAP_FIELD(map, entry) {
            if (entry->name && entry->name->length == ident->name->len &&
                    strncmp(entry->name->str, ident->name->chars,
                            entry->name->length) == 0) {
                // Shape entries are retained in source order; runtime lookup
                // is last-writer-wins, so the type oracle must keep scanning
                // duplicate keys instead of publishing the first contract.
                matched = unwrap_simple_type_type(entry->type);
                optional_field = entry->is_optional;
            }
        }
        if (matched) {
            if (optional_field) return lambda_type_nullable_normalized(tp->pool, matched);
            TypeId field_tid = matched->type_id;
            if (is_native_numeric_type_id(field_tid) ||
                    field_tid == LMD_TYPE_BOOL || field_tid == LMD_TYPE_STRING) {
                // A scalar member expression exposes its payload lane, not the
                // shape occurrence wrapper. Retaining `string?` here made an
                // unannotated local box raw null String* bits as a Type item,
                // collapsing S7.1.1 absence into an empty string. Match the
                // Tree path; only container fields need their shape for a
                // following member access.
                return alloc_type(tp->pool, field_tid, sizeof(Type));
            }
            if (field_tid == LMD_TYPE_MAP || field_tid == LMD_TYPE_ELEMENT) {
                return matched;
            }
        }
    }
    return set_type_any(tp, ANY_MEMBER_SHAPE);
}

enum MathConstant { MATH_CONST_NONE, MATH_CONST_MAX_INT, MATH_CONST_PI, MATH_CONST_E };

static MathConstant math_constant_kind(StrView name) {
    if (strview_equal(&name, "max_int")) return MATH_CONST_MAX_INT;
    if (strview_equal(&name, "pi")) return MATH_CONST_PI;
    if (strview_equal(&name, "e")) return MATH_CONST_E;
    return MATH_CONST_NONE;
}

// The constant a `math.` member names, or NULL when it names none.
static Type* direct_math_constant(Transpiler* tp, StrView name) {
    MathConstant kind = math_constant_kind(name);
    if (kind == MATH_CONST_NONE) return NULL;
    if (kind == MATH_CONST_MAX_INT) {
        // keep the named math constant on the same literal lane as the shared
        // literal lane; otherwise overflow checks reject INT53_MAX (D2.2.2).
        TypeInt64* constant = (TypeInt64*)alloc_type(tp->pool,
            LMD_TYPE_INT, sizeof(TypeInt64));
        constant->int64_val = INT53_MAX;
        constant->is_const = 1;
        constant->is_literal = 1;
        arraylist_append(tp->const_list, &constant->int64_val);
        constant->const_index = tp->const_list->length - 1;
        return (Type*)constant;
    }
    double value = kind == MATH_CONST_PI ? 3.14159265358979323846 : 2.71828182845904523536;
    TypeFloat* constant = (TypeFloat*)alloc_type(tp->pool,
        LMD_TYPE_FLOAT, sizeof(TypeFloat));
    constant->double_val = value;
    constant->is_const = 1;
    constant->is_literal = 1;
    arraylist_append(tp->const_list, &constant->double_val);
    constant->const_index = tp->const_list->length - 1;
    return (Type*)constant;
}

static_assert(sizeof(AstPrimaryNode) <= sizeof(LambdaAstFieldNode),
    "a member read must be able to become a constant or an import read");

// A member read that names a constant or a namespace symbol becomes a literal.
static void morph_member_to_primary(LambdaAstFieldNode* node, Type* type) {
    morph_ast_node((AstNode*)node, AST_NODE_PRIMARY, sizeof(LambdaAstFieldNode));
    node->type = type;
}

static LambdaAstFieldNode* build_field_syntax(Transpiler* tp, SourceSpan span,
        AstNodeType node_type, AstNode* object, AstNode* field) {
    LambdaAstFieldNode* node = (LambdaAstFieldNode*)alloc_syntax_node(tp, node_type, span,
        sizeof(LambdaAstFieldNode),
        node_type == AST_NODE_MEMBER_EXPR ? LSF_MEMBER : LSF_INDEX, 0);
    node->object = object;
    node->field = field;
    return node;
}

static NameEntry* lookup_qualified_member(Transpiler* tp, StrView object, String* field) {
    LambdaResolver* resolver = active_resolver;
    if (resolver && resolver->tp == tp &&
            !(resolver->qualified_import_prefixes & qualified_import_prefix_bit(object))) return NULL;
    // Qualified reads share the same bounded spelling as the original probes.
    char qualified[256];
    size_t length = str_copy(qualified, sizeof(qualified), object.str,
        strnlen(object.str, object.length));
    length = str_cat(qualified, length, sizeof(qualified), ".", 1);
    length = str_cat(qualified, length, sizeof(qualified), field->chars,
        strnlen(field->chars, field->len));
    return lookup_name(tp, {qualified, length});
}

static void resolve_field(Transpiler* tp, LambdaAstFieldNode* node) {
    SourceSpan span = node->source_span;
    if (node->node_type == AST_NODE_MEMBER_EXPR &&
            resolve_qualified_member_key(tp, &node->object, &node->field, span)) {
        node->node_type = AST_NODE_INDEX_EXPR;
    }
    AstNodeType node_type = node->node_type;
    AstNode* object = node->object;
    AstNode* field = node->field;
    if (node_type == AST_NODE_MEMBER_EXPR) {
        AstNode* object_value = ast_unwrap_primary(object);
        AstNode* field_value = ast_unwrap_primary(field);
        const char* qualified_module = NULL;
        StrView qualified_member = {0};
        StrView qualified_path = source_span_text(tp, span);
        if (resolve_builtin_module_member(qualified_path, &qualified_module, &qualified_member)) {
            if (strcmp(qualified_module, "math") == 0) {
                Type* constant = direct_math_constant(tp, qualified_member);
                if (constant) {
                    morph_member_to_primary(node, constant);
                    return;
                }
            }
            bool shadowed = object_value && object_value->node_type == AST_NODE_IDENT &&
                lookup_name(tp, source_span_text(tp, object_value->source_span));
            SysFuncInfo* value = shadowed ? NULL : lookup_builtin_module_member(qualified_module, &qualified_member, -1);
            if (value) {
                static_assert(sizeof(AstSysFuncNode) <= sizeof(LambdaAstFieldNode), "a field can become a builtin value");
                resolve_sys_func_value(tp, (AstNode*)node, sizeof(LambdaAstFieldNode), value);
                return;
            }
        }
        if (object_value && field_value &&
                field_value->node_type == AST_NODE_IDENT) {
            LambdaAstIdentNode* field_ident = (LambdaAstIdentNode*)field_value;
            StrView object_name = source_span_text(tp, object_value->source_span);
            NameEntry* imported = lookup_qualified_member(tp, object_name, field_ident->name);
            if (imported && imported->import && imported->node) {
                // An import alias may share a system-function spelling (for
                // example `stack`). Resolve its qualified export before the
                // bare spelling can become a callable value (D5.6.1).
                static_assert(sizeof(LambdaAstIdentNode) <= sizeof(LambdaAstFieldNode),
                    "a qualified read must fit its resolved binding in place");
                morph_ast_node(node, AST_NODE_IDENT, sizeof(LambdaAstFieldNode));
                LambdaAstIdentNode* resolved = (LambdaAstIdentNode*)(AstNode*)node;
                resolved->name = imported->name;
                resolved->entry = imported;
                resolved->type = imported->node->type ? imported->node->type : &TYPE_ANY;
                return;
            }
        }
        if (object_value && object_value->node_type == AST_NODE_IDENT &&
                field_value && field_value->node_type == AST_NODE_IDENT) {
            LambdaAstIdentNode* object_ident = (LambdaAstIdentNode*)object_value;
            LambdaAstIdentNode* field_ident = (LambdaAstIdentNode*)field_value;
            StrView module_name = strview_init(object_ident->name->chars,
                object_ident->name->len);
            NamespaceEntry* ns_entry = lookup_namespace(tp, object_ident->name);
            if (ns_entry) {
                // A namespace prefix in expression position denotes a
                // qualified symbol, not an unresolved variable member.
                morph_member_to_primary(node, namespace_symbol_type(tp,
                    ns_entry->target, field_ident->name));
                return;
            }
            const char* module = resolve_imported_module(tp, &module_name);
            if (module && strcmp(module, "math") == 0) {
                StrView constant_name = strview_init(field_ident->name->chars,
                    field_ident->name->len);
                Type* constant = direct_math_constant(tp, constant_name);
                if (constant) {
                    morph_member_to_primary(node, constant);
                    return;
                }
            }
            if (module && !lookup_name(tp, module_name)) {
                StrView member_name = {field_ident->name->chars, field_ident->name->len};
                SysFuncInfo* value = lookup_builtin_module_member(module, &member_name, -1);
                if (value) {
                    resolve_sys_func_value(tp, (AstNode*)node, sizeof(LambdaAstFieldNode), value);
                    return;
                }
            }
        }
    }
    node->computed = node_type == AST_NODE_INDEX_EXPR;
    node->is_proc_method_reference = false;
    if (node_type == AST_NODE_MEMBER_EXPR) {
        AstNode* receiver = ast_unwrap_primary(object);
        AstNode* method_name = ast_unwrap_primary(field);
        if (receiver && receiver->type && method_name &&
                method_name->node_type == AST_NODE_IDENT) {
            LambdaAstIdentNode* ident = (LambdaAstIdentNode*)method_name;
            StrView name = strview_init(ident->name->chars, ident->name->len);
            Type* receiver_type = unwrap_simple_type_type(
                lambda_type_remove_error(tp->pool, receiver->type));
            TypeMethod* method = direct_lookup_object_method(receiver_type, name, NULL);
            node->is_proc_method_reference = method && method->is_proc;
        }
    }
    // a read through a key typed only at run time may select a collection, so
    // it must not claim the declared element contract (S8.2.4v3, LR07-33)
    bool declared_path = node_type == AST_NODE_MEMBER_EXPR ||
        (node_type == AST_NODE_INDEX_EXPR && (!object || !object->type ||
            object->type->type_id == LMD_TYPE_MAP || ast_index_key_is_position(field)));
    Type* error_result = ordinary_outcome_has_error(tp, object)
        ? error_field_result_type(tp, field, node_type) : NULL;
    if (declared_path) {
        bool optional_field = false;
        Type* declared = declared_compound_destination_type(tp,
            (AstNode*)node, NULL, &optional_field);
        if (declared) {
            // Preserve the full path contract and carry only actual absence:
            // indexing or a nullable receiver contributes null (S7.1.1v3).
            bool nullable = optional_field || node_type == AST_NODE_INDEX_EXPR ||
                (object && object->type && lambda_type_accepts_null(object->type));
            node->type = nullable ? lambda_type_nullable_normalized(tp->pool, declared)
                : declared;
            node->type = field_receiver_outcome_type(tp, node->type, error_result);
            return;
        }
    }
    node->type = field_receiver_outcome_type(tp,
        direct_field_result_type(tp, object, field, node_type), error_result);
}

static AstNode* build_query_syntax(Transpiler* tp, SourceSpan span,
        AstNode* object, AstNode* query, bool direct) {
    AstQueryNode* node = (AstQueryNode*)alloc_syntax_node(tp,
        AST_NODE_QUERY_EXPR, span, sizeof(AstQueryNode), LSF_QUERY, 0);
    node->object = object;
    node->query = query;
    node->direct = direct;
    return (AstNode*)node;
}

// S12.1.4/S12.3.4: `call` is effect-polymorphic, so it has two registry rows —
// one per colour — and the `(name, arg_count)` lookup cannot tell them apart
// (the LR09-1 hazard). Resolve the tie here, where the enclosing colour is
// known: the ENCLOSING context fixes the error convention (fn returns, pn
// raises), while the TARGET's colour is what S12.1.4 checks.
static SysFuncInfo* resolve_effect_polymorphic_row(Transpiler* tp,
        SysFuncInfo* info) {
    if (!info || (info->fn != SYSFUNC_CALL && info->fn != SYSPROC_CALL)) return info;
    bool enclosing_proc = tp->current_scope && tp->current_scope->is_proc;
    bool already_selected = enclosing_proc
        ? info->fn == SYSPROC_CALL : info->fn == SYSFUNC_CALL;
    if (already_selected) return info;
    SysFunc desired = enclosing_proc ? SYSPROC_CALL : SYSFUNC_CALL;
    for (int i = 0; i < sys_func_def_count; i++) {
        if (sys_func_defs[i].fn == desired) return &sys_func_defs[i];
    }
    return info;
}

static AstNode* direct_sys_function(Transpiler* tp, SourceSpan span,
        SysFuncInfo* info, AstNode* callee_storage = NULL) {
    info = resolve_effect_polymorphic_row(tp, info);
    if (callee_storage) morph_ast_node(callee_storage, AST_NODE_SYS_FUNC, sizeof(LambdaAstIdentNode));
    AstSysFuncNode* node = (AstSysFuncNode*)(callee_storage ? callee_storage
        : alloc_ast_node_from_span(tp, AST_NODE_SYS_FUNC, span, sizeof(AstSysFuncNode)));
    node->fn_info = info;
    if (info->fn == SYSFUNC_ERROR || info->fn == SYSFUNC_ERROR2) {
        // S7.4.4: a constructed error carries its source location (LR10-10)
        LambdaSourcePoint site = resolve_source_point(tp, span.start_byte);
        node->site_line = site.row + 1;
        node->site_column = site.column + 1;
    }
    // A resolved call callee carries its return-typed node. A
    // standalone sysfunc value uses the separate callable-signature builder.
    // The transpiler relies on this distinction when boxing native results at
    // handler and collection boundaries (D2.2.2).
    node->type = info->return_type;
    return (AstNode*)node;
}

static void direct_validate_mutable_compound(Transpiler* tp,
        SourceSpan span, AstNode* object);

static_assert(sizeof(AstStartNode) <= sizeof(LambdaAstCallNode),
    "a call must be able to become the `start` launch it resolves to");

// `start(...)` resolves to the task launch: the call node becomes it in place,
// and a fresh inner call carries the launched procedure and its arguments.
static void direct_start_node(Transpiler* tp, LambdaAstCallNode* source_call,
        int arg_count) {
    SourceSpan span = source_call->source_span;
    AstNode* target = source_call->argument;
    morph_ast_node((AstNode*)source_call, AST_NODE_START, sizeof(LambdaAstCallNode));
    AstStartNode* start = (AstStartNode*)source_call;
    start->owner_scope = tp->current_scope;
    start->mode = START_MODE_TASK;
    start->type = set_type_any(tp, ANY_LEGACY_UNCLASSIFIED);
    if (!tp->current_scope || !tp->current_scope->is_proc) {
        // Task creation participates in procedure return/join flow, so a
        // direct call must retain the same scope firewall.
        record_semantic_error_span(tp, span, ERR_PROC_IN_FN,
            "`start` is only allowed inside a procedure (pn)");
        start->type = &TYPE_ERROR;
    }
    if (arg_count < 1 || arg_count > 3) {
        record_semantic_error_span(tp, span, ERR_ARGUMENT_COUNT_MISMATCH,
            "`start` expects 1 to 3 arguments, got %d", arg_count);
        start->type = &TYPE_ERROR;
        return;
    }
    AstNode* args = target ? target->next : NULL;
    AstNode* options = args ? args->next : NULL;
    if (start_has_named_arguments(target)) {
        record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
            "`start` uses positional arguments: start(pn, args, options)");
        start->type = &TYPE_ERROR;
        return;
    }
    if (target) target->next = NULL;
    if (args) args->next = NULL;
    if (options) options->next = NULL;
    TypeFunc* fn_type = target ? lambda_type_func_signature(target->type) : NULL;
    LambdaAstCallNode* target_call = (LambdaAstCallNode*)alloc_ast_node_from_span(tp,
        AST_NODE_CALL_EXPR, span, sizeof(LambdaAstCallNode));
    target_call->function = target;
    for (AstNode* a = args; a; a = a->next) {
        reject_procedural_block_operand(tp, a, "a call argument");
    }
    target_call->argument = args;
    target_call->type = fn_type ? function_call_result_type(tp, fn_type) : &TYPE_ERROR;
    target_call->can_raise = fn_type && fn_type->can_raise;
    start->call = target_call;
    validate_start_parts(tp, start, span, target, args, options, target_call);
}

// S12.3.3: a user-defined field or method on the receiver shadows a
// method-eligible builtin of the same name. `out_has_user_member` reports any
// match, field or method, so the caller can suppress the builtin even when the
// match is a plain field — a field carries no TypeMethod to return, and
// returning NULL alone would let the builtin capture the call.
static TypeMethod* direct_lookup_object_method(Type* receiver_type,
        StrView name, bool* out_has_user_member) {
    if (out_has_user_member) *out_has_user_member = false;
    if (!receiver_type || !is_map_family_type_id(receiver_type->type_id)) return NULL;
    // D3.1.1 phase 2: a receiver has methods iff its shape carries a nominal
    // record; the structural kind no longer distinguishes it.
    if (!type_nominal_record(receiver_type)) {
        // maps, vmaps, and elements carry shape entries but no method table.
        if (!out_has_user_member || is_global_simple_type(receiver_type)) return NULL;
        FOR_EACH_MAP_FIELD((TypeMap*)receiver_type, field) {
            if (field->name && field->name->length == name.length &&
                    strncmp(field->name->str, name.str, name.length) == 0) {
                *out_has_user_member = true;
                break;
            }
        }
        return NULL;
    }
    TypeObject* object_type = (TypeObject*)receiver_type;
    for (TypeObject* owner = object_type; owner; owner = owner->base) {
        FOR_EACH_MAP_FIELD(owner, field) {
            if (field->name && field->name->length == name.length &&
                    strncmp(field->name->str, name.str, name.length) == 0) {
                // fields shadow methods.
                if (out_has_user_member) *out_has_user_member = true;
                return NULL;
            }
        }
        for (TypeMethod* method = owner->methods; method; method = method->next) {
            if (method->name && method->name->length == name.length &&
                    strncmp(method->name->str, name.str, name.length) == 0) {
                if (out_has_user_member) *out_has_user_member = true;
                return method;
            }
        }
    }
    return NULL;
}

enum { LSF_CALL_PIPE_INJECT = 1u << 0 };

// LSF_CALL: aux holds the written argument count; a pipe right-hand side
// that receives the piped value as its first argument sets PIPE_INJECT.
static LambdaAstCallNode* build_call_syntax(Transpiler* tp, SourceSpan span,
        AstNode* function, AstNode* arguments, int arg_count, bool pipe_inject) {
    LambdaAstCallNode* call = (LambdaAstCallNode*)alloc_syntax_node(tp, AST_NODE_CALL_EXPR,
        span, sizeof(LambdaAstCallNode), LSF_CALL, 0);
    ast_init_call(call, function, arguments);
    lambda_ast_build_state(call).syntax_aux = (uint16_t)arg_count;
    if (pipe_inject) lambda_ast_build_state(call).syntax_flags |= LSF_CALL_PIPE_INJECT;
    return call;
}

// Resolves a call under the caller's pipe-injection state.
// S10.1.1v2: `unique(a, b, ...)` and `intersect(a, b, ...)` take any number of
// operands, but their registry rows stop at four. Both fold in first-operand
// order -- `unique(a, b, c, d, e)` is `unique(unique(a, b, c, d), e)`, and so
// for `intersect` -- so a longer call nests its first four operands into one
// call until four remain. Returns the call's operand count after the fold.
static int fold_set_function_operands(Transpiler* tp, LambdaAstCallNode* call,
        StrView* name, int arg_count) {
    if (arg_count <= 4 || tp->pipe_inject_args > 0 ||
            !(strview_equal(name, "unique") || strview_equal(name, "intersect"))) {
        return arg_count;
    }
    SysFuncInfo* four = get_sys_func_info(name, 4);
    if (!four) return arg_count;
    while (arg_count > 4) {
        AstNode* first = call->argument;
        AstNode* fourth = first->next->next->next;
        AstNode* rest = fourth->next;
        fourth->next = NULL;
        AstNode* inner = build_call_node_from_parts(tp, call->source_span,
            direct_sys_function(tp, call->source_span, four), first, 4);
        inner->next = rest;
        call->argument = inner;
        arg_count -= 3;
    }
    lambda_ast_build_state(call).syntax_aux = arg_count;
    return arg_count;
}

// LR07-19: a statically resolved object method binds named arguments by name,
// as a direct call does; S12.3.2 rejects names only on a dynamic callee. The
// method is called through its bound member with a positional list, so the
// arguments are put in parameter order here, before either tier sees them. An
// optional parameter the names skip takes its default, or null, as on a direct
// call: its position holds a placeholder (ast_is_omitted_argument) that both
// tiers pass as the absent-argument marker. A skipped required parameter is a
// compile error, as on a direct call; an unknown or repeated name leaves the
// call as written.
static int order_method_named_arguments(Transpiler* tp, LambdaAstCallNode* call,
        TypeMethod* method, int arg_count) {
    AstFuncNode* definition = method ? (AstFuncNode*)method->ast_def : NULL;
    if (!definition || !ast_call_has_named_args(call) ||
            arg_count > LAMBDA_MAX_FUNCTION_ARGS ||
            ast_linked_node_count(call->argument) != arg_count) return arg_count;
    if (!validate_duplicate_call_arguments(tp, call, definition)) return arg_count;
    AstNode* resolved[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    ast_resolve_call_args(call->argument, definition, arg_count, resolved);
    int bound = 0;
    int last = -1;
    for (int i = 0; i < LAMBDA_MAX_FUNCTION_ARGS; i++) {
        if (resolved[i]) { bound++; last = i; }
    }
    if (bound != arg_count) return arg_count;
    AstNamedNode* param = definition->param;
    for (int i = 0; i <= last; i++, param = param ? (AstNamedNode*)param->next : NULL) {
        if (resolved[i]) continue;
        TypeParam* parameter = param ? (TypeParam*)param->type : NULL;
        if (!parameter) return arg_count;
        if (!parameter->is_optional) {
            report_missing_named_parameter(tp, call, call->source_span, param);
            return arg_count;
        }
    }
    for (int i = 0; i <= last; i++) {
        if (resolved[i]) continue;
        AstPrimaryNode* placeholder = (AstPrimaryNode*)alloc_ast_node_from_span(
            tp, AST_NODE_PRIMARY, call->source_span, sizeof(AstPrimaryNode));
        placeholder->type = &LIT_NULL;
        placeholder->literal_value_kind = AST_PRIMARY_OMITTED_ARGUMENT;
        resolved[i] = (AstNode*)placeholder;
    }
    for (int i = 0; i <= last; i++) {
        resolved[i]->next = i < last ? resolved[i + 1] : NULL;
    }
    call->argument = resolved[0];
    lambda_ast_build_state(call).syntax_aux = (uint16_t)(last + 1);
    return last + 1;
}

// A known builtin with no matching registry row is an arity error, not a
// dynamic call of its lexical name (S12.3.4 / S12.3.6).
static void reject_system_arity(Transpiler* tp, SourceSpan span,
        StrView name, int argument_count, bool known_name = false) {
    if (name.length && (known_name || is_sys_func_name(name.str, (int)name.length))) {
        record_semantic_error_span(tp, span, ERR_ARGUMENT_COUNT_MISMATCH,
            "system function '%.*s' does not accept %d arguments",
            (int)name.length, name.str, argument_count);
    }
}

static void resolve_call_dispatch(Transpiler* tp, LambdaAstCallNode* call, bool bare_name_storage) {
    SourceSpan span = call->source_span;
    AstNode* function = call->function;
    AstNode* arguments = call->argument;
    int arg_count = lambda_ast_build_state(call).syntax_aux;
    for (AstNode* a = arguments; a; a = a->next) {
        reject_procedural_block_operand(tp, a, "a call argument");
    }
    (void)validate_lambda_argument_limit(tp, span, arg_count, "call argument");
    StrView name = {0};
    SysFuncInfo* info = NULL;
    bool method_call = false;
    bool user_method_found = false;
    bool user_method_is_proc = false;
    TypeMethod* resolved_user_method = NULL;
    AstNode* user_method_receiver = NULL;
    StrView user_method_name = {0};
    int lookup_arg_count = arg_count + tp->pipe_inject_args;
    AstNode* effective = ast_unwrap_primary(function);
    if (effective && effective->node_type == AST_NODE_MEMBER_EXPR) {
        LambdaAstFieldNode* member = (LambdaAstFieldNode*)effective;
        AstNode* object = ast_unwrap_primary(member->object);
        AstNode* field = ast_unwrap_primary(member->field);
        StrView qualified_path = source_span_text(tp, effective->source_span);
        const char* qualified_module = NULL;
        StrView qualified_member = {0};
        if (resolve_builtin_module_member(qualified_path, &qualified_module,
                &qualified_member)) {
            if (strcmp(qualified_module, "sys") == 0) {
                arg_count = fold_set_function_operands(tp, call,
                    &qualified_member, arg_count);
                arguments = call->argument;
                lookup_arg_count = arg_count + tp->pipe_inject_args;
            }
            bool known_name = false;
            info = lookup_builtin_module_member(qualified_module,
                &qualified_member, lookup_arg_count, &known_name);
            if (!info && known_name) {
                reject_system_arity(tp, span, qualified_path, lookup_arg_count, true);
                call->type = &TYPE_ERROR;
                return;
            }
            if (info) {
                // lambda.sys.* is the reserved escape from a shadow; math/io
                // use the same module rows as their bare aliases (S17.2.1).
                call->function = direct_sys_function(tp,
                    effective->source_span, info);
            }
        }
        if (object && object->node_type == AST_NODE_IDENT &&
                field && field->node_type == AST_NODE_IDENT) {
            StrView module_name = strview_init(
                ((LambdaAstIdentNode*)object)->name->chars,
                ((LambdaAstIdentNode*)object)->name->len);
            StrView field_name = strview_init(
                ((LambdaAstIdentNode*)field)->name->chars,
                ((LambdaAstIdentNode*)field)->name->len);
            const char* module = resolve_imported_module(tp, &module_name);
            if (!info && module) {
                char qualified[128];
                snprintf(qualified, sizeof(qualified), "%s_%.*s", module,
                    (int)field_name.length, field_name.str);
                StrView qualified_name = strview_from_cstr(qualified);
                info = get_sys_func_info(&qualified_name, lookup_arg_count);
                if (!info) reject_system_arity(tp, span, qualified_name, lookup_arg_count);
                if (info) call->function = direct_sys_function(tp,
                    effective->source_span, info);
            } else {
                NameEntry* entry = lookup_qualified_member(tp, module_name,
                    ((LambdaAstIdentNode*)field)->name);
                if (entry && entry->node) {
                    call->function = entry->node;
                    effective = entry->node;
                }
                // otherwise fall through to the shared receiver-aware lookup
                // below. Resolving a method-only builtin here skipped the
                // user-member check and let `sum`/`avg` shadow an identically
                // named object method, violating S12.3.3.
            }
        }
        if (!info && field && field->node_type == AST_NODE_IDENT) {
            // Method receivers are not limited to identifiers: literals,
            // arrays, and chained calls must use the same receiver-aware
            // registry lookup as `x.method()`.
            AstNode* receiver = object ? object : member->object;
            StrView field_name = strview_init(((LambdaAstIdentNode*)field)->name->chars,
                ((LambdaAstIdentNode*)field)->name->len);
            // S7.5.4/S12.3.3v2: resolve against the successful receiver
            // domain while passing its complete outcome to the selected call.
            Type* receiver_type = receiver && receiver->type
                ? unwrap_simple_type_type(lambda_type_remove_error(tp->pool, receiver->type)) : NULL;
            TypeId object_type = receiver_type ? receiver_type->type_id : LMD_TYPE_ANY;
            bool receiver_has_member = false;
            TypeMethod* user_method = direct_lookup_object_method(receiver_type,
                field_name, &receiver_has_member);
            if (user_method) {
                user_method_found = true;
                resolved_user_method = user_method;
                user_method_is_proc = user_method->is_proc;
                user_method_receiver = receiver;
                user_method_name = field_name;
                // This member is consumed as a call callee. Keep the mark on
                // every other pn member so final validation can reject values.
                if (user_method_is_proc) member->is_proc_method_reference = false;
            } else if (!receiver_has_member) {
                info = get_sys_func_for_method(&field_name, arg_count, object_type);
                if (info) {
                    method_call = true;
                    if (receiver) {
                        receiver->next = arguments;
                        call->argument = receiver;
                    }
                }
            }
        }
    }
    if (effective && effective->node_type == AST_NODE_SYS_FUNC) {
        info = ((AstSysFuncNode*)effective)->fn_info;
        if (info) {
            // The name resolver already found the only registry row for a
            // deferred bare callee. Reuse it when the call admits its arity.
            bool unique = bare_name_storage && !effective->type;
            if (!unique || (info->arg_count != lookup_arg_count && info->arg_count != -1)) {
                name = strview_from_cstr(info->name);
                info = unique ? NULL : get_sys_func_info(&name, lookup_arg_count);
                if (!info) info = lookup_global_imported_sys_func(tp, &name,
                    lookup_arg_count);
                if (!info) {
                    reject_system_arity(tp, span, name, lookup_arg_count, unique);
                    call->type = &TYPE_ERROR;
                    return;
                }
            }
        }
    } else if (effective && effective->node_type == AST_NODE_IDENT) {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)effective;
        name = (StrView){ident->name->chars, ident->name->len};
        // S12.3.7: ANY module binding shadows the sys func, not just a
        // callable one. Testing for FUNC/PROC alone let `let sum = 5` fall
        // through to the builtin, so `sum([1,2])` silently returned 3
        // instead of the not-callable error the binding demands.
        bool user_function = ident->entry && ident->entry->node;
        if (!user_function) {
            arg_count = fold_set_function_operands(tp, call, &name, arg_count);
            arguments = call->argument;
            lookup_arg_count = arg_count + tp->pipe_inject_args;
            info = get_sys_func_info(&name, lookup_arg_count);
        }
        if (!info && !user_function) {
            // Qualified imports are resolved above; bare calls need the same
            // module-prefix fallback (`sqrt` -> `math_sqrt`).
            info = lookup_global_imported_sys_func(tp, &name, lookup_arg_count);
        }
        if (!info && !user_function) {
            info = lookup_complex_math_builtin(&name, lookup_arg_count);
            if (!info) reject_system_arity(tp, span, name, lookup_arg_count);
        }
    } else if (effective && effective->node_type == AST_NODE_TYPE) {
        // The lexer classifies built-in spellings such as `string` and `map`
        // as base types before postfix parsing. In expression position a
        // following call is still the ordinary conversion/constructor builtin;
        // resolve it by the same name and arity path as an identifier call.
        name = source_span_text(tp, effective->source_span);
        NameEntry* entry = lookup_name(tp, name);
        bool user_function = entry && entry->node &&
            (entry->node->node_type == AST_NODE_FUNC ||
             entry->node->node_type == AST_NODE_PROC);
        if (user_function) {
            call->function = build_identifier_from_span(tp, effective->source_span);
            effective = ast_unwrap_primary(call->function);
        } else {
            info = get_sys_func_info(&name, lookup_arg_count);
            if (!info) info = lookup_global_imported_sys_func(tp, &name,
                lookup_arg_count);
            if (!info) info = lookup_complex_math_builtin(&name,
                lookup_arg_count);
            if (!info) reject_system_arity(tp, span, name, lookup_arg_count);
        }
    }
    // user callees share the same injected parameter position as system callees
    call->pipe_inject = tp->pipe_inject_args > 0 && !method_call;
    if (info && info->fn == SYSPROC_START) {
        direct_start_node(tp, call, arg_count);
        return;
    }
    if (info) {
        // MIR pipe lowering dispatches directly on the selected builtin row.
        call->function = direct_sys_function(tp, function->source_span, info,
            bare_name_storage ? function : NULL);
        if (info->fn == SYSPROC_PUSH || info->fn == SYSPROC_SPLICE) {
            // Mutation builtins write through their first argument just like
            // compound assignment; apply the same immutable-root rule before
            // lowering can select the raw in-place helper (S9.1.1, S9.1.6).
            direct_validate_mutable_compound(tp, span, call->argument);
            // A typed-array place copy needs the same snapshot/RMW analysis
            // as a user `var` call; admission may now be an identity.
            direct_note_place_copy_var_borrow(tp, span, call->argument);
        }
        if (info->var_mask) validate_native_var_arguments(tp, span, call, info);
        bool written_may_error = sys_func_call_may_return_error(tp, info, call->argument, NULL);
        call->can_raise = info->can_raise || (call->pipe_receiver
            ? sys_func_call_may_return_error(tp, info, call->argument, call->pipe_receiver)
            : written_may_error);
        direct_check_literal_options(tp, info, call->argument,
            call->pipe_inject ? tp->pipe_inject_args : 0);
        call->type = sys_func_call_result_type(tp, info, written_may_error, call->argument, NULL);
        call->rejected_error_flows = ast_sys_operands_error_may_reach(info, NULL,
            call->argument, ast_call_defect_pred, NULL);
        Type* bitwise_type = infer_bitwise_call_type(info->fn,
            call->argument, call->argument ? call->argument->next : NULL);
        if (bitwise_type) {
            call->type = bitwise_type;
            if (info->fn == SYSFUNC_USHR) {
                int64_t count;
                // a dynamic/negative count can return error; dropping that arm
                // let inferred u64 returns decode ItemError as zero (S7.8.1).
                if (!ast_constant_integer_value(tp, call->argument->next, &count) || count < 0)
                    call->type = lambda_type_union_normalized(tp->pool, bitwise_type, &TYPE_ERROR);
            }
        }
        // S7.7.3/S11.4.3: a rejected operand is this call's outcome, even
        // when the builtin's successful result has a native scalar lane.
        if (call->rejected_error_flows)
            call->type = lambda_type_union_normalized(tp->pool, call->type, &TYPE_ERROR);
    } else if (TypeFunc* type = effective
            ? lambda_type_func_signature(effective->type) : NULL) {
        // a `function`-typed callee has no signature; it is typed like any
        // other dynamic callee below (S11.1.5)
        call->can_raise = type->can_raise || type->may_return_error;
        call->type = function_call_result_type(tp, type);
    } else {
        // Sized/base type calls (`i32(value)`, `u8(value)`) have no registry
        // function; preserve their target type for the MIR coercion lane
        // instead of lowering them as dynamic calls (D2.2.2).
        Type* target_type = ast_called_type_target(call->function);
        bool unresolved_system_spelling = effective &&
            effective->node_type == AST_NODE_TYPE && name.length &&
            is_sys_func_name(name.str, (int)name.length);
        // `error` is both a type spelling and a constructor name (S7.4.4).
        // If no arity-compatible system entry was found, keep the call
        // dynamic; treating the lexical TYPE token as a value
        // constructor here incorrectly turns an unresolved named call into a
        // proven error return and rejects its enclosing fn with E208.
        if (unresolved_system_spelling) {
            call->type = set_type_any(tp, ANY_CALL_RESULT);
        } else {
            call->type = target_type ? target_type :
                set_type_any(tp, ANY_CALL_RESULT);
        }
    }
    if (!info && arg_count == 1) {
        // Only unresolved calls can denote a type conversion. Builtins such
        // as type() use the shared TYPE_TYPE marker, not a TypeType payload.
        Type* conversion_target = ast_called_type_target(call->function);
        if (conversion_target && (conversion_target->type_id == LMD_TYPE_NUM_SIZED ||
                conversion_target->type_id == LMD_TYPE_UINT64)) {
            Type* source = call->argument ? call->argument->type : NULL;
            bool may_error = !source || lambda_type_accepts_error(source);
            if (conversion_target->type_id == LMD_TYPE_NUM_SIZED) {
                NumSizedType kind = type_num_sized_kind(conversion_target);
                if (kind == NUM_FLOAT16 || kind == NUM_FLOAT32)
                    may_error |= !source || !sys_conversion_has_error_free_numeric_input(source);
            }
            if (may_error) call->type = lambda_type_union_normalized(tp->pool,
                conversion_target, &TYPE_ERROR);
        }
        if (conversion_target && conversion_target->type_id == LMD_TYPE_NUM_SIZED) {
            NumSizedType num_type = type_num_sized_kind(conversion_target);
            int64_t const_value = 0;
            if (num_type != NUM_FLOAT16 && num_type != NUM_FLOAT32 &&
                    ast_constant_integer_value(tp, call->argument, &const_value) &&
                    !constant_fits_sized_integer(num_type, const_value)) {
                // Constant sized conversions reject overflow before runtime
                // truncation, matching the Go-style numeric contract.
                record_semantic_error_span(tp, span, ERR_INVALID_NUMBER,
                    "constant conversion to %s overflows", get_num_sized_type_name(num_type));
                call->type = &TYPE_ERROR;
            }
        }
    }
    int ordered_count = order_method_named_arguments(tp, call,
        resolved_user_method, arg_count);
    lookup_arg_count += ordered_count - arg_count;
    arg_count = ordered_count;
    if (user_method_found && user_method_is_proc) {
        if (!tp->current_scope || !tp->current_scope->is_proc) {
            LambdaAstIdentNode* field = effective && effective->node_type == AST_NODE_MEMBER_EXPR
                ? (LambdaAstIdentNode*)ast_unwrap_primary(((LambdaAstFieldNode*)effective)->field) : NULL;
            record_semantic_error_span(tp, span, ERR_PROC_IN_FN,
                "procedure method '%.*s' cannot be called in a function",
                field && field->name ? (int)field->name->len : 0,
                field && field->name ? field->name->chars : "");
            call->type = &TYPE_ERROR;
        } else {
            AstIdentNode* receiver_root = ast_compound_root_ident(user_method_receiver);
            if (!receiver_root || !receiver_root->entry || !receiver_root->entry->is_mutable) {
                // A pn method writes its implicit receiver back on return;
                // reject a let root before that write can be lost.
                record_semantic_error_span(tp, span, ERR_IMMUTABLE_ASSIGNMENT,
                    "mutating method '%.*s' needs a `var` binding receiver",
                    (int)user_method_name.length, user_method_name.str);
                call->type = &TYPE_ERROR;
            }
            call->is_proc_method = true;
        }
    }
    // S12.3.2, D7.2.2: a call through a function value has no declaration
    // to bind names against, and both tiers passed its named arguments by
    // position. Named arguments need a statically known callee.
    if (!info && !user_method_found && !ast_direct_call_function(call) &&
            !ast_called_type_target(call->function)) {
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            if (arg->node_type != AST_NODE_NAMED_ARG) continue;
            AstNamedNode* named = (AstNamedNode*)arg;
            record_semantic_error_span(tp, arg->source_span, ERR_INVALID_CALL,
                "named argument '%.*s' needs a statically known callee: a call "
                "through a function value binds only by position (S12.3.2)",
                named->name ? (int)named->name->len : 0,
                named->name ? named->name->chars : "");
            call->type = &TYPE_ERROR;
            break;
        }
    }
    if (!call->pipe_inject && !lambda_ast_validate_call_arguments(tp, call, span,
            lookup_arg_count + (method_call ? 1 : 0))) {
        call->type = &TYPE_ERROR;
    }
    // After resolution: the callee is an IDENT until the builder rewrites it
    // to the AST_NODE_SYS_FUNC, so this must run here, not on the inputs.
    (void)mark_call_borrow_outcomes(tp, call);
}

static bool call_may_write_through(LambdaAstCallNode* call) {
    if (call->node_type == AST_NODE_START || call->is_proc_method) return true;
    if (!call->argument && !call->pipe_inject) return false;
    AstNode* callee = ast_unwrap_primary(call->function);
    if (callee && callee->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)callee)->fn_info;
        return !info || info->is_proc;
    }
    // An indirect callee can forward a borrow. A direct fn has no var
    // parameters (S9.1.3v4), including forward references to that fn.
    AstFuncNode* definition = ast_direct_call_function(call);
    return !definition || definition->node_type == AST_NODE_PROC;
}

static void resolve_call_body(Transpiler* tp, LambdaAstCallNode* call, bool bare_name_storage = false) {
    resolve_call_dispatch(tp, call, bare_name_storage);
    LambdaResolver* r = active_resolver;
    if (r && r->tp == tp && call_may_write_through(call)) r->write_candidates_seen++;
}

static void resolve_call(Transpiler* tp, LambdaAstCallNode* call, bool bare_name_storage) {
    int prior_pipe_inject = tp->pipe_inject_args;
    tp->pipe_inject_args = (lambda_ast_build_state(call).syntax_flags & LSF_CALL_PIPE_INJECT) ? 1 : 0;
    resolve_call_body(tp, call, bare_name_storage);
    tp->pipe_inject_args = prior_pipe_inject;
}

// Resolve-time construction (a bare pipe system function promoted to a call)
// resolves under the pipe state its caller set.
AstNode* build_call_node_from_parts(Transpiler* tp, SourceSpan span,
        AstNode* function, AstNode* arguments, int arg_count) {
    LambdaAstCallNode* call = build_call_syntax(tp, span, function, arguments,
        arg_count, false);
    lambda_ast_build_state(call).syntax_form = LSF_NONE;
    resolve_call_body(tp, call);
    return (AstNode*)call;
}

// `raise x`, `*x`, `!T`: one operand each, typed when they resolve.
static AstNode* build_operand_syntax(Transpiler* tp, SourceSpan span,
        AstNodeType type, size_t size, LambdaSyntaxForm form, AstNode* operand) {
    AstNode* node = alloc_syntax_node(tp, type, span, size, form, 0);
    if (form == LSF_RAISE) ((AstRaiseNode*)node)->value = operand;
    else if (form == LSF_TYPE_NEGATION) ((LambdaAstBinaryNode*)node)->right = operand;
    else ((AstUnaryNode*)node)->operand = operand;
    return node;
}

static void resolve_spread(AstUnaryNode* node) {
    AstNode* operand = node->operand;
    node->op = OPERATOR_SPREAD;
    node->op_str = (StrView){"*", 1};
    node->type = operand && operand->type ? operand->type : &TYPE_ERROR;
}

static void resolve_type_negation(Transpiler* tp, LambdaAstBinaryNode* node) {
    SourceSpan span = node->source_span;
    AstNode* operand = node->right;
    AstPrimaryNode* any = (AstPrimaryNode*)alloc_ast_node_from_span(tp,
        AST_NODE_PRIMARY, span, sizeof(AstPrimaryNode));
    // a TypeType: its `type` field is written next, past a bare Type's end
    any->type = (Type*)alloc_type_kind(tp->pool, TYPE_KIND_SIMPLE, sizeof(TypeType));
    any->type->type_id = LMD_TYPE_TYPE;
    ((TypeType*)any->type)->type = set_type_any(tp, ANY_EXPLICIT);
    node->left = (AstNode*)any;
    node->right = operand;
    node->op = OPERATOR_EXCLUDE;
    node->op_str = (StrView){"!", 1};
    Type* excluded = operand && operand->type ? operand->type : &TYPE_ANY;
    // S11.1.7: `!none` is `any ! none`, which is `any`
    if (reduce_binary_type_node(tp, node, any->type, excluded)) return;
    TypeType* type_value = (TypeType*)alloc_type(tp->pool, LMD_TYPE_TYPE,
        sizeof(TypeType));
    TypeBinary* type = (TypeBinary*)alloc_type_kind(tp->pool,
        TYPE_KIND_BINARY, sizeof(TypeBinary));
    type_value->type = (Type*)type;
    node->type = (Type*)type_value;
    type->left = any->type;
    type->right = excluded;
    type->op = OPERATOR_EXCLUDE;
    arraylist_append(tp->type_list, node->type);
    type->type_index = tp->type_list->length - 1;
}

// An element whose tag names an object type resolves to an object literal,
// so element syntax nodes are allocated large enough to become one.
static const size_t ELEMENT_SYNTAX_SIZE =
    sizeof(AstObjectLiteralNode) > sizeof(AstElementNode)
        ? sizeof(AstObjectLiteralNode) : sizeof(AstElementNode);

// LSF_ELEMENT holds its raw child list (attributes, then content) in `item`
// and its canonical tag name in the tail.
static AstNode* build_element_syntax(Transpiler* tp, SourceSpan span,
        SourceSpan tag_span, AstNode* children, AstNode* tag_expr) {
    StrView tag = tag_expr ? StrView{"", 0} : source_span_text(tp, tag_span);
    if (tag.length >= 2 && tag.str[0] == '\'' &&
            tag.str[tag.length - 1] == '\'') {
        tag.str++;
        tag.length -= 2;
    }
    // Canonicalize whitespace around dotted tag names; preserve that
    // invariant for direct parsing so `<svg .rect>` and `<svg.rect>` share the
    // same element type/name (S2.4.3v2).
    bool has_tag_space = false;
    for (size_t i = 0; i < tag.length; i++) {
        char c = tag.str[i];
        if (c == ' ' || c == '\t' || c == '\r' || c == '\n') {
            has_tag_space = true;
            break;
        }
    }
    if (has_tag_space) {
        char* compact = (char*)pool_alloc(tp->pool, tag.length + 1);
        size_t compact_len = 0;
        for (size_t i = 0; i < tag.length; i++) {
            char c = tag.str[i];
            if (c != ' ' && c != '\t' && c != '\r' && c != '\n') {
                compact[compact_len++] = c;
            }
        }
        compact[compact_len] = '\0';
        tag = (StrView){compact, compact_len};
    }
    AstElementNode* node = (AstElementNode*)alloc_syntax_node(tp,
        AST_NODE_ELEMENT, span, ELEMENT_SYNTAX_SIZE, LSF_ELEMENT, 1);
    node->item = children;
    node->tag_expr = tag_expr;
    syntax_tail((AstNode*)node, ELEMENT_SYNTAX_SIZE)[0] =
        name_pool_create_strview(tp->name_pool, tag);
    return (AstNode*)node;
}

static void resolve_element(Transpiler* tp, AstElementNode* node) {
    String* name = (String*)syntax_tail((AstNode*)node, ELEMENT_SYNTAX_SIZE)[0];
    AstNode* children = node->item;
    bool has_computed_key = validate_literal_keys(tp, children);
    node->item = NULL;
    StrView tag = {name->chars, (size_t)name->len};
    NameEntry* type_entry = NULL;
    TypeObject* object_type = node->tag_expr ? NULL : lookup_object_type_for_tag(tp, tag, &type_entry);
    if (object_type) {
        // Object-typed tags are object literals, not ordinary elements; keep
        // this decision shared with other element construction so `is Type` sees the same
        // runtime object contract (D2.2.2).
        morph_ast_node((AstNode*)node, AST_NODE_OBJECT_LITERAL,
            ELEMENT_SYNTAX_SIZE);
        fill_object_literal(tp, (AstObjectLiteralNode*)node, name, object_type,
            children);
        ((AstObjectLiteralNode*)node)->type_entry = type_entry;
        return;
    }

    TypeElmt* type = (TypeElmt*)alloc_type(tp->pool, LMD_TYPE_ELEMENT,
        sizeof(TypeElmt));
    type->name = (StrView){name->chars, name->len};
    node->type = (Type*)type;
    StrView local_tag = {};
    type->ns = node->tag_expr ? NULL : lambda_namespace_qualify(tp, tag, &local_tag);
    if (type->ns) {
        String* local = name_pool_create_strview(tp->name_pool, local_tag);
        type->name = {local->chars, local->len};
        type->name_id = name_ref_id(local);
    }
    has_computed_key |= resolve_qualified_literal_keys(tp, children);
    has_computed_key |= node->tag_expr != NULL;

    AstNode* prev = NULL;
    ShapeEntry* prev_shape = NULL;
    int byte_offset = 0;
    for (AstNode* raw = children; raw;) {
        AstNode* next = raw->next;
        raw->next = NULL;
        if (raw->node_type == AST_NODE_CONTENT) {
            // the literal's type records no content: the transpiler sizes the
            // content array from this node (D3.4.3)
            node->content = raw;
        } else {
            AstNode* candidate = raw;
            // Direct reductions carry the source spelling `ns.local` as one
            // key.  Reuse the legacy desugaring (`ns: {local: value}`) before
            // shape construction, including merge of repeated namespace keys.
            if (raw->node_type == AST_NODE_KEY_EXPR) {
                AstNamedNode* qualified = (AstNamedNode*)raw;
                if (qualified->name && qualified->name->len > 2) {
                    const char* dot = (const char*)memchr(qualified->name->chars,
                        '.', qualified->name->len);
                    if (dot && dot != qualified->name->chars &&
                            dot + 1 < qualified->name->chars + qualified->name->len) {
                        StrView prefix = {qualified->name->chars,
                            (size_t)(dot - qualified->name->chars)};
                        StrView local = {dot + 1,
                            (size_t)(qualified->name->chars + qualified->name->len - dot - 1)};
                        AstNamedNode* grouped = (AstNamedNode*)alloc_ast_node_from_span(tp,
                            AST_NODE_KEY_EXPR, raw->source_span, sizeof(AstNamedNode));
                        grouped->name = name_pool_create_strview(tp->name_pool, prefix);
                        grouped->as = build_ns_attr_map_from_parts(tp, local,
                            qualified->as, raw->source_span);
                        grouped->type = grouped->as ? grouped->as->type : &TYPE_ERROR;
                        AstNamedNode* existing = find_existing_named_item(node->item,
                            grouped->name);
                        if (existing && existing->as && grouped->as &&
                                existing->as->type->type_id == LMD_TYPE_MAP &&
                                grouped->as->type->type_id == LMD_TYPE_MAP) {
                            merge_ns_attr_maps(tp, existing->as, grouped->as);
                            existing->type = existing->as->type;
                            raw = next;
                            continue;
                        }
                        candidate = (AstNode*)grouped;
                    }
                }
            }
            bool spread = ast_node_is_syntactic_spread_key(tp, candidate);
            if (has_computed_key) {
                // Preserve the normalized syntax node: the runtime builder
                // needs static names and spreads beside the computed entries.
                if (spread) ((AstNamedNode*)candidate)->is_spread = true;
                candidate->next = NULL;
                if (!node->item) node->item = candidate;
                else prev->next = candidate;
                prev = candidate;
                raw = next;
                continue;
            }
            AstNode* item = spread ? ((AstNamedNode*)candidate)->as : candidate;
            if (item) {
                if (!node->item) node->item = item;
                else prev->next = item;
                prev = item;
                ShapeEntry* shape = build_map_shape_entry(tp, type, item, spread, false);
                shape->byte_offset = byte_offset;
                if (!prev_shape) type->shape = shape;
                else prev_shape->chain_next = shape;
                prev_shape = shape;
                type->length++;
                byte_offset += spread ? (int)sizeof(void*) : shape->storage.byte_size;
            }
        }
        raw = next;
    }
    if (has_computed_key) {
        // S16.8.9 shares the dynamic shape path with spread-bearing elements.
        node->has_computed_key = true;
        type->has_spread = true;
        arraylist_append(tp->type_list, type);
        type->type_index = tp->type_list->length - 1;
        return;
    }
    type->byte_size = byte_offset;
    arraylist_append(tp->type_list, type);
    type->type_index = tp->type_list->length - 1;
    return;
}

// LSF_PARAM tail: the declared type pattern.
enum { LSF_PARAM_OPTIONAL = 1u << 0, LSF_PARAM_VAR = 1u << 1 };

static AstNamedNode* build_param_syntax(Transpiler* tp, SourceSpan span,
        StrView name, AstNode* type_expr, AstNode* default_value,
        bool optional, bool is_var) {
    AstNamedNode* param = (AstNamedNode*)alloc_syntax_node(tp, AST_NODE_PARAM,
        span, sizeof(AstNamedNode), LSF_PARAM, 1);
    param->name = name_pool_create_strview(tp->name_pool, name);
    param->as = default_value;
    syntax_tail((AstNode*)param, sizeof(AstNamedNode))[0] = type_expr;
    lambda_ast_build_state(param).syntax_flags = (optional ? LSF_PARAM_OPTIONAL : 0) |
        (is_var ? LSF_PARAM_VAR : 0);
    return param;
}

static void resolve_param(Transpiler* tp, AstNamedNode* param) {
    AstNode* type_expr = (AstNode*)syntax_tail((AstNode*)param,
        sizeof(AstNamedNode))[0];
    AstNode* default_value = param->as;
    bool optional = (lambda_ast_build_state(param).syntax_flags & LSF_PARAM_OPTIONAL) != 0;
    bool is_var = (lambda_ast_build_state(param).syntax_flags & LSF_PARAM_VAR) != 0;
    Type* declared = type_expr ? type_expr->type : NULL;
    declared = unwrap_simple_type_type(declared);
    // an undeclared parameter takes its default's prefix, else `any`
    TypeParam* param_type = alloc_type_param(tp->pool,
        declared ? declared : default_value ? default_value->type : NULL);
    if (declared) {
        param_type->full_type = declared;
        param->declared_type = declared;
        set_param_contract(param_type,
            parameter_contract_for_declared(tp, declared, optional, default_value), true);
    } else {
        set_param_contract(param_type, &TYPE_ANY_NO_ERROR, false);
    }
    param_type->is_optional = optional;
    param_type->is_var_param = is_var;
    param_type->default_value = default_value;
    param_type->type_expr = type_expr;
    param->type = (Type*)param_type;
    lambda_ast_register_name(tp, param);
    NameEntry* parameter_entry = lookup_name_in_current_scope(tp, param->name);
    if (declared == &TYPE_TYPE && parameter_entry) {
        // `T: type` is the explicit spelling of a binder site. Registering it
        // on the ordinary parameter entry preserves source-order lookup while
        // keeping T out of value-frame storage (D4.3.3).
        TypeBinder* binder = (TypeBinder*)alloc_type_kind(tp->pool,
            TYPE_KIND_BINDER, sizeof(TypeBinder));
        binder->bound = &TYPE_TYPE;
        binder->slot = tp->current_scope->binder_count++;
        binder->name = (Name*)pool_calloc(tp->pool, sizeof(Name));
        binder->name->name = param->name;
        binder->parameter_name = param->name;
        param_type->binder = binder;
        parameter_entry->is_binder = true;
        static_cast<LambdaNameEntry*>(parameter_entry)->binder_slot = binder->slot;
        static_cast<LambdaNameEntry*>(parameter_entry)->binder = binder;
    }
    if (declared && declared->type_id == LMD_TYPE_TYPE &&
            declared->kind == TYPE_KIND_BINDER) {
        TypeBinder* binder = (TypeBinder*)declared;
        binder->parameter_name = param->name;
        NameEntry* entry = lookup_name_in_current_scope(tp, binder->name->name);
        if (entry && entry->is_binder && lambda_binding_fields(entry).binder &&
                lambda_binding_fields(entry).binder->slot == binder->slot) {
            // The first site owns diagnostics; later same-name sites retain
            // their independent contract node but share the environment slot.
            if (!entry->node) entry->node = (AstNode*)param;
            if (!lambda_binding_fields(entry).binder->parameter_name) lambda_binding_fields(entry).binder->parameter_name = param->name;
        }
    }
    param->entry = parameter_entry;
    if (is_var && !tp->current_scope->is_proc) {
        record_semantic_error_span(tp, param->source_span, ERR_IMMUTABLE_ASSIGNMENT,
            "a function (fn) cannot have a var parameter");
    }
    if (parameter_entry && tp->current_scope->is_proc) {
        // the CW29 sweep resolves body writes against this exact entry
        parameter_entry->is_mutable = true;
        parameter_entry->is_var_param = is_var;
    }
}

static Type* direct_function_contract(AstNode* type_node) {
    if (!type_node || !type_node->type) return NULL;
    return unwrap_simple_type_type(type_node->type);
}

static AstNode* build_control_statement_syntax(Transpiler* tp,
        SourceSpan span, LambdaReductionForm form, AstNode* value) {
    if (form == LAMBDA_REDUCTION_FORM_RETURN) {
        AstReturnNode* node = (AstReturnNode*)alloc_syntax_node(tp,
            AST_NODE_RETURN_STAM, span, sizeof(AstReturnNode), LSF_RETURN, 0);
        node->value = value;
        return (AstNode*)node;
    }
    return alloc_syntax_node(tp, form == LAMBDA_REDUCTION_FORM_BREAK
            ? AST_NODE_BREAK_STAM : AST_NODE_CONTINUE_STAM,
        span, sizeof(AstNode), LSF_BREAK, 0);
}

static void resolve_control_statement(LambdaResolver* resolver, AstNode* node) {
    Transpiler* tp = resolver->tp;
    const char* subject = node->node_type == AST_NODE_RETURN_STAM ? "`return`"
        : node->node_type == AST_NODE_BREAK_STAM ? "`break`" : "`continue`";
    if (!ast_scope_allows_local_control(tp->current_scope)) {
        record_semantic_error_span(tp, node->source_span, ERR_PROC_IN_FN,
            "%s is only allowed inside a callable (fn or pn)", subject);
    }
    AstFuncNode* owner = ast_scope_function(tp->current_scope);
    bool has_loop = false;
    for (uint32_t i = resolver->loop_scope_depth; i > 0; i--) {
        NameScope* scope = resolver->loop_scopes[i - 1];
        if (ast_scope_function(scope) != owner) break;
        if (scope->lambda_comprehension) {
            record_semantic_error_span(tp, node->source_span, ERR_INVALID_OPERATION,
                "%s cannot transfer control through a functional comprehension; use while",
                subject);
            break;
        }
        has_loop = true;
        if (node->node_type != AST_NODE_RETURN_STAM) break;
    }
    if (owner && node->node_type != AST_NODE_RETURN_STAM && !has_loop) {
        record_semantic_error_span(tp, node->source_span, ERR_INVALID_OPERATION,
            "%s requires an enclosing loop in the same callable", subject);
    }
    if (node->node_type == AST_NODE_RETURN_STAM) {
        AstNode* value = ((AstReturnNode*)node)->value;
        node->type = value && value->type ? value->type : &TYPE_NULL;
        return;
    }
    node->type = set_type_any(tp, ANY_STATEMENT);
}

// LSF_DECLARATOR tail: the annotation pattern, if written.
static LambdaAstDeclaratorNode* build_declarator_binding_syntax(Transpiler* tp,
        SourceSpan span, StrView name, AstNode* type_expr, AstNode* value) {
    LambdaAstDeclaratorNode* assignment = build_declarator_syntax(tp, span,
        name_pool_create_strview(tp->name_pool, name), LSF_DECLARATOR, 1);
    assignment->init = value;
    syntax_tail((AstNode*)assignment, sizeof(LambdaAstDeclaratorNode))[0] = type_expr;
    return assignment;
}

static bool note_deferred_local_admission(Transpiler* tp, SourceSpan span,
        AstNode* source, Type* target, String* name) {
    if (!target) return false;
    StaticBoundaryResult relation = lambda_ast_boundary_relation(source, target);
    if (relation != STATIC_BOUNDARY_DEFERRED)
        return relation == STATIC_BOUNDARY_REJECTED && tp->static_warning;
    record_semantic_warning_span(tp, span, ERR_DEFERRED_ADMISSION,
        "type admission for '%.*s' is undecidable statically; runtime validation "
        "retains the admitted value or an error and execution continues",
        name ? (int)name->len : 0, name ? name->chars : "");
    return true;
}

static void mark_binding_admission_outcome(Transpiler* tp, NameEntry* entry) {
    if (!entry || !entry->node) return;
    entry->admission_may_fail = true;
    entry->type_widened = true;
    // Parameter nodes retain their compact TypeParam ABI record. Reads derive
    // their effective outcome from this binding fact and the source contract.
    if (entry->node->node_type == AST_NODE_PARAM) return;
    entry->node->type = lambda_type_union_normalized(tp->pool, entry->node->type, &TYPE_ERROR);
}

static bool mark_call_borrow_outcomes(Transpiler* tp, LambdaAstCallNode* call) {
    TypeFunc* signature = call_function_signature(call);
    // Only var parameters can publish a borrow outcome into the caller.
    if (!ast_type_func_has_var_parameter(signature)) return false;
    AstFuncNode* definition = ast_direct_call_function(call);
    AstNamedNode* formal = definition ? definition->param : NULL;
    AstNode* by_parameter[LAMBDA_MAX_FUNCTION_ARGS] = {};
    int count = resolve_call_boundary_arguments(call, call->pipe_receiver, by_parameter);
    TypeParam* parameter = signature->param;
    bool changed = false;
    for (int i = 0; i < count && parameter; i++, parameter = parameter->next) {
        bool may_fail = !definition || !definition->body || !formal || !formal->entry ||
            formal->entry->admission_may_fail;
        AstNode* argument = ast_unwrap_primary(by_parameter[i]);
        if (parameter->is_var_param && may_fail && argument &&
                argument->node_type == AST_NODE_IDENT) {
            NameEntry* entry = ((LambdaAstIdentNode*)argument)->entry;
            if (entry && !entry->admission_may_fail) {
                // A whole-binding borrow can publish its validation outcome.
                // Compound places retain their separate store contract.
                mark_binding_admission_outcome(tp, entry);
                changed = true;
            }
        }
        if (formal) formal = (AstNamedNode*)formal->next;
    }
    return changed;
}

static void resolve_declarator(Transpiler* tp, LambdaAstDeclaratorNode* assignment) {
    SourceSpan span = assignment->source_span;
    AstNode* value = assignment->init;
    AstNode* type_expr = (AstNode*)syntax_tail((AstNode*)assignment,
        sizeof(LambdaAstDeclaratorNode))[0];
    assignment->type = value && value->type ? value->type : &TYPE_ANY;

    Type* declared = type_expr ? direct_function_contract(type_expr) : NULL;
    // An unresolved name uses LIT_TYPE_ERROR as a diagnostic sentinel. A
    // resolved `error` annotation is a valid admission contract (S7.4.2v3).
    bool invalid_annotation = type_expr && (type_expr->type == &TYPE_ERROR ||
        (type_expr->node_type == AST_NODE_IDENT &&
         !((LambdaAstIdentNode*)type_expr)->entry && type_expr->type == (Type*)&LIT_TYPE_ERROR));
    bool admission_may_fail = false;
    if (declared && !invalid_annotation) {
        assignment->declared_type = declared;
        // Range annotations are membership contracts, not a storage lane: a
        // member keeps its own carrier, so the binding keeps the initializer's
        // concrete type rather than the contract's LMD_TYPE_TYPE tag.
        assignment->type = lambda_type_is_range(declared) && value &&
                value->type ? value->type : declared;
        int line = (int)resolve_source_point(tp, span.start_byte).row + 1;
        check_declaration_static_boundary(tp, assignment, declared, line);
        admission_may_fail = note_deferred_local_admission(tp, span,
            value, declared, assignment->name);
    }
    if (invalid_annotation && tp->static_warning && value && value->type) {
        // A downgraded unknown annotation is no storage contract. Retaining
        // TYPE_ERROR here makes MIR reinterpret the initializer and crash.
        assignment->type = value->type;
    }
    lambda_ast_register_name(tp, assignment);
    if (admission_may_fail || ordinary_outcome_has_error(tp, value))
        mark_binding_admission_outcome(tp, assignment->entry);
}

static bool direct_validate_write_owner(Transpiler* tp, SourceSpan span,
        NameEntry* entry, String* name) {
    AstFuncNode* owner = ast_scope_function(tp->current_scope);
    if (owner && owner->node_type != AST_NODE_PROC &&
            !is_local_to_scope(entry, owner->vars)) {
        record_semantic_error_span(tp, span, ERR_IMMUTABLE_ASSIGNMENT,
            "cannot mutate captured binding '%.*s' from a function (fn)",
            (int)name->len, name->chars);
        return false;
    }
    for (NameScope* scope = tp->current_scope; scope; scope = scope->parent) {
        if (scope->lambda_comprehension && !is_local_to_scope(entry, scope)) {
            record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
                "a functional comprehension cannot mutate enclosing binding '%.*s'; use while",
                (int)name->len, name->chars);
            return false;
        }
        if (scope->lambda_function) break;
    }
    return true;
}

static void direct_validate_mutable_compound(Transpiler* tp,
        SourceSpan span, AstNode* object) {
    AstIdentNode* root = ast_compound_root_ident(object);
    if (!root || !root->entry) return;
    if (!direct_validate_write_owner(tp, span, root->entry, root->name)) return;
    if (root->entry->is_mutable) return;
    record_semantic_error_span(tp, span, ERR_IMMUTABLE_ASSIGNMENT,
        "cannot mutate through immutable binding '%.*s'. declare it with `var` or pass it as `var`.",
        (int)root->name->len, root->name->chars);
}

// CW24 (S9.3.1 / S9.1.2): `var row = m.rows[i]` binds a COPY of a place, so a
// later `row[y] = v` updates the copy and `m` never changes. Before insertion
// capture that write happened to alias through and appeared to work; with
// capture on it silently computes a wrong answer, which is the whole reason the
// S9.3.1 flip is unsafe without this diagnostic. Reject it at the mutation --
// that is where the expectation breaks and where the fix goes.
//
// Gated on the same switch as capture itself: with the flag off the aliasing
// behavior is still in force and the write does reach the container, so the
// error would be false.
void lambda_ast_mark_place_copy(LambdaAstDeclaratorNode* named) {
    if (!named || !named->entry || !named->init) return;
    AstNode* init = ast_unwrap_primary(named->init);
    if (!init || (init->node_type != AST_NODE_MEMBER_EXPR &&
            init->node_type != AST_NODE_INDEX_EXPR)) return;
    // Only a place rooted at a MUTABLE binding is a lost update. Rooted at a
    // `let`, nothing could have been written through it anyway (S9.1.1), and
    // direct_validate_mutable_compound already owns that diagnostic.
    AstIdentNode* root = ast_compound_root_ident(init);
    if (!root || !root->entry || !root->entry->is_mutable) return;
    named->entry->is_place_copy = true;
    static_cast<LambdaNameEntry*>(named->entry)->place_copy_root = root->name;
}

enum CowRetention : unsigned {
    COW_RETAINS_PART = 1u,
    COW_RETAINS_ROOT = 2u,
};

typedef struct CowParamEffectScan {
    NameEntry* entry;
    unsigned required;
    unsigned retained;
    bool var_may_publish;
    // the body being scanned, and the local-part recursion depth
    AstNode* body;
    int depth;
    const struct CowParamRetentionSites* sites;

    bool done() const { return (retained & required) == required && var_may_publish; }
} CowParamEffectScan;

static CowParamEffectScan ast_body_cow_param_effects(AstNode* body, NameEntry* entry,
        unsigned required, const struct CowParamRetentionSites* sites = NULL, int depth = 0);

enum CowRetentionSiteKind {
    COW_SITE_NONE, COW_SITE_DECLARATOR, COW_SITE_ASSIGN, COW_SITE_COMPOUND_ASSIGN,
    COW_SITE_CALL, COW_SITE_ITEMS, COW_SITE_KEY, COW_SITE_RETURN, COW_SITE_CLOSURE
};

static bool cow_call_may_retain_arguments(LambdaAstCallNode* call) {
    // CW24v3: a system function that is not a procedure and returns a
    // scalar cannot retain an argument -- `len(keys)` hands the array to
    // nothing that outlives the call. Counting it as an escape marked every
    // `let keys = tree.keys` in cd2's find and copied the array on the
    // following put (+37k copies). The registry row carries both facts.
    // The parameter sweep uses it too: `float(s.layer.width)` made `s`
    // look retained, so every caller captured its argument (LR12-45).
    AstNode* callee = ast_unwrap_primary(call->function);
    SysFuncInfo* sys = callee && callee->node_type == AST_NODE_SYS_FUNC
        ? ((AstSysFuncNode*)callee)->fn_info : NULL;
    // `T | error` rows name `any` as their return type; the success type
    // describes the value, and an error result holds no argument (RV14a).
    Type* sys_result = sys ? (sys->success_type ? sys->success_type : sys->return_type) : NULL;
    bool pure_scalar_sys = sys && !sys->is_proc &&
        sys_result && sys_result->type_id != LMD_TYPE_ANY &&
        !ast_type_needs_mutable_clone(sys_result->type_id) &&
        sys_result->type_id != LMD_TYPE_TYPE &&
        sys_result->type_id != LMD_TYPE_FUNC;
    // D7.6.5: a function registered as only reading its arguments keeps none.
    return !pure_scalar_sys && (!sys || !sys->reads_args);
}

static CowRetentionSiteKind cow_retention_site_kind(AstNodeType type) {
    switch (type) {
    case AST_NODE_VARIABLE_DECLARATOR: return COW_SITE_DECLARATOR;
    case AST_NODE_ASSIGN_STAM: return COW_SITE_ASSIGN;
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM: return COW_SITE_COMPOUND_ASSIGN;
    case AST_NODE_CALL_EXPR: return COW_SITE_CALL;
    case AST_NODE_ARRAY:
    case AST_NODE_LIST:
    case AST_NODE_MAP:
    case AST_NODE_ELEMENT:
    case AST_NODE_CONTENT: return COW_SITE_ITEMS;
    case AST_NODE_KEY_EXPR: return COW_SITE_KEY;
    case AST_NODE_RETURN_STAM: return COW_SITE_RETURN;
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_PROC: return COW_SITE_CLOSURE;
    default: return COW_SITE_NONE;
    }
}

static bool collect_cow_retention_site(AstNode* node, void* data) {
    CowParamRetentionSites* sites = (CowParamRetentionSites*)data;
    if (sites->failed) return false;
    CowRetentionSiteKind kind = cow_retention_site_kind(node->node_type);
    if (kind == COW_SITE_NONE ||
            (kind == COW_SITE_CALL && !cow_call_may_retain_arguments((LambdaAstCallNode*)node))) return true;
    if (sites->count < (int)(sizeof(sites->local) / sizeof(sites->local[0]))) {
        sites->local[sites->count++] = node;
    } else {
        if (!sites->overflow) sites->overflow = arraylist_new(48);
        sites->failed = !sites->overflow || !arraylist_append(sites->overflow, node);
    }
    return !sites->failed;
}

static void cow_param_note_alias(CowParamEffectScan* scan, unsigned matches) {
    if (!(matches & scan->required)) return;
    scan->retained |= matches;
    // An alias can make a subsequent interior write detach the parameter,
    // which must then be published through its `var` caller home.
    scan->var_may_publish = true;
}

// A bare use can retain the owner itself. A member/index use can only
// retain a part, which leaves the place-copy owner unshared (D5.4.5).
static unsigned cow_param_scan_matches(const CowParamEffectScan* scan, AstNode* expr) {
    AstNode* bare = ast_unwrap_primary(expr);
    if (!bare) return 0;
    if (bare->node_type == AST_NODE_IDENT) {
        return ((LambdaAstIdentNode*)bare)->entry == scan->entry
            ? COW_RETAINS_PART | COW_RETAINS_ROOT : 0;
    }
    if (!(scan->required & COW_RETAINS_PART)) return 0;
    AstIdentNode* ident = ast_compound_root_ident(bare);
    return ident && ident->entry == scan->entry ? COW_RETAINS_PART : 0;
}

static bool cow_param_nested_function_uses_entry(AstNode* node, void* data) {
    CowParamEffectScan* scan = (CowParamEffectScan*)data;
    if (scan->done()) return false;
    if (node->node_type != AST_NODE_IDENT) return true;
    if (((LambdaAstIdentNode*)node)->entry == scan->entry)
        cow_param_note_alias(scan, COW_RETAINS_PART | COW_RETAINS_ROOT);
    return true;
}

// S9.1.2: a callee whose module finished building has final parameter facts.
static AstFuncNode* cow_param_final_callee(LambdaAstCallNode* call) {
    AstFuncNode* target = ast_direct_call_function(call);
    TypeFunc* signature = target && ((AstNode*)target)->type &&
            ((AstNode*)target)->type->type_id == LMD_TYPE_FUNC
        ? (TypeFunc*)((AstNode*)target)->type : NULL;
    return target && target->cow_param_effects_final && signature && !signature->is_variadic
        ? target : NULL;
}

// whether a final callee may keep `arg`: its parameter is retained, is a `var`
// parameter, or the argument has no parameter of its own. A returned parameter
// is not kept: the callee marks what it returns of its parameters (LR12-11).
// The bare-name question asks whether the parameter itself is retained; a
// callee that keeps only a part of it does not keep the bare argument.
static unsigned cow_param_callee_retention(LambdaAstCallNode* call, AstFuncNode* callee, AstNode* arg) {
    constexpr unsigned unknown = COW_RETAINS_PART | COW_RETAINS_ROOT;
    int source_count = ast_linked_node_count(call->argument);
    if (source_count + (call->pipe_inject ? 1 : 0) > LAMBDA_MAX_FUNCTION_ARGS) return unknown;
    AstNode* resolved[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    ast_resolve_call_arguments(call, callee, source_count, resolved);
    int index = 0;
    for (AstNamedNode* param = callee->param; param && index < LAMBDA_MAX_FUNCTION_ARGS;
            param = (AstNamedNode*)((AstNode*)param)->next, index++) {
        if (resolved[index] != arg) continue;
        TypeParam* type = (TypeParam*)((AstNode*)param)->type;
        NameEntry* entry = param->entry;
        if (!type || type->is_var_param || !entry) return unknown;
        return (entry->cow_param_retained ? COW_RETAINS_PART : 0u) |
            (entry->cow_param_root_retained ? COW_RETAINS_ROOT : 0u);
    }
    return unknown;
}

static bool cow_param_retention_scan_node(AstNode* node, void* data) {
    CowParamEffectScan* scan = (CowParamEffectScan*)data;
    // Both results are monotone. Once set, the subtree cannot add a fact.
    if (scan->done()) return false;
    switch (cow_retention_site_kind(node->node_type)) {
    case COW_SITE_DECLARATOR: {
        LambdaAstDeclaratorNode* declarator = (LambdaAstDeclaratorNode*)node;
        unsigned matches = cow_param_scan_matches(scan, declarator->init);
        if (matches == COW_RETAINS_PART && declarator->entry && scan->depth < 4) {
            // Tune29 §19.1: a local bound to a PART of the parameter
            // (`let keys = tree.keys`) keeps it past the call only if that
            // local escapes in turn; a read-only local dies with the frame.
            // The `var` publish fact stays conservative.
            scan->var_may_publish = true;
            if (!(scan->retained & COW_RETAINS_PART) &&
                    ast_body_cow_param_effects(scan->body, declarator->entry, COW_RETAINS_PART,
                    scan->sites, scan->depth + 1).retained) {
                scan->retained |= COW_RETAINS_PART;
            }
            break;
        }
        cow_param_note_alias(scan, matches);
        break;
    }
    case COW_SITE_ASSIGN: {
        AstAssignStamNode* assign = (AstAssignStamNode*)node;
        if (assign->target_entry == scan->entry) {
            scan->var_may_publish = true;
        } else {
            cow_param_note_alias(scan, cow_param_scan_matches(scan, assign->value));
        }
        break;
    }
    case COW_SITE_COMPOUND_ASSIGN: {
        AstCompoundAssignNode* assign = (AstCompoundAssignNode*)node;
        AstIdentNode* owner = ast_compound_root_ident(assign->object);
        if (owner && owner->entry != scan->entry)
            cow_param_note_alias(scan, cow_param_scan_matches(scan, assign->value));
        break;
    }
    case COW_SITE_CALL: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        if ((!scan->sites || scan->sites->failed) && !cow_call_may_retain_arguments(call)) break;
        // a callee from a finished module keeps an argument only where its own
        // final facts say so, so a forwarding wrapper (a package facade) does
        // not make its parameter look retained to every caller (S9.1.2).
        AstFuncNode* final_callee = cow_param_final_callee(call);
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            unsigned matches = cow_param_scan_matches(scan, arg);
            if (matches & scan->required) {
                if (final_callee) matches &= cow_param_callee_retention(call, final_callee, arg);
                // Any other callee's effect can be unknown at this function's
                // completion (including forward and dynamic targets).
                cow_param_note_alias(scan, matches);
                if (scan->done()) break;
            }
        }
        break;
    }
    case COW_SITE_ITEMS: {
        AstArrayNode* values = (AstArrayNode*)node;
        for (AstNode* item = values->item; item; item = item->next) {
            cow_param_note_alias(scan, cow_param_scan_matches(scan, item));
            if (scan->done()) break;
        }
        break;
    }
    case COW_SITE_KEY:
        cow_param_note_alias(scan, cow_param_scan_matches(scan, ((AstNamedNode*)node)->as));
        break;
    case COW_SITE_RETURN:
        scan->retained |= cow_param_scan_matches(scan, ((AstReturnNode*)node)->value);
        break;
    case COW_SITE_CLOSURE: {
        AstFuncNode* nested = (AstFuncNode*)node;
        walk_lambda_ast(nested->body, cow_param_nested_function_uses_entry,
            scan, true);
        break;
    }
    default:
        break;
    }
    return true;
}

static CowParamEffectScan ast_body_cow_param_effects(AstNode* body, NameEntry* entry,
        unsigned required, const CowParamRetentionSites* sites, int depth) {
    CowParamEffectScan scan = {entry, required, 0, false, body, depth, sites};
    if (!sites || sites->failed) {
        walk_lambda_ast(body, cow_param_retention_scan_node, &scan, false);
        return scan;
    }
    for (int i = 0; i < sites->count && !scan.done(); i++)
        cow_param_retention_scan_node(sites->local[i], &scan);
    if (sites->overflow) {
        for (int i = 0; i < sites->overflow->length && !scan.done(); i++)
            cow_param_retention_scan_node((AstNode*)sites->overflow->data[i], &scan);
    }
    return scan;
}

// LR12-11 (S9.1.2): whether `expr`'s value may be `entry`'s value or a part of
// it. A call result is not: the callee marks what it returns of its own
// parameters. A local follows its initializer and every rebinding; any other
// binding (loop or pattern variable) stays conservative.
// S9.1.2: a known function can return storage retained by its module or
// closure. Opaque callable values have no freshness proof at this call site.
extern "C" bool ast_call_returns_retained_container(AstNode* expression) {
    AstNode* node = ast_cow_value_source(expression);
    if (!node || node->node_type != AST_NODE_CALL_EXPR) return false;
    LambdaAstCallNode* call = (LambdaAstCallNode*)node;
    AstNode* target = ast_unwrap_primary_to_leaf(call->function);
    if ((target && target->node_type == AST_NODE_SYS_FUNC) || ast_called_type_target(call->function)) return false;
    AstFuncNode* function = ast_direct_call_function(call);
    return !function || !function->analysis || function->analysis->returns_retained_container;
}

static bool ast_result_may_alias_entry(AstNode* expr, NameEntry* entry,
        AstNode* body, int depth, bool whole, NameScope* retained_locals = NULL);

typedef struct ResultAliasScan {
    NameEntry* entry;
    NameEntry* local;
    AstNode* body;
    int depth;
    bool returned;
    // only the parameter's own root counts, not a part of it
    bool whole;
    NameScope* retained_locals;
} ResultAliasScan;

static bool result_alias_rebind_scan_node(AstNode* node, void* data) {
    ResultAliasScan* scan = (ResultAliasScan*)data;
    if (scan->returned) return false;
    if (node->node_type == AST_NODE_ASSIGN_STAM) {
        AstAssignStamNode* assign = (AstAssignStamNode*)node;
        if (assign->target_entry == scan->local &&
                ast_result_may_alias_entry(assign->value, scan->entry, scan->body,
                    scan->depth + 1, scan->whole, scan->retained_locals)) {
            scan->returned = true;
        }
    }
    return true;
}

// a value of this static type shares no container
static bool result_type_is_scalar(Type* type) {
    switch (type ? type->type_id : LMD_TYPE_ANY) {
    case LMD_TYPE_NULL: case LMD_TYPE_BOOL: case LMD_TYPE_INT: case LMD_TYPE_INT64:
    case LMD_TYPE_UINT64: case LMD_TYPE_FLOAT: case LMD_TYPE_NUM_SIZED:
    case LMD_TYPE_DECIMAL: case LMD_TYPE_STRING: case LMD_TYPE_SYMBOL:
    case LMD_TYPE_BINARY: case LMD_TYPE_DTIME:
        return true;
    default:
        return false;
    }
}

// `whole`: the result may be the entry's own root, as opposed to a part of it
static bool ast_result_may_alias_entry(AstNode* expr, NameEntry* entry,
        AstNode* body, int depth, bool whole, NameScope* retained_locals) {
    // successful propagation retains the source owner (S7.6.3v3, S9.1.2).
    AstNode* node = ast_cow_value_source(expr);
    if (!node) return false;
    // a statically scalar value shares no container (`return a[i]` on float[])
    if (result_type_is_scalar(node->type)) return false;
    // only a binding or call hop can revisit a node (`a = b; b = a`), so only
    // those count; the structural cases below walk a finite tree
    if (depth > 16) return true;
    switch (node->node_type) {
    case AST_NODE_IDENT: {
        NameEntry* source = ((LambdaAstIdentNode*)node)->entry;
        if (!source) return false;
        if (retained_locals && !is_local_to_scope(source, retained_locals) && source->node &&
                !ast_index_node_is_function(source->node) && !ast_definition_denotes_type(source->node)) return true;
        if (source == entry) return true;
        if (source->is_parameter) return false;
        AstNode* decl = source->node;
        if (!decl) return false;
        // another parameter is decided on its own; a function name is no alias
        if (decl->node_type == AST_NODE_PARAM || decl->node_type == AST_NODE_FUNC ||
                decl->node_type == AST_NODE_PROC || decl->node_type == AST_NODE_FUNC_EXPR) {
            return false;
        }
        if (decl->node_type != AST_NODE_VARIABLE_DECLARATOR) return true;
        if (ast_result_may_alias_entry(((LambdaAstDeclaratorNode*)decl)->init, entry,
                body, depth + 1, whole, retained_locals)) {
            return true;
        }
        if (!source->is_mutable) return false;
        ResultAliasScan rebinds = {entry, source, body, depth, false, whole, retained_locals};
        walk_lambda_ast(body, result_alias_rebind_scan_node, &rebinds, false);
        return rebinds.returned;
    }
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR: {
        // a part is never its own container's root (values have no cycles)
        if (whole) return false;
        AstNode* object = ast_unwrap_primary(((LambdaAstFieldNode*)node)->object);
        if (node->node_type == AST_NODE_INDEX_EXPR && object) {
            // an element of a scalar array (`return a[i]` on float[]) is a scalar
            NameEntry* object_entry = object->node_type == AST_NODE_IDENT
                ? ((LambdaAstIdentNode*)object)->entry : NULL;
            Type* object_type = object_entry && object_entry->declared_type
                ? object_entry->declared_type : object->type;
            LambdaArrayContractInfo info = {};
            if (object_type && lambda_array_contract_info(object_type, &info) &&
                    result_type_is_scalar(info.immediate_element)) {
                return false;
            }
        }
        return ast_result_may_alias_entry(object, entry, body, depth, whole, retained_locals);
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        return ast_result_may_alias_entry(branch->then, entry, body, depth, whole, retained_locals) ||
            ast_result_may_alias_entry(branch->otherwise, entry, body, depth, whole, retained_locals);
    }
    case AST_NODE_MATCH_EXPR: {
        for (AstNode* arm = ((AstMatchNode*)node)->cases; arm; arm = arm->next) {
            if (ast_result_may_alias_entry(((AstMatchArm*)arm)->body, entry, body,
                    depth, whole, retained_locals)) {
                return true;
            }
        }
        return false;
    }
    case AST_NODE_CALL_EXPR: {
        if (retained_locals && ast_call_returns_retained_container(node)) return true;
        // a callee that may return an argument passes the alias through; its
        // own flag may be decided later (lambda_ast_note_returned_params)
        if (!ast_call_may_return_argument(node)) return false;
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstFuncNode* callee = ast_direct_call_function(call);
        bool positional = callee && !ast_call_has_named_args(call);
        AstNamedNode* param = callee ? callee->param : NULL;
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            // only an argument in a returned position flows to the result; a
            // whole root flows only where the callee returns its whole root
            bool flows = !positional || !param ||
                (param->entry && (whole ? param->entry->cow_param_root_returned
                                        : param->entry->cow_param_returned));
            if (flows && ast_result_may_alias_entry(arg, entry, body, depth + 1, whole, retained_locals)) {
                return true;
            }
            if (param) param = (AstNamedNode*)((AstNode*)param)->next;
        }
        return false;
    }
    case AST_NODE_LIST:
    case AST_NODE_CONTENT: {
        // a block's value is its last item
        AstNode* item = ((AstListNode*)node)->item;
        while (item && item->next) item = item->next;
        return ast_result_may_alias_entry(item, entry, body, depth, whole, retained_locals);
    }
    default:
        return false;
    }
}

static bool result_alias_return_scan_node(AstNode* node, void* data) {
    ResultAliasScan* scan = (ResultAliasScan*)data;
    if (scan->returned) return false;
    if (node->node_type == AST_NODE_RETURN_STAM &&
            ast_result_may_alias_entry(((AstReturnNode*)node)->value, scan->entry,
                scan->body, 0, scan->whole, scan->retained_locals)) {
        scan->returned = true;
    }
    return true;
}


// The function result is every `return` value plus the body's own value.
static bool ast_function_result_may_alias_entry(AstFuncNode* fn, NameEntry* entry,
        bool whole = false, NameScope* retained_locals = NULL,
        AliasReturnSites* sites = NULL) {
    // a scalar parameter shares nothing (`parent_precedence: int`)
    if (entry && entry->declared_type && result_type_is_scalar(entry->declared_type)) return false;
    bool returned = ast_result_may_alias_entry(fn->body, entry, fn->body, 0, whole, retained_locals);
    // The source-order resolver already ruled out return sites in this body.
    if (!returned && fn->lambda_no_explicit_return) return false;
    if (!returned && sites && !sites->collected) {
        // All parameters of this completed body share the same return sites.
        // Query aliasing in order, since a callee's facts may still advance.
        walk_lambda_ast(fn->body, collect_alias_return_site, sites, false);
        sites->collected = true;
    }
    if (!returned && sites && !sites->failed) {
        for (int i = 0; sites->values && i < sites->values->length; i++) {
            if (ast_result_may_alias_entry((AstNode*)sites->values->data[i],
                    entry, fn->body, 0, whole, retained_locals)) {
                returned = true;
                break;
            }
        }
    } else if (!returned) {
        ResultAliasScan scan = {entry, NULL, fn->body, 0, false, whole, retained_locals};
        walk_lambda_ast(fn->body, result_alias_return_scan_node, &scan, false);
        returned = scan.returned;
    }
    if (returned && entry) {
        log_debug("returned-param: %.*s result may alias %s`%.*s`",
            fn->name ? (int)fn->name->len : 4, fn->name ? fn->name->chars : "anon",
            whole ? "the root of " : "",
            entry->name ? (int)entry->name->len : 1, entry->name ? entry->name->chars : "?");
    }
    return returned;
}

// LR12-11: FUNCTION_END decides each parameter from the callees finished so
// far. A result forwarded through a later-defined (or recursive) callee needs
// the whole module, so iterate to a fixpoint; the flag only ever turns on.
static void lambda_ast_note_returned_params(ArrayList* functions) {
    for (int pass = 0; pass <= functions->length; pass++) {
        bool changed = false;
        for (int i = 0; i < functions->length; i++) {
            AstFuncNode* fn = (AstFuncNode*)functions->data[i];
            if (!fn || !fn->body) continue;
            AliasReturnSites exits;
            if (fn->analysis && !fn->analysis->returns_retained_container &&
                    ast_function_result_may_alias_entry(fn, NULL, false, fn->vars, &exits)) {
                fn->analysis->returns_retained_container = true;
                changed = true;
            }
            for (AstNamedNode* param = fn->param; param;
                    param = (AstNamedNode*)((AstNode*)param)->next) {
                NameEntry* entry = param->entry;
                if (!entry) continue;
                if (!entry->cow_param_returned &&
                        ast_function_result_may_alias_entry(fn, entry, false, NULL, &exits)) {
                    entry->cow_param_returned = true;
                    changed = true;
                }
                if (entry->cow_param_returned && !entry->cow_param_root_returned &&
                        ast_function_result_may_alias_entry(fn, entry, true, NULL, &exits)) {
                    entry->cow_param_root_returned = true;
                    changed = true;
                }
            }
        }
        if (!changed) break;
    }
}

struct FunctionWriteTarget {
    NameEntry* entry;
};
HASHMAP_DEFINE_PTRKEY_HASH(function_write_targets, FunctionWriteTarget, entry,
    hashmap_hash_pointer_fast_identity)

struct FunctionWrites {
    AstNode* body;
    HashMap* targets;
    bool collected;
    bool failed;

    ~FunctionWrites() { hashmap_free(targets); }

    void collect() {
        if (collected) return;
        // Each parameter and local alias queries the same completed body.
        ast_visit_body_writes(body, [this](NameEntry* target) {
            if (!target) return false;
            if (!targets) targets = function_write_targets_new(0);
            if (targets) {
                FunctionWriteTarget key = {target};
                hashmap_set(targets, &key);
            }
            failed = !targets || hashmap_oom(targets);
            return failed;
        }, false);
        collected = true;
    }

    bool writes_through(NameEntry* entry) {
        collect();
        if (failed) return ast_body_may_write_entry(body, entry, false);
        FunctionWriteTarget key = {entry};
        return targets && hashmap_get(targets, &key);
    }
};

// LR12-38 (S9.1.2): flag each binding aliased from a plain parameter
// (`var r = o`, `r = o`) that the body writes through, so both tiers mark that
// alias (ast_parameter_alias_marks); a read-only alias keeps its typed lane.
static void param_alias_scan_cb(AstNode* child, AstNode* parent, void* opaque) {
    (void)parent;
    if (!child) return;
    FunctionWrites* writes = (FunctionWrites*)opaque;
    NameEntry* alias = NULL;
    AstNode* source = NULL;
    if (child->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        alias = ((LambdaAstDeclaratorNode*)child)->entry;
        source = ((LambdaAstDeclaratorNode*)child)->init;
    } else if (child->node_type == AST_NODE_ASSIGN_STAM) {
        alias = ((AstAssignStamNode*)child)->target_entry;
        source = ((AstAssignStamNode*)child)->value;
    }
    AstNode* root = source ? ast_unwrap_primary(source) : NULL;
    if (alias && !alias->param_alias_written && root &&
            root->node_type == AST_NODE_IDENT) {
        NameEntry* origin = ((LambdaAstIdentNode*)root)->entry;
        if (origin && origin->node && origin->node->node_type == AST_NODE_PARAM) {
            alias->param_alias_written = writes->writes_through(alias);
        }
    }
    ast_visit_core_children(child, param_alias_scan_cb, opaque);
}

static void lambda_ast_note_param_cow_effects(AstFuncNode* fn,
        FunctionExitFacts* exits) {
    // the walk feeds the shipped CW29 semantics: entry->cow_param_mutated
    // tells both tiers which plain params to snapshot at activation entry
    if (!fn->body) return;
    // LR12-11: any function's result can hand a parameter back to the caller
    // (seeded here, completed by lambda_ast_note_returned_params)
    bool needs_write_census = false;
    for (AstNamedNode* param = fn->param; param;
            param = (AstNamedNode*)((AstNode*)param)->next) {
        if (param->entry) {
            TypeParam* pt = (TypeParam*)param->type;
            needs_write_census |= pt && !pt->is_var_param;
            param->entry->cow_param_returned =
                ast_function_result_may_alias_entry(fn, param->entry,
                    false, NULL, &exits->returns);
            param->entry->cow_param_root_returned = param->entry->cow_param_returned &&
                ast_function_result_may_alias_entry(fn, param->entry,
                    true, NULL, &exits->returns);
        }
    }
    // S9.1.2: fn-local aliases need the same ownership proof as pn aliases.
    FunctionWrites writes = {fn->body, NULL, !exits->may_write_through, false};
    if (needs_write_census) writes.collect();
    // If no binding is written, no local alias needs write-through metadata.
    if (!writes.collected || writes.targets || writes.failed)
        ast_visit_core_children(fn->body, param_alias_scan_cb, &writes);
    // Each parameter needs different alias facts from the same site order.
    // Keep one function-local census for both root and part retention (S9.1.2).
    // A completed return-boundary walk has already collected these sites.
    CowParamRetentionSites* sites = &exits->retention;
    if (fn->param && !sites->collected)
        walk_lambda_ast(fn->body, collect_cow_retention_site, sites, false);
    for (AstNamedNode* param = fn->param; param;
            param = (AstNamedNode*)((AstNode*)param)->next) {
        TypeParam* pt = (TypeParam*)((AstNode*)param)->type;
        if (!pt || !param->entry) continue;
        unsigned required = pt->is_var_param ? COW_RETAINS_PART
            : COW_RETAINS_PART | COW_RETAINS_ROOT;
        CowParamEffectScan effects = ast_body_cow_param_effects(fn->body,
            param->entry, required, sites);
        if (pt->is_var_param) {
            param->entry->cow_var_param_may_publish = effects.var_may_publish;
            continue;
        }
        param->entry->cow_param_retained = (effects.retained & COW_RETAINS_PART) != 0;
        param->entry->cow_param_root_retained = param->entry->cow_param_retained &&
            (effects.retained & COW_RETAINS_ROOT) != 0;
        param->entry->cow_param_mutated = writes.writes_through(param->entry);
    }
}

// ---------------------------------------------------------------------------
// CW34 (COW §11.11): read-modify-write handle borrows.
//
//   var l = a.l0        // place copy of a mutable root's path
//   l[i] = c            // written through
//   a.l0 = l            // stored back to the SAME path; l dead afterwards
//
// S9.1.2 makes the bind a copy: the write detached one level and the
// store-back captured the copy, and with a monotonic share bit (D5.4.1) every
// later call copied every level (cd/havlak `arr_set`, splay's node handles).
// Between the bind and the store-back nothing observes the root, and after
// the store-back nothing observes the handle, so writing through the handle IN
// PLACE is unobservable (P6) whenever the spine root..parent-of-leaf is
// unshared at the bind -- a runtime byte test (cow_bind_rmw_handle); a shared
// spine keeps the snapshot bind. The static side is decided here, once, for
// both tiers:
//   - the handle is a mutated place copy of a `var` local / `var` parameter
//     root (a plain parameter's own writes are S9.1.3 snapshots, so it is
//     never a root); its declaration is the statement's only declarator and
//     carries no annotation; path keys are member names, identifiers or
//     integer literals; at most two intermediate links;
//   - a store-back `root.path = l` follows in the SAME statement list; the
//     last one closes the region;
//   - inside the region the root is named only by store-backs of that path
//     or through a SIBLING member -- `root.g...` read or written, `g` not the
//     handle's first member segment, the written value not naming the handle
//     (D5.4.4: a different slot, and an alias between slots is share-marked
//     so the leaf still detaches); no key identifier is reassigned or passed
//     to a call, no nested function, handler, `raise`, `^` propagation
//     (except a read-only test before the first possible place write),
//     `start` or `try` appears, `break`/`continue` target a loop inside the
//     region, and every `return` is immediately preceded by a store-back in
//     its own list -- or, outside any loop of the region, precedes every use
//     of the handle (no in-place write can have happened yet, D5.4.4);
//   - after any store-back the handle is never named again in that list.
// An error exit inside the region leaves the partial in-place writes visible
// through the root -- the rule a `var` parameter already has (CW33), which
// the borrow is.
// ---------------------------------------------------------------------------
enum { RMW_MAX_KEY_IDENTS = 8, RMW_MAX_STOREBACKS = 16, RMW_MAX_LINKS = 3 };

typedef struct RmwBorrowCtx {
    NameEntry* root;
    NameEntry* handle;
    const AstCowPath* path;
    NameEntry* key_idents[RMW_MAX_KEY_IDENTS];
    int key_ident_count;
    LambdaAstAssignNode* storebacks[RMW_MAX_STOREBACKS];
    int storeback_count;
    int loop_depth;
    // the handle has been named by an earlier statement of the region
    bool handle_named;
    // CW36: the root may be observed here -- the handle can no longer write
    // the borrowed leaf in place (rmw_branch_local)
    bool root_free;
    bool bad;
} RmwBorrowCtx;

static bool rmw_is_key_ident(const RmwBorrowCtx* c, const NameEntry* entry) {
    for (int i = 0; i < c->key_ident_count; i++) {
        if (c->key_idents[i] == entry) return true;
    }
    return false;
}

static bool rmw_key_is_stable(AstNode* key, RmwBorrowCtx* c) {
    key = ast_unwrap_primary(key);
    if (!key) return false;
    if (key->node_type == AST_NODE_IDENT) {
        NameEntry* entry = ((LambdaAstIdentNode*)key)->entry;
        if (!entry || c->key_ident_count >= RMW_MAX_KEY_IDENTS) return false;
        if (!rmw_is_key_ident(c, entry)) c->key_idents[c->key_ident_count++] = entry;
        return true;
    }
    if (key->node_type == AST_NODE_LITERAL) {
        AstLiteralNode* lit = (AstLiteralNode*)key;
        return lit->literal_type == AST_LITERAL_NUMBER && !lit->has_decimal &&
            !lit->is_bigint;
    }
    return false;
}

// `root.path = handle`: the compound target spells the candidate's path
static bool rmw_is_storeback(AstNode* stmt, const RmwBorrowCtx* c) {
    stmt = ast_unwrap_primary(stmt);
    if (!stmt || (stmt->node_type != AST_NODE_INDEX_ASSIGN_STAM &&
            stmt->node_type != AST_NODE_MEMBER_ASSIGN_STAM)) {
        return false;
    }
    LambdaAstAssignNode* as = (LambdaAstAssignNode*)stmt;
    AstNode* value = ast_unwrap_primary(as->value);
    if (!value || value->node_type != AST_NODE_IDENT ||
            ((LambdaAstIdentNode*)value)->entry != c->handle) {
        return false;
    }
    if (!as->key || as->key->next) return false;
    AstCowPath target = {};
    if (!ast_collect_cow_path(&target, as->object)) return false;
    LambdaAstIdentNode* root = target.root && target.root->node_type == AST_NODE_IDENT
        ? (LambdaAstIdentNode*)target.root : NULL;
    if (!root || root->entry != c->root) return false;
    if (target.count != c->path->count - 1) return false;
    for (int i = 0; i < target.count; i++) {
        if (!ast_cow_path_segment_equal(target.segment[i], target.is_member[i],
                c->path->segment[i], c->path->is_member[i])) {
            return false;
        }
    }
    int last = c->path->count - 1;
    return ast_cow_path_segment_equal(as->key, stmt->node_type == AST_NODE_MEMBER_ASSIGN_STAM,
        c->path->segment[last], c->path->is_member[last]);
}

// does `top` (itself or its subtree, not its later siblings) name `entry`?
typedef struct RmwIdentScan {
    const NameEntry* entry;
    bool found;
} RmwIdentScan;

static void rmw_ident_scan_cb(AstNode* child, void* opaque) {
    RmwIdentScan* scan = (RmwIdentScan*)opaque;
    if (scan->found || !child) return;
    if (child->node_type == AST_NODE_IDENT) {
        if (((LambdaAstIdentNode*)child)->entry == scan->entry) scan->found = true;
        return;
    }
    ast_visit_lambda_children(child, rmw_ident_scan_cb, opaque);
}

static bool rmw_subtree_uses_entry(AstNode* top, const NameEntry* entry) {
    if (!top) return false;
    if (top->node_type == AST_NODE_IDENT) {
        return ((LambdaAstIdentNode*)top)->entry == entry;
    }
    RmwIdentScan scan = {entry, false};
    ast_visit_lambda_children(top, rmw_ident_scan_cb, &scan);
    return scan.found;
}

// generic expression check: the root may not be observed, nothing may leave
// the region early, key identifiers may not be written or passed on
static void rmw_check_expr(AstNode* top, RmwBorrowCtx* c);

// D5.4.4: does the place `object` (extended by `key` when given) start at
// the root through a member other than the handle's first member segment?
// Such a place is a different slot of the root. Its index keys are still
// ordinary expressions and are checked like any other.
static bool rmw_sibling_place(AstNode* object, AstNode* key, bool key_member,
        RmwBorrowCtx* c) {
    if (!c->path->is_member[0]) return false;
    AstCowPath place = {};
    if (!ast_collect_cow_path(&place, object)) return false;
    if (key) {
        if (place.count >= AST_COW_PATH_MAX) return false;
        place.segment[place.count] = key;
        place.is_member[place.count] = key_member;
        place.count++;
    }
    LambdaAstIdentNode* root = place.root && place.root->node_type == AST_NODE_IDENT
        ? (LambdaAstIdentNode*)place.root : NULL;
    if (!root || root->entry != c->root || place.count < 1 || !place.is_member[0]) {
        return false;
    }
    AstNode* member = ast_unwrap_primary(place.segment[0]);
    if (!member || member->node_type != AST_NODE_IDENT ||
            ast_cow_path_segment_equal(place.segment[0], true, c->path->segment[0], true)) {
        return false;
    }
    for (int i = 1; i < place.count && !c->bad; i++) {
        if (!place.is_member[i]) rmw_check_expr(place.segment[i], c);
    }
    return true;
}

static void rmw_expr_cb(AstNode* child, void* opaque) {
    RmwBorrowCtx* c = (RmwBorrowCtx*)opaque;
    if (c->bad || !child) return;
    if ((child->node_type == AST_NODE_MEMBER_EXPR ||
            child->node_type == AST_NODE_INDEX_EXPR) &&
            rmw_sibling_place(child, NULL, false, c)) {
        return;
    }
    switch (child->node_type) {
    case AST_NODE_IDENT:
        if (((LambdaAstIdentNode*)child)->entry == c->root && !c->root_free) c->bad = true;
        return;
    case AST_NODE_FUNC: case AST_NODE_PROC: case AST_NODE_FUNC_EXPR:
    case AST_NODE_ARROW_FUNC: case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: case AST_NODE_RAISE_STAM:
    case AST_NODE_RAISE_EXPR: case AST_NODE_START: case AST_NODE_TRY_STAM:
    case AST_NODE_RETURN_STAM:
        // a return in expression position has no store-back context
        c->bad = true;
        return;
    case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM:
        if (c->loop_depth == 0) c->bad = true;
        return;
    case AST_NODE_UNARY:
        if (((AstUnaryNode*)child)->op == OPERATOR_PROPAGATE) {
            c->bad = true;
            return;
        }
        break;
    case AST_NODE_ASSIGN_STAM: {
        NameEntry* target = ((AstAssignStamNode*)child)->target_entry;
        if (target && ((target == c->root && !c->root_free) ||
                rmw_is_key_ident(c, target))) {
            c->bad = true;
            return;
        }
        break;
    }
    case AST_NODE_CALL_EXPR: {
        // a key identifier handed to a call may be written through `var`
        LambdaAstCallNode* call = (LambdaAstCallNode*)child;
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            AstNode* bare = ast_unwrap_primary(arg);
            if (bare && bare->node_type == AST_NODE_IDENT &&
                    rmw_is_key_ident(c, ((LambdaAstIdentNode*)bare)->entry)) {
                c->bad = true;
                return;
            }
        }
        break;
    }
    case AST_NODE_LOOP: case AST_NODE_FOR_EXPR:
    case AST_NODE_FOR_OF_STAM: case AST_NODE_FOR_IN_STAM:
        c->loop_depth++;
        ast_visit_lambda_children(child, rmw_expr_cb, opaque);
        c->loop_depth--;
        return;
    default:
        break;
    }
    ast_visit_lambda_children(child, rmw_expr_cb, opaque);
}

static void rmw_check_expr(AstNode* top, RmwBorrowCtx* c) {
    if (!top || c->bad) return;
    rmw_expr_cb(top, c);
}

static void rmw_check_chain(AstNode* head, RmwBorrowCtx* c);

// A chain of handles may test and initialize missing children before
// storing them back. Until the first possible write through ANY handle,
// propagation out of a test cannot expose partial updates (D5.4.4).
static void rmw_check_setup(AstNode* node, void* opaque) {
    bool* safe = (bool*)opaque;
    if (!node || !*safe) return;
    switch (node->node_type) {
    case AST_NODE_IDENT: case AST_NODE_PRIMARY: case AST_NODE_LITERAL:
    case AST_NODE_VAR_STAM: case AST_NODE_VARIABLE_DECLARATOR:
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: case AST_NODE_BINARY:
    case AST_NODE_IF_EXPR: case AST_NODE_CONTENT: case AST_NODE_BLOCK:
        break;
    case AST_NODE_UNARY:
        if (((AstUnaryNode*)node)->op != OPERATOR_PROPAGATE) *safe = false;
        break;
    case AST_NODE_ASSIGN_STAM: {
        NameEntry* target = ((AstAssignStamNode*)node)->target_entry;
        if (!target || target->is_parameter || target->lambda_shared_local) *safe = false;
        break;
    }
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstFuncNode* fn = ast_direct_call_function(call);
        if (!fn || fn->captures || call->argument || call->pipe_inject) *safe = false;
        return;
    }
    default: *safe = false; return;
    }
    ast_visit_lambda_children(node, rmw_check_setup, opaque);
}

static void rmw_check_stmt(AstNode* node, AstNode* prev, RmwBorrowCtx* c, bool setup = false) {
    AstNode* stmt = ast_unwrap_primary(node);
    if (!stmt || c->bad) return;
    switch (stmt->node_type) {
    case AST_NODE_RETURN_STAM: {
        // leaving without the store-back is unobservable only before any
        // in-place write could have happened (D5.4.4)
        bool stored_back = prev && rmw_is_storeback(prev, c);
        if (!stored_back && (c->handle_named || c->loop_depth > 0)) {
            c->bad = true;
            return;
        }
        AstNode* value = ((AstReturnNode*)stmt)->value;
        if (value && (rmw_subtree_uses_entry(value, c->handle) ||
                rmw_subtree_uses_entry(value, c->root))) {
            c->bad = true;
        }
        return;
    }
    case AST_NODE_INDEX_ASSIGN_STAM: case AST_NODE_MEMBER_ASSIGN_STAM:
        if (rmw_is_storeback(stmt, c)) {
            if (c->storeback_count >= RMW_MAX_STOREBACKS) {
                c->bad = true;
                return;
            }
            c->storebacks[c->storeback_count++] = (LambdaAstAssignNode*)stmt;
            // the handle is dead after a store-back: nothing later in this
            // list may name it (a `return l` would alias the place out)
            for (AstNode* later = node->next; later; later = later->next) {
                if (rmw_subtree_uses_entry(later, c->handle)) {
                    c->bad = true;
                    return;
                }
            }
            return;
        }
        {
            LambdaAstAssignNode* as = (LambdaAstAssignNode*)stmt;
            if (as->key && !as->key->next && rmw_sibling_place(as->object, as->key,
                    stmt->node_type == AST_NODE_MEMBER_ASSIGN_STAM, c)) {
                // a sibling slot write; storing the handle there would alias it
                if (rmw_subtree_uses_entry(as->value, c->handle)) c->bad = true;
                rmw_check_expr(as->value, c);
                return;
            }
        }
        rmw_check_expr(stmt, c);   // any other write through the root is a use
        return;
    case AST_NODE_IF_EXPR: {
        AstIfNode* ifn = (AstIfNode*)stmt;
        AstNode* condition = ast_unwrap_primary(ifn->cond);
        if (setup && condition && condition->node_type == AST_NODE_UNARY &&
                ((AstUnaryNode*)condition)->op == OPERATOR_PROPAGATE) {
            rmw_check_setup(condition, &setup);
            if (setup) condition = ((AstUnaryNode*)condition)->operand;
        }
        rmw_check_expr(condition, c);
        rmw_check_chain(ifn->then, c);
        rmw_check_chain(ifn->otherwise, c);
        return;
    }
    case AST_NODE_BLOCK:
        rmw_check_chain(((AstBlockNode*)stmt)->statements, c);
        return;
    case AST_NODE_CONTENT: case AST_NODE_SEQ:
        rmw_check_chain(((AstArrayNode*)stmt)->item, c);
        return;
    case AST_NODE_LIST:
        rmw_check_chain(((AstListNode*)stmt)->item, c);
        return;
    case AST_NODE_LOOP: {
        AstLoopControlNode* loop = (AstLoopControlNode*)stmt;
        c->loop_depth++;
        rmw_check_expr(loop->init, c);
        rmw_check_expr(loop->test, c);
        rmw_check_expr(loop->update, c);
        rmw_check_expr(loop->cond, c);
        rmw_check_chain(loop->body, c);
        c->loop_depth--;
        return;
    }
    default:
        rmw_check_expr(stmt, c);
        return;
    }
}

static void rmw_check_chain(AstNode* head, RmwBorrowCtx* c) {
    AstNode* prev = NULL;
    for (AstNode* node = head; node && !c->bad; prev = node, node = node->next) {
        rmw_check_stmt(node, prev, c);
        if (!c->handle_named && rmw_subtree_uses_entry(ast_unwrap_primary(node), c->handle)) {
            c->handle_named = true;
        }
    }
}

// D5.4.5 move-out bind: `var h = root.path` followed, in the same statement
// list, by an unconditional overwrite `root.path = e` of that place (e not
// naming h). Before the overwrite only reads through `h` and sibling-member
// uses of the root may appear -- no write through h, no escape of h, no
// control transfer -- so when the overwrite lands h is the place's only
// holder and its later writes need no copy. The CW34 runtime spine test still
// guards the bind, and the leaf's own share bit still decides detaching.
typedef struct RmwMoveScan {
    const NameEntry* handle;
    bool bad;
} RmwMoveScan;

static void rmw_move_handle_cb(AstNode* child, void* opaque) {
    RmwMoveScan* scan = (RmwMoveScan*)opaque;
    if (scan->bad || !child) return;
    if (child->node_type == AST_NODE_MEMBER_EXPR || child->node_type == AST_NODE_INDEX_EXPR) {
        // a read through the handle: only its key may still name h
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)child;
        AstNode* object = ast_unwrap_primary(field->object);
        if (object && object->node_type == AST_NODE_IDENT &&
                ((LambdaAstIdentNode*)object)->entry == scan->handle) {
            if (child->node_type == AST_NODE_INDEX_EXPR &&
                    rmw_subtree_uses_entry(field->field, scan->handle)) {
                scan->bad = true;
            }
            return;
        }
    }
    if (child->node_type == AST_NODE_IDENT) {
        // any other mention can escape or rebind the handle
        if (((LambdaAstIdentNode*)child)->entry == scan->handle) scan->bad = true;
        return;
    }
    ast_visit_lambda_children(child, rmw_move_handle_cb, opaque);
}

static bool rmw_moves_out(AstNode* stmt_node, RmwBorrowCtx* c) {
    for (AstNode* n = stmt_node->next; n; n = n->next) {
        AstNode* stmt = ast_unwrap_primary(n);
        if (!stmt) return false;
        if (stmt->node_type == AST_NODE_INDEX_ASSIGN_STAM ||
                stmt->node_type == AST_NODE_MEMBER_ASSIGN_STAM) {
            LambdaAstAssignNode* as = (LambdaAstAssignNode*)stmt;
            AstCowPath target = {};
            if (!ast_collect_cow_path(&target, as->object)) return false;
            LambdaAstIdentNode* target_root = target.root &&
                    target.root->node_type == AST_NODE_IDENT
                ? (LambdaAstIdentNode*)target.root : NULL;
            if (!target_root) return false;
            if (target_root->entry == c->handle) return false;   // write through h
            bool same_place = target_root->entry == c->root && as->key &&
                !as->key->next && target.count == c->path->count - 1;
            for (int i = 0; same_place && i < target.count; i++) {
                same_place = ast_cow_path_segment_equal(target.segment[i], target.is_member[i],
                    c->path->segment[i], c->path->is_member[i]);
            }
            int last = c->path->count - 1;
            if (same_place && ast_cow_path_segment_equal(as->key,
                    stmt->node_type == AST_NODE_MEMBER_ASSIGN_STAM,
                    c->path->segment[last], c->path->is_member[last])) {
                // the overwrite: its value may not keep h in the place
                if (rmw_subtree_uses_entry(as->value, c->handle)) return false;
                rmw_check_expr(as->value, c);
                return !c->bad;
            }
        }
        // anything else runs with both references alive: it may read
        // through h and use the root's siblings, and nothing more
        switch (stmt->node_type) {
        case AST_NODE_VAR_STAM: case AST_NODE_LET_STAM:
        case AST_NODE_ASSIGN_STAM: case AST_NODE_INDEX_ASSIGN_STAM:
        case AST_NODE_MEMBER_ASSIGN_STAM:
            break;
        default:
            return false;   // no branches, loops or bare expressions
        }
        if (stmt->node_type == AST_NODE_ASSIGN_STAM &&
                ((AstAssignStamNode*)stmt)->target_entry == c->handle) {
            return false;
        }
        rmw_check_stmt(n, NULL, c);
        if (c->bad) return false;
        RmwMoveScan scan = {c->handle, false};
        rmw_move_handle_cb(n, &scan);
        if (scan.bad) return false;
    }
    return false;
}

// CW36 / D5.4.4: store-backs inside branches. When no store-back follows
// the bind in its own list (splay's `var left = node.left` written and stored
// back inside sibling `if`s), the region is walked path by path with two
// facts per path:
//   LIVE  -- the handle may still hold the borrowed leaf unmarked, so the
//            root may be observed only if the handle can no longer write it;
//   DIRTY -- the handle may have written that leaf in place without storing
//            it back, so the root may not be observed and the path may not
//            leave the region (return, or the end of the bind's list).
// A store-back clears both. It is FINAL when nothing after it names the
// handle; a final store-back skips capture (cow_borrow_release), a non-final
// one keeps the ordinary capture, whose share-mark makes every later write
// through the handle or the root copy (condition 4). Loops that name the
// handle, plain rebinds of the handle and every other mention of it outside
// a read, a write through it or a `var` argument refuse the bind.
enum { RMW_LIVE = 1, RMW_DIRTY = 2, RMW_UNREACHABLE = 4 };

typedef struct RmwCont {
    const struct RmwCont* parent;
    AstNode* rest;   // the statements after the current one in its list
} RmwCont;

static int rmw_state_join(int a, int b) {
    if (a & RMW_UNREACHABLE) return b;
    if (b & RMW_UNREACHABLE) return a;
    return a | b;
}

// a declaration inside `top` binding a mutated place copy of the handle's
// path: that copy may itself borrow, writing the handle's leaf in place
typedef struct RmwNestedScan {
    const NameEntry* handle;
    bool found;
} RmwNestedScan;

static void rmw_nested_handle_cb(AstNode* child, void* opaque) {
    RmwNestedScan* scan = (RmwNestedScan*)opaque;
    if (scan->found || !child) return;
    if (child->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)child;
        AstIdentNode* root = ast_compound_root_ident(named->init);
        if (root && root->entry == scan->handle && named->entry &&
                named->entry->is_place_copy && named->entry->place_copy_mutated) {
            scan->found = true;
            return;
        }
    }
    ast_visit_lambda_children(child, rmw_nested_handle_cb, opaque);
}

static bool rmw_stmt_writes_handle(AstNode* node, RmwBorrowCtx* c) {
    if (!node) return false;
    if (ast_body_may_write_entry(node, c->handle, true, node->next)) return true;
    RmwNestedScan scan = {c->handle, false};
    rmw_nested_handle_cb(node, &scan);
    return scan.found;
}

static bool rmw_cont_names_handle(const RmwCont* k, RmwBorrowCtx* c) {
    for (; k; k = k->parent) {
        for (AstNode* n = k->rest; n; n = n->next) {
            if (rmw_subtree_uses_entry(n, c->handle)) return true;
        }
    }
    return false;
}

static bool rmw_cont_writes_handle(const RmwCont* k, RmwBorrowCtx* c) {
    for (; k; k = k->parent) {
        for (AstNode* n = k->rest; n; n = n->next) {
            if (rmw_stmt_writes_handle(n, c)) return true;
        }
    }
    return false;
}

// the `var` parameter flags of a statically known procedure callee, walked in
// step with the call's arguments
static AstNamedNode* rmw_callee_params(LambdaAstCallNode* call) {
    AstFuncNode* callee = direct_pn_callee(call);
    return callee ? callee->param : NULL;
}

// Is every mention of the handle in `top` one the walk models? Reads through
// it, writes through it, and a bare `var` argument of a known procedure are;
// a bare mention anywhere else could alias or rebind the leaf.
typedef struct RmwUseScan {
    RmwBorrowCtx* c;
    bool bad;
} RmwUseScan;

static void rmw_use_scan(AstNode* node, RmwUseScan* scan);

static void rmw_use_cb(AstNode* child, void* opaque) {
    RmwUseScan* scan = (RmwUseScan*)opaque;
    if (scan->bad || !child) return;
    const NameEntry* handle = scan->c->handle;
    switch (child->node_type) {
    case AST_NODE_IDENT:
        if (((LambdaAstIdentNode*)child)->entry == handle) scan->bad = true;
        return;
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)child;
        AstNode* object = ast_unwrap_primary(field->object);
        if (object && object->node_type == AST_NODE_IDENT &&
                ((LambdaAstIdentNode*)object)->entry == handle) {
            if (child->node_type == AST_NODE_INDEX_EXPR) rmw_use_scan(field->field, scan);
            return;
        }
        break;
    }
    case AST_NODE_INDEX_ASSIGN_STAM: case AST_NODE_MEMBER_ASSIGN_STAM: {
        LambdaAstAssignNode* as = (LambdaAstAssignNode*)child;
        AstCowPath target = {};
        if (ast_collect_cow_path(&target, as->object) && target.root &&
                target.root->node_type == AST_NODE_IDENT &&
                ((LambdaAstIdentNode*)target.root)->entry == handle) {
            // a write through the handle: only its keys and value remain
            for (int i = 0; i < target.count; i++) {
                if (!target.is_member[i]) rmw_use_scan(target.segment[i], scan);
            }
            if (child->node_type == AST_NODE_INDEX_ASSIGN_STAM) rmw_use_scan(as->key, scan);
            rmw_use_scan(as->value, scan);
            return;
        }
        break;
    }
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)child;
        AstNamedNode* param = rmw_callee_params(call);
        for (AstNode* arg = call->argument; arg; arg = arg->next) {
            AstNode* bare = ast_unwrap_primary(arg);
            TypeParam* pt = param ? (TypeParam*)((AstNode*)param)->type : NULL;
            bool bare_handle = bare && bare->node_type == AST_NODE_IDENT &&
                ((LambdaAstIdentNode*)bare)->entry == handle;
            bool var_handle = bare_handle && pt && pt->is_var_param;
            // Tune29 §19.1 (D5.4.4): a plain argument the procedure only
            // reads, or keeps a part of, never observes an in-place write.
            // A returned part is share-marked at the call site on both tiers
            // (LR12-11), and a part stored elsewhere is captured (S9.3.1), so
            // a later write through the handle detaches it. Only a callee
            // that may keep the leaf itself is refused. Named arguments break
            // the positional pairing and stay refused.
            bool read_handle = bare_handle && pt && !pt->is_var_param &&
                arg->node_type != AST_NODE_NAMED_ARG && param->entry &&
                !param->entry->cow_param_root_retained;
            if (!var_handle && !read_handle) rmw_use_scan(arg, scan);
            if (param) param = (AstNamedNode*)((AstNode*)param)->next;
        }
        rmw_use_scan(call->function, scan);
        return;
    }
    case AST_NODE_ASSIGN_STAM: {
        AstAssignStamNode* as = (AstAssignStamNode*)child;
        if (as->target_entry != handle) break;
        // only `h = p(..., h, ...)` with h at a `var` position: the callee
        // wrote through the handle's home and the result is what it holds
        AstNode* value = ast_unwrap_primary(as->value);
        LambdaAstCallNode* call = value && value->node_type == AST_NODE_CALL_EXPR
            ? (LambdaAstCallNode*)value : NULL;
        AstNamedNode* param = call ? rmw_callee_params(call) : NULL;
        bool passes_home = false;
        for (AstNode* arg = call ? call->argument : NULL; arg && param;
                arg = arg->next, param = (AstNamedNode*)((AstNode*)param)->next) {
            AstNode* bare = ast_unwrap_primary(arg);
            TypeParam* pt = (TypeParam*)((AstNode*)param)->type;
            if (bare && bare->node_type == AST_NODE_IDENT &&
                    ((LambdaAstIdentNode*)bare)->entry == handle && pt && pt->is_var_param) {
                passes_home = true;
            }
        }
        if (!passes_home) {
            scan->bad = true;
            return;
        }
        rmw_use_scan(as->value, scan);
        return;
    }
    default:
        break;
    }
    ast_visit_lambda_children(child, rmw_use_cb, opaque);
}

static void rmw_use_scan(AstNode* node, RmwUseScan* scan) {
    if (!node || scan->bad) return;
    rmw_use_cb(node, scan);
}

static bool rmw_handle_uses_modelled(AstNode* node, RmwBorrowCtx* c) {
    RmwUseScan scan = {c, false};
    rmw_use_scan(node, &scan);
    return !scan.bad;
}

static int rmw_walk_chain(AstNode* head, int state, const RmwCont* k, RmwBorrowCtx* c);

// an ordinary statement or expression: model its handle uses, check it with
// the root observable only where no in-place write can follow, then record
// whether it wrote through the handle
static int rmw_walk_plain(AstNode* node, AstNode* stmt, int state, const RmwCont* k,
        RmwBorrowCtx* c) {
    if (!rmw_handle_uses_modelled(stmt, c)) {
        c->bad = true;
        return state;
    }
    bool writes = rmw_stmt_writes_handle(node, c);
    c->root_free = !(state & RMW_DIRTY) &&
        !((state & RMW_LIVE) && (writes || rmw_cont_writes_handle(k, c)));
    rmw_check_expr(stmt, c);
    c->root_free = false;
    if (writes && (state & RMW_LIVE)) state |= RMW_DIRTY;
    return state;
}

static int rmw_walk_stmt(AstNode* node, int state, const RmwCont* k, RmwBorrowCtx* c) {
    AstNode* stmt = ast_unwrap_primary(node);
    if (!stmt || c->bad || (state & RMW_UNREACHABLE)) return state;
    if (rmw_is_storeback(stmt, c)) {
        if (c->storeback_count >= RMW_MAX_STOREBACKS) {
            c->bad = true;
            return state;
        }
        if (!rmw_cont_names_handle(k, c)) {
            c->storebacks[c->storeback_count++] = (LambdaAstAssignNode*)stmt;
        }
        return 0;
    }
    switch (stmt->node_type) {
    case AST_NODE_RETURN_STAM: {
        if (state & RMW_DIRTY) {
            c->bad = true;
            return state;
        }
        AstNode* value = ((AstReturnNode*)stmt)->value;
        if (value) {
            if ((state & RMW_LIVE) && rmw_subtree_uses_entry(value, c->handle)) {
                c->bad = true;
                return state;
            }
            // nothing runs after the return, so the root is observable
            rmw_walk_plain(value, value, 0, NULL, c);
        }
        return RMW_UNREACHABLE;
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* ifn = (AstIfNode*)stmt;
        if (!rmw_handle_uses_modelled(ifn->cond, c)) {
            c->bad = true;
            return state;
        }
        bool writes = rmw_stmt_writes_handle(node, c);
        c->root_free = !(state & RMW_DIRTY) &&
            !((state & RMW_LIVE) && (writes || rmw_cont_writes_handle(k, c)));
        rmw_check_expr(ifn->cond, c);
        c->root_free = false;
        if (c->bad) return state;
        if (rmw_stmt_writes_handle(ifn->cond, c) && (state & RMW_LIVE)) state |= RMW_DIRTY;
        int then_state = rmw_walk_chain(ifn->then, state, k, c);
        int else_state = ifn->otherwise ? rmw_walk_chain(ifn->otherwise, state, k, c) : state;
        return rmw_state_join(then_state, else_state);
    }
    case AST_NODE_BLOCK:
        return rmw_walk_chain(((AstBlockNode*)stmt)->statements, state, k, c);
    case AST_NODE_CONTENT: case AST_NODE_SEQ:
        return rmw_walk_chain(((AstArrayNode*)stmt)->item, state, k, c);
    case AST_NODE_LIST:
        return rmw_walk_chain(((AstListNode*)stmt)->item, state, k, c);
    case AST_NODE_LOOP: case AST_NODE_FOR_EXPR:
    case AST_NODE_FOR_OF_STAM: case AST_NODE_FOR_IN_STAM:
        // a loop would need a fixpoint; one that names the handle refuses
        if (rmw_subtree_uses_entry(stmt, c->handle)) {
            c->bad = true;
            return state;
        }
        return rmw_walk_plain(node, stmt, state, k, c);
    default:
        return rmw_walk_plain(node, stmt, state, k, c);
    }
}

static int rmw_walk_chain(AstNode* head, int state, const RmwCont* k, RmwBorrowCtx* c) {
    for (AstNode* node = head; node && !c->bad; node = node->next) {
        RmwCont here = {k, node->next};
        state = rmw_walk_stmt(node, state, &here, c);
    }
    return state;
}

static bool rmw_branch_local(AstNode* stmt_node, RmwBorrowCtx* c) {
    c->storeback_count = 0;
    c->bad = false;
    RmwCont region = {NULL, NULL};
    int state = rmw_walk_chain(stmt_node->next, RMW_LIVE, &region, c);
    // the bind's list ends the handle's scope: nothing may be left unstored
    return !c->bad && !(state & RMW_DIRTY);
}

static void rmw_try_branch_local(AstNode* stmt_node, RmwBorrowCtx* c) {
    // the straight-line attempt may have left keys and marks behind; the
    // walk re-derives everything it needs from the region
    c->loop_depth = 0;
    c->handle_named = false;
    if (!rmw_branch_local(stmt_node, c)) return;
    c->handle->cow_borrow_lowered = true;
    for (int i = 0; i < c->storeback_count; i++) {
        c->storebacks[i]->cow_borrow_release = true;
    }
}

static void rmw_try_candidate(AstNode* stmt_node) {
    AstVarDeclNode* decl = (AstVarDeclNode*)ast_unwrap_primary(stmt_node);
    if (!decl || decl->node_type != AST_NODE_VAR_STAM) return;
    AstNode* d = decl->declarations;
    if (!d || d->next || d->node_type != AST_NODE_VARIABLE_DECLARATOR) return;
    LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)d;
    NameEntry* handle = named->entry;
    if (!handle || !handle->is_place_copy || !handle->place_copy_mutated ||
            !named->init) {
        return;
    }
    if (named->declared_type) {
        // An invariant annotation preserves the borrowed place's
        // representation: the same array contract, or the same nominal record
        // with the same optionality (D4.2.5). A converting/different
        // contract must retain snapshot admission.
        Type* source_contract = declared_compound_destination_type(NULL, named->init, NULL);
        Type* source_map = lambda_type_nonnull_map_contract(source_contract);
        bool same_record = source_map &&
            source_map == lambda_type_nonnull_map_contract(named->declared_type) &&
            lambda_type_accepts_null(source_contract) ==
                lambda_type_accepts_null(named->declared_type);
        if (!source_contract || (!same_record && !lambda_array_contract_compatible(
                source_contract, named->declared_type, true))) return;
    }
    AstCowPath path = {};
    if (!ast_collect_cow_path(&path, named->init) || path.count < 1 ||
            path.count > RMW_MAX_LINKS || !path.root ||
            path.root->node_type != AST_NODE_IDENT) {
        return;
    }
    NameEntry* root = ((LambdaAstIdentNode*)path.root)->entry;
    if (!root || root == handle || !root->is_mutable) return;
    if (root->is_parameter && !root->is_var_param) return;
    if (lambda_binding_fields(root).view_base) return;
    RmwBorrowCtx c = {};
    c.root = root;
    c.handle = handle;
    c.path = &path;
    for (int i = 0; i < path.count; i++) {
        if (path.is_member[i]) {
            AstNode* seg = ast_unwrap_primary(path.segment[i]);
            if (!seg || seg->node_type != AST_NODE_IDENT) return;
        } else if (!rmw_key_is_stable(path.segment[i], &c)) {
            return;
        }
    }
    if (rmw_is_key_ident(&c, handle) || rmw_is_key_ident(&c, root)) return;
    AstNode* last = NULL;
    for (AstNode* n = stmt_node->next; n; n = n->next) {
        if (rmw_is_storeback(n, &c)) last = n;
    }
    if (!last) {
        if (rmw_moves_out(stmt_node, &c)) {
            handle->cow_borrow_lowered = true;
            return;
        }
        rmw_try_branch_local(stmt_node, &c);
        return;
    }
    bool setup = true;
    AstNode* prev = stmt_node;
    for (AstNode* n = stmt_node->next; n != last && !c.bad; prev = n, n = n->next) {
        rmw_check_stmt(n, prev, &c, setup);
        if (setup) rmw_check_setup(n, &setup);
        if (!c.handle_named && rmw_subtree_uses_entry(ast_unwrap_primary(n), handle)) {
            c.handle_named = true;
        }
    }
    bool straight = !c.bad && c.storeback_count < RMW_MAX_STOREBACKS;
    if (straight) {
        c.storebacks[c.storeback_count++] = (LambdaAstAssignNode*)ast_unwrap_primary(last);
        for (AstNode* n = last->next; n && straight; n = n->next) {
            if (rmw_subtree_uses_entry(n, handle)) straight = false;
        }
    }
    if (!straight) {
        rmw_try_branch_local(stmt_node, &c);
        return;
    }
    handle->cow_borrow_lowered = true;
    for (int i = 0; i < c.storeback_count; i++) {
        c.storebacks[i]->cow_borrow_release = true;
    }
}

// every statement list of the body except nested function bodies (which
// close with their own FUNCTION_END)
static void rmw_discover_chain(AstNode* head) {
    for (AstNode* node = head; node; node = node->next) {
        AstNode* stmt = ast_unwrap_primary(node);
        if (!stmt) continue;
        switch (stmt->node_type) {
        case AST_NODE_VAR_STAM:
            rmw_try_candidate(node);
            break;
        case AST_NODE_IF_EXPR:
            rmw_discover_chain(((AstIfNode*)stmt)->then);
            rmw_discover_chain(((AstIfNode*)stmt)->otherwise);
            break;
        case AST_NODE_BLOCK:
            rmw_discover_chain(((AstBlockNode*)stmt)->statements);
            break;
        case AST_NODE_CONTENT: case AST_NODE_SEQ:
            rmw_discover_chain(((AstArrayNode*)stmt)->item);
            break;
        case AST_NODE_LIST:
            rmw_discover_chain(((AstListNode*)stmt)->item);
            break;
        case AST_NODE_LOOP:
            rmw_discover_chain(((AstLoopControlNode*)stmt)->body);
            break;
        default:
            break;
        }
    }
}

static void lambda_ast_lower_rmw_borrows(AstFuncNode* fn) {
    if (!fn || ((AstNode*)fn)->node_type != AST_NODE_PROC || !fn->body) return;
    // the body carrier itself is a statement-list node; discover through it
    rmw_discover_chain(fn->body);
}

// ---------------------------------------------------------------------------
// T29-1 / CW37 (D5.4.4, COW §11.14): synthesized place handles.
//
// A record place P = root.s1[.s2] spelled in several statements of a `pn`
// body is navigated once. The first unconditional read `P.f` in a statement
// that spells P nowhere else BINDS the handle; later statements that spell P
// only as `P.f` (read) or `P.f... = v` (write) USE it. A handle carries four
// facts -- identity, layout, presence, uniqueness -- that hold while the place
// and its ownership are unchanged. The events that may change them are the
// COW record's Appendix D table, applied conservatively: anything this walk
// does not recognise as a keep row ends the handle. A handle written through
// binds by un-sharing its spine and leaf (S9.2.2), so no later write through
// any spelling can detach the leaf under it.
//
// Scope: statement lists, `if` arms (a bind inside an arm dies with it), and
// condition loops (a handle bound before the loop survives only if nothing in
// the loop kills it; a bind in the body is redone each iteration). `for`
// statements are opaque. Roots are declared, non-optional record `var` locals
// or `var` parameters with no CW34 named borrow (whose in-place writes this
// walk cannot see).
// ---------------------------------------------------------------------------
enum { PH_MAX_LIVE = 16, PH_MAX_USES = 64, PH_MAX_EXCLUDED = 16, PH_MAX_LINKS = 2 };

typedef struct PlaceHandle {
    LambdaAstFieldNode* bind;
    AstCowPath path;
    NameEntry* root;
    RmwBorrowCtx keys;          // only key_idents/key_ident_count are used
    uint16_t slot;
    int uses;
    bool writing;
    bool read_call_crossed;
    struct PlaceHandle* next;
} PlaceHandle;

typedef struct PlaceHandleState {
    PlaceHandle* live[PH_MAX_LIVE];
    int count;
} PlaceHandleState;

typedef struct PlaceHandleCtx {
    Pool* pool;
    AstFuncNode* fn;
    uint16_t next_slot;
    PlaceHandle* all;
    NameEntry* excluded[PH_MAX_EXCLUDED];
    int excluded_count;
    bool overflow;
} PlaceHandleCtx;

// one spelling found by a statement scan
typedef struct PlaceHandleUse {
    LambdaAstFieldNode* node;
    bool write;
    bool conditional;
} PlaceHandleUse;

typedef struct PlaceHandleScan {
    PlaceHandle* h;
    PlaceHandleUse uses[PH_MAX_USES];
    int use_count;
    int conditional;
    bool kill;
} PlaceHandleScan;

static bool ph_path_prefix(const AstCowPath* path, const AstCowPath* prefix) {
    if (path->count < prefix->count || !path->root || !prefix->root) return false;
    for (int i = 0; i < prefix->count; i++) {
        if (!ast_cow_path_segment_equal(path->segment[i], path->is_member[i],
                prefix->segment[i], prefix->is_member[i])) {
            return false;
        }
    }
    return true;
}

static NameEntry* ph_path_root(const AstCowPath* path) {
    AstNode* root = path->root;
    return root && root->node_type == AST_NODE_IDENT ? ((LambdaAstIdentNode*)root)->entry : NULL;
}

// the node spelling the first `count` segments of the chain ending at `node`
static LambdaAstFieldNode* ph_chain_node(AstNode* node, int total, int count) {
    AstNode* current = ast_unwrap_primary(node);
    for (int i = total; i > count && current; i--) {
        if (current->node_type != AST_NODE_MEMBER_EXPR &&
                current->node_type != AST_NODE_INDEX_EXPR) return NULL;
        current = ast_unwrap_primary(((LambdaAstFieldNode*)current)->object);
    }
    return current && (current->node_type == AST_NODE_MEMBER_EXPR ||
        current->node_type == AST_NODE_INDEX_EXPR) ? (LambdaAstFieldNode*)current : NULL;
}

static bool ph_root_eligible(PlaceHandleCtx* ctx, NameEntry* root) {
    if (!root || !root->is_mutable || lambda_binding_fields(root).view_base || root->type_widened) return false;
    if (root->is_parameter && !root->is_var_param) return false;
    if (!root->has_type_annotation || !root->declared_type) return false;
    Type* declared = root->declared_type;
    if (lambda_type_accepts_null(declared)) return false;
    Type* record = lambda_type_nonnull_map_contract(declared);
    if (record != declared || !record || record == &TYPE_MAP ||
            record->type_id != LMD_TYPE_MAP || !((TypeMap*)record)->is_trusted_contract) {
        return false;
    }
    for (int i = 0; i < ctx->excluded_count; i++) {
        if (ctx->excluded[i] == root) return false;
    }
    return true;
}

// P must be a short stable path whose declared contract is a trusted record
static bool ph_path_eligible(PlaceHandleCtx* ctx, AstNode* node, PlaceHandle* out) {
    AstCowPath path = {};
    if (!ast_collect_cow_path(&path, node) || path.count < 1 ||
            path.count > PH_MAX_LINKS) {
        return false;
    }
    NameEntry* root = ph_path_root(&path);
    if (!ph_root_eligible(ctx, root)) return false;
    RmwBorrowCtx keys = {};
    for (int i = 0; i < path.count; i++) {
        if (path.is_member[i]) {
            AstNode* segment = ast_unwrap_primary(path.segment[i]);
            if (!segment || segment->node_type != AST_NODE_IDENT) return false;
        } else if (!rmw_key_is_stable(path.segment[i], &keys)) {
            return false;
        }
    }
    if (rmw_is_key_ident(&keys, root)) return false;
    Type* contract = declared_compound_destination_type(NULL, node, NULL);
    Type* record = lambda_type_nonnull_map_contract(contract);
    if (!record || record == &TYPE_MAP || record->type_id != LMD_TYPE_MAP ||
            !((TypeMap*)record)->is_trusted_contract) {
        return false;
    }
    out->path = path;
    out->root = root;
    out->keys = keys;
    return true;
}

static void ph_record_use(PlaceHandleScan* scan, LambdaAstFieldNode* node, bool write) {
    if (!node || (write && scan->h->read_call_crossed)) {
        scan->kill = true;
        return;
    }
    if (scan->use_count >= PH_MAX_USES) {
        scan->kill = true;
        return;
    }
    scan->uses[scan->use_count].node = node;
    scan->uses[scan->use_count].write = write;
    scan->uses[scan->use_count].conditional = scan->conditional > 0;
    scan->use_count++;
}

static void ph_scan_node(AstNode* node, PlaceHandleScan* scan);

static void ph_scan_cb(AstNode* child, void* opaque) {
    PlaceHandleScan* scan = (PlaceHandleScan*)opaque;
    if (!child || scan->kill) return;
    ph_scan_node(child, scan);
}

static void ph_scan_children(AstNode* node, PlaceHandleScan* scan) {
    ast_visit_lambda_children(node, ph_scan_cb, scan);
}

// A direct pure callee with a plain, unwritten parameter cannot replace its
// caller's root or key. Retention may share the value, so only reads survive
// this edge (D5.4.4, S9.1.2).
static bool ph_call_preserves_read(PlaceHandleScan* scan, LambdaAstCallNode* call) {
    AstNode* function = ast_unwrap_primary(call->function);
    NameEntry* function_entry = function && function->node_type == AST_NODE_IDENT
        ? ((LambdaAstIdentNode*)function)->entry : NULL;
    AstFuncNode* callee = function && function->node_type == AST_NODE_IDENT
        ? ast_direct_call_function(call) : NULL;
    if (!function_entry || function_entry->is_mutable ||
            function_entry->type_widened || !callee ||
            ((AstNode*)callee)->node_type != AST_NODE_FUNC ||
            callee->captures || !callee->body || callee->is_async ||
            callee->is_generator) return false;
    AstNamedNode* param = callee->param;
    bool affected = false;
    for (AstNode* arg = call->argument; arg; arg = arg->next) {
        AstNode* bare = ast_unwrap_primary(arg);
        if (!param || !bare || bare->node_type == AST_NODE_NAMED_ARG ||
                bare->node_type == AST_NODE_SPREAD) return false;
        NameEntry* binding = bare->node_type == AST_NODE_IDENT
            ? ((LambdaAstIdentNode*)bare)->entry : NULL;
        bool names_key = binding && rmw_is_key_ident(&scan->h->keys, binding);
        if (binding == scan->h->root || names_key) {
            TypeParam* type = lambda_type_param(param->type);
            if (!type || type->is_var_param || !param->entry ||
                    ast_body_may_write_entry(callee->body, param->entry, true))
                return false;
            affected = true;
        } else {
            // Other arguments must be effect-free leaves; a compound
            // expression could run a procedure before the pure call begins.
            if (bare->node_type != AST_NODE_IDENT &&
                    bare->node_type != AST_NODE_LITERAL &&
                    bare->node_type != AST_NODE_PRIMARY) return false;
        }
        param = (AstNamedNode*)param->next;
    }
    if (!affected || param) return false;
    scan->h->read_call_crossed = true;
    return true;
}

// index keys of the segments after `from` are ordinary expressions
static void ph_scan_keys(const AstCowPath* path, int from, PlaceHandleScan* scan) {
    for (int i = from; i < path->count && !scan->kill; i++) {
        if (!path->is_member[i]) ph_scan_node(path->segment[i], scan);
    }
}

// a place `path` (possibly the target of a write) rooted at the handle's root
static void ph_scan_place(AstNode* chain, const AstCowPath* path, bool write,
        bool field_write, PlaceHandleScan* scan) {
    PlaceHandle* h = scan->h;
    int n = h->path.count;
    if (ph_path_prefix(path, &h->path)) {
        if (path->count == n) {
            // the place itself: `P.f = v` is a field write through the handle;
            // a bare P (a value, an argument, a store target) ends it
            if (field_write) ph_record_use(scan, ph_chain_node(chain, n, n), true);
            else scan->kill = true;
            return;
        }
        ph_record_use(scan, ph_chain_node(chain, path->count, n), write);
        ph_scan_keys(path, n, scan);
        return;
    }
    if (ph_path_prefix(&h->path, path)) {
        scan->kill = true;   // a proper prefix of P: the container itself
        return;
    }
    // a sibling slot of the root is a different place (D5.4.4)
    if (path->count >= 1 && path->is_member[0] && h->path.is_member[0] &&
            !ast_cow_path_segment_equal(path->segment[0], true, h->path.segment[0], true)) {
        ph_scan_keys(path, 0, scan);
        return;
    }
    scan->kill = true;
}

static void ph_scan_node(AstNode* node, PlaceHandleScan* scan) {
    if (!node || scan->kill) return;
    PlaceHandle* h = scan->h;
    switch (node->node_type) {
    case AST_NODE_IDENT: {
        NameEntry* entry = ((LambdaAstIdentNode*)node)->entry;
        if (entry == h->root) scan->kill = true;   // the bare root
        return;
    }
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        AstCowPath path = {};
        if (ast_collect_cow_path(&path, node) && ph_path_root(&path) == h->root) {
            ph_scan_place(node, &path, false, false, scan);
            return;
        }
        break;
    }
    case AST_NODE_MEMBER_ASSIGN_STAM: case AST_NODE_INDEX_ASSIGN_STAM: {
        LambdaAstAssignNode* as = (LambdaAstAssignNode*)node;
        AstCowPath path = {};
        if (as->key && !as->key->next && ast_collect_cow_path(&path, as->object) &&
                ph_path_root(&path) == h->root) {
            // evaluate the value first, as the store does
            ph_scan_node(as->value, scan);
            if (scan->kill) return;
            if (path.count >= AST_COW_PATH_MAX) {
                scan->kill = true;
                return;
            }
            bool member = node->node_type == AST_NODE_MEMBER_ASSIGN_STAM;
            if (!member) ph_scan_node(as->key, scan);
            // the object spells a place; the store writes one level below it
            if (path.count == h->path.count && ph_path_prefix(&path, &h->path)) {
                // `P.f = v` or `P[k] = v`: a field store through the handle
                ph_record_use(scan, ph_chain_node(as->object, path.count, path.count), true);
                return;
            }
            path.segment[path.count] = as->key;
            path.is_member[path.count] = member;
            path.count++;
            // a store whose target is P itself or a prefix replaces the place
            if (path.count <= h->path.count && ph_path_prefix(&h->path, &path)) {
                scan->kill = true;
                return;
            }
            if (path.count > h->path.count && ph_path_prefix(&path, &h->path)) {
                ph_record_use(scan, ph_chain_node(as->object, path.count - 1,
                    h->path.count), true);
                ph_scan_keys(&path, h->path.count, scan);
                return;
            }
            if (path.is_member[0] && h->path.is_member[0] &&
                    !ast_cow_path_segment_equal(path.segment[0], true, h->path.segment[0], true)) {
                ph_scan_keys(&path, 0, scan);
                return;
            }
            scan->kill = true;
            return;
        }
        break;
    }
    case AST_NODE_ASSIGN_STAM: {
        NameEntry* target = ((AstAssignStamNode*)node)->target_entry;
        if (target && (target == h->root || rmw_is_key_ident(&h->keys, target))) {
            scan->kill = true;
            return;
        }
        break;
    }
    case AST_NODE_CALL_EXPR: {
        if (ph_call_preserves_read(scan, (LambdaAstCallNode*)node)) return;
        // a key may be written through `var`; a place under the root may be
        // borrowed by the callee (CW25) -- both end the handle
        for (AstNode* arg = ((LambdaAstCallNode*)node)->argument; arg; arg = arg->next) {
            AstNode* bare = ast_unwrap_primary(arg);
            if (!bare) continue;
            if (bare->node_type == AST_NODE_IDENT &&
                    rmw_is_key_ident(&h->keys, ((LambdaAstIdentNode*)bare)->entry)) {
                scan->kill = true;
                return;
            }
            if ((bare->node_type == AST_NODE_MEMBER_EXPR ||
                    bare->node_type == AST_NODE_INDEX_EXPR) &&
                    rmw_subtree_uses_entry(bare, h->root)) {
                scan->kill = true;
                return;
            }
        }
        break;
    }
    case AST_NODE_FUNC: case AST_NODE_PROC: case AST_NODE_FUNC_EXPR:
    case AST_NODE_ARROW_FUNC: case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: case AST_NODE_RAISE_STAM:
    case AST_NODE_RAISE_EXPR: case AST_NODE_START: case AST_NODE_TRY_STAM:
        scan->kill = true;
        return;
    case AST_NODE_UNARY:
        if (((AstUnaryNode*)node)->op == OPERATOR_PROPAGATE) {
            scan->kill = true;
            return;
        }
        break;
    case AST_NODE_BINARY: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        if (binary->op == OPERATOR_AND || binary->op == OPERATOR_OR) {
            ph_scan_node(binary->left, scan);
            scan->conditional++;
            ph_scan_node(binary->right, scan);
            scan->conditional--;
            return;
        }
        break;
    }
    case AST_NODE_IF_EXPR: case AST_NODE_MATCH_EXPR: case AST_NODE_PIPE:
        scan->conditional++;
        ph_scan_children(node, scan);
        scan->conditional--;
        return;
    case AST_NODE_LOOP: case AST_NODE_FOR_EXPR:
    case AST_NODE_FOR_OF_STAM: case AST_NODE_FOR_IN_STAM:
        // a loop inside an expression runs its body an unknown number of times
        if (rmw_subtree_uses_entry(node, h->root)) scan->kill = true;
        return;
    default:
        break;
    }
    ph_scan_children(node, scan);
}

static void ph_scan_statement(AstNode* stmt, PlaceHandle* h, PlaceHandleScan* scan) {
    memset(scan, 0, sizeof(*scan));
    scan->h = h;
    ph_scan_node(stmt, scan);
}

static void ph_state_remove(PlaceHandleState* state, int index) {
    state->live[index] = state->live[--state->count];
}

// the bind must not sit inside a node another handle already answers for
static bool ph_node_shadowed(LambdaAstFieldNode* node, LambdaAstFieldNode** annotated, int count) {
    for (int i = 0; i < count; i++) {
        AstNode* current = (AstNode*)annotated[i];
        while (current && (current->node_type == AST_NODE_MEMBER_EXPR ||
                current->node_type == AST_NODE_INDEX_EXPR)) {
            if (current != (AstNode*)annotated[i] && current == (AstNode*)node) return true;
            current = ast_unwrap_primary(((LambdaAstFieldNode*)current)->object);
        }
    }
    return false;
}

typedef struct PhCandidateScan {
    LambdaAstFieldNode* found[PH_MAX_USES];
    int count;
} PhCandidateScan;

static void ph_candidate_cb(AstNode* child, void* opaque) {
    PhCandidateScan* scan = (PhCandidateScan*)opaque;
    if (!child) return;
    switch (child->node_type) {
    case AST_NODE_FUNC: case AST_NODE_PROC: case AST_NODE_FUNC_EXPR:
    case AST_NODE_ARROW_FUNC: case AST_NODE_FOR_EXPR: case AST_NODE_LOOP:
        return;
    case AST_NODE_MEMBER_EXPR: {
        // `P.f`: its object is a candidate place
        LambdaAstFieldNode* member = (LambdaAstFieldNode*)child;
        AstNode* object = ast_unwrap_primary(member->object);
        if (!member->computed && object && (object->node_type == AST_NODE_MEMBER_EXPR ||
                object->node_type == AST_NODE_INDEX_EXPR) && scan->count < PH_MAX_USES) {
            scan->found[scan->count++] = (LambdaAstFieldNode*)object;
        }
        break;
    }
    default:
        break;
    }
    ast_visit_lambda_children(child, ph_candidate_cb, opaque);
}

static void ph_process_list(PlaceHandleCtx* ctx, AstNode* head, PlaceHandleState* state);

static void ph_process_plain(PlaceHandleCtx* ctx, AstNode* node, PlaceHandleState* state) {
    AstNode* stmt = ast_unwrap_primary(node);
    if (!stmt) return;
    LambdaAstFieldNode* annotated[PH_MAX_USES];
    int annotated_count = 0;
    // live handles: a kill ends the handle and annotates nothing here
    for (int i = 0; i < state->count;) {
        PlaceHandle* h = state->live[i];
        PlaceHandleScan scan;
        ph_scan_statement(stmt, h, &scan);
        if (scan.kill) {
            ph_state_remove(state, i);
            continue;
        }
        for (int u = 0; u < scan.use_count; u++) {
            LambdaAstFieldNode* use = scan.uses[u].node;
            use->handle_role = AST_PLACE_HANDLE_USE;
            use->handle_slot = h->slot;
            h->uses++;
            if (scan.uses[u].write) h->writing = true;
            if (annotated_count < PH_MAX_USES) annotated[annotated_count++] = use;
        }
        i++;
    }
    // new handles: one unconditional read spelling, nothing else of P here
    PhCandidateScan found = {{}, 0};
    ph_candidate_cb(stmt, &found);
    for (int c = 0; c < found.count && state->count < PH_MAX_LIVE; c++) {
        LambdaAstFieldNode* place = found.found[c];
        PlaceHandle probe = {};
        if (!ph_path_eligible(ctx, (AstNode*)place, &probe)) continue;
        bool known = false;
        for (int i = 0; i < state->count && !known; i++) {
            known = state->live[i]->root == probe.root &&
                state->live[i]->path.count == probe.path.count &&
                ph_path_prefix(&state->live[i]->path, &probe.path);
        }
        if (known || place->handle_role != AST_PLACE_HANDLE_NONE ||
                ph_node_shadowed(place, annotated, annotated_count)) {
            continue;
        }
        PlaceHandleScan scan;
        ph_scan_statement(stmt, &probe, &scan);
        if (scan.kill || scan.use_count != 1 || scan.uses[0].node != place ||
                scan.uses[0].write || scan.uses[0].conditional) {
            continue;
        }
        if (ctx->next_slot == UINT16_MAX) {
            ctx->overflow = true;
            return;
        }
        PlaceHandle* h = (PlaceHandle*)pool_calloc(ctx->pool, sizeof(PlaceHandle));
        if (!h) return;
        *h = probe;
        h->bind = place;
        h->slot = ++ctx->next_slot;
        h->next = ctx->all;
        ctx->all = h;
        place->handle_role = AST_PLACE_HANDLE_BIND_READ;
        place->handle_slot = h->slot;
        state->live[state->count++] = h;
        if (annotated_count < PH_MAX_USES) annotated[annotated_count++] = place;
    }
}

// does anything in `node` end `h`? (a use is not an end)
static bool ph_subtree_kills(AstNode* node, PlaceHandle* h) {
    // ph_scan_node descends into every child, nested statement lists included
    for (AstNode* item = node; item; item = item->next) {
        PlaceHandleScan scan;
        ph_scan_statement(item, h, &scan);
        if (scan.kill) return true;
    }
    return false;
}

// uses in a loop header (run every iteration): annotate, never bind
static void ph_annotate_header(AstNode* part, PlaceHandleState* state) {
    for (int i = 0; part && i < state->count; i++) {
        PlaceHandleScan scan;
        ph_scan_statement(part, state->live[i], &scan);
        if (scan.kill) continue;   // unreachable: the loop was checked for kills
        for (int u = 0; u < scan.use_count; u++) {
            scan.uses[u].node->handle_role = AST_PLACE_HANDLE_USE;
            scan.uses[u].node->handle_slot = state->live[i]->slot;
            state->live[i]->uses++;
            if (scan.uses[u].write) state->live[i]->writing = true;
        }
    }
}

static void ph_process_stmt(PlaceHandleCtx* ctx, AstNode* node, PlaceHandleState* state) {
    AstNode* stmt = ast_unwrap_primary(node);
    if (!stmt || ctx->overflow) return;
    switch (stmt->node_type) {
    case AST_NODE_IF_EXPR: {
        AstIfNode* ifn = (AstIfNode*)stmt;
        // the condition is evaluated unconditionally before either arm
        if (ifn->cond) ph_process_plain(ctx, ifn->cond, state);
        PlaceHandleState then_state = *state;
        PlaceHandleState else_state = *state;
        ph_process_list(ctx, ifn->then, &then_state);
        ph_process_list(ctx, ifn->otherwise, &else_state);
        // a handle survives the `if` only if both arms kept it
        for (int i = 0; i < state->count;) {
            PlaceHandle* h = state->live[i];
            bool in_then = false, in_else = false;
            for (int k = 0; k < then_state.count; k++) in_then |= then_state.live[k] == h;
            for (int k = 0; k < else_state.count; k++) in_else |= else_state.live[k] == h;
            if (in_then && in_else) i++;
            else ph_state_remove(state, i);
        }
        return;
    }
    case AST_NODE_BLOCK:
        ph_process_list(ctx, ((AstBlockNode*)stmt)->statements, state);
        return;
    case AST_NODE_CONTENT: case AST_NODE_SEQ:
        ph_process_list(ctx, ((AstArrayNode*)stmt)->item, state);
        return;
    case AST_NODE_LIST:
        ph_process_list(ctx, ((AstListNode*)stmt)->item, state);
        return;
    case AST_NODE_LOOP: {
        AstLoopControlNode* loop = (AstLoopControlNode*)stmt;
        for (int i = 0; i < state->count;) {
            PlaceHandle* h = state->live[i];
            bool killed = ph_subtree_kills(loop->init, h) ||
                ph_subtree_kills(loop->test, h) || ph_subtree_kills(loop->update, h) ||
                ph_subtree_kills(loop->body, h);
            if (killed) ph_state_remove(state, i);
            else i++;
        }
        // the header runs every iteration: uses only, no binds
        ph_annotate_header(loop->init, state);
        ph_annotate_header(loop->test, state);
        ph_annotate_header(loop->update, state);
        PlaceHandleState body = *state;
        ph_process_list(ctx, loop->body, &body);
        return;
    }
    case AST_NODE_FOR_EXPR: case AST_NODE_FOR_OF_STAM: case AST_NODE_FOR_IN_STAM:
        for (int i = 0; i < state->count;) {
            if (rmw_subtree_uses_entry(stmt, state->live[i]->root)) ph_state_remove(state, i);
            else i++;
        }
        return;
    default:
        ph_process_plain(ctx, node, state);
        return;
    }
}

static void ph_process_list(PlaceHandleCtx* ctx, AstNode* head, PlaceHandleState* state) {
    for (AstNode* node = head; node && !ctx->overflow; node = node->next) {
        ph_process_stmt(ctx, node, state);
    }
}

// CW34-36 named borrows write their place in place through a name this walk
// does not track; their roots get no synthesized handle
static void ph_exclude_borrow_roots_cb(AstNode* child, AstNode* parent, void* opaque) {
    (void)parent;
    PlaceHandleCtx* ctx = (PlaceHandleCtx*)opaque;
    if (!child) return;
    if (child->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)child;
        if (named->entry && named->entry->cow_borrow_lowered && named->init) {
            AstCowPath path = {};
            NameEntry* root = ast_collect_cow_path(&path, named->init)
                ? ph_path_root(&path) : NULL;
            if (root && ctx->excluded_count < PH_MAX_EXCLUDED) {
                ctx->excluded[ctx->excluded_count++] = root;
            } else if (root) {
                ctx->overflow = true;
            }
        }
    }
    ast_visit_core_children(child, ph_exclude_borrow_roots_cb, opaque);
}

// LR12-10 (S9.1.2, S9.1.3): does the body use a `var` parameter other than as a
// place-path root or an assignment target? Any other use -- a binding, a call
// argument (plain or `var`), a return, a container element -- may hand the
// root object to a second observer, so writes through the parameter must
// detach a shared root first. Conservative: any unrecognised use counts.
typedef struct VarShareScan {
    NameEntry* entry;
    bool shared;
} VarShareScan;

static void var_share_scan_node(AstNode* node, VarShareScan* scan);

static void var_share_scan_cb(AstNode* child, void* opaque) {
    var_share_scan_node(child, (VarShareScan*)opaque);
}

static bool var_share_is_bare(AstNode* node, NameEntry* entry) {
    AstNode* bare = ast_unwrap_primary(node);
    return bare && bare->node_type == AST_NODE_IDENT &&
        ((LambdaAstIdentNode*)bare)->entry == entry;
}

// index keys of a place path are ordinary expressions
static void var_share_scan_keys(const AstCowPath* path, VarShareScan* scan) {
    for (int i = 0; i < path->count && !scan->shared; i++) {
        if (!path->is_member[i]) var_share_scan_node(path->segment[i], scan);
    }
}

static void var_share_scan_node(AstNode* node, VarShareScan* scan) {
    if (!node || scan->shared) return;
    switch (node->node_type) {
    case AST_NODE_IDENT:
        if (((LambdaAstIdentNode*)node)->entry == scan->entry) scan->shared = true;
        return;
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        AstCowPath path = {};
        if (ast_collect_cow_path(&path, node) && path.count > 0 &&
                ph_path_root(&path) == scan->entry) {
            // a place read yields a child, never the root itself
            var_share_scan_keys(&path, scan);
            return;
        }
        break;
    }
    case AST_NODE_MEMBER_ASSIGN_STAM: case AST_NODE_INDEX_ASSIGN_STAM: {
        LambdaAstAssignNode* as = (LambdaAstAssignNode*)node;
        AstCowPath path = {};
        if (ast_collect_cow_path(&path, as->object) &&
                ph_path_root(&path) == scan->entry) {
            var_share_scan_keys(&path, scan);
            if (node->node_type == AST_NODE_INDEX_ASSIGN_STAM) {
                for (AstNode* key = as->key; key && !scan->shared; key = key->next) {
                    var_share_scan_node(key, scan);
                }
            }
            var_share_scan_node(as->value, scan);
            return;
        }
        break;
    }
    case AST_NODE_ASSIGN_STAM:
        if (((AstAssignStamNode*)node)->target_entry == scan->entry) {
            var_share_scan_node(((AstAssignStamNode*)node)->value, scan);
            return;
        }
        break;
    case AST_NODE_BINARY: {
        // a comparison or type test only reads its operands
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        if (ast_binary_only_reads_operands(binary->op)) {
            if (!var_share_is_bare(binary->left, scan->entry)) {
                var_share_scan_node(binary->left, scan);
            }
            if (!var_share_is_bare(binary->right, scan->entry)) {
                var_share_scan_node(binary->right, scan);
            }
            return;
        }
        break;
    }
    case AST_NODE_UNARY:
        if (((AstUnaryNode*)node)->op == OPERATOR_NOT &&
                var_share_is_bare(((AstUnaryNode*)node)->operand, scan->entry)) {
            return;   // truthiness is a read
        }
        break;
    case AST_NODE_CALL_EXPR: {
        // A bare argument shares the root only if the known procedure can:
        // a plain parameter it retains (CW29), or a `var` parameter whose own
        // body may share (the fixpoint in lambda_ast_note_var_root_sharing).
        // Unknown callees and named or surplus arguments stay conservative.
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstFuncNode* callee = direct_pn_callee(call);
        if (!callee) break;
        AstNamedNode* param = callee->param;
        for (AstNode* arg = call->argument; arg && !scan->shared; arg = arg->next) {
            if (var_share_is_bare(arg, scan->entry)) {
                TypeParam* param_type = param ? (TypeParam*)((AstNode*)param)->type : NULL;
                if (!param || !param->entry || !param_type ||
                        (param_type->is_var_param ? param->entry->var_root_may_share
                                                  : param->entry->cow_param_root_retained)) {
                    scan->shared = true;
                }
            } else {
                var_share_scan_node(arg, scan);
            }
            param = param ? (AstNamedNode*)((AstNode*)param)->next : NULL;
        }
        return;
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* ifn = (AstIfNode*)node;
        if (var_share_is_bare(ifn->cond, scan->entry)) {
            var_share_scan_node(ifn->then, scan);
            var_share_scan_node(ifn->otherwise, scan);
            return;
        }
        break;
    }
    default:
        break;
    }
    // Each argument is a child of the call. A leaf can return early without
    // hiding the following arguments, including a value inserted by `push`.
    ast_visit_lambda_children(node, var_share_scan_cb, scan);
}

static bool var_share_subtree(AstNode* node, NameEntry* entry) {
    if (!node) return false;
    VarShareScan scan = {entry, false};
    var_share_scan_node(node, &scan);
    return scan.shared;
}

// flag every store through `entry` inside `node`
static void var_share_flag_stores_cb(AstNode* child, AstNode* parent, void* opaque) {
    (void)parent;
    NameEntry* entry = (NameEntry*)opaque;
    if (!child) return;
    if (child->node_type == AST_NODE_MEMBER_ASSIGN_STAM ||
            child->node_type == AST_NODE_INDEX_ASSIGN_STAM) {
        AstCowPath path = {};
        LambdaAstAssignNode* as = (LambdaAstAssignNode*)child;
        if (ast_collect_cow_path(&path, as->object) && ph_path_root(&path) == entry) {
            as->var_root_unshare = true;
        }
    }
    ast_visit_core_children(child, var_share_flag_stores_cb, opaque);
}

static void var_share_flag_stores(AstNode* node, NameEntry* entry) {
    if (node) var_share_flag_stores_cb(node, NULL, entry);
}

// Flow-sensitive, like MIR's cow_marked: a store needs the detach only when a
// sharing use may run before it -- earlier in the list, in the same
// statement, in either arm of an earlier `if`, or anywhere in an enclosing loop.
static bool var_share_walk_list(AstNode* head, NameEntry* entry, bool seen);

// a list whose last statement leaves it never reaches the statement after it
static bool var_share_list_exits(AstNode* head) {
    AstNode* last = NULL;
    for (AstNode* node = head; node; node = node->next) last = node;
    AstNode* stmt = ast_unwrap_primary(last);
    if (!stmt) return false;
    switch (stmt->node_type) {
    case AST_NODE_RETURN_STAM: case AST_NODE_RAISE_STAM:
    case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM:
        return true;
    case AST_NODE_BLOCK:
        return var_share_list_exits(((AstBlockNode*)stmt)->statements);
    case AST_NODE_CONTENT: case AST_NODE_SEQ:
        return var_share_list_exits(((AstArrayNode*)stmt)->item);
    case AST_NODE_LIST:
        return var_share_list_exits(((AstListNode*)stmt)->item);
    default:
        return false;
    }
}

static bool var_share_walk_stmt(AstNode* node, NameEntry* entry, bool seen) {
    AstNode* stmt = ast_unwrap_primary(node);
    if (!stmt) return seen;
    switch (stmt->node_type) {
    case AST_NODE_IF_EXPR: {
        AstIfNode* ifn = (AstIfNode*)stmt;
        if (var_share_subtree(ifn->cond, entry)) seen = true;
        bool after_then = var_share_walk_list(ifn->then, entry, seen);
        bool after_else = var_share_walk_list(ifn->otherwise, entry, seen);
        // an arm that leaves the list contributes nothing to what follows
        bool then_exits = var_share_list_exits(ifn->then);
        bool else_exits = ifn->otherwise && var_share_list_exits(ifn->otherwise);
        return (!then_exits && after_then) || (!else_exits && after_else) ||
            (then_exits && else_exits && seen);
    }
    case AST_NODE_BLOCK:
        return var_share_walk_list(((AstBlockNode*)stmt)->statements, entry, seen);
    case AST_NODE_CONTENT: case AST_NODE_SEQ:
        return var_share_walk_list(((AstArrayNode*)stmt)->item, entry, seen);
    case AST_NODE_LIST:
        return var_share_walk_list(((AstListNode*)stmt)->item, entry, seen);
    case AST_NODE_LOOP: {
        AstLoopControlNode* loop = (AstLoopControlNode*)stmt;
        // a later iteration follows every use in the loop
        if (var_share_subtree(loop->init, entry) || var_share_subtree(loop->test, entry) ||
                var_share_subtree(loop->update, entry) ||
                var_share_subtree(loop->body, entry)) {
            seen = true;
        }
        return var_share_walk_list(loop->body, entry, seen);
    }
    default:
        // within one statement evaluation order is the emitter's; any use in
        // the statement counts for all of its stores
        if (var_share_subtree(stmt, entry)) seen = true;
        if (seen) var_share_flag_stores(stmt, entry);
        return seen;
    }
}

static bool var_share_walk_list(AstNode* head, NameEntry* entry, bool seen) {
    for (AstNode* node = head; node; node = node->next) {
        seen = var_share_walk_stmt(node, entry, seen);
    }
    return seen;
}

// one fixpoint step: does any `var` parameter of `fn` newly become sharable?
static bool var_share_update_function(AstFuncNode* fn) {
    bool changed = false;
    if (!fn || !fn->body) return false;
    for (AstNamedNode* param = fn->param; param;
            param = (AstNamedNode*)((AstNode*)param)->next) {
        NameEntry* entry = param->entry;
        if (!entry || !entry->is_var_param || entry->var_root_may_share) continue;
        if (var_share_subtree(fn->body, entry)) {
            entry->var_root_may_share = true;
            changed = true;
        }
    }
    return changed;
}

// `functions` holds every function node of the script. The flags only grow,
// so the fixpoint is reached within one pass per parameter.
static void lambda_ast_note_var_root_sharing(ArrayList* functions) {
    for (int i = 0; i < functions->length; i++) {
        AstFuncNode* fn = (AstFuncNode*)functions->data[i];
        bool borrows_container = false;
        for (AstNamedNode* param = fn ? fn->param : NULL; param; param = (AstNamedNode*)param->next) {
            Type* contract = param->declared_type ? boundary_unwrap_type(param->declared_type) : NULL;
            if (param->entry && param->entry->is_var_param &&
                    (!contract || ast_type_needs_mutable_clone(contract->type_id) ||
                     contract->type_id == LMD_TYPE_TYPE)) borrows_container = true;
        }
        bool snapshots = false;
        for (AstNamedNode* param = borrows_container ? fn->param : NULL; param;
                param = (AstNamedNode*)param->next) {
            Type* contract = param->declared_type ? boundary_unwrap_type(param->declared_type) : NULL;
            if (param->entry && !param->entry->is_var_param &&
                    (!contract || ast_type_needs_mutable_clone(contract->type_id) ||
                     contract->type_id == LMD_TYPE_TYPE)) {
                param->entry->cow_param_borrow_snapshot = true;
                snapshots = true;
            }
        }
        if (snapshots) {
            for (AstNamedNode* param = fn->param; param; param = (AstNamedNode*)param->next) {
                if (param->entry && param->entry->is_var_param) param->entry->var_root_may_share = true;
            }
        }
    }
    for (int pass = 0; pass <= functions->length; pass++) {
        bool changed = false;
        for (int i = 0; i < functions->length; i++) {
            changed |= var_share_update_function((AstFuncNode*)functions->data[i]);
        }
        if (!changed) break;
    }
    for (int i = 0; i < functions->length; i++) {
        AstFuncNode* fn = (AstFuncNode*)functions->data[i];
        if (!fn || !fn->body) continue;
        for (AstNamedNode* param = fn->param; param;
                param = (AstNamedNode*)((AstNode*)param)->next) {
            NameEntry* entry = param->entry;
            if (entry && entry->is_var_param && entry->var_root_may_share) {
                // a detached root must reach the caller, so callers transport
                // a home for this position (CW33)
                entry->cow_var_param_may_publish = true;
                bool entry_shared = false;
                for (AstNamedNode* plain = fn->param; plain; plain = (AstNamedNode*)plain->next) {
                    entry_shared |= plain->entry && plain->entry->cow_param_borrow_snapshot;
                }
                var_share_walk_list(fn->body, entry, entry_shared);
            }
        }
    }
}

static void ph_clear_annotations_cb(AstNode* child, AstNode* parent, void* opaque) {
    (void)parent;
    if (!child) return;
    if (child->node_type == AST_NODE_MEMBER_EXPR || child->node_type == AST_NODE_INDEX_EXPR) {
        ((LambdaAstFieldNode*)child)->handle_role = AST_PLACE_HANDLE_NONE;
        ((LambdaAstFieldNode*)child)->handle_slot = 0;
        ((LambdaAstFieldNode*)child)->handle_rooted = false;
    }
    ast_visit_core_children(child, ph_clear_annotations_cb, opaque);
}

static void lambda_ast_plan_place_handles(Transpiler* tp, AstFuncNode* fn) {
    if (!fn || ((AstNode*)fn)->node_type != AST_NODE_PROC || !fn->body) return;
    PlaceHandleCtx ctx = {};
    ctx.pool = tp->pool;
    ctx.fn = fn;
    ph_exclude_borrow_roots_cb(fn->body, NULL, &ctx);
    if (ctx.overflow) return;
    PlaceHandleState state = {};
    ph_process_list(&ctx, fn->body, &state);
    for (PlaceHandle* h = ctx.all; h; h = h->next) {
        if (ctx.overflow || h->uses == 0) {
            h->bind->handle_role = AST_PLACE_HANDLE_NONE;
            h->bind->handle_slot = 0;
        } else if (h->writing) {
            h->bind->handle_role = AST_PLACE_HANDLE_BIND_WRITE;
        }
        if (!ctx.overflow && h->uses > 0 && h->read_call_crossed)
            h->bind->handle_rooted = true;
    }
    if (ctx.overflow) {
        // an unfinished plan may have annotated uses of dropped binds
        ph_clear_annotations_cb(fn->body, NULL, NULL);
        fn->place_handle_count = 0;
        return;
    }
    fn->place_handle_count = ctx.next_slot;
    log_debug("t29-handles: planned %u place handles", (unsigned)ctx.next_slot);
}

// CW24v3 / D5.4.5: decide, per place-copy binding, whether the PLACE may be
// written while the copy is alive. The live range is the statement list from
// the bind to the last top-level statement of that list naming the copy; a
// nested use makes its whole enclosing top-level statement part of the range.
// "May be written" is the CW30 gate (`ast_body_may_write_entry`), which counts
// a write through the root or any path prefix, an unknown callee and a `var`
// pass as writes; "escapes" is the CW29 retention scan over the whole body,
// conservative in the same direction. A miss here is a semantic bug, a false
// hit is one share-mark (D5.4.1), so every unknown shape falls to "written".
static void place_copy_decide_list(AstNode* head, AstNode* fn_body);

static void place_copy_decide_declaration(AstNode* stmt_node, LambdaAstDeclaratorNode* named,
        AstNode* fn_body) {
    NameEntry* entry = named->entry;
    if (!entry || !entry->is_place_copy || entry->place_copy_range_decided) return;
    entry->place_copy_range_decided = true;
    AstIdentNode* root_ident = named->init ? ast_compound_root_ident(named->init) : NULL;
    NameEntry* root = root_ident ? root_ident->entry : NULL;
    if (!root) { entry->place_copy_place_written = true; return; }
    AstNode* last_use = NULL;
    for (AstNode* n = stmt_node->next; n; n = n->next) {
        if (rmw_subtree_uses_entry(ast_unwrap_primary(n), entry)) last_use = n;
    }
    bool written = last_use && ast_body_may_write_entry(stmt_node->next, root,
        true, last_use->next);
    bool escaped = (ast_body_cow_param_effects(fn_body, entry,
        COW_RETAINS_ROOT).retained & COW_RETAINS_ROOT) != 0;
    if (written || escaped) entry->place_copy_place_written = true;
}

static void place_copy_decide_list(AstNode* head, AstNode* fn_body) {
    for (AstNode* node = head; node; node = node->next) {
        AstNode* stmt = ast_unwrap_primary(node);
        if (!stmt) continue;
        switch (stmt->node_type) {
        case AST_NODE_VAR_STAM: case AST_NODE_LET_STAM: {
            for (AstNode* d = ((AstVarDeclNode*)stmt)->declarations; d; d = d->next) {
                if (d->node_type == AST_NODE_VARIABLE_DECLARATOR) {
                    place_copy_decide_declaration(node, (LambdaAstDeclaratorNode*)d, fn_body);
                }
            }
            break;
        }
        case AST_NODE_IF_EXPR:
            place_copy_decide_list(((AstIfNode*)stmt)->then, fn_body);
            place_copy_decide_list(((AstIfNode*)stmt)->otherwise, fn_body);
            break;
        case AST_NODE_BLOCK:
            place_copy_decide_list(((AstBlockNode*)stmt)->statements, fn_body);
            break;
        case AST_NODE_CONTENT: case AST_NODE_SEQ:
            place_copy_decide_list(((AstArrayNode*)stmt)->item, fn_body);
            break;
        case AST_NODE_LIST:
            place_copy_decide_list(((AstListNode*)stmt)->item, fn_body);
            break;
        case AST_NODE_LOOP:
            place_copy_decide_list(((AstLoopControlNode*)stmt)->body, fn_body);
            break;
        default:
            break;
        }
    }
}

// LR12-12 (S9.3.1): `var x = <fresh>; ...; push(bag, x)` where the push (or a
// compound store of `x`) is a later statement of the declaring list and the
// only use of `x` anywhere in the function, nested functions included. The
// container is then the value's sole observer, so the insertion skips its
// capture. Otherwise its sticky share bit made the container's next write
// through that element copy it (deltablue's constructors: +12k map copies).
// A use inside a loop that does not redeclare `x` is not a sibling statement,
// so it keeps the capture.
typedef struct InsertionMoveScan {
    NameEntry* entry;
    AstNode* allowed;
    int uses;
} InsertionMoveScan;

static bool insertion_move_count_cb(AstNode* node, void* data) {
    InsertionMoveScan* scan = (InsertionMoveScan*)data;
    if (scan->uses > 1) return false;
    if (node->node_type == AST_NODE_IDENT && node != scan->allowed &&
            ((LambdaAstIdentNode*)node)->entry == scan->entry) {
        scan->uses++;
    }
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC) {
        for (FnCapture* cap = ((AstFuncNode*)node)->captures; cap; cap = cap->next) {
            if (cap->entry == scan->entry) scan->uses += 2;
        }
    }
    return true;
}

static AstNode* insertion_statement_value(AstNode* stmt) {
    stmt = ast_unwrap_primary(stmt);
    if (!stmt) return NULL;
    if (stmt->node_type == AST_NODE_INDEX_ASSIGN_STAM ||
            stmt->node_type == AST_NODE_MEMBER_ASSIGN_STAM) {
        return ((AstCompoundAssignNode*)stmt)->value;
    }
    if (stmt->node_type != AST_NODE_CALL_EXPR) return NULL;
    LambdaAstCallNode* call = (LambdaAstCallNode*)stmt;
    AstNode* callee = ast_unwrap_primary(call->function);
    SysFuncInfo* info = callee && callee->node_type == AST_NODE_SYS_FUNC
        ? ((AstSysFuncNode*)callee)->fn_info : NULL;
    if (!info || info->fn != SYSPROC_PUSH || !call->argument ||
            !call->argument->next || call->argument->next->next) {
        return NULL;
    }
    return call->argument->next;
}

static void insertion_move_decide_declaration(AstNode* stmt_node,
        LambdaAstDeclaratorNode* named, AstNode* fn_body) {
    NameEntry* entry = named->entry;
    AstNode* init = ast_unwrap_primary(named->init);
    if (!entry || entry->is_parameter || entry->is_place_copy ||
            entry->cow_borrow_lowered || !init ||
            init->node_type == AST_NODE_CALL_EXPR ||
            !ast_expr_produces_owned_container(init)) {
        return;
    }
    for (AstNode* later = stmt_node->next; later; later = later->next) {
        AstNode* value = ast_unwrap_primary(insertion_statement_value(later));
        if (!value || value->node_type != AST_NODE_IDENT ||
                ((LambdaAstIdentNode*)value)->entry != entry) {
            continue;
        }
        InsertionMoveScan scan = {entry, value, 0};
        walk_lambda_ast(fn_body, insertion_move_count_cb, &scan, true);
        if (scan.uses == 0) entry->insertion_moves_value = true;
        return;
    }
}

static void insertion_move_decide_list(AstNode* head, AstNode* fn_body) {
    for (AstNode* node = head; node; node = node->next) {
        AstNode* stmt = ast_unwrap_primary(node);
        if (!stmt) continue;
        switch (stmt->node_type) {
        case AST_NODE_VAR_STAM: case AST_NODE_LET_STAM: {
            for (AstNode* d = ((AstVarDeclNode*)stmt)->declarations; d; d = d->next) {
                if (d->node_type == AST_NODE_VARIABLE_DECLARATOR) {
                    insertion_move_decide_declaration(node, (LambdaAstDeclaratorNode*)d, fn_body);
                }
            }
            break;
        }
        case AST_NODE_IF_EXPR:
            insertion_move_decide_list(((AstIfNode*)stmt)->then, fn_body);
            insertion_move_decide_list(((AstIfNode*)stmt)->otherwise, fn_body);
            break;
        case AST_NODE_BLOCK:
            insertion_move_decide_list(((AstBlockNode*)stmt)->statements, fn_body);
            break;
        case AST_NODE_CONTENT: case AST_NODE_SEQ:
            insertion_move_decide_list(((AstArrayNode*)stmt)->item, fn_body);
            break;
        case AST_NODE_LIST:
            insertion_move_decide_list(((AstListNode*)stmt)->item, fn_body);
            break;
        case AST_NODE_LOOP:
            insertion_move_decide_list(((AstLoopControlNode*)stmt)->body, fn_body);
            break;
        default:
            break;
        }
    }
}

static void lambda_ast_note_insertion_moves(AstFuncNode* fn) {
    if (!fn || ((AstNode*)fn)->node_type != AST_NODE_PROC || !fn->body) return;
    insertion_move_decide_list(fn->body, fn->body);
}

// Any place copy the precise walk never reached (declared under a construct it
// does not descend, e.g. a `for` body or a `match` arm) is decided
// conservatively from the whole body.
static bool place_copy_decide_fallback_cb(AstNode* node, void* data) {
    AstNode* fn_body = (AstNode*)data;
    if (node->node_type != AST_NODE_VARIABLE_DECLARATOR) return true;
    LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)node;
    NameEntry* entry = named->entry;
    if (!entry || !entry->is_place_copy || entry->place_copy_range_decided) return true;
    entry->place_copy_range_decided = true;
    AstIdentNode* root_ident = named->init ? ast_compound_root_ident(named->init) : NULL;
    NameEntry* root = root_ident ? root_ident->entry : NULL;
    entry->place_copy_place_written = !root ||
        ast_body_may_write_entry(fn_body, root, true) ||
        (ast_body_cow_param_effects(fn_body, entry, COW_RETAINS_ROOT).retained & COW_RETAINS_ROOT) != 0;
    return true;
}

// A call whose callee signature was not published when the call was built --
// a procedure calling itself, or one defined later in the module -- skips
// build-time argument validation, so its `var` positions never recorded the
// place copies they write through. Record them once every signature exists,
// from the callee's own parameter nodes. Only the durable fact is set: the
// CW24 diagnostic queue is left as the build-time path left it.
static bool place_copy_var_call_cb(AstNode* node, void* data) {
    (void)data;
    if (node->node_type != AST_NODE_CALL_EXPR) return true;
    LambdaAstCallNode* call = (LambdaAstCallNode*)node;
    AstNamedNode* param = rmw_callee_params(call);
    for (AstNode* arg = call->argument; arg && param;
            arg = arg->next, param = (AstNamedNode*)((AstNode*)param)->next) {
        TypeParam* pt = (TypeParam*)((AstNode*)param)->type;
        if (!pt || !pt->is_var_param) continue;
        AstIdentNode* root = ast_compound_root_ident(arg);
        if (root && root->entry && root->entry->is_place_copy) {
            root->entry->place_copy_mutated = true;
        }
    }
    return true;
}

static void lambda_ast_note_place_copy_place_writes(AstFuncNode* fn) {
    if (!fn || !fn->body) return;
    walk_lambda_ast(fn->body, place_copy_var_call_cb, NULL, false);
    place_copy_decide_list(fn->body, fn->body);
    walk_lambda_ast(fn->body, place_copy_decide_fallback_cb, fn->body, false);
}

static void direct_note_place_copy_mutated(Transpiler* tp, NameEntry* entry, SourceSpan span) {
    if (!entry || !entry->is_place_copy) return;
    entry->place_copy_mutated = true;  // durable; gates the bind-time mark
    if (entry->place_copy_mutation_pending) return;
    entry->place_copy_mutation_pending = true;
    static_cast<LambdaNameEntry*>(entry)->place_copy_mutation_span = span;
    // D8.2.2: late call validation can enqueue after FUNCTION_END; a global
    // queue would outlive the script pool and poison the next batch compile.
    static_cast<LambdaNameEntry*>(entry)->place_copy_next = tp->place_copy_pending;
    tp->place_copy_pending = entry;
}

static void direct_note_place_copy_mutation(Transpiler* tp, SourceSpan span, AstNode* object) {
    AstIdentNode* root = ast_compound_root_ident(object);
    NameEntry* entry = root ? root->entry : NULL;
    if (!entry || !entry->is_place_copy) return;
    // the target's own root ident was already counted as a read when the
    // object expression resolved; it is not an OBSERVATION of the copy
    if (lambda_binding_fields(entry).place_copy_target_reads < UINT16_MAX) static_cast<LambdaNameEntry*>(entry)->place_copy_target_reads++;
    direct_note_place_copy_mutated(tp, entry, span);
}

static void direct_note_place_copy_var_borrow(Transpiler* tp, SourceSpan span, AstNode* argument) {
    AstIdentNode* root = ast_compound_root_ident(argument);
    direct_note_place_copy_mutated(tp, root ? root->entry : NULL, span);
}

// `<place> = p` puts the copy back where it came from, which makes every
// earlier mutation of `p` reach the owner. Conservatively, a write-back
// ANYWHERE clears the candidate: a false negative here costs a missed
// diagnostic, a false positive would reject the model's own idiom.
static void direct_note_place_copy_writeback(AstNode* value) {
    AstNode* source = ast_unwrap_primary(value);
    if (!source || source->node_type != AST_NODE_IDENT) return;
    LambdaAstIdentNode* ident = (LambdaAstIdentNode*)source;
    if (ident->entry && ident->entry->is_place_copy) {
        ident->entry->place_copy_written_back = true;
    }
}

static void lambda_ast_flush_place_copy_diagnostics(Transpiler* tp) {
    NameEntry* entry = tp->place_copy_pending;
    tp->place_copy_pending = NULL;
    while (entry) {
        NameEntry* next = lambda_binding_fields(entry).place_copy_next;
        static_cast<LambdaNameEntry*>(entry)->place_copy_next = NULL;
        entry->place_copy_mutation_pending = false;
        // CW24v2 (Swift/R endpoint, ratified 2026-08-29): a mutated place copy
        // the program OBSERVES -- reads, returns, stores, passes on, or writes
        // back -- is a legitimate deliberate snapshot, not an error. Only the
        // dead-store shape (mutated, then never observed at all) survives, as
        // a warning: it is provably useless work under either semantics.
        bool observed = entry->place_copy_written_back ||
            lambda_binding_fields(entry).place_copy_reads > lambda_binding_fields(entry).place_copy_target_reads;
        if (!observed) {
            String* origin = lambda_binding_fields(entry).place_copy_root;
            int olen = origin ? (int)origin->len : 1;
            const char* ochars = origin ? origin->chars : "?";
            log_warn("cow-dead-snapshot: %s: '%.*s' is a copy of '%.*s...' "
                "(S9.1.2) that is mutated but never read, returned, or written "
                "back -- the writes are dead. write the path directly, or use "
                "the copy.",
                tp->reference ? tp->reference : "<script>",
                (int)entry->name->len, entry->name->chars, olen, ochars);
        }
        entry = next;
    }
}

// An assignment's statement kind follows its resolved target; a rejected one
// leaves a null statement, which its content list then drops.
static LambdaAstAssignNode* build_assignment_syntax(Transpiler* tp, SourceSpan span,
        AstNode* target, AstNode* value) {
    LambdaAstAssignNode* assignment = (LambdaAstAssignNode*)alloc_syntax_node(tp,
        AST_NODE_ASSIGN_STAM, span, sizeof(LambdaAstAssignNode), LSF_ASSIGN, 0);
    assignment->left = target;
    assignment->right = value;
    return assignment;
}

static void reject_assignment(LambdaAstAssignNode* assignment) {
    morph_ast_node((AstNode*)assignment, AST_NODE_NULL, sizeof(LambdaAstAssignNode));
    assignment->type = &TYPE_NULL;
}

static void resolve_assignment(Transpiler* tp, LambdaAstAssignNode* node) {
    SourceSpan span = node->source_span;
    AstNode* target = node->left;
    AstNode* value = node->right;
    if (!ast_scope_allows_local_control(tp->current_scope)) {
        record_semantic_error_span(tp, span, ERR_PROC_IN_FN,
            "assignment is only allowed inside a callable (fn or pn)");
        reject_assignment(node);
        return;
    }
    target = ast_unwrap_primary(target);
    if (target && (target->node_type == AST_NODE_INDEX_EXPR ||
            target->node_type == AST_NODE_MEMBER_EXPR)) {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)target;
        AstCompoundAssignNode* assignment = node;
        assignment->node_type = target->node_type == AST_NODE_INDEX_EXPR
            ? AST_NODE_INDEX_ASSIGN_STAM : AST_NODE_MEMBER_ASSIGN_STAM;
        assignment->object = field->object;
        assignment->key = field->field;
        assignment->value = value;
        assignment->type = value && value->type ? value->type : &TYPE_ANY;
        assignment->op = OPERATOR_ASSIGN;
        assignment->left = target;
        assignment->right = value;
        direct_validate_mutable_compound(tp, span, field->object);
        direct_note_place_copy_mutation(tp, span, field->object);   // CW24
        direct_note_place_copy_writeback(value);                // CW24
        check_compound_assignment_static_boundary(tp, span, target, value,
            target->node_type == AST_NODE_INDEX_EXPR ? "array element" : "map member");
        return;
    }
    if (!target || target->node_type != AST_NODE_IDENT) {
        // an unbraced `if (c) x = v` assigns to the whole expression (S16.6.1).
        record_semantic_error_span(tp, span, ERR_INVALID_ASSIGNMENT,
            target && target->node_type == AST_NODE_IF_EXPR
                ? "conditional assignments require a braced branch: if (condition) { name = value }"
                : "assignment target must be a mutable binding, member or subscript");
        reject_assignment(node);
        return;
    }

    LambdaAstIdentNode* ident = (LambdaAstIdentNode*)target;
    NameEntry* entry = ident->entry ? ident->entry : lookup_name(tp,
        strview_init(ident->name->chars, ident->name->len));
    AstAssignStamNode* assignment = node;
    assignment->target = ident->name;
    assignment->target_node = entry ? entry->node : NULL;
    assignment->target_entry = entry;
    assignment->value = value;
    assignment->type = value && value->type ? value->type : &TYPE_ANY;
    assignment->op = OPERATOR_ASSIGN;
    assignment->left = target;
    assignment->right = value;
    if (entry) direct_validate_write_owner(tp, span, entry, ident->name);
    bool is_object_field_in_proc = entry && entry->node &&
        entry->node->node_type == AST_NODE_KEY_EXPR &&
        tp->current_scope && tp->current_scope->is_proc;
    if (entry && !entry->is_mutable && !is_object_field_in_proc) {
        // Object fields are the receiver's mutable storage lane inside a pn
        // method; treating their scope entries as let bindings rejects the
        // same bare-field assignment accepted by object methods (D2.2.2).
        record_semantic_error_span(tp, span, ERR_IMMUTABLE_ASSIGNMENT,
            "cannot assign to let binding '%.*s'. declare it with `var` instead.",
            (int)ident->name->len, ident->name->chars);
    }
    if (entry && entry->declared_type && value && !is_object_field_in_proc) {
        StaticBoundaryResult relation = static_boundary_relation(value->type,
            entry->declared_type);
        if (relation == STATIC_BOUNDARY_REJECTED) {
            char expected_name[128], actual_name[128];
            lambda_type_format_name(entry->declared_type, expected_name, sizeof(expected_name));
            lambda_type_format_name(value->type, actual_name, sizeof(actual_name));
            record_semantic_error_span(tp, span, ERR_TYPE_MISMATCH,
                "assignment to '%.*s' is incompatible with its declared type (expected %s, got %s)",
                (int)ident->name->len, ident->name->chars, expected_name, actual_name);
        }
        if (note_deferred_local_admission(tp, span, value,
                entry->declared_type, ident->name)) {
            mark_binding_admission_outcome(tp, entry);
        }
    }
    if (entry && entry->is_mutable && assignment->value && assignment->value->type &&
            entry->node && entry->node->type && !entry->has_type_annotation &&
            entry->node->type->type_id != assignment->value->type->type_id &&
            !entry->type_widened && entry->node->type->type_id != LMD_TYPE_ANY) {
        // Keep the direct binding metadata consistent:
        // an inferred var that changes type must use the Item carrier on all
        // later reads, rather than reinterpreting its new value through the
        // initializer's native lane (D2.2.2).
        entry->type_widened = true;
    }
    if (entry && entry->is_mutable && !entry->declared_type && entry->node && value &&
            entry->node->node_type != AST_NODE_PARAM) {
        // S12.2.1v3: an inferred var can change domains; retain every joined
        // outcome instead of forgetting the error possibility behind `any`.
        entry->node->type = lambda_type_union_normalized(tp->pool,
            entry->node->type, value->type);
    }
    if (entry && entry->is_mutable && !is_object_field_in_proc &&
            (!entry->declared_type || lambda_type_accepts_error(entry->declared_type)) &&
            ordinary_outcome_has_error(tp, value)) {
        mark_binding_admission_outcome(tp, entry);
    }
}

struct DirectBinderContracts {
    TypeBinder** binders;
    uint16_t count;
};

static bool direct_collect_binder_contract(Type* type, void* context) {
    DirectBinderContracts* table = (DirectBinderContracts*)context;
    TypeBinder* binder = (TypeBinder*)type;
    if (binder->slot < table->count && !table->binders[binder->slot])
        table->binders[binder->slot] = binder;
    return true;
}

static void direct_collect_binder_contracts(Type* type, TypeBinder** binders,
        uint16_t binder_count) {
    if (!binders) return;
    DirectBinderContracts table = {binders, binder_count};
    lambda_type_visit_dependencies(type, false, direct_collect_binder_contract, &table, false);
}

static void direct_publish_function_return(Transpiler* tp, TypeFunc* function_type,
        AstNode* returned, AstNode* error_type, bool raised) {
    Type* returned_type = direct_function_contract(returned);
    Type* error = direct_function_contract(error_type);
    if (raised && !error) error = &TYPE_ERROR;
    if (returned_type) {
        function_type->returned = returned_type;
        function_type->inferred_return = returned_type;
        Type* outcome = raised ? lambda_type_union_normalized(tp->pool,
            returned_type, error ? error : &TYPE_ERROR) : returned_type;
        set_fn_return_contract(tp, function_type, outcome, true);
    }
    if (error && !returned_type) {
        function_type->error_type = error;
        function_type->can_raise = true;
    }
}

static void direct_complete_function(Transpiler* tp, SourceSpan span,
        AstFuncNode* fn, NameScope* function_scope, AstNode* params,
        AstNode* returned, AstNode* error_type, AstNode* body,
        bool is_proc, bool variadic, bool raised,
        FunctionExitFacts* exits = NULL) {
    if (!fn || !function_scope) return;
    fn->vars = function_scope;
    fn->param = (AstNamedNode*)params;
    if (body && body->node_type == AST_NODE_CONTENT) {
        AstListNode* content = (AstListNode*)body;
        if (content->item && !content->item->next &&
                !is_declaration_node(content->item) &&
                !is_side_effect_stam(content->item->node_type)) {
            // S12.1.2v2: only a produced value can replace its enclosing block;
            // declarations and stores still complete with no result.
            body = content->item;
        }
    }
    fn->body = body;
    fn->lambda_no_explicit_return = exits && exits->returns.collected;
    TypeFunc* function_type = (TypeFunc*)fn->type;
    function_type->is_proc = is_proc;
    function_type->is_variadic = variadic;
    function_type->can_raise = raised;
    function_type->param = NULL;
    function_type->param_count = 0;
    function_type->required_param_count = 0;
    function_type->binder_count = function_scope->binder_count;
    function_type->binders = function_type->binder_count
        ? (TypeBinder**)pool_calloc(tp->pool,
            sizeof(TypeBinder*) * function_type->binder_count) : NULL;
    TypeParam** tail = &function_type->param;
    for (AstNamedNode* param = (AstNamedNode*)params; param;
            param = (AstNamedNode*)param->next) {
        TypeParam* param_type = (TypeParam*)param->type;
        *tail = param_type;
        tail = &param_type->next;
        function_type->param_count++;
        if (!param_type->is_optional) function_type->required_param_count++;
        if (param_type->binder && param_type->binder->slot < function_type->binder_count) {
            function_type->binders[param_type->binder->slot] = param_type->binder;
        }
        Type* contract = param_type->contract_type;
        if (contract && contract->type_id == LMD_TYPE_TYPE &&
                contract->kind == TYPE_KIND_BINDER) {
            TypeBinder* binder = (TypeBinder*)contract;
            if (binder->slot < function_type->binder_count &&
                    !function_type->binders[binder->slot]) {
                function_type->binders[binder->slot] = binder;
            }
        }
        direct_collect_binder_contracts(contract, function_type->binders,
            function_type->binder_count);
    }
    Type* returned_type = direct_function_contract(returned);
    direct_publish_function_return(tp, function_type, returned, error_type, raised);
    // Keep the inferred body result separate from its declared contract.
    // Otherwise the direct path cannot diagnose a mismatched return or an
    // implicit error escape after a completed function body is available.
    function_type->inferred_return = is_proc
        ? infer_procedural_return_type(tp, fn, !exits || exits->may_exit)
        : body && body->type ? body->type : &TYPE_ANY;
    (void)validate_lambda_argument_limit(tp, span,
        function_type->param_count + (function_type->is_variadic ? 1 : 0),
        "function formal");
    if (!returned_type) {
        // Earlier calls can still target this placeholder through the boxed
        // ABI; retain that stable public carrier while MIR uses inferred_return.
        function_type->returned = &TYPE_ANY;
    }
    // diagnose an illegal raise before its operand is mistaken for an
    // ordinary return-contract failure (S7.4.2, LR10-19).
    if ((!exits || exits->may_raise) && !is_proc &&
            !lambda_type_accepts_error(function_type->return_contract)) {
        int errors_before = tp->error_count;
        walk_lambda_ast(fn->body, validate_raise_channel, tp, false);
        if (tp->error_count != errors_before) return;
    }
    validate_function_return_contract(tp, fn, function_type, exits);
    ast_note_function_defect(fn, function_type, exits);
}

static bool append_shipped_package_module_path(StrBuf* path, StrView module) {
    if (!strview_starts_with(&module, "lambda.") ||
            strview_starts_with(&module, "lambda.sys.")) {
        return false;
    }

    // D9.3.4: a shipped child package must not shadow an exact built-in export.
    bool math_child = strview_starts_with(&module, "lambda.math.");
    if (math_child || strview_starts_with(&module, "lambda.io.")) {
        size_t prefix = math_child ? strlen("lambda.math.") : strlen("lambda.io.");
        StrView leaf = strview_sub(&module, prefix, module.length);
        if (!memchr(leaf.str, '.', leaf.length)) {
            if (math_child && math_constant_kind(leaf) != MATH_CONST_NONE) return false;
            bool collision = false;
            lookup_builtin_module_member(math_child ? "math" : "io", &leaf, -1, &collision);
            if (collision) return false;
        }
    }

    // D9.3.4: shipped source mirrors every component below lambda.*.
    size_t prefix_len = strlen("lambda.");
    StrView physical = {module.str + prefix_len, module.length - prefix_len};
    strbuf_append_format(path, "%s/package/", host_path(HOST_PATH_HOME));
    strbuf_append_replace_char_n(path, physical.str, physical.length, '.', '/');
    return true;
}

bool lambda_import_is_relative(StrView module) {
    return module.length > 0 &&
        (module.str[0] == '.' || strview_starts_with(&module, "~~"));
}

// S16.9.8: `.a.b` resolves beside the importer, and each leading `~~` is one
// parent step (S2.4.1v2), so `~~.~~.a` is `../../a`. A bare root names a
// package: only `lambda.*` resolves to source today (D9.3.4); every other root
// is reserved for the package registry and yields NULL, never a cwd file.
char* lambda_resolve_import_module_path(const char* base_directory,
        StrView module) {
    if (!module.str || module.length == 0) return NULL;
    StrBuf* path = strbuf_new();
    if (!path) return NULL;
    if (lambda_import_is_relative(module)) {
        strbuf_append_str(path, base_directory ? base_directory : "./");
        StrView rest = module;
        while (strview_starts_with(&rest, "~~.")) {
            strbuf_append_str(path, "../");
            rest = strview_sub(&rest, 3, rest.length);
        }
        if (rest.length && rest.str[0] == '.') rest = strview_sub(&rest, 1, rest.length);
        // only the module spec's dots are package separators. The base
        // directory may legitimately contain a dot component (a checkout under
        // `.claude/`, `~/.local/...`), and rewriting those produced `//claude`.
        size_t spec_start = path->length;
        strbuf_append_str_n(path, rest.str, rest.length);
        for (char* ch = path->str + spec_start; *ch; ch++) if (*ch == '.') *ch = '/';
    } else if (!append_shipped_package_module_path(path, module)) {
        strbuf_free(path);
        return NULL;
    }
    strbuf_append_str(path, ".ls");
    char* resolved = mem_strdup(path->str, MEM_CAT_SYSTEM);
    strbuf_free(path);
    return resolved;
}

// An import that only switches on a builtin module or registers a namespace
// leaves nothing to run: its node becomes a null marker, which the enclosing
// content drops.
static void import_resolves_to_marker(AstImportNode* node) {
    morph_ast_node((AstNode*)node, AST_NODE_NULL, sizeof(AstImportNode));
    node->type = NULL;
}

// The syntax phase records the module spelling and alias; loading and binding
// the module is resolution.
static void resolve_import(Transpiler* tp, AstImportNode* node) {
    SourceSpan span = node->source_span;
    StrView module = node->module;
    node->type = &TYPE_NULL;
    if (!module.length) return;
    if (node->alias && active_resolver && active_resolver->tp == tp) {
        active_resolver->qualified_import_prefixes |=
            qualified_import_prefix_bit({node->alias->chars, node->alias->len});
    }
    const char* builtin_module = resolve_builtin_import_module(&module);
    if (builtin_module && strcmp(builtin_module, "math") == 0) {
        if (node->alias) tp->builtin_alias_math = node->alias;
        else tp->builtin_import_math = true;
        return import_resolves_to_marker(node);
    }
    if (builtin_module && strcmp(builtin_module, "io") == 0) {
        if (node->alias) tp->builtin_alias_io = node->alias;
        else tp->builtin_import_io = true;
        return import_resolves_to_marker(node);
    }
    if (builtin_module && io_leaf_module_path(builtin_module) && !node->alias) {
        // a global import would put members such as open, send or get over the built-in ones
        const char* path = io_leaf_module_path(builtin_module);
        record_semantic_error_span(tp, span, ERR_IMPORT_ERROR,
            "import %s needs an alias, as in 'import %s: %s'", path, path + strlen("lambda.io."), path);
        return import_resolves_to_marker(node);
    }
    if (builtin_module) {
        // additional builtins share the prefix/alias list rather than per-module flags.
        add_jube_module_import(tp, name_pool_create_name(tp->name_pool, builtin_module), node->alias);
        return import_resolves_to_marker(node);
    }
#ifdef LAMBDA_NO_FILE_IO
    record_semantic_error_span(tp, span, ERR_IMPORT_ERROR,
        "external modules and packages are excluded from this profile: '%.*s'",
        (int)module.length, module.str);
#else
    if (const char* jube_module = registered_jube_module_name(tp, module)) {
        add_jube_module_import(tp,
            name_pool_create_strview(tp->name_pool,
                strview_from_cstr(jube_module)), node->alias);
        return import_resolves_to_marker(node);
    }
    if (module.str[0] == '\'' && module.length > 1) {
        if (node->alias) {
            StrView uri = {module.str + 1, module.length - 2};
            String* uri_string = decode_quoted_content(tp, span, uri.str, (int)uri.length);
            Target* target = namespace_target(tp->pool, tp->name_pool, uri_string->chars,
                node->alias->chars, '.');
            add_namespace(tp, node->alias, target);
        }
        return import_resolves_to_marker(node);
    }
    char* path = lambda_resolve_import_module_path(tp->directory, module);
    if (!path) {
        // S16.9.8: a bare root is a package name, never a working-directory
        // file; `import test.x` names no package.
        const char* dot = (const char*)memchr(module.str, '.', module.length);
        int root_length = dot ? (int)(dot - module.str) : (int)module.length;
        record_semantic_error_span(tp, span, ERR_IMPORT_NOT_FOUND,
            "no package '%.*s' for import '%.*s'; a relative module starts with '.' or '~~'",
            root_length, module.str, (int)module.length, module.str);
        return;
    }
    node->is_relative = lambda_import_is_relative(module);
    // The scoped loader owns acquisition; denied source never probes or falls
    // back to an ambient JavaScript loader in the initial Lambda-only profile.
    const SecurityIOClient* source_io = eval_context_security_io(tp->runtime ? tp->runtime->eval_context : NULL);
    bool prebuilding = tp->runtime && tp->runtime->ast_prebuild_only;
    if (!source_io && prebuilding && !file_exists(path)) {
        // A worker may retain parser facts only. The JS adapter owns module
        // initialization and can lower MIR, so defer this import to the
        // receiving Runtime instead of crossing that boundary.
        tp->cache_cross_lang_tainted = true;
        mem_free(path);
        return;
    }
    bool imported = false;
    node->script = load_script(tp->runtime, path, NULL, true);
    if (node->script && node->script->ast_root) {
        declare_module_import(tp, node);
        imported = true;
    } else if (!source_io && !prebuilding && !file_exists(path)) {
        // A missing Lambda module may resolve to a hosted JavaScript module.
        // A successfully acquired Lambda source already proves its presence.
        size_t path_length = strlen(path);
        if (path_length >= 2) {
            path[path_length - 2] = 'j';
            path[path_length - 1] = 's';
        }
        Item namespace_obj = load_js_module(tp->runtime, path);
        if (namespace_obj.item != ItemNull.item) {
            node->script = (Script*)create_module_import_script(
                path, namespace_obj, tp->runtime);
            node->is_cross_lang = node->script != NULL;
            if (node->script) {
                declare_module_import(tp, node);
                imported = true;
            }
        }
    }
    if (!imported) {
        record_semantic_error_span(tp, span, ERR_IMPORT_ERROR,
            "failed to import Lambda module '%.*s' (resolved: %s)",
            (int)module.length, module.str, path);
    }
    mem_free(path);
#endif
}

// S16.6.8/S16.6.9 branch classification, by INTERIOR on the S12.1 boundary.
//
// A block is CONTROL when its top level holds an imperative statement, or holds a
// nested `if`/`match` that is itself CONTROL — the recursion matters: the outer
// then-branch of a nested if/else contains only an IF node, so a top-level-only
// scan called it a value branch and rejected working procedural code.
// An EMPTY block is NEUTRAL and pairs with either side.
AstBranchKind ast_branch_kind(AstNode* node) {
    if (!node) return AST_BRANCH_NEUTRAL;
    switch (node->node_type) {
    case AST_NODE_CONTENT: {
        AstBranchKind kind = AST_BRANCH_NEUTRAL;
        for (AstNode* item = ((AstListNode*)node)->item; item; item = item->next) {
            if (is_imperative_statement(item->node_type)) return AST_BRANCH_CONTROL;
            if (ast_branch_kind(item) == AST_BRANCH_CONTROL) return AST_BRANCH_CONTROL;
            kind = AST_BRANCH_VALUE;
        }
        return kind;  // NEUTRAL only when the block is empty
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* n = (AstIfNode*)node;
        if (ast_branch_kind(n->then) == AST_BRANCH_CONTROL ||
                ast_branch_kind(n->otherwise) == AST_BRANCH_CONTROL) {
            return AST_BRANCH_CONTROL;
        }
        return AST_BRANCH_VALUE;
    }
    case AST_NODE_MATCH_EXPR: {
        for (AstMatchArm* arm = ((AstMatchNode*)node)->first_arm; arm;
                arm = (AstMatchArm*)arm->next) {
            if (ast_branch_kind(arm->body) == AST_BRANCH_CONTROL) {
                return AST_BRANCH_CONTROL;
            }
        }
        return AST_BRANCH_VALUE;
    }
    default:
        return is_imperative_statement(node->node_type)
            ? AST_BRANCH_CONTROL : AST_BRANCH_VALUE;
    }
}

// S16.6.8: a procedural block is a statement and may not stand where a value is
// required. Reported at the operand rather than the enclosing construct, since
// that is where the repair goes: bind the block's effect first, then use the
// name. Functional blocks and maps are unaffected — `ast_block_is_procedural`
// classifies by interior.
static void reject_procedural_block_operand(Transpiler* tp, AstNode* operand,
        const char* position) {
    if (!ast_block_is_procedural(operand)) return;
    record_semantic_error_span(tp, operand->source_span, ERR_INVALID_OPERATION,
        "a statement block is not an expression and cannot appear as %s; run it "
        "as its own statement and bind the result first", position);
}

// S16.6.9 for `if`/`else`. Classification is by INTERIOR on the S12.1 boundary,
// not by brace shape: a braced-but-functional else is a value branch, which is
// what keeps the documented block-else idiom
// (`if (x > 0) "ok" else { let r = diagnose(x); ... }`) legal. An absent else
// contributes nothing, so a lone `if (c) { return x }` stays a control form.
// A chained `else if` is itself an IF node and is validated on its own.
static void validate_if_branch_homogeneity(Transpiler* tp, SourceSpan span,
        AstNode* then_branch, AstNode* else_branch) {
    if (!else_branch) return;
    AstBranchKind then_kind = ast_branch_kind(then_branch);
    AstNode* tail = ast_unwrap_primary(else_branch);
    // An `else if` chain defers to that node's own check rather than being
    // classified here, where its branches are not visible.
    if (tail && tail->node_type == AST_NODE_IF_EXPR) return;
    AstBranchKind else_kind = ast_branch_kind(else_branch);
    // NEUTRAL is the empty branch: it commits to neither and pairs with both.
    if (then_kind == AST_BRANCH_NEUTRAL || else_kind == AST_BRANCH_NEUTRAL) return;
    if (then_kind == else_kind) return;
    record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
        "if branches must be all value or all control; one branch is a "
        "statement block while the other yields a value - lift the statement "
        "branch out (`if (c) { ... }` on its own, then bind the value)");
}

static void resolve_if(Transpiler* tp, AstIfNode* node) {
    SourceSpan span = node->source_span;
    AstNode* condition = node->cond;
    AstNode* then_branch = node->then;
    AstNode* else_branch = node->otherwise;
    // Direct reductions have source spans. Route them through the
    // shared condition lint so parser choice cannot suppress diagnostics.
    lint_condition_span(tp, span, condition, "if");
    if (!then_branch || !then_branch->type ||
            (else_branch && !else_branch->type)) {
        node->type = &TYPE_ERROR;
        return;
    }
    // semantic alternatives and their boxed carrier are separate decisions.
    node->type = infer_if_result_type(tp, then_branch, else_branch);
    // S3.5: neither arm runs for an error condition, which contributes to the join.
    if (condition && lambda_type_has_proven_error(condition->type)) {
        node->type = lambda_type_union_normalized(tp->pool, node->type, &TYPE_ERROR);
    } else if (condition && lambda_type_accepts_error(condition->type)) {
        node->type = set_type_any(tp, ANY_JOIN);
    }
    validate_if_branch_homogeneity(tp, span, then_branch, else_branch);
}

static Type* direct_range_bound_member_type(AstNode* bound) {
    bound = ast_unwrap_primary_to_leaf(bound);
    if (!bound || !bound->type) return NULL;
    if (bound->type->type_id == LMD_TYPE_STRING) return &TYPE_STRING;
    if (is_numeric_type_id(bound->type->type_id)) return &TYPE_INT;
    // S11.1.3: an arithmetic bound can form an integer range or fail, but
    // cannot produce a character range even when its operand types are open.
    if (bound->node_type == AST_NODE_BINARY) {
        switch (((LambdaAstBinaryNode*)bound)->op) {
        case OPERATOR_ADD: case OPERATOR_SUB: case OPERATOR_MUL:
        case OPERATOR_DIV: case OPERATOR_IDIV: case OPERATOR_MOD:
        case OPERATOR_POW:
            return &TYPE_INT;
        default:
            break;
        }
    } else if (bound->node_type == AST_NODE_UNARY) {
        Operator op = ((AstUnaryNode*)bound)->op;
        if (op == OPERATOR_NEG || op == OPERATOR_POS) return &TYPE_INT;
    }
    return NULL;
}

static Type* direct_range_element_type(Transpiler* tp, AstNode* source) {
    AstNode* value = ast_unwrap_primary(source);
    while (value && value->node_type == AST_NODE_UNARY &&
            ((AstUnaryNode*)value)->op == OPERATOR_PROPAGATE)
        value = ast_unwrap_primary(((AstUnaryNode*)value)->operand);
    if (value && value->node_type == AST_NODE_IDENT) {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)value;
        if (ident->entry && !ident->entry->is_mutable && ident->entry->node &&
                ident->entry->node->node_type == AST_NODE_VARIABLE_DECLARATOR) {
            value = ast_unwrap_primary(((LambdaAstDeclaratorNode*)ident->entry->node)->init);
        }
    }
    if (value && value->node_type == AST_NODE_BINARY &&
            ((LambdaAstBinaryNode*)value)->op == OPERATOR_TO) {
        LambdaAstBinaryNode* range = (LambdaAstBinaryNode*)value;
        // S11.1.3: successful bounds share a domain, so either known bound
        // determines the member type even when the other bound is dynamic.
        Type* member = direct_range_bound_member_type(range->left);
        if (!member) member = direct_range_bound_member_type(range->right);
        if (member) return member;
    }
    // range construction may fail, but its members are integers or codepoint
    // strings, never Error values. Keep that distinction at call admission
    // without narrowing an unknown character range to int (S11.1.3, S7.7.3).
    return lambda_type_union_normalized(tp->pool, &TYPE_INT, &TYPE_STRING);
}

static Type* direct_loop_value_type(Transpiler* tp, AstNode* source,
        bool key_only) {
    if (key_only || !source || !source->type) {
        return set_type_any(tp, ANY_LOOP_SRC);
    }
    Type* source_type = source->type;
    if (source_type->type_id == LMD_TYPE_ARRAY_NUM ||
            source_type->type_id == LMD_TYPE_ARRAY) {
        TypeArray* array = !is_global_simple_type(source_type)
            ? (TypeArray*)source_type : NULL;
        if (array && array->nested && (uintptr_t)array->nested > 0x1000) {
            return array->nested;
        }
        return set_type_any(tp, ANY_LOOP_SRC);
    }
    if (source_type->type_id == LMD_TYPE_RANGE) {
        return direct_range_element_type(tp, source);
    }
    if (source_type->type_id == LMD_TYPE_BINARY) return &TYPE_U8;
    return set_type_any(tp, ANY_LOOP_SRC);
}

// The direct reduction builder constructs a join predicate before the binding
// reduction installs its new loop name. Reattach only unresolved identifiers
// for that binding; otherwise T0 evaluates `c.id`/`r.id` as ItemError while MIR
// still resolves the same source name during lowering (D9.3.1/D8.3.1).
static void direct_rebind_join_ident(AstNode* node, String* name,
        NameEntry* entry) {
    if (!node || !name || !entry) return;
    switch (node->node_type) {
    case AST_NODE_IDENT: {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)node;
        if (!ident->entry && ident->name && ident->name->len == name->len &&
                memcmp(ident->name->chars, name->chars, name->len) == 0) {
            ident->entry = entry;
            if (entry->node && entry->node->type) ident->type = entry->node->type;
        }
        return;
    }
    case AST_NODE_PRIMARY:
        direct_rebind_join_ident(((AstPrimaryNode*)node)->expr, name, entry);
        return;
    case AST_NODE_BINARY:
    case AST_NODE_PIPE: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        direct_rebind_join_ident(binary->left, name, entry);
        direct_rebind_join_ident(binary->right, name, entry);
        return;
    }
    case AST_NODE_UNARY:
    case AST_NODE_SPREAD:
        direct_rebind_join_ident(((AstUnaryNode*)node)->operand, name, entry);
        return;
    case AST_NODE_MEMBER_EXPR: {
        // Dotted field names are keys, not bindings; only the object side can
        // refer to the just-installed loop variable.
        direct_rebind_join_ident(((LambdaAstFieldNode*)node)->object, name, entry);
        return;
    }
    case AST_NODE_INDEX_EXPR: {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
        direct_rebind_join_ident(field->object, name, entry);
        if (!field->field || field->field->node_type != AST_NODE_IDENT)
            direct_rebind_join_ident(field->field, name, entry);
        return;
    }
    case AST_NODE_PATH_INDEX_EXPR:
        direct_rebind_join_ident(((AstPathIndexNode*)node)->base_path, name, entry);
        direct_rebind_join_ident(((AstPathIndexNode*)node)->segment_expr, name, entry);
        return;
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        direct_rebind_join_ident(call->function, name, entry);
        for (AstNode* arg = call->argument; arg; arg = arg->next)
            direct_rebind_join_ident(arg, name, entry);
        return;
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        direct_rebind_join_ident(branch->cond, name, entry);
        direct_rebind_join_ident(branch->then, name, entry);
        direct_rebind_join_ident(branch->otherwise, name, entry);
        return;
    }
    default:
        return;
    }
}

// LSF_FOR_BINDING tail: the index annotation and the index binding node.
static AstLoopNode* build_loop_syntax(Transpiler* tp, SourceSpan span,
        LambdaToken name_token, LambdaToken index_token, uint32_t flags,
        AstNode* index_type, AstNode* source, AstNode* join) {
    AstLoopNode* loop = (AstLoopNode*)alloc_syntax_node(tp,
        AST_NODE_FOR_CLAUSE, span, sizeof(AstLoopNode), LSF_FOR_BINDING, 2);
    StrView name = source_span_text(tp, name_token.span);
    loop->name = name_pool_create_strview(tp->name_pool, name);
    loop->index_name = index_token.kind
        ? name_pool_create_strview(tp->name_pool,
            source_span_text(tp, index_token.span)) : NULL;
    loop->as = source;
    loop->on = join;
    // S8.1.1v2: the axis picks the key class -- `at` the NameKeys, `of` the
    // IntKeys, `in` both
    loop->key_filter = (flags & LAMBDA_REDUCTION_FLAG_KEY_ONLY) ? LOOP_KEY_SYMBOL
        : (flags & LAMBDA_REDUCTION_FLAG_INT_ONLY) ? LOOP_KEY_INT : LOOP_KEY_ALL;
    // S8.1.3: the AXIS (`in`/`at`) selects which members are walked — that is
    // `key_filter` above — while the ARITY selects the projection. `for (k at c)`
    // binds the key, but the paired `for (k, v at c)` walks the same name-keyed
    // members and binds (key, value): `index_name` is the key slot and `name` is
    // the value slot by construction, so key_only must not also redirect `name`
    // to the key. Leaving it set bound BOTH names to the key (LR02-8).
    loop->key_only = (flags & (LAMBDA_REDUCTION_FLAG_KEY_ONLY |
        LAMBDA_REDUCTION_FLAG_INT_ONLY)) != 0 && !loop->index_name;
    loop->optional = (flags & LAMBDA_REDUCTION_FLAG_OPTIONAL) != 0;
    void** tail = syntax_tail((AstNode*)loop, sizeof(AstLoopNode));
    tail[0] = index_type;
    if (loop->index_name) {
        // the index binding is spelled by its own token
        AstNamedNode* index = (AstNamedNode*)alloc_ast_node_from_span(tp,
            AST_NODE_FOR_INDEX, index_token.span, sizeof(AstNamedNode));
        index->name = loop->index_name;
        tail[1] = index;
    }
    return loop;
}

static void resolve_loop(Transpiler* tp, AstLoopNode* loop) {
    SourceSpan span = loop->source_span;
    AstNode* source = loop->as;
    AstNode* join = loop->on;
    void** tail = syntax_tail((AstNode*)loop, sizeof(AstLoopNode));
    AstNode* index_type = (AstNode*)tail[0];
    // `for (i of c)` binds the position itself, a known int on every container
    loop->type = loop->key_only && loop->key_filter == LOOP_KEY_INT ? &TYPE_INT
        : direct_loop_value_type(tp, source, loop->key_only);

    Type* key_contract = index_type ? direct_function_contract(index_type) : NULL;
    if (loop->index_name && key_contract) {
        // S8.1.3v2: the annotation names a key class. On `in` it narrows the
        // walk; on `at`/`of` it must restate the axis, never contradict it.
        int want = key_contract->type_id == LMD_TYPE_INT ? LOOP_KEY_INT
            : key_contract->type_id == LMD_TYPE_SYMBOL ? LOOP_KEY_SYMBOL : LOOP_KEY_ALL;
        if (want == LOOP_KEY_ALL) record_semantic_error_span(tp, index_type->source_span,
            ERR_INVALID_OPERATION, "for index type must be int or symbol");
        else if (loop->key_filter != LOOP_KEY_ALL && loop->key_filter != want)
            record_semantic_error_span(tp, index_type->source_span, ERR_INVALID_OPERATION,
                "for index type contradicts the `at`/`of` axis: `at` walks symbol keys, `of` int keys");
        else loop->key_filter = (LoopKeyFilter)want;
    }
    if (loop->index_name) {
        AstNamedNode* index = (AstNamedNode*)tail[1];
        index->type = loop->key_filter == LOOP_KEY_INT ? &TYPE_INT :
            loop->key_filter == LOOP_KEY_SYMBOL ? &TYPE_SYMBOL :
            set_type_any(tp, ANY_LOOP_SRC);
        lambda_ast_register_name(tp, index);
        loop->index_entry = lookup_name_in_current_scope(tp, loop->index_name);
    }
    // AstLoopNode diverges from AstNamedNode immediately after `name`.
    // Register its explicit spelling instead of borrowing that layout.
    push_name_with_spelling(tp, (AstNode*)loop, loop->name, NULL);
    loop->entry = lookup_name_in_current_scope(tp, loop->name);
    if (join) {
        direct_rebind_join_ident(join, loop->name, loop->entry);
        build_join_key_specs(tp, loop, join);
    }
    if (loop->optional && !join) {
        record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
            "optional for binding requires an `on` condition");
    }
}

static void direct_append_clause(AstNode** first, AstNode* item) {
    if (!item) return;
    item->next = NULL;
    if (!*first) {
        *first = item;
        return;
    }
    AstNode* tail = *first;
    while (tail->next) tail = tail->next;
    tail->next = item;
}

static AstLoopControlNode* build_while_syntax(Transpiler* tp, SourceSpan span,
        AstNode* condition, AstNode* body) {
    AstLoopControlNode* node = (AstLoopControlNode*)alloc_syntax_node(tp,
        AST_NODE_LOOP, span, sizeof(AstLoopControlNode), LSF_WHILE, 0);
    node->form = LOOP_FORM_WHILE;
    node->cond = condition;
    node->body = body;
    return node;
}

struct LoopOutcomeRefresh {
    Transpiler* tp;
    uint32_t loop_start;
    bool changed;
    AstNode* once_head;
    uint32_t first_read;
    bool refresh_calls;
    bool* global_changed;
};

static void refresh_loop_outcome_child(AstNode* node, void* data) {
    LoopOutcomeRefresh* owner = (LoopOutcomeRefresh*)data;
    if (node == owner->once_head) return;
    LoopOutcomeRefresh children = {owner->tp, owner->loop_start, false, owner->once_head,
        owner->first_read, owner->refresh_calls, owner->global_changed};
    if (node->node_type == AST_NODE_START) {
        LambdaAstCallNode* target = ((AstStartNode*)node)->call;
        // S13.1.1v3: a launch carries a packed argument array, validated by
        // validate_start_parts, rather than an ordinary argument list.
        ast_visit_lambda_children((AstNode*)target, refresh_loop_outcome_child, &children);
        TypeFunc* signature = call_function_signature(target);
        if (owner->refresh_calls && signature) {
            target->can_raise = signature->can_raise;
            target->type = function_call_result_type(owner->tp, signature);
        }
        return;
    }
    ast_visit_lambda_children(node, refresh_loop_outcome_child, &children);
    Transpiler* tp = owner->tp;
    if (owner->refresh_calls && node->node_type == AST_NODE_CALL_EXPR) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        TypeFunc* signature = call_function_signature(call);
        int argument_count = ast_linked_node_count(call->argument) + (call->pipe_inject ? 1 : 0);
        bool newly_known_error = signature && !signature->has_explicit_return_contract &&
            !call->propagate &&
            lambda_type_has_proven_error(signature->inferred_return) &&
            !lambda_type_has_proven_error(node->type);
        bool signature_may_error = signature && (signature->can_raise || signature->may_return_error);
        if (signature && (call->can_raise != signature_may_error || newly_known_error)) {
            // Forward calls see the completed ordinary-error contract before
            // acknowledgement and storage planning, independently of source order.
            call->can_raise = signature_may_error;
            node->type = function_call_result_type(tp, signature);
            (void)lambda_ast_validate_call_arguments(tp, call, node->source_span,
                argument_count, call->pipe_receiver);
            retain_call_propagation_errors(tp, call);
            if (call->propagate)
                node->type = lambda_type_remove_error(tp->pool, node->type);
            children.changed = true;
            if (owner->global_changed) *owner->global_changed = true;
        }
        if (signature && !call->parameter_admission_may_fail) {
            // Forward calls acquire their completed parameter contracts here.
            // Only a newly exposed failure changes the parent's outcome facts.
            (void)lambda_ast_validate_call_arguments(tp, call, node->source_span,
                argument_count, call->pipe_receiver);
            retain_call_propagation_errors(tp, call);
            if (call->propagate) node->type = lambda_type_remove_error(tp->pool, node->type);
            if (call->parameter_admission_may_fail) {
                children.changed = true;
                if (owner->global_changed) *owner->global_changed = true;
            }
        }
    }
    if (node->node_type == AST_NODE_IDENT) {
        NameEntry* entry = ((LambdaAstIdentNode*)node)->entry;
        if (entry && !entry->is_mutable && entry->node &&
                entry->node->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                !((LambdaAstDeclaratorNode*)entry->node)->is_type_definition &&
                type_field_unwrap_simple_decl(entry->node->type) == entry->node->type &&
                lambda_type_has_proven_error(entry->node->type) &&
                !lambda_type_has_proven_error(node->type)) {
            // SI14v3: an immutable alias inherits a newly exposed initializer
            // outcome too; only mutable outer bindings cross a loop back edge.
            node->type = entry->node->type;
            owner->changed = true;
            if (owner->global_changed) *owner->global_changed = true;
        }
        // Only an enclosing binding crosses the back-edge. Locals declared in
        // the body are initialized anew before their reads on every iteration.
        if (entry && entry->is_mutable && entry->node &&
                node->source_span.start_byte >= owner->first_read &&
                entry->node->source_span.start_byte < owner->loop_start &&
                (entry->admission_may_fail || lambda_type_has_proven_error(entry->node->type)) &&
                !lambda_type_accepts_error(node->type)) {
            node->type = lambda_type_union_normalized(tp->pool, node->type, &TYPE_ERROR);
            owner->changed = true;
        }
        return;
    }
    if (!children.changed) return;
    switch (node->node_type) {
    case AST_NODE_PRIMARY:
        node->type = ((AstPrimaryNode*)node)->expr->type;
        break;
    case AST_NODE_VARIABLE_DECLARATOR: {
        LambdaAstDeclaratorNode* declaration = (LambdaAstDeclaratorNode*)node;
        if (declaration->declared_type) {
            int line = (int)ast_node_start_point(tp, node).row + 1;
            bool rejected = check_declaration_static_boundary(tp, declaration, declaration->declared_type, line);
            if (rejected && tp->static_warning)
                mark_binding_admission_outcome(tp, declaration->entry);
        } else node->type = declaration->init->type;
        break;
    }
    case AST_NODE_ASSIGN_STAM: {
        AstAssignStamNode* assignment = (AstAssignStamNode*)node;
        node->type = assignment->value->type;
        NameEntry* entry = assignment->target_entry;
        if (entry && !entry->declared_type && entry->node &&
                entry->node->node_type != AST_NODE_PARAM) {
            entry->node->type = lambda_type_union_normalized(tp->pool,
                entry->node->type, node->type);
        } else if (entry && entry->declared_type &&
                static_boundary_relation(node->type, entry->declared_type) == STATIC_BOUNDARY_REJECTED) {
            record_semantic_error_span(tp, node->source_span, ERR_TYPE_MISMATCH,
                "assignment to '%.*s' rejects an error carried across the loop",
                (int)entry->name->len, entry->name->chars);
            if (tp->static_warning) mark_binding_admission_outcome(tp, entry);
        }
        break;
    }
    case AST_NODE_KEY_EXPR: {
        AstNamedNode* named = (AstNamedNode*)node;
        if (!named->declared_type && named->as) node->type = named->as->type;
        break;
    }
    case AST_NODE_ARRAY: resolve_array(tp, (AstArrayNode*)node); break;
    case AST_NODE_MAP: resolve_map(tp, (AstMapNode*)node); break;
    case AST_NODE_CONTENT: {
        AstListNode* block = (AstListNode*)node;
        if (block->procedural_results) {
            int values = 0, declarations = 0, statements = 0;
            AstNode* last = ast_proc_block_last_value(block->item, &values, &declarations, &statements);
            node->type = last && last->type ? last->type : &TYPE_NULL;
        }
        break;
    }
    case AST_NODE_FUNC:
    case AST_NODE_PROC:
    case AST_NODE_FUNC_EXPR: {
        AstFuncNode* fn = (AstFuncNode*)node;
        TypeFunc* signature = lambda_type_func_signature(node->type);
        if (signature) {
            signature->inferred_return = signature->is_proc
                ? infer_procedural_return_type(tp, fn) : fn->body->type;
            validate_function_return_contract(tp, fn, signature);
        }
        return; // creating a closure does not evaluate its body
    }
    case AST_NODE_UNARY:
        if (((AstUnaryNode*)node)->op == OPERATOR_PROPAGATE) break;
        // a refreshed call can propagate its error away; changed is not an error outcome.
        resolve_unary(tp, (AstUnaryNode*)node);
        break;
    case AST_NODE_BINARY:
        resolve_binary(tp, (LambdaAstBinaryNode*)node);
        break;
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM:
        resolve_handler(tp, (AstHandlerNode*)node);
        break;
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        if (call->propagate) break;
        AstNode* callee = ast_unwrap_primary(call->function);
        if (callee && callee->node_type == AST_NODE_SYS_FUNC &&
                sysfunc_observes_error(((AstSysFuncNode*)callee)->fn_info)) break;
        TypeFunc* signature = call_function_signature(call);
        TypeParam* parameter = signature ? signature->param : NULL;
        bool forwards_error = !signature || lambda_type_has_proven_error(
            callee ? callee->type : NULL);
        for (AstNode* argument = call->argument; argument; argument = argument->next) {
            if (lambda_type_has_proven_error(argument->type) &&
                    (!parameter || !lambda_type_accepts_error(parameter->contract_type)))
                forwards_error = true;
            if (parameter) parameter = parameter->next;
        }
        if (forwards_error)
            node->type = lambda_type_union_normalized(tp->pool, node->type, &TYPE_ERROR);
        break;
    }
    case AST_NODE_RETURN_STAM:
        node->type = ((AstReturnNode*)node)->value->type;
        break;
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
        // receiver errors change metadata reads differently from ordinary
        // fields; reuse the read oracle instead of adding a blanket error.
        resolve_field(tp, (LambdaAstFieldNode*)node);
        break;
    case AST_NODE_IF_EXPR:
        // a changed child can contain an error as data (for example in a map
        // field). Recompute evaluated branch outcomes instead of promoting it.
        resolve_if(tp, (AstIfNode*)node);
        break;
    default: break;
    }
    owner->changed = true;
}

static void refresh_loop_outcomes(Transpiler* tp, AstNode* loop) {
    // The outer foreach source is evaluated once before any body store;
    // inner row sources and the body can observe loop-carried outcomes.
    AstNode* once_head = loop->node_type == AST_NODE_FOR_EXPR
        ? ((AstForNode*)loop)->loop : NULL;
    LoopOutcomeRefresh facts = {tp, loop->source_span.start_byte, false, once_head, 0, false, NULL};
    do {
        facts.changed = false;
        ast_visit_lambda_children(loop, refresh_loop_outcome_child, &facts);
    } while (facts.changed && !tp->error_count);
}

static AstFuncNode* indexed_procedure(const AstFunctionIndexEntry& entry) {
    AstNode* node = entry.node;
    if (!node || (node->node_type != AST_NODE_PROC && node->node_type != AST_NODE_FUNC_EXPR))
        return NULL;
    return lambda_type_func_is_proc(node->type) ? (AstFuncNode*)node : NULL;
}

static bool bare_scalar_literal(Transpiler* tp, AstNode* node) {
    node = ast_unwrap_primary_to_leaf(node);
    Item value;
    return node && node->node_type == AST_NODE_PRIMARY &&
        ast_static_literal_item(tp, node, &value) && !item_is_error(value);
}

static bool fresh_literal_store_is_proven(Transpiler* tp, AstCompoundAssignNode* store,
        const AstCowPath& path, NameEntry* root) {
    if (store->node_type != AST_NODE_INDEX_ASSIGN_STAM || path.count || root->declared_type ||
            !root->node || root->node->node_type != AST_NODE_VARIABLE_DECLARATOR ||
            !store->key || store->key->next) return false;
    AstNode* declaration = ast_index_parent(&tp->ast_index, root->node);
    // At its next statement a single fresh var still has the literal's
    // length. A literal RHS cannot run a call that changes the owner.
    if (!declaration || declaration->node_type != AST_NODE_VAR_STAM ||
            declaration->next != store || root->node->next) return false;
    AstNode* init = ast_unwrap_primary_to_leaf(((LambdaAstDeclaratorNode*)root->node)->init);
    int64_t position = 0;
    if (!init || init->node_type != AST_NODE_ARRAY ||
            !bare_scalar_literal(tp, store->key) ||
            !ast_constant_integer_value(tp, store->key, &position) || position < 0 ||
            !bare_scalar_literal(tp, store->value)) return false;
    for (AstNode* item = ((AstArrayNode*)init)->item; item; item = item->next) {
        // Literal items occupy a single slot. An arbitrary expression can
        // produce a spreadable list or end the initializer early.
        if (!bare_scalar_literal(tp, item)) return false;
        if (position-- == 0) return true;
    }
    return false;
}

static void complete_store_outcomes(Transpiler* tp) {
    AstIndex* index = &tp->ast_index;
    for (AstNodeId id = 0; id < index->count; id++) {
        AstNode* node = index->nodes[id];
        if (node->node_type != AST_NODE_INDEX_ASSIGN_STAM &&
                node->node_type != AST_NODE_MEMBER_ASSIGN_STAM) continue;
        AstFunctionId owner = index->owner_functions[id];
        if (owner >= index->function_count) continue;
        AstFuncNode* fn = indexed_procedure(index->functions[owner]);
        if (!fn) continue;
        AstCompoundAssignNode* store = (AstCompoundAssignNode*)node;
        AstCowPath path = {};
        if (!ast_collect_cow_path(&path, store->object)) continue;
        NameEntry* root = ph_path_root(&path);
        if (!root || fresh_literal_store_is_proven(tp, store, path, root)) continue;
        AstListNode* block = ast_binding_scope_block(index, root);
        AstNodeId block_id = ast_index_find(index, block);
        // S7.7.6v2: inner same-frame blocks consume the skip as their own
        // result. A parameter, captured owner or body-local store exits the call.
        if (block_id < index->count && index->owner_functions[block_id] == owner &&
                block != ast_unwrap_primary_to_leaf(fn->body)) {
            block->lambda_store_error_outcome = true;
            fn->lambda_has_inner_store_outcome = true;
        } else {
            fn->lambda_store_error_exit = true;
        }
    }
    for (AstFunctionId id = 0; id < index->function_count; id++) {
        AstFuncNode* fn = indexed_procedure(index->functions[id]);
        if (!fn) continue;
        TypeFunc* signature = lambda_type_func_signature(fn->type);
        if (!signature || signature->may_return_error) continue;
        if (fn->lambda_store_error_exit) signature->may_return_error = true;
        else if (fn->lambda_has_inner_store_outcome) {
            // An inner block can still feed a tail or an explicit return.
            signature->inferred_return = infer_procedural_return_type(tp, fn,
                !fn->lambda_no_explicit_return);
        }
    }
}

static bool complete_outcome_facts(Transpiler* tp, AstScript* script) {
    // Seed the ordinary outcome before the existing call fixed point visits
    // forward and indirect references through the completed signature.
    complete_store_outcomes(tp);
    ArrayList* changed_calls = arraylist_new(8);
    bool changed;
    do {
        changed = false;
        for (uint32_t i = 0; i < tp->ast_index.count; i++) {
            AstNode* node = tp->ast_index.nodes[i];
            if (node->node_type == AST_NODE_CALL_EXPR &&
                    mark_call_borrow_outcomes(tp, (LambdaAstCallNode*)node)) {
                arraylist_append(changed_calls, node);
                changed = true;
            }
        }
    } while (changed);
    for (int i = 0; i < changed_calls->length && !tp->error_count; i++) {
        AstNode* call = (AstNode*)changed_calls->data[i];
        LoopOutcomeRefresh facts = {tp, call->source_span.start_byte, false, NULL,
            call->source_span.end_byte, false, NULL};
        refresh_loop_outcome_child((AstNode*)script, &facts);
    }
    arraylist_free(changed_calls);
    // Borrow publication can reach earlier reads through a loop back-edge.
    for (uint32_t i = 0; i < tp->ast_index.count && !tp->error_count; i++) {
        AstNode* node = tp->ast_index.nodes[i];
        if (node->node_type == AST_NODE_LOOP ||
                (node->node_type == AST_NODE_FOR_EXPR && ast_for_discards_result(node)))
            refresh_loop_outcomes(tp, node);
    }
    do {
        changed = false;
        LoopOutcomeRefresh facts = {tp, 0, false, NULL, UINT32_MAX, true, &changed};
        refresh_loop_outcome_child((AstNode*)script, &facts);
    } while (changed && !tp->error_count);
    return !tp->error_count;
}

static void resolve_while(Transpiler* tp, AstLoopControlNode* node,
        NameScope* loop_scope) {
    SourceSpan span = node->source_span;
    AstNode* condition = node->cond;
    AstNode* body = node->body;
    node->vars = loop_scope;
    if (!ast_scope_allows_local_control(tp->current_scope)) {
        // A loop scope inherits procedure capability; it must not manufacture
        // one for a top-level `while` before this source guard runs.
        record_semantic_error_span(tp, span, ERR_PROC_IN_FN,
            "`while` is only allowed inside a callable (fn or pn)");
    }
    // Keep procedural conditions subject to the mask/container lint; this
    // guards truthy-array control flow (S5.4.1).
    lint_condition_span(tp, span, condition, "while");
    if (body && body->node_type == AST_NODE_CONTENT &&
            !((AstListNode*)body)->vars) {
        ((AstListNode*)body)->vars = loop_scope;
    }
    node->type = set_type_any(tp, ANY_STATEMENT);
    refresh_loop_outcomes(tp, (AstNode*)node);
}

// PTH32: `expr#`. The result shape is whatever the document holds, so it is
// open until the document loads; PTH36 makes it a can-raise read on a provider
// path, so the type admits an error like any pn-family call.
// ============================================================================
// Tier 3: the CRUD statements (PTH60v3, PTH62, PTH68v3)
// ============================================================================

// PTH69v2: a CRUD target is a reference with `#` (post-`#` steps re-appended),
// an `open` alias, or a Tier-1 binding of a head node plus member steps. A
// member/index target is SPLIT here into (object, key) because a head-anchored
// edit needs the container and the step within it, not a navigated value.
//
// PTH72v2/PTH73: `=`, `push` and `splice` are Tier 2 ONLY and `put`/`del`/
// `output` Tier 3 only. A `var` root is therefore a compile error naming
// `open`: a `var` is a Tier-2 value, and a CRUD statement never changes what
// its target expression reads, so a `var` root could only mislead.
static bool crud_reject_var_root(Transpiler* tp, SourceSpan span, AstNode* target) {
    AstNode* root = target;
    while (root) {
        switch (root->node_type) {
        case AST_NODE_PRIMARY: root = ((AstPrimaryNode*)root)->expr; continue;
        case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR:
            root = ((LambdaAstFieldNode*)root)->object; continue;
        case AST_NODE_IDENT: {
            NameEntry* entry = ((LambdaAstIdentNode*)root)->entry;
            if (entry && entry->is_mutable) {
                record_semantic_error_span(tp, span, ERR_SEMANTIC_ERROR,
                    "a 'var' is Tier 2 and never a CRUD root; its writes are "
                    "local (S9.1). Use 'open v = <document> { put v... }' to "
                    "write the document");
                return false;
            }
            return true;
        }
        default: return true;
        }
    }
    return true;
}

// Until it resolves, a `put`/`del` edit holds its whole target in `object`.
static AstCrudNode* build_crud_syntax(Transpiler* tp, SourceSpan span,
        uint8_t write_op, AstNode* target, AstNode* value) {
    AstCrudNode* node = (AstCrudNode*)alloc_syntax_node(tp, AST_NODE_CRUD_STAM,
        span, sizeof(AstCrudNode), LSF_CRUD, 0);
    node->write_op = write_op;
    node->object = target;
    node->value = value;
    return node;
}

static void resolve_crud(Transpiler* tp, AstCrudNode* node) {
    SourceSpan span = node->source_span;
    uint8_t write_op = node->write_op;
    AstNode* target = node->object;
    node->type = &TYPE_NULL;
    if (!crud_reject_var_root(tp, span, target)) {
        node->object = target;
        return;
    }
    AstNode* effective = target;
    while (effective && effective->node_type == AST_NODE_PRIMARY) {
        effective = ((AstPrimaryNode*)effective)->expr;
    }
    // `before`/`after` anchor to a NODE, never to a location, so their target
    // is never split — the runtime reads the node's own position instead.
    bool positional = write_op == WRITE_OP_BEFORE || write_op == WRITE_OP_AFTER ||
        write_op == WRITE_OP_INTO;
    if (!positional && effective &&
            (effective->node_type == AST_NODE_MEMBER_EXPR ||
             effective->node_type == AST_NODE_INDEX_EXPR)) {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)effective;
        node->object = field->object;
        node->key = field->field;
    } else {
        node->object = target;
    }
}

static AstOpenNode* build_open_syntax(Transpiler* tp, SourceSpan span,
        AstNode* target, AstNode* body, String* alias, AstNode* alias_decl) {
    AstOpenNode* node = (AstOpenNode*)alloc_syntax_node(tp, AST_NODE_OPEN_STAM,
        span, sizeof(AstOpenNode), LSF_OPEN, 0);
    node->target = target;
    node->body = body;
    node->alias = alias;
    node->alias_decl = alias_decl;
    return node;
}

static void resolve_force(Transpiler* tp, AstUnaryNode* node) {
    node->op = OPERATOR_FORCE;
    node->op_str = strview_from_cstr("#");
    node->type = set_type_any(tp, ANY_FORCE);
}

// PTH40: `&expr`. Total by the sys-fn absence rule (S7.4.5) -- a scalar, a
// runtime literal and a local copy all answer null, never a raise -- so the
// result is `reference | null` and never carries an error.
static void resolve_address_of(Transpiler* tp, AstUnaryNode* node) {
    node->op = OPERATOR_ADDRESS_OF;
    node->op_str = strview_from_cstr("&");
    node->type = set_type_any(tp, ANY_ADDRESS_OF);
}

// a postfix propagate node can become a call with its immutable call plan
static constexpr size_t propagate_node_size = sizeof(LambdaAstCallNode) > sizeof(AstUnaryNode)
    ? sizeof(LambdaAstCallNode) : sizeof(AstUnaryNode);

// `expr^`. On a call the `^` is a flag of that call, so the call takes the
// propagate node's place: its fields move into this node (the sibling link
// stays) and the primary wrappers between them drop out of the tree.
static void resolve_propagate(Transpiler* tp, AstUnaryNode* node) {
    SourceSpan span = node->source_span;
    AstNode* operand = node->operand;
    AstNode* effective = operand;
    while (effective && effective->node_type == AST_NODE_PRIMARY) {
        effective = ((AstPrimaryNode*)effective)->expr;
    }
    bool may_error = operand && operand->type &&
        lambda_type_accepts_error(operand->type);
    may_error |= ordinary_outcome_has_error(tp, operand);
    Type* explicit_contract = NULL;
    if (effective && effective->node_type == AST_NODE_IDENT) {
        NameEntry* entry = ((LambdaAstIdentNode*)effective)->entry;
        if (entry) explicit_contract = entry->declared_type;
    } else if (effective && (effective->node_type == AST_NODE_MEMBER_EXPR ||
            effective->node_type == AST_NODE_INDEX_EXPR)) {
        explicit_contract = declared_compound_destination_type(tp, effective, NULL);
    }
    if (effective && effective->node_type == AST_NODE_CALL_EXPR) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)effective;
        call->propagate = true;
        retain_call_propagation_errors(tp, call);
        TypeFunc* signature = call->function
            ? lambda_type_func_signature(call->function->type) : NULL;
        if (call->can_raise && signature) {
            Type* success = function_success_result_type(signature);
            if (success) call->type = success;
        }
    }
    if (!may_error && (!effective || effective->node_type != AST_NODE_CALL_EXPR))
        diagnose_clean_propagation(tp, span, explicit_contract);
    Type* success = operand && operand->type
        ? lambda_type_remove_error(tp->pool, operand->type) : NULL;
    if (!success) success = set_type_any(tp, ANY_ERROR_RECOVERY);
    if (effective && effective->node_type == AST_NODE_CALL_EXPR) {
        operand->type = success;
        effective->type = success;
        AstNode* next = node->next;
        memcpy(node, effective, sizeof(LambdaAstCallNode));
        node->next = next;
        return;
    }
    node->op = OPERATOR_PROPAGATE;
    node->prefix = false;
    node->type = success;
    node->op_str = source_span_text(tp, span);
}

// ============================================================================
// Direct front end, syntax phase
// ============================================================================
// The parser reports each committed production to this sink, which allocates
// the retained nodes as the productions complete. It records only what the
// source spells -- names are interned, never looked up -- and leaves every
// binding, type, constant, scope and diagnostic to the resolve pass.

static StrView direct_token_text(Transpiler* tp, LambdaToken token) {
    return source_span_text(tp, token.span);
}

static StrView direct_key_text(Transpiler* tp, LambdaToken token) {
    StrView name = direct_token_text(tp, token);
    // symbol keys retain their quotes in source, but map and element shapes
    // must store the bare field name so quoted attributes use normal lookup.
    if (token.kind == LAMBDA_TOK_SYMBOL && name.length >= 2 &&
            name.str[0] == '\'' && name.str[name.length - 1] == '\'') {
        name.str++;
        name.length -= 2;
        // shapes and path steps must intern decoded spelling, just like symbol values.
        if (memchr(name.str, '\\', name.length)) {
            String* decoded = decode_quoted_content(tp, token.span, name.str, (int)name.length);
            if (decoded) return strview_init(decoded->chars, decoded->len);
            record_semantic_error_span(tp, token.span, ERR_SEMANTIC_ERROR,
                "unable to decode quoted name");
            return strview_init("", 0);
        }
    }
    return name;
}

static String* direct_token_name(Transpiler* tp, LambdaToken token) {
    return name_pool_create_strview(tp->name_pool, direct_token_text(tp, token));
}

static String* syntax_intern_name(LambdaSyntaxSink* sink, StrView spelling) {
    if (!spelling.length) return name_pool_create_strview(sink->tp->name_pool, spelling);
    const unsigned char* bytes = (const unsigned char*)spelling.str;
    size_t hash = spelling.length * 31 + bytes[0] * 17 +
        bytes[spelling.length / 2] * 7 + bytes[spelling.length - 1];
    String** slot = &sink->recent_names[hash % LambdaSyntaxSink::NAME_CACHE_SIZE];
    String* cached = *slot;
    // Only a byte-for-byte match can bypass the pool's Unicode normalization.
    if (cached && cached->len == spelling.length &&
            memcmp(cached->chars, spelling.str, spelling.length) == 0) return cached;
    return *slot = name_pool_create_strview(sink->tp->name_pool, spelling);
}

static_assert(sizeof(SourceSpan) <= sizeof(void*),
    "a source span must fit one syntax tail slot");

static void syntax_tail_set_span(void** slot, SourceSpan span) {
    memcpy(slot, &span, sizeof(span));
}

static SourceSpan syntax_tail_span(void* const* slot) {
    SourceSpan span;
    memcpy(&span, slot, sizeof(span));
    return span;
}

// The parser reads a zero reduction value as "no value" and substitutes the
// reduction's structural hash, so an absent node travels as this sentinel.
static AstNode g_syntax_absent;

static LambdaParseValue syntax_value(AstNode* node) {
    return (LambdaParseValue)(uintptr_t)(node ? node : &g_syntax_absent);
}

static AstNode* syntax_node(LambdaParseValue value) {
    AstNode* node = (AstNode*)(uintptr_t)value;
    return node == &g_syntax_absent ? NULL : node;
}

static AstNode* syntax_child(const LambdaParseReduction* reduction,
        uint32_t index) {
    return index < reduction->child_count
        ? syntax_node(reduction->children[index]) : NULL;
}

static void syntax_attach_node(LambdaSyntaxSink* sink, AstNode* host,
        LambdaSyntaxAttachKind kind, AstNode* node) {
    if (node) {
        syntax_attach(sink, host, kind, node, ERR_SYNTAX_ERROR,
            node->source_span, NULL);
    }
}

// A syntax error the resolve pass reports when it reaches `host`, so every
// diagnostic keeps its source order.
static void syntax_attach_diagnostic(LambdaSyntaxSink* sink, AstNode* host,
        LambdaErrorCode code, SourceSpan span, const char* message) {
    syntax_attach(sink, host, LSA_DIAGNOSTIC, NULL, code, span, message);
}

// An item ends a list when it is appended. A chain it still carries -- the
// later clauses of `import a, b` or `type A = ..., B = ...` -- leaves the
// tree, but each of those clauses still resolves right after the item.
static void syntax_detach_tail(LambdaSyntaxSink* sink, AstNode* item) {
    for (AstNode* dropped = item->next; dropped; dropped = dropped->next) {
        syntax_attach_node(sink, item, LSA_AFTER, dropped);
    }
    item->next = NULL;
}

static AstNode* syntax_children(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction, uint32_t start) {
    AstChain list;
    for (uint32_t i = start; i < reduction->child_count; i++) {
        AstNode* item = syntax_child(reduction, i);
        if (!item) continue;
        syntax_detach_tail(sink, item);
        list.append(item);
    }
    return list.head;
}

typedef struct DirectAppendTail {
    AstNode* head;
    AstNode* tail;
} DirectAppendTail;

static uint64_t direct_append_tail_hash(const void* item, uint64_t seed0,
        uint64_t seed1) {
    const DirectAppendTail* entry = (const DirectAppendTail*)item;
    return hashmap_hash_xxhash3_bytes(&entry->head, sizeof(entry->head), seed0, seed1);
}

static int direct_append_tail_compare(const void* a, const void* b,
        void* udata) {
    (void)udata;
    const DirectAppendTail* left = (const DirectAppendTail*)a;
    const DirectAppendTail* right = (const DirectAppendTail*)b;
    return left->head == right->head ? 0 :
        (uintptr_t)left->head < (uintptr_t)right->head ? -1 : 1;
}

// The grammar's left-recursive list production keeps the same head through
// every append. Cache that one stable builder list; other callers can detach
// and reparent their children, so they deliberately retain the simple walk.
static AstNode* syntax_append_reduction_list(LambdaSyntaxSink* sink,
        AstNode* first, AstNode* item) {
    if (!item) return first;
    if (first && !first->next && lambda_ast_build_state(first).syntax_form == LSF_TYPE_STAM &&
            lambda_ast_build_state(item).syntax_form == LSF_TYPE_STAM && first->node_type == item->node_type) {
        // keep every comma-separated alias in the semantic tree; detached
        // clauses resolve names but cannot publish patterns or local types.
        AstNode** declaration = &((AstLetNode*)first)->declare;
        while (*declaration) declaration = &(*declaration)->next;
        *declaration = ((AstLetNode*)item)->declare;
        return first;
    }
    syntax_detach_tail(sink, item);
    if (!first) return item;
    if (!sink->append_tails) {
        sink->append_tails = hashmap_new(sizeof(DirectAppendTail), 128, 0, 0,
            direct_append_tail_hash, direct_append_tail_compare, NULL, NULL);
        if (!sink->append_tails) {
            sink->failed = true;
            return first;
        }
    }
    DirectAppendTail key = {.head = first};
    const DirectAppendTail* cached = (const DirectAppendTail*)hashmap_get(
        sink->append_tails, &key);
    AstNode* tail = cached ? cached->tail : NULL;
    // The cache may be absent on the first left-recursive reduction. A tail
    // that was extended outside this production is repaired by one walk.
    if (!tail || tail->next) {
        tail = first;
        while (tail->next) tail = tail->next;
    }
    tail->next = item;
    DirectAppendTail updated = {.head = first, .tail = item};
    hashmap_set(sink->append_tails, &updated);
    if (hashmap_oom(sink->append_tails)) sink->failed = true;
    return first;
}

static bool direct_function_name_token(LambdaTokenKind kind) {
    // Keep this small lexical predicate aligned with the parser's context-
    // sensitive `token_is_key`: declarations may use soft keywords as names.
    return kind == LAMBDA_TOK_IDENTIFIER || kind == LAMBDA_TOK_BASE_TYPE ||
        kind == LAMBDA_TOK_SYMBOL || kind == LAMBDA_TOK_TYPE ||
        (kind >= LAMBDA_TOK_LET && kind <= LAMBDA_TOK_GT_WORD) ||
        kind == LAMBDA_TOK_STAR;
}

bool lambda_literal_kind_from_token(LambdaTokenKind token, LambdaAstLiteralKind* kind) {
    if (!kind) return false;
    switch (token) {
    case LAMBDA_TOK_STRING: *kind = LAMBDA_AST_LITERAL_STRING; return true;
    case LAMBDA_TOK_SYMBOL: *kind = LAMBDA_AST_LITERAL_SYMBOL; return true;
    case LAMBDA_TOK_BINARY: *kind = LAMBDA_AST_LITERAL_BINARY; return true;
    case LAMBDA_TOK_DATETIME: *kind = LAMBDA_AST_LITERAL_DATETIME; return true;
    case LAMBDA_TOK_NAMED_VALUE: *kind = LAMBDA_AST_LITERAL_NAMED_VALUE; return true;
    case LAMBDA_TOK_INTEGER: *kind = LAMBDA_AST_LITERAL_INTEGER; return true;
    case LAMBDA_TOK_FLOAT: *kind = LAMBDA_AST_LITERAL_FLOAT; return true;
    case LAMBDA_TOK_DECIMAL: *kind = LAMBDA_AST_LITERAL_DECIMAL; return true;
    case LAMBDA_TOK_SIZED_INTEGER: *kind = LAMBDA_AST_LITERAL_SIZED_INTEGER; return true;
    case LAMBDA_TOK_SIZED_FLOAT: *kind = LAMBDA_AST_LITERAL_SIZED_FLOAT; return true;
    case LAMBDA_TOK_IMAGINARY: *kind = LAMBDA_AST_LITERAL_IMAGINARY; return true;
    default: return false;
    }
}

// A binding a parenthesized group collects into its `declare` chain (S2.5.4).
static bool ast_group_child_is_declaration(AstNode* item) {
    return item && (item->node_type == AST_NODE_VARIABLE_DECLARATOR ||
        item->node_type == AST_NODE_DECOMPOSE ||
        item->node_type == AST_NODE_LET_STAM);
}

// A member key is a spelling, not a lexical variable reference. In particular,
// built-ins such as `name` must not turn `record.name` into a system-function
// node (D5.6.1).
static AstNode* syntax_member_field(LambdaSyntaxSink* sink, LambdaToken token) {
    Transpiler* tp = sink->tp;
    LambdaAstLiteralKind literal_kind;
    if (lambda_literal_kind_from_token(token.kind, &literal_kind)) {
        return build_literal_syntax(tp, token.span, literal_kind);
    }
    LambdaAstIdentNode* field = (LambdaAstIdentNode*)alloc_syntax_node(tp, AST_NODE_IDENT,
        token.span, sizeof(LambdaAstIdentNode), LSF_MEMBER_NAME, 0);
    field->name = syntax_intern_name(sink, direct_token_text(tp, token));
    return (AstNode*)field;
}

static AstNode* direct_type_from_value(Transpiler* tp, SourceSpan span,
        Type* type) {
    AstTypeNode* node = (AstTypeNode*)alloc_ast_node_from_span(tp, AST_NODE_TYPE,
        span, sizeof(AstTypeNode));
    node->type = type;
    return (AstNode*)node;
}

// A base-type word in value position names its type, or a builtin that shares
// the word's token class (`int64`); the node is identifier-sized so it can
// resolve to either. aux holds the base-type index plus one.
static AstNode* syntax_base_type(Transpiler* tp, SourceSpan span) {
    AstNode* node = alloc_syntax_node(tp, AST_NODE_TYPE, span,
        sizeof(LambdaAstIdentNode), LSF_BASE_TYPE, 0);
    lambda_ast_build_state(node).syntax_aux = (uint16_t)(lambda_base_type_index(
        source_span_text(tp, span)) + 1);
    return node;
}

// A type slot's text parses into type-pattern syntax. A slot the pattern
// grammar rejects becomes the error type, and its diagnostic is reported when
// the slot resolves (D8.3.1).
static AstNode* syntax_type_slot(LambdaSyntaxSink* sink, SourceSpan span,
        TypePatternMode mode) {
    Transpiler* tp = sink->tp;
    StrView source = source_span_text(tp, span);
    TypePatternFailure failure = {ERR_INVALID_LITERAL, NULL};
    AstNode* node = parse_type_pattern_syntax(tp, source.str,
        source.str + source.length, span, mode, &failure);
    if (node) return node;
    AstNode* error = direct_type_from_value(tp, span, (Type*)&LIT_TYPE_ERROR);
    if (failure.message) {
        syntax_attach_diagnostic(sink, error, failure.code, span, failure.message);
    }
    return error;
}

// ---- path literals, built from the parser's own tokens --------------------
// A path root reduction carries the root token, `/` or `\`; each step arrives
// as a member or index reduction that extends the path. The former text
// re-parser was a second path grammar that disagreed with the parser: it
// silently rejected `\.1`, and the stand-in node ran as `file./`.

// S2.4.5v2/PTH23: a registered scheme heading a dotted chain is an absolute root.
static bool direct_path_scheme(StrView name, PathScheme* out) {
    if (strview_equal(&name, "file")) { *out = PATH_SCHEME_FILE; return true; }
    if (strview_equal(&name, "http")) { *out = PATH_SCHEME_HTTP; return true; }
    if (strview_equal(&name, "https")) { *out = PATH_SCHEME_HTTPS; return true; }
    if (strview_equal(&name, "sys")) { *out = PATH_SCHEME_SYS; return true; }
    // PTH44v2: `temp.'name'` addresses an in-memory document; the call form
    // `temp(name, content)` creates one, and `temp.` / `temp(` never overlap.
    if (strview_equal(&name, "temp")) { *out = PATH_SCHEME_TEMP; return true; }
    return false;
}

// One step from its token (S2.4.2v5): a name or quoted symbol is a NameKey, a
// decimal integer an IntKey, `*`/`**` wildcards, `~~` parent and `/` root. A
// malformed integer key names its diagnostic in *error.
static bool direct_path_step(Transpiler* tp, LambdaToken token,
        AstPathSegment* out, const char** error) {
    memset(out, 0, sizeof(*out));
    switch (token.kind) {
    case LAMBDA_TOK_SLASH: out->type = LPATH_SEG_ROOT; return true;
    case LAMBDA_TOK_PARENT: out->type = LPATH_SEG_PARENT; return true;
    case LAMBDA_TOK_STAR: out->type = LPATH_SEG_WILDCARD; return true;
    case LAMBDA_TOK_STAR_STAR: out->type = LPATH_SEG_WILDCARD_REC; return true;
    case LAMBDA_TOK_INTEGER: {
        StrView digits = direct_token_text(tp, token);
        int64_t value = 0;
        for (size_t i = 0; i < digits.length; i++) {
            char ch = digits.str[i];
            if (ch < '0' || ch > '9') {
                *error = "invalid path step: an integer key must be decimal";
                return false;
            }
            int digit = ch - '0';
            if (value > (INT64_MAX - digit) / 10) {
                *error = "invalid path step: integer key is out of range";
                return false;
            }
            value = value * 10 + digit;
        }
        out->type = LPATH_SEG_INT;
        out->int_value = value;
        return true;
    }
    default:
        out->type = LPATH_SEG_NORMAL;
        out->name = name_pool_create_strview(tp->name_pool,
            direct_key_text(tp, token));
        return true;
    }
}

// A fresh step array per reduction: `base` steps plus an optional appended one.
static AstPathSegment* direct_path_steps(Transpiler* tp,
        const AstPathSegment* base, int base_count, const AstPathSegment* step,
        int* count_out) {
    *count_out = base_count + (step ? 1 : 0);
    if (!*count_out) return NULL;
    AstPathSegment* steps = (AstPathSegment*)pool_calloc(tp->pool,
        sizeof(AstPathSegment) * (size_t)*count_out);
    if (base_count) memcpy(steps, base, sizeof(AstPathSegment) * (size_t)base_count);
    if (step) steps[base_count] = *step;
    return steps;
}

static AstNode* direct_path_node(Transpiler* tp, SourceSpan span,
        PathScheme scheme, String* authority, const AstPathSegment* base,
        int base_count, const AstPathSegment* step) {
    AstPathNode* path = (AstPathNode*)alloc_ast_node_from_span(tp,
        AST_NODE_PATH_EXPR, span, sizeof(AstPathNode));
    path->scheme = scheme;
    path->authority = authority;
    path->segments = direct_path_steps(tp, base, base_count, step,
        &path->segment_count);
    path->type = &TYPE_PATH;
    return (AstNode*)path;
}

// S2.4.8 context roots capture the defining source and provider addresses.
static AstNode* direct_context_root(Transpiler* tp, SourceSpan span,
        LambdaToken token, bool access) {
    StrView text = source_span_text(tp, token.span);
    if (strview_equal(&text, "~user")) {
        AstPathSegment step = {};
        step.name = name_pool_create_strview(tp->name_pool, strview_init("user", 4));
        AstPathNode* path = (AstPathNode*)direct_path_node(tp, span, PATH_SCHEME_SYS,
            NULL, &step, 1, NULL);
        path->access = access;
        if (access) path->type = &TYPE_ANY;
        return path;
    }
    if (!strview_equal(&text, "~proc")) {
        AstPathNode* path = (AstPathNode*)direct_path_node(tp, span, PATH_SCHEME_FILE,
            NULL, NULL, 0, NULL);
        path->context_path = strview_equal(&text, "~cwd") ? LAMBDA_CONTEXT_PATH_CWD :
            strview_equal(&text, "~home") ? LAMBDA_CONTEXT_PATH_HOME :
            strview_equal(&text, "~script") ? LAMBDA_CONTEXT_PATH_SCRIPT :
            strview_equal(&text, "~doc") ? LAMBDA_CONTEXT_PATH_DOCUMENT : LAMBDA_CONTEXT_PATH_TEMP;
        // Inline bytes may still have a real source file; synthetic names do not.
        if (path->context_path == LAMBDA_CONTEXT_PATH_SCRIPT && tp->reference &&
                tp->reference[0] != '<') {
            path->context_source = name_pool_create_strview(tp->name_pool,
                strview_init(tp->reference, strlen(tp->reference)));
        }
        path->access = access;
        path->type = &TYPE_ANY;
        return path;
    }
    AstPathSegment steps[2] = {};
    steps[0].name = name_pool_create_strview(tp->name_pool, strview_init("proc", 4));
    steps[1].name = name_pool_create_strview(tp->name_pool, strview_init("self", 4));
    AstPathNode* path = (AstPathNode*)direct_path_node(tp, span, PATH_SCHEME_SYS,
        NULL, steps, 2, NULL);
    path->access = access;
    if (access) path->type = &TYPE_ANY;
    return path;
}

// A computed `[k]` step of a path literal, with the static steps written after
// it. Typed `any`: a key that names nothing makes the whole literal null.
static AstNode* direct_path_index_node(Transpiler* tp, SourceSpan span,
        AstNode* base_path, AstNode* key, const AstPathSegment* base,
        int base_count, const AstPathSegment* step) {
    AstPathIndexNode* path = (AstPathIndexNode*)alloc_syntax_node(tp,
        AST_NODE_PATH_INDEX_EXPR, span, sizeof(AstPathIndexNode),
        LSF_PATH_INDEX, 0);
    path->base_path = base_path;
    path->segment_expr = key;
    path->segments = direct_path_steps(tp, base, base_count, step,
        &path->segment_count);
    path->type = &TYPE_ANY;
    return (AstNode*)path;
}

static bool direct_is_path_literal(AstNode* node) {
    return node && (node->node_type == AST_NODE_PATH_EXPR ||
        node->node_type == AST_NODE_PATH_INDEX_EXPR);
}

// S2.4.1v2: the roots `/` and `\` are complete paths; steps extend them.
static AstNode* direct_path_root(Transpiler* tp, SourceSpan span,
        LambdaToken root) {
    bool access = root.kind == LAMBDA_TOK_SLASH;
    AstPathNode* path = (AstPathNode*)direct_path_node(tp, span, access
        ? PATH_SCHEME_LOGICAL : PATH_SCHEME_REL, NULL, NULL, 0, NULL);
    path->access = access;
    if (access) path->type = &TYPE_ANY;
    return path;
}

static bool direct_path_access(AstNode* node) {
    return node->node_type == AST_NODE_PATH_EXPR && ((AstPathNode*)node)->access;
}

// S2.4.2v5: `[k]` on a path literal is a key step of that literal (`\[1]` is
// `\.1`); on any other value it stays an ordinary index. Parenthesizing ends
// the literal, since its AST is a PRIMARY wrapper.
static AstNode* direct_path_index_step(Transpiler* tp, SourceSpan span,
        AstNode* object, AstNode* key) {
    if (!direct_is_path_literal(object) || direct_path_access(object) || !key || key->next)
        return NULL;
    return direct_path_index_node(tp, span, object, key, NULL, 0, NULL);
}

// A dotted step on a path literal extends it, and on a registered scheme name
// it starts an absolute path. Anything else is member access and returns NULL
// -- including a parenthesized path, whose AST is a PRIMARY wrapper, so
// `(\.a).name` still reads the path value's `name` property. After a computed
// key the step is still a key step: `\[1].name` is `\.1.name`.
static AstNode* syntax_path_member_step(LambdaSyntaxSink* sink,
        SourceSpan span, AstNode* object, LambdaToken step_token) {
    Transpiler* tp = sink->tp;
    if (!object) return NULL;
    if (step_token.kind == LAMBDA_TOK_TILDE_CONTEXT) {
        AstPathNode* base = object->node_type == AST_NODE_PATH_EXPR
            ? (AstPathNode*)object : NULL;
        if (base && !base->access && base->scheme == PATH_SCHEME_REL &&
                base->segment_count == 0) {
            AstNode* path = direct_context_root(tp, span, step_token, false);
            syntax_move_attachments(sink, object, path);
            return path;
        }
        syntax_attach_diagnostic(sink, object, ERR_INVALID_LITERAL,
            step_token.span, "a context root must begin an escaped path");
        object->type = &TYPE_ERROR;
        return object;
    }
    PathScheme scheme = PATH_SCHEME_REL;
    bool literal = direct_is_path_literal(object);
    if (!literal && !direct_path_scheme(ast_node_source(tp, object), &scheme)) return NULL;
    bool access = !literal || direct_path_access(object);
    AstPathSegment step;
    const char* step_error = NULL;
    bool valid = direct_path_step(tp, step_token, &step, &step_error);
    AstNode* path;
    if (object->node_type == AST_NODE_PATH_INDEX_EXPR) {
        AstPathIndexNode* base = (AstPathIndexNode*)object;
        path = direct_path_index_node(tp, span, base->base_path,
            base->segment_expr, base->segments, base->segment_count,
            valid ? &step : NULL);
    } else if (literal) {
        AstPathNode* base = (AstPathNode*)object;
        PathScheme escaped_scheme;
        if (base->scheme == PATH_SCHEME_REL && base->segment_count == 0 &&
                valid && step.type == LPATH_SEG_NORMAL &&
                direct_path_scheme(direct_token_text(tp, step_token), &escaped_scheme)) {
            // Only an unquoted scheme at the capture head selects a provider.
            path = direct_path_node(tp, span, escaped_scheme, NULL, NULL, 0, NULL);
            ((AstPathNode*)path)->needs_authority = escaped_scheme == PATH_SCHEME_FILE;
        } else if (base->needs_authority && valid && step.type == LPATH_SEG_NORMAL) {
            path = direct_path_node(tp, span, base->scheme, step.name, NULL, 0, NULL);
        } else {
            path = direct_path_node(tp, span, base->scheme, base->authority,
                base->segments, base->segment_count, valid ? &step : NULL);
            ((AstPathNode*)path)->context_path = base->context_path;
            ((AstPathNode*)path)->context_source = base->context_source;
            if (base->context_path) path->type = &TYPE_ANY;
            ((AstPathNode*)path)->file_slash = base->file_slash ||
                (base->needs_authority && valid && step.type == LPATH_SEG_ROOT);
        }
        if (base->type == &TYPE_ERROR) valid = false;
    } else if (scheme == PATH_SCHEME_FILE && valid && step.type == LPATH_SEG_NORMAL) {
        path = direct_path_node(tp, span, scheme, step.name, NULL, 0, NULL);
    } else {
        path = direct_path_node(tp, span, scheme, NULL, NULL, 0,
            valid ? &step : NULL);
        ((AstPathNode*)path)->file_slash = scheme == PATH_SCHEME_FILE &&
            valid && step.type == LPATH_SEG_ROOT;
    }
    if (access) {
        ((AstPathNode*)path)->access = true;
        path->type = &TYPE_ANY;
    }
    if (!valid) path->type = &TYPE_ERROR;
    // The scheme token is part of the path literal, not a value-name read;
    // retain any diagnostics attached to the superseded syntax node.
    syntax_move_attachments(sink, object, path);
    if (step_error) {
        syntax_attach_diagnostic(sink, path, ERR_INVALID_LITERAL,
            step_token.span, step_error);
    }
    return path;
}

// ---- syntax-tail layouts of the scope-owning forms --------------------------

// LSF_FUNCTION facts, kept in syntax_aux.
enum {
    LSF_FN_ARROW = 1u << 0,        // `(params) => body`, parsed inside a group
    LSF_FN_VARIADIC = 1u << 2,
    LSF_FN_RAISED = 1u << 3,
    LSF_FN_PUBLIC = 1u << 4,
    LSF_FN_COLOUR_POLY = 1u << 5,
    LSF_FN_METHOD = 1u << 6,       // a method of the object type around it
};

// LSF_FOR tail: its header clauses in source order, then its body.
enum { LSF_FOR_PARTS, LSF_FOR_BODY, LSF_FOR_TAIL };
enum { LSF_FOR_STATEMENT = 1u << 0 };

// LSF_VIEW tail: the written return contract before normalization.
enum { LSF_VIEW_RETURN, LSF_VIEW_ERROR, LSF_VIEW_TAIL };

// LSF_TYPE_ALIAS tail: the aliased type and the declaration's full span.
// PREBOUND marks an alias bound when its name parsed, so a self-reference in
// its body resolves to it (`type Node = {left: Node?}`).
enum { LSF_ALIAS_TYPE, LSF_ALIAS_SPAN, LSF_ALIAS_TAIL };
// PREDECLARED marks a top-level alias bound before the walk (S11.4.12), so a
// reference anywhere in the module resolves to it. EARLY_REFERENCE marks one
// referenced before its body completed: that reference holds the pre-bound
// wrapper, which must carry the completed type.
enum {
    LSF_ALIAS_PREBOUND = 1u << 0,
    LSF_ALIAS_PREDECLARED = 1u << 1,
    LSF_ALIAS_EARLY_REFERENCE = 1u << 2,
};

// LSF_GRAMMAR tail: the body span inside the braces, which the grammar
// loader parses when the declaration resolves (GM5v2).
enum { LSF_GRAMMAR_BODY, LSF_GRAMMAR_TAIL };

// LSF_PATTERN_DEF tail: the island, and the alias its name pre-bound, if any.
enum { LSF_PATTERN_ISLAND, LSF_PATTERN_PREBOUND, LSF_PATTERN_TAIL };

// LSF_OBJECT_TYPE tail: its members in source order, and its base name.
enum { LSF_OBJECT_PARTS, LSF_OBJECT_BASE, LSF_OBJECT_LAYOUT, LSF_OBJECT_TAIL };
enum { LSF_OBJECT_FIELD_DEFAULT, LSF_OBJECT_FIELD_LAYOUT, LSF_OBJECT_FIELD_TAIL };

static void syntax_record_part(LambdaSyntaxSink* sink, void** parts_slot,
        uint8_t kind, AstNode* node) {
    if (!syntax_parts_add(sink->unit, (LambdaSyntaxParts**)parts_slot, kind, node)) {
        sink->failed = true;
    }
}

static AstForNode* syntax_active_for(LambdaSyntaxSink* sink) {
    return sink->loop_depth ? sink->for_nodes[sink->loop_depth - 1] : NULL;
}

static AstObjectTypeNode* syntax_active_object(LambdaSyntaxSink* sink) {
    return sink->type_object_depth
        ? sink->object_nodes[sink->type_object_depth - 1] : NULL;
}

static AstViewNode* syntax_active_view(LambdaSyntaxSink* sink) {
    return sink->view_depth ? sink->view_nodes[sink->view_depth - 1] : NULL;
}

// Records a member of the object type being declared. A member reduced where
// no object type is open has nowhere to go, so it is dropped as before.
static void syntax_object_member(LambdaSyntaxSink* sink, uint8_t kind,
        AstNode* node) {
    AstObjectTypeNode* object = syntax_active_object(sink);
    if (!object) {
        log_error("direct syntax: object-type member outside its declaration");
        return;
    }
    syntax_record_part(sink, &syntax_tail((AstNode*)object,
        sizeof(AstObjectTypeNode))[LSF_OBJECT_PARTS], kind, node);
}

// ---- syntax: the scope-opening productions ----------------------------------

// A view has a functional body but procedural event handlers; its node exists
// from VIEW_BEGIN so the states and handlers reduced inside can attach to it.
static bool syntax_view_begin(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (sink->view_depth >= 64 || reduction->child_count != 1) return false;
    Transpiler* tp = sink->tp;
    AstViewNode* view = (AstViewNode*)alloc_syntax_node(tp, AST_NODE_VIEW,
        reduction->span, sizeof(AstViewNode), LSF_VIEW, LSF_VIEW_TAIL);
    view->is_edit = reduction->detail_token.kind == LAMBDA_TOK_EDIT;
    if (reduction->secondary_token.kind) {
        view->name = direct_token_name(tp, reduction->secondary_token);
    }
    view->pattern = syntax_child(reduction, 0);
    sink->view_nodes[sink->view_depth++] = view;
    return true;
}

static AstNode* syntax_view_state(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    AstViewNode* view = syntax_active_view(sink);
    if (!view || reduction->child_count > 1) return NULL;
    AstStateEntry* state = (AstStateEntry*)alloc_syntax_node(sink->tp,
        AST_NODE_STATE_ENTRY, reduction->span, sizeof(AstStateEntry),
        LSF_VIEW_STATE, 0);
    state->name = direct_token_name(sink->tp, reduction->detail_token);
    // a null value marks an engine-backed binding (bare `state name`); an
    // explicit `state name: null` still yields a literal node, so the two stay
    // distinguishable downstream.
    state->value = syntax_child(reduction, 0);
    AstStateEntry** link = &view->state;
    while (*link) link = &(*link)->next_state;
    *link = state;
    return (AstNode*)state;
}

static bool syntax_view_begin_handler(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    AstViewNode* view = syntax_active_view(sink);
    if (!view || sink->event_handler_depth >= 64) return false;
    AstEventHandler* handler = (AstEventHandler*)alloc_syntax_node(sink->tp,
        AST_NODE_EVENT_HANDLER, reduction->span, sizeof(AstEventHandler),
        LSF_EVENT_HANDLER, 0);
    handler->event = direct_token_name(sink->tp, reduction->detail_token);
    AstEventHandler** link = &view->handler;
    while (*link) link = &(*link)->next_handler;
    *link = handler;
    sink->event_handlers[sink->event_handler_depth++] = handler;
    return true;
}

static AstNode* syntax_view_handler(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (!sink->event_handler_depth || reduction->child_count != 2) return NULL;
    AstEventHandler* handler = sink->event_handlers[sink->event_handler_depth - 1];
    handler->source_span = reduction->span;
    handler->param = (AstNamedNode*)syntax_child(reduction, 0);
    handler->body = syntax_child(reduction, 1);
    return handler->body;
}

static AstNode* syntax_view_finish(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    AstViewNode* view = syntax_active_view(sink);
    if (!view || reduction->child_count < 2) return NULL;
    view->source_span = reduction->span;
    view->param = (AstNamedNode*)syntax_child(reduction, 0);
    view->body = syntax_child(reduction, 1);
    view->is_generative = (reduction->flags & LAMBDA_REDUCTION_FLAG_GENERATIVE_VIEW) != 0;
    if (view->is_generative) lambda_ast_build_state(view->body).syntax_flags |= LSF_CONTENT_GENERATIVE_VIEW;
    void** tail = syntax_tail((AstNode*)view, sizeof(AstViewNode));
    tail[LSF_VIEW_RETURN] = syntax_child(reduction, 2);
    tail[LSF_VIEW_ERROR] = syntax_child(reduction, 3);
    if (reduction->flags & LAMBDA_REDUCTION_FLAG_RAISED) lambda_ast_build_state(view).syntax_aux |= LSF_FN_RAISED;
    return (AstNode*)view;
}

// Top-level `fn`/`pn` declarations are visible to every body in the unit, so
// the header of each is collected, in source order, for predeclaration. Only
// a header at depth zero of every scope-owning production qualifies.
static void syntax_count_header_depth(LambdaSyntaxSink* sink,
        LambdaReductionForm form) {
    switch (form) {
    case LAMBDA_REDUCTION_FORM_OPEN_BEGIN:
    case LAMBDA_REDUCTION_FORM_MATCH_ARM_BEGIN:
    case LAMBDA_REDUCTION_FORM_HANDLER_BEGIN:
    case LAMBDA_REDUCTION_FORM_FOR_BEGIN:
    case LAMBDA_REDUCTION_FORM_WHILE_BEGIN:
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_CONSTRAINT_BEGIN:
    case LAMBDA_REDUCTION_FORM_GROUP_BEGIN:
    case LAMBDA_REDUCTION_FORM_IF_BRANCH_BEGIN:
    case LAMBDA_REDUCTION_FORM_THAT_BEGIN:
    case LAMBDA_REDUCTION_FORM_VIEW_BEGIN:
    case LAMBDA_REDUCTION_FORM_VIEW_HANDLER_BEGIN:
        sink->header_lexical_depth++;
        return;
    case LAMBDA_REDUCTION_FORM_OPEN_END:
    case LAMBDA_REDUCTION_FORM_MATCH_ARM_END:
    case LAMBDA_REDUCTION_FORM_HANDLER_END:
    case LAMBDA_REDUCTION_FORM_FOR_END:
    case LAMBDA_REDUCTION_FORM_WHILE_END:
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_CONSTRAINT_END:
    case LAMBDA_REDUCTION_FORM_GROUP_END:
    case LAMBDA_REDUCTION_FORM_IF_BRANCH_END:
    case LAMBDA_REDUCTION_FORM_THAT_END:
    case LAMBDA_REDUCTION_FORM_VIEW_END:
    case LAMBDA_REDUCTION_FORM_VIEW_HANDLER_END:
        if (sink->header_lexical_depth) sink->header_lexical_depth--;
        return;
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_BEGIN:
        sink->header_object_depth++;
        return;
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_END:
        if (sink->header_object_depth) sink->header_object_depth--;
        return;
    case LAMBDA_REDUCTION_FORM_FUNCTION_END:
        if (sink->header_function_depth) sink->header_function_depth--;
        return;
    default:
        return;
    }
}

// A declaration beginning outside every function, object and lexical scope.
static bool syntax_at_top_level(const LambdaSyntaxSink* sink) {
    return sink->header_function_depth == 0 && sink->header_object_depth == 0 &&
        sink->header_lexical_depth == 0;
}

// The function node exists from FUNCTION_BEGIN: forward references inside its
// own body bind to it, and its signature and body arrive in its syntax tail.
static void syntax_function_begin(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (sink->function_depth >= 64) {
        sink->failed = true;
        return;
    }
    Transpiler* tp = sink->tp;
    uint32_t flags = reduction->flags;
    StrView name = direct_token_text(tp, reduction->secondary_token);
    AstFuncNode* fn = build_function_syntax(tp, reduction->span, name,
        (flags & LAMBDA_REDUCTION_FLAG_PROC) != 0);
    uint16_t facts = 0;
    if (!(flags & LAMBDA_REDUCTION_FLAG_FUNCTION_HEADER)) facts |= LSF_FN_ARROW;
    if (flags & LAMBDA_REDUCTION_FLAG_PUBLIC) facts |= LSF_FN_PUBLIC;
    if (flags & LAMBDA_REDUCTION_FLAG_COLOUR_POLY) facts |= LSF_FN_COLOUR_POLY;
    lambda_ast_build_state(fn).syntax_aux = facts;
    bool top_level_header = syntax_at_top_level(sink) &&
        (flags & LAMBDA_REDUCTION_FLAG_FUNCTION_HEADER) != 0;
    sink->header_function_depth++;
    if (top_level_header && name.length &&
            direct_function_name_token(reduction->secondary_token.kind)) {
        if (!arraylist_append(sink->unit->predeclared, fn)) sink->failed = true;
    }
    sink->function_nodes[sink->function_depth++] = fn;
}

static AstNode* syntax_function(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (reduction->form != LAMBDA_REDUCTION_FORM_FUNCTION ||
            reduction->child_count == 0 || !sink->function_depth) return NULL;
    AstFuncNode* fn = sink->function_nodes[sink->function_depth - 1];
    AstNode* params = NULL;
    AstNode* returned = NULL;
    AstNode* error_type = NULL;
    AstNode* body = syntax_child(reduction, reduction->child_count - 1);
    uint32_t i = 0;
    AstNode* first = syntax_child(reduction, 0);
    if (first && first->node_type == AST_NODE_PARAM) {
        params = first;
        i = 1;
    }
    while (i + 1 < reduction->child_count) {
        AstNode* type_node = syntax_child(reduction, i++);
        if (!returned) returned = type_node;
        else if (!error_type) error_type = type_node;
    }
    void** tail = syntax_tail((AstNode*)fn, sizeof(AstFuncNode));
    tail[LSF_FUNCTION_PARAMS] = params;
    tail[LSF_FUNCTION_RETURN] = returned;
    tail[LSF_FUNCTION_ERROR] = error_type;
    tail[LSF_FUNCTION_BODY] = body;
    syntax_tail_set_span(&tail[LSF_FUNCTION_SPAN], reduction->span);
    uint32_t flags = reduction->flags;
    if (flags & LAMBDA_REDUCTION_FLAG_VARIADIC) lambda_ast_build_state(fn).syntax_aux |= LSF_FN_VARIADIC;
    if (flags & LAMBDA_REDUCTION_FLAG_RAISED) lambda_ast_build_state(fn).syntax_aux |= LSF_FN_RAISED;
    if (sink->type_object_depth && sink->function_depth ==
            sink->object_function_depth[sink->type_object_depth - 1] + 1) {
        lambda_ast_build_state(fn).syntax_aux |= LSF_FN_METHOD;
        syntax_object_member(sink, OBJECT_PART_METHOD, (AstNode*)fn);
    }
    return (AstNode*)fn;
}

// `type Name = ...` binds its name before the body parses so a
// self-referential alias resolves to this binding instead of degrading to
// ANY. The declarator exists from here; the resolve pass binds it there.
static void syntax_type_alias_begin(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    LambdaAstDeclaratorNode* alias = build_declarator_syntax(sink->tp, reduction->span,
        direct_token_name(sink->tp, reduction->detail_token), LSF_TYPE_ALIAS,
        LSF_ALIAS_TAIL);
    lambda_ast_build_state(alias).syntax_flags |= LSF_ALIAS_PREBOUND;
    sink->pending_type_alias = alias;
    // S11.4.12: a top-level type name binds for the whole module
    if (syntax_at_top_level(sink) && !arraylist_append(sink->unit->predeclared, alias)) {
        sink->failed = true;
    }
}

static AstNode* syntax_type_stam(Transpiler* tp, SourceSpan span,
        AstNode* declaration, bool is_public) {
    AstLetNode* node = (AstLetNode*)alloc_syntax_node(tp,
        is_public ? AST_NODE_PUB_STAM : AST_NODE_TYPE_STAM, span,
        sizeof(AstLetNode), LSF_TYPE_STAM, 0);
    node->declare = declaration;
    return (AstNode*)node;
}

static AstNode* syntax_type_alias(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    AstNode* type_node = syntax_child(reduction, 0);
    StrView alias_name = direct_token_text(tp, reduction->detail_token);
    bool is_public = (reduction->flags & LAMBDA_REDUCTION_FLAG_PUBLIC) != 0;
    LambdaAstDeclaratorNode* pending = sink->pending_type_alias;
    sink->pending_type_alias = NULL;
    if (pending && !(pending->name->len == alias_name.length &&
            memcmp(pending->name->chars, alias_name.str, alias_name.length) == 0)) {
        log_error("direct syntax: type alias '%.*s' reduced without its binding",
            (int)alias_name.length, alias_name.str);
        pending = NULL;
    }
    if (type_node && type_node->node_type == AST_NODE_PATTERN_ISLAND) {
        AstPatternIslandNode* island = (AstPatternIslandNode*)type_node;
        AstPatternDefNode* pattern = (AstPatternDefNode*)alloc_syntax_node(tp,
            island->is_symbol ? AST_NODE_SYMBOL_PATTERN : AST_NODE_STRING_PATTERN,
            reduction->span, sizeof(AstPatternDefNode), LSF_PATTERN_DEF,
            LSF_PATTERN_TAIL);
        pattern->name = name_pool_create_strview(tp->name_pool, alias_name);
        pattern->is_symbol = island->is_symbol;
        // a bare island has no begin reduction; a top-level pattern still binds
        // for the whole module (S11.4.12), so it gets its binding here
        if (!pending && syntax_at_top_level(sink)) {
            pending = build_declarator_syntax(tp, reduction->span, pattern->name,
                LSF_TYPE_ALIAS, LSF_ALIAS_TAIL);
            lambda_ast_build_state(pending).syntax_flags |= LSF_ALIAS_PREBOUND;
            if (!arraylist_append(sink->unit->predeclared, pending)) sink->failed = true;
        }
        void** tail = syntax_tail((AstNode*)pattern, sizeof(AstPatternDefNode));
        tail[LSF_PATTERN_ISLAND] = island;
        tail[LSF_PATTERN_PREBOUND] = pending;
        // the binding leads back to its definition, which an earlier reference
        // may resolve first (S11.4.12)
        if (pending) syntax_tail((AstNode*)pending, sizeof(LambdaAstDeclaratorNode))[LSF_ALIAS_TYPE] = pattern;
        return syntax_type_stam(tp, reduction->span, (AstNode*)pattern, is_public);
    }
    // reuse the pre-bound declaration node so every self-reference captured
    // during body parsing keeps the same binding identity
    LambdaAstDeclaratorNode* alias = pending ? pending : build_declarator_syntax(tp,
        reduction->span, name_pool_create_strview(tp->name_pool, alias_name),
        LSF_TYPE_ALIAS, LSF_ALIAS_TAIL);
    void** tail = syntax_tail((AstNode*)alias, sizeof(LambdaAstDeclaratorNode));
    tail[LSF_ALIAS_TYPE] = type_node;
    syntax_tail_set_span(&tail[LSF_ALIAS_SPAN], reduction->span);
    return syntax_type_stam(tp, reduction->span, (AstNode*)alias, is_public);
}

// `grammar Name { ... }` is a type declaration (GM5v2): the same TYPE_STAM
// and declarator as `type Name = T` (D8.2.2: one node, the form as a field),
// so both execution tiers treat it as a compile-time type binding.
static AstNode* syntax_grammar(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    LambdaAstDeclaratorNode* grammar = build_declarator_syntax(tp, reduction->span,
        direct_token_name(tp, reduction->detail_token), LSF_GRAMMAR,
        LSF_GRAMMAR_TAIL);
    syntax_tail_set_span(&syntax_tail((AstNode*)grammar,
        sizeof(LambdaAstDeclaratorNode))[LSF_GRAMMAR_BODY], reduction->secondary_token.span);
    return syntax_type_stam(tp, reduction->span, (AstNode*)grammar,
        (reduction->flags & LAMBDA_REDUCTION_FLAG_PUBLIC) != 0);
}

static void syntax_object_begin(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (sink->type_object_depth >= 64) {
        sink->failed = true;
        return;
    }
    Transpiler* tp = sink->tp;
    AstObjectTypeNode* object = (AstObjectTypeNode*)alloc_syntax_node(tp,
        AST_NODE_OBJECT_TYPE, reduction->span, sizeof(AstObjectTypeNode),
        LSF_OBJECT_TYPE, LSF_OBJECT_TAIL);
    object->name = direct_token_name(tp, reduction->secondary_token);
    object->is_public = (reduction->flags & LAMBDA_REDUCTION_FLAG_PUBLIC) != 0;
    StrView base_name = source_span_text(tp, reduction->detail_token.span);
    object->is_binary_schema = base_name.length == 6 &&
        memcmp(base_name.str, "binary", 6) == 0;
    object->local_type_index = -1;
    syntax_tail_set_span(&syntax_tail((AstNode*)object,
        sizeof(AstObjectTypeNode))[LSF_OBJECT_BASE], reduction->detail_token.span);
    // S11.4.12: a top-level object type's name binds for the whole module
    if (syntax_at_top_level(sink) && object->name &&
            !arraylist_append(sink->unit->predeclared, object)) {
        sink->failed = true;
    }
    // method depth is relative to this declaration; a type inside a callable
    // must retain its methods just like a top-level type (S12.3.3v2).
    sink->object_function_depth[sink->type_object_depth] = sink->function_depth;
    sink->object_nodes[sink->type_object_depth++] = object;
    sink->completed_object = NULL;
}

static AstNode* syntax_object_field(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (!reduction->child_count) return NULL;
    AstNamedNode* field = (AstNamedNode*)alloc_syntax_node(sink->tp,
        AST_NODE_KEY_EXPR, reduction->span, sizeof(AstNamedNode),
        LSF_OBJECT_FIELD, LSF_OBJECT_FIELD_TAIL);
    field->name = direct_token_name(sink->tp, reduction->detail_token);
    field->as = syntax_child(reduction, 0);
    lambda_ast_build_state(field).syntax_flags = (reduction->flags & LAMBDA_REDUCTION_FLAG_OPTIONAL) ? 1 : 0;
    void** tail = syntax_tail((AstNode*)field, sizeof(AstNamedNode));
    tail[LSF_OBJECT_FIELD_DEFAULT] = syntax_child(reduction, 1);
    tail[LSF_OBJECT_FIELD_LAYOUT] = syntax_child(reduction, 2);
    syntax_object_member(sink, OBJECT_PART_FIELD, (AstNode*)field);
    return syntax_child(reduction, 0);
}

static AstNode* syntax_object_content(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    AstNode* type_node = syntax_child(reduction, 0);
    if (!type_node) return NULL;
    AstListNode* content = (AstListNode*)alloc_syntax_node(sink->tp,
        AST_NODE_CONTENT_TYPE, reduction->span, sizeof(AstListNode),
        LSF_OBJECT_CONTENT, 0);
    content->item = type_node;
    syntax_object_member(sink, OBJECT_PART_CONTENT, (AstNode*)content);
    return type_node;
}

static void syntax_context(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    switch (reduction->form) {
    case LAMBDA_REDUCTION_FORM_VIEW_BEGIN:
        if (!syntax_view_begin(sink, reduction)) sink->failed = true;
        break;
    case LAMBDA_REDUCTION_FORM_VIEW_END:
        if (!sink->view_depth) sink->failed = true;
        else sink->view_depth--;
        break;
    case LAMBDA_REDUCTION_FORM_VIEW_HANDLER_BEGIN:
        if (!syntax_view_begin_handler(sink, reduction)) sink->failed = true;
        break;
    case LAMBDA_REDUCTION_FORM_VIEW_HANDLER_END:
        if (!sink->event_handler_depth) sink->failed = true;
        else sink->event_handler_depth--;
        break;
    case LAMBDA_REDUCTION_FORM_OPEN_BEGIN: {
        if (sink->open_depth >= 8) {
            // PTH-O15: nesting is deferred, so depth > 1 is already a
            // runtime error; this is the structural floor under it.
            log_error("direct syntax open scope overflow");
            sink->failed = true;
            break;
        }
        bool has_alias = reduction->detail_token.span.end_byte >
            reduction->detail_token.span.start_byte;
        // PTH75v3: the alias is a reference with `#` implied, so it binds the
        // OPENED DOCUMENT; the lazy address is `&v`.
        sink->open_aliases[sink->open_depth++] = has_alias
            ? build_declarator_from_name(tp, reduction->span,
                direct_token_name(tp, reduction->detail_token)) : NULL;
        break;
    }
    case LAMBDA_REDUCTION_FORM_OPEN_END:
        if (!sink->open_depth) {
            log_error("direct syntax open scope underflow");
            sink->failed = true;
        } else sink->open_depth--;
        break;
    case LAMBDA_REDUCTION_FORM_FOR_BEGIN:
    case LAMBDA_REDUCTION_FORM_WHILE_BEGIN:
        if (sink->loop_depth >= 64) {
            log_error("direct syntax loop overflow");
            sink->failed = true;
            break;
        }
        sink->for_nodes[sink->loop_depth++] =
            reduction->form == LAMBDA_REDUCTION_FORM_FOR_BEGIN
            ? (AstForNode*)alloc_syntax_node(tp, AST_NODE_FOR_EXPR,
                reduction->span, sizeof(AstForNode), LSF_FOR, LSF_FOR_TAIL)
            : NULL;
        break;
    case LAMBDA_REDUCTION_FORM_FOR_END:
    case LAMBDA_REDUCTION_FORM_WHILE_END:
        if (!sink->loop_depth) {
            log_error("direct syntax loop underflow");
            sink->failed = true;
        } else sink->loop_depth--;
        break;
    case LAMBDA_REDUCTION_FORM_FUNCTION_BEGIN:
        syntax_function_begin(sink, reduction);
        break;
    case LAMBDA_REDUCTION_FORM_PROCEDURE_EFFECTS:
        if (!sink->function_depth) sink->failed = true;
        else sink->function_nodes[sink->function_depth - 1]->declared_effects = reduction->flags;
        break;
    case LAMBDA_REDUCTION_FORM_FUNCTION_END:
        if (!sink->function_depth) sink->failed = true;
        else sink->function_depth--;
        break;
    case LAMBDA_REDUCTION_FORM_TYPE_ALIAS_BEGIN:
        syntax_type_alias_begin(sink, reduction);
        break;
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_BEGIN:
        syntax_object_begin(sink, reduction);
        break;
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_END:
        if (sink->type_object_depth) {
            sink->completed_object = sink->object_nodes[--sink->type_object_depth];
        }
        break;
    case LAMBDA_REDUCTION_FORM_IF_BRANCH_END:
        // a braced branch closes right after its body reduces; the branch
        // scope belongs to that body
        if (sink->last_content) lambda_ast_build_state(sink->last_content).syntax_flags |= LSF_CONTENT_BRANCH;
        break;
    default:
        // handler, `that`, group, branch-open, match-arm and constraint
        // contexts establish only resolve-time state
        break;
    }
    syntax_count_header_depth(sink, reduction->form);
}

// ---- syntax: one committed production ----------------------------------------

static AstNode* syntax_atom(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    LambdaToken token = reduction->detail_token;
    LambdaAstLiteralKind literal_kind;
    if (lambda_literal_kind_from_token(token.kind, &literal_kind)) {
        return build_literal_syntax(tp, token.span, literal_kind);
    }
    switch (token.kind) {
    case LAMBDA_TOK_BASE_TYPE:
    case LAMBDA_TOK_TYPE: {
        StrView base_name = source_span_text(tp, token.span);
        if (!strview_equal(&base_name, "null")) return syntax_base_type(tp, token.span);
        // `null` shares the base-type token with type expressions, but in value
        // position it must retain the literal marker so both MIR and the
        // interpreter materialize ItemNull (S3.1).
        AstPrimaryNode* null_node = (AstPrimaryNode*)alloc_ast_node_from_span(
            tp, AST_NODE_PRIMARY, token.span, sizeof(AstPrimaryNode));
        null_node->type = &LIT_NULL;
        return (AstNode*)null_node;
    }
    case LAMBDA_TOK_TILDE:
        return build_current_item_syntax(tp, token.span, false);
    case LAMBDA_TOK_TILDE_KEY:
        return build_current_item_syntax(tp, token.span, true);
    case LAMBDA_TOK_TILDE_CONTEXT:
        return direct_context_root(tp, token.span, token, true);
    case LAMBDA_TOK_PARENT:
        return build_current_parent_navigation_syntax(tp, token.span);
    case LAMBDA_TOK_CARET:
        return build_current_error_syntax(tp, token.span);
    case LAMBDA_TOK_LAST: {
        AstNode* node = alloc_ast_node_from_span(tp, AST_NODE_LAST_INDEX,
            token.span, sizeof(AstNode));
        node->type = &TYPE_INT;
        return node;
    }
    case LAMBDA_TOK_PATTERN_ISLAND:
        return syntax_type_slot(sink, token.span, TYPE_PATTERN_FULL);
    default:
        return build_identifier_syntax(tp, token.span,
            syntax_intern_name(sink, direct_token_text(tp, token)));
    }
}

static AstNode* syntax_prefix(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (reduction->child_count != 1) return NULL;
    Transpiler* tp = sink->tp;
    SourceSpan span = reduction->span;
    AstNode* operand = syntax_child(reduction, 0);
    switch (reduction->detail_token.kind) {
    case LAMBDA_TOK_STAR:
        return build_operand_syntax(tp, span, AST_NODE_SPREAD,
            sizeof(AstUnaryNode), LSF_SPREAD, operand);
    case LAMBDA_TOK_RAISE:
        return build_operand_syntax(tp, span, AST_NODE_RAISE_EXPR,
            sizeof(AstRaiseNode), LSF_RAISE, operand);
    case LAMBDA_TOK_BANG:
        return build_operand_syntax(tp, span, AST_NODE_BINARY_TYPE,
            sizeof(LambdaAstBinaryNode), LSF_TYPE_NEGATION, operand);
    // PTH40: prefix `&` is address-of. The same glyph is infix set
    // intersection, so the two readings are told apart by POSITION here, as
    // `*` spread and `!` type negation already are.
    case LAMBDA_TOK_AMPERSAND:
        return build_operand_syntax(tp, span, AST_NODE_UNARY,
            sizeof(AstUnaryNode), LSF_ADDRESS_OF, operand);
    case LAMBDA_TOK_NOT:
    case LAMBDA_TOK_MINUS:
    case LAMBDA_TOK_PLUS: {
        AstUnaryNode* unary = (AstUnaryNode*)alloc_syntax_node(tp, AST_NODE_UNARY,
            span, sizeof(AstUnaryNode), LSF_UNARY, 0);
        Operator op = reduction->detail_token.kind == LAMBDA_TOK_NOT ? OPERATOR_NOT
            : reduction->detail_token.kind == LAMBDA_TOK_MINUS ? OPERATOR_NEG : OPERATOR_POS;
        ast_init_unary(unary, op, operand);
        unary->op_str = direct_token_text(tp, reduction->detail_token);
        // the literal under a prefix `-` may spell a signed 2^(b-1) (`-128i8`)
        AstNode* negated = operand;
        while (negated && negated->node_type == AST_NODE_PRIMARY &&
                lambda_ast_build_state(negated).syntax_form != LSF_LITERAL && ((AstPrimaryNode*)negated)->expr) {
            negated = ((AstPrimaryNode*)negated)->expr;
        }
        if (negated && lambda_ast_build_state(negated).syntax_form == LSF_LITERAL &&
                unary->op == OPERATOR_NEG) {
            lambda_ast_build_state(negated).syntax_flags |= LSF_LITERAL_NEGATED;
        }
        return (AstNode*)unary;
    }
    default: return NULL;
    }
}

static AstNode* syntax_postfix(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    if (!reduction->child_count) return NULL;
    Transpiler* tp = sink->tp;
    SourceSpan span = reduction->span;
    AstNode* object = syntax_child(reduction, 0);
    switch (reduction->form) {
    case LAMBDA_REDUCTION_FORM_MEMBER: {
        AstNode* path = syntax_path_member_step(sink, span, object,
            reduction->detail_token);
        if (path) return path;
        // A slash after an existing value is the navigation root field
        // (`record./.name`), not a normal member named `/`.
        if (reduction->detail_token.kind == LAMBDA_TOK_SLASH) {
            return (AstNode*)build_navigation_syntax(tp, span, object, true);
        }
        if (reduction->detail_token.kind == LAMBDA_TOK_PARENT) {
            return (AstNode*)build_navigation_syntax(tp, span, object, false);
        }
        return (AstNode*)build_field_syntax(tp, span, AST_NODE_MEMBER_EXPR,
            object, syntax_member_field(sink, reduction->detail_token));
    }
    case LAMBDA_REDUCTION_FORM_INDEX: {
        AstNode* fields = syntax_children(sink, reduction, 1);
        AstNode* path = direct_path_index_step(tp, span, object, fields);
        if (path) return path;
        return (AstNode*)build_field_syntax(tp, span, AST_NODE_INDEX_EXPR,
            object, fields);
    }
    case LAMBDA_REDUCTION_FORM_QUERY:
        if (reduction->child_count != 2) return NULL;
        return build_query_syntax(tp, span, object, syntax_child(reduction, 1),
            reduction->detail_token.kind == LAMBDA_TOK_DOT_QUESTION);
    case LAMBDA_REDUCTION_FORM_HANDLER:
    case LAMBDA_REDUCTION_FORM_FILTERED_HANDLER:
        if (reduction->child_count < 2 || reduction->child_count > 3) return NULL;
        {
            bool filtered = reduction->form == LAMBDA_REDUCTION_FORM_FILTERED_HANDLER;
            AstHandlerNode* handler = build_handler_syntax(tp, span, object,
                syntax_child(reduction, 1));
            handler->filter = filtered ? syntax_child(reduction, 2) : NULL;
            handler->catches_falsy = reduction->detail_token.kind == LAMBDA_TOK_OR_CARET;
            return (AstNode*)handler;
        }
    case LAMBDA_REDUCTION_FORM_FORCE:
        if (reduction->child_count != 1) return NULL;
        return build_operand_syntax(tp, span, AST_NODE_UNARY,
            sizeof(AstUnaryNode), LSF_FORCE, object);
    case LAMBDA_REDUCTION_FORM_PROPAGATE:
        if (reduction->child_count != 1) return NULL;
        return build_operand_syntax(tp, span, AST_NODE_UNARY,
            propagate_node_size, LSF_PROPAGATE, object);
    case LAMBDA_REDUCTION_FORM_CALL: {
        AstNode* args = syntax_children(sink, reduction, 1);
        return (AstNode*)build_call_syntax(tp, span, object, args,
            (int)reduction->child_count - 1,
            (reduction->flags & LAMBDA_REDUCTION_FLAG_PIPE_INJECT) != 0);
    }
    default:
        return NULL;
    }
}

static AstNode* syntax_type_slot_reduction(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    SourceSpan span = reduction->span;
    uint32_t flags = reduction->flags;
    if ((flags & LAMBDA_REDUCTION_FLAG_ANNOTATION_IMPLICIT_BINDER) &&
            reduction->child_count == 0) {
        // `x: as T` is the ordinary non-error parameter domain with a
        // binder, not a new leading type expression (S4.2.2, D4.3.3).
        AstNode* base = direct_type_from_value(tp, span, &TYPE_ANY_NO_ERROR);
        return build_binder_type_syntax(tp, span, base,
            direct_token_text(tp, reduction->secondary_token));
    }
    if ((flags & LAMBDA_REDUCTION_FLAG_ANNOTATION_CONSTRAINT) &&
            reduction->child_count == 2) {
        AstConstrainedTypeNode* node = (AstConstrainedTypeNode*)alloc_syntax_node(
            tp, AST_NODE_CONSTRAINED_TYPE, span, sizeof(AstConstrainedTypeNode),
            LSF_CONSTRAINED, 0);
        node->base = syntax_child(reduction, 0);
        node->constraint = syntax_child(reduction, 1);
        return (AstNode*)node;
    }
    if ((flags & LAMBDA_REDUCTION_FLAG_ANNOTATION_BINDER) &&
            reduction->child_count == 1) {
        return build_binder_type_syntax(tp, span, syntax_child(reduction, 0),
            direct_token_text(tp, reduction->secondary_token));
    }
    AstNode* node = syntax_type_slot(sink, span,
        (flags & LAMBDA_REDUCTION_FLAG_RETURN_TYPE)
            ? TYPE_PATTERN_RETURN_VALUE : (flags & LAMBDA_REDUCTION_FLAG_BINARY_FIELD)
            ? TYPE_PATTERN_BINARY_FIELD : TYPE_PATTERN_FULL);
    if (flags & LAMBDA_REDUCTION_FLAG_ANNOTATION_RANGE) {
        // `T to e` re-reads as one range type; the parts reduced on the way
        // still resolve first, in source order
        syntax_attach_node(sink, node, LSA_BEFORE, syntax_child(reduction, 0));
        syntax_attach_node(sink, node, LSA_BEFORE, syntax_child(reduction, 1));
    }
    return node;
}

static AstNode* syntax_declaration(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    SourceSpan span = reduction->span;
    AstNode* child0 = syntax_child(reduction, 0);
    // `pub` is a visibility modifier, not a distinct AST node. The committed
    // assignment/function child already owns the binding entry; preserve it
    // instead of manufacturing a declaration.
    switch (reduction->form) {
    case LAMBDA_REDUCTION_FORM_IMPORT: {
        AstImportNode* node = (AstImportNode*)alloc_syntax_node(tp,
            AST_NODE_IMPORT, span, sizeof(AstImportNode), LSF_IMPORT, 0);
        node->module = direct_token_text(tp, reduction->secondary_token);
        StrView alias = direct_token_text(tp, reduction->detail_token);
        node->alias = alias.length
            ? name_pool_create_strview(tp->name_pool, alias) : NULL;
        return (AstNode*)node;
    }
    case LAMBDA_REDUCTION_FORM_TYPE_ALIAS:
        return syntax_type_alias(sink, reduction);
    case LAMBDA_REDUCTION_FORM_GRAMMAR:
        return syntax_grammar(sink, reduction);
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT: {
        AstNode* object = (AstNode*)sink->completed_object;
        sink->completed_object = NULL;
        return object;
    }
    default:
        break;
    }
    if (child0 && (reduction->flags & LAMBDA_REDUCTION_FLAG_PUBLIC)) {
        AstLetNode* pub = (AstLetNode*)alloc_syntax_node(tp, AST_NODE_PUB_STAM,
            span, sizeof(AstLetNode), LSF_PUB_STAM, 0);
        pub->declare = child0;
        // `pub a = 1, b = 2` publishes only its first clause; the others
        // still bind, right after it
        for (AstNode* extra = syntax_child(reduction, 1); extra; extra = extra->next) {
            syntax_attach_node(sink, child0, LSA_AFTER, extra);
        }
        return (AstNode*)pub;
    }
    if (child0) return child0;
    AstNode* statement_noop = alloc_ast_node_from_span(tp, AST_NODE_NULL,
        span, sizeof(AstNode));
    statement_noop->type = &TYPE_NULL;
    return statement_noop;
}

static AstNode* syntax_key_item(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction, bool computed) {
    Transpiler* tp = sink->tp;
    AstNamedNode* item = (AstNamedNode*)alloc_syntax_node(tp, AST_NODE_KEY_EXPR,
        reduction->span, sizeof(AstNamedNode), LSF_KEY_ITEM, 0);
    if (computed) {
        item->key = syntax_child(reduction, 0);
        item->as = syntax_child(reduction, 1);
        return (AstNode*)item;
    }
    item->name = syntax_intern_name(sink,
        direct_key_text(tp, reduction->detail_token));
    StrView source = direct_token_text(tp, reduction->detail_token);
    item->is_spread = source.length > 0 && source.str[0] == '*';
    item->as = syntax_child(reduction, 0);
    return (AstNode*)item;
}

static AstNode* syntax_for_clause(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    AstForNode* active = syntax_active_for(sink);
    AstNode* child0 = syntax_child(reduction, 0);
    SourceSpan span = reduction->span;
    uint8_t kind;
    AstNode* clause = child0;
    switch (reduction->form) {
    case LAMBDA_REDUCTION_FORM_FOR_BINDING: {
        if (!active || !reduction->child_count) return NULL;
        bool has_index_type = (reduction->flags & LAMBDA_REDUCTION_FLAG_INDEX_TYPED) != 0;
        uint32_t source_at = has_index_type ? 1 : 0;
        clause = (AstNode*)build_loop_syntax(tp, span, reduction->detail_token,
            reduction->secondary_token, reduction->flags,
            has_index_type ? child0 : NULL, syntax_child(reduction, source_at),
            syntax_child(reduction, source_at + 1));
        kind = FOR_PART_BINDING;
        break;
    }
    case LAMBDA_REDUCTION_FORM_FOR_LET: {
        if (!active) return NULL;
        LambdaAstDeclaratorNode* let = build_declarator_syntax(tp, span,
            direct_token_name(tp, reduction->detail_token), LSF_FOR_LET, 0);
        let->init = child0;
        clause = (AstNode*)let;
        kind = FOR_PART_LET;
        break;
    }
    case LAMBDA_REDUCTION_FORM_FOR_WHERE:
        if (!active) return NULL;
        kind = FOR_PART_WHERE;
        break;
    case LAMBDA_REDUCTION_FORM_FOR_GROUP: {
        if (!active) return NULL;
        AstGroupClause* group = (AstGroupClause*)alloc_syntax_node(tp,
            AST_NODE_GROUP_CLAUSE, span, sizeof(AstGroupClause),
            LSF_GROUP_CLAUSE, 0);
        group->name = direct_token_name(tp, reduction->detail_token);
        group->keys = (AstGroupKey*)child0;
        for (AstGroupKey* key = group->keys; key;
                key = (AstGroupKey*)key->next) group->key_count++;
        clause = (AstNode*)group;
        kind = FOR_PART_GROUP;
        break;
    }
    case LAMBDA_REDUCTION_FORM_FOR_ORDER: {
        if (!active) return NULL;
        AstOrderSpec* order = (AstOrderSpec*)alloc_syntax_node(tp,
            AST_NODE_ORDER_SPEC, span, sizeof(AstOrderSpec), LSF_ORDER_SPEC, 0);
        order->expr = child0;
        order->descending = reduction->detail_token.kind == LAMBDA_TOK_DESC;
        clause = (AstNode*)order;
        kind = FOR_PART_ORDER;
        break;
    }
    case LAMBDA_REDUCTION_FORM_FOR_LIMIT:
        if (!active) return NULL;
        kind = (reduction->flags & LAMBDA_REDUCTION_FLAG_OPTIONAL)
            ? FOR_PART_LIMIT_LAST : FOR_PART_LIMIT;
        break;
    case LAMBDA_REDUCTION_FORM_FOR_OFFSET:
        if (!active) return NULL;
        kind = FOR_PART_OFFSET;
        break;
    default:
        return NULL;
    }
    syntax_record_part(sink, &syntax_tail((AstNode*)active,
        sizeof(AstForNode))[LSF_FOR_PARTS], kind, clause);
    return clause;
}

static AstNode* syntax_statement(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    SourceSpan span = reduction->span;
    AstNode* child0 = syntax_child(reduction, 0);
    uint32_t flags = reduction->flags;
    switch (reduction->form) {
    case LAMBDA_REDUCTION_FORM_GENERATIVE_BLOCK:
        lambda_ast_build_state(child0).syntax_flags |= LSF_CONTENT_GENERATIVE;
        return child0;
    case LAMBDA_REDUCTION_FORM_RETURN:
    case LAMBDA_REDUCTION_FORM_BREAK:
    case LAMBDA_REDUCTION_FORM_CONTINUE:
        return build_control_statement_syntax(tp, span, reduction->form, child0);
    case LAMBDA_REDUCTION_FORM_PUT: {
        if (reduction->child_count != 2) return NULL;
        uint8_t write_op =
            (flags & LAMBDA_REDUCTION_FLAG_PUT_BEFORE) ? WRITE_OP_BEFORE :
            (flags & LAMBDA_REDUCTION_FLAG_PUT_AFTER)  ? WRITE_OP_AFTER :
            (flags & LAMBDA_REDUCTION_FLAG_PUT_INTO)   ? WRITE_OP_INTO :
                                                         WRITE_OP_PUT;
        return (AstNode*)build_crud_syntax(tp, span, write_op, child0,
            syntax_child(reduction, 1));
    }
    case LAMBDA_REDUCTION_FORM_DEL:
        if (reduction->child_count != 1) return NULL;
        return (AstNode*)build_crud_syntax(tp, span, WRITE_OP_DELETE, child0, NULL);
    case LAMBDA_REDUCTION_FORM_CRUD_SEQ: {
        AstNode* chain = syntax_children(sink, reduction, 0);
        AstCrudNode* node = (AstCrudNode*)alloc_syntax_node(tp,
            AST_NODE_CRUD_STAM, span, sizeof(AstCrudNode), LSF_CRUD_MARK, 0);
        node->write_op = CRUD_OP_SEQUENCE;
        node->value = chain;
        node->type = &TYPE_NULL;
        return (AstNode*)node;
    }
    case LAMBDA_REDUCTION_FORM_COMMIT:
    case LAMBDA_REDUCTION_FORM_ROLLBACK: {
        AstCrudNode* node = (AstCrudNode*)alloc_ast_node_from_span(tp,
            AST_NODE_CRUD_STAM, span, sizeof(AstCrudNode));
        // `commit` and `rollback` carry no target; the write_op byte is out
        // of WriteOp's range on purpose so a missing arm cannot read as an
        // edit. See CRUD_OP_COMMIT/CRUD_OP_ROLLBACK.
        node->write_op = reduction->form == LAMBDA_REDUCTION_FORM_COMMIT
            ? CRUD_OP_COMMIT : CRUD_OP_ROLLBACK;
        node->type = &TYPE_NULL;
        return (AstNode*)node;
    }
    case LAMBDA_REDUCTION_FORM_OPEN: {
        if (reduction->child_count != 2) return NULL;
        // OPEN_END has already closed the block, so the alias declarator
        // recorded by OPEN_BEGIN is how the statement reaches its binding.
        LambdaAstDeclaratorNode* alias = sink->open_aliases[sink->open_depth];
        sink->open_aliases[sink->open_depth] = NULL;
        return (AstNode*)build_open_syntax(tp, span, child0,
            syntax_child(reduction, 1), alias ? alias->name : NULL,
            (AstNode*)alias);
    }
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_FIELD:
        return syntax_object_field(sink, reduction);
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_CONTENT:
        return syntax_object_content(sink, reduction);
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_CONSTRAINT:
        if (child0) syntax_object_member(sink, OBJECT_PART_CONSTRAINT, child0);
        return child0;
    case LAMBDA_REDUCTION_FORM_TYPE_OBJECT_LAYOUT:
        if (sink->type_object_depth)
            syntax_tail((AstNode*)sink->object_nodes[sink->type_object_depth - 1],
                sizeof(AstObjectTypeNode))[LSF_OBJECT_LAYOUT] = child0;
        return child0;
    case LAMBDA_REDUCTION_FORM_VAR: {
        AstLetNode* var = (AstLetNode*)alloc_syntax_node(tp, AST_NODE_VAR_STAM,
            span, sizeof(AstLetNode), LSF_VAR_STAM, 0);
        var->declare = child0;
        return (AstNode*)var;
    }
    case LAMBDA_REDUCTION_FORM_FOR_BINDING:
    case LAMBDA_REDUCTION_FORM_FOR_LET:
    case LAMBDA_REDUCTION_FORM_FOR_WHERE:
    case LAMBDA_REDUCTION_FORM_FOR_GROUP:
    case LAMBDA_REDUCTION_FORM_FOR_ORDER:
    case LAMBDA_REDUCTION_FORM_FOR_LIMIT:
    case LAMBDA_REDUCTION_FORM_FOR_OFFSET:
        return syntax_for_clause(sink, reduction);
    case LAMBDA_REDUCTION_FORM_FOR_GROUP_KEY: {
        // Group keys have a smaller layout than the owning clause; the
        // planner uses this tag to avoid treating a key as a clause entry.
        AstGroupKey* key = (AstGroupKey*)alloc_syntax_node(tp,
            AST_NODE_GROUP_KEY, span, sizeof(AstGroupKey), LSF_GROUP_KEY, 0);
        key->expr = child0;
        if (reduction->detail_token.kind) {
            key->alias = direct_token_name(tp, reduction->detail_token);
        }
        return (AstNode*)key;
    }
    case LAMBDA_REDUCTION_FORM_NAMED_ARGUMENT:
        return (AstNode*)build_named_argument_syntax(tp, span,
            direct_token_text(tp, reduction->detail_token),
            reduction->child_count ? child0 : NULL);
    case LAMBDA_REDUCTION_FORM_MAP_ITEM:
    case LAMBDA_REDUCTION_FORM_ELEMENT_ATTRIBUTE:
        return syntax_key_item(sink, reduction, false);
    case LAMBDA_REDUCTION_FORM_COMPUTED_MAP_ITEM:
    case LAMBDA_REDUCTION_FORM_COMPUTED_ELEMENT_ATTRIBUTE:
        return syntax_key_item(sink, reduction, true);
    case LAMBDA_REDUCTION_FORM_MATCH_ARM: {
        AstMatchArm* arm = (AstMatchArm*)alloc_syntax_node(tp,
            AST_NODE_MATCH_ARM, span, sizeof(AstMatchArm), LSF_MATCH_ARM, 0);
        arm->pattern = reduction->child_count == 2 ? child0 : NULL;
        arm->body = syntax_child(reduction, reduction->child_count - 1);
        arm->body_braced = (flags & LAMBDA_REDUCTION_FLAG_BODY_BLOCK) != 0;
        return (AstNode*)arm;
    }
    case LAMBDA_REDUCTION_FORM_PARAMETER: {
        AstNode* type_node = NULL;
        AstNode* default_value = NULL;
        if (flags & LAMBDA_REDUCTION_FLAG_TYPED) {
            type_node = child0;
            default_value = syntax_child(reduction, 1);
        } else {
            default_value = child0;
        }
        return (AstNode*)build_param_syntax(tp, span,
            direct_token_text(tp, reduction->detail_token), type_node,
            default_value, (flags & LAMBDA_REDUCTION_FLAG_OPTIONAL) != 0,
            (flags & LAMBDA_REDUCTION_FLAG_VAR) != 0);
    }
    default:
        break;
    }
    if (child0 && (child0->node_type == AST_NODE_VARIABLE_DECLARATOR ||
            child0->node_type == AST_NODE_DECOMPOSE)) {
        AstLetNode* let = (AstLetNode*)alloc_syntax_node(tp, AST_NODE_LET_STAM,
            span, sizeof(AstLetNode), LSF_LET_STAM, 0);
        let->declare = child0;
        return (AstNode*)let;
    }
    if (child0) return child0;
    // Statement separators may carry a syntax-only declaration (for example
    // `var` or `apply;`). Publish a real sentinel so the enclosing content
    // keeps a node for it.
    AstNode* noop = alloc_ast_node_from_span(tp, AST_NODE_NULL, span,
        sizeof(AstNode));
    noop->type = &TYPE_NULL;
    return noop;
}

static AstNode* syntax_reduce(LambdaSyntaxSink* sink,
        const LambdaParseReduction* reduction) {
    Transpiler* tp = sink->tp;
    SourceSpan span = reduction->span;
    AstNode* child0 = syntax_child(reduction, 0);
    switch (reduction->kind) {
    case LAMBDA_REDUCE_VIEW:
        if (reduction->form == LAMBDA_REDUCTION_FORM_VIEW_STATE) {
            return syntax_view_state(sink, reduction);
        }
        if (reduction->form == LAMBDA_REDUCTION_FORM_VIEW_HANDLER) {
            return syntax_view_handler(sink, reduction);
        }
        if (reduction->form == LAMBDA_REDUCTION_FORM_VIEW) {
            return syntax_view_finish(sink, reduction);
        }
        return NULL;
    case LAMBDA_REDUCE_LIST:
        // a `for` header's clauses reach the loop through the clause
        // reductions themselves; the list value is only the first of them
        if (reduction->form == LAMBDA_REDUCTION_FORM_FOR_CLAUSES) return child0;
        if (reduction->child_count > 1) {
            return syntax_append_reduction_list(sink, child0,
                syntax_child(reduction, 1));
        }
        return child0;
    case LAMBDA_REDUCE_CONTENT: {
        AstListNode* content = (AstListNode*)alloc_syntax_node(tp,
            AST_NODE_CONTENT, span, sizeof(AstListNode), LSF_CONTENT, 0);
        content->item = child0;
        sink->last_content = content;
        return (AstNode*)content;
    }
    case LAMBDA_REDUCE_ATOM:
        return syntax_atom(sink, reduction);
    case LAMBDA_REDUCE_PREFIX:
        return syntax_prefix(sink, reduction);
    case LAMBDA_REDUCE_GROUP: {
        if (reduction->child_count == 1 && !ast_group_child_is_declaration(child0)) {
            return build_primary_wrapper_syntax(tp, span, child0, LSF_GROUP_WRAPPER);
        }
        AstNode* grouped = syntax_children(sink, reduction, 0);
        AstListNode* list = (AstListNode*)alloc_syntax_node(tp, AST_NODE_LIST,
            span, sizeof(AstListNode), LSF_GROUP_LIST, 0);
        list->item = grouped;
        return (AstNode*)list;
    }
    case LAMBDA_REDUCE_ARRAY: {
        AstArrayNode* array = (AstArrayNode*)alloc_syntax_node(tp,
            AST_NODE_ARRAY, span, sizeof(AstArrayNode), LSF_ARRAY, 0);
        array->item = child0;
        return (AstNode*)array;
    }
    case LAMBDA_REDUCE_MAP: {
        AstMapNode* map = (AstMapNode*)alloc_syntax_node(tp, AST_NODE_MAP,
            span, sizeof(AstMapNode), LSF_MAP, 0);
        map->item = child0;
        return (AstNode*)map;
    }
    case LAMBDA_REDUCE_ELEMENT: {
        bool computed = reduction->form == LAMBDA_REDUCTION_FORM_COMPUTED_ELEMENT_TAG;
        AstNode* tag_expr = computed ? syntax_child(reduction, 0) : NULL;
        AstNode* children = syntax_children(sink, reduction, computed ? 1 : 0);
        return build_element_syntax(tp, span, reduction->detail_token.span,
            children, tag_expr);
    }
    case LAMBDA_REDUCE_LET:
        if (reduction->form == LAMBDA_REDUCTION_FORM_DECOMPOSE &&
                reduction->name_tokens && reduction->name_count > 0 &&
                reduction->child_count > 0) {
            String** names = (String**)pool_calloc(tp->pool,
                sizeof(String*) * reduction->name_count);
            for (uint32_t i = 0; i < reduction->name_count; i++) {
                names[i] = direct_token_name(tp, reduction->name_tokens[i]);
            }
            // a written annotation is ignored by decomposition
            return (AstNode*)build_decompose_syntax(tp, span, names,
                (int)reduction->name_count,
                reduction->child_count > 1 ? child0 : NULL,
                syntax_child(reduction, reduction->child_count - 1),
                (reduction->flags & LAMBDA_REDUCTION_FLAG_DECOMPOSE_NAMED) != 0);
        }
        if (reduction->form == LAMBDA_REDUCTION_FORM_TOKEN) {
            bool typed = (reduction->flags & LAMBDA_REDUCTION_FLAG_TYPED) != 0;
            return (AstNode*)build_declarator_binding_syntax(tp, span,
                direct_token_text(tp, reduction->detail_token),
                typed ? child0 : NULL, typed ? syntax_child(reduction, 1) : child0);
        }
        return child0;
    case LAMBDA_REDUCE_FUNCTION:
        return syntax_function(sink, reduction);
    case LAMBDA_REDUCE_IF: {
        if (reduction->child_count < 2 || reduction->child_count > 3) return NULL;
        AstIfNode* node = (AstIfNode*)alloc_syntax_node(tp, AST_NODE_IF_EXPR,
            span, sizeof(AstIfNode), LSF_IF, 0);
        node->cond = child0;
        node->then = syntax_child(reduction, 1);
        node->otherwise = syntax_child(reduction, 2);
        return (AstNode*)node;
    }
    case LAMBDA_REDUCE_MATCH: {
        if (reduction->child_count != 2) return NULL;
        AstMatchNode* node = (AstMatchNode*)alloc_syntax_node(tp,
            AST_NODE_MATCH_EXPR, span, sizeof(AstMatchNode), LSF_MATCH, 0);
        node->scrutinee = child0;
        node->first_arm = (AstMatchArm*)syntax_child(reduction, 1);
        return (AstNode*)node;
    }
    case LAMBDA_REDUCE_FOR: {
        if (!sink->loop_depth || reduction->child_count != 2) return NULL;
        if (reduction->form == LAMBDA_REDUCTION_FORM_FOR_WHILE) {
            return (AstNode*)build_while_syntax(tp, span, child0,
                syntax_child(reduction, 1));
        }
        AstForNode* active = syntax_active_for(sink);
        if (!active) return NULL;
        syntax_tail((AstNode*)active, sizeof(AstForNode))[LSF_FOR_BODY] =
            syntax_child(reduction, 1);
        if (reduction->flags & LAMBDA_REDUCTION_FLAG_BODY_BLOCK) {
            lambda_ast_build_state(active).syntax_flags |= LSF_FOR_STATEMENT;
        }
        return (AstNode*)active;
    }
    case LAMBDA_REDUCE_BINARY: {
        if (reduction->child_count != 2) return NULL;
        LambdaAstBinaryNode* node = (LambdaAstBinaryNode*)alloc_syntax_node(tp,
            AST_NODE_BINARY, span, sizeof(LambdaAstBinaryNode), LSF_BINARY,
            reduction->pipe_rhs ? 1 : 0);
        if (reduction->pipe_rhs) {
            size_t size = lambda_rd_pipe_rhs_size();
            void* replay = syntax_scratch_alloc(sink->unit, size);
            if (!replay) return NULL;
            memcpy(replay, reduction->pipe_rhs, size);
            syntax_tail((AstNode*)node, sizeof(LambdaAstBinaryNode))[0] = replay;
            lambda_ast_build_state(node).syntax_aux = 1;
        }
        Operator op;
        if (!assign_binary_operator(reduction->detail_token.kind, &op)) return NULL;
        ast_init_binary(node, op, child0, syntax_child(reduction, 1));
        node->op_str = direct_token_text(tp, reduction->detail_token);
        return (AstNode*)node;
    }
    case LAMBDA_REDUCE_POSTFIX:
        return syntax_postfix(sink, reduction);
    case LAMBDA_REDUCE_TYPE_SLOT:
        return syntax_type_slot_reduction(sink, reduction);
    case LAMBDA_REDUCE_DECLARATION:
        return syntax_declaration(sink, reduction);
    case LAMBDA_REDUCE_PATH_SLOT:
        return direct_path_root(tp, span, reduction->detail_token);
    case LAMBDA_REDUCE_ASSIGNMENT:
        if (reduction->child_count != 2) return NULL;
        return (AstNode*)build_assignment_syntax(tp, span, child0,
            syntax_child(reduction, 1));
    case LAMBDA_REDUCE_STATEMENT:
        return syntax_statement(sink, reduction);
    case LAMBDA_REDUCE_DOCUMENT: {
        AstScript* root = (AstScript*)alloc_syntax_node(tp, AST_SCRIPT, span,
            sizeof(AstScript), LSF_SCRIPT, 0);
        root->child = child0;
        sink->unit->root = root;
        return (AstNode*)root;
    }
    default:
        return NULL;
    }
}

static LambdaParseValue syntax_sink_reduce(void* context,
        const LambdaParseReduction* reduction) {
    LambdaSyntaxSink* sink = (LambdaSyntaxSink*)context;
    if (!sink || !reduction || sink->failed) return syntax_value(NULL);
    if (reduction->kind == LAMBDA_REDUCE_CONTEXT) {
        syntax_context(sink, reduction);
        return syntax_value(NULL);
    }
    AstNode* node = syntax_reduce(sink, reduction);
    if (!node && reduction->kind != LAMBDA_REDUCE_LIST &&
            reduction->kind != LAMBDA_REDUCE_LET) {
        // Keep an unsupported or malformed production fail-closed: a partial
        // tree would compile a silently different program.
        log_error("direct syntax: unsupported reduction kind=%d form=%d span=%u..%u",
            (int)reduction->kind, (int)reduction->form,
            reduction->span.start_byte, reduction->span.end_byte);
        sink->failed = true;
    }
    if (sink->tp->build_allocation_failed) sink->failed = true;
    return syntax_value(node);
}

// ============================================================================
// Direct front end, resolve phase
// ============================================================================
// A walk of the finished syntax tree in the order its productions completed.
// It enters and leaves each scope where the parser reported it, and at every
// node performs the construction the parser used to perform on the spot:
// name binding, typing, constant and type registration, and diagnostics.

static AstNode* resolve_walk(LambdaResolver* r, AstNode* node);

static void resolve_walk_chain(LambdaResolver* r, AstNode* first) {
    for (AstNode* item = first; item && !r->failed; item = item->next) {
        resolve_walk(r, item);
    }
}

static void resolve_attachments(LambdaResolver* r, AstNode* host,
        LambdaSyntaxAttachKind kind) {
    ArrayList* list = r->unit->attachments;
    for (int i = 0; i < list->length && !r->failed; i++) {
        LambdaSyntaxAttachment* attachment = (LambdaSyntaxAttachment*)list->data[i];
        if (attachment->host != host || attachment->kind != kind ||
                attachment->consumed) continue;
        attachment->consumed = true;
        if (kind != LSA_DIAGNOSTIC) resolve_walk(r, attachment->node);
        else if (attachment->message) {
            record_semantic_error_span(r->tp, attachment->span, attachment->code,
                "%s", attachment->message);
        }
    }
}

// A node's syntax diagnostics come after its children and before its own
// construction, which is when the parser used to report them.
static void resolve_diagnostics(LambdaResolver* r, AstNode* node) {
    if (lambda_ast_build_state(node).syntax_flags & LSF_FLAG_ATTACHED) {
        resolve_attachments(r, node, LSA_DIAGNOSTIC);
    }
}

// ---- resolve: the scope-opening productions ---------------------------------

static void resolver_fail(LambdaResolver* r, const char* what) {
    log_error("direct resolver %s", what);
    r->failed = true;
}

static void resolver_handler_begin(LambdaResolver* r) {
    if (r->handler_context_depth >= 64) return resolver_fail(r, "handler context overflow");
    r->handler_context[r->handler_context_depth++] = r->tp->building_handler_body;
    r->tp->building_handler_body = true;
}

static void resolver_handler_end(LambdaResolver* r) {
    if (!r->handler_context_depth) return resolver_fail(r, "handler context underflow");
    r->tp->building_handler_body = r->handler_context[--r->handler_context_depth];
}

// in_that_clause turns an unbound bare name into `~.name` of the innermost
// current item. It is on in a body that binds `~` to one subject -- the `that`
// proviso, a constraint, a match arm, a handler's value arm -- and off in a
// `|>` or `|:` body, even nested in one of those. A field supplied behind the
// text would flip `|>` between application and mapping by binding state
// (S10.1.2v4) and let `xs |: typo` pass E238 (S10.1.7v2). Each body restores
// the outer setting when it ends, as `~` itself is restored.
static void resolver_that_begin(LambdaResolver* r, bool in_that) {
    if (r->that_context_depth >= 64) return resolver_fail(r, "that context overflow");
    r->that_context[r->that_context_depth++] = r->tp->in_that_clause;
    r->tp->in_that_clause = in_that;
}

static void resolver_that_end(LambdaResolver* r) {
    if (!r->that_context_depth) return resolver_fail(r, "that context underflow");
    r->tp->in_that_clause = r->that_context[--r->that_context_depth];
}

// S10.1.7v2 reads a bare name as `~.name` only when no binding claims it. A
// module or namespace prefix is such a binding, but no scope entry holds it:
// resolve_field and resolve_call recognise `math.pi`, `m.sqrt(x)` (`import m:
// math`), `ns.tag`, `lambda.sys.f(x)` and an import alias's `box.f` from the
// object ident, so the prefix must reach them unrewritten.
static bool unbound_member_object_names_module(Transpiler* tp, String* name,
        AstNode* field) {
    StrView view = {name->chars, (size_t)name->len};
    // `lambda` is the reserved namespace root (S17.2.1)
    if (strview_equal(&view, "lambda")) return true;
    if (lookup_namespace(tp, name) || resolve_imported_module(tp, &view)) return true;
    AstNode* member = ast_unwrap_primary(field);
    if (!member || member->node_type != AST_NODE_IDENT) return false;
    String* member_name = ((LambdaAstIdentNode*)member)->name;
    NameEntry* imported = lookup_qualified_member(tp, view, member_name);
    return imported && imported->import;
}

static void resolve_name(LambdaResolver* r, LambdaAstIdentNode* name, AstNode* member_key,
        bool direct_callee = false) {
    Transpiler* tp = r->tp;
    resolve_diagnostics(r, name);
    // An unqualified atom and a bare member receiver use the same lexical
    // lookup. Only an unbound member receiver can need module-prefix rules.
    NameEntry* entry = lookup_interned_name(tp, name->name);
    bool module = !entry && member_key &&
        unbound_member_object_names_module(tp, name->name, member_key);
    bool saved_that = tp->in_that_clause;
    if (module) tp->in_that_clause = false;
    resolve_identifier(tp, name, entry, direct_callee);
    tp->in_that_clause = saved_that;
    if (!module && !r->suppress_unresolved) resolver_note_unresolved(r, name, false);
}

static bool resolver_in_proc(Transpiler* tp) {
    return tp->current_scope && tp->current_scope->is_proc;
}

// `open v = target { … }` (PTH68v3). One scope per block, holding the alias
// binding.
static void resolver_open_begin(LambdaResolver* r, LambdaAstDeclaratorNode* alias) {
    if (r->open_scope_depth >= 8) return resolver_fail(r, "open scope overflow");
    Transpiler* tp = r->tp;
    r->open_scopes[r->open_scope_depth++] = lambda_ast_enter_scope(tp,
        resolver_in_proc(tp));
    if (alias) {
        alias->type = set_type_any(tp, ANY_FORCE);
        lambda_ast_register_name(tp, (AstNode*)alias);
    }
}

static void resolver_open_end(LambdaResolver* r) {
    if (!r->open_scope_depth) return resolver_fail(r, "open scope underflow");
    lambda_ast_leave_scope(r->tp, r->open_scopes[--r->open_scope_depth]);
}

// A `for` (with its node) or a `while` (without one) owns one loop scope.
static void resolver_loop_begin(LambdaResolver* r, AstForNode* loop) {
    if (r->loop_scope_depth >= 64) return resolver_fail(r, "loop scope overflow");
    Transpiler* tp = r->tp;
    NameScope* scope = lambda_ast_enter_scope(tp, resolver_in_proc(tp));
    scope->lambda_comprehension = loop && !scope->is_proc;
    if (loop) loop->vars = scope;
    r->loop_scopes[r->loop_scope_depth] = scope;
    r->for_nodes[r->loop_scope_depth++] = loop;
}

static void resolver_loop_end(LambdaResolver* r) {
    if (!r->loop_scope_depth) return resolver_fail(r, "loop scope underflow");
    uint32_t slot = --r->loop_scope_depth;
    NameScope* scope = r->loop_scopes[slot];
    AstForNode* loop = r->for_nodes[slot];
    if (loop && loop->group) {
        // `group by` commits the row scope and replaces it with an aggregate
        // scope. Closing the saved row scope leaves that child active and
        // shifts every following binding (D2.2.2).
        scope = r->tp->current_scope;
    }
    lambda_ast_leave_scope(r->tp, scope);
}

static void resolver_group_begin(LambdaResolver* r) {
    if (r->group_scope_depth >= 64) return resolver_fail(r, "group scope overflow");
    r->group_scopes[r->group_scope_depth++] = lambda_ast_enter_scope(r->tp,
        resolver_in_proc(r->tp));
}

static void resolver_group_end(LambdaResolver* r) {
    if (!r->group_scope_depth) return resolver_fail(r, "group scope underflow");
    r->completed_group_scope = r->group_scopes[--r->group_scope_depth];
    lambda_ast_leave_scope(r->tp, r->completed_group_scope);
}

// A braced `if`/`else` body and every `match` arm own a branch scope.
static void resolver_branch_begin(LambdaResolver* r) {
    if (r->branch_scope_depth >= 64) return resolver_fail(r, "branch scope overflow");
    r->branch_scopes[r->branch_scope_depth++] = lambda_ast_enter_scope(r->tp,
        resolver_in_proc(r->tp));
}

static void resolver_branch_end(LambdaResolver* r) {
    if (!r->branch_scope_depth) return resolver_fail(r, "branch scope underflow");
    lambda_ast_leave_scope(r->tp, r->branch_scopes[--r->branch_scope_depth]);
}

// A braced branch body resolves inside its branch scope.
static void resolve_branch(LambdaResolver* r, AstNode* body) {
    bool scoped = body && lambda_ast_build_state(body).syntax_form == LSF_CONTENT &&
        (lambda_ast_build_state(body).syntax_flags & LSF_CONTENT_BRANCH);
    if (scoped) resolver_branch_begin(r);
    resolve_walk(r, body);
    if (scoped) resolver_branch_end(r);
}

// The function a declaration completes. A top-level declaration was bound by
// predeclaration, and a REPL redefinition at the same offset completes the
// earlier input's node, so the walk may hand back a different node than the
// one the parser built.
static AstFuncNode* resolver_function_begin(LambdaResolver* r, AstFuncNode* fn) {
    if (r->function_depth >= 64) {
        resolver_fail(r, "function overflow");
        return fn;
    }
    Transpiler* tp = r->tp;
    uint16_t facts = lambda_ast_build_state(fn).syntax_aux;
    bool is_proc = fn->node_type == AST_NODE_PROC;
    bool declares_name = fn->name && !r->type_object_depth;
    AstFuncNode* target = NULL;
    if (declares_name) {
        // Predeclaration already published this function's canonical entry.
        NameEntry* existing = fn->analysis ? fn->analysis->decl_entry : NULL;
        if (!existing || existing->scope != tp->current_scope)
            existing = lookup_declaration_in_current_scope(tp, fn->name, fn);
        if (existing && (existing->node->node_type == AST_NODE_FUNC ||
                 existing->node->node_type == AST_NODE_PROC)) {
            target = (AstFuncNode*)existing->node;
        }
    }
    if (!target) {
        target = fn;
        if (fn->type) {
            // predeclared, but its binding was lost to a duplicate definition:
            // the declaration completes a placeholder of its own
            target = build_function_syntax(tp, fn->source_span,
                (StrView){fn->name->chars, (size_t)fn->name->len}, is_proc);
            lambda_ast_build_state(target).syntax_form = LSF_NONE;
        }
        init_function_placeholder(tp, target);
        if (declares_name) lambda_ast_register_name(tp, (AstNode*)target);
    }
    TypeFunc* fn_type = (TypeFunc*)target->type;
    fn_type->declared_effects = fn->declared_effects;
    if (!fn->name) fn_type->is_anonymous = true;
    fn_type->is_public = (facts & LSF_FN_PUBLIC) != 0 || fn_type->is_public;
    if (facts & LSF_FN_COLOUR_POLY) fn_type->is_colour_poly = true;
    r->function_nodes[r->function_depth] = target;
    NameScope* scope = lambda_ast_enter_scope(tp, is_proc);
    scope->lambda_function = target;
    target->vars = scope;
    r->function_scopes[r->function_depth++] = scope;
    return target;
}

static void resolver_function_end(LambdaResolver* r, FunctionExitFacts* exits) {
    if (!r->function_depth) return resolver_fail(r, "function underflow");
    Transpiler* tp = r->tp;
    uint32_t slot = --r->function_depth;
    AstFuncNode* fn = r->function_nodes[slot];
    lambda_ast_leave_scope(tp, r->function_scopes[slot]);
    uint64_t inline_analysis_started = 0;
    if (lambda_compiler_timing_collecting()) {
        inline_analysis_started = time_now_ns();
    }
    // CW24: the body is complete, so every write-back that could excuse a
    // place-copy mutation has now been seen.
    lambda_ast_flush_place_copy_diagnostics(tp);
    lambda_ast_note_param_cow_effects(fn, exits);
    if (inline_analysis_started) {
        lambda_compiler_timing_add_inline_analysis_us(time_elapsed_us(
            inline_analysis_started, time_now_ns()));
    }
}

// S11.4.11: a `that` body is an `fn` body over the scope it is written in, so it
// resolves inside a function of its own, `that(~)`: the names the body binds
// are that function's locals and the outer locals it reads are its captures.
// `is` and a match arm call it instead of expanding the body where the type is
// named, which recursed without bound on a body naming its own type (LR03-28),
// and it is compiled in the declaring module, whose names an importer's copy
// of the body could not read (LR03-27).
static AstFuncNode* resolver_predicate_begin(LambdaResolver* r,
        AstConstrainedTypeNode* node) {
    Transpiler* tp = r->tp;
    SourceSpan span = node->constraint ? node->constraint->source_span
        : node->source_span;
    // `that` is a keyword, so the MIR symbol `_that_<offset>` names no user
    // function; the kind is a function expression's, as nothing binds it
    AstFuncNode* fn = build_function_syntax(tp, span, strview_from_cstr("that"), false);
    fn->node_type = AST_NODE_FUNC_EXPR;
    lambda_ast_build_state(fn).syntax_form = LSF_NONE;
    init_function_placeholder(tp, fn);
    // an error answer fails the test (S11.4.11), so the body may produce one;
    // the implicit `fn` contract would reject that as an escape (E208)
    set_function_return_contract((TypeFunc*)fn->type, &TYPE_ANY, false);
    fn->is_that_predicate = true;
    fn->vars = lambda_ast_enter_scope(tp, false);
    // the candidate, read in the body as `~`; `any` admits an error too, as
    // `err is T` tests one
    AstNamedNode* subject = build_param_syntax(tp, span, strview_from_cstr("~"),
        NULL, NULL, false, false);
    lambda_ast_build_state(subject).syntax_form = LSF_NONE;
    resolve_param(tp, subject);
    set_param_contract((TypeParam*)subject->type, &TYPE_ANY, false);
    fn->param = subject;
    return fn;
}

static void resolver_predicate_end(LambdaResolver* r, AstFuncNode* fn,
        AstNode* body) {
    Transpiler* tp = r->tp;
    NameScope* scope = fn->vars;
    direct_complete_function(tp, fn->source_span, fn, scope, (AstNode*)fn->param,
        NULL, NULL, body, false, false, false);
    lambda_ast_leave_scope(tp, scope);
}

// S14.3.5: preserve the ordinary in-frame RHS and resolve a second copy
// under a real procedure scope. The indexed closure machinery can then
// capture its lexical inputs without retaining a pointer to the caller frame.
static void resolver_outline_shell_stage(LambdaResolver* r, AstPipeNode* pipe) {
    if (!lambda_ast_build_state(pipe).syntax_aux) return;
    void** slot = syntax_tail((AstNode*)pipe, sizeof(LambdaAstBinaryNode));
    const LambdaPipeRhs* rhs = (const LambdaPipeRhs*)*slot;
    *slot = NULL;
    lambda_ast_build_state(pipe).syntax_aux = 0;
#if !defined(LAMBDA_NO_FILE_IO) && !defined(LAMBDA_NO_TASKS)
    if (!resolver_in_proc(r->tp) || !pipe->left || !has_current_item_ref(pipe->right)) return;
    Type* source = pipe->left->type;
    if (source && source->type_id != LMD_TYPE_ANY && source->type_id != LMD_TYPE_TYPE &&
            source->type_id != LMD_TYPE_VMAP && source->type_id != LMD_TYPE_MAP) return;
    Transpiler* tp = r->tp;
    LambdaSyntaxSink sink = {};
    sink.tp = tp;
    sink.unit = r->unit;
    sink.header_function_depth = 1;
    LambdaParseSink parse_sink = {syntax_sink_reduce};
    LambdaParseValue value = 0;
    LambdaParseStatus status = lambda_rd_replay_pipe_rhs(rhs, &parse_sink, &sink, &value);
    hashmap_free(sink.append_tails);
    if (status != LAMBDA_PARSE_OK || sink.failed || !value)
        return resolver_fail(r, "failed to outline a shell pipe body");

    AstNode* body = (AstNode*)(uintptr_t)value;
    AstFuncNode* fn = build_function_syntax(tp, pipe->right->source_span, {}, true);
    lambda_ast_build_state(fn).syntax_form = LSF_NONE;
    resolver_function_begin(r, fn);
    if (r->failed) return;
    fn->is_shell_pipe_stage = true;
    static const char* names[] = {"~", "~key", "<pipe-parent>", "<pipe-root>", "<pipe-error>"};
    AstNode** next = &fn->params;
    for (const char* name : names) {
        AstNamedNode* parameter = build_param_syntax(tp, fn->source_span,
            strview_from_cstr(name), NULL, NULL, false, false);
        lambda_ast_build_state(parameter).syntax_form = LSF_NONE;
        resolve_param(tp, parameter);
        set_param_contract((TypeParam*)parameter->type, &TYPE_ANY, false);
        *next = (AstNode*)parameter;
        next = &parameter->next;
    }
    set_function_return_contract((TypeFunc*)fn->type, &TYPE_ANY, false);
    size_t returns = r->returns_seen, raises = r->raises_seen;
    size_t propagations = r->propagations_seen, writes = r->write_candidates_seen;
    resolver_that_begin(r, false);
    resolve_walk(r, body);
    resolver_that_end(r);
    FunctionExitFacts exits;
    exits.returns.collected = r->returns_seen == returns;
    exits.may_raise = r->raises_seen != raises;
    exits.may_exit = !exits.returns.collected || exits.may_raise ||
        r->propagations_seen != propagations;
    exits.may_write_through = r->write_candidates_seen != writes;
    direct_complete_function(tp, fn->source_span, fn, fn->vars, fn->params,
        NULL, NULL, body, true, false, true, &exits);
    resolver_function_end(r, &exits);
    pipe->shell_stage = fn;
#else
    (void)r;
    (void)rhs;
#endif
}

static void resolver_type_alias_begin(LambdaResolver* r, LambdaAstDeclaratorNode* alias) {
    // a top-level alias was already bound before the walk (S11.4.12)
    if (lambda_ast_build_state(alias).syntax_flags & LSF_ALIAS_PREDECLARED) return;
    Transpiler* tp = r->tp;
    alias->is_type_definition = true;
    TypeType* pre_type = (TypeType*)alloc_type(tp->pool, LMD_TYPE_TYPE,
        sizeof(TypeType));
    TypeMap* pre_map = (TypeMap*)alloc_type(tp->pool, LMD_TYPE_MAP,
        sizeof(TypeMap));
    pre_map->struct_name = alias->name->chars;
    pre_map->is_trusted_contract = true;
    pre_type->type = (Type*)pre_map;
    alias->type = (Type*)pre_type;
    lambda_ast_register_name(tp, (AstNode*)alias);
    if (r->prebound_aliases && r->prebound_types && r->prebound_placeholders) {
        arraylist_append(r->prebound_aliases, alias);
        arraylist_append(r->prebound_types, pre_type);
        arraylist_append(r->prebound_placeholders, pre_map);
    }
}

bool lambda_ast_type_is_pending(const AstNode* definition) {
    if (!definition || definition->node_type != AST_NODE_VARIABLE_DECLARATOR) return false;
    const LambdaAstDeclaratorNode* alias = (const LambdaAstDeclaratorNode*)definition;
    // an alias's `init` is set as its body completes
    return alias->is_type_definition && !alias->init &&
        (lambda_ast_build_state(alias).syntax_flags & LSF_ALIAS_PREBOUND);
}

void lambda_ast_note_type_reference(AstNode* definition) {
    if (lambda_ast_type_is_pending(definition)) {
        lambda_ast_build_state(definition).syntax_flags |= LSF_ALIAS_EARLY_REFERENCE;
    }
}

// Whether the source text in `span` holds `word` as a whole identifier.
static bool source_span_has_word(const Transpiler* tp, SourceSpan span, const char* word) {
    size_t length = strlen(word);
    const char* text = tp->source + span.start_byte;
    size_t size = lambda_source_span_length(span);
    for (size_t i = 0; i + length <= size; i++) {
        if (memcmp(text + i, word, length) != 0) continue;
        bool left = i == 0 || !str_char_is_ident(text[i - 1]);
        bool right = i + length == size || !str_char_is_ident(text[i + length]);
        if (left && right) return true;
    }
    return false;
}

void lambda_ast_resolve_type_early(Transpiler* tp, AstNode* definition) {
    LambdaResolver* r = active_resolver;
    if (!r || r->tp != tp || r->failed || !r->module_scope || !definition ||
            definition->node_type != AST_NODE_VARIABLE_DECLARATOR) return;
    LambdaAstDeclaratorNode* alias = (LambdaAstDeclaratorNode*)definition;
    if (!(lambda_ast_build_state(alias).syntax_flags & LSF_ALIAS_PREDECLARED) || alias->init) return;
    AstNode* body = (AstNode*)syntax_tail(definition, sizeof(LambdaAstDeclaratorNode))[LSF_ALIAS_TYPE];
    if (!body) return;
    bool pattern = lambda_ast_build_state(body).syntax_form == LSF_PATTERN_DEF;
    AstNode* target = pattern ? body : definition;
    // the walk clears a node's form as it begins, so a cleared form is a
    // declaration already resolving: a recursive reference keeps the wrapper
    if (!pattern && lambda_ast_build_state(target).syntax_form != LSF_TYPE_ALIAS) return;
    // a `that` body reads values, which bind in source order (S11.4.11)
    if (!pattern && source_span_has_word(tp, body->source_span, "that")) return;
    NameScope* scope = tp->current_scope;
    bool in_that = tp->in_that_clause;
    tp->current_scope = r->module_scope;
    tp->in_that_clause = false;
    resolve_walk(r, target);
    tp->current_scope = scope;
    tp->in_that_clause = in_that;
}

// The pre-bound alias whose wrapper `type` is, or -1.
static int resolver_prebound_index(const LambdaResolver* r, const Type* type) {
    const ArrayList* types = r->prebound_types;
    for (int i = 0; type && types && i < types->length; i++) {
        if (types->data[i] == type) return i;
    }
    return -1;
}

// Whether `type` is the wrapper of an alias whose body has not completed.
static bool resolver_is_pending_alias(const LambdaResolver* r, const Type* type) {
    int index = resolver_prebound_index(r, type);
    return index >= 0 &&
        !((LambdaAstDeclaratorNode*)r->prebound_aliases->data[index])->init;
}

static void resolver_view_begin(LambdaResolver* r, AstViewNode* view) {
    if (r->view_depth >= 64) return resolver_fail(r, "view overflow");
    view->type = set_type_any(r->tp, ANY_STATEMENT);
    view->vars = lambda_ast_enter_scope(r->tp, false);
    r->view_nodes[r->view_depth++] = view;
}

static void resolver_view_end(LambdaResolver* r) {
    if (!r->view_depth) return resolver_fail(r, "view underflow");
    AstViewNode* view = r->view_nodes[--r->view_depth];
    lambda_ast_leave_scope(r->tp, view->vars);
    if (view->name) lambda_ast_register_name(r->tp, (AstNode*)view);
}

// ---- resolve: object types ---------------------------------------------------
// The object node is bound before its members parse, so its fields, methods and
// constraints are published member by member, as they complete.

static void resolver_object_copy_base(LambdaResolver* r, StrView base_name) {
    if (!base_name.length) return;
    Transpiler* tp = r->tp;
    TypeObject* base = lookup_object_type_for_tag(tp, base_name, &r->object.node->base_entry);
    if (!base) {
        record_semantic_error_span(tp, r->object.node->source_span,
            ERR_SEMANTIC_ERROR, "unknown object base type '%.*s'",
            (int)base_name.length, base_name.str);
        return;
    }
    LambdaAstIdentNode* reference = (LambdaAstIdentNode*)alloc_ast_node_from_span(tp,
        AST_NODE_IDENT, r->object.node->source_span, sizeof(LambdaAstIdentNode));
    reference->entry = r->object.node->base_entry;
    reference->name = reference->entry->name;
    reference->type = reference->entry->node->type;
    r->object.node->base_type = reference;
    r->object.type->base = base;
    // S2.1.3v2: inheritance never changes the base kind, so the derived record
    // links to the base RECORD and adopts its structural kind.
    if (r->object.type->nominal && base->nominal) {
        r->object.type->nominal->base = base->nominal;
        r->object.type->nominal->struct_kind = base->nominal->struct_kind;
    }
    // OB7: the base's content pattern is inherited unless the derived type
    // declares its own, which replaces it (resolver_object_end)
    r->object.type->content_list = base->content_list;
    FOR_EACH_MAP_FIELD(base, parent) {
        ShapeEntry* entry = (ShapeEntry*)pool_calloc(tp->pool, sizeof(ShapeEntry));
        entry->name = parent->name;
        shape_entry_set_type(entry, parent->type);
        // an inherited field keeps its default; without it a derived literal
        // stored null in the field, which a required contract cannot hold
        entry->default_value = parent->default_value;
        entry->is_optional = parent->is_optional;
        entry->byte_offset = r->object.byte_offset;
        if (!r->object.type->shape) r->object.type->shape = entry;
        else r->object.shape_tail->chain_next = entry;
        r->object.shape_tail = entry;
        r->object.type->length++;
        // stride by the field's storage class, as the base laid it out
        r->object.byte_offset += shape_entry_storage_size(entry);

        AstNamedNode* field = (AstNamedNode*)pool_calloc(tp->pool,
            sizeof(AstNamedNode));
        field->node_type = AST_NODE_KEY_EXPR;
        field->name = name_pool_create_len(tp->name_pool,
            parent->name->str, parent->name->length);
        field->type = parent->is_optional
            ? lambda_type_nullable_normalized(tp->pool, parent->type) : parent->type;
        lambda_ast_register_name(tp, (AstNode*)field);
        entry->binding = field->entry;
    }
}

// The nominal type an object declaration names, published with its name. A
// top-level declaration does this before the walk (S11.4.12): members fill the
// same record in place, so an earlier reference keeps its identity.
static TypeObject* resolver_object_declare(Transpiler* tp, AstObjectTypeNode* object) {
    TypeObject* object_type = (TypeObject*)pool_calloc(tp->pool,
        object->is_binary_schema ? sizeof(TypeBinarySchema) : sizeof(TypeObject));
    // D3.1.1 phase 2 (S2.1.1v3): a nominal type IS a map or an element; the
    // object tag is gone. Default to map and refine at resolver_object_end,
    // which is the first point a content pattern is known.
    object_type->type_id = LMD_TYPE_MAP;
    TypeType* type_value = (TypeType*)alloc_type(tp->pool, LMD_TYPE_TYPE,
        sizeof(TypeType));
    type_value->type = (Type*)object_type;
    object->type = (Type*)type_value;
    object_type->type_name = (StrView){object->name->chars, object->name->len};
    // TypeElmt::name is the tag every element path reads; a nominal type's tag
    // IS its type name (OB8), so the two are set together and never diverge.
    object_type->name = object_type->type_name;
    object_type->struct_name = object->name->chars;
    object_type->is_trusted_contract = true;
    // D3.1.1 phase 2 (S2.1.4): the nominal record. It is what `is T` compares
    // and what every shape extended from this one keeps pointing at, so the
    // declared shape publishes it here, once, and never rewrites it.
    TypeNominal* record = (TypeNominal*)pool_calloc(tp->pool, sizeof(TypeNominal));
    record->type_name = object_type->type_name;
    record->struct_kind = LMD_TYPE_MAP;  // refined at resolver_object_end
    object_type->nominal = record;
    object_type->is_nominal = 1;  // base-flag discriminator (D3.1.1 phase 2)
    lambda_ast_register_name(tp, (AstNode*)object);
    return object_type;
}

static void resolver_object_begin(LambdaResolver* r, AstObjectTypeNode* object,
        StrView base_name) {
    Transpiler* tp = r->tp;
    TypeObject* object_type = object->type && object->type->type_id == LMD_TYPE_TYPE
        ? (TypeObject*)((TypeType*)object->type)->type
        : resolver_object_declare(tp, object);
    r->object.node = object;
    r->object.type = object_type;
    r->object.field_tail = NULL;
    r->object.shape_tail = NULL;
    r->object.method_tail = NULL;
    r->object.byte_offset = 0;
    r->object.scope = lambda_ast_enter_scope(tp, false);
    if (!object->is_binary_schema) resolver_object_copy_base(r, base_name);
    r->type_object_depth++;
}


static bool binary_schema_metadata_text(Transpiler* tp, AstNode* metadata,
        const char* name, const char* expected) {
    Item value = ItemNull;
    AstNode* node = ast_literal_map_field(metadata, name);
    return node && ast_static_literal_item(tp, node, &value) &&
        is_text_type_id(get_type_id(value)) && value.get_len() == strlen(expected) &&
        memcmp(value.get_chars(), expected, value.get_len()) == 0;
}

static bool binary_schema_validate_metadata(Transpiler* tp, AstNode* metadata,
        bool root, bool native) {
    if (!metadata) return true;
    AstNode* map = ast_unwrap_primary(metadata);
    if (!map || map->node_type != AST_NODE_MAP || metadata->next) {
        record_semantic_error_span(tp, metadata->source_span, ERR_SEMANTIC_ERROR,
            "binary schema metadata must be a single literal map");
        return false;
    }
    bool valid = true;
    for (AstNode* item = ((AstMapNode*)map)->item; item; item = item->next) {
        AstNamedNode* entry = (AstNamedNode*)item;
        if (item->node_type != AST_NODE_KEY_EXPR || !entry->name) {
            record_semantic_error_span(tp, item->source_span, ERR_SEMANTIC_ERROR,
                "binary schema metadata requires named fields");
            valid = false;
            continue;
        }
        const char* name = entry->name->chars;
        bool admitted = root ? strcmp(name, "layout") == 0 || strcmp(name, "binding") == 0 ||
            strcmp(name, "endian") == 0 || strcmp(name, "version") == 0 : strcmp(name, "pointer") == 0 || strcmp(name, "offset") == 0 ||
            (!native && (!strcmp(name, "const") || !strcmp(name, "derive")));
        if (!admitted) {
            record_semantic_error_span(tp, item->source_span, ERR_SEMANTIC_ERROR,
                "unsupported binary schema metadata '%s'", name);
            valid = false;
            continue;
        }
        for (AstNode* prior = ((AstMapNode*)map)->item; prior != item; prior = prior->next) {
            if (prior->node_type == AST_NODE_KEY_EXPR && ((AstNamedNode*)prior)->name &&
                    strcmp(((AstNamedNode*)prior)->name->chars, name) == 0) {
                record_semantic_error_span(tp, item->source_span, ERR_SEMANTIC_ERROR,
                    "duplicate binary schema metadata '%s'", name);
                valid = false;
            }
        }
        if (!strcmp(name, "derive") || !strcmp(name, "const")) continue;
        if (strcmp(name, "offset") == 0) {
            if (native) {
                record_semantic_error_span(tp, item->source_span, ERR_SEMANTIC_ERROR,
                    "native schema field locations come from the host binding");
                valid = false;
            }
            continue;
        }
        Item value = ItemNull;
        bool text = ast_static_literal_item(tp, entry->as, &value) &&
            is_text_type_id(get_type_id(value));
        bool accepted = text;
        if (strcmp(name, "binding") == 0 || strcmp(name, "version") == 0) accepted = text && native && value.get_len() &&
            !memchr(value.get_chars(), 0, value.get_len());
        else if (strcmp(name, "endian") == 0) accepted =
            binary_schema_metadata_text(tp, metadata, name, "native") || (!native &&
            (binary_schema_metadata_text(tp, metadata, name, "little") ||
             binary_schema_metadata_text(tp, metadata, name, "big")));
        else accepted = native && binary_schema_metadata_text(tp, metadata, name, "native");
        if (!accepted) {
            record_semantic_error_span(tp, item->source_span, ERR_SEMANTIC_ERROR,
                "invalid binary schema metadata '%s'", name);
            valid = false;
        }
    }
    return valid;
}

static bool binary_schema_field_kind(Type* type, BinaryFieldKind* kind, size_t* size) {
    struct Scalar { Type* type; BinaryFieldKind kind; size_t size; };
    const Scalar scalars[] = {
        {&TYPE_BOOL, BINARY_FIELD_BOOL, 1}, {&TYPE_I8, BINARY_FIELD_I8, 1},
        {&TYPE_U8, BINARY_FIELD_U8, 1}, {&TYPE_I16, BINARY_FIELD_I16, 2},
        {&TYPE_U16, BINARY_FIELD_U16, 2}, {&TYPE_I32, BINARY_FIELD_I32, 4},
        {&TYPE_U32, BINARY_FIELD_U32, 4}, {&TYPE_INT64, BINARY_FIELD_I64, 8},
        {&TYPE_UINT64, BINARY_FIELD_U64, 8}, {&TYPE_F32, BINARY_FIELD_F32, 4},
        {&TYPE_FLOAT64, BINARY_FIELD_F64, 8}, {&TYPE_FLOAT, BINARY_FIELD_F64, 8},
    };
    for (const Scalar& scalar : scalars) {
        if (type == scalar.type) { *kind = scalar.kind; *size = scalar.size; return true; }
    }
    return false;
}

static void resolve_binary_schema(LambdaResolver* r) {
    Transpiler* tp = r->tp;
    TypeBinarySchema* type = (TypeBinarySchema*)r->object.type;
    AstNode* metadata = (AstNode*)syntax_tail((AstNode*)r->object.node,
        sizeof(AstObjectTypeNode))[LSF_OBJECT_LAYOUT];
    BinarySchema& schema = type->layout;
    schema.tag = r->object.node->name->chars;
    schema.binding_abi = BINARY_SCHEMA_BINDING_ABI;
    schema.endian = BINARY_SCHEMA_INHERIT;
    if (binary_schema_metadata_text(tp, metadata, "endian", "big")) schema.endian = BINARY_SCHEMA_BIG;
    else if (binary_schema_metadata_text(tp, metadata, "endian", "little")) schema.endian = BINARY_SCHEMA_LITTLE;
    bool native = binary_schema_metadata_text(tp, metadata, "layout", "native");
    if (native || binary_schema_metadata_text(tp, metadata, "endian", "native")) schema.endian = BINARY_SCHEMA_NATIVE;
    if (!binary_schema_validate_metadata(tp, metadata, true, native)) return;
    if (r->object.node->constraints) {
        record_semantic_error_span(tp, r->object.node->source_span, ERR_SEMANTIC_ERROR,
            "binary schema predicates are not supported; use '& {…}' for layout metadata");
        return;
    }
    if (r->object.node->content || r->object.node->methods) {
        record_semantic_error_span(tp, r->object.node->source_span, ERR_SEMANTIC_ERROR,
            "binary schema declarations admit fields, without methods or content patterns");
        return;
    }
    Item binding = ItemNull;
    AstNode* binding_node = ast_literal_map_field(metadata, "binding");
    if (binding_node && ast_static_literal_item(tp, binding_node, &binding) &&
            is_text_type_id(get_type_id(binding))) {
        char* copy = (char*)pool_calloc(tp->pool, binding.get_len() + 1);
        memcpy(copy, binding.get_chars(), binding.get_len());
        schema.binding = copy;
    }
    if (native && !schema.binding) {
        record_semantic_error_span(tp, r->object.node->source_span, ERR_SEMANTIC_ERROR,
            "native binary schema requires a binding name");
    }
    Item version = ItemNull;
    AstNode* version_node = ast_literal_map_field(metadata, "version");
    if (version_node && ast_static_literal_item(tp, version_node, &version) &&
            is_text_type_id(get_type_id(version))) {
        char* copy = (char*)pool_calloc(tp->pool, version.get_len() + 1);
        memcpy(copy, version.get_chars(), version.get_len());
        schema.binding_version = copy;
    }
    schema.field_count = r->object.type->length;
    BinarySchemaField* fields = (BinarySchemaField*)pool_calloc(tp->pool,
        schema.field_count * sizeof(BinarySchemaField));
    schema.fields = fields;
    if (!fields && schema.field_count) {
        record_semantic_error_span(tp, r->object.node->source_span, ERR_SEMANTIC_ERROR,
            "cannot allocate binary schema field descriptors");
        return;
    }
    size_t index = 0, offset = 0;
    for (AstNode* item = r->object.node->item; item; item = item->next, index++) {
        AstNamedNode* field = (AstNamedNode*)item;
        BinarySchemaField& physical = fields[index];
        physical.name = field->name->chars;
        Type* logical = unwrap_simple_type_type(field->type);
        AstNode* annotation = ast_unwrap_primary(field->as);
        AstNode* field_metadata = (AstNode*)syntax_tail(item,
            sizeof(AstNamedNode))[LSF_OBJECT_FIELD_LAYOUT];
        if (annotation && annotation->node_type == AST_NODE_CONSTRAINED_TYPE) {
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "binary schema field predicates are not supported; use '& {…}' for layout metadata");
            continue;
        }
        if (!binary_schema_validate_metadata(tp, field_metadata, false, native)) continue;
        if (syntax_tail((AstNode*)field, sizeof(AstNamedNode))[0]) {
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "binary schema fields cannot have default values");
        }
        for (size_t prior = 0; prior < index; prior++) {
            if (fields[prior].name && strcmp(fields[prior].name, physical.name) == 0)
                record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                    "duplicate binary schema field '%s'", physical.name);
        }
        if (logical && logical->type_id == LMD_TYPE_TYPE && logical->kind == TYPE_KIND_UNARY &&
                ((TypeUnary*)logical)->op == OPERATOR_OPTIONAL) {
            physical.nullable = true;
            logical = unwrap_simple_type_type(((TypeUnary*)logical)->operand);
        }
        bool span = logical && logical->type_id == LMD_TYPE_TYPE && logical->kind == TYPE_KIND_UNARY &&
            ((TypeUnary*)logical)->op == OPERATOR_ARRAY;
        if (span) {
            TypeUnary* array = (TypeUnary*)logical;
            logical = unwrap_simple_type_type(array->operand);
            AstNode* count_node = annotation;
            if (count_node && count_node->node_type == AST_NODE_UNARY_TYPE &&
                    ((AstUnaryNode*)count_node)->op == OPERATOR_OPTIONAL)
                count_node = ast_unwrap_primary(((AstUnaryNode*)count_node)->operand);
            StrView count_field = {};
            bool count_valid = count_node && count_node->node_type == AST_NODE_UNARY_TYPE &&
                ((AstUnaryNode*)count_node)->op == OPERATOR_ARRAY &&
                binary_schema_parse_count(((AstUnaryNode*)count_node)->op_str, &physical.fixed_count, &count_field);
            if (!count_valid && array->max_count >= 0 && array->max_count == array->min_count) {
                physical.fixed_count = (uint64_t)array->max_count;
                count_valid = true;
            }
            if (!count_valid || (native && !binary_schema_metadata_text(tp, field_metadata, "pointer", "native"))) {
                record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                    "counted spans require a native pointer and an explicit integer or count field");
                continue;
            }
            physical.has_fixed_count = !count_field.length;
            if (count_field.length) {
                physical.count_field = name_pool_create_strview(tp->name_pool, count_field)->chars;
            }
        }
        const BinarySchema* nested = binary_schema_from_type(logical);
        if (nested && (bool)nested->binding != native) {
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "nested binary schemas must use the same address domain");
        }
        if (!native && nested && nested->field_count &&
                nested->fields[nested->field_count - 1].count_field)
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "nested buffer schemas must have a fixed extent");
        if (span) {
            physical.logical_type = logical;
            physical.kind = logical == &TYPE_BINARY ? BINARY_FIELD_BYTES : BINARY_FIELD_SPAN;
            physical.storage_size = 0;
            physical.target = nested;
            size_t width = 0;
            if (nested) physical.element_kind = BINARY_FIELD_RECORD;
            else if (logical == &TYPE_BINARY) physical.element_kind = BINARY_FIELD_U8;
            else if (!binary_schema_field_kind(logical, &physical.element_kind, &width))
                record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                    "native span elements require a fixed-width scalar or native record");
            if (!native) {
                physical.stride = nested ? nested->byte_size : logical == &TYPE_BINARY ? 1 : width;
                if (physical.nullable || !physical.stride ||
                        physical.fixed_count > SIZE_MAX / physical.stride)
                    record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                        "inline arrays require nonnullable elements and a bounded nonzero stride");
                else if (physical.has_fixed_count)
                    physical.storage_size = physical.fixed_count * physical.stride;
                else if (item->next)
                    record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                        "a counted buffer array must be the last field");
            }
        } else if (nested) {
            physical.target = nested;
            physical.kind = BINARY_FIELD_RECORD;
            physical.storage_size = nested->byte_size;
        } else if (native && (logical == &TYPE_STRING || logical == &TYPE_BINARY || logical == &TYPE_ANY)) {
            physical.kind = BINARY_FIELD_ITEM;
            physical.storage_size = sizeof(Item);
            physical.logical_type = logical;
        } else if (!binary_schema_field_kind(logical, &physical.kind, &physical.storage_size)) {
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "binary schema field requires a fixed-width scalar or binary schema type");
        }
        if (!span && binary_schema_metadata_text(tp, field_metadata, "pointer", "native")) {
            if (!native || !nested) record_semantic_error_span(tp, field->source_span,
                ERR_SEMANTIC_ERROR, "native pointer field requires a native schema and record target");
            physical.kind = BINARY_FIELD_REFERENCE;
            physical.storage_size = sizeof(void*);
        }
        if (physical.nullable && physical.kind != BINARY_FIELD_REFERENCE && physical.kind != BINARY_FIELD_ITEM && !span)
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "nullable binary fields require a native reference or boxed native value");
        if (AstNode* fixed = ast_literal_map_field(field_metadata, "const")) {
            AstNode* leaf = ast_unwrap_primary_to_leaf(fixed);
            Item literal = ItemNull;
            if (leaf && leaf->type && leaf->type->type_id == LMD_TYPE_BINARY && leaf->type->is_literal &&
                    physical.kind == BINARY_FIELD_BYTES && physical.has_fixed_count) {
                physical.constant_bytes = ((TypeBinaryConst*)leaf->type)->binary;
                physical.has_constant = physical.constant_bytes &&
                    binary_length(physical.constant_bytes) == physical.storage_size;
            } else if (ast_static_literal_item(tp, fixed, &literal)) {
                physical.has_constant = binary_schema_scalar_bits(physical.kind, literal, &physical.constant_bits);
            }
            if (!physical.has_constant)
                record_semantic_error_span(tp, fixed->source_span, ERR_SEMANTIC_ERROR,
                    "binary constant must be a literal matching the field storage");
        }
        if (physical.has_constant || (nested && nested->checks_constants)) schema.checks_constants = true;
        AstNode* at = ast_literal_map_field(field_metadata, "offset");
        int64_t explicit_offset = 0;
        if (at && (!ast_constant_integer_value(tp, at, &explicit_offset) || explicit_offset < 0)) {
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "binary schema field offset must be a nonnegative constant integer");
        } else if (at) offset = (size_t)explicit_offset;
        physical.offset = offset;
        if (physical.storage_size > SIZE_MAX - offset) {
            record_semantic_error_span(tp, field->source_span, ERR_SEMANTIC_ERROR,
                "binary schema field size overflows its layout");
        } else offset += physical.storage_size;
        if (offset > schema.byte_size) schema.byte_size = offset;
    }
    for (size_t i = 0; i < schema.field_count; i++) {
        if (!fields[i].count_field) continue;
        const BinarySchemaField* count = nullptr;
        for (size_t j = 0; j < schema.field_count; j++)
            if (strcmp(fields[j].name, fields[i].count_field) == 0) count = &fields[j];
        if (!count || count->kind < BINARY_FIELD_I8 || count->kind > BINARY_FIELD_U64)
            record_semantic_error_span(tp, r->object.node->source_span, ERR_SEMANTIC_ERROR,
                "span count must name an admitted integer field");
        else if (!native) {
            if (count >= &fields[i] || fields[i].offset < schema.byte_size)
                record_semantic_error_span(tp, r->object.node->source_span, ERR_SEMANTIC_ERROR,
                    "a counted buffer array must follow its fixed prefix");
            fields[i].count_binding = count;
        }
    }
    // A derivation inverts exactly one existing count binding, never a general expression.
    index = 0;
    for (AstNode* item = r->object.node->item; item; item = item->next, ++index) {
        AstNode* meta = (AstNode*)syntax_tail(item, sizeof(AstNamedNode))[LSF_OBJECT_FIELD_LAYOUT];
        AstNode* derive = ast_literal_map_field(meta, "derive");
        if (!derive) continue;
        Item name = ItemNull;
        if (!native && !fields[index].has_constant && ast_static_literal_item(tp, derive, &name) &&
                is_text_type_id(get_type_id(name))) {
            for (size_t j = index + 1; j < schema.field_count; ++j)
                if (fields[j].count_binding == fields + index && strlen(fields[j].name) == name.get_len() &&
                        !memcmp(fields[j].name, name.get_chars(), name.get_len()))
                    fields[index].derive_from = fields + j;
        }
        if (!fields[index].derive_from)
            record_semantic_error_span(tp, derive->source_span, ERR_SEMANTIC_ERROR,
                "derive must name the inline array counted by this field");
    }
    // This declaration describes physical storage, rather than a nominal map constructor.
    type->type_id = LMD_TYPE_TYPE;
    type->kind = TYPE_KIND_BINARY_SCHEMA;
    type->is_nominal = false;
    type->nominal = nullptr;
}

static void resolver_object_end(LambdaResolver* r) {
    if (!r->type_object_depth) return;
    r->type_object_depth--;
    if (!r->object.node) return;
    // D3.1.1: the DECLARED content pattern. It describes the type, not any
    // one literal's children — every literal of this type shares this
    // TypeObject, so per-literal counts live on AstObjectLiteralNode instead.
    // A declared pattern replaces an inherited one (OB7).
    bool declares_content = false;
    if (r->object.node->content) {
        AstListNode* content = (AstListNode*)r->object.node->content;
        if (content->list_type && content->list_type->length > 0) {
            r->object.type->content_list = content->list_type;
            declares_content = true;
        }
    }
    if (r->object.type->nominal) {
        TypeNominal* nominal = r->object.type->nominal;
        if (r->object.type->base) {
            // S2.1.3v2: inheritance never changes the base kind, which
            // resolver_object_copy_base already adopted. Content is legal
            // only where that kind admits it (OB17). Deciding the kind from
            // the derived type's own content, as before, turned `U : B` with
            // no content section into a map and `V : P { string* }` into an
            // element.
            if (declares_content && nominal->struct_kind != LMD_TYPE_ELEMENT) {
                StrView base_name = r->object.type->base->type_name;
                record_semantic_error_span(r->tp, r->object.node->source_span,
                    ERR_SEMANTIC_ERROR,
                    "a content pattern needs an element-kinded type, but base type '%.*s' is a map (S2.1.3v2)",
                    (int)base_name.length, base_name.str);
            }
        } else {
            // S2.1.3v2: the declared structure fixes ONE structural kind. A
            // content pattern makes it an element; otherwise it is a map.
            nominal->struct_kind = r->object.type->content_list
                ? LMD_TYPE_ELEMENT : LMD_TYPE_MAP;
        }
        // the descriptor and every value built from it wear that same kind
        r->object.type->type_id = nominal->struct_kind;
    }
    r->object.type->byte_size = r->object.byte_offset;
    r->object.type->last = r->object.shape_tail;
    direct_prepare_trusted_field_index((TypeMap*)r->object.type, r->tp->pool);
    arraylist_append(r->tp->type_list, r->object.node->type);
    r->object.type->type_index = r->tp->type_list->length - 1;
    if (r->object.node->is_binary_schema) resolve_binary_schema(r);
    lambda_ast_leave_scope(r->tp, r->object.scope);
    r->object.node = NULL;
    r->object.type = NULL;
    r->object.scope = NULL;
    r->object.field_tail = NULL;
    r->object.shape_tail = NULL;
    r->object.method_tail = NULL;
    r->object.byte_offset = 0;
}

static void resolve_object_field(LambdaResolver* r, AstNamedNode* field) {
    if (!r->object.node) return;
    Transpiler* tp = r->tp;
    AstNode* type_node = field->as;
    AstNode* default_value = (AstNode*)syntax_tail((AstNode*)field,
        sizeof(AstNamedNode))[0];
    field->type = type_node && type_node->type ? type_node->type : &TYPE_ANY;
    if (!r->object.node->item) r->object.node->item = (AstNode*)field;
    else r->object.field_tail->next = (AstNode*)field;
    r->object.field_tail = (AstNode*)field;

    Type* field_type = unwrap_simple_type_type(field->type);
    ShapeEntry* shape = alloc_compiler_shape_entry(tp->pool, field->name);
    shape_entry_set_type(shape, field_type);
    shape->default_value = default_value;
    shape->is_optional = lambda_ast_build_state(field).syntax_flags != 0;
    shape->byte_offset = r->object.byte_offset;
    if (!r->object.type->shape) r->object.type->shape = shape;
    else r->object.shape_tail->chain_next = shape;
    r->object.shape_tail = shape;
    r->object.type->length++;
    // LR03-19: stride by the field's storage class, as map shapes do
    // (resolve_field_shape). A union- or range-typed field is a 9-byte
    // TypedItem, so a flat 8 laid the next field one byte inside it.
    r->object.byte_offset += shape_entry_storage_size(shape);

    // Methods and constraints resolve bare field names in the object scope;
    // keep that scope entry separate from the annotation AST node.
    AstNamedNode* field_ref = (AstNamedNode*)pool_calloc(tp->pool,
        sizeof(AstNamedNode));
    field_ref->node_type = AST_NODE_KEY_EXPR;
    // the scope entry is synthetic, but duplicate-field diagnostics name the source declaration.
    field_ref->source_span = field->source_span;
    field_ref->name = field->name;
    field_ref->type = shape->is_optional
        ? lambda_type_nullable_normalized(tp->pool, field_type) : field_type;
    lambda_ast_register_name(tp, (AstNode*)field_ref);
    shape->binding = field_ref->entry;
}

static void resolve_object_content(LambdaResolver* r, AstListNode* content) {
    if (!r->object.node) return;
    content->list_type = (TypeList*)alloc_type(r->tp->pool, LMD_TYPE_ARRAY,
        sizeof(TypeList));
    // S11.1.6v3: the content pattern is a one-slot sequence pattern. The
    // count is explicit: the type node is also the member's reduction result,
    // so its `next` link is not part of the pattern.
    fill_sequence_pattern_slots(r->tp, content->list_type, content->item,
        content->item ? 1 : 0);
    content->type = (Type*)content->list_type;
    r->object.node->content = (AstNode*)content;
}

static void resolve_object_constraint(LambdaResolver* r, AstNode* constraint) {
    if (!r->object.node || !constraint) return;
    if (!r->object.node->constraints) {
        r->object.node->constraints = constraint;
    } else {
        AstNode* tail = r->object.node->constraints;
        while (tail->next) tail = tail->next;
        tail->next = constraint;
    }
    r->object.type->constraint = constraint;
    if (r->object.type->nominal) r->object.type->nominal->constraint = constraint;
}

static void resolve_object_method(LambdaResolver* r, AstFuncNode* fn) {
    if (!r->object.node || !fn) return;
    Transpiler* tp = r->tp;
    AstNode* method = (AstNode*)fn;
    if (!r->object.node->methods) r->object.node->methods = method;
    else r->object.method_tail->next = method;
    r->object.method_tail = method;
    TypeMethod* tm = (TypeMethod*)pool_calloc(tp->pool, sizeof(TypeMethod));
    StrView* method_name = (StrView*)pool_calloc(tp->pool, sizeof(StrView));
    method_name->str = fn->name->chars;
    method_name->length = fn->name->len;
    tm->name = method_name;
    tm->fn_type = (TypeFunc*)fn->type;
    // T0 binds methods from the AST definition; without the direct-builder
    // identity fields it sees a name-only method and evaluates the member as
    // a non-callable value instead of entering the interpreted body.
    tm->ast_def = fn;
    tm->ast_module = tp->script_owner;
    tm->arity = 0;
    for (AstNamedNode* param = fn->param; param;
            param = (AstNamedNode*)((AstNode*)param)->next) {
        tm->arity++;
    }
    tm->is_proc = method->node_type == AST_NODE_PROC;
    if (!r->object.type->methods) r->object.type->methods = tm;
    else r->object.type->methods_last->next = tm;
    r->object.type->methods_last = tm;
    r->object.type->method_count++;
    // the record owns the same list; both heads reference the same TypeMethods
    TypeNominal* record = r->object.type->nominal;
    if (record) {
        if (!record->methods) record->methods = tm; else record->methods_last->next = tm;
        record->methods_last = tm;
        record->method_count++;
    }
}

// ---- resolve: one node --------------------------------------------------------

static void resolve_base_type(Transpiler* tp, AstNode* node) {
    int index = (int)lambda_ast_build_state(node).syntax_aux - 1;
    Type* type = index >= 0 ? lambda_base_type_from_index(tp, index) : NULL;
    if (!type) {
        // Some conversion builtins (notably `int64`) share the lexer token
        // class used by type names. Resolve the callable spelling before
        // reporting an unknown type so expression-position aliases retain the
        // same semantic meaning.
        StrView name = source_span_text(tp, node->source_span);
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)node;
        node->node_type = AST_NODE_IDENT;
        ident->name = name_pool_create_strview(tp->name_pool, name);
        resolve_identifier(tp, ident, lookup_interned_name(tp, ident->name));
        if (node->node_type == AST_NODE_SYS_FUNC) return;
        record_unknown_base_type_span(tp, node->source_span, name);
        type = (Type*)&LIT_TYPE_ERROR;
    }
    morph_ast_node(node, AST_NODE_TYPE, sizeof(LambdaAstIdentNode));
    node->type = type;
}

static_assert(sizeof(AstTypeNode) <= sizeof(AstConstrainedTypeNode),
    "a rejected constrained type must be able to become the error type");

static void resolve_constrained(Transpiler* tp, AstConstrainedTypeNode* node,
        AstFuncNode* predicate) {
    AstNode* base = node->base;
    AstNode* constraint = node->constraint;
    // the tree holds the body once, inside its function, so every pass that
    // plans, indexes or emits functions reaches it as one
    node->constraint = (AstNode*)predicate;
    if (base && base->type && base->type->type_id == LMD_TYPE_TYPE &&
            base->type->kind == TYPE_KIND_BINDER) {
        record_semantic_error_span(tp, node->source_span, ERR_BINDER_TRAILING_THAT,
            "a binder must follow the complete parameter contract");
        morph_ast_node((AstNode*)node, AST_NODE_TYPE, sizeof(AstConstrainedTypeNode));
        node->type = (Type*)&LIT_TYPE_ERROR;
        return;
    }
    TypeConstrained* type = (TypeConstrained*)alloc_type_kind(tp->pool,
        TYPE_KIND_CONSTRAINED, sizeof(TypeConstrained));
    Type* base_type = base && base->type ? base->type : &TYPE_ANY;
    base_type = unwrap_simple_type_type(base_type);
    type->base = base_type ? base_type : &TYPE_ANY;
    type->constraint = constraint;
    type->predicate_fn = predicate;
    type->module = tp->script_owner;
    node->type = (Type*)type;
    arraylist_append(tp->type_list, node->type);
    type->type_index = tp->type_list->length - 1;
}

static void resolve_pattern_def(Transpiler* tp, AstPatternDefNode* pattern) {
    void** tail = syntax_tail((AstNode*)pattern, sizeof(AstPatternDefNode));
    AstPatternIslandNode* source = (AstPatternIslandNode*)tail[LSF_PATTERN_ISLAND];
    LambdaAstDeclaratorNode* pre_bound = (LambdaAstDeclaratorNode*)tail[LSF_PATTERN_PREBOUND];
    // domain inference completes after named references resolve.
    pattern->is_symbol = source->is_symbol;
    pattern->node_type = source->is_symbol ? AST_NODE_SYMBOL_PATTERN : AST_NODE_STRING_PATTERN;
    pattern->as = source->type == &TYPE_ERROR ? NULL : source->pattern;
    if (!pattern->as) {
        pattern->type = &TYPE_ERROR;
    } else {
        TypePattern* pattern_type = (TypePattern*)alloc_type_kind(tp->pool,
            TYPE_KIND_PATTERN, sizeof(TypePattern));
        pattern_type->is_symbol = pattern->is_symbol;
        pattern_type->pattern_index = -1;
        pattern_type->re2 = NULL;
        pattern_type->re2_unanchored = NULL;
        pattern_type->source = NULL;
        pattern_type->regex_source = NULL;
        pattern->type = (Type*)pattern_type;
    }
    // a parenthesized island (`type P = (\..\)`) still fires the pre-binding;
    // repoint that entry instead of registering a duplicate definition
    NameEntry* entry = pre_bound
        ? lookup_name_in_current_scope(tp, pattern->name) : NULL;
    if (entry && entry->node == (AstNode*)pre_bound) {
        entry->node = (AstNode*)pattern;
    } else {
        lambda_ast_register_name(tp, (AstNode*)pattern);
    }
    // S11.4.12: a reference made before this definition holds the pre-bound
    // wrapper, which now carries the pattern
    if (pre_bound && (lambda_ast_build_state(pre_bound).syntax_flags & LSF_ALIAS_EARLY_REFERENCE) &&
            pre_bound->type && pre_bound->type->type_id == LMD_TYPE_TYPE) {
        ((TypeType*)pre_bound->type)->type = pattern->type;
    }
}

// The type an alias's pre-bound wrapper carries: its completed type, past one
// plain TypeType carrier.
static Type* alias_wrapper_payload(Type* type) {
    if (type && type->type_id == LMD_TYPE_TYPE && type->kind == TYPE_KIND_SIMPLE &&
            !type_is_global_meta_type(type) && ((TypeType*)type)->type) {
        return ((TypeType*)type)->type;
    }
    return type;
}

// `shared` is set when the body is exactly a reference to another alias, and
// `forward` when that alias's own body has not completed (`type A = B` before
// `type B = …`, which resolves B first unless B is resolving or has a `that`
// body): A then stands for B's pre-bound wrapper, and nothing is adopted from
// B's placeholder now; the completed type reaches A's own wrapper once the walk
// ends (S11.4.12).
static void resolve_type_alias(Transpiler* tp, LambdaAstDeclaratorNode* alias,
        bool shared, bool forward) {
    void** tail = syntax_tail((AstNode*)alias, sizeof(LambdaAstDeclaratorNode));
    AstNode* type_node = (AstNode*)tail[LSF_ALIAS_TYPE];
    bool prebound = (lambda_ast_build_state(alias).syntax_flags & LSF_ALIAS_PREBOUND) != 0;
    TypeType* pre_type = prebound && alias->type &&
        alias->type->type_id == LMD_TYPE_TYPE ? (TypeType*)alias->type : NULL;
    if (prebound) alias->source_span = syntax_tail_span(&tail[LSF_ALIAS_SPAN]);
    alias->init = type_node;
    alias->type = type_node && type_node->type ? type_node->type : &TYPE_ANY;
    alias->is_type_definition = true;
    if (!forward) {
        if (pre_type) direct_adopt_pending_alias_map(tp, alias, pre_type, shared);
        direct_finalize_type_alias(tp, alias);
        // S11.4.12: an earlier reference holds the pre-bound wrapper; publish
        // the completed type through it now, so the code after this
        // declaration sees it complete (maps, unions and elements adopted it)
        if (pre_type && (lambda_ast_build_state(alias).syntax_flags & LSF_ALIAS_EARLY_REFERENCE) &&
                alias->type != (Type*)pre_type) {
            Type* payload = alias_wrapper_payload(alias->type);
            if (payload && payload != (Type*)pre_type) pre_type->type = payload;
        }
    }
    if (!prebound) lambda_ast_register_name(tp, (AstNode*)alias);
}

// GM5v2: the grammar is built from its body here, in source order with the
// other declarations, and bound like a type alias.
static void resolve_grammar(Transpiler* tp, LambdaAstDeclaratorNode* declaration) {
    SourceSpan body = syntax_tail_span(&syntax_tail((AstNode*)declaration,
        sizeof(LambdaAstDeclaratorNode))[LSF_GRAMMAR_BODY]);
    TypeGrammar* grammar = grammar_compile(tp, declaration->name, body);
    declaration->type = grammar ? (Type*)grammar : &TYPE_ANY;
    declaration->is_type_definition = true;
    lambda_ast_register_name(tp, (AstNode*)declaration);
}

// A parenthesized group. A group holding a `let` owns the scope its group
// production opened; the declarations leave the item list (S2.5.4).
static void resolve_group_list(LambdaResolver* r, AstListNode* list) {
    Transpiler* tp = r->tp;
    NameScope* scope = r->completed_group_scope;
    r->completed_group_scope = NULL;
    AstNode* items = list->item;
    list->item = NULL;
    bool has_declaration = false;
    for (AstNode* item = items; item; item = item->next) {
        if (ast_group_child_is_declaration(item)) {
            has_declaration = true;
            break;
        }
    }
    list->list_type = (TypeList*)alloc_type(tp->pool, LMD_TYPE_ARRAY,
        sizeof(TypeList));
    if (!has_declaration) {
        for (AstNode* item = items; item; item = item->next) {
            reject_procedural_block_operand(tp, item, "a tuple or list element");
        }
        list->item = items;
        list->type = items && !items->next && items->type ? items->type :
            set_type_any(tp, ANY_LIST);
        for (AstNode* item = items; item; item = item->next) {
            list->list_type->length++;
        }
        return;
    }
    list->vars = scope;
    AstNode* declaration_tail = NULL;
    AstNode* item_tail = NULL;
    int item_count = 0;
    for (AstNode* item = items; item;) {
        AstNode* next = item->next;
        item->next = NULL;
        AstNode* declaration = item;
        if (item->node_type == AST_NODE_LET_STAM) {
            // The outer `let` reduction is a statement wrapper; retain only
            // its declaration in the block's declaration chain.
            declaration = ((AstLetNode*)item)->declare;
        }
        if (declaration && (declaration->node_type == AST_NODE_VARIABLE_DECLARATOR ||
                declaration->node_type == AST_NODE_DECOMPOSE)) {
            if (!list->declare) list->declare = declaration;
            else declaration_tail->next = declaration;
            declaration_tail = declaration;
        } else {
            // S2.5.4: a declaration contributes no item, but every other item
            // stays, so `(let x = 1, x, 2)` is `(1, 2)`. Keeping only the
            // last one silently returned `2`.
            if (item_tail) item_tail->next = item;
            else list->item = item;
            item_tail = item;
            item_count++;
        }
        item = next;
    }
    list->list_type->length = item_count;
    list->type = item_count == 1 ? (list->item->type ? list->item->type : &TYPE_NULL) :
        item_count == 0 ? &TYPE_NULL : set_type_any(tp, ANY_LIST);
}

static void resolve_content(LambdaResolver* r, AstListNode* content) {
    Transpiler* tp = r->tp;
    content->procedural_results = resolver_in_proc(tp);
    AstNode* filtered = NULL;
    AstNode* filtered_tail = NULL;
    int64_t count = 0;
    for (AstNode* item = content->item; item;) {
        AstNode* next = item->next;
        item->next = NULL;
        // a rejected statement resolved to a null marker, which holds no item
        if (item->node_type != AST_NODE_NULL) {
            if (filtered_tail) filtered_tail->next = item;
            else filtered = item;
            filtered_tail = item;
            count++;
        }
        item = next;
    }
    content->item = filtered;
    content->list_type = (TypeList*)alloc_type(tp->pool, LMD_TYPE_ARRAY,
        sizeof(TypeList));
    content->list_type->length = count;
    // Keep block typing stable: a multi-item functional
    // block is an open list value, not the type of its first declaration. The
    // first-item shortcut reinterprets a later native result at the caller
    // boundary (D2.2.2).
    AstNode* single_value = NULL;
    if (content->procedural_results) {
        // S12.1.2v2: one shared classifier handles single and multi-statement
        // blocks, including a trailing declaration or a capture-only handler.
        int values = 0, declarations = 0, statements = 0;
        AstNode* last = ast_proc_block_last_value(content->item,
            &values, &declarations, &statements);
        content->type = last && last->type ? last->type : &TYPE_NULL;
    } else if (content->list_type->length == 1 && filtered &&
            is_declaration_node(filtered)) {
        // S2.5.4/S2.5.5v2: a declaration produces no item, so a block of one
        // declaration is `null`. Typing it as the declared value made an
        // enclosing literal take the compact lane: `[{ let x = 5 }, 9]` was
        // `[0, 9]` on the interpreter.
        content->type = &TYPE_NULL;
    } else if (content->list_type->length == 1 && filtered && filtered->type) {
        content->type = filtered->type;
    } else if ((single_value = ast_content_single_value(filtered)) &&
            lambda_type_func_signature(single_value->type)) {
        // `{ fn inner(x) => ...; inner }` IS `inner`: the lowering returns the
        // block's one value item, so a returned function keeps its signature
        // (and colour, S12.1.4v3) instead of widening to `any`. Only function
        // values are typed this way: typing every such block exposes latent
        // error-escape (E208) and lane reliance on the open reading.
        content->type = single_value->type;
    } else {
        content->type = set_type_any(tp, ANY_LIST);
    }
    if (r->branch_scope_depth) {
        content->vars = r->branch_scopes[r->branch_scope_depth - 1];
    }
}

static void resolve_script(LambdaResolver* r, AstScript* root) {
    Transpiler* tp = r->tp;
    AstNode* child0 = root->child;
    root->global_vars = tp->current_scope;
    // Publish imports as script children before the body that uses them.
    AstNode* imports = NULL;
    AstNode* imports_tail = NULL;
    AstNode* content_items = NULL;
    AstNode* content_tail = NULL;
    AstListNode* content = child0 && child0->node_type == AST_NODE_CONTENT
        ? (AstListNode*)child0 : NULL;
    if (content) {
        int64_t count = 0;
        for (AstNode* item = content->item; item;) {
            AstNode* next = item->next;
            item->next = NULL;
            if (item->node_type == AST_NODE_IMPORT) {
                if (imports_tail) imports_tail->next = item;
                else imports = item;
                imports_tail = item;
            } else {
                if (content_tail) content_tail->next = item;
                else content_items = item;
                content_tail = item;
                count++;
            }
            item = next;
        }
        content->item = content_items;
        content->list_type->length = count;
        content->type = content_items && content_items->type
            ? content_items->type : &TYPE_NULL;
    }
    AstNode* body = (AstNode*)content;
    if (content_items && !content_items->next) {
        // A sole top-level item stands without its CONTENT wrapper. Keeping
        // the wrapper here makes module MIR materialize an otherwise absent
        // list before invoking main.
        body = content_items;
    }
    if (imports_tail) imports_tail->next = body;
    root->child = imports ? imports : body;
    root->type = child0 && child0->type ? child0->type : &TYPE_ANY;
    r->root = root;
}

static void resolve_var_binding(Transpiler* tp, LambdaAstDeclaratorNode* named) {
    NameEntry* entry = named->entry ? named->entry :
        lookup_name_in_current_scope(tp, named->name);
    if (!entry) return;
    entry->is_mutable = true;
    named->entry = entry;
    lambda_ast_mark_place_copy(named);  // CW24
}

static void resolve_var_stam(Transpiler* tp, AstLetNode* var) {
    if (!ast_scope_allows_local_control(tp->current_scope)) {
        record_semantic_error_span(tp, var->source_span, ERR_PROC_IN_FN,
            "`var` is only allowed inside a callable (fn or pn)");
    }
    var->type = set_type_any(tp, ANY_STATEMENT);
    for (AstNode* declaration = var->declare; declaration;
            declaration = declaration->next) {
        if (declaration->node_type == AST_NODE_VARIABLE_DECLARATOR) {
            resolve_var_binding(tp, (LambdaAstDeclaratorNode*)declaration);
        } else if (declaration->node_type == AST_NODE_DECOMPOSE) {
            AstDecomposeNode* dec = (AstDecomposeNode*)declaration;
            // decomposition retains canonical declarators through its entries.
            for (int i = 0; dec->entries && i < dec->name_count; i++)
                resolve_var_binding(tp, (LambdaAstDeclaratorNode*)dec->entries[i]->node);
        }
    }
}

static void resolve_let_stam(Transpiler* tp, AstLetNode* let) {
    let->type = let->declare->type;
    // CW24v3 / D5.4.5: a `let` bound from a mutable root's place is a place
    // copy as much as a `var` is -- it cannot be written through, but the
    // PLACE can be, and the copy must not see that. Only the `var` path
    // recorded the fact, which is why `let old = r.kid` never marked. The
    // CW24 mutation diagnostic cannot fire on a `let` (the write is rejected
    // as immutable first).
    for (AstNode* declaration = let->declare; declaration;
            declaration = declaration->next) {
        if (declaration->node_type != AST_NODE_VARIABLE_DECLARATOR) continue;
        LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)declaration;
        if (!named->entry) named->entry = lookup_name_in_current_scope(tp, named->name);
        if (named->entry) lambda_ast_mark_place_copy(named);
    }
}

static void resolve_view_state(Transpiler* tp, AstStateEntry* state) {
    state->type = set_type_any(tp, ANY_STATEMENT);
    AstNamedNode* binding = (AstNamedNode*)alloc_ast_node_from_span(tp,
        AST_NODE_PARAM, state->source_span, sizeof(AstNamedNode));
    binding->name = state->name;
    // State has no contract: reads keep the initializer's type via full_type.
    // A plain Type here passed parameter consumers' `kind` test whenever it was
    // a non-literal f16, whose width NUM_FLOAT16 equals TYPE_KIND_PARAM.
    Type* initial = state->value && state->value->type
        ? state->value->type : &TYPE_ANY;
    TypeParam* binding_type = alloc_type_param(tp->pool, initial);
    binding_type->full_type = initial;
    binding->type = (Type*)binding_type;
    lambda_ast_register_name(tp, (AstNode*)binding);
    NameEntry* entry = lookup_name_in_current_scope(tp, binding->name);
    if (entry) {
        entry->is_mutable = true;
        // Preserve the resolved declaration identity for both execution tiers.
        state->entry = entry;
    }
}

static void resolve_function(LambdaResolver* r, AstFuncNode* fn,
        AstFuncNode* target, FunctionExitFacts* exits) {
    if (!r->function_depth) return resolver_fail(r, "function completed outside its scope");
    Transpiler* tp = r->tp;
    uint16_t facts = lambda_ast_build_state(fn).syntax_aux;
    void** tail = syntax_tail((AstNode*)fn, sizeof(AstFuncNode));
    AstNode* body = (AstNode*)tail[LSF_FUNCTION_BODY];
    // S16.6.8v3: a callable's block body owns local control in either colour.
    uint32_t slot = r->function_depth - 1;
    direct_complete_function(tp, syntax_tail_span(&tail[LSF_FUNCTION_SPAN]),
        target, r->function_scopes[slot], (AstNode*)tail[LSF_FUNCTION_PARAMS],
        (AstNode*)tail[LSF_FUNCTION_RETURN], (AstNode*)tail[LSF_FUNCTION_ERROR],
        body, fn->node_type == AST_NODE_PROC, (facts & LSF_FN_VARIADIC) != 0,
        (facts & LSF_FN_RAISED) != 0, exits);
    if (facts & LSF_FN_METHOD) resolve_object_method(r, target);
}

static void resolve_for(Transpiler* tp, AstForNode* loop) {
    loop->then = (AstNode*)syntax_tail((AstNode*)loop, sizeof(AstForNode))[LSF_FOR_BODY];
    bool statement_form = (lambda_ast_build_state(loop).syntax_flags & LSF_FOR_STATEMENT) != 0;
    loop->discard_result = statement_form;
    if (loop->then && loop->then->node_type == AST_NODE_CONTENT &&
            !((AstListNode*)loop->then)->vars) {
        ((AstListNode*)loop->then)->vars = loop->vars;
    }
    loop->type = statement_form ? set_type_any(tp, ANY_STATEMENT) :
        set_type_any(tp, ANY_LIST);
    if (statement_form) refresh_loop_outcomes(tp, (AstNode*)loop);
    // CW30/S9.2.3: the body is attached and every ident is resolved, so the
    // loop-head snapshot decision is computable exactly once, here.
    lambda_ast_mark_loop_snapshots(loop);
}

// S14.1.2v2: row clauses (`let`, `where`) precede `group by` and group
// clauses (`order by`, `limit`, `offset`) follow it, each at most once. The
// parser accepts any order, and evaluation is phase-fixed, so a misplaced or
// repeated clause used to run in the wrong phase or replace its twin silently.
static const char* for_part_misplacement(const AstForNode* loop, uint8_t kind) {
    switch (kind) {
    case FOR_PART_LET:
        return loop->group ? "`let` after `group by` is not supported; compute group values in the body" : NULL;
    case FOR_PART_WHERE:
        if (loop->group) return "`where` after `group by` would filter groups, which is not supported; filter the result with `|:`";
        return loop->where ? "repeated `where`; combine the conditions with `and`" : NULL;
    case FOR_PART_GROUP:
        if (loop->group) return "repeated `group by`; list several keys in one clause";
        return loop->order || loop->limit || loop->offset
            ? "`order by`, `limit` and `offset` go after `group by`, where they apply to groups" : NULL;
    case FOR_PART_ORDER: {
        int count = 0;
        for (AstNode* spec = loop->order; spec; spec = spec->next) count++;
        return count >= 63 ? "`order by` takes at most 63 keys" : NULL;  // desc_mask bits
    }
    case FOR_PART_LIMIT:
    case FOR_PART_LIMIT_LAST:
        return loop->limit ? "repeated `limit`" : NULL;
    case FOR_PART_OFFSET:
        return loop->offset ? "repeated `offset`" : NULL;
    }
    return NULL;
}

// S14.1.1v2: after grouping, each key binds its value under its name and
// `into` binds the members array. FC9: the names must be distinct.
static void register_for_group_bindings(Transpiler* tp, AstGroupClause* group) {
    for (AstGroupKey* key = group->keys; key; key = (AstGroupKey*)key->next) {
        if (!key->alias) continue;  // E239 already reported by FC9 inference
        bool duplicate = same_name_string(key->alias, group->name);
        for (AstGroupKey* prior = group->keys; prior != key && !duplicate;
                prior = (AstGroupKey*)prior->next) {
            duplicate = prior->alias && same_name_string(prior->alias, key->alias);
        }
        if (duplicate) {
            record_semantic_error_span(tp, key->source_span, ERR_DUPLICATE_DEFINITION,
                "group key name '%.*s' is already used in this `group by`; name the key with `as`",
                (int)key->alias->len, key->alias->chars);
            continue;
        }
        LambdaAstDeclaratorNode* bound = build_declarator_from_name(tp, key->source_span, key->alias);
        bound->type = &TYPE_ANY;
        lambda_ast_register_name(tp, (AstNode*)bound);
        key->entry = lookup_name_in_current_scope(tp, key->alias);
    }
    LambdaAstDeclaratorNode* grouped = build_declarator_from_name(tp, group->source_span, group->name);
    grouped->type = (Type*)&TYPE_ARRAY;
    lambda_ast_register_name(tp, (AstNode*)grouped);
    // The aggregate scope is entered before `into` is registered; retain its
    // NameEntry so T0 can publish each group without re-looking the binding up
    // in the closed row scope.
    group->entry = lookup_name_in_current_scope(tp, group->name);
}

// One `for` header clause, in source order. A clause joins its loop only once
// it has resolved, as the loop saw its clauses arrive while the header parsed.
static void resolve_for_part(LambdaResolver* r, AstForNode* loop,
        const LambdaSyntaxPart* part) {
    Transpiler* tp = r->tp;
    AstNode* node = part->node;
    resolve_walk(r, node);
    if (const char* misplaced = for_part_misplacement(loop, part->kind)) {
        record_semantic_error_span(tp, node->source_span, ERR_FOR_CLAUSE, "%s", misplaced);
        return;
    }
    switch (part->kind) {
    case FOR_PART_BINDING:
        direct_append_clause(&loop->loop, node);
        break;
    case FOR_PART_LET:
        direct_append_clause(&loop->let_clause, node);
        break;
    case FOR_PART_WHERE:
        loop->where = node;
        lint_condition_span(tp, loop->source_span, node, "where");
        break;
    case FOR_PART_GROUP: {
        AstGroupClause* group = (AstGroupClause*)node;
        loop->group = group;
        enter_for_group_scope(tp, loop);
        register_for_group_bindings(tp, group);
        break;
    }
    case FOR_PART_ORDER:
        direct_append_clause(&loop->order, node);
        break;
    case FOR_PART_LIMIT:
    case FOR_PART_LIMIT_LAST:
        loop->limit = node;
        loop->limit_from_end = part->kind == FOR_PART_LIMIT_LAST;
        break;
    case FOR_PART_OFFSET:
        loop->offset = node;
        break;
    }
}

// ---- resolve: the walk ----------------------------------------------------------

static AstNode* resolve_form(LambdaResolver* r, AstNode* node, uint8_t form) {
    Transpiler* tp = r->tp;
    switch (form) {
    case LSF_LITERAL:
        resolve_diagnostics(r, node);
        resolve_literal(tp, (AstPrimaryNode*)node);
        break;
    case LSF_BASE_TYPE:
        resolve_diagnostics(r, node);
        resolve_base_type(tp, node);
        break;
    case LSF_IDENT:
        resolve_name(r, (LambdaAstIdentNode*)node, NULL);
        break;
    case LSF_MEMBER_NAME:
        resolve_diagnostics(r, node);
        node->type = set_type_any(tp, ANY_DYNAMIC_NAME);
        break;
    case LSF_GROUP_WRAPPER:
        resolver_group_begin(r);
        resolve_walk(r, ((AstPrimaryNode*)node)->expr);
        resolver_group_end(r);
        resolve_diagnostics(r, node);
        resolve_primary_wrapper((AstPrimaryNode*)node);
        break;
    case LSF_GROUP_LIST:
        resolver_group_begin(r);
        resolve_walk_chain(r, ((AstListNode*)node)->item);
        resolver_group_end(r);
        resolve_diagnostics(r, node);
        resolve_group_list(r, (AstListNode*)node);
        break;
    case LSF_CURRENT_ITEM:
        resolve_diagnostics(r, node);
        node->type = alloc_type(tp->pool, LMD_TYPE_ANY, sizeof(Type));
        break;
    case LSF_CURRENT_ERROR:
        resolve_diagnostics(r, node);
        resolve_current_error(tp, node);
        break;
    case LSF_NAVIGATION: {
        AstNavigationNode* nav = (AstNavigationNode*)node;
        resolve_walk(r, nav->object);
        resolve_diagnostics(r, node);
        nav->type = nav->object ? nav->object->type : &TYPE_ANY;
        break;
    }
    case LSF_PATH_INDEX:
        resolve_walk(r, ((AstPathIndexNode*)node)->base_path);
        resolve_walk(r, ((AstPathIndexNode*)node)->segment_expr);
        resolve_diagnostics(r, node);
        break;
    case LSF_SPREAD:
        resolve_walk(r, ((AstUnaryNode*)node)->operand);
        resolve_diagnostics(r, node);
        resolve_spread((AstUnaryNode*)node);
        break;
    case LSF_RAISE: {
        r->raises_seen++;
        AstRaiseNode* raise = (AstRaiseNode*)node;
        resolve_walk(r, raise->value);
        resolve_diagnostics(r, node);
        raise->type = raise->value && raise->value->type
            ? raise->value->type : &TYPE_ERROR;
        if (raise->value) {
            LambdaSourcePoint site = resolve_source_point(tp,
                raise->value->source_span.start_byte);
            raise->site_line = site.row + 1;
            raise->site_column = site.column + 1;
        }
        break;
    }
    case LSF_TYPE_NEGATION:
        resolve_walk(r, ((LambdaAstBinaryNode*)node)->right);
        resolve_diagnostics(r, node);
        resolve_type_negation(tp, (LambdaAstBinaryNode*)node);
        break;
    case LSF_ADDRESS_OF:
    case LSF_UNARY:
    case LSF_FORCE:
    case LSF_PROPAGATE:
        resolve_walk(r, ((AstUnaryNode*)node)->operand);
        resolve_diagnostics(r, node);
        if (form == LSF_ADDRESS_OF) resolve_address_of(tp, (AstUnaryNode*)node);
        else if (form == LSF_UNARY) resolve_unary(tp, (AstUnaryNode*)node);
        else if (form == LSF_FORCE) resolve_force(tp, (AstUnaryNode*)node);
        else {
            r->propagations_seen++;
            resolve_propagate(tp, (AstUnaryNode*)node);
        }
        break;
    case LSF_ARRAY:
        resolve_walk_chain(r, ((AstArrayNode*)node)->item);
        resolve_diagnostics(r, node);
        resolve_array(tp, (AstArrayNode*)node);
        break;
    case LSF_MAP:
        resolve_walk_chain(r, ((AstMapNode*)node)->item);
        resolve_diagnostics(r, node);
        resolve_map(tp, (AstMapNode*)node);
        break;
    case LSF_ELEMENT:
        resolve_walk(r, ((AstElementNode*)node)->tag_expr);
        resolve_walk_chain(r, ((AstElementNode*)node)->item);
        resolve_diagnostics(r, node);
        resolve_element(tp, (AstElementNode*)node);
        break;
    case LSF_KEY_ITEM: {
        AstNamedNode* item = (AstNamedNode*)node;
        resolve_walk(r, item->key);
        resolve_walk(r, item->as);
        resolve_diagnostics(r, node);
        item->type = item->as && item->as->type ? item->as->type : &TYPE_ANY;
        break;
    }
    case LSF_NAMED_ARG: {
        AstNamedNode* arg = (AstNamedNode*)node;
        resolve_walk(r, arg->as);
        resolve_diagnostics(r, node);
        arg->type = arg->as ? arg->as->type : &TYPE_ANY;
        break;
    }
    case LSF_DECOMPOSE:
        resolve_walk(r, (AstNode*)syntax_tail(node, sizeof(AstDecomposeNode))[0]);
        resolve_walk(r, ((AstDecomposeNode*)node)->as);
        resolve_diagnostics(r, node);
        resolve_decompose(tp, (AstDecomposeNode*)node);
        break;
    case LSF_DECLARATOR:
        resolve_walk(r, (AstNode*)syntax_tail(node, sizeof(LambdaAstDeclaratorNode))[0]);
        resolve_walk(r, ((LambdaAstDeclaratorNode*)node)->init);
        resolve_diagnostics(r, node);
        resolve_declarator(tp, (LambdaAstDeclaratorNode*)node);
        break;
    case LSF_PARAM:
        resolve_walk(r, (AstNode*)syntax_tail(node, sizeof(AstNamedNode))[0]);
        resolve_walk(r, ((AstNamedNode*)node)->as);
        resolve_diagnostics(r, node);
        resolve_param(tp, (AstNamedNode*)node);
        break;
    case LSF_FUNCTION: {
        AstFuncNode* fn = (AstFuncNode*)node;
        bool arrow = (lambda_ast_build_state(fn).syntax_aux & LSF_FN_ARROW) != 0;
        // an arrow head is parsed inside its parenthesized group
        if (arrow) resolver_group_begin(r);
        AstFuncNode* target = resolver_function_begin(r, fn);
        void** tail = syntax_tail(node, sizeof(AstFuncNode));
        resolve_walk_chain(r, (AstNode*)tail[LSF_FUNCTION_PARAMS]);
        resolve_walk(r, (AstNode*)tail[LSF_FUNCTION_RETURN]);
        resolve_walk(r, (AstNode*)tail[LSF_FUNCTION_ERROR]);
        // S11.4.1v5: self calls use the resolved contract before the body
        // infers its return; an open placeholder is not a validation failure.
        direct_publish_function_return(tp, (TypeFunc*)target->type,
            (AstNode*)tail[LSF_FUNCTION_RETURN], (AstNode*)tail[LSF_FUNCTION_ERROR],
            (lambda_ast_build_state(fn).syntax_aux & LSF_FN_RAISED) != 0);
        size_t returns_before = r->returns_seen;
        size_t raises_before = r->raises_seen;
        size_t propagations_before = r->propagations_seen;
        size_t writes_before = r->write_candidates_seen;
        resolve_walk(r, (AstNode*)tail[LSF_FUNCTION_BODY]);
        resolve_diagnostics(r, node);
        // An empty census proves the body needs no site scan. When sites
        // occur, the contract walk supplies their exact lexical membership.
        FunctionExitFacts exits;
        exits.returns.collected = r->returns_seen == returns_before;
        exits.may_raise = r->raises_seen != raises_before;
        exits.may_exit = !exits.returns.collected || exits.may_raise ||
            r->propagations_seen != propagations_before;
        exits.may_write_through = r->write_candidates_seen != writes_before;
        if (!r->failed) resolve_function(r, fn, target, &exits);
        resolver_function_end(r, &exits);
        if (arrow) resolver_group_end(r);
        return (AstNode*)target;
    }
    case LSF_IF: {
        AstIfNode* branch = (AstIfNode*)node;
        resolve_walk(r, branch->cond);
        resolve_branch(r, branch->then);
        resolve_branch(r, branch->otherwise);
        resolve_diagnostics(r, node);
        resolve_if(tp, branch);
        break;
    }
    case LSF_MATCH: {
        AstMatchNode* match = (AstMatchNode*)node;
        resolve_walk(r, match->scrutinee);
        resolve_walk_chain(r, (AstNode*)match->first_arm);
        resolve_diagnostics(r, node);
        resolve_match(tp, match);
        break;
    }
    case LSF_MATCH_ARM: {
        AstMatchArm* arm = (AstMatchArm*)node;
        // a pattern names types and values, never a field; a constrained
        // pattern's `that` body opens its own scope (LSF_CONSTRAINED)
        resolver_that_begin(r, false);
        resolve_walk(r, arm->pattern);
        resolver_that_end(r);
        resolver_branch_begin(r);
        // the arm body's current item is the matched value, and a bare field
        // name may leave that `~` implicit (S10.1.7v2, S11.2.1)
        resolver_that_begin(r, true);
        resolve_walk(r, arm->body);
        resolver_that_end(r);
        resolver_branch_end(r);
        resolve_diagnostics(r, node);
        break;
    }
    case LSF_FOR: {
        AstForNode* loop = (AstForNode*)node;
        resolver_loop_begin(r, loop);
        void** tail = syntax_tail(node, sizeof(AstForNode));
        LambdaSyntaxParts* parts = (LambdaSyntaxParts*)tail[LSF_FOR_PARTS];
        tail[LSF_FOR_PARTS] = NULL;
        for (uint32_t i = 0; parts && i < parts->count && !r->failed; i++) {
            resolve_for_part(r, loop, &parts->items[i]);
        }
        resolve_walk(r, (AstNode*)tail[LSF_FOR_BODY]);
        resolve_diagnostics(r, node);
        resolve_for(tp, loop);
        resolver_loop_end(r);
        break;
    }
    case LSF_WHILE: {
        AstLoopControlNode* loop = (AstLoopControlNode*)node;
        resolver_loop_begin(r, NULL);
        resolve_walk(r, loop->cond);
        resolve_walk(r, loop->body);
        resolve_diagnostics(r, node);
        if (!r->failed) resolve_while(tp, loop, r->loop_scopes[r->loop_scope_depth - 1]);
        resolver_loop_end(r);
        break;
    }
    case LSF_FOR_BINDING: {
        AstLoopNode* loop = (AstLoopNode*)node;
        resolve_walk(r, (AstNode*)syntax_tail(node, sizeof(AstLoopNode))[0]);
        resolve_walk(r, loop->as);
        resolve_walk(r, loop->on);
        resolve_diagnostics(r, node);
        resolve_loop(tp, loop);
        break;
    }
    case LSF_FOR_LET: {
        LambdaAstDeclaratorNode* let = (LambdaAstDeclaratorNode*)node;
        resolve_walk(r, let->init);
        resolve_diagnostics(r, node);
        let->type = let->init && let->init->type ? let->init->type : &TYPE_ANY;
        lambda_ast_register_name(tp, (AstNode*)let);
        break;
    }
    case LSF_ORDER_SPEC:
        resolve_walk(r, ((AstOrderSpec*)node)->expr);
        resolve_diagnostics(r, node);
        node->type = set_type_any(tp, ANY_STATEMENT);
        break;
    case LSF_GROUP_KEY: {
        AstGroupKey* key = (AstGroupKey*)node;
        resolve_walk(r, key->expr);
        resolve_diagnostics(r, node);
        if (!key->alias) key->alias = infer_group_key_alias(tp, key->expr);
        // FC9: only a trailing field access names itself; no generated names
        if (!key->alias) {
            record_semantic_error_span(tp, node->source_span, ERR_FOR_CLAUSE,
                "group key needs a name: write `as NAME` (only a trailing field access such as `x.region` names itself)");
        }
        break;
    }
    case LSF_GROUP_CLAUSE:
        resolve_walk_chain(r, (AstNode*)((AstGroupClause*)node)->keys);
        resolve_diagnostics(r, node);
        break;
    case LSF_BINARY: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        bool that = binary->op == OPERATOR_THAT;
        bool scoped = that || binary->op == OPERATOR_PIPE || binary->op == OPERATOR_FILTER;
        AstNode* pipe_target = ast_unwrap_primary(binary->right);
        bool bare_pipe_target = binary->op == OPERATOR_PIPE &&
            pipe_target && pipe_target->node_type == AST_NODE_IDENT;
        resolve_walk(r, binary->left);
        if (scoped) resolver_that_begin(r, that);
        if (bare_pipe_target) r->suppress_unresolved++;
        resolve_walk(r, binary->right);
        if (bare_pipe_target) r->suppress_unresolved--;
        if (scoped) resolver_that_end(r);
        resolve_diagnostics(r, node);
        resolve_binary(tp, binary);
        if (!r->failed && !tp->error_count &&
                (binary->op == OPERATOR_PIPE || binary->op == OPERATOR_FILTER))
            resolver_outline_shell_stage(r, binary);
        if (bare_pipe_target && pipe_target->node_type == AST_NODE_IDENT) {
            AstNode* resolved = ast_unwrap_primary(binary->right);
            AstNode* callee = resolved && resolved->node_type == AST_NODE_CALL_EXPR
                ? ast_unwrap_primary(((LambdaAstCallNode*)resolved)->function) : resolved;
            LambdaAstIdentNode* ident = (LambdaAstIdentNode*)pipe_target;
            // Pipe application selects an overloaded builtin only after its
            // receiver is known; diagnose the name only if it remains unbound.
            if (callee == pipe_target && !ident->entry &&
                    !is_sys_func_name(ident->name->chars, (int)ident->name->len))
                resolver_note_unresolved(r, ident, false);
        }
        break;
    }
    case LSF_MEMBER:
    case LSF_INDEX: {
        LambdaAstFieldNode* member = (LambdaAstFieldNode*)node;
        AstNode* object = member->object;
        if (form == LSF_MEMBER && object && lambda_ast_build_state(object).syntax_form == LSF_IDENT &&
                !(lambda_ast_build_state(object).syntax_flags & LSF_FLAG_ATTACHED)) {
            lambda_ast_build_state(object).syntax_form = LSF_NONE;
            resolve_name(r, (LambdaAstIdentNode*)object, member->field);
        } else {
            // Explicit groups still enter their lexical scope in resolve_walk.
            AstNode* bare = form == LSF_MEMBER ? ast_unwrap_primary(object) : NULL;
            String* name = bare && bare->node_type == AST_NODE_IDENT
                ? ((LambdaAstIdentNode*)bare)->name : NULL;
            bool module = name && !lookup_interned_name(tp, name) &&
                unbound_member_object_names_module(tp, name, member->field);
            if (module) {
                resolver_that_begin(r, false);
                r->suppress_unresolved++;
            }
            resolve_walk(r, object);
            if (module) {
                r->suppress_unresolved--;
                resolver_that_end(r);
            }
        }
        resolve_walk_chain(r, member->field);
        resolve_diagnostics(r, node);
        resolve_field(tp, member);
        break;
    }
    case LSF_QUERY:
        resolve_walk(r, ((AstQueryNode*)node)->object);
        resolve_walk(r, ((AstQueryNode*)node)->query);
        resolve_diagnostics(r, node);
        // S8.2.4: the result is a run -- an item, null, or a list -- so a
        // container type here would let the JIT unbox a lone match as an array
        node->type = set_type_any(tp, ANY_LIST);
        break;
    case LSF_HANDLER: {
        AstHandlerNode* handler = (AstHandlerNode*)node;
        resolve_walk(r, handler->operand);
        resolver_that_begin(r, false);
        resolve_walk(r, handler->filter);
        resolver_that_end(r);
        Type* saved_subject_type = tp->handler_subject_type;
        tp->handler_subject_type = handler->catches_falsy
            ? (handler->operand && handler->operand->type ? handler->operand->type : &TYPE_ANY)
            : &TYPE_ERROR;
        resolver_handler_begin(r);
        resolve_walk(r, handler->body);
        resolver_handler_end(r);
        tp->handler_subject_type = saved_subject_type;
        resolve_diagnostics(r, node);
        resolve_handler(tp, handler);
        break;
    }
    case LSF_CALL: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        // A bare callee names a function, never an implicit field of `~`: that
        // rule reads values only. Rewriting it made `len(~)` in a `that` body
        // call the absent field `~.len` (S10.1.5v3's `xs that len(~) > 2`).
        AstNode* callee = ast_unwrap_primary(call->function);
        bool in_that = tp->in_that_clause;
        bool bare_callee = callee && callee->node_type == AST_NODE_IDENT;
        bool bare_name_storage = bare_callee && callee == call->function &&
            lambda_ast_build_state(callee).syntax_form == LSF_IDENT && !(lambda_ast_build_state(callee).syntax_flags & LSF_FLAG_ATTACHED);
        if (bare_callee) {
            tp->in_that_clause = false;
            r->suppress_unresolved++;
        }
        if (bare_name_storage) {
            // A selected call row carries a result type. The standalone
            // callable type is only needed if arity resolution rejects it.
            lambda_ast_build_state(callee).syntax_form = LSF_NONE;
            resolve_name(r, (LambdaAstIdentNode*)callee, NULL, true);
        } else {
            resolve_walk(r, call->function);
        }
        if (bare_callee) r->suppress_unresolved--;
        tp->in_that_clause = in_that;
        resolve_walk_chain(r, call->argument);
        resolve_diagnostics(r, node);
        resolve_call(tp, call, bare_name_storage);
        if (bare_name_storage && node->node_type == AST_NODE_CALL_EXPR &&
                call->function == callee && callee->node_type == AST_NODE_SYS_FUNC &&
                !callee->type) {
            set_sys_func_value_type(tp, (AstSysFuncNode*)callee);
        }
        if (bare_callee && ast_unwrap_primary(call->function) == callee &&
                callee->node_type == AST_NODE_IDENT) {
            LambdaAstIdentNode* ident = (LambdaAstIdentNode*)callee;
            // A known builtin with the wrong arity already has its own error.
            if (!ident->entry && !is_sys_func_name(ident->name->chars, (int)ident->name->len))
                resolver_note_unresolved(r, ident, true);
        }
        break;
    }
    case LSF_CONSTRAINED: {
        AstConstrainedTypeNode* constrained = (AstConstrainedTypeNode*)node;
        resolve_walk(r, constrained->base);
        AstFuncNode* predicate = resolver_predicate_begin(r, constrained);
        // `T that cond` binds the candidate as the current item, in every
        // position: annotation, alias, field, match arm (S10.1.7v2)
        resolver_that_begin(r, true);
        resolve_walk(r, constrained->constraint);
        resolver_that_end(r);
        resolver_predicate_end(r, predicate, constrained->constraint);
        resolve_diagnostics(r, node);
        resolve_constrained(tp, constrained, predicate);
        break;
    }
    case LSF_IMPORT: {
        AstImportNode* import = (AstImportNode*)node;
        String* alias = import->alias;
        int previous_errors = tp->error_count;
        resolve_diagnostics(r, node);
        resolve_import(tp, import);
        if (alias && tp->error_count > previous_errors &&
                !arraylist_append(r->failed_import_names, alias))
            tp->build_allocation_failed = true;
        break;
    }
    case LSF_TYPE_STAM:
        resolve_walk_chain(r, ((AstLetNode*)node)->declare);
        resolve_diagnostics(r, node);
        node->type = node->node_type == AST_NODE_PUB_STAM
            ? set_type_any(tp, ANY_STATEMENT) : &LIT_NULL;
        break;
    case LSF_PATTERN_DEF: {
        void** tail = syntax_tail(node, sizeof(AstPatternDefNode));
        LambdaAstDeclaratorNode* pre_bound = (LambdaAstDeclaratorNode*)tail[LSF_PATTERN_PREBOUND];
        if (pre_bound) {
            lambda_ast_build_state(pre_bound).syntax_form = LSF_NONE;
            resolver_type_alias_begin(r, pre_bound);
        }
        resolve_walk(r, (AstNode*)tail[LSF_PATTERN_ISLAND]);
        resolve_diagnostics(r, node);
        resolve_pattern_def(tp, (AstPatternDefNode*)node);
        break;
    }
    case LSF_GRAMMAR:
        resolve_diagnostics(r, node);
        resolve_grammar(tp, (LambdaAstDeclaratorNode*)node);
        break;
    case LSF_TYPE_ALIAS: {
        LambdaAstDeclaratorNode* alias = (LambdaAstDeclaratorNode*)node;
        if (lambda_ast_build_state(alias).syntax_flags & LSF_ALIAS_PREBOUND) resolver_type_alias_begin(r, alias);
        AstNode* body = (AstNode*)syntax_tail(node, sizeof(LambdaAstDeclaratorNode))[LSF_ALIAS_TYPE];
        resolve_walk(r, body);
        resolve_diagnostics(r, node);
        int target = body ? resolver_prebound_index(r, body->type) : -1;
        resolve_type_alias(tp, alias,
            target >= 0 && r->prebound_aliases->data[target] != alias,
            body && resolver_is_pending_alias(r, body->type));
        break;
    }
    case LSF_OBJECT_TYPE: {
        // nested declarations own a fresh assembly cursor; the enclosing
        // method/type resumes its original fields and method tail (D8.2.4).
        LambdaObjectResolutionState outer = r->object;
        r->object = {};
        AstObjectTypeNode* object = (AstObjectTypeNode*)node;
        void** tail = syntax_tail(node, sizeof(AstObjectTypeNode));
        resolver_object_begin(r, object, source_span_text(tp,
            syntax_tail_span(&tail[LSF_OBJECT_BASE])));
        resolve_walk(r, (AstNode*)tail[LSF_OBJECT_LAYOUT]);
        LambdaSyntaxParts* parts = (LambdaSyntaxParts*)tail[LSF_OBJECT_PARTS];
        tail[LSF_OBJECT_PARTS] = NULL;
        for (uint32_t i = 0; parts && i < parts->count && !r->failed; i++) {
            LambdaSyntaxPart* part = &parts->items[i];
            if (part->kind != OBJECT_PART_CONSTRAINT) {
                // a field, content type or method publishes itself
                resolve_walk(r, part->node);
                continue;
            }
            // constraint bodies read bare names as fields of the value
            resolver_that_begin(r, true);
            resolve_walk(r, part->node);
            resolver_that_end(r);
            resolve_object_constraint(r, part->node);
        }
        resolve_diagnostics(r, node);
        resolver_object_end(r);
        r->object = outer;
        break;
    }
    case LSF_OBJECT_FIELD: {
        resolve_walk(r, ((AstNamedNode*)node)->as);
        void** tail = syntax_tail(node, sizeof(AstNamedNode));
        resolve_walk(r, (AstNode*)tail[LSF_OBJECT_FIELD_LAYOUT]);
        resolve_walk(r, (AstNode*)tail[LSF_OBJECT_FIELD_DEFAULT]);
        resolve_diagnostics(r, node);
        resolve_object_field(r, (AstNamedNode*)node);
        break;
    }
    case LSF_OBJECT_CONTENT:
        resolve_walk(r, ((AstListNode*)node)->item);
        resolve_diagnostics(r, node);
        resolve_object_content(r, (AstListNode*)node);
        break;
    case LSF_PUB_STAM:
        resolve_walk_chain(r, ((AstLetNode*)node)->declare);
        resolve_diagnostics(r, node);
        node->type = set_type_any(tp, ANY_STATEMENT);
        break;
    case LSF_VAR_STAM:
        resolve_walk_chain(r, ((AstLetNode*)node)->declare);
        resolve_diagnostics(r, node);
        resolve_var_stam(tp, (AstLetNode*)node);
        break;
    case LSF_LET_STAM:
        resolve_walk_chain(r, ((AstLetNode*)node)->declare);
        resolve_diagnostics(r, node);
        resolve_let_stam(tp, (AstLetNode*)node);
        break;
    case LSF_ASSIGN:
        // S10.1.7v2 grants a bare name an implicit field READ; a write target
        // stays an ordinary name, or `x = 1` in a match arm would store into
        // the matched value instead of reporting that `x` has no binding
        resolver_that_begin(r, false);
        resolve_walk(r, ((LambdaAstAssignNode*)node)->left);
        resolver_that_end(r);
        resolve_walk(r, ((LambdaAstAssignNode*)node)->right);
        resolve_diagnostics(r, node);
        resolve_assignment(tp, (LambdaAstAssignNode*)node);
        if (node->node_type == AST_NODE_INDEX_ASSIGN_STAM ||
                node->node_type == AST_NODE_MEMBER_ASSIGN_STAM) r->write_candidates_seen++;
        break;
    case LSF_RETURN:
        r->returns_seen++;
        resolve_walk(r, ((AstReturnNode*)node)->value);
        resolve_diagnostics(r, node);
        resolve_control_statement(r, node);
        break;
    case LSF_BREAK:
        resolve_diagnostics(r, node);
        resolve_control_statement(r, node);
        break;
    case LSF_CRUD:
        // a `put`/`del` target is a write place, never an implicit read
        resolver_that_begin(r, false);
        resolve_walk(r, ((AstCrudNode*)node)->object);
        resolver_that_end(r);
        resolve_walk(r, ((AstCrudNode*)node)->value);
        resolve_diagnostics(r, node);
        resolve_crud(tp, (AstCrudNode*)node);
        break;
    case LSF_CRUD_MARK:
        resolve_walk_chain(r, ((AstCrudNode*)node)->value);
        resolve_diagnostics(r, node);
        break;
    case LSF_OPEN: {
        AstOpenNode* open = (AstOpenNode*)node;
        resolve_walk(r, open->target);
        resolver_open_begin(r, (LambdaAstDeclaratorNode*)open->alias_decl);
        resolve_walk(r, open->body);
        resolver_open_end(r);
        resolve_diagnostics(r, node);
        open->type = &TYPE_NULL;
        break;
    }
    case LSF_CONTENT: {
        AstListNode* content = (AstListNode*)node;
        // The script result contains the block value. Its local bindings
        // belong to the block's own functional scope.
        NameScope* generative_scope =
            (lambda_ast_build_state(node).syntax_flags & (LSF_CONTENT_GENERATIVE | LSF_CONTENT_GENERATIVE_VIEW))
            ? lambda_ast_enter_scope(tp, false) : NULL;
        for (AstNode** link = &content->item; *link && !r->failed;
                link = &(*link)->next) {
            AstNode* item = *link;
            AstNode* resolved = resolve_walk(r, item);
            if (resolved != item) {
                // a REPL redefinition completes the earlier input's node
                resolved->next = item->next;
                *link = resolved;
            }
        }
        resolve_diagnostics(r, node);
        resolve_content(r, content);
        if (generative_scope) {
            content->vars = generative_scope;
            lambda_ast_leave_scope(tp, generative_scope);
        }
        break;
    }
    case LSF_VIEW: {
        AstViewNode* view = (AstViewNode*)node;
        void** tail = syntax_tail(node, sizeof(AstViewNode));
        resolve_walk(r, view->pattern);
        resolver_view_begin(r, view);
        resolve_walk_chain(r, (AstNode*)view->param);
        resolve_walk(r, (AstNode*)tail[LSF_VIEW_RETURN]);
        resolve_walk(r, (AstNode*)tail[LSF_VIEW_ERROR]);
        Type* returned = direct_function_contract((AstNode*)tail[LSF_VIEW_RETURN]);
        Type* error = direct_function_contract((AstNode*)tail[LSF_VIEW_ERROR]);
        bool raised = (lambda_ast_build_state(view).syntax_aux & LSF_FN_RAISED) != 0;
        Type* outcome = returned ? returned : &TYPE_ANY_NO_ERROR;
        if (raised) outcome = lambda_type_union_normalized(tp->pool, outcome,
            error ? error : &TYPE_ERROR);
        view->signature = (TypeFunc*)alloc_type(tp->pool, LMD_TYPE_FUNC, sizeof(TypeFunc));
        set_fn_return_contract(tp, view->signature, outcome, returned != NULL);
        for (AstStateEntry* state = view->state; state && !r->failed;
                state = state->next_state) {
            resolve_walk(r, (AstNode*)state);
        }
        resolve_walk(r, view->body);
        view->signature->inferred_return = view->body && view->body->type
            ? view->body->type : &TYPE_NULL;
        for (AstEventHandler* handler = view->handler; handler && !r->failed;
                handler = handler->next_handler) {
            resolve_walk(r, (AstNode*)handler);
        }
        resolve_diagnostics(r, node);
        resolver_view_end(r);
        break;
    }
    case LSF_VIEW_STATE:
        resolve_walk(r, ((AstStateEntry*)node)->value);
        resolve_diagnostics(r, node);
        resolve_view_state(tp, (AstStateEntry*)node);
        break;
    case LSF_EVENT_HANDLER: {
        AstEventHandler* handler = (AstEventHandler*)node;
        if (!r->view_depth || r->event_handler_depth >= 64) {
            resolver_fail(r, "event handler outside its view");
            break;
        }
        handler->type = set_type_any(tp, ANY_STATEMENT);
        handler->vars = lambda_ast_enter_scope_with_parent(tp,
            r->view_nodes[r->view_depth - 1]->vars, true);
        r->event_handlers[r->event_handler_depth++] = handler;
        resolve_walk_chain(r, (AstNode*)handler->param);
        resolve_walk(r, handler->body);
        resolve_diagnostics(r, node);
        r->event_handler_depth--;
        lambda_ast_leave_scope(tp, handler->vars);
        break;
    }
    case LSF_SCRIPT:
        resolve_walk(r, ((AstScript*)node)->child);
        resolve_diagnostics(r, node);
        resolve_script(r, (AstScript*)node);
        break;
    default:
        log_error("direct resolver: unknown syntax form %d", (int)form);
        r->failed = true;
        break;
    }
    return node;
}

static AstNode* resolve_walk(LambdaResolver* r, AstNode* node) {
    if (!node || r->failed) return node;
    uint8_t form = lambda_ast_build_state(node).syntax_form;
    bool attached = (lambda_ast_build_state(node).syntax_flags & LSF_FLAG_ATTACHED) != 0;
    if (form == LSF_NONE && !attached) return node;
    if (attached) resolve_attachments(r, node, LSA_BEFORE);
    AstNode* result = node;
    if (lambda_syntax_form_is_type_pattern(form) || form == LSF_BINDER) {
        // a binder's base can be a main-grammar node; every other operand of
        // a type pattern is a pattern node the pattern resolver reaches
        if (form == LSF_BINDER) resolve_walk(r, ((AstNamedNode*)node)->as);
        resolve_diagnostics(r, node);
        resolve_type_pattern(r->tp, node);
    } else if (form != LSF_NONE) {
        lambda_ast_build_state(node).syntax_form = LSF_NONE;
        result = resolve_form(r, node, form);
    } else {
        resolve_diagnostics(r, node);
    }
    if (attached) {
        resolve_attachments(r, node, LSA_AFTER);
        lambda_ast_build_state(node).syntax_flags &= (uint8_t)~LSF_FLAG_ATTACHED;
    }
    return result;
}

// A return slot can resolve before its function scope only when every name
// belongs to the module's type graph, independently of parameters and binders.
static bool resolver_return_is_closed(LambdaResolver* r, AstFuncNode* fn,
        AstNode* node) {
    if (!node) return true;
    switch (lambda_ast_build_state(node).syntax_form) {
    case LSF_NONE: return node->type != NULL;
    case LSF_TP_BASE:
    case LSF_TP_ANY: return true;
    case LSF_TP_NAME: {
        String* name = ((LambdaAstIdentNode*)node)->name;
        void** tail = syntax_tail((AstNode*)fn, sizeof(AstFuncNode));
        for (AstNamedNode* param = (AstNamedNode*)tail[LSF_FUNCTION_PARAMS]; param;
                param = (AstNamedNode*)param->next) {
            AstNode* annotation = (AstNode*)syntax_tail((AstNode*)param,
                sizeof(AstNamedNode))[0];
            if (same_name_string(param->name, name) ||
                    (annotation && source_span_has_word(r->tp, annotation->source_span, "as")))
                return false;
        }
        NameEntry* entry = lookup_interned_name(r->tp, name);
        AstNode* definition = entry ? entry->node : NULL;
        if (!definition || definition->node_type != AST_NODE_VARIABLE_DECLARATOR ||
                !((LambdaAstDeclaratorNode*)definition)->is_type_definition) return false;
        // The existing alias resolver leaves value-dependent `that` bodies
        // pending until their declaration's source-order environment exists.
        lambda_ast_resolve_type_early(r->tp, definition);
        return ((LambdaAstDeclaratorNode*)definition)->init != NULL;
    }
    case LSF_TP_BINARY:
    case LSF_TP_REGISTERED_BINARY: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        return resolver_return_is_closed(r, fn, binary->left) &&
            resolver_return_is_closed(r, fn, binary->right);
    }
    case LSF_TP_OCCURRENCE:
        return resolver_return_is_closed(r, fn, ((AstUnaryNode*)node)->operand);
    default: return false;
    }
}

// Top-level `fn`/`pn` declarations bind before any body resolves, so a
// declaration cannot be mistaken for a same-spelled system function (for
// example `gamma`) by an earlier body. Top-level type aliases and object types
// bind here too, so a type may name a later type or one that names it back
// (S11.4.12); their bodies still resolve in source order, where their `that`
// predicates read the values declared before them.
static void resolver_predeclare(LambdaResolver* r) {
    Transpiler* tp = r->tp;
    ArrayList* list = r->unit->predeclared;
    for (int i = 0; i < list->length; i++) {
        AstNode* node = (AstNode*)list->data[i];
        if (node->node_type == AST_NODE_VARIABLE_DECLARATOR) {
            LambdaAstDeclaratorNode* alias = (LambdaAstDeclaratorNode*)node;
            if (!lookup_declaration_in_current_scope(tp, alias->name, node)) {
                resolver_type_alias_begin(r, alias);
                lambda_ast_build_state(alias).syntax_flags |= LSF_ALIAS_PREDECLARED;
            }
            continue;
        }
        if (node->node_type == AST_NODE_OBJECT_TYPE) {
            AstObjectTypeNode* object = (AstObjectTypeNode*)node;
            if (!lookup_declaration_in_current_scope(tp, object->name, node)) {
                resolver_object_declare(tp, object);
            }
            continue;
        }
        AstFuncNode* fn = (AstFuncNode*)node;
        uint16_t facts = lambda_ast_build_state(fn).syntax_aux;
        NameEntry* existing = lookup_declaration_in_current_scope(tp, fn->name,
            (AstNode*)fn);
        if (!existing) {
            init_function_placeholder(tp, fn);
            ((TypeFunc*)fn->type)->is_public = (facts & LSF_FN_PUBLIC) != 0;
            ((TypeFunc*)fn->type)->is_colour_poly = (facts & LSF_FN_COLOUR_POLY) != 0;
            lambda_ast_register_name(tp, (AstNode*)fn);
        } else if (existing->node->node_type == AST_NODE_FUNC ||
                existing->node->node_type == AST_NODE_PROC) {
            ((TypeFunc*)existing->node->type)->is_public = (facts & LSF_FN_PUBLIC) != 0;
        }
    }
    for (int i = 0; i < list->length; i++) {
        AstNode* node = (AstNode*)list->data[i];
        if (node->node_type != AST_NODE_FUNC && node->node_type != AST_NODE_PROC) continue;
        AstFuncNode* fn = (AstFuncNode*)node;
        if (!fn->type) continue;
        void** tail = syntax_tail(node, sizeof(AstFuncNode));
        AstNode* returned = (AstNode*)tail[LSF_FUNCTION_RETURN];
        AstNode* error = (AstNode*)tail[LSF_FUNCTION_ERROR];
        if (!returned || !resolver_return_is_closed(r, fn, returned) ||
                !resolver_return_is_closed(r, fn, error)) continue;
        // S11.4.1v5: mutual calls see closed declared results as well. Parameter
        // defaults and dependent slots keep their ordinary declaration scope.
        resolve_walk(r, returned);
        resolve_walk(r, error);
        direct_publish_function_return(tp, (TypeFunc*)fn->type, returned, error,
            (lambda_ast_build_state(fn).syntax_aux & LSF_FN_RAISED) != 0);
    }
}

typedef struct TypeCycleWalk {
    LambdaResolver* r;
    uint8_t* state;  // per alias: 0 unvisited, 1 on the current path, 2 done
    bool found;
} TypeCycleWalk;

static void resolver_type_cycle_visit(TypeCycleWalk* walk, int index);

// S11.4.12: the aliases a type reaches without passing a structural position.
// A map field, an element attribute or content slot, an array item and a
// `that` body each consume one level of the value, so the walk stops there;
// unions, intersections, exclusions, occurrences and function signatures do
// not. An alias reached again on the current path closes an unguarded cycle.
static void resolver_type_cycle_walk(TypeCycleWalk* walk, Type* type, int depth) {
    if (!type || depth > 256 || type_is_global_meta_type(type)) return;
    int target = resolver_prebound_index(walk->r, type);
    // a reference that unwrapped the wrapper while its alias was resolving
    // (a function type's return does) holds the placeholder record; it stands
    // for the alias once the wrapper carries another type. A map alias adopts
    // its placeholder in place, which is then that map, a structural stop.
    for (int i = 0; target < 0 && i < walk->r->prebound_placeholders->length; i++) {
        if (walk->r->prebound_placeholders->data[i] == type &&
                ((TypeType*)walk->r->prebound_types->data[i])->type != type) target = i;
    }
    if (target >= 0) {
        if (walk->state[target] == 0) {
            resolver_type_cycle_visit(walk, target);
        } else if (walk->state[target] == 1) {
            LambdaAstDeclaratorNode* alias =
                (LambdaAstDeclaratorNode*)walk->r->prebound_aliases->data[target];
            record_semantic_error_span(walk->r->tp, alias->source_span, ERR_TYPE_CYCLE,
                "type '%.*s' refers to itself through no structural position: "
                "recursion must pass through a field, an attribute, element "
                "content, an array item or a `that` predicate",
                (int)alias->name->len, alias->name->chars);
            walk->found = true;
        }
        return;
    }
    if (type->type_id == LMD_TYPE_FUNC) {
        TypeFunc* fn = (TypeFunc*)type;
        for (TypeParam* param = fn->param; param; param = param->next) {
            resolver_type_cycle_walk(walk, param->contract_type ? param->contract_type
                : param->full_type, depth + 1);
        }
        resolver_type_cycle_walk(walk, fn->return_contract ? fn->return_contract
            : fn->returned, depth + 1);
        return;
    }
    if (type->type_id != LMD_TYPE_TYPE) return;
    switch (type->kind) {
    case TYPE_KIND_SIMPLE:
        resolver_type_cycle_walk(walk, ((TypeType*)type)->type, depth + 1);
        break;
    case TYPE_KIND_BINARY:
        resolver_type_cycle_walk(walk, ((TypeBinary*)type)->left, depth + 1);
        resolver_type_cycle_walk(walk, ((TypeBinary*)type)->right, depth + 1);
        break;
    case TYPE_KIND_UNARY:
        // `T[]` is an array item; `T?`, `T*`, `T+`, `T{n}` and `!T` are not
        if (((TypeUnary*)type)->op != OPERATOR_ARRAY) {
            resolver_type_cycle_walk(walk, ((TypeUnary*)type)->operand, depth + 1);
        }
        break;
    case TYPE_KIND_CONSTRAINED:
        resolver_type_cycle_walk(walk, ((TypeConstrained*)type)->base, depth + 1);
        break;
    default:
        break;
    }
}

static void resolver_type_cycle_visit(TypeCycleWalk* walk, int index) {
    LambdaAstDeclaratorNode* alias = (LambdaAstDeclaratorNode*)walk->r->prebound_aliases->data[index];
    walk->state[index] = 1;
    resolver_type_cycle_walk(walk, alias->init ? alias->init->type : NULL, 0);
    walk->state[index] = 2;
}

// The completed type alias `index` stands for, past any chain of aliases that
// are exactly another alias.
static Type* resolver_alias_payload(LambdaResolver* r, int index, int depth) {
    LambdaAstDeclaratorNode* alias = (LambdaAstDeclaratorNode*)r->prebound_aliases->data[index];
    TypeType* pre_type = (TypeType*)r->prebound_types->data[index];
    Type* definition = alias->init ? alias->init->type : NULL;
    int target = resolver_prebound_index(r, definition);
    if (target >= 0 && target != index && depth < 64) {
        return resolver_alias_payload(r, target, depth + 1);
    }
    return alias->type == (Type*)pre_type ? pre_type->type
        : alias_wrapper_payload(alias->type);
}

// S11.4.12, once every declaration has resolved: reject unguarded cycles,
// publish each early-referenced alias's completed type through the wrapper
// those references hold, and refresh layouts built against a placeholder.
static void resolver_complete_types(LambdaResolver* r) {
    ArrayList* aliases = r->prebound_aliases;
    if (!aliases || !aliases->length) return;
    Transpiler* tp = r->tp;
    uint8_t* state = (uint8_t*)pool_calloc(tp->pool, (size_t)aliases->length);
    TypeCycleWalk walk = {r, state, false};
    for (int i = 0; i < aliases->length; i++) {
        if (!state[i]) resolver_type_cycle_visit(&walk, i);
    }
    // a cyclic chain has no payload to publish, and the module fails anyway
    if (walk.found) return;
    for (int i = 0; i < aliases->length; i++) {
        LambdaAstDeclaratorNode* alias = (LambdaAstDeclaratorNode*)aliases->data[i];
        // a pattern definition publishes itself as it completes
        if (!alias->init || !(lambda_ast_build_state(alias).syntax_flags & LSF_ALIAS_EARLY_REFERENCE)) continue;
        TypeType* pre_type = (TypeType*)r->prebound_types->data[i];
        Type* payload = resolver_alias_payload(r, i, 0);
        if (payload && payload != (Type*)pre_type) pre_type->type = payload;
    }
    ArrayList* visited = arraylist_new(16);
    for (int i = 0; visited && i < aliases->length; i++) {
        LambdaAstDeclaratorNode* alias = (LambdaAstDeclaratorNode*)aliases->data[i];
        if (alias->init) direct_refresh_recursive_type_layout(alias->type, visited);
    }
    if (visited) arraylist_free(visited);
}

// ============================================================================
// Direct front end, entry points
// ============================================================================

static bool lambda_rd_prepare_transpiler(Transpiler* tp, const char* source) {
    tp->build_allocation_failed = false;
    tp->source = source;
    if (!tp->pool) {
        Input* input = Input::create(mem_pool_create(NULL, MEM_ROLE_AST, "direct-parser.pool"), nullptr);
        if (!input) return false;
        tp->pool = input->pool;
        tp->arena = input->arena;
        tp->name_pool = input->name_pool;
        tp->type_list = input->type_list;
        tp->url = input->url;
        tp->path = input->path;
        tp->root = input->root;
        // The transpiler — the Script it becomes — takes the registries over
        // and releases them itself; left on the Input too, the pool's release
        // of the Input (D5.2.5) freed them a second time. The Input keeps its
        // context and arena, which go with the pool.
        input->name_pool = nullptr;
        input->type_list = nullptr;
    }
    return true;
}

void lambda_rd_destroy_syntax(LambdaSyntaxUnit* unit) {
    if (!unit) return;
    if (unit->predeclared) arraylist_free(unit->predeclared);
    if (unit->attachments) arraylist_free(unit->attachments);
    mem_arena_destroy(unit->scratch);
    mem_free(unit);
}

LambdaParseStatus lambda_rd_parse_syntax(Transpiler* tp, const char* source,
        size_t length, LambdaSyntaxUnit** unit_out, LambdaParseError* error) {
    if (unit_out) *unit_out = NULL;
    if (!tp || !source || !lambda_rd_prepare_transpiler(tp, source)) {
        return LAMBDA_PARSE_ERROR;
    }
    LambdaSyntaxUnit* unit = (LambdaSyntaxUnit*)mem_calloc(1,
        sizeof(LambdaSyntaxUnit), MEM_CAT_TEMP);
    if (!unit) return LAMBDA_PARSE_ERROR;
    unit->source_length = length;
    unit->predeclared = arraylist_new(8);
    unit->attachments = arraylist_new(8);
    LambdaSyntaxSink sink = {};
    sink.tp = tp;
    sink.unit = unit;
    LambdaParseSink parse_sink = {syntax_sink_reduce};
    LambdaParseStatus status = unit->predeclared && unit->attachments
        ? lambda_rd_parse_source(source, length, &parse_sink, &sink, NULL, error)
        : LAMBDA_PARSE_ERROR;
    hashmap_free(sink.append_tails);
    // a syntax error leaves the nodes built so far in the pool, unpublished
    if (status != LAMBDA_PARSE_OK || sink.failed || !unit->root ||
            tp->build_allocation_failed) {
        if (status == LAMBDA_PARSE_OK) {
            log_error("direct syntax failure at=%u message=%s",
                error ? error->span.start_byte : 0,
                error && error->message ? error->message : "<none>");
            if (error && !error->message) error->message = "direct AST reduction failed";
        }
        lambda_rd_destroy_syntax(unit);
        return status == LAMBDA_PARSE_OK ? LAMBDA_PARSE_ERROR : status;
    }
    if (unit_out) *unit_out = unit;
    else lambda_rd_destroy_syntax(unit);
    return LAMBDA_PARSE_OK;
}

LambdaParseStatus lambda_rd_resolve_syntax(Transpiler* tp,
        LambdaSyntaxUnit* unit, AstScript** root_out, LambdaParseError* error) {
    if (root_out) *root_out = NULL;
    if (!tp || !unit || !unit->root) return LAMBDA_PARSE_ERROR;
    if (!tp->const_list) tp->const_list = arraylist_new(16);
    if (!tp->current_scope) {
        tp->current_scope = (NameScope*)pool_calloc(tp->pool, sizeof(NameScope));
    }
    LambdaResolver resolver = {};
    resolver.tp = tp;
    resolver.unit = unit;
    resolver.prebound_aliases = arraylist_new(8);
    resolver.prebound_types = arraylist_new(8);
    resolver.prebound_placeholders = arraylist_new(8);
    resolver.unresolved_names = arraylist_new(8);
    resolver.failed_import_names = arraylist_new(4);
    if (!resolver.unresolved_names || !resolver.failed_import_names)
        tp->build_allocation_failed = true;
    resolver.module_scope = tp->current_scope;
    // REPL fragments can inherit aliases from earlier entries.
    if (resolver.module_scope->first || resolver.module_scope->parent)
        resolver.qualified_import_prefixes = UINT64_MAX;
    LambdaResolver* outer_resolver = active_resolver;
    active_resolver = &resolver;
    resolver_predeclare(&resolver);
    resolve_walk(&resolver, (AstNode*)unit->root);
    if (!resolver.failed) resolver_complete_types(&resolver);
    if (!resolver.failed) resolver_reject_unresolved(&resolver);
    active_resolver = outer_resolver;
    if (resolver.prebound_aliases) arraylist_free(resolver.prebound_aliases);
    if (resolver.prebound_types) arraylist_free(resolver.prebound_types);
    if (resolver.prebound_placeholders) arraylist_free(resolver.prebound_placeholders);
    if (resolver.unresolved_names) arraylist_free(resolver.unresolved_names);
    if (resolver.failed_import_names) arraylist_free(resolver.failed_import_names);
    if (tp->build_allocation_failed) resolver.failed = true;
    if (resolver.failed || !resolver.root) {
        log_error("direct AST resolve failure at=%u message=%s",
            error ? error->span.start_byte : 0,
            error && error->message ? error->message : "<none>");
        if (error && !error->message) error->message = "direct AST reduction failed";
        return LAMBDA_PARSE_ERROR;
    }
    if (root_out) *root_out = resolver.root;
    return LAMBDA_PARSE_OK;
}

LambdaParseStatus lambda_rd_reduce_ast(Transpiler* tp, const char* source,
        size_t length, AstScript** root_out, LambdaParseError* error) {
    LambdaSyntaxUnit* unit = NULL;
    LambdaParseStatus status = lambda_rd_parse_syntax(tp, source, length, &unit, error);
    if (status == LAMBDA_PARSE_OK) {
        status = lambda_rd_resolve_syntax(tp, unit, root_out, error);
    }
    lambda_rd_destroy_syntax(unit);
    return status;
}
