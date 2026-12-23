#include "../dom/dom_webgl.h"
/**
 * js_dom_realm.cpp — publishing the DOM's WebIDL surface into a JS realm
 * (ESO79 slice 2 / ES33).
 *
 * Everything here answers one question: what does a *JavaScript realm* need to
 * see so that `document.createDocumentFragment() instanceof DocumentFragment`,
 * `Node.ELEMENT_NODE`, and `new Option(...)` behave? That is JS object-model
 * shape -- constructors, prototypes, interface links, string tags -- and by
 * ES33 it belongs on the adapter side, not in the realm-neutral DOM core.
 *
 * It used to live in lambda/dom/dom.cpp, interleaved with the XPath evaluator
 * and the Web Animations surface, which are DOM algorithms and stayed behind.
 * That interleaving is why this was extracted function by function rather than
 * as a line range: the range would have dragged the algorithms along with it.
 *
 * The three constructor callbacks these installers publish -- document
 * fragment, XPath evaluator, Option -- remain in the core and are reached
 * through dom_realm_hooks.h, because *what they build* is a DOM object while
 * *where it is published* is realm shape.
 */

#include "../lambda-data.hpp"
#include "../lambda.hpp"
#include "../dom/dom.h"
#include "../dom/dom_websocket.h"
#include "../dom/dom_core.h"
#include "../dom/dom_engine.h"
#include "../dom/dom_canvas.h"
#include "../dom/dom_platform.h"
#include "../dom/dom_cssom.h"
#include "../dom/dom_history.h"
#include "../dom/dom_observers.h"
#include "../dom/dom_events.h"
#include "../dom/dom_realm_hooks.h"
#include "../dom/realm/dom_realm.h"
#include "js_runtime.h"
#include "js_function.hpp"
#include "js_class.h"
#include "js_props.h"
#include "js_property_attrs.h"
#include "mir/js_mir_runtime.h"
#include "../dom/dom_ops.h"
#include "lambda/input/css/css_style.hpp"
#include "js_runtime_state.hpp"
#include "js_event_loop.h"
#include "lambda/input/css/dom_element.hpp"
#include "../jube/jube_registry.h"
#include "../jube/jube_interface.h"

// Range/Selection wrappers are Jube host types; the realm publishes their
// prototypes, the module owns their identity.
extern "C" const void* radiant_dom_range_host_type(void);
extern "C" const void* radiant_dom_selection_host_type(void);
#include "../runtime/lambda-root-frame.hpp"
#include "lib/log.h"
#include <cstring>

JS_FORWARD_STATIC_ITEM(_coll_illegal_constructor, (void), js_throw_type_error, ("Illegal constructor"))

static Item _custom_element_class_name(Item constructor, Item name = make_js_undefined()) {
    if (get_type_id(constructor) != LMD_TYPE_FUNC) return make_js_undefined();
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, constructor), value(roots, name);
    bool write = value.get().item != ITEM_JS_UNDEFINED;
    if (function_has_abi(owner.get().function, FN_ENTRY_ABI_MVP_LMD)) {
        NameRef internal = mvp_lmd_internal_name(LMD_INTERNAL_CUSTOM_ELEMENT_NAME);
        if (!internal) return ItemError;
        Item key = {.item = s2it(internal)};
        Item present = mvp_lmd_private_element(owner.get(), key, ItemNull, LMD_PRIVATE_HAS);
        if (item_is_error(present)) return present;
        // registration is engine-owned and remains valid on frozen constructors.
        return !write && present.item == ITEM_FALSE ? make_js_undefined() :
            mvp_lmd_private_element(owner.get(), key, value.get(), !write ? LMD_PRIVATE_GET :
                present.item == ITEM_TRUE ? LMD_PRIVATE_SET : LMD_PRIVATE_ADD);
    }
    if (!function_has_abi(owner.get().function, FN_ENTRY_ABI_JS_FUNCTION)) return make_js_undefined();
    auto* function = (JsFunction*)owner.get().function;
    if (!write) {
        const JsClassData* data = js_fn_class(function);
        return data ? data->custom_element_name : make_js_undefined();
    }
    JsClassData* data = js_fn_class_ensure(function);
    if (!data) return ItemError;
    data->custom_element_name = value.get();
    js_function_root_item_if_needed(function, &data->custom_element_name);
    return value.get();
}

static Item custom_element_state(Item element, bool create);

static Item _html_element_constructor(void) {
    RootFrame roots(7);
    Rooted<Item> target_root(roots, js_get_new_target());
    Rooted<Item> name_root(roots, ItemNull);
    Rooted<Item> instance_root(roots, ItemNull);
    Rooted<Item> prototype_root(roots, ItemNull);
    Rooted<Item> frame(roots, js_runtime_state.dom.custom_element_construction);
    Rooted<Item> state(roots, ItemNull);
    if (get_type_id(target_root.get()) != LMD_TYPE_FUNC) {
        return js_throw_type_error("Illegal constructor");
    }
    name_root.set(_custom_element_class_name(target_root.get()));
    if (item_is_error(name_root.get())) return name_root.get();
    if (get_type_id(name_root.get()) != LMD_TYPE_STRING) {
        return js_throw_type_error("Illegal constructor");
    }
    String* name = it2s(name_root.get());
    void* document = dom_get_document();
    if (!name || !document) return js_throw_type_error("Illegal constructor");
    if (get_type_id(frame.get()) == LMD_TYPE_ARRAY &&
            js_elements_get_int(frame.get(), 1).item == target_root.get().item) {
        // upgrade constructors must initialize the existing node, preserving identity.
        instance_root.set(js_elements_get_int(frame.get(), 2));
        if (instance_root.get().item == ItemNull.item)
            return js_throw_type_error("Custom element super() called twice");
        js_elements_set_int(frame.get(), 2, ItemNull);
    } else {
        void* element = dom_create_backed_element_bridge(document, name->chars);
        instance_root.set(element ? dom_wrap_element(element) : ItemNull);
        state.set(custom_element_state(instance_root.get(), true));
        js_set_key_cstr(state.get(), "custom", (Item){.item = ITEM_TRUE});
    }
    if (!js_is_object_value(instance_root.get())) return ItemError;
    prototype_root.set(js_get_key_cstr(target_root.get(), "prototype"));
    if (get_type_id(prototype_root.get()) == LMD_TYPE_MAP) {
        js_set_prototype(instance_root.get(), prototype_root.get());
    }
    return instance_root.get();
}

static void _set_iface_to_string_tag(Item proto, const char* name) {
    if (get_type_id(proto) != LMD_TYPE_MAP || !name) return;
    // WebIDL interface prototypes carry @@toStringTag; selector/tooltip
    // libraries use this brand to distinguish a DOM Element from plain data.
    js_define_own_key_storage(proto, js_well_known_symbol_key(4), js_name_item(name));
}

extern "C" void js_dom_install_interface(Item global, const char* name) {
    RootFrame roots(4);
    Rooted<Item> global_root(roots, global);
    Rooted<Item> key_root(roots, js_name_item(name));
    Rooted<Item> ctor_root(roots,
        js_get_key_default(global_root.get(), key_root.get()));
    Rooted<Item> proto_root(roots, ItemNull);
    if (js_is_callable(ctor_root.get())) {
        proto_root.set(js_get_key_cstr(ctor_root.get(), "prototype"));
        _set_iface_to_string_tag(proto_root.get(), name);
        return;
    }
    // Interface constructors share one native illegal-constructor callback but
    // must not share a cached JsFunction: each owns a distinct `.prototype`.
    // WebIDL illegal constructors still have [[Construct]]; their body, rather
    // than a missing capability, supplies the required TypeError (D7.2.2).
    ctor_root.set(js_new_distinct_native_constructor(
        strcmp(name, "HTMLElement") == 0 ? _html_element_constructor : _coll_illegal_constructor));
    js_set_function_name(ctor_root.get(), key_root.get());
    proto_root.set(js_new_object());
    _set_iface_to_string_tag(proto_root.get(), name);
    // Lazy interface creation can run after script has modified Object.prototype.
    js_define_own_key_storage(proto_root.get(), js_name_item("constructor"), ctor_root.get());
    js_initialize_native_constructor_prototype(ctor_root.get(),
        proto_root.get());
    js_set_key_default(global_root.get(), key_root.get(), ctor_root.get());
}

static void dom_publish_value_constructor(Item global, const char* name,
        Item constructor, bool set_string_tag) {
    JS_ROOTS(roots,
        global_root, global,
        ctor_root, constructor,
        proto_root, js_new_object());
    Item name_key = js_name_item(name);
    js_set_function_name(ctor_root.get(), name_key);
    if (set_string_tag) _set_iface_to_string_tag(proto_root.get(), name);
    js_set_key_cstr(proto_root.get(), "constructor", ctor_root.get());
    js_initialize_native_constructor_prototype(ctor_root.get(),
        proto_root.get());
    js_set_key_default(global_root.get(), name_key, ctor_root.get());
}

template <typename Target>
static void dom_install_value_constructor(Item global, const char* name,
        Target target, bool set_string_tag) {
    dom_publish_value_constructor(global, name, js_new_distinct_native_constructor(target), set_string_tag);
}

static Item broadcast_call(Item, Item, Item*, int, uint64_t*) {
    return js_throw_type_error("BroadcastChannel requires new");
}
static Item broadcast_construct(Item, Item* args, int argc, Item new_target, uint64_t*) {
    if (argc < 1) return js_throw_type_error("BroadcastChannel requires a name");
    RootFrame roots(4);
    Rooted<Item> target(roots, new_target), name(roots, js_to_string(args[0]));
    if (get_type_id(name.get()) == LMD_TYPE_ERROR) return name.get();
    // subclass prototype lookup can collect before the wrapper reaches its caller.
    Rooted<Item> channel(roots, dom_broadcast_channel_create(name.get()));
    if (get_type_id(channel.get()) == LMD_TYPE_ERROR) return channel.get();
    Rooted<Item> prototype(roots, js_get_key_cstr(target.get(), "prototype"));
    if (get_type_id(prototype.get()) == LMD_TYPE_ERROR) return prototype.get();
    if (js_is_object_value(prototype.get())) js_set_prototype(channel.get(), prototype.get());
    return channel.get();
}

JS_FORWARD_STATIC_VOID( _install_document_fragment_iface, (Item global), dom_install_value_constructor, (global, "DocumentFragment", dom_document_fragment_ctor, true))

static Item _iface_proto(Item global, const char* name) {
    Item ctor = js_get_key_default(global, js_name_item(name));
    if (!js_is_callable(ctor)) return ItemNull;
    Item proto = js_get_key_cstr(ctor, "prototype");
    return get_type_id(proto) == LMD_TYPE_MAP ? proto : ItemNull;
}

static Item location_document(Item receiver) {
    NameRef name = mvp_lmd_internal_name(LMD_INTERNAL_LOCATION_DOCUMENT);
    if (!name) return ItemError;
    Item key = {.item = s2it(name)};
    Item present = js_has_own_property(receiver, key);
    if (item_is_error(present)) return present;
    return present.item == ITEM_TRUE
        ? js_get_key_default(receiver, key)
        : js_throw_type_error("Illegal Location receiver");
}

static size_t location_member_index(Item callee) {
    return (size_t)js_fn_native((JsFunction*)callee.function)->target.bits;
}

static Item location_component_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    size_t index = location_member_index(callee);
    JS_ROOTS(roots, document, location_document(receiver));
    if (item_is_error(document.get())) return document.get();
    // URL components belong to Location, not to public Document properties.
    return dom_location_get_component(document.get(), index);
}

static Item location_component_set(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    size_t index = location_member_index(callee);
    JS_ROOTS(roots, value, argc ? args[0] : make_js_undefined(),
        document, location_document(receiver));
    if (item_is_error(document.get())) return document.get();
    return dom_location_set_component(document.get(), index, value.get());
}

static const char* const location_methods[] = {"assign", "replace", "reload", "toString"};

static Item location_method_call(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    size_t index = location_member_index(callee);
    JS_ROOTS(roots, document, location_document(receiver), method, ItemNull);
    if (item_is_error(document.get())) return document.get();
    if (index == 3) return dom_location_get_component(document.get(), 0);
    method.set(js_get_key_cstr(document.get(), location_methods[index]));
    return item_is_error(method.get()) ? method.get() : js_call_function(method.get(), document.get(), args, argc);
}

Item dom_location_for_document(Item document) {
    RootFrame roots(8);
    Rooted<Item> owner(roots, document), key(roots, ItemNull), object(roots, ItemNull);
    Rooted<Item> prototype(roots, ItemNull), getter(roots, ItemNull), setter(roots, ItemNull);
    Rooted<Item> descriptor(roots, ItemNull), name(roots, ItemNull);
    NameRef cache_key = mvp_lmd_internal_name(LMD_INTERNAL_DOCUMENT_LOCATION);
    if (!cache_key) return ItemError;
    key.set((Item){.item = s2it(cache_key)});
    Item present = js_has_own_property(owner.get(), key.get());
    if (item_is_error(present)) return present;
    if (present.item == ITEM_TRUE)
        return js_get_key_default(owner.get(), key.get());

    js_dom_install_interface(js_get_global_this(), "Location");
    prototype.set(_iface_proto(js_get_global_this(), "Location"));
    object.set(js_new_object());
    js_set_prototype(object.get(), prototype.get());
    NameRef record_key = mvp_lmd_internal_name(LMD_INTERNAL_LOCATION_DOCUMENT);
    if (!record_key) return ItemError;
    // private edges preserve identity and document ownership without exposing either through enumeration.
    JS_RETURN_IF_ERROR(js_private_field_define(object.get(), (Item){.item = s2it(record_key)}, owner.get()));
    for (size_t index = 0; index < dom_location_component_count(); index++) {
        const char* member = dom_location_component_name(index);
        name.set(js_name_item(member));
        getter.set(js_new_native_payload_function(location_component_get, index, 0));
        setter.set(strcmp(member, "origin") ? js_new_native_payload_function(location_component_set, index, 1) : ItemNull);
        // Location's LegacyUnforgeable attributes are enumerable own accessors.
        js_install_native_accessor(object.get(), name.get(), getter.get(), setter.get(), JSPD_NON_CONFIGURABLE);
    }
    descriptor.set(js_new_object());
    js_set_key_cstr(descriptor.get(), "enumerable", (Item){.item = ITEM_TRUE});
    js_set_key_cstr(descriptor.get(), "configurable", (Item){.item = ITEM_FALSE});
    js_set_key_cstr(descriptor.get(), "writable", (Item){.item = ITEM_FALSE});
    for (size_t index = 0; index < sizeof(location_methods) / sizeof(location_methods[0]); index++) {
        name.set(js_name_item(location_methods[index]));
        getter.set(js_new_native_payload_function(location_method_call, index, index < 2 ? 1 : 0));
        js_set_function_name(getter.get(), name.get());
        js_set_key_cstr(descriptor.get(), "value", getter.get());
        JS_RETURN_IF_ERROR(js_object_define_property(object.get(), name.get(), descriptor.get()));
    }
    JS_RETURN_IF_ERROR(js_private_field_define(owner.get(), key.get(), object.get()));
    return object.get();
}

static Item dom_install_interface_members(Item global, const char* name,
        void (*install_members)(Item)) {
    JS_ROOTS(roots, global_root, global, prototype_root, ItemNull);
    js_dom_install_interface(global_root.get(), name);
    prototype_root.set(_iface_proto(global_root.get(), name));
    install_members(prototype_root.get());
    return prototype_root.get();
}

extern "C" void dom_bind_interface_prototype(Item global, Item object, const char* name) {
    JS_ROOTS(roots, global_root, global, object_root, object,
        prototype_root, ItemNull);
    prototype_root.set(_iface_proto(global_root.get(), name));
    js_set_prototype(object_root.get(), prototype_root.get());
}

static void dom_set_interface_method_metadata(Item prototype, const char* name, int length) {
    JS_ROOTS(roots, prototype_root, prototype, method_root, ItemNull);
    method_root.set(js_get_name_key(prototype_root.get(), name));
    js_set_function_name(method_root.get(), js_name_item(name));
    js_set_formal_length(method_root.get(), length);
}

template <JsObserverKind Kind>
static Item dom_observer_constructor(Item callback, Item options) {
    if (js_get_new_target().item == make_js_undefined().item) {
        return js_throw_type_error("Observer constructor requires 'new'");
    }
    if (Kind == JS_OBSERVER_MUTATION) return dom_mutation_observer_new(callback);
    if (Kind == JS_OBSERVER_RESIZE) return dom_resize_observer_new(callback);
    return dom_intersection_observer_new(callback, options);
}

template <JsObserverKind Kind>
static void dom_install_observer_constructor(Item global) {
    JS_ROOTS(roots, global_root, global, prototype_root, ItemNull,
        constructor_root, ItemNull);
    const char* name = dom_observer_interface_name(Kind);
    dom_install_value_constructor(global_root.get(), name, dom_observer_constructor<Kind>, true);
    constructor_root.set(js_get_name_key(global_root.get(), name));
    js_set_formal_length(constructor_root.get(), 1);
    prototype_root.set(_iface_proto(global_root.get(), name));
    dom_observer_install_interface(prototype_root.get(), Kind);
    dom_set_interface_method_metadata(prototype_root.get(), "disconnect", 0);
    dom_set_interface_method_metadata(prototype_root.get(), "observe", 1);
    if (Kind != JS_OBSERVER_MUTATION) {
        dom_set_interface_method_metadata(prototype_root.get(), "unobserve", 1);
    }
    if (Kind != JS_OBSERVER_RESIZE) {
        dom_set_interface_method_metadata(prototype_root.get(), "takeRecords", 0);
    }
}

extern "C" void dom_install_observer_globals(Item global) {
    RootFrame roots(1);
    Rooted<Item> global_root(roots, global);
    if (!roots.valid()) return;
    dom_install_observer_constructor<JS_OBSERVER_MUTATION>(global_root.get());
    dom_install_observer_constructor<JS_OBSERVER_RESIZE>(global_root.get());
    dom_install_observer_constructor<JS_OBSERVER_INTERSECTION>(global_root.get());
}

extern "C" void dom_install_history_interface(Item global, Item history) {
    JS_ROOTS(roots, global_root, global, history_root, history,
        prototype_root, ItemNull);
    prototype_root.set(dom_install_interface_members(global_root.get(),
        "History", dom_history_install_interface));
    const char* methods[] = {"pushState", "replaceState", "back", "forward", "go"};
    for (size_t index = 0; index < sizeof(methods) / sizeof(methods[0]); index++) {
        // WebIDL length excludes optional parameters; the native adapter still
        // receives the URL/delta operand through its declared ABI (D7.2.2).
        dom_set_interface_method_metadata(prototype_root.get(), methods[index], index < 2 ? 2 : 0);
    }
    dom_bind_interface_prototype(global_root.get(), history_root.get(), "History");
}

extern "C" void dom_install_storage_globals(Item global) {
    RootFrame roots(6);
    Rooted<Item> global_root(roots, global);
    Rooted<Item> prototype_root(roots, dom_install_interface_members(
        global_root.get(), "Storage", dom_storage_install_interface));
    static const char* methods[] = {"key", "getItem", "setItem", "removeItem", "clear"};
    for (const char* method : methods) {
        js_shape_entry_update_flags(prototype_root.get(), method, strlen(method),
            0, JSPD_NON_ENUMERABLE);
    }
    Rooted<Item> local_root(roots, dom_storage_local_object());
    Rooted<Item> session_root(roots, dom_storage_session_object());
    dom_bind_interface_prototype(global_root.get(), local_root.get(), "Storage");
    dom_bind_interface_prototype(global_root.get(), session_root.get(), "Storage");
    Rooted<Item> local_getter_root(roots, js_new_native_function(dom_storage_local_object));
    Rooted<Item> session_getter_root(roots, js_new_native_function(dom_storage_session_object));
    js_install_native_accessor(global_root.get(), js_name_item("localStorage"),
        local_getter_root.get(), ItemNull, 0);
    js_install_native_accessor(global_root.get(), js_name_item("sessionStorage"),
        session_getter_root.get(), ItemNull, 0);
}

static void _install_collection_iterator(Item global, const char* name) {
    RootFrame roots(3);
    Rooted<Item> proto_root(roots, _iface_proto(global, name));
    if (get_type_id(proto_root.get()) != LMD_TYPE_MAP) return;
    Rooted<Item> key_root(roots, js_well_known_symbol_key(1));
    // WebIDL uses the realm's Array.values, even before Array is published on
    // Window. Re-entering GetIterator recurses on proxies and rejects VMAPs.
    Rooted<Item> method_root(roots,
        js_get_key_cstr(js_get_intrinsic_prototype_for_class(JS_CLASS_ARRAY), "values"));
    if (!js_is_callable(method_root.get())) return;
    js_set_key_default(proto_root.get(), key_root.get(), method_root.get());
    js_mark_non_enumerable(proto_root.get(), key_root.get());
}

static void _install_nodelist_for_each(Item global) {
    Item node_list_proto = _iface_proto(global, "NodeList");
    Item array_ctor = js_get_key_cstr(global, "Array");
    Item array_proto = js_get_key_cstr(array_ctor, "prototype");
    Item array_for_each = js_get_key_cstr(array_proto, "forEach");
    if (get_type_id(node_list_proto) == LMD_TYPE_MAP &&
        js_is_callable(array_for_each)) {
        // NodeList shares Array's callback contract while retaining its own
        // WebIDL identity and VArray carrier (D9.5.5).
        js_set_key_cstr(node_list_proto, "forEach", array_for_each);
    }
    // NodeList's keys/values/entries use the same live indexed iterator
    // machinery as arrays; its VArray backend supplies length and item reads.
    if (get_type_id(node_list_proto) == LMD_TYPE_MAP) {
        static const char* methods[] = {"keys", "values", "entries"};
        for (size_t i = 0; i < sizeof(methods) / sizeof(methods[0]); i++) {
            Item method = js_get_key_cstr(array_proto, methods[i]);
            if (!js_is_callable(method)) continue;
            js_set_key_cstr(node_list_proto, methods[i], method);
            js_mark_non_enumerable(node_list_proto, js_name_item(methods[i]));
        }
    }
}

static void _link_iface_proto(Item global, const char* name, const char* base_name) {
    RootFrame roots(5);
    Rooted<Item> owner(roots, global);
    Rooted<Item> constructor(roots, js_get_key_cstr(owner.get(), name));
    Rooted<Item> base(roots, js_get_key_cstr(owner.get(), base_name));
    if (!js_is_callable(constructor.get()) || !js_is_callable(base.get())) return;
    Rooted<Item> proto(roots, js_get_key_cstr(constructor.get(), "prototype"));
    Rooted<Item> base_proto(roots, js_get_key_cstr(base.get(), "prototype"));
    if (get_type_id(proto.get()) == LMD_TYPE_MAP && get_type_id(base_proto.get()) == LMD_TYPE_MAP) {
        // link interface objects too, so subclasses inherit their parent's static members.
        js_set_prototype(proto.get(), base_proto.get());
        js_set_prototype(constructor.get(), base.get());
    }
}

static void _define_iface_int_constant(Item target, const char* name, int64_t value) {
    RootFrame roots(3);
    Rooted<Item> target_root(roots, target), key_root(roots, js_name_item(name));
    Rooted<Item> descriptor(roots, js_new_object());
    dom_realm_set_cstr(descriptor.get(), "value", (Item){.item = i2it(value)});
    dom_realm_set_cstr(descriptor.get(), "enumerable", (Item){.item = ITEM_TRUE});
    // WebIDL constants are enumerable, non-writable and non-configurable at both locations.
    dom_realm_define_property(target_root.get(), key_root.get(), descriptor.get());
}

// CustomElementRegistry stores definitions in the native Map backing of its
// registry object. That keeps constructor identity and pending promises out of
// observable expando properties while remaining owned by the current realm.
static bool _custom_element_name_is_valid(Item name) {
    if (get_type_id(name) != LMD_TYPE_STRING) return false;
    String* text = it2s(name);
    return text && dom_custom_element_name_is_valid({text->chars, text->len});
}

static Item _custom_elements_dom_exception(const char* name, const char* message) {
    RootFrame roots(1);
    Rooted<Item> exception_root(roots, js_domexception_new(js_name_item(message),
        js_name_item(name)));
    return js_throw_value(exception_root.get());
}

static bool _custom_elements_is_registry(Item value) {
    if (get_type_id(value) != LMD_TYPE_MAP) return false;
    Item global = js_get_global_this();
    Item ctor = js_get_key_default(global, js_name_item("CustomElementRegistry"));
    Item proto = js_get_key_cstr(ctor, "prototype");
    return proto.item != ItemNull.item && js_get_prototype(value).item == proto.item;
}

static Item _custom_elements_record(Item registry, Item name, bool create) {
    RootFrame roots(3);
    Rooted<Item> registry_root(roots, registry);
    Rooted<Item> name_root(roots, name);
    Rooted<Item> record_root(roots, js_collection_method(registry_root.get(), 1,
        name_root.get(), ItemNull));
    if (item_is_error(record_root.get()) ||
            get_type_id(record_root.get()) != LMD_TYPE_UNDEFINED || !create) {
        return record_root.get();
    }
    record_root.set(js_new_object());
    js_set_key_default(record_root.get(), js_name_item("constructor"),
        make_js_undefined());
    js_set_key_default(record_root.get(), js_name_item("waiters"), js_array_new(0));
    Item stored = js_collection_method(registry_root.get(), 0, name_root.get(),
        record_root.get());
    return item_is_error(stored) ? stored : record_root.get();
}

static Item custom_element_definition(Item element) {
    DomElement* node = (DomElement*)dom_unwrap_element(element);
    if (!node || !node->is_element() || !node->tag_name() || !strchr(node->tag_name(), '-'))
        return make_js_undefined();
    RootFrame roots(2);
    Rooted<Item> owner(roots, element);
    Rooted<Item> registry(roots, js_get_key_cstr(js_get_global_this(), "customElements"));
    if (get_type_id(registry.get()) != LMD_TYPE_MAP) return make_js_undefined();
    return _custom_elements_record(registry.get(), js_name_item(node->tag_name()), false);
}

static Item custom_element_state(Item element, bool create) {
    if (!js_root_vector_ensure_registered(&js_runtime_state.dom)) return ItemError;
    RootFrame roots(3);
    Rooted<Item> owner(roots, element), state(roots, ItemNull), definition(roots, ItemNull);
    Item& states = js_runtime_state.dom.custom_element_states;
    if (get_type_id(states) != LMD_TYPE_MAP) {
        if (!create) return make_js_undefined();
        states = js_weakmap_new();
    }
    state.set(js_collection_method(states, 1, owner.get(), ItemNull));
    if (get_type_id(state.get()) == LMD_TYPE_MAP || !create) return state.get();
    definition.set(custom_element_definition(owner.get()));
    if (get_type_id(definition.get()) != LMD_TYPE_MAP) return make_js_undefined();
    state.set(js_new_object());
    js_set_key_cstr(state.get(), "definition", definition.get());
    js_set_key_cstr(state.get(), "custom", (Item){.item = ITEM_FALSE});
    js_set_key_cstr(state.get(), "connected", (Item){.item = ITEM_FALSE});
    js_collection_method(states, 0, owner.get(), state.get());
    return state.get();
}

static void custom_element_call(Item callback, Item receiver, Item* args, int argc) {
    Item result = js_call_function(callback, receiver, args, argc);
    if (item_is_error(result)) {
        char message[256];
        js_error_lane_format(result, message, sizeof(message));
        log_error("custom-element reaction: %s", message);
    }
}

static Item custom_element_flush_reactions(void) {
    RootFrame roots(5);
    Rooted<Item> queue(roots, js_runtime_state.dom.custom_element_reactions);
    Rooted<Item> reaction(roots, ItemNull), callback(roots, ItemNull);
    Rooted<Item> receiver(roots, ItemNull), arguments(roots, ItemNull);
    js_runtime_state.dom.custom_element_reactions = ItemNull;
    int64_t count = js_array_length(queue.get());
    for (int64_t index = 0; index < count; index++) {
        reaction.set(js_elements_get_int(queue.get(), index));
        callback.set(js_elements_get_int(reaction.get(), 0));
        receiver.set(js_elements_get_int(reaction.get(), 1));
        arguments.set(js_elements_get_int(reaction.get(), 2));
        Item args[3] = {};
        int argc = (int)js_array_length(arguments.get());
        for (int arg = 0; arg < argc; arg++) args[arg] = js_elements_get_int(arguments.get(), arg);
        custom_element_call(callback.get(), receiver.get(), args, argc);
    }
    return make_js_undefined();
}

static void custom_element_enqueue(Item element, Item definition,
        const char* name, Item* args = nullptr, int argc = 0, bool immediate = false) {
    RootFrame roots(6);
    Rooted<Item> owner(roots, element), record(roots, definition);
    Rooted<Item> callback(roots, js_get_key_cstr(record.get(), name));
    Rooted<Item> arguments(roots, ItemNull), reaction(roots, ItemNull), task(roots, ItemNull);
    if (!js_is_callable(callback.get())) return;
    if (immediate) {
        // attribute setters are CEReactions boundaries; deferring their callbacks
        // loses the caller's reentrancy guard and can restart a completed load.
        custom_element_call(callback.get(), owner.get(), args, argc);
        return;
    }
    arguments.set(js_array_new(0));
    for (int index = 0; index < argc; index++) js_array_push(arguments.get(), args[index]);
    reaction.set(js_array_new(0));
    js_array_push(reaction.get(), callback.get());
    js_array_push(reaction.get(), owner.get());
    js_array_push(reaction.get(), arguments.get());
    Item& queue = js_runtime_state.dom.custom_element_reactions;
    bool schedule = get_type_id(queue) != LMD_TYPE_ARRAY;
    if (schedule) queue = js_array_new(0);
    js_array_push(queue, reaction.get());
    if (schedule) {
        task.set(js_new_native_function(custom_element_flush_reactions));
        // backup reactions retain receivers/arguments until the microtask checkpoint.
        js_microtask_enqueue(task.get());
    }
}

extern "C" void dom_realm_custom_element_attribute(Item element, const char* name,
        StrView old_value, StrView value) {
    if (!dom_realm_active() || !name) return;
    RootFrame roots(7);
    Rooted<Item> owner(roots, element), state(roots, custom_element_state(element, false));
    if (get_type_id(state.get()) != LMD_TYPE_MAP ||
            js_get_key_cstr(state.get(), "custom").item != ITEM_TRUE) return;
    Rooted<Item> definition(roots, js_get_key_cstr(state.get(), "definition"));
    Rooted<Item> observed(roots, js_get_key_cstr(definition.get(), "observedAttributes"));
    Rooted<Item> key(roots, js_name_item(name));
    Rooted<Item> old(roots, old_value.str
        ? Item{.item = s2it(heap_strcpy(old_value.str, old_value.length))} : ItemNull);
    Rooted<Item> current(roots, value.str
        ? Item{.item = s2it(heap_strcpy(value.str, value.length))} : ItemNull);
    for (int64_t index = 0; index < js_array_length(observed.get()); index++) {
        if (js_strict_equal(js_elements_get_int(observed.get(), index), key.get()).item != ITEM_TRUE) continue;
        Item args[] = {key.get(), old.get(), current.get()};
        custom_element_enqueue(owner.get(), definition.get(), "attributeChangedCallback", args, 3, true);
        return;
    }
}

extern "C" Item dom_realm_custom_element_upgrade(Item element) {
    if (!dom_realm_active()) return element;
    RootFrame roots(7);
    Rooted<Item> owner(roots, element), definition(roots, custom_element_definition(element));
    if (get_type_id(definition.get()) != LMD_TYPE_MAP) return owner.get();
    Rooted<Item> state(roots, custom_element_state(owner.get(), false));
    if (get_type_id(state.get()) == LMD_TYPE_MAP) return owner.get();
    state.set(custom_element_state(owner.get(), true));
    Rooted<Item> constructor(roots, js_get_key_cstr(definition.get(), "constructor"));
    Rooted<Item> previous(roots, js_runtime_state.dom.custom_element_construction);
    Rooted<Item> frame(roots, js_array_new(0)), result(roots, ItemNull);
    js_array_push(frame.get(), previous.get());
    js_array_push(frame.get(), constructor.get());
    js_array_push(frame.get(), owner.get());
    js_runtime_state.dom.custom_element_construction = frame.get();
    result.set(js_construct_value(constructor.get(), nullptr, 0, constructor.get(), nullptr, false));
    js_runtime_state.dom.custom_element_construction = previous.get();
    if (item_is_error(result.get())) return result.get();
    if (result.get().item != owner.get().item)
        return js_throw_type_error("Custom element constructor returned a different object");
    js_set_key_cstr(state.get(), "custom", (Item){.item = ITEM_TRUE});
    DomElement* node = (DomElement*)dom_unwrap_element(owner.get());
    DomAttributeIterator iterator = dom_element_attribute_iterator(node);
    DomAttributeView attribute;
    while (dom_element_next_attribute(&iterator, &attribute)) {
        dom_realm_custom_element_attribute(owner.get(), attribute.local_name, {},
            {attribute.value ? attribute.value : "", attribute.value_length});
    }
    return owner.get();
}

static void custom_element_report_constructor_error(Item error) {
    char message[256];
    js_error_lane_format(error, message, sizeof(message));
    log_error("custom-element upgrade: constructor failed: %s", message);
}

extern "C" void dom_realm_custom_element_connection(Item element, bool connected) {
    if (!dom_realm_active()) return;
    RootFrame roots(3);
    Rooted<Item> owner(roots, connected ? dom_realm_custom_element_upgrade(element) : element);
    if (item_is_error(owner.get())) {
        custom_element_report_constructor_error(owner.get());
        return;
    }
    Rooted<Item> state(roots, custom_element_state(owner.get(), false));
    if (get_type_id(state.get()) != LMD_TYPE_MAP ||
            js_get_key_cstr(state.get(), "custom").item != ITEM_TRUE) return;
    Item value = {.item = connected ? ITEM_TRUE : ITEM_FALSE};
    if (js_get_key_cstr(state.get(), "connected").item == value.item) return;
    js_set_key_cstr(state.get(), "connected", value);
    Rooted<Item> definition(roots, js_get_key_cstr(state.get(), "definition"));
    custom_element_enqueue(owner.get(), definition.get(),
        connected ? "connectedCallback" : "disconnectedCallback");
}

static Item _custom_elements_define(Item /*callee*/, Item registry, Item* args,
        int argc, uint64_t* /*result_home*/) {
    if (!_custom_elements_is_registry(registry)) {
        return js_throw_type_error("CustomElementRegistry.define called on incompatible receiver");
    }
    RootFrame roots(7);
    Rooted<Item> name_root(roots, argc > 0 && args ? js_to_string(args[0]) :
        make_js_undefined());
    Rooted<Item> constructor_root(roots, argc > 1 && args ? args[1] :
        make_js_undefined());
    Rooted<Item> record_root(roots, ItemNull);
    Rooted<Item> waiters_root(roots, ItemNull);
    Rooted<Item> promise_root(roots, ItemNull);
    Rooted<Item> stored_root(roots, ItemNull);
    Rooted<Item> prototype(roots, ItemNull);
    if (item_is_error(name_root.get())) return name_root.get();
    if (!_custom_element_name_is_valid(name_root.get())) {
        return _custom_elements_dom_exception("SyntaxError", "Invalid custom element name");
    }
    if (!js_has_construct_capability(constructor_root.get())) {
        return js_throw_type_error("Custom element constructor is not a constructor");
    }
    if (argc > 2 && args && get_type_id(args[2]) != LMD_TYPE_UNDEFINED &&
            get_type_id(args[2]) != LMD_TYPE_NULL) {
        Item extends_value = js_get_key_cstr(args[2], "extends");
        if (item_is_error(extends_value)) return extends_value;
        if (get_type_id(extends_value) != LMD_TYPE_UNDEFINED) {
            return _custom_elements_dom_exception("NotSupportedError",
                "Customized built-in elements are not supported");
        }
    }
    record_root.set(_custom_elements_record(registry, name_root.get(), true));
    if (item_is_error(record_root.get())) return record_root.get();
    stored_root.set(js_get_key_default(record_root.get(), js_name_item("constructor")));
    if (get_type_id(stored_root.get()) != LMD_TYPE_UNDEFINED) {
        return _custom_elements_dom_exception("NotSupportedError",
            "Custom element name is already defined");
    }
    stored_root.set(_custom_element_class_name(constructor_root.get()));
    if (item_is_error(stored_root.get())) return stored_root.get();
    if (get_type_id(stored_root.get()) == LMD_TYPE_STRING) {
        return _custom_elements_dom_exception("NotSupportedError",
            "Custom element constructor is already registered");
    }
    prototype.set(js_get_key_cstr(constructor_root.get(), "prototype"));
    if (!js_is_object_value(prototype.get())) return js_throw_type_error("Custom element prototype is not an object");
    static const char* callbacks[] = {"connectedCallback", "disconnectedCallback", "attributeChangedCallback"};
    for (const char* callback : callbacks) {
        stored_root.set(js_get_key_cstr(prototype.get(), callback));
        if (item_is_error(stored_root.get())) return stored_root.get();
        if (get_type_id(stored_root.get()) != LMD_TYPE_UNDEFINED && !js_is_callable(stored_root.get()))
            return js_throw_type_error("Custom element lifecycle callback is not callable");
        js_set_key_cstr(record_root.get(), callback, stored_root.get());
    }
    stored_root.set(js_get_key_cstr(constructor_root.get(), "observedAttributes"));
    if (item_is_error(stored_root.get())) return stored_root.get();
    if (get_type_id(stored_root.get()) == LMD_TYPE_UNDEFINED) stored_root.set(js_array_new(0));
    else stored_root.set(js_iterable_to_array(stored_root.get()));
    if (item_is_error(stored_root.get())) return stored_root.get();
    js_set_key_cstr(record_root.get(), "observedAttributes", stored_root.get());
    // HTMLElement's native super() reads this private association by ABI.
    stored_root.set(_custom_element_class_name(constructor_root.get(), name_root.get()));
    if (item_is_error(stored_root.get())) return stored_root.get();
    js_set_key_default(record_root.get(), js_name_item("constructor"),
        constructor_root.get());
    dom_custom_elements_registry_changed();
    waiters_root.set(js_get_key_default(record_root.get(), js_name_item("waiters")));
    if (get_type_id(waiters_root.get()) == LMD_TYPE_ARRAY) {
        int64_t count = js_array_length(waiters_root.get());
        for (int64_t index = 0; index < count; index++) {
            promise_root.set(js_elements_get_int(waiters_root.get(), index));
            js_promise_fulfill_existing(promise_root.get(), constructor_root.get());
        }
        js_set_key_default(record_root.get(), js_name_item("waiters"), js_array_new(0));
    }
    return make_js_undefined();
}

static Item _custom_elements_get(Item /*callee*/, Item registry, Item* args,
        int argc, uint64_t* /*result_home*/) {
    if (!_custom_elements_is_registry(registry)) {
        return js_throw_type_error("CustomElementRegistry.get called on incompatible receiver");
    }
    RootFrame roots(2);
    Rooted<Item> name_root(roots, argc > 0 && args ? js_to_string(args[0]) :
        make_js_undefined());
    Rooted<Item> record_root(roots, ItemNull);
    if (item_is_error(name_root.get()) || !_custom_element_name_is_valid(name_root.get())) {
        return item_is_error(name_root.get()) ? name_root.get() : make_js_undefined();
    }
    record_root.set(_custom_elements_record(registry, name_root.get(), false));
    if (item_is_error(record_root.get()) || get_type_id(record_root.get()) == LMD_TYPE_UNDEFINED) {
        return record_root.get();
    }
    return js_get_key_default(record_root.get(), js_name_item("constructor"));
}

static Item _custom_elements_when_defined(Item /*callee*/, Item registry, Item* args,
        int argc, uint64_t* /*result_home*/) {
    if (!_custom_elements_is_registry(registry)) {
        return js_throw_type_error("CustomElementRegistry.whenDefined called on incompatible receiver");
    }
    RootFrame roots(5);
    Rooted<Item> name_root(roots, argc > 0 && args ? js_to_string(args[0]) :
        make_js_undefined());
    Rooted<Item> record_root(roots, ItemNull);
    Rooted<Item> constructor_root(roots, ItemNull);
    Rooted<Item> waiters_root(roots, ItemNull);
    Rooted<Item> promise_root(roots, ItemNull);
    if (item_is_error(name_root.get())) return name_root.get();
    if (!_custom_element_name_is_valid(name_root.get())) {
        return _custom_elements_dom_exception("SyntaxError", "Invalid custom element name");
    }
    record_root.set(_custom_elements_record(registry, name_root.get(), true));
    if (item_is_error(record_root.get())) return record_root.get();
    constructor_root.set(js_get_key_default(record_root.get(), js_name_item("constructor")));
    if (get_type_id(constructor_root.get()) != LMD_TYPE_UNDEFINED) {
        return js_promise_resolve(constructor_root.get());
    }
    promise_root.set(js_promise_create_pending());
    if (item_is_error(promise_root.get())) return promise_root.get();
    waiters_root.set(js_get_key_default(record_root.get(), js_name_item("waiters")));
    if (get_type_id(waiters_root.get()) != LMD_TYPE_ARRAY) return ItemError;
    js_array_push(waiters_root.get(), promise_root.get());
    return promise_root.get();
}

static Item _custom_elements_upgrade(Item /*callee*/, Item registry, Item* args,
        int argc, uint64_t* /*result_home*/) {
    Item current = js_get_key_default(js_get_global_this(), js_name_item("customElements"));
    if (registry.item != current.item || !_custom_elements_is_registry(registry))
        return js_throw_type_error("CustomElementRegistry.upgrade called on incompatible receiver");
    JS_ROOTS(roots, candidates, dom_custom_element_upgrade_candidates(argc && args ? args[0] : ItemNull),
        candidate, ItemNull, result, ItemNull);
    JS_RETURN_IF_ERROR(candidates.get());
    for (int64_t index = 0; index < js_array_length(candidates.get()); index++) {
        candidate.set(js_elements_get_int(candidates.get(), index));
        if (dom_is_connected(dom_unwrap_element(candidate.get()))) {
            dom_realm_custom_element_connection(candidate.get(), true);
        } else {
            result.set(dom_realm_custom_element_upgrade(candidate.get()));
            if (item_is_error(result.get())) custom_element_report_constructor_error(result.get());
        }
    }
    return make_js_undefined();
}

extern "C" void dom_install_custom_elements_global(void) {
    RootFrame roots(8);
    Rooted<Item> global_root(roots, js_get_global_this());
    js_dom_install_interface(global_root.get(), "CustomElementRegistry");
    Rooted<Item> ctor_root(roots, js_get_key_default(global_root.get(),
        js_name_item("CustomElementRegistry")));
    Rooted<Item> proto_root(roots, js_get_key_cstr(ctor_root.get(), "prototype"));
    Rooted<Item> registry_root(roots, js_get_key_default(global_root.get(),
        js_name_item("customElements")));
    Rooted<Item> define_root(roots, js_new_native_payload_function(
        _custom_elements_define, 0, 2));
    Rooted<Item> get_root(roots, js_new_native_payload_function(
        _custom_elements_get, 0, 1));
    Rooted<Item> when_defined_root(roots, js_new_native_payload_function(
        _custom_elements_when_defined, 0, 1));
    Rooted<Item> upgrade_root(roots, js_new_native_payload_function(_custom_elements_upgrade, 0, 1));
    js_set_key_cstr(proto_root.get(), "define", define_root.get());
    js_set_key_cstr(proto_root.get(), "get", get_root.get());
    js_set_key_cstr(proto_root.get(), "whenDefined", when_defined_root.get());
    js_set_function_name(upgrade_root.get(), js_name_item("upgrade"));
    js_set_key_cstr(proto_root.get(), "upgrade", upgrade_root.get());
    js_mark_non_enumerable(proto_root.get(), js_name_item("define"));
    js_mark_non_enumerable(proto_root.get(), js_name_item("get"));
    js_mark_non_enumerable(proto_root.get(), js_name_item("whenDefined"));
    js_mark_non_enumerable(proto_root.get(), js_name_item("upgrade"));
    if (get_type_id(registry_root.get()) != LMD_TYPE_MAP) {
        registry_root.set(js_map_collection_new());
        // The Map payload is a realm-private registry table; its public
        // prototype remains the WebIDL CustomElementRegistry interface.
        js_set_prototype(registry_root.get(), proto_root.get());
        js_set_key_default(global_root.get(), js_name_item("customElements"),
            registry_root.get());
        js_mark_non_enumerable(global_root.get(), js_name_item("customElements"));
    }
}

JS_FORWARD_STATIC_VOID( _install_xpath_evaluator, (Item global), dom_install_value_constructor, (global, "XPathEvaluator", dom_xpath_evaluator_ctor, false))

static void _install_node_iface(Item global) {
    RootFrame roots(3);
    Rooted<Item> global_root(roots, global);
    Rooted<Item> ctor_root(roots,
        js_new_distinct_native_constructor(_coll_illegal_constructor));
    Rooted<Item> proto_root(roots, js_new_object());
    js_set_function_name(ctor_root.get(), js_name_item("Node"));
    _set_iface_to_string_tag(proto_root.get(), "Node");
    js_set_key_cstr(proto_root.get(), "constructor", ctor_root.get());
    js_initialize_native_constructor_prototype(ctor_root.get(),
        proto_root.get());
    static const struct { const char* name; int value; } node_constants[] = {
        {"ELEMENT_NODE", 1}, {"ATTRIBUTE_NODE", 2}, {"TEXT_NODE", 3},
        {"CDATA_SECTION_NODE", 4}, {"ENTITY_REFERENCE_NODE", 5},
        {"ENTITY_NODE", 6}, {"PROCESSING_INSTRUCTION_NODE", 7},
        {"COMMENT_NODE", 8}, {"DOCUMENT_NODE", 9},
        {"DOCUMENT_TYPE_NODE", 10}, {"DOCUMENT_FRAGMENT_NODE", 11},
        {"NOTATION_NODE", 12},
        {"DOCUMENT_POSITION_DISCONNECTED", 1}, {"DOCUMENT_POSITION_PRECEDING", 2},
        {"DOCUMENT_POSITION_FOLLOWING", 4}, {"DOCUMENT_POSITION_CONTAINS", 8},
        {"DOCUMENT_POSITION_CONTAINED_BY", 16}, {"DOCUMENT_POSITION_IMPLEMENTATION_SPECIFIC", 32},
    };
    for (size_t i = 0; i < sizeof(node_constants) / sizeof(node_constants[0]); i++) {
        _define_iface_int_constant(ctor_root.get(), node_constants[i].name,
            node_constants[i].value);
        _define_iface_int_constant(proto_root.get(), node_constants[i].name,
            node_constants[i].value);
    }
    js_set_key_cstr(global_root.get(), "Node", ctor_root.get());
}

static bool _node_receiver(Item receiver) {
    return get_type_id(dom_core_node_type(receiver)) == LMD_TYPE_INT;
}

static bool _element_receiver(Item receiver) {
    return dom_is_element(receiver);
}

static bool _input_receiver(Item receiver) {
    return virtual_host_data(receiver) && virtual_host_type(receiver) ==
        jube_iface_type_by_name("input_element", 13);
}

static bool _textarea_receiver(Item receiver) {
    return virtual_host_data(receiver) && virtual_host_type(receiver) ==
        jube_iface_type_by_name("textarea_element", 16);
}

static bool _element_namespace_receiver(Item receiver, const char* expected) {
    void* element = _element_receiver(receiver) ? dom_unwrap_element(receiver) : nullptr;
    const char* uri = element ? dom_element_namespace_uri(element) : nullptr;
    return uri && strcmp(uri, expected) == 0;
}

static bool _html_element_receiver(Item receiver) {
    return _element_namespace_receiver(receiver, "http://www.w3.org/1999/xhtml");
}

static bool _svg_element_receiver(Item receiver) {
    return _element_namespace_receiver(receiver, "http://www.w3.org/2000/svg");
}

static bool _attribute_receiver(Item receiver) {
    Item kind = dom_core_node_type(receiver);
    return get_type_id(kind) == LMD_TYPE_INT && it2i(kind) == 2;
}

static bool _fragment_receiver(Item receiver) {
    Item kind = dom_core_node_type(receiver);
    return get_type_id(kind) == LMD_TYPE_INT && it2i(kind) == 11;
}

static bool _child_node_receiver(Item receiver) {
    Item kind = dom_core_node_type(receiver);
    if (get_type_id(kind) != LMD_TYPE_INT) return false;
    int type = it2i(kind);
    return type == 1 || type == 3 || type == 4 || type == 7 || type == 8 || type == 10;
}

static bool _document_receiver(Item receiver) {
    Item kind = dom_core_node_type(receiver);
    return get_type_id(kind) == LMD_TYPE_INT && it2i(kind) == 9;
}

static bool _window_receiver(Item receiver) {
    // WebIDL global attributes use their realm's global for null/undefined this.
    TypeId type = get_type_id(receiver);
    return type == LMD_TYPE_NULL || type == LMD_TYPE_UNDEFINED ||
        receiver.item == js_get_global_this().item;
}

static Item _window_closed_getter(Item /*callee*/, Item receiver, Item* /*args*/,
        int /*argc*/, uint64_t* /*result_home*/) {
    if (!_window_receiver(receiver))
        return js_throw_type_error("Illegal Window.closed receiver");
    return (Item){.item = b2it(jube_internal_host_api()->dom_catalog->window_is_closed(
        dom_get_ui_context()))};
}

static Item _window_self_getter(Item /*callee*/, Item receiver, Item* /*args*/,
        int /*argc*/, uint64_t* /*result_home*/) {
    Item global = js_get_global_this();
    if (!_window_receiver(receiver))
        return js_throw_type_error("Illegal Window.window receiver");
    return global;
}

static Item _window_document_getter(Item, Item receiver, Item*, int, uint64_t*) {
    if (!_window_receiver(receiver))
        return js_throw_type_error("Illegal Window.document receiver");
    return js_get_document_object_value();
}

static Item _window_top_getter(Item, Item receiver, Item*, int, uint64_t*) {
    if (!_window_receiver(receiver)) return js_throw_type_error("Illegal Window.top receiver");
    return dom_window_top();
}

static Item _window_location_getter(Item, Item receiver, Item*, int, uint64_t*) {
    if (!_window_receiver(receiver))
        return js_throw_type_error("Illegal Window.location receiver");
    return dom_location_for_document(js_get_document_object_value());
}

static Item _window_location_setter(Item, Item receiver, Item* args, int argc, uint64_t*) {
    if (!_window_receiver(receiver))
        return js_throw_type_error("Illegal Window.location receiver");
    JS_ROOTS(roots, value, argc ? args[0] : make_js_undefined(),
        location, dom_location_for_document(js_get_document_object_value()));
    JS_RETURN_IF_ERROR(location.get());
    // the PutForwards setter writes href without replacing the Window's Location object.
    return js_set_key_cstr(location.get(), "href", value.get());
}

extern "C" void dom_install_window_location_global(Item global) {
    JS_ROOTS(roots, target, global,
        getter, js_new_native_payload_function(_window_location_getter, 0, 0),
        setter, js_new_native_payload_function(_window_location_setter, 0, 1));
    js_set_function_name(getter.get(), js_name_item("get location"));
    js_set_function_name(setter.get(), js_name_item("set location"));
    js_install_native_accessor(target.get(), js_name_item("location"),
        getter.get(), setter.get(), JSPD_NON_CONFIGURABLE);
}

static void* _media_receiver(Item receiver) {
    void* element = _element_receiver(receiver) ? dom_unwrap_element(receiver) : nullptr;
    const char* name = element ? dom_html_interface_name(element) : nullptr;
    return name && _html_element_receiver(receiver) &&
        (!strcmp(name, "HTMLVideoElement") || !strcmp(name, "HTMLAudioElement")) ? element : nullptr;
}

static Item _media_can_play_type(Item, Item receiver, Item* args, int argc, uint64_t*) {
    if (!_media_receiver(receiver)) return js_throw_type_error("Illegal HTMLMediaElement receiver");
    if (!argc) return js_throw_type_error("canPlayType requires a MIME type");
    RootFrame roots(1);
    Rooted<Item> type(roots, js_to_string(args[0]));
    JS_RETURN_IF_ERROR(type.get());
    String* text = it2s(type.get());
    return make_string_item(dom_platform_can_play_type(text->chars, text->len));
}

static Item _platform_exception(const char* name, const char* message) {
    RootFrame roots(2);
    Rooted<Item> text(roots, js_name_item(message)), kind(roots, js_name_item(name));
    return js_domexception_new(text.get(), kind.get());
}

static void* _image_receiver(Item receiver) {
    void* element = _html_element_receiver(receiver) ? dom_unwrap_element(receiver) : nullptr;
    const char* name = element ? dom_html_interface_name(element) : nullptr;
    return name && !strcmp(name, "HTMLImageElement") ? element : nullptr;
}

static Item _image_decode_tick(Item, Item, Item*, int, uint64_t*);
static const char* const image_decode_events[] = {"load", "error"};

static Item _image_decode_enqueue(Item request, bool microtask) {
    RootFrame roots(3);
    Rooted<Item> record(roots, request);
    Rooted<Item> task(roots, js_elements_get_int(record.get(), 3)), timer(roots, ItemNull);
    if (!js_is_callable(task.get())) {
        task.set(js_new_native_payload_function(_image_decode_tick, 0, 1));
        Item arguments[] = {record.get()};
        task.set(js_bind_function(task.get(), ItemNull, arguments, 1));
        JS_RETURN_IF_ERROR(js_elements_set_int(record.get(), 3, task.get()));
    }
    if (microtask) { js_microtask_enqueue(task.get()); return ItemNull; }
    if (js_elements_get_int(record.get(), 6).item != ITEM_TRUE) {
        for (const char* type : image_decode_events)
            JS_RETURN_IF_ERROR(dom_add_event_listener(js_elements_get_int(record.get(), 0),
                js_name_item(type), task.get(), ItemNull));
        JS_RETURN_IF_ERROR(js_elements_set_int(record.get(), 6, (Item){.item = ITEM_TRUE}));
    }
    // pending transfers are polled like media requests; this never marks an undecoded image ready.
    timer.set(js_setTimeout(task.get(), (Item){.item = i2it(10)}));
    JS_RETURN_IF_ERROR(timer.get());
    return js_elements_set_int(record.get(), 5, timer.get());
}

static Item _image_decode_tick(Item, Item, Item* args, int argc, uint64_t*) {
    if (!argc) return ItemNull;
    RootFrame roots(4);
    Rooted<Item> request(roots, args[0]);
    Rooted<Item> owner(roots, js_elements_get_int(request.get(), 0));
    Rooted<Item> promise(roots, js_elements_get_int(request.get(), 1));
    Rooted<Item> error(roots, ItemNull);
    if (js_elements_get_int(request.get(), 4).item == ITEM_TRUE) return ItemNull;
    js_clearTimeout(js_elements_get_int(request.get(), 5));
    JS_RETURN_IF_ERROR(js_elements_set_int(request.get(), 5, ItemNull));
    void* element = _image_receiver(owner.get());
    DomImageRequestInfo info = dom_engine_image_request_info((DomElement*)element);
    Item generation = js_elements_get_int(request.get(), 2);
    bool changed = get_type_id(generation) != LMD_TYPE_NULL &&
        it2d(generation) != (double)info.generation;
    bool ready = info.available && !changed &&
        dom_engine_image_decode_request((DomElement*)element, info.generation);
    bool failed = !element || changed || (!info.pending && !ready);
    if (failed || ready) {
        // completion releases both native event and timer ownership before promise reactions run.
        JS_RETURN_IF_ERROR(js_elements_set_int(request.get(), 4, (Item){.item = ITEM_TRUE}));
        if (js_elements_get_int(request.get(), 6).item == ITEM_TRUE)
            for (const char* type : image_decode_events)
                dom_remove_event_listener(owner.get(), js_name_item(type),
                    js_elements_get_int(request.get(), 3), ItemNull);
        JS_RETURN_IF_ERROR(js_elements_set_int(request.get(), 3, ItemNull));
    }
    if (failed) {
        error.set(_platform_exception("EncodingError", "The image could not be decoded"));
        JS_RETURN_IF_ERROR(error.get());
        js_promise_reject_existing(promise.get(), error.get());
    } else if (ready) {
        js_promise_fulfill_existing(promise.get(), make_js_undefined());
    } else {
        // capture the selected request after the initial microtask, before awaiting its decoder.
        JS_RETURN_IF_ERROR(js_elements_set_int(request.get(), 2, js_make_number((double)info.generation)));
        JS_RETURN_IF_ERROR(_image_decode_enqueue(request.get(), false));
    }
    return ItemNull;
}

static Item _image_decode(Item, Item receiver, Item*, int, uint64_t*) {
    if (!_image_receiver(receiver))
        return js_promise_from_completion(js_throw_type_error("Illegal HTMLImageElement receiver"));
    RootFrame roots(3);
    Rooted<Item> owner(roots, receiver), promise(roots, js_promise_create_pending());
    Rooted<Item> request(roots, js_array_new(0));
    if (!js_promise_is(promise.get())) return ItemError;
    js_set_prototype(request.get(), ItemNull);
    js_array_push(request.get(), owner.get());
    js_array_push(request.get(), promise.get());
    for (int i = 2; i < 7; i++) js_array_push(request.get(), ItemNull);
    // image data updates and decode() both begin at a microtask checkpoint.
    JS_RETURN_IF_ERROR(_image_decode_enqueue(request.get(), true));
    return promise.get();
}

static Item _image_property(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    RootFrame roots(2);
    Rooted<Item> owner(roots, receiver), value(roots, argc ? args[0] : make_js_undefined());
    auto* element = (DomElement*)_image_receiver(owner.get());
    if (!element) return js_throw_type_error("Illegal HTMLImageElement receiver");
    uintptr_t field = js_fn_native((JsFunction*)callee.function)->target.bits;
    if (field == 1) {
        return dom_core_set_attribute(owner.get(), js_name_item("loading"), value.get());
    }
    if (field == 0) {
        const char* value = element->get_attribute("loading");
        return js_name_item(value && !str_icmp_cstr(value, "lazy") ? "lazy" : "eager");
    }
    DomImageRequestInfo info = dom_engine_image_request_info(element);
    return field == 2 ? js_name_item(info.source ? info.source : "")
        : (Item){.item = b2it(!info.pending)};
}

static void _install_image_interface(Item global) {
    RootFrame roots(4);
    Rooted<Item> prototype(roots, _iface_proto(global, "HTMLImageElement"));
    Rooted<Item> getter(roots, ItemNull), setter(roots, ItemNull);
    Rooted<Item> method(roots, js_new_native_payload_function(_image_decode, 0, 0));
    js_set_function_name(method.get(), js_name_item("decode"));
    js_set_key_cstr(prototype.get(), "decode", method.get());
    const char* names[] = {"loading", "currentSrc", "complete"};
    for (uint64_t i = 0; i < 3; i++) {
        uint64_t field = i == 0 ? 0 : i + 1;
        getter.set(js_new_native_payload_function(_image_property, field, 0));
        setter.set(i == 0 ? js_new_native_payload_function(_image_property, 1, 1) : ItemNull);
        js_set_function_name(getter.get(), js_name_item(names[i]));
        js_install_native_accessor(prototype.get(), js_name_item(names[i]),
            getter.get(), setter.get(), 0);
    }
}

static Item _media_timer_tick(void) {
    js_runtime_state.dom.media_poll_timer = ItemNull;
    return js_dom_media_poll_pending();
}

extern "C" Item js_dom_media_poll_pending(void) {
    if (!js_active_runtime_state || js_runtime_state.dom.media_poll_running ||
            get_type_id(js_runtime_state.dom.media_play_requests) != LMD_TYPE_ARRAY) return ItemNull;
    struct PollScope {
        bool& running;
        PollScope(bool& value) : running(value) { running = true; }
        ~PollScope() { running = false; }
    } scope(js_runtime_state.dom.media_poll_running);
    RootFrame roots(5);
    Rooted<Item> request(roots, ItemNull), owner(roots, ItemNull), promise(roots, ItemNull);
    Rooted<Item> info(roots, ItemNull), error(roots, ItemNull);
    bool waiting = false;
    for (int64_t i = 0; i < js_array_length(js_runtime_state.dom.media_play_requests); i++) {
        request.set(js_elements_get_int(js_runtime_state.dom.media_play_requests, i));
        if (get_type_id(request.get()) != LMD_TYPE_ARRAY) continue;
        owner.set(js_elements_get_int(request.get(), 0));
        promise.set(js_elements_get_int(request.get(), 1));
        info.set(dom_engine_media_info(owner.get()));
        JS_RETURN_IF_ERROR(info.get());
        const char* failure = nullptr;
        bool played = false;
        if (!js_is_object_value(info.get())) failure = "AbortError";
        else {
            Item generation = js_get_key_cstr(info.get(), "generation");
            int64_t expected = it2i(js_elements_get_int(request.get(), 2));
            int64_t code = it2i(js_get_key_cstr(info.get(), "play_error"));
            if (it2i(generation) != expected) failure = "AbortError";
            else if (code) failure = code == 1 ? "NotAllowedError" : "NotSupportedError";
            else if (js_string_equals(js_get_key_cstr(info.get(), "state"), "playing")) {
                // AVPlayer can report Playing before its media clock starts under load.
                // Resolve a sourced play request only after playback has advanced.
                if (!js_is_truthy(js_get_key_cstr(info.get(), "has_source")) ||
                        js_is_truthy(js_get_key_cstr(info.get(), "current_time"))) played = true;
                else waiting = true;
            }
            else if (js_is_truthy(js_get_key_cstr(info.get(), "paused"))) failure = "AbortError";
            else if (js_is_truthy(js_get_key_cstr(info.get(), "has_source"))) {
                if (!js_is_truthy(js_get_key_cstr(info.get(), "supported_source"))) failure = "NotSupportedError";
                else waiting = true;
            }
        }
        if (!failure && !played) continue;
        // release the registry edge before reactions run; the exact local roots own settlement.
        JS_RETURN_IF_ERROR(js_elements_set_int(js_runtime_state.dom.media_play_requests, i, ItemNull));
        if (played) js_promise_fulfill_existing(promise.get(), make_js_undefined());
        else {
            error.set(_platform_exception(failure, !strcmp(failure, "AbortError") ?
                "The play() request was interrupted" : !strcmp(failure, "NotAllowedError") ?
                "Playback requires document activation" : "The media source could not be played"));
            JS_RETURN_IF_ERROR(error.get());
            js_promise_reject_existing(promise.get(), error.get());
        }
    }
    if (waiting && (!js_runtime_state.dom.media_poll_timer.item || js_runtime_state.dom.media_poll_timer.item == ITEM_NULL)) {
        if (get_type_id(js_runtime_state.dom.media_poll_function) != LMD_TYPE_FUNC)
            js_runtime_state.dom.media_poll_function = js_new_native_function(_media_timer_tick);
        // this polls actual decoder/network readiness; source-less requests wait for a later task.
        js_runtime_state.dom.media_poll_timer = js_setTimeout(js_runtime_state.dom.media_poll_function,
            (Item){.item = i2it(10)});
        JS_RETURN_IF_ERROR(js_runtime_state.dom.media_poll_timer);
    }
    return ItemNull;
}

static Item _media_play(Item, Item receiver, Item*, int, uint64_t*) {
    if (!_media_receiver(receiver))
        return js_promise_from_completion(js_throw_type_error("Illegal HTMLMediaElement receiver"));
    RootFrame roots(5);
    Rooted<Item> owner(roots, receiver), promise(roots, js_promise_create_pending());
    if (!js_promise_is(promise.get())) return ItemError;
    Rooted<Item> info(roots, dom_engine_media_command(owner.get(), js_name_item("play"), ItemNull));
    if (item_is_error(info.get())) return js_promise_from_completion(info.get());
    info.set(dom_engine_media_info(owner.get()));
    if (item_is_error(info.get())) return js_promise_from_completion(info.get());
    if (!js_is_object_value(info.get())) return js_promise_from_completion(
        js_throw_value(_platform_exception("NotSupportedError", "Media backend is unavailable")));
    Rooted<Item> request(roots, js_array_new(0)), generation(roots, js_get_key_cstr(info.get(), "generation"));
    js_set_prototype(request.get(), ItemNull);
    js_array_push(request.get(), owner.get()); js_array_push(request.get(), promise.get());
    js_array_push(request.get(), generation.get());
    if (!js_root_vector_ensure_registered(&js_runtime_state.dom)) return ItemError;
    if (get_type_id(js_runtime_state.dom.media_play_requests) != LMD_TYPE_ARRAY) {
        js_runtime_state.dom.media_play_requests = js_array_new(0);
        js_set_prototype(js_runtime_state.dom.media_play_requests, ItemNull);
    }
    int64_t reusable = -1;
    for (int64_t i = 0; i < js_array_length(js_runtime_state.dom.media_play_requests); i++)
        if (js_elements_get_int(js_runtime_state.dom.media_play_requests, i).item == ITEM_NULL) { reusable = i; break; }
    if (reusable >= 0) JS_RETURN_IF_ERROR(js_elements_set_int(js_runtime_state.dom.media_play_requests, reusable, request.get()));
    else JS_RETURN_IF_ERROR(js_array_push(js_runtime_state.dom.media_play_requests, request.get()));
    JS_RETURN_IF_ERROR(js_dom_media_poll_pending());
    return promise.get();
}

static Item _media_control(Item callee, Item receiver, Item*, int, uint64_t*) {
    if (!_media_receiver(receiver)) return js_throw_type_error("Illegal HTMLMediaElement receiver");
    RootFrame roots(1);
    Rooted<Item> owner(roots, receiver);
    const char* action = js_fn_native((JsFunction*)callee.function)->target.bits ? "load" : "pause";
    JS_RETURN_IF_ERROR(dom_engine_media_command(owner.get(), js_name_item(action), ItemNull));
    JS_RETURN_IF_ERROR(js_dom_media_poll_pending());
    return make_js_undefined();
}

struct JsMediaField { const char* name; const char* key; const char* command; bool video; };
static const JsMediaField media_fields[] = {
    {"paused", "paused", nullptr, false}, {"muted", "muted", "muted", false},
    {"volume", "volume", "volume", false}, {"currentTime", "current_time", "seek", false},
    {"duration", "duration", nullptr, false}, {"readyState", "ready_state", nullptr, false},
    {"ended", "ended", nullptr, false}, {"videoWidth", "width", nullptr, true}, {"videoHeight", "height", nullptr, true}
};
static Item _media_field(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    uintptr_t bits = js_fn_native((JsFunction*)callee.function)->target.bits;
    const JsMediaField& field = media_fields[bits >> 1];
    void* element = _media_receiver(receiver);
    if (!element || (field.video && strcmp(dom_html_interface_name(element), "HTMLVideoElement")))
        return js_throw_type_error("Illegal HTMLMediaElement receiver");
    RootFrame roots(3);
    Rooted<Item> owner(roots, receiver), value(roots, argc ? args[0] : make_js_undefined()), info(roots, ItemNull);
    if (!(bits & 1)) {
        info.set(dom_engine_media_info(owner.get())); JS_RETURN_IF_ERROR(info.get());
        return js_get_key_cstr(info.get(), field.key);
    }
    if (!strcmp(field.command, "muted")) value.set((Item){.item = b2it(js_is_truthy(value.get()))});
    else {
        value.set(js_to_number(value.get())); JS_RETURN_IF_ERROR(value.get());
        double number = 0; item_try_to_double(value.get(), &number);
        if (!isfinite(number)) return js_throw_type_error("Media value must be finite");
        if (!strcmp(field.command, "volume") && (number < 0 || number > 1))
            return js_throw_value(_platform_exception("IndexSizeError", "Volume must be within [0, 1]"));
        if (!strcmp(field.command, "seek") && number < 0) value.set((Item){.item = i2it(0)});
    }
    info.set(dom_engine_media_command(owner.get(), js_name_item(field.command), value.get()));
    JS_RETURN_IF_ERROR(info.get());
    if (info.get().item == ITEM_FALSE && (!strcmp(field.command, "volume") || !strcmp(field.command, "muted")))
        return js_throw_value(_platform_exception("NotAllowedError", "Audible media requires document activation"));
    return make_js_undefined();
}

static void _install_media_interface(Item global) {
    RootFrame roots(5);
    Rooted<Item> prototype(roots, _iface_proto(global, "HTMLMediaElement"));
    Rooted<Item> video(roots, _iface_proto(global, "HTMLVideoElement"));
    Rooted<Item> method(roots, ItemNull), getter(roots, ItemNull), setter(roots, ItemNull);
    const struct { const char* name; JsNativeCallBody body; uint64_t data; int length; } methods[] = {
        {"canPlayType", _media_can_play_type, 0, 1}, {"play", _media_play, 0, 0},
        {"pause", _media_control, 0, 0}, {"load", _media_control, 1, 0}
    };
    for (const auto& spec : methods) {
        method.set(js_new_native_payload_function(spec.body, spec.data, spec.length));
        js_set_function_name(method.get(), js_name_item(spec.name));
        js_set_key_cstr(prototype.get(), spec.name, method.get());
    }
    for (size_t i = 0; i < sizeof(media_fields) / sizeof(*media_fields); i++) {
        getter.set(js_new_native_payload_function(_media_field, i << 1, 0));
        setter.set(media_fields[i].command ? js_new_native_payload_function(_media_field, (i << 1) | 1, 1) : ItemNull);
        js_set_function_name(getter.get(), js_name_item(media_fields[i].name));
        js_install_native_accessor(media_fields[i].video ? video.get() : prototype.get(),
            js_name_item(media_fields[i].name), getter.get(), setter.get(), 0);
    }
}

static Item _dialog_show(Item, Item receiver, Item*, int, uint64_t*) {
    return dom_core_show_dialog(receiver);
}

static Item _dialog_request_close(Item, Item receiver, Item* args, int argc, uint64_t*) {
    return dom_core_request_close_dialog(receiver, argc ? args[0] : make_js_undefined());
}

static void _install_dialog_interface(Item global) {
    RootFrame roots(2);
    Rooted<Item> prototype(roots, _iface_proto(global, "HTMLDialogElement"));
    Rooted<Item> method(roots, js_new_native_payload_function(_dialog_show, 0, 0));
    js_set_function_name(method.get(), js_name_item("show"));
    js_set_key_cstr(prototype.get(), "show", method.get());
    method.set(js_new_native_payload_function(_dialog_request_close, 0, 0));
    js_set_function_name(method.get(), js_name_item("requestClose"));
    js_set_key_cstr(prototype.get(), "requestClose", method.get());
}

static Item _shadow_property(Item callee, Item receiver, Item*, int, uint64_t*) {
    auto property = static_cast<DomShadowProperty>(js_fn_native((JsFunction*)callee.function)->target.bits);
    return dom_read_shadow_property(receiver, property);
}

static Item _slot_assigned_nodes(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    bool elements_only = js_fn_native((JsFunction*)callee.function)->target.bits != 0;
    return dom_slot_assigned_nodes(receiver, argc > 0 ? args[0] : ItemNull, elements_only);
}

static Item _slot_assign(Item, Item receiver, Item* args, int argc, uint64_t*) {
    return dom_slot_assign(receiver, args, argc);
}

static Item _set_html_unsafe(Item callee, Item receiver, Item* args, int count, uint64_t*) {
    bool shadow = js_fn_native((JsFunction*)callee.function)->target.bits != 0;
    if (count == 0) return dom_raise_type_error("setHTMLUnsafe requires markup");
    return dom_set_html_unsafe(receiver, args[0], count > 1 ? args[1] : ItemNull, shadow);
}

static Item _get_html(Item callee, Item receiver, Item* args, int count, uint64_t*) {
    bool shadow = js_fn_native((JsFunction*)callee.function)->target.bits != 0;
    return dom_get_html(receiver, count ? args[0] : ItemNull, shadow);
}

static Item _parse_html_unsafe(Item, Item, Item* args, int count, uint64_t*) {
    if (count == 0) return dom_raise_type_error("parseHTMLUnsafe requires markup");
    return dom_parse_html_unsafe(args[0], count > 1 ? args[1] : ItemNull);
}

static void _install_shadow_interfaces(Item global) {
    using Property = DomShadowProperty;
    static const struct { const char* interface_name; const char* name; Property property; } fields[] = {
        {"Element", "shadowRoot", Property::root},
        {"Element", "assignedSlot", Property::assigned_element_slot},
        {"Text", "assignedSlot", Property::assigned_text_slot},
        {"ShadowRoot", "host", Property::host},
        {"ShadowRoot", "mode", Property::mode},
        {"ShadowRoot", "delegatesFocus", Property::delegates_focus},
        {"ShadowRoot", "clonable", Property::clonable},
        {"ShadowRoot", "serializable", Property::serializable},
        {"ShadowRoot", "slotAssignment", Property::slot_assignment},
        {"ShadowRoot", "styleSheets", Property::style_sheets},
        {"ShadowRoot", "activeElement", Property::active_element}
    };
    RootFrame roots(3);
    Rooted<Item> realm(roots, global), prototype(roots, ItemNull), member(roots, ItemNull);
    for (const auto& field : fields) {
        prototype.set(_iface_proto(realm.get(), field.interface_name));
        member.set(js_new_native_payload_function(_shadow_property, static_cast<uint64_t>(field.property), 0));
        js_install_native_accessor(prototype.get(), js_name_item(field.name), member.get(), ItemNull, 0);
    }
    const char* unsafe_html_receivers[] = {"Element", "ShadowRoot"};
    for (size_t i = 0; i < sizeof(unsafe_html_receivers) / sizeof(*unsafe_html_receivers); i++) {
        prototype.set(_iface_proto(realm.get(), unsafe_html_receivers[i]));
        member.set(js_new_native_payload_function(_set_html_unsafe, i, 1));
        js_set_function_name(member.get(), js_name_item("setHTMLUnsafe"));
        js_set_key_cstr(prototype.get(), "setHTMLUnsafe", member.get());
        member.set(js_new_native_payload_function(_get_html, i, 0));
        js_set_function_name(member.get(), js_name_item("getHTML"));
        js_set_key_cstr(prototype.get(), "getHTML", member.get());
    }
    prototype.set(js_get_key_cstr(realm.get(), "Document"));
    member.set(js_new_native_payload_function(_parse_html_unsafe, 0, 1));
    js_set_function_name(member.get(), js_name_item("parseHTMLUnsafe"));
    js_set_key_cstr(prototype.get(), "parseHTMLUnsafe", member.get());

    prototype.set(_iface_proto(realm.get(), "HTMLSlotElement"));
    const char* methods[] = {"assignedNodes", "assignedElements"};
    for (size_t i = 0; i < sizeof(methods) / sizeof(*methods); i++) {
        member.set(js_new_native_payload_function(_slot_assigned_nodes, i, 0));
        js_set_function_name(member.get(), js_name_item(methods[i]));
        js_set_key_cstr(prototype.get(), methods[i], member.get());
    }
    member.set(js_new_native_payload_function(_slot_assign, 0, 0));
    js_set_function_name(member.get(), js_name_item("assign"));
    js_set_key_cstr(prototype.get(), "assign", member.get());
}

static const struct {
    const char* interface_name;
    const char* name;
    DomLabelProperty property;
} html_label_fields[] = {
    {"HTMLButtonElement", "labels", DomLabelProperty::labels},
    {"HTMLInputElement", "labels", DomLabelProperty::labels},
    {"HTMLMeterElement", "labels", DomLabelProperty::labels},
    {"HTMLOutputElement", "labels", DomLabelProperty::labels},
    {"HTMLProgressElement", "labels", DomLabelProperty::labels},
    {"HTMLSelectElement", "labels", DomLabelProperty::labels},
    {"HTMLTextAreaElement", "labels", DomLabelProperty::labels},
    {"HTMLLabelElement", "control", DomLabelProperty::control},
    {"HTMLLabelElement", "form", DomLabelProperty::form},
};

static Item _html_label_property(Item callee, Item receiver, Item*, int, uint64_t*) {
    const auto& field = html_label_fields[js_fn_native((JsFunction*)callee.function)->target.bits];
    return dom_read_label_property(receiver, field.interface_name, field.property);
}

static void _install_label_interfaces(Item global) {
    RootFrame roots(3);
    Rooted<Item> realm(roots, global), prototype(roots, ItemNull), getter(roots, ItemNull);
    for (size_t index = 0; index < sizeof(html_label_fields) / sizeof(*html_label_fields); index++) {
        const auto& field = html_label_fields[index];
        prototype.set(_iface_proto(realm.get(), field.interface_name));
        getter.set(js_new_native_payload_function(_html_label_property, index, 0));
        js_install_native_accessor(prototype.get(), js_name_item(field.name), getter.get(), ItemNull, 0);
    }
}

static void _install_node_interface_members(Item global) {
    static const char* const node_members[] = {
        "nodeName", "nodeType", "nodeValue", "textContent", "baseURI", "parentNode", "parentElement", "isConnected",
        "ownerDocument", "firstChild", "lastChild", "nextSibling", "previousSibling",
        "childNodes", "contains", "isEqualNode", "isSameNode", "compareDocumentPosition",
        "getRootNode", "hasChildNodes", "cloneNode", "lookupNamespaceURI", NULL};
    static const char* const node_mutators[] = {
        "appendChild", "removeChild", "insertBefore", "replaceChild", "normalize", NULL};
    static const char* const element_members[] = {
        "tagName", "localName", "namespaceURI", "prefix", "attributes", "innerHTML", "outerHTML", "part",
        "nextElementSibling", "previousElementSibling", "getAttribute", "setAttribute",
        "removeAttribute", "toggleAttribute", "hasAttribute", "hasAttributes", "getAttributeNames",
        "getAttributeNS", "setAttributeNS", "removeAttributeNS", "hasAttributeNS", "matches", "closest",
        "getElementsByTagName", "getElementsByClassName", "getBoundingClientRect",
        "getClientRects", "attachShadow", "insertAdjacentElement", NULL};
    static const char* const attribute_node_members[] = {
        "getAttributeNode", "getAttributeNodeNS", "setAttributeNode", "setAttributeNodeNS",
        "removeAttributeNode", NULL};
    static const char* const attr_members[] = {
        "name", "localName", "namespaceURI", "prefix", "ownerElement", "specified",
        "value", "nodeValue", "textContent", NULL};
    static const char* const parent_node_members[] = {
        "children", "childElementCount", "firstElementChild", "lastElementChild",
        "querySelector", "querySelectorAll", "append", "prepend", "replaceChildren", NULL};
    static const char* const child_node_members[] = {
        "before", "after", "replaceWith", "remove", NULL};
    static const char* const document_members[] = {
        "implementation", "defaultView", "currentScript", "readyState", "documentElement", "doctype",
        "body", "head", "title", "URL", "fonts", "compatMode", "characterSet", "charset",
        "contentType", "styleSheets", "designMode", "activeElement", "forms",
        "cookie", "write", "writeln",
        "createElement", "createElementNS", "createTextNode", "createDocumentFragment",
        "createComment", "createAttribute", "createAttributeNS", "importNode", "adoptNode", "createRange", "createTreeWalker",
        "getElementById", "getElementsByTagName", "getElementsByClassName",
        "getElementsByName", "querySelector", "querySelectorAll", NULL};
    // captured URL accessors must exist on the declaring HTML prototypes.
    static const char* const href_members[] = {"href", NULL};
    static const char* const src_members[] = {"src", NULL};
    static const char* const dataset_members[] = {"dataset", NULL};
    // form libraries capture native accessors before installing instance trackers.
    static const char* const input_members[] = {"value", "checked", "validity", NULL};
    static const char* const textarea_members[] = {"value", NULL};
    static const struct {
        const char* interface_name;
        const char* host_name;
        bool (*receiver)(Item);
        const char* const* members;
    } interfaces[] = {
        {"Node", "dom_node", _node_receiver, node_members},
        {"Node", "html_element", _node_receiver, node_mutators},
        {"Element", "html_element", _element_receiver, element_members},
        {"Element", "html_element", _element_receiver, attribute_node_members},
        {"Attr", "attr", _attribute_receiver, attr_members},
        {"Element", "html_element", _element_receiver, parent_node_members},
        {"DocumentFragment", "html_element", _fragment_receiver, parent_node_members},
        {"Document", "html_element", _document_receiver, parent_node_members},
        {"Element", "dom_node", _child_node_receiver, child_node_members},
        {"CharacterData", "dom_node", _child_node_receiver, child_node_members},
        {"DocumentType", "dom_node", _child_node_receiver, child_node_members},
        {"Document", "document", _document_receiver, document_members},
        // mixin attributes have separate declaring-interface receiver brands.
        {"HTMLElement", "html_element", _html_element_receiver, dataset_members},
        {"SVGElement", "svg_element", _svg_element_receiver, dataset_members},
        {"HTMLAnchorElement", "html_element", _element_receiver, href_members},
        {"HTMLAreaElement", "html_element", _element_receiver, href_members},
        {"HTMLBaseElement", "html_element", _element_receiver, href_members},
        {"HTMLLinkElement", "html_element", _element_receiver, href_members},
        {"HTMLScriptElement", "html_element", _element_receiver, src_members},
        {"HTMLImageElement", "html_element", _element_receiver, src_members},
        {"HTMLIFrameElement", "html_element", _element_receiver, src_members},
        {"HTMLEmbedElement", "html_element", _element_receiver, src_members},
        {"HTMLSourceElement", "html_element", _element_receiver, src_members},
        {"HTMLTrackElement", "html_element", _element_receiver, src_members},
        {"HTMLMediaElement", "html_element", _element_receiver, src_members},
        {"HTMLInputElement", "html_element", _element_receiver, src_members},
        {"HTMLInputElement", "input_element", _input_receiver, input_members},
        {"HTMLTextAreaElement", "textarea_element", _textarea_receiver, textarea_members},
    };
    RootFrame roots(1);
    Rooted<Item> prototype_root(roots, ItemNull);
    for (const auto& interface : interfaces) {
        prototype_root.set(_iface_proto(global, interface.interface_name));
        const JubeTypeDef* type = jube_iface_type_by_name(interface.host_name,
            strlen(interface.host_name));
        for (const char* const* member = interface.members; *member; ++member) {
            if (!jube_publish_prototype_member(type, prototype_root.get(), *member,
                    interface.receiver, interface.interface_name)) {
                log_error("dom-interface-publication: missing %s.%s binding",
                    interface.interface_name, *member);
            }
        }
        if (interface.members == parent_node_members) {
            // variadic ParentNode methods have no required arguments on each declaring interface.
            dom_set_interface_method_metadata(prototype_root.get(), "append", 0);
            dom_set_interface_method_metadata(prototype_root.get(), "prepend", 0);
            dom_set_interface_method_metadata(prototype_root.get(), "replaceChildren", 0);
        }
    }
}

static void _publish_interface_records(const char* host, size_t length) {
    jube_type_prototype(jube_iface_type_by_name(host, length));
}

static const struct CssDeclarationInterface {
    const char* name;
    size_t name_length;
    const char* host;
    uint32_t host_length;
    JsRealmSlotId slot;
} css_declaration_interfaces[] = {
#define CSS_DECLARATION_INTERFACE(kind, name, host, metadata) \
    {#name, sizeof(#name) - 1, #host, sizeof(#host) - 1, JS_REALM_SLOT_##host},
#include "lambda/input/css/css_declaration_interfaces.def"
#undef CSS_DECLARATION_INTERFACE
};

Item js_css_declaration_constructor(const char* name, size_t length) {
    if (!dom_get_document() || length < 3 || memcmp(name, "CSS", 3) != 0) return ItemNull;
    for (const auto& interface : css_declaration_interfaces) {
        if (length != interface.name_length || memcmp(name, interface.name, length) != 0) continue;
        Item* slot = js_realm_intrinsic_slot(interface.slot, 0);
        if (!slot) return ItemError;
        if (slot->item) return *slot;
        // Build the declaring prototype before exposing it to guest reflection.
        // The realm slot keeps the native identity after a global is changed or deleted.
        JS_ROOTS(roots, staging, js_new_object(), constructor, ItemNull, prototype, ItemNull);
        if (get_type_id(staging.get()) != LMD_TYPE_MAP) return ItemError;
        js_set_prototype(staging.get(), ItemNull);
        js_dom_install_interface(staging.get(), interface.name);
        constructor.set(js_get_key_cstr(staging.get(), interface.name));
        if (get_type_id(constructor.get()) != LMD_TYPE_FUNC) return ItemError;
        prototype.set(_iface_proto(staging.get(), interface.name));
        JS_RETURN_IF_ERROR(jube_seed_type_prototype(
            jube_iface_type_by_name(interface.host, interface.host_length), prototype.get()));
        *js_realm_intrinsic_slot_existing(interface.slot, 0) = constructor.get();
        return constructor.get();
    }
    return ItemNull;
}

static void _install_lazy_css_declaration_globals(Item global) {
    // Cache the base before scripts can replace its constructor. Declaration
    // subtypes can publish hundreds of accessors, so build them on first use.
    _publish_interface_records("rule_style_decl", sizeof("rule_style_decl") - 1);
    for (const auto& interface : css_declaration_interfaces) {
        Item key = js_name_item(interface.name, interface.name_length);
        Item value = ItemNull;
        if (js_own_shape_slot_status_key(global, key, &value, nullptr) == JS_SHAPE_SLOT_DATA &&
            js_is_callable(value)) continue;
        js_define_own_key_storage(global, key, (Item){.item = ITEM_JS_LAZY_GLOBAL_SENTINEL});
    }
}

extern "C" void dom_install_collection_globals(void) {
    Item global = js_get_global_this();
    dom_install_interface_members(global, "TreeWalker", dom_tree_walker_install_interface);
    dom_install_interface_members(global, "NodeIterator", dom_node_iterator_install_interface);
    {
        JS_ROOTS(roots, prototype, dom_install_interface_members(global, "Document",
            dom_document_install_traversal_interface));
        dom_set_interface_method_metadata(prototype.get(), "createNodeIterator", 1);
    }
    {
        JS_ROOTS(roots, prototype_root, dom_install_interface_members(global,
            "DOMImplementation", dom_implementation_install_interface));
        dom_set_interface_method_metadata(prototype_root.get(), "createHTMLDocument", 0);
        dom_set_interface_method_metadata(prototype_root.get(), "createDocument", 2);
        dom_set_interface_method_metadata(prototype_root.get(), "createDocumentType", 3);
        dom_set_interface_method_metadata(prototype_root.get(), "hasFeature", 0);
    }
    js_dom_install_interface(global, "Window");
    _link_iface_proto(global, "Window", "EventTarget");
    js_websocket_install(global, _iface_proto(global, "EventTarget"));
    dom_publish_value_constructor(global, "BroadcastChannel",
        js_new_native_body_constructor(broadcast_call, broadcast_construct, 1), true);
    _link_iface_proto(global, "BroadcastChannel", "EventTarget");
    _publish_interface_records("broadcast_channel", 17);
    {
        RootFrame roots(2);
        Rooted<Item> global_root(roots, global);
        Rooted<Item> getter(roots, js_new_native_payload_function(_window_closed_getter, 0, 0));
        js_set_function_name(getter.get(), js_name_item("get closed"));
        js_install_native_accessor(global_root.get(), js_name_item("closed"),
            getter.get(), ItemNull, 0);
        // Window.window is an unforgeable readonly accessor, not a writable
        // alias; libraries capture the getter to identify browser realms.
        getter.set(js_new_native_payload_function(_window_self_getter, 0, 0));
        js_set_function_name(getter.get(), js_name_item("get window"));
        js_install_native_accessor(global_root.get(), js_name_item("window"),
            getter.get(), ItemNull, JSPD_NON_CONFIGURABLE);
        getter.set(js_new_native_payload_function(_window_top_getter, 0, 0));
        js_set_function_name(getter.get(), js_name_item("get top"));
        js_install_native_accessor(global_root.get(), js_name_item("top"),
            getter.get(), ItemNull, JSPD_NON_CONFIGURABLE);
        // libraries capture this unforgeable getter and invoke it on their Window.
        getter.set(js_new_native_payload_function(_window_document_getter, 0, 0));
        js_set_function_name(getter.get(), js_name_item("get document"));
        js_install_native_accessor(global_root.get(), js_name_item("document"),
            getter.get(), ItemNull, JSPD_NON_CONFIGURABLE);
    }
    Item window_proto = _iface_proto(global, "Window");
    if (get_type_id(window_proto) == LMD_TYPE_MAP) {
        // The browsing-context global is the Window instance; exposing only
        // `window` left WebIDL brand checks such as event.view instanceof Window
        // unable to enter pointer-driven editor paths.
        js_set_prototype(global, window_proto);
        // retire only unmaterialized standalone globals; Window now inherits these methods.
        const char* event_methods[] = {"addEventListener", "removeEventListener", "dispatchEvent"};
        RootFrame roots(1);
        Rooted<Item> key(roots, ItemNull);
        for (const char* name : event_methods) {
            key.set(js_name_item(name));
            Item stored = ItemNull;
            if (js_own_shape_slot_status_key(global, key.get(), &stored, nullptr) == JS_SHAPE_SLOT_DATA &&
                    stored.item == ITEM_JS_LAZY_GLOBAL_SENTINEL)
                js_ordinary_delete(global, name, strlen(name));
        }
    }
    _install_node_iface(global);
    // Node event methods must inherit the same overridable EventTarget surface.
    _link_iface_proto(global, "Node", "EventTarget");
    js_dom_install_interface(global, "CharacterData");
    _link_iface_proto(global, "CharacterData", "Node");
    // text nodes must inherit ChildNode's CharacterData methods, like Comment.
    dom_install_value_constructor(global, "Text", dom_text_ctor, true);
    _link_iface_proto(global, "Text", "CharacterData");
    dom_install_value_constructor(global, "Comment", dom_comment_ctor, true);
    _link_iface_proto(global, "Comment", "CharacterData");
    // Document wrappers are module-owned, but bare WebIDL constructor lookup
    // must still succeed before libraries inspect static Document features.
    static const char* iface_links[][2] = {
        // nonconstructible character-data interfaces still participate in prototype traversal.
        {"CDATASection", "Text"}, {"ProcessingInstruction", "CharacterData"},
        {"Attr", "Node"},
        {"DocumentType", "Node"},
        {"Document", "Node"}, {"HTMLDocument", "Document"},
        {"Element", "Node"}, {"HTMLElement", "Element"},
        {"SVGElement", "Element"}, {"SVGGraphicsElement", "SVGElement"},
        {"SVGSVGElement", "SVGGraphicsElement"},
        {"SVGPathElement", "SVGGraphicsElement"},
        {"SVGTextContentElement", "SVGGraphicsElement"},
    };
    for (size_t i = 0; i < sizeof(iface_links) / sizeof(iface_links[0]); i++) {
        js_dom_install_interface(global, iface_links[i][0]);
        _link_iface_proto(global, iface_links[i][0], iface_links[i][1]);
    }
    // JointJS Vectorizer gates its SVG implementation on window.SVGAngle;
    // without this legacy WebIDL interface it installs a non-SVG fallback.
    static const char* svg_ifaces[] = {"SVGAngle", "SVGMatrix", "SVGTransform", "SVGPoint"};
    for (size_t i = 0; i < sizeof(svg_ifaces) / sizeof(svg_ifaces[0]); i++) {
        js_dom_install_interface(global, svg_ifaces[i]);
    }
    dom_install_value_constructor(global, "DOMMatrix", dom_matrix_constructor, true);
    dom_install_matrix_2d_members(_iface_proto(global, "DOMMatrix"));
    dom_install_value_constructor(global, "DOMPoint", dom_point_constructor, true);
    js_dom_install_interface(global, "HTMLMediaElement");
    _link_iface_proto(global, "HTMLMediaElement", "HTMLElement");
    int html_interface_count = dom_html_interface_count();
    for (int i = 0; i < html_interface_count; i++) {
        // Specialized HTML wrappers retain their browser prototype chain for
        // WebIDL brand checks instead of collapsing to the generic interface.
        const char* ctor_name = dom_html_interface_ctor_name(i);
        js_dom_install_interface(global, ctor_name);
        // Audio and video share HTMLMediaElement's feature-test surface.
        const char* parent_name = strcmp(ctor_name, "HTMLAudioElement") == 0 ||
            strcmp(ctor_name, "HTMLVideoElement") == 0
            ? "HTMLMediaElement" : "HTMLElement";
        _link_iface_proto(global, ctor_name, parent_name);
    }
    _install_media_interface(global);
    _install_image_interface(global);
    _install_dialog_interface(global);
    _install_label_interfaces(global);
    dom_install_html_resource_handlers(_iface_proto(global, "HTMLElement"));
    dom_install_html_script_properties(_iface_proto(global, "HTMLScriptElement"));
    dom_install_html_hidden(_iface_proto(global, "HTMLElement"));
    dom_install_html_inert(_iface_proto(global, "HTMLElement"));
    dom_install_html_popover(_iface_proto(global, "HTMLElement"));
    dom_install_html_button_properties(_iface_proto(global, "HTMLButtonElement"));
    dom_install_html_template_properties(_iface_proto(global, "HTMLTemplateElement"));
    js_dom_install_interface(global, "CanvasRenderingContext2D");
    dom_publish_value_constructor(global, "ImageData",
        js_new_native_body_constructor(dom_image_data_call, dom_image_data_construct, 2), true);
    dom_canvas_install_pixel_interface(js_get_key_cstr(global, "ImageData"),
        _iface_proto(global, "ImageData"), _iface_proto(global, "CanvasRenderingContext2D"));
    js_dom_install_interface(global, "CanvasGradient");
    dom_canvas_install_gradient_interface(js_get_key_cstr(global, "CanvasGradient"),
        _iface_proto(global, "CanvasGradient"), js_get_key_cstr(global, "CanvasRenderingContext2D"),
        _iface_proto(global, "CanvasRenderingContext2D"));
    dom_canvas_install_html_interface(_iface_proto(global, "HTMLCanvasElement"));
    _install_document_fragment_iface(global);
    _link_iface_proto(global, "DocumentFragment", "Node");
    js_dom_install_interface(global, "ShadowRoot");
    _link_iface_proto(global, "ShadowRoot", "DocumentFragment");
    _install_shadow_interfaces(global);
    Item element_proto = _iface_proto(global, "Element");
    if (get_type_id(element_proto) == LMD_TYPE_MAP) {
        js_set_native_key(element_proto, js_name_item("animate"), dom_element_animate);
        js_set_native_key(element_proto, js_name_item("getAnimations"), dom_element_get_animations);
        dom_set_interface_method_metadata(element_proto, "getAnimations", 0);
    }
    // Publish the module's canonical members before scripts inspect bare IDL
    // prototypes, and route instance reads through those same descriptors.
    _install_node_interface_members(global);
    static const char* collection_ifaces[] = {
        "Range", "Selection", "HTMLCollection", "HTMLFormControlsCollection",
        "HTMLOptionsCollection", "NodeList", "NamedNodeMap", "DOMTokenList",
        "DOMRectList", "StyleSheetList", "CSSRuleList", "CSSStyleDeclaration",
    };
    for (size_t i = 0; i < sizeof(collection_ifaces) / sizeof(collection_ifaces[0]); i++) {
        js_dom_install_interface(global, collection_ifaces[i]);
        // Range and Selection share this constructor-installation table but
        // are object-like interfaces, not WebIDL collection carriers.
        if (i >= 2) _install_collection_iterator(global, collection_ifaces[i]);
    }
    js_dom_install_interface(global, "ValidityState");
    // CSSStyleSheet is constructible unlike the other CSSOM collection interfaces.
    dom_install_value_constructor(global, "CSSStyleSheet",
        dom_cssom_stylesheet_constructor, true);
    js_dom_install_interface(global, "StyleSheet");
    _link_iface_proto(global, "CSSStyleSheet", "StyleSheet");
    js_dom_install_interface(global, "CSSRule");
    js_dom_install_interface(global, "CSSGroupingRule");
    _link_iface_proto(global, "CSSGroupingRule", "CSSRule");
    js_dom_install_interface(global, "CSSConditionRule");
    _link_iface_proto(global, "CSSConditionRule", "CSSGroupingRule");
    // native rule dispatch and exposed interface chains share one type catalog.
    for (unsigned type = CSS_RULE_STYLE; type <= CSS_RULE_PROPERTY; type++) {
        CssRule rule = {};
        rule.type = (CssRuleType)type;
        const CssRuleInterface* interface = css_rule_interface(&rule);
        js_dom_install_interface(global, interface->name);
        _link_iface_proto(global, interface->name, interface->base);
    }
    js_dom_install_interface(global, "CSSLayerStatementRule");
    _link_iface_proto(global, "CSSLayerStatementRule", "CSSRule");
    _install_lazy_css_declaration_globals(global);
    static const struct { const char* name; int value; } css_rule_constants[] = {
        {"STYLE_RULE", 1}, {"CHARSET_RULE", 2}, {"IMPORT_RULE", 3}, {"MEDIA_RULE", 4},
        {"FONT_FACE_RULE", 5}, {"PAGE_RULE", 6}, {"KEYFRAMES_RULE", 7},
        {"KEYFRAME_RULE", 8}, {"MARGIN_RULE", 9}, {"NAMESPACE_RULE", 10},
        {"COUNTER_STYLE_RULE", 11}, {"SUPPORTS_RULE", 12},
    };
    RootFrame css_rule_roots(2);
    Rooted<Item> css_rule_ctor(css_rule_roots,
        js_get_key_cstr(global, "CSSRule"));
    Rooted<Item> css_rule_proto(css_rule_roots,
        _iface_proto(global, "CSSRule"));
    for (const auto& constant : css_rule_constants) {
        _define_iface_int_constant(css_rule_ctor.get(), constant.name, constant.value);
        _define_iface_int_constant(css_rule_proto.get(), constant.name, constant.value);
    }
    // publish declared CSSOM members before scripts can inspect bare prototypes.
#define CSS_RULE_INTERFACE(kind, name, base, legacy, host, host_base, shape) \
    _publish_interface_records(#host, sizeof(#host) - 1);
#define CSS_RULE_INTERFACE_ALIAS(...)
#include "lambda/input/css/css_rule_interfaces.def"
#undef CSS_RULE_INTERFACE_ALIAS
#undef CSS_RULE_INTERFACE
    // cold prototype inspection must see the same declared getters as live wrappers.
    js_dom_install_interface(global, "RadioNodeList");
    static const char* collection_records[] = {"node_list", "html_collection",
        "html_options_collection", "html_form_controls_collection", "radio_node_list"};
    for (const char* host : collection_records) _publish_interface_records(host, strlen(host));
    _publish_interface_records("validity_state", 14);
    _install_nodelist_for_each(global);
    _install_collection_iterator(global, "RadioNodeList");
    _install_xpath_evaluator(global);
    log_debug("dom_install_collection_globals: installed collection interfaces");
}

extern "C" void dom_install_web_animation_globals(void) {
    JS_ROOTS(roots, global_root, js_get_global_this(), prototype_root, ItemNull);
    dom_install_value_constructor(global_root.get(), "KeyframeEffect",
        dom_keyframe_effect_ctor, true);
    dom_install_value_constructor(global_root.get(), "Animation", dom_animation_ctor, true);
    prototype_root.set(_iface_proto(global_root.get(), "Animation"));
    dom_realm_install_method(prototype_root.get(), "cancel", dom_web_animation_cancel);
    dom_set_interface_method_metadata(prototype_root.get(), "cancel", 0);
}

extern "C" void dom_install_option_constructor(void) {
    Item global = js_get_global_this();
    Item ctor = js_new_native_constructor(dom_option_ctor);
    js_set_function_name(ctor, js_name_item("Option"));
    Item proto = js_new_object();
    js_set_key_cstr(proto, "constructor", ctor);
    js_set_key_cstr(ctor, "prototype", proto);
    js_set_key_cstr(global, "Option", ctor);
    log_debug("dom_install_option_constructor: installed Option");
}

extern "C" void dom_install_image_constructor(void) {
    JS_ROOTS(roots,
        global_root, js_get_global_this(),
        proto_root, _iface_proto(global_root.get(), "HTMLImageElement"),
        ctor_root, js_new_native_body_constructor(dom_image_constructor_body,
            js_native_construct_via_call_body, 0));
    if (get_type_id(proto_root.get()) != LMD_TYPE_MAP ||
            get_type_id(ctor_root.get()) != LMD_TYPE_FUNC) return;
    // Image and HTMLImageElement share a prototype in the platform surface.
    js_set_function_name(ctor_root.get(), js_name_item("Image"));
    js_initialize_native_constructor_prototype(ctor_root.get(), proto_root.get());
    js_set_key_cstr(global_root.get(), "Image", ctor_root.get());
    log_debug("dom_install_image_constructor: installed Image");
}

// ---------------------------------------------------------------------------
// Window-level publications
// ---------------------------------------------------------------------------

static Item js_window_scroll_operation(Item x, Item y, JubeDomElementOperation operation) {
    JS_ROOTS(roots, first, x, second, y, document, js_get_document_object_value(),
        target, dom_realm_get_cstr(document.get(), "scrollingElement"));
    if (js_is_nullish(target.get())) return make_js_undefined();
    Item args[] = {first.get(), second.get()};
    // CLI and rendered documents use the same viewport state and scroll events.
    return dom_element_operation_impl(target.get(), operation, args, 2);
}

static Item js_window_scroll_to(Item x, Item y) {
    return js_window_scroll_operation(x, y, JUBE_DOM_SCROLL_TO);
}

static Item js_window_scroll_by(Item x, Item y) {
    return js_window_scroll_operation(x, y, JUBE_DOM_SCROLL_BY);
}

static Item js_window_scroll_position(const char* axis) {
    JS_ROOTS(roots, document, js_get_document_object_value(),
        target, dom_realm_get_cstr(document.get(), "scrollingElement"));
    return js_is_nullish(target.get()) ? (Item){.item = i2it(0)}
        : dom_realm_get_cstr(target.get(), axis);
}

static Item js_window_scroll_x(void) { return js_window_scroll_position("scrollLeft"); }
static Item js_window_scroll_y(void) { return js_window_scroll_position("scrollTop"); }

extern "C" void dom_install_window_scroll_globals(void) {
    JS_ROOTS(roots, global, js_get_global_this(), window, js_get_key_cstr(global.get(), "window"),
        to, js_new_native_function(js_window_scroll_to), by, js_new_native_function(js_window_scroll_by),
        x, js_new_native_function(js_window_scroll_x), y, js_new_native_function(js_window_scroll_y));
    js_set_function_name(to.get(), js_name_item("scrollTo"));
    js_set_function_name(by.get(), js_name_item("scrollBy"));
    Item targets[] = {global.get(), window.get()};
    for (Item target : targets) {
        if (!js_is_object_value(target)) continue;
        js_set_key_cstr(target, "scrollTo", to.get());
        js_set_key_cstr(target, "scroll", to.get());
        js_set_key_cstr(target, "scrollBy", by.get());
        const char* names[] = {"scrollX", "pageXOffset", "scrollY", "pageYOffset"};
        for (int index = 0; index < 4; index++) {
            js_define_accessor_partial(target, js_name_item(names[index]),
                index < 2 ? x.get() : y.get(), 0, 0);
        }
        if (global.get().item == window.get().item) break;
    }
}

static Item js_window_query_local_fonts(Item options) {
    // WebIDL conversion and Promise shape stay in the realm; native discovery is shared with Lambda.
    JS_ROOTS(roots, opts, options, names, ItemNull, converted, ItemNull,
        snapshot, ItemNull, result, ItemNull, face, ItemNull, value, ItemNull, query, ItemNull);
    query.set(js_new_object());
    if (opts.get().item != ItemNull.item && opts.get().item != ITEM_JS_UNDEFINED) {
        if (!js_is_object_value(opts.get())) return js_promise_from_completion(
            js_throw_type_error("queryLocalFonts: options must be a dictionary"));
        names.set(js_get_key_cstr(opts.get(), "postscriptNames"));
        if (item_is_error(names.get())) return js_promise_from_completion(names.get());
        if (names.get().item != ITEM_JS_UNDEFINED) {
            if (!js_is_object_value(names.get())) return js_promise_from_completion(
                js_throw_type_error("queryLocalFonts: postscriptNames must be a sequence"));
            names.set(js_iterable_to_array(names.get()));
            if (item_is_error(names.get())) return js_promise_from_completion(names.get());
            converted.set(js_array_new(0));
            for (int64_t i = 0; i < js_array_length(names.get()); i++) {
                value.set(js_to_string(js_elements_get_int(names.get(), i)));
                if (item_is_error(value.get())) return js_promise_from_completion(value.get());
                js_array_push(converted.get(), value.get());
            }
            js_set_key_cstr(query.get(), "postscriptNames", converted.get());
        }
    }
    snapshot.set(jube_internal_host_api()->dom_catalog->query_local_fonts(query.get()));
    if (item_is_error(snapshot.get())) return js_promise_from_completion(
        js_throw_type_error("queryLocalFonts: native font enumeration failed"));
    result.set(js_array_new(0));
    for (int64_t i = 0; i < js_array_length(snapshot.get()); i++) {
        converted.set(js_elements_get_int(snapshot.get(), i));
        face.set(js_new_object());
        const char* keys[] = {"postscriptName", "fullName", "family", "style"};
        for (const char* key : keys) {
            value.set(js_get_key_cstr(converted.get(), key));
            js_set_key_cstr(face.get(), key, value.get());
        }
        js_array_push(result.get(), face.get());
    }
    return js_promise_resolve(result.get());
}

extern "C" void dom_install_window_font_global(void) {
    JS_ROOTS(roots, global, js_get_global_this(), method, js_new_native_function(js_window_query_local_fonts));
    js_set_function_name(method.get(), js_name_item("queryLocalFonts"));
    js_set_key_cstr(global.get(), "queryLocalFonts", method.get());
}

static Item js_window_get_computed_style(Item elem_item, Item pseudo_item) {
    // WebIDL requires a native Element before entering the realm-neutral core.
    if (!_element_receiver(elem_item)) {
        return js_throw_type_error("getComputedStyle: argument must be an Element");
    }
    return dom_get_computed_style(elem_item, pseudo_item);
}

extern "C" void dom_install_window_computed_style_global(void) {
    Item global = js_get_global_this();
    Item key = js_name_item("getComputedStyle");
    Item existing = js_get_key_default(global, key);
    if (js_is_callable(existing)) return;
    Item fn = js_new_native_function(js_window_get_computed_style);
    js_set_function_name(fn, key);
    // getComputedStyle is a Window/global function now; direct MIR DOM shims
    // were removed so calls resolve through ordinary property dispatch.
    js_set_key_default(global, key, fn);
}

extern "C" void dom_install_window_dialog_globals(void) {
    // The queue this answers from is core state; only the publication is realm
    // shape, so the two live on opposite sides of the seam.
    Item fn = js_new_native_function(dom_window_prompt);
    Item global = js_get_global_this();
    js_set_key_cstr(global, "prompt", fn);
    Item window = js_get_key_cstr(global, "window");
    if (get_type_id(window) == LMD_TYPE_MAP) {
        js_set_key_cstr(window, "prompt", fn);
    }
}

extern "C" void dom_install_window_frames_global(void) {
    // The core answered "which frames"; this decides where a realm sees them.
    RootFrame roots(3);
    if (!roots.valid()) return;
    // publication can allocate property storage before frames becomes reachable.
    Rooted<Item> frames(roots, dom_collect_frame_windows_array());
    Rooted<Item> global(roots, js_get_global_this()), key(roots, ItemNull);
    int64_t count = js_array_length(frames.get());
    int64_t previous = dom_update_window_frame_count(count);
    Item length_item = (Item){.item = i2it(count)};
    js_set_key_cstr(global.get(), "frames", frames.get());
    js_set_key_cstr(global.get(), "length", length_item);
    // frame indices follow tree order; retired slots must not select a detached browsing context.
    for (int64_t index = 0; index < (count > previous ? count : previous); index++) {
        key.set(js_to_property_key(js_property_index_key(index)));
        if (index >= count) js_delete_property(global.get(), key.get());
        else {
            js_define_own_key_storage(global.get(), key.get(), frames.get().array->items[index]);
            js_attr_set_writable(global.get(), key.get().get_chars(), key.get().get_len(), false);
        }
    }

    Item window = js_get_key_cstr(global.get(), "window");
    if (get_type_id(window) == LMD_TYPE_MAP) {
        js_set_key_cstr(window, "frames", frames.get());
        js_set_key_cstr(window, "length", length_item);
    }
}

// The automation harness reaches the document through two global hooks. Their
// bodies are core behaviour; only the names they answer to are realm shape.
extern "C" void dom_install_testdriver_globals(void) {
    Item global = js_get_global_this();
    if (get_type_id(global) != LMD_TYPE_MAP) return;
    js_set_native_key(global, js_name_item("__lambda_testdriver_key"),
        dom_testdriver_key);
    js_set_native_key(global, js_name_item("__lambda_testdriver_key_up"),
        dom_testdriver_key_up);
    js_set_native_key(global, js_name_item("__lambda_testdriver_pointer"),
        dom_testdriver_pointer);
    js_set_native_key(global, js_name_item("__lambda_testdriver_scroll"),
        dom_testdriver_scroll);
    js_set_native_key(global, js_name_item("__lambda_testdriver_touch"),
        dom_testdriver_touch);
    js_set_native_key(global, js_name_item("__lambda_set_editing_behavior"),
        dom_set_editing_behavior);
}

// Constructor-shaped globals: DOMParser and XMLSerializer.
template <typename Method>
static void dom_install_native_constructor_global(const char* ctor_name,
        JsNativeP0 ctor_target, const char* method_name, Method method_target) {
    JS_ROOTS(roots,
        global_root, js_get_global_this(),
        ctor_root, js_new_native_constructor(ctor_target),
        proto_root, js_new_object(),
        method_root, js_new_native_function(method_target));
    js_set_function_name(ctor_root.get(), js_name_item(ctor_name));
    js_set_key_cstr(proto_root.get(), "constructor", ctor_root.get());
    js_set_key_default(proto_root.get(), js_name_item(method_name),
        method_root.get());
    js_initialize_native_constructor_prototype(ctor_root.get(),
        proto_root.get());
    js_set_key_default(global_root.get(), js_name_item(ctor_name),
        ctor_root.get());
}

extern "C" void dom_install_dom_parser_global(void) {
    // D7.2.2: the prototype owns the parse capability, so construction and
    // method publication share one rooted native-constructor transaction.
    dom_install_native_constructor_global("DOMParser", dom_parser_constructor,
        "parseFromString", dom_parser_parse_from_string);
}

JS_FORWARD_VOID( dom_install_xml_serializer_global, (void), dom_install_native_constructor_global, ("XMLSerializer", dom_xml_serializer_constructor, "serializeToString", dom_xml_serializer_serialize_to_string))

// window.getSelection() and the window/document self-references it needs.
// The Selection object itself is core; this only decides where a realm sees it.
extern "C" void dom_selection_install_globals(void) {
    Item global = js_get_global_this();
    Item fn = js_new_native_function(dom_global_get_selection);
    js_set_key_cstr(global, "getSelection", fn);
    // Ensure `window` resolves to globalThis so `window.getSelection()` works.
    Item window_key = js_name_item("window");
    Item existing = js_get_key_default(global, window_key);
    if (get_type_id(existing) != LMD_TYPE_MAP) {
        js_set_key_default(global, window_key, global);
    } else {
        // window is already a real object — install getSelection on it too
        js_set_key_cstr(existing, "getSelection", fn);
    }
    Item flush_fn = js_new_native_this_span_function(
        dom_flush_selectionchange);
    js_set_key_cstr(global, "__lambdaFlushSelectionChange", flush_fn);
    if (get_type_id(existing) == LMD_TYPE_MAP)
        js_set_key_cstr(existing, "__lambdaFlushSelectionChange", flush_fn);

    // Install placeholder Selection / Range constructors so `instanceof Selection`
    // and feature-detection (`window.Selection`) succeed. The constructors are
    // never actually invoked by typical WPT code (which uses document.createRange
    // / getSelection); identity comes from their function names plus DOM host
    // fast paths in js_instanceof_classname.
    Item sel_ctor   = js_new_native_function(dom_global_get_selection);
    Item range_ctor = js_new_native_constructor(dom_create_range);
    js_set_function_name(sel_ctor, js_name_item("Selection"));
    js_set_function_name(range_ctor, js_name_item("Range"));
    js_set_key_cstr(global, "Selection", sel_ctor);
    js_set_key_cstr(global, "Range", range_ctor);

    // Install Selection.prototype and Range.prototype with method stubs so
    // WPT idl checks like `Selection.prototype.deleteFromDocument.length`
    // succeed. The methods themselves are never invoked through the
    // prototype path (instances are DOM resources and dispatch through their
    // own get_property hooks); these are pure idl shape.
    Item sel_proto = js_get_key_cstr(sel_ctor, "prototype");
    if (get_type_id(sel_proto) != LMD_TYPE_MAP) {
        sel_proto = js_new_object();
        js_set_key_cstr(sel_ctor, "prototype", sel_proto);
    }
    Item range_proto = js_get_key_cstr(range_ctor, "prototype");
    if (get_type_id(range_proto) != LMD_TYPE_MAP) {
        range_proto = js_new_object();
        js_set_key_cstr(range_ctor, "prototype", range_proto);
    }
    // DOM3: force the jube type prototypes now that the ctors' .prototype
    // objects exist — this publishes the declared method function objects onto
    // Range.prototype / Selection.prototype (IDL shape, .length probes) before
    // any script can read them.
    dom_webgl_install_globals();
    dom_engine_install_animation_globals();
    jube_type_prototype((const JubeTypeDef*)radiant_dom_range_host_type());
    jube_type_prototype((const JubeTypeDef*)radiant_dom_selection_host_type());

    // Set document.defaultView = window so DOM tests' sanity checks pass.
    Item doc = js_get_document_object_value();
    dom_document_proxy_set_property(js_name_item("defaultView"), global);
    (void)doc;

    log_debug("dom_selection: installed global getSelection / Selection / Range");
}
