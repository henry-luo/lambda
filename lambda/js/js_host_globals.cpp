#include "js_runtime_internal.hpp"
#include "js_host_globals.hpp"
#include "js_host_hooks.h"
#include "js_object_meta.h"
#include "js_state_guards.h"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/lambda-root-frame.hpp"
#include "js_realm.hpp"
#include "lib/mem_grow.hpp"
#include "js_headers.h"
#include "js_response.h"
#include "../dom/dom_event_host.h"
#include "../dom/dom_xhr.h"
#include "../dom/dom_canvas.h"
#include "../dom/dom_platform.h"
#include "../dom/dom_observers.h"
#include "../jube/jube_registry.h"
#include "../module/node_core/node_url.hpp"
#include "../jube/jube_interface.h"
#include "../runtime/sys_crypto.hpp"
#include "../module/radiant/radiant_dom_bridge.hpp"
#include "lib/arraylist.hpp"
#include "lib/base64.h"
#include "lib/url.h"
#include "lib/hex.h"
#include "lib/digest.h"
#include "lib/uv_loop.h"
#include "lib/hashmap_helpers.h"

extern "C" void js_async_hooks_after_gc(void);
extern "C" Item js_cjs_enter(Item module, Item filename);
extern "C" Item js_cjs_complete(Item module);
extern "C" Item js_cjs_leave(Item module);
extern "C" void js_register_clipboard_globals(Item global);

template <typename Target>
JS_FORWARD_STATIC_VOID( js_globals_set_native_method, (Item object, const char* name, Target target), js_set_native_key, (object, make_string_item(name), target))

typedef Item (*JsLazyGlobalBuilder)(void);

static Item js_jube_namespace(const char* specifier) {
    Item namespace_item = ItemNull;
    if (jube_specifier_resolve(specifier, &namespace_item) == JUBE_SPECIFIER_RESOLVED) {
        return namespace_item;
    }
    return ItemNull;
}

// node-core owns Buffer, but its global must exist before node-core activates.
static Item js_get_jube_buffer_namespace(void) { return js_jube_namespace("buffer"); }

Item js_get_profiled_process_object(void) {
    if (!jube_node_core_module_enabled()) return js_get_process_object_value();
    Item process_namespace = ItemNull;
    // node-core extends the host-owned process object during its runtime attach.
    // Resolve its public namespace before publishing the lazy global so callers
    // cannot observe the unextended process surface in an enabled profile.
    if (jube_specifier_resolve("process", &process_namespace) == JUBE_SPECIFIER_RESOLVED) {
        return process_namespace;
    }
    return js_get_process_object_value();
}

struct JsLazyGlobalSpec {
    const char* name;
    size_t name_length;
    JsLazyGlobalBuilder build;
    bool requires_node_core;
    bool formal_only = false;
    uint32_t exposure = 0;
};

enum JsHostGlobalGroup {
    JS_HOST_GROUP_CJS, JS_HOST_GROUP_WINDOW, JS_HOST_GROUP_XHR,
    JS_HOST_GROUP_STORAGE, JS_HOST_GROUP_MEDIA, JS_HOST_GROUP_OBSERVERS,
    JS_HOST_GROUP_NODE_FILTER, JS_HOST_GROUP_ABORT_CONTROLLER, JS_HOST_GROUP_ABORT_SIGNAL,
    JS_HOST_GROUP_CODECS, JS_HOST_GROUP_STREAMS, JS_HOST_GROUP_HEADERS,
    JS_HOST_GROUP_PERFORMANCE, JS_HOST_GROUP_MESSAGING, JS_HOST_GROUP_URL,
    JS_HOST_GROUP_EXCEPTION, JS_HOST_GROUP_CRYPTO, JS_HOST_GROUP_OPTION, JS_HOST_GROUP_CANVAS,
    JS_HOST_GROUP_CLIPBOARD, JS_HOST_GROUP_COUNT
};
struct JsHostGlobalSpec { const char* name; JsHostGlobalGroup group; };
static const JsHostGlobalSpec js_host_globals[] = {
    {"__lambda_cjs_enter", JS_HOST_GROUP_CJS}, {"__lambda_cjs_complete", JS_HOST_GROUP_CJS},
    {"__lambda_cjs_leave", JS_HOST_GROUP_CJS},
    {"addEventListener", JS_HOST_GROUP_WINDOW}, {"removeEventListener", JS_HOST_GROUP_WINDOW},
    {"dispatchEvent", JS_HOST_GROUP_WINDOW}, {"postMessage", JS_HOST_GROUP_WINDOW},
    {"XMLHttpRequest", JS_HOST_GROUP_XHR},
    {"Storage", JS_HOST_GROUP_STORAGE}, {"localStorage", JS_HOST_GROUP_STORAGE},
    {"sessionStorage", JS_HOST_GROUP_STORAGE}, {"matchMedia", JS_HOST_GROUP_MEDIA},
    {"MutationObserver", JS_HOST_GROUP_OBSERVERS}, {"ResizeObserver", JS_HOST_GROUP_OBSERVERS},
    {"IntersectionObserver", JS_HOST_GROUP_OBSERVERS}, {"NodeFilter", JS_HOST_GROUP_NODE_FILTER},
    {"IntersectionObserverEntry", JS_HOST_GROUP_NODE_FILTER},
    {"AbortController", JS_HOST_GROUP_ABORT_CONTROLLER}, {"AbortSignal", JS_HOST_GROUP_ABORT_SIGNAL},
    {"TextEncoder", JS_HOST_GROUP_CODECS}, {"TextDecoder", JS_HOST_GROUP_CODECS},
    {"ReadableStream", JS_HOST_GROUP_STREAMS}, {"WritableStream", JS_HOST_GROUP_STREAMS},
    {"TransformStream", JS_HOST_GROUP_STREAMS}, {"TextEncoderStream", JS_HOST_GROUP_STREAMS},
    {"TextDecoderStream", JS_HOST_GROUP_STREAMS}, {"DecompressionStream", JS_HOST_GROUP_STREAMS},
    {"ByteLengthQueuingStrategy", JS_HOST_GROUP_STREAMS},
    {"CountQueuingStrategy", JS_HOST_GROUP_STREAMS}, {"Headers", JS_HOST_GROUP_HEADERS},
    {"Response", JS_HOST_GROUP_HEADERS}, {"Request", JS_HOST_GROUP_HEADERS},
    {"performance", JS_HOST_GROUP_PERFORMANCE},
    {"Performance", JS_HOST_GROUP_PERFORMANCE}, {"PerformanceObserver", JS_HOST_GROUP_PERFORMANCE},
    {"PerformanceObserverEntryList", JS_HOST_GROUP_PERFORMANCE},
    {"PerformanceEntry", JS_HOST_GROUP_PERFORMANCE}, {"PerformanceMark", JS_HOST_GROUP_PERFORMANCE},
    {"PerformanceMeasure", JS_HOST_GROUP_PERFORMANCE},
    {"PerformanceResourceTiming", JS_HOST_GROUP_PERFORMANCE},
    {"MessageChannel", JS_HOST_GROUP_MESSAGING},
    {"MessagePort", JS_HOST_GROUP_MESSAGING}, {"URLSearchParams", JS_HOST_GROUP_URL},
    {"URL", JS_HOST_GROUP_URL}, {"DOMException", JS_HOST_GROUP_EXCEPTION},
    {"QuotaExceededError", JS_HOST_GROUP_EXCEPTION},
    {"Crypto", JS_HOST_GROUP_CRYPTO}, {"crypto", JS_HOST_GROUP_CRYPTO},
    {"Option", JS_HOST_GROUP_OPTION}, {"OffscreenCanvas", JS_HOST_GROUP_CANVAS},
    {"Blob", JS_HOST_GROUP_CLIPBOARD}, {"File", JS_HOST_GROUP_CLIPBOARD},
    {"FileReader", JS_HOST_GROUP_CLIPBOARD}, {"ClipboardItem", JS_HOST_GROUP_CLIPBOARD},
    {"FileList", JS_HOST_GROUP_CLIPBOARD}, {"ClipboardEvent", JS_HOST_GROUP_CLIPBOARD},
    {"DataTransfer", JS_HOST_GROUP_CLIPBOARD}, {"Clipboard", JS_HOST_GROUP_CLIPBOARD},
    {"Navigator", JS_HOST_GROUP_CLIPBOARD}, {"navigator", JS_HOST_GROUP_CLIPBOARD},
    {"__lambda_clipboard_clear", JS_HOST_GROUP_CLIPBOARD},
    {"__lambda_clipboard_write_records", JS_HOST_GROUP_CLIPBOARD},
    {"__lambda_clipboard_read_records", JS_HOST_GROUP_CLIPBOARD},
    {"__lambda_clipboard_set_perm", JS_HOST_GROUP_CLIPBOARD},
    {"__lambda_clipboard_get_perm", JS_HOST_GROUP_CLIPBOARD}
};
static Item js_install_host_global_group(Item target, JsHostGlobalGroup group);

static const JsLazyGlobalSpec js_lazy_host_globals[] = {
    {"process", 7, js_get_profiled_process_object, false, false, JUBE_GLOBAL_NODE_ONLY},
    {"Buffer", 6, js_get_jube_buffer_namespace, true, false, JUBE_GLOBAL_NODE_ONLY},
    {"Math", 4, js_get_math_object_value, false},
    {"JSON", 4, js_get_json_object_value, false},
    {"Intl", 4, js_get_intl_object_value, false},
    {"Reflect", 7, js_get_reflect_object_value, false},
    {"Atomics", 7, js_get_atomics_object_value, false},
    {"console", 7, js_get_console_object_value, false},
    {"CSS", 3, js_get_css_object_value, false},
    {"$262", 4, js_get_262_object_value, false},
    {"require", 7, []() {
        const char* reference = js_runtime_state.formal_mir_owner
            ? mvp_lmd_program_reference(mvp_lmd_active_program()) : NULL;
        // runtime-only realm setup has no compilation unit; the lazy loader
        // captures the executing Script's origin through the shared resolver.
        if (!reference && context) reference = context->current_file;
        return js_module_create_require(reference ? js_name_item(reference) : make_js_undefined());
    }, false, true, JUBE_GLOBAL_NODE_ONLY},
};

static Item js_publish_lazy_global(Item object, Item key, Item value) {
    JS_ROOTS(roots, object_root, object, key_root, key, value_root, value);
    if (item_is_error(value_root.get())) return value_root.get();
    if (js_runtime_state.formal_mir_owner && object.item == mvp_lmd_dynamic_global_this(NULL).item) {
        value_root.set(mvp_lmd_dynamic_import_value(mvp_lmd_active_program(), value_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
    }
    // the shared storage writer handles either global carrier without resolving
    // its lazy descriptor recursively or replacing its existing attributes.
    JS_ASSIGN_OR_RETURN(stored, js_define_own_key_storage(object_root.get(),
        key_root.get(), value_root.get()));
    return value_root.get();
}

enum JsHostSlotKind { JS_HOST_SLOT_ALIAS, JS_HOST_SLOT_UNDEFINED, JS_HOST_SLOT_LAZY };
template<typename Visitor>
static bool js_visit_host_namespace(bool constructors, Visitor visit) {
    const char* aliases[] = {"globalThis", "self", "window", "parent", "top"};
    for (const char* name : aliases)
        if (!visit(name, strlen(name), JS_HOST_SLOT_ALIAS)) return false;
    if (jube_global_profile_allows(JUBE_GLOBAL_NODE_ONLY) &&
            !visit("global", 6, JS_HOST_SLOT_ALIAS)) return false;
    if (!visit("event", 5, JS_HOST_SLOT_UNDEFINED)) return false;
    if (constructors) for (int i = 0; i < js_builtin_global_count(); i++) {
        const JsBuiltinGlobalSpec* spec = js_builtin_global_at(i);
        if (!spec || (spec->kind != JS_BUILTIN_GLOBAL_CONSTRUCTOR && spec->kind != JS_BUILTIN_GLOBAL_FUNCTION) ||
                !(spec->flags & JS_BUILTIN_GLOBAL_INSTALL)) continue;
        if (!visit(spec->name, spec->len, JS_HOST_SLOT_LAZY)) return false;
    }
    for (size_t i = 0;
            i < sizeof(js_lazy_host_globals) / sizeof(js_lazy_host_globals[0]);
            i++) {
        const JsLazyGlobalSpec* spec = &js_lazy_host_globals[i];
        if (!jube_global_profile_allows(spec->exposure)) continue;
        // retained AST calls already resolve implicit require against their source environment.
        if (spec->formal_only && !constructors) continue;
        if (spec->requires_node_core && !jube_node_core_module_enabled()) continue;
        if (!visit(spec->name, spec->name_length, JS_HOST_SLOT_LAZY)) return false;
    }
    for (const auto& spec : js_host_globals) {
        if (!visit(spec.name, strlen(spec.name), JS_HOST_SLOT_LAZY)) return false;
    }
    int module_count = jube_static_module_count();
    for (int i = 0; i < module_count; i++) {
        const JubeModuleDef* module = jube_static_module_at(i);
        int32_t global_count = 0;
        const JubeGlobalDef* globals = jube_module_globals(module, &global_count);
        for (int j = 0; globals && j < global_count; j++) {
            const JubeGlobalDef* global_def = &globals[j];
            if (!global_def || !global_def->build) continue;
            if (!jube_global_profile_allows(global_def->flags)) continue;
            const char* name = global_def->name;
            if (!name || !name[0]) continue;
            // Keep Jube globals as ordinary writable data properties while
            // deferring module activation until the property is actually read.
            if (!visit(name, strlen(name), JS_HOST_SLOT_LAZY)) return false;
        }
    }
    return true;
}

bool js_host_namespace_has_name(const char* name, size_t length) {
    // admission consults the installation catalog without constructing guest values.
    return !js_visit_host_namespace(true, [&](const char* candidate, size_t size, JsHostSlotKind) {
        return size != length || memcmp(candidate, name, length) != 0;
    });
}

Item js_define_host_namespace_slot(Item global, Item key, Item value) {
    JS_ROOTS(roots, object, global, name, key, held, value);
    // internal lazy markers are storage values, never guest descriptor Gets.
    Item stored = js_define_own_key_storage(object.get(), name.get(), held.get());
    if (!item_is_error(stored)) js_mark_non_enumerable(object.get(), name.get());
    return stored;
}

Item js_install_host_namespace_slots(Item global, Item (*writer)(Item, Item, Item), bool constructors) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, global), key(roots, ItemNull);
    Item result = ItemNull;
    js_visit_host_namespace(constructors, [&](const char* name, size_t length, JsHostSlotKind kind) {
        key.set(js_name_item(name, length));
        Item value = kind == JS_HOST_SLOT_ALIAS ? object.get() :
            Item{.item = kind == JS_HOST_SLOT_LAZY ? ITEM_JS_LAZY_GLOBAL_SENTINEL : ITEM_JS_UNDEFINED};
        result = writer(object.get(), key.get(), value);
        return !item_is_error(result);
    });
    return item_is_error(result) ? result : ItemNull;
}

static Item js_materialize_host_global_group(Item object, Item requested, JsHostGlobalGroup group, bool read_requested = true) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> global(roots, object), key(roots, requested), staging(roots, js_new_object());
    if (get_type_id(staging.get()) != LMD_TYPE_MAP) return ItemError;
    // deferred bootstrap must not invoke setters added to Object.prototype by guest code.
    js_set_prototype(staging.get(), ItemNull);
    // build the complete family before publication. Only still-owned markers
    // may change; a deleted or replaced sibling stays under guest control.
    JS_RETURN_IF_ERROR(js_install_host_global_group(staging.get(), group));
    js_mark_all_non_enumerable(staging.get());
    for (const auto& spec : js_host_globals) {
        if (spec.group != group) continue;
        NameRef name = heap_create_name(spec.name, strlen(spec.name));
        if (!name) return ItemError;
        ShapeEntry* field = typemap_hash_lookup_key((TypeMap*)global.get().map->type, name);
        if (!field || (field->flags & (JSPD_IS_ACCESSOR | JSPD_DELETED)) ||
                map_shape_field_to_item(global.get().map->data, field).item != ITEM_JS_LAZY_GLOBAL_SENTINEL) continue;
        JsPropertyDescriptor descriptor = {};
        if (!js_get_own_property_descriptor_name_id(staging.get(), name_ref_id(name), &descriptor)) return ItemError;
        Item status = js_runtime_state.formal_mir_owner
            ? mvp_lmd_import_host_property(mvp_lmd_active_program(),
                global.get(), Item{.item = s2it(name)}, &descriptor)
            : js_define_own_property_from_descriptor_name_id(global.get(), name_ref_id(name),
                &descriptor, false, false);
        if (item_is_error(status)) return status;
    }
    return read_requested ? js_get_key_default(global.get(), key.get()) : ItemNull;
}

Item js_ensure_host_global_family(const char* name) {
    // native factories may need an intrinsic before its lazy guest binding is read.
    for (const auto& spec : js_host_globals) if (strcmp(name, spec.name) == 0)
        return js_materialize_host_global_group(js_get_global_this(), ItemNull, spec.group, false);
    return ItemError;
}

Item js_host_intrinsic_constructor(JsRealmSlotId slot, const char* family) {
    Item* value = js_realm_slot_existing(&js_runtime_state.realm_slots, slot);
    if (value && get_type_id(*value) == LMD_TYPE_FUNC) return *value;
    // internal factories may run before any public binding is read, deleted or replaced.
    JS_RETURN_IF_ERROR(js_ensure_host_global_family(family));
    value = js_realm_slot_existing(&js_runtime_state.realm_slots, slot);
    return value && get_type_id(*value) == LMD_TYPE_FUNC ? *value : ItemError;
}

bool js_host_object_has_property(Item object, Item key, Item* out) {
    if (jube_member_has(object, key, out)) return true;
    return false;
}

bool js_resolve_lazy_global_impl(Item object, Item key, Item* out_value, bool read_requested) {
    if (out_value) *out_value = ItemNull;
    if (!js_is_global_this_object_value(object) ||
            get_type_id(key) != LMD_TYPE_STRING) {
        return false;
    }
    JS_ROOTS(roots, object_root, object, key_root, key, value_root, ItemNull);
    String* name = it2s(key_root.get());
    if (!name) return false;
    for (size_t i = 0;
            i < sizeof(js_lazy_host_globals) / sizeof(js_lazy_host_globals[0]);
            i++) {
        const JsLazyGlobalSpec* spec = &js_lazy_host_globals[i];
        if (!jube_global_profile_allows(spec->exposure)) continue;
        if (name->len != spec->name_length ||
                memcmp(name->chars, spec->name, spec->name_length) != 0) {
            continue;
        }
        value_root.set(spec->build());
        // The own slot, rather than a miss hook, owns lazy namespace identity.
        // Publish only after the whole object exists so re-entrant reads never
        // observe a partially installed process or Buffer namespace.
        // The marker already owns this global slot. Publishing through
        // OrdinarySet would inspect its descriptor, read the marker again,
        // and recursively re-enter this resolver before the slot changes
        // (D5.6.1).
        value_root.set(js_publish_lazy_global(object_root.get(), key_root.get(),
            value_root.get()));
        if (out_value) *out_value = value_root.get();
        return true;
    }
    for (const auto& spec : js_host_globals) {
        if (name->len != strlen(spec.name) || memcmp(name->chars, spec.name, name->len)) continue;
        value_root.set(js_materialize_host_global_group(object_root.get(), key_root.get(), spec.group, read_requested));
        if (out_value) *out_value = value_root.get();
        return true;
    }
    const JsBuiltinGlobalSpec* constructor = js_builtin_global_find(
        name->chars, (int)name->len);
    if (constructor && (constructor->kind == JS_BUILTIN_GLOBAL_CONSTRUCTOR || constructor->kind == JS_BUILTIN_GLOBAL_FUNCTION) &&
            (constructor->flags & JS_BUILTIN_GLOBAL_INSTALL)) {
        value_root.set(constructor->kind == JS_BUILTIN_GLOBAL_CONSTRUCTOR ? js_get_constructor(key_root.get()) :
            js_get_global_builtin_fn_by_id(Item{.item = i2it(constructor->id)}));
        value_root.set(js_publish_lazy_global(object_root.get(), key_root.get(),
            value_root.get()));
        if (out_value) *out_value = value_root.get();
        return true;
    }
    value_root.set(js_css_declaration_constructor(name->chars, name->len));
    if (value_root.get().item != ItemNull.item) {
        value_root.set(js_publish_lazy_global(object_root.get(), key_root.get(), value_root.get()));
        if (out_value) *out_value = value_root.get();
        return true;
    }
    Item value = ItemNull;
    bool resolved = jube_resolve_global(name->chars, name->len, &value);
    if (resolved && out_value) *out_value = value;
    return resolved;
}
extern "C" bool js_resolve_lazy_global(Item object, Item key, Item* out_value) {
    return js_resolve_lazy_global_impl(object, key, out_value, true);
}

bool js_host_object_delete_property(Item object, Item key, Item* out) {
    if (jube_member_delete(object, key, out)) return true;
    return false;
}

bool js_host_object_own_property_names(Item object, Item* out) {
    if (jube_member_own_keys(object, out)) return true;
    return false;
}

bool js_host_object_own_property_descriptor(Item object, Item key, Item* out) {
    if (jube_member_descriptor(object, key, out)) return true;
    return false;
}

Item js_host_illegal_constructor(void) {
    return js_throw_type_error("Illegal constructor");
}

static bool js_message_port_is_port(Item value);
// =============================================================================
// structuredClone(value) — deep clone
// =============================================================================

static bool js_message_port_transfer_list_has(Item transfer_list, Item value);
static bool js_message_port_transfer_list_has_marked(Item transfer_list);
static Item js_message_port_clone_for_transfer(Item port);
extern "C" Item js_message_port_new(void);

static Item structured_clone_error() {
    return js_throw_value(js_domexception_new(js_name_item("Value cannot be cloned"),
        js_name_item("DataCloneError")));
}

static void structured_clone_remember(Item memo, Item source, Item destination) {
    // the memo is an exact GC edge, including cyclic graphs and aliased children.
    RootFrame roots(3);
    Rooted<Item> memo_root(roots, memo), source_root(roots, source), destination_root(roots, destination);
    js_array_push(memo_root.get(), source_root.get());
    js_array_push(memo_root.get(), destination_root.get());
}

static Item structured_clone_graph(Item value, Item transfer_list, int depth,
    const JsStructuredCloneOps* ops, Item memo);

static Item structured_clone_body(Item value, Item transfer_list, int depth,
        const JsStructuredCloneOps* ops, Item memo) {
    if (depth > 100) return js_throw_value(js_domexception_new(
        js_name_item("Structured clone nesting limit exceeded"), js_name_item("DataCloneError")));
    TypeId tid = get_type_id(value);

    // primitives: return as-is
    if (tid == LMD_TYPE_NULL || tid == LMD_TYPE_UNDEFINED ||
        tid == LMD_TYPE_BOOL || tid == LMD_TYPE_INT ||
        tid == LMD_TYPE_INT64 || tid == LMD_TYPE_UINT64 || collection_bigint(value) ||
        tid == LMD_TYPE_FLOAT || tid == LMD_TYPE_STRING) {
        return value;
    }
    JS_ROOTS(roots, value_root, value, transfer_root, transfer_list,
        result_root, ItemNull, keys_root, ItemNull, key_root, ItemNull,
        element_root, ItemNull);

    if (js_is_callable(value_root.get()) || js_is_proxy(value_root.get()))
        return structured_clone_error();

    // arrays: deep clone each element
    if (js_is_js_array(value_root.get())) {
        int64_t len = js_array_length(value_root.get());
        // append into an empty array; js_array_new(len) would prepend len holes.
        result_root.set(ops ? ops->arrays->create(0) : js_array_new(0));
        JS_RETURN_IF_ERROR(result_root.get());
        structured_clone_remember(memo, value_root.get(), result_root.get());
        for (int64_t i = 0; i < len; i++) {
            element_root.set(ops ? ops->arrays->index(value_root.get(), i, ItemNull, JS_ARRAY_INDEX_GET)
                : js_elements_get_int(value_root.get(), i));
            JS_RETURN_IF_ERROR(element_root.get());
            element_root.set(structured_clone_graph(element_root.get(),
                transfer_root.get(), depth + 1, ops, memo));
            JS_RETURN_IF_ERROR(element_root.get());
            JS_RETURN_IF_ERROR(ops ? ops->arrays->index(result_root.get(), i,
                element_root.get(), JS_ARRAY_INDEX_CREATE)
                : js_array_push(result_root.get(), element_root.get()));
        }
        return result_root.get();
    }

    // shared buffers get a realm-local identity over the same growable handle.
    if (js_is_sharedarraybuffer(value_root.get())) {
        return js_sharedarraybuffer_clone_with_ops(value_root.get(),
            ops ? ops->typed_arrays->buffer : &js_buffer_view_default_ops);
    }

    // ArrayBuffer: clone bytes, or clone as the transferred backing store.
    if (js_is_arraybuffer(value_root.get()) && !js_is_sharedarraybuffer(value_root.get())) {
        JsArrayBuffer* ab = js_get_arraybuffer_ptr_item(value_root.get());
        if (!ab || js_arraybuffer_detached(ab)) return value_root.get();
        int byte_length = js_arraybuffer_length(ab);
        result_root.set(ops ? ops->typed_arrays->buffer->construct(make_js_undefined(), byte_length, false)
            : js_arraybuffer_new(byte_length));
        JS_RETURN_IF_ERROR(result_root.get());
        ab = js_get_arraybuffer_ptr_item(value_root.get());
        JsArrayBuffer* cab = js_get_arraybuffer_ptr_item(result_root.get());
        const uint8_t* source = js_arraybuffer_data_const(ab);
        uint8_t* destination = js_arraybuffer_prepare_write(cab);
        if (source && destination && byte_length > 0) {
            memcpy(destination, source, (size_t)byte_length);
        }
        return result_root.get();
    }

    // MessagePort: a listed port is moved to a fresh endpoint that is wired to
    // the original peer; unlisted ports cannot be meaningfully cloned.
    if (js_message_port_is_port(value_root.get())) {
        if (js_message_port_transfer_list_has(transfer_root.get(), value_root.get())) {
            return js_message_port_clone_for_transfer(value_root.get());
        }
        return value_root.get();
    }

    JsTypedArray* typed = js_is_typed_array(value_root.get())
        ? js_get_typed_array_ptr(value_root.get().map) : NULL;
    JsArrayBufferView* shared_view = typed ? &typed->base : js_get_dataview_ptr(value_root.get());
    if (shared_view && js_arraybuffer_shared(shared_view->buffer)) {
        // snapshot view metadata before cloning allocates; only the native handle is shared.
        int element_type = typed ? typed->element_type : -1;
        int offset = shared_view->byte_offset;
        int length = shared_view->length_tracking ? -1 : typed
            ? shared_view->byte_length / js_typed_array_element_size(typed->element_type)
            : shared_view->byte_length;
        keys_root.set(Item{.item = shared_view->buffer_item});
        keys_root.set(js_sharedarraybuffer_clone_with_ops(keys_root.get(),
            ops ? ops->typed_arrays->buffer : &js_buffer_view_default_ops));
        JS_RETURN_IF_ERROR(keys_root.get());
        Item start = {.item = i2it(offset)};
        Item extent = length < 0 ? make_js_undefined() : Item{.item = i2it(length)};
        if (element_type >= 0) return ops
            ? js_typed_array_construct_with_ops(element_type, keys_root.get(), start,
                extent, 3, make_js_undefined(), ops->typed_arrays)
            : js_typed_array_new_from_buffer(element_type, keys_root.get(), offset, length);
        return js_dataview_construct_with_ops(keys_root.get(), start, extent,
            make_js_undefined(), ops ? ops->typed_arrays->buffer : &js_buffer_view_default_ops);
    }

    // typed array: copy buffer
    if (js_is_typed_array(value_root.get())) {
        Map* m = value_root.get().map;
        JsTypedArray* ta = js_get_typed_array_ptr(m);
        int len = js_typed_array_length(value_root.get());
        int byte_length = js_typed_array_byte_length(value_root.get());
        const void* src_data = js_typed_array_current_data_ptr(value_root.get());
        if (ta && (src_data || byte_length == 0)) {
            Item length = {.item = i2it(len)};
            result_root.set(ops ? ops->typed_arrays->construct(ta->element_type,
                make_js_undefined(), &length, 1) : js_typed_array_new(ta->element_type, len));
            JS_RETURN_IF_ERROR(result_root.get());
            src_data = js_typed_array_current_data_ptr(value_root.get());
            void* dst_data = js_typed_array_prepare_write_ptr(result_root.get());
            if (dst_data && src_data && byte_length > 0) memcpy(dst_data, src_data, (size_t)byte_length);
            return result_root.get();
        }
        return value_root.get();
    }

    // maps/objects: clone properties
    if (tid == LMD_TYPE_MAP || tid == LMD_TYPE_ELEMENT) {
        // key enumeration, getters and recursive child clones can collect;
        // unpublished destinations need exact roots until stored (D6.4.1).
        result_root.set(ops ? ops->object() : js_new_object());
        JS_RETURN_IF_ERROR(result_root.get());
        structured_clone_remember(memo, value_root.get(), result_root.get());
        keys_root.set(ops ? ops->keys(value_root.get()) : js_object_keys(value_root.get()));
        JS_RETURN_IF_ERROR(keys_root.get());
        int64_t count = js_array_length(keys_root.get());
        for (int64_t index = 0; index < count; index++) {
            key_root.set(js_elements_get_int(keys_root.get(), index));
            element_root.set(ops ? ops->get(value_root.get(), key_root.get())
                : js_get_key_default(value_root.get(), key_root.get()));
            JS_RETURN_IF_ERROR(element_root.get());
            element_root.set(structured_clone_graph(element_root.get(),
                transfer_root.get(), depth + 1, ops, memo));
            JS_RETURN_IF_ERROR(element_root.get());
            JS_RETURN_IF_ERROR(ops ? ops->create(result_root.get(), key_root.get(), element_root.get())
                : js_set_key_default(result_root.get(), key_root.get(), element_root.get()));
        }
        return result_root.get();
    }

    return structured_clone_error();
}
static Item structured_clone_graph(Item value, Item transfer_list, int depth,
        const JsStructuredCloneOps* ops, Item memo) {
    // native arrays are private to this operation; lookups invoke no author code.
    int64_t length = js_array_length(memo);
    for (int64_t i = 0; i < length; i += 2) {
        if (js_elements_get_int(memo, i).item == value.item)
            return js_elements_get_int(memo, i + 1);
    }
    RootFrame roots(4);
    Rooted<Item> source(roots, value), transfers(roots, transfer_list), seen(roots, memo);
    Rooted<Item> result(roots, structured_clone_body(source.get(), transfers.get(), depth, ops, seen.get()));
    if (get_type_id(result.get()) == LMD_TYPE_ERROR) return result.get();
    // arrays and objects publish before recursion; leaf objects publish here.
    if (js_is_object_value(source.get()) && js_array_length(seen.get()) == length)
        structured_clone_remember(seen.get(), source.get(), result.get());
    return result.get();
}

static Item structured_clone_transfer_impl(Item value, Item transfer_list, int depth,
        const JsStructuredCloneOps* ops = NULL) {
    RootFrame roots(3);
    Rooted<Item> source(roots, value), transfers(roots, transfer_list), memo(roots, js_array_new(0));
    return structured_clone_graph(source.get(), transfers.get(), depth, ops, memo.get());
}
JS_FORWARD_ITEM(js_structuredClone, (Item value), js_structured_clone_with_ops, (value, NULL))
extern "C" Item js_structured_clone_with_ops(Item value, const JsStructuredCloneOps* ops) {
    return structured_clone_transfer_impl(value, ItemNull, 0, ops);
}

static Item js_window_message_origin() {
    DomDocument* document = js_runtime_state.dom.main_document;
    const char* origin = document && document->url ? url_get_origin(document->url) : nullptr;
    return js_make_string(origin ? origin : "null");
}

static Item js_window_message_target_origin(Item requested, Item sender_origin) {
    if (get_type_id(requested) == LMD_TYPE_UNDEFINED) return sender_origin;
    RootFrame roots(2);
    Rooted<Item> sender(roots, sender_origin);
    Rooted<Item> text(roots, js_to_string(requested));
    JS_RETURN_IF_ERROR(text.get());
    String* address = it2s(text.get());
    if (address->len == 1 && address->chars[0] == '/') return sender.get();
    if (address->len == 1 && address->chars[0] == '*') return make_js_undefined();

    Url* url = memchr(address->chars, 0, address->len) ? nullptr : url_parse(address->chars);
    if (!url || !url_is_valid(url)) {
        if (url) url_destroy(url);
        return js_throw_value(js_domexception_new(js_name_item("Invalid postMessage target origin"),
            js_name_item("SyntaxError")));
    }
    const char* origin = url_get_origin(url);
    // Opaque URL origins never compare equal to an explicitly addressed origin.
    Item result = origin && strcmp(origin, "null") ? js_make_string(origin) : ItemNull;
    url_destroy(url);
    return result;
}

static Item js_window_post_message_dispatch(Item env_item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(3);
    Rooted<Item> event(roots, env[0]), target(roots, env[1]);
    Rooted<Item> origin(roots, js_window_message_origin());
    if (get_type_id(target.get()) == LMD_TYPE_UNDEFINED || (target.get().item != ITEM_NULL &&
            it2b(js_strict_equal(target.get(), origin.get())))) {
        return dom_dispatch_event(js_get_global_this(), event.get());
    }
    return make_js_undefined();
}

static Item js_window_post_message(Item message, Item target_origin,
        Item transfer_or_options) {
    Item receiver = js_get_this();
    // A foreign Document wrapper is not a Window. Calling its inherited
    // method must never redirect a message back to the caller's Window.
    if (receiver.item != ITEM_NULL && get_type_id(receiver) != LMD_TYPE_UNDEFINED &&
            !js_is_global_this_object_value(receiver)) {
        return js_throw_type_error("Illegal Window receiver");
    }
    RootFrame roots(9);
    Rooted<Item> message_root(roots, message);
    Rooted<Item> transfer_root(roots, transfer_or_options);
    Rooted<Item> target_root(roots, target_origin);
    Rooted<Item> options_root(roots, ItemNull);
    Rooted<Item> global_root(roots, js_get_global_this());
    Rooted<Item> origin_root(roots, js_window_message_origin());
    Rooted<Item> cloned(roots, ItemNull), event_root(roots, ItemNull);
    Rooted<Item> callback_root(roots, ItemNull);
    if (js_is_object_value(target_root.get())) {
        options_root.set(target_root.get());
        target_root.set(js_get_key_cstr(options_root.get(), "targetOrigin"));
        JS_RETURN_IF_ERROR(target_root.get());
        transfer_root.set(js_get_key_cstr(options_root.get(), "transfer"));
        JS_RETURN_IF_ERROR(transfer_root.get());
    } else if (target_root.get().item == ITEM_NULL) {
        target_root.set(make_js_undefined());
    }
    target_root.set(js_window_message_target_origin(target_root.get(), origin_root.get()));
    JS_RETURN_IF_ERROR(target_root.get());
    cloned.set(structured_clone_transfer_impl(message_root.get(), transfer_root.get(), 0));
    JS_RETURN_IF_ERROR(cloned.get());
    event_root.set(js_create_message_event("message", cloned.get(), global_root.get(), origin_root.get()));
    JS_RETURN_IF_ERROR(event_root.get());
    // Check the addressed origin when the scheduled message is delivered.
    callback_root.set(js_new_native_closure(js_window_post_message_dispatch, 0,
        js_alloc_env2(event_root.get(), target_root.get()), 2));
    js_setTimeout(callback_root.get(), (Item){.item = i2it(0)});
    return make_js_undefined();
}

// =============================================================================
// AbortController / AbortSignal implementation
// =============================================================================

extern "C" Item js_abort_signal_addEventListener(Item event, Item handler);
extern "C" Item js_abort_signal_removeEventListener(Item event, Item handler);
extern "C" Item js_abort_signal_throwIfAborted(void);

// AbortSignal constructor — creates an AbortSignal object
static Item js_make_abort_signal() {
    // method installation can collect before the new signal reaches its owner.
    RootFrame roots(2);
    Rooted<Item> signal_root(roots, js_new_object_with_class(JS_CLASS_ABORT_SIGNAL));
    Rooted<Item> listeners_root(roots, js_array_new(0));
    js_set_key_cstr(signal_root.get(), "aborted", (Item){.item = b2it(false)});
    js_set_key_cstr(signal_root.get(), "reason", make_js_undefined());
    js_set_key_cstr(signal_root.get(), "__listeners__", listeners_root.get());
    // Every AbortSignal construction path exposes the same three methods; keeping
    // them on the base builder prevents static factories and AbortController from
    // drifting into different observable signal shapes.
    js_globals_set_native_method(signal_root.get(), "addEventListener", js_abort_signal_addEventListener);
    js_globals_set_native_method(signal_root.get(), "removeEventListener", js_abort_signal_removeEventListener);
    js_globals_set_native_method(signal_root.get(), "throwIfAborted", js_abort_signal_throwIfAborted);
    js_set_key_cstr(signal_root.get(), "onabort", ItemNull);
    return signal_root.get();
}

// signal.addEventListener / signal.on
extern "C" Item js_abort_signal_addEventListener(Item event, Item handler) {
    Item self = js_get_this();
    // store in __listeners__ array
    Item listeners = js_get_key_cstr(self, "__listeners__");
    if (get_type_id(listeners) == LMD_TYPE_ARRAY) {
        Item entry = js_new_object();
        js_set_key_cstr(entry, "type", event);
        js_set_key_cstr(entry, "handler", handler);
        js_array_push(listeners, entry);
    }
    return make_js_undefined();
}

static bool js_abort_listener_type_matches(Item a, Item b) {
    if (a.item == b.item) return true;
    if (get_type_id(a) != LMD_TYPE_STRING || get_type_id(b) != LMD_TYPE_STRING) return false;
    String* as = it2s(a);
    String* bs = it2s(b);
    return as->len == bs->len && memcmp(as->chars, bs->chars, as->len) == 0;
}

// signal.removeEventListener
extern "C" Item js_abort_signal_removeEventListener(Item event, Item handler) {
    Item self = js_get_this();
    Item listeners = js_get_key_cstr(self, "__listeners__");
    if (get_type_id(listeners) != LMD_TYPE_ARRAY) return make_js_undefined();

    Item filtered = js_array_new(0);
    int64_t len = js_array_length(listeners);
    bool removed = false;
    for (int64_t i = 0; i < len; i++) {
        Item entry = js_elements_get_int(listeners, i);
        Item type = js_get_key_cstr(entry, "type");
        Item entry_handler = js_get_key_cstr(entry, "handler");
        if (!removed && js_abort_listener_type_matches(type, event) &&
            entry_handler.item == handler.item) {
            removed = true;
            continue;
        }
        js_array_push(filtered, entry);
    }
    js_set_key_cstr(self, "__listeners__", filtered);
    return make_js_undefined();
}

// signal.throwIfAborted()
extern "C" Item js_abort_signal_throwIfAborted(void) {
    Item self = js_get_this();
    Item aborted = js_get_key_cstr(self, "aborted");
    if (get_type_id(aborted) == LMD_TYPE_BOOL && it2b(aborted)) {
        Item reason = js_get_key_cstr(self, "reason");
        return reason; // caller should throw this
    }
    return make_js_undefined();
}

// AbortSignal.abort(reason) — creates an already-aborted signal
extern "C" Item js_abort_signal_abort(Item reason) {
    Item signal = js_make_abort_signal();
    // mark as already aborted
    js_set_key_cstr(signal, "aborted", (Item){.item = b2it(true)});
    // default reason: DOMException "AbortError"
    if (get_type_id(reason) == LMD_TYPE_UNDEFINED || get_type_id(reason) == LMD_TYPE_NULL) {
        Item err = js_new_object_with_class(JS_CLASS_DOM_EXCEPTION);
        js_set_key_cstr(err, "name", make_string_item("AbortError"));
        js_set_key_cstr(err, "message", make_string_item("This operation was aborted"));
        js_set_key_cstr(err, "code", (Item){.item = i2it(20)});
        reason = err;
    }
    js_set_key_cstr(signal, "reason", reason);
    return signal;
}

// AbortSignal.timeout(ms) — creates a signal that auto-aborts after ms
extern "C" Item js_abort_signal_timeout(Item ms_item) {
    // create signal (not yet aborted)
    Item signal = js_make_abort_signal();
    // TODO: actually schedule a timeout to abort after ms
    // for now just return the un-aborted signal
    return signal;
}

// Option(text, value, defaultSelected, selected) — HTMLOptionElement constructor stub
extern "C" Item js_option_new(Item text_arg, Item value_arg) {
    // create a minimal option object
    Item obj = js_new_object();
    const char* text = fn_to_cstr(text_arg);
    const char* val  = fn_to_cstr(value_arg);
    if (text) js_set_key_cstr(obj, "text", make_string_item(text));
    if (val)  js_set_key_cstr(obj, "value", make_string_item(val));
    return obj;
}

static Item js_domexception_constructor(void) {
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    Item* retained = js_realm_intrinsic_slot_existing(JS_REALM_SLOT_DOM_EXCEPTION_CONSTRUCTOR, 0);
    if (retained->item) return *retained;
    RootFrame roots(3);
    Rooted<Item> constructor(roots, js_new_native_constructor(js_domexception_new));
    Rooted<Item> prototype(roots, js_new_object());
    Rooted<Item> parent(roots, js_get_intrinsic_prototype_for_class(JS_CLASS_ERROR));
    JS_RETURN_IF_ERROR(constructor.get());
    JS_RETURN_IF_ERROR(parent.get());
    js_set_function_name(constructor.get(), js_name_item("DOMException"));
    js_set_prototype(prototype.get(), parent.get());
    JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(constructor.get(), prototype.get()));
    js_set_key_cstr(prototype.get(), "constructor", constructor.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
    Item tag = js_well_known_symbol_key(4);
    js_set_key_default(prototype.get(), tag, js_name_item("DOMException"));
    js_mark_non_enumerable(prototype.get(), tag);
    js_mark_non_writable(prototype.get(), tag);
    // internal factories retain the realm identity even after the global is replaced.
    *js_realm_intrinsic_slot_existing(JS_REALM_SLOT_DOM_EXCEPTION_PROTOTYPE, 0) = prototype.get();
    *retained = constructor.get();
    return constructor.get();
}

static Item js_initialize_domexception(Item receiver, Item message, Item name_arg) {
    RootFrame roots(6);
    Rooted<Item> object(roots, receiver), message_root(roots, message), options(roots, name_arg);
    // D6.3.3: field conversion/getters may collect the unpublished exception.
    Rooted<Item> actual_name(roots, js_name_item("Error"));
    Rooted<Item> cause(roots, make_js_undefined()), value(roots, ItemNull);
    JS_RETURN_IF_ERROR(js_define_own_key_storage(object.get(), js_name_item("message"),
        get_type_id(message_root.get()) == LMD_TYPE_STRING ? message_root.get() : js_name_item("")));
    bool has_cause = false;
    if (get_type_id(options.get()) == LMD_TYPE_STRING) {
        actual_name.set(options.get());
    } else if (get_type_id(options.get()) == LMD_TYPE_MAP) {
        value.set(js_get_key_cstr(options.get(), "name"));
        JS_RETURN_IF_ERROR(value.get());
        if (get_type_id(value.get()) == LMD_TYPE_STRING) actual_name.set(value.get());
        value.set(js_has_own_property(options.get(), js_name_item("cause")));
        JS_RETURN_IF_ERROR(value.get());
        has_cause = get_type_id(value.get()) == LMD_TYPE_BOOL && it2b(value.get());
        if (has_cause) {
            cause.set(js_get_key_cstr(options.get(), "cause"));
            JS_RETURN_IF_ERROR(cause.get());
        }
    }
    JS_RETURN_IF_ERROR(js_define_own_key_storage(object.get(), js_name_item("name"), actual_name.get()));
    if (has_cause)
        JS_RETURN_IF_ERROR(js_define_own_key_storage(object.get(), js_name_item("cause"), cause.get()));

    // DOMException legacy code mappings
    int code = 0;
    if (get_type_id(actual_name.get()) == LMD_TYPE_STRING) {
        String* ns = it2s(actual_name.get());
        if (ns) {
            struct { const char* name; int code; } codes[] = {
                {"IndexSizeError", 1}, {"HierarchyRequestError", 3},
                {"WrongDocumentError", 4}, {"InvalidCharacterError", 5},
                {"NoModificationAllowedError", 7}, {"NotFoundError", 8},
                {"NotSupportedError", 9}, {"InvalidStateError", 11},
                {"SyntaxError", 12}, {"InvalidModificationError", 13},
                {"NamespaceError", 14}, {"InvalidAccessError", 15},
                {"TypeMismatchError", 17}, {"SecurityError", 18},
                {"NetworkError", 19}, {"AbortError", 20},
                {"URLMismatchError", 21}, {"QuotaExceededError", 22},
                {"TimeoutError", 23}, {"InvalidNodeTypeError", 24},
                {"DataCloneError", 25}, {NULL, 0}
            };
            for (int i = 0; codes[i].name; i++) {
                if (ns->len == strlen(codes[i].name) && strncmp(ns->chars, codes[i].name, ns->len) == 0) {
                    code = codes[i].code;
                    break;
                }
            }
        }
    }
    JS_RETURN_IF_ERROR(js_define_own_key_storage(object.get(), js_name_item("code"), (Item){.item = i2it(code)}));
    JS_RETURN_IF_ERROR(js_define_own_key_storage(object.get(), js_name_item("stack"), js_name_item("")));
    return object.get();
}

// DOMException(message, nameOrOptions) constructor and internal factory.
extern "C" Item js_domexception_new(Item message, Item name_arg) {
    RootFrame roots(3);
    Rooted<Item> text(roots, message), name(roots, name_arg);
    JS_RETURN_IF_ERROR(js_domexception_constructor());
    Rooted<Item> object(roots, js_new_object_with_class(JS_CLASS_DOM_EXCEPTION));
    JS_RETURN_IF_ERROR(object.get());
    js_set_prototype(object.get(),
        *js_realm_intrinsic_slot_existing(JS_REALM_SLOT_DOM_EXCEPTION_PROTOTYPE, 0));
    return js_initialize_domexception(object.get(), text.get(), name.get());
}

static Item js_quota_exceeded_error_constructor(void);
enum JsQuotaErrorField { JS_QUOTA, JS_QUOTA_REQUESTED, JS_QUOTA_FIELD_COUNT };

static Item js_quota_error_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    uintptr_t field = js_fn_native((JsFunction*)callee.function)->target.bits;
    JS_ASSIGN_OR_RETURN(record, js_native_private_array_state(receiver, JS_CLASS_QUOTA_EXCEEDED_ERROR,
        JS_QUOTA_FIELD_COUNT, "Illegal QuotaExceededError receiver"));
    return js_elements_get_int(record, field);
}

static Item js_quota_error_create(Item text, Item quota, Item requested, Item new_target) {
    RootFrame roots(8);
    Rooted<Item> message(roots, text), limit(roots, quota), amount(roots, requested), target(roots, new_target);
    Rooted<Item> constructor(roots, js_quota_exceeded_error_constructor());
    JS_RETURN_IF_ERROR(constructor.get());
    Rooted<Item> prototype(roots, js_get_constructor_intrinsic_prototype(constructor.get()));
    if (js_is_object_value(target.get()) && target.get().item != constructor.get().item) {
        JS_ASSIGN_OR_RETURN(candidate, js_get_key_cstr(target.get(), "prototype"));
        if (js_is_object_value(candidate)) prototype.set(candidate);
    }
    Rooted<Item> fields(roots, js_array_new(0));
    JS_RETURN_IF_ERROR(js_array_push(fields.get(), limit.get()));
    JS_RETURN_IF_ERROR(js_array_push(fields.get(), amount.get()));
    Item key = *js_realm_intrinsic_slot_existing(JS_REALM_SLOT_QUOTA_EXCEEDED_ERROR_STATE_KEY, 0);
    Rooted<Item> object(roots, js_native_private_array_object(JS_CLASS_QUOTA_EXCEEDED_ERROR,
        key, fields.get(), prototype.get()));
    JS_RETURN_IF_ERROR(object.get());
    return js_initialize_domexception(object.get(), message.get(), js_name_item("QuotaExceededError"));
}

static const char* const js_quota_error_keys[] = {"quota", "requested"};

static Item js_quota_error_construct(Item, Item* args, int count, Item new_target, uint64_t*) {
    RootFrame roots(6);
    Rooted<Item> options(roots, count > 1 ? args[1] : make_js_undefined()), target(roots, new_target);
    Rooted<Item> message(roots, count && args[0].item != ITEM_JS_UNDEFINED ? js_to_string(args[0]) : js_name_item(""));
    JS_RETURN_IF_ERROR(message.get());
    TypeId options_type = get_type_id(options.get());
    if (options_type != LMD_TYPE_NULL && options_type != LMD_TYPE_UNDEFINED && !js_is_object_value(options.get()))
        return js_throw_type_error("QuotaExceededError options must be an object");

    Rooted<Item> quota(roots, ItemNull), requested(roots, ItemNull), value(roots, ItemNull);
    if (js_is_object_value(options.get())) {
        // Web IDL converts dictionary members in key order before running the constructor.
        Rooted<Item>* fields[] = {&quota, &requested};
        double numbers[JS_QUOTA_FIELD_COUNT] = {};
        for (int index = 0; index < JS_QUOTA_FIELD_COUNT; ++index) {
            value.set(js_get_key_cstr(options.get(), js_quota_error_keys[index]));
            JS_RETURN_IF_ERROR(value.get());
            if (value.get().item == ITEM_JS_UNDEFINED) continue;
            value.set(js_to_number(value.get()));
            JS_RETURN_IF_ERROR(value.get());
            numbers[index] = it2d(value.get());
            if (!isfinite(numbers[index])) return js_throw_type_error("QuotaExceededError values must be finite");
            fields[index]->set(value.get());
        }
        if (numbers[JS_QUOTA] < 0 || numbers[JS_QUOTA_REQUESTED] < 0 ||
                (quota.get().item != ItemNull.item && requested.get().item != ItemNull.item &&
                 numbers[JS_QUOTA_REQUESTED] < numbers[JS_QUOTA]))
            return js_throw_range_error("Invalid QuotaExceededError quota or requested amount");
    }
    return js_quota_error_create(message.get(), quota.get(), requested.get(), target.get());
}

static Item js_quota_exceeded_error_constructor(void) {
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    Item* retained = js_realm_intrinsic_slot_existing(JS_REALM_SLOT_QUOTA_EXCEEDED_ERROR_CONSTRUCTOR, 0);
    if (retained->item) return *retained;
    RootFrame roots(5);
    Rooted<Item> base(roots, js_domexception_constructor());
    JS_RETURN_IF_ERROR(base.get());
    Rooted<Item> constructor(roots, js_new_native_body_constructor(js_intrinsic_ctor_requires_new_call_body,
        js_quota_error_construct, 0));
    JS_RETURN_IF_ERROR(constructor.get());
    Rooted<Item> prototype(roots, js_new_object()), getter(roots, ItemNull), tag(roots, js_well_known_symbol_key(4));
    js_set_function_name(constructor.get(), js_name_item("QuotaExceededError"));
    js_set_prototype(constructor.get(), base.get());
    js_set_prototype(prototype.get(), js_get_constructor_intrinsic_prototype(base.get()));
    JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(constructor.get(), prototype.get()));
    js_set_key_cstr(prototype.get(), "constructor", constructor.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
    for (int index = 0; index < JS_QUOTA_FIELD_COUNT; ++index) {
        getter.set(js_new_native_payload_function(js_quota_error_get, index, 0));
        js_set_function_name(getter.get(), js_name_item(index == JS_QUOTA ? "get quota" : "get requested"));
        js_install_native_accessor(prototype.get(), js_name_item(js_quota_error_keys[index]), getter.get(), ItemNull, 0);
    }
    js_set_key_default(prototype.get(), tag.get(), js_name_item("QuotaExceededError"));
    js_mark_non_enumerable(prototype.get(), tag.get());
    js_mark_non_writable(prototype.get(), tag.get());
    NameRef key = name_pool_create_unique_private(context->name_pool, {"QuotaExceededError", sizeof("QuotaExceededError") - 1});
    if (!key) return ItemError;
    *js_realm_intrinsic_slot_existing(JS_REALM_SLOT_QUOTA_EXCEEDED_ERROR_STATE_KEY, 0) = (Item){.item = s2it(key)};
    *retained = constructor.get();
    return constructor.get();
}

static Item js_crypto_get_random_values(Item view) {
    if (!js_object_has_class(js_get_this(), JS_CLASS_CRYPTO))
        return js_throw_type_error("Illegal Crypto receiver");
    RootFrame roots(1);
    Rooted<Item> array(roots, view);
    JsTypedArray* typed = js_is_typed_array(array.get()) ? js_get_typed_array_ptr(array.get().map) : nullptr;
    JsDataView* data = typed ? nullptr : js_get_dataview_ptr(array.get());
    if (!typed && !data) return js_throw_type_error("getRandomValues requires an ArrayBuffer view");
    JsArrayBuffer* buffer = typed ? typed->base.buffer : data->buffer;
    // Web IDL rejects shared and resizable buffers before the Web Crypto algorithm.
    if (js_arraybuffer_shared(buffer) || js_arraybuffer_resizable(buffer))
        return js_throw_type_error("getRandomValues requires a fixed, unshared ArrayBuffer");
    if (!typed || !js_typed_array_is_integer_type(typed->element_type)) {
        JS_ASSIGN_OR_RETURN(error, js_domexception_new(js_name_item("getRandomValues requires an integer typed array"),
            js_name_item("TypeMismatchError")));
        return js_throw_value(error);
    }
    const int length = js_typed_array_byte_length(array.get());
    constexpr int max_random_bytes = 65536; // Web Crypto §10.1.1
    if (length > max_random_bytes) {
        JS_ASSIGN_OR_RETURN(error, js_quota_error_create(js_name_item("getRandomValues exceeded its byte limit"),
            ItemNull, ItemNull, ItemNull));
        return js_throw_value(error);
    }
    if (length == 0) return array.get();

    // Publish bytes only after the entropy provider succeeds for the entire view.
    void* bytes = mem_alloc((size_t)length, MEM_CAT_TEMP);
    if (!bytes) return ItemError;
    void* destination = crypto_random_bytes(bytes, (size_t)length)
        ? js_typed_array_prepare_write_ptr(array.get()) : nullptr;
    if (destination) memcpy(destination, bytes, (size_t)length);
    mem_free(bytes);
    if (!destination) {
        JS_ASSIGN_OR_RETURN(error, js_domexception_new(js_name_item("getRandomValues could not produce random bytes"),
            js_name_item("OperationError")));
        return js_throw_value(error);
    }
    return array.get();
}

static bool js_crypto_trustworthy_document(DomDocument* document) {
    const Url* url = document->url;
    if (!url || !url->is_valid || document->scripting_disabled) return false;
    if (url->scheme == URL_SCHEME_HTTPS || url->scheme == URL_SCHEME_FILE) return true;
    if (url->scheme != URL_SCHEME_HTTP) return false;
    const char* host = url_get_hostname(url);
    if (!host) return false;
    if (str_icmp_cstr(host, "localhost") == 0) return true;
    struct in_addr address;
    if (uv_inet_pton(AF_INET, host, &address) == 0) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(&address);
        return bytes[0] == 127;
    }
    // Brackets delimit the IPv6 host in a URL, but aren't part of the address.
    const size_t length = strlen(host);
    char ipv6[46];
    if (length < 2 || length - 2 >= sizeof(ipv6) || host[0] != '[' || host[length - 1] != ']') return false;
    memcpy(ipv6, host + 1, length - 2);
    ipv6[length - 2] = '\0';
    const uint8_t loopback[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};
    struct in6_addr address6;
    return uv_inet_pton(AF_INET6, ipv6, &address6) == 0 &&
        memcmp(&address6, loopback, sizeof(loopback)) == 0;
}

static bool js_crypto_secure_context() {
    // Standalone JS has no document. Window realms include every embedding
    // document in the decision, using document URLs rather than mutable bases.
    auto* realm_document = js_active_runtime_state ? js_runtime_state.dom.main_document : nullptr;
    for (auto* document = realm_document; document;
         document = document->embedding_document) {
        if (!js_crypto_trustworthy_document(document) || document->retired_frame_owner) return false;
        if (document->embedding_document && !dom_document_embedding_element(document)) return false;
    }
    return true;
}

static Item js_crypto_random_uuid() {
    if (!js_object_has_class(js_get_this(), JS_CLASS_CRYPTO) || !js_crypto_secure_context())
        return js_throw_type_error("Illegal Crypto receiver or context");
    char text[UUID_STR_LEN];
    if (!crypto_random_uuid(text)) {
        JS_ASSIGN_OR_RETURN(error, js_domexception_new(js_name_item("randomUUID could not produce random bytes"),
            js_name_item("OperationError")));
        return js_throw_value(error);
    }
    return js_make_string(text);
}

static Item js_install_crypto(Item global) {
    RootFrame roots(6);
    Rooted<Item> target(roots, global), constructor(roots, js_install_native_constructor(target.get(),
        "Crypto", js_host_illegal_constructor));
    JS_RETURN_IF_ERROR(constructor.get());
    js_set_function_name(constructor.get(), js_name_item("Crypto"));
    Rooted<Item> prototype(roots, js_get_constructor_intrinsic_prototype(constructor.get()));
    js_set_key_cstr(prototype.get(), "constructor", constructor.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
    Rooted<Item> method(roots, js_install_native_method(prototype.get(), "getRandomValues", js_crypto_get_random_values));
    JS_RETURN_IF_ERROR(method.get());
    js_set_function_name(method.get(), js_name_item("getRandomValues"));
    if (js_crypto_secure_context()) {
        method.set(js_install_native_method(prototype.get(), "randomUUID", js_crypto_random_uuid));
        JS_RETURN_IF_ERROR(method.get());
        js_set_function_name(method.get(), js_name_item("randomUUID"));
    }
    Rooted<Item> tag(roots, js_well_known_symbol_key(4));
    js_set_key_default(prototype.get(), tag.get(), js_name_item("Crypto"));
    js_mark_non_enumerable(prototype.get(), tag.get());
    js_mark_non_writable(prototype.get(), tag.get());
    Rooted<Item> crypto(roots, js_new_object_with_class(JS_CLASS_CRYPTO));
    JS_RETURN_IF_ERROR(crypto.get());
    js_set_prototype(crypto.get(), prototype.get());
    js_set_key_cstr(target.get(), "crypto", crypto.get());
    js_mark_non_writable(target.get(), js_name_item("crypto"));
    return crypto.get();
}

// forward declaration
extern "C" Item js_abort_controller_abort(Item reason);

// AbortController() constructor
extern "C" Item js_new_AbortController(void) {
    // the signal constructor allocates before the controller owns its signal.
    RootFrame roots(2);
    Rooted<Item> controller_root(roots, js_new_object_with_class(JS_CLASS_ABORT_CONTROLLER));
    Rooted<Item> signal_root(roots, js_make_abort_signal());
    js_set_key_cstr(controller_root.get(), "signal", signal_root.get());

    // abort method directly on instance
    js_globals_set_native_method(controller_root.get(), "abort", js_abort_controller_abort);

    return controller_root.get();
}

static Item js_abort_follow_parent(Item parent, Item controller) {
    RootFrame roots(4);
    Rooted<Item> source(roots, parent), target(roots, controller);
    Rooted<Item> reason(roots, js_get_key_cstr(source.get(), "reason"));
    Rooted<Item> method(roots, js_new_native_function(js_abort_controller_abort));
    Item argument = reason.get();
    return js_call_function(method.get(), target.get(), &argument, 1);
}

Item js_abort_signal_follow(Item source) {
    RootFrame roots(6);
    Rooted<Item> parent(roots, source), controller(roots, js_new_AbortController());
    Rooted<Item> signal(roots, js_get_key_cstr(controller.get(), "signal"));
    Rooted<Item> callback(roots, ItemNull), method(roots, ItemNull), event(roots, js_name_item("abort"));
    if (get_type_id(parent.get()) == LMD_TYPE_NULL || get_type_id(parent.get()) == LMD_TYPE_UNDEFINED)
        return signal.get();
    if (!js_object_has_class(parent.get(), JS_CLASS_ABORT_SIGNAL))
        return js_throw_type_error("Request signal must be an AbortSignal");
    if (js_is_truthy(js_get_key_cstr(parent.get(), "aborted"))) {
        JS_RETURN_IF_ERROR(js_abort_follow_parent(parent.get(), controller.get()));
    } else {
        // the parent's listener owns the dependent controller through a traced binding.
        callback.set(js_new_native_function(js_abort_follow_parent));
        Item held[] = {parent.get(), controller.get()};
        callback.set(js_bind_function(callback.get(), make_js_undefined(), held, 2));
        method.set(js_new_native_function(js_abort_signal_addEventListener));
        Item args[] = {event.get(), callback.get()};
        JS_RETURN_IF_ERROR(js_call_function(method.get(), parent.get(), args, 2));
    }
    return signal.get();
}

// AbortController.prototype.abort(reason)
extern "C" Item js_abort_controller_abort(Item reason) {
    Item self = js_get_this();
    Item signal = js_get_key_cstr(self, "signal");
    if (get_type_id(signal) != LMD_TYPE_MAP) return make_js_undefined();

    // no-op if already aborted
    Item already = js_get_key_cstr(signal, "aborted");
    if (get_type_id(already) == LMD_TYPE_BOOL && it2b(already))
        return make_js_undefined();

    // mark as aborted
    js_set_key_cstr(signal, "aborted", (Item){.item = b2it(true)});

    // set reason (default: DOMException "AbortError")
    if (get_type_id(reason) == LMD_TYPE_NULL || get_type_id(reason) == LMD_TYPE_UNDEFINED) {
        Item err = js_new_object();
        js_set_key_cstr(err, "name", make_string_item("AbortError"));
        js_set_key_cstr(err, "message", make_string_item("The operation was aborted"));
        js_set_key_cstr(err, "code", (Item){.item = i2it(20)});
        reason = err;
    }
    js_set_key_cstr(signal, "reason", reason);

    // create abort event once, shared by onabort and addEventListener handlers
    Item event = js_new_object();
    js_set_key_cstr(event, "type", make_string_item("abort"));
    js_set_key_cstr(event, "target", signal);
    js_set_key_cstr(event, "isTrusted", (Item){.item = b2it(true)});

    // fire onabort handler
    Item onabort = js_get_key_cstr(signal, "onabort");
    if (js_is_callable(onabort)) {
        Item argv[1] = { event };
        js_call_function(onabort, signal, argv, 1);
    }

    // fire 'abort' event listeners
    Item listeners = js_get_key_cstr(signal, "__listeners__");
    if (get_type_id(listeners) == LMD_TYPE_ARRAY) {
        int64_t len = js_array_length(listeners);
        for (int i = 0; i < (int)len; i++) {
            Item entry = js_elements_get_int(listeners, i);
            Item type = js_get_key_cstr(entry, "type");
            if (get_type_id(type) == LMD_TYPE_STRING) {
                String* ts = it2s(type);
                if (ts->len == 5 && memcmp(ts->chars, "abort", 5) == 0) {
                    // check for timer promise reject entry
                    Item timer_reject = js_get_key_cstr(entry, "__timer_reject__");
                    if (js_is_callable(timer_reject)) {
                        // reject promise with AbortError and clear the timer
                        Item timer_signal = js_get_key_cstr(entry, "__timer_signal__");
                        Item abort_err = js_new_object_with_class(JS_CLASS_ABORT_ERROR);
                        js_set_key_cstr(abort_err, "name", make_string_item("AbortError"));
                        js_set_key_cstr(abort_err, "code", make_string_item("ABORT_ERR"));
                        js_set_key_cstr(abort_err, "message", make_string_item("The operation was aborted"));
                        // propagate cause from signal reason
                        if (get_type_id(timer_signal) == LMD_TYPE_MAP) {
                            Item sig_reason = js_get_key_cstr(timer_signal, "reason");
                            if (get_type_id(sig_reason) != LMD_TYPE_UNDEFINED && get_type_id(sig_reason) != LMD_TYPE_NULL) {
                                js_set_key_cstr(abort_err, "cause", sig_reason);
                            }
                        }
                        Item argv[1] = { abort_err };
                        js_call_function(timer_reject, ItemNull, argv, 1);
                        // clear the associated timer
                        Item timer_id = js_get_key_cstr(entry, "__timer_id__");
                        if (get_type_id(timer_id) == LMD_TYPE_INT) {
                            js_clearTimeout(timer_id);
                        }
                        continue;
                    }
                    Item handler = js_get_key_cstr(entry, "handler");
                    if (js_is_callable(handler)) {
                        Item argv[1] = { event };
                        js_call_function(handler, signal, argv, 1);
                    }
                }
            }
        }
    }
    return make_js_undefined();
}

// =============================================================================
// MessagePort / MessageChannel stubs
// =============================================================================

JS_FORWARD_STATIC_EXPRESSION(Item, js_mp_stub_noop, (void),
    (Item){.item = ((uint64_t)LMD_TYPE_UNDEFINED << 56)})

static bool js_message_port_is_object(Item value) {
    TypeId type = get_type_id(value);
    return type == LMD_TYPE_MAP || is_virtual_container_type_id(type);
}

static bool js_worker_transfer_markable(Item value) {
    TypeId type = get_type_id(value);
    // array-family: a numeric or freshly built [] is LMD_TYPE_ARRAY_NUM, which
    // the bare tag misses, so markAsUntransferable([]) silently did nothing.
    return is_materialized_array_type_id(type) || type == LMD_TYPE_MAP ||
        is_virtual_container_type_id(type) ||
        type == LMD_TYPE_ELEMENT;
}

extern "C" Item js_worker_mark_as_untransferable(Item value) {
    if (js_worker_transfer_markable(value)) {
        js_set_key_cstr(value, "__worker_untransferable__", (Item){.item = ITEM_TRUE});
    }
    return make_js_undefined();
}

extern "C" Item js_worker_is_marked_as_untransferable(Item value) {
    if (!js_worker_transfer_markable(value)) {
        return (Item){.item = ITEM_FALSE};
    }
    Item key = make_string_item("__worker_untransferable__");
    Item has_own = js_has_own_property(value, key);
    if (get_type_id(has_own) != LMD_TYPE_BOOL || !it2b(has_own)) {
        return (Item){.item = ITEM_FALSE};
    }
    Item marked = js_get_key_default(value, key);
    return (Item){.item = b2it(marked.item == ITEM_TRUE)};
}

JS_FORWARD_STATIC_EXPRESSION(bool, js_message_port_is_port, (Item value),
    js_message_port_is_object(value) && js_class_id(value) == JS_CLASS_MESSAGE_PORT)

// message and close are the only MessagePort events. Each has an on* listener
// list and a separate addEventListener list; one row keeps the two spellings
// from drifting apart.
static const struct JsMessagePortEventSpec {
    const char* event;
    const char* listener_key;
    const char* event_listener_key;
} js_message_port_events[] = {
    { "message", "__message_listeners__", "__message_event_listeners__" },
    { "close",   "__close_listeners__",   "__close_event_listeners__" },
};

static const JsMessagePortEventSpec* js_message_port_event_spec(Item event) {
    for (size_t i = 0; i < sizeof(js_message_port_events) /
            sizeof(js_message_port_events[0]); i++) {
        if (js_string_equals(event, js_message_port_events[i].event)) {
            return &js_message_port_events[i];
        }
    }
    return NULL;
}

static const char* js_message_port_listener_key(Item event) {
    const JsMessagePortEventSpec* spec = js_message_port_event_spec(event);
    return spec ? spec->listener_key : NULL;
}

static const char* js_message_port_event_listener_key(Item event) {
    const JsMessagePortEventSpec* spec = js_message_port_event_spec(event);
    return spec ? spec->event_listener_key : NULL;
}

static void js_message_port_remove_listener_from_key(Item port, const char* key, Item handler) {
    if (!key || !js_is_callable(handler)) return;
    Item listeners = js_get_key_default(port, make_string_item(key));
    if (get_type_id(listeners) != LMD_TYPE_ARRAY || !listeners.array) return;

    int64_t len = js_array_length(listeners);
    int64_t write = 0;
    for (int64_t read = 0; read < len; read++) {
        Item current = js_elements_get_int(listeners, read);
        if (current.item == handler.item) continue;
        if (write != read) listeners.array->items[write] = current;
        write++;
    }
    listeners.array->length = write;
}

static void js_message_port_emit_listener_array(Item target, const char* key, Item* args, int argc) {
    RootFrame roots(2);
    Rooted<Item> receiver(roots, target), listeners(roots, js_get_key_cstr(target, key));
    if (get_type_id(listeners.get()) != LMD_TYPE_ARRAY) return;
    int64_t count = js_array_length(listeners.get());
    if (count <= 0) return;
    // a callback can remove later listeners and collect their only ordinary array edge.
    RootSpan snapshot((size_t)count);
    if (!snapshot.items()) return;
    for (int64_t i = 0; i < count; i++) {
        snapshot.items()[i] = js_elements_get_int(listeners.get(), i);
    }
    for (int64_t i = 0; i < count; i++) {
        Item listener = snapshot.items()[i];
        if (js_is_callable(listener)) {
            js_call_function(listener, receiver.get(), args, argc);
        }
    }
}

static Item js_message_port_make_message_event(Item msg) {
    return js_create_message_event("message", msg, ItemNull, ItemNull);
}

static Item js_message_port_make_message_error_event(Item data) {
    return js_create_message_event("messageerror", data, ItemNull, ItemNull);
}

static Item js_message_port_make_close_event(void) {
    Item event = js_new_object();
    js_set_key_cstr(event, "type", make_string_item("close"));
    return event;
}

static Item js_message_port_queue(Item port) {
    RootFrame roots(2);
    Rooted<Item> port_root(roots, port);
    Item queue = js_get_key_cstr(port_root.get(), "__message_queue__");
    Rooted<Item> queue_root(roots, queue);
    if (get_type_id(queue) != LMD_TYPE_ARRAY) {
        queue_root.set(js_array_new(0));
        // The fallback queue allocation and key creation can compact the port.
        js_set_key_cstr(port_root.get(), "__message_queue__", queue_root.get());
    }
    return queue_root.get();
}

static Item js_message_port_shift_message(Item port, bool* has_message) {
    *has_message = false;
    RootFrame roots(5);
    Rooted<Item> owner(roots, port), queue(roots, js_get_key_cstr(owner.get(), "__message_queue__"));
    Rooted<Item> value(roots, ItemNull), next_queue(roots, ItemNull), entry(roots, ItemNull);
    JS_RETURN_IF_ERROR(queue.get());
    if (get_type_id(queue.get()) != LMD_TYPE_ARRAY) return make_js_undefined();
    int64_t len = js_array_length(queue.get());
    if (len <= 0) return make_js_undefined();

    // rebuilding the queue can collect both its carrier and the removed payload.
    value.set(js_elements_get_int(queue.get(), 0));
    next_queue.set(js_array_new(0));
    JS_RETURN_IF_ERROR(next_queue.get());
    for (int64_t i = 1; i < len; i++) {
        entry.set(js_elements_get_int(queue.get(), i));
        JS_RETURN_IF_ERROR(js_array_push(next_queue.get(), entry.get()));
    }
    JS_RETURN_IF_ERROR(js_set_key_cstr(owner.get(), "__message_queue__", next_queue.get()));
    // undefined is valid message data; presence comes from the queue length.
    *has_message = true;
    return value.get();
}

static bool js_message_port_is_filehandle(Item value) {
    if (!js_message_port_is_object(value)) return false;
    Item fd = js_get_key_cstr(value, "__fd");
    return get_type_id(fd) == LMD_TYPE_INT;
}

static bool js_message_port_transfer_list_has(Item transfer_list, Item value) {
    if (get_type_id(transfer_list) != LMD_TYPE_ARRAY) return false;
    JS_ARRAY_FOREACH(entry, transfer_list) {
        if (entry.item == value.item) return true;
    }
    return false;
}
// both arguments allocate and their evaluation order is unspecified (D6.4.2)
static Item js_message_port_data_clone_error(const char* message) {
    JS_ROOTS(roots, message_root, make_string_item(message ? message : ""));
    JS_ROOTS(name_roots, name_root, make_string_item("DataCloneError"));
    return js_domexception_new(message_root.get(), name_root.get());
}

static bool js_message_port_is_detached(Item port) {
    if (!js_message_port_is_port(port)) return false;
    Item closed = js_get_key_cstr(port, "__closed__");
    Item detached = js_get_key_cstr(port, "__detached__");
    return closed.item == ITEM_TRUE || detached.item == ITEM_TRUE;
}

static Item js_message_port_validate_transfer_list(Item transfer_list) {
    if (get_type_id(transfer_list) != LMD_TYPE_ARRAY) return js_status_ok();
    int64_t len = js_array_length(transfer_list);
    for (int64_t i = 0; i < len; i++) {
        Item entry = js_elements_get_int(transfer_list, i);
        for (int64_t j = i + 1; j < len; j++) {
            Item other = js_elements_get_int(transfer_list, j);
            if (entry.item != other.item) continue;
            if (js_message_port_is_port(entry)) {
                return js_throw_value(js_message_port_data_clone_error(
                    "Transfer list contains duplicate MessagePort"));
            }
            if (js_is_arraybuffer(entry) && !js_is_sharedarraybuffer(entry)) {
                return js_throw_value(js_message_port_data_clone_error(
                    "Transfer list contains duplicate ArrayBuffer"));
            }
            return js_throw_value(js_message_port_data_clone_error(
                "Transfer list contains duplicate transferable"));
        }
        if (js_message_port_is_port(entry) && js_message_port_is_detached(entry)) {
            return js_throw_value(js_message_port_data_clone_error(
                "MessagePort in transfer list is already detached"));
        }
        if (js_is_arraybuffer(entry) && !js_is_sharedarraybuffer(entry) &&
            js_arraybuffer_is_detached(entry)) {
            return js_throw_value(js_message_port_data_clone_error(
                "ArrayBuffer in transfer list is already detached"));
        }
    }
    if (js_message_port_transfer_list_has_marked(transfer_list)) {
        return js_throw_value(js_message_port_data_clone_error("Object is marked as untransferable."));
    }
    return js_status_ok();
}

static void js_message_port_detach_arraybuffers_in_transfer_list(Item transfer_list) {
    if (get_type_id(transfer_list) != LMD_TYPE_ARRAY) return;
    JS_ARRAY_FOREACH(entry, transfer_list) {
        if (js_is_arraybuffer(entry) && !js_is_sharedarraybuffer(entry)) {
            js_arraybuffer_detach(entry);
        }
    }
}

static Item js_message_port_clone_for_transfer(Item port) {
    if (!js_message_port_is_port(port)) return port;
    Item moved = js_message_port_new();
    Item peer = js_get_key_cstr(port, "__peer__");
    if (js_message_port_is_port(peer)) {
        js_set_key_cstr(moved, "__peer__", peer);
        js_set_key_cstr(peer, "__peer__", moved);
    }
    js_set_key_cstr(port, "__closed__", (Item){.item = ITEM_TRUE});
    js_set_key_cstr(port, "__detached__", (Item){.item = ITEM_TRUE});
    js_set_key_cstr(port, "__peer__", make_js_undefined());
    return moved;
}

static bool js_message_port_transfer_list_has_marked(Item transfer_list) {
    if (get_type_id(transfer_list) != LMD_TYPE_ARRAY) return false;
    JS_ARRAY_FOREACH(entry, transfer_list) {
        Item marked = js_worker_is_marked_as_untransferable(entry);
        if (marked.item == ITEM_TRUE) return true;
    }
    return false;
}

static Item js_message_port_clone_filehandle_for_transfer(Item handle) {
    Item fd = js_get_key_cstr(handle, "__fd");
    if (get_type_id(fd) != LMD_TYPE_INT) return handle;

    Item moved = js_new_object();
    Item proto = js_get_prototype(handle);
    if (proto.item == ItemNull.item || get_type_id(proto) == LMD_TYPE_UNDEFINED) {
        proto = js_get_prototype_of(handle);
    }
    if (js_message_port_is_object(proto)) js_set_prototype(moved, proto);
    js_set_key_cstr(moved, "__fd", fd);
    js_set_key_cstr(handle, "__fd", (Item){.item = i2it(-1)});
    return moved;
}

static Item js_message_port_context_unavailable_error(void) {
    Item err = js_new_error_with_name(make_string_item("Error"),
        make_string_item("Message target context is unavailable"));
    js_set_key_cstr(err, "code", make_string_item("ERR_MESSAGE_TARGET_CONTEXT_UNAVAILABLE"));
    return err;
}

static Item js_message_port_emit_message_error_tick(Item env_item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(4);
    Rooted<Item> target(roots, env[0]), data(roots, env[1]);
    Rooted<Item> handler(roots, ItemNull), event(roots, ItemNull);
    if (!js_message_port_is_port(target.get())) return make_js_undefined();
    handler.set(js_get_key_cstr(target.get(), "onmessageerror"));
    if (js_is_callable(handler.get())) {
        event.set(js_message_port_make_message_error_event(data.get()));
        JS_RETURN_IF_ERROR(event.get());
        Item args[1] = {event.get()};
        js_call_function(handler.get(), target.get(), args, 1);
    }
    return make_js_undefined();
}

static void js_message_port_schedule_message_error(Item target, Item data) {
    Item* env = js_alloc_env2(target, data);
    Item callback = js_new_native_closure(js_message_port_emit_message_error_tick, 0, env, 2);
    js_setTimeout(callback, (Item){.item = i2it(0)});
}

static Item js_message_port_add_listener_for_key(Item self, const char* key,
                                                  Item handler) {
    if (!key || !js_is_callable(handler)) {
        return self;
    }
    Item listeners = js_get_key_default(self, make_string_item(key));
    if (get_type_id(listeners) != LMD_TYPE_ARRAY) {
        listeners = js_array_new(0);
        js_set_key_default(self, make_string_item(key), listeners);
    }
    js_array_push(listeners, handler);
    return self;
}
JS_FORWARD_STATIC_ITEM(js_message_port_add_listener_for_event, (Item event, Item handler,                                                    bool dom_event), js_message_port_add_listener_for_key, (js_get_this(), dom_event ? js_message_port_event_listener_key(event) : js_message_port_listener_key(event), handler))
JS_FORWARD_STATIC_ITEM(js_message_port_add_listener, (Item event, Item handler), js_message_port_add_listener_for_event, (event, handler, false))
JS_FORWARD_STATIC_ITEM(js_message_port_add_event_listener, (Item event, Item handler), js_message_port_add_listener_for_event, (event, handler, true))

static Item js_message_port_once_wrapper(Item env_item, Item arg1) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    Item self = js_get_this();
    const char* key = js_message_port_listener_key(env[0]);
    js_message_port_remove_listener_from_key(self, key, env[2]);
    if (js_is_callable(env[1])) {
        Item args[1] = {arg1};
        return js_call_function(env[1], self, args, 1);
    }
    return make_js_undefined();
}

static Item js_message_port_add_once_listener(Item event, Item handler) {
    Item self = js_get_this();
    if (!js_message_port_listener_key(event) || !js_is_callable(handler)) {
        return self;
    }
    Item* env = js_alloc_env(3);
    env[0] = event;
    env[1] = handler;
    Item wrapper = js_new_native_closure(js_message_port_once_wrapper, 1, env, 3);
    env[2] = wrapper;
    return js_message_port_add_listener(event, wrapper);
}

static Item js_message_port_remove_for_event(Item event, Item handler,
                                             bool dom_event) {
    Item self = js_get_this();
    const char* key = dom_event ? js_message_port_event_listener_key(event) :
        js_message_port_listener_key(event);
    js_message_port_remove_listener_from_key(self, key, handler);
    return self;
}
JS_FORWARD_STATIC_ITEM(js_message_port_remove_listener, (Item event, Item handler), js_message_port_remove_for_event, (event, handler, false))
JS_FORWARD_STATIC_ITEM(js_message_port_remove_event_listener, (Item event, Item handler), js_message_port_remove_for_event, (event, handler, true))

static Item js_message_port_deliver(Item env_item) {
    Item* env = (Item*)(uintptr_t)env_item.item;
    RootFrame roots(4);
    Rooted<Item> target(roots, env ? env[0] : make_js_undefined());
    Rooted<Item> msg(roots, ItemNull), event(roots, ItemNull), handler(roots, ItemNull);
    if (!js_message_port_is_port(target.get())) return make_js_undefined();
    bool has_message = false;
    msg.set(js_message_port_shift_message(target.get(), &has_message));
    JS_RETURN_IF_ERROR(msg.get());
    if (!has_message) return make_js_undefined();
    // dequeuing removes the queue's ownership before envelope construction can collect.
    event.set(js_message_port_make_message_event(msg.get()));
    JS_RETURN_IF_ERROR(event.get());
    dom_event_host_set_target(event.get(), target.get());
    dom_event_host_set_lambda_dispatch_position(event.get(), target.get(), 2);
    js_set_key_cstr(event.get(), "__dispatch_flag", (Item){.item = ITEM_TRUE});
    handler.set(js_get_key_cstr(target.get(), "onmessage"));
    if (js_is_callable(handler.get())) {
        Item args[1] = {event.get()};
        js_call_function(handler.get(), target.get(), args, 1);
    }
    Item event_args[1] = {event.get()};
    js_message_port_emit_listener_array(target.get(), "__message_event_listeners__", event_args, 1);
    dom_event_host_clear_lambda_dispatch_position(event.get());
    js_set_key_cstr(event.get(), "__dispatch_flag", (Item){.item = ITEM_FALSE});
    Item args[1] = {msg.get()};
    js_message_port_emit_listener_array(target.get(), "__message_listeners__", args, 1);
    return make_js_undefined();
}

static Item js_message_port_postMessage(Item msg, Item transfer_list) {
    Item self = js_get_this();
    RootFrame roots(7);
    Rooted<Item> self_root(roots, self);
    Rooted<Item> message_root(roots, msg);
    Rooted<Item> transfer_root(roots, transfer_list);
    Rooted<Item> peer_root(roots, ItemNull);
    Rooted<Item> clone_root(roots, ItemNull);
    Rooted<Item> queue_root(roots, ItemNull);
    Rooted<Item> deliver_root(roots, ItemNull);
    Item closed = js_get_key_cstr(self_root.get(), "__closed__");
    if (closed.item == ITEM_TRUE) return make_js_undefined();
    if (js_is_callable(message_root.get())) {
        Item msg_str = js_to_string(message_root.get());
        char buf[512];
        if (get_type_id(msg_str) == LMD_TYPE_STRING) {
            String* s = it2s(msg_str);
            snprintf(buf, sizeof(buf), "%.*s could not be cloned.", (int)s->len, s->chars);
        } else {
            snprintf(buf, sizeof(buf), "function could not be cloned.");
        }
        Item err = js_new_error_with_name(make_string_item("DataCloneError"), make_string_item(buf));
        return js_throw_value(err);
    }
    bool transfer_filehandle = js_message_port_is_filehandle(message_root.get()) &&
        js_message_port_transfer_list_has(transfer_root.get(), message_root.get());
    if (js_message_port_is_filehandle(message_root.get()) && !transfer_filehandle) {
        return js_throw_value(js_message_port_data_clone_error("FileHandle object could not be cloned."));
    }
    JS_ASSIGN_OR_RETURN(transfer_status, js_message_port_validate_transfer_list(transfer_root.get()));
    peer_root.set(js_get_key_cstr(self_root.get(), "__peer__"));
    if (!js_message_port_is_port(peer_root.get())) return make_js_undefined();
    Item peer_closed = js_get_key_cstr(peer_root.get(), "__closed__");
    if (peer_closed.item == ITEM_TRUE) return make_js_undefined();

    clone_root.set(transfer_filehandle ?
        js_message_port_clone_filehandle_for_transfer(message_root.get()) :
        structured_clone_transfer_impl(message_root.get(), transfer_root.get(), 0));
    Item peer_moved = js_get_key_cstr(peer_root.get(), "__moved_context__");
    if (transfer_filehandle && peer_moved.item == ITEM_TRUE) {
        js_message_port_schedule_message_error(peer_root.get(), js_message_port_context_unavailable_error());
        return make_js_undefined();
    }

    queue_root.set(js_message_port_queue(peer_root.get()));
    // Structured clone and queue growth may compact; retain every endpoint
    // and payload until the queue has installed its new message.
    js_array_push(queue_root.get(), clone_root.get());

    Item* env = js_alloc_env1(peer_root.get());
    deliver_root.set(js_new_native_closure(js_message_port_deliver, 0, env, 1));
    // Timer scheduling may allocate after closure creation; preserve the
    // callback until the event loop has taken ownership of it.
    js_setTimeout(deliver_root.get(), (Item){.item = i2it(0)});
    js_message_port_detach_arraybuffers_in_transfer_list(transfer_root.get());
    return make_js_undefined();
}

static Item js_message_port_close(Item callback) {
    Item self = js_get_this();
    Item closed = js_get_key_cstr(self, "__closed__");
    if (closed.item == ITEM_TRUE) return make_js_undefined();
    js_set_key_cstr(self, "__closed__", (Item){.item = ITEM_TRUE});
    js_message_port_emit_listener_array(self, "__close_listeners__", NULL, 0);
    Item event = js_message_port_make_close_event();
    Item args[1] = {event};
    js_message_port_emit_listener_array(self, "__close_event_listeners__", args, 1);
    if (js_is_callable(callback)) {
        js_next_tick_enqueue(callback);
    }
    return make_js_undefined();
}

extern "C" Item js_message_port_move_to_context(Item port, Item context) {
    if (js_message_port_is_port(port)) {
        Item closed = js_get_key_cstr(port, "__closed__");
        if (closed.item == ITEM_TRUE) {
            return js_throw_type_error_code(JS_ERR_CLOSED_MESSAGE_PORT,
                "Cannot send data on closed MessagePort");
        }
        js_set_key_cstr(port, "__moved_context__", (Item){.item = ITEM_TRUE});
        return port;
    }
    return js_throw_type_error_code(JS_ERR_INVALID_ARG_TYPE,
        "The \"port\" argument must be an instance of MessagePort.");
}

extern "C" Item js_message_port_receive_message_on_port(Item port) {
    if (!js_message_port_is_port(port)) {
        return js_throw_type_error_code(JS_ERR_INVALID_ARG_TYPE,
            "The \"port\" argument must be a MessagePort instance");
    }
    RootFrame roots(3);
    Rooted<Item> owner_root(roots, port), message_root(roots, ItemNull);
    bool has_message = false;
    message_root.set(js_message_port_shift_message(owner_root.get(), &has_message));
    JS_RETURN_IF_ERROR(message_root.get());
    if (!has_message) return make_js_undefined();
    Item result = js_new_object();
    Rooted<Item> result_root(roots, result);
    // The envelope/key allocations can compact after dequeuing the message,
    // so both values stay rooted until the result property owns the payload.
    js_set_key_cstr(result_root.get(), "message", message_root.get());
    return result_root.get();
}

extern "C" Item js_message_port_new(void) {
    RootFrame roots(1);
    Rooted<Item> port_root(roots, js_new_object_with_class(JS_CLASS_MESSAGE_PORT));
    // method and queue allocation must retain the endpoint until its channel owns it.
    Item port = port_root.get();
#define JS_MESSAGE_PORT_EVENT_METHODS(M) \
    M("on", js_message_port_add_listener) M("once", js_message_port_add_once_listener) \
    M("addEventListener", js_message_port_add_event_listener) \
    M("removeEventListener", js_message_port_remove_event_listener) \
    M("removeListener", js_message_port_remove_listener) M("off", js_message_port_remove_listener) \
    M("start", js_mp_stub_noop) M("ref", js_mp_stub_noop) M("unref", js_mp_stub_noop)
#define JS_INSTALL_MESSAGE_PORT_METHOD(name, target) js_globals_set_native_method(port, name, target);
    JS_INSTALL_MESSAGE_PORT_METHOD("postMessage", js_message_port_postMessage)
    JS_INSTALL_MESSAGE_PORT_METHOD("close", js_message_port_close)
    js_set_key_cstr(port, "onmessage", ItemNull);
    js_set_key_cstr(port, "onmessageerror", ItemNull);
    js_set_key_cstr(port, "__closed__", (Item){.item = ITEM_FALSE});
    js_set_key_cstr(port, "__detached__", (Item){.item = ITEM_FALSE});
    js_set_key_cstr(port, "__moved_context__", (Item){.item = ITEM_FALSE});
    js_set_key_cstr(port, "__message_listeners__", js_array_new(0));
    js_set_key_cstr(port, "__close_listeners__", js_array_new(0));
    js_set_key_cstr(port, "__message_event_listeners__", js_array_new(0));
    js_set_key_cstr(port, "__close_event_listeners__", js_array_new(0));
    js_set_key_cstr(port, "__message_queue__", js_array_new(0));
    JS_MESSAGE_PORT_EVENT_METHODS(JS_INSTALL_MESSAGE_PORT_METHOD)
#undef JS_INSTALL_MESSAGE_PORT_METHOD
#undef JS_MESSAGE_PORT_EVENT_METHODS
    return port;
}

extern "C" Item js_message_channel_new(void) {
    RootFrame roots(3);
    Rooted<Item> channel(roots, js_new_object_with_class(JS_CLASS_MESSAGE_CHANNEL));
    Rooted<Item> port1(roots, js_message_port_new());
    Rooted<Item> port2(roots, js_message_port_new());
    // building either endpoint can collect the channel and its unpublished sibling.
    js_set_key_cstr(port1.get(), "__peer__", port2.get());
    js_set_key_cstr(port2.get(), "__peer__", port1.get());
    js_set_key_cstr(channel.get(), "port1", port1.get());
    js_set_key_cstr(channel.get(), "port2", port2.get());
    return channel.get();
}

// forward declaration for populating globalThis with constructors

static Item js_global_gc(void) {
    heap_gc_collect();
    js_async_hooks_after_gc();
    return make_js_undefined();
}

Item js_intrinsic_global_gc_body(Item callee, Item this_value, Item* args,
        int argc, uint64_t* result_home) {
    return js_global_gc();
}

static Item js_node_filter_new(void) {
    RootFrame roots(1);
    Rooted<Item> filter_root(roots, js_new_object());
    if (filter_root.get().item == ItemNull.item) return ItemNull;
    struct NodeFilterConstant {
        const char* name;
        int value;
    };
    static const NodeFilterConstant constants[] = {
        {"FILTER_ACCEPT", 1},
        {"FILTER_REJECT", 2},
        {"FILTER_SKIP", 3},
        {"SHOW_ELEMENT", 1},
        {"SHOW_ATTRIBUTE", 2},
        {"SHOW_TEXT", 4},
        {"SHOW_CDATA_SECTION", 8},
        {"SHOW_ENTITY_REFERENCE", 16},
        {"SHOW_ENTITY", 32},
        {"SHOW_PROCESSING_INSTRUCTION", 64},
        {"SHOW_COMMENT", 128},
        {"SHOW_DOCUMENT", 256},
        {"SHOW_DOCUMENT_TYPE", 512},
        {"SHOW_DOCUMENT_FRAGMENT", 1024},
        {"SHOW_NOTATION", 2048},
        {"SHOW_ALL", -1},
    };
    for (int i = 0; i < (int)(sizeof(constants) / sizeof(constants[0])); i++) {
        js_set_key_default(filter_root.get(), make_string_item(constants[i].name),
                        (Item){.item = i2it(constants[i].value)});
    }
    js_mark_all_non_enumerable(filter_root.get());
    return filter_root.get();
}

static Item js_intersection_observer_entry_new(void) {
    return js_throw_type_error("Illegal IntersectionObserverEntry constructor");
}

enum JsQueuingStrategySlot { JS_QUEUE_HIGH_WATER_MARK, JS_QUEUE_SIZE_FUNCTION, JS_QUEUE_SLOT_COUNT };
struct JsQueuingStrategyGetter { JsClass brand; JsQueuingStrategySlot slot; };

static Item js_byte_length_queuing_size(Item chunk) {
    JS_RETURN_IF_ERROR(js_require_object_coercible(chunk));
    return js_get_key_default(chunk, js_name_item("byteLength"));
}

static Item js_count_queuing_size(void) { return (Item){.item = i2it(1)}; }

static Item js_queuing_strategy_getter(Item callee, Item receiver,
        Item* args, int argc, uint64_t* result_home) {
    const auto* getter = (const JsQueuingStrategyGetter*)(uintptr_t)
        js_fn_native((JsFunction*)callee.function)->target.bits;
    if (!getter) return js_throw_type_error("Illegal queuing strategy receiver");
    JS_ASSIGN_OR_RETURN(state, js_native_private_array_state(receiver, getter->brand,
        JS_QUEUE_SLOT_COUNT, "Illegal queuing strategy receiver"));
    return state.array->items[getter->slot];
}

static Item js_queuing_strategy_constructor(Item callee, Item receiver,
        Item* args, int argc, uint64_t* result_home) {
    if (get_type_id(js_get_new_target()) != LMD_TYPE_FUNC)
        return js_throw_type_error("Queuing strategy constructor requires new");
    Item init = argc > 0 ? args[0] : make_js_undefined();
    if (!js_is_object_value(init))
        return js_throw_type_error("Queuing strategy requires a highWaterMark dictionary");
    RootFrame roots(3);
    Rooted<Item> high_water_mark(roots, js_get_key_default(init, js_name_item("highWaterMark")));
    JS_RETURN_IF_ERROR(high_water_mark.get());
    if (get_type_id(high_water_mark.get()) == LMD_TYPE_UNDEFINED)
        return js_throw_type_error("Queuing strategy requires highWaterMark");
    high_water_mark.set(js_to_number(high_water_mark.get()));
    JS_RETURN_IF_ERROR(high_water_mark.get());
    JsFunction* constructor = (JsFunction*)callee.function;
    Item* environment = constructor->env;
    Rooted<Item> object(roots, js_new_object_with_class(it2i(environment[2])));
    Rooted<Item> state(roots, js_array_new(0));
    js_array_push(state.get(), high_water_mark.get());
    js_array_push(state.get(), environment[1]);
    JS_RETURN_IF_ERROR(js_private_field_define(object.get(), environment[0], state.get()));
    return object.get();
}

static Item js_install_queuing_strategy(Item global, const char* name, JsClass brand) {
    RootFrame roots(6);
    Rooted<Item> global_root(roots, global);
    Rooted<Item> size(roots, brand == JS_CLASS_BYTE_LENGTH_QUEUING_STRATEGY
        ? js_new_native_function(js_byte_length_queuing_size)
        : js_new_native_function(js_count_queuing_size));
    js_set_function_name(size.get(), js_name_item("size"));
    NameRef private_name = name_pool_create_unique_private(context->name_pool,
        {name, strlen(name)});
    if (!private_name) return ItemError;
    Item* environment = js_alloc_env3((Item){.item = s2it(private_name)}, size.get(),
        (Item){.item = i2it(brand)});
    if (!environment) return ItemError;
    Rooted<Item> constructor(roots, js_new_native_body_constructor_closure(
        js_queuing_strategy_constructor, js_native_construct_via_call_body, 1, environment, 3));
    JS_RETURN_IF_ERROR(constructor.get());
    js_set_function_name(constructor.get(), js_name_item(name));
    Rooted<Item> prototype(roots, js_new_object());
    JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(constructor.get(), prototype.get()));
    js_set_key_cstr(prototype.get(), "constructor", constructor.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
    Rooted<Item> getter(roots, ItemNull);
    Rooted<Item> key(roots, ItemNull);
    static const JsQueuingStrategyGetter getters[] = {
        {JS_CLASS_BYTE_LENGTH_QUEUING_STRATEGY, JS_QUEUE_HIGH_WATER_MARK},
        {JS_CLASS_BYTE_LENGTH_QUEUING_STRATEGY, JS_QUEUE_SIZE_FUNCTION},
        {JS_CLASS_COUNT_QUEUING_STRATEGY, JS_QUEUE_HIGH_WATER_MARK},
        {JS_CLASS_COUNT_QUEUING_STRATEGY, JS_QUEUE_SIZE_FUNCTION},
    };
    for (const auto& binding : getters) {
        if (binding.brand != brand) continue;
        const char* property = binding.slot == JS_QUEUE_HIGH_WATER_MARK ? "highWaterMark" : "size";
        getter.set(js_new_native_payload_function(js_queuing_strategy_getter,
            (uint64_t)(uintptr_t)&binding, 0));
        js_set_function_name(getter.get(), js_name_item(
            binding.slot == JS_QUEUE_HIGH_WATER_MARK ? "get highWaterMark" : "get size"));
        js_install_native_accessor(prototype.get(), js_name_item(property), getter.get(), ItemNull, 0);
    }
    key.set(js_well_known_symbol_key(4));
    js_set_key_default(prototype.get(), key.get(), js_name_item(name));
    js_mark_non_writable(prototype.get(), key.get());
    js_mark_non_enumerable(prototype.get(), key.get());
    js_set_key_cstr(global_root.get(), name, constructor.get());
    js_mark_non_enumerable(global_root.get(), js_name_item(name));
    return constructor.get();
}

static Item js_install_host_global_group(Item target, JsHostGlobalGroup group) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> global(roots, target);
    switch (group) {
    case JS_HOST_GROUP_CJS: {
        js_install_native_method(global.get(), "__lambda_cjs_enter",
            js_cjs_enter);
        js_install_native_method(global.get(), "__lambda_cjs_complete",
            js_cjs_complete);
        js_install_native_method(global.get(), "__lambda_cjs_leave",
            js_cjs_leave);
        break;
    }
    case JS_HOST_GROUP_WINDOW: {
        // EventTarget interface methods on globalThis (window/self acts as
        // an EventTarget per HTML spec).
        {
            js_event_target_install_methods(global.get());
            js_install_native_method(global.get(), "postMessage",
                js_window_post_message);
        }
        break;
    }
    case JS_HOST_GROUP_XHR: {
        // D7.2.2: host constructors must publish [[Construct]] because `new`
        // no longer infers behavior from the global property's spelling.
        js_install_native_constructor(global.get(), "XMLHttpRequest",
            js_xhr_new);
        dom_xhr_install_interface(js_get_key_cstr(js_get_key_cstr(global.get(),
            "XMLHttpRequest"), "prototype"));
        break;
    }
    case JS_HOST_GROUP_STORAGE: {
        dom_install_storage_globals(global.get());
        break;
    }
    case JS_HOST_GROUP_MEDIA: {
        js_install_native_method(global.get(), "matchMedia",
            dom_match_media);
        break;
    }
    case JS_HOST_GROUP_OBSERVERS: {
        dom_install_observer_globals(global.get());
        break;
    }
    case JS_HOST_GROUP_NODE_FILTER: {
        // Editor sanitizers use the standard NodeFilter mask with a detached
        // document TreeWalker; expose the shared DOM constants rather than
        // giving an editor-specific traversal path.
        js_set_key_cstr(global.get(), "NodeFilter", js_node_filter_new());
        {
            RootFrame roots(2);
            Rooted<Item> constructor(roots, js_install_native_constructor(global.get(),
                "IntersectionObserverEntry", js_intersection_observer_entry_new));
            Rooted<Item> prototype(roots, js_get_constructor_intrinsic_prototype(constructor.get()));
            dom_intersection_entry_install_interface(prototype.get());
            js_set_key_default(prototype.get(), js_well_known_symbol_key(4), js_name_item("IntersectionObserverEntry"));
            js_mark_non_enumerable(prototype.get(), js_well_known_symbol_key(4));
            js_mark_non_writable(prototype.get(), js_well_known_symbol_key(4));
            // native notifications retain their intrinsic interface after guest rebinding.
            Item* slot = js_intrinsic_prototype_slot(JS_CLASS_INTERSECTION_OBSERVER_ENTRY);
            if (!slot) return ItemError;
            *slot = prototype.get();
        }
        break;
    }
    case JS_HOST_GROUP_ABORT_CONTROLLER: {
        // AbortController constructor
        {
            RootFrame abort_controller_roots(2);
            Rooted<Item> ac_ctor_root(abort_controller_roots,
                js_new_native_constructor(js_new_AbortController));
            Rooted<Item> ac_proto_root(abort_controller_roots, js_new_object());
            // D6.4.3: constructor and prototype are unpublished across
            // allocating setup calls and therefore need explicit roots.
            js_set_key_cstr(ac_ctor_root.get(), "prototype", ac_proto_root.get());
            // abort method on instances (set by constructor), but also add as static for access
            js_install_native_method(ac_proto_root.get(), "abort",
                js_abort_controller_abort);
            js_set_key_cstr(global.get(), "AbortController", ac_ctor_root.get());
        }
        break;
    }
    case JS_HOST_GROUP_ABORT_SIGNAL: {
        // AbortSignal — global with static methods abort() and timeout()
        {
            extern Item js_abort_signal_abort(Item reason);
            extern Item js_abort_signal_timeout(Item ms);
            RootFrame abort_signal_roots(1);
            Rooted<Item> as_ctor_root(abort_signal_roots,
                js_new_native_function(js_make_abort_signal));
            // D6.4.3: method installation allocates before global publication.
            js_install_native_method(as_ctor_root.get(), "abort", js_abort_signal_abort);
            js_install_native_method(as_ctor_root.get(), "timeout",
                js_abort_signal_timeout);
            js_set_key_cstr(global.get(), "AbortSignal", as_ctor_root.get());
        }
        break;
    }
    case JS_HOST_GROUP_CODECS: {
        // TextEncoder / TextDecoder constructors as globals
        {
            RootFrame text_codec_roots(8);
            Rooted<Item> encoder_ctor(text_codec_roots,
                js_new_native_constructor(js_text_encoder_new));
            Rooted<Item> decoder_ctor(text_codec_roots,
                js_new_native_constructor(js_text_decoder_new));
            Rooted<Item> encoder_proto(text_codec_roots,
                js_get_key_cstr(encoder_ctor.get(), "prototype"));
            Rooted<Item> decoder_proto(text_codec_roots,
                js_get_key_cstr(decoder_ctor.get(), "prototype"));
            Rooted<Item> encode_method(text_codec_roots,
                js_new_native_this_span_function(js_text_encoder_encode_method));
            Rooted<Item> decode_method(text_codec_roots,
                js_new_native_this_span_function(js_text_decoder_decode_method));
            // D7.2.2 removed receiver/name dispatch, so codec behavior must be
            // published as real prototype properties owned by each constructor.
            // Keep both keys rooted: the first property write can collect while
            // the second key is still waiting in the native setup sequence
            // (D6.4.3).
            Rooted<Item> encode_key(text_codec_roots, make_string_item("encode"));
            Rooted<Item> decode_key(text_codec_roots, make_string_item("decode"));
            // deferred native definitions create own slots even when guest ancestors have setters.
            js_define_own_key_storage(encoder_proto.get(), encode_key.get(), encode_method.get());
            js_define_own_key_storage(decoder_proto.get(), decode_key.get(), decode_method.get());
            js_mark_non_enumerable(encoder_proto.get(), encode_key.get());
            js_mark_non_enumerable(decoder_proto.get(), decode_key.get());
            js_set_key_cstr(global.get(), "TextEncoder", encoder_ctor.get());
            js_set_key_cstr(global.get(), "TextDecoder", decoder_ctor.get());
        }
        break;
    }
    case JS_HOST_GROUP_STREAMS: {
        // Web Streams are already implemented for the Node stream surface;
        // publish the same constructors for browser scripts as well.
        js_install_native_constructor(global.get(), "ReadableStream",
            js_readable_stream_new);
        js_install_native_constructor(global.get(), "WritableStream",
            js_writable_stream_new);
        js_install_native_constructor(global.get(), "TransformStream",
            js_transform_stream_new);
        js_install_native_constructor(global.get(), "TextEncoderStream",
            js_text_encoder_stream_new);
        js_install_native_constructor(global.get(), "TextDecoderStream",
            js_text_decoder_stream_new);
        js_install_native_constructor(global.get(), "DecompressionStream",
            js_decompression_stream_new);
        // Streams §7.2/§7.3: size functions are shared per realm; instance state is private.
        js_install_queuing_strategy(global.get(), "ByteLengthQueuingStrategy",
            JS_CLASS_BYTE_LENGTH_QUEUING_STRATEGY);
        js_install_queuing_strategy(global.get(), "CountQueuingStrategy",
            JS_CLASS_COUNT_QUEUING_STRATEGY);
        break;
    }
    case JS_HOST_GROUP_HEADERS: {
        js_install_headers(global.get());
        js_install_response(global.get());
        js_install_request(global.get());
        break;
    }
    case JS_HOST_GROUP_PERFORMANCE: return js_install_performance(global.get());
    case JS_HOST_GROUP_MESSAGING: {
        // globalThis.MessageChannel / MessagePort stubs
        {
            js_install_native_constructor(global.get(), "MessageChannel",
                js_message_channel_new);
            js_install_native_constructor(global.get(), "MessagePort",
                js_message_port_new);
        }
        break;
    }
    case JS_HOST_GROUP_URL: {
        // globalThis.URLSearchParams
        {
            if (!jube_activate_node_shared_primitives()) return ItemError;
            RootFrame roots(2);
            Rooted<Item> constructor(roots, js_install_native_constructor(global.get(),
                "URLSearchParams", js_global_url_search_params_new));
            Rooted<Item> prototype(roots, node_url_search_params_prototype());
            JS_RETURN_IF_ERROR(prototype.get());
            js_set_function_name(constructor.get(), js_name_item("URLSearchParams"));
            JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(constructor.get(), prototype.get()));
            js_set_key_cstr(prototype.get(), "constructor", constructor.get());
            js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
        }

        // globalThis.URL constructor
        {
            JS_RETURN_IF_ERROR(js_install_url_constructor(global.get()));
        }
        break;
    }
    case JS_HOST_GROUP_EXCEPTION: {
        RootFrame exception_roots(2);
        Rooted<Item> constructor(exception_roots, js_domexception_constructor());
        JS_RETURN_IF_ERROR(constructor.get());
        js_set_key_cstr(global.get(), "DOMException", constructor.get());
        Rooted<Item> quota(exception_roots, js_quota_exceeded_error_constructor());
        JS_RETURN_IF_ERROR(quota.get());
        js_set_key_cstr(global.get(), "QuotaExceededError", quota.get());
        break;
    }
    case JS_HOST_GROUP_CRYPTO: {
        JS_RETURN_IF_ERROR(js_install_crypto(global.get()));
        break;
    }
    case JS_HOST_GROUP_OPTION: {
        // globalThis.Option constructor (HTMLOptionElement)
        {
            extern Item js_option_new(Item text, Item value);
            js_install_native_constructor(global.get(), "Option",
                js_option_new);
        }
        break;
    }
    case JS_HOST_GROUP_CANVAS: {
        // OffscreenCanvas is a normal replaceable global binding. Its native
        // constructor supplies the legacy text-measurement compatibility path.
        js_install_native_constructor(global.get(), "OffscreenCanvas",
            js_offscreen_canvas_new);
        js_canvas_install_offscreen_canvas_interface(js_get_key_cstr(
            global.get(), "OffscreenCanvas"));
        break;
    }
    case JS_HOST_GROUP_CLIPBOARD: {
        JS_ROOTS(url_roots, active, js_get_global_this(),
            constructor, ItemNull);
        JsPropertyDescriptor url = {};
        if (js_get_own_property_descriptor(active.get(), "URL", 3, &url) && (url.flags & JS_PD_HAS_VALUE)) {
            constructor.set(url.value.item == ITEM_JS_LAZY_GLOBAL_SENTINEL
                ? js_get_key_cstr(active.get(), "URL") : url.value);
            constructor.set(mvp_lmd_dynamic_unwrap_function(constructor.get()));
            if (get_type_id(constructor.get()) == LMD_TYPE_FUNC &&
                    function_has_abi(constructor.get().function, FN_ENTRY_ABI_JS_FUNCTION))
                JS_RETURN_IF_ERROR(js_set_key_cstr(global.get(), "URL", constructor.get()));
        }
        // Web Clipboard / Blob / File / ClipboardItem / ClipboardEvent /
        // navigator.clipboard / navigator.permissions
        {
            js_register_clipboard_globals(global.get());
        }
        break;
    }
    case JS_HOST_GROUP_COUNT: return ItemError;
    }
    return ItemNull;
}
