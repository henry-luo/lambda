// Patterns, statement completions and control flow.
#include "js_interp_internal.hpp"
#include "js_execution_internal.hpp"
#include <limits.h>
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "js_exec_profile.h"
#include "../runtime/heap_api.h"
#include "../runtime/module_registry.h"
#include "lib/alloca.h"
#include "lib/log.h"

static inline void js_interp_count_backedge(uint32_t* backedges) {
    if (js_active_runtime_state && js_runtime_state.test262_agent &&
            js_runtime_state.test262_agent->member) js_agent_checkpoint();
    if (backedges) fn_promotion_count(backedges);
}

static bool js_interp_completion_targets_active_label(
        const JsInterpCompletion* completion, const JsInterpFrame* frame) {
    if (!completion || completion->label_len == 0) return true;
    return frame && frame->active_label &&
        completion->label_len == frame->active_label_len &&
        memcmp(completion->label, frame->active_label,
            (size_t)completion->label_len) == 0;
}

static void js_interp_set_parameter_pattern_tdz(JsInterpFrame* frame,
        JsAstNode* pattern);

static void js_interp_set_parameter_pattern_tdz_child(JsAstNode* child,
        void* opaque) {
    js_interp_set_parameter_pattern_tdz((JsInterpFrame*)opaque, child);
}

static void js_interp_set_parameter_pattern_tdz(JsInterpFrame* frame,
        JsAstNode* pattern) {
    if (!frame || !pattern) return;
    if (pattern->node_type == AST_NODE_IDENT) {
        JsIdentifierNode* identifier = (JsIdentifierNode*)pattern;
        NameEntry* entry = identifier->entry ? identifier->entry
            : js_interp_find_binding(frame, identifier->name);
        JsInterpEnv* env = entry ? js_interp_find_binding_env(frame->env, entry) : NULL;
        if (env && entry->slot >= 0 && (uint32_t)entry->slot < env->slot_count) {
            js_interp_binding_slot_store(env, entry,
                (Item){.item = ITEM_JS_TDZ});
        }
        return;
    }
    js_ast_visit_binding_pattern_children(pattern,
        js_interp_set_parameter_pattern_tdz_child, frame);
}

void js_interp_prepare_parameter_tdz(JsInterpFrame* frame,
        JsFunctionNode* function) {
    // FunctionDeclarationInstantiation creates every formal binding before
    // evaluating defaults, but only initializes them left-to-right. Keep later
    // parameter names in TDZ rather than the scope's ordinary `undefined`.
    for (JsAstNode* param = function ? (JsAstNode*)function->params : NULL;
            param; param = (JsAstNode*)param->next) {
        js_interp_set_parameter_pattern_tdz(frame, param);
    }
}

static JsInterpCompletion js_interp_finish_array_binding(Item iterator,
        bool iterator_done, JsInterpCompletion completion) {
    if (iterator_done) return completion;
    RootFrame roots(1);
    Rooted<Item> completion_root(roots, completion.value);
    Item closed = js_interp_iterator_close(iterator, completion_root.get());
    // IteratorClose retains a pre-existing throw, even when `.return()` fails.
    if (completion.kind == JS_INTERP_THROW) {
        completion.value = completion_root.get();
        return completion;
    }
    if (item_is_error(closed)) return js_interp_throw(closed);
    completion.value = completion_root.get();
    return completion;
}

bool js_interp_is_anonymous_function_definition(JsAstNode* initializer) {
    return initializer && (initializer->node_type == AST_NODE_FUNC_EXPR ||
        initializer->node_type == AST_NODE_ARROW_FUNC ||
        initializer->node_type == AST_NODE_CLASS_EXPR);
}

void js_interp_infer_binding_name(JsAstNode* target,
        JsAstNode* initializer, Item value) {
    if (!target || target->node_type != AST_NODE_IDENT) return;
    if (!js_interp_is_anonymous_function_definition(initializer)) return;
    JsIdentifierNode* identifier = (JsIdentifierNode*)target;
    // NamedEvaluation retains an explicit source-level name when present.
    js_interp_named_function(value, js_interp_name_key(identifier->name));
}

static JsInterpCompletion js_interp_write_pattern_assignment_target(
        JsInterpFrame* frame, JsAstNode* target, Item value) {
    RootFrame roots(2);
    Rooted<Item> object_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    JsInterpReference reference;
    // Assignment patterns accept property references where declarations only
    // permit bindings; use the ordinary reference path to retain setter and
    // computed-key semantics.
    JsInterpCompletion resolved = js_interp_eval_reference(frame, target, &reference,
        object_root.home(), key_root.home());
    if (resolved.kind != JS_INTERP_NORMAL) return resolved;
    Item stored = js_interp_reference_write(frame, &reference, value, false);
    return js_interp_result(stored);
}

JsInterpCompletion js_interp_bind_pattern(JsInterpFrame* frame,
        JsAstNode* pattern, Item input, bool initialize,
        const JsInterpReference* pre_reference) {
    if (!pattern) return js_interp_throw(js_throw_type_error("missing binding pattern"));
    switch (pattern->node_type) {
    case AST_NODE_IDENT: {
        JsIdentifierNode* identifier = (JsIdentifierNode*)pattern;
        if (pre_reference) {
            Item stored = js_interp_reference_write(frame, pre_reference, input, initialize);
            return js_interp_result(stored);
        }
        // Parameter patterns are built before their bindings are registered,
        // so their identifier node can retain a null pre-binding lookup.
        NameEntry* entry = identifier->entry ? identifier->entry
            : js_interp_find_binding(frame, identifier->name);
        Item stored = js_interp_write_binding(frame, entry,
            identifier->name, input, initialize);
        return js_interp_result(stored);
    }
    case AST_NODE_ASSIGN_PATTERN: {
        JsAssignmentPatternNode* assignment = (JsAssignmentPatternNode*)pattern;
        RootFrame roots(1);
        Rooted<Item> value_root(roots, input);
        if (js_interp_is_undefined(value_root.get())) {
            JsInterpCompletion fallback = js_interp_eval(frame,
                (JsAstNode*)assignment->right);
            if (fallback.kind != JS_INTERP_NORMAL) return fallback;
            value_root.set(fallback.value);
            js_interp_infer_binding_name((JsAstNode*)assignment->left,
                (JsAstNode*)assignment->right, value_root.get());
        }
        return js_interp_bind_pattern(frame, (JsAstNode*)assignment->left,
            value_root.get(), initialize, pre_reference);
    }
    case AST_NODE_REST_ELEMENT:
    case AST_NODE_REST_PROPERTY: {
        // A direct rest parameter receives its already-materialized array;
        // array/object patterns consume their rest member in their own case.
        JsSpreadElementNode* rest = (JsSpreadElementNode*)pattern;
        return js_interp_bind_pattern(frame, (JsAstNode*)rest->argument,
            input, initialize);
    }
    case AST_NODE_ARRAY_PATTERN: {
        JsArrayPatternNode* array = (JsArrayPatternNode*)pattern;
        RootFrame roots(5);
        Rooted<Item> source_root(roots, input);
        Rooted<Item> iterator_root(roots, ItemNull);
        Rooted<Item> value_root(roots, ItemNull);
        Rooted<Item> reference_object_root(roots, ItemNull);
        Rooted<Item> reference_key_root(roots, ItemNull);
        // Binding patterns consume iterators one entry at a time. Materializing
        // first both starts generators too eagerly and misses IteratorClose.
        iterator_root.set(js_interp_get_iterator(source_root.get()));
        if (item_is_error(iterator_root.get())) return js_interp_throw(iterator_root.get());
        bool iterator_done = false;
        for (JsAstNode* element = (JsAstNode*)array->elements; element;
                element = (JsAstNode*)element->next) {
            if (element->node_type == AST_NODE_NULL) {
                if (iterator_done) continue;
                value_root.set(js_interp_iterator_step(iterator_root.get(), false));
                if (item_is_error(value_root.get())) {
                    // IteratorStep's own abrupt completion is not closed.
                    return js_interp_throw(value_root.get());
                }
                iterator_done = value_root.get().item == JS_ITER_DONE_SENTINEL;
                continue;
            }
            bool rest = element->node_type == AST_NODE_REST_ELEMENT ||
                element->node_type == AST_NODE_SPREAD;
            JsAstNode* target = rest ? (JsAstNode*)((JsSpreadElementNode*)element)->argument : element;
            JsAstNode* reference_target = initialize ? NULL : js_ast_pattern_reference_target(target);
            JsInterpReference reference = {};
            // Resolve before IteratorStep, but defer ToPropertyKey until PutValue.
            if (reference_target) {
                JsInterpCompletion resolved = js_interp_eval_reference(frame, reference_target,
                    &reference, reference_object_root.home(), reference_key_root.home(), true);
                if (resolved.kind != JS_INTERP_NORMAL)
                    return js_interp_finish_array_binding(iterator_root.get(), iterator_done, resolved);
            }
            if (rest) {
                value_root.set(iterator_done ? js_interp_array_new(0)
                    : js_interp_iterator_collect_rest(iterator_root.get()));
                if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
                iterator_done = true;
            } else if (iterator_done) {
                value_root.set(make_js_undefined());
            } else {
                value_root.set(js_interp_iterator_step(iterator_root.get()));
                if (item_is_error(value_root.get())) {
                    // IteratorStep failures bypass IteratorClose.
                    return js_interp_throw(value_root.get());
                }
                if (value_root.get().item == JS_ITER_DONE_SENTINEL) {
                    iterator_done = true;
                    value_root.set(make_js_undefined());
                }
            }
            JsInterpCompletion bound = js_interp_bind_pattern(frame, target,
                value_root.get(), initialize, reference_target ? &reference : NULL);
            if (rest || bound.kind != JS_INTERP_NORMAL) {
                return js_interp_finish_array_binding(iterator_root.get(), iterator_done, bound);
            }
        }
        return js_interp_finish_array_binding(iterator_root.get(), iterator_done,
            js_interp_normal(make_js_undefined()));
    }
    case AST_NODE_MAP_PATTERN: {
        JsObjectPatternNode* object = (JsObjectPatternNode*)pattern;
        int property_count = 0;
        JsSpreadElementNode* rest = NULL;
        for (JsAstNode* property = (JsAstNode*)object->properties; property;
                property = (JsAstNode*)property->next) {
            if (property->node_type == AST_NODE_REST_PROPERTY) {
                rest = (JsSpreadElementNode*)property;
            } else if (property->node_type == AST_NODE_PROPERTY) {
                property_count++;
            } else {
                return js_interp_throw(js_throw_type_error("invalid object binding pattern"));
            }
        }
        RootFrame roots(5);
        Rooted<Item> source_root(roots, input);
        Rooted<Item> key_root(roots, ItemNull);
        Rooted<Item> value_root(roots, ItemNull);
        Rooted<Item> reference_object_root(roots, ItemNull);
        Rooted<Item> reference_key_root(roots, ItemNull);
        // Empty object patterns still perform RequireObjectCoercible before
        // binding any properties, matching the shared MIR lowering path.
        source_root.set(js_interp_coercible(source_root.get()));
        if (item_is_error(source_root.get())) return js_interp_throw(source_root.get());
        RootSpan excluded_roots(property_count > 0 ? (size_t)property_count : 0);
        Item* excluded = property_count > 0 ? (Item*)(void*)excluded_roots.words() : NULL;
        int excluded_count = 0;
        for (JsAstNode* property = (JsAstNode*)object->properties; property;
                property = (JsAstNode*)property->next) {
            if (property->node_type == AST_NODE_REST_PROPERTY) continue;
            JsPropertyNode* pair = (JsPropertyNode*)property;
            if (!pair->computed && pair->key && pair->key->node_type == AST_NODE_IDENT) {
                key_root.set(js_interp_name_key(((JsIdentifierNode*)pair->key)->name));
            } else {
                JsInterpCompletion key = js_interp_eval(frame, (JsAstNode*)pair->key);
                if (key.kind != JS_INTERP_NORMAL) return key;
                key_root.set(js_interp_property_key_value(key.value));
            }
            if (item_is_error(key_root.get())) return js_interp_throw(key_root.get());
            excluded[excluded_count++] = key_root.get();
            JsInterpReference reference = {};
            const JsInterpReference* pre_reference = NULL;
            JsAstNode* reference_target = js_ast_pattern_reference_target(
                (JsAstNode*)pair->value);
            if (reference_target) {
                // Object binding resolves its target before GetV, preserving
                // `with` and Proxy environment lookup order.
                JsInterpCompletion resolved = js_interp_eval_reference(frame,
                    reference_target, &reference, reference_object_root.home(),
                    reference_key_root.home(), true);
                if (resolved.kind != JS_INTERP_NORMAL) return resolved;
                pre_reference = &reference;
            }
            value_root.set(js_interp_property_read(source_root.get(), key_root.get()));
            if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
            JsInterpCompletion bound = js_interp_bind_pattern(frame,
                (JsAstNode*)pair->value, value_root.get(), initialize, pre_reference);
            if (bound.kind != JS_INTERP_NORMAL) return bound;
        }
        if (!rest) return js_interp_normal(make_js_undefined());
        value_root.set(js_interp_host->object_copy(js_interp_host->state, ItemNull,
                source_root.get(), excluded, excluded_count));
        if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
        return js_interp_bind_pattern(frame, (JsAstNode*)rest->argument,
            value_root.get(), initialize);
    }
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR: {
        if (pre_reference) {
            Item stored = js_interp_reference_write(frame, pre_reference, input, false);
            return js_interp_result(stored);
        }
        return js_interp_write_pattern_assignment_target(frame, pattern, input);
    }
    default:
        return js_interp_throw(js_throw_type_error("unsupported binding pattern"));
    }
}

JsInterpCompletion js_interp_exec_list(JsInterpFrame* frame, JsAstNode* node) {
    JsInterpCompletion result = js_interp_normal(make_js_undefined());
    for (JsAstNode* current = node; current; current = (JsAstNode*)current->next) {
        result = js_interp_exec(frame, current);
        if (result.kind != JS_INTERP_NORMAL) return result;
    }
    return result;
}

static JsInterpCompletion js_interp_publish_annex_b_functions(JsInterpFrame* frame,
        NameScope* scope) {
    if (!frame || !scope || frame->strict) return js_interp_normal(make_js_undefined());
    for (NameEntry* lexical = scope->first; lexical; lexical = lexical->next) {
        AstNode* declaration = lexical->node;
        if (!lexical->is_lexical || !lexical->name || !declaration ||
                declaration->node_type != AST_NODE_FUNC) continue;
        NameEntry* outer = lexical->annex_b_outer_binding;
        if (!outer || js_interp_annex_b_publish_skipped(frame, outer)) continue;
        Item value = js_interp_binding_raw_value(frame, lexical);
        if (item_is_error(value)) return js_interp_throw(value);
        // publish Annex B functions to the predeclared var, bypassing the block and any inner with.
        JsInterpFrame target = *frame;
        JsInterpEnv* owner = js_interp_find_binding_env(frame->env, outer);
        if (owner) target.env = owner;
        Item stored = js_interp_write_binding(&target, outer, NULL, value, false);
        if (item_is_error(stored)) return js_interp_throw(stored);
    }
    return js_interp_normal(make_js_undefined());
}

static JsInterpCompletion js_interp_exec_scoped(JsInterpFrame* frame,
        NameScope* scope, JsAstNode* node, bool list = false) {
    auto execute = [node, list](JsInterpFrame* active) {
        return list ? js_interp_exec_list(active, node) : js_interp_exec(active, node);
    };
    if (!js_interp_scope_needs_environment(scope)) return execute(frame);
    if (js_interp_activation_scope(frame, scope)) {
        JsInterpCompletion initialized = js_interp_initialize_scope(frame, scope);
        return initialized.kind == JS_INTERP_NORMAL ? execute(frame) : initialized;
    }
    JsInterpEnvRoot env(js_interp_env_create(scope, frame->env));
    if (!env.registered) return js_interp_throw(ItemError);
    JsInterpFrame child = *frame;
    child.env = env.env;
    JsInterpCompletion initialized = js_interp_initialize_scope(&child, scope);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized;
    JsInterpCompletion result = execute(&child);
    return result.kind == JS_INTERP_NORMAL ? js_interp_publish_annex_b_functions(&child, scope) : result;
}

static JsInterpCompletion js_interp_exec_switch(JsInterpFrame* frame,
        JsSwitchNode* switched) {
    if (!switched) return js_interp_throw(ItemError);
    JsInterpEnv* env = js_interp_env_create(switched->vars, frame ? frame->env : NULL);
    JsInterpEnvRoot env_root(env);
    if (!env || !env_root.registered) return js_interp_throw(ItemError);
    JsInterpFrame switch_frame = *frame;
    switch_frame.env = env;
    JsInterpCompletion initialized = js_interp_initialize_scope(&switch_frame,
        switched->vars);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized;

    RootFrame roots(1);
    Rooted<Item> discriminant_root(roots, ItemNull);
    JsInterpCompletion discriminant = js_interp_eval(&switch_frame,
        (JsAstNode*)switched->discriminant);
    if (discriminant.kind != JS_INTERP_NORMAL) return discriminant;
    discriminant_root.set(discriminant.value);

    JsSwitchCaseNode* selected = NULL;
    JsSwitchCaseNode* default_case = NULL;
    for (JsSwitchCaseNode* candidate = (JsSwitchCaseNode*)switched->cases;
            candidate; candidate = (JsSwitchCaseNode*)candidate->next) {
        if (!candidate->test) {
            default_case = candidate;
            continue;
        }
        JsInterpCompletion test = js_interp_eval(&switch_frame,
            (JsAstNode*)candidate->test);
        if (test.kind != JS_INTERP_NORMAL) return test;
        if (js_strict_equal(discriminant_root.get(), test.value).item == b2it(true)) {
            selected = candidate;
            break;
        }
    }
    if (!selected) selected = default_case;
    if (!selected) return js_interp_normal(make_js_undefined());

    for (JsSwitchCaseNode* current = selected; current;
            current = (JsSwitchCaseNode*)current->next) {
        JsInterpCompletion completion = js_interp_exec_list(&switch_frame,
            (JsAstNode*)current->consequent);
        if (completion.kind == JS_INTERP_BREAK &&
                js_interp_completion_targets_active_label(&completion, &switch_frame)) {
            return js_interp_publish_annex_b_functions(&switch_frame, switched->vars);
        }
        if (completion.kind != JS_INTERP_NORMAL) return completion;
    }
    return js_interp_publish_annex_b_functions(&switch_frame, switched->vars);
}

static JsInterpCompletion js_interp_assign_iteration_head(JsInterpFrame* frame,
        JsAstNode* left, Item value, bool initialize) {
    if (!left) return js_interp_throw(ItemError);
    if (left->node_type == AST_NODE_VAR_STAM) {
        JsVariableDeclarationNode* declaration = (JsVariableDeclarationNode*)left;
        JsVariableDeclaratorNode* declarator = declaration->declarations &&
                declaration->declarations->node_type == AST_NODE_VARIABLE_DECLARATOR
            ? (JsVariableDeclaratorNode*)declaration->declarations : NULL;
        if (!declarator || declarator->next || !declarator->id) {
            return js_interp_throw(js_throw_type_error("unsupported iteration declaration"));
        }
        return js_interp_bind_pattern(frame, (JsAstNode*)declarator->id,
            value, initialize);
    }
    if (left->node_type == AST_NODE_ARRAY_PATTERN ||
            left->node_type == AST_NODE_MAP_PATTERN ||
            left->node_type == AST_NODE_ASSIGN_PATTERN) {
        return js_interp_bind_pattern(frame, left, value, initialize);
    }
    RootFrame roots(2);
    Rooted<Item> object_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    JsInterpReference reference;
    JsInterpCompletion resolved = js_interp_eval_reference(frame, left, &reference,
        object_root.home(), key_root.home());
    if (resolved.kind != JS_INTERP_NORMAL) return resolved;
    Item stored = js_interp_reference_write(frame, &reference, value, initialize);
    return js_interp_result(stored);
}

static bool js_interp_loop_continues(const JsInterpFrame* frame, const JsInterpCompletion& result) {
    return result.kind == JS_INTERP_NORMAL || (result.kind == JS_INTERP_CONTINUE &&
        js_interp_completion_targets_active_label(&result, frame));
}

static JsInterpCompletion js_interp_consume_break(const JsInterpFrame* frame, JsInterpCompletion result) {
    return result.kind == JS_INTERP_BREAK && js_interp_completion_targets_active_label(&result, frame)
        ? js_interp_normal(make_js_undefined()) : result;
}

static JsInterpCompletion js_interp_close_iteration(JsInterpFrame* frame, Item iterator,
        bool async, JsInterpCompletion result) {
    RootFrame roots(1);
    Rooted<Item> carried(roots, result.value);
    // IteratorClose must run even for a throw. A throw already in flight wins
    // over a failing return getter, call, await or result validation.
    Item raw = async ? js_async_iterator_record_close_result(iterator)
                     : js_interp_iterator_close(iterator, carried.get());
    bool await_return = async && !item_is_error(raw) && js_async_iterator_close_needs_await(raw);
    JsInterpCompletion close = await_return ? js_interp_await_value(frame, raw) : js_interp_result(raw);
    result.value = carried.get();
    if (result.kind == JS_INTERP_THROW) return result;
    if (close.kind != JS_INTERP_NORMAL) return close;
    if (await_return && !js_is_object_value(close.value))
        return js_interp_throw(js_throw_type_error("Iterator result is not an object"));
    return js_interp_consume_break(frame, result);
}

static JsInterpCompletion js_interp_exec_for_of(JsInterpFrame* frame,
        JsForOfNode* loop, bool is_for_in) {
    if (!loop) return js_interp_throw(ItemError);
    bool is_for_await = !is_for_in && loop->is_await;
    AstNode* pair = js_interp_hosted_bindings() || js_with_depth_active() ? NULL : js_ast_lexical_pair(loop);
    RootFrame roots(5);
    Rooted<Item> second_root(roots, ItemNull);
    uint64_t homes[2] = {};
    Rooted<Item> source_root(roots, ItemNull);
    Rooted<Item> iterator_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> for_in_object_root(roots, ItemNull);
    if (loop->init) {
        JsInterpCompletion initial = js_interp_eval(frame, (JsAstNode*)loop->init);
        if (initial.kind != JS_INTERP_NORMAL) return initial;
        value_root.set(initial.value);
        // Sloppy for-in permits `var name = value`. Its initializer writes
        // before the RHS is evaluated, including when the object is empty.
        if (is_for_in && loop->declares_binding) {
            JsInterpCompletion bound = js_interp_assign_iteration_head(frame,
                (JsAstNode*)loop->left, value_root.get(), false);
            if (bound.kind != JS_INTERP_NORMAL) return bound;
        }
    }
    // The loop declaration creates a TDZ before its RHS is evaluated.
    // This also supplies the outer record cloned for each lexical iteration.
    JsInterpEnv* env = js_interp_env_create(loop->vars, frame ? frame->env : NULL);
    JsInterpEnvRoot env_root(env);
    if (!env || !env_root.registered) return js_interp_throw(ItemError);
    JsInterpFrame header_frame = *frame;
    header_frame.env = env;
    JsInterpCompletion initialized = js_interp_initialize_scope(&header_frame, loop->vars);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized;
    JsInterpCompletion source = js_interp_eval(&header_frame, (JsAstNode*)loop->right);
    if (source.kind != JS_INTERP_NORMAL) return source;
    source_root.set(source.value);
    if (is_for_in) {
        for_in_object_root.set(source_root.get());
        source_root.set(js_interp_host->for_in_keys(source_root.get()));
        if (item_is_error(source_root.get())) return js_interp_throw(source_root.get());
    } else {
        iterator_root.set(is_for_await ? js_get_async_iterator(source_root.get())
            : js_interp_get_iterator(source_root.get()));
        if (item_is_error(iterator_root.get())) return js_interp_throw(iterator_root.get());
    }
    int64_t key_index = 0;
    int64_t key_count = is_for_in ? source_root.get().array->length : 0;
    bool has_per_iteration_lexical = loop->vars &&
        loop->vars->js_iteration_environment == 2;

    JsInterpFrame iteration = *frame;
    iteration.clear_label();
    for (;;) {
        bool direct_pair = false;
        if (is_for_in) {
            if (key_index == key_count) return js_interp_normal(make_js_undefined());
            // enumeration snapshots are internal, so guest Array iterators are never consulted.
            value_root.set(js_interp_array_at(source_root.get(), key_index++));
            if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
            Item live = js_interp_host->for_in_key_is_live(for_in_object_root.get(), value_root.get());
            if (item_is_error(live)) return js_interp_throw(live);
            if (!js_is_truthy(live)) continue;
        } else if (is_for_await) {
            Item raw_step = js_async_iterator_step_result(iterator_root.get());
            if (item_is_error(raw_step)) return js_interp_throw(raw_step);
            JsInterpCompletion step = js_interp_await_value(frame, raw_step);
            if (step.kind != JS_INTERP_NORMAL) return step;
            value_root.set(step.value);
            Item done = js_iterator_result_done(value_root.get());
            if (item_is_error(done)) return js_interp_throw(done);
            if (js_is_truthy(done)) return js_interp_normal(make_js_undefined());
            Item raw_value = js_iterator_result_value(value_root.get());
            if (item_is_error(raw_value)) return js_interp_throw(raw_value);
            value_root.set(raw_value);
        } else {
            Item first, second;
            direct_pair = pair && mvp_lmd_take_iterator_pair(iterator_root.get(), &first, &second);
            if (direct_pair) {
                // A fresh environment can collect. Own both scalar payloads
                // and both exact references before any binding is initialized.
                value_root.set(lambda_item_adopt_scalar_home(first, homes));
                second_root.set(lambda_item_adopt_scalar_home(second, homes + 1));
            } else {
                second_root.set(ItemNull);
                value_root.set(js_interp_iterator_step(iterator_root.get()));
            }
            if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
            if (value_root.get().item == JS_ITER_DONE_SENTINEL) {
                return js_interp_normal(make_js_undefined());
            }
        }
        if (has_per_iteration_lexical && !env_root.advance_iteration()) return js_interp_throw(ItemError);
#ifndef NDEBUG
        if (pair && has_per_iteration_lexical) js_pair_counts.cloned++;
#endif
        iteration.env = env_root.env;
        JsInterpCompletion result = js_interp_assign_iteration_head(&iteration,
            direct_pair ? pair : (JsAstNode*)loop->left, value_root.get(), loop->declares_binding);
        if (direct_pair && result.kind == JS_INTERP_NORMAL)
            result = js_interp_assign_iteration_head(&iteration, pair->next, second_root.get(), true);
        if (result.kind == JS_INTERP_NORMAL) result = js_interp_exec(&iteration, (JsAstNode*)loop->body);
        if (!js_interp_loop_continues(frame, result)) {
            return is_for_in ? js_interp_consume_break(frame, result) :
                js_interp_close_iteration(frame, iterator_root.get(), is_for_await, result);
        }
        // Only an enclosing loop may transfer after this iterator has left.
        js_interp_count_backedge(frame->handoff_backedges);
    }
}

static JsInterpCompletion js_interp_exec_declaration(JsInterpFrame* frame,
        JsVariableDeclarationNode* declaration) {
    for (JsAstNode* item = (JsAstNode*)declaration->declarations; item;
            item = (JsAstNode*)item->next) {
        if (item->node_type != AST_NODE_VARIABLE_DECLARATOR) {
            return js_interp_throw(js_throw_type_error("unsupported declaration pattern"));
        }
        JsVariableDeclaratorNode* declarator = (JsVariableDeclaratorNode*)item;
        if (!declarator->id) {
            return js_interp_throw(js_throw_type_error("unsupported declaration pattern"));
        }
        RootFrame roots(3);
        Rooted<Item> value_root(roots, make_js_undefined());
        Rooted<Item> reference_object_root(roots, ItemNull);
        Rooted<Item> reference_key_root(roots, ItemNull);
        JsInterpReference pre_reference = {};
        const JsInterpReference* resolved_reference = NULL;
        // `var x;` is declaration instantiation only: it must not overwrite a
        // prior global-property value. Var initializers are ordinary writes,
        // whereas lexical declarations initialize their TDZ cell here.
        if (declaration->kind == JS_VAR_VAR && !declarator->init) continue;
        if (declaration->kind == JS_VAR_VAR && declarator->init &&
                declarator->id->node_type == AST_NODE_IDENT) {
            JsInterpCompletion resolved = js_interp_eval_reference(frame,
                (JsAstNode*)declarator->id, &pre_reference,
                reference_object_root.home(), reference_key_root.home());
            if (resolved.kind != JS_INTERP_NORMAL) return resolved;
            resolved_reference = &pre_reference;
        }
        if (declarator->init) {
            String* inferred_name = declarator->id->node_type == AST_NODE_IDENT
                ? ((JsIdentifierNode*)declarator->id)->name : NULL;
            JsInterpCompletion initialized = js_interp_eval_initializer_with_binding_name(frame,
                (JsAstNode*)declarator->init, inferred_name);
            if (initialized.kind != JS_INTERP_NORMAL) return initialized;
            value_root.set(initialized.value);
            js_interp_infer_binding_name((JsAstNode*)declarator->id,
                (JsAstNode*)declarator->init, value_root.get());
        }
        JsInterpCompletion bound = js_interp_bind_pattern(frame,
            (JsAstNode*)declarator->id, value_root.get(),
            declaration->kind != JS_VAR_VAR, resolved_reference);
        if (bound.kind != JS_INTERP_NORMAL) return bound;
    }
    return js_interp_normal(make_js_undefined());
}

// The handler's environment stays rooted on the carrier across yield or await.
static JsInterpCompletion js_interp_exec_catch(JsInterpFrame* frame,
        JsCatchNode* handler, Item thrown) {
    if (!handler) return js_interp_throw(thrown);
    RootFrame roots(2);
    Rooted<Item> thrown_root(roots, thrown);
    JsInterpEnv* env = js_interp_env_create(handler->vars, frame ? frame->env : NULL);
    JsInterpEnvRoot env_root(env);
    if (!env || !env_root.registered) return js_interp_throw(ItemError);
    JsInterpFrame catch_frame = *frame;
    catch_frame.env = env;
    JsInterpCompletion initialized = js_interp_initialize_scope(&catch_frame,
        handler->vars);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized;
    if (handler->param) {
        Rooted<Item> payload_root(roots, js_interp_host->caught(thrown_root.get()));
        JsInterpCompletion bound = js_interp_bind_pattern(&catch_frame,
            (JsAstNode*)handler->param, payload_root.get(), true);
        if (bound.kind != JS_INTERP_NORMAL) return bound;
    }
    return handler->body ? js_interp_exec(&catch_frame, (JsAstNode*)handler->body)
        : js_interp_normal(make_js_undefined());
}

static JsInterpCompletion js_interp_exec_try(JsInterpFrame* frame, JsTryNode* tried) {
    RootFrame roots(2);
    Rooted<Item> completion_root(roots, ItemNull);
    Rooted<Item> statement_completion_root(roots, ItemNull);
    JsInterpCompletion completion = js_interp_exec(frame, (JsAstNode*)tried->block);
    completion_root.set(completion.value);
    if (completion.kind == JS_INTERP_THROW && tried->handler) {
        completion = js_interp_exec_catch(frame, (JsCatchNode*)tried->handler,
            completion_root.get());
        completion_root.set(completion.value);
    }
    if (tried->finalizer) {
        // A normally completing finally block keeps the try/catch value;
        // an empty `break;` or `continue;` out of it updates to undefined.
        if (frame->completion_home) {
            statement_completion_root.set((Item){.item = *frame->completion_home});
            *frame->completion_home = ITEM_JS_UNDEFINED;
        }
        JsInterpCompletion finalizer = js_interp_exec(frame,
            (JsAstNode*)tried->finalizer);
        if (finalizer.kind != JS_INTERP_NORMAL) {
            completion = finalizer;
            completion_root.set(completion.value);
        } else if (frame->completion_home) {
            *frame->completion_home = statement_completion_root.get().item;
        }
    }
    completion.value = completion_root.get();
    return completion;
}

// One loop cursor survives every trip. Only a lexical record retained by a
// closure or eval needs replacing. Transfer is legal at the test, never between
// a body and its update (D8.4.5).
static JsInterpCompletion js_interp_run_loop(JsInterpFrame* outer, JsInterpFrame* cursor,
        AstLoopControlNode* loop, JsInterpEnvRoot* captured) {
    JsInterpLoopHandoff handoff = {};
    bool transfer = js_interp_loop_handoff_begin(outer, loop, &handoff);
    if (transfer) cursor->handoff_backedges = handoff.backedges;
    cursor->clear_label();
    bool test_before_body = loop->form != LOOP_FORM_DO_WHILE;
    for (;;) {
        if (transfer) {
            JsInterpCompletion result;
            if (js_interp_loop_handoff_try(cursor, loop, &handoff, &result)) return result;
        }
        if (test_before_body && loop->test) {
            JsInterpCompletion test = js_interp_eval(cursor, (JsAstNode*)loop->test);
            if (test.kind != JS_INTERP_NORMAL) return test;
            if (!js_is_truthy(test.value)) return js_interp_normal(make_js_undefined());
        }
        test_before_body = true;
        JsInterpCompletion result = js_interp_exec(cursor, (JsAstNode*)loop->body);
        if (!js_interp_loop_continues(outer, result)) return js_interp_consume_break(outer, result);
        if (captured) {
            if (!captured->advance_iteration()) return js_interp_throw(ItemError);
            cursor->env = captured->env;
        }
        if (loop->update) {
            JsInterpCompletion update = js_interp_eval(cursor, (JsAstNode*)loop->update);
            if (update.kind != JS_INTERP_NORMAL) return update;
        }
        js_interp_count_backedge(cursor->handoff_backedges);
    }
}

static JsInterpCompletion js_interp_exec_loop(JsInterpFrame* frame, AstLoopControlNode* loop) {
    JsInterpFrame cursor = *frame;
    if (loop->form != LOOP_FORM_FOR_C) return js_interp_run_loop(frame, &cursor, loop, NULL);

    bool planned = js_interp_activation_scope(frame, loop->vars);
    JsInterpEnvRoot env(planned ? frame->env : js_interp_env_create(loop->vars, frame->env));
    if (!planned && !env.registered) return js_interp_throw(ItemError);
    cursor.env = env.env;
    JsInterpCompletion initialized = js_interp_initialize_scope(&cursor, loop->vars);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized;
    if (loop->init) {
        JsInterpCompletion init = loop->init->node_type == AST_NODE_VAR_STAM
            ? js_interp_exec(&cursor, (JsAstNode*)loop->init)
            : js_interp_eval(&cursor, (JsAstNode*)loop->init);
        if (init.kind != JS_INTERP_NORMAL) return init;
    }
    bool captured = loop->vars && loop->vars->js_iteration_environment == 2;
    if (captured) {
        // A closure in the initializer must keep the original header cells.
        if (!env.advance_iteration()) return js_interp_throw(ItemError);
        cursor.env = env.env;
    }
    return js_interp_run_loop(frame, &cursor, loop, captured ? &env : NULL);
}

JsInterpCompletion js_interp_exec(JsInterpFrame* frame, JsAstNode* node) {
    assert(js_interp_host);
    // D7.4.3: hosted AST callbacks must unwind the same explicit watchdog error.
    Item interrupt_status = js_interp_host->interrupt_status();
    if (item_is_error(interrupt_status)) return js_interp_throw(interrupt_status);
    if (!node) return js_interp_normal(make_js_undefined());
    if (frame && frame->completion_home) {
        switch (node->node_type) {
        case AST_NODE_IF_EXPR: case AST_NODE_LOOP: case AST_NODE_FOR_IN_STAM:
        case AST_NODE_FOR_OF_STAM: case AST_NODE_MATCH_EXPR: case AST_NODE_TRY_STAM:
        case JS_AST_NODE_WITH_STATEMENT:
            // UpdateEmpty(stmt, undefined): a control statement never exposes
            // the value of a statement that ran before it.
            *frame->completion_home = ITEM_JS_UNDEFINED;
            break;
        default:
            break;
        }
    }
    switch (node->node_type) {
    case AST_SCRIPT:
        return js_interp_exec_list(frame, (JsAstNode*)((JsProgramNode*)node)->body);
    case AST_NODE_BLOCK: {
        auto* block = (JsBlockNode*)node;
        return js_interp_exec_scoped(frame, block->vars, (JsAstNode*)block->statements, true);
    }
    case AST_NODE_EXPR_STMT: {
        const JsAstNode* previous = frame->discarded_expression;
        JsAstNode* expression = (JsAstNode*)((JsExpressionStatementNode*)node)->expression;
        // script/eval completion values are observable; function statement values are discarded.
        frame->discarded_expression = frame->completion_home ? NULL : expression;
        JsInterpCompletion value = js_interp_eval(frame,
            expression);
        frame->discarded_expression = previous;
        if (value.kind == JS_INTERP_NORMAL && frame && frame->completion_home) {
            *frame->completion_home = value.value.item;
        }
        return value;
    }
    case AST_NODE_VAR_STAM:
        return js_interp_exec_declaration(frame, (JsVariableDeclarationNode*)node);
    case AST_NODE_FUNC:
        // Declaration instantiation created the function before any statement
        // executed. Re-creating it here would change its observable identity.
        return js_interp_normal(make_js_undefined());
    case AST_NODE_IMPORT:
        // Module linking eagerly loads dependencies before body execution.
        // Reads stay live through the retained namespace binding plan.
        return js_interp_normal(make_js_undefined());
    case AST_NODE_EXPORT:
        return js_interp_exec_export(frame, (JsExportNode*)node);
    case AST_NODE_CLASS:
        return js_interp_eval_class(frame, (JsClassNode*)node, true);
    case JS_AST_NODE_WITH_STATEMENT: {
        JsWithStatementNode* with = (JsWithStatementNode*)node;
        RootFrame roots(1);
        Rooted<Item> object_root(roots, ItemNull);
        JsInterpCompletion object = js_interp_eval(frame, with->object);
        if (object.kind != JS_INTERP_NORMAL) return object;
        object_root.set(object.value);
        {
            if (js_interp_is_nullish(object_root.get()))
                return js_interp_throw(js_interp_host->fail(JS_INTERP_HOST_TYPE));
            object_root.set(js_interp_host->bind_this(js_interp_host->state, object_root.get(), false));
            if (item_is_error(object_root.get())) return js_interp_throw(object_root.get());
            JsInterpEnvRoot environment(js_interp_env_create(NULL, frame->env));
            if (!environment.env || !environment.registered) return js_interp_throw(ItemError);
            environment.env->binding_role = JS_INTERP_ENV_WITH_OBJECT;
            environment.env->with_object = object_root.get().item;
            JsInterpFrame child = *frame; child.env = environment.env;
            return with->body ? js_interp_exec(&child, with->body)
                : js_interp_normal(make_js_undefined());
        }
    }
    case JS_AST_NODE_LABELED_STATEMENT: {
        JsLabeledStatementNode* labeled = (JsLabeledStatementNode*)node;
        JsInterpFrame labeled_frame = *frame;
        labeled_frame.active_label = labeled->label;
        labeled_frame.active_label_len = labeled->label_len;
        bool directly_labels_iteration = labeled->body &&
            (labeled->body->node_type == AST_NODE_LOOP ||
             labeled->body->node_type == AST_NODE_FOR_OF_STAM ||
             labeled->body->node_type == AST_NODE_FOR_IN_STAM);
        JsInterpFrame body_frame = labeled_frame;
        if (!directly_labels_iteration) {
            // A label on a block must receive its break completion itself;
            // nested loops may only consume labels that directly annotate them.
            body_frame.clear_label();
        }
        JsInterpCompletion completion = js_interp_exec(&body_frame, labeled->body);
        return js_interp_consume_break(&labeled_frame, completion);
    }
    case AST_NODE_IF_EXPR: {
        JsIfNode* conditional = (JsIfNode*)node;
        JsInterpCompletion test = js_interp_eval(frame, (JsAstNode*)conditional->test);
        if (test.kind != JS_INTERP_NORMAL) return test;
        bool take_consequent = js_is_truthy(test.value);
        return js_interp_exec_scoped(frame, take_consequent
            ? conditional->consequent_vars : conditional->alternate_vars,
            (JsAstNode*)(take_consequent ? conditional->consequent
                : conditional->alternate));
    }
    case AST_NODE_LOOP:
        return js_interp_exec_loop(frame, (AstLoopControlNode*)node);
    case AST_NODE_MATCH_EXPR:
        return js_interp_exec_switch(frame, (JsSwitchNode*)node);
    case AST_NODE_FOR_OF_STAM:
        return js_interp_exec_for_of(frame, (JsForOfNode*)node, false);
    case AST_NODE_FOR_IN_STAM:
        return js_interp_exec_for_of(frame, (JsForOfNode*)node, true);
    case AST_NODE_TRY_STAM:
        return js_interp_exec_try(frame, (JsTryNode*)node);
    case AST_NODE_RETURN_STAM: {
        JsReturnNode* returned = (JsReturnNode*)node;
        // JSI7: `return f()` is an ordinary call. Node performs no tail-call
        // elimination, and an activation reused in place of a real call is
        // observable: an enclosing try/catch misses the callee's throw, its
        // finally runs before the callee, and unbounded recursion never grows
        // the native stack, so the JC23 guard never raises RangeError.
        JsInterpCompletion value = js_interp_eval(frame, (JsAstNode*)returned->value);
        if (value.kind == JS_INTERP_NORMAL && returned->value && frame &&
                frame->generator_state && frame->generator_state->is_async)
            value = js_interp_await_value(frame, value.value);
        return value.kind == JS_INTERP_NORMAL
            ? JsInterpCompletion{JS_INTERP_RETURN, value.value, NULL, 0} : value;
    }
    case AST_NODE_RAISE_STAM: {
        JsThrowNode* thrown = (JsThrowNode*)node;
        RootFrame roots(1);
        Rooted<Item> value_root(roots, ItemNull);
        JsInterpCompletion value = js_interp_eval(frame, (JsAstNode*)thrown->value);
        if (value.kind != JS_INTERP_NORMAL) return value;
        value_root.set(value.value);
        return js_interp_throw(js_interp_host->raise(value_root.get()));
    }
    case AST_NODE_BREAK_STAM:
    case AST_NODE_CONTINUE_STAM: {
        auto* control = (AstBreakContinueNode*)node;
        return {node->node_type == AST_NODE_BREAK_STAM ? JS_INTERP_BREAK : JS_INTERP_CONTINUE,
            make_js_undefined(), control->label, control->label_len};
    }
    default:
        return js_interp_eval(frame, node);
    }
}
