#include "js_transpiler.hpp"
#include "js_interp.hpp"
#include "js_function.hpp"
#include "js_runtime.h"
#include "../lambda-data.hpp"
#include "lib/log.h"
#include "lib/mem_factory.h"
#include "lib/strbuf.h"
#include "lib/mempool.h"
#include "lib/hashmap.h"
#include "lib/hashmap_typed.hpp"
#include "lambda/input/input-script-cache.h"
#include <cstring>
#include <cstdarg>
#include <cstdio>
#include "lib/mem.h"

static void js_script_destroy_extension(Script* base_script);

// The shared indexer sees JavaScript's extension nodes through this immutable
// profile. Worker parsers may therefore share it without a first-use race.
LangProfile js_profile = { "js", js_ast_publish_extension_facts,
    js_ast_visit_extension_children };

Pool* js_script_execution_pool(JsScript* script) {
    return script && script->ast_overlay_pool ? script->ast_overlay_pool
        : script ? script->pool : NULL;
}

NamePool* js_script_execution_name_pool(JsScript* script) {
    if (!script) return NULL;
    if (!script->ast_overlay_pool) return script->name_pool;
    if (!script->ast_overlay_name_pool) {
        script->ast_overlay_name_pool = name_pool_create(script->ast_overlay_pool,
            NULL);
    }
    return script->ast_overlay_name_pool;
}

int js_transpiler_parse_error_get(const JsTranspiler* tp, int64_t* out_row,
                                  int64_t* out_col, char* out_message,
                                  int64_t out_message_size) {
    if (!tp || !tp->parse_error_valid) return 0;
    if (out_row) *out_row = tp->parse_error_row;
    if (out_col) *out_col = tp->parse_error_col;
    if (out_message && out_message_size > 0) {
        snprintf(out_message, (size_t)out_message_size, "%s",
                 tp->parse_error_message);
    }
    return 1;
}

// Error handling functions

void js_error(JsTranspiler* tp, SourceSpan span, const char* format, ...) {
    tp->has_errors = true;

    if (!tp->error_buf) {
        tp->error_buf = strbuf_new();
    }

    // Add location information
    LambdaSourcePoint point = lambda_source_span_start_point(tp->source, span);
    uint32_t start_row = point.row;
    uint32_t start_col = point.column;
    strbuf_append_format(tp->error_buf, "Error at line %u, column %u: ",
                        start_row + 1, start_col + 1);

    // Add error message
    va_list args;
    va_start(args, format);
    char buffer[1024];
    vsnprintf(buffer, sizeof(buffer), format, args);
    va_end(args);

    strbuf_append_str(tp->error_buf, buffer);
    strbuf_append_char(tp->error_buf, '\n');

    if (!tp->defer_diagnostics) log_error("JavaScript transpiler error: %s", buffer);
}

void js_syntax_error(JsTranspiler* tp, SourceSpan span, const char* message) {
    if (!tp || !message) return;
    js_error(tp, span, "%s", message);
    if (tp->defer_diagnostics) return;
    LambdaSourcePoint point = lambda_source_span_start_point(tp->source, span);
    fprintf(stderr, "SyntaxError: %s (at line %u, column %u)\n", message,
        point.row + 1, point.column + 1); // PRINTF_OK: host syntax diagnostic.
}

// Transpiler lifecycle functions

JsTranspiler* js_transpiler_create(Runtime* runtime) {
    JsTranspiler* tp = (JsTranspiler*)mem_alloc(sizeof(JsTranspiler), MEM_CAT_JS_RUNTIME);
    memset(tp, 0, sizeof(JsTranspiler));

    // Initialize memory pools
    tp->pool = mem_pool_create(NULL, MEM_ROLE_AST, "js.ast"); // Memory pool
    tp->name_pool = name_pool_create(tp->pool, NULL);
    // RC-J2/RC-J7v2: a JS literal is materialized once per compilation unit
    // instead of being rebuilt from MIR-embedded bytes on every evaluation. The
    // pool is acquired lazily at the first literal and owned by the context,
    // because this builder dies while its compiled code is still callable.
    tp->error_buf = NULL;

    tp->strict_mode = false;
    tp->has_errors = false;
    tp->strict_js = true;  // default: pure JS mode (reject TS syntax)
    tp->profile = &js_profile;
    tp->destroy_extension = js_script_destroy_extension;
    tp->runtime = runtime;
    return tp;
}

void js_transpiler_release_reduction_scratch(JsTranspiler* tp) {
    mem_free(tp->reduction_values);
    tp->reduction_values = NULL;
}

static void js_transpiler_destroy_tail(JsTranspiler* tp) {
    if (!tp) return;
    js_transpiler_release_reduction_scratch(tp);
    js_release_binding_scratch(tp);
    if (tp->error_buf) {
        strbuf_free(tp->error_buf);
    }
}

static void js_script_destroy_extension(Script* base_script) {
    JsScript* script = js_script_from_script(base_script);
    if (!script) return;
    if (script->type_registry) {
        hashmap_free(script->type_registry);
        script->type_registry = NULL;
    }
    if (script->ast_callables) {
        js_script_reset_heap(script);
        hashmap_free(script->ast_callables);
        script->ast_callables = NULL;
    }
    if (script->field_initializers) {
        hashmap_free(script->field_initializers);
        script->field_initializers = NULL;
    }
    if (script->ast_overlay_name_pool) {
        name_pool_release(script->ast_overlay_name_pool);
        script->ast_overlay_name_pool = NULL;
    }
    if (script->ast_index_overlay) {
        ast_index_destroy(&script->ast_index);
        script->ast_index_overlay = false;
    }
    // NamePool owns hash tables outside the AST pool. Release it before base
    // Script cleanup destroys the backing pool.
    if (script->name_pool && !script->cache_template) {
        name_pool_release(script->name_pool);
        script->name_pool = NULL;
    }
    if (script->ast_overlay_pool) {
        pool_destroy(script->ast_overlay_pool);
        script->ast_overlay_pool = NULL;
    }
}

JsScript* js_script_from_script(Script* script) {
    // import bridges share the JS language profile but own only a base Script.
    // the extension's lifecycle hook identifies its actual retained layout (D6.4.3).
    return script && script->destroy_extension == js_script_destroy_extension
        ? (JsScript*)script : NULL;
}

struct JsAstCallableEntry {
    AstFunctionId function_id;
    JsCallableCode* code;
};
typedef TypedHashMap<JsAstCallableEntry,
    HashMapIntegralMemberKeyOps<JsAstCallableEntry, &JsAstCallableEntry::function_id>>
    JsAstCallableMap;

void js_script_reset_heap(JsScript* script) {
    if (script) script->runtime_ops = NULL;
    if (!script || !script->ast_callables) return;
    size_t cursor = 0;
    JsAstCallableEntry* entry = NULL;
    while (JsAstCallableMap::next(script->ast_callables, &cursor, &entry)) {
        JsCallableCode* code = entry->code;
        if (code->compiled_body.item) heap_unregister_gc_root(&code->compiled_body.item);
        if (code->compiled_loop_body.item) heap_unregister_gc_root(&code->compiled_loop_body.item);
        // retained definitions outlive the realm's heap and its compiled callables (D6.4).
        code->compiled_body = {};
        code->compiled_loop_body = {};
        code->func_ptr = NULL;
        code->runtime_context = NULL;
        code->source_text = NULL;
        code->instance_shape = NULL;
        code->body_kind = JS_FUNCTION_BODY_AST;
        code->p2_promotion = {};
    }
}

static bool js_callable_elides_function_environment(AstFuncNode* function,
        const JsAstFunctionFacts& facts) {
    JsBlockNode* body = function && function->body &&
            function->body->node_type == AST_NODE_BLOCK
        ? (JsBlockNode*)function->body : NULL;
    // A call activation can borrow its closure environment only when it owns
    // no cells and no lexical state that a nested arrow/eval can observe.
    return function && !function->is_async && !function->is_generator &&
        !facts.has_direct_eval && !facts.observes_direct_eval && !facts.has_with &&
        !facts.has_direct_super_call && !facts.has_lexical_super_call &&
        facts.observations == 0 &&
        (!function->vars || !function->vars->first) &&
        (!body || !body->vars || !body->vars->first);
}

// The Script pool owns one canonical code artifact for each indexed AST
// function. Closures retain that artifact rather than a parallel definition row.
JsCallableCode* js_script_ast_callable_ensure(JsScript* script,
        AstFuncNode* function, uint32_t module_state_id) {
    if (!script || !script->pool || !function) return NULL;
    if (!script->ast_callables) {
        script->ast_callables = JsAstCallableMap::create(8);
        if (!script->ast_callables) return NULL;
    }
    AstNodeId node_id = ast_index_find(&script->ast_index, (AstNode*)function);
    AstFunctionId function_id = node_id != AST_NODE_ID_INVALID
        ? script->ast_index.owner_functions[node_id] : AST_FUNCTION_ID_INVALID;
    if (function_id == AST_FUNCTION_ID_INVALID ||
            script->ast_index.functions[function_id].node != (AstNode*)function) {
        log_error("js-definition: function is missing its indexed identity");
        return NULL;
    }
    JsAstCallableEntry key = {function_id, NULL};
    const JsAstCallableEntry* found = JsAstCallableMap::get(script->ast_callables, key);
    if (found) return found->code;
    JsCallableCode* code = (JsCallableCode*)pool_calloc(
        js_script_execution_pool(script), sizeof(JsCallableCode));
    if (!code) return NULL;
    JsAstFunctionFacts facts = js_ast_definition_facts(function);
    int param_count = facts.parameter_count;
    js_callable_code_init_definition(code, function, (Script*)script,
        param_count);
    code->formal_length = (int16_t)(facts.formal_length >= 0
        ? facts.formal_length : param_count);
    code->module_state_id = module_state_id;
    code->body_kind = JS_FUNCTION_BODY_AST;
    // Direct eval code in the body or a nested arrow can name `arguments`.
    code->uses_arguments = (facts.observations & JS_AST_OBSERVES_ARGUMENTS) ||
        facts.observes_direct_eval;
    code->has_non_simple_params = facts.has_non_simple_params;
    code->has_parameter_expressions = facts.has_parameter_expressions;
    // The canonical definition owns this static proof, avoiding repeated
    // scope/fact walks for every closure activation (D8.2.4–D8.2.5).
    code->elides_function_environment = !facts.has_parameter_expressions &&
        js_callable_elides_function_environment(
        function, facts);
    code->definition_owned = true;
    key.code = code;
    JsAstCallableMap::set(script->ast_callables, key);
    if (JsAstCallableMap::oom(script->ast_callables)) return NULL;
    return code;
}

void js_transpiler_destroy(JsTranspiler* tp) {
    if (!tp) return;

    js_transpiler_destroy_tail(tp);

    // The builder only borrows source bytes from its caller. The adopted
    // JsScript path copies them before reaching runtime_free_script().
    tp->source = NULL;
    tp->reference = NULL;
    tp->directory = NULL;
    runtime_free_script(NULL, (Script*)tp, false);
}

JsScript* js_script_adopt_transpiler(JsTranspiler* tp, Runtime* runtime,
                                     const char* reference) {
    if (!tp || !tp->source || tp->has_errors ||
            !(tp->pass_manager.facts & COMPILER_FACT_INDEXED)) return NULL;

    const char* script_reference = reference ? reference : "<inline-js>";
    char* source_copy = mem_dup_n(tp->source, tp->source_length, MEM_CAT_SYSTEM);
    char* reference_copy = mem_strdup(script_reference, MEM_CAT_SYSTEM);
    JsScript* script = (JsScript*)mem_calloc(1, sizeof(JsScript), MEM_CAT_SYSTEM);
    if (!source_copy || !reference_copy || !script) {
        if (source_copy) mem_free(source_copy);
        if (reference_copy) mem_free(reference_copy);
        if (script) mem_free(script);
        return NULL;
    }

    memcpy(script, tp, sizeof(JsScript));
    script->source = source_copy;
    script->reference = reference_copy;
    script->destroy_extension = js_script_destroy_extension;
    // Transfer the complete retained prefix. Builder-only state is released
    // after the prefix is zeroed so the adopted script owns the AST pool.
    memset((JsScript*)tp, 0, sizeof(JsScript));
    js_transpiler_destroy(tp);

    if (runtime) {
        runtime_register_script(runtime, (Script*)script);
    }
    return script;
}
