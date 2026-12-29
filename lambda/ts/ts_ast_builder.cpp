#include "../js/js_ast_builder.hpp"
#include "lib/log.h"

#include "ts_type_parser.hpp"

static JsAstNode* js_c_discard_type_fact(JsAstNode* type_fact,
        SourceSpan declaration_span) {
    if (!type_fact) return NULL;
    type_fact->node_type = AST_NODE_NULL;
    type_fact->source_span = declaration_span;
    type_fact->next = NULL;
    return type_fact;
}

static JsAstNode* js_c_make_enum_number(JsAstBuilder* builder, SourceSpan span,
        int value) {
    JsLiteralNode* literal = (JsLiteralNode*)alloc_js_ast_node_span(
        builder->transpiler, AST_NODE_LITERAL, span, sizeof(JsLiteralNode));
    if (!literal) return NULL;
    literal->literal_type = AST_LITERAL_NUMBER;
    literal->value.number_value = (double)value;
    literal->type = &TYPE_INT;
    return (JsAstNode*)literal;
}

static JsAstNode* ts_make_identifier(JsAstBuilder* builder,
        SourceSpan span, String* name) {
    JsIdentifierNode* identifier = (JsIdentifierNode*)alloc_js_ast_node_span(
        builder->transpiler, AST_NODE_IDENT, span, sizeof(JsIdentifierNode));
    if (identifier) identifier->name = name;
    return (JsAstNode*)identifier;
}

static JsAstNode* ts_make_declaration(JsAstBuilder* builder, SourceSpan span,
        String* name, int kind, JsAstNode* init) {
    JsTranspiler* tp = builder->transpiler;
    JsAstNode* id = ts_make_identifier(builder, span, name);
    if (!id) return NULL;
    if (init) id->type = init->type;
    JsAstNode* item = build_js_declarator_from_children(tp, span, id, init, NULL);
    return item ? build_js_variable_declaration_from_list(tp, span, item, 1, kind) : NULL;
}

static JsAstNode* ts_make_assignment_statement(JsTranspiler* tp, SourceSpan span,
        JsAstNode* target, JsAstNode* value) {
    JsAstNode* assignment = build_js_assignment_from_children(tp, span,
        OPERATOR_ASSIGN, target, value);
    return build_js_expression_statement_from_child(tp, span, assignment);
}

// A TS enum has a JavaScript runtime value. Construct that value directly so
// the published tree never needs a second TS-to-JS rewrite or fact rebuild.
static JsAstNode* js_c_lower_ts_enum(JsAstBuilder* builder,
        SourceSpan span, String* name, JsAstChildren members, int member_count) {
    if (!builder || !name) return NULL;
    JsObjectNode* object = (JsObjectNode*)alloc_js_ast_node_span(
        builder->transpiler, AST_NODE_MAP, span,
        sizeof(JsObjectNode));
    if (!object) return NULL;
    object->type = &TYPE_MAP;

    AstChain properties;
    for (int i = 0; i < member_count; i++) {
        JsPropertyNode* property = (JsPropertyNode*)members[i];
        if (!property || property->node_type != AST_NODE_PROPERTY ||
                !property->key || property->key->node_type != AST_NODE_IDENT) {
            return NULL;
        }
        JsIdentifierNode* key = (JsIdentifierNode*)property->key;
        key->type = &TYPE_STRING;
        property->computed = false;
        property->method = false;
        property->type = property->value ? property->value->type : &TYPE_ANY;
        properties.append((JsAstNode*)property);
    }

    for (int i = 0; i < member_count; i++) {
        JsPropertyNode* member = (JsPropertyNode*)members[i];
        if (!member || !member->key ||
                member->key->node_type != AST_NODE_IDENT ||
                !member->value || member->value->node_type != AST_NODE_LITERAL) {
            continue;
        }
        JsLiteralNode* member_value = (JsLiteralNode*)member->value;
        if (member_value->literal_type != AST_LITERAL_NUMBER ||
                member_value->value.number_value < 0) continue;
        String* member_name = ((JsIdentifierNode*)member->key)->name;
        if (!member_name) continue;
        JsPropertyNode* property = (JsPropertyNode*)alloc_js_ast_node_span(
            builder->transpiler, AST_NODE_PROPERTY, span,
            sizeof(JsPropertyNode));
        JsLiteralNode* key = (JsLiteralNode*)alloc_js_ast_node_span(
            builder->transpiler, AST_NODE_LITERAL, span,
            sizeof(JsLiteralNode));
        JsLiteralNode* value = (JsLiteralNode*)alloc_js_ast_node_span(
            builder->transpiler, AST_NODE_LITERAL, span,
            sizeof(JsLiteralNode));
        if (!property || !key || !value) return NULL;
        key->literal_type = AST_LITERAL_NUMBER;
        key->value.number_value = member_value->value.number_value;
        key->type = &TYPE_INT;
        value->literal_type = AST_LITERAL_STRING;
        value->value.string_value = member_name;
        value->type = &TYPE_STRING;
        property->key = (JsAstNode*)key;
        property->value = (JsAstNode*)value;
        property->type = &TYPE_STRING;
        properties.append((JsAstNode*)property);
    }

    object->properties = properties.head;
    return ts_make_declaration(builder, span, name, JS_VAR_CONST, object);
}

// Decorators affect a class value, so emit the ordinary JavaScript binding and
// assignments before the tree is indexed instead of preserving decorator nodes
// for a later AST rewrite.
static JsAstNode* js_c_lower_decorated_class(JsAstBuilder* builder,
        JsAstChildren decorators, uint32_t decorator_count,
        JsAstNode* class_node) {
    if (!builder || !class_node ||
            (class_node->node_type != AST_NODE_CLASS &&
             class_node->node_type != AST_NODE_CLASS_EXPR)) return NULL;
    JsClassNode* class_value = (JsClassNode*)class_node;
    if (!class_value->name) return NULL;
    SourceSpan span = class_node->source_span;
    class_value->node_type = AST_NODE_CLASS_EXPR;

    JsTranspiler* tp = builder->transpiler;
    AstChain statements;
    JsAstNode* declaration = ts_make_declaration(builder, span, class_value->name,
        JS_VAR_LET, class_node);
    if (!declaration) return NULL;
    statements.append(declaration);
    // each occurrence of the class name needs its own binding and index edge.
    for (uint32_t i = decorator_count; i > 0; i--) {
        JsAstNode* argument = ts_make_identifier(builder, span, class_value->name);
        JsAstNode* fallback = ts_make_identifier(builder, span, class_value->name);
        JsAstNode* target = ts_make_identifier(builder, span, class_value->name);
        if (!argument || !fallback || !target) return NULL;
        JsAstNode* call = build_js_call_from_children(tp, span, AST_NODE_CALL_EXPR,
            decorators[i - 1], argument, false);
        if (!call) return NULL;
        JsAstNode* value = build_js_binary_from_children(tp, span,
            OPERATOR_JS_NULLISH_COALESCE, call, fallback);
        JsAstNode* statement = ts_make_assignment_statement(tp, span, target, value);
        if (!statement) return NULL;
        statements.append(statement);
    }
    return statements.head;
}

static JsAstNode* ts_make_member_assignment(JsAstBuilder* builder,
        SourceSpan span, String* receiver, JsAstNode* property, JsAstNode* value) {
    JsAstNode* object = ts_make_identifier(builder, span, receiver);
    if (!object || !property || !value) return NULL;
    JsAstNode* member = build_js_member_from_children(builder->transpiler, span,
        object, property, false, false);
    return ts_make_assignment_statement(builder->transpiler, span, member, value);
}

// A TS namespace is emitted as the standard namespace IIFE before binding and
// indexing. This keeps its synthetic function in the same one-pass AST facts.
static JsAstNode* js_c_lower_ts_namespace(JsAstBuilder* builder,
        SourceSpan span, String* namespace_name, JsAstNode* statements) {
    if (!builder || !namespace_name) return NULL;
    JsTranspiler* tp = builder->transpiler;
    JsAstNode* namespace_declaration = ts_make_declaration(builder, span,
        namespace_name, JS_VAR_VAR, NULL);
    if (!namespace_declaration) return NULL;

    AstChain body_statements;
    for (JsAstNode* raw_statement = statements; raw_statement;) {
        JsAstNode* next = raw_statement->next;
        raw_statement->next = NULL;
        JsAstNode* statement = raw_statement;
        raw_statement = next;
        bool exported = statement->node_type == AST_NODE_EXPORT;
        if (exported) {
            statement = ((JsExportNode*)statement)->declaration;
            if (!statement) continue;
        }
        if (exported && statement->node_type == AST_NODE_FUNC) {
            JsFunctionNode* function = (JsFunctionNode*)statement;
            if (!function->name) return NULL;
            function->node_type = AST_NODE_FUNC_EXPR;
            JsAstNode* property = ts_make_identifier(builder, span,
                function->name);
            statement = ts_make_member_assignment(builder, span,
                namespace_name, property, (JsAstNode*)function);
        } else if (exported &&
                statement->node_type == AST_NODE_VAR_STAM) {
            JsVariableDeclarationNode* variables =
                (JsVariableDeclarationNode*)statement;
            for (JsAstNode* item = variables->declarations; item;
                    item = item->next) {
                JsVariableDeclaratorNode* declarator =
                    (JsVariableDeclaratorNode*)item;
                if (!declarator->id || !declarator->init) continue;
                JsAstNode* assignment = ts_make_member_assignment(builder,
                    span, namespace_name, declarator->id,
                    declarator->init);
                if (!assignment) return NULL;
                body_statements.append(assignment);
            }
            continue;
        }
        if (!statement) return NULL;
        body_statements.append_chain(statement);
    }

    JsAstNode* body = build_js_block_from_list(tp, span, body_statements.head);
    JsFunctionNode* function = (JsFunctionNode*)alloc_js_ast_node_span(
        builder->transpiler, AST_NODE_FUNC_EXPR, span,
        sizeof(JsFunctionNode));
    JsAstNode* parameter = ts_make_identifier(builder, span,
        namespace_name);
    JsAstNode* argument = ts_make_identifier(builder, span,
        namespace_name);
    JsAstNode* fallback_lhs = ts_make_identifier(builder, span,
        namespace_name);
    JsObjectNode* fallback_object = (JsObjectNode*)alloc_js_ast_node_span(
        builder->transpiler, AST_NODE_MAP, span,
        sizeof(JsObjectNode));
    if (!body || !function || !parameter || !argument || !fallback_lhs || !fallback_object)
        return NULL;
    function->params = parameter;
    function->body = body;
    JsAstNode* init = build_js_assignment_from_children(tp, span, OPERATOR_ASSIGN,
        fallback_lhs, fallback_object);
    JsAstNode* fallback = build_js_binary_from_children(tp, span, OPERATOR_OR, argument, init);
    JsAstNode* call = build_js_call_from_children(tp, span, AST_NODE_CALL_EXPR,
        function, fallback, false);
    JsAstNode* invocation = build_js_expression_statement_from_child(tp, span, call);
    if (!invocation) return NULL;
    namespace_declaration->next = invocation;
    return namespace_declaration;
}

static JsAstNode* js_c_build_ts_declaration(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren children) {
    // the grammar already consumed trivia and checked the identifier token.
    StrView token;
    if (!js_c_source_slice(builder, reduction->operator_token.span, &token)) return NULL;
    String* name = js_c_decode_identifier_name(builder->transpiler, token.str, token.length);
    if (!name) return NULL;

    if (reduction->introducer.kind == JS_TOK_TYPE) {
        if (reduction->child_count < 1) return NULL;
        JsAstNode* type_fact = NULL;
        for (uint32_t i = 0; i < reduction->child_count; i++) {
            if (!js_c_is_type_parameters(children[i]) && !type_fact)
                type_fact = children[i];
        }
        if (!type_fact || !js_c_is_ts_type_node(type_fact)) return NULL;
        Type* alias_type = js_c_type_fact(type_fact);
        ts_type_registry_add(builder->transpiler, name->chars,
            alias_type);
        return js_c_discard_type_fact(type_fact, reduction->span);
    }

    if (reduction->introducer.kind == JS_TOK_INTERFACE) {
        if (reduction->child_count < 1) return NULL;
        JsAstNode* body = children[reduction->child_count - 1];
        if (!body || !js_c_is_ts_type_node(body)) {
            return NULL;
        }
        for (uint32_t i = 0; i + 1 < reduction->child_count; i++) {
            if (js_c_is_type_parameters(children[i])) continue;
            if (!children[i] || !js_c_is_ts_type_node(children[i])) return NULL;
        }
        Type* interface_type = js_c_type_fact(body);
        if (interface_type && interface_type->type_id == LMD_TYPE_MAP) {
            ((TypeMap*)interface_type)->struct_name = name->chars;
        }
        ts_type_registry_add(builder->transpiler, name->chars,
            interface_type);
        return js_c_discard_type_fact(body, reduction->span);
    }

    if (reduction->introducer.kind == JS_TOK_ENUM) {
        int member_count = (int)reduction->child_count;
        if (member_count > 0) {
            int next_value = 0;
            bool next_value_valid = true;
            for (uint32_t i = 0; i < reduction->child_count; i++) {
                JsPropertyNode* member = (JsPropertyNode*)children[i];
                if (!member || member->node_type != AST_NODE_PROPERTY) {
                    return NULL;
                }
                if (member->value &&
                        member->value->node_type == AST_NODE_LITERAL) {
                    JsLiteralNode* literal = (JsLiteralNode*)member->value;
                    if (literal->literal_type == AST_LITERAL_NUMBER) {
                        int numeric_value = (int)literal->value.number_value;
                        member->value = js_c_make_enum_number(builder,
                            reduction->span, numeric_value);
                        if (!member->value) return NULL;
                        next_value = numeric_value + 1;
                        next_value_valid = true;
                    } else {
                        next_value_valid = false;
                    }
                } else if (!member->value && next_value_valid) {
                    member->value = js_c_make_enum_number(builder,
                        reduction->span, next_value++);
                    if (!member->value) return NULL;
                } else {
                    next_value_valid = false;
                }
            }
        }
        return js_c_lower_ts_enum(builder, reduction->span, name, children,
            member_count);
    }

    if (reduction->introducer.kind == JS_TOK_NAMESPACE ||
            reduction->introducer.kind == JS_TOK_MODULE) {
        if (reduction->child_count != 1 || !children[0] ||
                children[0]->node_type != AST_NODE_BLOCK) return NULL;
        JsBlockNode* block = (JsBlockNode*)children[0];
        return js_c_lower_ts_namespace(builder, reduction->span, name,
            block->statements);
    }
    return NULL;
}

JsAstNode* js_build_ts_type(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_TYPE_PARAMETER: {
        if (!nodes.arity(1, 2)) return NULL;
        for (uint32_t i = 0; i < nodes.count; i++) {
            if (!js_c_is_ts_type_node(nodes[i])) return NULL;
        }
        return nodes[0];
    }
    case JS_REDUCTION_TYPE_PARAMETERS: {
        if (!nodes.count) return NULL;
        for (uint32_t i = 0; i < nodes.count; i++) {
            if (!js_c_is_ts_type_node(nodes[i])) return NULL;
        }
        return js_c_discard_type_fact(nodes[0], reduction->span);
    }
    case JS_REDUCTION_TYPE: {
        if (nodes.count != 0) return NULL;
        StrView source;
        if (!js_c_source_slice(builder, reduction->span, &source)) {
            return NULL;
        }
        TsTypeFactNode* type = ts_parse_type_text(builder->transpiler, source.str,
            (int)source.length);
        if (type) type->source_span = reduction->span;
        return (JsAstNode*)type;
    }
    default:
        return NULL;
    }
}

JsAstNode* js_build_ts_declaration(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes) {
    switch (reduction->form) {
    case JS_REDUCTION_ENUM_MEMBER: {
        if (!nodes.arity(1, 2)) return NULL;
        if (!nodes[0] || nodes[0]->node_type != AST_NODE_IDENT) {
            return NULL;
        }
        JsPropertyNode* member = (JsPropertyNode*)alloc_js_ast_node_span(
            builder->transpiler, AST_NODE_PROPERTY, reduction->span,
            sizeof(JsPropertyNode));
        if (!member) return NULL;
        member->key = nodes[0];
        member->value = nodes.optional(1);
        member->computed = false;
        member->method = false;
        member->shorthand = false;
        return (JsAstNode*)member;
    }
    case JS_REDUCTION_DECORATOR: {
        if (nodes.count != 1) return NULL;
        return nodes[0];
    }
    case JS_REDUCTION_DECORATED_DECLARATION: {
        if (nodes.count < 2) return NULL;
        JsAstNode* declaration = nodes[nodes.count - 1];
        if (!declaration) return NULL;
        declaration->source_span.start_byte = reduction->span.start_byte;
        return js_c_lower_decorated_class(builder, nodes, nodes.count - 1, declaration);
    }
    case JS_REDUCTION_TYPE:
        return js_c_build_ts_declaration(builder, reduction, nodes);
    default:
        return NULL;
    }
}

JsAstNode* js_build_ts_expression(const JsParseReduction* reduction, JsAstChildren nodes) {
    // assertions and satisfies discard their type-only child before binding.
    if (reduction->form == JS_REDUCTION_NON_NULL)
        return nodes.count == 1 ? nodes[0] : NULL;
    if (nodes.count != 2) return NULL;
    uint32_t type_index = reduction->form == JS_REDUCTION_TYPE_ASSERTION ? 0 : 1;
    return js_c_is_ts_type_node(nodes[type_index]) ? nodes[1 - type_index] : NULL;
}

JsAstNode* ts_build_parameter(JsTranspiler* tp, const JsParseReduction* reduction,
        JsAstNode* pattern, Type* annotation, JsAstNode* value) {
    TsParameterNode* parameter = (TsParameterNode*)alloc_js_ast_node_span(tp,
        (JsAstNodeType)TS_AST_NODE_PARAMETER, reduction->span, sizeof(TsParameterNode));
    parameter->pattern = pattern;
    parameter->declared_type = annotation;
    parameter->default_value = value;
    parameter->optional = (reduction->flags & JS_REDUCTION_FLAG_OPTIONAL) != 0;
    parameter->accessibility = reduction->parameter_accessibility;
    parameter->readonly = reduction->parameter_readonly;
    parameter->type = js_set_type_any(tp, ANY_OPEN_PARAM);
    return parameter;
}

bool ts_lower_parameter_properties(JsAstBuilder* builder, JsMethodDefinitionNode* method) {
    if (method->kind != JsMethodDefinitionNode::JS_METHOD_CONSTRUCTOR) return true;
    AstChain assignments;
    for (JsAstNode* node = method->params; node; node = node->next) {
        if (node->node_type != (JsAstNodeType)TS_AST_NODE_PARAMETER) continue;
        TsParameterNode* parameter = (TsParameterNode*)node;
        JsAstNode* pattern = parameter->pattern;
        if (!parameter->accessibility || !pattern || pattern->node_type != AST_NODE_IDENT) continue;
        JsTranspiler* tp = builder->transpiler;
        String* receiver = name_pool_create_len(tp->name_pool, "this", 4);
        String* name = ((JsIdentifierNode*)pattern)->name;
        SourceSpan span = pattern->source_span;
        JsAstNode* key = ts_make_identifier(builder, span, name);
        JsAstNode* read = ts_make_identifier(builder, span, name);
        JsAstNode* statement = ts_make_member_assignment(builder, span, receiver, key, read);
        if (!statement) return false;
        statement->type = &TYPE_NULL;
        assignments.append(statement);
    }
    if (assignments.head) {
        JsBlockNode* body = (JsBlockNode*)method->body;
        assignments.tail->next = body->statements;
        body->statements = assignments.head;
    }
    return true;
}
