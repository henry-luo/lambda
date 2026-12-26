#pragma once

#include "js_ast.hpp"
#include "parser/js_parser.h"
#include "../runtime/transpiler.hpp"
#include "lambda/input/input-script-cache.h"
#include "lib/strbuf.h"

#ifdef __cplusplus
extern "C" {
#endif

// Forward declarations
typedef struct JsScript JsScript;
typedef struct JsTranspiler JsTranspiler;
typedef NameScope JsScope;
struct hashmap;

// Named compiler-stage timings are retained by the transient builder only.
// They make the JS pipeline observable at the same pass granularity as Lambda.
typedef struct JsCompilerPassTiming {
    uint64_t parse_build_us;
    uint64_t bind_us;
    uint64_t validate_us;
    uint64_t index_us;
    uint64_t collect_us;
    uint64_t captures_us;
    uint64_t env_layout_us;
    uint64_t infer_us;
    uint64_t forward_declare_us;
    uint64_t mir_lower_us;
    uint64_t finalize_us;
    uint64_t prelink_us;
    uint64_t link_us;
    bool enabled;
} JsCompilerPassTiming;

// Import/export plans retain only AST/name-pool data. The actual namespace
// Items stay rooted by the single runtime module registry.
typedef enum JsInterpModuleBindingKind {
    JS_INTERP_MODULE_BINDING_IMPORT,
    JS_INTERP_MODULE_BINDING_EXPORT,
} JsInterpModuleBindingKind;

typedef struct JsInterpModuleBinding {
    String* local_name;
    String* source;
    String* export_name;
    // Direct scope attaches the local binding after parsing. The AST tier
    // uses import bindings before ordinary environment lookup and export
    // bindings to publish only writes to their declared local cell.
    NameEntry* entry;
    JsInterpModuleBindingKind kind;
    // `export * as ns from source` exposes source's namespace object itself,
    // rather than one of its named live bindings.
    bool namespace_binding;
    // Star entries are synthesized only after the target namespace has been
    // linked. This distinguishes them from explicit named re-exports.
    bool star_export;
    struct JsInterpModuleBinding* next;
} JsInterpModuleBinding;

// JavaScript variable declaration types
typedef enum JsVarKind {
    JS_VAR_VAR,     // var - function scoped
    JS_VAR_LET,     // let - block scoped
    JS_VAR_CONST    // const - block scoped, immutable
} JsVarKind;

// JavaScript scope types
typedef enum JsScopeType {
    JS_SCOPE_GLOBAL,
    JS_SCOPE_FUNCTION,
    JS_SCOPE_BLOCK,
    JS_SCOPE_MODULE
} JsScopeType;

// JsScript retains the JavaScript-specific semantic facts over the common
// Script owner. The base owns source, Input allocation, profile, AST/index,
// module identity, interpreter plan/slab, imports, debug state, and MIR
// artifacts; do not mirror those fields here.
struct JsScript : Script {
    // realm-owned operations; retained adapters never put these in the shared AST image.
    const struct JsInterpHostOps* runtime_ops;
    size_t source_length;           // source byte count; adopted Script owns source bytes
    // Dense parse-image slots for string and BigInt literals. Their GC values
    // live in the receiving realm, never in this cacheable AST owner.
    uint32_t runtime_literal_count;
    JsScope* global_scope;          // JS global/module lexical scope root
    bool strict_mode;               // JS script/function strictness default
    // Cache identity records parse policy, not mutable execution mode.
    bool ast_cache_requested_strict;
    bool ast_cache_typescript_profile;
    // Eval code uses configurable global var bindings and inherits any
    // pre-existing global property during declaration instantiation.
    bool is_eval_script;
    // Direct eval code (JSI35). A MIR caller projects its bindings through the
    // EvalContext bridge; an interpreted caller links its live environments.
    bool is_direct_eval;
    // dynamic classic scripts retain global lexicals but never promote their bodies to MIR.
    bool dynamic_source;
    // The Script of the interpreted frame whose environments this direct eval
    // execution links to (D8.4.3); null for every other execution.
    JsScript* eval_caller_script;
    // Module top levels use a private module slab. CJS remains non-strict,
    // while ES modules set both this bit and strict_mode.
    bool is_module;
    bool is_es_module;
    // A Test262 source admitted by the runner's conservative native-harness
    // gate receives realm-local native assert helpers before evaluation.
    bool test262_native_harness;
    // The AST Test262 source can link this exhaustive helper directly while
    // retaining its ordinary writable global binding for test code.
    bool test262_native_build_string;
    // ES declaration instantiation happens before recursive dependency
    // evaluation so circular imports observe hoisted function exports.
    bool es_module_scope_initialized;
    bool strict_js;                 // true = reject TS syntax (pure JS mode)
    struct hashmap* type_registry; // TS name → Type* facts for this JS/TS unit
    JsInterpModuleBinding* interp_imports;
    JsInterpModuleBinding* interp_exports;
    // A common AST template never receives execution-local synthetic nodes or
    // callable facts. Reused instances retain those in this overlay.
    Pool* ast_overlay_pool;
    NamePool* ast_overlay_name_pool;
    bool ast_index_overlay;
    HashMap* ast_callables;
    HashMap* field_initializers;
    // dynamic code keeps its creator origin separately from its display reference.
    const char* dynamic_import_origin;
};

// pending Annex B reads live only during binding. the tracked builder owns
// both arrays so a compiler abort can release them without a stack walk.
struct JsDirectScopeFixups {
    struct JsDeferredRead* reads;
    size_t read_count, read_capacity;
    NameEntry** companions;
    size_t companion_count, companion_capacity;
};

// JsTranspiler is an ephemeral builder extending the retained JsScript prefix.
// Its tail contains only parser, diagnostics, and current-build state; adoption
// moves the prefix into a runtime-owned JsScript before destroying this tail.
struct JsTranspiler : JsScript {
    // Current-build state
    // ANY-census [Type_Infer TI3]: per-reason counts of expressions whose
    // static type fell back to `any`. Diagnostic only — shares the Lambda
    // reason catalog so both lanes report against one vocabulary.
    int any_census[ANY_REASON_COUNT];
    CompilerPassManager pass_manager;
    JsCompilerPassTiming pass_timing;

    // Error handling
    bool defer_diagnostics;          // discovery and workers retain errors for their owner
    bool has_errors;                // Error flag
    int binding_error_count;        // direct-scope diagnostics before validation
    StrBuf* error_buf;              // Error messages
    bool parse_error_valid;
    int64_t parse_error_row;
    int64_t parse_error_col;
    char parse_error_message[128];
    
    // Runtime integration
    Runtime* runtime;               // builder's borrowed runtime

    JsDirectScopeFixups direct_fixups;
    // parse-only storage stays with the tracked builder during compiler recovery.
    struct JsCParseValue* reduction_values;
    size_t reduction_peak_bytes;

};

// Scope management functions
JsScope* js_scope_create(JsTranspiler* tp, JsScopeType scope_type, JsScope* parent);
void js_release_binding_scratch(JsTranspiler* tp);
NameEntry* js_scope_lookup(JsTranspiler* tp, String* name);
NameEntry* js_scope_define(JsTranspiler* tp, String* name, JsAstNode* node, JsVarKind kind);
// Define in an already-selected scope. Annex B companions use the enclosing
// var scope rather than a simple catch parameter's legacy var target.
NameEntry* js_scope_define_in_scope(JsTranspiler* tp, JsScope* scope,
    String* name, JsAstNode* node, JsVarKind kind);
void js_record_interp_import(JsTranspiler* tp, String* local, String* source,
    String* export_name, bool namespace_import);
void js_record_interp_export(JsTranspiler* tp, String* local,
    String* export_name, String* source, bool namespace_export,
    bool star_export);

// Shared direct-parser AST facts.
void js_report_any_census(JsTranspiler* tp);
int js_check_early_errors(JsTranspiler* tp, JsAstNode* ast);

bool js_bind_direct_scopes(JsTranspiler* tp, JsAstNode* ast);

JsParseMode js_resolve_parse_mode(const char* source, size_t length, JsParseMode mode);
bool js_transpiler_parse_c(JsTranspiler* tp, const char* source, size_t length,
                           JsParseMode mode);
// Parse and validate module declarations for dependency discovery (D8.3.5).
bool js_transpiler_parse_c_module_requests(JsTranspiler* tp, const char* source,
        size_t length);

// Larger browser AST compilations check the process memory budget while parsing.
constexpr size_t JS_BROWSER_EXTERNAL_SCRIPT_BUDGET_BYTES = 5u * 1024u * 1024u;

// Error handling functions
void js_error(JsTranspiler* tp, SourceSpan span, const char* format, ...);
void js_syntax_error(JsTranspiler* tp, SourceSpan span, const char* message);

// Transpiler lifecycle functions
JsTranspiler* js_transpiler_create(Runtime* runtime);
void js_transpiler_destroy(JsTranspiler* tp);
void js_transpiler_release_reduction_scratch(JsTranspiler* tp);
JsFunctionNode* js_script_field_initializer_ensure(JsScript* script, JsFieldDefinitionNode* field,
    JsStaticBlockNode* block = nullptr);
Pool* js_script_execution_pool(JsScript* script);
NamePool* js_script_execution_name_pool(JsScript* script);
void js_script_reset_heap(JsScript* script);
int js_transpiler_parse_error_get(const JsTranspiler* tp, int64_t* out_row,
                                  int64_t* out_col, char* out_message,
                                  int64_t out_message_size);
JsScript* js_script_adopt_transpiler(JsTranspiler* tp, Runtime* runtime,
                                     const char* reference);
// Common-cache AST adapter. Only ASTs with no lazy, per-realm compiler facts
// are admitted; execution state remains local to the receiving Runtime.
JsScript* js_common_ast_cache_lookup(Runtime* runtime, const char* source,
                                     size_t source_length, const char* reference,
                                     bool strict, bool typescript_profile,
                                     bool module_parse);
InputScriptBuildClaim js_common_ast_cache_begin_build(InputScriptBuildScope* build,
    const char* source, size_t source_length, const char* reference,
    bool strict, bool typescript_profile, bool module_parse);
void js_common_ast_cache_complete_build(InputScriptBuildScope* build,
    bool published, bool poison);
bool js_common_ast_cache_admit(Runtime* runtime, JsScript* script, const char* source,
                               size_t source_length, const char* reference,
                               bool strict, bool typescript_profile, bool module_parse);
JsScript* js_script_from_script(Script* script);
#ifdef __cplusplus
}
#endif
