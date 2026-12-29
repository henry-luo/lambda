// js_ast_children.cpp — one description of JavaScript-only AST child edges.
//
// Core-shaped JavaScript nodes use the shared AST contract in ast-core.cpp.
// This table therefore covers only extension layouts; a walker keeps only the
// cases it finds interesting and delegates the rest to js_ast_visit_children.
//
// Ordering is part of the contract: children are visited in source order, and
// a walker that deliberately skips a child (e.g. not descending into a nested
// function) must say so as an explicit case rather than relying on the table.

#include "js_ast.hpp"
#include "../runtime/ast-core.hpp"
#include "../ts/ts_ast.hpp"
#include <string.h>

namespace {

// declare extension ids and edge shapes together. both true leaves have rows.
typedef JsAstNode* (*ChildAccessor)(JsAstNode*);
struct ChildSlot {
    ChildAccessor get;
    bool list;
};
struct ChildRow {
    JsAstNodeType type;
    uint8_t count;
    ChildSlot slots[2];
};

#define N(Type, field) { [](JsAstNode* n) -> JsAstNode* { return ((Type*)n)->field; }, false }
#define L(Type, field) { [](JsAstNode* n) -> JsAstNode* { return ((Type*)n)->field; }, true }
#define JS_AST_EXTENSION(name, id, count, ...) { JS_AST_NODE_##name, count, { __VA_ARGS__ } },
const ChildRow kChildRows[] = {
#include "js_ast_extensions.def"
    { (JsAstNodeType)TS_AST_NODE_TYPE_FACT, 0, {} },
    { (JsAstNodeType)TS_AST_NODE_PARAMETER, 2, { N(TsParameterNode, pattern),
                                               N(TsParameterNode, default_value) } },
};
#undef JS_AST_EXTENSION
#undef N
#undef L

const ChildRow* row_for(JsAstNodeType type) {
    for (size_t i = 0; i < sizeof(kChildRows) / sizeof(kChildRows[0]); i++) {
        if (kChildRows[i].type == type) return &kChildRows[i];
    }
    return NULL;
}

struct VisitContext {
    JsAstChildVisit visit;
    void* ctx;
};

static void visit_binding_child(AstNode* child, AstNode*, void* opaque) {
    VisitContext* context = (VisitContext*)opaque;
    context->visit((JsAstNode*)child, context->ctx);
}

static bool visit_child(JsAstNode* child, void* opaque) {
    VisitContext* context = (VisitContext*)opaque;
    context->visit(child, context->ctx);
    return false;
}

}  // namespace

void js_ast_visit_children(JsAstNode* node, JsAstChildVisit visit, void* ctx) {
    if (!node || !visit) return;
    VisitContext context = {visit, ctx};
    js_ast_any_child(node, visit_child, &context);
}

bool js_ast_any_child(JsAstNode* node, JsAstChildPredicate predicate, void* ctx) {
    if (!node || !predicate) return false;
    if (node->node_type < JS_AST_NODE_TEMPLATE_LITERAL)
        return ast_any_core_child(node, predicate, ctx);
    const ChildRow* row = row_for(node->node_type);
    if (!row) return false;
    for (uint8_t i = 0; i < row->count; i++) {
        const ChildSlot& slot = row->slots[i];
        for (JsAstNode* item = slot.get(node); item; item = slot.list ? item->next : NULL)
            if (predicate(item, ctx)) return true;
    }
    return false;
}

void js_ast_visit_binding_pattern_children(JsAstNode* node,
        JsAstChildVisit visit, void* ctx) {
    if (!visit) return;
    JsAstNode* pattern = js_ast_parameter_pattern(node);
    if (pattern != node) {
        visit(pattern, ctx);
        return;
    }
    VisitContext context = {visit, ctx};
    ast_visit_binding_pattern_children((AstNode*)node, visit_binding_child,
        &context);
}

bool js_ast_any_binding_pattern_child(JsAstNode* node,
        JsAstChildPredicate predicate, void* ctx) {
    if (!predicate) return false;
    JsAstNode* pattern = js_ast_parameter_pattern(node);
    if (pattern != node) return predicate(pattern, ctx);
    return ast_any_binding_pattern_child(node, predicate, ctx);
}

bool js_ast_child_catalog_complete(void) {
    for (const ChildRow& row : kChildRows) {
        if (row_for(row.type) != &row || row.count > 2) return false;
        for (uint8_t i = 0; i < row.count; i++) if (!row.slots[i].get) return false;
    }
    for (int type = TS_AST_NODE_TYPE_FACT; type < TS_AST_NODE__MAX; type++)
        if (!row_for((JsAstNodeType)type)) return false;
    return true;
}

void js_ast_visit_extension_children(AstNode* node, AstChildVisitor visitor,
                                     void* ctx) {
    if (!node || !visitor || node->node_type < JS_AST_NODE_TEMPLATE_LITERAL) return;
    const ChildRow* row = row_for(node->node_type);
    if (!row) return;
    for (uint8_t i = 0; i < row->count; i++) {
        JsAstNode* child = row->slots[i].get(node);
        // AstIndex's visitor descends through each child's `next` link. Pass
        // only the list head here so the common walker stays the sole sibling
        // traversal authority.
        if (child) visitor((AstNode*)child, node, ctx);
    }
}
