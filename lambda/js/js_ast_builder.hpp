#pragma once

#include "js_c_ast_helpers.hpp"
#include "../runtime/ast_construct.hpp"
#include "../ts/ts_ast.hpp"
#include "lib/str.h"

// handlers may allocate nodes, but only the sink can change the pending stack.
struct JsAstBuilder {
    JsTranspiler* transpiler;
    const char* source;
    size_t source_length;
};

struct JsCParseValue {
    JsAstNode* node;
    SourceSpan span;  // includes erased syntax, e.g. surrounding parentheses
    JsAstNode* sequence_tail;
};

enum class JsListKind { Items, Statements, Parameters };

inline bool js_c_is_ts_type_node(const JsAstNode* node) {
    return node && (int)node->node_type == TS_AST_NODE_TYPE_FACT;
}

inline bool js_c_is_type_parameters(const JsAstNode* node) {
    // Generic parameter lists are consumed by their direct parent and use the
    // ordinary null sentinel so no TS wrapper reaches the executable tree.
    return node && node->node_type == AST_NODE_NULL;
}

inline Type* js_c_type_fact(JsAstNode* type_node) {
    return js_c_is_ts_type_node(type_node)
        ? ((TsTypeFactNode*)type_node)->resolved_type : NULL;
}

// borrowed until the reduction returns. check arity before indexed access.
struct JsAstChildren {
    const JsCParseValue* values;
    uint32_t count;

    JsAstNode* operator[](uint32_t i) const { return values[i].node; }
    JsAstNode* optional(uint32_t i) const { return i < count ? values[i].node : nullptr; }
    bool arity(uint32_t min, uint32_t max) const { return count >= min && count <= max; }

    JsAstNode* link(uint32_t begin, uint32_t end, JsListKind kind = JsListKind::Items) const {
        AstChain list;
        for (uint32_t i = begin; i < end; i++) {
            JsAstNode* node = values[i].node;
            if (kind == JsListKind::Statements) list.append_chain(node);
            else if (kind != JsListKind::Parameters || !js_c_is_type_parameters(node)) list.append(node);
        }
        return list.head;
    }
};

inline bool js_c_source_slice(JsAstBuilder* builder, SourceSpan span, StrView* out) {
    if (!builder || !out || span.end_byte < span.start_byte ||
            span.end_byte > builder->source_length) return false;
    out->str = builder->source + span.start_byte;
    out->length = span.end_byte - span.start_byte;
    return true;
}

inline size_t js_c_skip_space(const char* source, size_t offset, size_t end) {
    return (size_t)(strn_skip_chars(source + offset, source + end, " \t\n\r") - source);
}

JsAstNode* js_build_ts_type(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* js_build_ts_declaration(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* js_build_ts_expression(const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* ts_build_parameter(JsTranspiler* tp, const JsParseReduction* reduction,
        JsAstNode* pattern, Type* annotation, JsAstNode* value);
bool ts_lower_parameter_properties(JsAstBuilder* builder, JsMethodDefinitionNode* method);
JsAstNode* js_build_pattern(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* js_build_expression(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* js_build_statement(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* js_build_declaration(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* js_build_class_member(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);
JsAstNode* js_build_definition(JsAstBuilder* builder,
        const JsParseReduction* reduction, JsAstChildren nodes);

bool js_ast_operator(JsReductionForm form, JsTokenKind token, JsOperator* op);
