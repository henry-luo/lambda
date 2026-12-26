#include "js_ast_builder.hpp"
#include "lib/log.h"

JsAstNode* js_build_statement(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_FOR: {
        uint32_t clause_count =
            ((reduction->flags & JS_REDUCTION_FLAG_FOR_INIT) ? 1u : 0u) +
            ((reduction->flags & JS_REDUCTION_FLAG_FOR_TEST) ? 1u : 0u) +
            ((reduction->flags & JS_REDUCTION_FLAG_FOR_UPDATE) ? 1u : 0u);
        if (!nodes.arity(clause_count, clause_count + 1u)) return NULL;
        uint32_t index = 0;
        JsAstNode* init = NULL;
        JsAstNode* test = NULL;
        JsAstNode* update = NULL;
        if (reduction->flags & JS_REDUCTION_FLAG_FOR_INIT) init = nodes[index++];
        if (reduction->flags & JS_REDUCTION_FLAG_FOR_TEST) test = nodes[index++];
        if (reduction->flags & JS_REDUCTION_FLAG_FOR_UPDATE) update = nodes[index++];
        JsAstNode* body = index < nodes.count ? nodes[index] : NULL;
        return build_js_for_from_children(builder->transpiler,
            reduction->span, init, test, update, body);
    }
    case JS_REDUCTION_FOR_IN:
    case JS_REDUCTION_FOR_OF: {
        if (!nodes.arity(2, 3)) return NULL;
        int kind = JS_VAR_VAR;
        bool declares_binding =
            (reduction->flags & JS_REDUCTION_FLAG_FOR_DECLARATION) != 0;
        if (nodes[0]->node_type == AST_NODE_VAR_STAM) {
            kind = ((JsVariableDeclarationNode*)nodes[0])->kind;
            declares_binding = true;
        }
        return build_js_for_of_from_children(builder->transpiler,
            reduction->span, nodes[0], nodes[1],
            nodes.optional(2), kind,
            declares_binding,
            (reduction->flags & JS_REDUCTION_FLAG_FOR_AWAIT) != 0,
            reduction->form == JS_REDUCTION_FOR_IN);
    }
    case JS_REDUCTION_CASE: {
        bool is_default = (reduction->flags & JS_REDUCTION_FLAG_DEFAULT) != 0;
        if (nodes.count < (is_default ? 0u : 1u)) return NULL;
        JsAstNode* test = is_default ? NULL : nodes[0];
        uint32_t statement_start = is_default ? 0u : 1u;
        JsAstNode* consequent = nodes.link(statement_start, nodes.count, JsListKind::Statements);
        return build_js_switch_case_from_children(
            builder->transpiler, reduction->span, test, consequent, is_default);
    }
    case JS_REDUCTION_SWITCH: {
        if (nodes.count < 1) return NULL;
        JsAstNode* cases = nodes.link(1, nodes.count);
        return build_js_switch_from_children(builder->transpiler,
            reduction->span, nodes[0], cases, nodes.count - 1);
    }
    case JS_REDUCTION_CATCH: {
        if (!nodes.arity(1, 2)) return NULL;
        JsAstNode* parameter = (reduction->flags & JS_REDUCTION_FLAG_CATCH_PARAM)
            ? nodes[0] : NULL;
        JsAstNode* body = nodes[nodes.count - 1];
        return build_js_catch_from_children(builder->transpiler,
            reduction->span, parameter, body);
    }
    case JS_REDUCTION_TRY: {
        uint32_t expected = 1 +
            ((reduction->flags & JS_REDUCTION_FLAG_TRY_HANDLER) ? 1u : 0u) +
            ((reduction->flags & JS_REDUCTION_FLAG_TRY_FINALIZER) ? 1u : 0u);
        if (nodes.count != expected) return NULL;
        uint32_t index = 0;
        JsAstNode* block = nodes[index++];
        JsAstNode* handler = (reduction->flags & JS_REDUCTION_FLAG_TRY_HANDLER)
            ? nodes[index++] : NULL;
        JsAstNode* finalizer = (reduction->flags & JS_REDUCTION_FLAG_TRY_FINALIZER)
            ? nodes[index++] : NULL;
        return build_js_try_from_children(builder->transpiler,
            reduction->span, block, handler, finalizer);
    }
    case JS_REDUCTION_STATEMENT_WRAPPER: {
        if (nodes.count != 1) return NULL;
        return nodes[0];
    }
    case JS_REDUCTION_EXPRESSION_STATEMENT: {
        if (nodes.count != 1) return NULL;
        JsAstNode* expression = nodes[0];
        if (expression && expression->node_type == AST_NODE_MAP &&
                expression->source_span.start_byte == reduction->span.start_byte) {
            JsAstNode* block = build_js_statement_block_from_object(
                builder->transpiler, reduction->span, expression);
            if (block) return block;
        }
        return build_js_expression_statement_from_child(
            builder->transpiler, reduction->span, expression);
    }
    case JS_REDUCTION_IF: {
        if (!nodes.arity(1, 3)) return NULL;
        bool empty_consequent =
            (reduction->child_flags & JS_REDUCTION_CHILD_EMPTY_CONSEQUENT) != 0;
        JsAstNode* consequent = empty_consequent ? NULL : nodes.optional(1);
        JsAstNode* alternate = empty_consequent
            ? (nodes.optional(1))
            : (nodes.optional(2));
        return build_js_if_from_children(builder->transpiler,
            reduction->span, nodes[0], consequent, alternate);
    }
    case JS_REDUCTION_WHILE:
    case JS_REDUCTION_DO_WHILE: {
        if (!nodes.arity(1, 2)) return NULL;
        bool post = reduction->form == JS_REDUCTION_DO_WHILE;
        if (post && nodes.count == 1 &&
                !(reduction->child_flags & JS_REDUCTION_CHILD_MISSING_BODY)) return NULL;
        return build_js_while_from_children(builder->transpiler, reduction->span,
            post ? LOOP_FORM_DO_WHILE : LOOP_FORM_WHILE,
            post ? nodes[nodes.count - 1] : nodes[0],
            nodes.count == 2 ? nodes[post ? 0 : 1] : NULL);
    }
    case JS_REDUCTION_RETURN: {
        if (nodes.count > 1) return NULL;
        return build_js_return_from_child(builder->transpiler,
            reduction->span, nodes.optional(0));
    }
    case JS_REDUCTION_THROW: {
        if (nodes.count != 1) return NULL;
        JsAstNode* argument = nodes[0];
        return build_js_throw_from_child(builder->transpiler,
            reduction->span, argument);
    }
    case JS_REDUCTION_BREAK:
    case JS_REDUCTION_CONTINUE: {
        if (nodes.count != 0) return NULL;
        StrView label = {NULL, 0};
        if (reduction->operator_token.kind != JS_TOK_EOF &&
                !js_c_source_slice(builder, reduction->operator_token.span,
                    &label)) return NULL;
        return build_js_break_continue(builder->transpiler,
            reduction->span, reduction->form == JS_REDUCTION_CONTINUE, label);
    }
    case JS_REDUCTION_LABELED: {
        if (nodes.count > 1) return NULL;
        JsAstNode* body = NULL;
        if (nodes.count) body = nodes[0];
        StrView label;
        if (!js_c_source_slice(builder, reduction->operator_token.span, &label)) {
            return NULL;
        }
        return build_js_labeled_from_child(
            builder->transpiler, reduction->span, label, body);
    }
    case JS_REDUCTION_WITH: {
        if (!nodes.arity(1, 2)) return NULL;
        JsAstNode* object = NULL;
        JsAstNode* body = NULL;
        object = nodes[0];
        if (nodes.count == 2) body = nodes[1];
        return build_js_with_from_children(
            builder->transpiler, reduction->span, object, body);
    }
    default:
        return NULL;
    }
}
