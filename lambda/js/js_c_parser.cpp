#include "js_ast_builder.hpp"
#include "js_unicode_ident.h"
#include "../ts/ts_type_parser.hpp"

#include "lib/mem_grow.hpp"
#include "lib/mem.h"
#include "lib/memtrack.h"
#include "lib/log.h"
#include "lib/str.h"
#include <stdlib.h>
#include <string.h>

struct JsCAstSink : JsAstBuilder {
    size_t value_count;
    size_t value_capacity;
    JsAstNode* root;
    bool unsupported;
    JsReductionKind rejected_kind;
    JsReductionForm rejected_form;
    uint32_t rejected_start;
    uint32_t rejected_end;
    size_t memory_limit;
    unsigned reductions_until_check;
    bool memory_limit_reached;
};

static bool js_c_span_contains(SourceSpan outer, SourceSpan inner) {
    return outer.start_byte <= inner.start_byte &&
        outer.end_byte >= inner.end_byte;
}

static bool js_c_unsupported(JsCAstSink* sink) {
    if (sink) sink->unsupported = true;
    return false;
}

static bool js_has_module_keyword_candidate(const char* source, size_t length,
        const char* keyword) {
    // reject only definite ASCII identifier continuations (e.g. exports).
    // non-ASCII neighbors can be line separators, so leave them to the lexer.
    auto continues_name = [](unsigned char ch) {
        return ch < 0x80 && js_unicode_id_is_continue(ch);
    };
    StrNeedle needle;
    str_needle_init(&needle, keyword, strlen(keyword), false);
    size_t offset = 0;
    while (offset < length) {
        size_t match = str_needle_find(&needle, source + offset, length - offset);
        if (match == STR_NPOS) break;
        size_t start = offset + match;
        offset = start + needle.len;
        if ((!start || !continues_name(source[start - 1])) &&
                (offset == length || !continues_name(source[offset]))) return true;
    }
    return false;
}

JsParseMode js_resolve_parse_mode(const char* source, size_t length, JsParseMode mode) {
    if (!(mode & JS_PARSE_AUTO)) return mode;
    mode = (JsParseMode)(mode & ~JS_PARSE_AUTO);
    // most classic scripts need no probe. a byte match is only a candidate:
    // let the parser handle ASI, templates, control headers and regexp goals.
    if (source && length <= UINT32_MAX && !(mode & JS_PARSE_MODULE) &&
            (js_has_module_keyword_candidate(source, length, "import") ||
             js_has_module_keyword_candidate(source, length, "export")) &&
            js_parser_has_module_syntax(source, length, mode))
        mode = (JsParseMode)(mode | JS_PARSE_MODULE);
    return mode;
}

static size_t js_c_program_start(const char* source, size_t body_start,
        size_t end) {
    size_t offset = 0;
    while (offset < body_start) {
        offset = js_c_skip_space(source, offset, body_start);
        if (offset >= body_start) break;
        if (offset == 0 && source[offset] == '#' && offset + 1 < end &&
                source[offset + 1] == '!') return offset;
        if (source[offset] == '/' && offset + 1 < end &&
                source[offset + 1] == '/') return offset;
        if (source[offset] == '/' && offset + 1 < end &&
                source[offset + 1] == '*') return offset;
        if (source[offset] == '<' && offset + 3 < end &&
                source[offset + 1] == '!' && source[offset + 2] == '-' &&
                source[offset + 3] == '-') return offset;
        break;
    }
    return body_start;
}

static const char* js_c_reduction_form_name(JsReductionForm form) {
    switch (form) {
    case JS_REDUCTION_NONE: return "none";
    case JS_REDUCTION_TOKEN: return "token";
    case JS_REDUCTION_PREFIX: return "prefix";
    case JS_REDUCTION_POSTFIX: return "postfix";
    case JS_REDUCTION_BINARY: return "binary";
    case JS_REDUCTION_HOLE: return "hole";
    case JS_REDUCTION_ARRAY: return "array";
    case JS_REDUCTION_OBJECT: return "object";
    case JS_REDUCTION_PROPERTY: return "property";
    case JS_REDUCTION_SPREAD: return "spread";
    case JS_REDUCTION_ASSIGNMENT: return "assignment";
    case JS_REDUCTION_CALL: return "call";
    case JS_REDUCTION_NEW: return "new";
    case JS_REDUCTION_MEMBER: return "member";
    case JS_REDUCTION_SUBSCRIPT: return "subscript";
    case JS_REDUCTION_SEQUENCE: return "sequence";
    case JS_REDUCTION_CONDITIONAL: return "conditional";
    case JS_REDUCTION_DECLARATOR: return "declarator";
    case JS_REDUCTION_VARIABLE_DECLARATION: return "variable_declaration";
    case JS_REDUCTION_EXPRESSION_STATEMENT: return "expression_statement";
    case JS_REDUCTION_STATEMENT_WRAPPER: return "statement_wrapper";
    case JS_REDUCTION_IF: return "if";
    case JS_REDUCTION_WHILE: return "while";
    case JS_REDUCTION_DO_WHILE: return "do_while";
    case JS_REDUCTION_RETURN: return "return";
    case JS_REDUCTION_THROW: return "throw";
    case JS_REDUCTION_BREAK: return "break";
    case JS_REDUCTION_CONTINUE: return "continue";
    case JS_REDUCTION_PARAMETER: return "parameter";
    case JS_REDUCTION_CLASS_BODY: return "class_body";
    case JS_REDUCTION_METHOD: return "method";
    case JS_REDUCTION_FIELD: return "field";
    case JS_REDUCTION_STATIC_BLOCK: return "static_block";
    case JS_REDUCTION_FUNCTION: return "function";
    case JS_REDUCTION_ARROW: return "arrow";
    case JS_REDUCTION_CLASS: return "class";
    case JS_REDUCTION_TEMPLATE: return "template";
    case JS_REDUCTION_IMPORT: return "import";
    case JS_REDUCTION_EXPORT: return "export";
    case JS_REDUCTION_TYPE: return "type";
    case JS_REDUCTION_FOR: return "for";
    case JS_REDUCTION_FOR_IN: return "for_in";
    case JS_REDUCTION_FOR_OF: return "for_of";
    case JS_REDUCTION_SWITCH: return "switch";
    case JS_REDUCTION_CASE: return "case";
    case JS_REDUCTION_TRY: return "try";
    case JS_REDUCTION_CATCH: return "catch";
    case JS_REDUCTION_IMPORT_SPECIFIER: return "import_specifier";
    case JS_REDUCTION_EXPORT_SPECIFIER: return "export_specifier";
    case JS_REDUCTION_OBJECT_METHOD: return "object_method";
    case JS_REDUCTION_TEMPLATE_PART: return "template_part";
    case JS_REDUCTION_TAGGED_TEMPLATE: return "tagged_template";
    case JS_REDUCTION_NON_NULL: return "non_null";
    case JS_REDUCTION_TYPE_ASSERTION: return "type_assertion";
    case JS_REDUCTION_ENUM_MEMBER: return "enum_member";
    case JS_REDUCTION_LABELED: return "labeled";
    case JS_REDUCTION_WITH: return "with";
    case JS_REDUCTION_TYPE_PARAMETER: return "type_parameter";
    case JS_REDUCTION_TYPE_PARAMETERS: return "type_parameters";
    case JS_REDUCTION_DECORATOR: return "decorator";
    case JS_REDUCTION_DECORATED_DECLARATION: return "decorated_declaration";
    default: return "other";
    }
}

static JsAstNode* js_build_reduction(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    JsReductionForm form = reduction->form;
    if ((reduction->kind == JS_REDUCE_EXPRESSION || reduction->kind == JS_REDUCE_DECLARATION) &&
            (form == JS_REDUCTION_FUNCTION || form == JS_REDUCTION_ARROW || form == JS_REDUCTION_CLASS))
        return js_build_definition(builder, reduction, nodes);
    switch (reduction->kind) {
    case JS_REDUCE_EXPRESSION:
        if (form == JS_REDUCTION_NON_NULL || form == JS_REDUCTION_TYPE_ASSERTION)
            return js_build_ts_expression(reduction, nodes);
        return js_build_expression(builder, reduction, nodes);
    case JS_REDUCE_PATTERN:
        return js_build_pattern(builder, reduction, nodes);
    case JS_REDUCE_STATEMENT:
        return js_build_statement(builder, reduction, nodes);
    case JS_REDUCE_DECLARATION:
        if (form == JS_REDUCTION_TYPE || form == JS_REDUCTION_ENUM_MEMBER ||
                form == JS_REDUCTION_DECORATOR || form == JS_REDUCTION_DECORATED_DECLARATION)
            return js_build_ts_declaration(builder, reduction, nodes);
        return js_build_declaration(builder, reduction, nodes);
    case JS_REDUCE_TYPE:
        return js_build_ts_type(builder, reduction, nodes);
    case JS_REDUCE_CLASS_MEMBER:
        return js_build_class_member(builder, reduction, nodes);
    case JS_REDUCE_BLOCK:
        if (form != JS_REDUCTION_NONE) return NULL;
        return build_js_block_from_list(builder->transpiler, reduction->span,
            nodes.link(0, nodes.count, JsListKind::Statements));
    case JS_REDUCE_PROGRAM: {
        JsProgramNode* program = (JsProgramNode*)alloc_js_ast_node_span(
            builder->transpiler, AST_SCRIPT, reduction->span, sizeof(JsProgramNode));
        if (!program) return NULL;
        JsAstNode* body = nodes.link(0, nodes.count, JsListKind::Statements);
        program->body = body;
        if (body) program->source_span.start_byte = (uint32_t)
            js_c_program_start(builder->source, body->source_span.start_byte,
                builder->source_length);
        program->has_use_strict_directive =
            js_ast_has_use_strict_directive(builder->transpiler, body, 0);
        program->type = &TYPE_ANY;
        return (JsAstNode*)program;
    }
    default:
        return NULL;
    }
}

static bool js_c_reduce(void* context, const JsParseReduction* reduction) {
    constexpr unsigned memory_check_interval = 4096;
    JsCAstSink* sink = (JsCAstSink*)context;
    if (!sink || !reduction) return false;
    if (sink->memory_limit && sink->reductions_until_check-- == 0) {
        if (memtrack_get_current_usage() >= sink->memory_limit) {
            sink->memory_limit_reached = true;
            return false;
        }
        sink->reductions_until_check = memory_check_interval - 1;
    }
    sink->rejected_kind = reduction->kind;
    sink->rejected_form = reduction->form;
    sink->rejected_start = reduction->span.start_byte;
    sink->rejected_end = reduction->span.end_byte;

    // the program closes all still-pending statements with a zero-count event.
    bool program = reduction->kind == JS_REDUCE_PROGRAM;
    if (program && (reduction->child_count || reduction->form != JS_REDUCTION_NONE ||
            sink->value_count > UINT32_MAX)) return js_c_unsupported(sink);
    uint32_t count = program ? (uint32_t)sink->value_count : reduction->child_count;
    SourceSpan span = reduction->span;
    if (sink->root || count > sink->value_count || span.end_byte < span.start_byte ||
            span.end_byte > sink->source_length) return js_c_unsupported(sink);
    size_t first = sink->value_count - count;
    JsCParseValue* values = sink->transpiler->reduction_values;
    JsAstChildren children = {count ? values + first : NULL, count};
    uint32_t previous_start = span.start_byte;
    for (uint32_t i = 0; i < count; i++) {
        SourceSpan child = children.values[i].span;
        if (!js_c_span_contains(span, child) || child.start_byte < previous_start)
            return js_c_unsupported(sink);
        previous_start = child.start_byte;
    }

    JsAstNode* node = js_build_reduction(sink, reduction, children);
    if (!node) return js_c_unsupported(sink);
    if (program) {
        sink->root = node;
        sink->value_count = 0;
        return true;
    }
    // a grouped sequence can pass through a wrapper before its next comma.
    JsAstNode* tail = NULL;
    if (node->node_type == AST_NODE_SEQ) {
        if (reduction->form == JS_REDUCTION_SEQUENCE) tail = children[1];
        else {
            // an angle-bracket assertion keeps its second child.
            for (uint32_t i = 0; i < count; i++)
                if (children[i] == node) tail = children.values[i].sequence_tail;
        }
        if (!tail) return js_c_unsupported(sink);
    }
    if (first == sink->value_capacity) {
        if (!lam::mem_grow_array(&values, &sink->value_capacity, first + 1,
                32, MEM_CAT_TEMP)) return js_c_unsupported(sink);
        sink->transpiler->reduction_values = values;
    }
    values[first] = {node, span, tail};
    sink->value_count = first + 1;
    return true;
}

static void js_c_set_parse_error(JsTranspiler* tp, const char* source,
        size_t length, const JsParseError* error) {
    if (!tp) return;
    tp->parse_error_valid = true;
    uint32_t offset = error && error->span.start_byte <= length
        ? error->span.start_byte : (uint32_t)length;
    // the parse-error API uses one-based lines and zero-based byte columns.
    LambdaSourcePoint point = lambda_source_point_at(source, offset);
    tp->parse_error_row = (int64_t)point.row + 1;
    tp->parse_error_col = point.column;
    const char* message = error && error->message ? error->message :
        "JavaScript C parser rejected the source";
    str_copy(tp->parse_error_message, sizeof(tp->parse_error_message), message, strlen(message));
}

typedef struct JsCCompilePassContext {
    JsTranspiler* transpiler;
    const char* source;
    size_t source_length;
    size_t memory_limit;
    JsParseMode mode;
    JsAstNode* root;
    int validation_errors;
} JsCCompilePassContext;

static void js_c_compile_memory_error(JsTranspiler* tp) {
    tp->has_errors = true;
    tp->parse_error_valid = true;
    constexpr char message[] = "JavaScript compilation exceeded the process memory budget";
    str_copy(tp->parse_error_message, sizeof(tp->parse_error_message), message, sizeof(message) - 1);
}

static bool js_c_check_compile_memory(JsCCompilePassContext* pass) {
    if (!pass->memory_limit || memtrack_get_current_usage() < pass->memory_limit) return true;
    js_c_compile_memory_error(pass->transpiler);
    return false;
}

static int js_parse_build_compiler_pass(void* opaque) {
    JsCCompilePassContext* pass = (JsCCompilePassContext*)opaque;
    JsTranspiler* tp = pass ? pass->transpiler : NULL;
    const char* source = pass ? pass->source : NULL;
    size_t length = pass ? pass->source_length : 0;
    JsParseMode mode = pass ? pass->mode : JS_PARSE_SCRIPT;
    if (!tp || !source || length > UINT32_MAX) return 0;
    tp->source = source;
    tp->source_length = length;
    tp->parse_error_valid = false;
    tp->parse_error_message[0] = '\0';
    tp->has_errors = false;
    tp->binding_error_count = 0;
    tp->ast_root = NULL;
    if (!js_c_check_compile_memory(pass)) return 0;
    bool caller_strict = tp->strict_mode;
    tp->strict_js = !(mode & JS_PARSE_TYPESCRIPT);
    tp->is_module = (mode & JS_PARSE_MODULE) != 0;
    tp->is_es_module = tp->is_module;
    tp->strict_mode = caller_strict || tp->is_module;
    if ((mode & JS_PARSE_TYPESCRIPT) && !tp->type_registry) {
        ts_type_registry_init(tp);
    }

    JsCAstSink sink_context = {};
    sink_context.transpiler = tp;
    sink_context.source = source;
    sink_context.source_length = length;
    sink_context.rejected_kind = JS_REDUCE_PROGRAM;
    sink_context.rejected_form = JS_REDUCTION_NONE;
    // Poll large browser compilations at reduction batches instead of every node allocation.
    sink_context.memory_limit = pass->memory_limit;
    JsParseSink sink = {js_c_reduce};
    JsParseError error = {};
    // structural hashes and token counts are only consumed by parser tools.
    JsParseStatus status = js_parser_parse_source(source, length, mode, &sink,
        &sink_context, NULL, &error);
    tp->reduction_peak_bytes = sink_context.value_capacity * sizeof(JsCParseValue);
    js_transpiler_release_reduction_scratch(tp);
    if (sink_context.memory_limit_reached) {
        js_c_compile_memory_error(tp);
        return 0;
    }
    if (!js_c_check_compile_memory(pass)) return 0;
    if (status != JS_PARSE_OK || sink_context.unsupported || !sink_context.root) {
        tp->has_errors = true;
        if (sink_context.unsupported) {
            JsParseError rejected_error = {};
            rejected_error.span.start_byte = sink_context.rejected_start;
            rejected_error.message = "JavaScript C AST reduction rejected";
            js_c_set_parse_error(tp, source, length, &rejected_error);
            log_error("js-c: reduction rejected kind=%d form=%d span=%u..%u",
                (int)sink_context.rejected_kind,
                (int)sink_context.rejected_form,
                sink_context.rejected_start, sink_context.rejected_end);
            size_t message_len = str_copy(tp->parse_error_message,
                sizeof(tp->parse_error_message), "JavaScript C AST reduction rejected: ",
                sizeof("JavaScript C AST reduction rejected: ") - 1);
            const char* form_name = js_c_reduction_form_name(sink_context.rejected_form);
            str_cat(tp->parse_error_message, message_len, sizeof(tp->parse_error_message),
                    form_name, strlen(form_name));
        } else if (status != JS_PARSE_OK) {
            js_c_set_parse_error(tp, source, length, &error);
        } else {
            tp->parse_error_valid = true;
            str_copy(tp->parse_error_message, sizeof(tp->parse_error_message),
                     "JavaScript C AST root was not published",
                     sizeof("JavaScript C AST root was not published") - 1);
        }
        return 0;
    }
    pass->root = sink_context.root;
    return 1;
}

static int js_bind_compiler_pass(void* opaque) {
    JsCCompilePassContext* pass = (JsCCompilePassContext*)opaque;
    JsTranspiler* tp = pass ? pass->transpiler : NULL;
    if (!tp || !pass->root || pass->root->node_type != AST_SCRIPT) return 0;
    if (!js_c_check_compile_memory(pass)) return 0;
    // Directive prologues determine strictness before declaration binding
    // instantiation; the rebuilt scope graph must see that mode when deciding
    // whether Annex-B block functions receive an outer var companion.
    JsProgramNode* program = (JsProgramNode*)pass->root;
    if (program->has_use_strict_directive) {
        tp->strict_mode = true;
    }
    if (!js_bind_direct_scopes(tp, pass->root)) {
        tp->has_errors = true;
        tp->parse_error_valid = true;
        str_copy(tp->parse_error_message, sizeof(tp->parse_error_message),
                 "JavaScript C scope graph construction failed",
                 sizeof("JavaScript C scope graph construction failed") - 1);
        return 0;
    }
    // The shared Script owner is the AST lifetime authority after adoption.
    tp->ast_root = (AstNode*)pass->root;
    js_report_any_census(tp);
    return 1;
}

static int js_validate_compiler_pass(void* opaque) {
    JsCCompilePassContext* pass = (JsCCompilePassContext*)opaque;
    if (!pass || !pass->transpiler || !pass->root) return 0;
    pass->validation_errors = js_check_early_errors(pass->transpiler, pass->root);
    return pass->validation_errors == 0;
}

static int js_index_compiler_pass(void* opaque) {
    JsCCompilePassContext* pass = (JsCCompilePassContext*)opaque;
    if (!pass || !pass->transpiler || !pass->root) return 0;
    if (!js_c_check_compile_memory(pass)) return 0;
    AstIndexPassContext index_context = {
        &pass->transpiler->ast_index, (AstNode*)pass->root,
        pass->transpiler->profile};
    return ast_index_compiler_pass(&index_context) && js_c_check_compile_memory(pass);
}

static bool js_compiler_pass_timing_requested(void) {
    const char* js_timing = getenv("JS_TRANSPILE_TIMING");
    const char* compiler_timing = getenv("LAMBDA_COMPILER_TIMING");
    const char* profile_timing = getenv("LAMBDA_PROFILE");
    return (js_timing && js_timing[0] && strcmp(js_timing, "0") != 0) ||
        (compiler_timing && compiler_timing[0] && strcmp(compiler_timing, "0") != 0) ||
        (profile_timing && profile_timing[0] && strcmp(profile_timing, "0") != 0);
}

static void js_compiler_pass_timing_observer(const char* name,
        uint64_t elapsed_us, void* opaque) {
    JsTranspiler* tp = (JsTranspiler*)opaque;
    if (!tp || !tp->pass_timing.enabled || !name) return;
    if (strcmp(name, "parse-build") == 0) tp->pass_timing.parse_build_us += elapsed_us;
    else if (strcmp(name, "bind") == 0) tp->pass_timing.bind_us += elapsed_us;
    else if (strcmp(name, "validate") == 0) tp->pass_timing.validate_us += elapsed_us;
    else if (strcmp(name, "index") == 0) tp->pass_timing.index_us += elapsed_us;
    // The formal backend groups capture collection into admission and type
    // inference into representation planning. Lowering times its link separately.
    else if (strcmp(name, "mvp-admit") == 0) tp->pass_timing.collect_us += elapsed_us;
    else if (strcmp(name, "mvp-plan") == 0) tp->pass_timing.infer_us += elapsed_us;
}

static bool js_transpiler_parse_c_impl(JsTranspiler* tp, const char* source,
        size_t length, JsParseMode mode, uint32_t target) {
    if (!tp || !source || length > UINT32_MAX) return false;
    if (mode == JS_PARSE_AUTO && !tp->strict_js) mode = (JsParseMode)(mode | JS_PARSE_TYPESCRIPT);
    mode = js_resolve_parse_mode(source, length, mode);
    tp->defer_diagnostics = target == COMPILER_FACT_FRONTEND ||
        (tp->runtime && tp->runtime->ast_prebuild_only);
    size_t memory_limit = 0;
    if (tp->runtime && tp->runtime->dom_doc && tp->runtime->js_ast_backend &&
            length > JS_BROWSER_EXTERNAL_SCRIPT_BUDGET_BYTES) {
        memtrack_get_limits(nullptr, nullptr, &memory_limit);
    }
    JsCCompilePassContext pass_context = {tp, source, length, memory_limit, mode, NULL, -1};
    memset(&tp->pass_timing, 0, sizeof(tp->pass_timing));
    tp->pass_timing.enabled = js_compiler_pass_timing_requested();
    CompilerPassManager* pass_manager = &tp->pass_manager;
    compiler_pass_manager_init(pass_manager, COMPILER_FACT_NONE);
    if (tp->pass_timing.enabled) {
        compiler_pass_manager_set_observer(pass_manager,
            js_compiler_pass_timing_observer, tp);
    }
    CompilerPassSpec passes[] = {
        {"parse-build", COMPILER_FACT_NONE, COMPILER_FACT_AST, js_parse_build_compiler_pass, &pass_context},
        {"bind", COMPILER_FACT_AST, COMPILER_FACT_BOUND, js_bind_compiler_pass, &pass_context},
        {"validate", COMPILER_FACT_AST | COMPILER_FACT_BOUND, COMPILER_FACT_VALIDATED, js_validate_compiler_pass, &pass_context},
        {"index", COMPILER_FACT_FRONTEND, COMPILER_FACT_INDEXED, js_index_compiler_pass, &pass_context},
    };
    // register the shortest pass prefix providing the consumer's required facts.
    uint32_t available = pass_manager->facts;
    for (const CompilerPassSpec& pass : passes) {
        if (!compiler_pass_manager_add(pass_manager, &pass)) return false;
        available |= pass.produced_facts;
        if ((available & target) == target) break;
    }
    if (compiler_pass_manager_run(pass_manager, NULL) &&
            (pass_manager->facts & target) == target) return true;
    // a bound root with an early error remains available for diagnostics only.
    if (pass_context.validation_errors > 0) return target != COMPILER_FACT_FRONTEND;
    if (!tp->has_errors) {
        tp->parse_error_valid = tp->has_errors = true;
        str_copy(tp->parse_error_message, sizeof(tp->parse_error_message),
                 "JavaScript C AST indexing failed",
                 sizeof("JavaScript C AST indexing failed") - 1);
    }
    tp->ast_root = NULL;
    return false;
}

bool js_transpiler_parse_c(JsTranspiler* tp, const char* source, size_t length,
        JsParseMode mode) {
    return js_transpiler_parse_c_impl(tp, source, length, mode,
        COMPILER_FACT_FRONTEND | COMPILER_FACT_INDEXED);
}

bool js_transpiler_parse_c_module_requests(JsTranspiler* tp, const char* source,
        size_t length) {
    return js_transpiler_parse_c_impl(tp, source, length, JS_PARSE_MODULE,
        COMPILER_FACT_FRONTEND);
}
