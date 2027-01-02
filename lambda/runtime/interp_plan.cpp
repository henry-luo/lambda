// Frame-plan pass for the T0 AST interpreter (AI5).
//
// Two products, both derived from the Lambda profile's AST traversal:
//   1. `interp_plan_script` — assigns NameEntry slots + BindingStorage classes
//      and computes each function's static activation shape (FnFramePlan).
//   2. `interp_scan_supported` — the whole-AST pre-scan that decides whether a
//      Script can run under T0 at all, so an unsupported kind produces a
//      counted whole-module fallback instead of a silent wrong answer (R4).
//

#include "interp.hpp"
#include "mir_cow_analysis.hpp"
#include "re2_wrapper.hpp"
#include "safety_analyzer.hpp"
#include "type_contract.hpp"
#include "lib/log.h"

// ---------------------------------------------------------------------------
// Pre-scan: which node kinds the P0 walker can execute
// ---------------------------------------------------------------------------

static bool interp_kind_supported(AstNodeType kind) {
    switch (kind) {
    // --- P0 core subset (design §4.9 families 1-3 plus construction) ---
    case AST_SCRIPT:
    case AST_NODE_PRIMARY:
    case AST_NODE_IDENT:
    case AST_NODE_UNARY:
    case AST_NODE_BINARY:
    case AST_NODE_IF_EXPR:
    case AST_NODE_LET_STAM:
    case AST_NODE_VARIABLE_DECLARATOR:
    case AST_NODE_DECOMPOSE:
    case AST_NODE_CALL_EXPR:
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_PARAM:
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
    case AST_NODE_ARRAY:
    case AST_NODE_LIST:
    case AST_NODE_MAP:
    case AST_NODE_KEY_EXPR:
    case AST_NODE_CONTENT:
    case AST_NODE_SYS_FUNC:
    // --- P1.4: procedural statements ---
    case AST_NODE_PROC:
    case AST_NODE_VAR_STAM:
    case AST_NODE_ASSIGN_STAM:
    case AST_NODE_LOOP:
    case AST_NODE_BREAK_STAM:
    case AST_NODE_CONTINUE_STAM:
    case AST_NODE_RETURN_STAM:
    case AST_NODE_RAISE_STAM:
    case AST_NODE_RAISE_EXPR:
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM:
    case AST_NODE_PIPE_FILE_STAM:
    // --- Tier 3: the CRUD statements and the transaction block (PTH60v3) ---
    case AST_NODE_CRUD_STAM:
    case AST_NODE_OPEN_STAM:
    // --- P1.1: comprehensions ---
    case AST_NODE_FOR_EXPR:
    case AST_NODE_FOR_CLAUSE:
    case AST_NODE_ORDER_SPEC:
    case AST_NODE_GROUP_CLAUSE:
    case AST_NODE_GROUP_KEY:
    case AST_NODE_JOIN_KEY:
    // --- P1.5: modules ---
    case AST_NODE_IMPORT:
    case AST_NODE_PUB_STAM:
    // --- P1.2: type expressions as values ---
    case AST_NODE_TYPE:
    case AST_NODE_TYPE_STAM:
    case AST_NODE_BINARY_TYPE:
    case AST_NODE_UNARY_TYPE:
    case AST_NODE_CONTENT_TYPE:
    case AST_NODE_LIST_TYPE:
    case AST_NODE_ARRAY_TYPE:
    case AST_NODE_MAP_TYPE:
    case AST_NODE_ELMT_TYPE:
    // P3: the walker resolves the type-list entry and calls its `that`
    // predicate function, a child the scan reaches as any function
    // (S11.4.11); raw Type* identity never substitutes for the constraint.
    case AST_NODE_FUNC_TYPE:
    case AST_NODE_CONSTRAINED_TYPE:
    // --- P1 object literals and interpreted methods ---
    case AST_NODE_OBJECT_TYPE:
    case AST_NODE_OBJECT_LITERAL:
    // Named patterns are compiled into Script::type_list by the shared
    // prepass before T0 starts. Their bodies are build-time syntax, not
    // ordinary evaluator expressions (D8.3.1).
    case AST_NODE_STRING_PATTERN:
    case AST_NODE_SYMBOL_PATTERN:
    case AST_NODE_PATTERN_RANGE:
    case AST_NODE_PATTERN_CHAR_CLASS:
    case AST_NODE_PATTERN_SEQ:
    case AST_NODE_PATTERN_ISLAND:
    // --- P1.3: documents, paths, queries ---
    case AST_NODE_ELEMENT:
    // View and edit declarations register an interpreter body against the
    // active `~` context; unsupported native editor operations still fail
    // closed through the scan below.
    case AST_NODE_VIEW:
    // The indexed scan visits these declarations before their bodies.
    case AST_NODE_STATE_ENTRY:
    case AST_NODE_EVENT_HANDLER:
    // `start` launches a task on its own activation (RA12).
    case AST_NODE_START:
    // --- P1.2: match ---
    case AST_NODE_MATCH_EXPR:
    case AST_NODE_MATCH_ARM:
    case AST_NODE_SPREAD:
    // --- P1.1: pipes and implicit contexts ---
    case AST_NODE_PIPE:
    case AST_NODE_CURRENT_ITEM:
    case AST_NODE_CURRENT_INDEX:
    case AST_NODE_LAST_INDEX:
    case AST_NODE_PATH_EXPR:
    case AST_NODE_PATH_INDEX_EXPR:
    case AST_NODE_NAVIGATION_EXPR:
    case AST_NODE_QUERY_EXPR:
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM:
    case AST_NODE_CURRENT_ERROR:
    case AST_NODE_NAMED_ARG:
        return true;
    default:
        return false;
    }
}

const char* interp_node_kind_name(AstNodeType kind) {
    switch (kind) {
#define K(name) case name: return #name;
    K(AST_NODE_NULL) K(AST_SCRIPT) K(AST_NODE_PRIMARY) K(AST_NODE_LITERAL)
    K(AST_NODE_IDENT) K(AST_NODE_UNARY) K(AST_NODE_SPREAD) K(AST_NODE_BINARY)
    K(AST_NODE_VARIABLE_DECLARATOR) K(AST_NODE_CALL_EXPR) K(AST_NODE_MEMBER_EXPR)
    K(AST_NODE_INDEX_EXPR) K(AST_NODE_IF_EXPR) K(AST_NODE_ARRAY) K(AST_NODE_MAP)
    K(AST_NODE_KEY_EXPR) K(AST_NODE_MATCH_EXPR) K(AST_NODE_MATCH_ARM)
    K(AST_NODE_SEQ) K(AST_NODE_LIST) K(AST_NODE_BLOCK) K(AST_NODE_PARAM)
    K(AST_NODE_LOOP) K(AST_NODE_BREAK_STAM)
    K(AST_NODE_CONTINUE_STAM) K(AST_NODE_RETURN_STAM) K(AST_NODE_RAISE_STAM)
    K(AST_NODE_RAISE_EXPR) K(AST_NODE_VAR_STAM) K(AST_NODE_ASSIGN_STAM)
    K(AST_NODE_LET_STAM) K(AST_NODE_PUB_STAM) K(AST_NODE_IMPORT)
    K(AST_NODE_FUNC) K(AST_NODE_FUNC_EXPR)
    K(AST_NODE_PROC) K(AST_NODE_PIPE) K(AST_NODE_CURRENT_ITEM)
    K(AST_NODE_CURRENT_INDEX) K(AST_NODE_LAST_INDEX) K(AST_NODE_CONTENT)
    K(AST_NODE_ELEMENT) K(AST_NODE_DECOMPOSE) K(AST_NODE_FOR_CLAUSE)
    K(AST_NODE_ORDER_SPEC) K(AST_NODE_GROUP_CLAUSE) K(AST_NODE_GROUP_KEY) K(AST_NODE_JOIN_KEY)
    K(AST_NODE_FOR_EXPR) K(AST_NODE_INDEX_ASSIGN_STAM) K(AST_NODE_MEMBER_ASSIGN_STAM)
    K(AST_NODE_PIPE_FILE_STAM) K(AST_NODE_TYPE_STAM) K(AST_NODE_PATH_EXPR)
    K(AST_NODE_PATH_INDEX_EXPR) K(AST_NODE_NAVIGATION_EXPR) K(AST_NODE_QUERY_EXPR)
    K(AST_NODE_SYS_FUNC) K(AST_NODE_NAMED_ARG) K(AST_NODE_TYPE)
    K(AST_NODE_CONTENT_TYPE) K(AST_NODE_LIST_TYPE) K(AST_NODE_ARRAY_TYPE)
    K(AST_NODE_MAP_TYPE) K(AST_NODE_ELMT_TYPE) K(AST_NODE_FUNC_TYPE)
    K(AST_NODE_BINARY_TYPE) K(AST_NODE_UNARY_TYPE) K(AST_NODE_CONSTRAINED_TYPE)
    K(AST_NODE_OBJECT_TYPE) K(AST_NODE_OBJECT_LITERAL) K(AST_NODE_STRING_PATTERN)
    K(AST_NODE_SYMBOL_PATTERN) K(AST_NODE_PATTERN_RANGE) K(AST_NODE_PATTERN_CHAR_CLASS)
    K(AST_NODE_PATTERN_SEQ) K(AST_NODE_VIEW) K(AST_NODE_STATE_ENTRY)
    K(AST_NODE_START) K(AST_NODE_EVENT_HANDLER) K(AST_NODE_HANDLER_EXPR)
    K(AST_NODE_HANDLER_STAM) K(AST_NODE_CURRENT_ERROR) K(AST_NODE_PATTERN_ISLAND)
    K(AST_NODE_CRUD_STAM) K(AST_NODE_OPEN_STAM)
#undef K
    default: return "AST_NODE_<unknown>";
    }
}

// Import shapes the walker can bind at all. Namespace/default imports and
// non-JS hosted languages have no walker equivalent.
static bool interp_import_shape_supported(const AstImportNode* imp) {
    bool hosted_js = lambda_import_is_js(imp);
    return !imp->namespace_name && !imp->default_name && imp->script &&
        (!imp->is_cross_lang || hosted_js);
}

// A Lambda dependency on MIR is reached through its exports by name
// (interp_read_mir_export), so only a dependency with no executable tier
// rejects its importer; rejecting every importer of a MIR module pushed the
// whole import cone onto eager MIR. This reads this run's dependency
// instances, so it must never be memoized on the shared AST index: the
// prebuild worker's verdict (dependency front-end only) would stick.
static bool interp_imports_runnable(const Script* script) {
    AstScript* root = (AstScript*)script->ast_root;
    for (AstNode* child = root ? root->child : NULL; child; child = child->next) {
        if (child->node_type != AST_NODE_IMPORT) continue;
        AstImportNode* imp = (AstImportNode*)child;
        if (imp->is_cross_lang) continue;
        const Script* dependency = lambda_ast_overlay_import_script(script, imp);
        if (!dependency || (!dependency->interp_supported && !dependency->jit_context)) {
            return false;
        }
    }
    return true;
}

typedef struct ScanCtx {
    bool ok;
    AstNodeType reject;
    // The index mode checks each published node once. Recursive mode remains
    // for the satellite-local admission scan below.
    bool indexed;
    const AstIndex* index;
    AstNodeId skip_end;
} ScanCtx;

NameEntry* interp_method_store_entry(const AstIndex* index, AstNode* node) {
    if (!index || !node || node->node_type != AST_NODE_MEMBER_ASSIGN_STAM) return NULL;
    AstCompoundAssignNode* assignment = (AstCompoundAssignNode*)node;
    AstNode* parent = ast_index_parent(index, node);
    while (parent && parent->node_type != AST_NODE_PROC) {
        // these bodies replace `~`, so they cannot name the method receiver
        if (parent->node_type == AST_NODE_FUNC || parent->node_type == AST_NODE_FUNC_EXPR ||
                parent->node_type == AST_NODE_PIPE || parent->node_type == AST_NODE_MATCH_ARM ||
                parent->node_type == AST_NODE_FOR_EXPR || parent->node_type == AST_NODE_VIEW)
            return NULL;
        parent = ast_index_parent(index, parent);
    }
    AstNode* owner = parent ? ast_index_parent(index, parent) : NULL;
    if (!owner || owner->node_type != AST_NODE_OBJECT_TYPE || !owner->type ||
            owner->type->type_id != LMD_TYPE_TYPE) return NULL;
    ShapeEntry* field = ast_object_member_field((TypeObject*)((TypeType*)owner->type)->type,
        assignment->object, assignment->key);
    return field ? field->binding : NULL;
}

// reads and writes both decode coordinates through the checked runtime ABI
static bool interp_ndim_indices_supported(AstNode* first_index) {
    int count = 0;
    for (AstNode* index = first_index; index; index = index->next) {
        if (++count > AST_COW_PATH_MAX) return false;
    }
    return count >= 2;
}

typedef struct SatelliteScanCtx {
    const Script* script;
    bool ok;
    // T27-6: the innermost node kind that refused, so a pinned hot function
    // is a one-line diagnosis instead of a missing promotion log line.
    AstNodeType reject;
} SatelliteScanCtx;

static void interp_scan_satellite_node(AstNode* node, void* opaque);

static void interp_scan_visit(AstNode* node, void* ctx) {
    ScanCtx* sc = (ScanCtx*)ctx;
    if (!sc->ok || !node) return;
    if (!interp_kind_supported(node->node_type)) {
        sc->ok = false;
        sc->reject = node->node_type;
        return;
    }
    if (node->node_type == AST_NODE_VIEW) {
        AstViewNode* view = (AstViewNode*)node;
        if (!view->body) {
            // Both view and edit bodies are ordinary `~` activations. The
            // scanner still rejects any editor-only native ABI encountered
            // below, but the template boundary itself needs no generated
            // function pointer.
            sc->ok = false;
            sc->reject = AST_NODE_VIEW;
            return;
        }
        if (!sc->indexed) {
            if (view->pattern) interp_scan_visit(view->pattern, ctx);
            for (AstNode* param = (AstNode*)view->param; param; param = param->next) {
                interp_scan_visit(param, ctx);
            }
            if (sc->ok && view->body) interp_scan_visit(view->body, ctx);
            for (AstStateEntry* state = view->state; sc->ok && state;
                    state = state->next_state) {
                if (state->value) interp_scan_visit(state->value, ctx);
            }
            for (AstEventHandler* handler = view->handler; sc->ok && handler;
                    handler = handler->next_handler) {
                if (handler->param) interp_scan_visit((AstNode*)handler->param, ctx);
                if (handler->body) interp_scan_visit(handler->body, ctx);
            }
        }
        return;
    }
    if (node->node_type == AST_NODE_CALL_EXPR) {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstNode* call_callee = ast_unwrap_primary(call->function);
        LambdaAstFieldNode* member = call_callee &&
                call_callee->node_type == AST_NODE_MEMBER_EXPR
            ? (LambdaAstFieldNode*)call_callee : NULL;
        AstNode* method_name = member ? ast_unwrap_primary(member->field) : NULL;
        AstNode* receiver = member ? ast_unwrap_primary(member->object) : NULL;
        LambdaAstIdentNode* receiver_ident = receiver && receiver->node_type == AST_NODE_IDENT
            ? (LambdaAstIdentNode*)receiver : NULL;
        LambdaAstIdentNode* method_ident = method_name && method_name->node_type == AST_NODE_IDENT
            ? (LambdaAstIdentNode*)method_name : NULL;
        TypeObject* receiver_type = member && member->object && member->object->type &&
                type_nominal_record(member->object->type) != NULL
            ? (TypeObject*)member->object->type : NULL;
        TypeMethod* object_method = receiver_type && method_ident
            ? ast_lookup_object_method(receiver_type, method_ident->name) : NULL;
        if (object_method && object_method->ast_def) {
            // T0 captures an object receiver in a dedicated closure slot. A
            // direct root is the only shape that can publish the COW receiver
            // replacement before a procedural method starts mutating fields.
            if (!receiver_ident || !receiver_ident->entry || receiver_ident->entry->import ||
                    object_method->ast_def->captures ||
                    ast_type_func_has_var_parameter(object_method->fn_type) ||
                    ast_call_has_named_args(call) ||
                    (object_method->is_proc &&
                     (!call->is_proc_method || !receiver_ident->entry->is_mutable))) {
                sc->ok = false;
                sc->reject = AST_NODE_CALL_EXPR;
                return;
            }
        }
        if (call_callee && call_callee->node_type == AST_NODE_SYS_FUNC) {
            SysFuncInfo* info = ((AstSysFuncNode*)call_callee)->fn_info;
            if (info && info->fn == SYSPROC_VMAP_SET) {
                AstCowPath path = {};
                AstNode* owner = ast_collect_cow_path(&path, call->argument)
                    ? ast_unwrap_primary(path.root) : NULL;
                NameEntry* owner_entry = owner && owner->node_type == AST_NODE_IDENT
                    ? ((LambdaAstIdentNode*)owner)->entry : NULL;
                // eval_call already publishes a borrowed projected leaf;
                // dynamic/import roots still have no replacement channel.
                if (!owner_entry || owner_entry->import || !call->argument->next ||
                        !call->argument->next->next || call->argument->next->next->next) {
                    sc->ok = false;
                    sc->reject = AST_NODE_SYS_FUNC;
                    return;
                }
            }
        }
        AstFuncNode* direct = ast_direct_call_function(call);
        if (call_callee && call_callee->node_type == AST_NODE_IDENT) {
            LambdaAstIdentNode* imported = (LambdaAstIdentNode*)call_callee;
            AstImportNode* import = imported->entry ? imported->entry->import : NULL;
            if (lambda_import_is_js(import) &&
                    ast_call_has_named_args(call)) {
                // The hosted JS membrane exposes a fixed positional bridge;
                // it has no Lambda formal-name adapter to reorder arguments.
                sc->ok = false;
                sc->reject = AST_NODE_NAMED_ARG;
                return;
            }
        }
        if (ast_call_has_named_args(call) && !direct &&
                !ast_named_sys_args_supported(call_callee)) {
            // Dynamic calls have no formal layout. Pure system rows are the
            // one exception: MIR discards their labels and keeps source order.
            sc->ok = false;
            sc->reject = AST_NODE_NAMED_ARG;
            return;
        }
        TypeFunc* signature = direct && ((AstNode*)direct)->type &&
                ((AstNode*)direct)->type->type_id == LMD_TYPE_FUNC
            ? (TypeFunc*)((AstNode*)direct)->type : NULL;
        if (ast_type_func_has_var_parameter(signature)) {
            NameEntry* borrowed[LAMBDA_MAX_FUNCTION_ARGS] = {0};
            // CW25: pass the argument-node array. It is what tells the shared
            // helper that this caller implements place borrows (`f(var m[1])`),
            // and eval_call in interp.cpp passes it -- admitting less here than
            // the walker executes pinned whole files to the JIT for a shape T0
            // already runs.
            AstNode* borrow_args[LAMBDA_MAX_FUNCTION_ARGS] = {0};
            if (!ast_direct_call_var_parameter_entries(call, signature, borrowed,
                    borrow_args)) {
                // A `var` argument is a caller-owned writable binding. T0 can
                // publish a replacement only for an exact direct identifier;
                // a dynamic, optional, variadic, aliased, or expression
                // argument has no equivalent write-back target.
                sc->ok = false;
                sc->reject = AST_NODE_CALL_EXPR;
                return;
            }
        } else if (!direct) {
            AstNode* callee = ast_unwrap_primary(call->function);
            TypeFunc* dynamic_signature = callee
                ? lambda_type_func_signature(callee->type) : NULL;
            if (ast_type_func_has_var_parameter(dynamic_signature)) {
                // lambda_dynamic_call intentionally rejects mutable borrows;
                // retain whole-script fallback before that ABI boundary.
                sc->ok = false;
                sc->reject = AST_NODE_CALL_EXPR;
                return;
            }
        }
    }
    // A generator body has no T0 suspension of its own yet; Lambda procedures
    // that suspend run here like any other (RA12).
    if ((node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR ||
            node->node_type == AST_NODE_PROC) && ((AstFuncNode*)node)->is_generator) {
        sc->ok = false;
        sc->reject = node->node_type;
        return;
    }
    // `a[i] = v`, `a.f = v`, and nested paths through a plain binding root use
    // cow_path_set: it owns every detach/relink decision (S9.1.2), while T0
    // only publishes its replacement root. The alias mark comes from
    // cow_bind_var at the binding boundary, exactly as lowering does. Declared
    // map/array contracts use checked setters that validate the full occurrence
    // contract before installing a replacement.
    if (node->node_type == AST_NODE_INDEX_ASSIGN_STAM ||
            node->node_type == AST_NODE_MEMBER_ASSIGN_STAM) {
        AstCompoundAssignNode* ca = (AstCompoundAssignNode*)node;
        if (interp_method_store_entry(sc->index, node)) {
            if (!sc->indexed) ast_visit_lambda_children(node, interp_scan_visit, ctx);
            return;
        }
        AstCowPath path = {};
        // ca->object is only the immediate parent on a nested write; use the
        // collected root or `h[0][0] = v` would be rejected before T0 runs it.
        bool has_path = ast_collect_cow_path(&path, ca->object);
        NameEntry* entry = has_path && path.root &&
                path.root->node_type == AST_NODE_IDENT
            ? ((LambdaAstIdentNode*)path.root)->entry : NULL;
        // The shared COW setters dispatch by the runtime owner layout. A
        // direct binding to a markup-derived Element can therefore use the
        // same map/array replacement path as a literal without assuming its
        // input-pool allocation or field representation.
        // MIR routes a typed numeric-array key through fn_index_assign, whose
        // runtime mask validation owns the bool-lane and shape checks. Source
        // numeric literals retain ARRAY AST type until their ArrayNum builds.
        bool direct_numeric_mask_assignment =
            ast_is_direct_numeric_mask_assignment(node);
        bool direct_ndim_scalar_assignment =
            node->node_type == AST_NODE_INDEX_ASSIGN_STAM && path.count == 0 &&
            ca->key && ca->key->next &&
            interp_ndim_indices_supported(ca->key);
        // Single keys stay boxed through the checked setters. A call, text
        // concatenation or dynamic key needs the same runtime domain check as
        // an identifier, not a static integer proof (S7.1.3v3).
        bool indexed_key = node->node_type != AST_NODE_INDEX_ASSIGN_STAM ||
            (ca->key && !ca->key->next);
        // Multi-coordinate stores decode and validate each coordinate at run
        // time; admission only proves the fixed buffer can hold the key list.
        indexed_key = indexed_key || direct_numeric_mask_assignment ||
            direct_ndim_scalar_assignment;
        bool open_any_array = entry &&
            ast_declared_type_is_open_any_array(entry->declared_type);
        bool open_item_binding = entry &&
            ast_declared_type_is_open_item(entry->declared_type);
        bool typed_map_root = entry && ast_declared_type_is_map(entry->declared_type);
        Type* typed_array_element = entry
            ? ast_declared_array_element(entry->declared_type) : NULL;
        // Every declared T[] root has a checked interpreter path. Earlier
        // gating admitted only scalar direct lanes, which made named-map and
        // nested T[][] stores fall back even though lambda_array_path_set_checked
        // owns their full-contract validation and COW publication.
        bool direct_typed_array = typed_array_element != NULL;
        // S1.6: the shared setter replaces leading-axis rows before widening,
        // so packed matrices use the ordinary checked COW publication path.
        if (!has_path || !entry || entry->import || !indexed_key ||
                (entry->node && entry->node->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                 ((LambdaAstDeclaratorNode*)entry->node)->declared_type &&
                 !open_item_binding && !open_any_array && !typed_map_root &&
                 !direct_typed_array)) {
            // An `any` / `any[]` root has no narrower contract to validate;
            // ordinary COW is therefore the same owner boundary as MIR. Other
            // dynamic index shapes remain gated; typed maps/arrays use their
            // checked setters, and an N-D root needs row-aware assignment
            // rather than a scalar COW store that would silently narrow a row.
            sc->ok = false;
            sc->reject = node->node_type;
            return;
        }
    }
    // Lambda imports still require one shared planned slab. Hosted JavaScript
    // imports are different: their namespace is already evaluated and rooted
    // by the JS runtime, so the binding is resolved through that membrane.
    if (node->node_type == AST_NODE_IMPORT) {
        AstImportNode* imp = (AstImportNode*)node;
        // An aliased import (`import alias: path`) adds *qualified* entries
        // (`alias.member`) via push_qualified_name, but each carries the same
        // `node` + `import` pair as the plain entry, so plan_resolve_import
        // binds it through the identical declaration-node match. Only the
        // namespace/default/cross-language shapes have no walker equivalent.
        // The shape is a fact of the source and may be memoized with the AST
        // index; the dependency's tier is decided per run (interp_imports_runnable).
        if (!interp_import_shape_supported(imp)) {
            sc->ok = false;
            sc->reject = node->node_type;
            return;
        }
    }
    // Comprehension clauses with their own lowering shapes. Ordered streams,
    // grouped rows, and equi-join tuple streams share the runtime helpers MIR
    // uses; only malformed group bindings remain fail-closed.
    if (node->node_type == AST_NODE_FOR_EXPR) {
        AstForNode* fr = (AstForNode*)node;
        if (fr->group && !fr->group->entry) {
            // Every grouped form needs a real post-group binding; joined rows
            // are collected by the same tuple-group path as MIR.
            sc->ok = false;
            sc->reject = node->node_type;
            return;
        }
    }
    // `t[i, j]` carries a chain of index expressions for one N-D subscript.
    // Every coordinate uses fn_int64_index and the checked N-D reader. Dynamic
    // and non-integral keys therefore have the same total read as literals;
    // only the coordinate buffer's capacity constrains admission (S8.2.1v4).
    if (node->node_type == AST_NODE_INDEX_EXPR) {
        LambdaAstFieldNode* field = (LambdaAstFieldNode*)node;
        if (field->field && field->field->next &&
                !interp_ndim_indices_supported(field->field)) {
            sc->ok = false;
            sc->reject = node->node_type;
            return;
        }
    }
    // `{*:base, k: v}` records the merge on the *shape entry* and leaves the
    // raw value expression as the item (build_ast.cpp), so eval_map's positional
    // fill already hands map_fill_items exactly what lowering does — the shared
    // filler is what interprets the spread marker. No gate is needed.
    if (node->node_type == AST_NODE_SYS_FUNC) {
        SysFuncInfo* info = ((AstSysFuncNode*)node)->fn_info;
        // `print` is the one Lambda-variadic entry the walker implements
        // directly (one pn_print per argument, as lowering emits); the other
        // variadic rows still have no generic dispatch to mirror.
        if (info && info->fn == SYSPROC_PRINT && info->func_ptr) {
            if (!sc->indexed) ast_visit_lambda_children(node, interp_scan_visit, ctx);
            return;
        }
        // T0 re-narrows the boxed math result for plain int/float contracts.
        // Other static numeric widths require a matching admission path.
        if (info && info->native_c_name && info->native_func_ptr &&
                !sysfunc_native_math_always_float(info->fn) &&
                node->type && node->type->type_id != LMD_TYPE_INT &&
                node->type->type_id != LMD_TYPE_FLOAT &&
                node->type->type_id != LMD_TYPE_ANY) {
            sc->ok = false;
            sc->reject = node->node_type;
            return;
        }
        // VMap creation and `set` have no boxed entry (func_ptr is NULL by
        // design); the walker mirrors their direct lowering paths instead.
        if (info && info->fn == SYSFUNC_VMAP_NEW && info->arg_count <= 1) {
            if (!sc->indexed) ast_visit_lambda_children(node, interp_scan_visit, ctx);
            return;
        }
        // `select` packs its variadic handles at the call, as lowering does.
        if (info && (info->fn == SYSPROC_VMAP_SET || info->fn == SYSPROC_SELECT)) {
            if (!sc->indexed) ast_visit_lambda_children(node, interp_scan_visit, ctx);
            return;
        }
        // The boxed caller in interp.cpp handles up to five Item arguments; the
        // cap here was one short of it and excluded any script touching a
        // five-argument row (set_base_and_extent), sending the whole file to
        // the JIT (ESO113).
        if (!info || !info->func_ptr ||
                !sysfunc_args_require_rep(info, VALUE_REP_ITEM) ||
                info->arg_count < 0 || info->arg_count > 5) {
            log_debug("interp: sys func '%s' unsupported (arity=%d all_item=%d ptr=%p)",
                info && info->name ? info->name : "<null>",
                info ? info->arg_count : -99,
                info && sysfunc_args_require_rep(info, VALUE_REP_ITEM),
                info ? (void*)info->func_ptr : NULL);
            sc->ok = false;
            sc->reject = node->node_type;
            return;
        }
    }
    if (!sc->indexed) ast_visit_lambda_children(node, interp_scan_visit, ctx);
}

static AstIndexProfileSupport interp_profile_support_node(
        const AstIndex* index, AstNodeId node_id, void* context) {
    ScanCtx* sc = (ScanCtx*)context;
    if (!index || !sc || node_id >= index->count) {
        return AST_INDEX_PROFILE_REJECT;
    }
    sc->skip_end = AST_NODE_ID_INVALID;
    interp_scan_visit(index->nodes[node_id], sc);
    if (!sc->ok) return AST_INDEX_PROFILE_REJECT;
    return sc->skip_end > node_id && sc->skip_end <= index->count
        ? AST_INDEX_PROFILE_SKIP_SUBTREE : AST_INDEX_PROFILE_ACCEPT;
}

bool interp_scan_supported(Script* script, AstNodeType* reject) {
    if (!script || !script->ast_root) return false;
    ScanCtx sc = {true, script->interp_reject_kind};
    AstIndex* index = &script->ast_index;
    if (index->graph_published) {
        sc.indexed = true;
        sc.index = index;
        sc.ok = ast_index_scan_profile_support(index,
            interp_profile_support_node, &sc);
    } else {
        interp_scan_visit(script->ast_root, &sc);
    }
    if (sc.ok && !interp_imports_runnable(script)) {
        sc.ok = false;
        sc.reject = AST_NODE_IMPORT;
    }
    if (reject) *reject = sc.reject;
    return sc.ok;
}

// ---------------------------------------------------------------------------
// Restricted evaluator mode (P3)
// ---------------------------------------------------------------------------

// A constant fold has no user-code call edge.  This explicit list is
// deliberately smaller than the ordinary sysfunc surface: every row here is a
// value reader or scalar/text transform with no I/O, mutation, async, or
// callback path.
bool interp_eval_mode_allows_sys_func(EvalMode mode, const SysFuncInfo* info) {
    if (mode == EvalMode::RUNTIME) return true;
    if (!info || info->is_proc || !info->func_ptr || info->is_async) return false;
    switch (info->fn) {
    case SYSFUNC_LEN:
    case SYSFUNC_COUNT:
    case SYSFUNC_TYPE:
    case SYSFUNC_NAME:
    case SYSFUNC_INT:
    case SYSFUNC_INT64:
    case SYSFUNC_FLOAT:
    case SYSFUNC_DECIMAL:
    case SYSFUNC_STRING:
    case SYSFUNC_ABS:
    case SYSFUNC_ROUND:
    case SYSFUNC_FLOOR:
    case SYSFUNC_CEIL:
    case SYSFUNC_TRUNC:
    case SYSFUNC_CONTAINS:
    case SYSFUNC_STARTS_WITH:
    case SYSFUNC_ENDS_WITH:
    case SYSFUNC_TRIM:
    case SYSFUNC_TRIM_START:
    case SYSFUNC_TRIM_END:
    case SYSFUNC_LOWER:
    case SYSFUNC_UPPER:
        return true;
    default:
        return false;
    }
}

// ---------------------------------------------------------------------------
// Slot assignment
// ---------------------------------------------------------------------------

typedef struct PlanCtx {
    Script* script;
    FnFramePlan* plan;        // plan currently being filled
    const AstFuncNode* function;
    uint32_t next_slot;       // next named-binding index within this plan
    uint32_t param_count;
    uint32_t max_scratch;
    BindingStorage storage;   // REGISTER inside functions, MODULE at top level
    bool is_variadic;
    bool failed;
} PlanCtx;

// A binding owns its container when the initializer produces a fresh one, or
// when it aliases a binding that already owns one -- the same forward
// propagation the JIT performs over its binding plan. Declarations are
// visited in source order, so the source binding is always decided first.
static void plan_mark_cow_owned(NameEntry* entry) {
    AstNode* decl = entry ? entry->node : NULL;
    if (!decl || decl->node_type != AST_NODE_VARIABLE_DECLARATOR) return;
    AstNode* init = ast_cow_value_source(((LambdaAstDeclaratorNode*)decl)->init);
    if (!init) return;
    if (init->node_type == AST_NODE_IDENT) {
        NameEntry* src = ((LambdaAstIdentNode*)init)->entry;
        entry->cow_owned = (src && src->cow_owned) || entry->param_alias_written;
        return;
    }
    entry->cow_owned = ast_expr_produces_owned_container(init);
}

// A destination is a written contract, never the current value's inferred tag.
// Only fresh result positions adopt it; argument evaluation keeps its own order.
static bool plan_scalar_boundary_proven(AstNode* producer, Type* contract) {
    Type* plain = type_field_unwrap_simple_decl(contract);
    if (!producer || (plain != &TYPE_INT && plain != &TYPE_BOOL &&
            plain != &TYPE_FLOAT && plain != &TYPE_STRING)) return false;
    return lambda_static_boundary_relation(producer->type, contract, false) ==
            STATIC_BOUNDARY_PROVEN &&
        lambda_boundary_is_redundant(producer->type, contract) &&
        !ast_expr_may_defect(producer, 0);
}

static void plan_destination(Pool* pool, AstNode* node, Type* contract, int depth = 0,
        bool construction_only = false) {
    node = ast_unwrap_primary(node);
    if (!node || !contract || depth > 64 ||
            lambda_type_contract_has_binder(contract, true)) return;
    switch (node->node_type) {
    case AST_NODE_CALL_EXPR: {
        // argument hints may construct layouts, but admission failures stay at call entry
        if (construction_only) return;
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstNode* callee = ast_unwrap_primary(call->function);
        LambdaArrayContractInfo array = {};
        if (callee && callee->node_type == AST_NODE_SYS_FUNC &&
                ((AstSysFuncNode*)callee)->fn_info &&
                ((AstSysFuncNode*)callee)->fn_info->fn == SYSFUNC_FILL &&
                lambda_array_contract_info(contract, &array))
            call->interp_array_destination = contract;
        return;
    }
    case AST_NODE_MAP: {
        AstMapNode* literal = (AstMapNode*)node;
        if (literal->has_computed_key) return;
        TypeMap* target = ast_literal_map_destination(contract, literal);
        if (!target) return;
        literal->interp_destination = target;
        // A union has no single layout. Only adopt the selected arm if
        // every live value already fits, without staging conversions.
        if (!lambda_type_nonnull_map_contract(contract) || !ast_map_contract_storage_valid(target))
            return;
        literal->interp_fields = (InterpMapFieldPlan*)pool_calloc(pool,
            (size_t)target->length * sizeof(InterpMapFieldPlan));
        ShapeEntry* field = target->shape;
        int index = 0;
        for (AstNode* item = literal->item; item;
                item = item->next, field = typemap_next_field(target, field), index++) {
            AstNode* producer = ((AstNamedNode*)item)->as;
            if (literal->interp_fields) {
                literal->interp_fields[index].boundary = interp_boundary_plan_create(pool, field->type);
                literal->interp_fields[index].statically_proven =
                    plan_scalar_boundary_proven(producer, field->type);
            }
            plan_destination(pool, producer, field->type, depth + 1, construction_only);
        }
        return;
    }
    case AST_NODE_IF_EXPR: {
        AstIfNode* branch = (AstIfNode*)node;
        plan_destination(pool, branch->then, contract, depth + 1, construction_only);
        plan_destination(pool, branch->otherwise, contract, depth + 1, construction_only);
        return;
    }
    case AST_NODE_MATCH_EXPR:
        for (AstMatchArm* arm = ((AstMatchNode*)node)->first_arm; arm;
                arm = (AstMatchArm*)arm->next)
            plan_destination(pool, arm->body, contract, depth + 1, construction_only);
        return;
    case AST_NODE_CONTENT:
    case AST_NODE_LIST: {
        int values = 0, declarations = 0, statements = 0;
        AstNode* result = ast_proc_block_last_value(((AstListNode*)node)->item,
            &values, &declarations, &statements);
        if (values == 1) plan_destination(pool, result, contract, depth + 1, construction_only);
        return;
    }
    default:
        return;
    }
}

static void plan_place(PlanCtx* pc, AstCompoundAssignNode* assignment) {
    if (assignment->interp_place) return;
    InterpPlacePlan* place = (InterpPlacePlan*)pool_calloc(pc->script->pool,
        sizeof(InterpPlacePlan));
    if (!place) { pc->failed = true; return; }
    if (!ast_collect_cow_path(&place->path, assignment->object) || !place->path.root ||
            place->path.root->node_type != AST_NODE_IDENT) return;
    place->root = ((LambdaAstIdentNode*)place->path.root)->entry;
    if (!place->root) return;
    int64_t index_mask = 0;
    place->leaf_contract = lambda_type_contract_has_binder(place->root->declared_type, true)
        ? NULL : ast_map_path_leaf_contract(place->root->declared_type,
        &place->path, assignment->key,
        assignment->node_type == AST_NODE_MEMBER_ASSIGN_STAM, &index_mask);
    place->key_shape = (uint64_t)(place->path.count + 1) |
        ((uint64_t)place->root->is_var_param << 8) | ((uint64_t)index_mask << 16);
    assignment->interp_place = place;
}

static void plan_assign_entry(PlanCtx* pc, NameEntry* entry) {
    if (!entry) return;
    if (entry->storage_assigned) {
        // A cached AST shared by several runs keeps the identical slots an
        // earlier plan assigned; module plans live on each Script, so a later
        // run re-plans and must still count them, or its slab is sized 0.
        if (!entry->import && entry->binding_storage == pc->storage &&
                entry->slot >= 0 && (uint32_t)entry->slot >= pc->next_slot) {
            pc->next_slot = (uint32_t)entry->slot + 1;
        }
        return;
    }
    plan_mark_cow_owned(entry);
    if (entry->has_lambda_binding_fields) {
        InterpBoundaryPlan* boundary = interp_boundary_plan_create(pc->script->pool,
            entry->declared_type);
        static_cast<LambdaNameEntry*>(entry)->interp_boundary = boundary;
        if (boundary && entry->node && entry->node->node_type == AST_NODE_PARAM) {
            // A binder of a type parameter lives outside its declared contract.
            TypeParam* parameter = lambda_type_param(entry->node->type);
            boundary->uses_binder |= parameter && parameter->binder;
        }
    }
    if (pc->next_slot > UINT16_MAX) { pc->failed = true; return; }
    entry->slot = (int32_t)pc->next_slot++;
    entry->binding_storage = pc->storage;
    entry->storage_assigned = true;
}

// A definition may have no prior lowering analysis (notably an anonymous
// function evaluated only by T0), so frame planning owns its plan allocation.
static FnAnalysis* plan_ensure_analysis(PlanCtx* pc, AstFuncNode* fn) {
    if (!fn) return NULL;
    if (!fn->analysis) {
        fn->analysis = (FnAnalysis*)pool_calloc(pc->script->pool, sizeof(FnAnalysis));
        if (!fn->analysis) pc->failed = true;
    }
    return fn->analysis;
}

// An imported name is a view onto another module's binding: resolve it to the
// declaring module's slot instead of giving it one here. The declaring Script
// has already been loaded (and planned) by the time its importer builds, so
// this is a build-time resolution, not a runtime lookup.
static bool plan_resolve_import(const Script* importer, NameEntry* entry) {
    if (!entry->import || !entry->import->script || !entry->node) return false;
    // A cached template's import node still names the Script its prebuild
    // worker loaded, and worker cleanup frees that Script. Resolve the owner
    // through this run's dependency instance, as the read path does.
    Script* owner = entry->import->is_cross_lang ? entry->import->script
        : lambda_ast_overlay_import_script(importer, entry->import);
    if (!owner) return false;
    if (entry->import->is_cross_lang) {
        // Hosted modules publish rooted namespace values instead of Lambda
        // module slabs. Mark the binding as externally resolved; the walker
        // reads it through the language membrane at each use site.
        entry->import_owner = owner;
        entry->binding_storage = BINDING_STORAGE_MODULE;
        entry->storage_assigned = true;
        entry->slot = -1;
        return true;
    }
    AstScript* owner_root = (AstScript*)owner->ast_root;
    if (!owner_root) return false;
    for (NameEntry* d = owner_root->global_vars ? owner_root->global_vars->first : NULL;
            d; d = d->next) {
        if (d->node != entry->node || !d->storage_assigned) continue;
        entry->slot = d->slot;
        entry->binding_storage = d->binding_storage;
        entry->import_owner = owner;
        entry->storage_assigned = true;
        return true;
    }
    // An owner lowered to MIR has no T0 slab plan. Its exported functions and
    // values are module bindings read by name through its generated entries;
    // slot -1 marks that route (interp_read_mir_export). Types read their AST.
    AstNode* decl = entry->node;
    bool exported_value = decl && (decl->node_type == AST_NODE_FUNC ||
        decl->node_type == AST_NODE_FUNC_EXPR || decl->node_type == AST_NODE_PROC ||
        (decl->node_type == AST_NODE_VARIABLE_DECLARATOR &&
         !((LambdaAstDeclaratorNode*)decl)->is_type_definition));
    if (!exported_value) return false;
    entry->slot = -1;
    entry->binding_storage = BINDING_STORAGE_MODULE;
    entry->import_owner = owner;
    entry->storage_assigned = true;
    return true;
}

// Captured names read through the closure env, not through a frame slot.
static void plan_assign_scope(PlanCtx* pc, NameScope* scope) {
    if (!scope) return;
    for (NameEntry* e = scope->first; e; e = e->next) {
        TypeBinder* binder = lambda_binding_fields(e).binder;
        if (e->is_binder && binder && binder->parameter_name != e->name) {
            // `as T` has no value binding. The physical parameter owning its
            // site receives its normal slot; T is read from binder_env (TG9).
            continue;
        }
        if (e->import) {
            // Imported names consume no slot in this module's slab.
            plan_resolve_import(pc->script, e);
            continue;
        }
        plan_assign_entry(pc, e);
    }
}

// A capture's dense slot is stable for the lifetime of its immutable function
// definition. Link each read occurrence while the existing frame-plan walk is
// already classifying bindings, so the hot walker need not rescan FnCapture.
static void plan_link_capture_identifier(PlanCtx* pc, LambdaAstIdentNode* ident) {
    if (!ident) return;
    ident->interp_capture_owner = NULL;
    ident->interp_frame_slot_read = false;
    if (!pc || !pc->function || !ident->entry) return;
    uint16_t slot = 0;
    for (FnCapture* capture = pc->function->captures; capture;
            capture = capture->next, slot++) {
        if (capture->entry != ident->entry) continue;
        ident->interp_capture_owner = (const AstNode*)pc->function;
        ident->interp_capture_slot = slot;
        return;
    }
    // Not a capture: a register binding read here is one of this function's
    // own frame slots, unless it names something the generic read resolves
    // elsewhere (eval_expr's IDENT arm and interp_read_binding_at_capture_slot).
    NameEntry* entry = ident->entry;
    AstNode* decl = entry->node;
    bool special_decl = decl && (decl->node_type == AST_NODE_KEY_EXPR ||
        decl->node_type == AST_NODE_OBJECT_TYPE ||
        decl->node_type == AST_NODE_STRING_PATTERN ||
        decl->node_type == AST_NODE_SYMBOL_PATTERN ||
        (decl->node_type == AST_NODE_VARIABLE_DECLARATOR &&
            ((LambdaAstDeclaratorNode*)decl)->is_type_definition));
    ident->interp_frame_slot_read = entry->storage_assigned &&
        entry->binding_storage == BINDING_STORAGE_REGISTER &&
        !entry->is_binder && !entry->import && !entry->lambda_shared_local &&
        (!entry->interp_string_local || ident->interp_string_borrow) &&
        !special_decl && entry->slot >= 0;
}

static void plan_link_call_shape(Pool* pool, LambdaAstCallNode* call) {
    // An oversized list retains the existing walker-side scan and runtime
    // diagnostic instead of narrowing its source count into the shared plan.
    if (!ast_plan_call_shape(call)) return;
    AstFuncNode* target = ast_direct_call_function(call);
    // These depend on the resolved declaration and escape analysis, so
    // calls can use the same facts without rescanning formals each time.
    call->interp_capture_call_result = ast_call_result_needs_capture(call);
    call->interp_has_var_arguments = target && target->type &&
        target->type->type_id == LMD_TYPE_FUNC &&
        ast_type_func_has_var_parameter((TypeFunc*)target->type);
    if (!target || call->interp_has_spread_args || call->interp_source_argc > LAMBDA_MAX_FUNCTION_ARGS) return;
    AstNode* resolved[LAMBDA_MAX_FUNCTION_ARGS] = {};
    ast_resolve_call_arguments(call, target, call->interp_source_argc, resolved);
    int index = 0;
    for (AstNamedNode* parameter = target->param; parameter && index < LAMBDA_MAX_FUNCTION_ARGS;
            parameter = (AstNamedNode*)parameter->next, index++) {
        TypeParam* type = lambda_type_param(parameter->type);
        // D5.4.6: a bare var argument transfers its slot, not a snapshot.
        if (type && type->is_var_param && type->contract_type == &TYPE_STRING) {
            AstNode* argument = ast_unwrap_primary(resolved[index]);
            if (argument && argument->node_type == AST_NODE_IDENT)
                ((LambdaAstIdentNode*)argument)->interp_string_borrow = true;
        }
        if (type && (type->binder || type->is_var_param)) continue;
        // fresh argument records can adopt their admitted layout without rebuilding at entry
        plan_destination(pool, resolved[index], parameter->declared_type, 0, true);
    }
}

// Scratch need: the maximum number of Items that must stay live in frame slots
// across a child evaluation or a MAY_GC helper call. A property of expression
// shape, never of data size — container literals accumulate through one rooted
// builder, so they cost 1 regardless of element count.
static uint32_t plan_need(AstNode* node);

// Computed map and element fields use the same owner/key/value Scratch shape
// in eval_map and eval_element. The nested expression runs with those homes
// already live, including the source home for a spread.
static uint32_t plan_computed_field_need(AstNode* first) {
    uint32_t best = 1;  // container owner
    for (AstNode* item = first; item; item = item->next) {
        AstNamedNode* named = item->node_type == AST_NODE_KEY_EXPR
            ? (AstNamedNode*)item : NULL;
        uint32_t need = named && named->is_spread
            ? 2 + plan_need(named->as)
            : 3 + plan_need(named ? named->as : item);
        if (named && !named->is_spread) {
            uint32_t key_need = 2 + plan_need(named->key);
            if (key_need > need) need = key_need;
        }
        if (need > best) best = need;
    }
    return best;
}

// A constrained type that `is` or a match arm names -- inline, by name, or
// through an alias chain -- roots one predicate closure while each layer's
// call runs (interp_eval_constrained_predicate). The bodies are planned as
// those functions' own frames, so a body naming its own type costs its caller
// nothing more (LR03-28). Zero when the node names none.
static uint32_t plan_constrained_type_need(AstNode* node) {
    return ast_constrained_type(node) ? 1 : 0;
}

// Pattern testing is not ordinary expression evaluation: a non-constrained
// leaf materializes its value and keeps that value live while fn_is/fn_eq runs,
// whereas a constrained leaf roots its predicate closure across the call.
// Keep this shared with MATCH_ARM so a type-name pattern cannot borrow the
// match frame's signal slot at a GC safepoint.
static uint32_t plan_match_pattern_need(AstNode* pattern) {
    if (!pattern) return 0;
    if (pattern->node_type == AST_NODE_BINARY_TYPE) {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)pattern;
        if (binary->op == OPERATOR_UNION) {
            uint32_t left = plan_match_pattern_need(binary->left);
            uint32_t right = plan_match_pattern_need(binary->right);
            return left > right ? left : right;
        }
    }
    // a named arm (`case Pos:`) runs its predicates too, so it is costed as
    // the inline form; one slot overflowed the frame
    uint32_t constrained = plan_constrained_type_need(pattern);
    if (constrained) return constrained;
    uint32_t value = plan_need(pattern);
    return value > 1 ? value : 1;
}

static uint32_t plan_need_max_siblings(AstNode* first) {
    uint32_t best = 0;
    for (AstNode* n = first; n; n = n->next) {
        uint32_t need = plan_need(n);
        if (need > best) best = need;
    }
    return best;
}

typedef struct NeedAcc { uint32_t best; } NeedAcc;

static void plan_need_child(AstNode* child, void* ctx) {
    NeedAcc* acc = (NeedAcc*)ctx;
    uint32_t need = plan_need(child);
    if (need > acc->best) acc->best = need;
}

static uint32_t plan_need(AstNode* node) {
    if (!node) return 0;
    switch (node->node_type) {
    case AST_NODE_IDENT:
    case AST_NODE_LITERAL:
    case AST_NODE_SYS_FUNC:
    case AST_NODE_TYPE:
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_PROC:
    case AST_NODE_CURRENT_ITEM:
    case AST_NODE_CURRENT_INDEX:
    case AST_NODE_LAST_INDEX:
    case AST_NODE_CURRENT_ERROR:
        // Function definitions build their closure through one helper call;
        // their bodies are planned separately, under their own frame.
        return 0;
    case AST_NODE_PRIMARY:
        return plan_need(((AstPrimaryNode*)node)->expr);
    case AST_NODE_OPEN_STAM: {
        // The opened target and alias remain rooted while the body evaluates.
        AstOpenNode* open_node = (AstOpenNode*)node;
        uint32_t target = plan_need(open_node->target);
        uint32_t body = 2 + plan_need(open_node->body);
        return target > body ? target : body;
    }
    case AST_NODE_UNARY:
        // The operand is published before the helper call, so one slot is live
        // at the call itself.
        return 1 + plan_need(((AstUnaryNode*)node)->operand);
    case AST_NODE_BINARY:
    case AST_NODE_PIPE: {
        LambdaAstBinaryNode* b = (LambdaAstBinaryNode*)node;
        uint32_t l = plan_need(b->left);
        // Left is held while right runs, and both are published across the
        // helper call, so the call itself has two slots live.
        // The mapping context owns five additional homes beside the source
        // while its right side runs; nested pipes retain the enclosing homes.
        uint32_t r = 6 + plan_need(b->right);
        // `x is T` for a named constrained T keeps x while T's predicates run
        if (node->node_type == AST_NODE_BINARY && b->op == OPERATOR_IS) {
            uint32_t constrained = plan_constrained_type_need(b->right);
            if (constrained && 1 + constrained > r) r = 1 + constrained;
        }
        // Mapping pipes retain the source, result, item, index, parent, and
        // root occurrence homes while evaluating each right-hand expression.
        uint32_t at_call = 6;
        uint32_t best = l > r ? l : r;
        return best > at_call ? best : at_call;
    }
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM: {
        // owner, key and value are each published to a slot and all three stay
        // live across the *_cow call, which may detach a copy. Budgeting fewer
        // makes those slots alias the rest of the frame and the write corrupts
        // unrelated bindings under collection pressure.
        AstCompoundAssignNode* ca = (AstCompoundAssignNode*)node;
        uint32_t o = plan_need(ca->object);
        uint32_t k = 2 + plan_need_max_siblings(ca->key);
        uint32_t v = 2 + plan_need(ca->value);
        uint32_t at_call = 3;
        uint32_t best = o > k ? o : k;
        if (v > best) best = v;
        AstCowPath path = {};
        if (ast_collect_cow_path(&path, ca->object) && path.count > 0) {
            // The write holds its value and every key through owner lookup.
            uint32_t key_need = plan_need(ca->key);
            for (int i = 0; i < path.count; i++) {
                uint32_t need = plan_need(path.segment[i]);
                if (need > key_need) key_need = need;
            }
            uint32_t nested = 2 + (uint32_t)path.count + (key_need > 1 ? key_need : 1);
            if (nested > best) best = nested;
        }
        return best > at_call ? best : at_call;
    }
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR: {
        LambdaAstFieldNode* f = (LambdaAstFieldNode*)node;
        uint32_t o = plan_need(f->object);
        uint32_t k = 1 + plan_need_max_siblings(f->field);
        uint32_t at_call = 2;
        uint32_t best = o > k ? o : k;
        return best > at_call ? best : at_call;
    }
    case AST_NODE_NAVIGATION_EXPR: {
        // A direct occurrence chain is evaluated once for the navigation
        // result and may be re-evaluated as its parent carrier; reserve both
        // homes in addition to the child expression's normal demand.
        AstNavigationNode* nav = (AstNavigationNode*)node;
        uint32_t child = plan_need(nav->object);
        uint32_t at_call = child + 3;
        return at_call > 3 ? at_call : 3;
    }
    case AST_NODE_CALL_EXPR:
    case AST_NODE_NEW_EXPR: {
        // The ordinary dynamic-call route borrows a bounded argument span
        // from its activation window. Reserve one additional operand for a
        // possible pipe injection; named and special calls retain their
        // existing RootSpan route and harmlessly leave this reservation idle.
        LambdaAstCallNode* c = (LambdaAstCallNode*)node;
        uint32_t fn = plan_need(c->function);
        uint32_t argument_slots = 1;
        for (AstNode* argument = c->argument; argument; argument = argument->next) {
            if (argument_slots == UINT32_MAX) return UINT32_MAX;
            argument_slots++;
        }
        uint32_t argument_need = plan_need_max_siblings(c->argument);
        if (argument_slots > UINT32_MAX - 1 ||
                argument_need > UINT32_MAX - argument_slots - 1) {
            return UINT32_MAX;
        }
        // The callee root remains live while each argument expression runs.
        uint32_t args = 1 + argument_slots + argument_need;
        uint32_t best = fn > args ? fn : args;
        // CW25 place borrow (`f(var m.rows[i])`): eval_call holds the prepared
        // root, the key path and the segment key it is evaluating -- three
        // scratch homes above the callee slot -- while each segment key runs.
        // Budgeting only the flat call shape overflowed the frame on typed
        // hashmap's `int_slot_set(hm.values, …)` ("scratch overflow depth=7
        // cap=7") once T0 admitted this argument shape.
        if (node->node_type == AST_NODE_CALL_EXPR) {
            AstFuncNode* direct = ast_direct_call_function(c);
            TypeFunc* signature = direct && ((AstNode*)direct)->type &&
                    ((AstNode*)direct)->type->type_id == LMD_TYPE_FUNC
                ? (TypeFunc*)((AstNode*)direct)->type : NULL;
            if (signature && ast_type_func_has_var_parameter(signature)) {
                NameEntry* borrowed[LAMBDA_MAX_FUNCTION_ARGS] = {0};
                AstNode* borrow_args[LAMBDA_MAX_FUNCTION_ARGS] = {0};
                if (ast_direct_call_var_parameter_entries(c, signature, borrowed,
                        borrow_args)) {
                    for (int index = 0; index < LAMBDA_MAX_FUNCTION_ARGS; index++) {
                        if (borrowed[index] || !borrow_args[index]) continue;
                        AstCowPath place = {};
                        if (!ast_collect_cow_path(&place, borrow_args[index])) continue;
                        uint32_t keys = 0;
                        for (int seg = 0; seg < place.count; seg++) {
                            uint32_t key = plan_need(place.segment[seg]);
                            if (key > keys) keys = key;
                        }
                        // projected preparation runs while the callee and
                        // frame-owned argument span are still rooted (D6.3).
                        uint32_t borrow = 1 + argument_slots + 3 + keys;
                        if (borrow > best) best = borrow;
                    }
                }
            }
            // D7.6.3: a native `var` place evaluates its keys through the same
            // three scratch homes (interp_eval_place_keys).
            AstNode* sys = ast_unwrap_primary(c->function);
            SysFuncInfo* info = sys && sys->node_type == AST_NODE_SYS_FUNC
                ? ((AstSysFuncNode*)sys)->fn_info : NULL;
            int index = c->pipe_inject ? 1 : 0;
            for (AstNode* arg = info && info->var_mask ? c->argument : NULL; arg;
                    arg = arg->next, index++) {
                AstCowPath place = {};
                if (!sysfunc_arg_is_var(info, index) ||
                        !ast_collect_cow_path(&place, ast_unwrap_primary(arg))) continue;
                uint32_t keys = 0;
                for (int seg = 0; seg < place.count; seg++) {
                    uint32_t key = plan_need(place.segment[seg]);
                    if (key > keys) keys = key;
                }
                uint32_t borrow = 1 + argument_slots + 3 + keys;
                if (borrow > best) best = borrow;
            }
        }
        return best;
    }
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM: {
        // The operand remains rooted while either arm runs. The arms are
        // mutually exclusive, so only the selected arm contributes to the
        // maximum beyond that operand home.
        AstHandlerNode* handler = (AstHandlerNode*)node;
        uint32_t operand = plan_need(handler->operand);
        uint32_t body = 1 + plan_need(handler->body);
        uint32_t filter = handler->filter ? 2 + plan_need(handler->filter) : 0;
        uint32_t best = operand > body ? operand : body;
        if (filter > best) best = filter;
        return best;
    }
    case AST_NODE_IF_EXPR:
    case AST_NODE_CONDITIONAL_EXPR: {
        AstIfNode* i = (AstIfNode*)node;
        uint32_t best = plan_need(i->cond);
        uint32_t t = plan_need(i->then);
        uint32_t e = plan_need(i->otherwise);
        if (t > best) best = t;
        if (e > best) best = e;   // branches do not stack
        return best;
    }
    case AST_NODE_MATCH_EXPR: {
        AstMatchNode* match = (AstMatchNode*)node;
        uint32_t scrutinee = plan_need(match->scrutinee);
        uint32_t arms = plan_need_max_siblings((AstNode*)match->first_arm);
        // eval_match keeps `~`, `~#`, parent, and root live while an arm is
        // tested, so the arm's own shape starts above those four homes.
        uint32_t guarded_arms = 4 + arms;
        return scrutinee > guarded_arms ? scrutinee : guarded_arms;
    }
    case AST_NODE_MATCH_ARM: {
        AstMatchArm* arm = (AstMatchArm*)node;
        uint32_t pattern = plan_match_pattern_need(arm->pattern);
        uint32_t body = plan_need(arm->body);
        return pattern > body ? pattern : body;
    }
    case AST_NODE_CONSTRAINED_TYPE:
        // the node evaluates to its type-list entry; its body is planned as
        // its predicate function's frame, and a test roots that closure
        // (plan_constrained_type_need)
        return 0;
    case AST_NODE_ARRAY:
    case AST_NODE_SEQ:
    case AST_NODE_CONTENT:
        return 1 + plan_need_max_siblings(((AstArrayNode*)node)->item);
    case AST_NODE_LIST: {
        AstListNode* block = (AstListNode*)node;
        uint32_t decls = plan_need_max_siblings(block->declare);
        uint32_t items = 1 + plan_need_max_siblings(block->item);
        return decls > items ? decls : items;
    }
    case AST_NODE_FOR_EXPR: {
        AstForNode* fr = (AstForNode*)node;
        bool has_join = false;
        for (AstNode* item = fr->loop; item; item = item->next) {
            AstLoopNode* loop = (AstLoopNode*)item;
            if (loop->on || loop->join_keys || loop->optional) {
                has_join = true;
                break;
            }
        }
        if (has_join) {
            // Tuple materialization keeps source rows, join keys and prior
            // tuples live while a key/body can recurse. The explicit surplus
            // is a rooting safety margin, never a dynamic frame-growth path.
            uint32_t widest = plan_need_max_siblings(fr->loop);
            uint32_t candidates[] = {
                plan_need_max_siblings(fr->let_clause), plan_need(fr->where),
                plan_need(fr->then), plan_need_max_siblings(fr->order),
                plan_need(fr->limit), plan_need(fr->offset)
            };
            for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
                if (candidates[i] > widest) widest = candidates[i];
            }
            return 14 + widest;
        }
        if (!fr->group) {
            // each recursive Cartesian level retains its own collection home
            // through the body, above the fixed output and ordering-key homes.
            // counting only one source under-sized frames for multi-source loops.
            uint32_t collections = 0;
            for (AstNode* item = fr->loop; item; item = item->next) collections++;
            NeedAcc acc = {0};
            ast_visit_lambda_children(node, plan_need_child, &acc);
            return 2 + collections + acc.best;
        }
        // Group materialization keeps the output/key streams, source, row
        // stream, key stream, and current row alive while row clauses run.
        // Multi-key groups add a tuple and a key-part home. This explicit
        // floor prevents grouped clauses from borrowing an unrelated slot at
        // a GC safepoint.
        uint32_t source = plan_need((AstNode*)fr->loop);
        uint32_t row_clause = plan_need_max_siblings(fr->let_clause);
        uint32_t where = plan_need(fr->where);
        if (where > row_clause) row_clause = where;
        uint32_t group_key = 0;
        int key_count = 0;
        for (AstGroupKey* key = fr->group->keys; key;
                key = (AstGroupKey*)((AstNode*)key)->next) {
            uint32_t need = plan_need(key->expr);
            if (need > group_key) group_key = need;
            key_count++;
        }
        uint32_t collect = 6 + row_clause;
        uint32_t key_collect = (key_count > 1 ? 8 : 7) + group_key;
        if (key_collect > collect) collect = key_collect;
        uint32_t source_collect = 2 + source;
        if (source_collect > collect) collect = source_collect;
        uint32_t post = plan_need(fr->then);
        uint32_t order = plan_need_max_siblings(fr->order);
        if (order > post) post = order;
        post += 4;  // output/key streams, groups stream, current group
        uint32_t final_clause = plan_need(fr->offset);
        uint32_t limit = plan_need(fr->limit);
        if (limit > final_clause) final_clause = limit;
        final_clause += 3;  // output/key streams plus selected stream
        if (post > collect) collect = post;
        return final_clause > collect ? final_clause : collect;
    }
    case AST_NODE_MAP: {
        AstMapNode* map = (AstMapNode*)node;
        if (!map->has_computed_key) return 1 + plan_need_max_siblings(map->item);
        return plan_computed_field_need(map->item);
    }
    case AST_NODE_ELEMENT: {
        AstElementNode* element = (AstElementNode*)node;
        if (!element->has_computed_key) {
            NeedAcc acc = {0};
            ast_visit_lambda_children(node, plan_need_child, &acc);
            return 1 + acc.best;
        }
        uint32_t best = plan_computed_field_need(element->item);
        uint32_t tag_need = element->tag_expr ? 2 + plan_need(element->tag_expr) : 0;
        if (tag_need > best) best = tag_need;
        uint32_t content_need = 1 + plan_need(element->content);
        return content_need > best ? content_need : best;
    }
    case AST_NODE_OBJECT_LITERAL: {
        AstObjectLiteralNode* literal = (AstObjectLiteralNode*)node;
        if (typemap_has_optional_fields((TypeMap*)literal->type)) {
            // object + provided-map homes surround the computed-key builder;
            // defaults additionally keep their key and value while evaluating.
            uint32_t need = 2 + plan_computed_field_need(literal->item);
            FOR_EACH_MAP_FIELD((TypeMap*)literal->type, field) {
                if (!field->default_value) continue;
                uint32_t default_need = 4 + plan_need(field->default_value);
                if (default_need > need) need = default_need;
            }
            uint32_t content_need = 1 + plan_need(literal->content);
            return content_need > need ? content_need : need;
        }
        // eval_object_literal keeps its optional spread home in scope even for
        // an ordinary typed literal, then publishes the fresh object in a
        // second home after all fields have been evaluated. The old one-home
        // floor undercounted a literal nested in a content accumulator and
        // let the fresh object borrow the frame's signal boundary.
        uint32_t need = 2 + plan_need_max_siblings(literal->item);
        if (ast_object_literal_spread_value(literal)) {
            // A typed `*:source` literal keeps the source and a member key
            // alive while object_fill_items performs numeric coercion; the ordinary
            // one-home literal floor omitted those two simultaneous homes.
            uint32_t spread_need = 3 + plan_need_max_siblings(literal->item);
            if (spread_need > need) need = spread_need;
        }
        return need;
    }
    case AST_NODE_VARIABLE_DECLARATOR: {
        LambdaAstDeclaratorNode* declarator = (LambdaAstDeclaratorNode*)node;
        uint32_t need = plan_need(declarator->init);
        if (declarator->entry && declarator->entry->cow_borrow_lowered) {
            // CW34: the read-modify-write bind keeps the root, the read value
            // and up to two intermediate keys in scratch while it re-evaluates
            // the path keys for the spine test (cow_bind_rmw_handle).
            AstCowPath place = {};
            uint32_t keys = 0;
            if (ast_collect_cow_path(&place, declarator->init)) {
                for (int seg = 0; seg + 1 < place.count; seg++) {
                    uint32_t key = plan_need(place.segment[seg]);
                    if (key > keys) keys = key;
                }
            }
            if (4 + keys > need) need = 4 + keys;
        }
        return declarator->declared_type && need < 1 ? 1 : need;
    }
    case AST_NODE_PARAM: {
        AstNamedNode* named = (AstNamedNode*)node;
        uint32_t need = plan_need(named->as);
        // A declared binding roots its source while the checked numeric/array
        // boundary may allocate. Without this floor, `fn f(x: int) { x }`
        // planned no scratch slot even though parameter entry must convert x.
        return named->declared_type && need < 1 ? 1 : need;
    }
    case AST_NODE_KEY_EXPR: {
        AstNamedNode* named = (AstNamedNode*)node;
        int key_need = plan_need(named->key);
        int value_need = plan_need(named->as);
        return key_need > value_need ? key_need : value_need;
    }
    case AST_NODE_NAMED_ARG:
        // The destination is a named slot or the enclosing builder, not scratch.
        return plan_need(((AstNamedNode*)node)->as);
    case AST_NODE_LET_STAM:
    case AST_NODE_PUB_STAM:
    case AST_NODE_VAR_STAM:
    case AST_NODE_TYPE_STAM:
        return plan_need_max_siblings(((AstLetNode*)node)->declare);
    case AST_NODE_ORDER_SPEC:
        // a row's key, plus the tuple and part homes of a multi-key order
        return 3 + plan_need(((AstOrderSpec*)node)->expr);
    default: {
        // Conservative for every kind not yet in the table: assume the node
        // holds one Item of its own across the widest child. Undercounting is
        // the one failure mode that loses a root (R1), so the fallback rounds up.
        NeedAcc acc = {0};
        ast_visit_lambda_children(node, plan_need_child, &acc);
        return 1 + acc.best;
    }
    }
}

static void plan_walk(AstNode* node, void* ctx);
static void plan_finish(PlanCtx* pc);

static void plan_handler(PlanCtx* outer, AstViewNode* view,
        AstEventHandler* handler) {
    if (!outer || !handler || handler->interp_planned) return;

    PlanCtx pc = {};
    pc.script = outer->script;
    pc.plan = &handler->interp_plan;
    pc.storage = BINDING_STORAGE_REGISTER;
    // Body lets and state bindings use the same slots in the view and handler.
    pc.next_slot = outer->next_slot;
    // The event parameter is overlaid by the view activation; its slot is
    // harmless but keeps all handler-scope names consistently addressable.
    plan_assign_scope(&pc, handler->vars);
    plan_walk(handler->body, &pc);

    // View-handler activation publishes the matched model in one additional
    // frame home before evaluating the body (D6.3.3). Include that home in the
    // handler plan or the first callee expression can exhaust the scratch
    // window while the model is still live.
    uint32_t body_need = 1 + plan_need(handler->body);
    for (AstNode* item = view_handler_body_bindings(view); item; item = item->next) {
        if (!is_view_handler_body_binding(item->node_type)) continue;
        uint32_t declaration_need = 1 + plan_need(item);
        if (declaration_need > body_need) body_need = declaration_need;
    }
    if (body_need > pc.max_scratch) pc.max_scratch = body_need;
    plan_finish(&pc);
    if (pc.failed) {
        outer->failed = true;
        return;
    }
    handler->interp_planned = true;
}

static void plan_view(PlanCtx* outer, AstViewNode* view) {
    if (!view || !view->body || view->interp_planned) return;
    PlanCtx pc = {};
    pc.script = outer->script;
    pc.plan = &view->interp_plan;
    pc.storage = BINDING_STORAGE_REGISTER;
    plan_assign_scope(&pc, view->vars);
    if (view->signature && view->signature->return_contract) {
        pc.plan->return_boundary = interp_boundary_plan_create(pc.script->pool,
            view->signature->return_contract);
        plan_destination(pc.script->pool, view->body, view->signature->return_contract);
    }
    for (AstStateEntry* state = view->state; state; state = state->next_state) {
        plan_walk(state->value, &pc);
        // The model occupies a scratch home while a state default evaluates.
        uint32_t state_need = 1 + plan_need(state->value);
        if (state_need > pc.max_scratch) pc.max_scratch = state_need;
    }
    plan_walk(view->body, &pc);
    uint32_t body_need = 1 + plan_need(view->body);
    if (body_need > pc.max_scratch) pc.max_scratch = body_need;
    plan_finish(&pc);
    if (pc.failed) { outer->failed = true; return; }
    for (AstEventHandler* handler = view->handler; handler;
            handler = handler->next_handler) {
        plan_handler(&pc, view, handler);
        if (pc.failed) { outer->failed = true; return; }
    }
    view->interp_planned = true;
}

// Marks self-recursive calls that sit in tail position, so the walker can turn
// them into a loop. Tail position propagates exactly where lowering's
// `in_tail_position` does: the body itself, the last value of a content block,
// both arms of an `if`, and a `return` operand.
static bool plan_tail_call_keeps_var_homes(LambdaAstCallNode* call, AstFuncNode* fn) {
    TypeFunc* signature = lambda_type_func_signature(fn->type);
    if (!ast_type_func_has_var_parameter(signature)) return true;
    NameEntry* entries[LAMBDA_MAX_FUNCTION_ARGS] = {};
    AstNode* arguments[LAMBDA_MAX_FUNCTION_ARGS] = {};
    if (!ast_direct_call_var_parameter_entries(call, signature, entries, arguments)) return false;
    int index = 0;
    for (AstNamedNode* parameter = fn->param; parameter;
            parameter = (AstNamedNode*)parameter->next, index++) {
        TypeParam* type = lambda_type_param(parameter->type);
        // a different binding or place needs its own pending write-back;
        // reusing this frame would publish its leaf into the old home (S9.1.3).
        if (type && type->is_var_param && entries[index] != parameter->entry) return false;
    }
    return true;
}

static void plan_mark_tail_calls(AstNode* node, AstFuncNode* fn) {
    while (node && node->node_type == AST_NODE_PRIMARY &&
            ((AstPrimaryNode*)node)->expr) {
        node = ((AstPrimaryNode*)node)->expr;
    }
    if (!node) return;
    switch (node->node_type) {
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        // A propagating call (`f(...)^`) still has to inspect its result, so it
        // is not a tail position even though it is syntactically last.
        // a colour-guarded call keeps its entry so the check runs (S12.1.4v2)
        if (!call->propagate && !call->fn_colour_guard && is_recursive_call(call, fn) &&
                plan_tail_call_keeps_var_homes(call, fn)) {
            call->interp_self_tail_call = true;
        }
        break;
    }
    case AST_NODE_IF_EXPR:
        plan_mark_tail_calls(((AstIfNode*)node)->then, fn);
        plan_mark_tail_calls(((AstIfNode*)node)->otherwise, fn);
        break;
    case AST_NODE_RETURN_STAM:
        plan_mark_tail_calls(((AstReturnNode*)node)->value, fn);
        break;
    case AST_NODE_BLOCK: {
        // The direct parser wraps a function body in a block of expression
        // statements. Tail position belongs only to that block's final
        // statement; skipping this wrapper leaves direct-parser self recursion
        // on the native interpreter stack instead of the established TCO loop.
        AstNode* last = ((AstBlockNode*)node)->statements;
        while (last && last->next) last = last->next;
        if (last) plan_mark_tail_calls(last, fn);
        break;
    }
    case AST_NODE_EXPR_STMT:
        plan_mark_tail_calls(((AstExprStmtNode*)node)->expression, fn);
        break;
    case AST_NODE_CONTENT:
    case AST_NODE_LIST: {
        // Only the block's value expression is a tail position; declarations
        // and side-effect statements are not, and a multi-value block builds a
        // list, so none of its items are either.
        AstListNode* block = (AstListNode*)node;
        AstNode* last_value = NULL;
        int value_count = 0;
        for (AstNode* item = block->item; item; item = item->next) {
            if (is_declaration_node(item) ||
                    is_side_effect_stam(item->node_type)) {
                // A trailing `return` is a side-effect statement but still
                // carries the function's result.
                if (item->node_type == AST_NODE_RETURN_STAM) {
                    plan_mark_tail_calls(item, fn);
                }
                continue;
            }
            value_count++;
            last_value = item;
        }
        if (value_count == 1) plan_mark_tail_calls(last_value, fn);
        break;
    }
    default:
        break;
    }
}

static void plan_finish(PlanCtx* pc) {
    FnFramePlan* plan = pc->plan;
    if (!plan) return;
    plan->param_count = (uint16_t)pc->param_count;
    uint32_t named = pc->next_slot;
    plan->local_count = (uint16_t)(named - pc->param_count);
    plan->vargs_index = pc->is_variadic ? (uint16_t)named : UINT16_MAX;
    plan->scratch_depth = (uint16_t)pc->max_scratch;
    uint32_t total = named + (pc->is_variadic ? 1 : 0) + 1 /* signal slot */ +
        pc->max_scratch;
    if (total > UINT16_MAX) { pc->failed = true; return; }
    plan->total_slots = (uint16_t)total;
    plan->planned = true;
}

// A procedural block's value is its LAST value expression; every earlier one,
// and every declaration, loop and side-effect statement, runs as a statement.
// Returns that item (NULL when the block has none) and the three counts.
// Record a block's procedural shape once; eval_content read it from the
// items at every evaluation (3% of a loop-heavy T0 profile). Counts that do
// not fit the fields leave the block unscanned, so it keeps the live scan.
static void plan_scan_proc_block(AstListNode* list_node) {
    int values = 0, decls = 0, stams = 0;
    AstNode* last_value = ast_proc_block_last_value(list_node->item, &values, &decls, &stams);
    if (values > UINT16_MAX || decls > UINT16_MAX || stams > UINT16_MAX) return;
    list_node->interp_proc_last_value = last_value;
    list_node->interp_proc_value_count = (uint16_t)values;
    list_node->interp_proc_decl_count = (uint16_t)decls;
    list_node->interp_proc_stam_count = (uint16_t)stams;
    list_node->interp_proc_scanned = true;
}

// D8.3.2: a `for` statement hands off like a `while` when its walk is the
// plain one -- a single source with no join and no stream clause -- so the
// walk's whole hidden state is its snapshot and the next position, which the
// continuation takes as two trailing parameters.
static bool plan_for_statement_can_hand_off(AstForNode* for_node) {
    AstLoopNode* loop = (AstLoopNode*)for_node->loop;
    return for_node->discard_result && loop && !((AstNode*)loop)->next &&
        !loop->on && !loop->join_keys && !loop->optional &&
        !for_node->group && !for_node->order && !for_node->limit && !for_node->offset;
}

// D8.3.2/v18: a `while` or a plain `for` statement that is a direct statement
// of a callable body can hand the running activation to compiled code at its head
// test. There T0's live state is the frame's named slots (plus, for a `for`,
// its walk's snapshot and position), and the statements from the loop to the
// end of the body form a function of them (the continuation). Nested loops
// are not numbered: their back-edges count toward the enclosing handoff loop.
static void plan_mark_handoff_loops(AstFuncNode* fn) {
    // shared homes cannot use the ordinary Item live-in transport.
    if (fn->analysis && fn->analysis->lambda_uses_shared_homes) return;
    bool is_proc = ((AstNode*)fn)->node_type == AST_NODE_PROC;
    AstNode* body = ast_unwrap_primary(fn->body);
    if (!body || (body->node_type != AST_NODE_CONTENT &&
            body->node_type != AST_NODE_LIST)) return;
    uint8_t ordinal = 0;
    for (AstNode* item = ((AstListNode*)body)->item; item; item = item->next) {
        if (ordinal >= INTERP_HANDOFF_LOOP_MAX) break;
        if (item->node_type == AST_NODE_LOOP &&
                ((AstLoopControlNode*)item)->form == LOOP_FORM_WHILE) {
            ((AstLoopControlNode*)item)->interp_handoff_ordinal = ++ordinal;
        } else if (is_proc && item->node_type == AST_NODE_FOR_EXPR &&
                plan_for_statement_can_hand_off((AstForNode*)item)) {
            ((AstForNode*)item)->interp_handoff_ordinal = ++ordinal;
        }
    }
}

// Only the outer join may consume a slot. A nested left join could mutate
// the old value before the remaining suffix has observed it or failed.
static LambdaAstBinaryNode* plan_direct_string_append(AstNode* value,
        NameEntry* entry) {
    AstNode* rhs = ast_unwrap_primary(value);
    if (!rhs || rhs->node_type != AST_NODE_BINARY) return NULL;
    LambdaAstBinaryNode* join = (LambdaAstBinaryNode*)rhs;
    return join->op == OPERATOR_JOIN && mir_is_direct_binding(join->left, entry) &&
        mir_join_rhs_does_not_observe_owner(join->right, entry) ? join : NULL;
}

static void plan_consuming_append(AstNode* value, NameEntry* entry) {
    LambdaAstBinaryNode* join = plan_direct_string_append(value, entry);
    if (!join) return;
    // S9.1.2: only the consuming occurrence borrows. All other local
    // reads seal the buffer before an alias can escape.
    join->interp_string_append = true;
    ((LambdaAstIdentNode*)ast_unwrap_primary(join->left))->interp_string_borrow = true;
}

// A single temporary followed immediately by its only read cannot publish
// a snapshot between construction and transfer. Keep both admissions in T0.
static void plan_immediate_transfer(PlanCtx* pc, AstNode* statement) {
    AstNode* next = statement->next;
    AstNode* decl = ((AstLetNode*)statement)->declare;
    if (!pc->function || !next || !decl || decl->next ||
            decl->node_type != AST_NODE_VARIABLE_DECLARATOR) return;
    LambdaAstDeclaratorNode* local = (LambdaAstDeclaratorNode*)decl;
    if (!local->entry || local->entry->lambda_shared_local || !local->init) return;
    const AstIndex* index = &pc->script->ast_index;
    if (next->node_type == AST_NODE_ASSIGN_STAM && local->declared_type == &TYPE_STRING) {
        AstAssignStamNode* store = (AstAssignStamNode*)next;
        NameEntry* owner = store->target_entry;
        if (owner && owner != local->entry && owner->interp_string_local &&
                mir_is_direct_binding(store->value, local->entry) &&
                ast_sole_declaration_read(index, local, store->value))
            plan_consuming_append(local->init, owner);
    } else if (next->node_type == AST_NODE_RETURN_STAM && !local->declared_type &&
            pc->plan->return_boundary && !pc->plan->return_boundary->uses_binder) {
        AstNode* value = ((AstReturnNode*)next)->value;
        AstNode* init = ast_unwrap_primary(local->init);
        if (init && init->node_type == AST_NODE_MAP && !((AstMapNode*)init)->has_computed_key &&
                mir_is_direct_binding(value, local->entry) &&
                ast_sole_declaration_read(index, local, value)) {
            AstMapNode* literal = (AstMapNode*)init;
            literal->interp_destination = ast_literal_map_destination(
                pc->plan->return_boundary->contract, init);
            lambda_materialize_record_vectors(pc->script, literal);
        }
    }
}

// S9.1.2, D5.4.6: a var string may carry a private buffer down and back
// through the same recursive parameter. Reject all snapshots, captures and
// replacements, including reborrows during evaluation of an append suffix.
static bool plan_private_string_output(const AstIndex* index, AstFuncNode* fn,
        AstNamedNode* param, int position) {
    NameEntry* entry = param->entry;
    TypeParam* type = lambda_type_param(param->type);
    if (!type || !type->is_var_param || type->is_optional || type->default_value ||
            type->contract_type != &TYPE_STRING ||
            !entry->is_var_param || entry->lambda_shared_local || fn->captures ||
            fn->is_async || fn->is_generator || fn->is_shell_pipe_stage || fn->is_loop_continuation ||
            position >= 32 || mir_body_has_nested_function(fn->body)) return false;
    AstNodeId start = ast_index_find(index, fn);
    if (start >= index->count) return false;
    bool appends = false;
    AstNodeId end = ast_index_subtree_end(index, start);
    for (AstNodeId i = start; i < end; ++i) {
        AstNode* node = index->nodes[i];
        if (node->node_type == AST_NODE_ASSIGN_STAM) {
            AstAssignStamNode* store = (AstAssignStamNode*)node;
            if (store->target_entry != entry) continue;
            if (!plan_direct_string_append(store->value, entry)) return false;
            appends = true;
        }
        if (node->node_type != AST_NODE_IDENT || ((AstIdentNode*)node)->entry != entry) continue;
        AstNode* use = node;
        AstNode* parent = mir_index_use_parent(index, &use);
        if (parent == param) continue;
        if (parent && parent->node_type == AST_NODE_ASSIGN_STAM &&
                ((AstAssignStamNode*)parent)->left == use) continue;
        if (parent && parent->node_type == AST_NODE_BINARY && ((AstBinaryNode*)parent)->left == use) {
            AstNode* store = mir_index_use_parent(index, &parent);
            if (ast_is_owned_string_append(store, entry)) continue;
        }
        if (!parent || parent->node_type != AST_NODE_CALL_EXPR) return false;
        LambdaAstCallNode* call = (LambdaAstCallNode*)parent;
        if (ast_direct_call_function(call) != fn || call->pipe_inject) return false;
        NameEntry* entries[LAMBDA_MAX_FUNCTION_ARGS] = {};
        AstNode* arguments[LAMBDA_MAX_FUNCTION_ARGS] = {};
        if (!ast_direct_call_var_parameter_entries(call, lambda_type_func_signature(fn->type),
                entries, arguments) || arguments[position] != node) return false;
    }
    return appends;
}

// Enter a nested function definition: a fresh plan, a fresh slot space.
static void plan_function(PlanCtx* outer, AstFuncNode* fn) {
    if (!fn || !fn->body) return;
    if (!plan_ensure_analysis(outer, fn)) { outer->failed = true; return; }
    if (fn->analysis->frame_plan.planned) return;

    PlanCtx pc = {0};
    pc.script = outer->script;
    pc.plan = &fn->analysis->frame_plan;
    pc.function = fn;
    pc.storage = BINDING_STORAGE_REGISTER;
    TypeFunc* signature = (TypeFunc*)((AstNode*)fn)->type;
    pc.is_variadic = signature && signature->type_id == LMD_TYPE_FUNC &&
        signature->is_variadic;

    // Parameters are the first entries pushed into the function scope, so the
    // scope walk gives them slots 0..n-1 in declaration order. push_name never
    // writes AstNamedNode::entry, so the structural param list is the only
    // authority on how many of those leading slots are parameters.
    plan_assign_scope(&pc, fn->vars);
    int param_index = 0;
    for (AstNamedNode* p = fn->param; p; p = (AstNamedNode*)((AstNode*)p)->next) {
        if (!p->entry || !p->entry->storage_assigned || p->entry->slot != param_index) {
            log_error("frame-plan: parameter %d of '%s' is not at its frame slot",
                param_index, fn->name ? fn->name->chars : "<anon>");
            pc.failed = true;
            break;
        }
        // defaults execute in this activation and may create closures with their own frames.
        plan_walk((AstNode*)p, &pc);
        if (plan_private_string_output(&pc.script->ast_index, fn, p, param_index))
            pc.plan->string_outputs |= 1u << param_index;
        uint32_t parameter_need = plan_need((AstNode*)p);
        if (parameter_need > pc.max_scratch) pc.max_scratch = parameter_need;
        param_index++;
    }
    pc.param_count = (uint32_t)param_index;

    if (signature && signature->has_explicit_return_contract) {
        pc.plan->return_boundary = interp_boundary_plan_create(pc.script->pool,
            signature->return_contract);
        plan_destination(pc.script->pool, fn->body, signature->return_contract);
    }
    plan_walk(fn->body, &pc);
    plan_mark_handoff_loops(fn);
    // should_use_tco is lowering's own eligibility test (named, not a closure,
    // has a tail-recursive call), so both tiers turn the same functions into
    // loops and a deep tail recursion cannot overflow in only one of them (R8).
    if (should_use_tco(fn)) plan_mark_tail_calls(fn->body, fn);
    uint32_t body_need = plan_need(fn->body);
    if (body_need > pc.max_scratch) pc.max_scratch = body_need;
    if (signature && signature->has_explicit_return_contract &&
            pc.max_scratch < 1) {
        // Return-contract admission roots the computed value while the shared
        // checker may allocate. A literal-only body otherwise plans zero
        // scratch slots and the checker would borrow the signal home (S7.7.2).
        pc.max_scratch = 1;
    }
    plan_finish(&pc);
    if (pc.failed) outer->failed = true;

    log_debug("frame-plan: fn '%s' params=%u locals=%u scratch=%u total=%u",
        fn->name ? fn->name->chars : "<anon>",
        (unsigned)pc.plan->param_count, (unsigned)pc.plan->local_count,
        (unsigned)pc.plan->scratch_depth, (unsigned)pc.plan->total_slots);
}

static void plan_walk(AstNode* node, void* ctx) {
    PlanCtx* pc = (PlanCtx*)ctx;
    if (!node || pc->failed) return;
    switch (node->node_type) {
    case AST_NODE_IDENT:
        plan_link_capture_identifier(pc, (LambdaAstIdentNode*)node);
        break;
    case AST_NODE_CALL_EXPR:
    case AST_NODE_NEW_EXPR:
        plan_link_call_shape(pc->script->pool, (LambdaAstCallNode*)node);
        break;
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_PROC:
    case AST_NODE_ARROW_FUNC:
        // A definition's own name binds in the enclosing scope; its body opens
        // a separate activation, so it never consumes enclosing slots.
        plan_function(pc, (AstFuncNode*)node);
        return;
    case AST_NODE_VIEW:
        plan_view(pc, (AstViewNode*)node);
        return;
    case AST_NODE_EVENT_HANDLER:
        // The owning view plans handlers after its body bindings.
        return;
    case AST_NODE_LET_STAM:
    case AST_NODE_VAR_STAM:
        plan_immediate_transfer(pc, node);
        break;
    case AST_NODE_VARIABLE_DECLARATOR: {
        LambdaAstDeclaratorNode* declaration = (LambdaAstDeclaratorNode*)node;
        plan_assign_entry(pc, declaration->entry);
        // A literal starts sealed. An untyped local must still pass both
        // live string guards at each append (S10.6.1v3).
        NameEntry* entry = declaration->entry;
        if (pc->function && entry && entry->is_mutable && !entry->lambda_shared_local &&
                (!declaration->declared_type || declaration->declared_type == &TYPE_STRING) &&
                ast_string_literal_type(declaration->init) &&
                entry->binding_storage == BINDING_STORAGE_REGISTER &&
                !mir_body_has_nested_function(pc->function->body))
            entry->interp_string_local = true;
        declaration->interp_boundary_proven =
            plan_scalar_boundary_proven(declaration->init, declaration->declared_type);
        plan_destination(pc->script->pool, declaration->init, declaration->declared_type);
        break;
    }
    case AST_NODE_MEMBER_EXPR: {
        LambdaAstFieldNode* access = (LambdaAstFieldNode*)node;
        TypeMap* shape = (TypeMap*)lambda_type_nonnull_map_contract(
            access->object ? access->object->type : NULL);
        if (shape && shape->is_trusted_contract && !access->computed && access->field &&
                access->field->node_type == AST_NODE_IDENT) {
            String* name = ((LambdaAstIdentNode*)access->field)->name;
            ShapeEntry* field = name ? typemap_shape_lookup_last(shape, name->chars, (int)name->len) : NULL;
            if (field && field->name && !(field->flags & JSPD_IS_ACCESSOR)) {
                access->interp_field = (InterpFieldPlan*)pool_calloc(pc->script->pool,
                    sizeof(InterpFieldPlan));
                if (access->interp_field) {
                    access->interp_field->shape = shape;
                    access->interp_field->field = field;
                }
            }
        }
        break;
    }
    case AST_NODE_BINARY: {
        LambdaAstBinaryNode* binary = (LambdaAstBinaryNode*)node;
        // An int or u8 operand predicts a compact comparison, even when
        // the other operand's type also admits absence or an error.
        switch (binary->op) {
        case OPERATOR_EQ: case OPERATOR_NE:
        case OPERATOR_LT: case OPERATOR_LE: case OPERATOR_GT: case OPERATOR_GE: {
            LambdaNumericKind left = lambda_numeric_kind_from_type(binary->left ? binary->left->type : NULL);
            LambdaNumericKind right = lambda_numeric_kind_from_type(binary->right ? binary->right->type : NULL);
            binary->interp_int_comparison = left == LAMBDA_NUM_INT || left == LAMBDA_NUM_U8 ||
                right == LAMBDA_NUM_INT || right == LAMBDA_NUM_U8;
            break;
        }
        default:
            break;
        }
        binary->interp_int_arithmetic =
            (binary->op == OPERATOR_ADD || binary->op == OPERATOR_SUB ||
             binary->op == OPERATOR_MUL) &&
            binary->left && binary->left->type && binary->left->type->type_id == LMD_TYPE_INT &&
            binary->right && binary->right->type && binary->right->type->type_id == LMD_TYPE_INT;
        break;
    }
    case AST_NODE_ASSIGN_STAM: {
        AstAssignStamNode* assignment = (AstAssignStamNode*)node;
        NameEntry* entry = assignment->target_entry;
        bool output = entry && entry->is_var_param && (uint32_t)entry->slot < 32 &&
            (pc->plan->string_outputs & (1u << entry->slot));
        if (entry && (output || entry->interp_string_local))
            plan_consuming_append(assignment->value, entry);
        assignment->interp_boundary_proven = plan_scalar_boundary_proven(assignment->value,
            assignment->target_entry ? assignment->target_entry->declared_type : NULL);
        plan_destination(pc->script->pool, assignment->value, assignment->target_entry
            ? assignment->target_entry->declared_type : NULL);
        break;
    }
    case AST_NODE_RETURN_STAM:
        plan_destination(pc->script->pool, ((AstReturnNode*)node)->value, pc->plan->return_boundary
            ? pc->plan->return_boundary->contract : NULL);
        break;
    case AST_NODE_INDEX_ASSIGN_STAM:
    case AST_NODE_MEMBER_ASSIGN_STAM:
        plan_place(pc, (AstCompoundAssignNode*)node);
        break;
    case AST_NODE_PARAM:
    case AST_NODE_KEY_EXPR:
        plan_assign_entry(pc, ((AstNamedNode*)node)->entry);
        break;
    case AST_NODE_LIST:
    case AST_NODE_CONTENT:
        plan_assign_scope(pc, ((AstListNode*)node)->vars);
        plan_scan_proc_block((AstListNode*)node);
        break;
    case AST_NODE_FOR_EXPR:
        plan_assign_scope(pc, ((AstForNode*)node)->vars);
        break;
    case AST_NODE_GROUP_CLAUSE:
        // `into` and the key names are registered in a deliberately detached
        // post-group scope, so the owning for scope walk above misses them.
        plan_assign_entry(pc, ((AstGroupClause*)node)->entry);
        for (AstGroupKey* key = ((AstGroupClause*)node)->keys; key;
                key = (AstGroupKey*)((AstNode*)key)->next) {
            plan_assign_entry(pc, key->entry);
        }
        break;
    case AST_NODE_LOOP:
        plan_assign_scope(pc, ((AstWhileNode*)node)->vars);
        break;
    case AST_NODE_BLOCK:
        plan_assign_scope(pc, ((AstBlockNode*)node)->vars);
        break;
    default:
        break;
    }
    ast_visit_lambda_children(node, plan_walk, ctx);
}

bool interp_plan_script(Script* script) {
    if (!script || !script->ast_root) return false;
    if (script->interp_planned) return true;

    AstScript* root = (AstScript*)script->ast_root;
    // T0 bypasses MIR's module prepass, so register named patterns here before
    // any identifier can materialize its TypePattern through the type list.
    if (!compile_script_pattern_definitions(script->pool, script->type_list, root->child)) {
        log_error("frame-plan: pattern prepass failed for '%s'", script->reference);
        return false;
    }
    PlanCtx pc = {0};
    pc.script = script;
    pc.plan = &script->interp_plan;
    // Module-level bindings live in the per-context module slab, not in a
    // per-activation window: they outlive the top-level frame (D9.3.1/AI6).
    pc.storage = BINDING_STORAGE_MODULE;
    plan_assign_scope(&pc, root->global_vars);

    for (AstNode* item = root->child; item; item = item->next) plan_walk(item, &pc);
    uint32_t body_need = 0;
    for (AstNode* item = root->child; item; item = item->next) {
        uint32_t need = plan_need(item);
        if (need > body_need) body_need = need;
    }
    // The top-level content list itself accumulates through one rooted builder.
    if (body_need + 1 > pc.max_scratch) pc.max_scratch = body_need + 1;

    uint32_t module_slots = pc.next_slot;
    plan_finish(&pc);
    if (pc.failed) {
        log_error("frame-plan: slot budget exceeded for '%s'", script->reference);
        return false;
    }
    // Module bindings are slab-resident, so the top-level frame window holds
    // only its signal slot plus scratch.
    script->interp_slab_count = module_slots;
    script->interp_plan.param_count = 0;
    script->interp_plan.local_count = 0;
    script->interp_plan.vargs_index = UINT16_MAX;
    script->interp_plan.total_slots = (uint16_t)(1 + pc.max_scratch);
    script->interp_planned = true;

    log_info("frame-plan: script '%s' module_slots=%u scratch=%u total=%u",
        script->reference ? script->reference : "<none>",
        (unsigned)module_slots, (unsigned)pc.max_scratch,
        (unsigned)script->interp_plan.total_slots);
    return true;
}

bool interp_plan_repl_fragment(Script* script, AstNode* fragment) {
    if (!script || !script->ast_root || !fragment || !script->interp_planned) {
        return false;
    }
    AstScript* root = (AstScript*)script->ast_root;
    // A REPL cell may introduce a new named pattern after the module plan was
    // sealed; keep its runtime TypePattern registration module-local as well.
    if (!compile_script_pattern_definitions(script->pool, script->type_list, fragment)) {
        log_error("frame-plan: REPL pattern prepass failed");
        return false;
    }
    PlanCtx pc = {};
    pc.script = script;
    pc.plan = &script->interp_plan;
    pc.storage = BINDING_STORAGE_MODULE;
    // Earlier cells hold persistent closures and values in these slots. Start
    // after them so appending a REPL cell cannot renumber a live binding.
    pc.next_slot = script->interp_slab_count;
    pc.max_scratch = script->interp_plan.scratch_depth;
    plan_assign_scope(&pc, root->global_vars);
    for (AstNode* item = fragment; item; item = item->next) plan_walk(item, &pc);
    uint32_t need = plan_need(fragment);
    if (need + 1 > pc.max_scratch) pc.max_scratch = need + 1;
    if (pc.failed || pc.next_slot > UINT16_MAX || pc.max_scratch > UINT16_MAX - 1) {
        log_error("frame-plan: REPL fragment exceeds module/frame slot budget");
        return false;
    }
    script->interp_slab_count = pc.next_slot;
    if (pc.max_scratch > script->interp_plan.scratch_depth) {
        script->interp_plan.scratch_depth = (uint16_t)pc.max_scratch;
        script->interp_plan.total_slots = (uint16_t)(1 + pc.max_scratch);
    }
    log_debug("frame-plan: REPL fragment module_slots=%u scratch=%u",
        (unsigned)script->interp_slab_count,
        (unsigned)script->interp_plan.scratch_depth);
    return true;
}

// ---------------------------------------------------------------------------
// P2 satellite eligibility
// ---------------------------------------------------------------------------

// Satellites reuse T0's planned module slab. The bounded path admits only
// reads and stable imports; captures, nested definitions, generators, and
// replacement writes remain on T0 (D8.3.1 §5.2-§5.3).
bool interp_satellite_import_binding(const Script* importer,
        const NameEntry* entry, Script** out_owner, int* out_slot) {
    if (out_owner) *out_owner = NULL;
    if (out_slot) *out_slot = -1;
    if (!entry || !entry->import || entry->import->is_cross_lang) return false;
    Script* owner = entry && entry->import && !entry->import->is_cross_lang
        ? lambda_ast_overlay_import_script(importer, entry->import) : NULL;
    if (!owner && entry) owner = entry->import_owner;
    bool storage_assigned = entry->storage_assigned;
    BindingStorage storage = entry->binding_storage;
    int slot = entry->slot;
    // Function-local imported names do not receive their own module-slab
    // entry. Derive their exported slot for this lowering only; cache templates
    // must not retain a prior execution's resolution in NameEntry (D8.5.1).
    if ((!storage_assigned || storage != BINDING_STORAGE_MODULE || slot < 0) &&
            owner && entry->node) {
        AstScript* owner_root = (AstScript*)owner->ast_root;
        for (NameEntry* exported = owner_root && owner_root->global_vars
                ? owner_root->global_vars->first : NULL;
                exported; exported = exported->next) {
            if (exported->node != entry->node || !exported->storage_assigned ||
                    exported->binding_storage != BINDING_STORAGE_MODULE ||
                    exported->slot < 0) continue;
            storage_assigned = true;
            storage = exported->binding_storage;
            slot = exported->slot;
            break;
        }
    }
    if (!owner || !storage_assigned || storage != BINDING_STORAGE_MODULE || slot < 0) {
        return false;
    }
    if (out_owner) *out_owner = owner;
    if (out_slot) *out_slot = slot;
    return true;
}

bool interp_satellite_import_supported(const Script* importer,
        const NameEntry* entry) {
    Script* owner = NULL;
    if (!interp_satellite_import_binding(importer, entry, &owner, NULL)) return false;
    // The target module must already be a planned T0 module; the satellite
    // embeds this stable module id and slot rather than asking MIR to link a
    // missing generated import symbol.
    bool supported = owner->interp_supported && owner->interp_planned;
    return supported;
}

// T21-3b (D8.3.3): an untyped `var` parameter crosses a tier boundary
// through the CW33 home-transport cells (Context::mir_var_homes) -- the
// satellite prologue and epilogue implement the generated side, and T0
// sets/consumes the same cells around its calls. D8.3.3 admitted TYPED
// `var` parameters (`var x: float[]`, `var p: Rec`) with a pin on bodies
// that REBIND one, because the generated entry then had no home for such a
// position. D8.3.3: every publishable `var` position now consumes its
// home in the generated prologue and publishes its final boxed value in the
// epilogue (the `_b` wrapper forwards T0's cell to the raw body), so a
// rebind reaches the T0 caller exactly as an untyped one does and the pin
// is gone (fixture `interp_typed_var_rebind.ls`, `cow_var_typed_rebind.ls`).

// T27-6: a `match` needs no T0-owned pattern image when every arm pattern
// is a type name, a scalar literal, or a union of those -- MIR lowers them as
// `fn_is`/`fn_eq` against loads from the image's own type list and const
// pool, exactly as it lowers `x is T` and `x == lit`. Named string/symbol
// patterns, ranges, and constrained `that` arms stay in T0 (D8.3.3).
static bool interp_satellite_match_pattern_supported(AstNode* pattern) {
    while (pattern && pattern->node_type == AST_NODE_PRIMARY &&
            ((AstPrimaryNode*)pattern)->expr) {
        pattern = ((AstPrimaryNode*)pattern)->expr;
    }
    if (!pattern) return false;
    switch (pattern->node_type) {
    case AST_NODE_PRIMARY:  // a primary without an inner expression is a literal
    case AST_NODE_TYPE:
    case AST_NODE_LITERAL:
        return true;
    case AST_NODE_BINARY_TYPE: {
        LambdaAstBinaryNode* bi = (LambdaAstBinaryNode*)pattern;
        return bi->op == OPERATOR_UNION &&
            interp_satellite_match_pattern_supported(bi->left) &&
            interp_satellite_match_pattern_supported(bi->right);
    }
    default:
        return false;
    }
}

static bool interp_satellite_match_supported(AstMatchNode* match) {
    for (AstNode* arm = (AstNode*)match->first_arm; arm; arm = arm->next) {
        AstMatchArm* match_arm = (AstMatchArm*)arm;
        // the default arm has no pattern to lower
        if (match_arm->pattern &&
                !interp_satellite_match_pattern_supported(match_arm->pattern)) {
            return false;
        }
    }
    return true;
}

static void interp_scan_satellite_node_kind(AstNode* node, SatelliteScanCtx* sc);

static void interp_scan_satellite_node(AstNode* node, void* opaque) {
    SatelliteScanCtx* sc = (SatelliteScanCtx*)opaque;
    if (!node || !sc->ok) return;
    interp_scan_satellite_node_kind(node, sc);
    // children refuse first, so the first recorded kind is the innermost one
    if (!sc->ok && sc->reject == AST_NODE_NULL) sc->reject = node->node_type;
}

static void interp_scan_satellite_node_kind(AstNode* node, SatelliteScanCtx* sc) {
    switch (node->node_type) {
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_PROC:
    case AST_NODE_ARROW_FUNC:
        // Nested definitions need an explicit cross-satellite closure contract.
        sc->ok = false;
        return;
    case AST_NODE_OBJECT_TYPE:
    case AST_NODE_VIEW:
        sc->ok = false;
        return;
    // T21-3 / D8.3.3: local `var` declarations, rebinding assignments and
    // (T21-3b) indexed/member stores are all owned by the promoted activation:
    // a store through a local or a value parameter replaces a MIR register
    // the satellite roots itself, a store through a module binding goes to
    // the shared slab, and a store through an untyped `var` parameter is
    // published to the caller's home by the CW33 epilogue. Refusing them had
    // pinned nearly every procedural body to T0.
    case AST_NODE_MATCH_EXPR:
        // Pattern arms that carry compiled regex/type-list state are owned by
        // the T0 module activation; a satellite has no equivalent pattern
        // image, so those keep the whole match expression in T0 (D6.2). Type
        // and literal arms have no such state (T27-6).
        if (!interp_satellite_match_supported((AstMatchNode*)node)) {
            sc->ok = false;
            return;
        }
        break;
    case AST_NODE_BINARY:
        // `is` on a constrained type calls its predicate function (S11.4.11),
        // which a satellite image does not carry, as a constrained arm above
        if (((LambdaAstBinaryNode*)node)->op == OPERATOR_IS &&
                ast_constrained_type(((LambdaAstBinaryNode*)node)->right)) {
            sc->ok = false;
            return;
        }
        break;
    case AST_NODE_HANDLER_EXPR:
    case AST_NODE_HANDLER_STAM:
        // Typed error handlers call the same predicate as `is` (S11.4.11).
        if (ast_constrained_type(((AstHandlerNode*)node)->filter)) {
            sc->ok = false;
            return;
        }
        break;
    case AST_NODE_CALL_EXPR: {
        LambdaAstCallNode* call = (LambdaAstCallNode*)node;
        AstNode* callee = ast_unwrap_primary(call->function);
        AstFuncNode* direct = ast_direct_call_function(call);
        if (callee && callee->node_type != AST_NODE_SYS_FUNC && !direct) {
            // A satellite cannot prove the target ABI for an indirect Lambda
            // call. An `any` callee may resolve to a `var` procedure after
            // promotion, and the boxed dispatcher has no caller-root
            // write-back channel to defer that edge to (D4.3.1 / D6.2).
            //
            // Deliberately broader than "local dynamic binding". A named
            // `fn`/`pn` callee never reaches this point at all -- for those
            // ast_direct_call_function resolves the target and `direct` is
            // non-NULL -- so restricting the reject to non-function local
            // bindings would leave imported indirect callees and computed or
            // member callees admitted on an ABI nothing can prove.
            sc->ok = false;
            return;
        }
        break;
    }
    case AST_NODE_IDENT: {
        LambdaAstIdentNode* ident = (LambdaAstIdentNode*)node;
        NameEntry* entry = ident->entry;
        if (!entry) break;
        if (entry->node && entry->node->node_type == AST_NODE_KEY_EXPR) {
            // Object-method field identifiers resolve through the receiver's
            // shape, not a stable scalar/module slot. The satellite native
            // lane cannot reconstruct that receiver field contract (D2.2.2,
            // D6.2), so keep the method in T0.
            sc->ok = false;
            return;
        }
        bool hosted_js = lambda_import_is_js(entry->import);
        if (entry->import && !hosted_js &&
                !interp_satellite_import_supported(sc->script, entry)) {
            sc->ok = false;
        }
        break;
    }
    default:
        break;
    }
    if (sc->ok) ast_visit_lambda_children(node, interp_scan_satellite_node, sc);
}

bool interp_satellite_supported(const Script* script, const AstFuncNode* fn) {
    return interp_satellite_refusal(script, fn) == NULL;
}

const char* interp_satellite_refusal(const Script* script, const AstFuncNode* fn) {
    if (!fn || !fn->analysis || !fn->body) return "no-analysis";
    if (fn->analysis->lambda_uses_shared_homes) return "shared-capture-homes";
    if (fn->captures) return "captures";
    if (fn->is_generator) return "generator";
    if (fn->is_async) return "async";
    TypeFunc* signature = (TypeFunc*)((AstNode*)fn)->type;
    for (TypeParam* param = signature ? signature->param : NULL;
            param; param = param->next) {
        Type* contract = param->contract_type ? param->contract_type :
            (Type*)param;
        TypeId tid = contract ? contract->type_id : LMD_TYPE_ANY;
        // D8.3.3: aggregate and structured VALUE parameters (`float[]`,
        // `Rec`, `map`) are admitted. The v5 pin argued the satellite's raw
        // carrier specialization could mis-decode them, but a satellite is
        // entered through its boxed `_b` wrapper, which admits each argument
        // under the declared contract exactly as the eager module compiler's
        // wrapper does before the raw entry sees it (D2.2.2, D4.2.1); the
        // pin kept nbody2, pnpoly2, gcbench2, deriv2, ray2 and array1 in T0
        // at 9-110x their JIT time. A typed `var` parameter stays pinned
        // above (no CW33 home under the raw-lane ABI).
        (void)contract; (void)tid;
    }
    // Keep the satellite admission gate aligned with the complete T0
    // capability scanner. The old satellite-only walk checked nested
    // definitions and imports but skipped system ABI, COW, index-shape, and
    // call-signature guards; complex promoted bodies then ran a MIR subset
    // that silently dropped layout/PDF/editor state (D8.3.1).
    ScanCtx full_scan = {true, AST_NODE_NULL};
    interp_scan_visit(fn->body, &full_scan);
    if (!full_scan.ok) return interp_node_kind_name(full_scan.reject);
    // cached import nodes may retain retired prebuild-worker Scripts; resolve
    // eligibility through this execution's import overlay (D8.3.5).
    SatelliteScanCtx sc = {script, true, AST_NODE_NULL};
    interp_scan_satellite_node((AstNode*)fn->body, &sc);
    return sc.ok ? NULL : interp_node_kind_name(sc.reject);
}
