#pragma once

#include "ast-core.hpp"

// builders own the links they append. never rescan the accumulated prefix.
struct AstChain {
    AstNode* head = nullptr;
    AstNode* tail = nullptr;

    void append(AstNode* item) {
        if (!item) return;
        item->next = nullptr;
        append_chain(item);
    }

    void append_chain(AstNode* first) {
        if (!first) return;
        if (tail) tail->next = first;
        else head = first;
        tail = first;
        while (tail->next) tail = tail->next;
    }
};

// both profiles use these core fields. allocation and typing belong to the caller.
inline void ast_init_node(AstNode* node, AstNodeType kind, SourceSpan span) {
    node->node_type = kind;
    node->source_span = span;
}

inline void ast_init_binary(AstBinaryNode* node, Operator op, AstNode* left, AstNode* right) {
    node->op = op;
    node->left = left;
    node->right = right;
}

inline void ast_init_unary(AstUnaryNode* node, Operator op, AstNode* operand) {
    node->op = op;
    node->operand = operand;
}

inline void ast_init_call(AstCallNode* call, AstNode* callee, AstNode* arguments) {
    call->callee = callee;
    call->arguments = arguments;
}
