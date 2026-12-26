#include "ast-core.hpp"
#include "ast.hpp"
#include "transpiler.hpp"
#include "type_contract.hpp"
#include "../lambda-data.hpp"

#include <stdlib.h>
#include <string.h>
#include "lib/mempool.h"
#include "lib/mem.h"
#include "lib/log.h"
#include "lib/arraylist.hpp"
#include "lib/hashmap_typed.hpp"

extern "C" bool ast_cow_path_segment_equal(AstNode* a, bool a_member,
        AstNode* b, bool b_member) {
    if (a_member != b_member) return false;
    a = ast_unwrap_primary_to_leaf(a);
    b = ast_unwrap_primary_to_leaf(b);
    if (!a || !b || a->node_type != b->node_type) return false;
    if (a->node_type == AST_NODE_IDENT) {
        AstIdentNode* left = (AstIdentNode*)a;
        AstIdentNode* right = (AstIdentNode*)b;
        if (!a_member) return left->entry && left->entry == right->entry;
        String* ln = left->name;
        String* rn = right->name;
        return ln && rn && (ln == rn ||
            (ln->len == rn->len && memcmp(ln->chars, rn->chars, ln->len) == 0));
    }
    if (a_member) return false;
    if (a->node_type == AST_NODE_PRIMARY) {
        AstPrimaryNode* left = (AstPrimaryNode*)a;
        AstPrimaryNode* right = (AstPrimaryNode*)b;
        return left->literal_value_kind == AST_PRIMARY_LITERAL_VALUE_INT &&
            right->literal_value_kind == AST_PRIMARY_LITERAL_VALUE_INT &&
            left->literal_value == right->literal_value;
    }
    if (a->node_type != AST_NODE_LITERAL) return false;
    AstLiteralNode* left = (AstLiteralNode*)a;
    AstLiteralNode* right = (AstLiteralNode*)b;
    return left->literal_type == AST_LITERAL_NUMBER &&
        right->literal_type == AST_LITERAL_NUMBER && !left->has_decimal &&
        !right->has_decimal && !left->is_bigint && !right->is_bigint &&
        left->value.number_value == right->value.number_value;
}

extern "C" bool ast_type_is_array_contract(Type* type) {
    if (!type) return false;
    if (type->type_id == LMD_TYPE_ARRAY || type->type_id == LMD_TYPE_ARRAY_NUM) {
        return true;
    }
    LambdaArrayContractInfo info = {};
    return lambda_array_contract_info(type, &info);
}

// D5.4.4: an outcome/occurrence wrapper can retain a mutable member.
// Unresolved binders stay conservative; scalar-only unions need no mark.
static bool ast_type_may_be_container_inner(Type* type, int depth) {
    if (!type || depth > 32) return true;
    type = unwrap_simple_type_type(type);
    if (!type) return true;
    if (ast_type_needs_mutable_clone(type->type_id)) return true;
    if (type->type_id != LMD_TYPE_TYPE || type_is_global_meta_type(type)) return false;
    if (lambda_type_is_union(type)) {
        TypeBinary* choice = (TypeBinary*)type;
        return ast_type_may_be_container_inner(choice->left, depth + 1) ||
            ast_type_may_be_container_inner(choice->right, depth + 1);
    }
    if (type->kind == TYPE_KIND_CONSTRAINED) {
        return ast_type_may_be_container_inner(((TypeConstrained*)type)->base, depth + 1);
    }
    if (type->kind == TYPE_KIND_UNARY) {
        TypeUnary* occurrence = (TypeUnary*)type;
        return occurrence->op != OPERATOR_OPTIONAL ||
            ast_type_may_be_container_inner(occurrence->operand, depth + 1);
    }
    if (type->kind == TYPE_KIND_PARAM) {
        TypeParam* parameter = (TypeParam*)type;
        return ast_type_may_be_container_inner(parameter->contract_type
            ? parameter->contract_type : parameter->full_type, depth + 1);
    }
    return type->kind == TYPE_KIND_BINDER || type->kind == TYPE_KIND_BOUND_REF ||
        type->kind == TYPE_KIND_BINARY;
}

extern "C" bool ast_type_may_be_container(Type* type) {
    return ast_type_may_be_container_inner(type, 0);
}

static bool ast_nonnull_array_type(Type* type) {
    // S9.1.2: a join's error outcome is immutable; its array success still
    // owns a fresh root and must retain snapshot capture on later aliases.
    type = lambda_type_remove_error(NULL, type);
    return type && !lambda_type_accepts_null(type) &&
        ast_type_is_array_contract(type);
}

extern "C" bool ast_join_produces_fresh_array(AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node || node->node_type != AST_NODE_BINARY) return false;
    AstBinaryNode* binary = (AstBinaryNode*)node;
    if (binary->op != OPERATOR_JOIN) return false;
    AstNode* left = ast_unwrap_primary(binary->left);
    AstNode* right = ast_unwrap_primary(binary->right);
    // A pair of non-null array operands enters fn_join_sequences, which
    // produces a fresh owner even for empty inputs (S10.6.1, S9.1.2).
    return left && right && ast_nonnull_array_type(left->type) &&
        ast_nonnull_array_type(right->type);
}

// Names are stable report keys, not prose: the census baseline file and the
// AST dump are diffed across builds [Type_Infer TI3].
extern "C" const char* any_reason_name(AnyReason reason) {
    switch (reason) {
    case ANY_OPEN_PARAM:          return "open_param";
    case ANY_OPEN_MAP:            return "open_map";
    case ANY_DYNAMIC_NAME:        return "dynamic_name";
    case ANY_EXPLICIT:            return "explicit";
    case ANY_SYSFUNC_ROW:         return "sysfunc_row";
    case ANY_INDEX_ELEM:          return "index_elem";
    case ANY_MEMBER_SHAPE:        return "member_shape";
    case ANY_JOIN:                return "join";
    case ANY_LOGICAL_AND:         return "logical_and";
    case ANY_COMPARE:             return "compare";
    case ANY_LIST:                return "list";
    case ANY_UNARY:               return "unary";
    case ANY_LOOP_SRC:            return "loop_src";
    case ANY_DECOMPOSE:           return "decompose";
    case ANY_PIPE:                return "pipe";
    case ANY_JS_BINARY:           return "js_binary";
    case ANY_JS_CALL_MEMBER:      return "js_call_member";
    case ANY_JS_CALL:             return "js_call";
    case ANY_JS_MEMBER:           return "js_member";
    case ANY_ARITH_OPERAND:       return "arith_operand";
    case ANY_JOIN_OP:             return "join_op";
    case ANY_CALL_RESULT:         return "call_result";
    case ANY_WIDENED_VAR:         return "widened_var";
    case ANY_STATEMENT:           return "statement";
    case ANY_ERROR_RECOVERY:      return "error_recovery";
    case ANY_FORCE:               return "force";
    case ANY_ADDRESS_OF:          return "address_of";
    case ANY_LEGACY_UNCLASSIFIED: return "legacy_unclassified";
    default:                      return "unknown";
    }
}

static constexpr uint32_t AST_INDEX_INITIAL_CAPACITY = 32;

static unsigned long ast_ptr_hash(const AstNode* node) {
    uintptr_t value = (uintptr_t)node;
    value >>= 3;
    value ^= value >> 17;
    value *= (uintptr_t)0xed5ad4bbU;
    value ^= value >> 11;
    return (unsigned long)value;
}

static void ast_index_free_buffers(AstNode** nodes, AstNodeId* parent_ids,
        AstFunctionId* owners, AstNodeId* subtree_end, AstBindingId* node_bindings) {
    mem_free(nodes);
    mem_free(parent_ids);
    mem_free(owners);
    mem_free(subtree_end);
    mem_free(node_bindings);
}

static bool ast_index_reserve(AstIndex* index, uint32_t needed) {
    if (needed <= index->capacity) return true;
    uint32_t capacity = index->capacity ? index->capacity : AST_INDEX_INITIAL_CAPACITY;
    while (capacity < needed) {
        if (capacity > UINT32_MAX / 2) return false;
        capacity *= 2;
    }
#if SIZE_MAX <= UINT32_MAX
    if (capacity > SIZE_MAX / sizeof(AstNode*)) return false;
#endif
    AstNode** nodes = (AstNode**)mem_alloc(sizeof(AstNode*) * capacity, MEM_CAT_AST);
    AstNodeId* parent_ids = (AstNodeId*)mem_alloc(sizeof(AstNodeId) * capacity, MEM_CAT_AST);
    AstFunctionId* owners = (AstFunctionId*)mem_alloc(sizeof(AstFunctionId) * capacity, MEM_CAT_AST);
    AstNodeId* subtree_end = (AstNodeId*)mem_alloc(sizeof(AstNodeId) * capacity, MEM_CAT_AST);
    AstBindingId* node_bindings = (AstBindingId*)mem_alloc(sizeof(AstBindingId) * capacity, MEM_CAT_AST);
    if (!nodes || !parent_ids || !owners || !subtree_end || !node_bindings) {
        ast_index_free_buffers(nodes, parent_ids, owners, subtree_end, node_bindings);
        return false;
    }
    if (index->count) {
        memcpy(nodes, index->nodes, sizeof(AstNode*) * index->count);
        memcpy(parent_ids, index->parent_ids, sizeof(AstNodeId) * index->count);
        memcpy(owners, index->owner_functions, sizeof(AstFunctionId) * index->count);
        memcpy(subtree_end, index->subtree_end, sizeof(AstNodeId) * index->count);
        memcpy(node_bindings, index->node_bindings, sizeof(AstBindingId) * index->count);
    }
    ast_index_free_buffers(index->nodes, index->parent_ids, index->owner_functions,
        index->subtree_end, index->node_bindings);
    index->nodes = nodes;
    index->parent_ids = parent_ids;
    index->owner_functions = owners;
    index->subtree_end = subtree_end;
    index->node_bindings = node_bindings;
    index->capacity = capacity;
    return true;
}

// Declaration counts can differ by orders of magnitude from the node
// count. An unused declaration column has no backing allocation.
template<typename Entry>
static bool ast_index_reserve_declarations(Entry*** entries, uint32_t* capacity,
        uint32_t needed) {
    if (needed <= *capacity) return true;
    uint32_t next = *capacity ? *capacity : 8;
    while (next < needed) {
        if (next > UINT32_MAX / 2) return false;
        next *= 2;
    }
    if (next > SIZE_MAX / sizeof(Entry*)) return false;
    Entry** grown = (Entry**)realloc(*entries, sizeof(Entry*) * next);
    if (!grown) return false;
    *entries = grown;
    *capacity = next;
    return true;
}

static AstFunctionId ast_index_add_function(AstIndex* index, AstNode* node,
        AstFunctionId parent_function) {
    if (!index || !node) return AST_FUNCTION_ID_INVALID;
    if (index->function_count == index->function_capacity) {
        uint32_t capacity = index->function_capacity ? index->function_capacity * 2 : 32;
        if (capacity < index->function_count + 1) capacity = index->function_count + 1;
        AstFunctionIndexEntry* functions = (AstFunctionIndexEntry*)malloc(
            sizeof(AstFunctionIndexEntry) * capacity);
        if (!functions) return AST_FUNCTION_ID_INVALID;
        if (index->function_count) {
            memcpy(functions, index->functions,
                sizeof(AstFunctionIndexEntry) * index->function_count);
        }
        free(index->functions);
        index->functions = functions;
        index->function_capacity = capacity;
    }
    AstFunctionId id = index->function_count++;
    index->functions[id] = {node, parent_function, AST_NODE_ID_INVALID,
        AST_NODE_ID_INVALID};
    return id;
}

// The table keeps IDs only. Pointer equality still uses the canonical node
// column, so cloned indexes and shared fragments keep their original IDs.
static uint32_t ast_index_probe(AstNode** nodes, const AstNodeId* slot_ids,
        uint32_t capacity, const AstNode* node) {
    uint32_t slot = (uint32_t)(ast_ptr_hash(node) & (capacity - 1));
    while (slot_ids[slot] != AST_NODE_ID_INVALID && nodes[slot_ids[slot]] != node) {
        slot = (slot + 1) & (capacity - 1);
    }
    return slot;
}

static bool ast_index_rehash(AstIndex* index, uint32_t capacity) {
#if SIZE_MAX <= UINT32_MAX
    if (capacity > SIZE_MAX / sizeof(AstNodeId)) return false;
#endif
    AstNodeId* slot_ids = (AstNodeId*)mem_alloc(sizeof(AstNodeId) * capacity, MEM_CAT_AST);
    if (!slot_ids) return false;
    memset(slot_ids, 0xff, sizeof(AstNodeId) * capacity);
    for (AstNodeId id = 0; id < index->count; id++) {
        uint32_t slot = ast_index_probe(index->nodes, slot_ids, capacity, index->nodes[id]);
        slot_ids[slot] = id;
    }
    mem_free(index->slot_ids);
    index->slot_ids = slot_ids;
    index->slot_capacity = capacity;
    return true;
}

enum AstDeclarationKind : uint8_t {
    AST_DECLARATION_SCOPE, AST_DECLARATION_BINDING, AST_DECLARATION_CLASS
};

struct AstDeclarationIdentity {
    const void* declaration;
    AstDeclarationKind kind;
    uint32_t id;
};

typedef TypedHashMap<AstDeclarationIdentity, HashMapIdentity2MemberKeyOps<
    AstDeclarationIdentity, &AstDeclarationIdentity::declaration,
    &AstDeclarationIdentity::kind>> AstDeclarationMap;

static uint32_t ast_index_declaration_id(const AstIndex* index,
        const void* declaration, AstDeclarationKind kind) {
    const AstDeclarationIdentity* found = AstDeclarationMap::get(
        index->declaration_ids, {declaration, kind, UINT32_MAX});
    return found ? found->id : UINT32_MAX;
}

static bool ast_index_record_declaration(AstIndex* index,
        const void* declaration, AstDeclarationKind kind, uint32_t id) {
    if (!index->declaration_ids) {
        index->declaration_ids = AstDeclarationMap::create(256);
        if (!index->declaration_ids) return false;
    }
    // identifiers repeatedly publish the same binding/scope in large bundles;
    // keep identity lookup bounded without putting index-local IDs on shared ASTs.
    AstDeclarationMap::set(index->declaration_ids, {declaration, kind, id});
    return !AstDeclarationMap::oom(index->declaration_ids);
}

bool ast_index_publish_scope(AstIndex* index, NameScope* scope) {
    if (!scope) return true;
    uint32_t existing = ast_index_declaration_id(index, scope, AST_DECLARATION_SCOPE);
    if (existing != AST_SCOPE_ID_INVALID) {
        scope->scope_id = existing;
        return true;
    }
    if (!ast_index_reserve_declarations(&index->scopes, &index->scope_capacity,
            index->scope_count + 1)) return false;
    if (!ast_index_record_declaration(index, scope, AST_DECLARATION_SCOPE,
            index->scope_count)) return false;
    scope->scope_id = index->scope_count; index->scopes[index->scope_count++] = scope;
    return true;
}

AstBindingId ast_index_find_binding_entry(const AstIndex* index,
        const NameEntry* entry) {
    if (!index || !entry) return AST_BINDING_ID_INVALID;
    return ast_index_declaration_id(index, entry, AST_DECLARATION_BINDING);
}

static AstBindingId ast_index_publish_binding(AstIndex* index, NameEntry* entry) {
    if (!entry || !ast_index_publish_scope(index, entry->scope)) return AST_BINDING_ID_INVALID;
    AstBindingId existing = ast_index_find_binding_entry(index, entry);
    if (existing != AST_BINDING_ID_INVALID) return existing;
    if (!ast_index_reserve_declarations(&index->bindings, &index->binding_capacity,
            index->binding_count + 1)) return AST_BINDING_ID_INVALID;
    if (!ast_index_record_declaration(index, entry, AST_DECLARATION_BINDING,
            index->binding_count)) return AST_BINDING_ID_INVALID;
    AstBindingId id = index->binding_count++;
    index->bindings[id] = entry;
    return id;
}

static NameEntry* ast_index_node_entry(AstNode* node) {
    switch (node->node_type) {
    case AST_NODE_IDENT: return ((AstIdentNode*)node)->entry;
    case AST_NODE_OBJECT_TYPE: return ((AstObjectTypeNode*)node)->entry;
    case AST_NODE_OBJECT_LITERAL: return ((AstObjectLiteralNode*)node)->type_entry;
    case AST_NODE_PARAM: case AST_NODE_KEY_EXPR: case AST_NODE_NAMED_ARG:
    case AST_NODE_FOR_INDEX: return ((AstNamedNode*)node)->entry;
    // publish the iterator even when the body never reads it; code generation
    // still needs its binding to advance the range.
    case AST_NODE_FOR_CLAUSE: return ((AstLoopNode*)node)->entry;
    case AST_NODE_VARIABLE_DECLARATOR: return ((AstDeclaratorNode*)node)->entry;
    // A Lambda assignment carries its resolved target directly. Publishing it
    // makes a captured write a first-class index fact even without a target
    // identifier child.
    case AST_NODE_ASSIGN_STAM: return ((AstAssignStamNode*)node)->target_entry;
    default:
        return NULL;
    }
}

static bool ast_index_publish_node(AstIndex* index, AstNode* node, AstNodeId id) {
    NameEntry* entry = ast_index_node_entry(node);
    if (entry) {
        AstBindingId binding_id = ast_index_publish_binding(index, entry);
        if (binding_id == AST_BINDING_ID_INVALID) return false;
        index->node_bindings[id] = binding_id;
    }
    switch (node->node_type) {
    case AST_NODE_OBJECT_TYPE: {
        Type* type = node->type && node->type->type_id == LMD_TYPE_TYPE ? ((TypeType*)node->type)->type : NULL;
        if (!type || !type->is_nominal) return true;
        // explicit ~.field access still needs the synthetic method-field local,
        // even when no bare identifier publishes its binding (D8.2.4).
        FOR_EACH_MAP_FIELD((TypeObject*)type, field)
            if (field->binding && ast_index_publish_binding(index, field->binding) == AST_BINDING_ID_INVALID)
                return false;
        return true;
    }
    case AST_NODE_DECOMPOSE: {
        AstDecomposeNode* decomposition = (AstDecomposeNode*)node;
        // unread targets still own storage; their synthetic declarators are
        // not children of the structural node walk (D8.2.4).
        for (int i = 0; decomposition->entries && i < decomposition->name_count; i++)
            if (ast_index_publish_binding(index, decomposition->entries[i]) == AST_BINDING_ID_INVALID)
                return false;
        return true;
    }
    case AST_SCRIPT:
        return ast_index_publish_scope(index, ((AstScript*)node)->global_vars);
    case AST_NODE_BLOCK:
        return ast_index_publish_scope(index, ((AstBlockNode*)node)->vars);
    case AST_NODE_LOOP:
        return ast_index_publish_scope(index, ((AstLoopControlNode*)node)->vars);
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_PROC:
    case AST_NODE_ARROW_FUNC: case AST_NODE_METHOD:
        return ast_index_publish_scope(index, ((AstFuncNode*)node)->vars);
    case AST_NODE_CLASS: case AST_NODE_CLASS_EXPR: {
        AstClassNode* cls = (AstClassNode*)node;
        uint32_t existing = ast_index_declaration_id(index, node, AST_DECLARATION_CLASS);
        if (existing != AST_CLASS_ID_INVALID) {
            cls->class_id = existing;
            return true;
        }
        if (!ast_index_record_declaration(index, node, AST_DECLARATION_CLASS,
                index->class_count)) return false;
        cls->class_id = index->class_count++;
        return true;
    }
    default:
        return true;
    }
}

static AstNodeId ast_index_add(AstIndex* index, AstNode* node, AstNodeId parent_id,
        AstFunctionId owner) {
    if (!node) return AST_NODE_ID_INVALID;
    if (!index->slot_capacity && !ast_index_rehash(index, AST_INDEX_INITIAL_CAPACITY))
        return AST_NODE_ID_INVALID;
    if (index->count >= index->slot_capacity / 2 &&
            (index->slot_capacity > UINT32_MAX / 2 ||
                !ast_index_rehash(index, index->slot_capacity * 2))) return AST_NODE_ID_INVALID;
    uint32_t slot = ast_index_probe(index->nodes, index->slot_ids, index->slot_capacity, node);
    if (index->slot_ids[slot] != AST_NODE_ID_INVALID) return index->slot_ids[slot];
    if (!ast_index_reserve(index, index->count + 1)) return AST_NODE_ID_INVALID;
    AstNodeId id = index->count++;
    index->nodes[id] = node;
    index->parent_ids[id] = parent_id;
    index->owner_functions[id] = owner;
    index->subtree_end[id] = id + 1;
    index->node_bindings[id] = AST_BINDING_ID_INVALID;
    if (!ast_index_publish_node(index, node, id)) {
        index->count--;
        return AST_NODE_ID_INVALID;
    }
    index->slot_ids[slot] = id;
    return id;
}

static void ast_index_free_queries(AstIndex* index);

bool ast_index_prepare_binding(AstIndex* index) {
    if (!index) return false;
    // A rebind receives the AST in structural preorder, unlike the reduction
    // allocator. Discard any prior dense ordering before publishing the new
    // graph so `[id, subtree_end)` remains a true preorder range.
    index->count = 0;
    index->scope_count = 0;
    index->binding_count = 0;
    index->class_count = 0;
    if (index->declaration_ids) hashmap_clear(index->declaration_ids, false);
    index->function_count = 0;
    index->const_folded_count = 0;
    if (index->slot_ids) memset(index->slot_ids, 0xff,
        sizeof(AstNodeId) * index->slot_capacity);
    ast_index_free_queries(index);
    index->graph_published = false;
    return true;
}

bool ast_index_bind_node(AstIndex* index, AstNode* node, AstNode* parent,
        AstFunctionId current_owner, AstFunctionId* node_owner) {
    if (node_owner) *node_owner = current_owner;
    if (!index || !node) return false;
    // `next` is intrusive rather than structural. The direct binder visits it
    // through the preceding sibling, so resolve its parent before publishing
    // the node and its declaration edges.
    AstNodeId parent_id = ast_index_find(index, parent);
    if (parent && parent->next == node) {
        parent_id = ast_index_parent_id(index, parent_id);
        current_owner = parent_id != AST_NODE_ID_INVALID
            ? index->owner_functions[parent_id]
            : AST_FUNCTION_ID_INVALID;
    }
    // A sibling follows the preceding node through its intrusive `next` link.
    // Return the recovered lexical owner so its descendants do not inherit a
    // preceding function's index context.
    if (node_owner) *node_owner = current_owner;
    AstNodeId id = ast_index_add(index, node, parent_id, current_owner);
    if (id == AST_NODE_ID_INVALID) return false;
    if (!ast_index_node_is_function(node)) return true;
    AstFunctionId function_id = ast_index_add_function(index, node,
        current_owner);
    if (function_id == AST_FUNCTION_ID_INVALID) return false;
    index->owner_functions[id] = function_id;
    if (node_owner) *node_owner = function_id;
    return true;
}

static void ast_index_free_queries(AstIndex* index) {
    if (!index) return;
    free(index->binding_use_offsets); index->binding_use_offsets = NULL;
    free(index->binding_uses); index->binding_uses = NULL;
    free(index->callee_call_offsets); index->callee_call_offsets = NULL;
    free(index->callee_calls); index->callee_calls = NULL;
    free(index->object_member_offsets); index->object_member_offsets = NULL;
    free(index->object_member_uses); index->object_member_uses = NULL;
    free(index->function_child_offsets); index->function_child_offsets = NULL;
    free(index->function_children); index->function_children = NULL;
    free(index->function_reference_offsets); index->function_reference_offsets = NULL;
    free(index->function_references); index->function_references = NULL;
    free(index->function_overlay_offsets); index->function_overlay_offsets = NULL;
    free(index->function_overlay_nodes); index->function_overlay_nodes = NULL;
    free(index->profile_support); index->profile_support = NULL;
    index->profile_support_visitor = NULL;
    index->profile_support_scanned = false;
    index->profile_supported = false;
}

static bool ast_index_build_query_slice(uint32_t key_count,
        const uint32_t* counts, uint32_t** offsets_out, AstNodeId** ids_out,
        const AstIndex* index, int kind) {
    uint32_t* offsets = (uint32_t*)calloc((size_t)key_count + 1,
        sizeof(uint32_t));
    if (!offsets) return false;
    for (uint32_t i = 0; i < key_count; i++) offsets[i + 1] = counts[i];
    for (uint32_t i = 1; i <= key_count; i++) offsets[i] += offsets[i - 1];
    AstNodeId* ids = offsets[key_count]
        ? (AstNodeId*)malloc(sizeof(AstNodeId) * offsets[key_count]) : NULL;
    uint32_t* write = key_count ? (uint32_t*)malloc(sizeof(uint32_t) * key_count) : NULL;
    if ((offsets[key_count] && !ids) || (key_count && !write)) {
        free(offsets); free(ids); free(write); return false;
    }
    if (key_count) memcpy(write, offsets, sizeof(uint32_t) * key_count);
    for (AstNodeId node_id = 0; node_id < index->count; node_id++) {
        AstNode* node = index->nodes[node_id];
        uint32_t key = UINT32_MAX;
        if (kind == 0) {
            key = index->node_bindings[node_id];
        } else if (kind == 1 && node &&
                (node->node_type == AST_NODE_CALL_EXPR ||
                 node->node_type == AST_NODE_NEW_EXPR)) {
            AstNode* callee = ast_unwrap_primary(((AstCallNode*)node)->function);
            if (callee && callee->node_type == AST_NODE_IDENT) {
                AstNodeId callee_id = ast_index_find(index, callee);
                if (callee_id != AST_NODE_ID_INVALID) key = index->node_bindings[callee_id];
            }
        } else if (kind == 2 && node && node->node_type == AST_NODE_MEMBER_EXPR) {
            key = ast_index_find(index, ((AstFieldNode*)node)->object);
        }
        if (key < key_count) ids[write[key]++] = node_id;
    }
    free(write);
    *offsets_out = offsets;
    *ids_out = ids;
    return true;
}

static bool ast_index_function_reference_is_free(const AstIndex* index,
        AstFunctionId function_id, NameEntry* entry) {
    if (!index || !entry || function_id >= index->function_count) return false;
    AstNode* function = index->functions[function_id].node;
    NameScope* function_scope = function ? ((AstFuncNode*)function)->vars : NULL;
    if (!function_scope || !entry->scope) return false;
    for (NameScope* scope = entry->scope; scope; scope = scope->parent) {
        if (scope == function_scope) return false;
    }
    return true;
}

static bool ast_index_function_reference_for_node(const AstIndex* index,
        AstNodeId node_id, bool write, AstFunctionReference* reference) {
    if (!index || !reference || node_id >= index->count) return false;
    AstNode* node = index->nodes[node_id];
    AstFunctionId owner = index->owner_functions[node_id];
    if (!node || owner >= index->function_count) return false;
    AstBindingId binding_id = AST_BINDING_ID_INVALID;
    uint8_t flags = 0;
    if (!write && (node->node_type == AST_NODE_IDENT || node->node_type == AST_NODE_OBJECT_LITERAL)) {
        binding_id = index->node_bindings[node_id];
        flags = AST_FUNCTION_REF_READ;
    } else if (write && node->node_type == AST_NODE_ASSIGN_STAM) {
        binding_id = index->node_bindings[node_id];
        flags = AST_FUNCTION_REF_WRITE;
    } else if (write && node->node_type == AST_NODE_ASSIGN) {
        // JavaScript keeps the assignment target as its left child rather
        // than duplicating Lambda's target_entry field on the shared shape.
        AstNode* target = ast_unwrap_primary(((AstAssignNode*)node)->left);
        AstNodeId target_id = ast_index_find(index, target);
        binding_id = target_id < index->count ? index->node_bindings[target_id] :
            AST_BINDING_ID_INVALID;
        flags = AST_FUNCTION_REF_WRITE;
    } else if (write && node->node_type == AST_NODE_UNARY &&
            (((AstUnaryNode*)node)->op == OPERATOR_JS_INCREMENT ||
             ((AstUnaryNode*)node)->op == OPERATOR_JS_DECREMENT)) {
        AstNode* target = ast_unwrap_primary(((AstUnaryNode*)node)->operand);
        AstNodeId target_id = ast_index_find(index, target);
        binding_id = target_id < index->count ? index->node_bindings[target_id] :
            AST_BINDING_ID_INVALID;
        flags = AST_FUNCTION_REF_WRITE;
    } else if (write && (node->node_type == AST_NODE_INDEX_ASSIGN_STAM ||
            node->node_type == AST_NODE_MEMBER_ASSIGN_STAM)) {
        AstIdentNode* root = ast_compound_root_ident(
            ((AstCompoundAssignNode*)node)->object);
        AstNodeId root_id = ast_index_find(index, (AstNode*)root);
        binding_id = root_id < index->count ? index->node_bindings[root_id] :
            AST_BINDING_ID_INVALID;
        flags = AST_FUNCTION_REF_WRITE;
    }
    if (binding_id >= index->binding_count) return false;
    NameEntry* entry = index->bindings[binding_id];
    if (!entry) return false;
    if (ast_index_function_reference_is_free(index, owner, entry)) {
        flags |= AST_FUNCTION_REF_FREE;
    }
    reference->node_id = node_id;
    reference->binding_id = binding_id;
    reference->flags = flags;
    return true;
}

static bool ast_index_build_function_references(AstIndex* index,
        uint32_t* counts) {
    // A script without functions owns an empty CSR slice. Its count array is
    // intentionally null, just like the other zero-key reverse tables.
    if (!index || (index->function_count && !counts)) return false;
    index->function_reference_offsets = (uint32_t*)calloc(
        (size_t)index->function_count + 1, sizeof(uint32_t));
    if (!index->function_reference_offsets) return false;
    for (AstFunctionId i = 0; i < index->function_count; i++) {
        index->function_reference_offsets[i + 1] = counts[i];
    }
    for (AstFunctionId i = 1; i <= index->function_count; i++) {
        index->function_reference_offsets[i] +=
            index->function_reference_offsets[i - 1];
    }
    uint32_t total = index->function_reference_offsets[index->function_count];
    index->function_references = total ? (AstFunctionReference*)malloc(
        sizeof(AstFunctionReference) * total) : NULL;
    uint32_t* write = index->function_count ? (uint32_t*)malloc(
        sizeof(uint32_t) * index->function_count) : NULL;
    if ((total && !index->function_references) ||
            (index->function_count && !write)) {
        free(write);
        return false;
    }
    if (index->function_count) memcpy(write, index->function_reference_offsets,
        sizeof(uint32_t) * index->function_count);
    for (AstNodeId node_id = 0; node_id < index->count; node_id++) {
        AstFunctionReference reference = {};
        if (ast_index_function_reference_for_node(index, node_id, false, &reference)) {
            AstFunctionId owner = index->owner_functions[node_id];
            index->function_references[write[owner]++] = reference;
        }
        if (ast_index_function_reference_for_node(index, node_id, true, &reference)) {
            AstFunctionId owner = index->owner_functions[node_id];
            index->function_references[write[owner]++] = reference;
        }
    }
    free(write);
    return true;
}

bool ast_index_rebuild_queries(AstIndex* index) {
    if (!index) return false;
    ast_index_free_queries(index);
    for (AstNodeId i = 0; i < index->count; i++) index->subtree_end[i] = i + 1;
    // Parent IDs precede children. Folding the exclusive end upward in reverse
    // therefore derives every structural range without a second AST walk.
    for (AstNodeId i = index->count; i-- > 0;) {
        AstNodeId parent_id = ast_index_parent_id(index, i);
        if (parent_id != AST_NODE_ID_INVALID &&
                index->subtree_end[parent_id] < index->subtree_end[i]) {
            index->subtree_end[parent_id] = index->subtree_end[i];
        }
    }
    for (AstFunctionId i = 0; i < index->function_count; i++) {
        AstNodeId node_id = ast_index_find(index, index->functions[i].node);
        index->functions[i].first_node = node_id;
        index->functions[i].end_node = node_id < index->count
            ? index->subtree_end[node_id] : AST_NODE_ID_INVALID;
    }

    uint32_t* binding_counts = index->binding_count
        ? (uint32_t*)calloc(index->binding_count, sizeof(uint32_t)) : NULL;
    uint32_t* call_counts = index->binding_count
        ? (uint32_t*)calloc(index->binding_count, sizeof(uint32_t)) : NULL;
    uint32_t* member_counts = index->count
        ? (uint32_t*)calloc(index->count, sizeof(uint32_t)) : NULL;
    uint32_t* child_counts = (uint32_t*)calloc((size_t)index->function_count + 1,
        sizeof(uint32_t));
    uint32_t* overlay_counts = index->function_count
        ? (uint32_t*)calloc(index->function_count, sizeof(uint32_t)) : NULL;
    uint32_t* reference_counts = index->function_count
        ? (uint32_t*)calloc(index->function_count, sizeof(uint32_t)) : NULL;
    if ((index->binding_count && (!binding_counts || !call_counts)) ||
            (index->count && !member_counts) || !child_counts ||
            (index->function_count && (!overlay_counts || !reference_counts))) {
        free(binding_counts); free(call_counts); free(member_counts); free(child_counts);
        free(overlay_counts); free(reference_counts);
        return false;
    }
    for (AstNodeId i = 0; i < index->count; i++) {
        AstBindingId binding_id = index->node_bindings[i];
        if (binding_id < index->binding_count) binding_counts[binding_id]++;
        AstNode* node = index->nodes[i];
        if (node && (node->node_type == AST_NODE_CALL_EXPR ||
                node->node_type == AST_NODE_NEW_EXPR)) {
            AstNode* callee = ast_unwrap_primary(((AstCallNode*)node)->function);
            AstNodeId callee_id = callee ? ast_index_find(index, callee) : AST_NODE_ID_INVALID;
            AstBindingId callee_binding = callee_id < index->count
                ? index->node_bindings[callee_id] : AST_BINDING_ID_INVALID;
            if (callee_binding < index->binding_count) call_counts[callee_binding]++;
        }
        if (node && node->node_type == AST_NODE_MEMBER_EXPR) {
            AstNodeId object_id = ast_index_find(index, ((AstFieldNode*)node)->object);
            if (object_id < index->count) member_counts[object_id]++;
        }
        AstFunctionId owner = index->owner_functions[i];
        if (owner < index->function_count &&
                !ast_index_node_descends(index, i,
                    index->functions[owner].first_node)) {
            overlay_counts[owner]++;
        }
        AstFunctionReference reference = {};
        if (ast_index_function_reference_for_node(index, i, false, &reference)) {
            reference_counts[owner]++;
        }
        if (ast_index_function_reference_for_node(index, i, true, &reference)) {
            reference_counts[owner]++;
        }
    }
    for (AstFunctionId i = 0; i < index->function_count; i++) {
        AstFunctionId parent = index->functions[i].parent;
        uint32_t bucket = parent < index->function_count ? parent : index->function_count;
        child_counts[bucket]++;
    }
    bool ok = ast_index_build_query_slice(index->binding_count, binding_counts,
            &index->binding_use_offsets, &index->binding_uses, index, 0) &&
        ast_index_build_query_slice(index->binding_count, call_counts,
            &index->callee_call_offsets, &index->callee_calls, index, 1) &&
        ast_index_build_query_slice(index->count, member_counts,
            &index->object_member_offsets, &index->object_member_uses, index, 2);
    if (ok) {
        index->function_child_offsets = (uint32_t*)calloc(
            (size_t)index->function_count + 2, sizeof(uint32_t));
        if (!index->function_child_offsets) ok = false;
    }
    if (ok) {
        for (AstFunctionId i = 0; i <= index->function_count; i++)
            index->function_child_offsets[i + 1] = child_counts[i];
        for (AstFunctionId i = 1; i <= index->function_count + 1; i++)
            index->function_child_offsets[i] += index->function_child_offsets[i - 1];
        uint32_t total = index->function_child_offsets[index->function_count + 1];
        index->function_children = total ? (AstFunctionId*)malloc(
            sizeof(AstFunctionId) * total) : NULL;
        uint32_t* write = (uint32_t*)malloc(
            sizeof(uint32_t) * ((size_t)index->function_count + 1));
        if ((total && !index->function_children) || !write) {
            free(write); ok = false;
        } else {
            memcpy(write, index->function_child_offsets,
                sizeof(uint32_t) * ((size_t)index->function_count + 1));
            for (AstFunctionId i = 0; i < index->function_count; i++) {
                AstFunctionId parent = index->functions[i].parent;
                uint32_t bucket = parent < index->function_count
                    ? parent : index->function_count;
                index->function_children[write[bucket]++] = i;
            }
            free(write);
        }
    }
    if (ok) {
        ok = ast_index_build_function_references(index, reference_counts);
    }
    if (ok) {
        index->function_overlay_offsets = (uint32_t*)calloc(
            (size_t)index->function_count + 1, sizeof(uint32_t));
        if (!index->function_overlay_offsets) ok = false;
    }
    if (ok) {
        for (AstFunctionId i = 0; i < index->function_count; i++)
            index->function_overlay_offsets[i + 1] = overlay_counts[i];
        for (AstFunctionId i = 1; i <= index->function_count; i++)
            index->function_overlay_offsets[i] += index->function_overlay_offsets[i - 1];
        uint32_t total = index->function_overlay_offsets[index->function_count];
        index->function_overlay_nodes = total ? (AstNodeId*)malloc(
            sizeof(AstNodeId) * total) : NULL;
        uint32_t* write = index->function_count ? (uint32_t*)malloc(
            sizeof(uint32_t) * index->function_count) : NULL;
        if ((total && !index->function_overlay_nodes) ||
                (index->function_count && !write)) {
            free(write); ok = false;
        } else {
            if (index->function_count) memcpy(write, index->function_overlay_offsets,
                sizeof(uint32_t) * index->function_count);
            for (AstNodeId i = 0; i < index->count; i++) {
                AstFunctionId owner = index->owner_functions[i];
                if (owner < index->function_count &&
                        !ast_index_node_descends(index, i,
                            index->functions[owner].first_node)) {
                    index->function_overlay_nodes[write[owner]++] = i;
                }
            }
            free(write);
        }
    }
    free(binding_counts); free(call_counts); free(member_counts); free(child_counts);
    free(overlay_counts); free(reference_counts);
    if (!ok) ast_index_free_queries(index);
    return ok;
}

void ast_index_mark_published(AstIndex* index) {
    if (!index) return;
    index->graph_published = false;
    if (!ast_index_rebuild_queries(index)) {
        log_error("ast-index: failed to build immutable query tables");
        return;
    }
    index->graph_published = true;
}

bool ast_index_node_is_function(const AstNode* node) {
    return node && (node->node_type == AST_NODE_FUNC ||
        node->node_type == AST_NODE_FUNC_EXPR || node->node_type == AST_NODE_PROC ||
        node->node_type == AST_NODE_ARROW_FUNC || node->node_type == AST_NODE_METHOD);
}

static AstFunctionId ast_index_parent_function(const AstIndex* index,
        AstNodeId parent_id) {
    // A node's ownership label may come from source-span recovery, which is
    // not a lexical edge for sibling class members. Publish the nearest
    // structural function ancestor instead.
    for (AstNodeId id = parent_id; id != AST_NODE_ID_INVALID; id = index->parent_ids[id]) {
        if (ast_index_node_is_function(index->nodes[id])) return index->owner_functions[id];
    }
    return AST_FUNCTION_ID_INVALID;
}

// structural consumers see a head per field. logical consumers expand only
// list-valued fields, and can stop before the next sibling or field.
template <typename Action>
static bool ast_apply_core_fields(AstNode* node, Action action) {
#define AST_VISIT(field) do { if ((field) && action((AstNode*)(field), false)) return true; } while (0)
#define AST_LIST(field) do { if ((field) && action((AstNode*)(field), true)) return true; } while (0)
    switch (node->node_type) {
        case AST_SCRIPT: AST_LIST(((AstScript*)node)->body); break;
        case AST_NODE_PRIMARY: AST_VISIT(((AstPrimaryNode*)node)->expr); break;
        case AST_NODE_UNARY: AST_VISIT(((AstUnaryNode*)node)->operand); break;
        case AST_NODE_SPREAD: AST_VISIT(((AstSpreadNode*)node)->argument); break;
        case AST_NODE_YIELD: case AST_NODE_AWAIT:
            AST_VISIT(((AstYieldNode*)node)->argument); break;
        case AST_NODE_BINARY:
            AST_VISIT(((AstBinaryNode*)node)->left);
            AST_VISIT(((AstBinaryNode*)node)->right); break;
        case AST_NODE_PIPE:
            AST_VISIT(((AstPipeNode*)node)->left);
            AST_VISIT(((AstPipeNode*)node)->right);
            AST_VISIT(((AstPipeNode*)node)->shell_stage); break;
        case AST_NODE_BINARY_TYPE:
            AST_VISIT(((AstBinaryNode*)node)->left);
            AST_VISIT(((AstBinaryNode*)node)->right); break;
        case AST_NODE_UNARY_TYPE: AST_VISIT(((AstUnaryNode*)node)->operand); break;
        case AST_NODE_ASSIGN:
        case AST_NODE_ASSIGN_STAM:
        case AST_NODE_INDEX_ASSIGN_STAM:
        case AST_NODE_MEMBER_ASSIGN_STAM:
        case AST_NODE_ASSIGN_PATTERN:
            AST_VISIT(((AstAssignNode*)node)->left);
            AST_VISIT(((AstAssignNode*)node)->right); break;
        // Tier 3 (PTH60v3). Every child is an ordinary expression evaluated at
        // the statement, so the generic walk must reach them or the frame
        // planner never allocates storage for the bindings they read.
        case AST_NODE_CRUD_STAM:
            // For CRUD_OP_SEQUENCE `value` is the clause chain, which the
            // generic walk follows through `next` like any other child list.
            AST_VISIT(((AstCrudNode*)node)->object);
            AST_VISIT(((AstCrudNode*)node)->key);
            AST_LIST(((AstCrudNode*)node)->value); break;
        case AST_NODE_OPEN_STAM:
            AST_VISIT(((AstOpenNode*)node)->target);
            AST_VISIT(((AstOpenNode*)node)->alias_decl);
            AST_VISIT(((AstOpenNode*)node)->body); break;
        case AST_NODE_CALL_EXPR: case AST_NODE_NEW_EXPR:
            AST_VISIT(((AstCallNode*)node)->function);
            AST_LIST(((AstCallNode*)node)->argument); break;
        case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR:
            AST_VISIT(((AstFieldNode*)node)->object);
            AST_VISIT(((AstFieldNode*)node)->field); break;
        case AST_NODE_IF_EXPR: case AST_NODE_CONDITIONAL_EXPR:
            AST_VISIT(((AstIfNode*)node)->cond);
            AST_VISIT(((AstIfNode*)node)->then);
            AST_VISIT(((AstIfNode*)node)->otherwise); break;
        case AST_NODE_ARRAY: case AST_NODE_SEQ: case AST_NODE_CONTENT: case AST_NODE_CONTENT_TYPE:
        case AST_NODE_ARRAY_PATTERN:
            AST_LIST(((AstArrayNode*)node)->item); break;
        case AST_NODE_MAP: case AST_NODE_OBJECT_LITERAL:
        case AST_NODE_MAP_PATTERN:
            AST_LIST(((AstMapNode*)node)->item); break;
        case AST_NODE_REST_ELEMENT: case AST_NODE_REST_PROPERTY:
            AST_VISIT(((AstSpreadNode*)node)->argument); break;
        case AST_NODE_LIST_TYPE: case AST_NODE_ARRAY_TYPE:
            AST_LIST(((AstArrayNode*)node)->item); break;
        case AST_NODE_MAP_TYPE: case AST_NODE_ELMT_TYPE:
            AST_LIST(((AstMapNode*)node)->item); break;
        case AST_NODE_PROPERTY:
            AST_VISIT(((AstPropertyNode*)node)->key);
            AST_VISIT(((AstPropertyNode*)node)->value); break;
        case AST_NODE_KEY_EXPR: {
            AstNamedNode* named = (AstNamedNode*)node;
            AST_VISIT(named->key);
            AST_VISIT(named->as); break;
        }
        case AST_NODE_PARAM: case AST_NODE_NAMED_ARG: case AST_NODE_FOR_INDEX:
        case AST_NODE_STRING_PATTERN: case AST_NODE_SYMBOL_PATTERN:
            AST_VISIT(((AstNamedNode*)node)->as); break;
        case AST_NODE_DECOMPOSE: AST_VISIT(((AstDecomposeNode*)node)->as); break;
        case AST_NODE_MATCH_EXPR:
            AST_VISIT(((AstMatchNode*)node)->scrutinee);
            AST_LIST(((AstMatchNode*)node)->first_arm); break;
        case AST_NODE_MATCH_ARM:
            AST_VISIT(((AstMatchArm*)node)->pattern);
            AST_LIST(((AstMatchArm*)node)->body); break;
        case AST_NODE_BLOCK: case AST_NODE_EXPR_STMT:
            if (node->node_type == AST_NODE_BLOCK) AST_LIST(((AstBlockNode*)node)->statements);
            else AST_VISIT(((AstExprStmtNode*)node)->expression);
            break;
        case AST_NODE_LOOP: {
            AstLoopControlNode* loop = (AstLoopControlNode*)node;
            if (loop->form == LOOP_FORM_DO_WHILE) {
                AST_VISIT(loop->body); AST_VISIT(loop->cond);
            } else {
                AST_VISIT(loop->init); AST_VISIT(loop->test);
                AST_VISIT(loop->update); AST_VISIT(loop->body);
            }
            break;
        }
        case AST_NODE_RETURN_STAM: case AST_NODE_RAISE_STAM: case AST_NODE_RAISE_EXPR:
            AST_VISIT(((AstReturnNode*)node)->value); break;
        case AST_NODE_VAR_STAM: case AST_NODE_LET_STAM:
        case AST_NODE_PUB_STAM: case AST_NODE_TYPE_STAM:
            AST_LIST(((AstVarDeclNode*)node)->declarations); break;
        case AST_NODE_VARIABLE_DECLARATOR:
            AST_VISIT(((AstDeclaratorNode*)node)->id); AST_VISIT(((AstDeclaratorNode*)node)->init); break;
        case AST_NODE_FOR_OF_STAM: case AST_NODE_FOR_IN_STAM:
            AST_VISIT(((AstForOfNode*)node)->left); AST_VISIT(((AstForOfNode*)node)->init);
            AST_VISIT(((AstForOfNode*)node)->right); AST_VISIT(((AstForOfNode*)node)->body); break;
        case AST_NODE_TRY_STAM:
            AST_VISIT(((AstTryNode*)node)->block); AST_VISIT(((AstTryNode*)node)->handler);
            AST_VISIT(((AstTryNode*)node)->finalizer); break;
        case AST_NODE_CATCH_CLAUSE:
            AST_VISIT(((AstCatchNode*)node)->param); AST_VISIT(((AstCatchNode*)node)->body); break;
        case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_PROC: case AST_NODE_ARROW_FUNC:
            AST_LIST(((AstFuncNode*)node)->param); AST_VISIT(((AstFuncNode*)node)->body); break;
        case AST_NODE_HANDLER_EXPR: case AST_NODE_HANDLER_STAM:
            AST_VISIT(((AstHandlerNode*)node)->operand); AST_VISIT(((AstHandlerNode*)node)->body);
            AST_VISIT(((AstHandlerNode*)node)->filter); break;
        case AST_NODE_START: AST_VISIT(((AstStartNode*)node)->call); break;
        case AST_NODE_METHOD:
            AST_VISIT(((AstMethodNode*)node)->key); AST_LIST(((AstMethodNode*)node)->param);
            AST_VISIT(((AstMethodNode*)node)->body); break;
        case AST_NODE_CLASS: case AST_NODE_CLASS_EXPR:
            AST_VISIT(((AstClassNode*)node)->superclass); AST_VISIT(((AstClassNode*)node)->body); break;
        case AST_NODE_FIELD:
            AST_VISIT(((AstClassFieldNode*)node)->key); AST_VISIT(((AstClassFieldNode*)node)->value); break;
        case AST_NODE_IMPORT:
            AST_LIST(((AstImportNode*)node)->specifiers); break;
        case AST_NODE_EXPORT:
            AST_LIST(((AstExportDeclNode*)node)->declaration);
            AST_LIST(((AstExportDeclNode*)node)->specifiers); break;
        case AST_NODE_IMPORT_SPECIFIER: case AST_NODE_EXPORT_SPECIFIER: case AST_NODE_IDENT:
        case AST_NODE_LITERAL: case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM:
        default: break;
    }
#undef AST_LIST
#undef AST_VISIT
    return false;
}

void ast_visit_core_children(AstNode* node, AstChildVisitor visitor, void* ctx) {
    if (!node || !visitor) return;
    ast_apply_core_fields(node, [&](AstNode* child, bool) {
        visitor(child, node, ctx);
        return false;
    });
    // physical walks that recurse through one head also follow its next link.
    if (node->next) visitor(node->next, node, ctx);
}

bool ast_any_core_child(AstNode* node, AstChildPredicate predicate, void* ctx) {
    return node && predicate && ast_apply_core_fields(node, [&](AstNode* child, bool list) {
        for (AstNode* item = child; item; item = list ? item->next : NULL)
            if (predicate(item, ctx)) return true;
        return false;
    });
}

typedef struct AstIndexEdge {
    AstNode* child;
    AstNode* parent;
    AstFunctionId owner_function;
    bool sibling;
} AstIndexEdge;

typedef struct AstIndexWalk {
    AstIndex* index;
    const LangProfile* profile;
    lam::ArrayList<AstIndexEdge> pending;
    bool failed;
} AstIndexWalk;

typedef struct AstIndexChildren {
    AstIndexWalk* walk;
    AstFunctionId owner_function;
} AstIndexChildren;

static void ast_index_collect_child(AstNode* child, AstNode* parent, void* opaque) {
    auto* children = (AstIndexChildren*)opaque;
    AstIndexWalk* walk = children->walk;
    if (child && !walk->failed && !walk->pending.append({child, parent, children->owner_function, false}))
        walk->failed = true;
}

static void ast_index_push_children(AstIndexWalk* walk, AstNode* node, AstFunctionId owner) {
    size_t first = walk->pending.size();
    AstIndexChildren children = {walk, owner};
    ast_apply_core_fields(node, [&](AstNode* child, bool) {
        ast_index_collect_child(child, node, &children);
        return walk->failed;
    });
    if (node->next && !walk->pending.append({node->next, node, owner, true})) walk->failed = true;
    if (walk->profile && walk->profile->visit_ext_children)
        walk->profile->visit_ext_children(node, ast_index_collect_child, &children);
    // reverse just these edges so the work list retains depth-first source order.
    for (size_t end = walk->pending.size(); first + 1 < end; first++) {
        AstIndexEdge edge = walk->pending[--end];
        walk->pending[end] = walk->pending[first];
        walk->pending[first] = edge;
    }
}

static void ast_index_visit(AstIndexWalk* walk, const AstIndexEdge& edge) {
    AstNode* child = edge.child;
    AstNode* parent = edge.parent;
    // the next link inherits the preceding sibling's structural parent.
    AstFunctionId owner = edge.owner_function;
    AstNodeId parent_id = ast_index_find(walk->index, parent);
    if (edge.sibling) {
        if (parent_id != AST_NODE_ID_INVALID) {
            AstFunctionId sibling_owner = walk->index->owner_functions[parent_id];
            parent_id = walk->index->parent_ids[parent_id];
            // A sibling inherits the structural parent's function owner, not
            // the preceding sibling's function. A shared fragment can be
            // projected into a synthetic callable, however; retain that
            // projection after its first sibling has adopted the walk owner.
            owner = ast_index_parent_function(walk->index, parent_id);
            AstNode* sibling_function = sibling_owner < walk->index->function_count
                ? walk->index->functions[sibling_owner].node : NULL;
            bool shared_function_fragment = sibling_function &&
                child->source_span.start_byte >= sibling_function->source_span.start_byte &&
                child->source_span.end_byte <= sibling_function->source_span.end_byte;
            if (sibling_owner == edge.owner_function && shared_function_fragment) {
                owner = sibling_owner;
            }
        }
    }
    // Shared AST fragments can be retained by a synthetic callable (for
    // example a class-field initializer). Revisit their descendants under the
    // new owner so identifier facts are projected into that callable as well.
    AstNodeId existing_id = ast_index_find(walk->index, child);
    if (existing_id != AST_NODE_ID_INVALID) {
        bool is_function = ast_index_node_is_function(child);
        AstFunctionId child_owner = is_function
            ? walk->index->owner_functions[existing_id]
            : owner;
        if ((!is_function && walk->index->owner_functions[existing_id] == child_owner) ||
                (is_function && child_owner == edge.owner_function)) return;
        if (!is_function) walk->index->owner_functions[existing_id] = child_owner;
        ast_index_push_children(walk, child, child_owner);
        return;
    }
    // Source spans recover the innermost function when a malformed or shared
    // list edge leaves the traversal owner stale. The structural owner remains
    // the fallback for synthetic nodes without a meaningful span.
    uint32_t best_span = UINT32_MAX;
    // Normal core/profile edges have an exact structural owner. Only an
    // orphaned malformed/shared edge needs source-span recovery (LC4.11).
    if (parent_id == AST_NODE_ID_INVALID &&
            child->source_span.end_byte > child->source_span.start_byte) {
        for (AstFunctionId i = 0; i < walk->index->function_count; i++) {
            AstNode* function = walk->index->functions[i].node;
            if (!function || function->source_span.start_byte > child->source_span.start_byte ||
                    function->source_span.end_byte < child->source_span.end_byte) continue;
            uint32_t span = function->source_span.end_byte - function->source_span.start_byte;
            if (span < best_span) {
                best_span = span;
                owner = i;
            }
        }
    }
    AstNodeId id = ast_index_add(walk->index, child, parent_id, owner);
    if (id == AST_NODE_ID_INVALID) {
        walk->failed = true;
        return;
    }
    if (walk->profile && walk->profile->publish_ext_facts &&
            !walk->profile->publish_ext_facts(child, walk->index)) {
        walk->failed = true;
        return;
    }
    AstFunctionId child_owner = edge.sibling ? owner : edge.owner_function;
    if (ast_index_node_is_function(child)) {
        owner = ast_index_add_function(walk->index, child,
            ast_index_parent_function(walk->index, parent_id));
        if (owner == AST_FUNCTION_ID_INVALID) {
            walk->failed = true;
            return;
        }
        walk->index->owner_functions[id] = owner;
        child_owner = owner;
    }
    ast_index_push_children(walk, child, child_owner);
}

static bool ast_index_walk_root(AstIndex* index, AstNode* root, AstNode* parent,
        const LangProfile* profile) {
    if (!root) return true;
    AstNodeId parent_id = ast_index_find(index, parent);
    AstFunctionId parent_function = ast_index_parent_function(index, parent_id);
    AstFunctionId owner = parent_function;
    AstNodeId id = ast_index_add(index, root, parent_id, owner);
    if (id == AST_NODE_ID_INVALID) return false;
    if (profile && profile->publish_ext_facts &&
            !profile->publish_ext_facts(root, index)) return false;
    if (ast_index_node_is_function(root)) {
        owner = ast_index_add_function(index, root, parent_function);
        if (owner == AST_FUNCTION_ID_INVALID) return false;
        index->owner_functions[id] = owner;
    }
    // long sibling chains must use work-list storage instead of native frames.
    AstIndexWalk walk = {index, profile, lam::ArrayList<AstIndexEdge>(MEM_CAT_TEMP, 0), false};
    ast_index_push_children(&walk, root, owner);
    while (!walk.failed && !walk.pending.empty()) {
        AstIndexEdge edge = walk.pending.back();
        walk.pending.remove(walk.pending.size() - 1);
        ast_index_visit(&walk, edge);
    }
    return !walk.failed;
}

// ---------------------------------------------------------------------------
// Complete Lambda child traversal
// ---------------------------------------------------------------------------

static bool ast_visit_lambda_extension(AstNode* node, AstLambdaChildVisitor visit, void* ctx) {
#define V(field) do { AstNode* _c = (AstNode*)(field); if (_c) visit(_c, ctx); } while (0)
#define VLIST(field) do { \
        for (AstNode* _i = (AstNode*)(field); _i; _i = _i->next) visit(_i, ctx); \
    } while (0)
    switch (node->node_type) {
    case AST_NODE_ELEMENT:
        V(((AstElementNode*)node)->tag_expr);
        VLIST(((AstElementNode*)node)->item);
        VLIST(((AstElementNode*)node)->content);
        break;
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM:
        // build_assignment_statement_from_parts keeps the parsed LHS in the
        // shared `left` alias while the Lambda statement's real operands are
        // the decomposed place: object + key chain + value. Semantic walks
        // see only that place. The index also retains the parsed left alias.
        V(((AstCompoundAssignNode*)node)->object);
        VLIST(((AstCompoundAssignNode*)node)->key);
        V(((AstCompoundAssignNode*)node)->value);
        break;
    case AST_NODE_FOR_EXPR: {
        AstForNode* fr = (AstForNode*)node;
        VLIST(fr->loop);
        VLIST(fr->let_clause);
        V(fr->where);
        V(fr->group);
        VLIST(fr->order);
        V(fr->limit);
        V(fr->offset);
        V(fr->then);
        break;
    }
    case AST_NODE_FOR_CLAUSE: {
        AstLoopNode* lp = (AstLoopNode*)node;
        V(lp->as);
        V(lp->on);
        VLIST(lp->join_keys);
        break;
    }
    case AST_NODE_JOIN_KEY:
        V(((AstJoinKey*)node)->prior_expr);
        V(((AstJoinKey*)node)->new_expr);
        break;
    case AST_NODE_ORDER_SPEC:       V(((AstOrderSpec*)node)->expr); break;
    case AST_NODE_GROUP_CLAUSE:     VLIST(((AstGroupClause*)node)->keys); break;
    case AST_NODE_GROUP_KEY:        V(((AstGroupKey*)node)->expr); break;
    case AST_NODE_PATH_INDEX_EXPR:
        V(((AstPathIndexNode*)node)->base_path);
        V(((AstPathIndexNode*)node)->segment_expr);
        break;
    case AST_NODE_NAVIGATION_EXPR:  V(((AstNavigationNode*)node)->object); break;
    case AST_NODE_QUERY_EXPR:       V(((AstQueryNode*)node)->object); break;
    case AST_NODE_LIST:
        VLIST(((AstListNode*)node)->declare);
        VLIST(((AstListNode*)node)->item);
        break;
    case AST_NODE_CONSTRAINED_TYPE:
        V(((AstConstrainedTypeNode*)node)->base);
        V(((AstConstrainedTypeNode*)node)->constraint);
        break;
    case AST_NODE_OBJECT_TYPE: {
        AstObjectTypeNode* ot = (AstObjectTypeNode*)node;
        V(ot->base_type);
        VLIST(ot->item);
        VLIST(ot->content);
        VLIST(ot->methods);
        VLIST(ot->constraints);
        break;
    }
    case AST_NODE_PATTERN_SEQ:      VLIST(((AstPatternSeqNode*)node)->first); break;
    case AST_NODE_PATTERN_RANGE:
        V(((AstPatternRangeNode*)node)->start);
        V(((AstPatternRangeNode*)node)->end);
        break;
    case AST_NODE_PATTERN_ISLAND:   V(((AstPatternIslandNode*)node)->pattern); break;
    case AST_NODE_VIEW: {
        AstViewNode* vw = (AstViewNode*)node;
        V(vw->pattern);
        VLIST(vw->param);
        V(vw->body);
        for (AstStateEntry* s = vw->state; s; s = s->next_state) visit((AstNode*)s, ctx);
        for (AstEventHandler* h = vw->handler; h; h = h->next_handler) visit((AstNode*)h, ctx);
        break;
    }
    case AST_NODE_STATE_ENTRY:      V(((AstStateEntry*)node)->value); break;
    case AST_NODE_EVENT_HANDLER:
        VLIST(((AstEventHandler*)node)->param);
        V(((AstEventHandler*)node)->body);
        break;
    default: return false;
    }
#undef VLIST
#undef V
    return true;
}

void ast_visit_lambda_children(AstNode* node, AstLambdaChildVisitor visit, void* ctx) {
    if (!node || !visit || ast_visit_lambda_extension(node, visit, ctx)) return;
    struct Visit { AstLambdaChildVisitor visit; void* ctx; } callback = {visit, ctx};
    ast_any_core_child(node, [](AstNode* child, void* opaque) {
        Visit* state = (Visit*)opaque;
        state->visit(child, state->ctx);
        return false;
    }, &callback);
}

void ast_visit_lambda_index_extensions(AstNode* node, AstChildVisitor visit, void* ctx) {
    // The core index keeps structural aliases and sibling edges. Feed it only
    // Lambda's additional edges so it does not walk its own children twice.
    struct ExtensionVisit {
        AstNode* parent;
        AstChildVisitor visit;
        void* context;
    } state = {node, visit, ctx};
    ast_visit_lambda_extension(node, [](AstNode* child, void* context) {
        ExtensionVisit* state = (ExtensionVisit*)context;
        state->visit(child, state->parent, state->context);
    }, &state);
}

typedef bool (*AstBindingChildAction)(AstNode* child, void* context);

static bool ast_apply_binding_pattern_children(AstNode* node,
        AstBindingChildAction action, void* context) {
    if (!node || !action) return false;
    AstNode* child = NULL;
    switch (node->node_type) {
    case AST_NODE_ARRAY_PATTERN:
    case AST_NODE_ARRAY:
        child = ((AstArrayNode*)node)->item;
        break;
    case AST_NODE_MAP_PATTERN:
    case AST_NODE_MAP:
        child = ((AstMapNode*)node)->item;
        break;
    case AST_NODE_PROPERTY:
        child = ((AstPropertyNode*)node)->value;
        break;
    case AST_NODE_ASSIGN_PATTERN:
        child = ((AstAssignNode*)node)->left;
        break;
    case AST_NODE_REST_ELEMENT:
    case AST_NODE_REST_PROPERTY:
    case AST_NODE_SPREAD:
        child = ((AstSpreadNode*)node)->argument;
        break;
    default:
        return false;
    }
    for (; child; child = child->next) {
        if (action(child, context)) return true;
    }
    return false;
}

struct AstBindingChildVisit {
    AstChildVisitor visitor;
    AstNode* parent;
    void* context;
};

static bool ast_visit_binding_pattern_child(AstNode* child, void* opaque) {
    AstBindingChildVisit* visit = (AstBindingChildVisit*)opaque;
    visit->visitor(child, visit->parent, visit->context);
    return false;
}

void ast_visit_binding_pattern_children(AstNode* node, AstChildVisitor visitor,
        void* ctx) {
    if (!visitor) return;
    AstBindingChildVisit visit = {visitor, node, ctx};
    ast_apply_binding_pattern_children(node, ast_visit_binding_pattern_child,
        &visit);
}

struct AstBindingChildSearch {
    AstChildPredicate predicate;
    void* context;
    bool found;
};

static bool ast_find_binding_pattern_child(AstNode* child, void* opaque) {
    AstBindingChildSearch* search = (AstBindingChildSearch*)opaque;
    search->found = search->predicate(child, search->context);
    return search->found;
}

bool ast_any_binding_pattern_child(AstNode* node,
        AstChildPredicate predicate, void* ctx) {
    if (!predicate) return false;
    AstBindingChildSearch search = {predicate, ctx, false};
    ast_apply_binding_pattern_children(node, ast_find_binding_pattern_child,
        &search);
    return search.found;
}

bool ast_index_build_profile(AstIndex* index, AstNode* root, const LangProfile* profile) {
    if (!index) return false;
    ast_index_destroy(index);
    bool built = ast_index_walk_root(index, root, NULL, profile);
    if (built) ast_index_mark_published(index);
    // publication also constructs the query tables required by later passes.
    return built && index->graph_published;
}

bool ast_index_clone(AstIndex* destination, const AstIndex* source) {
    if (!destination || !source) return false;
    ast_index_destroy(destination);
    if (!ast_index_reserve(destination, source->count) ||
            !ast_index_reserve_declarations(&destination->scopes,
                &destination->scope_capacity, source->scope_count) ||
            !ast_index_reserve_declarations(&destination->bindings,
                &destination->binding_capacity, source->binding_count)) {
        ast_index_destroy(destination);
        return false;
    }
    size_t declaration_cursor = 0;
    AstDeclarationIdentity* declaration = NULL;
    while (AstDeclarationMap::next(source->declaration_ids, &declaration_cursor, &declaration)) {
        if (!ast_index_record_declaration(destination, declaration->declaration,
                declaration->kind, declaration->id)) {
            ast_index_destroy(destination);
            return false;
        }
    }
    destination->count = source->count;
    destination->scope_count = source->scope_count;
    destination->binding_count = source->binding_count;
    destination->class_count = source->class_count;
    destination->graph_published = source->graph_published;
    destination->const_folded_count = source->const_folded_count;
    if (source->count) {
        memcpy(destination->nodes, source->nodes, source->count * sizeof(AstNode*));
        memcpy(destination->parent_ids, source->parent_ids, source->count * sizeof(AstNodeId));
        memcpy(destination->owner_functions, source->owner_functions,
            source->count * sizeof(AstFunctionId));
        memcpy(destination->subtree_end, source->subtree_end,
            source->count * sizeof(AstNodeId));
        memcpy(destination->node_bindings, source->node_bindings,
            source->count * sizeof(AstBindingId));
    }
    if (source->scope_count) memcpy(destination->scopes, source->scopes,
        source->scope_count * sizeof(NameScope*));
    if (source->binding_count) memcpy(destination->bindings, source->bindings,
        source->binding_count * sizeof(NameEntry*));
    if (source->function_count) {
        destination->functions = (AstFunctionIndexEntry*)malloc(
            source->function_count * sizeof(AstFunctionIndexEntry));
        if (!destination->functions) {
            ast_index_destroy(destination);
            return false;
        }
        memcpy(destination->functions, source->functions,
            source->function_count * sizeof(AstFunctionIndexEntry));
        destination->function_count = source->function_count;
        destination->function_capacity = source->function_count;
    }
    if (destination->count && !ast_index_rehash(destination,
            source->slot_capacity ? source->slot_capacity : AST_INDEX_INITIAL_CAPACITY)) {
        ast_index_destroy(destination);
        return false;
    }
    if (!ast_index_rebuild_queries(destination)) {
        ast_index_destroy(destination);
        return false;
    }
    return true;
}

extern "C" int ast_index_compiler_pass(void* opaque) {
    AstIndexPassContext* pass = (AstIndexPassContext*)opaque;
    return pass && pass->index && pass->root && ast_index_build_profile(
        pass->index, pass->root, pass->profile);
}

bool ast_index_append_profile(AstIndex* index, AstNode* root, AstNode* parent,
        const LangProfile* profile) {
    AstIndexFragment fragment = {root, parent};
    return ast_index_append_profile_batch(index, &fragment, 1, profile);
}

bool ast_index_append_profile_batch(AstIndex* index, const AstIndexFragment* fragments,
        uint32_t count, const LangProfile* profile) {
    if (!index || (count && !fragments)) return false;
    // A fragment can share a declaration node with an earlier AST edge. Do
    // not rebuild the table: its IDs/facts are the identity held by promoted
    // definitions and by the P3 const pass.
    bool changed = false;
    for (uint32_t i = 0; i < count; i++) {
        if (!fragments[i].root) return false;
        if (ast_index_find(index, fragments[i].root) != AST_NODE_ID_INVALID) continue;
        if (!ast_index_walk_root(index, fragments[i].root, fragments[i].parent, profile)) return false;
        changed = true;
    }
    if (changed) ast_index_mark_published(index);
    return index->graph_published;
}

void ast_index_destroy(AstIndex* index) {
    if (!index) return;
    ast_index_free_buffers(index->nodes, index->parent_ids, index->owner_functions,
        index->subtree_end, index->node_bindings);
    free(index->scopes); free(index->bindings);
    free(index->functions);
    AstDeclarationMap::destroy(index->declaration_ids);
    ast_index_free_queries(index);
    mem_free(index->slot_ids);
    memset(index, 0, sizeof(*index));
}

AstNodeId ast_index_find(const AstIndex* index, const AstNode* node) {
    if (!index || !node || !index->slot_capacity) return AST_NODE_ID_INVALID;
    return index->slot_ids[ast_index_probe(index->nodes, index->slot_ids,
        index->slot_capacity, node)];
}

AstNodeId ast_index_parent_id(const AstIndex* index, AstNodeId node_id) {
    return index && node_id < index->count ? index->parent_ids[node_id] : AST_NODE_ID_INVALID;
}

bool ast_index_visit_subtree(const AstIndex* index, AstNodeId root_id,
        AstIndexSubtreeVisitor visitor, void* context) {
    if (!index || !visitor || root_id == AST_NODE_ID_INVALID ||
            root_id >= index->count) return false;
    AstNodeId end = ast_index_subtree_end(index, root_id);
    if (end == AST_NODE_ID_INVALID) return false;
    for (AstNodeId node_id = root_id; node_id < end; node_id++) {
        if (!visitor(index, node_id, context)) return false;
    }
    return true;
}

AstNodeId ast_index_subtree_end(const AstIndex* index, AstNodeId root_id) {
    if (!index || root_id == AST_NODE_ID_INVALID || root_id >= index->count ||
            !index->subtree_end) return AST_NODE_ID_INVALID;
    AstNodeId end = index->subtree_end[root_id];
    return end > root_id && end <= index->count ? end : AST_NODE_ID_INVALID;
}

bool ast_index_node_descends(const AstIndex* index, AstNodeId node_id,
        AstNodeId ancestor_id) {
    AstNodeId end = ast_index_subtree_end(index, ancestor_id);
    return end != AST_NODE_ID_INVALID && node_id >= ancestor_id && node_id < end;
}

static const AstNodeId* ast_index_query_slice(const uint32_t* offsets,
        const AstNodeId* ids, uint32_t key_count, uint32_t key,
        uint32_t* count) {
    if (count) *count = 0;
    if (!offsets || key >= key_count) return NULL;
    uint32_t first = offsets[key];
    uint32_t end = offsets[key + 1];
    if (count) *count = end - first;
    return ids ? ids + first : NULL;
}

const AstNodeId* ast_index_binding_uses(const AstIndex* index,
        AstBindingId binding_id, uint32_t* count) {
    return index ? ast_index_query_slice(index->binding_use_offsets,
        index->binding_uses, index->binding_count, binding_id, count) : NULL;
}

const AstNodeId* ast_index_callee_calls(const AstIndex* index,
        AstBindingId binding_id, uint32_t* count) {
    return index ? ast_index_query_slice(index->callee_call_offsets,
        index->callee_calls, index->binding_count, binding_id, count) : NULL;
}

const AstNodeId* ast_index_object_member_uses(const AstIndex* index,
        AstNodeId object_id, uint32_t* count) {
    return index ? ast_index_query_slice(index->object_member_offsets,
        index->object_member_uses, index->count, object_id, count) : NULL;
}

const AstFunctionId* ast_index_function_children(const AstIndex* index,
        AstFunctionId function_id, uint32_t* count) {
    if (count) *count = 0;
    if (!index || !index->function_child_offsets) return NULL;
    uint32_t bucket = function_id < index->function_count ? function_id :
        function_id == AST_FUNCTION_ID_INVALID ? index->function_count : UINT32_MAX;
    if (bucket == UINT32_MAX) return NULL;
    uint32_t first = index->function_child_offsets[bucket];
    uint32_t end = index->function_child_offsets[bucket + 1];
    if (count) *count = end - first;
    return index->function_children ? index->function_children + first : NULL;
}

const AstFunctionReference* ast_index_function_references(const AstIndex* index,
        AstFunctionId function_id, uint32_t* count) {
    if (count) *count = 0;
    if (!index || function_id >= index->function_count ||
            !index->function_reference_offsets) return NULL;
    uint32_t first = index->function_reference_offsets[function_id];
    uint32_t end = index->function_reference_offsets[function_id + 1];
    if (count) *count = end - first;
    return index->function_references ? index->function_references + first : NULL;
}

bool ast_index_scan_profile_support(AstIndex* index,
        AstIndexProfileVisitor visitor, void* context) {
    if (!index || !visitor || !index->graph_published) return false;
    if (index->profile_support_scanned &&
            index->profile_support_visitor == visitor) {
        return index->profile_supported;
    }
    free(index->profile_support);
    index->profile_support = index->count ? (uint8_t*)calloc(index->count,
        sizeof(uint8_t)) : NULL;
    if (index->count && !index->profile_support) return false;
    index->profile_support_visitor = visitor;
    index->profile_support_scanned = true;
    index->profile_supported = true;
    for (AstNodeId node_id = 0; node_id < index->count;) {
        AstIndexProfileSupport support = visitor(index, node_id, context);
        index->profile_support[node_id] = (uint8_t)support;
        if (support == AST_INDEX_PROFILE_REJECT) {
            index->profile_supported = false;
            return false;
        }
        if (support == AST_INDEX_PROFILE_SKIP_SUBTREE) {
            AstNodeId end = ast_index_subtree_end(index, node_id);
            if (end > node_id) {
                node_id = end;
                continue;
            }
        }
        node_id++;
    }
    return true;
}

const AstNodeId* ast_index_function_overlay_nodes(const AstIndex* index,
        AstFunctionId function_id, uint32_t* count) {
    if (count) *count = 0;
    if (!index || function_id >= index->function_count ||
            !index->function_overlay_offsets) return NULL;
    uint32_t first = index->function_overlay_offsets[function_id];
    uint32_t end = index->function_overlay_offsets[function_id + 1];
    if (count) *count = end - first;
    return index->function_overlay_nodes ? index->function_overlay_nodes + first : NULL;
}

LambdaNameEntry* lambda_name_entry_alloc(Pool* pool) {
    LambdaNameEntry* entry = (LambdaNameEntry*)pool_calloc(pool, sizeof(LambdaNameEntry));
    if (entry) entry->has_lambda_binding_fields = true;
    return entry;
}

static uint32_t name_scope_hash(const String* name) {
    const NameMeta* meta = property_key_meta((NameRef)name);
    // ordinary pooled names already retain the spelling hash. Unique keys
    // keep identity comparison, but share the spelling probe sequence.
    return meta && meta->key_kind == NAME_KEY_STRING ? meta->hash
        : name_classify_ordinary(name->chars, name->len).hash;
}

static bool name_scope_matches(const String* stored, const String* name, bool by_bytes) {
    return stored == name || (by_bytes && stored && stored->len == name->len &&
        memcmp(stored->chars, name->chars, name->len) == 0);
}

static NameEntry* name_scope_lookup(const NameScope* scope, const String* name,
        bool by_bytes, uint32_t* hash = NULL) {
    if (!scope || !name) return NULL;
    const NameScopeDeclarations* declarations = scope->declarations;
    if (declarations && declarations->name_index) {
        uint32_t mask = declarations->name_index_capacity - 1;
        uint32_t slot = (hash ? *hash : name_scope_hash(name)) & mask;
        for (;;) {
            NameEntry* entry = declarations->name_index[slot];
            if (!entry) return NULL;
            if (name_scope_matches(entry->name, name, by_bytes)) return entry;
            slot = (slot + 1) & mask;
        }
    }
    for (NameEntry* entry = scope->first; entry; entry = entry->next) {
        if (name_scope_matches(entry->name, name, by_bytes)) return entry;
    }
    return NULL;
}

NameEntry* name_scope_lookup_name(const NameScope* scope, const String* name) {
    return name_scope_lookup(scope, name, false);
}

NameEntry* name_scope_lookup_name_bytes(const NameScope* scope, const String* name) {
    return name_scope_lookup(scope, name, true);
}

NameEntry* name_scope_lookup_chain(const NameScope* scope, const String* name) {
    if (!name) return NULL;
    uint32_t hash = 0;
    bool hashed = false;
    for (; scope; scope = scope->parent) {
        // Small scopes use pointer comparisons. Hash only on the first
        // indexed ancestor and reuse it for the rest of the search.
        if (!hashed && scope->declarations && scope->declarations->name_index) {
            hash = name_scope_hash(name);
            hashed = true;
        }
        if (NameEntry* entry = name_scope_lookup(scope, name, false, &hash)) return entry;
        if (scope == scope->parent) {
            log_error("scope lookup: circular parent scope");
            break;
        }
    }
    return NULL;
}

static void name_scope_index_insert(NameScopeDeclarations* declarations, NameEntry* entry) {
    uint32_t mask = declarations->name_index_capacity - 1;
    uint32_t slot = name_scope_hash(entry->name) & mask;
    for (;;) {
        NameEntry* current = declarations->name_index[slot];
        if (!current) {
            declarations->name_index[slot] = entry;
            declarations->name_index_count++;
            return;
        }
        // The first declaration retains its lookup identity during recovery.
        if (current->name == entry->name) return;
        slot = (slot + 1) & mask;
    }
}

static bool name_scope_index_rebuild(Pool* pool, NameScope* scope, uint32_t capacity) {
#if SIZE_MAX <= UINT32_MAX
    if (capacity > SIZE_MAX / sizeof(NameEntry*)) return false;
#endif
    NameEntry** entries = (NameEntry**)pool_calloc(pool,
        (size_t)capacity * sizeof(NameEntry*));
    if (!entries) return false;
    NameScopeDeclarations* declarations = scope->declarations;
    declarations->name_index = entries;
    declarations->name_index_capacity = capacity;
    declarations->name_index_count = 0;
    for (NameEntry* entry = scope->first; entry; entry = entry->next) {
        if (entry->name) name_scope_index_insert(declarations, entry);
    }
    return true;
}

bool name_scope_append(Pool* pool, NameScope* scope, NameEntry* entry) {
    if (!pool || !scope || !entry) return false;
    if (!scope->declarations) {
        scope->declarations = (NameScopeDeclarations*)pool_calloc(pool,
            sizeof(NameScopeDeclarations));
        if (!scope->declarations) return false;
    }
    NameScopeDeclarations* declarations = scope->declarations;
    uint32_t capacity = declarations->name_index_capacity;
    if (!capacity && declarations->entry_count >= 8) {
        capacity = 16;
        while (declarations->entry_count >= capacity - capacity / 4 - 1) {
            if (capacity > UINT32_MAX / 2) return false;
            capacity *= 2;
        }
    } else if (capacity && declarations->name_index_count >= capacity - capacity / 4 - 1) {
        if (capacity > UINT32_MAX / 2) return false;
        capacity *= 2;
    }
    // Publish the list link only after all allocations have succeeded.
    if (capacity != declarations->name_index_capacity &&
            !name_scope_index_rebuild(pool, scope, capacity)) return false;
    if (declarations->last) declarations->last->next = entry;
    else scope->first = entry;
    declarations->last = entry;
    declarations->entry_count++;
    if (capacity && entry->name) name_scope_index_insert(declarations, entry);
    return true;
}

void name_scope_restore(NameScope* scope, NameEntry* first, NameEntry* last) {
    if (!scope || !scope->declarations) return;
    scope->first = first;
    if (last) last->next = NULL;
    // The old hash may contain declarations from the rejected fragment.
    NameScopeDeclarations* declarations = scope->declarations;
    *declarations = {};
    declarations->last = last;
    for (NameEntry* entry = first; entry; entry = entry->next) declarations->entry_count++;
}

bool name_scope_plan_binding_slots(NameScope* scope) {
    if (!scope) return true;
    if (scope->binding_slots_planned) return true;
    uint32_t count = 0;
    for (NameEntry* entry = scope->first; entry; entry = entry->next) {
        if (count >= (uint32_t)INT32_MAX) return false;
        entry->slot = (int32_t)count++;
        entry->storage_assigned = true;
    }
    scope->binding_slot_count = count;
    scope->binding_slots_planned = true;
    return true;
}

AstBindingId ast_index_binding_id(const AstIndex* index, const AstNode* node) {
    AstNodeId node_id = ast_index_find(index, node);
    return index && node_id < index->count ? index->node_bindings[node_id] : AST_BINDING_ID_INVALID;
}

NameEntry* ast_index_binding(const AstIndex* index, AstBindingId id) { return index && id < index->binding_count ? index->bindings[id] : NULL; }

// adopted values and fields must walk in the same order (D4.2.5)
extern "C" bool ast_map_literal_keys_follow_contract(AstMapNode* map_node,
        TypeMap* expected) {
    // a plain map cannot acquire nominal identity through layout adoption (S11.3.1v2)
    if (!map_node || !expected || type_nominal_record((Type*)expected)) return false;
    ShapeEntry* expected_field = expected->shape;
    AstNode* item = map_node->item;
    while (expected_field && item) {
        if (item->node_type != AST_NODE_KEY_EXPR || !expected_field->name) return false;
        AstNamedNode* key = (AstNamedNode*)item;
        if (!key->name || key->name->len != expected_field->name->length ||
                memcmp(key->name->chars, expected_field->name->str,
                    key->name->len) != 0) {
            return false;
        }
        expected_field = typemap_next_field(expected, expected_field);
        item = item->next;
    }
    return !expected_field && !item;
}

// descriptor-based construction also supports dynamically tagged field slots.
extern "C" bool ast_map_contract_storage_fits(TypeMap* expected) {
    if (!expected || !expected->shape) return false;
    FOR_EACH_MAP_FIELD(expected, field) {
        if (!field->name || !field->type) return false;
        if (!shape_entry_storage_fits_data(field, expected->byte_size)) return false;
    }
    return true;
}

// native consumers additionally require a concrete field carrier.
extern "C" bool ast_map_contract_storage_valid(TypeMap* expected) {
    if (!ast_map_contract_storage_fits(expected)) return false;
    FOR_EACH_MAP_FIELD(expected, field)
        if (shape_entry_storage_type_id(field) == LMD_TYPE_ANY) return false;
    return true;
}

// bracket placeholders resolve contracts; the setter rechecks their exact keys
extern "C" Type* ast_map_path_leaf_contract(Type* root_contract,
        const AstCowPath* path, AstNode* terminal, bool terminal_is_member,
        int64_t* index_mask) {
    *index_mask = 0;
    Type* current = root_contract;
    for (int i = 0; i <= path->count && current; i++) {
        AstNode* segment = i == path->count ? terminal : path->segment[i];
        bool is_member = i == path->count ? terminal_is_member : path->is_member[i];
        AstNode* key_node = ast_unwrap_primary(segment);
        Item key = ItemNull;
        if (is_member && key_node && key_node->node_type == AST_NODE_IDENT) {
            key.item = ((uint64_t)LMD_TYPE_STRING << 56) |
                (uint64_t)(uintptr_t)((AstIdentNode*)key_node)->name;
        } else if (!is_member) {
            // any bracket key may be an exact int at runtime; the mask bit
            // makes the runtime confirm it before trusting this resolution
            key.item = (uint64_t)LMD_TYPE_INT << 56;
            *index_mask |= (int64_t)1 << i;
        } else {
            return NULL;
        }
        bool open_leaf = false;
        current = lambda_map_path_contract_step(current, key, &open_leaf);
        if (open_leaf) return current;
    }
    return current;
}

// recognize a closed owner cycle; each lowering checks its own storage and boundary proofs.
extern "C" bool ast_owner_permutation_plan(const AstIndex* index, AstNode* first, AstOwnerPermutationPlan* plan) {
    if (!index || !first || (first->node_type != AST_NODE_VAR_STAM &&
            first->node_type != AST_NODE_LET_STAM)) return false;
    AstNode* declared = ((AstLetNode*)first)->declare;
    if (!declared || declared->next || declared->node_type != AST_NODE_VARIABLE_DECLARATOR) return false;
    LambdaAstDeclaratorNode* scratch = (LambdaAstDeclaratorNode*)declared;
    AstNode* initial = ast_unwrap_primary_to_leaf(scratch->init);
    if (!initial || initial->node_type != AST_NODE_IDENT || !scratch->entry ||
            scratch->declared_type || scratch->is_type_definition) return false;
    NameEntry* next_owner = ((AstIdentNode*)initial)->entry;
    *plan = {}; plan->temporary = scratch;
    for (AstNode* move = first->next; move && plan->count < 8; move = move->next) {
        if (move->node_type != AST_NODE_ASSIGN_STAM) return false;
        AstAssignStamNode* assignment = (AstAssignStamNode*)move;
        if (!next_owner || assignment->target_entry != next_owner || assignment->object || assignment->key) return false;
        for (int i = 0; i < plan->count; i++) if (plan->owners[i] == next_owner) return false;
        plan->owners[plan->count++] = next_owner;
        AstNode* source = ast_unwrap_primary_to_leaf(assignment->value);
        if (!source || source->node_type != AST_NODE_IDENT) return false;
        next_owner = ((AstIdentNode*)source)->entry;
        if (next_owner == scratch->entry) { plan->last = move; break; }
    }
    if (!plan->last || plan->count < 2) return false;
    // an observable scratch is a snapshot, not an owner transfer (S9.1.2).
    for (AstNodeId i = 0; i < index->count; i++) {
        AstNode* use = index->nodes[i];
        if (use->node_type != AST_NODE_IDENT || ((AstIdentNode*)use)->entry != scratch->entry) continue;
        AstNodeId parent = ast_index_parent_id(index, i);
        while (parent < index->count && index->nodes[parent]->node_type == AST_NODE_PRIMARY)
            parent = ast_index_parent_id(index, parent);
        if (parent >= index->count || (index->nodes[parent] != declared && index->nodes[parent] != plan->last)) return false;
    }
    return true;
}

extern "C" TypeString* ast_string_literal_type(AstNode* node) {
    while (node && node->node_type == AST_NODE_PRIMARY &&
            ((AstPrimaryNode*)node)->expr) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    if (!node || node->node_type != AST_NODE_PRIMARY ||
            ((AstPrimaryNode*)node)->expr || !node->type ||
            !node->type->is_literal || node->type->type_id != LMD_TYPE_STRING) {
        return NULL;
    }
    TypeString* literal = (TypeString*)node->type;
    return literal->string ? literal : NULL;
}

// bounded source-order leaves; preserves the original AST for fallback replay.
extern "C" bool ast_collect_join_leaves(AstNode* node, AstNode** leaves, int* count) {
    AstNode* pending[LAMBDA_STRING_CONCAT_MAX_PARTS];
    int waiting = 0;
    pending[waiting++] = node;
    while (waiting) {
        AstNode* leaf = pending[--waiting];
        AstNode* value = ast_unwrap_primary_to_leaf(leaf);
        if (value && value->node_type == AST_NODE_BINARY &&
                ((AstBinaryNode*)value)->op == OPERATOR_JOIN) {
            if (waiting + 2 > LAMBDA_STRING_CONCAT_MAX_PARTS) return false;
            pending[waiting++] = ((AstBinaryNode*)value)->right;
            pending[waiting++] = ((AstBinaryNode*)value)->left;
        } else {
            if (*count >= LAMBDA_STRING_CONCAT_MAX_PARTS) return false;
            leaves[(*count)++] = leaf;
        }
    }
    return true;
}
