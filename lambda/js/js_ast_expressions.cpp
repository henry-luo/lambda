#include "js_ast_builder.hpp"
#include "lib/log.h"

// the C parser owns precedence. only the typed reduction determines the operation.
bool js_ast_operator(JsReductionForm form, JsTokenKind token, JsOperator* op) {
    switch (form) {
    case JS_REDUCTION_BINARY:
        switch (token) {
        case JS_TOK_PLUS: *op = OPERATOR_ADD; return true;
        case JS_TOK_MINUS: *op = OPERATOR_SUB; return true;
        case JS_TOK_STAR: *op = OPERATOR_MUL; return true;
        case JS_TOK_SLASH: *op = OPERATOR_DIV; return true;
        case JS_TOK_PERCENT: *op = OPERATOR_MOD; return true;
        case JS_TOK_EXP: *op = OPERATOR_JS_EXP; return true;
        case JS_TOK_AMP: *op = OPERATOR_JS_BIT_AND; return true;
        case JS_TOK_PIPE: *op = OPERATOR_JS_BIT_OR; return true;
        case JS_TOK_CARET: *op = OPERATOR_JS_BIT_XOR; return true;
        case JS_TOK_LSHIFT: *op = OPERATOR_JS_LSHIFT; return true;
        case JS_TOK_RSHIFT: *op = OPERATOR_JS_RSHIFT; return true;
        case JS_TOK_URSHIFT: *op = OPERATOR_JS_URSHIFT; return true;
        case JS_TOK_AMP_AMP: *op = OPERATOR_AND; return true;
        case JS_TOK_PIPE_PIPE: *op = OPERATOR_OR; return true;
        case JS_TOK_NULLISH: *op = OPERATOR_JS_NULLISH_COALESCE; return true;
        case JS_TOK_EQUAL_EQUAL: *op = OPERATOR_EQ; return true;
        case JS_TOK_STRICT_EQUAL: *op = OPERATOR_JS_STRICT_EQ; return true;
        case JS_TOK_BANG_EQUAL: *op = OPERATOR_NE; return true;
        case JS_TOK_STRICT_BANG_EQUAL: *op = OPERATOR_JS_STRICT_NE; return true;
        case JS_TOK_LT: *op = OPERATOR_LT; return true;
        case JS_TOK_LTE: *op = OPERATOR_LE; return true;
        case JS_TOK_GT: *op = OPERATOR_GT; return true;
        case JS_TOK_GTE: *op = OPERATOR_GE; return true;
        case JS_TOK_IN: *op = OPERATOR_IN; return true;
        case JS_TOK_INSTANCEOF: *op = OPERATOR_JS_INSTANCEOF; return true;
        default: return false;
        }
    case JS_REDUCTION_ASSIGNMENT:
        switch (token) {
        case JS_TOK_EQUAL: *op = OPERATOR_ASSIGN; return true;
        case JS_TOK_PLUS_EQUAL: *op = OPERATOR_JS_ADD_ASSIGN; return true;
        case JS_TOK_MINUS_EQUAL: *op = OPERATOR_JS_SUB_ASSIGN; return true;
        case JS_TOK_STAR_EQUAL: *op = OPERATOR_JS_MUL_ASSIGN; return true;
        case JS_TOK_SLASH_EQUAL: *op = OPERATOR_JS_DIV_ASSIGN; return true;
        case JS_TOK_PERCENT_EQUAL: *op = OPERATOR_JS_MOD_ASSIGN; return true;
        case JS_TOK_EXP_EQUAL: *op = OPERATOR_JS_EXP_ASSIGN; return true;
        case JS_TOK_AMP_EQUAL: *op = OPERATOR_JS_BIT_AND_ASSIGN; return true;
        case JS_TOK_PIPE_EQUAL: *op = OPERATOR_JS_BIT_OR_ASSIGN; return true;
        case JS_TOK_CARET_EQUAL: *op = OPERATOR_JS_BIT_XOR_ASSIGN; return true;
        case JS_TOK_LSHIFT_EQUAL: *op = OPERATOR_JS_LSHIFT_ASSIGN; return true;
        case JS_TOK_RSHIFT_EQUAL: *op = OPERATOR_JS_RSHIFT_ASSIGN; return true;
        case JS_TOK_URSHIFT_EQUAL: *op = OPERATOR_JS_URSHIFT_ASSIGN; return true;
        case JS_TOK_AMP_AMP_EQUAL: *op = OPERATOR_JS_AND_ASSIGN; return true;
        case JS_TOK_PIPE_PIPE_EQUAL: *op = OPERATOR_JS_OR_ASSIGN; return true;
        case JS_TOK_NULLISH_EQUAL: *op = OPERATOR_JS_NULLISH_ASSIGN; return true;
        default: return false;
        }
    case JS_REDUCTION_POSTFIX:
        if (token != JS_TOK_PLUS_PLUS && token != JS_TOK_MINUS_MINUS) return false;
        [[fallthrough]];
    case JS_REDUCTION_PREFIX:
        switch (token) {
        case JS_TOK_PLUS: *op = OPERATOR_POS; return true;
        case JS_TOK_MINUS: *op = OPERATOR_NEG; return true;
        case JS_TOK_BANG: *op = OPERATOR_NOT; return true;
        case JS_TOK_TILDE: *op = OPERATOR_JS_BIT_NOT; return true;
        case JS_TOK_TYPEOF: *op = OPERATOR_JS_TYPEOF; return true;
        case JS_TOK_VOID: *op = OPERATOR_JS_VOID; return true;
        case JS_TOK_DELETE: *op = OPERATOR_JS_DELETE; return true;
        case JS_TOK_PLUS_PLUS: *op = OPERATOR_JS_INCREMENT; return true;
        case JS_TOK_MINUS_MINUS: *op = OPERATOR_JS_DECREMENT; return true;
        default: return false;
        }
    default: return false;
    }
}

static JsAstNode* js_c_leaf(JsAstBuilder* builder, const JsParseReduction* reduction) {
    if (!builder || !reduction) return NULL;
    StrView source;
    if (!js_c_source_slice(builder, reduction->span, &source)) return NULL;

    const JsTokenKind kind = reduction->introducer.kind;
    if (kind == JS_TOK_REGEXP) {
        return build_js_regex_from_source(builder->transpiler, source, reduction->span);
    }
    if (kind == JS_TOK_TEMPLATE) {
        return build_js_template_from_source(builder->transpiler, source, reduction->span);
    }

    // binding and property positions can turn a literal keyword into a name.
    bool binding = (reduction->flags & JS_REDUCTION_FLAG_BINDING) &&
        reduction->kind != JS_REDUCE_PATTERN &&
        kind != JS_TOK_LBRACKET && kind != JS_TOK_LBRACE;
    bool property = (reduction->flags & JS_REDUCTION_FLAG_PROPERTY) &&
        kind != JS_TOK_NUMBER && kind != JS_TOK_BIGINT && kind != JS_TOK_STRING;
    if (binding || property || js_parser_token_is_name(kind)) {
        return build_js_identifier_from_source(builder->transpiler, source, reduction->span);
    }
    return build_js_literal_from_source(builder->transpiler, kind, source, reduction->span);
}

JsAstNode* js_build_pattern(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_TOKEN: {
        if (nodes.count != 0) return NULL;
        return js_c_leaf(builder, reduction);
    }
    case JS_REDUCTION_HOLE: {
        if (nodes.count != 0) return NULL;
        return build_js_pattern_hole(builder->transpiler,
            reduction->span);
    }
    case JS_REDUCTION_ASSIGNMENT: {
        if (nodes.count != 2) return NULL;
        JsAstNode* left = nodes[0];
        JsAstNode* right = nodes[1];
        return build_js_assignment_pattern_from_children(
            builder->transpiler, reduction->span, left, right);
    }
    case JS_REDUCTION_SPREAD: {
        if (nodes.count != 1) return NULL;
        JsAstNode* argument = nodes[0];
        return build_js_rest_pattern_from_child(builder->transpiler,
            reduction->span, argument,
            (reduction->flags & JS_REDUCTION_FLAG_PROPERTY) != 0);
    }
    case JS_REDUCTION_PROPERTY: {
        if (nodes.count != 2) return NULL;
        return build_js_pattern_property_from_children(
            builder->transpiler, reduction->span, nodes[0], nodes[1],
            (reduction->flags & JS_REDUCTION_FLAG_COMPUTED) != 0,
            (reduction->flags & JS_REDUCTION_FLAG_SHORTHAND) != 0);
    }
    case JS_REDUCTION_ARRAY:
    case JS_REDUCTION_OBJECT: {
        JsAstNode* list = nodes.link(0, nodes.count);
        JsAstNode* pattern = reduction->form == JS_REDUCTION_ARRAY
            ? build_js_pattern_array_from_list(builder->transpiler,
                reduction->span, list, nodes.count)
            : build_js_pattern_object_from_list(builder->transpiler,
                reduction->span, list, nodes.count);
        return pattern;
    }
    default:
        return NULL;
    }
}

JsAstNode* js_build_expression(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_TOKEN: {
        if (nodes.count != 0) return NULL;
        if (reduction->introducer.kind == JS_TOK_NEW &&
                reduction->operator_token.kind != JS_TOK_EOF) {
            JsAstNode* target = build_js_new_target_from_span(
                builder->transpiler, reduction->span);
            return target;
        }
        return js_c_leaf(builder, reduction);
    }
    case JS_REDUCTION_HOLE: {
        if (nodes.count != 0) return NULL;
        return build_js_array_hole(builder->transpiler,
            reduction->span);
    }
    case JS_REDUCTION_TEMPLATE_PART: {
        if (nodes.count != 0) return NULL;
        StrView source;
        if (!js_c_source_slice(builder, reduction->span, &source)) {
            return NULL;
        }
        return build_js_template_element_from_source(
            builder->transpiler, source, reduction->span,
            (reduction->flags & JS_REDUCTION_FLAG_TEMPLATE_TAIL) != 0);
    }
    case JS_REDUCTION_TEMPLATE: {
        JsAstNode* parts = nodes.link(0, nodes.count);
        return build_js_template_from_parts(builder->transpiler,
            reduction->span, parts, nodes.count);
    }
    case JS_REDUCTION_TAGGED_TEMPLATE: {
        if (nodes.count != 2) return NULL;
        JsAstNode* tag = nodes[0];
        JsAstNode* quasi = nodes[1];
        return build_js_tagged_template_from_children(
            builder->transpiler, reduction->span, tag, quasi);
    }
    case JS_REDUCTION_OBJECT_METHOD: {
        if (nodes.count < 2) return NULL;
        JsAstNode* params = nodes.link(1, nodes.count - 1);
        return build_js_object_method_from_children(
            builder->transpiler, reduction->span, nodes[0], params,
            nodes[nodes.count - 1], reduction->flags);
    }
    case JS_REDUCTION_BINARY:
    case JS_REDUCTION_ASSIGNMENT: {
        if (nodes.count != 2) return NULL;
        JsTokenKind token = reduction->operator_token.kind;
        bool binary = reduction->form == JS_REDUCTION_BINARY;
        if (binary && (token == JS_TOK_AS || token == JS_TOK_SATISFIES)) {
            return js_build_ts_expression(reduction, nodes);
        }
        JsOperator op;
        if (!js_ast_operator(reduction->form, token, &op)) return NULL;
        return binary
            ? build_js_binary_from_children(builder->transpiler,
                reduction->span, op, nodes[0], nodes[1])
            : build_js_assignment_from_children(builder->transpiler,
                reduction->span, op, nodes[0], nodes[1]);
    }
    case JS_REDUCTION_PREFIX:
    case JS_REDUCTION_POSTFIX: {
        JsTokenKind token = reduction->operator_token.kind;
        bool prefix = reduction->form == JS_REDUCTION_PREFIX;
        if (prefix && token == JS_TOK_YIELD && nodes.count <= 1)
            return build_js_yield_from_child(builder->transpiler, reduction->span,
                nodes.optional(0), (reduction->flags & JS_REDUCTION_FLAG_YIELD_DELEGATE) != 0);
        if (nodes.count != 1) return NULL;
        if (prefix && token == JS_TOK_AWAIT)
            return build_js_await_from_child(builder->transpiler, reduction->span, nodes[0]);
        JsOperator op;
        if (!js_ast_operator(reduction->form, token, &op)) return NULL;
        return build_js_unary_from_child(builder->transpiler,
            reduction->span, op, nodes[0], prefix);
    }
    case JS_REDUCTION_CALL:
    case JS_REDUCTION_NEW: {
        if (!nodes.count) return NULL;
        bool call = reduction->form == JS_REDUCTION_CALL;
        return build_js_call_from_children(builder->transpiler, reduction->span,
            call ? AST_NODE_CALL_EXPR : AST_NODE_NEW_EXPR, nodes[0], nodes.link(1, nodes.count),
            call && (reduction->flags & JS_REDUCTION_FLAG_OPTIONAL));
    }
    case JS_REDUCTION_SEQUENCE: {
        if (nodes.count != 2) return NULL;
        JsAstNode* left = nodes[0];
        JsAstNode* right = nodes[1];
        JsSequenceNode* sequence = NULL;
        if (left && left->node_type == AST_NODE_SEQ) {
            sequence = (JsSequenceNode*)left;
            JsAstNode* tail = nodes.values[0].sequence_tail;
            if (!tail) return NULL;
            tail->next = right;
            sequence->length++;
            sequence->source_span = reduction->span;
        } else {
            left->next = right;
            JsAstNode* list = build_js_sequence_from_list(builder->transpiler,
                reduction->span, left, 2);
            if (!list) return NULL;
            sequence = (JsSequenceNode*)list;
        }
        return (JsAstNode*)sequence;
    }
    case JS_REDUCTION_CONDITIONAL: {
        if (nodes.count != 3) return NULL;
        return build_js_conditional_from_children(
            builder->transpiler, reduction->span, nodes[0], nodes[1], nodes[2]);
    }
    case JS_REDUCTION_PROPERTY: {
        if (!nodes.arity(1, 2)) return NULL;
        JsAstNode* value = nodes.count == 2 ? nodes[1] : nodes[0];
        return build_js_property_from_children(
            builder->transpiler, reduction->span, nodes[0], value,
            (reduction->flags & JS_REDUCTION_FLAG_COMPUTED) != 0,
            (reduction->flags & JS_REDUCTION_FLAG_SHORTHAND) != 0);
    }
    case JS_REDUCTION_SPREAD: {
        if (nodes.count != 1) return NULL;
        JsAstNode* argument = nodes[0];
        return build_js_spread_from_child(builder->transpiler,
            reduction->span, argument);
    }
    case JS_REDUCTION_OBJECT: {
        for (uint32_t i = 0; i < nodes.count; i++) {
            if (nodes[i] && nodes[i]->node_type == AST_NODE_SPREAD) {
                mark_js_object_spread(builder->transpiler, nodes[i]);
            }
        }
        JsAstNode* properties = nodes.link(0, nodes.count);
        return build_js_object_from_list(builder->transpiler,
            reduction->span, properties, nodes.count);
    }
    case JS_REDUCTION_MEMBER:
    case JS_REDUCTION_SUBSCRIPT: {
        if (nodes.count != 2) return NULL;
        return build_js_member_from_children(builder->transpiler,
            reduction->span, nodes[0], nodes[1],
            reduction->form == JS_REDUCTION_SUBSCRIPT ||
                (reduction->flags & JS_REDUCTION_FLAG_COMPUTED) != 0,
            (reduction->flags & JS_REDUCTION_FLAG_OPTIONAL) != 0);
    }
    case JS_REDUCTION_ARRAY: {
        JsAstNode* elements = nodes.link(0, nodes.count);
        return build_js_array_from_list(builder->transpiler,
            reduction->span, elements, nodes.count);
    }
    default:
        return NULL;
    }
}
