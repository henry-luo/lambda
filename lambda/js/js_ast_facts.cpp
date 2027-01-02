#include "js_ast.hpp"
#include "../runtime/ast-core.hpp"
#include "../ts/ts_ast.hpp"
#include <string.h>

static bool js_ast_function_boundary(JsAstNode* node, JsAstNode* root) {
    return node != root && (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR || node->node_type == AST_NODE_ARROW_FUNC || node->node_type == AST_NODE_METHOD || node->node_type == AST_NODE_CLASS || node->node_type == AST_NODE_CLASS_EXPR);
}

static bool js_ast_lexical_function_boundary(JsAstNode* node, JsAstNode* root) {
    return node != root && (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR || node->node_type == AST_NODE_METHOD || node->node_type == AST_NODE_CLASS || node->node_type == AST_NODE_CLASS_EXPR);
}

static bool js_ast_call_is_direct_eval(JsAstNode* node) {
    if (!node || node->node_type != AST_NODE_CALL_EXPR) return false;
    JsCallNode* call = (JsCallNode*)node;
    if (call->optional || !call->callee ||
            call->callee->node_type != AST_NODE_IDENT) return false;
    JsIdentifierNode* id = (JsIdentifierNode*)call->callee;
    // `eval?.()` is always indirect eval; only the bare call is direct.
    return id->name && id->name->len == 4 &&
        strncmp(id->name->chars, "eval", 4) == 0;
}

struct JsAstFunctionFactWalk {
    JsAstFunctionFacts* facts;
    bool direct_eval_active;
    bool observations_active;
    bool with_active;
    bool direct_body_active;
    JsAstNode* parent;
};

JsAstNode* js_ast_class_element_key(JsAstNode* element, bool* computed, bool* statics) {
    *computed = false;
    if (statics) *statics = false;
    if (!element) return NULL;
    if (element->node_type == AST_NODE_METHOD) {
        JsMethodDefinitionNode* method = (JsMethodDefinitionNode*)element;
        *computed = method->computed;
        if (statics) *statics = method->static_method;
        return method->key;
    }
    if (element->node_type == AST_NODE_FIELD) {
        JsFieldDefinitionNode* field = (JsFieldDefinitionNode*)element;
        *computed = field->computed;
        if (statics) *statics = field->is_static;
        return field->key;
    }
    return NULL;
}

// T10-0/D-D: a key position is a name, not a reference. `node.arguments`,
// `{arguments: v}`, `class { arguments() {} }` and `obj.eval` must not be read
// as observations of `arguments`/`this`/`new.target` or as an `eval` mention;
// treating them as such materialized an arguments object on every call of the
// enclosing function (51 us/call on prettier_ast, which never uses `arguments`).
bool js_ast_fact_walk_skips_child(JsAstNode* parent, JsAstNode* child) {
    if (!parent || !child) return false;
    switch (parent->node_type) {
    case AST_NODE_MEMBER_EXPR: {
        JsMemberNode* member = (JsMemberNode*)parent;
        return !member->computed && (JsAstNode*)member->property == child;
    }
    case AST_NODE_PROPERTY: {
        JsPropertyNode* prop = (JsPropertyNode*)parent;
        // A shorthand `{arguments}` key doubles as the value reference.
        return !prop->computed && !prop->shorthand &&
            (JsAstNode*)prop->key == child;
    }
    case AST_NODE_METHOD: case AST_NODE_FIELD: {
        bool computed;
        JsAstNode* key = js_ast_class_element_key(parent, &computed);
        return !computed && key == child;
    }
    default:
        return false;
    }
}

static void js_ast_collect_function_facts_node(JsAstNode* node,
        JsAstFunctionFactWalk walk);

static void js_ast_collect_function_facts_child(JsAstNode* child, void* opaque) {
    JsAstFunctionFactWalk* walk = (JsAstFunctionFactWalk*)opaque;
    if (js_ast_fact_walk_skips_child(walk->parent, child)) return;
    js_ast_collect_function_facts_node(child, *walk);
}

static void js_ast_collect_function_facts_node(JsAstNode* node,
        JsAstFunctionFactWalk walk) {
    if (!node || !walk.facts) return;
    if (node->node_type == AST_NODE_CLASS || node->node_type == AST_NODE_CLASS_EXPR) {
        // heritage and computed keys execute in the enclosing function; initializers and methods do not.
        JsClassNode* cls = (JsClassNode*)node;
        js_ast_collect_function_facts_node(cls->superclass, walk);
        JsAstNode* members = cls->body;
        if (members && members->node_type == AST_NODE_BLOCK) members = ((JsBlockNode*)members)->statements;
        for (JsAstNode* member = members; member; member = member->next) {
            bool computed;
            JsAstNode* key = js_ast_class_element_key(member, &computed);
            if (computed) js_ast_collect_function_facts_node(key, walk);
        }
        return;
    }
    if (js_ast_function_boundary(node, NULL)) {
        walk.direct_eval_active = false;
        walk.with_active = false;
        if (js_ast_lexical_function_boundary(node, NULL)) {
            walk.observations_active = false;
        }
    }
    if (!walk.direct_eval_active && !walk.observations_active &&
            !walk.with_active) return;
    if (js_ast_call_is_direct_eval(node)) {
        if (walk.direct_eval_active) walk.facts->has_direct_eval = true;
        if (walk.observations_active) walk.facts->observes_direct_eval = true;
    }
    if (walk.direct_body_active && walk.direct_eval_active &&
            node->node_type == AST_NODE_CALL_EXPR) {
        JsCallNode* call = (JsCallNode*)node;
        if (js_ast_identifier_named(call->callee, "super", 5) &&
                (!walk.facts->has_direct_super_call ||
                 node->source_span.start_byte < walk.facts->first_direct_super_call_start)) {
            walk.facts->has_direct_super_call = true;
            walk.facts->first_direct_super_call_start = node->source_span.start_byte;
        }
    }
    if (walk.observations_active) {
        if (js_ast_identifier_named(node, "arguments", 9)) {
            walk.facts->observations |= JS_AST_OBSERVES_ARGUMENTS;
        } else if (js_ast_identifier_named(node, "this", 4)) {
            walk.facts->observations |= JS_AST_OBSERVES_THIS;
        } else if (js_ast_identifier_named(node, "new.target", 10)) {
            walk.facts->observations |= JS_AST_OBSERVES_NEW_TARGET;
        }
        if (node->node_type == AST_NODE_CALL_EXPR ||
                node->node_type == AST_NODE_NEW_EXPR) {
            JsCallNode* call = (JsCallNode*)node;
            if (js_ast_identifier_named(call->callee, "super", 5)) {
                walk.facts->observations |= JS_AST_OBSERVES_THIS;
                // direct_eval_active is cleared at every function boundary, so
                // its absence here means this super() sits inside a nested
                // arrow that still shares the constructor's `this`.
                // parameter super() requires constructor validation but has no
                // body position for the emitter's direct-super placement rule.
                if (!walk.direct_body_active && node->node_type == AST_NODE_CALL_EXPR)
                    walk.facts->has_parameter_super_call = true;
                if (!walk.direct_eval_active) {
                    walk.facts->has_lexical_super_call = true;
                }
            }
        } else if (node->node_type == AST_NODE_MEMBER_EXPR) {
            JsMemberNode* member = (JsMemberNode*)node;
            if (js_ast_identifier_named(member->object, "super", 5)) {
                walk.facts->observations |= JS_AST_OBSERVES_THIS | JS_AST_OBSERVES_SUPER_PROPERTY;
            }
        }
    }
    if (walk.with_active && node->node_type == JS_AST_NODE_WITH_STATEMENT) {
        walk.facts->has_with = true;
    }
    walk.parent = node;
    js_ast_visit_children(node, js_ast_collect_function_facts_child, &walk);
}

JsLiteralNode* js_ast_statement_string_literal(JsAstNode* statement) {
    if (!statement || statement->node_type != AST_NODE_EXPR_STMT) return NULL;
    JsAstNode* expression = ((JsExpressionStatementNode*)statement)->expression;
    return expression && expression->node_type == AST_NODE_LITERAL &&
        ((JsLiteralNode*)expression)->literal_type == AST_LITERAL_STRING
        ? (JsLiteralNode*)expression : NULL;
}

JsAstFunctionFacts js_ast_collect_function_facts(JsAstNode* params,
        JsAstNode* body) {
    JsAstFunctionFacts facts = {};
    for (JsAstNode* param = params; param;
            param = (JsAstNode*)param->next) {
        js_ast_collect_function_facts_node(param, {&facts, true, true, false, false, NULL});
    }
    js_ast_collect_function_facts_node(body,
        {&facts, true, true, true, true, NULL});
    return facts;
}

static bool js_ast_loop_scope_owns_entry(NameScope* scope, NameEntry* entry) {
    if (!scope || !entry) return false;
    for (NameEntry* candidate = scope->first; candidate; candidate = candidate->next) {
        if (candidate == entry) return true;
    }
    return false;
}

struct JsAstLoopCaptureProbe {
    NameScope* loop_scope;
    int function_depth;
    bool captures_loop_lexical;
};

static void js_ast_probe_loop_capture(JsAstNode* node,
    JsAstLoopCaptureProbe* probe);

static void js_ast_probe_loop_capture_child(JsAstNode* child, void* opaque) {
    js_ast_probe_loop_capture(child, (JsAstLoopCaptureProbe*)opaque);
}

static void js_ast_probe_loop_capture(JsAstNode* node,
        JsAstLoopCaptureProbe* probe) {
    if (!node || !probe || probe->captures_loop_lexical) return;
    if (node->node_type == AST_NODE_IDENT && probe->function_depth > 0) {
        JsIdentifierNode* identifier = (JsIdentifierNode*)node;
        if (js_ast_loop_scope_owns_entry(probe->loop_scope, identifier->entry)) {
            probe->captures_loop_lexical = true;
        }
        return;
    }
    if (ast_index_node_is_function(node)) {
        JsFunctionNode* function = (JsFunctionNode*)node;
        // Direct eval can publish a closure over a loop binding that does not
        // appear as an identifier in its enclosing AST.
        if (js_ast_collect_function_facts(NULL, (JsAstNode*)function->body).has_direct_eval) {
            probe->captures_loop_lexical = true;
            return;
        }
        probe->function_depth++;
        for (JsAstNode* parameter = (JsAstNode*)function->params; parameter;
                parameter = (JsAstNode*)parameter->next) {
            js_ast_probe_loop_capture(parameter, probe);
        }
        js_ast_probe_loop_capture((JsAstNode*)function->body, probe);
        probe->function_depth--;
        return;
    }
    if (node->node_type == AST_NODE_CLASS ||
            node->node_type == AST_NODE_CLASS_EXPR) {
        // Class members and instance-field initializer thunks can retain the
        // loop lexical environment after the iteration completes.
        probe->captures_loop_lexical = true;
        return;
    }
    js_ast_visit_children(node, js_ast_probe_loop_capture_child, probe);
}

static bool js_ast_loop_needs_per_iteration_env(NameScope* scope,
        JsAstNode* initialization, JsAstNode* test, JsAstNode* update,
        JsAstNode* body) {
    bool has_lexical = false;
    for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
        if (entry->is_lexical) {
            has_lexical = true;
            break;
        }
    }
    if (!has_lexical) return false;
    // Direct eval in the loop frame can create a closure over its lexical
    // binding without an AST-visible nested function.
    if (js_ast_collect_function_facts(NULL, initialization).has_direct_eval ||
            js_ast_collect_function_facts(NULL, test).has_direct_eval ||
            js_ast_collect_function_facts(NULL, update).has_direct_eval ||
            js_ast_collect_function_facts(NULL, body).has_direct_eval) return true;
    JsAstLoopCaptureProbe probe = {scope, 0, false};
    js_ast_probe_loop_capture(initialization, &probe);
    js_ast_probe_loop_capture(test, &probe);
    js_ast_probe_loop_capture(update, &probe);
    js_ast_probe_loop_capture(body, &probe);
    return probe.captures_loop_lexical;
}

struct JsAstActivationScan {
    NameScope* scopes[64];
    uint16_t scope_count, slots, scratch_used, scratch;
    bool primitive_only, supported, has_loop;
};

static void js_ast_activation_scope(JsAstActivationScan* scan, NameScope* scope) {
    if (!scope || !scan->supported) return;
    for (uint16_t i = 0; i < scan->scope_count; i++) if (scan->scopes[i] == scope) return;
    // bound optimization metadata; larger definitions retain their ordinary live cells.
    if (scan->scope_count == 64 || !name_scope_plan_binding_slots(scope) ||
            scope->binding_slot_count > 256 - scan->slots) { scan->supported = false; return; }
    scan->scopes[scan->scope_count++] = scope;
    scan->slots += (uint16_t)scope->binding_slot_count;
}

static void js_ast_scan_activation(JsAstNode* node, void* opaque) {
    auto* scan = (JsAstActivationScan*)opaque;
    if (!node || !scan->supported) return;
    switch (node->node_type) {
    case AST_NODE_IDENT:
        if (scan->primitive_only) {
            NameEntry* entry = ((JsIdentifierNode*)node)->entry;
            bool local = false;
            for (uint16_t i = 0; entry && i < scan->scope_count; i++) local |= entry->scope == scan->scopes[i];
            if (!local) { scan->supported = false; return; }
        }
        break;
    case AST_NODE_NULL: case AST_NODE_LITERAL:
    case AST_NODE_UNARY: case AST_NODE_BINARY: case AST_NODE_ASSIGN:
    case AST_NODE_EXPR_STMT: case AST_NODE_VAR_STAM: case AST_NODE_VARIABLE_DECLARATOR:
    case AST_NODE_RETURN_STAM: case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM:
    case AST_NODE_SEQ: case AST_NODE_CONDITIONAL_EXPR:
    case JS_AST_NODE_LABELED_STATEMENT: break;
    case AST_NODE_BLOCK: js_ast_activation_scope(scan, ((JsBlockNode*)node)->vars); break;
    case AST_NODE_LOOP:
        scan->has_loop = true;
        js_ast_activation_scope(scan, ((AstLoopControlNode*)node)->vars); break;
    case AST_NODE_IF_EXPR:
        js_ast_activation_scope(scan, ((JsIfNode*)node)->consequent_vars);
        js_ast_activation_scope(scan, ((JsIfNode*)node)->alternate_vars); break;
    case AST_NODE_CALL_EXPR: case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR:
    case AST_NODE_NEW_EXPR: case AST_NODE_ARRAY: case AST_NODE_MAP: case AST_NODE_PROPERTY:
    case AST_NODE_KEY_EXPR: case AST_NODE_SPREAD: case AST_NODE_RAISE_STAM:
    case JS_AST_NODE_TEMPLATE_LITERAL: case JS_AST_NODE_TEMPLATE_ELEMENT:
    case JS_AST_NODE_TAGGED_TEMPLATE: case JS_AST_NODE_REGEX:
        if (!scan->primitive_only) break;
        [[fallthrough]];
    default: scan->supported = false; return;
    }
    // The callee and nested arguments can each use the remaining window.
    // Unplanned and spread calls reserve their own roots.
    uint32_t needed = node->node_type == AST_NODE_BINARY ? 2 : 0;
    if (node->node_type == AST_NODE_CALL_EXPR || node->node_type == AST_NODE_NEW_EXPR) {
        auto* call = (JsCallNode*)node;
        if (call->interp_call_shape_planned && !call->interp_has_spread_args)
            needed = call->interp_source_argc;
    }
    if (needed + scan->scratch_used > 256) { scan->supported = false; return; }
    scan->scratch_used += (uint16_t)needed;
    if (scan->scratch_used > scan->scratch) scan->scratch = scan->scratch_used;
    js_ast_visit_children(node, js_ast_scan_activation, scan);
    scan->scratch_used -= (uint16_t)needed;
}

static void js_ast_plan_activation(AstFuncNode* function) {
    if (!function->vars || function->vars->js_activation_owner ||
            function->is_async || function->is_generator) return;
    JsAstFunctionFacts facts = js_ast_definition_facts(function);
    if (facts.has_non_simple_params || facts.has_direct_eval || facts.observes_direct_eval ||
            facts.has_with || facts.has_direct_super_call || facts.has_lexical_super_call ||
            (facts.observations & JS_AST_OBSERVES_ARGUMENTS)) return;
    JsAstActivationScan scan = {};
    scan.primitive_only = !(function->vars->strict || function->has_use_strict_directive);
    scan.supported = !scan.primitive_only || !facts.observations;
    js_ast_activation_scope(&scan, function->vars);
    js_ast_scan_activation(function->body, &scan);
    if (!scan.supported || !scan.slots || scan.slots + scan.scratch > 256) return;
    int parameter = 0;
    for (AstNode* node = function->params; node; node = node->next, parameter++) {
        if (node->node_type != AST_NODE_IDENT) return;
        NameEntry* entry = ((JsIdentifierNode*)node)->entry;
        if (!entry || entry->scope != function->vars || entry->slot != parameter) return;
    }
    // primitive-only bodies cannot call user code or expose a sloppy activation.
    if (scan.primitive_only) {
        for (uint16_t i = 0; i < scan.scope_count; i++) for (NameEntry* entry = scan.scopes[i]->first;
                entry; entry = entry->next) if (entry->is_annex_b_companion) return;
    }
    uint16_t base = 0;
    for (uint16_t i = 0; i < scan.scope_count; i++) {
        NameScope* scope = scan.scopes[i];
        scope->js_activation_owner = function->vars;
        scope->js_activation_base = base;
        base += (uint16_t)scope->binding_slot_count;
    }
    function->vars->js_activation_slots = scan.slots;
    function->vars->js_activation_scratch = scan.scratch;
    function->vars->js_activation_primitive_only = scan.primitive_only;
    function->vars->js_activation_has_loop = scan.has_loop;
}

bool js_ast_publish_extension_facts(AstNode* node, struct AstIndex* index) {
    if (!node || !index) return true;
    switch (node->node_type) {
    case AST_NODE_IDENT: {
        // publish the name exclusion once. The environment still owns its live slot.
        NameEntry* entry = ((JsIdentifierNode*)node)->entry;
        if (entry && entry->name && !entry->js_plain_name) {
            String* name = entry->name;
            entry->js_plain_name = !(name->len == 4 && !memcmp(name->chars, "this", 4)) &&
                !(name->len == 9 && !memcmp(name->chars, "arguments", 9));
        }
        return true;
    }
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR:
        js_ast_plan_activation((AstFuncNode*)node); return true;
    case AST_NODE_IF_EXPR: {
        JsIfNode* n = (JsIfNode*)node;
        return ast_index_publish_scope(index, n->consequent_vars) &&
            ast_index_publish_scope(index, n->alternate_vars);
    }
    case AST_NODE_CLASS_EXPR: return ast_index_publish_scope(index, ((JsClassNode*)node)->expression_scope);
    case AST_NODE_CATCH_CLAUSE: return ast_index_publish_scope(index, ((JsCatchNode*)node)->vars);
    case AST_NODE_MATCH_EXPR: return ast_index_publish_scope(index, ((JsSwitchNode*)node)->vars);
    case AST_NODE_LOOP: {
        auto* loop = (JsForNode*)node;
        if (loop->vars && !loop->vars->js_iteration_environment)
            loop->vars->js_iteration_environment = 1 + js_ast_loop_needs_per_iteration_env(
                loop->vars, loop->init, loop->test, loop->update, loop->body);
        return true;
    }
    case AST_NODE_FOR_OF_STAM: case AST_NODE_FOR_IN_STAM: {
        auto* loop = (JsForOfNode*)node;
        if (loop->vars && !loop->vars->js_iteration_environment)
            loop->vars->js_iteration_environment = 1 + js_ast_loop_needs_per_iteration_env(
                loop->vars, loop->init, loop->right, loop->left, loop->body);
        return ast_index_publish_scope(index, loop->vars);
    }
    default:
        return true;
    }
}

bool js_ast_simple_array_pattern(AstNode* node, int count) {
    if (!node || (node->node_type != AST_NODE_ARRAY_PATTERN && node->node_type != AST_NODE_ARRAY)) return false;
    int length = 0;
    for (AstNode* child = ((AstArrayNode*)node)->item; child; child = child->next, length++)
        if (child->node_type != AST_NODE_IDENT) return false;
    return count < 0 || length == count;
}

// A lexical pair declaration initializes local slots without observable
// reference resolution. Defaults, elisions, rest and assignment stay generic.
AstNode* js_ast_lexical_pair(JsForOfNode* loop) {
    if (!loop || !loop->declares_binding || loop->is_await || !loop->vars ||
            loop->node_type != AST_NODE_FOR_OF_STAM || !js_ast_simple_array_pattern(loop->left, 2)) return NULL;
    AstNode* first = ((AstArrayNode*)loop->left)->item;
    for (AstNode* node = first; node; node = node->next) {
        NameEntry* entry = ((JsIdentifierNode*)node)->entry;
        if (!entry || !entry->is_lexical || entry->scope != loop->vars) return NULL;
    }
    return first;
}

JsAstNode* js_ast_pattern_reference_target(JsAstNode* pattern) {
    if (pattern && pattern->node_type == AST_NODE_ASSIGN_PATTERN)
        pattern = ((JsAssignmentPatternNode*)pattern)->left;
    return pattern && (pattern->node_type == AST_NODE_IDENT ||
        pattern->node_type == AST_NODE_MEMBER_EXPR ||
        pattern->node_type == AST_NODE_INDEX_EXPR) ? pattern : NULL;
}

JsAstNode* js_ast_parameter_pattern(JsAstNode* parameter) {
    return parameter && parameter->node_type == (int)TS_AST_NODE_PARAMETER
        ? ((TsParameterNode*)parameter)->pattern : parameter;
}

JsAstNode* js_ast_parameter_default_value(JsAstNode* parameter) {
    if (!parameter) return NULL;
    if (parameter->node_type == (int)TS_AST_NODE_PARAMETER)
        return ((TsParameterNode*)parameter)->default_value;
    return parameter->node_type == AST_NODE_ASSIGN_PATTERN
        ? ((JsAssignmentPatternNode*)parameter)->right : NULL;
}

JsIdentifierNode* js_ast_parameter_binding_identifier(JsAstNode* parameter) {
    parameter = js_ast_parameter_pattern(parameter);
    if (!parameter) return NULL;
    if (parameter->node_type == AST_NODE_IDENT) {
        return (JsIdentifierNode*)parameter;
    }
    if (parameter->node_type == AST_NODE_ASSIGN_PATTERN) {
        return js_ast_parameter_binding_identifier(
            ((JsAssignmentPatternNode*)parameter)->left);
    }
    if (parameter->node_type == AST_NODE_REST_ELEMENT ||
            parameter->node_type == AST_NODE_SPREAD) {
        return js_ast_parameter_binding_identifier(
            ((JsSpreadElementNode*)parameter)->argument);
    }
    return NULL;
}

static bool js_ast_parameter_has_expression(JsAstNode* parameter, void*) {
    if (!parameter) return false;
    if (js_ast_parameter_default_value(parameter)) return true;
    parameter = js_ast_parameter_pattern(parameter);
    // computed binding keys execute in the parameter environment even without defaults.
    if (parameter->node_type == AST_NODE_MAP_PATTERN) {
        for (JsAstNode* property = ((JsObjectPatternNode*)parameter)->properties;
                property; property = property->next) {
            if (property->node_type == AST_NODE_PROPERTY &&
                    ((JsPropertyNode*)property)->computed) return true;
        }
    }
    return js_ast_any_binding_pattern_child(parameter,
        js_ast_parameter_has_expression, NULL);
}

static bool js_ast_parameter_names_equal(JsAstNode* left, JsAstNode* right) {
    JsIdentifierNode* left_id = js_ast_parameter_binding_identifier(left);
    JsIdentifierNode* right_id = js_ast_parameter_binding_identifier(right);
    return left_id && right_id && left_id->name && right_id->name &&
        left_id->name->len == right_id->name->len &&
        memcmp(left_id->name->chars, right_id->name->chars,
            left_id->name->len) == 0;
}

static JsIdentifierNode* js_ast_collect_parameter_facts(JsAstNode* parameters,
        JsAstFunctionFacts& facts) {
    JsIdentifierNode* duplicate = NULL;
    facts.formal_length = -1;
    int formal_count = 0;
    bool formal_ended = false;
    for (JsAstNode* parameter = parameters; parameter;
            parameter = parameter->next) {
        JsAstNode* pattern = js_ast_parameter_pattern(parameter);
        JsAstNode* default_value = js_ast_parameter_default_value(parameter);
        facts.parameter_count++;
        if (!formal_ended) {
            bool ends_formal_length =
                pattern->node_type == AST_NODE_REST_ELEMENT ||
                pattern->node_type == AST_NODE_SPREAD || default_value;
            if (ends_formal_length) {
                facts.formal_length = formal_count;
                formal_ended = true;
            } else {
                formal_count++;
            }
        }
        if (!facts.has_parameter_expressions)
            facts.has_parameter_expressions = js_ast_parameter_has_expression(parameter, NULL);
        if (default_value || pattern->node_type != AST_NODE_IDENT) {
            facts.has_non_simple_params = true;
        }
        for (JsAstNode* later = parameter->next; later;
                later = later->next) {
            if (js_ast_parameter_names_equal(parameter, later)) {
                facts.has_duplicate_param_names = true;
                duplicate = js_ast_parameter_binding_identifier(later);
                break;
            }
        }
    }
    return duplicate;
}

static JsAstFunctionFacts js_ast_analyze_function(const JsFunctionNode* function,
        JsIdentifierNode** duplicate) {
    JsAstFunctionFacts facts = js_ast_collect_function_facts(function->params, function->body);
    JsIdentifierNode* repeated = js_ast_collect_parameter_facts(function->params, facts);
    if (duplicate) *duplicate = repeated;
    facts.complete = true;
    return facts;
}

JsIdentifierNode* js_ast_analyze_definition(JsFunctionNode* function) {
    JsIdentifierNode* duplicate = NULL;
    function->js_facts = js_ast_analyze_function(function, &duplicate);
    return duplicate;
}

JsAstFunctionFacts js_ast_definition_facts(const JsFunctionNode* function) {
    if (!function) return {};
    if (function->js_facts.complete) return function->js_facts;
    return js_ast_analyze_function(function, NULL);
}

// A suspension is lowered into this body when it descends from it with no
// function boundary in between. The indexed owner is the usual answer, but its
// span-based recovery pulls a computed class-member key into the *method's*
// function even though the key is a child of the member and is evaluated in the
// enclosing scope. Trusting structure as well charges that key's `await` to the
// function that actually evaluates it.
static bool js_ast_suspension_is_lowered_here(const AstIndex* index,
        AstNodeId node_id, AstNodeId root_id) {
    AstNodeId id = node_id;
    AstNode* from = NULL;
    while (id != AST_NODE_ID_INVALID && id != root_id) {
        AstNode* node = index->nodes[id];
        if (from && ast_index_node_is_function(node)) {
            // A computed method key is an AST child of the method node, yet it
            // is evaluated — and lowered — in the enclosing scope. The walk
            // passes through that one edge instead of stopping at it; every
            // other function edge ends the search.
            if (node->node_type != AST_NODE_METHOD ||
                    ((AstMethodNode*)node)->key != from) {
                return false;
            }
        }
        from = node;
        id = ast_index_parent_id(index, id);
    }
    return id == root_id;
}

bool js_ast_index_can_suspend(const AstIndex* index, AstNodeId root_id,
        AstNodeId begin_id, AstNodeId end_id, JsSuspensionKind kind) {
    if (!index || root_id == AST_NODE_ID_INVALID || begin_id == AST_NODE_ID_INVALID ||
            end_id == AST_NODE_ID_INVALID) {
        return false;
    }
    AstFunctionId owner = index->owner_functions[root_id];
    for (uint32_t i = begin_id; i < end_id; i++) {
        AstNode* node = index->nodes[i];
        if (!node) continue;
        bool suspends = kind == JS_SUSPENSION_YIELD
            ? node->node_type == AST_NODE_YIELD
            : node->node_type == AST_NODE_AWAIT ||
              (node->node_type == AST_NODE_FOR_OF_STAM &&
               ((JsForOfNode*)node)->is_await);
        if (!suspends) continue;
        if (index->owner_functions[i] == owner ||
                js_ast_suspension_is_lowered_here(index, i, root_id)) return true;
    }
    return false;
}

// Check if an expression subtree contains an optional chain (?.),
// meaning the result may be undefined due to short-circuiting.
bool js_ast_has_optional_chain(JsAstNode* node) {
    if (!node) return false;
    if (node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR) {
        JsMemberNode* m = (JsMemberNode*)node;
        if (m->optional) return true;
        return js_ast_chain_continues(node, m->object) && js_ast_has_optional_chain(m->object);
    }
    if (node->node_type == AST_NODE_CALL_EXPR) {
        JsCallNode* c = (JsCallNode*)node;
        if (c->optional) return true;
        return js_ast_chain_continues(node, c->callee) && js_ast_has_optional_chain(c->callee);
    }
    return false;
}

bool js_ast_is_proto_literal_key(JsAstNode* key) {
    if (!key) return false;
    if (key->node_type == AST_NODE_IDENT) {
        JsIdentifierNode* id = (JsIdentifierNode*)key;
        return id->name && id->name->len == 9 &&
            memcmp(id->name->chars, "__proto__", 9) == 0;
    }
    if (key->node_type == AST_NODE_LITERAL) {
        JsLiteralNode* literal = (JsLiteralNode*)key;
        String* value = literal->literal_type == AST_LITERAL_STRING ?
            literal->value.string_value : NULL;
        return value && value->len == 9 &&
            memcmp(value->chars, "__proto__", 9) == 0;
    }
    return false;
}

bool js_ast_property_is_proto_setter(const JsPropertyNode* property) {
    return property && !property->computed && !property->method &&
        !property->is_getter && !property->is_setter && !property->shorthand &&
        property->key && property->value && property->key != property->value &&
        js_ast_is_proto_literal_key(property->key);
}
