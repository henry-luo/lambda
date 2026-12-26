// Direct eval and live bindings across execution tiers.
#include "js_interp_internal.hpp"
#include "js_source_module.hpp"
#include "js_execution_internal.hpp"
#include <limits.h>
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "js_exec_profile.h"
#include "../runtime/heap_api.h"
#include "../runtime/module_registry.h"
#include "lib/log.h"
#include "lib/mempool.h"
#include "lib/memtrack.h"

static bool js_interp_env_has_private_bindings(JsInterpEnv* env) {
    for (; env; env = env->outer) {
        TypeId type = get_type_id((Item){.item = env->private_bindings});
        if (type == LMD_TYPE_ARRAY || type == LMD_TYPE_MAP) {
            return true;
        }
    }
    return false;
}

static void js_interp_eval_bind_private_envs(JsInterpEnv* env) {
    if (!env) return;
    js_interp_eval_bind_private_envs(env->outer);
    Item bindings = (Item){.item = env->private_bindings};
    TypeId type = get_type_id(bindings);
    if (type != LMD_TYPE_ARRAY && type != LMD_TYPE_MAP) return;
    RootFrame roots(3);
    if (!roots.valid()) return;
    Rooted<Item> bindings_root(roots, bindings);
    Rooted<Item> source_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    auto bind = [&](Item source, Item key) {
        source_root.set(source); key_root.set(key);
        if (item_is_error(source_root.get()) || item_is_error(key_root.get())) return false;
        js_eval_private_bind(source_root.get(), key_root.get());
        return true;
    };
    if (type == LMD_TYPE_MAP) {
        // preserve source declaration order and outer-before-inner private shadowing for direct eval.
        const JsCollectionStorageOps* storage = &js_collection_default_storage;
        JsCollectionCursor cursor = {};
        storage->begin(bindings_root.get());
        Item source, key;
        while (storage->next(bindings_root.get(), &cursor, &source, &key))
            if (!bind(source, key)) break;
        storage->end(bindings_root.get());
        return;
    }
    int64_t length = js_array_length(bindings_root.get());
    for (int64_t index = 0; index + 1 < length; index += 2) {
        if (!bind(js_interp_array_at(bindings_root.get(), index),
                js_interp_array_at(bindings_root.get(), index + 1))) return;
    }
}

struct JsInterpPrivateEvalBridge {
    bool active;

    explicit JsInterpPrivateEvalBridge(JsInterpFrame* frame)
        : active(js_interp_env_has_private_bindings(frame ? frame->env : NULL)) {
        if (!active) return;
        js_eval_private_push_frame();
        // Bind outer classes first so a nested class's declaration shadows
        // an equal spelling exactly as the lexical private environment does.
        js_interp_eval_bind_private_envs(frame->env);
    }

    void close() {
        if (!active) return;
        js_eval_private_pop_frame();
        active = false;
    }

    ~JsInterpPrivateEvalBridge() { close(); }

    JsInterpPrivateEvalBridge(const JsInterpPrivateEvalBridge&) = delete;
    JsInterpPrivateEvalBridge& operator=(const JsInterpPrivateEvalBridge&) = delete;
};

// A parsed classic source's execution role. A cache hit is a fresh instance,
// so these flags belong to this execution alone.
void js_interp_set_script_role(JsScript* script, bool is_module,
        bool is_eval_script, bool is_direct_eval, bool strict,
        bool test262_native_harness, JsScript* eval_caller_script) {
    script->is_module = is_module;
    script->is_es_module = false;
    if (strict) script->strict_mode = true;
    script->is_eval_script = is_eval_script;
    script->is_direct_eval = is_direct_eval;
    script->eval_caller_script = eval_caller_script;
    script->test262_native_harness = test262_native_harness;
    script->test262_native_build_string = false;
}

// The function object a scope entry's declaration instantiates, if any. A
// function expression's own name is its one closure, not a fresh function.
JsFunctionNode* js_interp_declared_function(NameEntry* entry, NameScope* scope) {
    // Annex B creates a var companion; the block publishes its function only when evaluated.
    if (entry && entry->is_annex_b_companion) return NULL;
    AstNode* node = entry ? entry->node : NULL;
    if (!node || (node->node_type != AST_NODE_FUNC &&
            node->node_type != AST_NODE_FUNC_EXPR &&
            node->node_type != AST_NODE_ARROW_FUNC)) return NULL;
    JsFunctionNode* function = (JsFunctionNode*)node;
    if (node->node_type == AST_NODE_FUNC_EXPR && function->vars == scope &&
            js_interp_name_matches(entry->name, function->name)) return NULL;
    return function;
}

Item js_interp_host_check_global_declarations(NameScope* scope, bool script) {
    if (script) for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
        if (!entry->name || !entry->is_lexical) continue;
        Item checked = js_interp_host_global(js_interp_name_key(entry->name), ItemNull,
            JS_INTERP_HOST_CHECK_DECLARE_LEXICAL);
        if (item_is_error(checked)) return checked;
    }
    // lexical conflicts precede function checks, which precede ordinary var checks.
    for (int phase = 0; phase < 3; phase++) {
        for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
            if (!entry->name || entry->is_lexical || entry->is_annex_b_companion) continue;
            bool function = js_interp_declared_function(entry, scope) != NULL;
            if (phase && function != (phase == 1)) continue;
            int operation = !phase ? JS_INTERP_HOST_HAS_LEXICAL
                : function ? JS_INTERP_HOST_CHECK_DECLARE_FUNCTION : JS_INTERP_HOST_CHECK_DECLARE;
            Item checked = js_interp_host_global(js_interp_name_key(entry->name),
                make_js_undefined(), operation);
            if (item_is_error(checked)) return checked;
            if (!phase && js_is_truthy(checked)) return js_interp_host->fail(JS_INTERP_HOST_SYNTAX);
        }
    }
    return make_js_undefined();
}

// Where a linked sloppy eval's var-scoped declarations bind (D8.4.3): the
// caller's nearest function variable environment; beyond the linked records,
// the realm.
enum JsInterpLinkedVarsTarget : uint8_t {
    JS_INTERP_LINKED_VARS_ENV,
    JS_INTERP_LINKED_VARS_GLOBAL,
};

struct JsInterpLinkedVars {
    JsInterpLinkedVarsTarget target;
    JsInterpEnv* var_env;
    // The outermost unlinked Script, whose lexical record sits between the
    // eval and the realm.
    JsScript* outer_script;
};

static JsInterpLinkedVars js_interp_linked_vars(JsInterpEnv* boundary) {
    JsScript* script = boundary->eval_script->eval_caller_script;
    for (JsInterpEnv* env = boundary->outer; env; env = env->outer) {
        if (env->eval_script) {
            script = env->eval_script->eval_caller_script;
        } else if (env->scope && env->scope->kind == SCOPE_KIND_FUNCTION) {
            return {JS_INTERP_LINKED_VARS_ENV, env, script};
        }
    }
    return {JS_INTERP_LINKED_VARS_GLOBAL, NULL, script};
}

enum JsInterpEvalVarClash : uint8_t {
    JS_INTERP_EVAL_VAR_FREE,
    JS_INTERP_EVAL_VAR_CATCH,      // only a catch parameter binds it (Annex B.3.4)
    JS_INTERP_EVAL_VAR_LEXICAL,
    JS_INTERP_EVAL_VAR_PARAMETER,
};

// EvalDeclarationInstantiation step 3: whether a record between the eval's
// lexical record and its VariableEnvironment binds `name`. That is an early
// SyntaxError for a var-scoped name — unless only a catch parameter binds it —
// and it makes Annex B.3.2.3 skip a block function's var binding.
static JsInterpEvalVarClash js_interp_linked_var_clash(const JsInterpFrame* frame,
        const JsInterpLinkedVars* vars, String* name) {
    JsInterpEvalVarClash clash = JS_INTERP_EVAL_VAR_FREE;
    for (JsInterpEnv* env = frame->env->outer; env && env != vars->var_env;
            env = env->outer) {
        if (env->eval_script) {
            if (js_interp_boundary_binding(env, name)) return JS_INTERP_EVAL_VAR_LEXICAL;
            continue;
        }
        NameEntry* binding = js_interp_env_find_name(env, name);
        if (!binding) continue;
        if (js_interp_host && !binding->is_lexical &&
                (env->binding_role == JS_INTERP_ENV_GLOBAL_OBJECT ||
                 (env->scope == vars->outer_script->global_scope &&
                  js_interp_eval_vars(vars->outer_script) == JS_INTERP_EVAL_VARS_GLOBAL))) continue;
        if (!env->scope->is_catch_clause) return JS_INTERP_EVAL_VAR_LEXICAL;
        clash = JS_INTERP_EVAL_VAR_CATCH;
    }
    if (vars->target == JS_INTERP_LINKED_VARS_ENV) {
        // Parameter initializers run before the body's var record exists, in
        // the record of the parameters and `arguments`; the interpreter keeps
        // those in the function record itself.
        if (frame->in_parameter_initializer) {
            NameEntry* entry = js_interp_env_find_name(vars->var_env, name);
            if ((entry && entry->is_parameter) || (js_interp_name_equals(name,
                    "arguments") && vars->var_env->arguments_object != 0)) {
                return JS_INTERP_EVAL_VAR_PARAMETER;
            }
        }
        return clash;
    }
    // beyond the caller's records, check the outer Script and realm lexicals.
    NameEntry* entry = js_interp_scope_find_name(vars->outer_script->global_scope, name);
    Item key = js_interp_name_key(name);
    if ((entry && entry->is_lexical) || (js_interp_host
            ? js_is_truthy(js_interp_host_global(key, ItemNull, JS_INTERP_HOST_HAS_LEXICAL))
            : js_global_lexical_binding_exists(key))) {
        return JS_INTERP_EVAL_VAR_LEXICAL;
    }
    return clash;
}

// CreateMutableBinding(name, true) and InitializeBinding(name, undefined),
// unless the variable environment already binds `name`.
static Item js_interp_linked_var_declare(const JsInterpLinkedVars* vars,
        NameEntry* entry) {
    Item key = js_interp_name_key(entry->name);
    switch (vars->target) {
    case JS_INTERP_LINKED_VARS_ENV: {
        JsInterpEnv* env = vars->var_env;
        if (js_interp_env_find_name(env, entry->name) ||
                (js_interp_name_equals(entry->name, "arguments") &&
                    env->arguments_object != 0) ||
                js_interp_env_get_eval_binding(env, key, NULL)) return js_status_ok();
        Item stored = js_interp_env_set_eval_binding(env, key, make_js_undefined());
        return item_is_error(stored) ? stored : js_status_ok();
    }
    case JS_INTERP_LINKED_VARS_GLOBAL:
        if (js_interp_host) return js_interp_host_global(key, make_js_undefined(), JS_INTERP_HOST_DECLARE);
        js_define_global_eval_var_property(key, make_js_undefined());
        return js_status_ok();
    }
    return js_status_ok();
}

// SetMutableBinding on the variable environment itself: a FunctionDeclaration
// instantiates there even beneath a like-named catch parameter.
static Item js_interp_linked_var_set(JsInterpFrame* frame,
        const JsInterpLinkedVars* vars, NameEntry* entry, Item value) {
    Item key = js_interp_name_key(entry->name);
    switch (vars->target) {
    case JS_INTERP_LINKED_VARS_ENV: {
        JsInterpEnv* env = vars->var_env;
        NameEntry* bound = js_interp_env_find_name(env, entry->name);
        if (js_interp_name_equals(entry->name, "arguments") &&
                env->arguments_object != 0 && !js_interp_entry_replaces_arguments(bound)) {
            return js_interp_arguments_write(env, value);
        }
        if (bound) return js_interp_env_binding_write(frame, env, bound, value, false);
        Item stored = js_interp_env_set_eval_binding(env, key, value);
        return item_is_error(stored) ? stored : value;
    }
    case JS_INTERP_LINKED_VARS_GLOBAL: {
        Item written = js_interp_host ? js_interp_host_global(key, value, JS_INTERP_HOST_DECLARE_FUNCTION)
            : js_interp_global_write(key, value, 0);
        return item_is_error(written) ? written : value;
    }
    }
    return value;
}

// EvalDeclarationInstantiation for linked direct eval code (D8.4.3). Its
// lexical declarations — and a strict eval's vars — bind in the boundary
// record. A sloppy eval's var-scoped declarations bind in its caller's variable
// environment, where references find them by name; their boundary slots record
// whether each was instantiated, since Annex B.3.2.3 may skip a block function.
static JsInterpCompletion js_interp_instantiate_linked_eval(JsInterpFrame* frame) {
    JsScript* script = frame->script;
    NameScope* scope = script->global_scope;
    if (script->strict_mode) return js_interp_initialize_scope(frame, scope);
    JsInterpEnv* boundary = frame->env;
    JsInterpLinkedVars vars = js_interp_linked_vars(boundary);
    // Every var-scoped name is validated before any binding is created.
    for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
        if (!entry->name || entry->is_lexical || entry->is_annex_b_companion) continue;
        JsInterpEvalVarClash clash = js_interp_linked_var_clash(frame, &vars, entry->name);
        if (clash == JS_INTERP_EVAL_VAR_PARAMETER) {
            return js_interp_throw(js_throw_syntax_error(js_make_string(
                "eval declaration conflicts with a parameter binding")));
        }
        if (clash == JS_INTERP_EVAL_VAR_LEXICAL) {
            return js_interp_throw(js_throw_syntax_error(js_make_string(
                "Eval var conflicts with lexical declaration")));
        }
    }
    if (js_interp_host && vars.target == JS_INTERP_LINKED_VARS_GLOBAL) {
        Item checked = js_interp_host_check_global_declarations(scope);
        if (item_is_error(checked)) return js_interp_throw(checked);
    }
    for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
        if (!entry->name) continue;
        Item initial = (Item){.item = ITEM_JS_TDZ};
        if (!entry->is_lexical) {
            bool skipped = entry->is_annex_b_companion &&
                js_interp_linked_var_clash(frame, &vars, entry->name) != JS_INTERP_EVAL_VAR_FREE;
            if (!skipped && js_interp_host && entry->is_annex_b_companion &&
                    vars.target == JS_INTERP_LINKED_VARS_GLOBAL) {
                Item allowed = js_interp_host_global(js_interp_name_key(entry->name),
                    (Item){.item = b2it(true)}, JS_INTERP_HOST_CHECK_DECLARE);
                if (item_is_error(allowed)) return js_interp_throw(allowed);
                skipped = !js_is_truthy(allowed);
            }
            initial = (Item){.item = b2it(!skipped)};
            Item declared = skipped ? js_status_ok() : js_interp_linked_var_declare(&vars, entry);
            if (item_is_error(declared)) return js_interp_throw(declared);
        }
        js_interp_env_slot_store(boundary, entry->slot, initial);
    }
    for (NameEntry* entry = scope ? scope->first : NULL; entry; entry = entry->next) {
        JsFunctionNode* function = js_interp_declared_function(entry, scope);
        if (!function) continue;
        RootFrame roots(1);
        Rooted<Item> function_root(roots, js_interp_make_function(frame, function));
        if (item_is_error(function_root.get())) return js_interp_throw(function_root.get());
        Item stored = entry->is_lexical ? js_interp_write_binding(frame, entry, NULL,
                function_root.get(), true)
            : js_interp_linked_var_set(frame, &vars, entry, function_root.get());
        if (item_is_error(stored)) return js_interp_throw(stored);
    }
    return js_interp_normal(make_js_undefined());
}

// Annex B.3.2.3: a block function publishes to its var binding only when
// EvalDeclarationInstantiation created one for this execution.
bool js_interp_annex_b_publish_skipped(JsInterpFrame* frame, NameEntry* outer) {
    if (!js_interp_resolves_by_name(frame, outer) && !(js_interp_host &&
            js_interp_eval_vars(frame->script) == JS_INTERP_EVAL_VARS_GLOBAL &&
            outer->scope == frame->script->global_scope)) return false;
    JsInterpEnv* boundary = js_interp_find_env(frame->env, outer->scope);
    return boundary && js_interp_env_slot_read(boundary, outer->slot, false).item ==
        b2it(false);
}

const char* js_interp_script_origin(const JsScript* script) {
    return script ? (script->dynamic_import_origin ? script->dynamic_import_origin
        : script->reference) : NULL;
}

bool js_interp_capture_origin(JsScript* script, const char* origin) {
    if (!origin || (script->dynamic_import_origin &&
            strcmp(script->dynamic_import_origin, origin) == 0)) return true;
    // the execution pool also owns this metadata on reused AST instances.
    script->dynamic_import_origin = pool_strdup(js_script_execution_pool(script), origin);
    return script->dynamic_import_origin != NULL;
}

// Run linked direct eval code (D8.4.3). Its boundary record links to the
// caller frame's live environments. `this`, new.target and the home object are
// the caller frame's own homes, so a SuperCall in the eval initializes the
// caller's `this`, and closures the eval creates keep the caller's bindings.
static Item js_interp_run_linked_eval(JsInterpFrame* caller, JsScript* script) {
    RuntimeCurrentFileScope current_file(context, js_interp_script_origin(script));
    if (js_interp_scope_slot_count(script->global_scope) < 0) return ItemError;
    JsInterpEnvRoot boundary(js_interp_env_create(script->global_scope, caller->env));
    if (!boundary.env || !boundary.registered) return ItemError;
    boundary.env->eval_script = script;
    JsInterpFrame frame = {};
    frame.script = script;
    frame.env = boundary.env;
    frame.this_home = caller->this_home;
    frame.this_cell_env = caller->this_cell_env;
    frame.new_target_home = caller->new_target_home;
    frame.home_class_home = caller->home_class_home;
    frame.class_constructor_home = caller->class_constructor_home;
    frame.host_context = caller->host_context;
    frame.strict = script->strict_mode;
    frame.active_function = caller->active_function;
    frame.in_parameter_initializer = caller->in_parameter_initializer;
    RootFrame roots(1);
    Rooted<Item> completion_root(roots, make_js_undefined());
    frame.completion_home = completion_root.home();
    JsInterpCompletion result = js_interp_instantiate_linked_eval(&frame);
    if (result.kind == JS_INTERP_NORMAL) {
        result = js_interp_exec(&frame, (JsAstNode*)script->ast_root);
    }
    return runtime_publish_result(context,
        result.kind == JS_INTERP_NORMAL ? completion_root.get() : result.value);
}

// shared bound-AST facts distinguish references from property names, strings and nested functions.
bool js_interp_eval_context_valid(JsScript* script, bool allow_new_target,
        bool allow_super_property, bool allow_super_call, bool initializer) {
    JsAstFunctionFacts facts = js_ast_collect_function_facts(NULL, (JsAstNode*)script->ast_root);
    return (allow_new_target || !(facts.observations & JS_AST_OBSERVES_NEW_TARGET)) &&
        (allow_super_property || !(facts.observations & JS_AST_OBSERVES_SUPER_PROPERTY)) &&
        (allow_super_call || (!facts.has_direct_super_call && !facts.has_lexical_super_call)) &&
        (!initializer || !(facts.observations & JS_AST_OBSERVES_ARGUMENTS));
}

// PerformEval for a direct eval from interpreted code (D8.4.3):
// the eval code links to this frame's environments rather than a bridge.
Item js_interp_direct_eval(JsInterpFrame* frame, Item code) {
    Item shortcut = ItemNull;
    if (js_eval_source_shortcut(code, &shortcut, js_interp_host))
        return js_retain_scalar(shortcut);
    String* source = code.get_string();
    bool function_context = frame->active_function &&
        !(frame->active_function->flags & JS_FUNC_FLAG_ARROW);
    for (JsInterpEnv* env = frame->env; env && !function_context; env = env->outer)
        function_context = env->has_lexical_this != 0;
    Item failure = ItemNull;
    Item home = js_interp_frame_home_class(frame);
    bool method_context = home.item && home.item != ItemNull.item;
    Item constructor = js_interp_frame_constructor(frame);
    bool derived = method_context && js_interp_host->is_derived_constructor(constructor);
    bool initializer = js_interp_frame_initializer(frame);
    JsInterpPrivateEvalBridge private_bridge(frame);
    JsScript* script = js_interp_prepare_host_script(js_interp_host, source->chars,
        source->len, "<eval>", frame->strict, &failure, function_context,
        method_context, derived && !initializer, initializer);
    if (!script) return failure;
    script->runtime_ops = frame->script->runtime_ops;
    if (!js_interp_capture_origin(script, js_interp_script_origin(frame->script)))
        return js_interp_host->fail(JS_INTERP_HOST_MEMORY);
    js_interp_set_script_role(script, false, true, true, frame->strict, false, frame->script);
    return js_interp_run_linked_eval(frame, script);
}

static JsInterpFrame js_interp_host_caller_frame(const JsInterpHostCaller* caller,
        Item* receiver, Item* new_target, Item* home, Item* constructor) {
    JsInterpFrame frame = {};
    frame.script = caller->script;
    frame.env = caller->env;
    frame.this_home = &receiver->item;
    frame.new_target_home = &new_target->item;
    frame.home_class_home = &home->item;
    frame.class_constructor_home = &constructor->item;
    frame.host_context = caller->flags;
    frame.strict = (caller->flags & JS_INTERP_CALLER_STRICT) != 0;
    frame.in_parameter_initializer = (caller->flags & JS_INTERP_CALLER_PARAMETERS) != 0;
    for (JsInterpEnv* env = caller->env; env; env = env->outer) {
        if (!env->has_lexical_this) continue;
        if (env->host_cells & JS_INTERP_CELL_THIS) frame.this_cell_env = env;
        break;
    }
    return frame;
}

Item js_interp_execute_host_eval(const JsInterpHostOps* ops,
        const JsInterpHostCaller* caller, Item source) {
    if (!ops || !caller || !caller->script) return ItemError;
    JsInterpHostScope profile(ops);
    JsInterpEnvRoot environment(caller->env);
    RootFrame roots(5);
    if (!roots.valid() || (caller->env && !environment.registered)) return ItemError;
    Rooted<Item> method_home(roots, caller->home_object), constructor(roots, caller->class_constructor);
    uint64_t homes[3] = {};
    Rooted<Item> receiver(roots, lambda_item_adopt_scalar_home(caller->receiver, &homes[0]));
    Rooted<Item> target(roots, lambda_item_adopt_scalar_home(caller->new_target, &homes[1]));
    Rooted<Item> code(roots, lambda_item_adopt_scalar_home(source, &homes[2]));
    JsInterpFrame frame = js_interp_host_caller_frame(caller, (Item*)(void*)receiver.home(),
        (Item*)(void*)target.home(), (Item*)(void*)method_home.home(), (Item*)(void*)constructor.home());
    return js_interp_direct_eval(&frame, code.get());
}

Item js_interp_host_reference(const JsInterpHostOps* ops,
        const JsInterpHostCaller* caller, JsInterpHostReference* reference,
        Item key, Item value, int operation) {
    if (!ops || !caller || !caller->script || !reference) return ItemError;
    JsInterpHostScope profile(ops);
    JsInterpEnvRoot environment(caller->env);
    RootFrame roots(2);
    if (!roots.valid() || (caller->env && !environment.registered)) return ItemError;
    uint64_t home = 0;
    Rooted<Item> name(roots, operation == JS_INTERP_REFERENCE_RESOLVE ? key : reference->key);
    Rooted<Item> input(roots, lambda_item_adopt_scalar_home(value, &home));
    if (get_type_id(name.get()) != LMD_TYPE_STRING) return ops->fail(JS_INTERP_HOST_CAPABILITY);
    JsInterpFrame frame = {};
    frame.script = caller->script; frame.env = caller->env;
    frame.strict = (caller->flags & JS_INTERP_CALLER_STRICT) != 0;
    String* spelling = name.get().get_string();
    if (operation == JS_INTERP_REFERENCE_RESOLVE) {
        reference->key = name.get();
        Item failure = ItemNull;
        reference->lookup = js_interp_lookup_name_from(caller->env, caller->script, spelling, &failure);
        if (item_is_error(failure)) return failure;
        reference->unresolvable = false;
        if (reference->lookup.kind == JS_INTERP_LOOKUP_OUTER) {
            Item exists = ops->global(ops->state, name.get(), ItemNull, JS_INTERP_HOST_HAS, frame.strict);
            if (item_is_error(exists)) return exists;
            reference->unresolvable = exists.item != ITEM_TRUE;
        }
        return make_js_undefined();
    }
    if (operation == JS_INTERP_REFERENCE_GET || operation == JS_INTERP_REFERENCE_TYPEOF) {
        if (reference->unresolvable) return operation == JS_INTERP_REFERENCE_TYPEOF
            ? make_js_undefined() : ops->fail(JS_INTERP_HOST_REFERENCE);
        return js_interp_read_lookup(&frame, &reference->lookup, spelling, true);
    }
    if (operation == JS_INTERP_REFERENCE_SET) {
        if (reference->unresolvable && frame.strict) return ops->fail(JS_INTERP_HOST_REFERENCE);
        Item written = js_interp_write_lookup(&frame, &reference->lookup, spelling, input.get(), false, true);
        // input owns a stack scalar home; the expression result must outlive this adapter.
        return item_is_error(written) ? written : js_retain_scalar(written);
    }
    if (operation == JS_INTERP_REFERENCE_DELETE) {
        if (reference->lookup.kind == JS_INTERP_LOOKUP_OBJECT)
            return js_interp_host_property((Item){.item = reference->lookup.env->with_object},
                name.get(), ItemNull, JS_INTERP_HOST_DELETE, frame.strict);
        if (reference->lookup.kind == JS_INTERP_LOOKUP_EVAL)
            return js_interp_env_delete_eval_binding(reference->lookup.env, name.get());
        return reference->lookup.kind == JS_INTERP_LOOKUP_OUTER
            ? ops->global(ops->state, name.get(), ItemNull, JS_INTERP_HOST_DELETE, frame.strict)
            : (Item){.item = ITEM_FALSE};
    }
    if (operation == JS_INTERP_REFERENCE_RECEIVER) return reference->lookup.kind == JS_INTERP_LOOKUP_OBJECT
        ? (Item){.item = reference->lookup.env->with_object} : make_js_undefined();
    return ops->fail(JS_INTERP_HOST_CAPABILITY);
}
