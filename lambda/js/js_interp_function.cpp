// Closures, function activations and suspended bodies.
#include "js_interp_internal.hpp"
#include "js_source_module.hpp"
#include "../runtime/activation.h"
#include "js_execution_internal.hpp"
#include <limits.h>
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "js_exec_profile.h"
#include "js_event_loop.h"
#include "../runtime/heap_api.h"
#include "../runtime/module_registry.h"
#include "../runtime/side_stack.h"
#include "lib/alloca.h"
#include "lib/log.h"

// Capturing an arrow or entering direct eval must retain a derived
// constructor's uninitialized `this`; reading `this` must resolve it instead.
Item js_interp_frame_this_binding(const JsInterpFrame* frame) {
    if (frame && frame->this_cell_env)
        return js_interp_host->parameter_cell((Item){.item = frame->this_cell_env->lexical_this}, ItemNull, false);
    return frame && frame->this_home ? (Item){.item = *frame->this_home}
        : js_get_lexical_this_binding();
}

Item js_interp_frame_store_this(JsInterpFrame* frame, Item value) {
    if (frame && frame->this_cell_env)
        return js_interp_host->parameter_cell((Item){.item = frame->this_cell_env->lexical_this}, value, true);
    if (!frame || !frame->this_home) return ItemError;
    *frame->this_home = value.item;
    return value;
}

Item js_interp_frame_this(const JsInterpFrame* frame) {
    Item value = js_interp_frame_this_binding(frame);
    return value.item == ITEM_JS_TDZ
        ? js_interp_host->fail(JS_INTERP_HOST_REFERENCE) : value;
}

Item js_interp_frame_new_target(const JsInterpFrame* frame) {
    if (!frame || !frame->new_target_home || *frame->new_target_home == 0) {
        return make_js_undefined();
    }
    return (Item){.item = *frame->new_target_home};
}

Item js_interp_frame_home_class(const JsInterpFrame* frame) {
    return frame && frame->home_class_home
        ? (Item){.item = *frame->home_class_home} : ItemNull;
}

Item js_interp_frame_constructor(const JsInterpFrame* frame) {
    if (frame && frame->class_constructor_home)
        return (Item){.item = *frame->class_constructor_home};
    // only the nearest function this-binding supplies a lexical super() owner.
    for (JsInterpEnv* env = frame ? frame->env : NULL; env; env = env->outer) {
        if (env->has_lexical_this)
            return env->private_home_class ? (Item){.item = env->private_home_class} : ItemNull;
    }
    return ItemNull;
}

bool js_interp_frame_initializer(const JsInterpFrame* frame) {
    return frame && ((frame->host_context & JS_INTERP_CALLER_INITIALIZER) ||
        (frame->active_function && js_fn_eval_initializer_context(frame->active_function)));
}

Item js_interp_initialize_body_vars(JsInterpEnv* body, JsInterpEnv* parameters) {
    if (!body || body == parameters) return make_js_undefined();
    for (NameEntry* entry = body->scope->first; entry; entry = entry->next) {
        if (!entry->is_js_body_var) continue;
        Item initial = entry->is_parameter
            ? js_interp_binding_slot_read(parameters, entry)
            : js_interp_name_equals(entry->name, "arguments") && parameters->arguments_object
                ? js_interp_arguments_read(parameters) : make_js_undefined();
        if (item_is_error(initial)) return initial;
        // shared initialization also writes through the canonical cells of a MIR activation.
        Item stored = js_interp_binding_slot_store(body, entry, initial);
        if (item_is_error(stored)) return stored;
    }
    return make_js_undefined();
}

static Item js_interp_initialize_function_parameters(JsInterpFrame* frame, JsFunction* function,
        Item callee, JsInterpEnv* env, Item* args, int arg_count) {
    RootFrame roots(2);
    Rooted<Item> callee_root(roots, callee), arguments_root(roots, ItemNull);
    // both tiers use the nearest owned function record for direct-eval context checks.
    if (env && env->scope == js_fn_ast_function(function)->vars)
        env->function_node = (AstNode*)js_fn_ast_function(function);
    if (!(function->flags & JS_FUNC_FLAG_ARROW) && js_fn_ast_uses_arguments(function)) {
        bool strict = (function->flags & JS_FUNC_FLAG_STRICT) != 0;
        bool mapped = !strict && js_fn_ast_has_simple_params(function);
        // Materialize before parameter defaults and keep it in the traced
        // activation record. Later nested calls therefore cannot replace an
        // AST function's lexical arguments binding through ambient state.
        arguments_root.set(js_interp_host->arguments_create(js_interp_host->state, callee_root.get(),
                args, arg_count, js_fn_ast_function(function), env, mapped));
        if (item_is_error(arguments_root.get())) return arguments_root.get();
        js_interp_env_arguments_store(env, arguments_root.get());
        env->function_node = (AstNode*)js_fn_ast_function(function);
        // mapped arguments and lexical access share the same owned cells.
        env->host_cells = mapped ? JS_INTERP_CELL_PARAMETERS : 0;
    }
    JsInterpCompletion initialized = js_interp_initialize_scope(frame,
        js_fn_ast_function(function)->vars, false);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized.value;
    initialized = js_interp_bind_named_function_expression_self(frame,
        function, callee_root.get());
    if (initialized.kind != JS_INTERP_NORMAL) return initialized.value;
    js_interp_prepare_parameter_tdz(frame, js_fn_ast_function(function));
    int index = 0;
    JsAstNode* params = (JsAstNode*)js_fn_ast_function(function)->params;
    if (params) {
        // D6.3.3: completed bindings own their values in the environment; this
        // exact root slot only carries the next parameter through MAY_GC work.
        RootFrame parameter_roots(1);
        Rooted<Item> value_root(parameter_roots, make_js_undefined());
        for (JsAstNode* param = params; param;
                param = (JsAstNode*)param->next) {
            // Match the former per-parameter frame: a prior binding is not
            // retained across allocation while materializing this rest array.
            value_root.set(make_js_undefined());
            if (param->node_type == AST_NODE_REST_ELEMENT) {
                value_root.set(js_interp_array_new(0));
                if (item_is_error(value_root.get())) return value_root.get();
                for (; index < arg_count; index++) {
                    Item argument = args ? args[index] : make_js_undefined();
                    Item pushed = js_interp_array_append(value_root.get(), argument);
                    if (item_is_error(pushed)) return pushed;
                }
            } else {
                value_root.set(index < arg_count && args ? args[index]
                    : make_js_undefined());
                index++;
            }
            frame->in_parameter_initializer = true;
            JsInterpCompletion bound = js_interp_bind_pattern(frame, param,
                value_root.get(), true);
            frame->in_parameter_initializer = false;
            if (bound.kind != JS_INTERP_NORMAL) return bound.value;
        }
    }
    return make_js_undefined();
}

static NameScope* js_interp_function_name_scope(const JsFunctionNode* function) {
    NameScope* scope = function && function->vars ? function->vars->parent : NULL;
    return scope && scope->is_function_name_scope ? scope : NULL;
}

Item js_interp_make_function(JsInterpFrame* frame, JsFunctionNode* function, uint32_t flags) {
    if (!frame || !function) return js_throw_type_error(flags & JS_FUNC_FLAG_METHOD
        ? "unsupported interpreted method form" : "unsupported interpreted function form");
    // Class evaluation already supplies a strict frame. Object methods inherit
    // their enclosing strictness and can also declare it in their own body.
    if (frame->strict || function->has_use_strict_directive) flags |= JS_FUNC_FLAG_STRICT;
    if (function->is_generator) flags |= JS_FUNC_FLAG_GENERATOR;
    if (function->is_async) flags |= function->is_generator ? JS_FUNC_FLAG_ASYNC_GEN : JS_FUNC_FLAG_ASYNC;
    if (function->is_arrow) flags |= JS_FUNC_FLAG_ARROW;
    NameScope* name_scope = js_interp_function_name_scope(function);
    JsInterpEnv* name_env = name_scope
        ? js_interp_env_create(name_scope, frame->env) : NULL;
    JsInterpEnvRoot name_env_root(name_env);
    if (name_scope && (!name_env || !name_env_root.registered)) return ItemError;
    JS_ROOTS(roots, result_root, js_new_interpreted_function_with_host(function, frame->script,
            name_env ? name_env : frame->env, flags,
            js_interp_host->global_this(js_interp_host->state),
            function->is_arrow ? js_interp_frame_this_binding(frame) : ItemNull,
            function->is_arrow ? js_interp_frame_new_target(frame) : ItemNull));
    if (item_is_error(result_root.get())) return result_root.get();
    auto* internal = (JsFunction*)result_root.get().function;
    if (!internal || !js_fn_ast_definition(internal)) return ItemError;
    if (function->is_arrow && js_interp_frame_initializer(frame)) {
        // only lexical arrows inherit field-initializer eval restrictions;
        // an ordinary nested function owns its arguments and eval context.
        JsCallableCode* code = js_fn_code_ensure(internal);
        if (code) code->eval_initializer_context = true;
    }
    if (name_scope) {
        NameEntry* self = name_scope->first;
        if (!self || !self->is_function_name_binding || self->slot < 0 ||
                (uint32_t)self->slot >= name_env->slot_count) return ItemError;
        js_interp_env_slot_store(name_env, self->slot, result_root.get());
    }
    const char* source_text = NULL;
    uint32_t source_length = 0;
    if (frame->script && js_function_source_span(frame->script->source,
            frame->script->source_length, function, &source_text, &source_length)) {
        Item source_item = js_make_string_len(source_text, (int)source_length);
        if (get_type_id(source_item) == LMD_TYPE_STRING)
            js_fn_code_ensure(internal)->source_text = it2s(source_item);
    }
    result_root.set(js_interp_host->wrap_function(js_interp_host->state, result_root.get()));
    if (name_scope && !item_is_error(result_root.get()))
        js_interp_env_slot_store(name_env, name_scope->first->slot, result_root.get());
    // The factory captured lexical this and new.target. Arrows also inherit
    // the surrounding method's home object for super property references.
    if (function->is_arrow && !item_is_error(result_root.get())) {
        Item home = js_interp_frame_home_class(frame);
        if (home.item != ItemNull.item && home.item != 0)
            js_set_function_home_class(Item{.function = (Function*)js_interp_function_record(result_root.get())}, home);
    }
    return result_root.get();
}

Item js_interp_make_field_initializer(JsInterpFrame* frame,
        JsFieldDefinitionNode* field, JsStaticBlockNode* block) {
    if (!frame || !frame->script || !frame->script->pool || (!block && (!field || !field->value))) {
        return ItemError;
    }
    JsFunctionNode* initializer = js_script_field_initializer_ensure(frame->script, field, block);
    if (!initializer) return ItemError;
    Item result = js_interp_make_function(frame, initializer,
        JS_FUNC_FLAG_METHOD | JS_FUNC_FLAG_STRICT);
    if (!item_is_error(result)) {
        // Instance fields run later, outside class evaluation, but retain the
        // same direct-eval early-error rules as a static field initializer.
        JsFunction* result_function = js_interp_function_record(result);
        JsCallableCode* code = js_fn_code_ensure(result_function);
        if (code) code->eval_initializer_context = true;
    }
    return result;
}

static JsBlockNode* js_interp_body_block(const AstFuncNode* definition) {
    return definition->body && definition->body->node_type == AST_NODE_BLOCK
        ? (JsBlockNode*)definition->body : NULL;
}

static bool js_interp_constructor(const AstFuncNode* definition) {
    return definition->node_type == AST_NODE_METHOD &&
        ((const JsMethodDefinitionNode*)definition)->kind == JsMethodDefinitionNode::JS_METHOD_CONSTRUCTOR;
}

// The caller or carrier roots the receiver and target. The closure owns its
// lexical new.target and home object for as long as this activation can run.
static JsInterpFrame js_interp_function_frame(JsFunction* function, uint64_t* receiver,
        uint64_t* target = NULL) {
    JsInterpFrame frame = {};
    frame.script = js_fn_ast_script(function);
    frame.env = js_fn_ast(function)->env;
    frame.this_home = receiver;
    frame.new_target_home = function->flags & JS_FUNC_FLAG_ARROW
        ? &((JsAstBody*)js_fn_ast(function))->lexical_new_target.item : target;
    frame.home_class_home = function->payload ? &function->payload->home_class.item : NULL;
    frame.strict = (function->flags & JS_FUNC_FLAG_STRICT) != 0;
    frame.active_function = function;
    return frame;
}

static Item js_interp_finish_body(JsInterpCompletion result, bool block) {
    if (result.kind == JS_INTERP_NORMAL) return block ? make_js_undefined() : result.value;
    if (result.kind == JS_INTERP_RETURN || result.kind == JS_INTERP_THROW) return result.value;
    return js_throw_syntax_error(js_make_string("illegal control flow"));
}

// One exact root follows the innermost record. Each new record traces its
// outer parameter/variable records, including during default initializers.
static Item js_interp_instantiate(JsInterpFrame* frame, Rooted<JsInterpEnv*>& owner,
        Item* callee, Item* args, int count) {
    JsFunction* function = frame->active_function;
    AstFuncNode* definition = js_fn_ast_function(function);
    JsBlockNode* body = js_interp_body_block(definition);
    bool suspended = (function->flags & (JS_FUNC_FLAG_GENERATOR | JS_FUNC_FLAG_ASYNC)) != 0;
    bool elide = !suspended && !js_interp_hosted_bindings() && js_fn_ast_elides_function_environment(function);
    JsInterpEnv* env = elide ? frame->env : js_interp_env_create(definition->vars, frame->env);
    if (!elide && !env) return ItemError;
    owner.set(env);
    if (function->flags & JS_FUNC_FLAG_ARROW) {
        if (!suspended) {
            JsInterpEnv* lexical = js_interp_function_lexical_this_env(function);
            frame->this_home = lexical ? &lexical->lexical_this : &((JsAstBody*)js_fn_ast(function))->lexical_this.item;
            if (lexical && (lexical->host_cells & JS_INTERP_CELL_THIS)) frame->this_cell_env = lexical;
        }
    } else if (!elide) {
        env->has_lexical_this = 1;
        js_interp_env_this_store(env, Item{.item = *frame->this_home});
        frame->this_home = &env->lexical_this;
        if (js_interp_constructor(definition)) {
            // super() needs the constructor owner in addition to [[HomeObject]].
            for (JsInterpEnv* outer = env->outer; outer; outer = outer->outer) {
                if (!outer->private_home_class) continue;
                env->private_home_class = outer->private_home_class;
                break;
            }
        }
    }

    JsInterpEnv* variables = env;
    bool separate = js_fn_ast_definition(function)->has_parameter_expressions;
    if (separate) {
        env->binding_role = JS_INTERP_ENV_PARAMETERS;
        variables = js_interp_env_create(env->scope, env);
        if (!variables) return ItemError;
        owner.set(variables);
        variables->binding_role = JS_INTERP_ENV_BODY_VARS;
    }
    if (body && js_interp_scope_needs_environment(body->vars)) {
        JsInterpEnv* lexical = js_interp_env_create(body->vars, variables);
        if (!lexical) return ItemError;
        owner.set(lexical);
    }

    // Defaults see their parameter record. Hoisted functions capture the
    // body record, including a later class or lexical declaration.
    frame->env = separate || suspended ? env : owner.get();
    Item observable = callee ? *callee : js_interp_host->wrap_function(js_interp_host->state,
        Item{.function = (Function*)function});
    if (item_is_error(observable)) return observable;
    Item status = js_interp_initialize_function_parameters(frame, function, observable, env, args, count);
    if (item_is_error(status)) return status;
    status = js_interp_initialize_body_vars(variables, env);
    if (item_is_error(status)) return status;
    frame->env = owner.get();
    // D8.4.3: keep dynamic, hosted and split parameter environments on ResolveBinding.
    if (!separate && !elide && !suspended && frame->env == env &&
            js_interp_host->ordinary_execution && !js_with_depth_active() &&
            !frame->script->is_eval_script && !frame->script->dynamic_source &&
            !frame->script->eval_caller_script && !env->source_module &&
            env->binding_role == JS_INTERP_ENV_ORDINARY)
        frame->ordinary_scope = definition->vars;
    JsInterpCompletion initialized = js_interp_initialize_function_declarations(frame, definition->vars);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized.value;
    return body ? js_interp_initialize_scope(frame, body->vars).value : make_js_undefined();
}

static bool js_interp_call_parameter_leaf(JsFunction* function, Item* args,
        int arg_count, Item* result) {
    if (js_interp_hosted_bindings()) return false;
    JsAstNode* expression = js_interp_parameter_leaf_expression(function);
    if (!expression) return false;
    JsCallableCode* code = function->code;
    AstFuncNode* definition = js_fn_ast_function(function);
    if (arg_count < code->param_count || (code->param_count && !args) || js_with_depth_active()) return false;
    if (code->parameter_leaf_state == JS_PARAMETERS_RECURSIVE) {
        JsScript* script = js_fn_ast_script(function);
        if (script->dynamic_source || script->eval_caller_script ||
                !js_interp_recursive_entry(function, args, arg_count)) return false;
    } else if (code->parameter_leaf_state == JS_PARAMETERS_NUMERIC) {
        if (!js_interp_numeric_arguments(args, code->param_count)) return false;
    } else if (!(function->flags & JS_FUNC_FLAG_STRICT)) {
        return false;
    }
    // the call activation owns the arguments and callee across getters/callbacks.
    // no local binding can mutate or escape; use the ordinary AST kernels (D6.3.3).
    uint64_t* receiver = NULL;
    if (code->parameter_leaf_state == JS_PARAMETERS_STRICT) {
        JsCallActivation* activation = js_call_activation_current();
        if (!activation) return false;
        receiver = (uint64_t*)(void*)activation->items[JS_CALL_ACTIVATION_THIS];
    }
    JsInterpFrame frame = js_interp_function_frame(function, receiver);
    frame.parameter_values = args;
    frame.parameter_scope = definition->vars;
    // A borrowed expression bypasses statement dispatch, including its
    // interrupt check. Keep the same watchdog boundary for recursive returns.
    if (code->parameter_leaf_state == JS_PARAMETERS_RECURSIVE) {
        Item interrupted = js_interp_host->interrupt_status();
        if (item_is_error(interrupted)) { *result = interrupted; return true; }
    }
    JsInterpCompletion completion = js_interp_eval(&frame, expression);
    *result = completion.value;
    return true;
}

static bool js_interp_call_planned(JsFunction* function, Item* args, int arg_count,
        Item* receiver, Item* target, Item* result) {
    AstFuncNode* definition = js_fn_ast_function(function);
    NameScope* owner = definition ? definition->vars : NULL;
    if (!js_interp_host || !js_interp_host->ordinary_execution || !receiver || !target ||
            !owner || !owner->js_activation_slots || js_with_depth_active() ||
            !definition->body || definition->body->node_type != AST_NODE_BLOCK) return false;
    if (!owner->js_activation_primitive_only && !(function->flags & JS_FUNC_FLAG_STRICT)) return false;
    if (owner->js_activation_primitive_only && (arg_count < function->code->param_count ||
            !js_interp_numeric_arguments(args, function->code->param_count))) return false;
#ifndef LAMBDA_NO_MIR
    // AUTO loop handoff still needs its live environment cells; whole-call promotion is unchanged.
    Runtime* runtime = context ? context->runtime : NULL;
    if (owner->js_activation_has_loop && runtime && runtime->js_promotion_auto) return false;
#endif
    uint16_t count = owner->js_activation_slots + owner->js_activation_scratch;
    RootSpan values(count);
    if (!values.valid()) { *result = ItemError; return true; }
    uint64_t* homes = LAMBDA_ALLOCA(owner->js_activation_slots, uint64_t);
    for (uint16_t i = 0; i < count; i++) values.items()[i] = make_js_undefined();
    JsInterpActivation activation = {owner, values.items(), homes, 0};
    JsInterpFrame frame = js_interp_function_frame(function, &receiver->item, &target->item);
    frame.activation = &activation;
    JsInterpCompletion completion = js_interp_initialize_scope(&frame, owner, false);
    for (NameEntry* entry = owner->first; completion.kind == JS_INTERP_NORMAL && entry; entry = entry->next) {
        if (!entry->is_parameter) continue;
        Item value = args && entry->slot < arg_count ? args[entry->slot] : make_js_undefined();
        Item stored = js_interp_write_binding(&frame, entry, NULL, value, true);
        if (item_is_error(stored)) completion = js_interp_throw(stored);
    }
    auto* body = (JsBlockNode*)definition->body;
    if (completion.kind == JS_INTERP_NORMAL) completion = js_interp_initialize_scope(&frame, body->vars);
    if (completion.kind == JS_INTERP_NORMAL) completion = js_interp_exec_list(&frame, body->statements);
    // Publish before activation-owned scalar homes retire (D6.3.3).
    *result = js_retain_scalar(js_interp_finish_body(completion, true));
    return true;
}

static Item js_interp_call_function_impl(JsFunction* function, Item* args, int arg_count,
        Item* host_callee, Item* host_receiver, Item* host_target) {
    if (!js_interp_host || !function ||
            (js_fn_body_kind(function) != JS_FUNCTION_BODY_AST &&
             !(function->code && function->code->numeric_recursion)) ||
            !js_fn_ast_function(function) || !js_fn_ast_script(function)) return ItemError;
    // D9.3.3/D8.5.1: queued callbacks execute with their defining script's
    // origin, so relative dynamic imports retain the enclosing module path.
    RuntimeCurrentFileScope current_file(context, js_interp_script_origin(js_fn_ast_script(function)));
    Item parameter_result = ItemNull;
    if (js_interp_call_parameter_leaf(function, args, arg_count, &parameter_result)) return parameter_result;
    if (js_interp_call_planned(function, args, arg_count, host_receiver, host_target, &parameter_result))
        return parameter_result;
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<JsInterpEnv*> owner(roots, NULL);
    JsInterpFrame frame = js_interp_function_frame(function, &host_receiver->item, &host_target->item);
    Item initialized = js_interp_instantiate(&frame, owner, host_callee, args, arg_count);
    if (item_is_error(initialized)) return initialized;
    AstFuncNode* definition = js_fn_ast_function(function);
    JsBlockNode* body_block = js_interp_body_block(definition);
    AstNode* initializer = function->code && function->code->eval_initializer_context
        ? ast_index_parent(&frame.script->ast_index, (AstNode*)js_fn_ast_function(function)) : NULL;
    // Source functions inside a field share its parent and early-error context;
    // only the cached synthetic thunk executes the field's named initializer.
    if (initializer && initializer->node_type == AST_NODE_FIELD &&
            js_script_field_initializer_ensure(frame.script, (JsFieldDefinitionNode*)initializer) !=
                js_fn_ast_function(function)) initializer = NULL;
    JsInterpCompletion result = initializer && initializer->node_type == AST_NODE_FIELD
        ? js_interp_eval_initializer_with_binding_name(&frame,
            ((JsFieldDefinitionNode*)initializer)->value, NULL, arg_count ? args[0] : ItemNull)
        : body_block ? js_interp_exec_list(&frame, (JsAstNode*)body_block->statements)
        : js_interp_eval(&frame, (JsAstNode*)js_fn_ast_function(function)->body);
    if (initializer && initializer->node_type == AST_NODE_FIELD && result.kind == JS_INTERP_NORMAL)
        result.kind = JS_INTERP_RETURN;
    if (js_interp_constructor(definition) &&
            (result.kind == JS_INTERP_NORMAL || result.kind == JS_INTERP_RETURN)) {
        return js_interp_host->constructor_result(result.kind == JS_INTERP_RETURN ? result.value : make_js_undefined(),
            js_interp_frame_this_binding(&frame), (function->flags & JS_FUNC_FLAG_DERIVED_CTOR) != 0);
    }
    return js_interp_finish_body(result, body_block != NULL);
}

Item js_interp_call_function(JsFunction* function, Item* args, int arg_count) {
    const JsInterpHostOps* ops = function && js_fn_ast_script(function)
        ? js_fn_ast_script(function)->runtime_ops : NULL;
    if (ops) {
        JsCallActivation* activation = js_call_activation_current();
        if (!activation) return ItemError;
        MvpLmdRealmScope realm(mvp_lmd_interpreter_program(ops));
        if (!(function->flags & (JS_FUNC_FLAG_GENERATOR | JS_FUNC_FLAG_ASYNC | JS_FUNC_FLAG_ASYNC_GEN))) {
            // the native invoke kernel already owns this/module/with and the exact roots.
            JsInterpHostScope profile(ops);
            return realm.complete(js_interp_call_function_impl(function, args, arg_count,
                (Item*)activation->items[JS_CALL_ACTIVATION_CALLEE],
                (Item*)activation->items[JS_CALL_ACTIVATION_THIS],
                (Item*)activation->items[JS_CALL_ACTIVATION_NEW_TARGET]));
        }
        return realm.complete(js_interp_call_host_function(ops,
            Item{.function = (Function*)function}, function,
            *(Item*)activation->items[JS_CALL_ACTIVATION_THIS], args, arg_count,
            *(Item*)activation->items[JS_CALL_ACTIVATION_NEW_TARGET]));
    }
    // wrapped dynamic bodies enter through js_interp_call_host_function.
    return ItemError;
}

// Hosted dynamic scripts have no module slab. On first resume the callable
// owns the module binding, just as at entry, independent of the parse unit.
static bool js_interp_activate_function(RuntimeModuleStateScope* scope, const JsFunction* function) {
    uint32_t id = js_fn_module_state_id(function);
    return id == UINT32_MAX || id == lambda_active_module_state_id() || scope->activate(id);
}

static Item js_interp_start_async_function(JsFunction* function, Item* args,
        int arg_count, Item* host_receiver) {
    if (!function || js_fn_body_kind(function) != JS_FUNCTION_BODY_AST) return ItemError;
    RootFrame roots(5);
    Rooted<Item> function_root(roots, (Item){.function = (Function*)function});
    Rooted<Item> this_root(roots, (function->flags & JS_FUNC_FLAG_ARROW)
        ? js_interp_function_lexical_this(function)
        : *host_receiver);
    Rooted<Item> args_root(roots, ItemNull);
    Rooted<Item> frame_root(roots, ItemNull);
    Rooted<Item> promise_root(roots, ItemNull);
    this_root.set(js_retain_scalar(this_root.get()));
    args_root.set(js_pack_args_span(args, arg_count));
    if (get_type_id(args_root.get()) != LMD_TYPE_ARRAY) return ItemError;
    // Nothing references the frame carrier until js_async_start installs the
    // resume/reject reactions on its promise, and both calls below allocate.
    // On a bare local the carrier is collectable in that window, and the body
    // then never runs (**D1.5**, **D6.3.2**).
    frame_root.set(js_async_context_create_ast(function_root.get(),
        args_root.get(), this_root.get()));
    if (item_is_error(frame_root.get())) return frame_root.get();
    promise_root.set(js_async_get_promise(frame_root.get()));
    js_async_start(frame_root.get());
    return promise_root.get();
}

static Item js_interp_create_generator(JsFunction* function, Item* args, int count,
        Item* callee, Item* receiver) {
    if (js_fn_body_kind(function) != JS_FUNCTION_BODY_AST || !js_fn_ast_function(function))
        return js_throw_type_error("unsupported interpreted generator form");
    RuntimeCurrentFileScope current_file(context, js_interp_script_origin(js_fn_ast_script(function)));
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> internal(roots, Item{.function = (Function*)function}), generator(roots, ItemNull);
    Rooted<JsInterpEnv*> owner(roots, NULL);
    // Defaults precede the observable generator prototype lookup. Bind from
    // the caller's live span now. Only the resulting environment crosses next().
    JsInterpFrame frame = js_interp_function_frame(function, &receiver->item);
    Item initialized = js_interp_instantiate(&frame, owner, NULL, args, count);
    if (item_is_error(initialized)) return initialized;
    generator.set(js_interp_host->generator_create(js_interp_host->state, internal.get(),
        *callee, *receiver, (function->flags & JS_FUNC_FLAG_ASYNC_GEN) != 0));
    if (item_is_error(generator.get())) return generator.get();
    JsGeneratorStateRecord* state = js_generator_get_ast_state(generator.get());
    if (!state) return ItemError;
    state->ast_host = js_interp_host;
    state->ast_body_env = owner.get();
    return generator.get();
}

Item js_interp_call_host_function(const JsInterpHostOps* ops, Item wrapper,
        JsFunction* function, Item receiver, Item* args, int count, Item new_target) {
    if (!ops || !function) return ItemError;
    if (lambda_stack_is_exhausted(context ? context->stack_limit : 0))
        return ops->fail(JS_INTERP_HOST_RANGE);
    JsInterpHostScope profile(ops);
    RuntimeModuleStateScope module_state;
    if (!js_interp_activate_function(&module_state, function)) return ItemError;
    JsWithActivation with_scope;
    const JsWithData* captured = js_fn_with(function);
    with_scope.enter(captured->env, captured->depth);
    RootFrame roots(3);
    Rooted<Item> callee(roots, wrapper), target(roots, new_target), self(roots, receiver);
    bool strict = (function->flags & JS_FUNC_FLAG_STRICT) != 0;
    if (!(function->flags & JS_FUNC_FLAG_ARROW)) {
        self.set(ops->bind_this(ops->state, self.get(), strict));
        if (item_is_error(self.get())) return self.get();
    }
    if (function->flags & (JS_FUNC_FLAG_GENERATOR | JS_FUNC_FLAG_ASYNC | JS_FUNC_FLAG_ASYNC_GEN)) {
        if (target.get().item != ITEM_JS_UNDEFINED) return ops->fail(JS_INTERP_HOST_TYPE);
        return function->flags & JS_FUNC_FLAG_GENERATOR
            ? js_interp_create_generator(function, args, count, (Item*)callee.home(), (Item*)self.home())
            : js_interp_start_async_function(function, args, count, (Item*)self.home());
    }
    return js_interp_call_function_impl(function, args, count,
        (Item*)callee.home(), (Item*)self.home(), (Item*)target.home());
}

Item js_interp_async_rejection(Item thrown) {
    return item_is_error(thrown) ? thrown : js_interp_host ? js_interp_host->raise(thrown) : js_throw_value(thrown);
}

// The async carrier enters once on its own stack. No pointer into a packed
// Array can survive the safepoints in parameter binding (D6.3.3).
static Item js_interp_bind_async(JsInterpFrame* frame, JsSuspendedActivation* state) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<JsInterpEnv*> owner(roots, NULL);
    Rooted<Item> arguments(roots, state->ast_arguments);
    if (get_type_id(arguments.get()) != LMD_TYPE_ARRAY) return ItemError;
    int64_t count = arguments.get().array->length;
    if (count > INT_MAX) return js_interp_host->fail(JS_INTERP_HOST_RANGE);
    ArgumentSpan values(NULL, (int)count);
    if (!values.valid()) return ItemError;
    Item copied = js_interp_copy_arguments(arguments, values.items(), (int)count);
    if (item_is_error(copied)) return copied;
    Item status = js_interp_instantiate(frame, owner, NULL, values.items(), (int)count);
    if (item_is_error(status)) return status;
    state->ast_body_env = owner.get();
    state->ast_arguments = ItemNull;
    return make_js_undefined();
}

// Both carriers park this frame in place. Module, realm and captured with
// records must span each yield/await and the eventual completion (D8.5.1).
static Item js_interp_suspended_body(JsSuspendedActivation* state, JsGeneratorStateRecord* generator,
        Item owner, Item receiver) {
    JsOwnedCallActivation call_facts;
    JsInterpHostScope profile(state->ast_host);
    MvpLmdRealmScope realm(mvp_lmd_interpreter_program(state->ast_host));
    JsWithActivation with_scope;
    with_scope.enter(state->with_env, state->with_depth);
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> carrier(roots, owner), callee(roots, state->ast_function), self(roots, receiver);
    auto* function = (JsFunction*)callee.get().function;
    if (!function || !js_fn_ast_function(function)) return ItemError;
    // A generator's first next() may be in an importing module. The async
    // driver already selected the owning module when switching activations.
    RuntimeModuleStateScope module_state(context);
    if (generator && !js_interp_activate_function(&module_state, function)) return ItemError;
    RuntimeCurrentFileScope current_file(context, js_interp_script_origin(js_fn_ast_script(function)));
    JsInterpFrame frame = js_interp_function_frame(function, self.home());
    AstFuncNode* definition = js_fn_ast_function(function);
    JsBlockNode* block = js_interp_body_block(definition);
    if (generator) {
        if (!block || !state->ast_body_env) return js_throw_type_error("invalid generator activation");
    } else {
        Item initialized = js_interp_bind_async(&frame, state);
        if (item_is_error(initialized)) return initialized;
    }
    frame.env = state->ast_body_env;
    frame.generator_state = generator;
    frame.can_await = !generator || generator->is_async;
    JsInterpCompletion result = block ? js_interp_exec_list(&frame, block->statements)
        : js_interp_eval(&frame, definition->body);
    if (!generator && result.kind == JS_INTERP_THROW) return js_interp_async_rejection(result.value);
    return js_interp_finish_body(result, block != NULL);
}

extern "C" Item js_interp_generator_body(Activation* self, Item generator) {
    auto* state = (JsGeneratorStateRecord*)activation_user(self);
    return js_interp_suspended_body(state, state, generator, state->ast_this);
}

extern "C" Item js_interp_async_body(Activation* self, Item unused) {
    auto* state = (JsAsyncContextStateRecord*)activation_user(self);
    return js_interp_suspended_body(state, NULL, ItemNull, state->this_val);
}
