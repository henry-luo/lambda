#pragma once

#include "ast.hpp"

// Share the indexed use audit between physical builder prediction and
// MIR's stricter, fixed-point element proof. An unmodelled use ends both.
template<class ElementOf>
static inline Type* ast_append_domain(AstIndex* index, AstNode* initializer, ElementOf element_of) {
    AstNode* definition = ast_index_parent(index, initializer);
    while (definition && definition->node_type == AST_NODE_PRIMARY) definition = ast_index_parent(index, definition);
    if (!definition || definition->node_type != AST_NODE_VARIABLE_DECLARATOR) return NULL;
    NameEntry* entry = ((LambdaAstDeclaratorNode*)definition)->entry;
    if (!entry || entry->has_type_annotation || entry->lambda_shared_local) return NULL;
    uint32_t count = 0; Type* element = NULL;
    const AstNodeId* uses = ast_index_binding_uses(index,
        ast_index_find_binding_entry(index, entry), &count);
    for (uint32_t i = 0; i < count; i++) {
        AstNode* use = index->nodes[uses[i]];
        if (use == definition || use == ((LambdaAstDeclaratorNode*)definition)->id) continue;
        AstNode* parent = ast_index_parent(index, use);
        while (parent && parent->node_type == AST_NODE_PRIMARY) parent = ast_index_parent(index, parent);
        if (!parent) return NULL;
        if (parent->node_type == AST_NODE_RETURN_STAM || parent->node_type == AST_NODE_CONTENT ||
                parent->node_type == AST_NODE_BLOCK) continue;
        if (parent->node_type == AST_NODE_INDEX_EXPR && ast_unwrap_primary_to_leaf(((LambdaAstFieldNode*)parent)->object) == use) continue;
        if (parent->node_type != AST_NODE_CALL_EXPR) return NULL;
        LambdaAstCallNode* call = (LambdaAstCallNode*)parent;
        AstNode* callee = ast_unwrap_primary_to_leaf(call->function);
        if (!callee || callee->node_type != AST_NODE_SYS_FUNC) return NULL;
        SysFunc fn = ((AstSysFuncNode*)callee)->fn_info->fn;
        if (fn == SYSFUNC_LEN) continue;
        if (fn != SYSPROC_PUSH || call->pipe_inject || ast_call_has_named_args(call) ||
                !call->argument || !call->argument->next || call->argument->next->next ||
                ast_unwrap_primary_to_leaf(call->argument) != use) return NULL;
        Type* kind = element_of(call->argument->next);
        if (!kind || (element && element != kind)) return NULL;
        element = kind;
    }
    return element;
}

// Start open builders in packed storage when their appends predict int.
// A missing character or a different value widens via array_num_push_open,
// keeping every earlier element without installing a certificate (D4.3.3).
static inline bool ast_open_int_builder(AstIndex* index, AstNode* initializer) {
    return ast_append_domain(index, initializer, [](AstNode* item) -> Type* {
        AstNode* op = ast_unwrap_primary_to_leaf(item);
        if (op && op->node_type == AST_NODE_CALL_EXPR) {
            LambdaAstCallNode* call = (LambdaAstCallNode*)op;
            AstNode* target = ast_unwrap_primary_to_leaf(call->function);
            if (target && target->node_type == AST_NODE_SYS_FUNC &&
                    ((AstSysFuncNode*)target)->fn_info->fn == SYSFUNC_ORD) {
                // Predict indexed scans only. An isolated constant subscript
                // may always be absent and offers no repeated packing benefit.
                AstNode* read = ast_unwrap_primary_to_leaf(call->argument);
                if (!read || read->node_type != AST_NODE_INDEX_EXPR) return NULL;
                AstNode* key = ast_unwrap_primary_to_leaf(((LambdaAstFieldNode*)read)->field);
                return key && key->node_type == AST_NODE_IDENT ? &TYPE_INT : NULL;
            }
        }
        return op && op->type && op->type->type_id == LMD_TYPE_INT ? &TYPE_INT : NULL;
    }) == &TYPE_INT;
}
