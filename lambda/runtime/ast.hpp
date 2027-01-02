#pragma once

#ifdef __cplusplus
extern "C" {
#endif

#include <sys/types.h>
#include <time.h>
#include <stdlib.h>
#include <string.h>
#include "lib/mempool.h"

#ifdef __cplusplus
}
#endif

#include "../lambda-data.hpp"
#include "ast-core.hpp"
#include "lambda/core/print.h"
#include "sys_func_registry.h"
#include "compiler_timing.hpp"
#include "type_contract.hpp"

typedef struct AstElementNode : AstMapNode {
    AstNode *content;  // first content node
    AstNode *tag_expr; // computed tag, or null for a literal name
} AstElementNode;

bool has_current_item_ref(AstNode* node);

// S11.4.8v2: nested binder sites establish slots before reference admission.
static inline bool ast_parameter_is_binder_site(const AstNamedNode* parameter) {
    TypeParam* type = parameter ? lambda_type_param(parameter->type) : NULL;
    Type* contract = type && type->contract_type
        ? type->contract_type : parameter ? parameter->declared_type : NULL;
    return type && (type->binder || lambda_type_contract_has_binder(contract, false));
}

typedef struct JubeModuleImport {
    String* module;
    String* alias;
    struct JubeModuleImport* next;
} JubeModuleImport;

// Query expression: expr?T (recursive) or expr.?T (direct)
typedef struct AstQueryNode : AstNode {
    AstNode *object;     // the data to search
    AstNode *query;      // the type pattern to match (primary_type)
    bool direct;         // true for .? (self-inclusive query)
} AstQueryNode;

// Path segment info for AstPathNode
typedef struct AstPathSegment {
    String* name;           // segment name (NULL for wildcards)
    LPathSegmentType type;   // LPATH_SEG_NORMAL, LPATH_SEG_WILDCARD, etc.
    int64_t int_value;      // value for LPATH_SEG_INT
} AstPathSegment;

typedef struct AstPathNode : AstNode {
    PathScheme scheme;           // logical, file, http, https, sys, or relative
    String* authority;            // named file authority, if present
    bool needs_authority;        // next name is the captured file hostname
    bool file_slash;             // file./ supplied an empty authority
    bool access;                 // evaluate the plan as ordinary provider access
    int context_path;            // S2.4.8 directory selected at evaluation time
    String* context_source;      // defining script's location, retained by the AST
    int segment_count;           // number of path segments
    AstPathSegment* segments;    // array of segment info (allocated in pool)
} AstPathNode;

// Path index expression: a computed `[k]` step inside a path literal (`\[k]`,
// `/.a[k]`), plus the static steps written after it (`\[k].name`). Every step
// of the literal is a key step (S2.4.2v5): unlike member access on a path
// value, `.name` here never reads the path's `name` property. The result is
// a path, or null when `k` names no key.
typedef struct AstPathIndexNode : AstNode {
    AstNode* base_path;      // the path literal so far: PATH_EXPR or PATH_INDEX_EXPR
    AstNode* segment_expr;   // expression for the computed key
    int segment_count;       // static steps after the computed key
    AstPathSegment* segments;
} AstPathIndexNode;

typedef struct AstNavigationNode : AstNode {
    AstNode* object;
    bool root;                // true for ./, false for .~~
} AstNavigationNode;

// occurrence lineage survives only a direct current-item access chain; a
// stored value never acquires a hidden parent/root (S10.4.3v2, S10.5.3v2).
static inline bool ast_navigation_chain_has_current(AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node) return false;
    if (node->node_type == AST_NODE_CURRENT_ITEM) return true;
    if (node->node_type == AST_NODE_NAVIGATION_EXPR)
        return ast_navigation_chain_has_current(((AstNavigationNode*)node)->object);
    if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) return false;
    return ast_navigation_chain_has_current(((LambdaAstFieldNode*)node)->object);
}

static inline AstNode* ast_navigation_direct_parent(AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node || (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR)) return NULL;
    AstNode* object = ((LambdaAstFieldNode*)node)->object;
    return ast_navigation_chain_has_current(object) ? object : NULL;
}

// CRetType, SysFuncArgDesc, and SysFuncInfo are now in sys_func_registry.h

typedef struct AstSysFuncNode : AstNode {
    SysFuncInfo* fn_info;
    // an error() call's 1-based source site; both tiers stamp it onto the
    // error the call constructs (S7.4.4). Zero for every other callee.
    uint32_t site_line;
    uint32_t site_column;
} AstSysFuncNode;

// Constrained type: type where (constraint)
// e.g., int where (5 < ~ < 10), string where (len(~) > 0)
typedef struct AstConstrainedTypeNode : AstNode {
    AstNode *base;          // base type (e.g., int, string)
    AstNode *constraint;    // constraint expression (uses ~ to refer to value)
} AstConstrainedTypeNode;

// The constrained type a type position names statically: an inline `T that p`,
// or a type definition bound to one, aliases included (`type P2 = Pos` binds
// Pos's own TypeConstrained). `is` and a match arm run its predicates from
// here, where a first-class type value carries none (S11.2.1, S11.4.6).
static inline TypeConstrained* ast_constrained_type(AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node) return NULL;
    Type* type = NULL;
    if (node->node_type == AST_NODE_CONSTRAINED_TYPE) {
        type = node->type;
    } else if (node->node_type == AST_NODE_IDENT) {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)node;
        AstNode* declaration = ident->entry ? ident->entry->node : NULL;
        if (!declaration || declaration->node_type != AST_NODE_VARIABLE_DECLARATOR ||
                !((LambdaAstDeclaratorNode*)declaration)->is_type_definition) return NULL;
        type = type_field_unwrap_simple_decl(declaration->type);
    }
    return lambda_type_is_constrained(type) ? (TypeConstrained*)type : NULL;
}

// The `that` layers a constrained type owes, innermost base first: `type
// Small = Pos that ~ < 10` owes Pos's before its own. Returns the count, or -1
// for a cyclic chain or a layer with no predicate, which no check may pass.
static inline int ast_constrained_type_layers(TypeConstrained* type,
        TypeConstrained** out) {
    int count = 0;
    for (Type* link = (Type*)type; lambda_type_is_constrained(link);
            link = type_field_unwrap_simple_decl(((TypeConstrained*)link)->base)) {
        TypeConstrained* layer = (TypeConstrained*)link;
        if (count == LAMBDA_CONSTRAINT_CHAIN_MAX || !layer->predicate_fn) return -1;
        out[count++] = layer;
    }
    for (int i = 0, j = count - 1; i < j; i++, j--) {
        TypeConstrained* outer = out[i];
        out[i] = out[j];
        out[j] = outer;
    }
    return count;
}

// The `that` bodies of those layers, in the same order: each is its predicate
// function's body, read here for what it names, never evaluated in place.
static inline int ast_constrained_type_predicates(TypeConstrained* type,
        AstNode** out) {
    TypeConstrained* layers[LAMBDA_CONSTRAINT_CHAIN_MAX];
    int count = ast_constrained_type_layers(type, layers);
    for (int i = 0; i < count; i++) out[i] = layers[i]->constraint;
    return count;
}

// direct Lambda calls share their target and argument layout between MIR and
// T0. Keeping the lookup here prevents either tier from silently treating a
// named operand as positional when a call has a static definition.
static inline AstFuncNode* ast_direct_call_function(LambdaAstCallNode* call) {
    AstNode* function = call ? ast_unwrap_primary(call->function) : NULL;
    if (!function || function->node_type != AST_NODE_IDENT) return NULL;
    NameEntry* entry = ((LambdaAstIdentNode*)function)->entry;
    AstNode* node = entry ? entry->node : NULL;
    if (!node || (node->node_type != AST_NODE_FUNC &&
            node->node_type != AST_NODE_FUNC_EXPR &&
            node->node_type != AST_NODE_PROC)) return NULL;
    return (AstFuncNode*)node;
}

// D7.1.3 (LR12-24): may a value expression carry an error its static type does
// not declare? The error enters only through a call (`call_may_defect` decides
// which) and flows through value positions: operands, conditions, branches,
// a member or index base, and an unannotated binding's
// initializer; an annotated binding is guarded. build_ast and the MIR solver
// share this walk and differ only in what they know about a call.
typedef bool (*AstCallDefectPredicate)(LambdaAstCallNode* call, void* ctx);
typedef bool (*AstValueNonErrorPredicate)(AstNode* value, void* ctx);

// The system call a `|>` pipe applies to its whole left operand (`d |> len`,
// `d |> split(",")`), with its row in `info`: the piped value is the call's
// first operand, absent from its argument list. The parser marks a call
// pipe_inject only as a pipe body with no free `~`.
static inline LambdaAstCallNode* ast_pipe_sys_call(AstNode* node, const SysFuncInfo** info) {
    if (!node || node->node_type != AST_NODE_PIPE ||
            ((LambdaAstBinaryNode*)node)->op != OPERATOR_PIPE) return NULL;
    AstNode* right = ast_unwrap_primary(((LambdaAstBinaryNode*)node)->right);
    if (!right || right->node_type != AST_NODE_CALL_EXPR ||
            !((LambdaAstCallNode*)right)->pipe_inject) return NULL;
    AstNode* callee = ast_unwrap_primary(((LambdaAstCallNode*)right)->function);
    if (!callee || callee->node_type != AST_NODE_SYS_FUNC) return NULL;
    if (info) *info = ((AstSysFuncNode*)callee)->fn_info;
    return (LambdaAstCallNode*)right;
}

// Static admission may use closed expression evidence without removing reification.
StaticBoundaryResult lambda_ast_boundary_relation(AstNode* source, Type* target,
    Type* proof_type = NULL);

static inline bool ast_block_may_carry_defect(AstNode* node,
    AstCallDefectPredicate call_may_defect, void* ctx, int depth);

static inline bool ast_value_may_carry_defect(AstNode* node,
        AstCallDefectPredicate call_may_defect, void* ctx, int depth) {
    while (node && node->node_type == AST_NODE_PRIMARY && ((AstPrimaryNode*)node)->expr) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    if (!node || depth > 16) return false;
    switch (node->node_type) {
    case AST_NODE_CONTENT:
    case AST_NODE_LIST:
        return ast_block_may_carry_defect(node, call_may_defect, ctx, depth);
    case AST_NODE_CALL_EXPR:
        return call_may_defect((LambdaAstCallNode*)node, ctx);
    case AST_NODE_IDENT: {
        NameEntry* entry = ((LambdaAstIdentNode*)node)->entry;
        if (entry && entry->admission_may_fail) return true;
        AstNode* binding = entry ? entry->node : NULL;
        return binding && binding->node_type == AST_NODE_VARIABLE_DECLARATOR &&
            !((LambdaAstDeclaratorNode*)binding)->declared_type &&
            ast_value_may_carry_defect(((LambdaAstDeclaratorNode*)binding)->init,
                call_may_defect, ctx, depth + 1);
    }
    case AST_NODE_UNARY:
        return ((AstUnaryNode*)node)->op != OPERATOR_PROPAGATE &&
            ast_value_may_carry_defect(((AstUnaryNode*)node)->operand,
                call_may_defect, ctx, depth + 1);
    case AST_NODE_BINARY: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        // S7.5.3v2: `or` preserves its left operand's error.
        return ast_value_may_carry_defect(binary->left, call_may_defect, ctx, depth + 1) ||
            ast_value_may_carry_defect(binary->right, call_may_defect, ctx, depth + 1);
    }
    case AST_NODE_IF_EXPR:
        return ast_value_may_carry_defect(((AstIfNode*)node)->cond,
                call_may_defect, ctx, depth + 1) ||
            ast_value_may_carry_defect(((AstIfNode*)node)->then,
                call_may_defect, ctx, depth + 1) ||
            ast_value_may_carry_defect(((AstIfNode*)node)->otherwise,
                call_may_defect, ctx, depth + 1);
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
        return ast_value_may_carry_defect(((LambdaAstFieldNode*)node)->object,
            call_may_defect, ctx, depth + 1);
    case AST_NODE_PIPE: {
        // `d |> f(x)` into a system row is `f(d, x)`: the call answers (its
        // S11.4.3 flag covers `d`), and a row passing an operand's error
        // through (S7.9.3) carries the piped one
        const SysFuncInfo* info = NULL;
        LambdaAstCallNode* call = ast_pipe_sys_call(node, &info);
        return call && (call_may_defect(call, ctx) ||
            (!sysfunc_observes_error(info) &&
             ast_value_may_carry_defect(((LambdaAstBinaryNode*)node)->left,
                call_may_defect, ctx, depth + 1)));
    }
    default:
        return false;
    }
}

// shared conservative producer proof used before eliding any typed boundary
bool ast_expr_may_defect(AstNode* node, int depth);

// S11.4.3 (LR12-25, LR12-36): may an error reach a system function's
// reject-error parameter, making it the call's value? Through an operand whose
// type admits error -- an explicit `any` included -- or that may carry a
// defect; each tier asks with what it knows about a call, as for
// ast_value_may_carry_defect. `piped` is a `|>` pipe's injected left operand.
static inline bool ast_sys_operands_error_may_reach(const SysFuncInfo* info,
        AstNode* piped, AstNode* args, AstCallDefectPredicate call_may_defect,
        void* ctx, AstValueNonErrorPredicate proven_non_error = NULL) {
    if (!sysfunc_params_reject_error(info)) return false;
    for (AstNode* arg = piped ? piped : args; arg;
            arg = arg == piped ? args : arg->next) {
        // a tier's admitted carrier can refine the conservative source type.
        if (proven_non_error && proven_non_error(arg, ctx)) continue;
        if ((arg->type && lambda_type_accepts_error(arg->type)) ||
                ast_value_may_carry_defect(arg, call_may_defect, ctx, 0)) return true;
    }
    return false;
}

// D7.1.3: the statement and literal kinds that may originate a defect
// whatever the compiler knows -- a store's bounds, key domain or element type
// (TE-18 S1), a launch's admission, a statement handler's fresh raise, a
// deferred object field (S11.4.10), a runtime-shaped map. Both may_defect
// scans (build_ast's and the MIR solve) ask this before their own gates.
static inline bool ast_node_originates_defect(AstNode* node) {
    switch (node->node_type) {
    case AST_NODE_UNARY: {
        AstUnaryNode* unary = (AstUnaryNode*)node;
        // S7.6.3v3: propagation can complete an otherwise scalar callable.
        return unary->op == OPERATOR_PROPAGATE && unary->operand &&
            lambda_type_accepts_error(unary->operand->type);
    }
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        return call->propagate && lambda_type_has_proven_error(call->propagated_error_type);
    }
    case AST_NODE_INDEX_ASSIGN_STAM: case AST_NODE_MEMBER_ASSIGN_STAM:
    case AST_NODE_CRUD_STAM: case AST_NODE_OPEN_STAM:
    case AST_NODE_START: case AST_NODE_HANDLER_STAM:
        return true;
    case AST_NODE_OBJECT_LITERAL:
        return ((AstObjectLiteralNode*)node)->deferred_fields != 0;
    case AST_NODE_MAP:
        return ((AstMapNode*)node)->has_computed_key;
    case AST_NODE_ELEMENT:
        return ((AstElementNode*)node)->tag_expr != NULL;
    default:
        return false;
    }
}

static inline bool ast_call_may_force_virtual_content(LambdaAstCallNode* call) {
    AstNode* callee = call ? ast_unwrap_primary(call->function) : NULL;
    if (!callee || callee->node_type != AST_NODE_SYS_FUNC ||
            !((AstSysFuncNode*)callee)->fn_info ||
            ((AstSysFuncNode*)callee)->fn_info->fn != SYSFUNC_LEN) return false;
    AstNode* source = ast_unwrap_primary(call->argument);
    if (source && source->node_type == AST_NODE_ELEMENT) return false;
    bool nullable = false;
    Type* base = source && source->type
        ? lambda_type_nullable_lane_base(source->type, &nullable) : NULL;
    // S7.4.3/D7.1.3: a deferred host read is a defect beside len's int
    // contract. Prepared child arrays and concrete scalars need no read.
    return !base || base->type_id == LMD_TYPE_ANY ||
        is_element_family_type_id(base->type_id) || base->type_id == LMD_TYPE_PATH;
}

// Resolve the callee's conversion target independently of its outcome type.
Type* ast_called_type_target(AstNode* function);

// LR03-13 (S11.4.1v3, S7.7.1): a call through a declared function-type
// contract -- a binding or parameter annotated `fn (...) T` -- checks its
// result against T where the call is made, because admitting the function
// value tested only its colour (S11.1.5v2). Returns that T, or NULL when a
// direct callee's own declared return governs, the contract leaves the return
// open, or a binder makes T depend on the invocation.
static inline Type* ast_call_contract_return(LambdaAstCallNode* call) {
    AstNode* function = call ? ast_unwrap_primary(call->function) : NULL;
    if (!function || function->node_type != AST_NODE_IDENT ||
            ast_direct_call_function(call)) return NULL;
    AstNode* binding = ((LambdaAstIdentNode*)function)->entry
        ? ((LambdaAstIdentNode*)function)->entry->node : NULL;
    Type* declared = NULL;
    if (binding && binding->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        declared = ((LambdaAstDeclaratorNode*)binding)->declared_type;
    } else if (binding && binding->node_type == AST_NODE_PARAM) {
        TypeParam* parameter = lambda_type_param(binding->type);
        declared = parameter && parameter->has_explicit_contract
            ? parameter->contract_type : NULL;
    }
    TypeFunc* contract = lambda_type_func_signature(declared);
    if (!contract || !contract->has_explicit_return_contract || contract->binder_count ||
            !contract->return_contract || contract->return_contract == &TYPE_ANY) return NULL;
    return contract->return_contract;
}

// LR12-11 (S9.1.2): a direct call whose callee may return (part of) a
// parameter hands back an object its caller may still hold. Both tiers
// share-mark such a result at the call site, so a write on either side detaches.
static inline bool ast_call_may_return_argument(AstNode* expr) {
    AstNode* node = ast_unwrap_primary(expr);
    if (!node || node->node_type != AST_NODE_CALL_EXPR) return false;
    AstFuncNode* callee = ast_direct_call_function((LambdaAstCallNode*)node);
    for (AstNamedNode* param = callee ? callee->param : NULL; param;
            param = (AstNamedNode*)((AstNode*)param)->next) {
        if (param->entry && param->entry->cow_param_returned) return true;
    }
    return false;
}

static inline bool ast_call_result_needs_capture(AstNode* expr) {
    return ast_call_may_return_argument(expr) || ast_call_returns_retained_container(expr);
}


static inline bool ast_call_has_named_args(const LambdaAstCallNode* call) {
    for (AstNode* arg = call ? call->argument : NULL; arg; arg = arg->next) {
        if (arg->node_type == AST_NODE_NAMED_ARG) return true;
    }
    return false;
}

// The named-argument adapter stages values without mutable caller homes.
static inline bool ast_named_sys_args_supported(const AstNode* callee) {
    if (!callee || callee->node_type != AST_NODE_SYS_FUNC) return false;
    const SysFuncInfo* info = ((const AstSysFuncNode*)callee)->fn_info;
    return info && (!info->is_proc || info->is_async);
}

// explicit sized/u64 conversion calls use a Type producer, not a callable.
static inline Type* ast_numeric_type_call_target(const LambdaAstCallNode* call) {
    if (!call || call->pipe_inject || !call->argument || call->argument->next) return NULL;
    AstNode* target = ast_unwrap_primary_to_leaf(call->function);
    Type* type = target && target->node_type == AST_NODE_TYPE ? ast_called_type_target(target) : NULL;
    return type && (type->type_id == LMD_TYPE_NUM_SIZED || type->type_id == LMD_TYPE_UINT64)
        ? type : NULL;
}

static inline AstNode* ast_positional_call_argument(AstNode* arguments,
        AstNode* receiver, int position) {
    if (position < 0) return NULL;
    if (receiver) {
        if (!position) return receiver;
        position--;
    }
    while (arguments && position--) arguments = arguments->next;
    return arguments;
}

static inline void ast_resolve_call_args(AstNode* arg_list, AstFuncNode* fn_node,
        int arg_count, AstNode** resolved_args, int parameter_shift = 0) {
    if (!resolved_args) return;
    AstNode* arg = arg_list;
    while (fn_node && arg && arg->node_type != AST_NODE_NAMED_ARG) {
        arg = arg->next;
    }

    if (fn_node && arg) {
        int positional_idx = parameter_shift;
        for (arg = arg_list; arg; arg = arg->next) {
            if (arg->node_type == AST_NODE_NAMED_ARG) {
                AstNamedNode* named_arg = (AstNamedNode*)arg;
                int param_idx = 0;
                for (AstNamedNode* param = fn_node->param; param;
                        param = (AstNamedNode*)((AstNode*)param)->next, param_idx++) {
                    if (param->name && named_arg->name &&
                            param->name->len == named_arg->name->len &&
                            memcmp(param->name->chars, named_arg->name->chars,
                                param->name->len) == 0) {
                        if (param_idx < LAMBDA_MAX_FUNCTION_ARGS) {
                            resolved_args[param_idx] = named_arg->as;
                        }
                        break;
                    }
                }
            } else {
                while (positional_idx < LAMBDA_MAX_FUNCTION_ARGS &&
                        resolved_args[positional_idx]) {
                    positional_idx++;
                }
                if (positional_idx < LAMBDA_MAX_FUNCTION_ARGS) {
                    resolved_args[positional_idx++] = arg;
                }
            }
        }
        return;
    }

    arg = arg_list;
    for (int i = 0; i < arg_count && i + parameter_shift < LAMBDA_MAX_FUNCTION_ARGS; i++) {
        resolved_args[i + parameter_shift] = arg;
        arg = arg->next;
    }
}

// the receiver remains in its pipe; argument proofs see its actual parameter position
static inline int ast_resolve_call_arguments(LambdaAstCallNode* call, AstFuncNode* target,
        int source_count, AstNode** resolved) {
    int shift = call->pipe_inject ? 1 : 0;
    ast_resolve_call_args(call->argument, target, source_count, resolved, shift);
    if (shift) resolved[0] = call->pipe_receiver;
    return source_count + shift;
}

// A `var` parameter borrows the caller's binding rather than receiving a
// value copy. Direct T0 calls use these resolved entries to publish the
// callee's replacement root back into that exact caller slot on return.
static inline bool ast_type_func_has_var_parameter(const TypeFunc* signature) {
    if (!signature || signature->type_id != LMD_TYPE_FUNC) return false;
    for (const TypeParam* param = signature->param; param; param = param->next) {
        if (param->is_var_param) return true;
    }
    return false;
}

// `any[]` is still a declaration contract, but its element boundary accepts
// every Item. T0's ordinary COW setter therefore supplies the full contract;
// only a narrower element type needs the checked-store runtime entry.
static inline Type* ast_declared_array_element(Type* declared) {
    LambdaArrayContractInfo info = {};
    return lambda_array_contract_info(declared, &info)
        ? type_field_unwrap_simple_decl(info.immediate_element) : NULL;
}

static inline bool ast_declared_type_is_open_any_array(Type* declared) {
    Type* element = ast_declared_array_element(declared);
    return element && element->type_id == LMD_TYPE_ANY;
}

static inline bool ast_has_integer_literal(AstNode* node) {
    return node->node_type == AST_NODE_PRIMARY && !((AstPrimaryNode*)node)->expr &&
        node->type == &LIT_INT &&
        ((AstPrimaryNode*)node)->literal_value_kind == AST_PRIMARY_LITERAL_VALUE_INT;
}

static inline bool ast_sole_declaration_read(const AstIndex* index,
        LambdaAstDeclaratorNode* declaration, AstNode* read) {
    uint32_t count = 0, reads = 0;
    const AstNodeId* uses = ast_index_binding_uses(index,
        ast_index_find_binding_entry(index, declaration->entry), &count);
    read = ast_unwrap_primary_to_leaf(read);
    for (uint32_t i = 0; i < count; i++) {
        AstNode* use = index->nodes[uses[i]];
        if (use == declaration || use == declaration->id) continue;
        if (use != read) return false;
        reads++;
    }
    return reads == 1;
}

static inline bool ast_literal_map_arm_matches(TypeMap* arm, void* data) {
    return arm->is_trusted_contract && ast_map_contract_storage_fits(arm) &&
        ast_map_literal_keys_follow_contract((AstMapNode*)data, arm);
}

// D4.2.5: both tiers may construct directly in a single trusted arm.
static inline TypeMap* ast_literal_map_destination(Type* target, AstNode* literal) {
    TypeMap* shape = (TypeMap*)lambda_type_nonnull_map_contract(target);
    if (shape) return ast_literal_map_arm_matches(shape, literal) ? shape : NULL;
    bool ambiguous = false;
    lambda_type_select_map_arm(target, &shape, &ambiguous, ast_literal_map_arm_matches, literal);
    return ambiguous ? NULL : shape;
}

static inline bool ast_declared_type_is_map(Type* declared) {
    Type* semantic = type_field_unwrap_simple_decl(declared);
    // optional records retain their field boundary on every write (D4.2.5).
    return semantic && (semantic->type_id == LMD_TYPE_MAP ||
        lambda_type_nonnull_map_contract(semantic));
}

// the entry a member read resolves (a repeated literal key's last, S1.6)
ShapeEntry* find_shape_read_field_by_name(TypeMap* map_type, const char* name, int name_len);

// explicit receiver fields share the same binding as bare method fields
static inline ShapeEntry* ast_object_member_field(TypeObject* owner,
        AstNode* object, AstNode* key) {
    object = ast_unwrap_primary_to_leaf(object);
    key = ast_unwrap_primary_to_leaf(key);
    if (!owner || !object || object->node_type != AST_NODE_CURRENT_ITEM ||
            !key || key->node_type != AST_NODE_IDENT) return NULL;
    String* name = ((LambdaAstIdentNode*)key)->name;
    return find_shape_read_field_by_name((TypeMap*)owner, name->chars, name->len);
}

// Object fields take precedence over methods at member lookup time. Keep the
// same table walk available to both T0 admission and execution so a callable
// field cannot be mistaken for a bound method.
static inline TypeMethod* ast_lookup_object_method(TypeObject* object,
        const String* name) {
    if (!object || !name) return NULL;
    for (TypeObject* owner = object; owner; owner = owner->base) {
        FOR_EACH_MAP_FIELD(owner, field) {
            if (field->name && field->name->length == name->len &&
                    memcmp(field->name->str, name->chars, name->len) == 0) {
                return NULL;
            }
        }
    }
    for (TypeObject* owner = object; owner; owner = owner->base) {
        for (TypeMethod* method = owner->methods; method; method = method->next) {
            if (method->name && method->name->length == name->len &&
                    memcmp(method->name->str, name->chars, name->len) == 0) {
                return method;
            }
        }
    }
    return NULL;
}

// A top-level `any` contract carries no narrower occurrence or element
// invariant. It therefore needs the ordinary runtime COW setter, unlike a
// declared map/array contract that must route through its checked setter.
static inline bool ast_declared_type_is_open_item(Type* declared) {
    Type* semantic = type_field_unwrap_simple_decl(declared);
    if (!semantic) return false;
    if (semantic->type_id == LMD_TYPE_ANY) return true;
    // `any | error` is normalized to the same open value contract at its
    // mutation boundary, but it may still retain its union graph in the AST.
    if (!lambda_type_is_union(semantic)) return false;
    TypeBinary* binary = (TypeBinary*)semantic;
    Type* left = type_field_unwrap_simple_decl(binary->left);
    Type* right = type_field_unwrap_simple_decl(binary->right);
    return (left && left->type_id == LMD_TYPE_ANY) ||
        (right && right->type_id == LMD_TYPE_ANY);
}

// `arg_nodes` (optional) receives the resolved argument node for each `var`
// parameter, so a caller can tell a PLACE borrow (`f(var m.rows[i])`, CW25)
// from a bare-binding borrow. A place has no NameEntry of its own, so its
// `entries` slot stays NULL: its caller transports a rooted home and publishes
// replacements through the evaluated path (D5.4.6).
static inline bool ast_direct_call_var_parameter_entries(LambdaAstCallNode* call,
        const TypeFunc* signature, NameEntry** entries,
        AstNode** arg_nodes = NULL) {
    AstFuncNode* target = ast_direct_call_function(call);
    if (!target || !signature || !entries || signature->is_variadic ||
            signature->param_count < 0 ||
            signature->param_count > LAMBDA_MAX_FUNCTION_ARGS) {
        return false;
    }

    int source_count = 0;
    for (AstNode* arg = call->argument; arg; arg = arg->next) source_count++;
    // an omitted optional parameter takes its default in the callee frame,
    // as for any direct call; only `var` positions need a caller place.
    int supplied = source_count + (call->pipe_inject ? 1 : 0);
    if (supplied < signature->required_param_count ||
            supplied > signature->param_count) return false;

    AstNode* resolved[LAMBDA_MAX_FUNCTION_ARGS] = {0};
    ast_resolve_call_arguments(call, target, source_count, resolved);
    const TypeParam* param = signature->param;
    for (int index = 0; index < signature->param_count; index++, param = param->next) {
        entries[index] = NULL;
        if (arg_nodes) arg_nodes[index] = NULL;
        if (!param || !param->is_var_param) continue;
        AstNode* argument = ast_unwrap_primary(resolved[index]);
        // an omitted `var` argument has no caller place to borrow
        if (!argument || ast_is_omitted_argument(argument)) return false;
        if (arg_nodes) arg_nodes[index] = argument;
        if (argument->node_type != AST_NODE_IDENT) {
            // CW25: a member/index path is a place borrow. Only shapes the
            // spine walker can name are admitted; anything else is still
            // refused so the caller falls back to the ordinary call protocol.
            AstCowPath probe = {};
            if (!arg_nodes || !ast_collect_cow_path(&probe, argument) ||
                    probe.count == 0) {
                return false;
            }
            continue;
        }
        NameEntry* entry = ((LambdaAstIdentNode*)argument)->entry;
        if (!entry || entry->import) return false;
        for (int prior = 0; prior < index; prior++) {
            if (entries[prior] == entry) return false;
        }
        entries[index] = entry;
    }
    return true;
}

// Loop key filter: controls which entries to iterate
enum LoopKeyFilter {
    LOOP_KEY_ALL    = 0,  // all entries (default): for k, v in container
    LOOP_KEY_INT    = 1,  // indexed only: for k:int, v in container
    LOOP_KEY_SYMBOL = 2,  // keyed only: for k:symbol, v in container
};

// for AST_NODE_FOR_CLAUSE - extended with index variable and key filter
typedef struct AstJoinKey : AstNode {
    AstNode* prior_expr;        // key expression evaluated against the tuple stream so far
    AstNode* new_expr;          // key expression evaluated against this loop source
} AstJoinKey;

typedef struct AstLoopNode : AstNode {
    String* name;               // primary loop variable (v in 'for v in expr')
    String* index_name;         // optional index variable (k in 'for k, v in expr'), NULL if not present
    // Builder-resolved binding identities consumed directly by both backends.
    // The spelling remains syntax only; lowering must not recreate this edge.
    NameEntry* entry;
    NameEntry* index_entry;
    AstNode *as;                // collection expression
    AstNode *on;                // optional join condition (`on a.k == b.k`)
    AstJoinKey* join_keys;      // linked list of equi-join key pairs
    LoopKeyFilter key_filter;   // key type filter (ALL, INT, SYMBOL)
    bool key_only;              // for k at expr: bind primary variable to keys, not values
    bool optional;              // true for null-padded left join (`name? in ... on ...`)
    // CW30/S9.2.3: the body may write this level's collection root, so both
    // tiers snapshot at the loop head (share-mark + independent handle).
    // Computed once at for-node completion; the general (non-mutating) loop
    // stays untouched on both tiers.
    bool snapshot_collection;
    int join_key_count;
} AstLoopNode;

// Order specification within for-expression: expr [asc|desc]
typedef struct AstOrderSpec : AstNode {
    AstNode *expr;      // expression to order by
    bool descending;    // true if 'desc' or 'descending'
} AstOrderSpec;

// `order by` specs as fn_order_rows takes them: the spec count, and bit i set
// when spec i is `desc`. The resolver caps a clause at 63 specs (E239).
static inline int64_t ast_order_desc_mask(const AstNode* order, int64_t* count) {
    int64_t mask = 0, n = 0;
    for (const AstNode* spec = order; spec; spec = spec->next, n++) {
        if (((const AstOrderSpec*)spec)->descending) mask |= (int64_t)1 << n;
    }
    if (count) *count = n;
    return mask;
}

typedef struct AstGroupKey : AstNode {
    AstNode *expr;      // grouping key expression
    String* alias;      // post-group name of the key (`as`, or FC9-inferred)
    NameEntry* entry;   // post-group binding of the key value (S14.1.1v2)
} AstGroupKey;

// Group clause: group by expr [as alias], ... into name
typedef struct AstGroupClause : AstNode {
    AstGroupKey *keys;  // linked list of key specs
    String* name;       // group binding name (from 'into name')
    NameEntry* entry;   // post-group binding for `into name`: the members array
    int key_count;
} AstGroupClause;

typedef struct AstForNode : AstNode {
    AstNode *loop;       // loop bindings (linked list of AstLoopNode)
    AstNode *let_clause; // let bindings (linked list of AstNamedNode)
    AstNode *where;      // where condition (single expression, or NULL)
    AstGroupClause *group; // group by clause (or NULL)
    AstNode *order;      // order by specs (linked list of AstOrderSpec, or NULL)
    AstNode *limit;      // limit count expression (or NULL)
    bool limit_from_end;  // true for `limit last N`
    AstNode *offset;     // offset count expression (or NULL)
    AstNode *then;       // body expression
    NameScope *vars;     // scope for the variables in the loop
    bool discard_result; // statement form executes its stream for effects only
    // D8.3.2: 1-based handoff ordinal of a `for` statement that is a direct
    // statement of a `pn` body (frame-plan pass); 0 = never a handoff loop
    uint8_t interp_handoff_ordinal;
    // D8.3.2: set only on a loop continuation's copy of its `for` -- the
    // walk position to resume at; the copy's source is the walk's snapshot
    AstNode *resume_from;
} AstForNode;

// D8.3.2: the handoff ordinal of either loop kind a `pn` body may hand off
// at -- a `while`, or a `for` statement; 0 for any other node.
static inline uint8_t ast_handoff_ordinal(const AstNode* node) {
    if (!node) return 0;
    if (node->node_type == AST_NODE_LOOP) {
        return ((const AstLoopControlNode*)node)->interp_handoff_ordinal;
    }
    if (node->node_type == AST_NODE_FOR_EXPR) {
        return ((const AstForNode*)node)->interp_handoff_ordinal;
    }
    return 0;
}

// --- CW30/S9.2.3: loop-head snapshot gate (shared by both tiers) -----------
// Lambda is functional, so by default a loop emits NO snapshot work: only a
// loop whose body may WRITE its collection's root becomes the special case.
// The walk is conservative -- a spurious hit costs one share-mark and a
// possible copy, never a lost write; a miss would leave that shape iterating
// live, so unknown callees and `var`-argument passes count as writes.
// `include_rebind`: CW30 counts a whole-binding rebind (`arr = ...`) as a
// write -- the loop must keep the entry-time value -- while the CW29 sweep
// excludes it (a rebind is local to the callee under BOTH param semantics).
template <typename VisitWrite>
static inline bool ast_visit_body_writes(AstNode* node, const VisitWrite& visit,
        bool include_rebind, AstNode* stop_before = NULL) {
    // Borrow intervals stop at the last observer; later writes are irrelevant.
    for (; node && node != stop_before; node = node->next) {
        AstNode* stmt = ast_unwrap_primary(node);
        if (!stmt) continue;
        switch (stmt->node_type) {
        case AST_NODE_ASSIGN_STAM: {
            AstAssignStamNode* as = (AstAssignStamNode*)stmt;
            // a rebind publishes a new value into the binding; the loop must
            // keep walking the entry-time one, so it needs the snapshot too
            if (include_rebind && visit(as->target_entry)) return true;
            if (ast_visit_body_writes(as->value, visit, include_rebind)) return true;
            break;
        }
        case AST_NODE_INDEX_ASSIGN_STAM:
        case AST_NODE_MEMBER_ASSIGN_STAM: {
            AstCompoundAssignNode* ca = (AstCompoundAssignNode*)stmt;
            AstIdentNode* ident = ast_compound_root_ident(ca->object);
            if (ident && visit(ident->entry)) return true;
            if (ca->key && ast_visit_body_writes(ca->key, visit, include_rebind)) return true;
            if (ca->value && ast_visit_body_writes(ca->value, visit, include_rebind)) return true;
            break;
        }
        case AST_NODE_CALL_EXPR: {
            LambdaAstCallNode* call = (LambdaAstCallNode*)stmt;
            AstNode* callee_node = ast_unwrap_primary(call->function);
            if (call->is_proc_method && callee_node &&
                    callee_node->node_type == AST_NODE_MEMBER_EXPR) {
                // S9.1.2: the implicit receiver is a mutable argument too.
                // Ignoring it lets an alias borrow survive a method write.
                AstIdentNode* receiver = ast_compound_root_ident(
                    ((LambdaAstFieldNode*)callee_node)->object);
                if (receiver && visit(receiver->entry)) return true;
            }
            AstFuncNode* callee = ast_direct_call_function(call);
            AstNamedNode* param = callee ? callee->param : NULL;
            bool callee_is_proc = callee &&
                ((AstNode*)callee)->node_type == AST_NODE_PROC;
            // a system function that is not a procedure is pure (the fn/pn
            // split); the mutating builtins (push, splice) are procedures
            SysFuncInfo* sys = callee_node && callee_node->node_type == AST_NODE_SYS_FUNC
                ? ((AstSysFuncNode*)callee_node)->fn_info : NULL;
            bool pure_sys = sys && !sys->is_proc;
            bool needs_mapping = callee && ast_call_has_named_args(call);
            AstNode* arguments[LAMBDA_MAX_FUNCTION_ARGS];
            int argument_count = 0;
            if (needs_mapping) {
                memset(arguments, 0, sizeof(arguments));
                argument_count = ast_resolve_call_arguments(call, callee,
                    ast_linked_node_count(call->argument), arguments);
            }
            // pipe receivers and named arguments mutate their resolved parameter (S9.1.2).
            // Positional calls already list arguments in parameter order.
            AstNode* written = call->argument;
            for (int position = 0; position < LAMBDA_MAX_FUNCTION_ARGS; position++) {
                AstNode* arg;
                if (needs_mapping) {
                    if (position >= argument_count && !param) break;
                    arg = arguments[position];
                } else if (position == 0 && call->pipe_inject) {
                    arg = call->pipe_receiver;
                } else {
                    if (!written) break;
                    arg = written;
                    written = written->next;
                }
                TypeParam* pt = param ? (TypeParam*)((AstNode*)param)->type : NULL;
                // An unknown callee, a `var` borrow, or a forward `pn` may
                // write through the argument. Plain parameters snapshot writes.
                if (!pure_sys && (!callee || (pt && pt->is_var_param) || (callee_is_proc && !pt))) {
                    AstIdentNode* arg_root = ast_compound_root_ident(arg);
                    if (arg_root && visit(arg_root->entry)) return true;
                }
                // nested calls inside the argument expression
                if (arg && ast_visit_body_writes(arg, visit, include_rebind,
                        arg->next)) return true;
                if (param) param = (AstNamedNode*)((AstNode*)param)->next;
            }
            if (ast_visit_body_writes(call->function, visit, include_rebind)) return true;
            break;
        }
        // composite statements and expressions that can hide any of the above
        case AST_NODE_CONTENT:
        case AST_NODE_LIST:
        case AST_NODE_ARRAY:
            if (ast_visit_body_writes(((AstArrayNode*)stmt)->item, visit, include_rebind)) return true;
            break;
        case AST_NODE_IF_EXPR: {
            AstIfNode* if_node = (AstIfNode*)stmt;
            if (ast_visit_body_writes(if_node->cond, visit, include_rebind)) return true;
            if (ast_visit_body_writes(if_node->then, visit, include_rebind)) return true;
            if (ast_visit_body_writes(if_node->otherwise, visit, include_rebind)) return true;
            break;
        }
        case AST_NODE_LOOP: {
            // one tag covers while / do-while / C-style for (D8.2.2); every
            // clause can hide a write, so all four are walked
            AstLoopControlNode* lc = (AstLoopControlNode*)stmt;
            if (ast_visit_body_writes(lc->init, visit, include_rebind)) return true;
            if (ast_visit_body_writes(lc->cond, visit, include_rebind)) return true;
            if (ast_visit_body_writes(lc->update, visit, include_rebind)) return true;
            if (ast_visit_body_writes(lc->body, visit, include_rebind)) return true;
            break;
        }
        case AST_NODE_FOR_EXPR: {
            AstForNode* nested = (AstForNode*)stmt;
            for (AstNode* lv = nested->loop; lv; lv = lv->next) {
                if (ast_visit_body_writes(((AstLoopNode*)lv)->as, visit, include_rebind)) return true;
            }
            if (ast_visit_body_writes(nested->then, visit, include_rebind)) return true;
            break;
        }
        case AST_NODE_MATCH_EXPR: {
            AstMatchNode* match = (AstMatchNode*)stmt;
            if (ast_visit_body_writes(match->scrutinee, visit, include_rebind)) return true;
            for (AstMatchArm* arm = match->first_arm; arm;
                    arm = (AstMatchArm*)((AstNode*)arm)->next) {
                if (ast_visit_body_writes(arm->body, visit, include_rebind)) return true;
            }
            break;
        }
        case AST_NODE_BINARY:
            if (ast_visit_body_writes(((LambdaAstBinaryNode*)stmt)->left, visit, include_rebind)) return true;
            if (ast_visit_body_writes(((LambdaAstBinaryNode*)stmt)->right, visit, include_rebind)) return true;
            break;
        case AST_NODE_UNARY:
            if (ast_visit_body_writes(((AstUnaryNode*)stmt)->operand, visit, include_rebind)) return true;
            break;
        case AST_NODE_INDEX_EXPR:
        case AST_NODE_MEMBER_EXPR: {
            LambdaAstFieldNode* field = (LambdaAstFieldNode*)stmt;
            if (ast_visit_body_writes(field->object, visit, include_rebind)) return true;
            if (field->computed && ast_visit_body_writes(field->field, visit, include_rebind)) return true;
            break;
        }
        // Declarations, returns and the remaining composites can hide a write
        // in an initializer or operand (`var z = mutate(r)`). Missing them let
        // a D5.4.5 place copy and a JIT read-only alias skip their snapshot.
        case AST_NODE_VAR_STAM:
        case AST_NODE_LET_STAM:
        case AST_NODE_PUB_STAM:
            if (ast_visit_body_writes(((AstVarDeclNode*)stmt)->declare, visit, include_rebind)) return true;
            break;
        case AST_NODE_VARIABLE_DECLARATOR:
            if (ast_visit_body_writes(((LambdaAstDeclaratorNode*)stmt)->init, visit, include_rebind)) return true;
            break;
        case AST_NODE_RETURN_STAM:
            if (ast_visit_body_writes(((AstReturnNode*)stmt)->value, visit, include_rebind)) return true;
            break;
        case AST_NODE_RAISE_STAM:
        case AST_NODE_RAISE_EXPR:
            if (ast_visit_body_writes(((AstRaiseNode*)stmt)->value, visit, include_rebind)) return true;
            break;
        case AST_NODE_BLOCK:
            if (ast_visit_body_writes(((AstBlockNode*)stmt)->statements, visit, include_rebind)) return true;
            break;
        case AST_NODE_SEQ:
        case AST_NODE_MAP:
        case AST_NODE_ELEMENT:
            if (ast_visit_body_writes(((AstArrayNode*)stmt)->item, visit, include_rebind)) return true;
            break;
        case AST_NODE_CONDITIONAL_EXPR: {
            AstIfNode* cond_node = (AstIfNode*)stmt;
            if (ast_visit_body_writes(cond_node->cond, visit, include_rebind)) return true;
            if (ast_visit_body_writes(cond_node->then, visit, include_rebind)) return true;
            if (ast_visit_body_writes(cond_node->otherwise, visit, include_rebind)) return true;
            break;
        }
        case AST_NODE_KEY_EXPR:
        case AST_NODE_NAMED_ARG:
            if (ast_visit_body_writes(((AstNamedNode*)stmt)->as, visit, include_rebind)) return true;
            break;
        case AST_NODE_SPREAD:
            if (ast_visit_body_writes(((AstUnaryNode*)stmt)->operand, visit, include_rebind)) return true;
            break;
        case AST_NODE_PIPE:
            if (ast_visit_body_writes(((LambdaAstBinaryNode*)stmt)->left, visit, include_rebind)) return true;
            if (ast_visit_body_writes(((LambdaAstBinaryNode*)stmt)->right, visit, include_rebind)) return true;
            break;
        case AST_NODE_HANDLER_EXPR:
        case AST_NODE_HANDLER_STAM: {
            AstHandlerNode* handler = (AstHandlerNode*)stmt;
            if (ast_visit_body_writes(handler->operand, visit, include_rebind)) return true;
            if (ast_visit_body_writes(handler->body, visit, include_rebind)) return true;
            if (ast_visit_body_writes(handler->filter, visit, include_rebind)) return true;
            break;
        }
        case AST_NODE_START:
            if (ast_visit_body_writes((AstNode*)((AstStartNode*)stmt)->call, visit, include_rebind)) return true;
            break;
        default:
            break;
        }
    }
    return false;
}

// Both a range query and a function-wide census use the same write rules.
static inline bool ast_body_may_write_entry(AstNode* node, NameEntry* root,
        bool include_rebind, AstNode* stop_before = NULL) {
    return ast_visit_body_writes(node,
        [root](NameEntry* entry) { return entry == root; }, include_rebind, stop_before);
}

// Decide, at for-node completion, which loop levels need the head snapshot.
// Only a source rooted at a MUTABLE binding can be written at all; a fresh
// source (`for x in f()`) has no second observer and a `let` source rejects
// writes elsewhere (S9.1.1).
static inline void lambda_ast_mark_loop_snapshots(AstForNode* for_node) {
    if (!for_node || !for_node->then) return;
    for (AstNode* lv = for_node->loop; lv; lv = lv->next) {
        AstLoopNode* level = (AstLoopNode*)lv;
        AstIdentNode* src_root = ast_compound_root_ident(level->as);
        if (!src_root || !src_root->entry || !src_root->entry->is_mutable) continue;
        level->snapshot_collection =
            ast_body_may_write_entry(for_node->then, src_root->entry, true);
    }
}

typedef struct AstListNode : AstArrayNode {
    AstNode *declare;  // declarations in the list
    NameScope *vars;  // scope for the variables in the list
    TypeList* list_type;
    // T0 frame-plan fact: the block's value item and counts when it runs as a
    // procedural block (ast_proc_block_last_value), scanned once rather
    // than at every evaluation. Unset when the plan never reached the block.
    AstNode* interp_proc_last_value;
    uint16_t interp_proc_value_count;
    uint16_t interp_proc_decl_count;
    uint16_t interp_proc_stam_count;
    bool interp_proc_scanned;
    // Result sequencing belongs to the enclosing callable, not branch scope.
    bool procedural_results;
    // A store rejected at this declaring block can become its result.
    bool lambda_store_error_outcome;
} AstListNode;

static inline bool ast_block_may_carry_defect(AstNode* node,
        AstCallDefectPredicate call_may_defect, void* ctx, int depth) {
    AstListNode* block = (AstListNode*)node;
    for (AstNode* item = block->declare ? block->declare : block->item; item;
            item = item->next) {
        AstNode* decl = item->node_type == AST_NODE_LET_STAM ||
            item->node_type == AST_NODE_VAR_STAM || item->node_type == AST_NODE_PUB_STAM
            ? ((AstLetNode*)item)->declare : item;
        for (; decl && decl->node_type == AST_NODE_VARIABLE_DECLARATOR; decl = decl->next) {
            LambdaAstDeclaratorNode* named = (LambdaAstDeclaratorNode*)decl;
            if (named->declared_type && !lambda_type_accepts_error(named->declared_type) &&
                    (lambda_ast_boundary_relation(named->init, named->declared_type) != STATIC_BOUNDARY_PROVEN ||
                     ast_value_may_carry_defect(named->init, call_may_defect, ctx, depth + 1))) {
                // S7.7.2: this block may complete with its declaration's error.
                return true;
            }
        }
    }
    return false;
}

// A boundary may sit inside an if/loop statement; report the enclosing tail once.
static inline int64_t ast_block_tail_count(const AstListNode* block, const AstNode* site) {
    if (!block || !site) return 0;
    for (AstNode* item = block->item; item; item = item->next) {
        if (item != site && !(item->source_span.start_byte <= site->source_span.start_byte &&
                site->source_span.start_byte < item->source_span.end_byte)) continue;
        int64_t count = 0;
        for (item = item->next; item; item = item->next) count++;
        return count;
    }
    return 0;
}

static inline bool ast_block_declares_binding(const AstListNode* block,
        const NameEntry* binding) {
    if (!block || !binding) return false;
    for (int list = 0; list < 2; list++) {
        for (AstNode* item = list ? block->declare : block->item; item; item = item->next) {
            bool wrapped = item->node_type == AST_NODE_LET_STAM ||
                item->node_type == AST_NODE_VAR_STAM || item->node_type == AST_NODE_PUB_STAM;
            AstNode* declaration = wrapped ? ((AstLetNode*)item)->declare : item;
            // A single let/var statement can own several declared bindings.
            for (; declaration; declaration = wrapped ? declaration->next : NULL) {
                if (declaration == binding->node) return true;
                if (declaration->node_type == AST_NODE_DECOMPOSE) {
                    AstDecomposeNode* decompose = (AstDecomposeNode*)declaration;
                    for (int i = 0; decompose->entries && i < decompose->name_count; i++)
                        if (decompose->entries[i] == binding) return true;
                }
            }
        }
    }
    return binding->node && (binding->node->node_type == AST_NODE_FOR_CLAUSE ||
        binding->node->node_type == AST_NODE_FOR_INDEX) && block->vars == binding->scope;
}

static inline AstListNode* ast_binding_scope_block(const AstIndex* index,
        const NameEntry* binding) {
    for (AstNode* node = binding ? binding->node : NULL; node;
            node = ast_index_parent(index, node)) {
        if ((node->node_type == AST_NODE_CONTENT || node->node_type == AST_NODE_LIST) &&
                ast_block_declares_binding((AstListNode*)node, binding)) return (AstListNode*)node;
    }
    return NULL;
}


// ==================== String/Symbol Pattern AST Nodes ====================

// Pattern definition node (string name = pattern OR symbol name = pattern)
// Extends AstNamedNode so it has 'name' and 'as' (the pattern expression)
typedef struct AstPatternDefNode : AstNamedNode {
    bool is_symbol;     // true for symbol pattern, false for string pattern
} AstPatternDefNode;

// Inline delimited text pattern; its resolved contents establish the domain.
typedef struct AstPatternIslandNode : AstNode {
    AstNode* pattern;   // parsed content-language AST
    bool is_symbol;     // inferred from quotes and resolved named patterns
    int pattern_index;  // module-local compiled TypePattern index
} AstPatternIslandNode;

// Pattern range node ("a" to "z")
typedef struct AstPatternRangeNode : AstNode {
    AstNode* start;     // start of range (string literal)
    AstNode* end;       // end of range (string literal)
} AstPatternRangeNode;

// Pattern character class node (\d, \w, \s, \a, .)
typedef struct AstPatternCharClassNode : AstNode {
    PatternCharClass char_class;
    TypeId domain;     // quoted class domain; LMD_TYPE_NULL for bare wildcards
} AstPatternCharClassNode;

// Pattern sequence node (concatenation of patterns)
typedef struct AstPatternSeqNode : AstNode {
    AstNode* first;     // first pattern in sequence (linked list via 'next')
} AstPatternSeqNode;

// View/Edit template node
// view [name:] pattern [(params)] [return_type] [state k:v, ...] { body } [on event() { ... }]*
typedef struct AstViewNode : AstNode {
    String* name;               // optional template name (NULL for anonymous)
    bool is_edit;               // true for 'edit', false for 'view'
    bool is_generative;         // body opts into bounded render effects
    AstNode* pattern;           // model pattern (type expression)
    AstNamedNode* param;        // optional parameters (linked list)
    AstNode* body;              // functional body
    TypeFunc* signature;       // S12.1.3v2/S11.4.3: the view's return contract
    struct AstStateEntry* state; // optional state declarations (linked list)
    struct AstEventHandler* handler; // optional event handlers (linked list)
    NameScope* vars;            // scope for params and state
    FnFramePlan interp_plan;    // T0 activation shape for view-local bindings
    bool interp_planned;
} AstViewNode;

// State entry: name: initial_value
typedef struct AstStateEntry : AstNode {
    String* name;               // state variable name
    AstNode* value;             // initial value expression
    NameEntry* entry;           // canonical lexical binding for state reads/writes
    struct AstStateEntry* next_state; // next state entry in list
} AstStateEntry;

// Event handler: on event_name(param) { body }
typedef struct AstEventHandler : AstNode {
    String* event;              // event name (e.g., "click", "init")
    AstNamedNode* param;        // optional event parameter
    AstNode* body;              // procedural body
    NameScope* vars;            // handler scope
    FnFramePlan interp_plan;    // T0 activation shape for handler locals
    bool interp_planned;
    struct AstEventHandler* next_handler; // next handler in list
} AstEventHandler;

// Literal spellings that carry no const-pool entry are re-read from source at
// use. Shared by MIR lowering and the T0 interpreter so both decode the same
// bytes to the same value.
static inline int64_t parse_int_literal_span(const char* source, SourceSpan span) {
    const char* text = source + span.start_byte;
    int len = (int)lambda_source_span_length(span);

    // Copy to null-terminated buffer
    char buf[128];
    if (len >= (int)sizeof(buf)) len = sizeof(buf) - 1;
    str_copy(buf, sizeof(buf), text, len);

    // Handle hex (0x), octal (0o), binary (0b)
    if (len > 2 && buf[0] == '0') {
        if (buf[1] == 'x' || buf[1] == 'X') return strtoll(buf, NULL, 16);
        if (buf[1] == 'o' || buf[1] == 'O') return strtoll(buf + 2, NULL, 8);
        if (buf[1] == 'b' || buf[1] == 'B') return strtoll(buf + 2, NULL, 2);
    }

    // Remove underscores (1_000_000 -> 1000000)
    char clean[128];
    int ci = 0;
    for (int i = 0; i < len && ci < (int)sizeof(clean) - 1; i++) {
        if (buf[i] != '_') clean[ci++] = buf[i];
    }
    clean[ci] = '\0';

    // C16 ruling 9: an integer-spelled literal may carry a non-negative
    // exponent (`10e1` is int 100), and the grammar tokenizes that as an
    // integer. strtoll stops at the 'e', so apply the exponent here. The
    // frontend has already rejected anything outside the ingestion band, so
    // this cannot overflow.
    char* endptr = NULL;
    int64_t value = strtoll(clean, &endptr, 10);
    if (endptr && (*endptr == 'e' || *endptr == 'E')) {
        const char* exp = endptr + 1;
        if (*exp == '+') exp++;
        long power = strtol(exp, NULL, 10);
        for (long i = 0; i < power; i++) value *= 10;
    }
    return value;
}

static inline bool parse_bool_literal_span(const char* source, SourceSpan span) {
    return source[span.start_byte] == 't';
}

// A type node's runtime identity is not always its TypeId: `date`/`time` share
// LMD_TYPE_DTIME, `list`/`number`/`integer`/`none` have no runtime TypeId of their own,
// and every sized numeric shares LMD_TYPE_NUM_SIZED. Those denote one specific
// TypeType singleton; anything else is base_type(tid). Shared so both tiers give
// `is`/`query` the same type identity.
//
// Returns the singleton when one applies, else NULL with *out_tid set to the
// TypeId the caller should pass to base_type().
static inline TypeType* lambda_type_node_singleton(Type* node_type, TypeId* out_tid) {
    TypeId tid = node_type ? node_type->type_id : LMD_TYPE_ANY;
    if (node_type && node_type->type_id == LMD_TYPE_TYPE) {
        TypeType* tt = (TypeType*)node_type;
        if (tt->type) {
            if (tt->type == &TYPE_DATE)    { if (out_tid) *out_tid = tid; return &LIT_TYPE_DATE; }
            if (tt->type == &TYPE_TIME)    { if (out_tid) *out_tid = tid; return &LIT_TYPE_TIME; }
            // 'list' never matches at runtime (LMD_TYPE_LIST no longer exists),
            // so fn_is must see the singleton rather than a base_type lookup.
            if (tt->type == &TYPE_LIST)    { if (out_tid) *out_tid = tid; return &LIT_TYPE_LIST; }
            // D3.1.1 phase 2 (OB14): `object` has no TypeId of its own — it
            // wears the map tag only to route through the container switches.
            // Without this arm the tag fallback below would hand back the
            // `map` singleton and `{x: 1} is object` would answer true.
            if (tt->type == &TYPE_OBJECT)  { if (out_tid) *out_tid = tid; return &LIT_TYPE_OBJECT; }
            if (tt->type == &TYPE_NUMBER)  { if (out_tid) *out_tid = tid; return &LIT_TYPE_NUMBER; }
            if (tt->type == &TYPE_INTEGER) { if (out_tid) *out_tid = tid; return &LIT_TYPE_INTEGER; }
            // S11.1.7: `none` shares the compact TYPE tag too; the tag fallback
            // would hand `is` the `type` singleton and admit every type value.
            if (tt->type == &TYPE_NONE)    { if (out_tid) *out_tid = tid; return &LIT_TYPE_NONE; }
            // PTH30: `reference` is the union `symbol | path`, so like `number`
            // and `integer` its payload carries LMD_TYPE_TYPE and the tag
            // fallback below would hand `is` the `type` singleton instead —
            // `p is reference` would then answer false for every path.
            if (tt->type == (Type*)&TYPE_REFERENCE) {
                if (out_tid) *out_tid = tid; return &LIT_TYPE_REFERENCE;
            }
            // a sized singleton must keep its value-bearing descriptor.
            if (tt->type->type_id == LMD_TYPE_NUM_SIZED && !tt->type->is_literal) {
                switch ((NumSizedType)tt->type->kind) {
                case NUM_INT8:    if (out_tid) *out_tid = tid; return &LIT_TYPE_I8;
                case NUM_INT16:   if (out_tid) *out_tid = tid; return &LIT_TYPE_I16;
                case NUM_INT32:   if (out_tid) *out_tid = tid; return &LIT_TYPE_I32;
                case NUM_UINT8:   if (out_tid) *out_tid = tid; return &LIT_TYPE_U8;
                case NUM_UINT16:  if (out_tid) *out_tid = tid; return &LIT_TYPE_U16;
                case NUM_UINT32:  if (out_tid) *out_tid = tid; return &LIT_TYPE_U32;
                case NUM_FLOAT16: if (out_tid) *out_tid = tid; return &LIT_TYPE_F16;
                case NUM_FLOAT32: if (out_tid) *out_tid = tid; return &LIT_TYPE_F32;
                default: break;
                }
            }
            tid = tt->type->type_id;
        }
    }
    if (out_tid) *out_tid = tid;
    return NULL;
}

// Content-list item classification, shared by MIR lowering and the T0
// interpreter so both split a content block into declarations, side-effect
// statements, and value expressions the same way.
static inline bool is_declaration_node(const AstNode* node) {
    if (!node) return false;
    switch (node->node_type) {
    case AST_NODE_LET_STAM: case AST_NODE_PUB_STAM:
    case AST_NODE_TYPE_STAM: case AST_NODE_VAR_STAM:
    case AST_NODE_DECOMPOSE:
    case AST_NODE_OBJECT_TYPE:
    case AST_NODE_FUNC_EXPR: case AST_NODE_PROC:
        // anonymous arrows produce values, named definitions bind names.
        return ((const AstFuncNode*)node)->name != NULL;
    case AST_NODE_FUNC:
    case AST_NODE_STRING_PATTERN: case AST_NODE_SYMBOL_PATTERN:
    case AST_NODE_VIEW:
        return true;
    default:
        return false;
    }
}

// A legacy pure body shares its value declarations with handlers. An
// explicit generative block has its own scope and executes only as a body.
static inline AstNode* view_handler_body_bindings(const AstViewNode* view) {
    return view && !view->is_generative && view->body &&
        view->body->node_type == AST_NODE_CONTENT
        ? ((AstListNode*)view->body)->item : NULL;
}

static inline bool is_view_handler_body_binding(int node_type) {
    return node_type == AST_NODE_LET_STAM || node_type == AST_NODE_PUB_STAM ||
        node_type == AST_NODE_VAR_STAM;
}

// statement loops and local writes contribute no value in either callable colour.
static inline bool is_side_effect_stam(int node_type) {
    // S7.6.1v5: procedure handlers contribute their selected normal value.
    switch (node_type) {
    case AST_NODE_ASSIGN_STAM:
    case AST_NODE_BREAK_STAM:
    case AST_NODE_CONTINUE_STAM:
    case AST_NODE_RETURN_STAM:
    case AST_NODE_RAISE_STAM:
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM:
    case AST_NODE_LOOP:
    case AST_NODE_PIPE_FILE_STAM:
    // Tier 3: a CRUD statement contributes no output value; it records an edit.
    case AST_NODE_CRUD_STAM:
    case AST_NODE_OPEN_STAM:
        return true;
    default:
        return false;
    }
}

static inline AstFuncNode* ast_scope_function(NameScope* scope) {
    for (; scope; scope = scope->parent) {
        if (scope->lambda_function) return scope->lambda_function;
    }
    return NULL;
}

static inline bool ast_scope_allows_local_control(NameScope* scope) {
    return scope && (scope->is_proc || ast_scope_function(scope));
}

// A functional block's value when it has exactly one value item among its
// declarations and side-effect statements: the lowering returns that item
// itself (not a one-element list), so the block's static type is its type.
// A `for` value spreads, so it keeps the open list reading. NULL otherwise.
static inline AstNode* ast_content_single_value(AstNode* items) {
    AstNode* value = NULL;
    int item_count = 0;
    for (AstNode* item = items; item; item = item->next) {
        item_count++;
        if (is_declaration_node(item) || is_side_effect_stam(item->node_type)) continue;
        if (value) return NULL;
        value = item;
    }
    if (!value || item_count < 2 || value->node_type == AST_NODE_FOR_EXPR) return NULL;
    return value;
}

// S16.6.8v3: imperative statement position is independent of call colour.
static inline bool is_imperative_statement(int node_type) {
    switch (node_type) {
    case AST_NODE_RETURN_STAM:
    case AST_NODE_BREAK_STAM:
    case AST_NODE_CONTINUE_STAM:
    case AST_NODE_VAR_STAM:
    case AST_NODE_ASSIGN_STAM:
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM:
    case AST_NODE_LOOP:
    // PTH60v3: the CRUD statements are pn-family, statement position only.
    case AST_NODE_CRUD_STAM:
    case AST_NODE_OPEN_STAM:
        return true;
    default:
        return false;
    }
}

// S16.6.8/S16.6.9 branch classification. Three-way, because an EMPTY braced
// branch (`} else if (c) { } else {`) commits to neither side and must pair
// with either — treating it as a value branch rejected working procedural code.
enum AstBranchKind { AST_BRANCH_NEUTRAL = 0, AST_BRANCH_VALUE, AST_BRANCH_CONTROL };

AstBranchKind ast_branch_kind(AstNode* node);

static inline bool ast_is_control_flow_statement(AstNode* node) {
    return node && (node->node_type == AST_NODE_IF_EXPR ||
        node->node_type == AST_NODE_MATCH_EXPR) &&
        ast_branch_kind(node) == AST_BRANCH_CONTROL;
}

// comparisons inspect their operands without publishing either operand.
static inline bool ast_binary_only_reads_operands(Operator op) {
    switch (op) {
    case OPERATOR_EQ: case OPERATOR_NE: case OPERATOR_LT: case OPERATOR_LE:
    case OPERATOR_GT: case OPERATOR_GE: case OPERATOR_REF_EQ:
    case OPERATOR_ELEM_EQ: case OPERATOR_ELEM_NE: case OPERATOR_ELEM_LT:
    case OPERATOR_ELEM_LE: case OPERATOR_ELEM_GT: case OPERATOR_ELEM_GE:
    case OPERATOR_IS: case OPERATOR_SUBTYPE: case OPERATOR_IS_NAN:
    case OPERATOR_IN: case OPERATOR_AT: case OPERATOR_OF:
        return true;
    default:
        return false;
    }
}

static inline bool ast_node_transfers_control(AstNode* node) {
    node = ast_unwrap_primary(node);
    return node && (node->node_type == AST_NODE_RETURN_STAM ||
        node->node_type == AST_NODE_RAISE_STAM ||
        node->node_type == AST_NODE_RAISE_EXPR);
}

static inline bool ast_block_item_is_statement(AstNode* node, bool is_proc) {
    return node && (is_side_effect_stam(node->node_type) ||
        (!is_proc && ast_is_control_flow_statement(node)));
}

// only a direct constructor receives item-position void; other expressions
// consume a list as a value, including conditional arms (S2.5.5v2).
static inline bool ast_is_list_producer(AstNode* node) {
    node = ast_unwrap_primary(node);
    return node && (node->node_type == AST_NODE_FOR_EXPR ||
        node->node_type == AST_NODE_LIST || node->node_type == AST_NODE_CONTENT ||
        node->node_type == AST_NODE_SPREAD);
}

// S16.6.8: a braced block is a STATEMENT, never an expression, when its
// interior is procedural. Classification is by interior, extending S16.4.1v2's
// doctrine from map-vs-block to statement-ness — so a functional block
// (`{ let r = f(x); g(r) }`) stays an expression everywhere, including after
// `case T:` and as an `=>` arrow body.
static inline bool ast_block_is_procedural(AstNode* node) {
    return node && node->node_type == AST_NODE_CONTENT &&
        ast_branch_kind(node) == AST_BRANCH_CONTROL;
}

// A can-raise procedural body must preserve failures from these discarded
// statements. Both execution tiers use this predicate before throwing away a
// statement result, so an OOB store cannot become a successful no-op (S7.1.1).
static inline bool side_effect_result_can_error(int node_type) {
    // S7.7.4v2: a completed whole-variable store captures its error outcome.
    // Rejected admission is handled before commit; field/index failures stay here.
    switch (node_type) {
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM:
    case AST_NODE_PIPE_FILE_STAM:
    // A rejected CRUD target or a failing commit must not become a silent
    // no-op: the statement's error is its only report (S7.1.1).
    case AST_NODE_CRUD_STAM:
    case AST_NODE_OPEN_STAM:
        return true;
    default:
        return false;
    }
}

// A control-flow node in a content block that is not the block's value
// expression runs for its side effects only. Shared so both tiers decide
// "does this `for` / `if` / `while` contribute a value here?" identically.
static inline bool ast_for_discards_result(AstNode* node) {
    return node && node->node_type == AST_NODE_FOR_EXPR &&
        ((AstForNode*)node)->discard_result;
}

static inline bool is_proc_flow_side_effect_node(AstNode* node, AstNode* last_value) {
    return node && node != last_value &&
           (node->node_type == AST_NODE_IF_EXPR ||
            node->node_type == AST_NODE_LOOP ||
            ast_for_discards_result(node));
}

// share procedural result classification across T0 and MVP (S2.5.3v3).
static inline AstNode* ast_block_last_value(AstNode* first, bool procedural,
        int* value_count, int* decl_count, int* stam_count,
        AstNode** terminal = nullptr) {
    AstNode* last_executable = NULL;
    for (AstNode* scan = first; scan; scan = scan->next) {
        if (!is_declaration_node(scan)) last_executable = scan;
    }
    if (terminal) *terminal = last_executable;
    AstNode* last_value = NULL;
    for (AstNode* item = first; item; item = item->next) {
        if (is_declaration_node(item)) { (*decl_count)++; continue; }
        if (procedural ? (is_side_effect_stam(item->node_type) ||
                is_proc_flow_side_effect_node(item, last_executable) ||
                item->node_type == AST_NODE_LOOP ||
                ast_for_discards_result(item)) : ast_block_item_is_statement(item, false)) {
            (*stam_count)++;
            continue;
        }
        (*value_count)++;
        last_value = item;
    }
    return last_value;
}

static inline AstNode* ast_proc_block_last_value(AstNode* first,
        int* value_count, int* decl_count, int* stam_count,
        AstNode** terminal = nullptr) {
    return ast_block_last_value(first, true, value_count, decl_count, stam_count, terminal);
}

typedef Item (*main_func_t)(Context*);
typedef struct MIR_context *MIR_context_t;
struct Transpiler;

// Script extends Input to inherit unified memory management
struct Script : Input {
    const char* reference;      // path (relative to the main script) and name of the script
    const char* directory;      // directory containing this script (for relative imports)
    int index;                  // index of the script in the runtime scripts list
    uint32_t module_state_id;   // runtime-local dense EvalContext module-slab ID
    uint32_t cache_compilation_unit_id; // process-cache logical unit, never reused after admission
    // A cache template owns immutable parser/compiler storage. Runtime
    // instances borrow it and keep only their execution scope and module slab
    // local to the receiving EvalContext (D9.1.2/D8.5.1).
    const Script* cache_template;
    struct InputCacheScope* cache_scope;
    bool cache_owned_template;
    bool cache_mir_artifact; // otherwise retained image is AST-only
    bool cache_source_inline; // preserve the source-key kind when promoting an AST image
    bool is_main;               // true if this is the main entry-point script
    bool is_loading;            // true while script is being loaded (for circular import detection)
    bool module_initialized;   // execution-local; lazy package calls never rerun a live initializer
    bool is_retired;            // removed from the current Runtime load registry
    bool cache_cross_lang_tainted;  // true when the import subtree contains a cross-language module
    const char* source;
    LangProfile* profile;       // dormant Phase-1 language profile hook table
    // A hosted-language owner may release only its extension facts here. The
    // common Script fields remain owned by runtime_free_script().
    void (*destroy_extension)(Script* script);
    time_t src_mtime;           // file timestamp captured when loaded
    int64_t src_mtime_nsec;     // sub-second file timestamp for cache freshness
    off_t src_size;             // file size captured when loaded
    // AST-specific fields (beyond Input)
    AstNode *ast_root;
    AstIndex ast_index;          // one dense identity/index table for all post-parse passes
    NameScope* current_scope;   // current name scope
    ArrayList* const_list;      // list of constants (Script-specific)
    ArrayList* decimal_constants; // mpd payloads owned outside the script pool

    // JIT compilation (Script-specific)
    MIR_context_t jit_context;
    main_func_t main_func;      // transpiled main function
    bool mir_gen_initialized;   // whether this context initialized MIR_gen
    mpd_context_t* decimal_ctx;  // libmpdec context for decimal operations

    // Debug info for stack traces (function address → source mapping)
    ArrayList* debug_info;      // list of FuncDebugInfo*

    // Function name mapping: MIR internal name → Lambda human-readable name
    // Used by build_debug_info_table() to get user-friendly names
    struct hashmap* func_name_map;  // maps char* (MIR name) → char* (Lambda name)

    ArrayList* direct_imports;  // execution-local direct Lambda import dependencies
    // Cache templates retain immutable dependency owners separately: replacing
    // `direct_imports` would redirect a live interpreter to another Runtime's
    // module-state IDs (D8.3.5).
    ArrayList* cache_direct_imports;

    // ---- T0 AST interpreter (D8.3.1) ----
    // Module top level owns a frame plan just like a function does; its
    // module-level bindings live in a persistent-rooted slab rather than in
    // per-activation slots (AI6/D9.3.1).
    FnFramePlan interp_plan;
    Item* interp_slab;              // persistent-rooted module binding storage
    uint32_t interp_slab_count;     // Item lanes in interp_slab (tails follow)
    bool interp_planned;            // frame-plan pass has run for this Script
    bool interp_supported;          // pre-scan found only P0/P1-covered kinds
    // A parallel module prebuild retains validated/indexed AST facts even when
    // this Runtime cannot execute the module at T0. The receiving Runtime
    // decides its execution tier after cloning the template.
    bool ast_frontend_only;
    AstNodeType interp_reject_kind; // first unsupported kind, for the log line
    uint32_t interp_satellite_count; // unique MIR satellite image sequence
    // Execution-local satellite queue/image ownership. Cached AST templates
    // never retain worker results across their receiving runtime instances.
    struct InterpSatelliteQueue* interp_satellite_queue;
    ArrayList* interp_satellite_images;
    // Execution-local T0 lookups into this MIR module's exports (entry
    // address or `_gvar_` slot per declaration); never shared by clones.
    ArrayList* interp_mir_exports;
    bool interp_views_registered;   // T0 view entries published in this context
    // Per-execution strings produced while registering an immutable AST
    // template. The parser-owned name pool stays frozen in the cache image
    // (D8.5.1); anonymous view refs live only with this Script shell.
    ArrayList* ast_overlay_strings;
    // P2 counters and boxed entries belong to one execution image, not to
    // the parser-owned function definition. Cached AST instances allocate
    // entries here so a satellite from a retired EvalContext cannot be
    // published into a later runtime (D8.3.1/D8.5.1).
    ArrayList* ast_promotion_overlay;

    // The REPL keeps its append-only source buffer alive because AST source
    // spans point into it. `source` aliases repl_source->str in that mode.
    StrBuf* repl_source;
    // Append cursor makes retained REPL history O(fragment) to extend rather
    // than re-walking every prior top-level node on each completed input.
    AstNode* repl_last_top_level;
};

typedef struct Runtime Runtime;
struct LambdaError;  // forward declaration

// Namespace entry for tracking namespace declarations
typedef struct NamespaceEntry {
    String* prefix;            // namespace prefix (e.g., "svg", "xlink")
    Target* target;            // resolved namespace target (URL or path)
    struct NamespaceEntry* next;
} NamespaceEntry;

typedef struct Transpiler : Script {
    // The Script that will retain this AST after the stack-local transpiler is
    // adopted. Object methods need this stable owner for their interpreter
    // closures; `(Script*)this` is valid only during construction.
    Script* script_owner;
    Runtime* runtime;
    // CW24 candidates belong to this compilation, including late MIR checks.
    NameEntry* place_copy_pending;
    // Cached ASTs and native exports over an already-running T0 module
    // must preserve the retained AST index (D8.2.4, D8.3.5).
    bool preserve_ast_index;
    // Satellites and resident native exports use the live T0 module slots.
    bool compile_against_interp_slab;

    // Compiler unit resumes indexing into MIR; retained ASTs restart it.
    CompilerPassManager pass_manager;

    // The current direct-binding traversal stamp. Nodes retain their previous
    // stamp, so each pass receives a unique epoch rather than a visited map.
    uint32_t bind_epoch;

    // RC6: word -> const_list index, so equal constants share one pool slot.
    // Scoped to the compilation unit, not the Script: the REPL rolls a failed
    // statement back by truncating `const_list`, which would leave a
    // Script-scoped map pointing at reclaimed indices.
    struct hashmap* const_dedup;
    // RC6/RC17v2: literal text -> the shared String and its const_list slot, so
    // repeated string/symbol literals allocate once. Same compilation-unit
    // scope as `const_dedup`, for the same rollback reason.
    struct hashmap* string_dedup;

    // Error tracking for accumulated type errors
    int error_count;           // accumulated error count
    int max_errors;            // threshold (default: 10)
    ArrayList* errors;         // list of LambdaError* (structured errors)

    // An allocation failure while the syntax or resolve phase runs cannot
    // leave a partially assembled AST available to validation or lowering
    // (D8.2.5).
    bool build_allocation_failed;

    // relaxed mode (--static-warning): semantic (E2xx) type errors are
    // recorded here as warnings instead of errors, and compilation proceeds.
    // Parse/syntax errors are never downgraded. [SI3v2/TI6 per-surface policy]
    bool static_warning;       // downgrade semantic errors to warnings
    int warning_count;         // accumulated downgraded-warning count
    ArrayList* warnings;       // list of LambdaError* (downgraded diagnostics)

    // ANY-census: per-reason counts of expressions whose static type fell back
    // to `any` [Type_Infer TI3]. Read by the compile-time report and the AST
    // dump; carries no semantics, so an unrecorded site is a bookkeeping bug,
    // never a behavior change.
    int any_census[ANY_REASON_COUNT];

    // Namespace declarations (file-local)
    NamespaceEntry* namespaces;  // linked list of declared namespaces

    // Pipe injection context (for data | func(args) -> func(data, args))
    int pipe_inject_args;      // extra args to add when looking up sys_func (0 normally, 1 in pipe context)

    // A bare `^`/`^.`/`^[...]` is valid only while building a handler body.
    bool building_handler_body;
    Type* handler_subject_type;

    // 'that' clause context: when true, bare identifiers not found in scope
    // are rewritten to ~.name (member access on current item)
    bool in_that_clause;

    // Built-in module global imports: when true, functions from this module
    // can be called without prefix (e.g., `import math;` allows `sqrt(x)`)
    bool builtin_import_math;
    bool builtin_import_io;

    // Built-in module aliased imports: non-null when module imported with alias
    // (e.g., `import m:math;` sets builtin_alias_math to "m")
    String* builtin_alias_math;
    String* builtin_alias_io;

    // Descriptor-backed Jube module imports (e.g., `import radiant;`,
    // `import r:radiant;`). The compiler resolves these through JubeModuleDef.
    JubeModuleImport* jube_module_imports;
} Transpiler;

void format_binary_literal(StrBuf* strbuf, Binary* bin);
// for C to access
extern "C" void format_item(StrBuf *strbuf, Item item, int depth, const char* indent);

// for debugging onnly

// a launch retains call syntax, but its array is the task argument vector.
static inline bool ast_index_call_is_task_launch(const AstIndex* index,
        AstNodeId call_id) {
    if (!index || call_id >= index->count) return false;
    AstNodeId parent_id = ast_index_parent_id(index, call_id);
    AstNode* parent = parent_id < index->count ? index->nodes[parent_id] : NULL;
    AstNode* call = index->nodes[call_id];
    return parent && parent->node_type == AST_NODE_START &&
        ((AstStartNode*)parent)->call == call;
}
