// Script entry, module linking and export publication.
#include "js_interp_internal.hpp"
#include "js_source_module.hpp"
#include "../runtime/activation.h"
#include "js_execution_internal.hpp"
#include <limits.h>
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "../dom/dom.h"
#include "js_event_loop.h"
#include "js_exec_profile.h"
#include "../runtime/gc/gc_heap.h"
#include "../runtime/heap_api.h"
#include "../runtime/module_registry.h"
#include "../runtime/side_stack.h"
#include "lib/log.h"
#include "lib/file.h"
#include "lib/mempool.h"
#include "lib/memtrack.h"
#include "radiant/tagged.hpp"
#include "lib/url.h"

// every walker entry installs MVP operations; native ABI callbacks restore the
// caller's profile without selecting a separate interpreter (D8.4.4).
__thread const JsInterpHostOps* js_interp_host = NULL;
JsInterpHostScope::JsInterpHostScope(const JsInterpHostOps* ops)
    : previous_(js_interp_host) { js_interp_host = ops; }
JsInterpHostScope::~JsInterpHostScope() { js_interp_host = previous_; }

static Item js_interp_load_es_module(Runtime* runtime, const char* filename, bool* fetch_failed);

JsInterpModuleBinding* js_interp_import_binding(JsScript* script,
        NameEntry* entry, String* local_name) {
    // direct scope records imports on declarations/specifiers; resolved locals
    // must not rescan the module's import list on every read and write (D8.2.4).
    if (entry && (!entry->node || (entry->node->node_type != AST_NODE_IMPORT &&
            entry->node->node_type != AST_NODE_IMPORT_SPECIFIER))) return NULL;
    for (JsInterpModuleBinding* binding = script ? script->interp_imports : NULL;
            binding; binding = binding->next) {
        if (entry) {
            if (binding->entry == entry) return binding;
            continue;
        }
        // Parser recovery can leave an unbound identifier. Only that case can
        // resolve an import by spelling; a local shadow must keep its binding.
        if (js_interp_name_matches(binding->local_name, local_name)) return binding;
    }
    return NULL;
}

static JsInterpModuleBinding* js_interp_add_reexport_binding(JsScript* script,
        String* local_name, String* export_name, String* source) {
    if (!script || !js_script_execution_pool(script) ||
            !js_script_execution_name_pool(script) || !local_name ||
            !export_name || !source) return NULL;
    for (JsInterpModuleBinding* binding = script->interp_exports; binding;
            binding = binding->next) {
        if (binding->source && js_interp_name_matches(binding->source, source) &&
                js_interp_name_matches(binding->local_name, local_name) &&
                js_interp_name_matches(binding->export_name, export_name)) {
            return binding;
        }
    }
    Pool* overlay_pool = js_script_execution_pool(script);
    NamePool* overlay_names = js_script_execution_name_pool(script);
    JsInterpModuleBinding* binding = (JsInterpModuleBinding*)pool_calloc(overlay_pool,
        sizeof(JsInterpModuleBinding));
    if (!binding) return NULL;
    binding->local_name = name_pool_create_len(overlay_names, local_name->chars,
        local_name->len);
    binding->export_name = name_pool_create_len(overlay_names, export_name->chars,
        export_name->len);
    binding->source = name_pool_create_len(overlay_names, source->chars, source->len);
    if (!binding->local_name || !binding->export_name || !binding->source) return NULL;
    binding->kind = JS_INTERP_MODULE_BINDING_EXPORT;
    binding->star_export = true;
    binding->next = script->interp_exports;
    script->interp_exports = binding;
    return binding;
}

static bool js_interp_has_explicit_export(JsScript* script, String* export_name) {
    for (JsInterpModuleBinding* binding = script ? script->interp_exports : NULL;
            binding; binding = binding->next) {
        if (!binding->star_export && js_interp_name_matches(binding->export_name,
                export_name)) return true;
    }
    return false;
}

static JsScript* js_interp_script_for_reference(Runtime* runtime,
        const char* reference) {
    if (!runtime || !runtime->scripts || !reference) return NULL;
    for (int index = 0; index < runtime->scripts->length; index++) {
        JsScript* candidate = js_script_from_script((Script*)runtime->scripts->data[index]);
        if (candidate && candidate->reference &&
                strcmp(candidate->reference, reference) == 0) {
            return candidate;
        }
    }
    return NULL;
}

void js_resolve_script_module_path(Runtime* runtime,
        const char* script_reference, const char* specifier, int spec_len,
        char* out, int out_size) {
    if (!jm_resolve_document_module_path(runtime, script_reference,
            specifier, spec_len, out, out_size)) {
        jm_resolve_module_path(script_reference ? script_reference : ".",
            specifier, spec_len, out, out_size);
    }
}

static Item js_interp_store_export(Item namespace_obj, String* name, Item value) {
    RootFrame roots(3);
    Rooted<Item> owner(roots, namespace_obj), stored(roots, value), key(roots, ItemNull);
    key.set(js_interp_name_key(name));
    if (get_type_id(owner.get()) == LMD_TYPE_MAP && js_input && name &&
            !js_find_shape_entry(owner.get(), name->chars, (int)name->len)) {
        String* canonical = heap_create_name(name->chars, name->len);
        if (!canonical) return ItemError;
        key.set((Item){.item = s2it(canonical)});
        // live exports change kinds; a packed undefined lane rebuilt the entire namespace per function.
        map_put_heap(owner.get().map, it2s(key.get()), stored.get(), js_input, true);
        return stored.get();
    }
    return js_set_key_default(owner.get(), key.get(), stored.get());
}

static void js_interp_propagate_reexports(Runtime* runtime, const char* source_ref,
        String* source_name, Item value, int depth) {
    if (!runtime || !source_ref || !source_name || depth > 64) return;
    for (int index = 0; runtime->scripts && index < runtime->scripts->length; index++) {
        JsScript* candidate = js_script_from_script((Script*)runtime->scripts->data[index]);
        if (!candidate || !candidate->is_es_module ||
                !candidate->reference) continue;
        ModuleDescriptor* module = module_get_for_runtime(runtime, candidate->reference);
        if (!module) continue;
        for (JsInterpModuleBinding* binding = candidate->interp_exports;
                binding; binding = binding->next) {
            if (!binding->source || !js_interp_name_matches(binding->local_name, source_name)) {
                continue;
            }
            char resolved[512];
            js_resolve_script_module_path(runtime, candidate->reference, binding->source->chars,
                (int)binding->source->len, resolved, (int)sizeof(resolved));
            if (strcmp(resolved, source_ref) != 0) continue;
            js_interp_store_export(module->namespace_obj, binding->export_name, value);
            js_interp_propagate_reexports(runtime, candidate->reference,
                binding->export_name, value, depth + 1);
        }
    }
}

static Item js_interp_read_module_export(Runtime* runtime, const char* reference,
        String* export_name, int depth) {
    if (!runtime || !reference || !export_name || depth > 64) return ItemError;
    Item namespace_obj = js_module_get(js_make_string(reference));
    if (get_type_id(namespace_obj) == LMD_TYPE_NULL) {
        return js_throw_reference_error(js_make_string("imported module is unavailable"));
    }
    JsScript* source_script = js_interp_script_for_reference(runtime, reference);
    for (JsInterpModuleBinding* binding = source_script
            ? source_script->interp_exports : NULL; binding; binding = binding->next) {
        if (!binding->source || !js_interp_name_matches(binding->export_name, export_name)) {
            continue;
        }
        char resolved[512];
        js_resolve_script_module_path(runtime, reference, binding->source->chars,
            (int)binding->source->len, resolved, (int)sizeof(resolved));
        if (binding->namespace_binding) return js_module_get(js_make_string(resolved));
        return js_interp_read_module_export(runtime, resolved, binding->local_name,
            depth + 1);
    }
    Item has_export = js_has_own_property(namespace_obj, js_interp_name_key(export_name));
    if (item_is_error(has_export)) return has_export;
    if (!js_is_truthy(has_export)) {
        return js_throw_reference_error(js_make_string("imported binding is uninitialized"));
    }
    return js_interp_property_read(namespace_obj, js_interp_name_key(export_name));
}

Item js_interp_read_import_binding(JsScript* script,
        JsInterpModuleBinding* binding) {
    if (!script || !binding) return ItemError;
    char resolved[512];
    js_resolve_script_module_path(context ? context->runtime : NULL,
        script->reference, binding->source->chars,
        (int)binding->source->len, resolved, (int)sizeof(resolved));
    Item namespace_obj = js_module_get(js_make_string(resolved));
    if (get_type_id(namespace_obj) == LMD_TYPE_NULL) {
        return js_throw_reference_error(js_make_string("imported module is unavailable"));
    }
    return binding->namespace_binding ? namespace_obj : js_interp_read_module_export(
        context ? context->runtime : NULL, resolved, binding->export_name, 0);
}

extern "C" void js_interp_publish_export_bindings(JsScript* script,
        NameEntry* entry, Item value) {
    if (!script || !script->is_es_module || !entry ||
        entry->scope != script->global_scope) return;
    JsInterpModuleBinding* first = script->interp_exports;
    while (first && (first->source || first->entry != entry)) first = first->next;
    // local/parameter writes do not publish exports or resolve a module path.
    if (!first) return;
    ModuleDescriptor* module = module_get_for_runtime(context ? context->runtime : NULL,
        script->reference);
    if (!module) return;
    RootFrame roots(2);
    Rooted<Item> namespace_obj(roots, module->namespace_obj), value_root(roots, value);
    for (JsInterpModuleBinding* binding = first; binding; binding = binding->next) {
        if (!binding->source && binding->entry == entry) {
            js_interp_store_export(namespace_obj.get(), binding->export_name, value_root.get());
            js_interp_propagate_reexports(context ? context->runtime : NULL,
                script->reference, binding->export_name, value_root.get(), 0);
        }
    }
}

static Item js_interp_publish_export_value(JsInterpFrame* frame,
        Item namespace_obj, String* export_name, Item value) {
    Item stored = js_interp_store_export(namespace_obj, export_name, value);
    if (item_is_error(stored)) return stored;
    js_interp_propagate_reexports(context ? context->runtime : NULL,
        frame && frame->script ? frame->script->reference : NULL, export_name, value, 0);
    return stored;
}

// Export declarations can bind through a destructuring pattern. Every bound
// name is an exported local binding and must be published after initialization.
static Item js_interp_publish_pattern_exports(JsInterpFrame* frame,
        Item namespace_obj, JsAstNode* pattern) {
    if (!pattern) return make_js_undefined();
    if (pattern->node_type == AST_NODE_IDENT) {
        String* name = ((JsIdentifierNode*)pattern)->name;
        NameEntry* entry = js_interp_find_binding(frame, name);
        RootFrame roots(1);
        Rooted<Item> value_root(roots, js_interp_read_binding(frame, entry, name));
        if (item_is_error(value_root.get())) return value_root.get();
        return js_interp_publish_export_value(frame, namespace_obj, name, value_root.get());
    }
    if (pattern->node_type == AST_NODE_ASSIGN_PATTERN) {
        return js_interp_publish_pattern_exports(frame, namespace_obj,
            (JsAstNode*)((JsAssignmentPatternNode*)pattern)->left);
    }
    if (pattern->node_type == AST_NODE_REST_ELEMENT ||
            pattern->node_type == AST_NODE_REST_PROPERTY ||
            pattern->node_type == AST_NODE_SPREAD) {
        return js_interp_publish_pattern_exports(frame, namespace_obj,
            (JsAstNode*)((JsSpreadElementNode*)pattern)->argument);
    }
    if (pattern->node_type == AST_NODE_ARRAY_PATTERN) {
        for (JsAstNode* element = (JsAstNode*)((JsArrayPatternNode*)pattern)->elements;
                element; element = (JsAstNode*)element->next) {
            Item published = js_interp_publish_pattern_exports(frame, namespace_obj, element);
            if (item_is_error(published)) return published;
        }
        return make_js_undefined();
    }
    if (pattern->node_type == AST_NODE_MAP_PATTERN) {
        for (JsAstNode* property = (JsAstNode*)((JsObjectPatternNode*)pattern)->properties;
                property; property = (JsAstNode*)property->next) {
            JsAstNode* value = property->node_type == AST_NODE_PROPERTY
                ? (JsAstNode*)((JsPropertyNode*)property)->value
                : (JsAstNode*)((JsSpreadElementNode*)property)->argument;
            Item published = js_interp_publish_pattern_exports(frame, namespace_obj, value);
            if (item_is_error(published)) return published;
        }
    }
    return make_js_undefined();
}

JsInterpCompletion js_interp_exec_export(JsInterpFrame* frame,
        JsExportNode* exported) {
    if (!frame || !exported || !frame->script || !frame->script->is_es_module) {
        return js_interp_throw(js_throw_syntax_error(
            js_make_string("export outside module")));
    }
    RootFrame roots(5);
    Rooted<Item> namespace_root(roots, js_get_active_module_namespace());
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> source_namespace_root(roots, ItemNull);
    Rooted<Item> keys_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    if (exported->source) {
        char resolved[512];
        js_resolve_script_module_path(context ? context->runtime : NULL,
            frame->script->reference, exported->source->chars,
            (int)exported->source->len, resolved, (int)sizeof(resolved));
        source_namespace_root.set(js_module_get(js_make_string(resolved)));
        if (get_type_id(source_namespace_root.get()) == LMD_TYPE_NULL) {
            return js_interp_throw(js_throw_reference_error(
                js_make_string("re-exported module is unavailable")));
        }
    }
    JsInterpCompletion completion = js_interp_normal(make_js_undefined());
    if (exported->declaration) {
        completion = js_interp_exec(frame, exported->declaration);
        if (completion.kind != JS_INTERP_NORMAL) return completion;
        if (!exported->is_default &&
                (exported->declaration->node_type == AST_NODE_FUNC ||
                 exported->declaration->node_type == AST_NODE_CLASS ||
                 exported->declaration->node_type == AST_NODE_CLASS_EXPR)) {
            String* name = exported->declaration->node_type ==
                    AST_NODE_FUNC
                ? ((JsFunctionNode*)exported->declaration)->name
                : ((JsClassNode*)exported->declaration)->name;
            NameEntry* entry = js_interp_find_binding(frame, name);
            value_root.set(js_interp_read_binding(frame, entry, name));
            if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
            Item stored = js_interp_publish_export_value(frame, namespace_root.get(), name,
                value_root.get());
            if (item_is_error(stored)) return js_interp_throw(stored);
        } else if (!exported->is_default &&
                exported->declaration->node_type == AST_NODE_VAR_STAM) {
            JsVariableDeclarationNode* declaration =
                (JsVariableDeclarationNode*)exported->declaration;
            for (JsAstNode* declarator = (JsAstNode*)declaration->declarations;
                    declarator; declarator = (JsAstNode*)declarator->next) {
                JsVariableDeclaratorNode* variable =
                    (JsVariableDeclaratorNode*)declarator;
                Item stored = js_interp_publish_pattern_exports(frame,
                    namespace_root.get(), (JsAstNode*)variable->id);
                if (item_is_error(stored)) return js_interp_throw(stored);
            }
        }
    }
    if (exported->is_star && !exported->is_namespace) {
        keys_root.set(js_object_keys(source_namespace_root.get()));
        if (item_is_error(keys_root.get())) return js_interp_throw(keys_root.get());
        int64_t count = js_array_length(keys_root.get());
        for (int64_t index = 0; index < count; index++) {
            key_root.set(js_elements_get_int(keys_root.get(), index));
            if (item_is_error(key_root.get())) return js_interp_throw(key_root.get());
            if (get_type_id(key_root.get()) != LMD_TYPE_STRING) continue;
            String* name = it2s(key_root.get());
            // Export-star intentionally omits the source module's default.
            if (js_interp_name_equals(name, "default") ||
                    js_interp_has_explicit_export(frame->script, name)) continue;
            if (!js_interp_add_reexport_binding(frame->script, name, name,
                    exported->source)) {
                return js_interp_throw(ItemError);
            }
            value_root.set(js_interp_property_read(source_namespace_root.get(), key_root.get()));
            if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
            Item stored = js_interp_publish_export_value(frame, namespace_root.get(), name,
                value_root.get());
            if (item_is_error(stored)) return js_interp_throw(stored);
        }
    }
    for (JsAstNode* spec = exported->specifiers; spec;
            spec = (JsAstNode*)spec->next) {
        JsExportSpecifierNode* item = (JsExportSpecifierNode*)spec;
        if (exported->is_namespace) {
            value_root.set(source_namespace_root.get());
        } else if (exported->source) {
            value_root.set(js_interp_property_read(source_namespace_root.get(),
                js_interp_name_key(item->local_name)));
        } else {
            NameEntry* entry = js_interp_find_binding(frame, item->local_name);
            value_root.set(js_interp_read_binding(frame, entry, item->local_name));
        }
        if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
        Item stored = js_interp_publish_export_value(frame, namespace_root.get(),
            item->export_name, value_root.get());
        if (item_is_error(stored)) return js_interp_throw(stored);
    }
    if (!exported->is_default) return completion;
    if (exported->declaration &&
            (exported->declaration->node_type == AST_NODE_CLASS ||
             exported->declaration->node_type == AST_NODE_CLASS_EXPR)) {
        // ClassDefinitionEvaluation returns the class itself. This also
        // avoids looking up the synthetic "default" name assigned to an
        // anonymous default class solely for its inferred function name.
        value_root.set(completion.value);
    } else if (exported->declaration &&
            exported->declaration->node_type == AST_NODE_FUNC) {
        String* name = ((JsFunctionNode*)exported->declaration)->name;
        if (name) {
            NameEntry* entry = js_interp_find_binding(frame, name);
            value_root.set(js_interp_read_binding(frame, entry, name));
        } else {
            // Anonymous default function declarations are not local module
            // bindings. Materialize their one exported function identity here.
            value_root.set(js_interp_make_function(frame,
                (JsFunctionNode*)exported->declaration));
            if (!item_is_error(value_root.get())) {
                js_set_function_name(value_root.get(), js_make_string("default"));
            }
        }
    } else {
        value_root.set(completion.value);
    }
    if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
    Item stored = js_interp_publish_export_value(frame, namespace_root.get(),
        name_pool_create_len(frame->script->name_pool, "default", 7), value_root.get());
    return item_is_error(stored) ? js_interp_throw(stored) : completion;
}

// js_async_drive settles the carrier after a module body returns. Register
// parent propagation on that rejection first, so a dependency's dynamic import
// reacts before its importers' rejections are published.
static Item js_interp_module_async_reject(JsAsyncContextStateRecord* state,
        Item thrown) {
    Item rejection = js_interp_async_rejection(thrown);
    js_module_record_async_evaluation_error(state->module_specifier,
        js_error_lane_payload(rejection), state->promise);
    return rejection;
}

// A module body runs with its own file and namespace current; the activation
// switch carries both across its parks.
class JsModuleBodyScope {
    RuntimeCurrentFileScope current_file_;
    JsModuleNamespaceScope module_namespace_;

public:
    explicit JsModuleBodyScope(const JsAsyncContextStateRecord* state)
        : current_file_(context, state->module_path),
          module_namespace_(js_module_get(state->module_specifier), true) {}
};

extern "C" Item js_interp_module_async_body(Activation* self, Item unused) {
    (void)unused;
    JsAsyncContextStateRecord* state =
        (JsAsyncContextStateRecord*)activation_user(self);
    JsOwnedCallActivation call_facts;
    JsModuleBodyScope module_scope(state);
    JsScript* script = state->ast_module_script;
    JsInterpHostScope profile(script->runtime_ops);
    MvpLmdRealmScope realm(mvp_lmd_interpreter_program(script->runtime_ops));
    RootFrame roots(3);
    Rooted<Item> this_root(roots, make_js_undefined());
    Rooted<Item> new_target_root(roots, js_get_new_target());
    Rooted<Item> home_class_root(roots, ItemNull);
    JsInterpFrame frame = {script, NULL, this_root.home(), new_target_root.home(),
        home_class_root.home(), true, NULL, 0, NULL, false};
    frame.can_await = true;
    JsInterpCompletion result = js_interp_exec(&frame, (JsAstNode*)script->ast_root);
    ModuleDescriptor* module = module_get_for_runtime(context ? context->runtime : NULL,
        script->reference);
    if (result.kind == JS_INTERP_NORMAL) {
        if (module) { module->initialized = true; module->loading = false; }
        js_module_complete_tla_body(state->module_specifier);
        return make_js_undefined();
    }
    if (module) module->loading = false;
    return js_interp_module_async_reject(state, result.value);
}

Item js_interp_execute_script(Runtime* runtime, JsScript* script,
        uint64_t* result_home) {
    if (!runtime || !script || !script->ast_root) return ItemError;
    EvalContext* eval = NULL;
    bool reusing_context = false;
    if (!js_prepare_eval_context(runtime, true, &eval, &reusing_context)) return ItemError;
    (void)eval;
    // direct module/agent entry shares the source entry's realm clock (D7.2.2).
    (void)js_performance_time_origin_ms();
    if (runtime->dom_ui_context) dom_set_ui_context(runtime->dom_ui_context);
    // DOM wrapper construction interns runtime property names, so it must run
    // after the common JS name pool becomes dynamic, as it does on the MIR path.
    if (!js_activate_runtime_name_pool()) return ItemError;
    RuntimeExecutionScope execution_scope;
    js_event_loop_begin_script_turn(execution_scope.is_outermost());
    RuntimeCurrentFileScope current_file(context, js_interp_script_origin(script));
    // Nested dynamic code (eval, Function constructors) allocates into its
    // caller's Input; a fresh arena per call would grow with every eval.
    if (execution_scope.is_outermost() || !js_input) {
        js_runtime_set_input(Input::create(context->pool));
    }
    const JsInterpHostOps* ops = mvp_lmd_interpreter_ops(runtime);
    if (!ops) return runtime_publish_result(context, ItemError);
    script->runtime_ops = ops;
    JsInterpHostScope profile(ops);
    MvpLmdRealmScope realm(mvp_lmd_interpreter_program(ops));
    // Rejection happens before declaration instantiation or a user-visible
    // runtime action, but after the realm exists so its SyntaxError uses the
    // same JavaScript error lane as an admitted script.
    if (!js_interp_script_is_supported(script)) {
        return runtime_publish_result(context,
            js_throw_syntax_error(js_make_string("unsupported AST interpreter script")));
    }
    int global_slots = js_interp_scope_slot_count(script->global_scope);
    if (global_slots < 0) return runtime_publish_result(context, ItemError);
    // CJS/ES module evaluation can re-enter this executor through require or
    // import. The caller's slab is the dynamic state seen after that call.
    RuntimeModuleStateScope module_state;
    if (!lambda_module_state_prepare(script->module_state_id,
            (uint32_t)(global_slots > 0 ? global_slots : 1)) ||
            !module_state.activate(script->module_state_id)) {
        return runtime_publish_result(context, ItemError);
    }
    // DOM globals publish through the active module slab. MIR binds the
    // document only after that slab and its property-name image are ready.
    if (runtime->dom_doc) dom_set_document(runtime->dom_doc);
    Item namespace_obj = ItemNull;
    if (script->is_es_module) {
        namespace_obj = js_module_get(js_make_string(script->reference));
        if (get_type_id(namespace_obj) == LMD_TYPE_NULL) {
            return runtime_publish_result(context, ItemError);
        }
    }
    JsModuleNamespaceScope module_namespace(namespace_obj, script->is_es_module);
    RootFrame roots(4);
    // direct eval enters with its caller frame; standalone entries use the realm receiver.
    Rooted<Item> this_root(roots, script->is_es_module ? make_js_undefined() : js_get_global_this());
    Rooted<Item> new_target_root(roots, js_get_new_target());
    Rooted<Item> home_class_root(roots, ItemNull);
    if (script->test262_native_harness) {
        Item installed = js_test262_native_harness_install();
        if (item_is_error(installed)) return runtime_publish_result(context, installed);
    }
    JsInterpFrame frame = {script, NULL, this_root.home(),
        new_target_root.home(), home_class_root.home(),
        script->strict_mode, NULL, 0, NULL, false};
    // A classic script's value is its statement completion; eval, Function
    // construction, and $262.evalScript return it.
    Rooted<Item> completion_root(roots, make_js_undefined());
    if (!script->is_es_module) frame.completion_home = completion_root.home();
    if (!script->is_es_module || !script->es_module_scope_initialized) {
        JsInterpCompletion initialized = js_interp_initialize_scope(&frame,
            script->global_scope);
        if (initialized.kind != JS_INTERP_NORMAL) {
            return runtime_publish_result(context, initialized.value);
        }
    }
    JsInterpCompletion result = js_interp_exec(&frame, (JsAstNode*)script->ast_root);
    return runtime_publish_result(context, result.kind == JS_INTERP_NORMAL &&
        frame.completion_home ? completion_root.get() : result.value);
}

static JsScript* js_interp_prepare_script_mode_here(Runtime* runtime,
        const char* source, size_t source_length, const char* filename, bool strict,
        JsParseMode parse_mode, bool cacheable);

typedef struct JsInterpPrepareCall {
    Runtime* runtime;
    const char* source;
    size_t source_length;
    const char* filename;
    bool strict;
    JsParseMode parse_mode;
    bool cacheable;
} JsInterpPrepareCall;

static void* js_interp_prepare_script_call(void* data) {
    JsInterpPrepareCall* call = (JsInterpPrepareCall*)data;
    return js_interp_prepare_script_mode_here(call->runtime, call->source,
        call->source_length, call->filename, call->strict, call->parse_mode,
        call->cacheable);
}

// Dynamic source (eval, Function constructors) can arrive inside a generator
// or async body; its recursive-descent parse runs on the base stack so that
// activation stacks need not hold it (RA6). It parses only; nothing executes.
static JsScript* js_interp_prepare_script_mode(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, bool strict, JsParseMode parse_mode,
        bool cacheable) {
    JsInterpPrepareCall call = {runtime, source, source_length, filename, strict,
        parse_mode, cacheable};
    bool faulted = false;
    JsScript* script = (JsScript*)activation_call_on_base(
        js_interp_prepare_script_call, &call, &faulted);
    return faulted ? NULL : script;
}

static JsScript* js_interp_prepare_script_mode_here(Runtime* runtime,
        const char* source, size_t source_length, const char* filename, bool strict,
        JsParseMode parse_mode, bool cacheable) {
    if ((!runtime && !js_interp_host) || !source) return NULL;
    // Parse templates are independent from eval/module execution state. The
    // returned adapter has a fresh overlay for lexical bridges, module cells,
    // and lazy function/class facts (D8.5.1).
    JsScript* cached = NULL;
    InputScriptBuildScope cache_build = {};
    InputScriptBuildClaim claim = INPUT_SCRIPT_BUILD_BYPASS;
    parse_mode = js_resolve_parse_mode(source, source_length, parse_mode);
    bool module_parse = (parse_mode & JS_PARSE_MODULE) != 0;
    strict = strict || module_parse;
    if (cacheable) {
        cached = js_common_ast_cache_lookup(runtime, source, source_length,
            filename ? filename : "<inline-js>", strict, false, module_parse);
        if (cached) return cached;
        claim = js_common_ast_cache_begin_build(&cache_build, source, source_length,
            filename ? filename : "<inline-js>", strict, false, module_parse);
    }
    if (cacheable && claim == INPUT_SCRIPT_BUILD_READY) {
        cached = js_common_ast_cache_lookup(runtime, source, source_length,
            filename ? filename : "<inline-js>", strict, false, module_parse);
        if (cached) return cached;
    }
    JsTranspiler* transpiler = js_transpiler_create(runtime);
    if (transpiler && strict) {
        transpiler->strict_mode = true;
    }
    if (transpiler) transpiler->ast_cache_requested_strict = strict;
    if (!transpiler || !js_transpiler_parse_c(transpiler, source, source_length,
            parse_mode)) {
        js_transpiler_destroy(transpiler);
        if (cacheable) js_common_ast_cache_complete_build(&cache_build, false, false);
        return NULL;
    }
    JsAstNode* ast = (JsAstNode*)transpiler->ast_root;
    if (!ast || transpiler->has_errors) {
        js_transpiler_destroy(transpiler);
        if (cacheable) js_common_ast_cache_complete_build(&cache_build, false, false);
        return NULL;
    }
    JsScript* script = js_script_adopt_transpiler(transpiler, runtime,
        filename ? filename : "<inline-js>");
    bool published = cacheable && script && claim != INPUT_SCRIPT_BUILD_POISONED &&
        js_common_ast_cache_admit(runtime, script, source, source_length,
            filename ? filename : "<inline-js>", strict, false, module_parse);
    if (cacheable) js_common_ast_cache_complete_build(&cache_build, published, false);
    return script;
}

JsScript* js_interp_prepare_script(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, bool strict) {
    return js_interp_prepare_script_mode(runtime, source, source_length, filename, strict,
        JS_PARSE_AUTO, true);
}

JsScript* js_interp_prepare_es_module_script(Runtime* runtime, const char* source,
        size_t source_length, const char* filename) {
    return js_interp_prepare_script_mode(runtime, source, source_length, filename, true,
        (JsParseMode)(JS_PARSE_SCRIPT | JS_PARSE_MODULE), true);
}

// The role of a source text executed as one classic script.
enum JsInterpSourceRole : uint8_t {
    JS_INTERP_SOURCE_SCRIPT,
    JS_INTERP_SOURCE_MODULE,           // CommonJS wrapper in a private slab
    JS_INTERP_SOURCE_INDIRECT_EVAL,    // global eval code
};

static Item js_interp_execute_source_mode(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, JsInterpSourceRole role,
        bool strict, bool test262_native_harness, uint64_t* result_home,
        bool dynamic_source = false) {
    bool is_eval_script = role == JS_INTERP_SOURCE_INDIRECT_EVAL;
    JsScript* script = js_interp_prepare_script_mode(runtime, source,
        source_length, filename, strict, (dynamic_source || is_eval_script) ? JS_PARSE_SCRIPT : JS_PARSE_AUTO, true);
    if (!script) {
        // Parse and early-error rejection must enter JavaScript as SyntaxError.
        // Dynamic Function invokes this entry beneath a user catch handler.
        return js_throw_syntax_error(js_make_string("invalid JavaScript source"));
    }
    if (is_eval_script && !js_interp_eval_context_valid(script, false, false, false, false))
        return js_throw_syntax_error(js_make_string("invalid eval context"));
    if ((dynamic_source || is_eval_script) &&
            !js_interp_capture_origin(script, context ? context->current_file : NULL)) return ItemError;
    js_interp_set_script_role(script, role == JS_INTERP_SOURCE_MODULE, is_eval_script,
        false, strict, test262_native_harness, NULL);
    script->dynamic_source = dynamic_source;
    return js_interp_execute_script(runtime, script, result_home);
}

// Admission is semantic: unsupported host operations are engine capabilities,
// never guest SyntaxErrors that could satisfy a negative conformance test.
static void js_interp_host_check_node(JsAstNode* node, void* opaque) {
    bool* supported = (bool*)opaque;
    if (!node || !*supported) return;
    if (!js_interp_node_is_supported(node)) { *supported = false; return; }
    switch (node->node_type) {
    case AST_NODE_IMPORT: case AST_NODE_EXPORT:
    case AST_NODE_IMPORT_SPECIFIER: case AST_NODE_EXPORT_SPECIFIER:
        *supported = false; return;
    case JS_AST_NODE_REGEX:
        if (!js_interp_host || !js_interp_host->regexp_literal) *supported = false;
        return;
    case AST_NODE_CALL_EXPR: {
        JsCallNode* call = (JsCallNode*)node;
        if (js_interp_identifier_is(call->function, "require") ||
                (js_interp_identifier_is(call->function, "import") &&
                 (!call->arguments || call->arguments->next))) {
            *supported = false; return;
        }
        break;
    }
    case AST_NODE_IDENT: {
        JsIdentifierNode* identifier = (JsIdentifierNode*)node;
        if (js_interp_name_equals(identifier->name, "import.meta")) {
            *supported = false; return;
        }
        break;
    }
    default: break;
    }
    js_ast_visit_children(node, js_interp_host_check_node, opaque);
}

JsScript* js_interp_prepare_host_script(const JsInterpHostOps* ops,
        const char* source, size_t length, const char* filename, bool strict,
        Item* failure, bool allow_new_target, bool allow_super_property,
        bool allow_super_call, bool initializer) {
    // A hosted parse retains the shared AST/bindings without a second Runtime or realm.
    JsScript* script = js_interp_prepare_script_mode(NULL, source, length,
        filename, strict, JS_PARSE_SCRIPT, false);
    if (!script) { *failure = ops->fail(JS_INTERP_HOST_SYNTAX); return NULL; }
    script->dynamic_source = true;
    if (!js_interp_capture_origin(script, context ? context->current_file : NULL)) {
        runtime_free_script(NULL, script, false);
        *failure = ops->fail(JS_INTERP_HOST_MEMORY); return NULL;
    }
    if (!js_interp_eval_context_valid(script, allow_new_target,
            allow_super_property, allow_super_call, initializer)) {
        runtime_free_script(NULL, script, false);
        *failure = ops->fail(JS_INTERP_HOST_SYNTAX); return NULL;
    }
    bool supported = true;
    js_interp_host_check_node((JsAstNode*)script->ast_root, &supported);
    if (!supported || !ops->retain_script(ops->state, script)) {
        runtime_free_script(NULL, script, false);
        *failure = ops->fail(supported ? JS_INTERP_HOST_MEMORY : JS_INTERP_HOST_CAPABILITY);
        return NULL;
    }
    return script;
}

Item js_interp_host_global_lexical(const JsInterpHostOps* ops, JsGlobalEnvironment* environment,
        Item key, Item value, int operation, bool* found) {
    *found = false;
    if (get_type_id(key) != LMD_TYPE_STRING) return ItemNull;
    operation &= ~JS_INTERP_HOST_SCRIPT;
    int index = js_global_environment_find(environment, JS_GLOBAL_BINDING_LEXICAL, key);
    if (index < 0 && operation == JS_INTERP_HOST_CHECK_DECLARE_LEXICAL)
        index = js_global_environment_find(environment, JS_GLOBAL_BINDING_OBJECT_VAR, key);
    JsGlobalBinding* binding = js_global_environment_binding_at(environment, index);
    if (!binding) return ItemNull;
    // a missing lexical needs only the realm directory; enter the hosted
    // interpreter profile when the binding operation actually uses it.
    JsInterpHostScope profile(ops);
    *found = true;
    if (operation == JS_INTERP_HOST_HAS || operation == JS_INTERP_HOST_HAS_LEXICAL)
        return Item{.item = ITEM_TRUE};
    if (operation == JS_INTERP_HOST_DELETE) return Item{.item = ITEM_FALSE};
    if (operation == JS_INTERP_HOST_CHECK_DECLARE && value.item == ITEM_TRUE)
        return Item{.item = ITEM_FALSE};
    if (operation != JS_INTERP_HOST_GET && operation != JS_INTERP_HOST_SET)
        return ops->fail(JS_INTERP_HOST_SYNTAX);
    Item current = js_global_environment_read_binding(environment, binding, Item{.item = ITEM_JS_TDZ});
    if (current.item == ITEM_JS_TDZ) return ops->fail(JS_INTERP_HOST_REFERENCE);
    if (operation == JS_INTERP_HOST_GET) return current;
    if (binding->immutable) return ops->fail(JS_INTERP_HOST_TYPE);
    js_global_environment_write_binding(environment, binding, value);
    return value;
}

Item js_interp_execute_host_source(const JsInterpHostOps* ops, const char* source,
        size_t length, const char* filename, bool indirect_eval, JsInterpEnv** script_environment,
        JsGlobalEnvironment* global_environment) {
    if (!ops || !context || !context->heap || !source) return ItemError;
    JsInterpHostScope profile(ops);
    Item failure = ItemNull;
    JsScript* script = js_interp_prepare_host_script(ops, source, length, filename, false, &failure);
    if (!script) return failure;
    script->is_module = script_environment == NULL;
    script->is_eval_script = indirect_eval;
    script->is_direct_eval = false;
    JsInterpEnvRoot environment(js_interp_env_create(script->global_scope,
        script_environment ? *script_environment : NULL));
    if (!environment.env || !environment.registered) return ops->fail(JS_INTERP_HOST_MEMORY);
    RootFrame roots(4);
    Rooted<Item> receiver(roots, ops->global_this(ops->state));
    Rooted<Item> target(roots, make_js_undefined()), home(roots, ItemNull);
    Rooted<Item> completion(roots, make_js_undefined());
    if (item_is_error(receiver.get())) return receiver.get();
    JsInterpFrame frame = {script, environment.env, receiver.home(), target.home(),
        home.home(), script->strict_mode, NULL, 0, NULL, false};
    frame.completion_home = completion.home();
    if (script_environment || (indirect_eval && !script->strict_mode)) {
        Item checked = js_interp_host_check_global_declarations(script->global_scope, script_environment != NULL);
        if (item_is_error(checked)) return checked;
    }
    if (script_environment) environment.env->binding_role = JS_INTERP_ENV_GLOBAL_OBJECT;
    JsInterpCompletion initialized = js_interp_initialize_scope(&frame, script->global_scope);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized.value;
    if (script_environment) {
        // The realm explicitly owns this persistent environment; parked
        // scopes only own side-root slots. Publish its root before releasing
        // either the previous realm environment or this frame's exact slot.
        if (!heap_try_register_gc_object_root(environment.env))
            return ops->fail(JS_INTERP_HOST_MEMORY);
        if (*script_environment) heap_unregister_gc_object_root(*script_environment);
        *script_environment = environment.env;
        // the realm index names the existing environment slots; closures keep using those same cells.
        for (NameEntry* entry = script->global_scope->first; entry; entry = entry->next) {
            Item key = js_interp_name_key(entry->name);
            bool linked = entry->is_lexical
                ? js_global_environment_link_storage(global_environment, key, entry->is_const,
                    (Item*)(void*)environment.env->slots, environment.env->slot_count, entry->slot,
                    (environment.env->host_cells & JS_INTERP_CELL_ALL) != 0)
                : js_global_environment_upsert(global_environment, JS_GLOBAL_BINDING_OBJECT_VAR,
                    key, ItemNull, false, -1, UINT32_MAX);
            if (!linked) return ops->fail(JS_INTERP_HOST_MEMORY);
        }
    }
    JsInterpCompletion result = js_interp_exec(&frame, (JsAstNode*)script->ast_root);
    return result.kind == JS_INTERP_NORMAL ? completion.get() : result.value;
}

Item js_interp_execute_source(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, uint64_t* result_home, bool dynamic_source) {
    return js_interp_execute_source_mode(runtime, source, source_length, filename,
        JS_INTERP_SOURCE_SCRIPT, false, false, result_home, dynamic_source);
}

Item js_interp_execute_test262_source(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, bool native_harness,
        uint64_t* result_home) {
    return js_interp_execute_source_mode(runtime, source, source_length, filename,
        JS_INTERP_SOURCE_SCRIPT, false, native_harness, result_home);
}

Item js_interp_execute_indirect_eval_source(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, uint64_t* result_home) {
    // indirect eval creates global closures, even when called from a field.
    JsRuntimeState* caller_state = js_active_runtime_state;
    bool private_initializer = caller_state && caller_state->private_field_initializing;
    bool eval_initializer = caller_state && caller_state->eval_initializer_context;
    if (caller_state) {
        caller_state->private_field_initializing = false;
        caller_state->eval_initializer_context = false;
    }
    Item result = js_interp_execute_source_mode(runtime, source, source_length, filename,
        JS_INTERP_SOURCE_INDIRECT_EVAL, false, false, result_home);
    if (caller_state) {
        caller_state->private_field_initializing = private_initializer;
        caller_state->eval_initializer_context = eval_initializer;
    }
    return result;
}

Item js_interp_execute_module_source(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, bool strict,
        uint64_t* result_home) {
    return js_interp_execute_source_mode(runtime, source, source_length, filename,
        JS_INTERP_SOURCE_MODULE, strict, false, result_home);
}

static Item js_interp_module_descriptor_error(ModuleDescriptor* module) {
    if (!module || get_type_id(module->evaluation_error) == LMD_TYPE_NULL) return ItemNull;
    return item_is_error(module->evaluation_error)
        ? module->evaluation_error : js_throw_value(module->evaluation_error);
}

static Item js_interp_load_es_module(Runtime* runtime, const char* filename, bool* fetch_failed) {
    if (runtime && !input_resource_policy_admits(runtime->resource_policy, filename))
        return js_throw_reference_error(js_make_string("Module blocked by document resource policy"));
    if (!runtime || !filename) return ItemError;
    // Prebuild workers publish file-backed ASTs under canonical paths. Resolve
    // the runtime lookup the same way so one import spelling cannot bypass it.
    // document imports resolve to file URLs; both Lambda and JS loaders need the decoded filesystem identity.
    lam::Temp<char> local_path(url_file_to_local_path(filename));
    if(!strncmp(filename,"file:",5)&&!local_path)return js_throw_reference_error(js_make_string("Invalid module file URL"));
    const char* read_filename=local_path?local_path.get():filename;
    char* canonical_filename = file_realpath(read_filename);
    const char* module_filename = canonical_filename ? canonical_filename : read_filename;
    Item specifier = js_make_string(module_filename);
    Item existing = js_module_get(specifier);
    if (get_type_id(existing) != LMD_TYPE_NULL) {
        ModuleDescriptor* descriptor = module_get_for_runtime(runtime, module_filename);
        Item error = js_interp_module_descriptor_error(descriptor);
        if (item_is_error(error) && fetch_failed && descriptor)
            *fetch_failed = descriptor->source_fetch_failed;
        mem_free(canonical_filename);
        // a failed dependency keeps its abrupt completion when another graph imports it.
        return item_is_error(error) ? error : existing;
    }
    if (jm_path_is_lambda_source(module_filename)) {
        Item result = js_load_lambda_module(runtime, module_filename);
        mem_free(canonical_filename);
        return result;
    }
    size_t source_length = 0;
    char* source = js_load_script_source_from_cache(
        module_filename, "js-interpreter-module", "module", true, &source_length, runtime->resource_policy);
    if (!source) {
        if (fetch_failed) *fetch_failed = true;
        bool is_http = js_path_is_http_url(module_filename);
        mem_free(canonical_filename);
        return is_http ? js_throw_type_error("Cannot load module source")
            : js_throw_reference_error(js_make_string("Cannot find module"));
    }
    Item result = js_interp_execute_es_module_source(runtime, source,
        source_length, module_filename, NULL);
    if (item_is_error(result) && fetch_failed)
        *fetch_failed = js_module_source_fetch_failed(runtime, module_filename);
    mem_free(source);
    mem_free(canonical_filename);
    return result;
}

static Item js_interp_load_static_imports(Runtime* runtime, JsScript* script) {
    JsProgramNode* program = script && script->ast_root &&
            script->ast_root->node_type == AST_SCRIPT
        ? (JsProgramNode*)script->ast_root : NULL;
    for (JsAstNode* statement = program ? (JsAstNode*)program->body : NULL;
            statement; statement = (JsAstNode*)statement->next) {
        String* source = NULL;
        if (statement->node_type == AST_NODE_IMPORT) {
            source = ((JsImportNode*)statement)->source;
        } else if (statement->node_type == AST_NODE_EXPORT) {
            source = ((JsExportNode*)statement)->source;
        }
        if (!source) continue;
        char resolved[512];
        js_resolve_script_module_path(runtime, script->reference, source->chars,
            (int)source->len, resolved, (int)sizeof(resolved));
        bool fetch_failed = false;
        Item namespace_obj;
        {
            JsModuleLoadScope importing;
            namespace_obj = js_interp_load_es_module(runtime, resolved, &fetch_failed);
        }
        if (item_is_error(namespace_obj) || get_type_id(namespace_obj) == LMD_TYPE_NULL) {
            // the document host distinguishes graph fetch failure from a thrown body.
            ModuleDescriptor* importer = module_get_for_runtime(runtime, script->reference);
            if (importer && fetch_failed) importer->source_fetch_failed = true;
            return item_is_error(namespace_obj) ? namespace_obj :
                js_throw_reference_error(js_make_string("imported module is unavailable"));
        }
        // D8: AST and MIR modules share the registry's async-dependency graph.
        // A static parent inherits the child's completion promise so a later
        // dynamic import cannot expose the parent before its TLA dependency.
        RootFrame roots(2);
        Rooted<Item> current_specifier(roots, js_make_string(script->reference));
        Rooted<Item> dependency_specifier(roots, js_make_string(resolved));
        js_module_register_static_dependency(current_specifier.get(),
            dependency_specifier.get());
        js_module_inherit_awaited_target(current_specifier.get(),
            dependency_specifier.get());
        if (js_module_needs_async_settle(dependency_specifier.get())) {
            js_module_register_async_parent(dependency_specifier.get(),
                current_specifier.get());
        }
    }
    return make_js_undefined();
}

typedef struct JsInterpStarExportName {
    String* name;
    String* source_ref;
    struct JsInterpStarExportName* next;
} JsInterpStarExportName;

static Item js_interp_validate_star_exports(Runtime* runtime, JsScript* script) {
    if (!runtime || !script || !script->pool || !script->name_pool) return ItemError;
    JsProgramNode* program = script->ast_root && script->ast_root->node_type == AST_SCRIPT
        ? (JsProgramNode*)script->ast_root : NULL;
    JsInterpStarExportName* seen = NULL;
    RootFrame roots(2);
    Rooted<Item> keys_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    for (JsAstNode* statement = program ? (JsAstNode*)program->body : NULL;
            statement; statement = (JsAstNode*)statement->next) {
        if (statement->node_type != AST_NODE_EXPORT) continue;
        JsExportNode* exported = (JsExportNode*)statement;
        if (!exported->is_star || exported->is_namespace || !exported->source) continue;
        char resolved[512];
        js_resolve_script_module_path(runtime, script->reference, exported->source->chars,
            (int)exported->source->len, resolved, (int)sizeof(resolved));
        Item namespace_obj = js_module_get(js_make_string(resolved));
        if (get_type_id(namespace_obj) == LMD_TYPE_NULL) {
            return js_throw_reference_error(js_make_string("re-exported module is unavailable"));
        }
        String* source_ref = name_pool_create_len(script->name_pool, resolved,
            strlen(resolved));
        if (!source_ref) return ItemError;
        keys_root.set(js_object_keys(namespace_obj));
        if (item_is_error(keys_root.get())) return keys_root.get();
        int64_t count = js_array_length(keys_root.get());
        for (int64_t index = 0; index < count; index++) {
            key_root.set(js_elements_get_int(keys_root.get(), index));
            if (item_is_error(key_root.get())) return key_root.get();
            if (get_type_id(key_root.get()) != LMD_TYPE_STRING) continue;
            String* source_name = it2s(key_root.get());
            if (js_interp_name_equals(source_name, "default") ||
                    js_interp_has_explicit_export(script, source_name)) continue;
            String* name = name_pool_create_len(script->name_pool, source_name->chars,
                source_name->len);
            if (!name) return ItemError;
            for (JsInterpStarExportName* prior = seen; prior; prior = prior->next) {
                if (!js_interp_name_matches(prior->name, name)) continue;
                if (!js_interp_name_matches(prior->source_ref, source_ref)) {
                    return js_throw_syntax_error(js_make_string(
                        "ambiguous export-star binding"));
                }
                name = NULL;
                break;
            }
            if (!name) continue;
            JsInterpStarExportName* added = (JsInterpStarExportName*)pool_calloc(
                script->pool, sizeof(JsInterpStarExportName));
            if (!added) return ItemError;
            added->name = name;
            added->source_ref = source_ref;
            added->next = seen;
            seen = added;
        }
    }
    return make_js_undefined();
}

static Item js_interp_instantiate_es_module(Runtime* runtime, JsScript* script) {
    if (!runtime || !script || !script->is_es_module) return ItemError;
    if (script->es_module_scope_initialized) return make_js_undefined();
    RuntimeCurrentFileScope current_file(context, js_interp_script_origin(script));
    int global_slots = js_interp_scope_slot_count(script->global_scope);
    if (global_slots < 0) return ItemError;
    RuntimeModuleStateScope module_state;
    if (!lambda_module_state_prepare(script->module_state_id,
            (uint32_t)(global_slots > 0 ? global_slots : 1)) ||
            !module_state.activate(script->module_state_id)) {
        return ItemError;
    }
    Item namespace_obj = js_module_get(js_make_string(script->reference));
    if (get_type_id(namespace_obj) == LMD_TYPE_NULL) return ItemError;
    JsModuleNamespaceScope module_namespace(namespace_obj, true);
    RootFrame roots(3);
    Rooted<Item> this_root(roots, make_js_undefined());
    Rooted<Item> new_target_root(roots, js_get_new_target());
    Rooted<Item> home_class_root(roots, ItemNull);
    JsInterpFrame frame = {script, NULL, this_root.home(), new_target_root.home(),
        home_class_root.home(), true, NULL, 0, NULL, false};
    JsInterpCompletion initialized = js_interp_initialize_scope(&frame,
        script->global_scope);
    if (initialized.kind != JS_INTERP_NORMAL) return initialized.value;
    // ES declaration instantiation is a one-time state transition. The body
    // reuses these cells so hoisted function identity survives a cycle.
    script->es_module_scope_initialized = true;
    return make_js_undefined();
}

Item js_interp_es_module_evaluation_error(Runtime* runtime, JsScript* script) {
    ModuleDescriptor* module = runtime && script
        ? module_get_for_runtime(runtime, script->reference) : NULL;
    return js_interp_module_descriptor_error(module);
}

Item js_interp_execute_es_module_script(Runtime* runtime, JsScript* script,
        uint64_t* result_home) {
    if (!runtime || !script) return ItemError;
    script->is_module = true;
    script->is_es_module = true;
    script->strict_mode = true;

    EvalContext* eval = NULL;
    bool reusing_context = false;
    if (!js_prepare_eval_context(runtime, true, &eval, &reusing_context)) return ItemError;
    (void)eval;
    if (runtime->dom_ui_context) dom_set_ui_context(runtime->dom_ui_context);
    // Static import linkage may compile a Lambda dependency. Seal the JS
    // parser root first so both languages append runtime names through the
    // canonical dynamic child rather than mutating the frozen static table.
    if (!js_activate_runtime_name_pool()) return ItemError;
    RuntimeExecutionScope execution_scope;
    js_event_loop_begin_script_turn(execution_scope.is_outermost());
    // Cross-language namespace construction uses the JS property runtime
    // during linking, before the AST body reaches js_interp_execute_script().
    // Give that shared runtime its document/input owner up front.
    Input* input = Input::create(context->pool);
    if (!input) return ItemError;
    js_runtime_set_input(input);
    const JsInterpHostOps* ops = mvp_lmd_interpreter_ops(runtime);
    if (!ops) return ItemError;
    script->runtime_ops = ops;
    JsInterpHostScope profile(ops);
    MvpLmdRealmScope realm(mvp_lmd_interpreter_program(ops));
    // Reject before registration or dependency evaluation. A forced AST run
    // may not observe an unsupported unit through a dependency side effect.
    if (!js_interp_script_is_supported(script)) {
        return js_throw_syntax_error(js_make_string("unsupported AST interpreter module"));
    }
    bool fresh = false;
    ModuleDescriptor* module = module_get_or_load_for_runtime(runtime, script->reference, "js", NULL, &fresh);
    if (!module) return ItemError;
    if (!fresh && (module->initialized || module->loading)) {
        Item evaluation_error = js_interp_es_module_evaluation_error(runtime, script);
        return item_is_error(evaluation_error) ? evaluation_error : module->namespace_obj;
    }
    module->loading = true;
    module->specifier_item = js_make_string(script->reference);

    RootFrame roots(3);
    Rooted<Item> namespace_root(roots, module->namespace_obj);
    Item instantiated = js_interp_instantiate_es_module(runtime, script);
    if (item_is_error(instantiated)) {
        module->evaluation_error = instantiated;
        module->loading = false;
        return instantiated;
    }
    if (runtime->dom_doc) dom_set_document(runtime->dom_doc);
    Item imports = js_interp_load_static_imports(runtime, script);
    if (item_is_error(imports)) {
        module->evaluation_error = imports;
        module->loading = false;
        return imports;
    }
    Item star_validation = js_interp_validate_star_exports(runtime, script);
    if (item_is_error(star_validation)) {
        module->evaluation_error = star_validation;
        module->loading = false;
        return star_validation;
    }
    Rooted<Item> frame_root(roots, js_async_context_create_module(script,
        script->module_state_id, module->specifier_item));
    if (item_is_error(frame_root.get())) {
        module->evaluation_error = frame_root.get();
        module->loading = false;
        return frame_root.get();
    }
    Rooted<Item> completion_root(roots, js_async_get_promise(frame_root.get()));
    // A static import may be suspended before this module's first statement.
    // Keep the AST carrier in the canonical module record until its async
    // dependencies notify the shared scheduler (D8.5.1).
    if (js_module_pending_async_deps(module->specifier_item) > 0) {
        js_module_set_deferred_async_frame(module->specifier_item, frame_root.get());
    } else {
        js_async_start(frame_root.get());
    }
    // Ordinary modules finish during the initial drive. Leaving their carrier
    // promise in the TLA slot changes dynamic import's resolved namespace into
    // an extra promise turn; retain it only for a suspended module body.
    if (!module->initialized) module->awaited_target = completion_root.get();
    Item evaluation_error = js_interp_es_module_evaluation_error(runtime, script);
    if (item_is_error(evaluation_error)) return evaluation_error;
    module->namespace_obj = namespace_root.get();
    return runtime_publish_result(context, namespace_root.get());
}

Item js_interp_execute_es_module_source(Runtime* runtime, const char* source,
        size_t source_length, const char* filename, uint64_t* result_home) {
    // Module callers already know the parse goal. Do not infer it from the
    // first top-level tokens: Test262 prepends assertion helpers before the
    // module body, and a script-mode scope graph cannot be reclassified later.
    JsScript* script = js_interp_prepare_es_module_script(runtime, source, source_length,
        filename);
    if (!script) return ItemError;
    // A static import inherits the importing module's host turn. Runtime
    // execution-depth also includes embedding scopes, so it cannot identify
    // that boundary reliably.
    bool owns_turn = !js_active_runtime_state || !js_runtime_state.execution.module_load_depth;
    RuntimeExecutionScope source_execution_scope;
    Item result = js_interp_execute_es_module_script(runtime, script, result_home);
    return owns_turn && js_active_runtime_state ? js_complete_script_turn(runtime, script, result) : result;
}
