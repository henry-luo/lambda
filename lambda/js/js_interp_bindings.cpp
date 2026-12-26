// Lexical environments, arguments, binding resolution and declaration instantiation.
#include "js_interp_internal.hpp"
#include "js_source_module.hpp"
#include <limits.h>
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "../runtime/gc/gc_heap.h"
#include "../runtime/heap_api.h"
#include "../runtime/module_registry.h"
#include "lib/log.h"

NameEntry* js_interp_find_binding(JsInterpFrame* frame, String* name) {
    if (!frame || !name) return NULL;
    for (JsInterpEnv* env = frame->env; env; env = env->outer) {
        // A linked eval's sloppy vars are not bindings of its boundary record.
        NameEntry* entry = env->eval_script ? js_interp_boundary_binding(env, name)
            : js_interp_env_find_name(env, name);
        if (entry) return entry;
    }
    return js_interp_scope_find_name(frame->script ? frame->script->global_scope : NULL,
        name);
}

bool js_interp_private_source_name(Item key) {
    String* name = get_type_id(key) == LMD_TYPE_STRING ? it2s(key) : NULL;
    return name && name->len > 1 && name->chars[0] == '#';
}

int js_interp_scope_slot_count(const NameScope* scope) {
    if (!scope) return 0;
    if (!scope->binding_slots_planned ||
            scope->binding_slot_count > (uint32_t)INT32_MAX) {
        log_error("js-interp: lexical scope has no sealed slot plan");
        return -1;
    }
    return (int)scope->binding_slot_count;
}

JsInterpEnv* js_interp_env_create(NameScope* scope, JsInterpEnv* outer) {
    if (!context || !context->heap || !context->heap->gc) return NULL;
    int count = js_interp_scope_slot_count(scope);
    if (count < 0) return NULL;
    // Each durable slot owns a companion scalar payload, matching the common
    // module/closure storage contract (D6.3).  A raw Item copy would retain a
    // caller's float home across a GC or async suspension.
    size_t words = count > 0 ? (size_t)count * 2 : 1;
    size_t size = offsetof(JsInterpEnv, slots) + words * sizeof(uint64_t);
    JsInterpEnv* env = (JsInterpEnv*)gc_environment_calloc(context->heap->gc,
        size, GC_ENVIRONMENT_LAYOUT_LEXICAL);
    if (!env) return NULL;
    env->outer = outer;
    env->scope = scope;
    env->slot_count = (uint32_t)count;
    return env;
}

bool JsInterpEnvRoot::advance_iteration() {
    if (!registered) return false;
    JsInterpEnv* source = env;
    JsInterpEnv* copy = js_interp_env_create(source->scope, source->outer);
    if (!copy || copy->slot_count != source->slot_count) return false;
    js_interp_env_arguments_store(copy, (Item){.item = source->arguments_object});
    copy->private_home_class = source->private_home_class;
    copy->private_bindings = source->private_bindings;
    copy->eval_bindings = source->eval_bindings;
    js_interp_env_this_store(copy, (Item){.item = source->lexical_this});
    copy->with_object = source->with_object;
    copy->function_node = source->function_node;
    copy->eval_script = source->eval_script;
    copy->source_module = source->source_module;
    copy->has_lexical_this = source->has_lexical_this;
    copy->host_cells = source->host_cells;
    copy->binding_role = source->binding_role;
    GcEnvironmentStorage source_storage, copy_storage;
    js_interp_env_storage(source, &source_storage);
    js_interp_env_storage(copy, &copy_storage);
    if (!gc_environment_storage_copy_owned_slots(&copy_storage, &source_storage)) {
        return false;
    }
    // The previous record remains rooted until the copy owns all scalar homes.
    rooted.set(copy);
    env = copy;
    return true;
}

// source bindings retain one identity; a parameter-expression activation has
// distinct parameter and body-var records, each owning its applicable cells.
static bool js_interp_env_has_binding(const JsInterpEnv* env, const NameEntry* entry) {
    if (!env || !entry || env->scope != entry->scope) return false;
    if (env->binding_role == JS_INTERP_ENV_PARAMETERS) return entry->is_parameter;
    if (env->binding_role == JS_INTERP_ENV_BODY_VARS) return entry->is_js_body_var;
    return true;
}

JsInterpEnv* js_interp_find_binding_env(JsInterpEnv* env, const NameEntry* entry) {
    for (; env; env = env->outer) {
        if (js_interp_env_has_binding(env, entry)) return env;
    }
    return NULL;
}

JsInterpEnv* js_interp_find_env(JsInterpEnv* env, NameScope* scope) {
    for (JsInterpEnv* scan = env; scan; scan = scan->outer) {
        if (scan->scope == scope) return scan;
    }
    return NULL;
}

JsInterpEnv* js_interp_function_lexical_this_env(JsFunction* function) {
    for (JsInterpEnv* env = function ? js_fn_ast(function)->env : NULL; env;
            env = env->outer) {
        if (env->has_lexical_this) return env;
    }
    return NULL;
}

Item js_interp_function_lexical_this(JsFunction* function) {
    JsInterpEnv* env = js_interp_function_lexical_this_env(function);
    if (env && js_interp_host && (env->host_cells & JS_INTERP_CELL_THIS))
        return js_interp_host->parameter_cell((Item){.item = env->lexical_this}, ItemNull, false);
    return env ? (Item){.item = env->lexical_this}
        : (function ? js_fn_ast(function)->lexical_this : ItemError);
}

Item js_interp_arguments_read(JsInterpEnv* env) {
    Item value = {.item = env->arguments_object};
    return js_interp_host && (env->host_cells & JS_INTERP_CELL_ARGUMENTS)
        ? js_interp_host->parameter_cell(value, ItemNull, false) : js_retain_scalar(value);
}

Item js_interp_arguments_write(JsInterpEnv* env, Item value) {
    if (js_interp_host && (env->host_cells & JS_INTERP_CELL_ARGUMENTS))
        return js_interp_host->parameter_cell((Item){.item = env->arguments_object}, value, true);
    js_interp_env_arguments_store(env, value);
    return value;
}

static JsInterpEnv* js_interp_find_arguments_env(JsInterpEnv* env) {
    for (JsInterpEnv* scan = env; scan; scan = scan->outer) {
        if (scan->arguments_object != 0) return scan;
    }
    return NULL;
}

bool js_interp_env_get_eval_binding(JsInterpEnv* env, Item key,
        Item* out_value) {
    if (!env) return false;
    Item bindings = (Item){.item = env->eval_bindings};
    if (get_type_id(bindings) != LMD_TYPE_ARRAY) return false;
    for (int64_t index = js_array_length(bindings) - 2; index >= 0; index -= 2) {
        Item bound_key = js_interp_array_at(bindings, index);
        Item equal = js_strict_equal(bound_key, key);
        if (!item_is_error(equal) && js_is_truthy(equal)) {
            if (out_value) *out_value = js_interp_array_at(bindings, index + 1);
            return true;
        }
    }
    return false;
}

Item js_interp_env_set_eval_binding(JsInterpEnv* env, Item key,
        Item value) {
    if (!env) return ItemError;
    RootFrame roots(3);
    Rooted<Item> key_root(roots, key);
    Rooted<Item> value_root(roots, js_retain_scalar(value));
    if (item_is_error(value_root.get())) return value_root.get();
    Rooted<Item> bindings_root(roots, (Item){.item = env->eval_bindings});
    if (get_type_id(bindings_root.get()) != LMD_TYPE_ARRAY) {
        bindings_root.set(js_interp_array_new(0));
        if (item_is_error(bindings_root.get())) return bindings_root.get();
        env->eval_bindings = bindings_root.get().item;
    }
    for (int64_t index = js_array_length(bindings_root.get()) - 2; index >= 0;
            index -= 2) {
        Item equal = js_strict_equal(js_interp_array_at(bindings_root.get(), index),
            key_root.get());
        if (!item_is_error(equal) && js_is_truthy(equal)) {
            return js_interp_array_store(bindings_root.get(), index + 1,
                value_root.get());
        }
    }
    Item pushed = js_interp_array_append(bindings_root.get(), key_root.get());
    if (item_is_error(pushed)) return pushed;
    return js_interp_array_append(bindings_root.get(), value_root.get());
}

JsInterpEnv* js_interp_find_eval_binding_env(JsInterpFrame* frame,
        NameEntry* entry, Item key, Item* out_value) {
    // module ancestors are strict: eval cannot add bindings to these records.
    // strict eval and dynamic functions may still close over sloppy callers.
    JsScript* script = frame->script;
    if (!js_interp_hosted_bindings() && script && script->is_es_module &&
            !script->is_eval_script && !script->dynamic_source &&
            !script->eval_caller_script) return NULL;
    for (JsInterpEnv* scan = frame->env; scan; scan = scan->outer) {
        if (js_interp_env_has_binding(scan, entry)) {
            // Eval var redeclarations update their function's var binding,
            // while an intervening lexical declaration remains authoritative.
            return !entry->is_lexical && js_interp_env_get_eval_binding(scan, key,
                out_value) ? scan : NULL;
        }
        if (js_interp_env_get_eval_binding(scan, key, out_value)) return scan;
    }
    return NULL;
}

Item js_interp_env_get_private_binding(JsInterpEnv* env, Item source_key) {
    if (!env) return make_js_undefined();
    Item bindings = (Item){.item = env->private_bindings};
    if (get_type_id(bindings) == LMD_TYPE_MAP)
        return js_collection_method(bindings, 1, source_key, ItemNull);
    if (get_type_id(bindings) != LMD_TYPE_ARRAY) return make_js_undefined();
    // compiled direct-eval bridges retain their existing rooted pair representation.
    for (int64_t index = js_array_length(bindings) - 2; index >= 0; index -= 2) {
        Item bound_source = js_interp_array_at(bindings, index);
        Item equal = js_strict_equal(bound_source, source_key);
        if (!item_is_error(equal) && js_is_truthy(equal)) {
            return js_interp_array_at(bindings, index + 1);
        }
    }
    return make_js_undefined();
}

static Item js_interp_find_private_home(JsInterpFrame* frame) {
    Item home = js_interp_frame_home_class(frame);
    if (home.item != 0 && home.item != ItemNull.item &&
            get_type_id(home) != LMD_TYPE_UNDEFINED) return home;
    for (JsInterpEnv* env = frame ? frame->env : NULL; env; env = env->outer) {
        if (env->private_home_class != 0 &&
                env->private_home_class != ItemNull.item) {
            return (Item){.item = env->private_home_class};
        }
    }
    return ItemNull;
}

Item js_interp_private_key_for_frame(JsInterpFrame* frame, Item source_key) {
    if (!js_interp_private_source_name(source_key)) return source_key;
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> source_root(roots, source_key), home_root(roots, ItemNull), key_root(roots, ItemNull);
    // Private identifiers resolve through the lexical private environment,
    // so an inner class can retain access to a private member of its outer class.
    for (JsInterpEnv* env = frame ? frame->env : NULL; env; env = env->outer) {
        key_root.set(js_interp_env_get_private_binding(env, source_root.get()));
        if (item_is_error(key_root.get()) || get_type_id(key_root.get()) != LMD_TYPE_UNDEFINED)
            return key_root.get();
    }
    home_root.set(js_interp_find_private_home(frame));
    if (home_root.get().item == ItemNull.item ||
            home_root.get().item == 0) {
        return js_throw_type_error("Private name used outside its declaring class");
    }
    return js_interp_host ? js_interp_host->fail(JS_INTERP_HOST_SYNTAX)
        : js_private_key_for_class(home_root.get(), source_root.get());
}

Item js_interp_register_private_binding(JsInterpFrame* frame,
        Item source_key, Item private_key) {
    JsInterpEnv* env = frame ? frame->env : NULL;
    while (env && env->private_home_class == 0) env = env->outer;
    if (!env) return ItemError;
    RootFrame roots(3);
    String* source_name = get_type_id(source_key) == LMD_TYPE_STRING
        ? it2s(source_key) : NULL;
    Rooted<Item> source_root(roots, source_name
        ? js_make_string_len(source_name->chars, (int)source_name->len) : ItemError);
    Rooted<Item> key_root(roots, private_key);
    Rooted<Item> bindings_root(roots, (Item){.item = env->private_bindings});
    if (item_is_error(source_root.get())) return source_root.get();
    if (bindings_root.get().item == 0 || bindings_root.get().item == ItemNull.item) {
        // hashing avoids quadratic class declaration and field-key resolution.
        bindings_root.set(js_map_collection_storage_new());
        if (item_is_error(bindings_root.get())) return bindings_root.get();
        env->private_bindings = bindings_root.get().item;
    }
    if (get_type_id(bindings_root.get()) == LMD_TYPE_MAP) {
        Item stored = js_collection_method(bindings_root.get(), 0, source_root.get(), key_root.get());
        return item_is_error(stored) ? stored : js_status_ok();
    }
    if (get_type_id(bindings_root.get()) != LMD_TYPE_ARRAY) return ItemError;
    Item pushed = js_interp_array_append(bindings_root.get(), source_root.get());
    if (item_is_error(pushed)) return pushed;
    pushed = js_interp_array_append(bindings_root.get(), key_root.get());
    return item_is_error(pushed) ? pushed : js_status_ok();
}

// FunctionDeclarationInstantiation creates the implicit arguments binding
// before `var` declarations. Only a parameter or hoisted function named
// `arguments` replaces it in the function's own environment.
bool js_interp_entry_replaces_arguments(const NameEntry* entry) {
    return entry && (entry->is_parameter || entry->is_function_name_binding ||
        (entry->node && entry->node->node_type == AST_NODE_FUNC));
}

static bool js_interp_binding_shadows_arguments(JsInterpFrame* frame,
        JsInterpEnv* arguments_env, NameEntry* entry) {
    if (!frame || !arguments_env || !entry) return false;
    // A lexical record between the current frame and the Function Environment
    // Record resolves before its implicit `arguments` binding.  Bindings in an
    // outer function remain behind that record and therefore cannot shadow it.
    for (JsInterpEnv* env = frame->env; env && env != arguments_env;
            env = env->outer) {
        if (js_interp_env_has_binding(env, entry)) return true;
    }
    return js_interp_env_has_binding(arguments_env, entry) &&
        js_interp_entry_replaces_arguments(entry);
}

JsInterpEnv* js_interp_arguments_env_for_binding(JsInterpFrame* frame,
        NameEntry* entry) {
    JsInterpEnv* env = js_interp_find_arguments_env(frame ? frame->env : NULL);
    return env && !js_interp_binding_shadows_arguments(frame, env, entry)
        ? env : NULL;
}

Item js_interp_tdz_error(String* name) {
    return js_throw_reference_error(js_make_string_len(name ? name->chars : "",
        name ? (int)name->len : 0));
}

static int js_interp_captured_with_depth(const JsInterpFrame* frame) {
    return frame && frame->active_function ? js_fn_with(frame->active_function)->depth : 0;
}

// The activation's own records precede the outer Object Environment Records
// captured by a function created inside `with`. A static binding is matched by
// its scope, a linked eval lookup by the exact record it found.
static bool js_interp_activation_owns(const JsInterpFrame* frame,
        const NameScope* scope, const JsInterpEnv* found) {
    if (!frame || (!scope && !found) || js_interp_captured_with_depth(frame) <= 0 ||
            !frame->active_function) return false;
    for (JsInterpEnv* env = frame->env;
            env && env != js_fn_ast(frame->active_function)->env; env = env->outer) {
        if (env == found || (scope && env->scope == scope)) return true;
    }
    return false;
}

int js_interp_with_minimum_depth(const JsInterpFrame* frame,
        NameEntry* entry) {
    return js_interp_activation_owns(frame, entry ? entry->scope : NULL, NULL)
        ? js_interp_captured_with_depth(frame) : 0;
}

int js_interp_lookup_with_minimum_depth(const JsInterpFrame* frame,
        const JsInterpLookup* lookup) {
    return js_interp_activation_owns(frame, NULL, lookup->env)
        ? js_interp_captured_with_depth(frame) : 0;
}

// D8.4.3: direct eval code of an interpreted caller, or a closure it
// created. Its free names resolve through the caller's live environments.
static bool js_interp_script_is_linked_eval(const JsScript* script) {
    return script && script->eval_caller_script;
}

JsInterpEvalVars js_interp_eval_vars(const JsScript* script) {
    if (js_interp_hosted_bindings() && script && !script->is_module && !script->is_eval_script)
        return JS_INTERP_EVAL_VARS_GLOBAL;
    if (js_interp_hosted_bindings()) return !script || !script->is_eval_script || script->strict_mode
        ? JS_INTERP_EVAL_VARS_PRIVATE : js_interp_script_is_linked_eval(script)
            ? JS_INTERP_EVAL_VARS_LINKED : JS_INTERP_EVAL_VARS_GLOBAL;
    if (!script || !script->is_eval_script ||
            (!script->is_direct_eval && js_262_eval_script_is_active())) {
        return JS_INTERP_EVAL_VARS_SCRIPT;
    }
    if (script->strict_mode) return JS_INTERP_EVAL_VARS_PRIVATE;
    // both tiers retain the caller's live variable environment through JsInterpEnv.
    return js_interp_script_is_linked_eval(script)
        ? JS_INTERP_EVAL_VARS_LINKED : JS_INTERP_EVAL_VARS_GLOBAL;
}

NameEntry* js_interp_scope_find_name(NameScope* scope, const String* name) {
    // linked eval/import scripts have different NamePools; query the shared
    // index by spelling while preserving the first declaration's identity.
    return name_scope_lookup_name_bytes(scope, name);
}

NameEntry* js_interp_env_find_name(JsInterpEnv* env, const String* name) {
    NameEntry* entry = js_interp_scope_find_name(env ? env->scope : NULL, name);
    return js_interp_env_has_binding(env, entry) ? entry : NULL;
}

// A linked eval's boundary record binds its lexical declarations, and its vars
// too when the eval code is strict (that record is its VariableEnvironment).
// Sloppy vars bind in the caller's variable environment instead.
NameEntry* js_interp_boundary_binding(const JsInterpEnv* boundary,
        const String* name) {
    NameEntry* entry = js_interp_scope_find_name(boundary->scope, name);
    return entry && (entry->is_lexical || boundary->eval_script->strict_mode)
        ? entry : NULL;
}

// ResolveBinding by name from `env`, whose code belongs to `script` (§16 item
// 13). A record answers from its declarations, its implicit `arguments`, then
// the vars direct eval added to it; crossing a linked eval's boundary continues
// into its caller's records and code.
JsInterpLookup js_interp_lookup_name_from(JsInterpEnv* env, JsScript* script,
        const String* name, Item* failure, JsInterpEnv* boundary) {
    bool arguments_name = js_interp_name_equals(name, "arguments");
    Item key = js_interp_name_key(name);
    for (; env && env != boundary; env = env->outer) {
        if (env->binding_role == JS_INTERP_ENV_WITH_OBJECT) {
            Item visible = js_with_binding_is_visible(key, (Item){.item = env->with_object});
            if (item_is_error(visible)) { *failure = visible; return {}; }
            if (js_is_truthy(visible)) return {JS_INTERP_LOOKUP_OBJECT, NULL, env, NULL};
            continue;
        }
        if (env->eval_script) {
            NameEntry* entry = js_interp_boundary_binding(env, name);
            if (entry) return {JS_INTERP_LOOKUP_SLOT, entry, env, NULL};
            script = env->eval_script->eval_caller_script;
            continue;
        }
        NameEntry* entry = js_interp_env_find_name(env, name);
        if (js_interp_host && entry && !entry->is_lexical && env->binding_role != JS_INTERP_ENV_MODULE &&
                (env->binding_role == JS_INTERP_ENV_GLOBAL_OBJECT ||
                 (entry->scope == script->global_scope &&
                  js_interp_eval_vars(script) == JS_INTERP_EVAL_VARS_GLOBAL))) {
            return {JS_INTERP_LOOKUP_OUTER, NULL, NULL, script};
        }
        if (arguments_name && env->arguments_object != 0 &&
                !js_interp_entry_replaces_arguments(entry)) {
            return {JS_INTERP_LOOKUP_ARGUMENTS, NULL, env, NULL};
        }
        if (entry) return {JS_INTERP_LOOKUP_SLOT, entry, env, NULL};
        if (js_interp_env_get_eval_binding(env, key, NULL)) {
            return {JS_INTERP_LOOKUP_EVAL, NULL, env, NULL};
        }
    }
    return {JS_INTERP_LOOKUP_OUTER, NULL, NULL, script};
}

// Linked eval code resolves a free name, and a var its sloppy code declared
// (bound in the caller's variable environment), by name.
bool js_interp_resolves_by_name(const JsInterpFrame* frame,
        const NameEntry* entry) {
    if (!frame) return false;
    // hosted with records are interleaved, so inner declarations stop lookup before the object.
    if (js_interp_host) for (JsInterpEnv* env = frame->env; env; env = env->outer)
        if (env->binding_role == JS_INTERP_ENV_WITH_OBJECT) return true;
    if (!js_interp_script_is_linked_eval(frame->script)) return false;
    return !entry || (entry->scope == frame->script->global_scope &&
        !entry->is_lexical && !frame->script->strict_mode);
}

// A free name walks the whole chain. A var the eval declared first honors a var
// that a nested direct eval added between the reference and the eval's boundary
// record, then continues in the caller's environments.
JsInterpLookup js_interp_lookup_name(const JsInterpFrame* frame,
        const NameEntry* entry, const String* name, Item* failure) {
    if (!entry || !js_interp_script_is_linked_eval(frame->script) || entry->is_lexical ||
            entry->scope != frame->script->global_scope || frame->script->strict_mode)
        return js_interp_lookup_name_from(frame->env, frame->script, name, failure);
    JsInterpEnv* boundary = js_interp_find_binding_env(frame->env, entry);
    // nested lexical/object records precede the caller variable environment even for eval vars.
    JsInterpLookup inner = js_interp_lookup_name_from(frame->env, frame->script, name, failure, boundary);
    if (item_is_error(*failure) || inner.kind != JS_INTERP_LOOKUP_OUTER) return inner;
    JsScript* caller_script = frame->script->eval_caller_script;
    return boundary ? js_interp_lookup_name_from(boundary->outer, caller_script, name, failure)
        : JsInterpLookup{JS_INTERP_LOOKUP_OUTER, NULL, NULL, caller_script};
}

// hosted mapped arguments alias these owned cells, not a snapshot of a
// parameter slot; lexical access keeps using that cell after detachment.
Item js_interp_binding_slot_read(JsInterpEnv* env, NameEntry* entry,
        bool publish) {
    if (env->source_module)
        return js_module_environment_binding(env->source_module, entry, ItemNull, false);
    Item value = publish ? js_interp_env_slot_read(env, entry->slot, js_interp_host != NULL)
        : js_interp_env_slot_borrow(env, entry->slot, js_interp_host != NULL);
    if (!js_interp_host) return value;
    return ((env->host_cells & JS_INTERP_CELL_ALL) ||
        ((env->host_cells & JS_INTERP_CELL_PARAMETERS) && entry->is_parameter))
        ? js_interp_host->parameter_cell(value, ItemNull, false) : js_retain_scalar(value);
}

Item js_interp_binding_slot_store(JsInterpEnv* env, NameEntry* entry, Item value) {
    if (env->source_module)
        return js_module_environment_binding(env->source_module, entry, value, true);
    if (js_interp_host && ((env->host_cells & JS_INTERP_CELL_ALL) ||
            ((env->host_cells & JS_INTERP_CELL_PARAMETERS) && entry->is_parameter))) {
        Item cell = js_interp_env_slot_read(env, entry->slot, false);
        return js_interp_host->parameter_cell(cell, value, true);
    }
    js_interp_env_slot_store(env, entry->slot, value);
    return value;
}

// A declarative binding's value after its TDZ check.
static Item js_interp_env_binding_read(JsInterpEnv* env, NameEntry* entry) {
    if (!env || !entry || entry->slot < 0 || (uint32_t)entry->slot >= env->slot_count) {
        return ItemError;
    }
    Item value = js_interp_binding_slot_read(env, entry);
    if (value.item == ITEM_JS_TDZ) return js_interp_tdz_error(entry->name);
    return value;
}

extern "C" Item js_interp_capture_read(Item self, AstFuncNode* definition,
        NameEntry* entry) {
    if (get_type_id(self) != LMD_TYPE_FUNC ||
            !function_has_abi(self.function, FN_ENTRY_ABI_JS_FUNCTION)) return ItemError;
    auto* function = (JsFunction*)self.function;
    if (!js_fn_ast(function) || js_fn_ast_function(function) != definition) return ItemError;
    // promotion retains this callable's traced AST payload, including sibling environments.
    return js_interp_env_binding_read(js_interp_find_binding_env(js_fn_ast(function)->env, entry), entry);
}

// PutValue's refusals on a declarative binding: its TDZ, a const, and a
// function expression's own name. Returns true when the write must not store;
// *result is then the error, or the value a sloppy write leaves in place.
static bool js_interp_binding_write_refused(const JsInterpFrame* frame,
        NameEntry* entry, Item current, Item* result) {
    if (current.item == ITEM_JS_TDZ) {
        *result = js_interp_tdz_error(entry->name);
        return true;
    }
    if (entry->is_function_name_binding && !frame->strict) {
        *result = current;
        return true;
    }
    if (entry->is_function_name_binding || entry->is_const) {
        *result = js_interp_host ? js_interp_host->fail(JS_INTERP_HOST_TYPE)
            : js_throw_const_assign(entry->name ? name_ref_id(entry->name)
                : NAME_ID_NONE, entry->name ? (int)entry->name->len : 0);
        return true;
    }
    return false;
}

Item js_interp_env_binding_write(JsInterpFrame* frame, JsInterpEnv* env,
        NameEntry* entry, Item value, bool initialize) {
    if (!env || !entry || entry->slot < 0 || (uint32_t)entry->slot >= env->slot_count) {
        return ItemError;
    }
    Item refused = ItemNull;
    if (!initialize && js_interp_binding_write_refused(frame, entry,
            js_interp_binding_slot_read(env, entry, false), &refused)) {
        return refused;
    }
    Item written = js_interp_binding_slot_store(env, entry, value);
    if (item_is_error(written)) return written;
    js_interp_publish_export_bindings(frame->script, entry, value);
    return value;
}

// Past every linked record, a name resolves as code of the outermost unlinked
// Script would: that Script's own top-level bindings — kept in its slab, so it
// is made the active module state — then the realm global bindings.
static bool js_interp_activate_outer_script(RuntimeModuleStateScope* module_state,
        const JsScript* script) {
    return script->module_state_id == lambda_active_module_state_id() ||
        module_state->activate(script->module_state_id);
}

static JsInterpFrame js_interp_outer_frame(const JsInterpFrame* frame,
        JsScript* script) {
    JsInterpFrame outer = *frame;
    outer.script = script;
    outer.env = NULL;
    return outer;
}

static Item js_interp_read_resolved(JsInterpFrame* frame, NameEntry* entry,
        String* unresolved_name, bool with_lookup_completed);

Item js_interp_read_lookup(JsInterpFrame* frame, const JsInterpLookup* lookup,
        String* name, bool with_lookup_completed) {
    switch (lookup->kind) {
    case JS_INTERP_LOOKUP_SLOT:
        return js_interp_env_binding_read(lookup->env, lookup->entry);
    case JS_INTERP_LOOKUP_EVAL: {
        Item value = make_js_undefined();
        js_interp_env_get_eval_binding(lookup->env, js_interp_name_key(name), &value);
        return value;
    }
    case JS_INTERP_LOOKUP_ARGUMENTS:
        return js_interp_arguments_read(lookup->env);
    case JS_INTERP_LOOKUP_OBJECT:
        return js_with_get_binding_value((Item){.item = lookup->env->with_object},
            js_interp_name_key(name), frame->strict);
    case JS_INTERP_LOOKUP_OUTER:
        break;
    }
    if (js_interp_hosted_bindings()) return js_interp_host_global(js_interp_name_key(name),
        ItemNull, JS_INTERP_HOST_GET);
    RuntimeModuleStateScope module_state(context);
    if (!js_interp_activate_outer_script(&module_state, lookup->outer_script)) {
        return ItemError;
    }
    JsInterpFrame outer = js_interp_outer_frame(frame, lookup->outer_script);
    return js_interp_read_resolved(&outer, js_interp_scope_find_name(
        lookup->outer_script->global_scope, name), name, with_lookup_completed);
}

Item js_interp_write_lookup(JsInterpFrame* frame, const JsInterpLookup* lookup,
        String* name, Item value, bool initialize, bool with_lookup_completed) {
    switch (lookup->kind) {
    case JS_INTERP_LOOKUP_SLOT:
        return js_interp_env_binding_write(frame, lookup->env, lookup->entry, value,
            initialize);
    case JS_INTERP_LOOKUP_EVAL: {
        Item stored = js_interp_env_set_eval_binding(lookup->env,
            js_interp_name_key(name), value);
        return item_is_error(stored) ? stored : value;
    }
    case JS_INTERP_LOOKUP_ARGUMENTS:
        return js_interp_arguments_write(lookup->env, value);
    case JS_INTERP_LOOKUP_OBJECT: {
        Item written = js_set_with_binding_base((Item){.item = lookup->env->with_object},
            js_interp_name_key(name), value, frame->strict);
        return item_is_error(written) ? written : value;
    }
    case JS_INTERP_LOOKUP_OUTER:
        break;
    }
    if (js_interp_hosted_bindings()) return js_interp_host_global(js_interp_name_key(name),
        value, JS_INTERP_HOST_SET, frame->strict);
    RuntimeModuleStateScope module_state(context);
    if (!js_interp_activate_outer_script(&module_state, lookup->outer_script)) {
        return ItemError;
    }
    JsInterpFrame outer = js_interp_outer_frame(frame, lookup->outer_script);
    return js_interp_write_binding(&outer, js_interp_scope_find_name(
        lookup->outer_script->global_scope, name), name, value, initialize, true,
        with_lookup_completed);
}

// Whether a name that no linked record binds still resolves: a top-level binding
// or import of the outer Script, or a global.
bool js_interp_outer_name_exists(JsScript* script, String* name,
        bool with_lookup_completed) {
    Item key = js_interp_name_key(name);
    if (js_interp_hosted_bindings()) return js_interp_global_exists(key, false);
    if (js_interp_scope_find_name(script->global_scope, name) ||
            js_interp_import_binding(script, NULL, name)) return true;
    return js_interp_global_exists(key, with_lookup_completed);
}

// A var that direct eval created is deletable (CreateMutableBinding(N, true)).
// A null key tombstones its pair, which no name lookup matches again.
Item js_interp_env_delete_eval_binding(JsInterpEnv* env, Item key) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> bindings_root(roots, (Item){.item = env->eval_bindings}), key_root(roots, key);
    for (int64_t index = js_array_length(bindings_root.get()) - 2; index >= 0; index -= 2) {
        Item equal = js_strict_equal(js_interp_array_at(bindings_root.get(), index), key_root.get());
        if (!item_is_error(equal) && js_is_truthy(equal)) {
            Item cleared = js_interp_array_store(bindings_root.get(), index, ItemNull);
            if (item_is_error(cleared)) return cleared;
            cleared = js_interp_array_store(bindings_root.get(), index + 1, make_js_undefined());
            if (item_is_error(cleared)) return cleared;
            break;
        }
    }
    return (Item){.item = b2it(true)};
}

// DeleteBinding for an identifier reference. An Object Environment Record
// answers first; a var direct eval created is deletable, and every other
// declarative binding is not.
Item js_interp_delete_identifier(JsInterpFrame* frame,
        JsIdentifierNode* identifier) {
    String* name = identifier->name;
    Item key = js_interp_name_key(name);
    bool by_name = js_interp_resolves_by_name(frame, identifier->entry);
    JsInterpLookup lookup = {};
    JsInterpEnv* eval_env = NULL;
    NameEntry* entry = identifier->entry ? identifier->entry
        : js_interp_host ? js_interp_find_binding(frame, name) : NULL;
    bool declared = entry != NULL;
    if (by_name) {
        Item failure = ItemNull;
        lookup = js_interp_lookup_name(frame, identifier->entry, name, &failure);
        if (item_is_error(failure)) return failure;
        if (lookup.kind == JS_INTERP_LOOKUP_OBJECT) return js_interp_host_property(
            (Item){.item = lookup.env->with_object}, key, ItemNull, JS_INTERP_HOST_DELETE, frame->strict);
        if (lookup.kind == JS_INTERP_LOOKUP_EVAL) eval_env = lookup.env;
        declared = lookup.kind != JS_INTERP_LOOKUP_OUTER ||
            js_interp_scope_find_name(lookup.outer_script->global_scope, name);
    } else {
        if (js_interp_name_equals(name, "arguments") &&
                js_interp_arguments_env_for_binding(frame, entry)) {
            return (Item){.item = b2it(false)};
        }
        eval_env = js_interp_find_eval_binding_env(frame, entry, key, NULL);
    }
    if (js_with_depth_active()) {
        Item captured = js_capture_with_binding_from(key, by_name
            ? js_interp_lookup_with_minimum_depth(frame, &lookup)
            : js_interp_with_minimum_depth(frame, identifier->entry));
        if (item_is_error(captured)) return captured;
        if (js_is_truthy(captured)) {
            Item base = js_get_last_with_binding_base_or_undefined(key);
            return js_interp_host ? js_interp_host_property(base, key, ItemNull, JS_INTERP_HOST_DELETE, frame->strict)
                : js_delete_property(base, key);
        }
    }
    if (!eval_env && (!by_name || lookup.kind == JS_INTERP_LOOKUP_OUTER)) {
        if (js_interp_host) {
            bool global = by_name || !entry || (entry->scope == frame->script->global_scope &&
                !entry->is_lexical && js_interp_eval_vars(frame->script) == JS_INTERP_EVAL_VARS_GLOBAL);
            return global ? js_interp_host_global(key, ItemNull, JS_INTERP_HOST_DELETE, frame->strict)
                : (Item){.item = b2it(false)};
        }
        return js_delete_identifier_with_binding(key, declared ? 1 : 0);
    }
    return eval_env ? js_interp_env_delete_eval_binding(eval_env, key)
        : (Item){.item = b2it(false)};
}

// Stop at the first owner. A dynamic record before it can change the
// meaning of the name, so leave the entire lookup to ResolveBinding (D8.4.3).
JsInterpEnv* js_interp_plain_environment(const JsInterpFrame* frame, const NameEntry* entry) {
    if (!entry || !entry->scope || entry->slot < 0 || !frame->script || frame->parameter_scope ||
            entry->scope == frame->script->global_scope || !js_interp_host ||
            !js_interp_host->ordinary_execution || frame->script->is_eval_script ||
            frame->script->dynamic_source || frame->script->eval_caller_script ||
            js_with_depth_active() || js_interp_name_equals(entry->name, "arguments") ||
            js_interp_name_equals(entry->name, "this")) return NULL;
    for (JsInterpEnv* env = frame->env; env; env = env->outer) {
        if (env->eval_bindings || env->eval_script || env->binding_role == JS_INTERP_ENV_WITH_OBJECT)
            return NULL;
        if (!js_interp_env_has_binding(env, entry)) continue;
        if (env->host_cells || env->source_module || (uint32_t)entry->slot >= env->slot_count ||
                (env->binding_role != JS_INTERP_ENV_ORDINARY &&
                 env->binding_role != JS_INTERP_ENV_BODY_VARS)) return NULL;
        return env;
    }
    return NULL;
}

Item js_interp_read_binding(JsInterpFrame* frame, NameEntry* entry,
        String* unresolved_name) {
    if (!frame) return ItemError;
    JsInterpLocal local;
    if (js_interp_local(frame, entry, &local)) {
        Item value = local.borrow(frame);
        if (value.item == ITEM_JS_TDZ) return js_interp_tdz_error(entry->name);
        if (get_type_id(value) == LMD_TYPE_STRING) fn_string_freeze(value.get_string());
        return js_retain_scalar(value);
    }
    if (frame->parameter_scope && entry &&
            entry->scope == frame->parameter_scope)
        return frame->parameter_values[entry->slot];
    if (unresolved_name && js_interp_name_equals(unresolved_name, "this")) {
        return js_interp_frame_this(frame);
    }
    if (unresolved_name && !entry &&
            js_interp_name_equals(unresolved_name, "new.target")) {
        return js_interp_frame_new_target(frame);
    }
    if (unresolved_name && !entry && js_interp_name_equals(unresolved_name, "import.meta")) {
        if (!frame->script || !frame->script->is_es_module) {
            return js_throw_syntax_error(js_make_string("import.meta outside module"));
        }
        RootFrame roots(2);
        Rooted<Item> meta(roots, js_get_import_meta());
        Rooted<Item> url(roots, js_make_string(jm_document_script_base_url(
            context ? context->runtime : NULL, frame->script->reference)));
        Item stored = js_set_key_cstr(meta.get(), "url", url.get());
        return item_is_error(stored) ? stored : meta.get();
    }
    // D8.4.3: linked eval code resolves by name through its caller's live
    // environments. The record that answers also bounds the `with` probe.
    bool by_name = unresolved_name && js_interp_resolves_by_name(frame, entry);
    JsInterpLookup lookup = {};
    if (by_name) {
        Item failure = ItemNull;
        lookup = js_interp_lookup_name(frame, entry, unresolved_name, &failure);
        if (item_is_error(failure)) return failure;
    }
    // Object Environment Records sit in front of lexical bindings. Probe
    // before reading the static NameEntry so an outer TDZ does not mask a
    // visible `with` property.
    bool with_lookup_completed = false;
    if (unresolved_name && js_with_depth_active()) {
        Item key = js_interp_name_key(unresolved_name);
        Item captured = js_capture_with_binding_from(key, by_name
            ? js_interp_lookup_with_minimum_depth(frame, &lookup)
            : js_interp_with_minimum_depth(frame, entry));
        if (item_is_error(captured)) return captured;
        with_lookup_completed = true;
        if (js_is_truthy(captured)) {
            Item base = js_get_last_with_binding_base_or_undefined(key);
            return js_with_get_binding_value(base, key, frame->strict);
        }
    }
    if (by_name) {
        return js_interp_read_lookup(frame, &lookup, unresolved_name,
            with_lookup_completed);
    }
    return js_interp_read_resolved(frame, entry, unresolved_name, with_lookup_completed);
}

// A linked eval keeps its top-level declarations in its boundary record; every
// other Script keeps them in its module slab.
bool js_interp_entry_in_slab(const JsInterpFrame* frame, const NameEntry* entry) {
    return !js_interp_hosted_bindings() && entry->scope == frame->script->global_scope &&
        !js_interp_script_is_linked_eval(frame->script);
}

bool js_interp_host_global_binding(const JsInterpFrame* frame, const NameEntry* entry) {
    if (!js_interp_host || !entry || entry->is_lexical) return false;
    // ordinary local/capture scopes cannot be a Script's Object Environment Record.
    if (js_interp_host->ordinary_execution && entry->scope != frame->script->global_scope) return false;
    JsInterpEnv* owner = js_interp_find_env(frame->env, entry->scope);
    return (owner && owner->binding_role == JS_INTERP_ENV_GLOBAL_OBJECT) ||
        (entry->scope == frame->script->global_scope &&
         js_interp_eval_vars(frame->script) == JS_INTERP_EVAL_VARS_GLOBAL);
}

// GetValue on a binding the static scope graph resolved: the implicit
// `arguments`, vars direct eval added, an import,
// a global, then its slab or environment slot.
static Item js_interp_read_resolved(JsInterpFrame* frame, NameEntry* entry,
        String* unresolved_name, bool with_lookup_completed) {
    if (unresolved_name && js_interp_name_equals(unresolved_name, "arguments")) {
        JsInterpEnv* arguments_env = js_interp_arguments_env_for_binding(frame, entry);
        if (arguments_env) return js_interp_arguments_read(arguments_env);
    }
    if (unresolved_name) {
        Item eval_value = ItemNull;
        if (js_interp_find_eval_binding_env(frame, entry,
                js_interp_name_key(unresolved_name), &eval_value)) {
            return eval_value;
        }
    }
    if (!entry && unresolved_name) {
        // Annex-B companions are discovered while later block declarations
        // are built, after an earlier identifier node captured no static entry.
        entry = js_interp_find_binding(frame, unresolved_name);
    }
    if (js_interp_host_global_binding(frame, entry)) {
        return js_interp_host_global(js_interp_name_key(entry->name), ItemNull, JS_INTERP_HOST_GET);
    }
    JsInterpModuleBinding* imported = js_interp_import_binding(frame->script,
        entry, unresolved_name);
    if (imported) return js_interp_read_import_binding(frame->script, imported);
    if (!entry) {
        if (js_interp_name_equals(unresolved_name, "undefined")) return make_js_undefined();
        Item key = js_interp_name_key(unresolved_name);
        if (with_lookup_completed) {
            // ResolveBinding already completed Object Environment HasBinding;
            // revisiting the with-aware global path repeats Proxy [[Has]].
            return js_interp_global_read(key);
        }
        if (!js_interp_global_exists(key)) return js_interp_tdz_error(unresolved_name);
        Item global_value = js_interp_global_read(key);
        // a realm lexical still in its TDZ must throw on read.
        if (global_value.item == ITEM_JS_TDZ) return js_interp_tdz_error(unresolved_name);
        return global_value;
    }
    if (js_interp_entry_in_slab(frame, entry)) {
        Item value = lambda_active_module_var_at((uint32_t)entry->slot);
        return value.item == ITEM_JS_TDZ ? js_interp_tdz_error(entry->name) : value;
    }
    return js_interp_env_binding_read(js_interp_find_binding_env(frame->env, entry),
        entry);
}

Item js_interp_write_binding(JsInterpFrame* frame, NameEntry* entry,
        String* unresolved_name, Item value, bool initialize,
        bool allow_eval_bindings, bool with_lookup_completed) {
    if (!frame) return ItemError;
    int local = js_interp_activation_slot(frame, entry);
    if (local >= 0) {
        Item refused = ItemNull;
        if (!initialize && js_interp_binding_write_refused(frame, entry,
                frame->activation->values[local], &refused)) return refused;
        JsInterpLocal{NULL, (uint32_t)local}.store(frame, value);
        return value;
    }
    String* name = entry ? entry->name : unresolved_name;
    Item key = js_interp_name_key(name);
    // D8.4.3: linked eval code writes the caller binding its name finds.
    if (name && js_interp_resolves_by_name(frame, entry)) {
        Item failure = ItemNull;
        JsInterpLookup lookup = js_interp_lookup_name(frame, entry, name, &failure);
        if (item_is_error(failure)) return failure;
        return js_interp_write_lookup(frame, &lookup, name, value, initialize,
            with_lookup_completed);
    }
    if (js_interp_import_binding(frame->script, entry, name)) {
        if (initialize) return value;
        return js_throw_type_error("Assignment to constant variable");
    }
    Item eval_value = ItemNull;
    JsInterpEnv* eval_env = !initialize && allow_eval_bindings ? js_interp_find_eval_binding_env(
        frame, entry, key, &eval_value) : NULL;
    if (eval_env) {
        Item stored = js_interp_env_set_eval_binding(eval_env, key, value);
        if (item_is_error(stored)) return stored;
        js_interp_publish_export_bindings(frame->script, entry, value);
        return value;
    }
    if (js_interp_host && (!entry || js_interp_host_global_binding(frame, entry))) {
        int operation = !initialize ? JS_INTERP_HOST_SET
            : get_type_id(value) == LMD_TYPE_UNDEFINED ? JS_INTERP_HOST_DECLARE
            : entry && entry->node && entry->node->node_type == AST_NODE_FUNC
                ? JS_INTERP_HOST_DECLARE_FUNCTION : JS_INTERP_HOST_SET;
        if (!frame->script->is_module && !frame->script->is_eval_script)
            operation |= JS_INTERP_HOST_SCRIPT;
        return js_interp_host_global(key, value, operation, frame->strict);
    }
    if (!entry) {
        return js_interp_global_write(key, value, frame->strict);
    }
    if (js_interp_entry_in_slab(frame, entry)) {
        Item refused = ItemNull;
        if (!initialize && js_interp_binding_write_refused(frame, entry,
                lambda_active_module_var_at((uint32_t)entry->slot), &refused)) {
            return refused;
        }
        lambda_active_module_var_store((uint32_t)entry->slot, value);
        JsInterpEvalVars eval_vars = js_interp_eval_vars(frame->script);
        if (frame->script->is_module || eval_vars == JS_INTERP_EVAL_VARS_PRIVATE ||
                (entry->is_lexical && eval_vars != JS_INTERP_EVAL_VARS_SCRIPT)) {
            // Module declarations (including the synthetic CJS wrapper),
            // strict eval declarations, and eval lexicals stay in their
            // private slab; they never publish realm-global records.
        } else if (!entry->is_lexical) {
            if (initialize) {
                // $262.evalScript evaluates a Script, not an EvalCode
                // record: CreateGlobalVarBinding creates the same
                // non-configurable property as a top-level `var`.
                if (eval_vars == JS_INTERP_EVAL_VARS_GLOBAL) {
                    js_define_global_eval_var_property(key, value);
                } else {
                    js_define_global_var_property(key, value);
                }
                // An indirect eval has a private execution slab. Let the
                // pre-existing Script binding remain the global-property
                // synchronization owner instead of replacing it here.
                if (!frame->script->is_eval_script) {
                    js_register_global_var_module_binding(key, entry->slot);
                }
            } else {
                Item global_written = js_interp_global_write(key, value, frame->strict);
                if (item_is_error(global_written)) return global_written;
            }
        } else if (initialize) {
            // The realm record reads this slot, so later scripts and dynamic
            // source observe every later write and its TDZ (JSI35).
            js_global_lexical_declare_module_slot(key, entry->slot,
                entry->is_const ? 1 : 0);
        }
        js_interp_publish_export_bindings(frame->script, entry, value);
        return value;
    }
    return js_interp_env_binding_write(frame, js_interp_find_binding_env(frame->env, entry),
        entry, value, initialize);
}

JsInterpCompletion js_interp_initialize_scope(JsInterpFrame* frame,
        NameScope* scope, bool initialize_functions) {
    if (!scope) return js_interp_normal(make_js_undefined());
    if (js_interp_scope_slot_count(scope) < 0) return js_interp_throw(ItemError);
    JsInterpEvalVars eval_vars = frame ? js_interp_eval_vars(frame->script)
        : JS_INTERP_EVAL_VARS_SCRIPT;
    if (!js_interp_hosted_bindings() && frame && !frame->script->is_module &&
            scope == frame->script->global_scope) {
        // GlobalDeclarationInstantiation validates every lexical name before
        // it creates any binding, so a later collision cannot leak an earlier
        // declaration into the realm. Eval code instead gets a fresh lexical
        // environment, but its var names cannot shadow a global lexical.
        for (NameEntry* entry = scope->first; entry; entry = entry->next) {
            if (!entry->name) continue;
            Item key = js_interp_name_key(entry->name);
            if (eval_vars == JS_INTERP_EVAL_VARS_SCRIPT && entry->is_lexical) {
                Item status = js_evalscript_check_global_lex_decl(key);
                if (item_is_error(status)) return js_interp_throw(status);
            } else if (eval_vars == JS_INTERP_EVAL_VARS_GLOBAL && !entry->is_lexical &&
                    js_global_lexical_binding_exists(key)) {
                return js_interp_throw(js_throw_syntax_error(js_make_string(
                    "Eval var conflicts with lexical declaration")));
            }
        }
        // $262.evalScript additionally uses Script's global var/function
        // checks.  Validate the complete declaration set before slot or
        // property initialization so a rejected script remains atomic. A
        // direct eval nested in that Script is still eval code.
        if (frame->script->is_eval_script && eval_vars == JS_INTERP_EVAL_VARS_SCRIPT) {
            for (NameEntry* entry = scope->first; entry; entry = entry->next) {
                if (entry->is_lexical || !entry->name) continue;
                Item status = entry->node && entry->node->node_type == AST_NODE_FUNC
                    ? js_evalscript_check_global_function_decl(
                        js_interp_name_key(entry->name))
                    : js_evalscript_check_global_var_decl(
                        js_interp_name_key(entry->name));
                if (item_is_error(status)) return js_interp_throw(status);
            }
        }
    }
    for (NameEntry* entry = scope->first; entry; entry = entry->next) {
        JsInterpEnv* owner = js_interp_find_env(frame->env, scope);
        if (owner && !js_interp_env_has_binding(owner, entry)) continue;
        if (js_interp_host && eval_vars == JS_INTERP_EVAL_VARS_GLOBAL && entry->is_annex_b_companion) {
            Item allowed = js_interp_host_global(js_interp_name_key(entry->name),
                (Item){.item = b2it(true)}, JS_INTERP_HOST_CHECK_DECLARE);
            if (item_is_error(allowed)) return js_interp_throw(allowed);
            if (owner) js_interp_env_slot_store(owner, entry->slot, allowed);
            if (!js_is_truthy(allowed)) continue;
        }
        Item initial = entry->is_lexical ? (Item){.item = ITEM_JS_TDZ}
            : make_js_undefined();
        if (!js_interp_hosted_bindings() && !entry->is_lexical && entry->scope == frame->script->global_scope &&
                !frame->script->is_module &&
                eval_vars != JS_INTERP_EVAL_VARS_PRIVATE) {
            Item key = js_interp_name_key(entry->name);
            // a later classic script reuses its existing global var binding.
            Item global = js_get_global_this();
            Item exists = js_has_own_property(global, key);
            if (item_is_error(exists)) return js_interp_throw(exists);
            if (js_is_truthy(exists)) {
                initial = js_interp_property_read(global, key);
                if (item_is_error(initial)) return js_interp_throw(initial);
            }
        }
        Item stored = js_interp_write_binding(frame, entry, NULL, initial, true);
        if (item_is_error(stored)) return js_interp_throw(stored);
    }
    if (!initialize_functions) return js_interp_normal(make_js_undefined());
    return js_interp_initialize_function_declarations(frame, scope);
}

JsInterpCompletion js_interp_initialize_function_declarations(
        JsInterpFrame* frame, NameScope* scope) {
    if (!scope) return js_interp_normal(make_js_undefined());
    for (NameEntry* entry = scope->first; entry; entry = entry->next) {
        JsInterpEnv* owner = js_interp_find_env(frame->env, scope);
        if (owner && !js_interp_env_has_binding(owner, entry)) continue;
        JsFunctionNode* function = js_interp_declared_function(entry, scope);
        if (!function) continue;
        RootFrame roots(1);
        bool native_build_string = frame->script->test262_native_build_string &&
            scope == frame->script->global_scope &&
            js_interp_name_equals(entry->name, "buildString");
        Rooted<Item> function_root(roots, native_build_string
            ? js_new_native_function(js_test262_build_string)
            : js_interp_make_function(frame, function));
        if (item_is_error(function_root.get())) return js_interp_throw(function_root.get());
        Item stored = js_interp_write_binding(frame, entry, NULL, function_root.get(), true);
        if (item_is_error(stored)) return js_interp_throw(stored);
        if (!js_interp_hosted_bindings() && entry->scope == frame->script->global_scope && !frame->script->is_module) {
            // Caller-context and strict eval functions were fully published by
            // the binding write above; a linked eval instantiates its own.
            JsInterpEvalVars eval_vars = js_interp_eval_vars(frame->script);
            Item key = js_interp_name_key(entry->name);
            if (eval_vars == JS_INTERP_EVAL_VARS_GLOBAL) {
                Item global_written = js_interp_global_write(key,
                    function_root.get(), frame->strict ? 1 : 0);
                if (item_is_error(global_written)) return js_interp_throw(global_written);
            } else if (eval_vars == JS_INTERP_EVAL_VARS_SCRIPT) {
                // A Script function declaration creates a global function
                // binding, which may tighten a configurable property's
                // attributes to writable/enumerable/non-configurable.
                js_define_global_function_property(key, function_root.get());
            }
        }
    }
    return js_interp_normal(make_js_undefined());
}

JsInterpCompletion js_interp_bind_named_function_expression_self(
        JsInterpFrame* frame, JsFunction* function, Item callable) {
    JsFunctionNode* ast = function ? js_fn_ast_function(function) : NULL;
    if (!frame || !ast || ast->node_type != AST_NODE_FUNC_EXPR || !ast->name ||
            !ast->vars) {
        return js_interp_normal(make_js_undefined());
    }
    for (NameEntry* entry = ast->vars->first; entry; entry = entry->next) {
        if (entry->node != (AstNode*)ast ||
                !js_interp_name_matches(entry->name, ast->name)) continue;
        Item stored = js_interp_write_binding(frame, entry, NULL, callable, true);
        return item_is_error(stored) ? js_interp_throw(stored)
            : js_interp_normal(make_js_undefined());
    }
    return js_interp_normal(make_js_undefined());
}
