// AST admission, parameter proofs and promotion to MVP.
#include "js_interp_internal.hpp"
#include "js_source_module.hpp"
#include "js_execution_internal.hpp"
#include <limits.h>
#include <assert.h>
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "js_builtin_catalog.hpp"
#include "js_exec_profile.h"
#include "../runtime/heap_api.h"
#include "../runtime/module_registry.h"
#include "../runtime/side_stack.h"
#include "lib/alloca.h"
#include "lib/log.h"
#include "lib/mempool.h"
#include "lib/memtrack.h"

static bool js_interp_operator_supported(Operator op) {
    switch (op) {
    case OPERATOR_ADD: case OPERATOR_SUB: case OPERATOR_MUL: case OPERATOR_DIV:
    case OPERATOR_MOD: case OPERATOR_POW: case OPERATOR_JS_EXP:
    case OPERATOR_EQ: case OPERATOR_NE: case OPERATOR_JS_STRICT_EQ:
    case OPERATOR_JS_STRICT_NE: case OPERATOR_LT: case OPERATOR_LE:
    case OPERATOR_GT: case OPERATOR_GE: case OPERATOR_AND: case OPERATOR_OR:
    case OPERATOR_IN: case OPERATOR_JS_INSTANCEOF: case OPERATOR_JS_NULLISH_COALESCE:
    case OPERATOR_JS_BIT_AND: case OPERATOR_JS_BIT_OR: case OPERATOR_JS_BIT_XOR:
    case OPERATOR_JS_LSHIFT: case OPERATOR_JS_RSHIFT: case OPERATOR_JS_URSHIFT:
    case OPERATOR_NOT: case OPERATOR_POS: case OPERATOR_NEG: case OPERATOR_JS_BIT_NOT:
    case OPERATOR_JS_TYPEOF: case OPERATOR_JS_VOID: case OPERATOR_JS_INCREMENT:
    case OPERATOR_JS_DECREMENT: case OPERATOR_JS_DELETE:
    case OPERATOR_ASSIGN: case OPERATOR_JS_ADD_ASSIGN:
    case OPERATOR_JS_SUB_ASSIGN: case OPERATOR_JS_MUL_ASSIGN: case OPERATOR_JS_DIV_ASSIGN:
    case OPERATOR_JS_MOD_ASSIGN: case OPERATOR_JS_EXP_ASSIGN: case OPERATOR_JS_BIT_AND_ASSIGN:
    case OPERATOR_JS_BIT_OR_ASSIGN: case OPERATOR_JS_BIT_XOR_ASSIGN:
    case OPERATOR_JS_LSHIFT_ASSIGN: case OPERATOR_JS_RSHIFT_ASSIGN:
    case OPERATOR_JS_URSHIFT_ASSIGN:
    case OPERATOR_JS_AND_ASSIGN: case OPERATOR_JS_OR_ASSIGN:
    case OPERATOR_JS_NULLISH_ASSIGN:
        return true;
    default:
        return false;
    }
}

struct JsInterpPatternSupportState {
    bool supported;
    bool has_child;
};

static void js_interp_check_child(JsAstNode* child, void* opaque);

bool js_interp_identifier_is(JsAstNode* node, const char* name) {
    if (!node || node->node_type != AST_NODE_IDENT) return false;
    return js_interp_name_equals(((JsIdentifierNode*)node)->name, name);
}

static bool js_interp_pattern_supported(JsAstNode* pattern);

static void js_interp_pattern_supported_child(JsAstNode* child,
        void* opaque) {
    JsInterpPatternSupportState* state = (JsInterpPatternSupportState*)opaque;
    if (!state || child->node_type == AST_NODE_NULL) return;
    state->has_child = true;
    state->supported = state->supported && js_interp_pattern_supported(child);
}

static bool js_interp_pattern_supported(JsAstNode* pattern) {
    if (!pattern) return false;
    switch (pattern->node_type) {
    case AST_NODE_IDENT:
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
        return true;
    case AST_NODE_ASSIGN_PATTERN:
    case AST_NODE_REST_ELEMENT:
    case AST_NODE_REST_PROPERTY:
    case AST_NODE_SPREAD:
    case AST_NODE_PROPERTY: {
        JsInterpPatternSupportState state = {true, false};
        js_ast_visit_binding_pattern_children(pattern,
            js_interp_pattern_supported_child, &state);
        return state.supported && state.has_child;
    }
    case AST_NODE_ARRAY_PATTERN:
    case AST_NODE_MAP_PATTERN: {
        JsInterpPatternSupportState state = {true, false};
        js_ast_visit_binding_pattern_children(pattern,
            js_interp_pattern_supported_child, &state);
        return state.supported;
    }
    default:
        return false;
    }
}

static bool js_interp_function_params_supported(JsFunctionNode* function) {
    for (JsAstNode* param = function ? (JsAstNode*)function->params : NULL;
            param; param = (JsAstNode*)param->next) {
        if (!js_interp_pattern_supported(param)) return false;
    }
    return true;
}

static bool js_interp_iteration_head_supported(JsAstNode* left) {
    if (!left) return false;
    if (js_interp_pattern_supported(left) || left->node_type == AST_NODE_IDENT ||
            left->node_type == AST_NODE_MEMBER_EXPR ||
            left->node_type == AST_NODE_INDEX_EXPR ||
            left->node_type == AST_NODE_CALL_EXPR) return true;
    if (left->node_type != AST_NODE_VAR_STAM) return false;
    JsVariableDeclarationNode* declaration = (JsVariableDeclarationNode*)left;
    JsVariableDeclaratorNode* declarator = declaration->declarations &&
            declaration->declarations->node_type == AST_NODE_VARIABLE_DECLARATOR
        ? (JsVariableDeclaratorNode*)declaration->declarations : NULL;
    return declarator && !declarator->next && declarator->id &&
        js_interp_pattern_supported((JsAstNode*)declarator->id);
}

bool js_interp_node_is_supported(JsAstNode* node) {
    if (!node) return false;
    bool supported = true;
    switch (node->node_type) {
    case AST_SCRIPT: case AST_NODE_BLOCK: case AST_NODE_EXPR_STMT:
    case AST_NODE_VAR_STAM:
    case AST_NODE_LITERAL: case AST_NODE_NULL:
    case AST_NODE_NEW_EXPR:
    case AST_NODE_ARRAY: case AST_NODE_MAP:
    case AST_NODE_CONDITIONAL_EXPR: case AST_NODE_SEQ:
    case AST_NODE_IF_EXPR: case AST_NODE_LOOP:
    case AST_NODE_RETURN_STAM: case AST_NODE_RAISE_STAM:
    case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM: case AST_NODE_TRY_STAM:
    case AST_NODE_IMPORT: case AST_NODE_EXPORT:
    case AST_NODE_IMPORT_SPECIFIER: case AST_NODE_EXPORT_SPECIFIER:
    case AST_NODE_MATCH_EXPR: case AST_NODE_MATCH_ARM:
    case JS_AST_NODE_TEMPLATE_LITERAL: case JS_AST_NODE_TEMPLATE_ELEMENT:
    case AST_NODE_SPREAD:
    case JS_AST_NODE_REGEX:
    case AST_NODE_ARRAY_PATTERN: case AST_NODE_MAP_PATTERN:
    case AST_NODE_ASSIGN_PATTERN: case AST_NODE_REST_ELEMENT:
    case AST_NODE_REST_PROPERTY:
    case AST_NODE_AWAIT:
    case AST_NODE_YIELD:
        break;
    case AST_NODE_CLASS:
    case AST_NODE_CLASS_EXPR:
        break;
    case AST_NODE_METHOD: {
        JsMethodDefinitionNode* method = (JsMethodDefinitionNode*)node;
        if ((method->kind == JsMethodDefinitionNode::JS_METHOD_CONSTRUCTOR &&
                 method->static_method)) supported = false;
        break;
    }
    case AST_NODE_FIELD: {
        break;
    }
    case JS_AST_NODE_STATIC_BLOCK:
    case JS_AST_NODE_LABELED_STATEMENT:
    case JS_AST_NODE_WITH_STATEMENT:
    case JS_AST_NODE_TAGGED_TEMPLATE:
        break;
    case AST_NODE_FOR_OF_STAM:
    case AST_NODE_FOR_IN_STAM: {
        JsForOfNode* loop = (JsForOfNode*)node;
        // This preflight runs while creating nested functions.  `for await`
        // may be syntactically valid in an uninvoked async body even though
        // iteration itself is deferred until that function resumes.
        if (!js_interp_iteration_head_supported((JsAstNode*)loop->left)) {
            supported = false;
        }
        break;
    }
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_ARROW_FUNC: {
        JsFunctionNode* function = (JsFunctionNode*)node;
        if (!js_interp_function_params_supported(function)) supported = false;
        break;
    }
    case AST_NODE_IDENT:
        // `arguments`, `super`, and `import.meta` are activation/module
        // bindings carried by the shared runtime kernels.
        break;
    case AST_NODE_VARIABLE_DECLARATOR:
        if (!((JsVariableDeclaratorNode*)node)->id ||
                !js_interp_pattern_supported((JsAstNode*)((JsVariableDeclaratorNode*)node)->id)) {
            supported = false;
        }
        break;
    case AST_NODE_CALL_EXPR:
        break;
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
        break;
    case AST_NODE_PROPERTY: {
        break;
    }
    case AST_NODE_CATCH_CLAUSE: {
        JsCatchNode* handler = (JsCatchNode*)node;
        if (handler->param && !js_interp_pattern_supported((JsAstNode*)handler->param)) {
            supported = false;
        }
        break;
    }
    case AST_NODE_UNARY:
        if (!js_interp_operator_supported(((JsUnaryNode*)node)->op)) supported = false;
        break;
    case AST_NODE_BINARY:
        if (!js_interp_operator_supported(((JsBinaryNode*)node)->op)) supported = false;
        break;
    case AST_NODE_ASSIGN:
        if (!js_interp_operator_supported(((JsAssignmentNode*)node)->op)) supported = false;
        break;
    default:
        supported = false;
        break;
    }
    return supported;
}

static void js_interp_check_node(JsAstNode* node, bool* supported) {
    if (!node || !supported || !*supported) return;
    *supported = js_interp_node_is_supported(node);
    if (*supported) js_ast_visit_children(node, js_interp_check_child, supported);
}

static void js_interp_check_child(JsAstNode* child, void* opaque) {
    js_interp_check_node(child, (bool*)opaque);
}

static AstIndexProfileSupport js_interp_profile_support_node(
        const AstIndex* index, AstNodeId node_id, void* context) {
    (void)context;
    return index && node_id < index->count &&
            js_interp_node_is_supported((JsAstNode*)index->nodes[node_id])
        ? AST_INDEX_PROFILE_ACCEPT : AST_INDEX_PROFILE_REJECT;
}

bool js_interp_script_is_supported(JsScript* script) {
    if (!script || !script->ast_root) return false;
    AstIndex* index = &script->ast_index;
    if (index->graph_published) {
        return ast_index_scan_profile_support(index,
            js_interp_profile_support_node, NULL);
    }
    bool supported = true;
    js_interp_check_node((JsAstNode*)script->ast_root, &supported);
    return supported;
}

struct JsParameterLeafScan {
    NameScope* parameters;
    int parameter_count;
    bool numeric_only;
    bool supported;
    JsScript* predicate_script = NULL;
    NameEntry* recursive_binding = NULL;
    int recursive_calls = 0;
};

static void js_interp_check_parameter_leaf(JsAstNode* node, void* opaque) {
    JsParameterLeafScan* scan = (JsParameterLeafScan*)opaque;
    if (!node || !scan->supported) return;
    switch (node->node_type) {
    case AST_NODE_IDENT: {
        NameEntry* entry = ((JsIdentifierNode*)node)->entry;
        scan->supported = !scan->numeric_only && (!entry || entry->scope != scan->parameters);
        if (entry && entry->scope == scan->parameters)
            scan->supported = entry->is_parameter && entry->slot >= 0 &&
                entry->slot < scan->parameter_count;
        break;
    }
    case AST_NODE_LITERAL: {
        JsLiteralNode* literal = (JsLiteralNode*)node;
        scan->supported = !scan->numeric_only ||
            (literal->literal_type == AST_LITERAL_NUMBER && !literal->bigint_str) ||
            (!scan->recursive_binding && literal->literal_type == AST_LITERAL_BOOLEAN);
        break;
    }
    case AST_NODE_BINARY:
        if (!scan->numeric_only) break;
        if (scan->recursive_binding) {
            Operator op = ((JsBinaryNode*)node)->op;
            scan->supported = op == OPERATOR_ADD || op == OPERATOR_SUB ||
                op == OPERATOR_MUL || op == OPERATOR_DIV;
            break;
        }
        scan->supported = js_interp_is_numeric_comparison(((JsBinaryNode*)node)->op) ||
            ((JsBinaryNode*)node)->op == OPERATOR_AND || ((JsBinaryNode*)node)->op == OPERATOR_OR;
        break;
    case AST_NODE_UNARY: {
        Operator op = ((JsUnaryNode*)node)->op;
        if (scan->recursive_binding) {
            scan->supported = op == OPERATOR_POS || op == OPERATOR_NEG;
            break;
        }
        scan->supported = scan->numeric_only ? op == OPERATOR_NOT :
            op != OPERATOR_JS_INCREMENT && op != OPERATOR_JS_DECREMENT &&
            op != OPERATOR_JS_DELETE;
        break;
    }
    case AST_NODE_CONDITIONAL_EXPR:
        if (scan->recursive_binding) {
            // Only the condition can produce a Boolean. Every return and
            // recursive argument must stay in the Number domain.
            auto* branch = (JsConditionalNode*)node;
            auto* test = (JsBinaryNode*)branch->test;
            if (!test || test->node_type != AST_NODE_BINARY || !js_interp_is_numeric_comparison(test->op)) {
                scan->supported = false;
                return;
            }
            js_ast_visit_children((JsAstNode*)test, js_interp_check_parameter_leaf, scan);
            js_interp_check_parameter_leaf(branch->consequent, scan);
            js_interp_check_parameter_leaf(branch->alternate, scan);
            return;
        }
        break;
    case AST_NODE_CALL_EXPR: {
        if (!scan->numeric_only) break;
        JsCallNode* call = (JsCallNode*)node;
        JsIdentifierNode* callee = call->function && call->function->node_type == AST_NODE_IDENT
            ? (JsIdentifierNode*)call->function : NULL;
        NameEntry* entry = callee ? callee->entry : NULL;
        // the declaration proves admission, never the value: invocation reads
        // the original module's live slot and uses the ordinary call kernel.
        scan->supported = !call->optional && scan->predicate_script && entry && !entry->import &&
            entry->scope == scan->predicate_script->global_scope && entry->node &&
            entry->node->node_type == AST_NODE_FUNC;
        if (scan->recursive_binding) {
            scan->supported = scan->supported && entry == scan->recursive_binding &&
                ast_linked_node_count(call->argument) == scan->parameter_count;
            if (scan->supported) scan->recursive_calls++;
        }
        if (scan->supported) {
            for (JsAstNode* argument = (JsAstNode*)call->argument; argument && scan->supported;
                    argument = (JsAstNode*)argument->next)
                js_interp_check_parameter_leaf(argument, scan);
        }
        return;
    }
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
        scan->supported = !scan->numeric_only;
        break;
    default:
        scan->supported = false;
        break;
    }
    if (scan->supported) js_ast_visit_children(node, js_interp_check_parameter_leaf, scan);
}

static JsAstNode* js_interp_return_expression(AstFuncNode* definition) {
    JsAstNode* expression = (JsAstNode*)definition->body;
    if (expression && expression->node_type == AST_NODE_BLOCK) {
        JsAstNode* first = (JsAstNode*)((JsBlockNode*)expression)->statements;
        // leading string literals establish directives without observing an activation.
        while (js_ast_statement_string_literal(first)) first = (JsAstNode*)first->next;
        expression = first && !first->next && first->node_type == AST_NODE_RETURN_STAM
            ? (JsAstNode*)((JsReturnNode*)first)->value : NULL;
    }
    return expression;
}

// A duplicate parameter may alias an earlier slot in non-strict code.
static bool js_interp_parameter_slots_match(AstFuncNode* definition, int expected) {
    int count = 0;
    for (JsAstNode* param = (JsAstNode*)definition->params; param; param = (JsAstNode*)param->next) {
        if (param->node_type != AST_NODE_IDENT) return false;
        NameEntry* entry = ((JsIdentifierNode*)param)->entry;
        if (!entry || !entry->is_parameter || entry->scope != definition->vars || entry->slot != count++)
            return false;
    }
    return count == expected;
}

// Reuse the parameter-expression proof. No free reads except direct
// self-calls, no default parameters, mutation, callbacks or exposed frames.
static bool js_interp_numeric_recursion(JsFunction* function) {
    AstFuncNode* definition = js_fn_ast_function(function);
    JsScript* script = js_fn_ast_script(function);
    int count = function->code->param_count;
    if (!script || definition->node_type != AST_NODE_FUNC || !definition->name || !definition->entry ||
            definition->entry->scope != script->global_scope || definition->entry->slot < 0 ||
            script->is_eval_script || definition->is_generator || !definition->vars ||
            !count || count + 2 > LAMBDA_MAX_FUNCTION_ARGS || function->code->has_non_simple_params ||
            !js_interp_parameter_slots_match(definition, count)) return false;
    JsAstNode* expression = js_interp_return_expression(definition);
    if (!expression) return false;
    JsParameterLeafScan scan = {definition->vars, count, true, true, script, definition->entry};
    js_interp_check_parameter_leaf(expression, &scan);
    return scan.supported && scan.recursive_calls;
}

// The slab read cannot invoke a getter. Exclude object and eval environments
// and test the live binding once, before entering a callback-free region.
bool js_interp_recursive_entry(JsFunction* function, Item* args, int count) {
    JsScript* script = js_fn_ast_script(function);
    if (count != function->code->param_count || !args ||
            script->module_state_id != lambda_active_module_state_id() ||
            js_with_depth_active() || !js_interp_numeric_arguments(args, count)) return false;
    NameEntry* self = js_fn_ast_function(function)->entry;
    JsInterpFrame frame = {};
    frame.script = script;
    frame.env = js_fn_ast(function)->env;
    if (!js_interp_entry_in_slab(&frame, self) || js_interp_host_global_binding(&frame, self)) return false;
    Item binding = lambda_active_module_var_at((uint32_t)self->slot);
    return get_type_id(binding) == LMD_TYPE_FUNC && binding.function == (Function*)function;
}

JsAstNode* js_interp_parameter_leaf_expression(JsFunction* function) {
    JsCallableCode* code = function->code;
    if (!code || code->parameter_leaf_state == JS_PARAMETERS_OWNED) return NULL;
    AstFuncNode* definition = js_fn_ast_function(function);
    JsAstNode* expression = js_interp_return_expression(definition);
    if (!code->parameter_leaf_state) {
        code->parameter_leaf_state = JS_PARAMETERS_OWNED;
        if (!expression || definition->is_async || definition->is_generator ||
                (definition->node_type != AST_NODE_FUNC && definition->node_type != AST_NODE_FUNC_EXPR &&
                 definition->node_type != AST_NODE_METHOD) ||
                (definition->node_type == AST_NODE_METHOD &&
                 ((JsMethodDefinitionNode*)definition)->kind == JsMethodDefinitionNode::JS_METHOD_CONSTRUCTOR) ||
                code->has_non_simple_params || code->eval_initializer_context || !definition->vars)
            return NULL;
        int count = code->param_count;
        if (!js_interp_parameter_slots_match(definition, count)) return NULL;
        JsParameterLeafScan scan = {definition->vars, count, true, true};
        js_interp_check_parameter_leaf(expression, &scan);
        if (scan.supported) code->parameter_leaf_state = JS_PARAMETERS_NUMERIC;
        else if (!(function->flags & JS_FUNC_FLAG_STRICT) && js_interp_numeric_recursion(function)) {
            // T0 can borrow the numeric arguments only while the live self
            // binding still names this function. Calls still dispatch normally.
            code->parameter_leaf_state = JS_PARAMETERS_RECURSIVE;
        } else {
            // strict single-expression bodies cannot expose a mutable parameter
            // map; eval, arguments and nested closures keep owned records.
            if (!(function->flags & JS_FUNC_FLAG_STRICT)) return NULL;
            JsAstFunctionFacts facts = js_ast_collect_function_facts(NULL, expression);
            if ((facts.observations & ~JS_AST_OBSERVES_THIS) ||
                    facts.has_direct_eval || facts.observes_direct_eval ||
                    facts.has_with || facts.has_direct_super_call || facts.has_lexical_super_call)
                return NULL;
            scan = {definition->vars, count, false, true};
            js_interp_check_parameter_leaf(expression, &scan);
            if (!scan.supported) return NULL;
            code->parameter_leaf_state = JS_PARAMETERS_STRICT;
        }
    }
    return expression;
}

#ifndef LAMBDA_NO_MIR
// only the P2 admission scan asks this
static bool js_interp_module_predicate_expression(JsFunction* function) {
    JsAstNode* expression = js_interp_parameter_leaf_expression(function);
    if (!expression || function->code->parameter_leaf_state == JS_PARAMETERS_RECURSIVE) return false;
    if (function->code->parameter_leaf_state == JS_PARAMETERS_NUMERIC ||
            function->code->parameter_leaf_state == JS_PARAMETERS_PREDICATE) return true;
    AstFuncNode* definition = js_fn_ast_function(function);
    JsParameterLeafScan scan = {definition->vars, function->code->param_count,
        true, true, js_fn_ast_script(function)};
    js_interp_check_parameter_leaf(expression, &scan);
    if (scan.supported) function->code->parameter_leaf_state = JS_PARAMETERS_PREDICATE;
    return scan.supported;
}

// P2 promotion: admission scan, hot-function satellites and loop handoff.
// All of it lowers through MIR, so a T0-only build compiles the stubs below.
struct JsP2AdmissionScan {
    JsScript* script;
    AstFunctionId function_id;
    const char* reject_reason;
    bool method_subtree;
    bool ordinary_entry; // checked tree of a complete function, never a loop tail
    bool constant_templates;
    bool body_capture_reads;
    bool generator = false;
};

static void js_interp_p2_reject(JsP2AdmissionScan* scan,
        const char* reason) {
    if (scan && !scan->reject_reason) scan->reject_reason = reason;
}

static void js_interp_p2_scan_node(JsAstNode* node,
        JsP2AdmissionScan* scan);

static void js_interp_p2_scan_parameters(AstFuncNode* definition,
        JsP2AdmissionScan* scan) {
    for (JsAstNode* parameter = (JsAstNode*)definition->params; parameter &&
            !scan->reject_reason; parameter = (JsAstNode*)parameter->next) {
        JsAstNode* initial = js_ast_parameter_default_value(parameter);
        bool literal = initial && (initial->node_type == AST_NODE_LITERAL || initial->node_type == AST_NODE_NULL);
        bool rest = parameter->node_type == AST_NODE_REST_ELEMENT && !parameter->next;
        if (!scan->method_subtree && !scan->generator && !(scan->ordinary_entry && (literal || rest))) {
            js_interp_p2_scan_node(parameter, scan);
            continue;
        }
        // defaults run in the compiled parameter environment, never an AST bridge.
        JsAstNode* pattern = js_ast_parameter_pattern(parameter);
        JsIdentifierNode* identifier = js_ast_parameter_binding_identifier(parameter);
        if (!identifier || (pattern != (JsAstNode*)identifier &&
                !(scan->ordinary_entry && rest && ((JsSpreadElementNode*)pattern)->argument == (JsAstNode*)identifier) &&
                (pattern->node_type != AST_NODE_ASSIGN_PATTERN ||
                 ((JsAssignmentPatternNode*)pattern)->left != (JsAstNode*)identifier))) {
            js_interp_p2_reject(scan, "compound parameter pattern");
            break;
        }
        js_interp_p2_scan_node((JsAstNode*)identifier, scan);
        js_interp_p2_scan_node(initial, scan);
    }
}

static void js_interp_p2_scan_child(JsAstNode* child, void* opaque) {
    js_interp_p2_scan_node(child, (JsP2AdmissionScan*)opaque);
}

static bool js_interp_p2_is_this_identifier(JsAstNode* node) {
    return js_ast_identifier_named(node, "this", 4);
}

static bool js_interp_p2_is_private_identifier(JsAstNode* node) {
    String* name = node && node->node_type == AST_NODE_IDENT
        ? ((JsIdentifierNode*)node)->name : NULL;
    return name && name->len && name->chars[0] == '#';
}

// A static member name is an immutable key, not a lexical reference. A
// computed member instead evaluates its receiver then local key through the
// shared Reference path, which owns ToPropertyKey and abrupt completion.
static bool js_interp_p2_member_is_supported(JsMemberNode* member) {
    return member && member->object && member->property &&
        (member->computed || member->property->node_type == AST_NODE_IDENT);
}

// Object-literal data keys are static or independently local expressions.
// Accessors, methods, and spreads can create callable dependencies and stay T0.
static bool js_interp_p2_is_data_object_property(JsPropertyNode* property) {
    return property && !property->method &&
        !property->is_getter && !property->is_setter && property->key &&
        property->value && (property->computed ||
            property->key->node_type == AST_NODE_IDENT ||
            property->key->node_type == AST_NODE_LITERAL);
}

static bool js_interp_p2_activation_is_supported(AstFuncNode* definition,
        bool allow_this = true) {
    JsAstFunctionFacts facts = js_ast_definition_facts(definition);
    unsigned allowed = allow_this ? JS_AST_OBSERVES_THIS : 0;
    return !(facts.observations & ~allowed) &&
        !facts.has_direct_eval && !facts.has_with &&
        !facts.has_direct_super_call && !facts.has_lexical_super_call;
}

// Contained closures stay within MIR; the checked one-wrapper slice reads original AST cells.
// Script top-level bindings are read from the
// definition's module slab, globals by name, and calls go through the invoke
// kernel. Static member names are sealed into the definition's module slab,
// while their receivers remain local values.
static void js_interp_p2_scan_node(JsAstNode* node,
        JsP2AdmissionScan* scan) {
    if (!node || !scan || scan->reject_reason) return;
    switch (node->node_type) {
    case AST_NODE_IDENT: {
        if (js_interp_p2_is_this_identifier(node)) break;
        if (js_interp_p2_is_private_identifier(node)) {
            js_interp_p2_reject(scan, "private binding");
            return;
        }
        JsIdentifierNode* identifier = (JsIdentifierNode*)node;
        NameEntry* entry = identifier->entry;
        // D8.4.5: linked JS imports may have no NameEntry import marker.
        if (scan->script->is_module && js_interp_import_binding(scan->script,
                entry, identifier->name)) {
            js_interp_p2_reject(scan, "import binding");
            return;
        }
        // An unresolved name is a global-object read the satellite performs
        // by name, exactly as T0 does (E1, Lambda_Impl_JS_Interp_Tune.md).
        if (!entry) break;
        AstNodeId binding_id = entry->node
            ? ast_index_find(&scan->script->ast_index, entry->node)
            : AST_NODE_ID_INVALID;
        AstIndex* index = &scan->script->ast_index;
        bool local = binding_id < index->count &&
            ((scan->method_subtree || scan->ordinary_entry)
                ? ast_index_node_descends(index, binding_id,
                    index->functions[scan->function_id].first_node)
                : index->owner_functions[binding_id] == scan->function_id);
        if (!local) {
            // A script top-level binding lives in the retained module slab;
            // the satellite is pointed at its slot. Anything else is a capture.
            if (entry->scope != scan->script->global_scope &&
                    !(scan->body_capture_reads && js_interp_p2_is_body_capture(
                        scan->script, scan->function_id, entry))) {
                js_interp_p2_reject(scan, "captured binding");
            }
        }
        break;
    }
    case AST_NODE_NEW_EXPR:
    case AST_NODE_CALL_EXPR:
        // Calls and constructions go through the ordinary invoke/construct
        // kernels; the callee may be interpreted or native (JSI9). A
        // satellite never calls another definition's MIR item directly.
        break;
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR: {
        JsMemberNode* member = (JsMemberNode*)node;
        // private access needs its class environment, not a module-slab slot.
        if (!member->computed && js_interp_p2_is_private_identifier(member->property)) {
            js_interp_p2_reject(scan, "private property");
            return;
        }
        if (!js_interp_p2_member_is_supported(member)) {
            js_interp_p2_reject(scan, "property access");
            return;
        }
        js_interp_p2_scan_node(member->object, scan);
        // A static key names a property; a computed key is executable source.
        if (member->computed) js_interp_p2_scan_node(member->property, scan);
        return;
    }
    case AST_NODE_PROPERTY:
        js_interp_p2_reject(scan, "property access");
        break;
    case AST_NODE_MAP: {
        JsObjectNode* object = (JsObjectNode*)node;
        for (JsAstNode* property = (JsAstNode*)object->properties; property &&
                !scan->reject_reason; property = (JsAstNode*)property->next) {
            if (property->node_type != AST_NODE_PROPERTY ||
                    !js_interp_p2_is_data_object_property(
                        (JsPropertyNode*)property)) {
                js_interp_p2_reject(scan, "object literal feature");
                break;
            }
            JsPropertyNode* pair = (JsPropertyNode*)property;
            // Match object construction order: a computed key runs before value.
            if (pair->computed) js_interp_p2_scan_node(pair->key, scan);
            js_interp_p2_scan_node(pair->value, scan);
        }
        return;
    }
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_ARROW_FUNC: {
        // D8.4.5: only an enclosed arrow can share the new ordinary activation.
        if (!scan->method_subtree && !(scan->ordinary_entry && node->node_type == AST_NODE_ARROW_FUNC)) {
            js_interp_p2_reject(scan, "nested callable");
            return;
        }
        auto* definition = (AstFuncNode*)node;
        if (definition->is_generator || definition->is_async ||
                !js_interp_p2_activation_is_supported(definition)) {
            js_interp_p2_reject(scan, "activation-sensitive nested function");
            return;
        }
        // D8.4.5 keeps every contained activation inside the selected subtree.
        js_interp_p2_scan_parameters(definition, scan);
        js_interp_p2_scan_node((JsAstNode*)definition->body, scan);
        return;
    }
    case AST_NODE_METHOD:
        js_interp_p2_reject(scan, "nested callable");
        break;
    case AST_NODE_CLASS:
    case AST_NODE_CLASS_EXPR:
    case AST_NODE_FIELD:
        js_interp_p2_reject(scan, "class boundary");
        break;
    case AST_NODE_ARRAY:
        break;
    case JS_AST_NODE_TEMPLATE_LITERAL: {
        auto* literal = (JsTemplateLiteralNode*)node;
        JsAstNode* quasi = literal->quasis;
        // D8.4.5 admits only a cooked constant; interpolation and tagging
        // retain their separate admission boundary and ordinary lowering.
        if (!scan->constant_templates || literal->expressions || !quasi ||
                quasi->next || quasi->node_type != JS_AST_NODE_TEMPLATE_ELEMENT ||
                !((JsTemplateElementNode*)quasi)->cooked ||
                !((JsTemplateElementNode*)quasi)->tail) {
            js_interp_p2_reject(scan, "template literal");
        }
        return;
    }
    case AST_NODE_MATCH_EXPR:
    case AST_NODE_MATCH_ARM:
        if (!scan->method_subtree && !scan->ordinary_entry)
            js_interp_p2_reject(scan, "unplanned syntax");
        break;
    case AST_NODE_ARRAY_PATTERN: {
        AstNode* parent = ast_index_parent(&scan->script->ast_index, node);
        if (parent && parent->node_type == AST_NODE_FOR_OF_STAM &&
                ((JsForOfNode*)parent)->left == node && js_ast_lexical_pair((JsForOfNode*)parent)) break;
        js_interp_p2_reject(scan, "compound value or pattern");
        break;
    }
    case AST_NODE_MAP_PATTERN:
    case AST_NODE_ASSIGN_PATTERN:
    case AST_NODE_REST_ELEMENT:
    case AST_NODE_REST_PROPERTY:
    case AST_NODE_SPREAD:
        js_interp_p2_reject(scan, "compound value or pattern");
        break;
    case AST_NODE_BLOCK:
    case AST_NODE_EXPR_STMT:
    case AST_NODE_VAR_STAM:
    case AST_NODE_VARIABLE_DECLARATOR:
    case AST_NODE_PARAM:
    case AST_NODE_LITERAL:
    case AST_NODE_NULL:
    case AST_NODE_UNARY:
    case AST_NODE_BINARY:
    case AST_NODE_ASSIGN:
    case AST_NODE_CONDITIONAL_EXPR:
    case AST_NODE_SEQ:
    case AST_NODE_IF_EXPR:
    case AST_NODE_LOOP:
    case AST_NODE_RETURN_STAM:
    case AST_NODE_RAISE_STAM:
    case AST_NODE_BREAK_STAM:
    case AST_NODE_CONTINUE_STAM:
    case AST_NODE_TRY_STAM:
    case AST_NODE_CATCH_CLAUSE:
    // the satellite's async and generator bodies park on their activation
    // like the interpreter's (RA1), so a suspension is ordinary syntax
    case AST_NODE_AWAIT:
    case AST_NODE_YIELD:
        break;
    case AST_NODE_FOR_OF_STAM:
    case AST_NODE_FOR_IN_STAM:
        // ordinary bodies use the same iterator kernels. Check the binding pattern separately.
        break;
    default:
        js_interp_p2_reject(scan, "unplanned syntax");
        break;
    }
    if (!scan->reject_reason) {
        js_ast_visit_children(node, js_interp_p2_scan_child, scan);
    }
}

// D8.4.5: a definition is compiled only on a hot hit; the defaults are
// provisional until release profiling.
#define JS_FUNC_JIT_THRESHOLD 5
#define JS_LOOP_JIT_THRESHOLD 10000
// a one-shot method can finish before its continuation repays compilation.
#define JS_METHOD_LOOP_JIT_THRESHOLD 30000

static uint32_t js_interp_policy_threshold(const char* name, uint32_t fallback) {
    const char* text = getenv(name);
    if (!text || !text[0]) return fallback;
    char* end = NULL;
    long threshold = strtol(text, &end, 10);
    return end && !*end && threshold > 0 && threshold <= INT_MAX
        ? (uint32_t)threshold : fallback;
}

// The promotion policy is fixed for a runtime once its first interpreted call
// asks for it; the selector and knobs are not re-read from the environment on
// every call (getenv was 7% of a call-heavy T0 profile).
static Runtime* js_interp_promotion_policy(void) {
    Runtime* runtime = context ? context->runtime : NULL;
    if (!runtime || runtime->js_promotion_policy_resolved) return runtime;
    runtime->js_promotion_auto = js_execution_auto_requested();
    runtime->js_promotion_call_threshold = js_interp_policy_threshold(
        "JS_FUNC_JIT_THRESHOLD", JS_FUNC_JIT_THRESHOLD);
    // zero selects the definition's default. An explicit override applies to both.
    runtime->js_promotion_backedge_threshold = js_interp_policy_threshold(
        "JS_LOOP_JIT_THRESHOLD", 0);
    runtime->js_promotion_policy_resolved = true;
    return runtime;
}

static bool js_interp_p2_has_unsupported_site_ancestor(AstIndex* index, AstNode* node) {
    for (AstNode* parent = ast_index_parent(index, node); parent;
            parent = ast_index_parent(index, parent)) {
        if (parent->node_type == AST_NODE_CLASS || parent->node_type == AST_NODE_CLASS_EXPR ||
                parent->node_type == AST_NODE_FIELD || parent->node_type == JS_AST_NODE_STATIC_BLOCK ||
                parent->node_type == JS_AST_NODE_WITH_STATEMENT)
            return true;
    }
    return false;
}

static bool js_interp_p2_has_supported_module_wrapper(AstIndex* index,
        AstFunctionId function_id, bool allow_suspended = false) {
    if (function_id >= index->function_count) return false;
    AstFunctionId wrapper = ast_index_function_parent(index, function_id);
    if (wrapper == AST_FUNCTION_ID_INVALID) return true;
    auto* outer = (AstFuncNode*)index->functions[wrapper].node;
    AstNode* site = ast_index_parent(index, outer);
    // object methods share FUNC_EXPR nodes but are not ordinary wrapper functions.
    if (site && site->node_type == AST_NODE_PROPERTY) {
        auto* property = (JsPropertyNode*)site;
        if (property->method || property->is_getter || property->is_setter) return false;
    }
    if ((outer->node_type != AST_NODE_FUNC && outer->node_type != AST_NODE_FUNC_EXPR &&
            outer->node_type != AST_NODE_ARROW_FUNC) ||
            (!allow_suspended && (outer->is_async || outer->is_generator)) ||
            ast_index_function_parent(index, wrapper) != AST_FUNCTION_ID_INVALID) return false;
    // a capture-free callable still inherits its wrapper's dynamic name resolution.
    JsAstFunctionFacts facts = js_ast_definition_facts(outer);
    if (facts.has_direct_eval || facts.observes_direct_eval || facts.has_with) return false;
    return true;
}

static bool js_interp_p2_simple_parameters(AstFuncNode* definition) {
    for (AstNode* parameter = definition->params; parameter; parameter = parameter->next)
        if (parameter->node_type != AST_NODE_IDENT) return false;
    return true;
}

bool js_interp_p2_is_body_capture(JsScript* script, AstFunctionId function_id,
        NameEntry* entry) {
    if (!script || !entry || !entry->node || entry->is_parameter ||
            entry->is_function_name_binding || entry->import) return false;
    AstIndex* index = &script->ast_index;
    if (function_id >= index->function_count) return false;
    AstFunctionId wrapper = ast_index_function_parent(index, function_id);
    AstNodeId declaration = ast_index_find(index, entry->node);
    if (wrapper >= index->function_count || declaration >= index->count ||
            index->owner_functions[declaration] != wrapper) return false;
    auto* outer = (AstFuncNode*)index->functions[wrapper].node;
    AstNodeId body = ast_index_find(index, outer->body);
    AstNode* declarator = entry->node->node_type == AST_NODE_IDENT
        ? ast_index_parent(index, entry->node) : entry->node;
    // only ordinary body declarations: no parameters, self bindings, classes or function names.
    return body < index->count && ast_index_node_descends(index, declaration, body) &&
        declarator && declarator->node_type == AST_NODE_VARIABLE_DECLARATOR;
}

static bool js_interp_p2_public_method(JsScript* script, AstFuncNode* definition,
        AstFunctionId function_id) {
    if (definition->node_type != AST_NODE_METHOD ||
            function_id >= script->ast_index.function_count) return false;
    auto* method = (JsMethodDefinitionNode*)definition;
    if (method->kind != JsMethodDefinitionNode::JS_METHOD_METHOD ||
            method->computed || method->static_method || !method->key) return false;
    if (method->key->node_type == AST_NODE_IDENT) {
        String* name = ((JsIdentifierNode*)method->key)->name;
        if (!name || !name->len || js_interp_p2_is_private_identifier(method->key)) return false;
    } else if (method->key->node_type != AST_NODE_LITERAL) return false;
    AstIndex* index = &script->ast_index;
    AstNode* body = ast_index_parent(index, definition);
    AstNode* cls = body ? ast_index_parent(index, body) : NULL;
    if (!cls || (cls->node_type != AST_NODE_CLASS && cls->node_type != AST_NODE_CLASS_EXPR) ||
            ((AstClassNode*)cls)->body != body) return false;
    if (js_interp_p2_has_unsupported_site_ancestor(index, cls)) return false;
    return js_interp_p2_has_supported_module_wrapper(index, function_id);
}

static const char* js_interp_p2_admission_reason(JsFunction* function,
        AstFunctionId* out_function_id, bool hot_entry) {
    if (out_function_id) *out_function_id = AST_FUNCTION_ID_INVALID;
    JsScript* script = js_fn_ast_script(function);
    AstFuncNode* definition = js_fn_ast_function(function);
    if (!script || !definition || !script->source ||
            script->is_eval_script || script->dynamic_source ||
            (definition->node_type != AST_NODE_FUNC &&
             definition->node_type != AST_NODE_FUNC_EXPR &&
             definition->node_type != AST_NODE_ARROW_FUNC &&
             definition->node_type != AST_NODE_METHOD)) {
        return "definition shape";
    }
    // synchronous generator bodies already park on the shared activation ABI;
    // async admission also needs Promise/await ownership proofs (D8.4.5).
    if (definition->is_async) return "suspended definition";
    // object methods retain function-expression AST nodes but cannot be cloned as function source.
    if ((function->flags & JS_FUNC_FLAG_METHOD) && definition->node_type != AST_NODE_METHOD)
        return "method definition shape";
    // D8.4.5 shares classic admission, while only the predicate proof grants
    // the light-call contract. Classify before entry even at threshold one.
    if (script->is_module) {
        if (!script->is_es_module)
            return "module definition shape";
        js_interp_module_predicate_expression(function);
    }
    AstNodeId node_id = ast_index_find(&script->ast_index, (AstNode*)definition);
    AstFunctionId function_id = node_id != AST_NODE_ID_INVALID
        ? script->ast_index.owner_functions[node_id] : AST_FUNCTION_ID_INVALID;
    bool method = definition->node_type == AST_NODE_METHOD;
    bool arrow = definition->node_type == AST_NODE_ARROW_FUNC;
    bool body_capture_reads = hot_entry && script->is_es_module &&
        definition->node_type == AST_NODE_FUNC_EXPR &&
        function_id < script->ast_index.function_count &&
        ast_index_function_parent(&script->ast_index, function_id) != AST_FUNCTION_ID_INVALID;
    if (body_capture_reads) {
        AstIndex* index = &script->ast_index;
        if (js_interp_p2_has_unsupported_site_ancestor(index, definition) ||
                !js_interp_p2_has_supported_module_wrapper(index, function_id))
            return "capture wrapper shape";
        auto* wrapper = (AstFuncNode*)index->functions[ast_index_function_parent(index, function_id)].node;
        JsAstFunctionFacts facts = js_ast_definition_facts(wrapper);
        if (!js_interp_p2_simple_parameters(definition) || !js_interp_p2_simple_parameters(wrapper) ||
                facts.has_direct_eval || facts.observes_direct_eval || facts.has_with)
            return "capture wrapper parameters or dynamic scope";
        uint32_t count = 0;
        const AstFunctionReference* references = ast_index_function_references(index, function_id, &count);
        for (uint32_t i = 0; i < count; i++) {
            NameEntry* entry = index->bindings[references[i].binding_id];
            if ((references[i].flags & AST_FUNCTION_REF_WRITE) &&
                    js_interp_p2_is_body_capture(script, function_id, entry))
                return "captured binding write";
        }
    }
    // D8.4.5 permits one wrapper only when the arrow needs no activation bridge.
    if (arrow) {
        if (!hot_entry ||
                js_interp_p2_has_unsupported_site_ancestor(&script->ast_index, (AstNode*)definition) ||
                !js_interp_p2_has_supported_module_wrapper(&script->ast_index, function_id,
                    !script->is_es_module))
            return "arrow definition shape";
        if (!js_interp_p2_simple_parameters(definition)) return "arrow parameter shape";
    }
    if (method && !js_interp_p2_public_method(script, definition, function_id))
        return "method definition shape";
    // a loop continuation is a strict ordinary function with no method home.
    if (method && !hot_entry && (script->is_module || definition->is_generator ||
            !js_interp_p2_simple_parameters(definition) ||
            !js_interp_p2_activation_is_supported(definition, false)))
        return "method loop activation";
    if (function_id == AST_FUNCTION_ID_INVALID ||
            (!method && !body_capture_reads && ((!arrow && ast_index_function_parent(&script->ast_index, function_id) !=
                AST_FUNCTION_ID_INVALID) ||
            ast_function_capture_count(definition) != 0))) {
        return "closure capture";
    }
    if (!js_interp_p2_activation_is_supported(definition, !arrow && !body_capture_reads)) {
        return "activation-sensitive function";
    }
    // ordinary template promotion remains deferred independently of this slice.
    JsP2AdmissionScan scan = {script, function_id, NULL,
        hot_entry && method,
        // module wrappers keep their own import, capture and callable publication proof.
        hot_entry && !script->is_module && !method && !arrow && !definition->is_generator,
        hot_entry && (method || arrow),
        body_capture_reads, definition->is_generator};
    js_interp_p2_scan_parameters(definition, &scan);
    js_interp_p2_scan_node((JsAstNode*)definition->body, &scan);
    if (scan.reject_reason) return scan.reject_reason;
    if (out_function_id) *out_function_id = function_id;
    return NULL;
}

static Item js_interp_mvp_body(Item function, Item receiver, Item* arguments,
        int count, uint64_t* result_home) {
    auto* owner = (JsFunction*)function.function;
    if (!owner || !owner->code) return ItemError;
    // D8.4.5. On a miss T0 receives the already evaluated operands. Neither
    // the body nor an observable coercion has been executed at this point.
    if (owner->code->numeric_recursion && !js_interp_recursive_entry(owner, arguments, count))
        return js_interp_call_function(owner, arguments, count);
    return mvp_lmd_call_function_satellite(owner->code->compiled_body,
        function, receiver, arguments, count, result_home);
}

bool js_interp_promote_function_if_hot(JsFunction* function) {
    if (js_interp_hosted_bindings()) return false;
    if (!function || js_fn_body_kind(function) != JS_FUNCTION_BODY_AST ||
            !function->code) {
        return false;
    }
    Runtime* policy = js_interp_promotion_policy();
    if (!policy || !policy->js_promotion_auto) return false;
    JsCallableCode* code = function->code;
    FnPromotionCell* promotion = &code->p2_promotion;
    if (!fn_promotion_hot(promotion, policy->js_promotion_call_threshold, true)) return false;

    AstFunctionId function_id = AST_FUNCTION_ID_INVALID;
    const char* reason = js_interp_p2_admission_reason(function, &function_id, true);
    if (lambda_compiler_timing_enabled()) {
        // rejected definitions need original ownership facts alongside satellite timings.
        JsScript* script = js_fn_ast_script(function);
        AstFuncNode* definition = js_fn_ast_function(function);
        AstIndex* index = script ? &script->ast_index : NULL;
        AstNodeId node_id = index && definition ? ast_index_find(index, (AstNode*)definition)
            : AST_NODE_ID_INVALID;
        AstFunctionId source_id = index && node_id < index->count
            ? index->owner_functions[node_id] : AST_FUNCTION_ID_INVALID;
        log_notice("js-p2-admission: file=%s name=%.*s start=%u parent=%u captures=%d observations=%u reason=%s",
            script && script->reference ? script->reference : "<script>",
            function->name ? (int)function->name->len : 0,
            function->name ? function->name->chars : "",
            definition ? definition->source_span.start_byte : 0,
            index && source_id < index->function_count ? ast_index_function_parent(index, source_id)
                : AST_FUNCTION_ID_INVALID,
            ast_function_capture_count(definition),
            definition ? js_ast_definition_facts(definition).observations : 0,
            reason ? reason : "eligible");
    }
    if (reason) {
        promotion->state = FN_PROMOTION_PINNED_INTERP;
        log_debug("js-p2: pinned definition reason=%s", reason);
        return false;
    }
    promotion->state = FN_PROMOTION_COMPILING;
    JsScript* script = js_fn_ast_script(function);
    RootFrame roots(1);
    if (!roots.valid()) { promotion->state = FN_PROMOTION_PINNED_INTERP; return false; }
    bool numeric_recursion = js_interp_numeric_recursion(function);
    Rooted<Item> compiled(roots, mvp_lmd_compile_function_satellite(context ? context->runtime : NULL,
        script, function_id, numeric_recursion));
    if (item_is_error(compiled.get()) || !heap_try_register_gc_root(&code->compiled_body.item)) {
        promotion->state = FN_PROMOTION_PINNED_INTERP;
        log_error("js-p2: satellite compilation failed for %.*s in %s",
            function->name ? (int)function->name->len : 0,
            function->name ? function->name->chars : "",
            script->reference ? script->reference : "<script>");
        return false;
    }
    code->compiled_body = compiled.get();
    void* entry = (void*)js_interp_mvp_body;
    if (!js_function_promote_ast_body(function, entry)) {
        heap_unregister_gc_root(&code->compiled_body.item);
        code->compiled_body = ItemNull;
        promotion->state = FN_PROMOTION_PINNED_INTERP;
        return false;
    }
    code->numeric_recursion = numeric_recursion;
    fn_promotion_publish(promotion, entry);
    log_info("js-p2: promoted definition calls=%u", promotion->call_count);
    return true;
}

// D8.4.5 loop-head handoff. A `while`, or a `for (init; test; update)`
// with a test, that is a direct statement of a function body may hand its
// running activation to compiled code at the loop-head test. The compiled
// continuation is an isolated expression. Its parameters are the bindings
// live at the head, and its body is
// the source text from the head test to the end of the function body. T0
// calls it through the ordinary invoke kernel with the frame's `this` and
// returns its result as this activation's result; nothing is written back.
bool js_interp_loop_handoff_begin(JsInterpFrame* frame,
        AstLoopControlNode* loop, JsInterpLoopHandoff* out) {
    if (js_interp_hosted_bindings()) return false;
    if (!frame || !loop || frame->handoff_backedges || !frame->active_function) {
        return false;
    }
    if (loop->form != LOOP_FORM_WHILE &&
            !(loop->form == LOOP_FORM_FOR_C && loop->test)) {
        return false;
    }
    JsFunction* function = frame->active_function;
    // D8.4.5 admits checked ES-module functions, never synthetic CJS wrappers.
    if (js_fn_ast_script(function)->is_module &&
            !js_fn_ast_script(function)->is_es_module) return false;
    AstFuncNode* definition = js_fn_ast_function(function);
    if (!definition || !function->code || !definition->body ||
            definition->body->node_type != AST_NODE_BLOCK) {
        return false;
    }
    Runtime* policy = js_interp_promotion_policy();
    if (!policy || !policy->js_promotion_auto) return false;
    FnPromotionCell* cell = &function->code->p2_promotion;
    if (cell->loop_state == FN_LOOP_HANDOFF_PINNED) return false;
    uint8_t ordinal = 0;
    bool found = false;
    for (AstNode* statement = ((JsBlockNode*)definition->body)->statements;
            statement && !found; statement = statement->next) {
        if (statement->node_type != AST_NODE_LOOP) continue;
        if (++ordinal > INTERP_HANDOFF_LOOP_MAX) return false;
        found = statement == (AstNode*)loop;
    }
    // one continuation per definition: the first loop to reach the threshold
    if (!found || (cell->loop_state != FN_LOOP_HANDOFF_NONE &&
            cell->loop_ordinal != ordinal)) {
        return false;
    }
    // A continuation is an ordinary function, so the tail it takes over, from
    // this loop to the end of the body, must not park; where the frame sits
    // (generator, async or plain) does not matter (RA1).
    if (frame->can_await || frame->generator_state) {
        const AstIndex* index = &js_fn_ast_script(function)->ast_index;
        AstNodeId body_id = ast_index_find(index, (AstNode*)definition->body);
        AstNodeId loop_id = ast_index_find(index, (AstNode*)loop);
        AstNodeId body_end = ast_index_subtree_end(index, body_id);
        if (loop_id == AST_NODE_ID_INVALID ||
                js_ast_index_can_suspend(index, body_id, loop_id, body_end,
                    JS_SUSPENSION_YIELD) ||
                js_ast_index_can_suspend(index, body_id, loop_id, body_end,
                    JS_SUSPENSION_AWAIT)) {
            return false;
        }
    }
    out->function = function;
    out->cell = cell;
    out->ordinal = ordinal;
    out->backedges = &cell->loop_backedges[ordinal - 1];
    out->threshold = policy->js_promotion_backedge_threshold;
    if (!out->threshold) out->threshold = definition->node_type == AST_NODE_METHOD
        ? JS_METHOD_LOOP_JIT_THRESHOLD : JS_LOOP_JIT_THRESHOLD;
    return true;
}

enum { JS_LOOP_LIVE_IN_MAX = 32 };
static_assert(JS_LOOP_LIVE_IN_MAX <= sizeof(JsLoopInputKinds::arrays) * CHAR_BIT);

static uint8_t js_loop_input_kind(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64 || type == LMD_TYPE_FLOAT)
        return LMD_TYPE_FLOAT;
    // only the carrier is stable. Elements, length, prototypes and backing storage stay live.
    if (type == LMD_TYPE_ARRAY || (type == LMD_TYPE_MAP && value.map->map_kind == MAP_KIND_TYPED_ARRAY))
        return (uint8_t)type;
    return type == LMD_TYPE_STRING || type == LMD_TYPE_BOOL ? (uint8_t)type : 0;
}

static void js_loop_append_input(StrBuf* text, uint8_t kind, int index) {
    strbuf_append_str(text, kind == LMD_TYPE_FLOAT ? " = +" :
        kind == LMD_TYPE_BOOL ? " = !!" : " = ");
    strbuf_append_format(text, "__lambda_in%d", index);
    if (kind == LMD_TYPE_STRING) strbuf_append_str(text, " + \"\"");
}

struct JsLoopLiveInScan {
    NameScope* scopes[3];        // function vars, body-block lexicals, loop lexicals
    bool preserve_loop_scope;   // keep the lexical boundary of a for-let head
    uint32_t region_start;       // body-block lexicals declared here or later are not live
    NameEntry* live[JS_LOOP_LIVE_IN_MAX];
    int count;
    // function `var`s the region declares again: their copies must be `var`
    NameEntry* redeclared[JS_LOOP_LIVE_IN_MAX];
    int redeclared_count;
    const char* failure;
};

static bool js_loop_scan_owns(JsLoopLiveInScan* scan, NameEntry* entry) {
    for (int i = 0; i < 3; i++) {
        if (scan->scopes[i] && entry->scope == scan->scopes[i]) return true;
    }
    return false;
}

static void js_loop_scan_assigned(JsLoopLiveInScan* scan, AstNode* target) {
    if (!target || target->node_type != AST_NODE_IDENT) return;
    NameEntry* entry = ((JsIdentifierNode*)target)->entry;
    // a const live-in becomes a parameter, which would accept the write that
    // T0 rejects with a TypeError
    if (entry && entry->is_const && js_loop_scan_owns(scan, entry)) {
        scan->failure = "assigned const live-in";
    }
}

static void js_loop_scan_node(JsAstNode* node, void* opaque) {
    JsLoopLiveInScan* scan = (JsLoopLiveInScan*)opaque;
    if (!node || scan->failure) return;
    if (node->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        AstNode* id = ((JsVariableDeclaratorNode*)node)->id;
        NameEntry* declared = id && id->node_type == AST_NODE_IDENT
            ? ((JsIdentifierNode*)id)->entry : NULL;
        if (declared && declared->scope == scan->scopes[0]) {
            if (scan->redeclared_count >= JS_LOOP_LIVE_IN_MAX) {
                scan->failure = "too many redeclared vars";
                return;
            }
            scan->redeclared[scan->redeclared_count++] = declared;
        }
    } else if (node->node_type == AST_NODE_ASSIGN) {
        js_loop_scan_assigned(scan, ((JsAssignmentNode*)node)->left);
    } else if (node->node_type == AST_NODE_UNARY) {
        AstUnaryNode* unary = (AstUnaryNode*)node;
        if (unary->op == OPERATOR_JS_INCREMENT || unary->op == OPERATOR_JS_DECREMENT) {
            js_loop_scan_assigned(scan, unary->operand);
        }
    } else if (node->node_type == AST_NODE_IDENT) {
        if (js_interp_p2_is_this_identifier(node)) return;
        NameEntry* entry = ((JsIdentifierNode*)node)->entry;
        if (!entry || !js_loop_scan_owns(scan, entry)) return;
        // a body lexical declared at or after the head is declared again by
        // the continuation text itself, still in its TDZ
        if (entry->scope == scan->scopes[1] && entry->node &&
                entry->node->source_span.start_byte >= scan->region_start) {
            return;
        }
        for (int i = 0; i < scan->count; i++) {
            if (scan->live[i] == entry) return;
            if (js_interp_name_matches(scan->live[i]->name, entry->name)) {
                if (scan->preserve_loop_scope &&
                        ((scan->live[i]->scope == scan->scopes[2]) !=
                         (entry->scope == scan->scopes[2]))) continue;
                scan->failure = "shadowed live-in name";
                return;
            }
        }
        if (scan->count >= JS_LOOP_LIVE_IN_MAX) {
            scan->failure = "too many live-ins";
            return;
        }
        scan->live[scan->count++] = entry;
        return;
    }
    js_ast_visit_children(node, js_loop_scan_node, opaque);
}

// Build and compile the continuation; returns the refusal reason, or NULL
// with the cell READY.
static const char* js_interp_loop_continuation_compile(JsInterpFrame* frame,
        JsFunction* function, AstLoopControlNode* loop, uint8_t ordinal,
        FnPromotionCell* cell) {
    AstFunctionId function_id = AST_FUNCTION_ID_INVALID;
    const char* reason = js_interp_p2_admission_reason(function, &function_id, false);
    if (reason) return reason;
    AstFuncNode* definition = js_fn_ast_function(function);
    JsScript* script = js_fn_ast_script(function);
    // a named expression's own name is not a script binding of the clone
    if (definition->node_type == AST_NODE_FUNC_EXPR && definition->name) {
        return "named function expression";
    }
    JsBlockNode* body = (JsBlockNode*)definition->body;
    uint32_t start = loop->form == LOOP_FORM_FOR_C
        ? loop->test->source_span.start_byte : loop->source_span.start_byte;
    uint32_t end = body->source_span.end_byte;
    if (!script || !script->source || end > script->source_length || start >= end) {
        return "source span";
    }
    while (end > start && script->source[end - 1] != '}') end--;
    if (end <= start) return "source span";
    end--;   // the body's closing brace

    JsLoopLiveInScan scan = {};
    scan.scopes[0] = definition->vars;
    scan.scopes[1] = body->vars;
    scan.scopes[2] = loop->form == LOOP_FORM_FOR_C ? loop->vars : NULL;
    scan.preserve_loop_scope = (script->is_es_module || definition->node_type == AST_NODE_METHOD) &&
        loop->form == LOOP_FORM_FOR_C &&
        loop->init && loop->init->node_type == AST_NODE_VAR_STAM &&
        ((JsVariableDeclarationNode*)loop->init)->kind != JS_VAR_VAR;
    scan.region_start = loop->source_span.start_byte;
    if (loop->form == LOOP_FORM_FOR_C) {
        // the init has run; only the test, update and body continue
        js_loop_scan_node((JsAstNode*)loop->test, &scan);
        js_loop_scan_node((JsAstNode*)loop->update, &scan);
        js_loop_scan_node((JsAstNode*)loop->body, &scan);
    } else {
        js_loop_scan_node((JsAstNode*)loop, &scan);
    }
    for (AstNode* statement = loop->next; statement && !scan.failure;
            statement = statement->next) {
        js_loop_scan_node((JsAstNode*)statement, &scan);
    }
    if (scan.failure) return scan.failure;

    uint8_t input_kinds[JS_LOOP_LIVE_IN_MAX];
    MvpLmdSelection selection = {script, function_id, start};
    for (int i = 0; i < scan.count; i++) {
        NameEntry* entry = scan.live[i];
        JsInterpEnv* env = js_interp_find_binding_env(frame->env, entry);
        Item value = env && entry->slot >= 0 && (uint32_t)entry->slot < env->slot_count
            ? js_interp_env_slot_read(env, (uint32_t)entry->slot, false) : ItemNull;
        input_kinds[i] = js_loop_input_kind(value);
        if (input_kinds[i] == LMD_TYPE_ARRAY) selection.loop_inputs.arrays |= 1u << i;
        if (input_kinds[i] == LMD_TYPE_MAP) selection.loop_inputs.views |= 1u << i;
    }

    bool strict = (function->flags & JS_FUNC_FLAG_STRICT) != 0;
    StrBuf* text = mvp_lmd_select_satellite(&selection);
    if (!text) return "continuation dependencies";
    strbuf_append_str(text, "(function");
    // boxed entry parameters are open-world. Guarded primitive copies give
    // MIR real local facts; an unexecuted call outside the cloned body cannot.
    strbuf_append_char(text, '(');
    for (int i = 0; i < scan.count; i++) {
        if (i) strbuf_append_char(text, ',');
        strbuf_append_format(text, "__lambda_in%d", i);
    }
    strbuf_append_str(text, strict ? ") {'use strict';\n" : ") {\n");
    for (int pass = 0; pass < 2; pass++) {
        bool first = true;
        for (int i = 0; i < scan.count; i++) {
            if (scan.preserve_loop_scope && scan.live[i]->scope == scan.scopes[2]) continue;
            bool is_var = false;
            for (int k = 0; k < scan.redeclared_count; k++) {
                if (scan.redeclared[k] == scan.live[i]) is_var = true;
            }
            if (is_var != (pass == 1)) continue;
            strbuf_append_str(text, first ? (pass ? "var " : "let ") : ", ");
            strbuf_append_str_n(text, scan.live[i]->name->chars, scan.live[i]->name->len);
            js_loop_append_input(text, input_kinds[i], i);
            first = false;
        }
        if (!first) strbuf_append_str(text, ";\n");
    }
    if (loop->form == LOOP_FORM_FOR_C) {
        strbuf_append_str(text, "for (");
        if (scan.preserve_loop_scope) {
            bool first = true;
            for (int i = 0; i < scan.count; i++) {
                NameEntry* entry = scan.live[i];
                if (entry->scope != scan.scopes[2]) continue;
                // copying the head inside its own scope preserves an outer
                // same-named binding used after the completed loop.
                strbuf_append_str(text, first ? (entry->is_const ? "const " : "let ") : ", ");
                strbuf_append_str_n(text, entry->name->chars, entry->name->len);
                js_loop_append_input(text, input_kinds[i], i);
                first = false;
            }
        }
        strbuf_append_char(text, ';');
    }
    strbuf_append_str_n(text, script->source + start, end - start);
    strbuf_append_str(text, "\n});\n");
    log_debug("js-loop-handoff: continuation source: %s", text->str);
    RootFrame roots(1);
    if (!roots.valid()) { strbuf_free(text); return "out of memory"; }
    Rooted<Item> compiled(roots, mvp_lmd_compile_satellite(context ? context->runtime : NULL,
        selection, text));
    if (item_is_error(compiled.get())) return "continuation compile failed";

    NameEntry** live = (NameEntry**)pool_calloc(script->pool,
        (sizeof(NameEntry*) + sizeof(uint8_t)) * (size_t)(scan.count > 0 ? scan.count : 1));
    if (!live) return "out of memory";
    memcpy(live, scan.live, sizeof(NameEntry*) * (size_t)scan.count);
    // entry guards share the continuation's existing live-in allocation.
    memcpy(live + scan.count, input_kinds, (size_t)scan.count);
    // Register only after all fallible preparation. A pinned loop owns no handle.
    if (!heap_try_register_gc_root(&function->code->compiled_loop_body.item))
        return "continuation registration failed";
    function->code->compiled_loop_body = compiled.get();
    cell->loop_live_ins = live;
    cell->loop_live_in_count = (uint8_t)scan.count;
    cell->loop_ordinal = ordinal;
    cell->loop_entry = (void*)compiled.get().function->ptr;
    cell->loop_state = FN_LOOP_HANDOFF_READY;
    log_info("js-loop-handoff: compiled loop=%u live_ins=%d", (unsigned)ordinal,
        scan.count);
    return NULL;
}

bool js_interp_loop_handoff_try(JsInterpFrame* frame,
        AstLoopControlNode* loop, JsInterpLoopHandoff* handoff,
        JsInterpCompletion* out) {
    FnPromotionCell* cell = handoff->cell;
    if (*handoff->backedges < handoff->threshold) return false;
    if (cell->loop_state == FN_LOOP_HANDOFF_NONE) {
        const char* why = js_interp_loop_continuation_compile(frame,
            handoff->function, loop, handoff->ordinal, cell);
        if (why) {
            cell->loop_state = FN_LOOP_HANDOFF_PINNED;
            log_info("js-loop-handoff: pinned loop=%u backedges=%u reason=%s",
                (unsigned)handoff->ordinal, *handoff->backedges, why);
            return false;
        }
    }
    if (cell->loop_state != FN_LOOP_HANDOFF_READY ||
            cell->loop_ordinal != handoff->ordinal) {
        return false;
    }
    int count = cell->loop_live_in_count;
    RootFrame roots(3);
    Rooted<Item> callee_root(roots, handoff->function->code->compiled_loop_body);
    Rooted<Item> this_root(roots, js_interp_frame_this(frame));
    Rooted<Item> result_root(roots, ItemNull);
    if (get_type_id(callee_root.get()) != LMD_TYPE_FUNC) return false;
    RootSpan arguments((size_t)(count > 0 ? count : 1));
    for (int i = 0; i < count; i++) {
        NameEntry* entry = cell->loop_live_ins[i];
        JsInterpEnv* env = js_interp_find_binding_env(frame->env, entry);
        if (!env || entry->slot < 0 || (uint32_t)entry->slot >= env->slot_count) return false;
        Item value = js_interp_env_slot_read(env, (uint32_t)entry->slot, false);
        // a binding still in its TDZ: stay in T0, which raises it in order
        if (value.item == ITEM_JS_TDZ) return false;
        const uint8_t* input_kinds = (const uint8_t*)(cell->loop_live_ins + count);
        if (input_kinds[i] && input_kinds[i] != js_loop_input_kind(value)) return false;
        arguments.items()[i] = value;
    }
    Item result = mvp_lmd_call_function_satellite(callee_root.get(),
        (Item){.function = (Function*)handoff->function}, this_root.get(),
        arguments.items(), count, result_root.home());
    result = js_scalar_storage_read(result, false);
    if (!cell->loop_entered) {
        cell->loop_entered = true;
        log_info("js-loop-handoff: entered loop=%u backedges=%u",
            (unsigned)handoff->ordinal, *handoff->backedges);
    }
    *out = item_is_error(result) ? js_interp_throw(result)
        : (JsInterpCompletion){JS_INTERP_RETURN, result, NULL, 0};
    return true;
}
#else
// a T0-only build has no satellite tier: nothing promotes and no loop
// hands off (vibe/Lambda_Design_Mobile.md MB4)
bool js_interp_promote_function_if_hot(JsFunction*) { return false; }
bool js_interp_loop_handoff_begin(JsInterpFrame*, AstLoopControlNode*,
        JsInterpLoopHandoff*) { return false; }
bool js_interp_loop_handoff_try(JsInterpFrame*, AstLoopControlNode*,
        JsInterpLoopHandoff*, JsInterpCompletion*) { return false; }
#endif // LAMBDA_NO_MIR
