#include "js_ast_builder.hpp"
#include "lib/log.h"

static int js_c_variable_kind(JsTokenKind kind) {
    switch (kind) {
    case JS_TOK_LET: return JS_VAR_LET;
    case JS_TOK_CONST: return JS_VAR_CONST;
    case JS_TOK_VAR: return JS_VAR_VAR;
    default: return -1;
    }
}

// annotations are erased for fields. declarators and parameters retain the type.
struct JsBindingChildren {
    Type* annotation = NULL;
    JsAstNode* value = NULL;

    bool read(JsAstChildren nodes) {
        if (!nodes.arity(1, 3)) return false;
        for (uint32_t i = 1; i < nodes.count; i++) {
            if (js_c_is_ts_type_node(nodes[i])) annotation = js_c_type_fact(nodes[i]);
            else if (!value) value = nodes[i];
            else return false;
        }
        return true;
    }
};

JsAstNode* js_build_declaration(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_DECLARATOR: {
        JsBindingChildren binding;
        if (!binding.read(nodes)) return NULL;
        return build_js_declarator_from_children(builder->transpiler,
            reduction->span, nodes[0], binding.value, binding.annotation);
    }
    case JS_REDUCTION_VARIABLE_DECLARATION: {
        int kind = js_c_variable_kind(reduction->introducer.kind);
        if (kind < 0) return NULL;
        JsAstNode* declarations = nodes.link(0, nodes.count);
        return build_js_variable_declaration_from_list(
            builder->transpiler, reduction->span, declarations,
            nodes.count, kind);
    }
    case JS_REDUCTION_PARAMETER: {
        JsBindingChildren binding;
        if (!binding.read(nodes)) return NULL;
        JsAstNode* pattern = nodes[0];
        JsTranspiler* tp = builder->transpiler;
        if (reduction->flags & JS_REDUCTION_FLAG_SPREAD) {
            if (binding.value) return NULL;
            pattern = build_js_rest_pattern_from_child(tp, reduction->span, pattern, false);
            if (!pattern) return NULL;
        }
        if (binding.annotation)
            return ts_build_parameter(tp, reduction, pattern, binding.annotation, binding.value);
        if (binding.value)
            return build_js_assignment_pattern_from_children(tp, reduction->span, pattern, binding.value);
        if ((reduction->flags & JS_REDUCTION_FLAG_OPTIONAL) && pattern->node_type == AST_NODE_IDENT)
            pattern->type = js_set_type_any(tp, ANY_OPEN_PARAM);
        return pattern;
    }
    case JS_REDUCTION_IMPORT_SPECIFIER: {
        if (!nodes.arity(1, 2)) return NULL;
        return build_js_import_specifier_from_children(
            builder->transpiler, reduction->span, nodes[0],
            nodes.optional(1));
    }
    case JS_REDUCTION_IMPORT: {
        if (nodes.count < 1) return NULL;
        uint32_t source_index = nodes.count - 1;
        uint32_t index = 0;
        JsAstNode* default_name = NULL;
        JsAstNode* namespace_name = NULL;
        if (reduction->flags & JS_REDUCTION_FLAG_IMPORT_DEFAULT) {
            if (index >= source_index) return NULL;
            default_name = nodes[index++];
        }
        if (reduction->flags & JS_REDUCTION_FLAG_IMPORT_NAMESPACE) {
            if (index >= source_index) return NULL;
            namespace_name = nodes[index++];
        }
        AstChain specifiers;
        while (index < source_index) {
            JsAstNode* item = nodes[index++];
            if (!item || item->node_type != AST_NODE_IMPORT_SPECIFIER) {
                return NULL;
            }
            specifiers.append(item);
        }
        return build_js_import_from_children(
            builder->transpiler, reduction->span, nodes[source_index],
            default_name, namespace_name, specifiers.head);
    }
    case JS_REDUCTION_EXPORT_SPECIFIER: {
        if (!nodes.arity(1, 2)) return NULL;
        return build_js_export_specifier_from_children(
            builder->transpiler, reduction->span, nodes[0],
            nodes.optional(1));
    }
    case JS_REDUCTION_EXPORT: {
        uint32_t minimum = (reduction->flags & JS_REDUCTION_FLAG_EXPORT_SOURCE) ? 1u : 0u;
        if (nodes.count < minimum) return NULL;
        uint32_t source_index = (reduction->flags & JS_REDUCTION_FLAG_EXPORT_SOURCE)
            ? nodes.count - 1 : nodes.count;
        JsAstNode* declaration = NULL;
        AstChain specifiers;
        for (uint32_t i = 0; i < source_index; i++) {
            JsAstNode* item = nodes[i];
            if (!item) return NULL;
            if (item->node_type == AST_NODE_EXPORT_SPECIFIER) {
                specifiers.append(item);
            } else if (!declaration) {
                declaration = item;
            } else {
                return NULL;
            }
        }
        JsAstNode* source = source_index < nodes.count
            ? nodes[source_index] : NULL;
        return build_js_export_from_children(
            builder->transpiler, reduction->span, declaration, specifiers.head,
            source, reduction->flags);
    }
    default:
        return NULL;
    }
}

JsAstNode* js_build_class_member(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_CLASS_BODY: {
        JsAstNode* members = nodes.link(0, nodes.count);
        return build_js_block_from_list(builder->transpiler, reduction->span, members);
    }
    case JS_REDUCTION_METHOD: {
        if (nodes.count < 2) return NULL;
        uint32_t body_index = nodes.count - 1;
        JsAstNode* return_type = NULL;
        if (body_index > 1 && js_c_is_ts_type_node(nodes[body_index - 1]) &&
                !js_c_is_type_parameters(nodes[body_index - 1])) {
            return_type = nodes[--body_index];
        }
        JsAstNode* params = nodes.link(1, body_index, JsListKind::Parameters);
        JsAstNode* method = build_js_method_from_children(builder->transpiler,
            reduction->span, nodes[0], params,
            nodes[nodes.count - 1], reduction->flags);
        if (method && !builder->transpiler->strict_js) {
            if (!ts_lower_parameter_properties(builder, (JsMethodDefinitionNode*)method)) return NULL;
            // TypeScript method bodies include the same trailing trivia as the
            // enclosing method in the reference AST.
            JsAstNode* body = ((JsMethodDefinitionNode*)method)->body;
            if (body) body->source_span.end_byte = reduction->span.end_byte;
        }
        if (method && return_type) {
            ((JsMethodDefinitionNode*)method)->declared_return_type =
                js_c_type_fact(return_type);
        }
        return method;
    }
    case JS_REDUCTION_FIELD: {
        JsBindingChildren binding;
        if (!binding.read(nodes)) return NULL;
        return build_js_field_from_children(builder->transpiler,
            reduction->span, nodes[0], binding.value, reduction->flags);
    }
    case JS_REDUCTION_STATIC_BLOCK: {
        if (nodes.count != 1) return NULL;
        JsAstNode* body = nodes[0];
        return build_js_static_block_from_child(builder->transpiler,
            reduction->span, body);
    }
    default:
        return NULL;
    }
}

JsAstNode* js_build_definition(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_FUNCTION:
    case JS_REDUCTION_ARROW: {
        bool arrow = reduction->form == JS_REDUCTION_ARROW;
        uint32_t minimum = arrow ? 1 :
            ((reduction->flags & JS_REDUCTION_FLAG_NAMED) ? 2 : 1);
        if (nodes.count < minimum) return NULL;
        uint32_t body_index = nodes.count - 1;
        if (!nodes[body_index] || (!arrow &&
                nodes[body_index]->node_type != AST_NODE_BLOCK)) {
            return NULL;
        }
        JsAstNode* return_type = NULL;
        if (body_index > 0 && js_c_is_ts_type_node(nodes[body_index - 1]) &&
                !js_c_is_type_parameters(nodes[body_index - 1])) {
            return_type = nodes[--body_index];
        }
        JsAstNode* name = NULL;
        uint32_t parameter_start = 0;
        if (!arrow && (reduction->flags & JS_REDUCTION_FLAG_NAMED)) {
            name = nodes[0];
            parameter_start = 1;
        }
        JsAstNode* params = nodes.link(parameter_start, body_index, JsListKind::Parameters);
        // anonymous default exports are hoisted declarations too.
        bool declaration = (reduction->flags & JS_REDUCTION_FLAG_DECLARATION) != 0;
        return build_js_function_from_children(builder->transpiler,
            reduction->span, name, params, nodes[nodes.count - 1], js_c_type_fact(return_type),
            (reduction->flags & 1u) != 0, (reduction->flags & 2u) != 0, declaration, arrow);
    }
    case JS_REDUCTION_CLASS: {
        uint32_t expected = 1 +
            ((reduction->flags & JS_REDUCTION_FLAG_NAMED) ? 1u : 0u) +
            ((reduction->flags & JS_REDUCTION_FLAG_SUPER) ? 1u : 0u);
        if (!nodes.arity(expected, expected + 1u)) return NULL;
        uint32_t index = 0;
        JsAstNode* name = NULL;
        JsAstNode* superclass = NULL;
        if (reduction->flags & JS_REDUCTION_FLAG_NAMED) name = nodes[index++];
        if (index < nodes.count &&
                js_c_is_type_parameters(nodes[index])) index++;
        if (reduction->flags & JS_REDUCTION_FLAG_SUPER) superclass = nodes[index++];
        if (index + 1 != nodes.count) return NULL;
        return build_js_class_from_children(
            builder->transpiler, reduction->span, name, superclass, nodes[index],
            (reduction->flags & JS_REDUCTION_FLAG_DECLARATION) != 0);
    }
    default:
        return NULL;
    }
}
