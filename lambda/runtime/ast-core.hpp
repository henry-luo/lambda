#pragma once

#include <stdint.h>
#include "source_span.h"
#include "lambda/core/operator.h"
#include "lambda/lambda.h"
#include "value_rep.h"

typedef struct NamePool NamePool;
typedef struct Script Script;
typedef struct AstNode AstNode;
typedef struct AstImportNode AstImportNode;
typedef struct NameEntry NameEntry;
typedef struct InterpBoundaryPlan InterpBoundaryPlan;
typedef struct InterpMapFieldPlan InterpMapFieldPlan;
typedef struct InterpFieldPlan InterpFieldPlan;
typedef struct InterpPlacePlan InterpPlacePlan;
typedef struct NameScope NameScope;
typedef struct TypeMap TypeMap;
typedef struct TypeBinder TypeBinder;
typedef struct TypeBoundRef TypeBoundRef;
typedef struct LangProfile LangProfile;
typedef struct Pool Pool;
struct hashmap;
typedef struct _ArrayList ArrayList;
#ifdef __cplusplus
extern "C"
#endif
bool ast_join_produces_fresh_array(AstNode* node);
#ifdef __cplusplus
extern "C"
#endif
bool ast_type_is_array_contract(Type* type);
#ifdef __cplusplus
extern "C"
#endif
bool ast_type_may_be_container(Type* type);

typedef enum AstNodeType : uint16_t {
    AST_NODE_NULL = 0,

    // L0 roots
    AST_SCRIPT = 1,

    // L1 expressions and expression-like leaves
    AST_NODE_PRIMARY = 50,
    AST_NODE_LITERAL = 51,
    AST_NODE_IDENT = 52,
    AST_NODE_UNARY = 53,
    AST_NODE_SPREAD = 54,
    AST_NODE_BINARY = 55,
    AST_NODE_ASSIGN = 56,
    AST_NODE_CALL_EXPR = 57,
    AST_NODE_MEMBER_EXPR = 58,
    AST_NODE_INDEX_EXPR = 59,
    AST_NODE_IF_EXPR = 60,
    AST_NODE_ARRAY = 61,
    AST_NODE_MAP = 62,
    AST_NODE_KEY_EXPR = 63,
    AST_NODE_MATCH_EXPR = 64,
    AST_NODE_MATCH_ARM = 65,
    AST_NODE_NEW_EXPR = 66,
    AST_NODE_SEQ = 67,
    AST_NODE_LIST = 68,
    AST_NODE_BLOCK = 69,
    AST_NODE_EXPR_STMT = 70,
    AST_NODE_PROPERTY = 71,
    AST_NODE_CONDITIONAL_EXPR = 72,

    // L2/L3 declarations, statements, patterns, and control flow
    AST_NODE_PARAM = 150,
    AST_NODE_BREAK_STAM = 153,
    AST_NODE_CONTINUE_STAM = 154,
    AST_NODE_RETURN_STAM = 155,
    AST_NODE_RAISE_STAM = 156,
    AST_NODE_RAISE_EXPR = 157,
    AST_NODE_VAR_STAM = 158,
    AST_NODE_ASSIGN_STAM = 159,
    AST_NODE_LET_STAM = 160,
    AST_NODE_PUB_STAM = 161,
    AST_NODE_IMPORT = 162,
    AST_NODE_EXPORT = 163,
    AST_NODE_YIELD = 164,
    AST_NODE_AWAIT = 165,
    AST_NODE_ASSIGN_PATTERN = 166,
    AST_NODE_ARRAY_PATTERN = 167,
    AST_NODE_MAP_PATTERN = 168,
    AST_NODE_REST_ELEMENT = 169,
    AST_NODE_REST_PROPERTY = 170,
    AST_NODE_VARIABLE_DECLARATOR = 171,
    AST_NODE_FOR_OF_STAM = 173,
    AST_NODE_FOR_IN_STAM = 174,
    AST_NODE_TRY_STAM = 175,
    AST_NODE_CATCH_CLAUSE = 176,

    // L4 callable forms
    AST_NODE_FUNC = 300,
    AST_NODE_FUNC_EXPR = 301,
    AST_NODE_PROC = 302,
    AST_NODE_ARROW_FUNC = 303,
    AST_NODE_METHOD = 304,

    // L5/L6 type/module/class forms that are not yet structurally unified.
    AST_NODE_CLASS = 350,
    AST_NODE_FIELD = 351,
    AST_NODE_CLASS_EXPR = 352,
    AST_NODE_IMPORT_SPECIFIER = 400,
    AST_NODE_EXPORT_SPECIFIER = 401,

    // Lambda-specific range
    AST_NODE_PIPE = 500,
    AST_NODE_CURRENT_ITEM = 501,
    AST_NODE_CURRENT_INDEX = 502,
    AST_NODE_LAST_INDEX = 503,
    AST_NODE_CONTENT = 504,
    AST_NODE_ELEMENT = 505,
    AST_NODE_DECOMPOSE = 506,
    AST_NODE_LOOP = 507,
    AST_NODE_ORDER_SPEC = 508,
    AST_NODE_GROUP_CLAUSE = 509,
    AST_NODE_JOIN_KEY = 510,
    AST_NODE_FOR_EXPR = 511,
    AST_NODE_INDEX_ASSIGN_STAM = 512,
    AST_NODE_MEMBER_ASSIGN_STAM = 513,
    AST_NODE_PIPE_FILE_STAM = 514,
    AST_NODE_TYPE_STAM = 515,
    AST_NODE_PATH_EXPR = 516,
    AST_NODE_PATH_INDEX_EXPR = 517,
    AST_NODE_NAVIGATION_EXPR = 518,
    AST_NODE_QUERY_EXPR = 519,
    AST_NODE_SYS_FUNC = 520,
    AST_NODE_NAMED_ARG = 521,
    AST_NODE_TYPE = 522,
    AST_NODE_CONTENT_TYPE = 523,
    AST_NODE_LIST_TYPE = 524,
    AST_NODE_ARRAY_TYPE = 525,
    AST_NODE_MAP_TYPE = 526,
    AST_NODE_ELMT_TYPE = 527,
    AST_NODE_FUNC_TYPE = 528,
    AST_NODE_BINARY_TYPE = 529,
    AST_NODE_UNARY_TYPE = 530,
    AST_NODE_CONSTRAINED_TYPE = 531,
    AST_NODE_OBJECT_TYPE = 532,
    AST_NODE_OBJECT_LITERAL = 533,
    AST_NODE_STRING_PATTERN = 534,
    AST_NODE_SYMBOL_PATTERN = 535,
    AST_NODE_PATTERN_RANGE = 536,
    AST_NODE_PATTERN_CHAR_CLASS = 537,
    AST_NODE_PATTERN_SEQ = 538,
    AST_NODE_VIEW = 539,
    AST_NODE_STATE_ENTRY = 540,
    AST_NODE_START = 541,
    // 542, not 541: AST_NODE_START accidentally reused the event-handler value,
    // making the two node kinds indistinguishable in node_type dispatch.
    AST_NODE_EVENT_HANDLER = 542,
    AST_NODE_HANDLER_EXPR = 543,
    AST_NODE_HANDLER_STAM = 544,
    // `^` is the current error value only while building/transpiling a
    // braced error-handler body; it is distinct from `~` current-item state.
    AST_NODE_CURRENT_ERROR = 545,
    AST_NODE_PATTERN_ISLAND = 546,
    // A group clause owns a linked list of these; keeping the key distinct
    // prevents generic AST visitors from casting its smaller layout as the
    // enclosing AstGroupClause.
    AST_NODE_GROUP_KEY = 547,
    // Iterator/query `for` clauses remain an AST_FOR extension edge; the
    // shared AST_NODE_LOOP tag is reserved for condition loops (D8.2.2).
    AST_NODE_FOR_CLAUSE = 548,
    // The secondary binding in `for (key, value at source)` has the named
    // binding layout, not the enclosing AstLoopNode layout.
    AST_NODE_FOR_INDEX = 549,
    // Tier 3 (PTH60v3, PTH68v3): the CRUD statements and the transaction block.
    // They are statements, never expressions -- `=` has no external effect ever
    // (PTH55), so a document write has exactly one spelling.
    AST_NODE_CRUD_STAM = 550,
    AST_NODE_OPEN_STAM = 551,
} AstNodeType;

typedef enum LoopForm {
    LOOP_FORM_WHILE = 0,
    LOOP_FORM_DO_WHILE = 1,
    LOOP_FORM_FOR_C = 2,
} LoopForm;



typedef enum AstLiteralType : uint16_t {
    AST_LITERAL_NUMBER,
    AST_LITERAL_STRING,
    AST_LITERAL_BOOLEAN,
    AST_LITERAL_NULL,
    AST_LITERAL_UNDEFINED,
    // reserve Python-only literal tags in the shared AST domain.
    AST_LITERAL_PY_INT = 1000,
    AST_LITERAL_PY_FLOAT,
} AstLiteralType;

typedef enum ScopeKind {
    SCOPE_KIND_GLOBAL,
    SCOPE_KIND_MODULE,
    SCOPE_KIND_FUNCTION,
    SCOPE_KIND_BLOCK,
} ScopeKind;

// Stable compiler identities shared by binding and lowering passes.
typedef uint32_t AstNodeId;
typedef uint32_t AstFunctionId;
typedef uint32_t AstScopeId;
typedef uint32_t AstBindingId;
typedef uint32_t AstClassId;
#define AST_NODE_ID_INVALID UINT32_MAX
#define AST_FUNCTION_ID_INVALID UINT32_MAX
#define AST_SCOPE_ID_INVALID UINT32_MAX
#define AST_BINDING_ID_INVALID UINT32_MAX
#define AST_CLASS_ID_INVALID UINT32_MAX

// entry in the name_stack
struct NameEntry {
    String* name;
    AstNode* node;
    NameEntry* next;
    AstImportNode* import;
    NameScope* scope;
    // A sloppy block function publishes only to this validated Annex-B outer
    // binding; null records a parameter, arguments, or lexical collision.
    NameEntry* annex_b_outer_binding;
    // The explicit source annotation, when present.  `node->type` is the
    // effective compiler type and historically lost this distinction during
    // declaration construction, which let later boundaries guess from TypeId.
    Type* declared_type;
    // When this name was hung into the scope by an import, the module that
    // actually declares it. `slot` is then an index into *that* module's slab,
    // not this one's — the two modules' plan passes number their globals
    // independently (§4.1: const/type/slab lookups go against the declaring
    // Script, not the current one).
    Script* import_owner;
    // T0 frame-plan facts (AI5). NameEntry is pool-calloc'd, so zero-init must
    // read as "no plan": slot 0 is a legal frame slot, hence the explicit flag
    // rather than a sentinel index.
    int32_t slot;
    BindingStorage binding_storage;
    // This var binding exists only as an Annex-B block-function companion;
    // an ordinary `var` declaration of the same name clears it.
    bool is_annex_b_companion : 1;
    bool is_mutable : 1;
    // S9.1.4v2: this fn-local binding owns one traced home shared by confined pns.
    bool lambda_shared_local : 1;
    bool interp_string_local : 1; // private T0 slot with snapshot reads
    bool is_var_param : 1;
    bool is_parameter : 1;
    // JS var declarations may reuse a parameter identity but own a separate body cell.
    bool is_js_body_var : 1;
    bool js_plain_name : 1; // indexed JS name excludes implicit receiver and arguments
    // Type-binder names are lexical type values, not storage bindings.  Their
    // call-frame slot lives in TypeFunc::binders rather than FnFramePlan.
    bool is_binder : 1;
    // CW29/S9.1.3: this plain `pn` parameter's
    // body writes through it, so both tiers snapshot it at entry -- one
    // share-mark in the callee prologue; the first write detaches a private
    // copy. Computed once at FUNCTION_END from the shared body walk.
    bool cow_param_mutated : 1;
    // S9.1.3: a plain input may alias a sibling var borrow before its writes.
    bool cow_param_borrow_snapshot : 1;
    // A plain `pn` parameter can retain its input past a call boundary by
    // placing it in another owner, returning it, capturing it, or forwarding
    // it. Callers retain the COW check on later `var` re-borrows only for this
    // effect or cow_param_mutated (S9.1.2, S9.1.3).
    bool cow_param_retained : 1;
    // LR12-10: the plain parameter's own root (not only a child) may be kept
    // past the call -- returned, stored or bound (CW29 bare-only scan)
    bool cow_param_root_retained : 1;
    // LR12-38: this binding is aliased from a plain `pn` parameter (`var r = o`,
    // `r = o`) and the body writes through it, so both tiers mark the alias
    // and its first write detaches instead of reaching the caller's container.
    bool param_alias_written : 1;
    // LR12-11: the function result may be this parameter (plain or `var`) or
    // a part of it, so each direct call site share-marks the result
    bool cow_param_returned : 1;
    // Tune29 §19.1: the result may be this parameter's own root, not only a
    // part of it; only then does the call site share the argument root itself
    bool cow_param_root_returned : 1;
    // A `var` parameter needs caller-home transport only when its body can
    // replace or retain the borrowed binding. Pure in-place writes keep the
    // caller's descriptor valid (S9.2.1, D4.3.3).
    bool cow_var_param_may_publish : 1;
    bool has_type_annotation : 1;
    // S7.5.1v6/S7.7.2v2/S7.7.4v2: a stored error remains an outcome fact,
    // including when deferred admission or an any join hides it in the type.
    bool admission_may_fail : 1;
    bool type_widened : 1;
    bool is_lexical : 1;
    // loop-head bindings need a distinct capture-analysis fact; this used to
    // be recovered from parser structure at the binding node.
    bool is_for_in_head : 1;
    bool is_const : 1;
    // Named function expressions own an immutable self binding, but unlike a
    // lexical const binding a sloppy write is ignored rather than rejected.
    bool is_function_name_binding : 1;
    bool tdz_active : 1;
    bool is_exported : 1;
    bool storage_assigned : 1;
    // Whether this binding holds a freshly-produced container, so an alias of
    // it is an ownership boundary that must share the root before a later write
    // (cow_bind_var). Both tiers decide it with the same rule; the JIT keeps the
    // equivalent in its per-function binding plan.
    bool cow_owned : 1;
    // CW24: this binding was initialized from a *place* -- a member/index read
    // rooted at a mutable binding -- so under S9.1.2 it holds a COPY. Writes
    // through it cannot reach the container it was read from. Set at the
    // declaration, consumed at the mutation site, which is where the
    // programmer's expectation actually breaks.
    bool is_place_copy : 1;
    // durable "this place copy IS mutated somewhere" fact (pending is cleared
    // at flush). Gates the bind-time mark: an unmutated place copy stays a
    // borrow -- read-and-return helpers (rbt_get) must not share-mark the
    // stored value they hand out.
    bool place_copy_mutated : 1;
    // CW24v3 / D5.4.5: the PLACE may be written while this copy is alive --
    // a write through the root (or a path prefix) between the bind and the
    // copy's last use, a `var` pass of the root in that range, or the copy
    // escaping the function. The copy is then a real second holder and the
    // bind must share-mark, whether or not the copy itself is ever written.
    // Gating on `place_copy_mutated` alone let `let old = r.kid; r.kid.n = 7`
    // show the write through `old` (S9.1.2). Decided once at FUNCTION_END.
    bool place_copy_place_written : 1;
    bool place_copy_range_decided : 1;   // the precise list walk reached this bind
    // Read-modify-WRITE-BACK (`p = w.pkts[i]` ... `w.pkts[i] = p`) is the
    // sanctioned idiom (C4.2e) and is indistinguishable from the lost-update
    // bug at the mutation itself -- only the later store tells them apart. So
    // the mutation is recorded and the diagnostic is deferred to the end of
    // the enclosing function, by which point a write-back has been seen.
    bool place_copy_written_back : 1;
    bool place_copy_mutation_pending : 1;
    // CW34 (COW §11.11): this mutated place copy is a read-modify-write handle
    // -- bound from `root.path`, written through, stored back to the same path
    // on every exit, never observed alongside the root in between -- so both
    // tiers bind it as a BORROW when the runtime spine is unshared and the
    // store-back skips its capture mark (the handle is dead there). Decided
    // once at FUNCTION_END (lambda_ast_lower_rmw_borrows).
    bool cow_borrow_lowered : 1;
    // LR12-12 (S9.3.1): a fresh local whose only use is being stored into a
    // container has no other observer, so that insertion need not capture it
    bool insertion_moves_value : 1;
    // S9.1.2 / S9.1.3: this `var` parameter is used in the body other than as
    // a place-path root or an assignment target (bound, passed, returned,
    // stored), so something besides the borrow may come to observe its root
    // object. Stores that such a use may precede carry
    // AstAssignNode::var_root_unshare. Decided once at script finalize
    // (lambda_ast_note_var_root_sharing); both tiers read it.
    bool var_root_may_share : 1;
    // T28-7: a local bound to `fill(N, v)` or an N-item scalar array literal,
    // never rebound, resized (push/splice) or passed where a callee could
    // resize it, holds an array of exactly `fixed_array_length` elements
    // everywhere it is visible. Decided once at script finalize.
    bool has_fixed_array_length : 1;
    bool has_lambda_binding_fields : 1;
};

// Lambda's binder, boundary plan and place analysis facts share the binding's
// allocation. JS and foreign bindings carry only the common identity.
struct LambdaNameEntry : NameEntry {
    TypeBinder* binder;
    // CW31/S9.2.4 face 4: when this binding holds a mutable VIEW, the ultimate
    // base binding it aliases (chased through view-of-view). The call-site
    // exclusivity check conflicts two `var` args sharing an effective root, so
    // overlapping subviews of one base are rejected at the same whole-base
    // granularity face 3 already uses -- no region math in v1.
    struct NameEntry* view_base;
    InterpBoundaryPlan* interp_boundary;  // immutable full-contract classification
    // The place's root name, kept only to name it in that diagnostic.
    String* place_copy_root;
    NameEntry* place_copy_next;   // intrusive link over pending candidates
    int64_t fixed_array_length;
    SourceSpan place_copy_mutation_span;
    uint16_t binder_slot;
    // CW24v2 phase 2: counts of ident READS of a place-copy binding vs reads
    // that were merely a mutation target's own root. reads > target_reads
    // means the mutated copy is OBSERVED somewhere -- a legitimate deliberate
    // snapshot under the Swift/R endpoint, so the diagnostic downgrades.
    uint16_t place_copy_reads;
    uint16_t place_copy_target_reads;
};

LambdaNameEntry* lambda_name_entry_alloc(Pool* pool);

static inline const LambdaNameEntry& lambda_binding_fields(const NameEntry* entry) {
    static constexpr LambdaNameEntry empty = {};
    return entry && entry->has_lambda_binding_fields
        ? *static_cast<const LambdaNameEntry*>(entry) : empty;
}

// Static activation shape for one interpreted function (or module top level).
// Slot layout: [ params | locals | vargs? | signal | scratch ] — see interp.hpp.
typedef struct FnFramePlan {
    uint16_t param_count;
    uint16_t local_count;
    // A variadic function keeps its adapter-owned rest list rooted for the
    // whole body. UINT16_MAX means this frame has no variadic binding.
    uint16_t vargs_index;
    uint16_t scratch_depth;   // max Items live across a child eval / MAY_GC call
    uint16_t total_slots;     // params + locals + vargs? + 1 (signal) + scratch
    bool planned;
    uint32_t string_outputs;  // private append-only var parameters, by slot
    InterpBoundaryPlan* return_boundary;
} FnFramePlan;

// D4.1.4/D8.2.4: lexical ownership is an AST fact; serialized references
// retain only their stable slot and copied bound.
struct AstBoundTypeUse {
    TypeBoundRef* reference;
    NameEntry* binder;
    AstBoundTypeUse* next;
};

// Declaration order starts at NameScope::first. Allocate the append and
// lookup state only when a scope receives its first binding.
struct NameScopeDeclarations {
    NameEntry* last;
    NameEntry** name_index;
    uint32_t name_index_capacity;
    uint32_t name_index_count;
    uint32_t entry_count;
};

struct NameScope {
    NameEntry* first;
    NameScopeDeclarations* declarations;
    // local mutation belongs to this callable, independently of effect colour.
    struct AstFuncNode* lambda_function;
    NameScope* parent;
    AstBoundTypeUse* bound_type_uses;
    // sealed JS activation offsets apply only to this nonescaping function's locals.
    NameScope* js_activation_owner;
    AstScopeId scope_id;
    ScopeKind kind;
    // JavaScript direct-scope construction seals durable lexical-cell slots
    // before an AST is shared by executions (D8.2.4). Lambda frame slots stay
    // on their function plan, so the fact is unused by that profile.
    uint32_t binding_slot_count;
    // Parameter annotations assign binder slots in declaration order.
    uint16_t binder_count;
    uint16_t js_activation_base;
    uint16_t js_activation_slots;
    uint16_t js_activation_scratch;
    // 0 = unplanned, 1 = reuse, 2 = fresh cells. Closures and eval can observe
    // iteration identity even without a local read.
    uint8_t js_iteration_environment;
    bool is_proc : 1;
    bool lambda_comprehension : 1;
    bool strict : 1;
    // Function bodies keep a block environment for top-level lexicals, while
    // their FunctionDeclarations still belong to the enclosing function scope.
    bool is_function_body : 1;
    bool has_implicit_arguments : 1;
    // JavaScript B.3.5 permits a legacy var redeclaration of a simple catch
    // BindingIdentifier; JavaScript marks only that handler scope.
    bool allows_legacy_var_redeclaration : 1;
    // A JavaScript catch clause's own record. Annex B.3.4 lets direct eval
    // hoist a var over any catch parameter, simple or destructured.
    bool is_catch_clause : 1;
    // A named function expression owns an immutable lexical name record that
    // sits outside its ordinary Function Environment Record.
    bool is_function_name_scope : 1;
    // Switch case clauses share one lexical scope; their declarations never
    // receive an Annex B outer-var companion.
    bool is_switch_scope : 1;
    bool binding_slots_planned : 1;
    bool js_activation_primitive_only : 1;
    bool js_activation_has_loop : 1;
};

// What const value, if any, a node carries. The payload always lives in the
// unit's const_list; this says how to read the slot `const_index` names.
typedef enum AstConstKind : uint16_t {
    AST_CONST_NONE = 0,
    // A folded expression. The slot holds a pointer to a pool-allocated Item.
    AST_CONST_FOLDED,
    // A materialized const container. The slot *is* the container pointer,
    // matching what `emit_load_const(..., MIR_T_P)` already loads.
    AST_CONST_POOLED,
} AstConstKind;

struct AstNode {
    AstNodeType node_type;
    // Const-value handle. `node->type` already carries the inferred type, and
    // the few declaring nodes carry their own `declared_type`; zero-initialized
    // allocation makes AST_CONST_NONE the default (RC12, D8.2.5).
    AstConstKind const_kind;
    uint32_t const_index;
    Type *type;
    AstNode* next;
    SourceSpan source_span;
};
static_assert(sizeof(void*) != 8 || sizeof(AstNode) == 32,
    "the common AST header fits four 64-bit words");

// Shared sibling-list sizing keeps language profiles from carrying private
// count walks for the same `next` contract.
static inline int ast_linked_node_count(const AstNode* first) {
    int count = 0;
    for (; first; first = first->next) count++;
    return count;
}

// One identity/index table for all post-parse passes. Language profiles add
// extension children, while core passes consume these dense IDs.
typedef void (*AstChildVisitor)(AstNode* child, AstNode* parent, void* ctx);
typedef bool (*AstChildPredicate)(AstNode* child, void* ctx);

typedef struct AstFunctionIndexEntry {
    AstNode* node;
    AstFunctionId parent;
    // The shared index is published in structural pre-order. These bounds
    // make a function body a dense query range instead of a whole-index scan.
    AstNodeId first_node;
    AstNodeId end_node;
} AstFunctionIndexEntry;

// A resolved lexical reference owned by one function.  The shared index
// records the binding identity once; front ends apply only their language
// specific environment rules when consuming the fact (D8.2.4).
typedef enum AstFunctionReferenceFlags : uint8_t {
    AST_FUNCTION_REF_READ  = 1 << 0,
    AST_FUNCTION_REF_WRITE = 1 << 1,
    AST_FUNCTION_REF_FREE  = 1 << 2,
} AstFunctionReferenceFlags;

typedef struct AstFunctionReference {
    AstNodeId node_id;
    AstBindingId binding_id;
    uint8_t flags;
} AstFunctionReference;

// A profile decides each indexed node once. Skipping a subtree preserves the
// front end's explicit satellite boundaries without restoring a recursive scan.
typedef enum AstIndexProfileSupport {
    AST_INDEX_PROFILE_REJECT = 0,
    AST_INDEX_PROFILE_ACCEPT = 1,
    AST_INDEX_PROFILE_SKIP_SUBTREE = 2,
} AstIndexProfileSupport;

struct AstIndex;
typedef AstIndexProfileSupport (*AstIndexProfileVisitor)(
    const struct AstIndex* index, AstNodeId node_id, void* context);

typedef struct AstIndex {
    AstNode** nodes;
    AstNodeId* parent_ids;
    AstFunctionId* owner_functions;
    // Exclusive structural subtree boundary for each dense node ID.
    AstNodeId* subtree_end;
    // Each indexed node carries the binding edge resolved by the builder;
    // invalid means the node is not a name use or declaration.
    AstBindingId* node_bindings;
    NameScope** scopes;
    NameEntry** bindings;
    // index-owned declaration identities also survive clones of shared ASTs.
    struct hashmap* declaration_ids;
    // Dense function roots make FunctionId the shared authority for Lambda
    // and JS lowering instead of requiring each frontend to rescan nodes.
    AstFunctionIndexEntry* functions;
    // Reverse query tables are immutable facts of one indexed unit (D8.2.4).
    // Offsets have count + 1 entries; each slice is [offset[id], offset[id+1]).
    uint32_t* binding_use_offsets;
    AstNodeId* binding_uses;
    uint32_t* callee_call_offsets;
    AstNodeId* callee_calls;
    uint32_t* object_member_offsets;
    AstNodeId* object_member_uses;
    uint32_t* function_child_offsets;
    AstFunctionId* function_children;
    // Function-local resolved reads and writes replace frontend capture
    // walkers. A FREE flag means the defining scope is outside that function.
    uint32_t* function_reference_offsets;
    AstFunctionReference* function_references;
    // Shared source fragments can be logically owned by a synthetic function
    // while retaining their original structural position. This CSR table keeps
    // those non-contiguous function nodes explicit without weakening ranges.
    uint32_t* function_overlay_offsets;
    AstNodeId* function_overlay_nodes;
    // The last frontend support profile is a Script-owned immutable fact.
    // Values are AstIndexProfileSupport and are invalidated with queries.
    uint8_t* profile_support;
    AstIndexProfileVisitor profile_support_visitor;
    bool profile_support_scanned;
    bool profile_supported;
    uint32_t count;
    uint32_t capacity;
    uint32_t function_count;
    uint32_t function_capacity;
    uint32_t scope_count;
    uint32_t scope_capacity;
    uint32_t binding_count;
    uint32_t binding_capacity;
    uint32_t class_count;
    // The index publishes graph facts once the structural tree is available.
    bool graph_published;
    AstNodeId* slot_ids;  // pointer hash probes compare through nodes[id]
    uint32_t slot_capacity;
    // Nodes below this id have already been const-folded. A retained unit is
    // recompiled through a fresh pass manager and the REPL appends to it, so
    // the fold resumes here instead of redoing settled nodes (RC11).
    uint32_t const_folded_count;
} AstIndex;

typedef bool (*AstIndexSubtreeVisitor)(const AstIndex* index,
    AstNodeId node_id, void* context);

typedef struct AstIndexPassContext { AstIndex* index; AstNode* root;
    const LangProfile* profile; } AstIndexPassContext;


#ifdef __cplusplus
extern "C" {
#endif
void ast_visit_core_children(AstNode* node, AstChildVisitor visitor, void* ctx);
// logical children in source order, excluding the node's own next link.
bool ast_any_core_child(AstNode* node, AstChildPredicate predicate, void* ctx);
void ast_visit_binding_pattern_children(AstNode* node, AstChildVisitor visitor,
    void* ctx);
bool ast_any_binding_pattern_child(AstNode* node,
    AstChildPredicate predicate, void* ctx);
bool ast_index_build_profile(AstIndex* index, AstNode* root, const LangProfile* profile);
// Direct reduction reserves index storage as a node is born. Binding assigns
// its stable ID in structural preorder after provisional scopes are remapped,
// preserving the range invariant (D8.2.4/D8.2.5).
bool ast_index_prepare_binding(AstIndex* index);
bool ast_index_bind_node(AstIndex* index, AstNode* node, AstNode* parent,
    AstFunctionId current_owner, AstFunctionId* node_owner);
void ast_index_mark_published(AstIndex* index);
// Copy index tables without copying the immutable AST nodes they describe.
// Cache consumers use this before appending per-execution synthetic nodes.
bool ast_index_clone(AstIndex* destination, const AstIndex* source);
int ast_index_compiler_pass(void* opaque);
// Adds a newly retained AST fragment without invalidating the stable IDs and
// analysis facts already published for earlier REPL inputs (D8.2.4).
bool ast_index_append_profile(AstIndex* index, AstNode* root, AstNode* parent,
                              const LangProfile* profile);
typedef struct AstIndexFragment {
    AstNode* root;
    AstNode* parent;
} AstIndexFragment;
// publish related extensions together; derived query tables rebuild once before use.
bool ast_index_append_profile_batch(AstIndex* index, const AstIndexFragment* fragments,
                                   uint32_t count, const LangProfile* profile);
void ast_index_destroy(AstIndex* index);
bool ast_index_publish_scope(AstIndex* index, NameScope* scope);
AstNodeId ast_index_find(const AstIndex* index, const AstNode* node);
AstNodeId ast_index_parent_id(const AstIndex* index, AstNodeId node_id);
bool ast_index_visit_subtree(const AstIndex* index, AstNodeId root_id,
                             AstIndexSubtreeVisitor visitor, void* context);
AstNodeId ast_index_subtree_end(const AstIndex* index, AstNodeId root_id);
bool ast_index_node_descends(const AstIndex* index, AstNodeId node_id,
                             AstNodeId ancestor_id);
const AstNodeId* ast_index_binding_uses(const AstIndex* index,
    AstBindingId binding_id, uint32_t* count);
const AstNodeId* ast_index_callee_calls(const AstIndex* index,
    AstBindingId binding_id, uint32_t* count);
const AstNodeId* ast_index_object_member_uses(const AstIndex* index,
    AstNodeId object_id, uint32_t* count);
const AstFunctionId* ast_index_function_children(const AstIndex* index,
    AstFunctionId function_id, uint32_t* count);
const AstFunctionReference* ast_index_function_references(const AstIndex* index,
    AstFunctionId function_id, uint32_t* count);
const AstNodeId* ast_index_function_overlay_nodes(const AstIndex* index,
    AstFunctionId function_id, uint32_t* count);
// Visit indexed nodes in source order once and cache the profile result on
// the Script-owned index. A visitor may exclude a semantic satellite range.
bool ast_index_scan_profile_support(AstIndex* index,
    AstIndexProfileVisitor visitor, void* context);
// Rebuild derived range and reverse-query tables after a sanctioned AST
// extension adjusts lexical function parents.
bool ast_index_rebuild_queries(AstIndex* index);
bool ast_index_node_is_function(const AstNode* node);
AstBindingId ast_index_binding_id(const AstIndex* index, const AstNode* node);
AstBindingId ast_index_find_binding_entry(const AstIndex* index,
                                          const NameEntry* entry);
NameEntry* ast_index_binding(const AstIndex* index, AstBindingId id);
// NameScope owns the shared name lookup table. Both front ends
// retain declaration order in first/last/next while wide scopes probe here.
NameEntry* name_scope_lookup_name(const NameScope* scope, const String* name);
NameEntry* name_scope_lookup_name_bytes(const NameScope* scope, const String* name);
NameEntry* name_scope_lookup_chain(const NameScope* scope, const String* name);
bool name_scope_append(Pool* pool, NameScope* scope, NameEntry* entry);
void name_scope_restore(NameScope* scope, NameEntry* first, NameEntry* last);
bool name_scope_plan_binding_slots(NameScope* scope);
#ifdef __cplusplus
}
#endif

static inline AstFunctionId ast_index_function_parent(const AstIndex* index,
        AstFunctionId function_id) {
    return index && index->functions && function_id < index->function_count
        ? index->functions[function_id].parent : AST_FUNCTION_ID_INVALID;
}

static inline AstNode* ast_index_parent_at(const AstIndex* index, AstNodeId node_id) {
    AstNodeId parent_id = ast_index_parent_id(index, node_id);
    return index && parent_id < index->count ? index->nodes[parent_id] : NULL;
}

static inline AstNode* ast_index_parent(const AstIndex* index, const AstNode* node) {
    return ast_index_parent_at(index, ast_index_find(index, node));
}

// T29-1 / CW37 (D5.4.4): a record place spelled repeatedly in a `pn` body is
// read through a synthesized handle. The first spelling binds it; later
// spellings use it while the place and its ownership are unchanged. Decided
// once at script finalize (lambda_ast_plan_place_handles); the interpreter
// ignores these marks, which is observably identical.
typedef enum AstPlaceHandleRole : uint8_t {
    AST_PLACE_HANDLE_NONE = 0,
    AST_PLACE_HANDLE_BIND_READ,    // bind; nothing writes through the handle
    AST_PLACE_HANDLE_BIND_WRITE,   // bind and un-share the spine and leaf (S9.2.2)
    AST_PLACE_HANDLE_USE,          // read or write through the bound handle
} AstPlaceHandleRole;

typedef struct AstFieldNode : AstNode {
    AstNode *object;
    union {
        AstNode *field;
        AstNode *property;
    };
    bool computed;
    bool optional;
    uint32_t js_property_key_slot; // 1-based realm literal slot for a static JS key
} AstFieldNode;

struct LambdaAstFieldNode : AstFieldNode {
    // S12.3.3v2: a resolved pn method may only appear as a direct call callee.
    bool is_proc_method_reference;
    // T29-1: nonzero when this node spells a synthesized place handle
    uint8_t handle_role;       // AstPlaceHandleRole
    uint16_t handle_slot;      // 1-based, unique within the function
    bool handle_rooted;        // a read handle retained across a pure call
    InterpFieldPlan* interp_field; // fits the identifier-to-member morph allocation
};

typedef struct AstCallNode : AstNode {
    union {
        AstNode *function;
        AstNode *callee;
    };
    union {
        AstNode *argument;
        AstNode *arguments;
    };
    uint16_t interp_source_argc;
    bool optional;
    bool interp_has_named_args;
    bool interp_has_spread_args;
    bool interp_call_shape_planned;
} AstCallNode;

struct LambdaAstCallNode : AstCallNode {
    bool pipe_inject;
    bool propagate;
    bool can_raise;
    bool is_proc_method;
    bool interp_self_tail_call; // Lambda T0 reuses the frame for a planned self-tail call
    bool interp_has_var_arguments;
    bool interp_capture_call_result;
    AstNode* pipe_receiver; // virtual first argument (S10.1.2v4)
    Type* interp_array_destination; // stable destination metadata; certificates are context-owned
    // S11.4.3 (LR12-25, LR12-36): a system call that rejects an error operand
    // yields that error as its value; set when an argument may be one (its
    // type admits error, or it may carry a defect), so the call is lowered as
    // a join. These flags share the padding before the colour guard bits.
    bool rejected_error_flows;
    // S7.7.3: deferred parameter admission adds an error to this call's
    // outcome, independently of the callee's declared return contract.
    bool parameter_admission_may_fail;
    // D7.6.3 / S9.1.3v4: plain argument positions of a call with `var`
    // arguments whose values may share storage with a borrowed root. A native
    // procedure marks them shared before the borrow; a Lambda `pn` borrows its
    // places in place only when the mask is empty (LR12-45). The mask is
    // meaningful only when var_alias_proven is set.
    uint16_t var_alias_capture_mask;
    bool var_alias_proven;
    // S12.1.4v2(3): LAMBDA_COLOUR_GUARD_* bits for an `fn`-context call whose
    // colour must be checked at run time; 0 when statically resolved.
    uint32_t fn_colour_guard;
    uint32_t template_effects;  // lexical allowance for an `apply` call
    bool input_url_only;        // template input must resolve to HTTP(S)
    // S7.6.3: propagation's early outcome survives success-type narrowing.
    Type* propagated_error_type;
};

// D8.2.4: call argument shape belongs to the immutable AST definition. Both
// profile builders use this one preparation route; runtime dispatch still
// resolves every callee, receiver, and argument value dynamically.
static inline bool ast_plan_call_shape(AstCallNode* call) {
    if (!call) return false;
    uint32_t argc = 0;
    bool has_named_args = false;
    bool has_spread_args = false;
    for (AstNode* argument = call->argument; argument; argument = argument->next) {
        if (argc == UINT16_MAX) {
            call->interp_call_shape_planned = false;
            return false;
        }
        argc++;
        has_named_args = has_named_args || argument->node_type == AST_NODE_NAMED_ARG;
        has_spread_args = has_spread_args || argument->node_type == AST_NODE_SPREAD;
    }
    call->interp_source_argc = (uint16_t)argc;
    call->interp_has_named_args = has_named_args;
    call->interp_has_spread_args = has_spread_args;
    call->interp_call_shape_planned = true;
    return true;
}

// A handler keeps both outcome bodies together so expression and statement
// forms share the same single-evaluation routing semantics in the backend.
typedef struct AstHandlerNode : AstNode {
    AstNode* operand;
    AstNode* body;
    AstNode* filter; // named error type/pattern; unmatched outcomes pass through
    bool catches_falsy;
    bool is_statement; // procedure operand requires the existing fault regime
} AstHandlerNode;

typedef enum StartMode {
    START_MODE_TASK = 0,
    START_MODE_THREAD,
    START_MODE_PROCESS,
} StartMode;

typedef struct AstStartNode : AstNode {
    LambdaAstCallNode* call;
    NameScope* owner_scope;
    StartMode mode;
    bool escapes;
    // S13.3.1v2 `owner: 'document'`: the running document owns the task, so no
    // block joins it; the document cancels then joins it when it is discarded
    bool document_owner;
} AstStartNode;

typedef enum AstPrimaryLiteralValueKind : uint8_t {
    AST_PRIMARY_LITERAL_VALUE_NONE = 0,
    AST_PRIMARY_LITERAL_VALUE_BOOL,
    AST_PRIMARY_LITERAL_VALUE_INT,
    // LR07-19: the `null` placeholder a named-argument method call keeps for
    // an optional parameter it skips (ast_is_omitted_argument)
    AST_PRIMARY_OMITTED_ARGUMENT,
} AstPrimaryLiteralValueKind;

typedef struct AstPrimaryNode : AstNode {
    AstNode *expr;
    // Bare compact literals retain their decoded scalar here.  The shared
    // literal Type remains type-only, so a source span is never reparsed on
    // each AST-interpreter evaluation (D8.4.2/D8.2.5).
    int64_t literal_value;
    AstPrimaryLiteralValueKind literal_value_kind;
} AstPrimaryNode;

// A call passes the absent-argument marker (ITEM_MISSING_ARGUMENT) for this
// placeholder, which the callee reads as the parameter's default or null, as
// a direct call's skipped parameter is; evaluated anywhere else it is `null`.
static inline bool ast_is_omitted_argument(const AstNode* node) {
    return node && node->node_type == AST_NODE_PRIMARY &&
        ((const AstPrimaryNode*)node)->literal_value_kind == AST_PRIMARY_OMITTED_ARGUMENT;
}

typedef struct AstLiteralNode : AstNode {
    AstLiteralType literal_type;
    bool has_decimal;
    bool is_bigint;
    // JS assigns a dense immutable-AST slot to literals whose runtime value
    // needs realm-owned materialization. UINT32_MAX means no such value.
    uint32_t runtime_literal_slot;
    union {
        double number_value;
        String* string_value;
        bool boolean_value;
    } value;
    String* bigint_str;
} AstLiteralNode;

typedef AstNode AstTypeNode;

typedef struct AstUnaryNode : AstNode {
    AstNode *operand;
    StrView op_str;
    Operator op;
    bool prefix;
} AstUnaryNode;

typedef struct AstBinaryNode : AstNode {
    AstNode *left, *right;
    Operator op;
} AstBinaryNode;

struct LambdaAstBinaryNode : AstBinaryNode {
    StrView op_str;
    struct AstFuncNode* shell_stage; // deferred RHS for live process or value streams
    uint32_t pipe_effect_guard; // for arbitrary whole-value pipe callables
    bool interp_int_arithmetic; // predicted operands; runtime tags still guard the kernel
    bool interp_int_comparison;
    bool interp_string_append; // consuming join on a private string output
};

typedef LambdaAstBinaryNode AstPipeNode;

// for AST_NODE_KEY_EXPR, AST_NODE_PARAM, and AST_NODE_NAMED_ARG
typedef struct AstNamedNode : AstNode {
    String* name;
    AstNode *as;
    // S16.8.9 map/element items retain their evaluated NameKey here. It is
    // NULL for ordinary named fields, parameters, and named arguments.
    AstNode* key;
    // Preserves `*: value` versus `'*': value` in runtime-built literals.
    bool is_spread;
    NameEntry* entry;
    Type* declared_type;
} AstNamedNode;

typedef struct AstIdentNode : AstNode {
    String* name;
    NameEntry *entry;
} AstIdentNode;

struct LambdaAstIdentNode : AstIdentNode {
    // Lambda's frame planner links an occurrence that reads a closure capture
    // to its immutable owning function and dense environment slot. Both are
    // AST facts, never EvalContext-owned runtime values (D8.2.4).
    const AstNode* interp_capture_owner;
    uint16_t interp_capture_slot;
    // The planner proved this occurrence reads a plain frame slot of the
    // function it was planned in (not a capture, import, object field,
    // binder, type or pattern name).
    bool interp_frame_slot_read : 1;
    bool interp_string_borrow : 1;
    // Lambda can rewrite an identifier to a member and back in place.
    uint8_t member_rewrite_storage[sizeof(void*) - sizeof(uint16_t)];
};
static_assert(sizeof(void*) != 8 || sizeof(LambdaAstIdentNode) == sizeof(LambdaAstFieldNode),
    "Lambda members and identifiers share the size of an in-place rewrite");

typedef struct AstVarDeclNode : AstNode {
    union {
        AstNode* declarations;
        AstNode* declare; // Lambda statement spelling of the declaration list
    };
    int kind;
    bool is_using;
    bool is_await_using;
} AstVarDeclNode;

typedef AstVarDeclNode AstLetNode;

typedef struct AstIfNode : AstNode {
    union {
        AstNode *cond;
        AstNode *test;
    };
    union {
        AstNode *then;
        AstNode *consequent;
    };
    union {
        AstNode *otherwise;
        AstNode *alternate;
    };
} AstIfNode;

typedef struct AstMatchArm : AstNode {
    union {
        AstNode *pattern;
        AstNode *test;
    };
    union {
        AstNode *body;
        AstNode *consequent;
    };
    // S16.6.8/S16.6.9: true for the `case T { ... }` spelling, false for
    // `case T: expr`. The two reduce to the same node, but only the colon
    // spelling bars a procedural block, and the distinction drives the
    // value-arm/control-arm reading.
    bool body_braced;
} AstMatchArm;

typedef struct AstMatchNode : AstNode {
    union {
        AstNode *scrutinee;
        AstNode *discriminant;
    };
    union {
        AstMatchArm *first_arm;
        AstNode *cases;
    };
    int arm_count;
} AstMatchNode;

typedef struct AstLoopControlNode : AstNode {
    LoopForm form;
    AstNode *init;
    union {
        AstNode *cond;
        AstNode *test;
    };
    AstNode *update;
    AstNode *body;
    NameScope *vars;
    // D8.3.2: 1-based handoff ordinal of a `while` that is a direct
    // statement of a `pn` body (frame-plan pass); 0 = never a handoff loop
    uint8_t interp_handoff_ordinal;
} AstLoopControlNode;

typedef AstLoopControlNode AstForStmtNode;
typedef AstLoopControlNode AstWhileNode;
typedef AstLoopControlNode AstDoWhileNode;

typedef struct AstBreakContinueNode : AstNode {
    const char* label;
    int label_len;
} AstBreakContinueNode;

typedef struct AstReturnNode : AstNode {
    union {
        AstNode *value;
        AstNode *argument;
    };
} AstReturnNode;

typedef struct AstRaiseNode : AstNode {
    union {
        AstNode *value;
        AstNode *argument;
    };
    // S7.4.6: `raise v` of a non-error raises error(v), stamped with the
    // operand's position as a written error() call would be
    uint32_t site_line;
    uint32_t site_column;
} AstRaiseNode;

typedef struct AstArrayNode : AstNode {
    union {
        AstNode *item;
        AstNode *elements;
        AstNode *expressions;
    };
    int length;
} AstArrayNode;

typedef struct AstMapNode : AstNode {
    union {
        AstNode *item;
        AstNode *properties;
    };
    // Computed keys and spreads force run-time shape construction; static
    // literals retain their precomputed ShapeEntry chain.
    bool has_computed_key;
    TypeMap* interp_destination;  // fresh literal layout; fields admitted before publish
    InterpMapFieldPlan* interp_fields;
} AstMapNode;

typedef struct AstPropertyNode : AstNode {
    AstNode* key;
    AstNode* value;
    bool computed;
    bool method;
    bool is_getter;
    bool is_setter;
    bool shorthand;
} AstPropertyNode;

typedef struct AstAssignNode : AstNode {
    AstNode *left;
    union {
        AstNode *right;
        AstNode *value; // Lambda statement spelling of the shared RHS
    };
    Operator op;
    bool lhs_is_parenthesized;
} AstAssignNode;

struct LambdaAstAssignNode : AstAssignNode {
    // Lambda statement forms carry resolved binding and compound-target
    // metadata on this same assignment record (D8.2.2).
    String* target;
    AstNode *target_node;
    struct NameEntry* target_entry;
    AstNode *object; // optional compound-target owner
    AstNode *key; // optional compound-target key
    // CW34: this compound store puts a borrowed read-modify-write handle back
    // where it was read from, and the handle is dead afterwards -- no S9.3.1
    // capture mark (it would make the next bind of the place copy again).
    bool cow_borrow_release;
    // LR12-10: the target root is a `var` parameter that may have been shared
    // before this store runs; detach a shared root before writing
    // (lambda_ast_note_var_root_sharing)
    bool var_root_unshare;
    bool interp_boundary_proven;
    InterpPlacePlan* interp_place;
};

// One Tier-3 edit (PTH60v3). A `put`/`del` statement is a list of these, in
// written order; a comma-joined statement records exactly what three separate
// statements would.
typedef struct AstCrudNode : AstNode {
    // WriteOp, kept as a plain byte so ast-core.hpp stays free of the runtime
    // write-set header (the parser and the AST dump both read it).
    uint8_t write_op;
    // The location. A member/index target is SPLIT into `object` + `key` so the
    // runtime is handed the head container and the step within it; a bare node
    // target leaves `key` null and the node itself is the anchor (PTH71v2).
    AstNode* object;
    AstNode* key;
    AstNode* value;   // null for `del`
} AstCrudNode;

// `open target { … }` / `open v = target { … }` (PTH68v3). The alias is a
// reference with `#` implied (PTH75v3), so it binds the opened document.
typedef struct AstOpenNode : AstNode {
    AstNode* target;
    AstNode* body;
    String* alias;                 // null for the alias-less form
    // The declarator the alias binding was registered through, and the ONLY
    // place the binding is read from: a later pass re-registers declarators, so
    // a NameEntry* cached here at build time goes stale and its slot is never
    // planned. It is also a child of this node, which is how the frame planner
    // reaches the alias; its `init` stays null because the opened document is
    // produced by the block, not by an initialiser.
    AstNode* alias_decl;
} AstOpenNode;

// for declaration decomposition (let a, b = expr / let a, b at expr)
typedef struct AstDecomposeNode : AstNode {
    String** names;
    // `names` is source-facing; T0 binds through these resolved entries so a
    // decomposed target uses the same planned slot as later identifier reads.
    NameEntry** entries;
    int name_count;
    AstNode *as;
    bool is_named;
} AstDecomposeNode;

// Lambda statements use the assignment layout with place and binding facts.
typedef LambdaAstAssignNode AstAssignStamNode;
typedef LambdaAstAssignNode AstCompoundAssignNode;

// A vector comparison produces an ArrayNum bool mask, while a source numeric
// literal may still carry the general ARRAY AST type until it is constructed.
// T0 shares this syntactic admission test between planning and execution; the
// runtime fn_index_assign helper still validates the actual ArrayNum lanes and
// shape before it mutates.
static inline bool ast_is_direct_numeric_mask_assignment(AstNode* node) {
    if (!node || node->node_type != AST_NODE_INDEX_ASSIGN_STAM) return false;
    AstCompoundAssignNode* assignment = (AstCompoundAssignNode*)node;
    AstNode* key = assignment->key;
    AstNode* object = assignment->object;
    return key && !key->next && key->type &&
        key->type->type_id == LMD_TYPE_ARRAY_NUM && object && object->type &&
        (object->type->type_id == LMD_TYPE_ARRAY ||
         object->type->type_id == LMD_TYPE_ARRAY_NUM);
}

// --- Shared AST shape helpers for interpreters and MIR lowering ---
// Both tiers need the same answers about an assignment target, so the walks
// live here rather than being re-derived: the MIR lowering and the T0 walker
// call these same functions.

// `(expr)` wrappers carry no semantics; every consumer wants the inner node.
static inline AstNode* ast_unwrap_primary(AstNode* node) {
    while (node && node->node_type == AST_NODE_PRIMARY) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    return node;
}

// S8.2.5: 1 for the item step `.*`, 2 for its closure `.**`, else 0. The
// parser spells a wildcard step as an identifier named `*`/`**`, which no
// ordinary identifier can be; a quoted `'*'` is a symbol literal instead.
static inline int ast_member_wildcard(AstFieldNode* member) {
    if (!member || member->node_type != AST_NODE_MEMBER_EXPR) return 0;
    AstNode* field = ast_unwrap_primary(member->field);
    if (!field || field->node_type != AST_NODE_IDENT) return 0;
    String* name = ((AstIdentNode*)field)->name;
    if (!name || name->chars[0] != '*') return 0;
    if (name->len == 1) return 1;
    return name->len == 2 && name->chars[1] == '*' ? 2 : 0;
}

// shared with both MIR emitters; ast.hpp also includes this header inside extern C.
#ifdef __cplusplus
extern "C"
#endif
bool ast_collect_join_leaves(AstNode* node, AstNode** leaves, int* count);

struct TypeString;
extern "C" TypeString* ast_string_literal_type(AstNode* node);

// Like ast_unwrap_primary, but a primary that carries its value itself (a
// literal: `expr` is NULL) is returned instead of NULL.
static inline AstNode* ast_unwrap_primary_to_leaf(AstNode* node) {
    while (node && node->node_type == AST_NODE_PRIMARY &&
            ((AstPrimaryNode*)node)->expr) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    return node;
}

// a self-prefixed join is the only assignment that can retain an owned
// string append buffer. Both MIR lowerings use this whole-body may-own fact.
static inline bool ast_is_owned_string_append(AstNode* node, NameEntry* binding) {
    if (!node || node->node_type != AST_NODE_ASSIGN_STAM ||
            ((AstAssignStamNode*)node)->target_entry != binding) return false;
    AstNode* left = ast_unwrap_primary(((AstAssignStamNode*)node)->value);
    bool joined = false;
    while (left && left->node_type == AST_NODE_BINARY &&
            ((AstBinaryNode*)left)->op == OPERATOR_JOIN) {
        joined = true;
        left = ast_unwrap_primary(((AstBinaryNode*)left)->left);
    }
    return joined && left && left->node_type == AST_NODE_IDENT &&
        ((AstIdentNode*)left)->entry == binding;
}

// The root identifier of a member/index chain (`t.nodes[i].value` -> `t`), or
// the bare identifier itself; NULL when the base is not a name (a call, a
// literal). Promoted from build_ast.cpp's compound_root_ident (rule 13) so the
// CW30 loop-body walk, the CW24 place diagnostics, and the call-site
// exclusivity check all resolve roots identically.
static inline AstIdentNode* ast_compound_root_ident(AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node) return NULL;
    if (node->node_type == AST_NODE_IDENT) return (AstIdentNode*)node;
    if (node->node_type == AST_NODE_INDEX_EXPR ||
            node->node_type == AST_NODE_MEMBER_EXPR) {
        return ast_compound_root_ident(((AstFieldNode*)node)->object);
    }
    return NULL;
}

static inline bool ast_type_needs_mutable_clone(TypeId type_id) {
    return type_id == LMD_TYPE_ANY || type_id == LMD_TYPE_ARRAY ||
           type_id == LMD_TYPE_ARRAY_NUM || type_id == LMD_TYPE_MAP ||
           type_id == LMD_TYPE_ELEMENT;
}

// An assignment target decomposed into its root binding plus the field/index
// chain reaching the written slot. `count == 0` means the root itself is
// written (`a[i] = v`), which is the only shape the T0 walker handles.
enum { AST_COW_PATH_MAX = 32 };
typedef struct AstCowPath {
    AstNode* root;
    AstNode* segment[AST_COW_PATH_MAX];
    bool is_member[AST_COW_PATH_MAX];
    int count;
} AstCowPath;

// Compare stable COW path segments across separately parsed spellings.
#ifdef __cplusplus
extern "C"
#endif
bool ast_cow_path_segment_equal(AstNode* a, bool a_member,
        AstNode* b, bool b_member);

static inline bool ast_collect_cow_path(AstCowPath* path, AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node) return false;
    if (node->node_type == AST_NODE_IDENT) {
        path->root = node;
        return true;
    }
    if (node->node_type != AST_NODE_INDEX_EXPR && node->node_type != AST_NODE_MEMBER_EXPR) {
        return false;
    }
    AstFieldNode* field = (AstFieldNode*)node;
    if (!ast_collect_cow_path(path, field->object) || !field->field ||
            field->field->next || path->count >= AST_COW_PATH_MAX) {
        return false;
    }
    path->segment[path->count] = field->field;
    path->is_member[path->count] = node->node_type == AST_NODE_MEMBER_EXPR;
    path->count++;
    return true;
}

// S7.6.3v3: successful propagation preserves the observed container owner.
static inline AstNode* ast_cow_value_source(AstNode* expr) {
    AstNode* source = ast_unwrap_primary(expr);
    while (source && source->node_type == AST_NODE_UNARY &&
            ((AstUnaryNode*)source)->op == OPERATOR_PROPAGATE) {
        source = ast_unwrap_primary(((AstUnaryNode*)source)->operand);
    }
    return source;
}

extern "C" bool ast_call_returns_retained_container(AstNode* node);

// The shape half of "does this initializer hand back a freshly-owned
// container": literals, fresh-result calls and `new` own their value, while member and
// index reads are borrows of an existing one. The IDENT case is deliberately
// not here -- it propagates the *source binding's* own answer, which each tier
// resolves through its own binding plan or NameEntry::cow_owned.
static inline bool ast_expr_produces_owned_container(AstNode* root_expr) {
    root_expr = ast_cow_value_source(root_expr);
    if (!root_expr) return false;
    switch (root_expr->node_type) {
    case AST_NODE_ARRAY:
    case AST_NODE_MAP:
    case AST_NODE_ELEMENT:
    case AST_NODE_LIST:
    case AST_NODE_OBJECT_LITERAL:
    case AST_NODE_NEW_EXPR:
        return true;
    case AST_NODE_CALL_EXPR:
        return !ast_call_returns_retained_container(root_expr);
    case AST_NODE_BINARY:
        return ast_join_produces_fresh_array(root_expr);
    case AST_NODE_PIPE:
        return ((AstPipeNode*)root_expr)->op != OPERATOR_THAT;
    default:
        return false;
    }
}

// S9.3.1: whether placing this expression's value into a container must capture
// it. Only a value that ALREADY has an observer needs the mark -- a name, or a
// borrow of one (member/index read). A freshly produced container (literal,
// `new`, call result) has no second observer at the insertion point: anything a
// callee also retained was captured by the site inside it that retained it.
//
// Marking freshly built values instead would be far more than wasted work. The
// child would detach on the owner's first write, so the universal builder shape
// `rows[i] = <fresh>` followed by `var r = rows[i]; r[j] = v` would write to a
// detached copy while element reads still borrow (the open C4.1 half) -- turning
// a conservative mark into lost updates.
static inline bool ast_expr_insertion_needs_capture(AstNode* expr) {
    AstNode* root_expr = ast_cow_value_source(expr);
    if (!root_expr) return false;
    if (root_expr->node_type == AST_NODE_IDENT) {
        NameEntry* source = ((AstIdentNode*)root_expr)->entry;
        if (source && source->insertion_moves_value) return false;
    }
    return !ast_expr_produces_owned_container(root_expr);
}

// S9.1.2 (LR12-38): a parameter's value belongs to its caller, so a binding
// aliased from it that the body writes through is an ownership boundary on
// both tiers, as an owned binding's alias is. A read-only alias stays a borrow
// and keeps its typed lane.
static inline bool ast_parameter_alias_marks(const NameEntry* source,
        const NameEntry* alias) {
    return source && source->node && source->node->node_type == AST_NODE_PARAM &&
        alias && alias->param_alias_written;
}

static inline bool ast_parameter_needs_snapshot(const NameEntry* parameter) {
    return parameter && (parameter->cow_param_mutated || parameter->cow_param_borrow_snapshot);
}

// Whether a binding's initializer may hand back a container the writer would
// share with another root — the condition that makes an alias an ownership
// boundary (cow_bind_var).
static inline bool ast_expr_may_return_container(AstNode* expr, TypeId expr_tid,
        TypeId target_tid) {
    if (ast_type_needs_mutable_clone(expr_tid) && expr_tid != LMD_TYPE_ANY) return true;
    if (expr && (ast_type_is_array_contract(expr->type) ||
            (expr_tid == LMD_TYPE_TYPE && ast_type_may_be_container(expr->type)))) return true;
    if (expr_tid != LMD_TYPE_ANY && target_tid != LMD_TYPE_ANY) return false;

    AstNode* root_expr = ast_cow_value_source(expr);
    if (!root_expr) return target_tid == LMD_TYPE_ANY;
    // S7.7.4v2/S9.1.2: a fallible object constructor still owns its successful
    // container. Use the shared producer classification for boxed outcomes too.
    if (ast_expr_produces_owned_container(root_expr)) return true;
    switch (root_expr->node_type) {
    case AST_NODE_IDENT:
    case AST_NODE_INDEX_EXPR:
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_IF_EXPR:
    case AST_NODE_MATCH_EXPR:
    case AST_NODE_FOR_EXPR:
    case AST_NODE_LOOP:
    case AST_NODE_PIPE:
        return true;
    case AST_NODE_BINARY:
        return ((AstBinaryNode*)root_expr)->op == OPERATOR_OR ||
            ((AstBinaryNode*)root_expr)->op == OPERATOR_AND ||
            ((AstBinaryNode*)root_expr)->op == OPERATOR_THAT;
    default:
        // `any` arithmetic/comparison paths are scalar in practice; cloning
        // their boxed result turns tight integer loops into runtime calls.
        return false;
    }
}

typedef struct AstBlockNode : AstNode {
    AstNode* statements;
    NameScope* vars;
} AstBlockNode;

typedef struct AstExprStmtNode : AstNode {
    AstNode* expression;
} AstExprStmtNode;

typedef struct AstDeclaratorNode : AstNode {
    AstNode* id;
    AstNode* init;
    NameEntry* entry;
    Type* declared_type;
} AstDeclaratorNode;

struct LambdaAstDeclaratorNode : AstDeclaratorNode {
    String* name;
    bool is_type_definition;
    bool interp_boundary_proven;
};

typedef struct AstSpreadNode : AstNode {
    AstNode* argument;
} AstSpreadNode;

// A name bound by one of these definitions reads as a type value: `type T =`,
// an object type, or a string/symbol pattern. The checker's type-value test
// and MIR lowering classify names by this one rule (rule 13); a MIR arm that
// missed patterns compared `case digits:` with `==` instead of `is`.
static inline bool ast_definition_denotes_type(const AstNode* definition) {
    if (!definition) return false;
    switch (definition->node_type) {
    case AST_NODE_TYPE_STAM:
    case AST_NODE_OBJECT_TYPE:
    case AST_NODE_STRING_PATTERN:
    case AST_NODE_SYMBOL_PATTERN:
        return true;
    case AST_NODE_VARIABLE_DECLARATOR:
        return ((const LambdaAstDeclaratorNode*)definition)->is_type_definition;
    default:
        return false;
    }
}

// type expressions yield first-class type values, not instances of their payload.
static inline bool ast_is_explicit_type_value(AstNode* node) {
    node = ast_unwrap_primary(node);
    if (!node) return false;
    switch (node->node_type) {
    case AST_NODE_TYPE:
    case AST_NODE_CONTENT_TYPE:
    case AST_NODE_LIST_TYPE:
    case AST_NODE_ARRAY_TYPE:
    case AST_NODE_MAP_TYPE:
    case AST_NODE_ELMT_TYPE:
    case AST_NODE_FUNC_TYPE:
    case AST_NODE_BINARY_TYPE:
    case AST_NODE_UNARY_TYPE:
    case AST_NODE_CONSTRAINED_TYPE:
    case AST_NODE_OBJECT_TYPE:
    case AST_NODE_STRING_PATTERN:
    case AST_NODE_SYMBOL_PATTERN:
    case AST_NODE_PATTERN_ISLAND:
        return true;
    case AST_NODE_IDENT: {
        AstIdentNode* ident = (AstIdentNode*)node;
        return ast_definition_denotes_type(ident->entry ? ident->entry->node : NULL);
    }
    default:
        return false;
    }
}



static inline struct NameEntry* ast_open_alias_entry(const AstOpenNode* node) {
    AstNode* decl = node ? node->alias_decl : NULL;
    return decl && decl->node_type == AST_NODE_VARIABLE_DECLARATOR
        ? ((AstDeclaratorNode*)decl)->entry : NULL;
}


typedef struct AstForOfNode : AstNode {
    AstNode* left;
    AstNode* init;
    AstNode* right;
    AstNode* body;
    int kind;
    bool declares_binding;
    bool is_await;
} AstForOfNode;

typedef struct AstTryNode : AstNode {
    AstNode* block;
    AstNode* handler;
    AstNode* finalizer;
} AstTryNode;

typedef struct AstCatchNode : AstNode {
    AstNode* param;
    AstNode* body;
} AstCatchNode;

// Forward declare for capture list
struct FnCapture;
struct FnAnalysis;

// aligned with AstNamedNode on name
// packed alongside existing definition flags, keeping the shared node size
// stable. only validation writes these facts (D8.2.4, D8.2.5).
struct JsAstFunctionFacts {
    int parameter_count;
    int formal_length;
    uint32_t first_direct_super_call_start;
    uint8_t observations;
    bool has_direct_eval : 1;
    bool observes_direct_eval : 1;  // includes arrows sharing arguments
    bool has_with : 1;
    bool has_direct_super_call : 1;
    bool has_lexical_super_call : 1;
    bool has_parameter_super_call : 1;
    bool has_parameter_expressions : 1;
    bool has_non_simple_params : 1;
    bool has_duplicate_param_names : 1;
    bool complete : 1;
};

typedef struct AstFuncNode : AstNode {
    String* name;
    // Declaration or named-expression binding published by direct scope.
    NameEntry* entry;
    union {
        AstNamedNode *param;
        AstNode *params;
    };
    AstNode *body;
    NameScope *vars;
    struct FnCapture* captures;
    struct FnAnalysis* analysis;
    bool is_arrow : 1;
    bool is_async : 1;
    bool is_generator : 1;
    bool has_use_strict_directive : 1;
    // S11.4.11: a `that` body's function; its one parameter is the candidate,
    // which the body reads as `~` (resolver_predicate_begin)
    bool is_that_predicate : 1;
    bool is_shell_pipe_stage : 1;
    // D8.3.2: a synthesized loop continuation, whose parameters are the
    // live-in locals of a T0 activation. They arrive from another binding's
    // ownership, so each is snapshot-marked at entry like a written param.
    bool is_loop_continuation : 1;
    // S9.1.2: the parameter retention and return facts are final; set once the
    // defining module is fully built (lambda_ast_decide_cow_borrows), so a
    // caller in another module may rely on them.
    bool cow_param_effects_final : 1;
    // The resolver saw no explicit return in this source body.
    bool lambda_no_explicit_return : 1;
    // S7.5.5v2: a store can complete this procedure before its normal result.
    bool lambda_store_error_exit : 1;
    bool lambda_has_inner_store_outcome : 1;
    uint16_t place_handle_count;  // T29-1: synthesized place-handle slots
    uint32_t declared_effects;  // carried from syntax until TypeFunc is published
    Type* declared_return_type;
    JsAstFunctionFacts js_facts;
} AstFuncNode;

typedef struct AstMethodNode : AstFuncNode {
    AstNode* key;
    enum {
        JS_METHOD_METHOD,
        JS_METHOD_CONSTRUCTOR,
        JS_METHOD_GET,
        JS_METHOD_SET
    } kind;
    bool computed;
    bool static_method;
} AstMethodNode;

typedef struct FnCapture {
    const char* name;
    const char* scope_env_key;
    String* lambda_name;
    NameEntry* entry;
    int scope_env_slot;
    int private_env_slot;
    int grandparent_slot;
    int parent_env_link_slot_override;
    bool is_mutable;
    bool is_let_const;
    bool is_const;
    bool is_nfe_binding;
    bool force_env_capture;
    // proven parent-local access; any potentially escaping use stays a snapshot.
    bool lambda_live_local;
    struct FnCapture* next;
} FnCapture;

// Why an expression's static type fell back to `any`. Every ANY assignment in
// the Lambda and JS builders names its reason so "where does ANY come from" is
// a report instead of an archaeology pass [Type_Infer TI3]. The catalog IDs in
// the comments are the TIG# gap entries the reason tracks.
typedef enum AnyReason {
    ANY_OPEN_PARAM = 0,      // untyped parameter — genuinely open
    ANY_OPEN_MAP,            // unshaped/open map or element
    ANY_DYNAMIC_NAME,        // computed member/field name
    ANY_EXPLICIT,            // source wrote `any`
    ANY_SYSFUNC_ROW,         // registry row has no precise success type (TIG4)
    ANY_INDEX_ELEM,          // a[i] with unknown element type (TIG1)
    ANY_MEMBER_SHAPE,        // field not resolvable from the shape (TIG2/TIG3)
    ANY_JOIN,                // if/match arms disagree (TIG7/TIG8)
    ANY_LOGICAL_AND,         // `and` result (TIG5)
    ANY_COMPARE,             // relational operands not proven comparable (TIG6)
    ANY_LIST,                // list/content literal (TIG11)
    ANY_UNARY,               // unary +/- on non-numeric (TIG12)
    ANY_LOOP_SRC,            // for-loop source element type unknown (TIG10)
    ANY_DECOMPOSE,           // destructuring target (TIG15)
    ANY_PIPE,                // pipe result element type (TIG16)
    ANY_JS_BINARY,           // JS binary expression (TIG13)
    ANY_JS_CALL_MEMBER,      // JS call/member result (TIG14)
    ANY_JS_CALL,             // JS call result specifically (TIG14a)
    ANY_JS_MEMBER,           // JS member/subscript read specifically (TIG14b)
    ANY_ARITH_OPERAND,       // arithmetic where an operand is not statically numeric
    ANY_JOIN_OP,             // `++` join/concat result
    ANY_CALL_RESULT,         // callee's return type unknown (recursive/open fn)
    ANY_WIDENED_VAR,         // mutable binding widened by reassignment
    ANY_STATEMENT,           // statement node carries no value type
    ANY_ERROR_RECOVERY,      // a diagnostic already fired; ANY avoids cascades
    ANY_FORCE,               // `#` target shape unknown until the document loads
    ANY_ADDRESS_OF,          // `&expr` — a reference, or null (PTH40)
    ANY_LEGACY_UNCLASSIFIED, // not yet classified — must trend to zero
    ANY_REASON_COUNT
} AnyReason;

// C linkage: this header is reached both directly and through ast.hpp's
// `extern "C"` block, so an unqualified declaration would mangle differently
// per includer and fail to link.
#ifdef __cplusplus
extern "C"
#endif
const char* any_reason_name(AnyReason reason);

typedef struct FnParamEvidence {
    int evidence;
    int int_evidence;
    int float_evidence;
    int string_evidence;
    int other_evidence;
    int binding_count;
    // NameEntry* entries contain the parameter binding followed by its aliases.
    // Inference consumes resolved identities so a same-spelled inner binding
    // never inherits the parameter's lane evidence (D8.2.4).
    ArrayList* bindings;
    bool used_as_container;
    TypeId container_store_type;
    bool container_store_conflict;
    // T21-2a: some subscript on this parameter uses a key the call-site
    // typer cannot prove int (a string key, an untyped call result). An
    // inferred ArrayNum witness would lower that subscript through the
    // int-key lane, so the witness is withheld.
    bool container_key_dynamic;
    // T21-2e: some subscript on this parameter is a store target; a string
    // lane is immutable, so the inferred string witness is withheld.
    bool container_stored;
    bool compared_with_non_numeric;
    bool param_reassigned;
} FnParamEvidence;

// root of the AST
typedef struct AstScript : AstNode {
    union {
        AstNode *child;
        AstNode *body;
    };
    NameScope *global_vars;
    bool has_use_strict_directive;
} AstScript;

typedef struct AstClassNode : AstNode {
    AstClassId class_id;
    String* name;
    // Named classes own a private lexical name binding for their heritage and
    // members; lowering consumes this resolved identity instead of spelling.
    NameEntry* entry;
    // Class declarations also publish an outer lexical binding. It differs
    // from `entry`, the private name visible only to heritage and members.
    NameEntry* outer_entry;
    AstNode* superclass;
    AstNode* body;
} AstClassNode;

typedef struct AstClassFieldNode : AstNode {
    AstNode* key;
    AstNode* value;
    bool is_static;
    bool is_private;
    bool computed;
} AstClassFieldNode;

// Object (no content): type Point { x: float, y: float; fn magnitude() => ... }
// Element (with content): type Article { title: string\n string, element }
typedef struct AstObjectTypeNode : AstNamedNode {
    AstNode* item;
    AstNode* base_type;
    NameEntry* base_entry;
    AstNode* content;
    AstNode* methods;
    AstNode* constraints;
    bool is_public;
    bool is_binary_schema;
    int local_type_index;
} AstObjectTypeNode;

// Object literal node: <TypeName key: value, content...>
typedef struct AstObjectLiteralNode : AstMapNode {
    String* type_name;
    NameEntry* type_entry; // lexical type value used by this constructor
    // S2.1.3 content children. Unlike an element, every literal of one object
    // type SHARES that type's TypeObject, so the per-literal content count
    // cannot live on the type — it is read from this node.
    AstNode* content;
    // S11.4.10: the fields whose contract the compiler could not prove, which
    // construction admits at run time; see object_field_deferred
    uint64_t deferred_fields;
} AstObjectLiteralNode;

// Bit i marks field i; bit 63 stands for every field from 63 on.
static inline uint64_t object_field_deferred_bit(int index) {
    return 1ull << (index < 63 ? index : 63);
}

static inline bool object_field_deferred(uint64_t deferred_fields, int index) {
    return (deferred_fields & object_field_deferred_bit(index)) != 0;
}

typedef struct AstYieldNode : AstNode {
    AstNode* argument;
    bool delegate;
} AstYieldNode;

typedef struct AstAwaitNode : AstNode {
    AstNode* argument;
} AstAwaitNode;

typedef struct AstImportNode : AstNode {
    String* source;
    AstNode* specifiers;
    String* default_name;
    String* namespace_name;
    NameEntry* default_entry;
    NameEntry* namespace_entry;
    String* alias;
    StrView module;
    Script* script;
    bool is_relative;
    bool is_cross_lang;
} AstImportNode;

typedef AstImportNode AstImportDeclNode;

typedef struct AstImportSpecifierNode : AstNode {
    String* local_name;
    String* remote_name;
    NameEntry* local_entry;
} AstImportSpecifierNode;

typedef struct AstExportDeclNode : AstNode {
    AstNode* declaration;
    AstNode* specifiers;
    String* source;
    bool is_default;
    bool is_star;
    bool is_namespace;
} AstExportDeclNode;

typedef struct AstExportSpecifierNode : AstNode {
    String* local_name;
    String* export_name;
    NameEntry* local_entry;
} AstExportSpecifierNode;

typedef struct FnEffectSummary {
    bool may_gc;
    bool may_reenter;
    bool may_set_exception;
    bool may_return_error;
    bool may_suspend;
    bool has_unknown_call;
} FnEffectSummary;
typedef struct FnEntryAnalysis {
    FnEntryKind kind;
    bool can_use_bound_context;
    bool has_dynamic_scope;
    bool requires_arguments_object;
    bool is_external_entry;
} FnEntryAnalysis;
typedef struct FnReturnLaneAnalysis {
    TypeId semantic_type;
    ValueRep abi_rep;
    ScalarReturnClass scalar_class;
} FnReturnLaneAnalysis;
typedef struct FnReturnAnalysis {
    FnReturnLaneAnalysis normal;
    FnReturnLaneAnalysis error;
    FnErrorLane error_lane;
    // v3 (RV1/RV10): the single source of truth for how this entry returns. No
    // emitter site may recompute it locally — that divergence is the v27
    // havlak wrong-answer bug class.
    FnReturnShape shape;
    // Where lane 2 travels for this entry (RV10a/RV12). Independent of shape.
    FnCompanionTransport companion;
} FnReturnAnalysis;
typedef struct FnParamTypeInfo {
    TypeId semantic_type;
    TypeId inferred_elem_type;
    uint32_t flags;
} FnParamTypeInfo;
enum {
    FN_PARAM_FLAG_DECLARED = 1u << 0,
    FN_PARAM_FLAG_INFERRED_SPECIALIZATION = 1u << 1,
};
typedef struct FnParamAnalysis {
    TypeId semantic_type;
    ValueRep canonical_rep;
    uint32_t demand_mask;
} FnParamAnalysis;
typedef struct FnBindingAnalysis {
    NameEntry* name;
    TypeId semantic_type;
    ValueRep canonical_rep;
    JitValueClass value_class;
    BindingStorage storage;
    uint32_t escape_flags;
} FnBindingAnalysis;
typedef struct FnValueAnalysis {
    AstNode* producer;
    TypeId semantic_type;
    ValueRep actual_rep;
    uint32_t demand_mask;
    bool is_exact_constant;
    uint64_t constant_bits;
} FnValueAnalysis;
typedef struct FnVariantAnalysis {
    FnEntryAnalysis entry;
    FnEffectSummary effects;
    FnReturnAnalysis result;
    FnParamAnalysis* params;
    int param_count;
    FnBindingAnalysis* bindings;
    int binding_count;
    FnValueAnalysis* values;
    int value_count;
} FnVariantAnalysis;

// P2 tier-up state belongs to the definition site, rather than to individual
// Function values: aliases of one `fn` must observe the same immutable native
// entry once it is published (D8.3.1 §5.1).
typedef enum FnPromotionState {
    FN_PROMOTION_INTERP,
    // The hot definition keeps executing T0 while its immutable satellite
    // image is built by the process-wide compiler pool (D8.3.4).
    FN_PROMOTION_QUEUED,
    FN_PROMOTION_COMPILING,
    FN_PROMOTION_COMPILED,
    FN_PROMOTION_PINNED_INTERP,
} FnPromotionState;

// D8.3.2 loop-head handoff: the top-level `while` loops of a `pn` body that
// a running activation may leave at, numbered 1.. by the frame-plan pass.
enum { INTERP_HANDOFF_LOOP_MAX = 8 };

typedef enum FnLoopHandoffState : uint8_t {
    FN_LOOP_HANDOFF_NONE,
    FN_LOOP_HANDOFF_QUEUED,     // continuation image building on a worker
    FN_LOOP_HANDOFF_READY,      // loop_entry published; next head test enters it
    FN_LOOP_HANDOFF_PINNED,     // ineligible or failed: the loop stays T0
} FnLoopHandoffState;

typedef struct FnPromotionCell {
    FnPromotionState state;
    uint32_t call_count;
    // self-tail edges are eligible for entry-equivalent handoff (D8.3.2)
    uint32_t tail_edge_count;
    void* boxed_entry;
    // D8.3.2: back-edges of each handoff loop, counted over the loop's
    // whole subtree and accumulated across activations. The first loop to
    // reach LAMBDA_LOOP_JIT_THRESHOLD owns the one continuation of this definition.
    uint32_t loop_backedges[INTERP_HANDOFF_LOOP_MAX];
    FnLoopHandoffState loop_state;
    uint8_t loop_ordinal;               // handoff loop of the continuation
    void* loop_entry;                   // continuation `_b` entry
    const struct AstFuncNode* loop_continuation;
    NameEntry* const* loop_live_ins;    // continuation parameters, in order
    uint8_t loop_live_in_count;
    // D8.3.2: trailing hidden parameters a `for` continuation takes after
    // its live-ins -- the walk's snapshot and its resume position; 0 for `while`
    uint8_t loop_resume_arg_count;
    bool loop_entered;                  // first handoff logged
} FnPromotionCell;

// D8.3.1 and D8.4.5 share counters and publication on the owning thread.
// Admission, thresholds and worker adoption remain language policy.
static inline uint32_t fn_promotion_count(uint32_t* count, uint64_t increment = 1) {
    *count += increment > UINT32_MAX - *count ? UINT32_MAX - *count : (uint32_t)increment;
    return *count;
}

static inline bool fn_promotion_hot(FnPromotionCell* cell, uint32_t threshold, bool entry) {
    if (cell->state != FN_PROMOTION_INTERP) return false;
    if (entry) fn_promotion_count(&cell->call_count);
    return cell->call_count >= threshold || cell->tail_edge_count >= threshold;
}

static inline bool fn_promotion_publish(FnPromotionCell* cell, void* entry) {
    if (!entry || !cell) return false;
    cell->boxed_entry = entry;
    cell->state = FN_PROMOTION_COMPILED;
    return true;
}

// Native JS bodies can either expose a numeric lane or retain an Item result
// while still using independently proven numeric locals.
enum NativeReturnKind : uint8_t {
    NATIVE_RETURN_NONE = 0,
    NATIVE_RETURN_INT,
    NATIVE_RETURN_FLOAT,
    NATIVE_RETURN_ITEM,
};

typedef struct FnAnalysis {
    FnCapture* captures;
    int capture_capacity;
    FnParamEvidence* evidence;
    FnParamTypeInfo* param_types;
    int param_count;
    int capture_count;
    int evidence_count;
    bool may_await;
    // value-flow proof keeps this procedure inside its parent fn activation.
    bool lambda_confined_proc;
    bool lambda_uses_shared_homes;
    // The body starts a non-escaping child, so its blocks enter task scopes
    // that join children on exit (both tiers read this syntactic fact).
    bool owns_task_scopes;
    // returned globals/captures retain another observer outside the activation.
    bool returns_retained_container;
    // JavaScript profile observations are stored on the same function-owned
    // record so indexed MIR passes do not maintain a second fact table.
    bool js_has_direct_eval;
    bool js_uses_arguments;
    bool js_has_rest_param;
    bool js_has_non_simple_params;
    bool js_has_default_params;
    bool js_has_duplicate_param_names;
    bool js_observes_this;
    bool js_observes_new_target;
    bool js_uses_with;
    bool js_is_strict;
    bool js_is_reassigned;
    // JS collection/planning facts stay with the source function rather than
    // the post-order MIR-emission entry (D8.2.4).
    bool js_is_iife_body;
    bool js_is_iife_func_decl;
    bool js_is_constructor;
    bool js_is_derived_constructor;
    bool js_is_class_method;
    bool js_is_class_field_initializer;
    bool js_has_direct_super_call;
    bool js_has_lexical_super_call;
    uint32_t js_first_direct_super_call_start;
    AstClassId js_owner_class_id;
    bool js_closure_env_has_parent_link;
    int js_closure_env_parent_link_slot;
    bool js_reuse_parent_env;
    int js_reuse_env_slot_count;
    bool js_has_immediate_parent_env_link;
    int js_immediate_parent_env_link_slot;
    bool js_parent_env_link_uses_grandparent;
    // T12-2: a Number return is admitted only after binding-identity analysis
    // proves every reachable return expression under the guarded entry shape.
    bool js_native_numeric_proven;
    bool js_has_numeric_local_facts;
    NativeReturnKind js_native_return_kind;
    // Profile inference keeps its full result contract on the shared function
    // owner; the compact TypeId below is only its native-lane projection.
    Type* js_return_contract;
    TypeId js_return_type;
    ScalarReturnClass js_boxed_return_scalar_class;
    int js_formal_length;
    struct hashmap* js_cached_scope_slot_collisions;
    const char* may_await_cause;
    // T0 activation shape, filled by the frame-plan pass (AI5). FnAnalysis is
    // the designated carrier for per-function facts, so the plan lives here
    // rather than on AstFuncNode.
    FnFramePlan frame_plan;
    // The binding a named `fn`/`pn` declaration installs. AstFuncNode cannot
    // carry it: push_name deliberately writes no AstNamedNode-only field
    // because that alias is `vars` on a function and the join pointer on a loop.
    NameEntry* decl_entry;
    // T0/T1 transition state. The Script owns the AST and all generated
    // satellites, so this cell has the same lifetime as its definition.
    FnPromotionCell promotion;
} FnAnalysis;

static inline int ast_capture_count(const FnCapture* captures) {
    int count = 0;
    for (const FnCapture* capture = captures; capture; capture = capture->next)
        count++;
    return count;
}

static inline int ast_function_capture_count(const AstFuncNode* fn_node) {
    if (!fn_node) return 0;
    if (fn_node->analysis) return fn_node->analysis->capture_count;
    // synthetic definitions may precede analysis publication; captures use
    // FnCapture::next, never an AST-list utility.
    return ast_capture_count(fn_node->captures);
}

typedef union FnExt {
    void* lambda;
    void* js;
    void* ptr;
} FnExt;

typedef struct ClauseNodeBase : AstNode {
    AstNode* body;
} ClauseNodeBase;

// The compilation unit's language (D8.2.1). Semantic dispatch during lowering
// rides MirEmitter::lower_value/emit_condition, which are per-function; this
// profile carries only the unit-wide extension-node contract.
typedef struct LangProfile {
    const char* name;
    bool (*publish_ext_facts)(AstNode* node, struct AstIndex* index);
    void (*visit_ext_children)(AstNode* node, AstChildVisitor visitor, void* ctx);
} LangProfile;

// D8.2.4: Lambda semantic walks and indexed extensions share the language edges.
typedef void (*AstLambdaChildVisitor)(AstNode* child, void* ctx);
void ast_visit_lambda_children(AstNode* node, AstLambdaChildVisitor visit, void* ctx);
void ast_visit_lambda_index_extensions(AstNode* node, AstChildVisitor visit, void* ctx);
inline LangProfile lambda_profile = { "lambda", NULL, ast_visit_lambda_index_extensions };

// JavaScript owns its extension walkers. Define this profile alongside those
// walkers so parallel AST builders never mutate shared profile state.
extern LangProfile js_profile;

static inline LangProfile* lang_profile_for_name(const char* name) {
    if (!name) return &lambda_profile;
    if ((name[0] == 'j' || name[0] == 'J') && (name[1] == 's' || name[1] == 'S') && name[2] == '\0') {
        return &js_profile;
    }
    // Hosted languages carry their semantic hooks inside their module; the
    // shared profile table must not grow a dormant branch per guest language.
    return &lambda_profile;
}

#ifdef __cplusplus
extern "C" {
#endif
bool ast_map_literal_keys_follow_contract(AstMapNode* literal, TypeMap* expected);
bool ast_map_contract_storage_valid(TypeMap* expected);
bool ast_map_contract_storage_fits(TypeMap* expected);
#ifdef __cplusplus
}
#endif

#ifdef __cplusplus
extern "C"
#endif
Type* ast_map_path_leaf_contract(Type* root_contract, const AstCowPath* path,
    AstNode* terminal, bool terminal_is_member, int64_t* index_mask);

struct AstOwnerPermutationPlan {
    LambdaAstDeclaratorNode* temporary;
    AstNode* last;
    NameEntry* owners[8];
    int count;
};

#ifdef __cplusplus
extern "C"
#endif
bool ast_owner_permutation_plan(const AstIndex* index, AstNode* first, AstOwnerPermutationPlan* plan);
