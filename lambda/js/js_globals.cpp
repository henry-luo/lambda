/**
 * JavaScript Process I/O and Global Functions for Lambda v5
 *
 * Implements:
 * - process.stdout.write(str)
 * - process.hrtime.bigint() (as float64 nanoseconds)
 * - process.argv
 * - parseInt, parseFloat, isNaN, isFinite
 * - console.log with multiple arguments
 */
#include "../dom/dom_event_host.h"
#include "js_runtime.h"
#include "js_headers.h"
#include "js_response.h"
#include "js_typed_array.h"
#include "lambda/core/js_well_known_names.h"
#include "../dom/dom_events.h"
#include "../dom/dom_xhr.h"
#include "js_error_codes.h"
#include "../jube/jube_node_permission.h"
#include "../jube/jube_node_zlib_codec.hpp"
#include "../module/node_core/node_url.hpp"
#include "js_property_attrs.h"
#include "js_host_hooks.h"
#include "js_props.h"
#include "js_class.h"
#include "js_object_meta.h"
#include "js_coerce.h"
#include "js_runtime_state.hpp"
#include "../dom/dom_canvas.h"
#include "js_runtime_internal.hpp"
#include "js_exec_profile.h"
#include "js_interp.hpp"
#include "mir/js_mir_dynamic.h"

#include "js_function.hpp"
#include "js_builtin_catalog.hpp"
#include "js_state_guards.h"
#include "../dom/dom_platform.h"
#include "../dom/dom_observers.h"
#include "js_test262_fast_paths.h"
#include "../lambda-data.hpp"
#include "lambda/core/lambda-decimal.hpp"
#include "../lambda.hpp"
#include "lambda/input/input-parsers.h"
#include "lambda/core/name_pool.hpp"
#include "../runtime/heap_api.h"
#include "../runtime/transpiler.hpp"
#include "../runtime/sys_crypto.hpp"
#include "lambda/input/css/dom_element.hpp"
#include "../jube/jube_registry.h"
#include "../jube/jube_interface.h"
#include "../module/radiant/radiant_dom_bridge.hpp"
#include "lib/base64.h"
#include "lib/arraylist.hpp"
#include "lib/digest.h"
#include "lib/escape.h"
#include "lib/hashmap_helpers.h"
#include "lib/log.h"
#include "lib/mem_grow.hpp"
#include "lib/str.h"
#include "lib/time_util.h"
#include "lib/utf.h"
#include "lib/uv_loop.h"
#include <assert.h>
#include <limits.h>
#include "../dom/dom.h"

extern "C" Item js_proxy_trap_set_with_receiver(Item proxy, Item key, Item value, Item receiver);
extern "C" void js_async_hooks_after_gc(void);
extern "C" Item js_global_url_search_params_new(Item init);
static bool js_activate_url_primitives(void);
static Item js_decompression_stream_new(Item format);
static Item js_install_url_constructor(Item global);
extern "C" Item js_func_get_custom_proto(Item func);
extern "C" Item js_get_typed_array_base();
extern "C" Item js_get_intl_object_value(void);
extern "C" Item js_cjs_enter(Item module, Item filename);
extern "C" Item js_cjs_complete(Item module);
extern "C" Item js_cjs_leave(Item module);
extern "C" void js_register_clipboard_globals(Item global);

static bool js_string_exotic_index_in_range(Item obj, String* key);
static Item* js_intrinsic_prototype_slot(int class_id);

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
        MvpLmdLibraryState* library = js_runtime_state.formal_mir_owner ? mvp_lmd_program_library() : NULL;
        const char* reference = library ? mvp_lmd_program_reference(library->object.program) : NULL;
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
        MvpLmdLibraryState* library = mvp_lmd_program_library();
        value_root.set(mvp_lmd_dynamic_import_value(library->object.program, value_root.get()));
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
            ? mvp_lmd_import_host_property(mvp_lmd_program_library()->object.program,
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

static bool js_resolve_lazy_global_impl(Item object, Item key, Item* out_value, bool read_requested) {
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

#define JS_FUNC_FLAG_HAS_BOUND_THIS_G 16

#include "lambda/format/format.h"
#include "lib/alloca.h"
#include "lib/url.h"
#include "lib/hex.h"
#include "lib/file.h"
#include "lib/mem.h"
#include "lib/uv_loop.h"
#include <cstring>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cerrno>
#include <time.h>

#define js_reflect_define_property_mode (js_runtime_state.operations.reflect_define_property_mode)
#define js_reflect_define_property_failed (js_runtime_state.operations.reflect_define_property_failed)

static Item js_define_property_reject_false_type_error(const char* message) {
    if (js_reflect_define_property_mode) {
        js_reflect_define_property_failed = true;
        return (Item){.item = b2it(false)};
    }
    return js_throw_type_error(message);
}

static bool js_define_property_has_existing_own(Item obj, Item key) {
    if (it2b(js_has_own_property(obj, key))) return true;
    Item existing_desc = js_object_get_own_property_descriptor(obj, key);
    if (item_is_error(existing_desc)) return false;
    return get_type_id(existing_desc) == LMD_TYPE_MAP;
}

static bool js_global_is_bigint(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT64 || type == LMD_TYPE_UINT64) return true;
    if (type != LMD_TYPE_DECIMAL) return false;
    Decimal* dec = (Decimal*)(value.item & 0x00FFFFFFFFFFFFFF);
    return dec && dec->storage_kind == DECIMAL_BIGINT;
}

// Calendar abbreviations used by Date's toString/toUTCString/toDateString and
// by the RFC-1123 parser; one definition instead of four copies.
static const char* const js_date_wday_names[] = {
    "Sun","Mon","Tue","Wed","Thu","Fri","Sat"
};
static const char* const js_date_month_names[] = {
    "Jan","Feb","Mar","Apr","May","Jun","Jul","Aug","Sep","Oct","Nov","Dec"
};

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#define getpid _getpid
// strptime/timegm are not available on Windows — provide minimal implementations
static char* strptime(const char* buf, const char* fmt, struct tm* tm) {
    if (strcmp(fmt, "%Y-%m-%dT%H:%M:%S") == 0) {
        int year = 0, mon = 0, day = 0, hour = 0, min = 0, sec = 0;
        if (sscanf(buf, "%d-%d-%dT%d:%d:%d", &year, &mon, &day, &hour, &min, &sec) == 6) {
            tm->tm_year = year - 1900; tm->tm_mon = mon - 1; tm->tm_mday = day;
            tm->tm_hour = hour; tm->tm_min = min; tm->tm_sec = sec; tm->tm_isdst = 0;
            return (mon >= 1 && mon <= 12 && day >= 1 && day <= 31) ? (char*)(buf + strlen(buf)) : NULL;
        }
        return NULL;
    }
    if (strcmp(fmt, "%Y-%m-%d") == 0) {
        int year = 0, mon = 0, day = 0;
        if (sscanf(buf, "%d-%d-%d", &year, &mon, &day) == 3) {
            tm->tm_year = year - 1900; tm->tm_mon = mon - 1; tm->tm_mday = day;
            tm->tm_hour = 0; tm->tm_min = 0; tm->tm_sec = 0; tm->tm_isdst = 0;
            return (mon >= 1 && mon <= 12 && day >= 1 && day <= 31) ? (char*)(buf + strlen(buf)) : NULL;
        }
        return NULL;
    }
    int day = 0, year = 0, hour = 0, min = 0, sec = 0;
    char mon[4] = {0}; char wday[4] = {0};
    if (sscanf(buf, "%3s, %d %3s %d %d:%d:%d", wday, &day, mon, &year, &hour, &min, &sec) == 7) {
        tm->tm_mday = day; tm->tm_hour = hour; tm->tm_min = min; tm->tm_sec = sec;
        tm->tm_year = year - 1900; tm->tm_mon = -1; tm->tm_isdst = 0;
        for (int i = 0; i < 12; i++) {
            if (_strnicmp(mon, js_date_month_names[i], 3) == 0) { tm->tm_mon = i; break; }
        }
        return (tm->tm_mon >= 0) ? (char*)(buf + strlen(buf)) : NULL;
    }
    return NULL;
}
static time_t timegm(struct tm* tm) { return _mkgmtime(tm); }
#include <direct.h>
#include <io.h>
#define chdir _chdir
#define isatty _isatty
#define realpath(p, r) (_fullpath((r), (p), _MAX_PATH))
static inline long get_tm_gmtoff(const struct tm* t) {
    long bias = 0;
    _get_timezone(&bias);  // seconds west of UTC
    return -bias;          // tm_gmtoff is seconds east of UTC
}
#else
static inline long get_tm_gmtoff(const struct tm* t) { return t->tm_gmtoff; }
#include <unistd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

#ifdef _WIN32
static int js_get_parent_pid_win32(void) {
    DWORD current_pid = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 entry;
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = sizeof(entry);
    int parent_pid = 0;
    if (Process32First(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == current_pid) {
                parent_pid = (int)entry.th32ParentProcessID;
                break;
            }
        } while (Process32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return parent_pid;
}
#endif

extern "C" void js_defprop_set_internal_state(Item obj, Item key, Item value);
static Item js_require_object_type(Item arg, const char* method_name);
static Item js_defprop_get_internal_state(Item obj, const char* key, int keylen, bool* found);
static bool js_property_key_to_public_symbol(Item key, Item* out_symbol);
static void js_collect_own_symbol_keys_from_map(Item result, Map* map);

// Tune5 P1: global descriptor/enumeration code delegates to the ordinary
// classifier owned by js_props.cpp; TypedArray classification remains exotic.
static bool js_array_key_to_index(const char* name, int name_len, int64_t* out_index) {
    uint32_t index = 0;
    if (!js_property_name_to_array_index(name, name_len, &index)) return false;
    if (out_index) *out_index = (int64_t)index;
    return true;
}

static bool js_array_item_to_index(Item key, int64_t* out_index) {
    uint32_t index = 0;
    if (!js_property_key_to_array_index(key, &index)) return false;
    if (out_index) *out_index = (int64_t)index;
    return true;
}

static bool js_array_has_nonconfigurable_index_from(Item obj, int64_t new_len) {
    if (get_type_id(obj) != LMD_TYPE_ARRAY || !obj.array) return false;
    Array* arr = obj.array;
    int64_t dense_capacity = container_dense_capacity(arr);
    int64_t dense_limit = arr->length < dense_capacity ? arr->length : dense_capacity;
    for (int64_t i = new_len; i < dense_limit; i++) {
        if (arr->items[i].item == JS_DELETED_SENTINEL_VAL) continue;
        int idx_len = 0;
        const char* idx_buf = js_property_index_chars(i, &idx_len);
        if (!idx_buf) return true;
        if (!js_props_obj_query_configurable(obj, idx_buf, idx_len)) return true;
    }
    if (!js_array_has_props(arr)) return false;
    Map* pm = js_array_props(arr);
    if (!pm || !pm->type) return false;
    TypeMap* tm = (TypeMap*)pm->type;
    Item pm_item = (Item){.map = pm};
    FOR_EACH_MAP_FIELD(tm, entry) {
        if (!entry->name) continue;
        int name_len = (int)entry->name->length;
        const char* name = entry->name->str;
        int64_t index = -1;
        if (!js_array_key_to_index(name, name_len, &index)) continue;
        if (index < new_len) continue;
        JsShapeSlotStatus status = js_own_shape_slot_status(pm_item, name, name_len, NULL, NULL);
        if (status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR) continue;
        ShapeEntry* se = js_find_shape_entry(pm_item, name, name_len);
        if (!js_props_query_configurable(pm, se, name, name_len)) return true;
    }
    return false;
}

static bool js_array_apply_failed_length_shrink(Item obj, int64_t new_len, bool make_length_non_writable) {
    if (get_type_id(obj) != LMD_TYPE_ARRAY || !obj.array) return false;
    Array* arr = obj.array;
    int64_t highest_nonconfig = -1;
    int64_t old_len = arr->length;
    int64_t dense_capacity = container_dense_capacity(arr);
    int64_t dense_limit = old_len < dense_capacity ? old_len : dense_capacity;
    for (int64_t i = new_len; i < dense_limit; i++) {
        if (arr->items[i].item == JS_DELETED_SENTINEL_VAL) continue;
        int idx_len = 0;
        const char* idx_buf = js_property_index_chars(i, &idx_len);
        if (!idx_buf) continue;
        if (!js_props_obj_query_configurable(obj, idx_buf, idx_len)) {
            if (i > highest_nonconfig) highest_nonconfig = i;
        } else {
            arr->items[i] = (Item){.item = JS_DELETED_SENTINEL_VAL};
        }
    }
    if (js_array_has_props(arr)) {
        Map* pm = js_array_props(arr);
        if (pm && pm->type) {
            TypeMap* tm = (TypeMap*)pm->type;
            Item pm_item = (Item){.map = pm};
            FOR_EACH_MAP_FIELD(tm, entry) {
                if (!entry->name) continue;
                int name_len = (int)entry->name->length;
                const char* name = entry->name->str;
                int64_t index = -1;
                if (!js_array_key_to_index(name, name_len, &index)) continue;
                if (index < new_len || index >= old_len) continue;
                JsShapeSlotStatus status = js_own_shape_slot_status(pm_item, name, name_len, NULL, NULL);
                if (status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR) continue;
                ShapeEntry* se = js_find_shape_entry(pm_item, name, name_len);
                if (!js_props_query_configurable(pm, se, name, name_len)) {
                    if (index > highest_nonconfig) highest_nonconfig = index;
                } else {
                    js_ordinary_delete(pm_item, name, name_len);
                }
            }
        }
    }
    if (highest_nonconfig < 0) return false;
    arr->length = highest_nonconfig + 1;
    if (make_length_non_writable) {
        js_attr_set_writable(obj, "length", 6, false);
    }
    return true;
}
static int64_t js_parse_array_index(const char* s, int len);
static bool js_regexp_virtual_prop_name(const char* name, int len);
static Item js_map_own_string_keys(Item object, bool enumerable_only);
typedef struct JsDefineExistingState {
    bool is_new_property;
    bool has_existing_desc;
    bool existing_configurable;
    bool existing_writable;
    bool existing_accessor;
} JsDefineExistingState;
JS_FORWARD_STATIC_ITEM(js_define_property_throw_type_error, (const char* message), js_throw_type_error, (message))

static Item js_define_property_validate_array_exotic(Item obj, Item name,
                                                     Item descriptor,
                                                     bool is_arguments_exotic) {
    // ES §9.4.2.1: Array exotic objects — special [[DefineOwnProperty]] for "length"
    // If obj is an array and name is "length", validate the value as a valid array length.
    if (get_type_id(obj) != LMD_TYPE_ARRAY || is_arguments_exotic ||
        get_type_id(name) != LMD_TYPE_STRING) {
        return (Item){.item = b2it(true)};
    }

    String* ns = it2s(name);
    // J39-7: ES §9.4.2.1 step 3.f.iii — for an array index P >= length,
    // if length is non-writable, throw TypeError. Index names are decimal
    // digit strings.
    if (ns && ns->len > 0 && ns->len <= 10 &&
        (ns->len == 1 || ns->chars[0] != '0')) {
        bool _is_idx = true;
            uint64_t _idx = 0;
        for (uint32_t _i = 0; _i < ns->len; _i++) {
            char _c = ns->chars[_i];
            if (_c < '0' || _c > '9') { _is_idx = false; break; }
            _idx = _idx * 10 + (uint64_t)(_c - '0');
        }
        if (_is_idx && _idx <= 0xFFFFFFFEULL) {
            bool _nw_len = !js_props_obj_query_writable(obj, "length", 6);
            if (_nw_len && obj.array && (uint64_t)obj.array->length <= _idx) {
                // OrdinarySet observes a false [[DefineOwnProperty]] result;
                // throwing here bypasses sloppy-assignment completion and
                // incorrectly turns a rejected non-writable length into an
                // uncaught TypeError.
                return js_define_property_reject_false_type_error(
                    "Cannot add property: array length is non-writable");
            }
        }
    }

    if (!ns || ns->len != 6 || strncmp(ns->chars, "length", 6) != 0) {
        return (Item){.item = b2it(true)};
    }

    Item val_k = js_name_item("value", 5);
    if (it2b(js_in(val_k, descriptor))) {
        Item len_val = js_get_key_default(descriptor, val_k);
        // ArraySetLength performs ToUint32(value), then a separate
        // ToNumber(value). Both conversions are observable.
        JS_ASSIGN_OR_RETURN(u32_item, js_to_number(len_val));
        TypeId u32_nt = get_type_id(u32_item);
        double u32_d = (u32_nt == LMD_TYPE_FLOAT) ? it2d(u32_item) :
                       (u32_nt == LMD_TYPE_INT) ? (double)it2i(u32_item) :
                       (u32_nt == LMD_TYPE_INT64) ? (double)it2l(u32_item) : NAN;
        uint32_t u32 = 0;
        if (isfinite(u32_d)) {
            double u32_mod = fmod(u32_d, 4294967296.0);
            if (u32_mod < 0.0) u32_mod += 4294967296.0;
            u32 = (uint32_t)u32_mod;
        }

        JS_ASSIGN_OR_RETURN(num_item, js_to_number(len_val));
        TypeId nt = get_type_id(num_item);
        double d = (nt == LMD_TYPE_FLOAT) ? it2d(num_item) :
                   (nt == LMD_TYPE_INT) ? (double)it2i(num_item) :
                   (nt == LMD_TYPE_INT64) ? (double)it2l(num_item) : NAN;
        if ((double)u32 != d) {
            return js_throw_range_error("Invalid array length");
        }
        // J39-7: ES §9.4.2.4 ArraySetLength step 16/17 — if existing
        // length is non-writable, reject any value change.
        // Writable→non-writable is allowed
        // (handled by step-7d below for the writable attribute).
        bool _nw_len = !js_props_obj_query_writable(obj, "length", 6);
        if (_nw_len && (uint32_t)obj.array->length != u32) {
            return js_define_property_reject_false_type_error("Cannot redefine property: length");
        }
        if (obj.array && (int64_t)u32 < obj.array->length &&
            js_array_has_nonconfigurable_index_from(obj, (int64_t)u32)) {
            Item wri_key_for_shrink = js_name_item("writable", 8);
            bool make_non_writable = it2b(js_in(wri_key_for_shrink, descriptor)) &&
                !js_is_truthy(js_get_key_default(descriptor, wri_key_for_shrink));
            js_array_apply_failed_length_shrink(obj, (int64_t)u32, make_non_writable);
            return js_define_property_throw_type_error(
                "Cannot shrink array length past non-configurable index");
        }
    }

    Item cfg_key = js_name_item("configurable", 12);
    if (it2b(js_in(cfg_key, descriptor)) && js_is_truthy(js_get_key_default(descriptor, cfg_key))) {
        return js_define_property_reject_false_type_error("Cannot redefine property: length configurable");
    }
    Item enum_key = js_name_item("enumerable", 10);
    if (it2b(js_in(enum_key, descriptor)) && js_is_truthy(js_get_key_default(descriptor, enum_key))) {
        return js_define_property_reject_false_type_error("Cannot redefine property: length enumerable");
    }
    Item get_key = js_name_item("get", 3);
    Item set_key = js_name_item("set", 3);
    if (it2b(js_in(get_key, descriptor)) || it2b(js_in(set_key, descriptor))) {
        return js_define_property_reject_false_type_error("Cannot redefine property: length accessor");
    }
    Item wri_key = js_name_item("writable", 8);
    if (it2b(js_in(wri_key, descriptor)) && js_is_truthy(js_get_key_default(descriptor, wri_key))) {
        bool _nw_len = !js_props_obj_query_writable(obj, "length", 6);
        if (_nw_len) {
            return js_define_property_reject_false_type_error("Cannot redefine property: length writable");
        }
    }
    return (Item){.item = b2it(true)};
}

static Item js_define_property_validate_descriptor_object(Item descriptor) {
    // v18l: TypeError if descriptor is not an object (ES5 8.10.5 ToPropertyDescriptor step 1)
    // Any object type is valid (Map, Function, Array, Element, etc.); reject primitives.
    TypeId desc_type = get_type_id(descriptor);
    // Packed numeric arrays use a distinct carrier TypeId but remain ordinary
    // ECMAScript Array objects; rejecting them breaks array descriptor objects.
    if (desc_type != LMD_TYPE_MAP && desc_type != LMD_TYPE_FUNC &&
        !js_is_js_array(descriptor) && desc_type != LMD_TYPE_ELEMENT) {
        return js_define_property_throw_type_error("Property description must be an object");
    }

    // v18l: Validate descriptor — mixed accessor+data is TypeError (ES5 8.10.5 step 9)
    Item get_k = js_name_item("get", 3);
    Item set_k = js_name_item("set", 3);
    Item val_k = js_name_item("value", 5);
    Item wri_k = js_name_item("writable", 8);
    bool has_get = it2b(js_in(get_k, descriptor));
    bool has_set = it2b(js_in(set_k, descriptor));
    bool has_val = it2b(js_in(val_k, descriptor));
    bool has_wri = it2b(js_in(wri_k, descriptor));
    if ((has_get || has_set) && (has_val || has_wri)) {
        return js_define_property_throw_type_error(
            "Invalid property descriptor. Cannot both specify accessors and a value or writable attribute");
    }
    // v18l: Non-callable getter/setter is TypeError (ES5 8.10.5 step 7.b / 8.b)
    if (has_get) {
        Item getter = js_get_key_default(descriptor, get_k);
        if (get_type_id(getter) != LMD_TYPE_UNDEFINED && !js_is_callable(getter)) {
            return js_define_property_throw_type_error("Getter must be a function");
        }
    }
    if (has_set) {
        Item setter = js_get_key_default(descriptor, set_k);
        if (get_type_id(setter) != LMD_TYPE_UNDEFINED && !js_is_callable(setter)) {
            return js_define_property_throw_type_error("Setter must be a function");
        }
    }
    return (Item){.item = b2it(true)};
}

static bool js_define_property_collect_existing_state(Item obj, Item name,
                                                      JsDefineExistingState* out_state) {
    if (!out_state) return false;
    out_state->is_new_property = !it2b(js_has_own_property(obj, name));
    out_state->has_existing_desc = false;
    out_state->existing_configurable = true;
    out_state->existing_writable = true;
    out_state->existing_accessor = false;

    if (get_type_id(obj) == LMD_TYPE_MAP && js_class_id(obj) == JS_CLASS_REGEXP &&
            get_type_id(name) == LMD_TYPE_STRING) {
        String* regexp_name = it2s(name);
        if (regexp_name && js_regexp_virtual_prop_name(
                regexp_name->chars, (int)regexp_name->len) &&
                !js_regexp_virtual_property_is_overridden(
                    obj, regexp_name->chars, (int)regexp_name->len)) {
            // RegExp flag values are native backing slots, not own ECMAScript
            // properties; defining one creates the own property that shadows
            // the inherited prototype accessor (D3.4.7).
            out_state->is_new_property = true;
            return true;
        }
    }

    if (out_state->is_new_property) {
        Item existing_desc = js_object_get_own_property_descriptor(obj, name);
        if (item_is_error(existing_desc)) return false;
        if (get_type_id(existing_desc) == LMD_TYPE_MAP) {
            out_state->is_new_property = false;
        }
    }
    if (!out_state->is_new_property) {
        Item existing_desc = js_object_get_own_property_descriptor(obj, name);
        if (item_is_error(existing_desc)) return false;
        if (get_type_id(existing_desc) == LMD_TYPE_MAP) {
            out_state->has_existing_desc = true;
            bool found = false;
            Item conf = js_map_shape_lookup_ext(existing_desc.map, "configurable", 12, &found);
            out_state->existing_configurable = found ? js_is_truthy(conf) : true;
            found = false;
            Item writable = js_map_shape_lookup_ext(existing_desc.map, "writable", 8, &found);
            out_state->existing_writable = found ? js_is_truthy(writable) : true;
            bool has_get = false;
            bool has_set = false;
            js_map_shape_lookup_ext(existing_desc.map, "get", 3, &has_get);
            js_map_shape_lookup_ext(existing_desc.map, "set", 3, &has_set);
            out_state->existing_accessor = has_get || has_set;
        }
    }
    if (out_state->is_new_property && get_type_id(obj) == LMD_TYPE_ARRAY) {
        Item nsc = js_to_string(name);
        if (get_type_id(nsc) == LMD_TYPE_STRING) {
            String* ns = it2s(nsc);
            int64_t idx = ns ? js_parse_array_index(ns->chars, (int)ns->len) : -1;
            if (idx >= 0 && obj.array && idx < obj.array->length) {
                out_state->is_new_property = false;
            }
        }
    }
    // also check accessor markers: accessor-only properties on arrays may not be detected by js_has_own_property
    if (out_state->is_new_property && get_type_id(obj) == LMD_TYPE_ARRAY) {
        Item nsc = js_to_string(name);
        if (get_type_id(nsc) == LMD_TYPE_STRING) {
            String* ns = it2s(nsc);
            if (ns && ns->len > 0 && ns->len < 200) {
                // AT-3: accessors on arrays are stored on the companion map under
                // the digit-string name with the IS_ACCESSOR shape flag (post-AT-1).
                Map* pm = js_array_props(obj.array);
                if (pm) {
                    Item pm_item = (Item){.map = pm};
                    ShapeEntry* _se = js_find_shape_entry(pm_item, ns->chars, (int)ns->len);
                    if (_se && jspd_is_accessor(_se)) out_state->is_new_property = false;
                }
            }
        }
    }
    return true;
}

static Item js_define_property_validate_array_companion_index(Item obj, Item name,
                                                              Item descriptor) {
    if (get_type_id(obj) != LMD_TYPE_ARRAY || !js_array_has_props(obj.array)) {
        return (Item){.item = b2it(true)};
    }
    Item nsc = js_to_string(name);
    if (get_type_id(nsc) != LMD_TYPE_STRING) return (Item){.item = b2it(true)};
    String* ns = it2s(nsc);
    if (!ns || ns->len <= 0 || ns->len >= 200 ||
        js_parse_array_index(ns->chars, (int)ns->len) < 0) {
        return (Item){.item = b2it(true)};
    }

    Map* pm = js_array_props(obj.array);
    Item pm_item = (Item){.map = pm};
    ShapeEntry* se = js_find_shape_entry(pm_item, ns->chars, (int)ns->len);
    bool companion_non_config = !js_props_query_configurable(pm, se, ns->chars, (int)ns->len);
    bool companion_accessor = se && jspd_is_accessor(se);

    Item cfg_key = js_name_item("configurable", 12);
    if (companion_non_config && it2b(js_in(cfg_key, descriptor)) &&
        js_is_truthy(js_get_key_default(descriptor, cfg_key))) {
        return js_define_property_reject_false_type_error("Cannot redefine property: configurable");
    }

    Item val_key_check = js_name_item("value", 5);
    Item wri_key_check = js_name_item("writable", 8);
    Item get_key_check = js_name_item("get", 3);
    Item set_key_check = js_name_item("set", 3);
    bool desc_is_data = it2b(js_in(val_key_check, descriptor)) || it2b(js_in(wri_key_check, descriptor));
    bool desc_is_accessor = it2b(js_in(get_key_check, descriptor)) || it2b(js_in(set_key_check, descriptor));
    if (companion_non_config && companion_accessor && desc_is_data) {
        return js_define_property_reject_false_type_error("Cannot redefine property: accessor to data");
    }
    if (companion_non_config && !companion_accessor && se && desc_is_accessor) {
        return js_define_property_reject_false_type_error("Cannot redefine property: data to accessor");
    }
    return (Item){.item = b2it(true)};
}

static Item js_define_property_validate_nonconfigurable_update(
    Item obj, Item name, Item descriptor, const JsDefineExistingState* state) {
    if (!state || state->is_new_property) return (Item){.item = b2it(true)};

    Item name_str_check = js_to_string(name);
    if (get_type_id(name_str_check) != LMD_TYPE_STRING) return (Item){.item = b2it(true)};
    String* ns_check = it2s(name_str_check);
    if (!ns_check || ns_check->len <= 0 || ns_check->len >= 200) return (Item){.item = b2it(true)};

    // Stage A3.3: shape-flag-first attribute query.
    bool is_non_configurable = state->has_existing_desc
        ? !state->existing_configurable
        : !js_props_obj_query_configurable(
            obj, ns_check->chars, (int)ns_check->len);

    if (!is_non_configurable) return (Item){.item = b2it(true)};

    // 7a: reject if desc.[[Configurable]] is true
    Item cfg_key = js_name_item("configurable", 12);
    if (it2b(js_in(cfg_key, descriptor))) {
        Item cfg_val = js_get_key_default(descriptor, cfg_key);
        if (js_is_truthy(cfg_val)) {
            return js_define_property_reject_false_type_error("Cannot redefine property: configurable");
        }
    }
    // 7b: reject if desc.[[Enumerable]] differs from current
    Item enum_key = js_name_item("enumerable", 10);
    if (it2b(js_in(enum_key, descriptor))) {
        Item enum_val = js_get_key_default(descriptor, enum_key);
        bool desc_enum = js_is_truthy(enum_val);
        // Stage A3.3: shape-flag-first attribute query.
        bool cur_enum = js_props_obj_query_enumerable(
            obj, ns_check->chars, (int)ns_check->len);
        if (desc_enum != cur_enum) {
            return js_define_property_reject_false_type_error("Cannot redefine property: enumerable");
        }
    }
    // Check if current is accessor or data property
    // AT-3: accessors are stored as JsAccessorPair with IS_ACCESSOR
    // shape flag (post-AT-1). Probe shape entry only.
    ShapeEntry* _se_acc_chk = js_find_shape_entry(obj, ns_check->chars, (int)ns_check->len);
    if (!_se_acc_chk && get_type_id(obj) == LMD_TYPE_ARRAY && js_array_has_props(obj.array) &&
        js_parse_array_index(ns_check->chars, (int)ns_check->len) >= 0) {
        Item companion = (Item){.map = js_array_props(obj.array)};
        _se_acc_chk = js_find_shape_entry(companion, ns_check->chars, (int)ns_check->len);
    }
    bool cur_is_accessor = state->has_existing_desc
        ? state->existing_accessor
        : (_se_acc_chk && jspd_is_accessor(_se_acc_chk));

    Item val_key_check = js_name_item("value", 5);
    Item wri_key_check = js_name_item("writable", 8);
    Item get_key_check = js_name_item("get", 3);
    Item set_key_check = js_name_item("set", 3);
    bool desc_is_data = it2b(js_in(val_key_check, descriptor)) || it2b(js_in(wri_key_check, descriptor));
    bool desc_is_accessor = it2b(js_in(get_key_check, descriptor)) || it2b(js_in(set_key_check, descriptor));

    // 7c: reject if converting between accessor and data
    if (cur_is_accessor && desc_is_data) {
        return js_define_property_reject_false_type_error("Cannot redefine property: accessor to data");
    }
    if (!cur_is_accessor && desc_is_accessor) {
        return js_define_property_reject_false_type_error("Cannot redefine property: data to accessor");
    }

    if (!cur_is_accessor) {
        // 7d: data property — check writable constraints.
        // Stage A3.3: shape-flag-first attribute query.
        bool is_non_writable = state->has_existing_desc
            ? !state->existing_writable
            : !js_props_obj_query_writable(
                obj, ns_check->chars, (int)ns_check->len);

        if (is_non_writable) {
            // reject if trying to make writable
            if (it2b(js_in(wri_key_check, descriptor))) {
                Item wri_val = js_get_key_default(descriptor, wri_key_check);
                if (js_is_truthy(wri_val)) {
                    return js_define_property_reject_false_type_error("Cannot redefine property: writable");
                }
            }
            // reject if trying to change value (SameValue per spec)
            if (it2b(js_in(val_key_check, descriptor))) {
                Item new_val = js_get_key_default(descriptor, val_key_check);
                Item cur_val = js_get_key_default(obj, name);
                if (!it2b(js_object_is(cur_val, new_val))) {
                    return js_define_property_reject_false_type_error("Cannot redefine property: value");
                }
            }
        }
    } else {
        // 7e: accessor property: reject if get/set differ from
        // the current virtual JsAccessorPair on the ShapeEntry.
        Item cur_pair_get = make_js_undefined();
        Item cur_pair_set = make_js_undefined();
        bool have_pair = false;
        if (_se_acc_chk && jspd_is_accessor(_se_acc_chk)) {
            JsAccessorPair* pair = js_shape_entry_accessor_pair(_se_acc_chk);
            if (pair) {
                cur_pair_get = (pair->getter.item != ItemNull.item) ? pair->getter : make_js_undefined();
                cur_pair_set = (pair->setter.item != ItemNull.item) ? pair->setter : make_js_undefined();
                have_pair = true;
            }
        }
        if (it2b(js_in(get_key_check, descriptor))) {
            Item new_get = js_get_key_default(descriptor, get_key_check);
            // AT-3: post-AT-1 accessors always go through IS_ACCESSOR
            // shape probe; the !have_pair branch is unreachable.
            Item cur_get = have_pair ? cur_pair_get : make_js_undefined();
            if (!it2b(js_object_is(cur_get, new_get))) {
                return js_define_property_reject_false_type_error("Cannot redefine property: getter");
            }
        }
        if (it2b(js_in(set_key_check, descriptor))) {
            Item new_set = js_get_key_default(descriptor, set_key_check);
            Item cur_set = have_pair ? cur_pair_set : make_js_undefined();
            if (!it2b(js_object_is(cur_set, new_set))) {
                return js_define_property_reject_false_type_error("Cannot redefine property: setter");
            }
        }
    }
    return (Item){.item = b2it(true)};
}

static Item js_define_property_apply_validated_descriptor(Item obj, Item name,
                                                          Item descriptor,
                                                          bool is_arguments_exotic,
                                                          bool is_new_property,
                                                          bool existing_accessor) {
    // Stage A2.4: route storage through unified kernel
    // `js_define_own_property_from_descriptor` (in js_props.cpp).
    //
    // The kernel performs all storage writes:
    //   - Accessor: install via the IS_ACCESSOR chokepoint (`js_define_accessor_partial`).
    //               It replaces any physical data field with a virtual descriptor.
    //   - Data: clears IS_ACCESSOR shape flag if previously accessor and tracks
    //           was_accessor.
    //   - Attribute flags: write inverse ShapeEntry bits from HAS_* fields;
    //     new-property defaults to non-* (ES §6.2.5.5).
    //   - For new data property OR accessor→data conversion without explicit
    //     `writable`, default to non-writable.
    //
    // Sparse array accessor hole-fill is also owned by the descriptor write
    // kernel, so this helper is now validation-to-descriptor glue only.

    // ToPropertyKey already returned a canonical Symbol record; ToString
    // would rebuild its diagnostic spelling and define a different property.
    JS_ASSIGN_OR_RETURN(nm, get_type_id(name) == LMD_TYPE_STRING ? name : js_to_string(name));
    if (get_type_id(nm) != LMD_TYPE_STRING) return js_status_ok();
    String* nm_s = it2s(nm);
    if (!nm_s || nm_s->len > (uint32_t)INT_MAX) return js_status_ok();
    const char* nm_chars = nm_s->chars;
    int nm_len = (int)nm_s->len;

    JsPropertyDescriptor pd;
    JS_ASSIGN_OR_RETURN(descriptor_status, js_descriptor_from_object(descriptor, &pd));

    // lazy intrinsic data fields need materialization; accessor updates must never call their getter.
    if (!existing_accessor && get_type_id(obj) == LMD_TYPE_FUNC &&
        ((nm_len == 6 && strncmp(nm_chars, "length", 6) == 0) ||
         (nm_len == 4 && strncmp(nm_chars, "name", 4) == 0) ||
         (nm_len == 9 && strncmp(nm_chars, "prototype", 9) == 0)) &&
        (pd.flags & (JS_PD_HAS_VALUE | JS_PD_HAS_GET | JS_PD_HAS_SET)) == 0) {
        pd.value = js_get_key_default(obj, name);
        if (item_is_error(pd.value)) return pd.value;
        pd.flags |= JS_PD_HAS_VALUE;
    }

    Item define_target = obj;
    if (is_arguments_exotic && nm_len == 6 && strncmp(nm_chars, "length", 6) == 0) {
        define_target = (Item){.map = js_array_props(obj.array)};
    }
    if (property_key_requires_identity(nm_s)) {
        return js_define_own_property_from_descriptor_name_id(define_target,
            property_key_id(nm_s), &pd,
            is_new_property, existing_accessor);
    } else {
        return js_define_own_property_from_descriptor(define_target, nm_chars, nm_len, &pd,
            is_new_property, existing_accessor);
    }
}

// ES2020 §9.1.6.3 ValidateAndApplyPropertyDescriptor
static Item ValidateAndApplyPropertyDescriptor(Item obj, Item name, Item descriptor) {
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "defineProperty"));
    if (obj.item == 0) return obj;
    // Convert at the ECMAScript boundary, then lower only this ordinary
    // descriptor application to the NameId-backed shape key.
    TypeId name_type = get_type_id(name);
    if (name_type != LMD_TYPE_STRING) {
        JS_ASSIGN_OR_RETURN_INTO(name, js_to_property_key(name));
    }
    Item storage_name = js_property_storage_key(name);
    if (storage_name.item == ItemNull.item && js_key_is_symbol(name)) {
        return ItemError;
    }
    name = storage_name;

    bool is_arguments_exotic = js_is_arguments_exotic_array(obj);
    JS_ASSIGN_OR_RETURN(array_validation, js_define_property_validate_array_exotic(
            obj, name, descriptor, is_arguments_exotic));
    if (!it2b(array_validation)) {
        return obj;
    }

    JS_ASSIGN_OR_RETURN(descriptor_validation, js_define_property_validate_descriptor_object(descriptor));
    if (!it2b(descriptor_validation)) return obj;
    JsDefineExistingState existing_state;
    if (!js_define_property_collect_existing_state(obj, name, &existing_state)) return obj;

    JS_ASSIGN_OR_RETURN(companion_validation, js_define_property_validate_array_companion_index(obj, name, descriptor));
    if (!it2b(companion_validation)) {
        return obj;
    }

    JS_ASSIGN_OR_RETURN(nonconfig_validation, js_define_property_validate_nonconfigurable_update(
            obj, name, descriptor, &existing_state));
    if (!it2b(nonconfig_validation)) {
        return obj;
    }

    JS_RETURN_IF_ERROR(js_define_property_apply_validated_descriptor(
        obj, name, descriptor, is_arguments_exotic, existing_state.is_new_property,
        existing_state.existing_accessor));
    return obj;
}

// v24: strict mode flag from js_runtime.cpp

// forward declarations
static bool js_is_symbol_item(Item item);

static bool js_ta_numeric_index_to_int(double numeric_index, bool is_negative_zero, int* out_index) {
    if (is_negative_zero || !isfinite(numeric_index)) return false;
    double int_part = floor(numeric_index);
    if (int_part != numeric_index || numeric_index < 0) return false;
    if (numeric_index > (double)INT32_MAX) return false;
    if (out_index) *out_index = (int)numeric_index;
    return true;
}

bool js_ta_define_own_numeric_index(Item obj, Item key, Item desc,
                                           bool* handled, Item* out_error) {
    if (handled) *handled = false;
    if (out_error) *out_error = js_status_ok();
    if (get_type_id(obj) != LMD_TYPE_MAP || !js_object_has_class(obj, JS_CLASS_TYPED_ARRAY)) return false;
    double numeric_index = 0;
    bool is_negative_zero = false;
    if (!js_ta_key_canonical_numeric(key, &numeric_index, &is_negative_zero)) return false;
    if (handled) *handled = true;

    JsPropertyDescriptor pd = {};
    Item descriptor_status = js_descriptor_from_object(desc, &pd);
    if (item_is_error(descriptor_status)) {
        if (out_error) *out_error = descriptor_status;
        return false;
    }

    int idx = -1;
    if (!js_ta_numeric_index_valid(obj, numeric_index, is_negative_zero, NULL) ||
        !js_ta_numeric_index_to_int(numeric_index, is_negative_zero, &idx)) {
        return false;
    }
    if (js_pd_is_accessor(&pd)) return false;
    if ((pd.flags & JS_PD_HAS_CONFIGURABLE) && !js_pd_is_configurable(&pd)) return false;
    if ((pd.flags & JS_PD_HAS_ENUMERABLE) && ((pd.flags & JS_PD_ENUMERABLE) == 0)) return false;
    if ((pd.flags & JS_PD_HAS_WRITABLE) && ((pd.flags & JS_PD_WRITABLE) == 0)) return false;
    if (pd.flags & JS_PD_HAS_VALUE) {
        Item set_result = js_typed_array_set(obj, (Item){.item = i2it(idx)}, pd.value);
        if (item_is_error(set_result)) {
            // Integer-indexed DefineOwnProperty must preserve a throwing numeric
            // conversion instead of replacing it with the generic TypeError.
            if (out_error) *out_error = set_result;
            return false;
        }
    }
    return true;
}

#ifdef __APPLE__
#include <mach/mach_time.h>
#include <mach/mach.h>
#include <mach/task_info.h>
#endif
JS_FORWARD_STATIC_EXPRESSION(bool, js_regexp_virtual_prop_name, (const char* name, int len), ((len == 6 && (strncmp(name, "source", 6) == 0 || strncmp(name, "global", 6) == 0 || strncmp(name, "dotAll", 6) == 0 || strncmp(name, "sticky", 6) == 0)) || (len == 5 && strncmp(name, "flags", 5) == 0) || (len == 10 && strncmp(name, "ignoreCase", 10) == 0) || (len == 9 && strncmp(name, "multiline", 9) == 0) || (len == 7 && strncmp(name, "unicode", 7) == 0) || (len == 11 && strncmp(name, "unicodeSets", 11) == 0)))

extern "C" void js_mark_own_proto_property(Item object);
Map* js_resolve_object_prototype();

// forward declaration for builtin method check helper

// v18l: helper to throw TypeError if argument is not an object (ES5 §15.2.3.*)
static Item js_require_object_type(Item arg, const char* method_name) {
    if (js_is_object_value(arg))
        return js_status_ok();
    Item type_name = js_name_item("TypeError");
    char msg[128];
    snprintf(msg, sizeof(msg), "Object.%s called on non-object", method_name);
    Item msg_item = js_name_item(msg, strlen(msg));
    Item error = js_new_error_with_name(type_name, msg_item);
    return js_throw_value(error);
}

bool js_property_ops_has_property(Item object, Item key, TypeId type, Item* out_result) {
    if (is_virtual_container_type_id(type) &&
            js_host_object_has_property(object, key, out_result)) {
        return true;
    }
    if (js_is_proxy(object)) {
        *out_result = js_proxy_trap_has(object, key);
        return true;
    }
    if (type == LMD_TYPE_MAP && js_object_has_class(object, JS_CLASS_TYPED_ARRAY)) {
        double numeric_index = 0;
        bool is_negative_zero = false;
        if (js_ta_key_canonical_numeric(key, &numeric_index, &is_negative_zero)) {
            bool valid_index = js_ta_numeric_index_valid(object, numeric_index, is_negative_zero, NULL);
            *out_result = (Item){.item = b2it(valid_index)};
            return true;
        }
    }
    if (type == LMD_TYPE_MAP && js_class_id(object) == JS_CLASS_STRING) {
        Item prop_key = js_to_property_key(key);
        if (get_type_id(prop_key) == LMD_TYPE_STRING) {
            String* ks = it2s(prop_key);
            if (ks && ks->len == 6 && memcmp(ks->chars, "length", 6) == 0) {
                *out_result = (Item){.item = b2it(true)};
                return true;
            }
            if (ks && ks->len > 0) {
                bool all_digits = true;
                int64_t idx = 0;
                for (int i = 0; i < (int)ks->len; i++) {
                    if (ks->chars[i] < '0' || ks->chars[i] > '9') {
                        all_digits = false;
                        break;
                    }
                    idx = idx * 10 + (ks->chars[i] - '0');
                }
                if (all_digits && (ks->len == 1 || ks->chars[0] != '0')) {
                    bool own_pv = false;
                    Item pv = js_map_shape_lookup_ext(object.map, "__primitiveValue__", 18, &own_pv);
                    if (own_pv && get_type_id(pv) == LMD_TYPE_STRING) {
                        String* pv_s = it2s(pv);
                        if (pv_s && idx >= 0 && idx < (int64_t)pv_s->len) {
                            *out_result = (Item){.item = b2it(true)};
                            return true;
                        }
                    }
                }
            }
        }
    }
    return false;
}

bool js_property_ops_delete_property(Item obj, Item key, Item* out_result) {
    if (is_virtual_container_type_id(get_type_id(obj)) &&
        js_host_object_delete_property(obj, key, out_result)) {
        return true;
    }
    if (js_is_proxy(obj)) {
        *out_result = js_proxy_trap_delete(obj, key);
        return true;
    }
    if (get_type_id(obj) == LMD_TYPE_MAP && js_object_has_class(obj, JS_CLASS_TYPED_ARRAY)) {
            double numeric_index = 0;
            bool is_negative_zero = false;
            if (js_ta_key_canonical_numeric(key, &numeric_index, &is_negative_zero)) {
            bool valid_index = js_ta_numeric_index_valid(obj, numeric_index, is_negative_zero, NULL);
            // [[Delete]] reports the completion; strict delete converts a
            // false result at its caller, so this exotic adapter must not
            // consult ambient policy while checking the index.
            *out_result = (Item){.item = b2it(!valid_index)};
            return true;
        }
    }
    return false;
}

static bool js_is_engine_internal_enumeration_key(const char* name, int name_len);

bool js_property_ops_own_keys(Item object, Item* out_result) {
    JS_ROOTS(roots, owner, object, output, ItemNull);
    if (is_virtual_container_type_id(get_type_id(object)) &&
        js_host_object_own_property_names(object, out_result)) {
        return true;
    }
    if (js_is_proxy(object)) {
        *out_result = js_proxy_trap_own_keys(object);
        return true;
    }
    if (get_type_id(object) == LMD_TYPE_MAP &&
        js_object_has_class(object, JS_CLASS_TYPED_ARRAY)) {
        Map* m = object.map;
        Item result = js_array_new(0);
        output.set(result);
        int len = js_typed_array_length(object);
        for (int i = 0; i < len; i++) {
            String* name = js_property_index_name(i);
            if (!name) return false;
            js_array_push(result, (Item){.item = s2it(name)});
        }
        TypeMap* tm = (TypeMap*)m->type;
        ShapeEntry* e = tm ? tm->shape : NULL;
        while (e) {
            // string keys precede Symbols; the final pass retains Symbol identity.
            if (e->key_kind != NAME_KEY_STRING) {
                e = typemap_next_field(tm, e);
                continue;
            }
            const char* s = e->name->str;
            int slen = (int)e->name->length;
            if (js_is_engine_internal_enumeration_key(s, slen)) { e = typemap_next_field(tm, e); continue; }
            JsShapeSlotStatus status = js_own_shape_slot_status(object, s, slen, NULL, NULL);
            if (status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR) { e = typemap_next_field(tm, e); continue; }
            Item key_item = js_name_item(s, slen);
            double numeric_index = 0;
            bool is_negative_zero = false;
            if (js_ta_key_canonical_numeric(key_item, &numeric_index, &is_negative_zero)) {
                e = typemap_next_field(tm, e);
                continue;
            }
            js_array_push(result, key_item);
            e = typemap_next_field(tm, e);
        }
        js_collect_own_symbol_keys_from_map(result, object.map);
        *out_result = result;
        return true;
    }
    return false;
}

static Item js_make_data_descriptor(Item value, bool writable, bool enumerable,
                                    bool configurable);

bool js_property_ops_own_property_descriptor(Item obj, Item name,
                                                  String* name_str, TypeId type,
                                                  Item* out_result) {
    if (js_is_proxy(obj)) {
        *out_result = js_proxy_trap_get_own_property_descriptor(obj, name);
        return true;
    }
    if (is_virtual_container_type_id(type) &&
        js_host_object_own_property_descriptor(obj, name, out_result)) {
        return true;
    }
    if (type == LMD_TYPE_MAP && js_object_has_class(obj, JS_CLASS_TYPED_ARRAY)) {
        double numeric_index = 0;
        bool is_negative_zero = false;
        if (js_ta_key_canonical_numeric(name, &numeric_index, &is_negative_zero)) {
            int idx = 0;
            if (!js_ta_numeric_index_valid(obj, numeric_index, is_negative_zero, NULL) ||
                !js_ta_numeric_index_to_int(numeric_index, is_negative_zero, &idx)) {
                *out_result = make_js_undefined();
                return true;
            }
            Item value = js_typed_array_get(obj, (Item){.item = i2it(idx)});
            if (value.item == ITEM_NULL) {
                *out_result = make_js_undefined();
                return true;
            }
            *out_result = js_make_data_descriptor(value, true, true, true);
            return true;
        }
    }
    (void)name_str;
    return false;
}

// =============================================================================
// Process I/O
// =============================================================================
JS_FORWARD_STATIC_EXPRESSION(Item, js_process_stdio_key, (const char* key, int len), (js_name_item(key, len)))

static Item js_process_stdio_write(Item str_item, FILE* stream) {
    // A host may reserve stdout for a machine protocol; page output remains
    // observable on stderr without corrupting that protocol.
    if (stream == stdout && js_host_hooks_redirect_stdout_to_stderr()) stream = stderr;
    TypeId type = get_type_id(str_item);
    if (type == LMD_TYPE_STRING) {
        String* s = it2s(str_item);
        if (s && s->len > 0) {
            fwrite(s->chars, 1, s->len, stream);
            fflush(stream);
        }
    } else {
        Item str = js_to_string(str_item);
        String* s = it2s(str);
        if (s && s->len > 0) {
            fwrite(s->chars, 1, s->len, stream);
            fflush(stream);
        }
    }
    return (Item){.item = ITEM_TRUE};
}
JS_FORWARD_ITEM(js_process_stdout_write, (Item str_item), js_process_stdio_write, (str_item, stdout))

// process.stderr.write(string) — writes to stderr (fd 2)
JS_FORWARD_ITEM(js_process_stderr_write, (Item str_item), js_process_stdio_write, (str_item, stderr))

// process.stdin.read() — read a line from stdin
extern "C" Item js_process_stdin_read(void) {
    char buf[4096];
    if (fgets(buf, sizeof(buf), stdin) == NULL) {
        return ItemNull;
    }
    int len = (int)strlen(buf);
    String* s = heap_create_name(buf, (size_t)len);
    return (Item){.item = s2it(s)};
}
JS_FORWARD_ITEM(js_process_stdin_destroy, (void), make_js_undefined, ())

extern "C" Item js_process_stdin_setRawMode(Item mode_item) {
    return make_js_undefined();
}

static void js_process_stdin_add_listener(Item self, const char* event_name,
                                          int event_len, Item callback) {
    Item key = event_len == 4 && memcmp(event_name, "data", 4) == 0
        ? js_process_stdio_key("__stdin_data__", 14)
        : js_process_stdio_key("__stdin_end__", 13);
    Item existing = js_get_key_default(self, key);
    if (get_type_id(existing) != LMD_TYPE_ARRAY) {
        existing = js_array_new(0);
        js_set_key_default(self, key, existing);
    }
    js_array_push(existing, callback);
}

static Item js_process_stdin_emit_list(Item listeners, Item arg, bool has_arg) {
    if (get_type_id(listeners) != LMD_TYPE_ARRAY) return ItemNull;
    JS_ARRAY_FOREACH(cb, listeners) {
        if (!js_is_callable(cb)) continue;
        // callback exceptions are returned by the call ABI; callers own the
        // returned lane and must stop dispatch before invoking later listeners.
        JS_ASSIGN_OR_RETURN(callback_result, has_arg
            ? js_call_function(cb, make_js_undefined(), &arg, 1)
            : js_call_function(cb, make_js_undefined(), NULL, 0));
    }
    return ItemNull;
}

static Item js_process_stdin_drain(Item self, Item dest, bool pipe_to_dest) {
    Item drained_key = js_process_stdio_key("__stdin_drained__", 17);
    Item drained = js_get_key_default(self, drained_key);
    if (get_type_id(drained) == LMD_TYPE_BOOL && it2b(drained)) return ItemNull;
    js_set_key_default(self, drained_key, (Item){.item = b2it(true)});

    Item data_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_data__", 14));
    Item end_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_end__", 13));
    Item write_fn = pipe_to_dest
        ? js_get_key_default(dest, js_process_stdio_key("write", 5))
        : make_js_undefined();

    char buf[65536];
    while (true) {
        size_t nread = fread(buf, 1, sizeof(buf), stdin);
        if (nread > 0) {
            if (pipe_to_dest && js_is_callable(write_fn)) {
                Item chunk_str = js_name_item(buf, nread);
                JS_ASSIGN_OR_RETURN(write_result, js_call_function(write_fn, dest, &chunk_str, 1));
            }
            if (get_type_id(data_listeners) == LMD_TYPE_ARRAY) {
                Item chunk = js_buffer_from_bytes(buf, (int)nread);
                JS_ASSIGN_OR_RETURN(emit_result, js_process_stdin_emit_list(data_listeners, chunk, true));
            }
        }
        if (nread < sizeof(buf)) break;
    }
    return js_process_stdin_emit_list(end_listeners, make_js_undefined(), false);
}

extern "C" Item js_process_stdin_on(Item event_item, Item callback) {
    Item self = js_get_this();
    if (!js_is_callable(callback)) return self;
    if (js_string_equals(event_item, "data")) {
        js_process_stdin_add_listener(self, "data", 4, callback);
    } else if (js_string_equals(event_item, "end")) {
        js_process_stdin_add_listener(self, "end", 3, callback);
    } else {
        return self;
    }

    Item data_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_data__", 14));
    Item end_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_end__", 13));
    if (!isatty(0) && get_type_id(data_listeners) == LMD_TYPE_ARRAY &&
        get_type_id(end_listeners) == LMD_TYPE_ARRAY) {
        // Non-TTY child stdin has no libuv reader yet; drain after data/end
        // listeners are present so short child processes do not exit early.
        JS_ASSIGN_OR_RETURN(drain_result, js_process_stdin_drain(self, make_js_undefined(), false));
    }
    return self;
}
JS_FORWARD_ITEM(js_process_stdin_resume, (void), js_get_this, ())
JS_FORWARD_ITEM(js_process_stdin_pause, (void), js_get_this, ())

extern "C" Item js_process_stdin_pipe(Item dest) {
    Item self = js_get_this();
    if (!isatty(0)) {
        JS_ASSIGN_OR_RETURN(drain_result, js_process_stdin_drain(self, dest, true));
    }
    return dest;
}

// Performance time is realm semantics, not thread semantics: browser document
// callbacks can share a worker thread while retaining distinct time origins.
JS_FORWARD_STATIC_EXPRESSION(JsPerformanceState*, js_performance_state, (void),
    js_active_runtime_state ? &js_runtime_state.performance : NULL)

extern "C" double js_performance_monotonic_now_ms(void) {
    JsPerformanceState* state = js_performance_state();
    if (state && state->frame_clock_active) return state->frame_clock_ms;
    if (state && state->virtual_clock_enabled) return state->virtual_clock_ms;
#ifdef __APPLE__
    static mach_timebase_info_data_t timebase = {0, 0};
    if (timebase.denom == 0) {
        mach_timebase_info(&timebase);
    }
    uint64_t ticks = mach_absolute_time();
    double ns = (double)ticks * (double)timebase.numer / (double)timebase.denom;
    return ns / 1e6;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
#endif
}

extern "C" void js_performance_virtual_clock_set(bool enabled, double monotonic_ms) {
    // Headless timers, rAF timestamps, performance.now(), and Date.now() must
    // observe one clock or animation libraries make wall-clock-dependent progress.
    JsPerformanceState* state = js_performance_state();
    if (!state) return;
    state->virtual_clock_enabled = enabled;
    state->virtual_clock_ms = monotonic_ms >= 0.0 ? monotonic_ms : 0.0;
}

extern "C" void js_performance_frame_clock_begin(double monotonic_ms) {
    JsPerformanceState* state = js_performance_state();
    if (!state) return;
    state->frame_clock_ms = monotonic_ms;
    state->frame_clock_active = true;
}

extern "C" void js_performance_frame_clock_end(void) {
    JsPerformanceState* state = js_performance_state();
    if (state) state->frame_clock_active = false;
}

static double js_performance_epoch_now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

static void js_performance_ensure_origin(void) {
    JsPerformanceState* state = js_performance_state();
    if (!state || state->origin_epoch == js_heap_epoch) return;
    // A heap epoch represents an isolated script/document; capturing both
    // clocks together keeps timeOrigin + now() consistent with Date.now().
    state->origin_monotonic_ms = js_performance_monotonic_now_ms();
    state->origin_epoch_ms = js_performance_epoch_now_ms();
    // virtual zero stays frozen until a host turn; use Date's epoch precision
    // so rounding cannot put its timestamp before the same clock's origin.
    if (state->virtual_clock_enabled)
        state->origin_epoch_ms = js_date_time_clip(state->origin_epoch_ms);
    state->origin_epoch = js_heap_epoch;
}

extern "C" double js_performance_monotonic_to_relative(double monotonic_ms) {
    js_performance_ensure_origin();
    JsPerformanceState* state = js_performance_state();
    return state ? monotonic_ms - state->origin_monotonic_ms : monotonic_ms;
}
extern "C" double js_performance_now_ms(void) {
    // capture the origin before sampling now, including lazy fallback entry.
    js_performance_ensure_origin();
    return js_performance_monotonic_to_relative(js_performance_monotonic_now_ms());
}

extern "C" double js_performance_time_origin_ms(void) {
    js_performance_ensure_origin();
    JsPerformanceState* state = js_performance_state();
    return state ? state->origin_epoch_ms : js_performance_epoch_now_ms();
}
JS_FORWARD_ITEM(js_performance_now, (void), push_d, (js_performance_now_ms()))

static JsPerformanceState* js_performance_resources(void) {
    JsPerformanceState* state = js_performance_state();
    if (!state || !js_root_vector_ensure_registered(state)) return nullptr;
    if (state->resource_epoch != js_heap_epoch) {
        // heap replacement retires the old document's entries and overflow task.
        state->resource_epoch = js_heap_epoch;
        state->resource_limit = 250;
        state->resource_full_pending = false;
        state->observer_task_pending = false;
    }
    if (get_type_id(state->resource_entries) != LMD_TYPE_ARRAY)
        state->resource_entries = js_array_new(0);
    if (get_type_id(state->resource_secondary) != LMD_TYPE_ARRAY)
        state->resource_secondary = js_array_new(0);
    if (get_type_id(state->resource_observers) != LMD_TYPE_ARRAY)
        state->resource_observers = js_array_new(0);
    if (get_type_id(state->user_entries) != LMD_TYPE_ARRAY)
        state->user_entries = js_array_new(0);
    return state;
}

// private records preserve timing metadata when public properties are shadowed.
enum JsTimingField { TIMING_NAME, TIMING_TYPE, TIMING_START, TIMING_DURATION, TIMING_DETAIL, TIMING_FIELDS,
    TIMING_INITIATOR = TIMING_FIELDS, TIMING_FETCH_START, TIMING_RESPONSE_END, TIMING_RESOURCE_FIELDS };
static const char* const js_timing_fields[] = {"name", "entryType", "startTime", "duration", "detail",
    "initiatorType", "fetchStart", "responseEnd"};
static Item js_performance_insert_entry(Item buffer, Item entry);
static void js_performance_observer_enqueue(Item entry);

static Item js_timing_record(Item receiver, int required_class = 0) {
    JsClass cls = js_class_id(receiver);
    if ((cls != JS_CLASS_PERFORMANCE_MARK && cls != JS_CLASS_PERFORMANCE_MEASURE &&
            cls != JS_CLASS_PERFORMANCE_RESOURCE_TIMING) ||
            (required_class && cls != required_class))
        return js_throw_type_error("Illegal PerformanceEntry receiver");
    return js_native_private_array_state(receiver, cls,
        cls == JS_CLASS_PERFORMANCE_RESOURCE_TIMING ? TIMING_RESOURCE_FIELDS : TIMING_FIELDS,
        "Illegal PerformanceEntry receiver");
}

static Item js_timing_value(Item entry, int field) {
    JsClass cls = js_class_id(entry);
    if (cls == JS_CLASS_PERFORMANCE_MARK || cls == JS_CLASS_PERFORMANCE_MEASURE ||
            cls == JS_CLASS_PERFORMANCE_RESOURCE_TIMING) {
        RootFrame roots(1);
        Rooted<Item> record(roots, js_timing_record(entry));
        JS_RETURN_IF_ERROR(record.get());
        return js_elements_get_int(record.get(), field);
    }
    return js_get_key_cstr(entry, js_timing_fields[field]);
}

static Item js_timing_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    uintptr_t bits = js_fn_native((JsFunction*)callee.function)->target.bits;
    RootFrame roots(1);
    Rooted<Item> record(roots, js_timing_record(receiver, (int)(bits >> 8)));
    JS_RETURN_IF_ERROR(record.get());
    return js_elements_get_int(record.get(), bits & 255);
}

static Item js_timing_to_json(Item callee, Item receiver, Item*, int, uint64_t*) {
    RootFrame roots(3);
    bool resource = js_fn_native((JsFunction*)callee.function)->target.bits != 0;
    Rooted<Item> record(roots, js_timing_record(receiver,
        resource ? JS_CLASS_PERFORMANCE_RESOURCE_TIMING : 0)), result(roots, ItemNull), value(roots, ItemNull);
    JS_RETURN_IF_ERROR(record.get());
    result.set(js_new_object());
    for (int i = 0; i < (resource ? TIMING_RESOURCE_FIELDS : TIMING_DETAIL); i++) {
        if (i == TIMING_DETAIL) continue;
        value.set(js_elements_get_int(record.get(), i));
        JS_RETURN_IF_ERROR(js_create_data_property(result.get(), js_name_item(js_timing_fields[i]), value.get()));
    }
    return result.get();
}

static Item js_timing_new(bool mark, Item name, double start, double duration, Item detail) {
    RootFrame roots(7);
    Rooted<Item> label(roots, name), data(roots, detail), record(roots, ItemNull), value(roots, ItemNull);
    JsPerformanceState* state = js_performance_resources();
    Rooted<Item> constructor(roots, mark ? state->mark_constructor : state->measure_constructor);
    Rooted<Item> key(roots, js_private_key_for_class(constructor.get(), js_name_item("#UserTiming")));
    JS_RETURN_IF_ERROR(key.get());
    data.set(get_type_id(data.get()) == LMD_TYPE_UNDEFINED ? ItemNull : js_structuredClone(data.get()));
    JS_RETURN_IF_ERROR(data.get());
    record.set(js_array_new(0));
    js_set_prototype(record.get(), ItemNull);
    JS_RETURN_IF_ERROR(js_array_push(record.get(), label.get()));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), js_name_item(mark ? "mark" : "measure")));
    value.set(push_d(start)); JS_RETURN_IF_ERROR(js_array_push(record.get(), value.get()));
    value.set(push_d(duration)); JS_RETURN_IF_ERROR(js_array_push(record.get(), value.get()));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), data.get()));
    value.set(js_get_key_cstr(constructor.get(), "prototype"));
    Rooted<Item> result(roots, js_native_private_array_object(mark ? JS_CLASS_PERFORMANCE_MARK :
        JS_CLASS_PERFORMANCE_MEASURE, key.get(), record.get(), value.get()));
    return result.get();
}

static int js_timing_navigation_field(Item name) {
    static const char* const fields[] = {
        "navigationStart", "unloadEventStart", "unloadEventEnd", "redirectStart", "redirectEnd",
        "fetchStart", "domainLookupStart", "domainLookupEnd", "connectStart", "connectEnd",
        "secureConnectionStart", "requestStart", "responseStart", "responseEnd", "domLoading",
        "domInteractive", "domContentLoadedEventStart", "domContentLoadedEventEnd", "domComplete",
        "loadEventStart", "loadEventEnd"
    };
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++)
        if (js_string_equals(name, fields[i])) return (int)i;
    return -1;
}

static Item js_timing_timestamp(Item value, bool allow_name, double* out) {
    RootFrame roots(2);
    Rooted<Item> input(roots, value), entry(roots, ItemNull);
    TypeId type = get_type_id(input.get());
    if (!allow_name || type == LMD_TYPE_INT || type == LMD_TYPE_INT64 || type == LMD_TYPE_FLOAT) {
        input.set(js_to_number(input.get())); JS_RETURN_IF_ERROR(input.get());
        item_try_to_double(input.get(), out);
        if (!isfinite(*out)) return js_throw_type_error("Timing timestamps must be finite");
        if (*out < 0) return js_throw_type_error("Timing timestamps must be nonnegative");
        return ItemNull;
    }
    input.set(js_to_string(input.get())); JS_RETURN_IF_ERROR(input.get());
    int navigation_field = js_timing_navigation_field(input.get());
    if (navigation_field >= 0) {
        if (!dom_get_document()) return js_throw_type_error("Navigation timing requires a Window realm");
        // user timing defines the navigation origin as zero, without requiring a user mark.
        if (navigation_field == 0) { *out = 0; return ItemNull; }
        // other legacy navigation timestamps are not recorded by this host.
        return js_throw_value(js_domexception_new(js_name_item("The navigation timestamp is unavailable"),
            js_name_item("InvalidAccessError")));
    }
    JsPerformanceState* state = js_performance_resources();
    // the buffer is chronological; equal timestamps preserve insertion order.
    for (int64_t i = js_array_length(state->user_entries); i > 0; i--) {
        entry.set(js_elements_get_int(state->user_entries, i - 1));
        if (js_class_id(entry.get()) == JS_CLASS_PERFORMANCE_MARK &&
                it2b(js_strict_equal(input.get(), js_timing_value(entry.get(), TIMING_NAME)))) {
            item_try_to_double(js_timing_value(entry.get(), TIMING_START), out);
            return ItemNull;
        }
    }
    return js_throw_value(js_domexception_new(js_name_item("The requested mark does not exist"), js_name_item("SyntaxError")));
}

static Item js_performance_mark_construct(Item, Item* args, int argc, Item target, uint64_t*) {
    if (!argc) return js_throw_type_error("PerformanceMark requires a name");
    RootFrame roots(5);
    Rooted<Item> name(roots, args[0]), options(roots, argc > 1 ? args[1] : make_js_undefined());
    Rooted<Item> detail(roots, ItemNull), value(roots, ItemNull), new_target(roots, target);
    name.set(js_to_string(name.get())); JS_RETURN_IF_ERROR(name.get());
    if (dom_get_document() && js_timing_navigation_field(name.get()) >= 0)
        return js_throw_value(js_domexception_new(js_name_item("Navigation timing names are reserved"),
            js_name_item("SyntaxError")));
    double start = js_performance_now_ms();
    if (get_type_id(options.get()) != LMD_TYPE_UNDEFINED && get_type_id(options.get()) != LMD_TYPE_NULL) {
        if (!js_is_object_value(options.get())) return js_throw_type_error("PerformanceMark options must be an object");
        detail.set(js_get_key_cstr(options.get(), "detail")); JS_RETURN_IF_ERROR(detail.get());
        value.set(js_get_key_cstr(options.get(), "startTime")); JS_RETURN_IF_ERROR(value.get());
        if (get_type_id(value.get()) != LMD_TYPE_UNDEFINED)
            JS_RETURN_IF_ERROR(js_timing_timestamp(value.get(), false, &start));
    }
    value.set(js_timing_new(true, name.get(), start, 0, detail.get()));
    JS_RETURN_IF_ERROR(value.get());
    return js_apply_constructed_default_prototype(value.get(), new_target.get(), JS_CLASS_OBJECT);
}

static Item js_performance_mark(Item receiver, Item* args, int argc) {
    if (!js_performance_is_target(receiver)) return js_throw_type_error("mark requires a Performance receiver");
    RootFrame roots(1);
    JsPerformanceState* state = js_performance_resources();
    Rooted<Item> entry(roots, js_construct_value(state->mark_constructor, args, argc,
        state->mark_constructor, nullptr, false));
    JS_RETURN_IF_ERROR(entry.get());
    JS_RETURN_IF_ERROR(js_performance_insert_entry(state->user_entries, entry.get()));
    js_performance_observer_enqueue(entry.get());
    return entry.get();
}

static Item js_performance_measure(Item receiver, Item* args, int argc) {
    if (!js_performance_is_target(receiver) || !argc)
        return js_throw_type_error("measure requires a Performance receiver and a name");
    RootFrame roots(7);
    Rooted<Item> name(roots, args[0]), options(roots, argc > 1 ? args[1] : make_js_undefined());
    Rooted<Item> start_value(roots, make_js_undefined()), end_value(roots, make_js_undefined());
    Rooted<Item> duration_value(roots, make_js_undefined()), detail(roots, make_js_undefined()), entry(roots, ItemNull);
    name.set(js_to_string(name.get())); JS_RETURN_IF_ERROR(name.get());
    bool dictionary = js_is_object_value(options.get()) || get_type_id(options.get()) == LMD_TYPE_NULL;
    if (dictionary && get_type_id(options.get()) != LMD_TYPE_NULL) {
        detail.set(js_get_key_cstr(options.get(), "detail")); JS_RETURN_IF_ERROR(detail.get());
        duration_value.set(js_get_key_cstr(options.get(), "duration")); JS_RETURN_IF_ERROR(duration_value.get());
        end_value.set(js_get_key_cstr(options.get(), "end")); JS_RETURN_IF_ERROR(end_value.get());
        start_value.set(js_get_key_cstr(options.get(), "start")); JS_RETURN_IF_ERROR(start_value.get());
    } else if (!dictionary && argc > 1 && get_type_id(options.get()) != LMD_TYPE_UNDEFINED) {
        start_value.set(js_to_string(options.get())); JS_RETURN_IF_ERROR(start_value.get());
    }
    bool has_start = get_type_id(start_value.get()) != LMD_TYPE_UNDEFINED;
    bool has_end = get_type_id(end_value.get()) != LMD_TYPE_UNDEFINED;
    bool has_duration = get_type_id(duration_value.get()) != LMD_TYPE_UNDEFINED;
    bool populated = has_start || has_end || has_duration || get_type_id(detail.get()) != LMD_TYPE_UNDEFINED;
    if (dictionary && populated && ((argc > 2) || (!has_start && !has_end) ||
            (has_start && has_end && has_duration))) return js_throw_type_error("Invalid measure options");
    double start = 0, end = js_performance_now_ms(), duration = 0;
    if (argc > 2) {
        end_value.set(js_to_string(args[2])); JS_RETURN_IF_ERROR(end_value.get()); has_end = true;
    }
    if (has_end) JS_RETURN_IF_ERROR(js_timing_timestamp(end_value.get(), true, &end));
    if (has_start) JS_RETURN_IF_ERROR(js_timing_timestamp(start_value.get(), true, &start));
    if (has_duration) {
        JS_RETURN_IF_ERROR(js_timing_timestamp(duration_value.get(), false, &duration));
        if (has_start) end = start + duration; else start = end - duration;
    }
    entry.set(js_timing_new(false, name.get(), start, end - start, detail.get()));
    JS_RETURN_IF_ERROR(entry.get());
    JsPerformanceState* state = js_performance_resources();
    JS_RETURN_IF_ERROR(js_performance_insert_entry(state->user_entries, entry.get()));
    js_performance_observer_enqueue(entry.get());
    return entry.get();
}

static Item js_performance_clear_user(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    if (!js_performance_is_target(receiver)) return js_throw_type_error("Timing clear requires a Performance receiver");
    RootFrame roots(3);
    Rooted<Item> name(roots, make_js_undefined()), keep(roots, js_array_new(0)), entry(roots, ItemNull);
    if (argc) { name.set(js_to_string(args[0])); JS_RETURN_IF_ERROR(name.get()); }
    bool mark = !js_fn_native((JsFunction*)callee.function)->target.bits;
    JsPerformanceState* state = js_performance_resources();
    for (int64_t i = 0; i < js_array_length(state->user_entries); i++) {
        entry.set(js_elements_get_int(state->user_entries, i));
        bool kind = js_class_id(entry.get()) == (mark ? JS_CLASS_PERFORMANCE_MARK : JS_CLASS_PERFORMANCE_MEASURE);
        if (!kind || (argc && !it2b(js_strict_equal(name.get(), js_timing_value(entry.get(), TIMING_NAME)))))
            JS_RETURN_IF_ERROR(js_array_push(keep.get(), entry.get()));
    }
    state->user_entries = keep.get();
    return make_js_undefined();
}

extern "C" bool js_performance_is_target(Item value) {
    JsPerformanceState* state = js_performance_state();
    return state && state->object.item && state->object.item == value.item;
}

static Item js_performance_set_resource_limit(Item receiver, Item* args, int argc) {
    RootFrame roots(2);
    Rooted<Item> receiver_root(roots, receiver);
    Rooted<Item> value(roots, argc ? args[0] : make_js_undefined());
    if (!js_performance_is_target(receiver_root.get()) || !argc)
        return js_throw_type_error("setResourceTimingBufferSize requires a Performance receiver and a size");
    value.set(js_to_number(value.get()));
    JS_RETURN_IF_ERROR(value.get());
    double number = 0.0;
    item_try_to_double(value.get(), &number);
    // Web IDL unsigned long conversion wraps finite integral values modulo 2^32.
    js_performance_state()->resource_limit = (uint32_t)js_to_int32(number);
    return make_js_undefined();
}

static Item js_performance_clear_resources(void) {
    if (!js_performance_is_target(js_get_this()))
        return js_throw_type_error("clearResourceTimings requires a Performance receiver");
    js_performance_state()->resource_entries = js_array_new(0);
    return make_js_undefined();
}

static Item js_performance_insert_entry(Item buffer, Item entry) {
    RootFrame roots(3);
    Rooted<Item> list(roots, buffer), value(roots, entry), previous(roots, ItemNull);
    double start = 0.0;
    item_try_to_double(js_timing_value(value.get(), TIMING_START), &start);
    int64_t index = js_array_length(list.get());
    JS_RETURN_IF_ERROR(js_array_push(list.get(), value.get()));
    // requests can finish out of order; timeline queries are ordered by startTime.
    while (index > 0) {
        previous.set(js_elements_get_int(list.get(), index - 1));
        double previous_start = 0.0;
        item_try_to_double(js_timing_value(previous.get(), TIMING_START), &previous_start);
        if (previous_start <= start) break;
        JS_RETURN_IF_ERROR(js_elements_set_int_direct(list.get(), index, previous.get()));
        index--;
    }
    return js_elements_set_int_direct(list.get(), index, value.get());
}

static Item js_performance_resource_full_task(void) {
    JsPerformanceState* state = js_performance_resources();
    if (!state) return ItemError;
    RootFrame roots(4);
    Rooted<Item> event(roots, ItemNull), entry(roots, ItemNull);
    Rooted<Item> completion(roots, js_status_ok()), remainder(roots, ItemNull);
    while (js_array_length(state->resource_secondary)) {
        int64_t before = js_array_length(state->resource_secondary);
        if ((uint64_t)js_array_length(state->resource_entries) >= state->resource_limit) {
            event.set(js_create_event("resourcetimingbufferfull", false, false));
            completion.set(dom_dispatch_event(state->object, event.get()));
        }
        int64_t copied = 0;
        while (copied < js_array_length(state->resource_secondary) &&
                (uint64_t)js_array_length(state->resource_entries) < state->resource_limit) {
            entry.set(js_elements_get_int(state->resource_secondary, copied++));
            JS_RETURN_IF_ERROR(js_performance_insert_entry(state->resource_entries, entry.get()));
        }
        remainder.set(js_array_new(0));
        for (int64_t i = copied; i < js_array_length(state->resource_secondary); i++)
            JS_RETURN_IF_ERROR(js_array_push(remainder.get(),
                js_elements_get_int(state->resource_secondary, i)));
        state->resource_secondary = remainder.get();
        // a handler that cannot make room must not keep an unbounded task alive.
        if (js_array_length(state->resource_secondary) >= before) {
            state->resource_secondary = js_array_new(0);
            break;
        }
    }
    state->resource_full_pending = false;
    return completion.get();
}

static void js_performance_observer_enqueue(Item entry);

extern "C" void js_performance_record_resource(const char* url, const char* initiator,
        double start_ms, double end_ms) {
    JsPerformanceState* state = js_performance_resources();
    if (!state) return;
    RootFrame roots(6);
    Rooted<Item> constructor(roots, *js_realm_slot(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_PERFORMANCE_RESOURCE_TIMING_CONSTRUCTOR));
    if (!js_is_object_value(constructor.get())) {
        constructor.set(js_get_key_cstr(js_get_global_this(), "PerformanceResourceTiming"));
        if (item_is_error(constructor.get())) return;
    }
    Rooted<Item> record(roots, js_array_new(0)), entry(roots, ItemNull), value(roots, ItemNull);
    Rooted<Item> callback(roots, ItemNull);
    Rooted<Item> key(roots, js_private_key_for_class(constructor.get(), js_name_item("#ResourceTiming")));
    if (item_is_error(key.get())) return;
    js_set_prototype(record.get(), ItemNull);
    const struct { const char* text; double number; } fields[] = {
        {url, 0}, {"resource", 0}, {nullptr, start_ms}, {nullptr, fmax(0.0, end_ms - start_ms)},
        {nullptr, 0}, {initiator, 0}, {nullptr, start_ms}, {nullptr, end_ms},
    };
    for (const auto& field : fields) {
        value.set(field.text ? make_string_item(field.text) : push_d(field.number));
        if (item_is_error(js_array_push(record.get(), value.get()))) return;
    }
    // resource entries need the same private metadata and branded accessors as user timing.
    value.set(js_get_constructor_intrinsic_prototype(constructor.get()));
    entry.set(js_native_private_array_object(JS_CLASS_PERFORMANCE_RESOURCE_TIMING,
        key.get(), record.get(), value.get()));
    if (item_is_error(entry.get())) return;
    js_performance_observer_enqueue(entry.get());
    if (!state->resource_full_pending &&
            (uint64_t)js_array_length(state->resource_entries) < state->resource_limit) {
        js_performance_insert_entry(state->resource_entries, entry.get());
        return;
    }
    js_array_push(state->resource_secondary, entry.get());
    if (!state->resource_full_pending) {
        // publish the genuine Performance target even when fetch preceded its first read.
        if (!js_is_object_value(state->object))
            state->object = js_get_key_cstr(js_get_global_this(), "performance");
        state->resource_full_pending = true;
        callback.set(js_new_native_function(js_performance_resource_full_task));
        js_setTimeout(callback.get(), (Item){.item = i2it(0)});
    }
}

static Item js_performance_filter_entries(Item source, Item name, Item type) {
    RootFrame roots(5);
    Rooted<Item> buffer(roots, source);
    Rooted<Item> name_root(roots, name), type_root(roots, type);
    Rooted<Item> result(roots, js_array_new(0)), entry(roots, ItemNull);
    if (get_type_id(name_root.get()) != LMD_TYPE_UNDEFINED) {
        name_root.set(js_to_string(name_root.get()));
        JS_RETURN_IF_ERROR(name_root.get());
    }
    if (get_type_id(type_root.get()) != LMD_TYPE_UNDEFINED) {
        type_root.set(js_to_string(type_root.get()));
        JS_RETURN_IF_ERROR(type_root.get());
    }
    for (int64_t i = 0; i < js_array_length(buffer.get()); i++) {
        entry.set(js_elements_get_int(buffer.get(), i));
        if (get_type_id(name_root.get()) != LMD_TYPE_UNDEFINED && !it2b(js_strict_equal(
                name_root.get(), js_timing_value(entry.get(), TIMING_NAME)))) continue;
        if (get_type_id(type_root.get()) != LMD_TYPE_UNDEFINED && !it2b(js_strict_equal(
                type_root.get(), js_timing_value(entry.get(), TIMING_TYPE)))) continue;
        JS_RETURN_IF_ERROR(js_performance_insert_entry(result.get(), entry.get()));
    }
    return result.get();
}

static Item js_performance_timeline_entries(Item name, Item type) {
    RootFrame roots(7);
    Rooted<Item> name_root(roots, name), type_root(roots, type);
    // normalize observable query arguments once before consulting both buffers.
    if (get_type_id(name_root.get()) != LMD_TYPE_UNDEFINED) {
        name_root.set(js_to_string(name_root.get())); JS_RETURN_IF_ERROR(name_root.get());
    }
    if (get_type_id(type_root.get()) != LMD_TYPE_UNDEFINED) {
        type_root.set(js_to_string(type_root.get())); JS_RETURN_IF_ERROR(type_root.get());
    }
    JsPerformanceState* state = js_performance_resources();
    if (!state) return ItemError;
    Rooted<Item> left(roots, js_performance_filter_entries(state->resource_entries, name_root.get(), type_root.get()));
    JS_RETURN_IF_ERROR(left.get());
    Rooted<Item> right(roots, js_performance_filter_entries(state->user_entries, name_root.get(), type_root.get()));
    JS_RETURN_IF_ERROR(right.get());
    Rooted<Item> result(roots, js_array_new(0)), l(roots, ItemNull), r(roots, ItemNull);
    int64_t i = 0, j = 0;
    while (i < js_array_length(left.get()) || j < js_array_length(right.get())) {
        l.set(js_elements_get_int(left.get(), i)); r.set(js_elements_get_int(right.get(), j));
        double ls = 0, rs = 0;
        if (i < js_array_length(left.get())) item_try_to_double(js_timing_value(l.get(), TIMING_START), &ls);
        if (j < js_array_length(right.get())) item_try_to_double(js_timing_value(r.get(), TIMING_START), &rs);
        bool take_left = j >= js_array_length(right.get()) || (i < js_array_length(left.get()) && ls <= rs);
        JS_RETURN_IF_ERROR(js_array_push(result.get(), take_left ? l.get() : r.get()));
        if (take_left) i++; else j++;
    }
    return result.get();
}

static Item js_performance_entries(void) {
    if (!js_performance_is_target(js_get_this())) return js_throw_type_error("Timeline query requires a Performance receiver");
    return js_performance_timeline_entries(make_js_undefined(), make_js_undefined());
}

static Item js_host_illegal_constructor(void) {
    return js_throw_type_error("Illegal constructor");
}

static Item js_install_user_timing(Item global) {
    RootFrame roots(6);
    Rooted<Item> owner(roots, global), base(roots, js_install_native_constructor(owner.get(),
        "PerformanceEntry", js_host_illegal_constructor));
    Rooted<Item> prototype(roots, js_get_key_cstr(base.get(), "prototype"));
    Rooted<Item> constructor(roots, ItemNull), method(roots, ItemNull), key(roots, ItemNull);
    JsPerformanceState* state = js_performance_resources();
    state->entry_prototype = prototype.get();
    js_set_key_cstr(prototype.get(), "constructor", base.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
    for (int i = 0; i < TIMING_DETAIL; i++) {
        method.set(js_new_native_payload_function(js_timing_get, i, 0));
        js_install_native_accessor(prototype.get(), js_name_item(js_timing_fields[i]), method.get(), ItemNull, 0);
    }
    method.set(js_new_native_payload_function(js_timing_to_json, 0, 0));
    js_set_function_name(method.get(), js_name_item("toJSON"));
    js_set_key_cstr(prototype.get(), "toJSON", method.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("toJSON"));
    js_set_key_default(prototype.get(), js_well_known_symbol_key(4), js_name_item("PerformanceEntry"));
    js_mark_non_enumerable(prototype.get(), js_well_known_symbol_key(4));
    const struct { const char* name; JsClass cls; } interfaces[] = {
        {"PerformanceMark", JS_CLASS_PERFORMANCE_MARK}, {"PerformanceMeasure", JS_CLASS_PERFORMANCE_MEASURE}
    };
    for (const auto& definition : interfaces) {
        bool mark = definition.cls == JS_CLASS_PERFORMANCE_MARK;
        constructor.set(mark ? js_new_native_body_constructor(js_intrinsic_ctor_requires_new_call_body,
            js_performance_mark_construct, 1) : js_new_native_constructor(js_host_illegal_constructor));
        js_set_function_name(constructor.get(), js_name_item(definition.name));
        js_set_prototype(constructor.get(), base.get());
        prototype.set(js_new_object());
        js_set_prototype(prototype.get(), state->entry_prototype);
        JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(constructor.get(), prototype.get()));
        js_set_key_cstr(prototype.get(), "constructor", constructor.get());
        js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
        method.set(js_new_native_payload_function(js_timing_get, (uintptr_t)TIMING_DETAIL | ((uintptr_t)definition.cls << 8), 0));
        js_install_native_accessor(prototype.get(), js_name_item("detail"), method.get(), ItemNull, 0);
        key.set(js_well_known_symbol_key(4));
        js_set_key_default(prototype.get(), key.get(), js_name_item(definition.name));
        js_mark_non_enumerable(prototype.get(), key.get());
        if (mark) state->mark_constructor = constructor.get();
        else state->measure_constructor = constructor.get();
        js_set_key_cstr(owner.get(), definition.name, constructor.get());
    }
    constructor.set(js_install_native_constructor(owner.get(), "PerformanceResourceTiming",
        js_host_illegal_constructor));
    *js_realm_slot(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_PERFORMANCE_RESOURCE_TIMING_CONSTRUCTOR) = constructor.get();
    js_set_prototype(constructor.get(), base.get());
    prototype.set(js_get_constructor_intrinsic_prototype(constructor.get()));
    js_set_prototype(prototype.get(), state->entry_prototype);
    for (int i = TIMING_INITIATOR; i < TIMING_RESOURCE_FIELDS; i++) {
        method.set(js_new_native_payload_function(js_timing_get,
            (uintptr_t)i | ((uintptr_t)JS_CLASS_PERFORMANCE_RESOURCE_TIMING << 8), 0));
        js_install_native_accessor(prototype.get(), js_name_item(js_timing_fields[i]), method.get(), ItemNull, 0);
    }
    method.set(js_new_native_payload_function(js_timing_to_json, 1, 0));
    js_set_function_name(method.get(), js_name_item("toJSON"));
    js_set_key_cstr(prototype.get(), "toJSON", method.get());
    js_mark_non_enumerable(prototype.get(), js_name_item("toJSON"));
    js_set_key_default(prototype.get(), js_well_known_symbol_key(4), js_name_item("PerformanceResourceTiming"));
    js_mark_non_enumerable(prototype.get(), js_well_known_symbol_key(4));
    return make_js_undefined();
}

static Item js_performance_entries_by_name(Item name, Item type) {
    if (!js_performance_is_target(js_get_this())) return js_throw_type_error("Timeline query requires a Performance receiver");
    return js_performance_timeline_entries(name, type);
}

static Item js_performance_entries_by_type(Item type_item) {
    if (!js_performance_is_target(js_get_this())) return js_throw_type_error("Timeline query requires a Performance receiver");
    RootFrame roots(3);
    Rooted<Item> type_string(roots, js_to_string(type_item));
    JS_RETURN_IF_ERROR(type_string.get());
    String* type = it2s(type_string.get());
    if (!type || type->len != 10 || memcmp(type->chars, "navigation", 10) != 0) {
        return js_performance_timeline_entries(make_js_undefined(), type_string.get());
    }
    Rooted<Item> entries(roots, js_array_new(0)), navigation(roots, js_new_object());
    js_set_key_cstr(navigation.get(), "type", make_string_item("navigate"));
    js_set_key_cstr(navigation.get(), "transferSize", (Item){.item = i2it(1)});
    js_set_key_cstr(navigation.get(), "deliveryType", make_string_item(""));
    js_array_push(entries.get(), navigation.get());
    return entries.get();
}
enum JsPerformanceObserverSlot { PERFORMANCE_CALLBACK, PERFORMANCE_QUEUE, PERFORMANCE_ACTIVE, PERFORMANCE_TYPES,
    PERFORMANCE_OBSERVER_SLOTS };

static Item js_performance_observer_record(Item observer) {
    return js_native_private_array_state(observer, JS_CLASS_PERFORMANCE_OBSERVER,
        PERFORMANCE_OBSERVER_SLOTS, "Illegal PerformanceObserver receiver");
}

static Item js_performance_observer_list_filter(Item name, Item type) {
    RootFrame roots(3);
    Rooted<Item> name_root(roots, name), type_root(roots, type);
    Rooted<Item> record(roots, js_native_private_array_state(js_get_this(),
        JS_CLASS_PERFORMANCE_OBSERVER_ENTRY_LIST, 1, "Illegal PerformanceObserverEntryList receiver"));
    JS_RETURN_IF_ERROR(record.get());
    return js_performance_filter_entries(js_elements_get_int(record.get(), 0),
        name_root.get(), type_root.get());
}

static Item js_performance_observer_list_get_entries(void) {
    return js_performance_observer_list_filter(make_js_undefined(), make_js_undefined());
}

static Item js_performance_observer_list_by_type(Item type) {
    return js_performance_observer_list_filter(make_js_undefined(), type);
}

static Item js_performance_observer_take_records(void) {
    RootFrame roots(2);
    Rooted<Item> record(roots, js_performance_observer_record(js_get_this()));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> queue(roots, js_elements_get_int(record.get(), PERFORMANCE_QUEUE));
    JS_RETURN_IF_ERROR(js_elements_set_int_direct(record.get(), PERFORMANCE_QUEUE, js_array_new(0)));
    return queue.get();
}

static Item js_performance_observer_disconnect(void) {
    RootFrame roots(4);
    Rooted<Item> receiver(roots, js_get_this());
    Rooted<Item> record(roots, js_performance_observer_record(receiver.get()));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> remaining(roots, js_array_new(0)), observer(roots, ItemNull);
    JsPerformanceState* state = js_performance_resources();
    for (int64_t i = 0; i < js_array_length(state->resource_observers); i++) {
        observer.set(js_elements_get_int(state->resource_observers, i));
        if (observer.get().item != receiver.get().item)
            JS_RETURN_IF_ERROR(js_array_push(remaining.get(), observer.get()));
    }
    state->resource_observers = remaining.get();
    js_elements_set_int_direct(record.get(), PERFORMANCE_ACTIVE, (Item){.item = ITEM_FALSE});
    js_elements_set_int_direct(record.get(), PERFORMANCE_QUEUE, js_array_new(0));
    return make_js_undefined();
}

static Item js_performance_observer_deliver(void) {
    JsPerformanceState* state = js_performance_resources();
    state->observer_task_pending = false;
    RootFrame roots(8);
    Rooted<Item> observers(roots, state->resource_observers), observer(roots, ItemNull);
    Rooted<Item> record(roots, ItemNull), entries(roots, ItemNull), list(roots, ItemNull);
    Rooted<Item> callback(roots, ItemNull), completion(roots, make_js_undefined());
    Rooted<Item> list_record(roots, ItemNull);
    int64_t observer_count = js_array_length(observers.get());
    for (int64_t i = 0; i < observer_count; i++) {
        observer.set(js_elements_get_int(observers.get(), i));
        record.set(js_performance_observer_record(observer.get()));
        JS_RETURN_IF_ERROR(record.get());
        entries.set(js_elements_get_int(record.get(), PERFORMANCE_QUEUE));
        if (!js_array_length(entries.get())) continue;
        // clear before invoking page code; reentrant requests belong to the next task.
        js_elements_set_int_direct(record.get(), PERFORMANCE_QUEUE, js_array_new(0));
        list_record.set(js_array_new(0));
        js_array_push(list_record.get(), entries.get());
        NameRef key = mvp_lmd_internal_name(LMD_INTERNAL_PERFORMANCE_ENTRY_LIST);
        list.set(js_native_private_array_object(JS_CLASS_PERFORMANCE_OBSERVER_ENTRY_LIST,
            Item{.item = s2it(key)}, list_record.get(), state->observer_list_prototype));
        callback.set(js_elements_get_int(record.get(), PERFORMANCE_CALLBACK));
        Item args[] = {list.get(), observer.get()};
        Item result = js_call_function(callback.get(), observer.get(), args, 2);
        if (item_is_error(result) && !item_is_error(completion.get())) completion.set(result);
    }
    return completion.get();
}

static void js_performance_queue_observers(void) {
    JsPerformanceState* state = js_performance_state();
    if (state->observer_task_pending) return;
    state->observer_task_pending = true;
    js_setTimeout(js_new_native_function(js_performance_observer_deliver), (Item){.item = i2it(0)});
}

static unsigned js_performance_type_mask(Item type) {
    return js_string_equals(type, "resource") ? 1 : js_string_equals(type, "mark") ? 2 :
        js_string_equals(type, "measure") ? 4 : 0;
}

static void js_performance_observer_enqueue(Item entry) {
    RootFrame roots(3);
    Rooted<Item> value(roots, entry), record(roots, ItemNull), queue(roots, ItemNull);
    JsPerformanceState* state = js_performance_state();
    bool queued = false;
    unsigned mask = js_performance_type_mask(js_timing_value(value.get(), TIMING_TYPE));
    for (int64_t i = 0; i < js_array_length(state->resource_observers); i++) {
        record.set(js_performance_observer_record(js_elements_get_int(state->resource_observers, i)));
        if (item_is_error(record.get())) return;
        if (!(it2i(js_elements_get_int(record.get(), PERFORMANCE_TYPES)) & mask)) continue;
        queue.set(js_elements_get_int(record.get(), PERFORMANCE_QUEUE));
        js_performance_insert_entry(queue.get(), value.get());
        queued = true;
    }
    if (queued) js_performance_queue_observers();
}

static Item js_performance_observer_observe(Item options) {
    RootFrame roots(6);
    Rooted<Item> observer(roots, js_get_this()), opts(roots, options);
    Rooted<Item> record(roots, js_performance_observer_record(observer.get()));
    JS_RETURN_IF_ERROR(record.get());
    if (!js_is_object_value(opts.get())) return js_throw_type_error("PerformanceObserver options require entryTypes or type");
    Rooted<Item> types(roots, js_get_key_cstr(opts.get(), "entryTypes"));
    JS_RETURN_IF_ERROR(types.get());
    Rooted<Item> type(roots, js_get_key_cstr(opts.get(), "type"));
    JS_RETURN_IF_ERROR(type.get());
    Rooted<Item> value(roots, ItemNull);
    bool multiple = get_type_id(types.get()) != LMD_TYPE_UNDEFINED;
    if (multiple == (get_type_id(type.get()) != LMD_TYPE_UNDEFINED))
        return js_throw_type_error("PerformanceObserver requires exactly one of entryTypes and type");
    unsigned mask = 0;
    if (multiple) {
        types.set(js_iterable_to_array(types.get()));
        JS_RETURN_IF_ERROR(types.get());
        for (int64_t i = 0; i < js_array_length(types.get()); i++) {
            value.set(js_to_string(js_elements_get_int(types.get(), i)));
            JS_RETURN_IF_ERROR(value.get());
            mask |= js_performance_type_mask(value.get());
        }
    } else {
        type.set(js_to_string(type.get()));
        JS_RETURN_IF_ERROR(type.get());
        mask = js_performance_type_mask(type.get());
    }
    if (!mask) return make_js_undefined();
    JsPerformanceState* state = js_performance_resources();
    if (!multiple) mask |= (unsigned)it2i(js_elements_get_int(record.get(), PERFORMANCE_TYPES));
    js_elements_set_int_direct(record.get(), PERFORMANCE_TYPES, (Item){.item = i2it(mask)});
    if (!it2b(js_elements_get_int(record.get(), PERFORMANCE_ACTIVE))) {
        js_array_push(state->resource_observers, observer.get());
        js_elements_set_int_direct(record.get(), PERFORMANCE_ACTIVE, (Item){.item = ITEM_TRUE});
    }
    if (!multiple) {
        value.set(js_get_key_cstr(opts.get(), "buffered"));
        JS_RETURN_IF_ERROR(value.get());
        if (js_is_truthy(value.get())) {
            types.set(js_elements_get_int(record.get(), PERFORMANCE_QUEUE));
            value.set(js_performance_timeline_entries(make_js_undefined(), type.get()));
            JS_RETURN_IF_ERROR(value.get());
            for (int64_t i = 0; i < js_array_length(value.get()); i++)
                JS_RETURN_IF_ERROR(js_performance_insert_entry(types.get(), js_elements_get_int(value.get(), i)));
            if (js_array_length(types.get())) js_performance_queue_observers();
        }
    }
    return make_js_undefined();
}

extern "C" Item js_performance_observer_new(Item callback) {
    if (get_type_id(js_get_new_target()) != LMD_TYPE_FUNC || !js_is_callable(callback))
        return js_throw_type_error("PerformanceObserver requires new and a callable callback");
    RootFrame roots(3);
    Rooted<Item> callback_root(roots, callback), record(roots, js_array_new(0));
    Rooted<Item> prototype(roots, js_get_prototype_from_constructor_default(js_get_new_target(),
        JS_CLASS_PERFORMANCE_OBSERVER, -1));
    JS_RETURN_IF_ERROR(prototype.get());
    js_array_push(record.get(), callback_root.get());
    js_array_push(record.get(), js_array_new(0));
    js_array_push(record.get(), (Item){.item = ITEM_FALSE});
    js_array_push(record.get(), (Item){.item = i2it(0)});
    NameRef key = mvp_lmd_internal_name(LMD_INTERNAL_PERFORMANCE_OBSERVER);
    return js_native_private_array_object(JS_CLASS_PERFORMANCE_OBSERVER,
        Item{.item = s2it(key)}, record.get(), prototype.get());
}

extern "C" double js_date_time_clip(double value) {
    if (isnan(value) || isinf(value) || fabs(value) > 8.64e15) return NAN;
    double clipped = value < 0 ? -floor(-value) : floor(value);
    return clipped + 0.0;
}

extern "C" double js_date_number_to_double(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_FLOAT) return it2d(value);
    if (type == LMD_TYPE_INT) return (double)it2i(value);
    if (type == LMD_TYPE_INT64) return (double)it2l(value);
    return NAN;
}

static Item js_date_to_number_status(Item value, double* out, Item (*number)(Item) = js_to_number) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_UNDEFINED || value.item == ITEM_JS_UNDEFINED) {
        *out = NAN;
        return ItemNull;
    }
    JS_ASSIGN_OR_RETURN(num, number(value));
    *out = js_date_number_to_double(num);
    return ItemNull;
}

static double js_date_to_integer(double value) {
    if (isnan(value) || isinf(value) || value == 0.0) return value;
    return value < 0.0 ? ceil(value) : floor(value);
}

static double js_date_make_day_double(double year, double month, double day) {
    if (isnan(year) || isnan(month) || isnan(day) ||
        isinf(year) || isinf(month) || isinf(day)) return NAN;
    double year_delta = floor(month / 12.0);
    double normalized_year = year + year_delta;
    double normalized_month = month - year_delta * 12.0;
    if (normalized_month < 0.0) {
        normalized_month += 12.0;
        normalized_year -= 1.0;
    }
    if (normalized_year < (double)INT64_MIN || normalized_year > (double)INT64_MAX) return NAN;
    int64_t y = (int64_t)normalized_year;
    unsigned m = (unsigned)normalized_month + 1;
    return (double)datetime_days_from_civil(y, m, 1) + day - 1.0;
}

static double js_date_make_time_double(double hour, double min, double sec, double millis) {
    if (isnan(hour) || isnan(min) || isnan(sec) || isnan(millis) ||
        isinf(hour) || isinf(min) || isinf(sec) || isinf(millis)) return NAN;
    return ((hour * 3600000.0 + min * 60000.0) + sec * 1000.0) + millis;
}

static double js_date_make_date_double(double day, double time) {
    if (isnan(day) || isnan(time) || isinf(day) || isinf(time)) return NAN;
    volatile double day_ms = day * 86400000.0;
    return day_ms + time;
}

JS_FORWARD_STATIC_EXPRESSION(time_t, js_date_seconds_from_ms, (double ms),
    (time_t)floor(ms / 1000.0))

static int js_date_millis_from_ms(double ms, time_t secs) {
    int millis = (int)(ms - (double)secs * 1000.0);
    if (millis < 0) millis += 1000;
    return millis;
}

static void js_date_localtime_minute(double ms, struct tm* out_tm) {
    time_t secs = js_date_seconds_from_ms(ms);
    struct tm offset_tm;
    localtime_r(&secs, &offset_tm);
    int offset_min = -(int)(get_tm_gmtoff(&offset_tm) / 60);
    double local_civil_ms = ms - (double)offset_min * 60000.0;
    time_t local_secs = js_date_seconds_from_ms(local_civil_ms);
    gmtime_r(&local_secs, out_tm);
}

static int64_t js_date_floor_div(int64_t value, int64_t divisor) {
    int64_t quotient = value / divisor;
    int64_t remainder = value % divisor;
    if (remainder != 0 && ((remainder < 0) != (divisor < 0))) quotient--;
    return quotient;
}

static double js_date_local_fallback_offset_ms(void) {
    struct tm ref = {};
    ref.tm_year = 70;
    ref.tm_mon = 0;
    ref.tm_mday = 1;
    ref.tm_isdst = -1;
    time_t ref_time = mktime(&ref);
    return -(double)ref_time * 1000.0;
}

static double js_date_make_civil_ms_from_parts(int year, int month, int day,
        int hour, int minute, int second, int millis) {
    int64_t month_index = month;
    int64_t year_adjust = js_date_floor_div(month_index, 12);
    int normalized_month = (int)(month_index - year_adjust * 12);
    int64_t normalized_year = (int64_t)year + year_adjust;
    int64_t days = datetime_days_from_civil(normalized_year, (unsigned)(normalized_month + 1), 1)
        + (int64_t)day - 1;
    return (((((double)days * 24.0 + (double)hour) * 60.0 + (double)minute) * 60.0)
        + (double)second) * 1000.0 + (double)millis;
}

static double js_date_make_utc_ms_from_parts(int year, int month, int day,
        int hour, int minute, int second, int millis, bool local_time) {
    double civil_ms = js_date_make_civil_ms_from_parts(year, month, day, hour, minute, second, millis);
    if (!local_time) return civil_ms;

    double result = civil_ms - js_date_local_fallback_offset_ms();
    for (int i = 0; i < 4; i++) {
        time_t secs = (time_t)floor(result / 1000.0);
        int result_millis = (int)(result - (double)secs * 1000.0);
        if (result_millis < 0) result_millis += 1000;
        struct tm observed;
        if (!localtime_r(&secs, &observed)) break;
        double observed_ms = js_date_make_civil_ms_from_parts(observed.tm_year + 1900,
            observed.tm_mon, observed.tm_mday, observed.tm_hour, observed.tm_min,
            observed.tm_sec, result_millis);
        double delta = observed_ms - civil_ms;
        if (fabs(delta) < 1.0) return result;
        result -= delta;
    }
    return result;
}

static double js_date_mktime_ms_or_fallback(struct tm* tm, int millis,
        int year, int month, int day, int hour, int minute, int second) {
    time_t secs = mktime(tm);
    if (secs != (time_t)-1) {
        struct tm local_tm;
        localtime_r(&secs, &local_tm);
        int offset_min = -(int)(get_tm_gmtoff(&local_tm) / 60);
        double day_value = js_date_make_day_double((double)year, (double)month, (double)day);
        double time_value = js_date_make_time_double((double)hour, (double)minute, (double)second, (double)millis);
        return js_date_make_date_double(day_value, time_value) + (double)offset_min * 60000.0;
    }
    return js_date_make_utc_ms_from_parts(year, month, day, hour, minute, second, millis, true);
}

static bool js_date_parse_fixed_digits(const char** cursor, const char* end, int count, int* out_value) {
    const char* p = *cursor;
    if (end - p < count) return false;
    int value = 0;
    for (int i = 0; i < count; i++) {
        if (!isdigit((unsigned char)p[i])) return false;
        value = value * 10 + (p[i] - '0');
    }
    *cursor = p + count;
    *out_value = value;
    return true;
}

static bool js_date_parse_iso_ms(String* s, double* out_ms) {
    if (!s || !out_ms) return false;
    const char* p = s->chars;
    const char* end = s->chars + s->len;

    int sign = 1;
    int year_digits = 4;
    if (p < end && (*p == '+' || *p == '-')) {
        sign = (*p == '-') ? -1 : 1;
        p++;
        year_digits = 6;
    }
    int year_abs = 0;
    if (!js_date_parse_fixed_digits(&p, end, year_digits, &year_abs)) return false;
    if (sign < 0 && year_abs == 0) return false;
    int year = sign * year_abs;

    int month = 1;
    int day = 1;
    if (p < end) {
        if (*p++ != '-') return false;
        if (!js_date_parse_fixed_digits(&p, end, 2, &month)) return false;
        if (p < end && *p == '-') {
            p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &day)) return false;
        } else if (p < end && *p != 'T') {
            return false;
        }
    }

    // Date subclasses inherit Date methods; reading the hidden slot through
    // property lookup can re-enter prototype dispatch instead of validating this receiver.
    bool has_time = false;
    bool has_offset = false;
    int hour = 0, minute = 0, second = 0, millis = 0;
    int offset_sign = 1, offset_hour = 0, offset_minute = 0;
    if (p < end && *p == 'T') {
        has_time = true;
        p++;
        if (!js_date_parse_fixed_digits(&p, end, 2, &hour)) return false;
        if (p >= end || *p++ != ':') return false;
        if (!js_date_parse_fixed_digits(&p, end, 2, &minute)) return false;
        if (p < end && *p == ':') {
            p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &second)) return false;
            if (p < end && *p == '.') {
                p++;
                int digits = 0;
                while (p < end && isdigit((unsigned char)*p)) {
                    if (digits < 3) millis = millis * 10 + (*p - '0');
                    digits++;
                    p++;
                }
                if (digits == 0) return false;
                while (digits < 3) { millis *= 10; digits++; }
            }
        }
        if (p < end && *p == 'Z') {
            has_offset = true;
            p++;
        } else if (p < end && (*p == '+' || *p == '-')) {
            has_offset = true;
            offset_sign = (*p == '-') ? -1 : 1;
            p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &offset_hour)) return false;
            if (p < end && *p == ':') p++;
            if (!js_date_parse_fixed_digits(&p, end, 2, &offset_minute)) return false;
        }
    }
    if (p != end) return false;

    double ms;
    if (has_time && !has_offset) {
        ms = js_date_make_utc_ms_from_parts(year, month - 1, day, hour, minute, second, millis, true);
    } else {
        double day_value = js_date_make_day_double((double)year, (double)(month - 1), (double)day);
        double time_value = js_date_make_time_double((double)hour, (double)minute, (double)second, (double)millis);
        ms = js_date_make_date_double(day_value, time_value);
        if (has_offset) {
            double offset_ms = (double)offset_sign * ((double)offset_hour * 60.0 + (double)offset_minute) * 60000.0;
            ms -= offset_ms;
        }
    }
    *out_ms = js_date_time_clip(ms);
    return true;
}

static char* js_date_parse_full_month(const char* text, struct tm* tm) {
    if (!text || !tm) return nullptr;
    // Date strings used by web libraries commonly spell the month in full and
    // include a comma; keep this form on the same civil-date path as Date.parse.
    *tm = {};
    return strptime(text, "%B %d, %Y %H:%M:%S", tm);
}

static void js_date_format_year(char* buf, size_t size, int year) {
    if (year < 0) snprintf(buf, size, "-%04d", -year);
    else snprintf(buf, size, "%04d", year);
}

static void js_date_format_iso_year(char* buf, size_t size, int year) {
    if (year >= 0 && year <= 9999) snprintf(buf, size, "%04d", year);
    else if (year < 0) snprintf(buf, size, "-%06d", -year);
    else snprintf(buf, size, "+%06d", year);
}

extern "C" Item js_date_now(void) {
    double ms;
    JsPerformanceState* performance = js_performance_state();
    if (performance && (performance->frame_clock_active || performance->virtual_clock_enabled)) {
        // Date.now() must advance with the same synthetic frame clock as rAF;
        // animation tickers commonly use epoch time instead of performance.now().
        js_performance_ensure_origin();
        double monotonic_ms = performance->frame_clock_active
            ? performance->frame_clock_ms : performance->virtual_clock_ms;
        ms = performance->origin_epoch_ms +
            (monotonic_ms - performance->origin_monotonic_ms);
    } else {
        struct timespec ts;
        clock_gettime(CLOCK_REALTIME, &ts);
        ms = (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
    }
    ms = js_date_time_clip(ms);
    return (Item){.item = i2it((int64_t)ms)};
}

// new Date() — returns a map that acts as a Date object.
// Stores the current timestamp so .getTime() can retrieve it at runtime.
// The transpiler handles new Date().getTime() as a special case (→ js_date_now()),
// but js_date_new() is needed if the Date object is stored in a variable first.

static void js_date_set_instance_prototype(Item obj) {
    JS_ROOTS(roots, object_root, obj, constructor_root, ItemNull, prototype_root, ItemNull);
    Item date_key = js_name_item("Date", 4);
    constructor_root.set(js_get_global_property(date_key));
    if (get_type_id(constructor_root.get()) == LMD_TYPE_FUNC) {
        prototype_root.set(js_get_name_key(constructor_root.get(), "prototype", 9));
        // Name creation and prototype lookup may compact the new Date object
        // before class identity is attached to its instance prototype.
        if (get_type_id(prototype_root.get()) == LMD_TYPE_MAP) {
            js_set_prototype(object_root.get(), prototype_root.get());
        }
    }
}

extern "C" Item js_date_get_time_value(Item date_obj, bool* found) {
    if (found) *found = false;
    if (get_type_id(date_obj) != LMD_TYPE_MAP) return ItemNull;
    NameRef key = mvp_lmd_internal_name(LMD_INTERNAL_DATE);
    ShapeEntry* field = key ? typemap_hash_lookup_key((TypeMap*)date_obj.map->type, key) : NULL;
    if (found) *found = field != NULL;
    return field ? map_shape_field_to_item(date_obj.map->data, field) : ItemNull;
}

extern "C" Item js_date_store_time_value(Item receiver, double milliseconds) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, receiver);
    NameRef key = mvp_lmd_internal_name(LMD_INTERNAL_DATE);
    // Date's internal slot is shared by both engines and stays writable when
    // the public object is frozen. Public names cannot forge this private key.
    Item value = push_d(milliseconds);
    if (!key || get_type_id(object.get()) != LMD_TYPE_MAP) return ItemError;
    TypeMap* shape = (TypeMap*)object.get().map->type;
    if (shape->js_meta) {
        // metadata-bearing native maps use the existing JS storage admission.
        JS_ASSIGN_OR_RETURN(stored, js_define_own_key_storage(object.get(), Item{.item = s2it(key)}, value));
    } else if (!map_shape_set(object.get().map, key, value)) return ItemError;
    return push_d(milliseconds);
}

static const JsDateOps js_date_default_ops = {
    js_to_number, js_date_get_time_value, js_date_store_time_value,
    [](bool range, const char* message) {
        return range ? js_throw_range_error(message) : js_throw_type_error(message);
    }
};

extern "C" Item js_date_new(void) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object_root(roots, js_new_object_with_class(JS_CLASS_DATE));
    Item time_val = js_date_now();
    JS_ASSIGN_OR_RETURN(stored, js_date_store_time_value(object_root.get(), js_date_number_to_double(time_val)));
    js_date_set_instance_prototype(object_root.get());
    return object_root.get();
}

// Date() without 'new' — returns a string representation of the current date/time
extern "C" Item js_date_now_string(void) {
    Item date = js_date_new();
    return js_date_method(date, 17);
}

// new Date(value) — accepts a numeric timestamp (ms since epoch) or a date string
extern "C" Item js_date_new_from(Item value) {
    JS_ROOTS(roots,
        value_root, value,
        object_root, js_new_object_with_class(JS_CLASS_DATE));
    TypeId tid = get_type_id(value_root.get());

    // helper: store ms with TimeClip validation (|v| > 8.64e15 → NaN)
    Item stored = ItemNull;
    auto store_time = [&](double ms) {
        stored = js_date_store_time_value(object_root.get(), js_date_time_clip(ms));
    };

    if (tid == LMD_TYPE_INT || tid == LMD_TYPE_INT64 || tid == LMD_TYPE_FLOAT) {
        double ms;
        if (tid == LMD_TYPE_FLOAT) ms = it2d(value_root.get());
        else ms = (double)it2i(value_root.get());
        store_time(ms);
    } else if (tid == LMD_TYPE_STRING) {
        // parse date string — try ISO 8601 format
        String* s = it2s(value_root.get());
        // ES spec: extended year "-000000" is invalid (year zero must be "+000000")
        if (s && s->len >= 7 && memcmp(s->chars, "-000000", 7) == 0) {
            store_time(NAN);
        } else if (s) {
            double iso_ms;
            if (js_date_parse_iso_ms(s, &iso_ms)) {
                store_time(iso_ms);
                goto date_done;
            }
            struct tm tm = {};
            char* rest = strptime(s->chars, "%Y-%m-%dT%H:%M:%S", &tm);
            if (!rest) rest = js_date_parse_full_month(s->chars, &tm);
            if (!rest) rest = strptime(s->chars, "%a %b %d %Y %H:%M:%S", &tm);
            if (!rest) rest = strptime(s->chars, "%c", &tm);
            if (rest) {
                time_t t = timegm(&tm);
                double ms = (double)t * 1000.0;
                // Parse fractional seconds (e.g. ".872" → 872ms)
                if (rest && *rest == '.') {
                    char* end_frac;
                    double frac = strtod(rest, &end_frac);
                    ms += frac * 1000.0;
                    rest = end_frac;
                }
                store_time(ms);
            } else {
                // fallback: try mktime (local time)
                struct tm tm2 = {};
                if (sscanf(s->chars, "%d-%d-%d", &tm2.tm_year, &tm2.tm_mon, &tm2.tm_mday) == 3) {
                    tm2.tm_year -= 1900;
                    tm2.tm_mon -= 1;
                    time_t t = mktime(&tm2);
                    double ms = (double)t * 1000.0;
                    store_time(ms);
                } else {
                    // If unparseable, set NaN (Invalid Date)
                    store_time(NAN);
                }
            }
        } else {
            store_time(NAN);
        }
    } else if (tid == LMD_TYPE_MAP) {
        // Date object: extract _time from the other Date
        bool has_time = false;
        Item other_time = js_date_get_time_value(value_root.get(), &has_time);
        if (has_time && (get_type_id(other_time) == LMD_TYPE_FLOAT || get_type_id(other_time) == LMD_TYPE_INT || get_type_id(other_time) == LMD_TYPE_INT64)) {
            double ms = js_date_number_to_double(other_time);
            store_time(ms);
        } else {
            // Non-Date object: ToPrimitive(value, default) per ES spec §21.4.2.
            // J39-1b: route through unified js_to_primitive (ES §7.1.1).
            JS_ASSIGN_OR_RETURN(prim, js_to_primitive(value_root.get(), JS_HINT_DEFAULT));
            // Symbol results → throw TypeError
            if (js_is_symbol(prim)) {
                return js_throw_type_error("Cannot convert a Symbol value to a number");
            }
            TypeId pt = get_type_id(prim);
            // Dispatch on ToPrimitive result type
            if (pt == LMD_TYPE_STRING) {
                // Re-enter Date constructor with the string
                return js_date_new_from(prim);
            } else {
                // ToNumber on the primitive
                JS_ASSIGN_OR_RETURN(num, js_to_number(prim));
                TypeId nt = get_type_id(num);
                if (nt == LMD_TYPE_FLOAT)
                    store_time(it2d(num));
                else if (nt == LMD_TYPE_INT)
                    store_time((double)it2i(num));
                else if (nt == LMD_TYPE_INT64)
                    store_time((double)it2l(num));
                else
                    store_time(NAN);
            }
        }
    } else {
        // Per spec: ToNumber(value) then TimeClip
        // null→0, undefined→NaN, true→1, false→0
        Item num = js_to_number(value_root.get());
        TypeId nt = get_type_id(num);
        if (nt == LMD_TYPE_FLOAT) store_time(it2d(num));
        else if (nt == LMD_TYPE_INT) store_time((double)it2i(num));
        else if (nt == LMD_TYPE_INT64) store_time((double)it2l(num));
        else store_time(NAN);
    }
date_done:
    if (item_is_error(stored)) return stored;
    js_date_set_instance_prototype(object_root.get());
    return object_root.get();
}

// Date.UTC(year, month[, day[, hour[, min[, sec[, ms]]]]]) — returns ms since epoch
extern "C" Item js_date_utc(Item args_array) {
    int len = (int)js_array_length(args_array);
    double parts[7] = {NAN, 0.0, 1.0, 0.0, 0.0, 0.0, 0.0};
    int count = len < 7 ? len : 7;
    for (int i = 0; i < count; i++) {
        JS_ASSIGN_OR_RETURN(num, js_to_number(js_elements_get_int(args_array, i)));
        parts[i] = js_date_number_to_double(num);
    }

    return push_d(js_date_components_time(parts, false, true));
}

static double js_date_make_local_setter_ms(struct tm* tm, int old_millis);

extern "C" double js_date_components_time(double* parts, bool local, bool relative_year) {
    for (int i = 0; i < 7; i++) {
        if (!isfinite(parts[i])) return NAN;
        parts[i] = js_date_to_integer(parts[i]);
    }
    double year = parts[0];
    if (relative_year && year >= 0.0 && year <= 99.0) year += 1900.0;
    double day = js_date_make_day_double(year, parts[1], parts[2]);
    double time = js_date_make_time_double(parts[3], parts[4], parts[5], parts[6]);
    double ms = js_date_make_date_double(day, time);
    if (local && isfinite(ms)) {
        // normalize in double before narrowing to tm; huge input components must not overflow int.
        if (fabs(ms) > 8.64e15 + 86400000.0) return NAN;
        time_t seconds = js_date_seconds_from_ms(ms);
        struct tm civil;
        gmtime_r(&seconds, &civil);
        ms = js_date_make_local_setter_ms(&civil, js_date_millis_from_ms(ms, seconds));
    }
    return js_date_time_clip(ms);
}

// v11: Date instance method dispatch
// method_id: 0=getTime, 1=getFullYear, 2=getMonth, 3=getDate,
//   4=getHours, 5=getMinutes, 6=getSeconds, 7=getMilliseconds,
//   8=toISOString, 9=toLocaleDateString
extern "C" Item js_date_method(Item date_obj, int method_id) {
    return js_date_method_with_ops(date_obj, method_id, &js_date_default_ops);
}

extern "C" Item js_date_method_with_ops(Item date_obj, int method_id, const JsDateOps* ops) {
    // extract epoch-ms from the _time property
    bool has_time = false;
    Item time_val = ops->read(date_obj, &has_time);

    // guard: if no _time property, receiver is not a Date object — TypeError per ES spec
    TypeId tv_type = get_type_id(time_val);
    if (!has_time || (tv_type != LMD_TYPE_FLOAT && tv_type != LMD_TYPE_INT && tv_type != LMD_TYPE_INT64)) {
        // The transpiler routes .toISOString() here unconditionally;
        // non-Date objects may have their own methods via prototype chain.
        if (ops == &js_date_default_ops && method_id == 8) { // toISOString
            Item mk = js_name_item("toISOString", 11);
            Item fn = js_get_reference(date_obj, mk);
            if (js_is_callable(fn)) {
                return js_call_function(fn, date_obj, nullptr, 0);
            }
        }
        return ops->error(false, "this is not a Date object");
    }

    double ms = js_date_number_to_double(time_val);
    if (method_id == 0) { // getTime
        return push_d(ms);
    }
    // NaN (Invalid Date) handling
    if (isnan(ms)) {
        if (method_id == 8) // toISOString: throw RangeError for Invalid Date
            return ops->error(true, "Invalid time value");
        if (method_id == 17 || method_id == 9) // toString, toLocaleDateString
            return js_name_item("Invalid Date", 12);
        return push_d(NAN);
    }
    time_t secs = js_date_seconds_from_ms(ms);
    struct tm tm;
    js_date_localtime_minute(ms, &tm);
    switch (method_id) {
        case 1: return (Item){.item = i2it(tm.tm_year + 1900)}; // getFullYear
        case 2: return (Item){.item = i2it(tm.tm_mon)};         // getMonth (0-based)
        case 3: return (Item){.item = i2it(tm.tm_mday)};        // getDate
        case 4: return (Item){.item = i2it(tm.tm_hour)};        // getHours
        case 5: return (Item){.item = i2it(tm.tm_min)};         // getMinutes
        case 6: return (Item){.item = i2it(tm.tm_sec)};         // getSeconds
        case 7: {                                                // getMilliseconds
            int millis = js_date_millis_from_ms(ms, secs);
            return (Item){.item = i2it(millis)};
        }
        case 8: { // toISOString
            char buf[40];
            char year_buf[16];
            struct tm utc;
            gmtime_r(&secs, &utc);
            int millis = js_date_millis_from_ms(ms, secs);
            js_date_format_iso_year(year_buf, sizeof(year_buf), utc.tm_year + 1900);
            snprintf(buf, sizeof(buf), "%s-%02d-%02dT%02d:%02d:%02d.%03dZ",
                year_buf, utc.tm_mon + 1, utc.tm_mday,
                utc.tm_hour, utc.tm_min, utc.tm_sec, millis);
            return js_name_item(buf);
        }
        case 9: { // toLocaleDateString
            char buf[32];
            snprintf(buf, sizeof(buf), "%d/%d/%04d",
                tm.tm_mon + 1, tm.tm_mday, tm.tm_year + 1900);
            return js_name_item(buf);
        }
        default: break;
    }
    // UTC variants: use gmtime_r
    if (method_id >= 10 && method_id <= 16) {
        struct tm utc;
        gmtime_r(&secs, &utc);
        switch (method_id) {
            case 10: return (Item){.item = i2it(utc.tm_year + 1900)}; // getUTCFullYear
            case 11: return (Item){.item = i2it(utc.tm_mon)};         // getUTCMonth (0-based)
            case 12: return (Item){.item = i2it(utc.tm_mday)};        // getUTCDate
            case 13: return (Item){.item = i2it(utc.tm_hour)};        // getUTCHours
            case 14: return (Item){.item = i2it(utc.tm_min)};         // getUTCMinutes
            case 15: return (Item){.item = i2it(utc.tm_sec)};         // getUTCSeconds
            case 16: {                                                 // getUTCMilliseconds
                int millis = js_date_millis_from_ms(ms, secs);
                return (Item){.item = i2it(millis)};
            }
            default: break;
        }
    }
    // toString: produce a human-readable date string parseable by new Date(str)
    if (method_id == 17) {
        struct tm utc;
        gmtime_r(&secs, &utc);
        // JS-style: "Thu Jun 09 3141 02:06:53 GMT+0000"
        char buf[64];
        char year_buf[16];
        js_date_format_year(year_buf, sizeof(year_buf), utc.tm_year + 1900);
        snprintf(buf, sizeof(buf), "%s %s %02d %s %02d:%02d:%02d GMT+0000",
            js_date_wday_names[utc.tm_wday], js_date_month_names[utc.tm_mon], utc.tm_mday,
            year_buf, utc.tm_hour, utc.tm_min, utc.tm_sec);
        return js_name_item(buf);
    }
    return ItemNull;
}

static Item js_date_to_json(Item this_val) {
    TypeId this_type = get_type_id(this_val);
    if (this_type == LMD_TYPE_NULL || this_type == LMD_TYPE_UNDEFINED ||
        this_val.item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Date.prototype.toJSON called on null or undefined");
    }
    Item obj = js_to_object(this_val);
    JS_ASSIGN_OR_RETURN(tv, js_to_primitive(obj, JS_HINT_NUMBER));
    TypeId tv_type = get_type_id(tv);
    if (tv_type == LMD_TYPE_INT || tv_type == LMD_TYPE_INT64 || tv_type == LMD_TYPE_FLOAT) {
        double tv_num = js_date_number_to_double(tv);
        if (isnan(tv_num) || isinf(tv_num)) return ItemNull;
    }
    Item iso_key = js_name_item("toISOString", 11);
    JS_ASSIGN_OR_RETURN(iso_fn, js_get_reference(obj, iso_key));
    if (!js_is_callable(iso_fn)) {
        return js_throw_type_error("Date.prototype.toJSON toISOString is not callable");
    }
    return js_call_function(iso_fn, obj, NULL, 0);
}

// process realm state is private to the active EvalContext. OS argv remains
// immutable input; each realm decides when to materialize its JS arrays.
// CLI setup occurs before an EvalContext exists, so these four bootstrap
// inputs deliberately remain control-plane configuration, never JS values.
static const char** js_process_bootstrap_argv_raw = NULL;
static const char** js_process_bootstrap_exec_argv_raw = NULL;
static int js_process_bootstrap_argc_raw = 0;
static int js_process_bootstrap_exec_argc_raw = 0;

JS_FORWARD_STATIC_EXPRESSION(bool*, js_process_exit_requested_slot, (void),
    js_active_runtime_state && js_process_state_ensure(&js_runtime_state)
        ? &js_runtime_state.process->exit_requested : NULL)
#define js_process_state (js_process_state_ensure(&js_runtime_state))
#define js_process_argv_items (js_process_state->argv)
#define js_process_exec_argv_items (js_process_state->exec_argv)
#define js_process_argv_raw js_process_bootstrap_argv_raw
#define js_process_exec_argv_raw js_process_bootstrap_exec_argv_raw
#define js_process_argc_raw js_process_bootstrap_argc_raw
#define js_process_exec_argc_raw js_process_bootstrap_exec_argc_raw
#define js_process_object (js_process_state->object)
#define js_process_exit_code_value (js_process_state->exit_code)
#define js_process_exit_requested_value (js_process_state->exit_requested)
#define js_process_exiting (js_process_state->exiting)
#define process_listener_map (js_process_state->listener_map)
#define process_total_listener_count (js_process_state->total_listener_count)
JS_FORWARD_STATIC_EXPRESSION(bool, js_process_ensure_roots, (void),
    (js_process_state && js_root_vector_ensure_registered(js_process_state)))

// root-range cleanup clears expired realm cache slots to zero, while an
// explicit realm reset uses ItemNull; neither value is a JS object.
JS_FORWARD_STATIC_EXPRESSION(bool, js_process_cache_is_empty, (Item value),
    value.item == 0 || value.item == ITEM_NULL)

// v20: Date setter methods — mutate internal _time timestamp
// method_id: 20=setTime, 21=setFullYear, 22=setMonth, 23=setDate,
//   24=setHours, 25=setMinutes, 26=setSeconds, 27=setMilliseconds,
//   30=setUTCFullYear, 31=setUTCMonth, 32=setUTCDate,
//   33=setUTCHours, 34=setUTCMinutes, 35=setUTCSeconds, 36=setUTCMilliseconds
// 40=getDay, 41=getUTCDay, 42=getTimezoneOffset, 43=valueOf, 44=toJSON,
// 45=toUTCString, 46=toDateString, 47=toTimeString
static void js_date_apply_setter_components(double* parts, int method_id,
        double v0, double v1, double v2, double v3,
        Item arg1, Item arg2, Item arg3) {
    // setter groups replace contiguous calendar fields; retain doubles until normalization.
    int first = method_id >= 30 ? method_id - 30 : method_id - 21;
    const int widths[] = {3, 2, 1, 4, 3, 2, 1};
    const double values[] = {v0, v1, v2, v3};
    const Item arguments[] = {ItemNull, arg1, arg2, arg3};
    for (int i = 0; i < widths[first]; i++)
        if (arguments[i].item != ItemError.item) parts[first + i] = values[i];
}

static double js_date_make_local_setter_ms(struct tm* tm, int old_millis) {
    tm->tm_isdst = -1;
    int new_year = tm->tm_year + 1900;
    int new_month = tm->tm_mon;
    int new_day = tm->tm_mday;
    int new_hour = tm->tm_hour;
    int new_minute = tm->tm_min;
    int new_second = tm->tm_sec;
    double local_ms = js_date_mktime_ms_or_fallback(tm, old_millis,
        new_year, new_month, new_day, new_hour, new_minute, new_second);
    time_t local_secs = js_date_seconds_from_ms(local_ms);
    struct tm local_tm;
    localtime_r(&local_secs, &local_tm);
    int offset_min = -(int)(get_tm_gmtoff(&local_tm) / 60);
    double day_value = js_date_make_day_double((double)new_year, (double)new_month, (double)new_day);
    double time_value = js_date_make_time_double((double)new_hour, (double)new_minute,
        (double)new_second, (double)old_millis);
    return js_date_make_date_double(day_value, time_value) + (double)offset_min * 60000.0;
}

extern "C" Item js_date_setter(Item date_obj, int method_id, Item arg0, Item arg1, Item arg2, Item arg3) {
    return js_date_setter_with_ops(date_obj, method_id, arg0, arg1, arg2, arg3, &js_date_default_ops);
}

extern "C" Item js_date_setter_with_ops(Item date_obj, int method_id,
        Item arg0, Item arg1, Item arg2, Item arg3, const JsDateOps* ops) {
    RootFrame roots(5);
    if (!roots.valid()) return ItemError;
    uint64_t homes[4] = {};
    Rooted<Item> owner(roots, date_obj),
        a0(roots, lambda_item_adopt_scalar_home(arg0, &homes[0])),
        a1(roots, lambda_item_adopt_scalar_home(arg1, &homes[1])),
        a2(roots, lambda_item_adopt_scalar_home(arg2, &homes[2])),
        a3(roots, lambda_item_adopt_scalar_home(arg3, &homes[3]));
    if (ops == &js_date_default_ops && method_id == 43 && get_type_id(date_obj) == LMD_TYPE_STRING) {
        return date_obj;
    }
    if (ops == &js_date_default_ops && method_id == 43 && get_type_id(date_obj) == LMD_TYPE_MAP) {
        bool own_value_of = false;
        Item fn = js_map_shape_lookup_ext(date_obj.map, "valueOf", 7, &own_value_of);
        if (own_value_of && js_is_callable(fn)) {
            return js_call_function(fn, date_obj, nullptr, 0);
        }
    }

    bool has_time = false;
    // Date's internal slot is intentionally hidden from ordinary property lookup;
    // setters must read the same own storage used by Date getters and constructors.
    Item time_val = ops->read(owner.get(), &has_time);

    // guard: if no _time property, receiver is not a Date object — TypeError per ES spec
    TypeId tv_type = get_type_id(time_val);
    if (!has_time || (tv_type != LMD_TYPE_FLOAT && tv_type != LMD_TYPE_INT && tv_type != LMD_TYPE_INT64)) {
        if (ops == &js_date_default_ops && method_id == 43) { // valueOf — non-Date: check own/prototype valueOf first
            // The transpiler unconditionally routes *.valueOf() here, so we must
            // handle non-Date objects by looking up their own valueOf function.
            Item vo_key = js_name_item("valueOf", 7);
            Item fn = js_get_reference(date_obj, vo_key);
            if (js_is_callable(fn)) {
                return js_call_function(fn, date_obj, nullptr, 0);
            }
            return date_obj;
        }
        if (ops == &js_date_default_ops && method_id == 44) { // toJSON — non-Date: check own/prototype toJSON first
            return js_date_to_json(date_obj);
        }
        return ops->error(false, "this is not a Date object");
    }

    double ms = js_date_number_to_double(time_val);

    auto is_present = [](Item v) -> bool {
        return v.item != ItemError.item;
    };

    auto store_ms = [&](double new_ms) -> Item {
        new_ms = js_date_time_clip(new_ms);
        return ops->store(owner.get(), new_ms);
    };

    // getDay / getUTCDay / getTimezoneOffset / valueOf / toJSON / toUTCString / toDateString / toTimeString
    if (method_id >= 40) {
        if (method_id == 51) { // setYear — Annex B
            // ES spec: ToNumber(symbol) throws TypeError
            if (js_is_symbol(arg0)) {
                return ops->error(false, "Cannot convert a Symbol value to a number");
            }
            double y = NAN;
            JS_ASSIGN_OR_RETURN(y_status, js_date_to_number_status(a0.get(), &y, ops->number));
            if (!isfinite(y)) return store_ms(NAN);
            y = js_date_to_integer(y);
            if (y >= 0 && y <= 99) y += 1900;
            bool base_was_nan = isnan(ms);
            double base_ms = base_was_nan ? 0.0 : ms;
            time_t base_secs = js_date_seconds_from_ms(base_ms);
            struct tm tm;
            if (base_was_nan) gmtime_r(&base_secs, &tm);
            else js_date_localtime_minute(base_ms, &tm);
            double parts[] = {y, (double)tm.tm_mon, (double)tm.tm_mday,
                (double)tm.tm_hour, (double)tm.tm_min, (double)tm.tm_sec,
                (double)js_date_millis_from_ms(base_ms, base_secs)};
            return store_ms(js_date_components_time(parts, true, false));
        }
        // NaN (Invalid Date) handling
        if (isnan(ms)) {
            if (method_id == 43) { // valueOf — return NaN
                return push_d(NAN);
            }
            if (method_id == 44) // toJSON — return null for Invalid Date
                return ItemNull;
            if (method_id == 45 || method_id == 46 || method_id == 47) // string representations
                return js_name_item("Invalid Date", 12);
            return push_d(NAN);
        }
        time_t secs = js_date_seconds_from_ms(ms);
        if (method_id == 40) { // getDay
            struct tm tm; js_date_localtime_minute(ms, &tm);
            return (Item){.item = i2it(tm.tm_wday)};
        }
        if (method_id == 41) { // getUTCDay
            struct tm utc; gmtime_r(&secs, &utc);
            return (Item){.item = i2it(utc.tm_wday)};
        }
        if (method_id == 42) { // getTimezoneOffset
            struct tm local_tm; localtime_r(&secs, &local_tm);
            // tm_gmtoff is seconds east of UTC; getTimezoneOffset returns minutes west of UTC
            int offset_min = -(int)(get_tm_gmtoff(&local_tm) / 60);
            return (Item){.item = i2it(offset_min)};
        }
        if (method_id == 43) { // valueOf — same as getTime
            return push_d(ms);
        }
        if (method_id == 44) { // toJSON — same as toISOString
            return js_date_to_json(date_obj);
        }
        if (method_id == 45) { // toUTCString
            struct tm utc; gmtime_r(&secs, &utc);
            char buf[64];
            char year_buf[16];
            js_date_format_year(year_buf, sizeof(year_buf), utc.tm_year + 1900);
            snprintf(buf, sizeof(buf), "%s, %02d %s %s %02d:%02d:%02d GMT",
                js_date_wday_names[utc.tm_wday], utc.tm_mday, js_date_month_names[utc.tm_mon],
                year_buf, utc.tm_hour, utc.tm_min, utc.tm_sec);
            return js_name_item(buf);
        }
        if (method_id == 46) { // toDateString
            struct tm tm; js_date_localtime_minute(ms, &tm);
            char buf[32];
            char year_buf[16];
            js_date_format_year(year_buf, sizeof(year_buf), tm.tm_year + 1900);
            snprintf(buf, sizeof(buf), "%s %s %02d %s",
                js_date_wday_names[tm.tm_wday], js_date_month_names[tm.tm_mon], tm.tm_mday, year_buf);
            return js_name_item(buf);
        }
        if (method_id == 47) { // toTimeString
            struct tm tm; js_date_localtime_minute(ms, &tm);
            struct tm offset_tm; localtime_r(&secs, &offset_tm);
            long gmtoff = get_tm_gmtoff(&offset_tm);
            int h_off = (int)(gmtoff / 3600);
            int m_off = (int)((gmtoff % 3600) / 60);
            if (m_off < 0) m_off = -m_off;
            char buf[64];
            snprintf(buf, sizeof(buf), "%02d:%02d:%02d GMT%+03d%02d",
                tm.tm_hour, tm.tm_min, tm.tm_sec, h_off, m_off);
            return js_name_item(buf);
        }
        if (method_id == 50) { // getYear — Annex B: returns year - 1900
            struct tm tm; js_date_localtime_minute(ms, &tm);
            return (Item){.item = i2it(tm.tm_year)}; // tm_year is already year - 1900
        }
        return ItemNull;
    }

    if (method_id == 20) { // setTime
        double new_ms = NAN;
        JS_ASSIGN_OR_RETURN(new_ms_status, js_date_to_number_status(a0.get(), &new_ms, ops->number));
        return store_ms(new_ms);
    }

    // Date setters (methods 21-36): local (21-27) and UTC (30-36)
    // ES spec: call ToNumber on all present arguments first (left-to-right, for side effects),
    // then check NaN on date/args, then compute. This ensures valueOf/toString side effects
    // and Symbol TypeError throws happen in the correct order.
    if (method_id >= 21 && method_id <= 36) {
        double v0 = NAN;
        JS_ASSIGN_OR_RETURN(v0_status, js_date_to_number_status(a0.get(), &v0, ops->number));

        double v1 = NAN;
        if (is_present(arg1)) {
            JS_ASSIGN_OR_RETURN(v1_status, js_date_to_number_status(a1.get(), &v1, ops->number));
        }
        double v2 = NAN;
        if (is_present(arg2)) {
            JS_ASSIGN_OR_RETURN(v2_status, js_date_to_number_status(a2.get(), &v2, ops->number));
        }
        double v3 = NAN;
        if (is_present(arg3)) {
            JS_ASSIGN_OR_RETURN(v3_status, js_date_to_number_status(a3.get(), &v3, ops->number));
        }

        // invalid receivers preserve callback writes except the full-year setters, which recover from +0.
        bool date_was_nan = isnan(ms);
        bool recover = method_id == 21 || method_id == 30;
        if (date_was_nan && !recover) return push_d(NAN);
        if (date_was_nan) ms = 0;
        bool local = method_id < 30;
        time_t seconds = js_date_seconds_from_ms(ms);
        struct tm tm;
        if (local && !date_was_nan) js_date_localtime_minute(ms, &tm);
        else gmtime_r(&seconds, &tm);
        double parts[] = {(double)tm.tm_year + 1900, (double)tm.tm_mon, (double)tm.tm_mday,
            (double)tm.tm_hour, (double)tm.tm_min, (double)tm.tm_sec,
            (double)js_date_millis_from_ms(ms, seconds)};
        js_date_apply_setter_components(parts, method_id, v0, v1, v2, v3, arg1, arg2, arg3);
        return store_ms(js_date_components_time(parts, local, false));
    }

    return ItemNull;
}

// v20: new Date(year, month [, day, hours, minutes, seconds, ms]) — multi-arg constructor
// ES §21.4.2.1 step 3: Call ToNumber on each present argument in left-to-right order
// (for side effects), THEN check NaN, THEN compute final time. Exceptions from any
// ToNumber must propagate immediately and halt remaining coercions.
extern "C" Item js_date_new_multi(Item args_array) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> arguments(roots, args_array), object(roots, ItemNull);
    int len = (int)js_array_length(arguments.get());
    double parts[7] = {NAN, NAN, 1, 0, 0, 0, 0};
    for (int i = 0; i < len && i < 7; i++) {
        JS_ASSIGN_OR_RETURN(status, js_date_to_number_status(js_elements_get_int(arguments.get(), i), &parts[i]));
    }
    double ms = js_date_components_time(parts, true, true);
    object.set(js_new_object_with_class(JS_CLASS_DATE));
    JS_ASSIGN_OR_RETURN(stored, js_date_default_ops.store(object.get(), ms));
    js_date_set_instance_prototype(object.get());
    return object.get();
}

// v20: Date.parse(string) — parse a date string, return ms since epoch
extern "C" Item js_date_parse(Item str_item) {
    JS_ASSIGN_OR_RETURN(str_val, js_to_string(str_item));
    return js_date_parse_text(it2s(str_val));
}

extern "C" Item js_date_parse_text(String* s) {
    if (!s || s->len == 0) {
        return push_d(NAN);
    }
    // ES spec: extended year "-000000" is invalid (year zero must be "+000000")
    if (s->len >= 7 && memcmp(s->chars, "-000000", 7) == 0) {
        return push_d(NAN);
    }
    double iso_ms;
    if (js_date_parse_iso_ms(s, &iso_ms)) {
        return push_d(iso_ms);
    }
    struct tm tm = {};
    // Try ISO 8601 first
    if (strptime(s->chars, "%Y-%m-%dT%H:%M:%S", &tm) ||
        strptime(s->chars, "%Y-%m-%d", &tm) ||
        strptime(s->chars, "%a, %d %b %Y %H:%M:%S", &tm) ||
        strptime(s->chars, "%d %b %Y %H:%M:%S", &tm) ||
        strptime(s->chars, "%a %b %d %Y %H:%M:%S", &tm) ||
        js_date_parse_full_month(s->chars, &tm) ||
        strptime(s->chars, "%c", &tm)) {
        time_t t = timegm(&tm);
        double ms = (double)t * 1000.0;
        return push_d(ms);
    }
    return push_d(NAN);
}

extern "C" void js_store_process_argv(int argc, const char** argv) {
    // Store C-level copy — no heap allocation (safe before runtime context is ready)
    js_process_argc_raw = argc;
    js_process_argv_raw = argv;
}

extern "C" const char* const* js_process_bootstrap_arguments(int* argc) {
    if (argc) *argc = js_process_argc_raw;
    return js_process_argv_raw;
}

extern "C" void js_store_process_exec_argv(int argc, const char** argv) {
    js_process_exec_argc_raw = argc;
    js_process_exec_argv_raw = argv;
    js_permission_init_from_argv(argc, argv);
}

static void js_set_process_argv_items(int argc, const char** argv, Item* slot) {
    RootFrame roots(1);
    Array* arr = array();
    Rooted<Item> arr_root(roots, (Item){.array = arr});
    for (int i = 0; i < argc; i++) {
        array_push(arr_root.get().array, js_name_item(argv[i]));
    }
    *slot = array_end(arr_root.get().array);
}

static Item js_get_process_argv_item(Item* slot, int raw_argc,
        const char** raw_argv, void (*set_items)(int, const char**)) {
    if (js_process_cache_is_empty(*slot) && raw_argc > 0) {
        set_items(raw_argc, raw_argv);
    }
    if (js_process_cache_is_empty(*slot)) {
        RootFrame roots(1);
        Array* arr = array();
        Rooted<Item> arr_root(roots, (Item){.array = arr});
        *slot = array_end(arr_root.get().array);
    }
    return *slot;
}
JS_FORWARD_VOID( js_set_process_argv, (int argc, const char** argv), js_set_process_argv_items, (argc, argv, &js_process_argv_items))
JS_FORWARD_VOID( js_set_process_exec_argv, (int argc, const char** argv), js_set_process_argv_items, (argc, argv, &js_process_exec_argv_items))
JS_FORWARD_ITEM(js_get_process_argv, (void), js_get_process_argv_item, (&js_process_argv_items, js_process_argc_raw, js_process_argv_raw, js_set_process_argv))
JS_FORWARD_ITEM(js_get_process_exec_argv, (void), js_get_process_argv_item, (&js_process_exec_argv_items, js_process_exec_argc_raw, js_process_exec_argv_raw, js_set_process_exec_argv))

JS_FORWARD_EXPRESSION(int, js_is_process_object_value, (Item object),
    !js_process_cache_is_empty(js_process_object) && object.item == js_process_object.item)

// process.exit([code])
extern "C" void js_process_emit_exit(int code); // forward declaration

extern "C" bool js_process_exit_requested(void) {
    bool* value = js_process_exit_requested_slot();
    return value && *value;
}

extern "C" Item js_process_exit(Item code_item) {
    int code = js_process_exit_code_value; // default to exitCode
    TypeId type = get_type_id(code_item);
    if (type == LMD_TYPE_INT) code = (int)it2i(code_item);
    else if (type == LMD_TYPE_FLOAT) code = (int)it2d(code_item);
    else if (type == LMD_TYPE_STRING) {
        String* s = it2s(code_item);
        char buf[64];
        int len = (int)s->len < (int)sizeof(buf) - 1 ? (int)s->len : (int)sizeof(buf) - 1;
        str_copy(buf, sizeof(buf), s->chars, len);
        code = atoi(buf);
    }
    // process.exit is a hard termination request; any remaining refed handles
    // are cleanup work, not event-loop liveness roots.
    js_process_exit_requested_value = true;
    // Fire 'exit' listeners before terminating (Node.js compatibility)
    js_process_emit_exit(code);
    exit(code);
}

extern "C" int js_process_current_exit_code(void) {
    if (!js_active_runtime_state) return 0;
    int code = js_process_exit_code_value;
    if (!js_process_cache_is_empty(js_process_object) &&
        context && context->name_pool) {
        Item prop = js_get_key_cstr(js_process_object, "exitCode");
        TypeId type = get_type_id(prop);
        if (type == LMD_TYPE_INT) code = (int)it2i(prop);
        else if (type == LMD_TYPE_FLOAT) code = (int)it2d(prop);
    }
    // The CLI rebinds the Runtime-owned context before querying this value;
    // exit status therefore stays local to the realm that executed the script.
    js_process_exit_code_value = code;
    return code;
}

// build process.env as a map of environment variables
static Item build_process_env(void) {
    // D6.3/D6.4.3: process sub-objects are published only after construction,
    // so their builder locals must remain exact roots across every property write.
    RootFrame roots(1);
    Rooted<Item> env_root(roots, js_new_object_with_class(JS_CLASS_PROCESS_ENV));
    Item env = env_root.get();
    extern char** environ;
    if (environ) {
        for (char** e = environ; *e; e++) {
            char* eq = strchr(*e, '=');
            if (eq) {
                Item key = js_name_item(*e, (size_t)(eq - *e));
                Item val = js_name_item(eq + 1, strlen(eq + 1));
                js_set_key_default(env, key, val);
            }
        }
    }
    const char* path_env = getenv("PATH");
    if (path_env && path_env[0]) {
        Item path_key = js_name_item("PATH", 4);
        if (!it2b(js_has_own_property(env, path_key))) {
            Item path_val = js_name_item(path_env, strlen(path_env));
            js_set_key_default(env, path_key, path_val);
        }
    }
    // Skip Node.js flag-checking in common test module — Lambda doesn't support V8 flags
    js_set_key_cstr(env, "NODE_SKIP_FLAG_CHECK", js_name_item("1", 1));
    return env_root.get();
}

static Item build_process_stdio(JsNativeP1 write_target, int fd) {
    RootFrame roots(1);
    Rooted<Item> stream_root(roots, js_new_object());
    js_set_key_cstr(stream_root.get(), "write", js_new_native_function(write_target));
    js_set_key_cstr(stream_root.get(), "fd", (Item){.item = i2it(fd)});
    js_set_key_cstr(stream_root.get(), "isTTY", (Item){.item = b2it(isatty(fd))});
    return stream_root.get();
}
JS_FORWARD_STATIC_ITEM(build_process_stderr, (void), build_process_stdio, (js_process_stderr_write, 2))
JS_FORWARD_STATIC_ITEM(build_process_stdout, (void), build_process_stdio, (js_process_stdout_write, 1))

// build process.stdin object with read() method and basic Readable-like interface
static Item build_process_stdin(void) {
    RootFrame roots(1);
    Rooted<Item> stdin_root(roots, js_new_object());
#define JS_PROCESS_STDIN_METHODS(M) \
    M("read", js_process_stdin_read) M("destroy", js_process_stdin_destroy) \
    M("setRawMode", js_process_stdin_setRawMode) M("on", js_process_stdin_on) \
    M("addListener", js_process_stdin_on) M("pipe", js_process_stdin_pipe) \
    M("resume", js_process_stdin_resume) M("pause", js_process_stdin_pause)
#define JS_PROCESS_STDIN_METHOD(name, target) \
    js_set_key_cstr(stdin_root.get(), name, js_new_native_function(target));
    JS_PROCESS_STDIN_METHODS(JS_PROCESS_STDIN_METHOD)
#undef JS_PROCESS_STDIN_METHOD
#undef JS_PROCESS_STDIN_METHODS
    js_set_key_cstr(stdin_root.get(), "fd", (Item){.item = i2it(0)});
    js_set_key_cstr(stdin_root.get(), "isTTY",
        (Item){.item = b2it(isatty(0))});
    return stdin_root.get();
}

// process.nextTick(callback, ...args) — queue callback before microtasks
extern "C" Item js_process_nextTick(Item rest_args) {
    int argc = js_array_length(rest_args);
    if (argc == 0) return make_js_undefined();
    Item callback = js_elements_get_int(rest_args, 0);
    if (!js_is_callable(callback)) {
        return js_throw_type_error("The \"callback\" argument must be of type function");
    }
    if (argc == 1) {
        // no extra args — enqueue callback directly
        js_next_tick_enqueue(callback);
    } else {
        // bind extra args: callback.bind(undefined, arg1, arg2, ...)
        int extra = argc - 1;
        Item* bound_args = LAMBDA_ALLOCA(extra, Item);
        for (int i = 0; i < extra; i++) {
            bound_args[i] = js_elements_get_int(rest_args, i + 1);
        }
        Item bound = js_bind_function(callback, make_js_undefined(), bound_args, extra);
        js_next_tick_enqueue(bound);
    }
    return make_js_undefined();
}

// process.binding(name) — deprecated, returns empty objects or specific bindings
extern "C" Item js_process_binding(Item name) {
    if (get_type_id(name) != LMD_TYPE_STRING) return js_new_object();
    String* s = it2s(name);
    // process.binding('natives') — return empty object (tests check it exists)
    // process.binding('config') — return config object
    if (s->len == 6 && memcmp(s->chars, "config", 6) == 0) {
        Item cfg = js_new_object();
        js_set_key_cstr(cfg, "hasOpenSSL", (Item){.item = ITEM_FALSE});
        js_set_key_cstr(cfg, "hasCrypto", (Item){.item = ITEM_TRUE});
        js_set_key_cstr(cfg, "fipsMode", (Item){.item = ITEM_FALSE});
        return cfg;
    }
    return js_new_object();
}

// process.dlopen(module, filename) — stub for native addon loading
JS_FORWARD_ITEM(js_process_dlopen, (Item module, Item filename), js_throw_type_error_code, ("ERR_DLOPEN_FAILED", "process.dlopen is not supported in Lambda"))

// Set.has() stub — always returns false (for allowedNodeEnvironmentFlags)
extern "C" Item js_set_has_stub(Item self, Item key) {
    (void)key;
    return (Item){.item = ITEM_FALSE};
}

// process.report.getReport() — return minimal diagnostic report
extern "C" Item js_process_report_getReport(void) {
    Item report = js_new_object();
    Item header = js_new_object();
    js_set_key_cstr(header, "nodeVersion", make_string_item("v20.0.0"));
    js_set_key_cstr(header, "platform",
#ifdef __APPLE__
        make_string_item("darwin"));
#elif defined(__linux__)
        make_string_item("linux"));
#else
        make_string_item("win32"));
#endif
    js_set_key_cstr(report, "header", header);
    return report;
}

// process.emitWarning(warning, type, code) — emit a warning
// Node.js: emits 'warning' event on process after the default stderr write.
extern "C" Item js_process_emitWarning(Item warning, Item type_item, Item code_item) {
    // Build a Warning object if warning is a string
    Item warning_obj;
    if (get_type_id(warning) == LMD_TYPE_STRING) {
        warning_obj = js_new_object();
        js_set_key_cstr(warning_obj, "message", warning);

        // Check if type_item is an options object { type, code, detail }
        if (get_type_id(type_item) == LMD_TYPE_MAP) {
            Item opt_type = js_get_key_cstr(type_item, "type");
            Item opt_code = js_get_key_cstr(type_item, "code");
            Item opt_detail = js_get_key_cstr(type_item, "detail");
            js_set_key_cstr(warning_obj, "name",
                get_type_id(opt_type) == LMD_TYPE_STRING ? opt_type :
                    make_string_item("Warning"));
            if (get_type_id(opt_code) == LMD_TYPE_STRING)
                js_set_key_cstr(warning_obj, "code", opt_code);
            if (get_type_id(opt_detail) == LMD_TYPE_STRING)
                js_set_key_cstr(warning_obj, "detail", opt_detail);
        } else {
            js_set_key_cstr(warning_obj, "name",
                get_type_id(type_item) == LMD_TYPE_STRING ? type_item :
                    make_string_item("Warning"));
            if (get_type_id(code_item) == LMD_TYPE_STRING) {
                js_set_key_cstr(warning_obj, "code", code_item);
            }
        }
    } else {
        warning_obj = warning;
    }

    Item warning_message = js_get_key_cstr(warning_obj, "message");
    if (get_type_id(warning_message) == LMD_TYPE_STRING) {
        String* msg = it2s(warning_message);
        if (msg) {
            char* line = mem_join2(msg->chars, msg->len, "\n", 1, MEM_CAT_JS_RUNTIME);
            Item line_item = (Item){.item = s2it(heap_strcpy(line, msg->len + 1))};
            mem_free(line);

            // warning observers expect the default stderr write to happen
            // before process emits the public 'warning' event.
            Item stderr_obj = js_get_key_cstr(js_process_object, "stderr");
            Item write_fn = js_get_key_cstr(stderr_obj, "write");
            if (js_is_callable(write_fn)) {
                JS_ASSIGN_OR_RETURN(write_result, js_call_function(write_fn, stderr_obj, &line_item, 1));
            } else {
                js_process_stderr_write(line_item);
            }
        }
    }

    js_process_emit(js_name_item("warning", 7), warning_obj);
    return make_js_undefined();
}

extern "C" Item js_node_throw_system_error(const char* syscall, int error_number) {
    if (!syscall) return ItemNull;
#ifndef _WIN32
    const char* code = error_number == ESRCH ? "ESRCH" :
        uv_err_name(uv_translate_sys_error(error_number));
#else
    const char* code = uv_err_name(uv_translate_sys_error(error_number));
#endif
    char message[128];
    snprintf(message, sizeof(message), "%s %s", syscall, code ? code : "UNKNOWN");
    RootFrame roots(4);
    Rooted<Item> message_root(roots, js_name_item(message, (int)strlen(message)));
    Rooted<Item> error_root(roots, js_new_error(message_root.get()));
    Rooted<Item> key_root(roots, js_name_item("code", 4));
    Rooted<Item> value_root(roots,
        js_name_item(code ? code : "UNKNOWN", (int)strlen(code ? code : "UNKNOWN")));
    js_set_key_default(error_root.get(), key_root.get(), value_root.get());
    key_root.set(js_name_item("errno", 5));
    js_set_key_default(error_root.get(), key_root.get(),
        (Item){.item = i2it((int64_t)-error_number)});
    key_root.set(js_name_item("syscall", 7));
    value_root.set(js_name_item(syscall, (int)strlen(syscall)));
    js_set_key_default(error_root.get(), key_root.get(), value_root.get());
    return js_throw_value(error_root.get());
}

// POSIX: process.getuid/getgid/geteuid/getegid
#ifndef _WIN32
#include <signal.h>
#endif

// build process.versions object
static Item build_process_versions(void) {
    RootFrame roots(1);
    Rooted<Item> versions_root(roots, js_new_object());
    js_set_key_cstr(versions_root.get(), "node", make_string_item("20.0.0"));
    js_set_key_cstr(versions_root.get(), "lambda", make_string_item("1.0.0"));
    js_set_key_cstr(versions_root.get(), "v8", make_string_item("0.0.0"));
    js_set_key_cstr(versions_root.get(), "uv", make_string_item("1.0.0"));
    js_set_key_cstr(versions_root.get(), "modules", make_string_item("115"));
    // the native crypto provider is mbedTLS; never advertise OpenSSL.
    js_set_key_cstr(versions_root.get(), "zlib", make_string_item("1.3.0"));
    js_set_key_cstr(versions_root.get(), "napi", make_string_item("9"));
    return versions_root.get();
}

template <typename Target>
JS_FORWARD_STATIC_VOID( js_process_set_method, (Item ns, const char* name, Target target,         int adapter_arity), js_install_native_method, (ns, name, target, adapter_arity))

// ─── process.on(event, listener) ────────────────────────────────────────────
// One dynamic event map owns every process listener, including lifecycle
// events, so delivery cannot diverge from process.listeners().

static void js_process_update_events_count(void);

static Item get_process_listener_map() {
    if (process_listener_map.item == 0) {
        if (!js_process_ensure_roots()) return ItemNull;
        process_listener_map = js_new_object();
    }
    return process_listener_map;
}

static void js_process_record_uncaught_handler_failure(void) {
    js_process_exit_code_value = 1;
    if (js_process_object.item != ITEM_NULL) {
        js_set_key_cstr(js_process_object, "exitCode", (Item){.item = i2it(1)});
    }
    log_error("js-process-uncaught-fatal: uncaughtException listener threw");
}

extern "C" Item js_process_on(Item event_name, Item listener) {
    TypeId etype = get_type_id(event_name);
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;
    if (!js_is_callable(listener)) return js_process_object;
    // also store in general listener map
    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) {
        arr = js_array_new(0);
        js_set_key_default(map, event_name, arr);
    }
    js_array_push(arr, listener);
    process_total_listener_count++;
    js_process_update_events_count();

    // return process for chaining
    return js_process_object;
}

static Item js_process_emit_args(Item event_name, Item* args, int arg_count) {
    TypeId etype = get_type_id(event_name);
    if (etype != LMD_TYPE_STRING && !js_key_is_symbol_c(event_name)) return (Item){.item = b2it(false)};

    bool is_uncaught = js_string_equals(event_name, "uncaughtException");

    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) return (Item){.item = b2it(false)};
    int64_t len = js_array_length(arr);
    if (len == 0) return (Item){.item = b2it(false)};
    for (int64_t i = 0; i < len; i++) {
        Item listener = js_elements_get_int(arr, i);
        if (js_is_callable(listener)) {
            Item listener_result = js_call_function(listener, js_process_object, args, arg_count);
            if (item_is_error(listener_result)) {
                if (is_uncaught) js_process_record_uncaught_handler_failure();
                return listener_result;
            }
        }
    }
    return (Item){.item = b2it(true)};
}

// process.emit(event, ...args) — emit an event on process
JS_FORWARD_ITEM(js_process_emit, (Item event_name, Item arg1), js_process_emit_args, (event_name, &arg1, 1))

extern "C" Item js_process_emit2(Item event_name, Item arg1, Item arg2) {
    Item args[2] = { arg1, arg2 };
    return js_process_emit_args(event_name, args, 2);
}

extern "C" void js_process_emit_exit(int code) {
    // Guard against double-firing (process.exit() fires then transpiler cleanup fires)
    if (js_process_exiting) return;
    js_process_exiting = true;
    Item code_item = (Item){.item = i2it((int64_t)code)};
    Item map = get_process_listener_map();
    Item listeners = js_get_key_default(map, js_name_item("exit", 4));
    if (get_type_id(listeners) != LMD_TYPE_ARRAY) return;
    JS_ARRAY_FOREACH(listener, listeners) {
        if (js_is_callable(listener)) {
            // Exit delivery has historically ignored listener failures while
            // continuing the remaining callbacks.
            js_call_function(listener, js_process_object, &code_item, 1);
        }
    }
}

extern "C" Item js_process_emit_before_exit(int code) {
    if (js_process_exiting) return ItemNull;
    Item code_item = (Item){.item = i2it((int64_t)code)};
    return js_process_emit_args(js_name_item("beforeExit", 10), &code_item, 1);
}

extern "C" void js_process_reset_listeners(void) {
    if (!js_active_runtime_state || !js_runtime_state.process) return;
    js_process_exiting = false;
    js_process_exit_requested_value = false;
    process_total_listener_count = 0;
    // don't reset process_listener_map — it'll be GC'd
    process_listener_map = (Item){0};
}

extern "C" Item js_process_removeListener(Item event_name, Item listener);

static Item js_process_once_wrapper(Item env_item, Item arg1, Item arg2) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    Item event_name = env[0];
    Item listener = env[1];
    Item wrapper = env[2];
    js_process_removeListener(event_name, wrapper);
    if (js_is_callable(listener)) {
        Item args[2] = { arg1, arg2 };
        return js_call_function(listener, js_process_object, args, 2);
    }
    return make_js_undefined();
}

// process.once(event, listener) — like process.on but fires only once
extern "C" Item js_process_once(Item event_name, Item listener) {
    TypeId etype = get_type_id(event_name);
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;
    if (!js_is_callable(listener)) return js_process_object;

    Item* env = js_alloc_env(3);
    env[0] = event_name;
    env[1] = listener;
    Item wrapper = js_new_native_closure(js_process_once_wrapper, 2, env, 3);
    env[2] = wrapper;
    return js_process_on(event_name, wrapper);
}

static void js_process_update_events_count(void) {
    js_set_key_cstr(js_process_object, "_eventsCount", (Item){.item = i2it((int64_t)process_total_listener_count)});
}

// process.removeListener(event, listener)
extern "C" Item js_process_removeListener(Item event_name, Item listener) {
    TypeId etype = get_type_id(event_name);
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;
    if (!js_is_callable(listener)) return js_process_object;

    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY || !arr.array) return js_process_object;

    int64_t len = js_array_length(arr);
    int64_t write = 0;
    int64_t removed = 0;
    for (int64_t read = 0; read < len; read++) {
        Item current = js_elements_get_int(arr, read);
        if (current.item == listener.item) {
            removed++;
            continue;
        }
        if (write != read) arr.array->items[write] = current;
        write++;
    }
    arr.array->length = write;
    if (removed > 0) {
        process_total_listener_count -= (int)removed;
        if (process_total_listener_count < 0) process_total_listener_count = 0;
        js_process_update_events_count();
    }
    return js_process_object;
}

// process.removeAllListeners(event)
extern "C" Item js_process_removeAllListeners(Item event_name) {
    extern void js_promise_note_unhandled_listener_reset(void);
    TypeId etype = get_type_id(event_name);
    if (etype == LMD_TYPE_UNDEFINED || event_name.item == ITEM_JS_UNDEFINED || event_name.item == ItemNull.item) {
        process_total_listener_count = 0;
        if (!js_process_ensure_roots()) return ItemNull;
        process_listener_map = js_new_object();
        js_process_update_events_count();
        js_promise_note_unhandled_listener_reset();
        return js_process_object;
    }
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;

    if (etype == LMD_TYPE_STRING &&
            js_string_equals(event_name, "unhandledRejection")) {
        js_promise_note_unhandled_listener_reset();
    }

    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) == LMD_TYPE_ARRAY && arr.array) {
        int64_t removed = js_array_length(arr);
        arr.array->length = 0;
        process_total_listener_count -= (int)removed;
        if (process_total_listener_count < 0) process_total_listener_count = 0;
        js_process_update_events_count();
    }
    return js_process_object;
}

// process.listenerCount(event) — return count of listeners for event
extern "C" Item js_process_listenerCount(Item event_name) {
    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) return (Item){.item = i2it(0)};
    return (Item){.item = i2it(js_array_length(arr))};
}

// process.listeners(event) — return array of listeners
extern "C" Item js_process_listeners(Item event_name) {
    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) return js_array_new(0);
    return arr;
}


extern "C" Item js_get_process_object_value(void) {
    if (js_process_cache_is_empty(js_process_object)) {
        if (!js_process_ensure_roots()) return ItemNull;
        js_process_object = js_object_create(ItemNull);

        // argv
        js_set_name_key(js_process_object, "argv", 4, js_get_process_argv());

        // pid, ppid
        js_set_key_cstr(js_process_object, "pid",
            (Item){.item = i2it((int64_t)getpid())});
        js_set_key_cstr(js_process_object, "ppid",
#ifdef _WIN32
            (Item){.item = i2it((int64_t)js_get_parent_pid_win32())});
#else
            (Item){.item = i2it((int64_t)getppid())});
#endif

        // platform, arch, version
#ifdef __APPLE__
        js_set_key_cstr(js_process_object, "platform", make_string_item("darwin"));
#elif defined(__linux__)
        js_set_key_cstr(js_process_object, "platform", make_string_item("linux"));
#elif defined(_WIN32)
        js_set_key_cstr(js_process_object, "platform", make_string_item("win32"));
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
        js_set_key_cstr(js_process_object, "arch", make_string_item("arm64"));
#elif defined(__x86_64__) || defined(_M_X64)
        js_set_key_cstr(js_process_object, "arch", make_string_item("x64"));
#endif

        js_set_key_cstr(js_process_object, "version", make_string_item("v20.0.0"));

        // Host-owned process lifecycle and event-loop methods.
        js_process_set_method(js_process_object, "exit", js_process_exit, 1);
        js_process_set_method(js_process_object, "nextTick", js_process_nextTick, -1);
#define JS_PROCESS_EVENT_METHODS(M) \
        M("on", js_process_on, 2) M("addListener", js_process_on, 2) \
        M("once", js_process_once, 2) M("emit", js_process_emit, 2) \
        M("off", js_process_removeListener, 2) M("removeListener", js_process_removeListener, 2) \
        M("removeAllListeners", js_process_removeAllListeners, 1) \
        M("listenerCount", js_process_listenerCount, 1) M("listeners", js_process_listeners, 1) \
        M("prependListener", js_process_on, 2) M("prependOnceListener", js_process_once, 2)
#define JS_PROCESS_INSTALL_EVENT_METHOD(name, target, arity) \
        js_process_set_method(js_process_object, name, target, arity);
        JS_PROCESS_EVENT_METHODS(JS_PROCESS_INSTALL_EVENT_METHOD)
#undef JS_PROCESS_INSTALL_EVENT_METHOD
#undef JS_PROCESS_EVENT_METHODS

        // versions object
        js_set_key_cstr(js_process_object, "versions", build_process_versions());

        // title
        js_set_key_cstr(js_process_object, "title", make_string_item("lambda"));

        // env
        js_set_key_cstr(js_process_object, "env", build_process_env());

        // stdout, stderr, stdin
        js_set_key_cstr(js_process_object, "stdout", build_process_stdout());
        js_set_key_cstr(js_process_object, "stderr", build_process_stderr());
        js_set_key_cstr(js_process_object, "stdin", build_process_stdin());

        // exitCode — default 0
        js_set_key_cstr(js_process_object, "exitCode", (Item){.item = i2it(0)});

        // execPath — absolute path to the lambda.exe binary
        if (js_process_argv_raw && js_process_argc_raw > 0) {
            char execpath_buf[1024];
            if (realpath(js_process_argv_raw[0], execpath_buf)) {
                js_set_key_cstr(js_process_object, "execPath",
                    js_name_item(execpath_buf, (int)strlen(execpath_buf)));
            } else {
                js_set_key_cstr(js_process_object, "execPath",
                    js_name_item(js_process_argv_raw[0]));
            }
        }

        js_set_key_cstr(js_process_object, "execArgv", js_get_process_exec_argv());

        // config — minimal process.config for Node.js compat
        {
            JS_ROOTS(roots, config_root, js_new_object(), variables_root, js_new_object());
            js_set_key_cstr(variables_root.get(), "v8_enable_i18n_support", (Item){.item = i2it(0)});
            js_set_key_cstr(variables_root.get(), "node_shared", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(variables_root.get(), "node_use_ffi", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(config_root.get(), "variables", variables_root.get());
            js_set_key_cstr(js_process_object, "config", config_root.get());
        }

        // features — minimal process.features for Node.js compat
        {
            RootFrame roots(1);
            Rooted<Item> features_root(roots, js_new_object());
#define JS_PROCESS_FEATURES(M) \
            M("inspector", ITEM_FALSE) M("debug", ITEM_FALSE) M("uv", ITEM_TRUE) \
            M("tls_alpn", ITEM_FALSE) M("tls_sni", ITEM_FALSE) M("tls_ocsp", ITEM_FALSE) \
            M("tls", ITEM_FALSE) M("ipv6", ITEM_TRUE) M("openssl_is_boringssl", ITEM_TRUE) \
            M("quic", ITEM_FALSE) M("cached_builtins", ITEM_TRUE) \
            M("require_module", ITEM_TRUE) M("typescript", ITEM_FALSE)
#define JS_PROCESS_SET_FEATURE(name, value) \
            js_set_key_cstr(features_root.get(), name, (Item){.item = value});
            JS_PROCESS_FEATURES(JS_PROCESS_SET_FEATURE)
#undef JS_PROCESS_SET_FEATURE
#undef JS_PROCESS_FEATURES
            js_set_key_cstr(js_process_object, "features", features_root.get());
        }

        // POSIX: process.getuid(), getgid(), geteuid(), getegid()
        // process.argv0 — the original argv[0] value
        js_set_key_cstr(js_process_object, "argv0", make_string_item("lambda"));

        // process.emitWarning(warning, type, code)
        js_set_native_key(js_process_object, js_name_item("emitWarning", 11), js_process_emitWarning);

        // process.release — Node.js compat
        {
            RootFrame roots(1);
            Rooted<Item> release_root(roots, js_new_object());
            js_set_key_cstr(release_root.get(), "name", js_name_item("node", 4));
            js_set_key_cstr(js_process_object, "release", release_root.get());
        }

        // process.binding(name) — deprecated, but tests check it exists
        {
            extern Item js_process_binding(Item name);
            js_set_native_key(js_process_object, js_name_item("binding", 7), js_process_binding);
            extern Item js_process_dlopen(Item module, Item filename);
            js_set_native_key(js_process_object, js_name_item("dlopen", 6), js_process_dlopen);
        }

        // process.allowedNodeEnvironmentFlags — Set of known flags
        {
            // Create an empty Set-like object with .has() method
            RootFrame roots(1);
            Rooted<Item> flags_root(roots, js_new_object());
            extern Item js_set_has_stub(Item self, Item key);
            js_set_key_cstr(flags_root.get(), "has", js_new_native_function(js_set_has_stub));
            js_set_key_cstr(js_process_object, "allowedNodeEnvironmentFlags", flags_root.get());
        }

        // process.report — diagnostic report stub
        {
            RootFrame roots(1);
            Rooted<Item> report_root(roots, js_new_object());
            extern Item js_process_report_getReport(void);
            js_set_key_cstr(report_root.get(), "getReport",
                js_new_native_function(js_process_report_getReport));
            js_set_key_cstr(report_root.get(), "directory", make_string_item(""));
            js_set_key_cstr(report_root.get(), "filename", make_string_item(""));
            js_set_key_cstr(report_root.get(), "compact", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(report_root.get(), "reportOnFatalError", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(report_root.get(), "reportOnSignal", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(report_root.get(), "reportOnUncaughtException", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(js_process_object, "report", report_root.get());
        }

        // `process` itself is an ordinary JS global. Activating node-core here
        // made every fresh realm retain Jube-owned caches despite never using a
        // Node API; require("process") performs the activation on actual use.
    }
    return js_process_object;
}

// =============================================================================
// setImmediate / clearImmediate
// =============================================================================

// setImmediate(callback) — schedule callback as a microtask (next tick)
extern "C" Item js_setImmediate(Item callback) {
    if (!js_is_callable(callback)) {
        return js_throw_type_error_code("ERR_INVALID_ARG_TYPE",
            "The \"callback\" argument must be of type function.");
    }
    extern Item js_setImmediate_timer(Item cb);
    return js_setImmediate_timer(callback);
}

// setImmediate with extra args passed as a JS array (used by transpiler)
extern "C" Item js_setImmediate_with_args(Item callback, Item args_array) {
    if (!js_is_callable(callback)) {
        return js_throw_type_error_code("ERR_INVALID_ARG_TYPE",
            "The \"callback\" argument must be of type function.");
    }
    extern Item js_setImmediate_timer_args(Item cb, Item args_array);
    return js_setImmediate_timer_args(callback, args_array);
}

// clearImmediate(id) — cancel a setImmediate
JS_FORWARD_VOID( js_clearImmediate, (Item id), js_clearTimeout, (id))

// =============================================================================
// structuredClone(value) — deep clone
// =============================================================================

static bool js_message_port_is_port(Item value);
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
        tid == LMD_TYPE_INT64 || tid == LMD_TYPE_UINT64 || js_is_bigint(value) ||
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
JS_FORWARD_STATIC_ITEM(structured_clone_impl, (Item value, int depth), structured_clone_transfer_impl, (value, ItemNull, depth))
JS_FORWARD_ITEM(js_structuredClone, (Item value), structured_clone_impl, (value, 0))
extern "C" Item js_structured_clone_with_ops(Item value, const JsStructuredCloneOps* ops) {
    return structured_clone_transfer_impl(value, ItemNull, 0, ops);
}

// =============================================================================
// Global Functions
// =============================================================================

extern "C" Item js_parseInt(Item str_item, Item radix_item) {
    // Convert first arg to string
    JS_ASSIGN_OR_RETURN(str_val, js_to_string(str_item));
    String* s = it2s(str_val);
    if (!s || s->len == 0) {
        return push_d(NAN);
    }

    // Get radix per ES spec: ToInt32(radix), then validate 2-36
    int radix = 10;
    bool radix_explicit = false;
    TypeId rtype = get_type_id(radix_item);
    if (rtype != LMD_TYPE_UNDEFINED) {
        // Convert radix to number (handles strings, booleans, boxed numbers, etc.)
        JS_ASSIGN_OR_RETURN(radix_num, js_to_number(radix_item));
        TypeId rn_type = get_type_id(radix_num);
        double rdbl = 0;
        if (rn_type == LMD_TYPE_INT) rdbl = (double)it2i(radix_num);
        else if (rn_type == LMD_TYPE_FLOAT) rdbl = it2d(radix_num);
        // ToInt32: NaN, Infinity, -Infinity → 0
        if (isnan(rdbl) || isinf(rdbl)) {
            radix = 0;
        } else {
            // ToInt32 per ES spec: modulo 2^32, then signed 32-bit
            double d = fmod(trunc(rdbl), 4294967296.0);
            if (d < 0) d += 4294967296.0;
            if (d >= 2147483648.0) d -= 4294967296.0;
            radix = (int)d;
        }
        radix_explicit = true;
    }
    if (radix == 0) { radix = 10; radix_explicit = false; }
    // Invalid radix: return NaN
    if (radix_explicit && (radix < 2 || radix > 36)) {
        return push_d(NAN);
    }

    // Null-terminate
    char buf[256];
    int len = s->len < 255 ? s->len : 255;
    str_copy(buf, sizeof(buf), s->chars, len);

    char* end_buf = buf + len;
    char* start = js_skip_ecma_whitespace(buf, end_buf);

    // Parse sign (before hex prefix per ES spec)
    int sign = 1;
    if (*start == '-') { sign = -1; start++; }
    else if (*start == '+') { start++; }

    // Auto-detect hex prefix (0x/0X) when no explicit radix
    if (!radix_explicit && start[0] == '0' && (start[1] == 'x' || start[1] == 'X')) {
        radix = 16;
        start += 2;
    } else if (radix == 16 && start[0] == '0' && (start[1] == 'x' || start[1] == 'X')) {
        start += 2; // skip 0x prefix even with explicit radix 16
    }

    // Manual parseInt per ES spec: accumulate as double to handle large values
    double result = 0;
    bool found_digit = false;
    while (*start) {
        int digit = -1;
        char ch = *start;
        if (ch >= '0' && ch <= '9') digit = ch - '0';
        else if (ch >= 'a' && ch <= 'z') digit = ch - 'a' + 10;
        else if (ch >= 'A' && ch <= 'Z') digit = ch - 'A' + 10;
        if (digit < 0 || digit >= radix) break;
        found_digit = true;
        result = result * radix + digit;
        start++;
    }
    if (!found_digit) {
        return push_d(NAN);
    }
    result *= sign;

    // Return as int if it fits, otherwise as double
    if (result >= -9007199254740992.0 && result <= 9007199254740992.0 &&
        result == (double)(int64_t)result) {
        return (Item){.item = i2it((int64_t)result)};
    }
    return push_d(result);
}

extern "C" Item js_parseFloat(Item str_item) {
    JS_ASSIGN_OR_RETURN(str_val, js_to_string(str_item));
    String* s = it2s(str_val);
    if (!s || s->len == 0) {
        return push_d(NAN);
    }

    char buf[256];
    int len = s->len < 255 ? s->len : 255;
    str_copy(buf, sizeof(buf), s->chars, len);

    char* p = js_skip_ecma_whitespace(buf, buf + len);

    // ES spec: parseFloat only parses StrDecimalLiteral — no hex (0x), no 0o, no 0b.
    // strtod parses hex on many platforms, so we must guard against it.
    // StrDecimalLiteral: [+-]? (Infinity | DecimalDigits [. DecimalDigits] [eE [+-] DecimalDigits] | . DecimalDigits [eE ...])
    char* start = p;
    if (*p == '+' || *p == '-') p++;
    if (*p == 'I') {
        // check for "Infinity"
        if (strncmp(p, "Infinity", 8) == 0) {
            return push_d((*start == '-') ? -HUGE_VAL : HUGE_VAL);
        }
        return push_d(NAN);
    }
    // must start with a decimal digit or '.'
    if ((*p < '0' || *p > '9') && *p != '.') {
        return push_d(NAN);
    }
    // '.' alone without a following digit is not valid
    if (*p == '.' && (p[1] < '0' || p[1] > '9')) {
        return push_d(NAN);
    }

    // scan to find the end of the valid decimal literal (no hex)
    char* q = p;
    while (*q >= '0' && *q <= '9') q++;         // integer part
    if (*q == '.') { q++; while (*q >= '0' && *q <= '9') q++; } // fractional part
    if (*q == 'e' || *q == 'E') {                // exponent
        q++;
        if (*q == '+' || *q == '-') q++;
        if (*q >= '0' && *q <= '9') { while (*q >= '0' && *q <= '9') q++; }
        else { q = q - (q[-1] == '+' || q[-1] == '-' ? 2 : 1); } // no digits after e → backtrack
    }

    // null-terminate at the end of valid decimal literal and parse
    char saved = *q;
    *q = '\0';
    char* endptr;
    double val = strtod(start, &endptr);
    *q = saved;

    if (endptr == start) {
        return push_d(NAN);
    }

    return push_d(val);
}

static Item js_prepare_number_predicate(Item value, Item* number) {
    // ES numeric predicates reject Symbols before invoking ToNumber.
    if (js_is_symbol(value)) {
        return js_throw_type_error("Cannot convert a Symbol value to a number");
    }
    *number = js_to_number(value);
    return item_is_error(*number) ? *number : js_status_ok();
}

extern "C" Item js_isNaN(Item value) {
    // ES spec: ToNumber(Symbol) throws TypeError
    Item num;
    JS_RETURN_IF_ERROR(js_prepare_number_predicate(value, &num));
    TypeId type = get_type_id(num);
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(num);
        return (Item){.item = isnan(d) ? ITEM_TRUE : ITEM_FALSE};
    }
    return (Item){.item = ITEM_FALSE};
}

extern "C" Item js_isFinite(Item value) {
    // ES spec: ToNumber(Symbol) throws TypeError
    Item num;
    JS_RETURN_IF_ERROR(js_prepare_number_predicate(value, &num));
    TypeId type = get_type_id(num);
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(num);
        return (Item){.item = isfinite(d) ? ITEM_TRUE : ITEM_FALSE};
    }
    if (type == LMD_TYPE_INT) {
        return (Item){.item = ITEM_TRUE};
    }
    return (Item){.item = ITEM_FALSE};
}

// =============================================================================
// Number Methods
// =============================================================================

// ES-spec rounding helper: round to 'keep' significant digits using round-half-up.
// Uses string-based rounding on snprintf output to avoid intermediate FP precision loss.
// out_digits: receives the rounded significant digit characters
// out_len: receives the count of significant digits
// out_exp: receives the (possibly adjusted) base-10 exponent
static void js_round_sig_digits(double abs_d, int keep,
                                char* out_digits, int* out_len, int* out_exp) {
    // Format with full double precision (20 decimal places = 21 sig digits)
    char wide[64];
    snprintf(wide, sizeof(wide), "%.20e", abs_d);

    // Parse: digit.digits e [+/-] exp
    char all_digits[32];
    int all_count = 0;
    char* p = wide;
    all_digits[all_count++] = *p++; // first significant digit
    if (*p == '.') p++;
    while (*p && *p != 'e' && all_count < 30) {
        all_digits[all_count++] = *p++;
    }
    int exp_val = 0;
    if (*p == 'e') exp_val = atoi(p + 1);

    // Copy first 'keep' digits (pad with '0' if needed)
    for (int i = 0; i < keep; i++) {
        out_digits[i] = (i < all_count) ? all_digits[i] : '0';
    }
    *out_len = keep;
    *out_exp = exp_val;

    // Check rounding digit at position 'keep'
    if (keep < all_count) {
        int rd = all_digits[keep] - '0';
        bool round_up = false;
        if (rd > 5) {
            round_up = true;
        } else if (rd == 5) {
            // ES spec: ties round up (pick larger n)
            // But first check if remaining digits make it > 0.5
            round_up = true; // assume tie → round up
            for (int i = keep + 1; i < all_count; i++) {
                if (all_digits[i] != '0') {
                    round_up = true; // definitely > 0.5
                    break;
                }
            }
        }
        if (round_up) {
            for (int i = keep - 1; i >= 0; i--) {
                out_digits[i]++;
                if (out_digits[i] <= '9') break;
                out_digits[i] = '0';
                if (i == 0) {
                    // Carry out: result becomes 10...0, adjust exponent
                    out_digits[0] = '1';
                    for (int j = 1; j < keep; j++) out_digits[j] = '0';
                    (*out_exp)++;
                }
            }
        }
    }
}

extern "C" Item js_toFixed(Item num_item, Item digits_item) {
    double num;
    TypeId type = get_type_id(num_item);
    if (type == LMD_TYPE_FLOAT) {
        num = it2d(num_item);
    } else if (type == LMD_TYPE_INT) {
        num = (double)it2i(num_item);
    } else {
        return js_to_string(num_item);
    }

    // Step 1-4 per spec: validate fractionDigits BEFORE checking NaN
    // ES spec: ToInteger(fractionDigits) — call ToNumber first, then truncate
    int digits = 0;
    TypeId dtype = get_type_id(digits_item);
    if (dtype == LMD_TYPE_UNDEFINED) {
        digits = 0;
    } else {
        // ES §7.1.4 ToNumber: Symbol → TypeError. Some js_to_number paths
        // currently return NaN silently for Symbols, which would let toFixed
        // fall through to digits=0 — spec mandates TypeError before any
        // RangeError checks.
        if (js_key_is_symbol_c(digits_item)) {
            return js_throw_type_error("Cannot convert a Symbol value to a number");
        }
        JS_ASSIGN_OR_RETURN(coerced, js_to_number(digits_item));
        TypeId ct = get_type_id(coerced);
        double fd = 0;
        if (ct == LMD_TYPE_INT) fd = (double)it2i(coerced);
        else if (ct == LMD_TYPE_FLOAT) fd = it2d(coerced);
        if (isnan(fd)) fd = 0;
        digits = (int)fd;
    }

    // ES spec: RangeError if digits < 0 or > 100
    if (digits < 0 || digits > 100) {
        return js_throw_range_error("toFixed() digits argument must be between 0 and 100");
    }

    // Step 5: If x is NaN, return "NaN"
    if (isnan(num)) return js_name_item("NaN", 3);

    // Step 6: If x is not finite, format Infinity
    if (isinf(num)) return num > 0
        ? js_name_item("Infinity", 8)
        : js_name_item("-Infinity", 9);

    // ES spec step 9: If x >= 10^21, return ToString(x)
    if (fabs(num) >= 1e21) {
        return js_to_string(num_item);
    }

    char buf[128];
    bool negative = num < 0;
    double abs_num = fabs(num);

    // Use string-based rounding: format with full precision, then round manually
    // to avoid intermediate floating-point precision loss
    if (abs_num == 0.0) {
        char* p = buf;
        if (negative) *p++ = '-';
        *p++ = '0';
        if (digits > 0) {
            *p++ = '.';
            for (int i = 0; i < digits; i++) *p++ = '0';
        }
        *p = '\0';
    } else {
        // Get significant digits and exponent via helper
        char sig[128];
        int sig_len, exp_val;
        // Number of significant digits needed: exponent + 1 + digits
        int exp_est = (int)floor(log10(abs_num));
        int keep = exp_est + 1 + digits;
        if (keep <= 0) {
            // Value is too small for any digit at this precision
            // Check if we should round up to 10^(-digits)
            char wide[64];
            snprintf(wide, sizeof(wide), "%.20e", abs_num);
            // The value is abs_num = sig * 10^we, we need to check if abs_num * 10^digits >= 0.5
            // i.e., if the (digits+1)th decimal place rounds up
            // Simplified: if keep == 0, check the first sig digit for >= 5
            // if keep < 0, result is always 0
            bool round_up = false;
            if (keep == 0) {
                // First sig digit determines rounding
                int first_digit = wide[0] - '0';
                if (first_digit > 5) round_up = true;
                else if (first_digit == 5) {
                    // Check remaining digits
                    round_up = true;
                    char* dp = wide + 2; // skip first digit and '.'
                    while (*dp && *dp != 'e') {
                        if (*dp != '0') { round_up = true; break; }
                        dp++;
                    }
                }
            }
            char* p = buf;
            if (round_up) {
                if (negative) *p++ = '-';
                // Result: 0.00...01 with digits decimal places
                *p++ = '0';
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < digits - 1; i++) *p++ = '0';
                    *p++ = '1';
                } else {
                    *p++ = '1'; // shouldn't happen since keep=0 implies exp+1+d=0
                }
            } else {
                *p++ = '0';
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < digits; i++) *p++ = '0';
                }
            }
            *p = '\0';
        } else {
            if (keep > 21) keep = 21; // clamp to double precision
            js_round_sig_digits(abs_num, keep, sig, &sig_len, &exp_val);
            // Build fixed-point string from significant digits and exponent
            // The number is: sig_digits * 10^(exp_val - sig_len + 1)
            // Integer part has exp_val + 1 digits, fractional part has digits digits
            char* p = buf;
            if (negative) *p++ = '-';
            int int_part_len = exp_val + 1; // number of digits before decimal
            if (int_part_len <= 0) {
                *p++ = '0';
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < -int_part_len && i < digits; i++) *p++ = '0';
                    int remaining = digits - (-int_part_len);
                    for (int i = 0; i < remaining && i < sig_len; i++) *p++ = sig[i];
                    int written = (-int_part_len) + (remaining < sig_len ? remaining : sig_len);
                    for (int i = written; i < digits; i++) *p++ = '0';
                }
            } else {
                for (int i = 0; i < int_part_len; i++) {
                    *p++ = (i < sig_len) ? sig[i] : '0';
                }
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < digits; i++) {
                        int si = int_part_len + i;
                        *p++ = (si < sig_len) ? sig[si] : '0';
                    }
                }
            }
            *p = '\0';
        }
    }
    return js_name_item(buf);
}

Item js_numeric_prototype_algorithm(Item num,
        JsNumericPrototypeOp operation, Item* args, int argc) {
    // D7.2.2: a direct intrinsic target supplies immutable operation policy;
    // observable method spelling cannot choose numeric semantics.
    // BigInt prototype methods
    if (get_type_id(num) == LMD_TYPE_DECIMAL) {
        Decimal* dec = (Decimal*)(num.item & 0x00FFFFFFFFFFFFFF);
        if (dec && dec->storage_kind == DECIMAL_BIGINT) {
            if (operation == JS_NUMERIC_TO_STRING) {
                int radix = 10;
                if (argc > 0 && get_type_id(args[0]) != LMD_TYPE_UNDEFINED) {
                    if (js_is_symbol_item(args[0])) {
                        return js_throw_type_error("Cannot convert a Symbol value to a number");
                    }
                    JS_ASSIGN_OR_RETURN(radix_item, js_to_number(args[0]));
                    TypeId rt = get_type_id(radix_item);
                    if (rt == LMD_TYPE_INT) radix = (int)it2i(radix_item);
                    else if (rt == LMD_TYPE_FLOAT) radix = (int)it2d(radix_item);
                    if (radix < 2 || radix > 36) {
                        return js_throw_range_error("toString() radix must be between 2 and 36");
                    }
                }
                char* s = bigint_to_cstring_radix(num, radix);
                if (!s) return ItemNull;
                Item result = js_name_item(s);
                mem_free(s);
                return result;
            }
            if (operation == JS_NUMERIC_VALUE_OF) {
                return num;
            }
            if (operation == JS_NUMERIC_TO_LOCALE_STRING) {
                return js_to_string(num);
            }
            // BigInt doesn't have toFixed, toPrecision, toExponential
            return js_throw_type_error("is not a function");
        }
    }

    if (operation == JS_NUMERIC_TO_FIXED) {
        Item digits = (argc > 0) ? args[0] : (Item){.item = i2it(0)};
        return js_toFixed(num, digits);
    }
    if (operation == JS_NUMERIC_TO_STRING) {
        // per spec: ToInteger(radix) + range check BEFORE NaN/Infinity handling
        if (argc > 0 && get_type_id(args[0]) != LMD_TYPE_UNDEFINED) {
            JS_ASSIGN_OR_RETURN(radix_item, js_to_number(args[0]));
            int radix = 10;
            TypeId rt = get_type_id(radix_item);
            if (rt == LMD_TYPE_INT) radix = (int)it2i(radix_item);
            else if (rt == LMD_TYPE_FLOAT) {
                double rd = it2d(radix_item);
                if (isnan(rd)) radix = 0; // will trigger RangeError
                else radix = (int)rd;
            }
            // v20: RangeError for invalid radix
            if (radix < 2 || radix > 36) {
                return js_throw_range_error("toString() radix must be between 2 and 36");
            }
            if (radix != 10) {
                // v20: Handle float-to-radix conversion (integer + fractional parts)
                TypeId nt = get_type_id(num);
                // Fast path: small non-negative integer with hex radix (0-255)
                // Avoids double conversion and division loop for the common case
                // of n.toString(16) in encoding loops.
                if (radix == 16 && nt == LMD_TYPE_INT) {
                    int64_t iv = it2i(num);
                    if (iv >= 0 && iv <= 0xFFFF) {
                        const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
                        char buf[8];
                        int pos = 8;
                        do {
                            buf[--pos] = digits[iv & 0xF];
                            iv >>= 4;
                        } while (iv > 0);
                        return js_name_item(buf + pos, 8 - pos);
                    }
                }
                if (radix == 16 && nt == LMD_TYPE_FLOAT) {
                    double fd = it2d(num);
                    if (fd >= 0.0 && fd <= 65535.0 && fd == floor(fd)) {
                        int64_t iv = (int64_t)fd;
                        const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
                        char buf[8];
                        int pos = 8;
                        do {
                            buf[--pos] = digits[iv & 0xF];
                            iv >>= 4;
                        } while (iv > 0);
                        return js_name_item(buf + pos, 8 - pos);
                    }
                }
                double dval = 0;
                if (nt == LMD_TYPE_INT) dval = (double)it2i(num);
                else if (nt == LMD_TYPE_FLOAT) dval = it2d(num);
                // Handle NaN/Infinity for non-10 radix
                if (isnan(dval)) return js_name_item("NaN", 3);
                if (isinf(dval)) return dval > 0
                    ? js_name_item("Infinity", 8)
                    : js_name_item("-Infinity", 9);
                bool negative = dval < 0;
                if (negative) dval = -dval;

                // Integer part
                uint64_t int_part = (uint64_t)dval;
                double frac_part = dval - (double)int_part;

                const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
                char buf[256];
                int pos = 128;
                buf[pos] = '\0';

                // Convert integer part
                if (int_part == 0) {
                    buf[--pos] = '0';
                } else {
                    while (int_part > 0) {
                        buf[--pos] = digits[int_part % radix];
                        int_part /= radix;
                    }
                }
                if (negative) buf[--pos] = '-';

                // Convert fractional part
                if (frac_part > 0) {
                    int frac_pos = 128;
                    buf[frac_pos++] = '.';
                    // Emit up to 20 fractional digits (sufficient precision)
                    int max_frac = 20;
                    for (int i = 0; i < max_frac && frac_part > 0; i++) {
                        frac_part *= radix;
                        int digit = (int)frac_part;
                        buf[frac_pos++] = digits[digit];
                        frac_part -= digit;
                        // Stop if remaining fraction is negligible
                        if (frac_part < 1e-15) break;
                    }
                    buf[frac_pos] = '\0';
                    return js_name_item(&buf[pos], frac_pos - pos);
                }
                return js_name_item(&buf[pos], 128 - pos);
            }
        }
        return js_to_string(num);
    }

    if (operation == JS_NUMERIC_VALUE_OF) {
        return num;
    }
    if (operation == JS_NUMERIC_TO_PRECISION) {
        if (argc < 1 || get_type_id(args[0]) == LMD_TYPE_UNDEFINED) return js_to_string(num);
        // per spec ES §21.1.3.5 step 3: ToNumber(precision) must throw TypeError on Symbol
        if (js_key_is_symbol_c(args[0])) {
            return js_throw_type_error("Cannot convert a Symbol value to a number");
        }
        // per spec: step 3 ToInteger(precision) before step 4 NaN/Infinity check
        JS_ASSIGN_OR_RETURN(prec_item, js_to_number(args[0]));
        int precision = 1;
        TypeId pt = get_type_id(prec_item);
        if (pt == LMD_TYPE_INT) precision = (int)it2i(prec_item);
        else if (pt == LMD_TYPE_FLOAT) precision = (int)it2d(prec_item);
        double d = 0;
        TypeId nt = get_type_id(num);
        if (nt == LMD_TYPE_INT) d = (double)it2i(num);
        else if (nt == LMD_TYPE_FLOAT) d = it2d(num);
        // Handle special cases (after ToInteger per spec)
        if (isnan(d)) return js_name_item("NaN", 3);
        if (isinf(d)) return d > 0
            ? js_name_item("Infinity", 8)
            : js_name_item("-Infinity", 9);
        // Range check after NaN/Infinity per spec
        if (precision < 1 || precision > 100) {
            return js_throw_range_error("toPrecision() argument must be between 1 and 100");
        }
        bool negative = d < 0;
        double abs_d = fabs(d);
        if (abs_d == 0.0) {
            // Handle ±0: 0, 0.0, 0.00, etc.
            char buf[128];
            char* p = buf;
            if (negative) *p++ = '-';
            *p++ = '0';
            if (precision > 1) {
                *p++ = '.';
                for (int i = 1; i < precision; i++) *p++ = '0';
            }
            *p = '\0';
            return js_name_item(buf, strlen(buf));
        }
        int exponent = (int)floor(log10(abs_d));
        char buf[256];
        // Use string-based rounding for all precisions
        char sig[128];
        int sig_len, sig_exp;
        js_round_sig_digits(abs_d, precision, sig, &sig_len, &sig_exp);
        exponent = sig_exp; // may be adjusted by carry

        // Format: choose fixed-point, small-decimal, or exponential
        if (exponent >= 0 && exponent < precision) {
            // Fixed-point: e.g. 123, 1.23, 12.3
            char* p = buf;
            if (negative) *p++ = '-';
            int int_digits = exponent + 1;
            for (int i = 0; i < int_digits && i < sig_len; i++) *p++ = sig[i];
            if (int_digits < sig_len) {
                *p++ = '.';
                for (int i = int_digits; i < sig_len; i++) *p++ = sig[i];
            }
            *p = '\0';
        } else if (exponent < 0 && exponent >= -6) {
            // Small number: 0.00123
            char* p = buf;
            if (negative) *p++ = '-';
            *p++ = '0';
            *p++ = '.';
            for (int i = 0; i < -(exponent + 1); i++) *p++ = '0';
            for (int i = 0; i < sig_len; i++) *p++ = sig[i];
            *p = '\0';
        } else {
            // Exponential: 1.23e+5 or 1.23e-7
            char* p = buf;
            if (negative) *p++ = '-';
            *p++ = sig[0];
            if (sig_len > 1) {
                *p++ = '.';
                for (int i = 1; i < sig_len; i++) *p++ = sig[i];
            }
            snprintf(p, sizeof(buf) - (size_t)(p - buf), "e%c%d",
                exponent >= 0 ? '+' : '-', exponent >= 0 ? exponent : -exponent);
        }
        return js_name_item(buf, strlen(buf));
    }
    if (operation == JS_NUMERIC_TO_EXPONENTIAL) {
        // per spec: step 2 ToInteger(fractionDigits) before step 4 NaN check
        bool has_frac = (argc >= 1 && get_type_id(args[0]) != LMD_TYPE_UNDEFINED);
        int frac = 0;
        if (has_frac) {
            // per spec ES §21.1.3.2 step 2: ToNumber(fractionDigits) must throw TypeError on Symbol
            if (js_key_is_symbol_c(args[0])) {
                return js_throw_type_error("Cannot convert a Symbol value to a number");
            }
            JS_ASSIGN_OR_RETURN(frac_item, js_to_number(args[0]));
            TypeId ft = get_type_id(frac_item);
            if (ft == LMD_TYPE_INT) frac = (int)it2i(frac_item);
            else if (ft == LMD_TYPE_FLOAT) frac = (int)it2d(frac_item);
        }
        double d = 0;
        TypeId nt = get_type_id(num);
        if (nt == LMD_TYPE_INT) d = (double)it2i(num);
        else if (nt == LMD_TYPE_FLOAT) d = it2d(num);
        // Handle special cases per spec (after ToInteger)
        if (isnan(d)) return js_name_item("NaN", 3);
        if (isinf(d)) return d > 0
            ? js_name_item("Infinity", 8)
            : js_name_item("-Infinity", 9);
        // Range check after NaN/Infinity per spec
        if (has_frac && (frac < 0 || frac > 100)) {
            return js_throw_range_error("toExponential() argument must be between 0 and 100");
        }
        char buf[256];
        bool negative = d < 0;
        double abs_d = fabs(d);
        if (abs_d == 0.0) {
            // Handle ±0 specially
            if (!has_frac) {
                snprintf(buf, sizeof(buf), "%s0e+0", negative ? "-" : "");
            } else {
                char* p = buf;
                if (negative) *p++ = '-';
                *p++ = '0';
                if (frac > 0) {
                    *p++ = '.';
                    for (int i = 0; i < frac; i++) *p++ = '0';
                }
                snprintf(p, sizeof(buf) - (size_t)(p - buf), "e+0");
            }
        } else {
            // ES spec: find e,n such that n × 10^(e-f) ≈ x, round half up
            if (!has_frac) {
                // No fractionDigits: use shortest unique representation
                // Try increasing precision until round-trip matches
                char* p = buf;
                if (negative) *p++ = '-';
                char tbuf[64];
                int best_frac = 0;
                for (int try_frac = 0; try_frac <= 20; try_frac++) {
                    snprintf(tbuf, sizeof(tbuf), "%.*e", try_frac, abs_d);
                    double roundtrip;
                    sscanf(tbuf, "%lf", &roundtrip);
                    if (roundtrip == abs_d) {
                        best_frac = try_frac;
                        break;
                    }
                    best_frac = try_frac;
                }
                snprintf(p, sizeof(buf) - (size_t)(p - buf), "%.*e", best_frac, abs_d);
            } else {
                // Use string-based rounding for ES-spec round-half-up
                char sig[128];
                int sig_len, sig_exp;
                js_round_sig_digits(abs_d, frac + 1, sig, &sig_len, &sig_exp);
                // Build exponential string
                char* p = buf;
                if (negative) *p++ = '-';
                *p++ = sig[0];
                if (frac > 0) {
                    *p++ = '.';
                    for (int i = 1; i < sig_len && i <= frac; i++) *p++ = sig[i];
                    // Pad with zeros if needed
                    for (int i = sig_len; i <= frac; i++) *p++ = '0';
                }
                snprintf(p, sizeof(buf) - (size_t)(p - buf), "e%c%d",
                    sig_exp >= 0 ? '+' : '-', sig_exp >= 0 ? sig_exp : -sig_exp);
            }
        }
        // Normalize exponent: remove leading zeros (e+07 -> e+7)
        char* e = strchr(buf, 'e');
        if (e) {
            char sign = e[1]; // '+' or '-'
            char* digits_p = e + 2;
            while (*digits_p == '0' && *(digits_p + 1)) digits_p++;
            char norm[16];
            snprintf(norm, sizeof(norm), "e%c%s", sign, digits_p);
            snprintf(e, sizeof(buf) - (size_t)(e - buf), "%s", norm);
        }
        return js_name_item(buf, strlen(buf));
    }

    if (operation == JS_NUMERIC_TO_LOCALE_STRING) {
        return js_to_string(num);
    }
    log_error("numeric-prototype-algorithm: unknown operation %d",
        (int)operation);
    return ItemError;
}

// =============================================================================
// String Methods (v5 additions)
// =============================================================================

static bool js_uri_try_decode_four_byte_cp(String* s, uint32_t* cp_out);
static Item js_uri_make_four_byte_string_from_cp(uint32_t cp);
extern "C" int64_t js_string_last_four_byte_uri_escape_cp(Item str_item);

#define g_uri_last_four_byte_string (js_runtime_state.string_caches->uri_last_four_byte_string)
#define g_uri_last_four_byte_cp (js_runtime_state.string_caches->uri_last_four_byte_cp)
#define g_uri_last_four_byte_epoch (js_runtime_state.string_caches->uri_last_four_byte_epoch)
#define g_last_from_char_code_string (js_runtime_state.string_caches->last_from_char_code_string)
#define g_last_from_char_code_cp (js_runtime_state.string_caches->last_from_char_code_cp)
#define g_last_from_char_code_epoch (js_runtime_state.string_caches->last_from_char_code_epoch)
#define g_ascii_char_pool (js_runtime_state.string_caches->ascii_chars)
#define g_ascii_char_pool_epoch (js_runtime_state.string_caches->ascii_chars_epoch)
#define js_decode_uri_component_error (js_runtime_state.string_caches->decode_uri_component_error)
#define js_decode_uri_component_error_epoch (js_runtime_state.string_caches->decode_uri_component_error_epoch)
#define js_decode_uri_error (js_runtime_state.string_caches->decode_uri_error)
#define js_decode_uri_error_epoch (js_runtime_state.string_caches->decode_uri_error_epoch)

static bool js_global_string_caches_ensure_roots(void) {
    if (!js_active_runtime_state) return false;
    RootVector* roots = js_runtime_state.string_caches;
    return js_root_vector_ensure_registered(roots);
}

static inline Item js_uri_make_four_byte_string(char* decoded) {
    String* result = (String*)heap_alloc(sizeof(String) + 5, LMD_TYPE_STRING);
    result->len = 4;
    result->flags = 0;
    result->is_ascii = false;
    str_copy(result->chars, 5, decoded, 4);
    return (Item){.item = s2it(result)};
}

// §7.2.B: per-epoch intern table for 1-byte ASCII strings.
// `heap_create_name` already interns by content via the name pool, but it does
// a content-keyed lookup on every call. For the only-128-possible-outputs case
// of 1-byte ASCII (returned by `str[i]`, `charAt`, `String.fromCharCode(n<128)`,
// and any single-char `js_make_small_string` allocator) we cache the pointer
// directly. Reset is keyed on the heap epoch so a batch-test heap rebuild
// invalidates the cache automatically — same idiom used by the four-byte URI
// and fromCharCode caches above.
static inline String* js_ascii_char_intern(int code) {
    bool cache_rooted = js_global_string_caches_ensure_roots();
    // shared string kernels also run without an LJS realm; an unrooted cache is not an owner.
    if (!cache_rooted) {
        char byte = (char)code;
        return heap_create_name(&byte, 1);
    }
    uint64_t epoch = js_get_heap_epoch();
    if (epoch != g_ascii_char_pool_epoch) {
        for (int i = 0; i < 128; i++) g_ascii_char_pool[i] = ItemNull;
        g_ascii_char_pool_epoch = epoch;
    }
    String* s = g_ascii_char_pool[code].item ? it2s(g_ascii_char_pool[code]) : NULL;
    if (!s) {
        char c = (char)code;
        s = heap_create_name(&c, 1);
        // D6.3.3: a context cache is an owning GC edge only after its exact
        // slot range is registered; otherwise collection can leave stale Items.
        if (cache_rooted) g_ascii_char_pool[code] = (Item){.item = s2it(s)};
    }
    return s;
}

static inline Item js_make_small_string(char* chars, int len, bool is_ascii) {
    if (len == 0) return ItemEmptyString;
    // §7.2.B fast path: a single ASCII byte has only 128 possible values, all
    // immutable; share the interned String* instead of heap-allocating.
    if (len == 1 && is_ascii) {
        unsigned char b = (unsigned char)chars[0];
        if (b < 128) {
            String* s = js_ascii_char_intern(b);
            if (s) return (Item){.item = s2it(s)};
        }
    }
    String* result = (String*)heap_alloc(sizeof(String) + len + 1, LMD_TYPE_STRING);
    result->len = len;
    result->flags = 0;
    result->is_ascii = is_ascii;
    str_copy(result->chars, len + 1, chars, len);
    return (Item){.item = s2it(result)};
}

// Public entrypoint so callers in other translation units (e.g. the substring
// path in js_runtime.cpp) can share the same interned 1-byte ASCII strings.
extern "C" Item js_intern_ascii_char(int code) {
    if (code < 0 || code > 127) return ItemNull;
    String* s = js_ascii_char_intern(code);
    if (!s) return ItemNull;
    return (Item){.item = s2it(s)};
}

static inline bool js_string_has_percent(String* s) {
    if (!s) return false;
    for (int i = 0; i < (int)s->len; i++) {
        if (s->chars[i] == '%') return true;
    }
    return false;
}

static Item js_from_char_code_to_uint16(Item code_item) {
    TypeId code_type = get_type_id(code_item);
    if (code_type == LMD_TYPE_INT) {
        int64_t value = it2i(code_item);
        int64_t mod = value % 65536;
        if (mod < 0) mod += 65536;
        return (Item){.item = i2it(mod)};
    }
    if (code_type == LMD_TYPE_INT64) {
        int64_t value = it2l(code_item);
        int64_t mod = value % 65536;
        if (mod < 0) mod += 65536;
        return (Item){.item = i2it(mod)};
    }
    JS_ASSIGN_OR_RETURN(num_item, js_to_number(code_item));
    double d = js_get_number(num_item);
    if (isnan(d) || isinf(d) || d == 0) return (Item){.item = i2it(0)};
    double integral = d < 0 ? ceil(d) : floor(d);
    double mod = fmod(integral, 65536.0);
    if (mod < 0) mod += 65536.0;
    return (Item){.item = i2it(((int64_t)mod) & 0xFFFF)};
}

static Item js_string_from_char_code_uint16(int code) {
    char buf[5]; // max 4 bytes for UTF-8 + null
    int len = (int)utf8_encode_wtf8((uint32_t)code, buf);
    buf[len] = '\0';

    Item result = js_make_small_string(buf, len, code < 128);
    if (js_global_string_caches_ensure_roots()) {
        g_last_from_char_code_string = result;
        g_last_from_char_code_cp = code;
        g_last_from_char_code_epoch = js_get_heap_epoch();
    }
    return result;
}

extern "C" Item js_string_fromCharCode(Item code_item) {
    JS_ASSIGN_OR_RETURN(code_value, js_from_char_code_to_uint16(code_item));
    int code = (int)it2i(code_value);
    return js_string_from_char_code_uint16(code);
}

extern "C" int64_t js_string_last_fromCharCode_cp(Item str_item) {
    if (str_item.item == g_last_from_char_code_string.item &&
        g_last_from_char_code_epoch == js_get_heap_epoch()) {
        return (int64_t)g_last_from_char_code_cp;
    }
    return -1;
}



extern "C" Item js_string_from_codes_with_ops(void* source, int64_t count, bool code_points,
        const JsStringCodeOps* ops) {
    if (count < 0 || count > (INT_MAX - (int64_t)sizeof(String) - 1) / 4) return ops->range_error();
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> value(roots, ItemNull);
    StrBuf* buffer = strbuf_new_cap((size_t)count * 4 + 1);
    if (!buffer) return ItemError;
    for (int64_t i = 0; i < count; i++) {
        value.set(ops->read(source, i));
        if (!item_is_error(value.get())) value.set(ops->to_number(value.get()));
        if (item_is_error(value.get())) { strbuf_free(buffer); return value.get(); }
        double number = it2d(value.get());
        if (code_points && (!isfinite(number) || trunc(number) != number || number < 0 || number > 0x10ffff)) {
            strbuf_free(buffer); return ops->range_error();
        }
        uint32_t code = code_points ? (uint32_t)number : (uint16_t)js_to_int32(number);
        char bytes[4];
        size_t length = utf8_encode_wtf8(code, bytes);
        strbuf_append_str_n(buffer, bytes, length);
    }
    // coerce once in source order; canonicalization joins adjacent surrogate arguments afterwards.
    if (!utf8_key_is_canonical(buffer->str, buffer->length)) {
        StrBuf* canonical = strbuf_new_cap(buffer->length + 1);
        if (!canonical) { strbuf_free(buffer); return ItemError; }
        canonical->length = utf8_canonical_key(buffer->str, buffer->length, canonical->str);
        canonical->str[canonical->length] = 0;
        strbuf_free(buffer); buffer = canonical;
    }
    return js_strbuf_take_item(buffer);
}
static Item js_string_from_code_sequence(Item source, bool typed_array, bool code_points = false) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, source);
    int64_t count = typed_array ? js_typed_array_length(source) : source.array->length;
    const JsStringCodeOps ops = {
        [](void* source, int64_t index) {
            Item owner = ((Rooted<Item>*)source)->get();
            return get_type_id(owner) == LMD_TYPE_MAP ? js_typed_array_get(owner, Item{.item = i2it(index)}) :
                owner.array->items[index];
        },
        code_points ? js_to_number : js_from_char_code_to_uint16,
        []() { return js_throw_range_error("Invalid code point or string length"); }
    };
    return js_string_from_codes_with_ops(&owner, count, code_points, &ops);
}

// Multi-argument String.fromCharCode accepts both ordinary arrays and typed arrays.
extern "C" Item js_string_fromCharCode_array(Item arr_item) {
    TypeId type = get_type_id(arr_item);
    if (type == LMD_TYPE_MAP && js_is_typed_array(arr_item)) {
        return js_string_from_code_sequence(arr_item, true);
    }
    if (!js_is_js_array(arr_item)) return js_string_fromCharCode(arr_item);
    return js_string_from_code_sequence(arr_item, false);
}

// String.fromCodePoint(cp) — single code point
extern "C" Item js_string_fromCodePoint(Item code_item) {
    JS_ASSIGN_OR_RETURN(num_item, js_to_number(code_item));
    double code_num = js_get_number(num_item);
    if (!isfinite(code_num) || floor(code_num) != code_num || code_num < 0 || code_num > 0x10FFFF) {
        return js_throw_range_error("Invalid code point");
    }
    int code = (int)code_num;
    char buf[5];
    int len = (int)utf8_encode_wtf8((uint32_t)code, buf);
    buf[len] = '\0';
    return (Item){.item = s2it(heap_strcpy(buf, len))};
}

// String.fromCodePoint(cp1, cp2, ...) — multiple code points via array
extern "C" Item js_string_fromCodePoint_array(Item arr_item) {
    if (!js_is_js_array(arr_item)) return js_string_fromCodePoint(arr_item);
    return js_string_from_code_sequence(arr_item, false, true);
}

#if JS_TEST262_FAST_PATHS
static int js_test262_item_to_int(Item item) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT) return (int)it2i(item);
    if (type == LMD_TYPE_FLOAT) return (int)it2d(item);
    if (type == LMD_TYPE_INT64) return (int)it2l(item);
    return 0;
}

static int64_t js_test262_build_string_count_range(Item range_item) {
    if (get_type_id(range_item) != LMD_TYPE_ARRAY || !range_item.array || range_item.array->length < 2) {
        return 0;
    }
    int start = js_test262_item_to_int(range_item.array->items[0]);
    int end = js_test262_item_to_int(range_item.array->items[1]);
    if (start < 0) start = 0;
    if (end > 0x10FFFF) end = 0x10FFFF;
    if (end < start) return 0;
    return (int64_t)end - start + 1;
}

static int js_test262_build_string_append_cp(char* buf, int pos, int cp) {
    if (cp < 0 || cp > 0x10FFFF) return pos;
    return pos + (int)utf8_encode_wtf8((uint32_t)cp, buf + pos);
}

// buildString(args) — test262 RegExp property-escape harness helper.
extern "C" Item js_test262_build_string(Item args_item) {
    Item lone_key = js_name_item("loneCodePoints", 14);
    Item ranges_key = js_name_item("ranges", 6);
    Item lone = js_get_key_default(args_item, lone_key);
    Item ranges = js_get_key_default(args_item, ranges_key);

    int64_t lone_len = (get_type_id(lone) == LMD_TYPE_ARRAY && lone.array) ? lone.array->length : 0;
    int64_t range_count = (get_type_id(ranges) == LMD_TYPE_ARRAY && ranges.array) ? ranges.array->length : 0;
    int64_t cp_count = lone_len;
    for (int64_t i = 0; i < range_count; i++) {
        cp_count += js_test262_build_string_count_range(ranges.array->items[i]);
    }
    if (cp_count <= 0) return (Item){.item = s2it(heap_strcpy("", 0))};

    char* buf = (char*)mem_alloc((size_t)cp_count * 4 + 1, MEM_CAT_JS_RUNTIME);
    int pos = 0;
    if (get_type_id(lone) == LMD_TYPE_ARRAY && lone.array) {
        for (int i = 0; i < lone.array->length; i++) {
            pos = js_test262_build_string_append_cp(buf, pos, js_test262_item_to_int(lone.array->items[i]));
        }
    }
    if (get_type_id(ranges) == LMD_TYPE_ARRAY && ranges.array) {
        for (int i = 0; i < ranges.array->length; i++) {
            Item range_item = ranges.array->items[i];
            if (get_type_id(range_item) != LMD_TYPE_ARRAY || !range_item.array || range_item.array->length < 2) continue;
            int start = js_test262_item_to_int(range_item.array->items[0]);
            int end = js_test262_item_to_int(range_item.array->items[1]);
            if (start < 0) start = 0;
            if (end > 0x10FFFF) end = 0x10FFFF;
            for (int cp = start; cp <= end; cp++) {
                pos = js_test262_build_string_append_cp(buf, pos, cp);
            }
        }
    }
    buf[pos] = '\0';
    Item result = (Item){.item = s2it(heap_strcpy(buf, pos))};
    mem_free(buf);
    return result;
}
#endif

// String.raw(template, ...substitutions) — tagged template literal
// Called with args[0]=template_object (has .raw property), args[1..]=substitutions
extern "C" Item js_string_raw(Item* args, int argc) {
    static const JsStringRawOps ops = {
        [](Item value) {
            // legacy boxing accepts nullish values; String.raw requires the throwing ToObject operation.
            JS_RETURN_IF_ERROR(js_require_object_coercible(value));
            return js_to_object(value);
        }, js_get_reference, js_to_number, js_to_string
    };
    return js_string_raw_with_ops(args, argc, &ops);
}
extern "C" Item js_string_raw_with_ops(Item* args, int argc, const JsStringRawOps* ops) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, argc ? args[0] : Item{.item = ITEM_JS_UNDEFINED});
    Rooted<Item> raw(roots, ItemNull), value(roots, ItemNull);
    object.set(ops->to_object(object.get()));
    if (item_is_error(object.get())) return object.get();
    raw.set(ops->get(object.get(), js_name_item("raw", 3)));
    if (item_is_error(raw.get())) return raw.get();
    raw.set(ops->to_object(raw.get()));
    if (item_is_error(raw.get())) return raw.get();
    value.set(ops->get(raw.get(), js_name_item("length", 6)));
    if (item_is_error(value.get())) return value.get();
    value.set(ops->to_number(value.get()));
    if (item_is_error(value.get())) return value.get();
    double number = it2d(value.get());
    int64_t length = isnan(number) || number <= 0 ? 0 : (int64_t)fmin(floor(number), 9007199254740991.0);
    StrBuf* buffer = strbuf_new();
    if (!buffer) return ItemError;
    // each raw segment is read/coerced before the corresponding substitution.
    for (int64_t i = 0; i < length; i++) {
        value.set(ops->get(raw.get(), Item{.item = i2it(i)}));
        if (!item_is_error(value.get())) value.set(ops->to_string(value.get()));
        if (item_is_error(value.get())) { strbuf_free(buffer); return value.get(); }
        strbuf_append_str_n(buffer, value.get().get_string()->chars, value.get().get_string()->len);
        if (i + 1 < length && i + 1 < argc) {
            value.set(ops->to_string(args[i + 1]));
            if (item_is_error(value.get())) { strbuf_free(buffer); return value.get(); }
            strbuf_append_str_n(buffer, value.get().get_string()->chars, value.get().get_string()->len);
        }
    }
    return js_strbuf_take_item(buffer);
}


// =============================================================================
// Console output helpers
// =============================================================================

static void js_console_write_to_stream(const char* data, int len, FILE* stream) {
    if (stream == stdout && js_host_hooks_redirect_stdout_to_stderr()) stream = stderr;
    fwrite(data, 1, len, stream);
    fflush(stream);
}
JS_FORWARD_VOID( js_console_write_to_stdout, (const char* data, int len), js_console_write_to_stream, (data, len, stdout))
JS_FORWARD_VOID( js_console_write_to_stderr, (const char* data, int len), js_console_write_to_stream, (data, len, stderr))

// =============================================================================
// Console multi-argument log
// =============================================================================

// check if a string contains printf-style format specifiers
static bool has_format_specifiers(String* s) {
    for (int i = 0; i < (int)s->len - 1; i++) {
        if (s->chars[i] == '%') {
            char next = s->chars[i + 1];
            if (next == 's' || next == 'd' || next == 'i' || next == 'f' ||
                next == 'j' || next == 'o' || next == 'O') {
                return true;
            }
        }
    }
    return false;
}

typedef enum JsConsoleLevel {
    JS_CONSOLE_DEBUG,
    JS_CONSOLE_INFO,
    JS_CONSOLE_WARN,
    JS_CONSOLE_ERROR,
} JsConsoleLevel;

static Item js_console_arg_to_string(Item value) {
    if (get_type_id(value) == LMD_TYPE_MAP &&
        js_class_is_error_like(js_class_id(value))) {
        Item name = js_get_key_cstr(value, "name");
        Item message = js_get_key_cstr(value, "message");
        String* name_string = get_type_id(name) == LMD_TYPE_STRING
            ? it2s(name) : nullptr;
        String* message_string = get_type_id(message) == LMD_TYPE_STRING
            ? it2s(message) : nullptr;
        StrBuf* rendered = strbuf_new();
        if (!rendered) return js_to_string(value);
        if (name_string && name_string->len > 0) {
            strbuf_append_str_n(rendered, name_string->chars, name_string->len);
        } else {
            strbuf_append_str(rendered, "Error");
        }
        if (message_string && message_string->len > 0) {
            strbuf_append_str(rendered, ": ");
            strbuf_append_str_n(rendered, message_string->chars,
                                message_string->len);
        }
        return js_strbuf_take_item(rendered);
    }
    return js_to_string(value);
}

static int js_console_format_args(Item* args, int argc, char* buf, int capacity) {
    // if first arg is a string with format specifiers and there are more args,
    // use util.format-style substitution (matches Node.js console.log behavior)
    int pos = 0;
    if (argc >= 2 && get_type_id(args[0]) == LMD_TYPE_STRING &&
        has_format_specifiers(it2s(args[0]))) {
        RootFrame roots(1);
        if (!roots.valid()) return 0;
        Rooted<Item> arr(roots, js_array_new(0));
        for (int i = 0; i < argc; i++) {
            js_array_push(arr.get(), args[i]);
        }
        Item formatted = js_host_hooks_format_console(arr.get());
        if (get_type_id(formatted) == LMD_TYPE_STRING) {
            String* s = it2s(formatted);
            if (s && s->len > 0) {
                int copy = (int)s->len < capacity - 1 ? (int)s->len : capacity - 1;
                memcpy(buf, s->chars, copy);
                pos = copy;
                return pos;
            }
        }
    }
    for (int i = 0; i < argc; i++) {
        if (i > 0 && pos < capacity - 1) buf[pos++] = ' ';
        // Error.prototype.toString can be shadowed or unavailable while an
        // exception sink is itself reporting a plugin failure. Console
        // diagnostics must still retain the error name and message.
        Item str = js_console_arg_to_string(args[i]);
        String* s = it2s(str);
        if (s && s->len > 0) {
            int copy = (int)s->len < capacity - 1 - pos ? (int)s->len : capacity - 1 - pos;
            memcpy(buf + pos, s->chars, copy);
            pos += copy;
        }
    }
    return pos;
}

static void js_console_emit(Item* args, int argc, JsConsoleLevel level,
                            const char* prefix = nullptr) {
    char buf[4096];
    int prefix_len = prefix ? (int)strlen(prefix) : 0;
    if (prefix_len) memcpy(buf, prefix, prefix_len);
    int message_len = prefix_len + js_console_format_args(args, argc,
        buf + prefix_len, (int)sizeof(buf) - prefix_len);

    // Browser documents and command-line scripts share one formatter so their
    // captured output cannot drift from the diagnostic log representation.
    switch (level) {
        case JS_CONSOLE_DEBUG: log_debug("js-console: %.*s", message_len, buf); break;
        case JS_CONSOLE_INFO: log_info("js-console: %.*s", message_len, buf); break;
        case JS_CONSOLE_WARN: log_warn("js-console: %.*s", message_len, buf); break;
        case JS_CONSOLE_ERROR: log_error("js-console: %.*s", message_len, buf); break;
    }

    if (message_len < (int)sizeof(buf) - 1) buf[message_len++] = '\n';
    if (level == JS_CONSOLE_WARN || level == JS_CONSOLE_ERROR) {
        js_console_write_to_stderr(buf, message_len);
    } else {
        js_console_write_to_stdout(buf, message_len);
    }
}
JS_FORWARD_VOID( js_console_log_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_INFO))
JS_FORWARD_VOID( js_console_warn_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_WARN))
JS_FORWARD_VOID( js_console_error_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_ERROR))
JS_FORWARD_VOID( js_console_debug_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_DEBUG))

// =============================================================================
// Console stub methods (count, clear, group, time, trace, assert, dir, table)
// =============================================================================

// console.count / console.countReset / console.time share one label record.
#define js_console_labels (js_runtime_state.console.labels)
#define js_console_group_depth (js_runtime_state.console.group_depth)

static JsConsoleLabel* js_console_label_find(const char* chars, int length) {
    if (!js_console_labels || !chars || length < 0) return NULL;
    for (int i = 0; i < js_console_labels->length; i++) {
        JsConsoleLabel* label = (JsConsoleLabel*)arraylist_get(js_console_labels, i);
        if (label && label->length == length &&
                memcmp(label->chars, chars, (size_t)length) == 0) return label;
    }
    return NULL;
}

static JsConsoleLabel* js_console_label_get_or_create(const char* chars, int length) {
    JsConsoleLabel* found = js_console_label_find(chars, length);
    if (found) return found;
    if (!chars || length < 0) return NULL;
    JsConsoleLabel* label = (JsConsoleLabel*)mem_calloc(1, sizeof(JsConsoleLabel),
        MEM_CAT_JS_RUNTIME);
    if (!label) return NULL;
    label->chars = mem_dup_n(chars, (size_t)length, MEM_CAT_JS_RUNTIME);
    if (!label->chars) {
        mem_free(label);
        return NULL;
    }
    label->length = length;
    if (!js_console_labels) js_console_labels = arraylist_new(8);
    if (!js_console_labels || !arraylist_append(js_console_labels, label)) {
        mem_free(label->chars);
        mem_free(label);
        return NULL;
    }
    return label;
}

static void js_console_resolve_label(Item label_item, bool coerce, char* label_buf,
        int label_buf_len, const char** label, int* label_len) {
    *label = "default";
    *label_len = 7;
    TypeId type = get_type_id(label_item);
    if (type == LMD_TYPE_STRING) {
        String* s = it2s(label_item);
        if (s && s->len > 0) {
            *label = s->chars;
            *label_len = (int)s->len;
        }
    } else if (coerce && type != LMD_TYPE_UNDEFINED) {
        Item string_item = js_to_string(label_item);
        String* s = it2s(string_item);
        if (s && s->len > 0) {
            int copy = (int)s->len < label_buf_len - 1 ? (int)s->len : label_buf_len - 1;
            str_copy(label_buf, label_buf_len, s->chars, copy);
            *label = label_buf;
            *label_len = copy;
        }
    }
}

extern "C" Item js_console_count_fn(Item label_item) {
    char buf[256];
    char label_buf[128];
    const char* label;
    int label_len;
    js_console_resolve_label(label_item, true, label_buf, (int)sizeof(label_buf), &label, &label_len);
    JsConsoleLabel* state = js_console_label_get_or_create(label, label_len);
    if (!state) return (Item){.item = ITEM_JS_UNDEFINED};
    state->count++;
    int n = snprintf(buf, sizeof(buf), "%.*s: %d\n", label_len, label, state->count);
    js_console_write_to_stdout(buf, n);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_countReset_fn(Item label_item) {
    char label_buf[128];
    const char* label;
    int label_len;
    js_console_resolve_label(label_item, true, label_buf, (int)sizeof(label_buf), &label, &label_len);
    JsConsoleLabel* state = js_console_label_get_or_create(label, label_len);
    if (state) state->count = 0;
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.time / console.timeEnd / console.timeLog
static double js_console_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

extern "C" Item js_console_time_fn(Item label_item) {
    const char* label;
    int label_len;
    char label_buf[1];
    js_console_resolve_label(label_item, false, label_buf, 1, &label, &label_len);
    JsConsoleLabel* state = js_console_label_get_or_create(label, label_len);
    if (state) {
        state->timer_started_ms = js_console_monotonic_ms();
        state->timer_active = true;
    }
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_timeEnd_fn(Item label_item) {
    const char* label;
    int label_len;
    char label_buf[1];
    js_console_resolve_label(label_item, false, label_buf, 1, &label, &label_len);
    JsConsoleLabel* state = js_console_label_find(label, label_len);
    if (state && state->timer_active) {
        double elapsed = js_console_monotonic_ms() - state->timer_started_ms;
        char buf[256];
        int n = snprintf(buf, sizeof(buf), "%.*s: %.3fms\n", label_len, label, elapsed);
        js_console_write_to_stdout(buf, n);
    }
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_timeLog_fn(Item label_item) {
    return js_console_timeEnd_fn(label_item); // same output, but doesn't clear timer
}

// console.clear — sends escape sequence when TTY, through process.stdout.write
extern "C" Item js_console_clear_fn(void) {
    // check process.stdout.isTTY
    Item process = js_get_process_object_value();
    if (process.item != ITEM_NULL) {
        Item stdout_obj = js_get_key_cstr(process, "stdout");
        if (stdout_obj.item != ITEM_NULL && get_type_id(stdout_obj) != LMD_TYPE_UNDEFINED) {
            Item isTTY = js_get_key_cstr(stdout_obj, "isTTY");
            if (js_is_truthy(isTTY)) {
                // ESC[1;1H ESC[0J — move cursor to 1,1 and clear screen down
                Item write_fn = js_get_key_cstr(stdout_obj, "write");
                if (js_is_callable(write_fn)) {
                    Item seq = js_name_item("\x1b[1;1H\x1b[0J", 10);
                    js_call_function(write_fn, stdout_obj, &seq, 1);
                }
            }
        }
    }
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.group / console.groupEnd — stubs
extern "C" Item js_console_group_fn(Item label_item) {
    if (get_type_id(label_item) == LMD_TYPE_STRING) {
        String* s = it2s(label_item);
        if (s && s->len > 0) {
            char buf[4096];
            int n = snprintf(buf, sizeof(buf), "%.*s\n", (int)s->len, s->chars);
            js_console_write_to_stdout(buf, n);
        }
    }
    js_console_group_depth++;
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_groupEnd_fn(void) {
    if (js_console_group_depth > 0) js_console_group_depth--;
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.trace — print stack trace stub
extern "C" Item js_console_trace_fn(Item label_item) {
    char buf[256];
    int n = 0;
    n += snprintf(buf + n, sizeof(buf) - n, "Trace");
    if (get_type_id(label_item) == LMD_TYPE_STRING) {
        String* s = it2s(label_item);
        if (s && s->len > 0) n += snprintf(buf + n, sizeof(buf) - n, ": %.*s", (int)s->len, s->chars);
    }
    n += snprintf(buf + n, sizeof(buf) - n, "\n");
    js_console_write_to_stdout(buf, n);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.dir — uses util.inspect-like output
extern "C" Item js_console_dir_fn(Item obj) {
    js_console_log(obj);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.table — simplified stub, just logs the value
extern "C" Item js_console_table_fn(Item data) {
    js_console_log(data);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_assert_span(Item* args, int argc) {
    if (argc && js_is_truthy(args[0])) return make_js_undefined();
    // Keep the message arguments in the shared formatter and only add the
    // Console Standard's separator when the first diagnostic value is a string.
    if (argc < 2) {
        js_console_emit(nullptr, 0, JS_CONSOLE_ERROR, "Assertion failed");
    } else {
        const char* prefix = get_type_id(args[1]) == LMD_TYPE_STRING
            ? "Assertion failed: " : "Assertion failed ";
        js_console_emit(args + 1, argc - 1, JS_CONSOLE_ERROR, prefix);
    }
    return make_js_undefined();
}

// =============================================================================
// instanceof operator — walks prototype chain
// =============================================================================

using JsFuncName = JsFunction;

static Item js_instanceof_impl(Item left, Item right, bool skip_symbol);
JS_FORWARD_STATIC_EXPRESSION(bool, js_instanceof_is_object_like_type, (TypeId type), (type == LMD_TYPE_MAP || type == LMD_TYPE_ARRAY || type == LMD_TYPE_FUNC || type == LMD_TYPE_ELEMENT || is_virtual_container_type_id(type)))
JS_FORWARD_STATIC_RETURN(bool, js_instanceof_can_walk_prototype, (Item item), js_is_js_array, (item) || js_instanceof_is_object_like_type(get_type_id(item)))

static Item js_prototype_chain_contains(Item left, Item target_proto) {
    TypeId target_type = get_type_id(target_proto);
    if (!js_instanceof_is_object_like_type(target_type)) {
        return (Item){.item = b2it(false)};
    }
    JS_ASSIGN_OR_RETURN(obj, js_get_prototype_of(left));
    int depth = 0;
    while (obj.item != 0 && obj.item != ItemNull.item && depth < 32) {
        if (obj.item == target_proto.item) return (Item){.item = b2it(true)};
        JS_ASSIGN_OR_RETURN_INTO(obj, js_get_prototype_of(obj));
        depth++;
    }
    return (Item){.item = b2it(false)};
}

static Item js_map_constructor_prototype_for_instanceof(Item right, bool* out_is_constructor) {
    if (out_is_constructor) *out_is_constructor = false;
    if (get_type_id(right) != LMD_TYPE_MAP) return ItemNull;

    JS_ASSIGN_OR_RETURN(public_proto, js_get_name_key(right, "prototype", 9));
    TypeId pt = get_type_id(public_proto);
    if (js_instanceof_is_object_like_type(pt)) {
        if (pt == LMD_TYPE_MAP) {
            JS_ASSIGN_OR_RETURN(public_ctor, js_get_name_key(public_proto, "constructor", 11));
            if (public_ctor.item == right.item) {
                if (out_is_constructor) *out_is_constructor = true;
                return public_proto;
            }
        }
    }
    return ItemNull;
}


// cross-realm VM errors are classified by the constructor's immutable
// intrinsic policy; observable `.name` is freely redefinable (D7.2.2).
JS_FORWARD_STATIC_EXPRESSION(bool, js_instanceof_is_host_error_constructor,
    (JsFuncName* fn), fn && js_class_is_error_like((JsClass)js_fn_intrinsic_class(fn)))

#define js_instanceof_is_vm_context_error js_is_vm_context_error
JS_FORWARD_ITEM(js_instanceof, (Item left, Item right), js_instanceof_impl, (left, right, false))

// OrdinaryHasInstance — same as instanceof but skips Symbol.hasInstance check
JS_FORWARD_ITEM(js_ordinary_has_instance, (Item left, Item right), js_instanceof_impl, (left, right, true))

static Item js_instanceof_impl(Item left, Item right, bool skip_symbol) {
    // right should be a constructor (a class). We check if left's prototype chain
    // contains right's prototype, with enum-backed built-in fallback for native
    // constructor functions.

    // ES spec: if right is not an object, throw TypeError
    TypeId rt = get_type_id(right);
    if (rt != LMD_TYPE_MAP && rt != LMD_TYPE_FUNC) {
        return js_throw_type_error("Right-hand side of 'instanceof' is not an object");
    }



    // v16: Check for Symbol.hasInstance on the right-hand constructor FIRST (before type check)
    // Per ES spec §7.3.21: if right[@@hasInstance] exists, call it
    if (!skip_symbol) {
        if (rt == LMD_TYPE_MAP || rt == LMD_TYPE_FUNC) {
            // @@hasInstance is a generated Symbol identity, not a byte key.
            Item sym_key = js_well_known_symbol_key(3);
            Item has_instance_fn = js_get_key_default(right, sym_key);
            // ES §12.10.4 step 3: ReturnIfAbrupt — propagate getter errors
            if (item_is_error(has_instance_fn)) return has_instance_fn;
            if (has_instance_fn.item != ItemNull.item &&
                get_type_id(has_instance_fn) != LMD_TYPE_UNDEFINED) {
                if (!js_is_callable(has_instance_fn)) {
                    return js_throw_type_error("@@hasInstance is not callable");
                }
                Item args[1] = { left };
                JS_ASSIGN_OR_RETURN(result, js_call_function(has_instance_fn, right, args, 1));
                return (Item){.item = b2it(js_is_truthy(result))};
            }
        }
    }

    if (js_is_proxy(right)) {
        if (!js_proxy_has_callable_target(right)) {
            return js_throw_type_error("Right-hand side of 'instanceof' is not callable");
        }
        JS_ASSIGN_OR_RETURN(proxy_proto, js_get_name_key(right, "prototype", 9));
        if (!js_instanceof_is_object_like_type(get_type_id(proxy_proto))) {
            // OrdinaryHasInstance observes the Proxy's property trap, but the
            // carrier MAP is not a legacy class object (D7.2.2).
            return js_throw_type_error("Function has non-object prototype in instanceof check");
        }
        return js_prototype_chain_contains(left, proxy_proto);
    }

    Item right_map_proto = ItemNull;
    bool right_map_is_constructor = false;
    if (rt == LMD_TYPE_MAP) {
        JS_ASSIGN_OR_RETURN_INTO(right_map_proto, js_map_constructor_prototype_for_instanceof(right, &right_map_is_constructor));
        if (!right_map_is_constructor) {
            return js_throw_type_error("Right-hand side of 'instanceof' is not callable");
        }
    }

    if (!js_instanceof_can_walk_prototype(left)) return (Item){.item = b2it(false)};

    if (rt == LMD_TYPE_MAP) {
        JS_ASSIGN_OR_RETURN(public_proto, js_get_name_key(right, "prototype", 9));
        if (js_instanceof_is_object_like_type(get_type_id(public_proto))) {
            JS_ASSIGN_OR_RETURN(contains, js_prototype_chain_contains(left, public_proto));
            if (js_is_truthy(contains)) return contains;
        }
    }

    // If right is a function, use ES spec OrdinaryHasInstance:
    // Walk left's __proto__ chain comparing against right.prototype
    TypeId right_type = get_type_id(right);
    if (right_type == LMD_TYPE_FUNC) {
        // v20: Get Func.prototype via property access (handles both Function and JsFunction)
        Item proto_key = js_name_item("prototype", 9);
        JsFuncName* right_fn = (JsFuncName*)right.function;
        if (right_fn->flags & JS_FUNC_FLAG_HAS_BOUND_THIS_G) {
            // Bound functions deliberately have no own `prototype`; ordinary
            // instance testing delegates to the stored target's instanceof
            // algorithm instead of interpreting the absent payload as data.
            RootFrame roots(1);
            Rooted<Item> target_root(roots, js_fn_bound(right_fn)->target);
            if (target_root.get().item == ItemNull.item ||
                    target_root.get().item == right.item) {
                return js_throw_type_error("Bound target is not callable");
            }
            return js_instanceof_impl(left, target_root.get(), false);
        }
        JS_ASSIGN_OR_RETURN(func_proto, js_get_key_default(right, proto_key));
        // ES spec 7.3.19 step 6: If Type(P) is not Object, throw TypeError
        TypeId fp_type = get_type_id(func_proto);
        if (!js_instanceof_is_object_like_type(fp_type)) {
            return js_throw_type_error("Function has non-object prototype in instanceof check");
        }
        if (js_instanceof_is_vm_context_error(left) &&
                js_instanceof_is_host_error_constructor(right_fn)) {
            // VM-created Errors are same-named but cross-realm; the shared host
            // prototype is an implementation detail, not an instanceof match.
            return (Item){.item = b2it(false)};
        }
        JS_ASSIGN_OR_RETURN(contains_func_proto, func_proto.item != ItemNull.item
            ? js_prototype_chain_contains(left, func_proto)
            : (Item){.item = b2it(false)});
        if (js_is_truthy(contains_func_proto)) {
            return contains_func_proto;
        }
        // Constructor display names are mutable metadata; prototype identity is
        // the only ordinary-instance fallback permitted by D7.2.2.
        return (Item){.item = b2it(false)};
    }

    if (right_type != LMD_TYPE_MAP) return (Item){.item = b2it(false)};

    TypeId rp_type = get_type_id(right_map_proto);
    if (!js_instanceof_is_object_like_type(rp_type)) {
        return js_throw_type_error("Function has non-object prototype in instanceof check");
    }
    JS_ASSIGN_OR_RETURN(contains_map_proto, js_prototype_chain_contains(left, right_map_proto));
    return contains_map_proto;
}

// instanceof check by constructor name for native function fallback.

// =============================================================================
// in operator — check if key exists in object/array
// =============================================================================

static Item js_in_prototype_chain(Item object, Item key) {
    RootFrame roots(3);
    Rooted<Item> object_root(roots, object);
    Rooted<Item> key_root(roots, key);
    Rooted<Item> proto_root(roots, ItemNull);
    if (!roots.valid()) return ItemError;
    proto_root.set(js_get_prototype_of(object_root.get()));
    if (item_is_error(proto_root.get())) return proto_root.get();
    for (int depth = 0;
            proto_root.get().item != ItemNull.item && depth < 32; depth++) {
        if (js_is_proxy(proto_root.get())) {
            Item proxy_result = ItemNull;
            if (js_dispatch_property_op(JS_EXOTIC_HAS_PROPERTY,
                    proto_root.get(), 0, key_root.get(), object_root.get(),
                    ItemNull, ItemNull, false, &proxy_result)) {
                return proxy_result;
            }
        }
        JS_ASSIGN_OR_RETURN(own,
            js_has_own_property(proto_root.get(), key_root.get()));
        if (it2b(own)) return (Item){.item = b2it(true)};
        Item previous = proto_root.get();
        proto_root.set(js_get_prototype_of(previous));
        if (item_is_error(proto_root.get())) return proto_root.get();
        if (proto_root.get().item == previous.item) break;
    }
    return (Item){.item = b2it(false)};
}

extern "C" Item js_in(Item key, Item object) {
    TypeId type = get_type_id(object);
    // ES spec: TypeError if RHS is not an object
    if (type != LMD_TYPE_MAP && type != LMD_TYPE_ARRAY &&
        !js_is_ordinary_numeric_array(object) && type != LMD_TYPE_FUNC
        && type != LMD_TYPE_ELEMENT && !is_virtual_container_type_id(type)) {
        return js_throw_type_error("Cannot use 'in' operator to search for a property in a non-object");
    }
    Item observable_symbol_key = key;
    bool has_symbol_key = js_key_is_symbol(key);
    if (get_type_id(key) == LMD_TYPE_STRING &&
        property_key_requires_identity(it2s(key)) &&
        property_key_kind(it2s(key)) == NAME_KEY_PRIVATE) {
        // Private `in` checks the exact brand-key association and never invokes
        // a Proxy [[HasProperty]] trap or follows an unbranded prototype chain.
        return js_private_in(object, key);
    }
    if (js_is_proxy(object)) {
        // Proxy traps expose a public Symbol value, while ordinary storage
        // needs the canonical NamePool record; keep the pre-ToPropertyKey
        // observable key at the adapter boundary.
        Item proxy_result = ItemNull;
        if (js_dispatch_property_op(JS_EXOTIC_HAS_PROPERTY, object, 0, key,
                object, ItemNull, ItemNull, false, &proxy_result)) {
            return proxy_result;
        }
    }
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    Item storage_key = js_property_storage_key(key);
    if (storage_key.item == ItemNull.item && js_key_is_symbol(key)) {
        return ItemError;
    }
    key = storage_key;
    if (js_is_resting_error(object)) {
        // Error instances keep user-defined own properties in a side map; the
        // carrier Map is not an ordinary shape table, so probing it directly
        // misses descriptor keys used by ToPropertyDescriptor.
        if (get_type_id(key) == LMD_TYPE_STRING) {
            String* error_key = it2s(key);
            Item value = ItemNull;
            if (error_key && js_error_own_property(object, error_key->chars,
                                                   (int)error_key->len, &value)) {
                return (Item){.item = b2it(true)};
            }
        } else {
            Item properties = js_error_properties_map(object, false);
            if (get_type_id(properties) == LMD_TYPE_MAP &&
                it2b(js_has_own_property(properties, key))) {
                return (Item){.item = b2it(true)};
            }
        }
        return js_in_prototype_chain(object,
            has_symbol_key ? observable_symbol_key : key);
    }
    // Ordinary storage uses the NameId compatibility route. Preserve the
    // direct Symbol for a Proxy reached later on the prototype chain.
    Item exotic_result = ItemNull;
    if (js_dispatch_property_op(JS_EXOTIC_HAS_PROPERTY, object, 0, key,
            object, ItemNull, ItemNull, false, &exotic_result)) return exotic_result;
    if (type == LMD_TYPE_MAP) {
        // JS semantics: numeric keys are coerced to strings (17 in obj === "17" in obj)
        if (get_type_id(key) == LMD_TYPE_INT || get_type_id(key) == LMD_TYPE_FLOAT) {
            char buf[64];
            if (get_type_id(key) == LMD_TYPE_INT) {
                snprintf(buf, sizeof(buf), "%lld", (long long)it2i(key));
            } else {
                double dv = it2d(key);
                if (dv != dv) snprintf(buf, sizeof(buf), "NaN");
                else if (dv == 1.0/0.0) snprintf(buf, sizeof(buf), "Infinity");
                else if (dv == -1.0/0.0) snprintf(buf, sizeof(buf), "-Infinity");
                else if (dv == 0.0) snprintf(buf, sizeof(buf), "0");
                else snprintf(buf, sizeof(buf), "%g", dv);
            }
            key = js_name_item(buf, strlen(buf));
        }
        // ES spec: ToPropertyKey converts non-symbol primitives to string
        // Handle bool, null, undefined (and any other non-string type)
        if (get_type_id(key) != LMD_TYPE_STRING) {
            key = js_to_string(key);
        }

        if (get_type_id(key) == LMD_TYPE_STRING || get_type_id(key) == LMD_TYPE_SYMBOL) {
            // String wrappers expose virtual indexed characters and length;
            // their ordinary shape contains the storage fields but the length
            // probe must still participate in HasProperty for `with` bindings.
            if (get_type_id(key) == LMD_TYPE_STRING &&
                    js_class_id(object) == JS_CLASS_STRING) {
                String* string_key = it2s(key);
                if (string_key && string_key->len == 6 &&
                        strncmp(string_key->chars, "length", 6) == 0) {
                    return (Item){.item = ITEM_TRUE};
                }
                if (js_string_exotic_index_in_range(object, string_key)) {
                    return (Item){.item = ITEM_TRUE};
                }
            }
            // 1. check own data property
            JsShapeSlotStatus own_status = js_own_shape_slot_status_key(
                object, key, NULL, NULL);
            if (own_status == JS_SHAPE_SLOT_DATA || own_status == JS_SHAPE_SLOT_ACCESSOR) return (Item){.item = b2it(true)};
            // 2. Phase-5D: legacy __get_/__set_ probes removed. A bare-name
            //    virtual IS_ACCESSOR entry is reported directly by step 1.
            // 3. walk the heterogeneous prototype chain without invoking
            // getters. %Function.prototype% is a FUNC carrier, so a MAP-only
            // loop made class constructors fail ordinary HasProperty.
            return js_in_prototype_chain(object,
                has_symbol_key ? observable_symbol_key : key);
        } else {
            // non-string key: fall back to map_get
            Item result = map_get(object.map, key);
            if (result.item != ItemNull.item) return (Item){.item = b2it(true)};
        }
        return js_in_prototype_chain(object, key);
    }
    if (type == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(object)) {
        // check if index is valid and not a deleted hole
        int64_t idx = -1;
        js_array_item_to_index(key, &idx);
        if (get_type_id(key) == LMD_TYPE_STRING) {
            String* sk = it2s(key);
            // Also check "length" for arrays
            if (sk && sk->len == 6 && strncmp(sk->chars, "length", 6) == 0) {
                return (Item){.item = b2it(true)};
            }
        }
        Array* arr = object.array;
        // The owned tail is not part of the JS indexed-element range.
        if (idx >= 0 && idx < arr->length && idx < container_dense_capacity(arr)) {
            // v25: check for deleted sentinel (array hole) — fall through to prototype
            if (arr->items[idx].item != JS_DELETED_SENTINEL_VAL) {
                return (Item){.item = b2it(true)};
            }
            // hole — fall through to prototype chain check
        }
        // Check companion map for own properties (e.g. arguments overflow)
        if (idx >= 0 && js_array_has_props(arr)) {
            int idx_len = 0;
            const char* idx_buf = js_property_index_chars(idx, &idx_len);
            if (!idx_buf) return (Item){.item = b2it(false)};
            Map* pm = js_array_props(arr);
            Item pm_item = (Item){.map = pm};
            JsShapeSlotStatus status = js_own_shape_slot_status(pm_item, idx_buf, idx_len, NULL, NULL);
            if (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) return (Item){.item = b2it(true)};
            if (js_array_sparse_has_index(object, idx)) return (Item){.item = b2it(true)};
        }
        // Walk prototype chain for numeric keys (inherited indexed properties)
        if (idx >= 0) {
            return js_in_prototype_chain(object, key);
        }
        // Non-numeric string key: check companion-map own properties, then walk
        // Array.prototype chain (e.g. Array.prototype.value set by user code).
        if (get_type_id(key) == LMD_TYPE_STRING) {
            String* sk = it2s(key);
            if (sk && sk->len > 0) {
                if (js_array_has_props(arr)) {
                    Map* pm = js_array_props(arr);
                    Item pm_item = (Item){.map = pm};
                    JsShapeSlotStatus status = js_own_shape_slot_status(pm_item, sk->chars, (int)sk->len, NULL, NULL);
                    if (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) return (Item){.item = b2it(true)};
                    // Phase 5D array migration: legacy __get_<name>/__set_<name>
                    // probes removed for named keys. Named-key accessors are stored
                    // as IS_ACCESSOR + JsAccessorPair under the bare name (found by
                    // the fast probe above). Numeric indices retain legacy markers.
                }
                return js_in_prototype_chain(object, key);
            }
        }
        return js_in_prototype_chain(object, key);
    }
    if (type == LMD_TYPE_FUNC) {
        // Check function own properties (properties_map, name, length, prototype)
        if (it2b(js_has_own_property(object, key))) return (Item){.item = b2it(true)};
        return js_in_prototype_chain(object, key);
    }
    return (Item){.item = b2it(false)};
}


// =============================================================================
// Object.create — create new object with specified prototype
// =============================================================================

extern "C" Item js_object_create(Item proto) {
    // Per spec: proto must be Object or null, else TypeError
    TypeId pt = get_type_id(proto);
    bool is_null = (proto.item == ITEM_NULL || proto.item == 0 || pt == LMD_TYPE_NULL);
    bool is_object = (pt == LMD_TYPE_MAP || js_is_js_array(proto) ||
        pt == LMD_TYPE_ELEMENT || pt == LMD_TYPE_FUNC);
    if (!is_null && !is_object) {
        return js_throw_type_error("Object prototype may only be an Object or null");
    }
    Item obj = js_new_object();
    if (is_object) {
        js_set_prototype(obj, proto);
    } else if (is_null) {
        // Object.create(null) must publish the internal [[Prototype]] slot;
        // a public "__proto__" entry is ordinary data and is ignored by
        // Object.getPrototypeOf after Tune6's public/internal split (D3.4.7).
        js_set_prototype(obj, ItemNull);
    }
    return obj;
}

// =============================================================================
// Object.getPrototypeOf — returns enriched prototype with methods/getters
// =============================================================================
// In standard JS, class methods and getters live on the prototype object.
// In our engine, they live on each instance. To support $clone() patterns like
// Object.create(Object.getPrototypeOf(this)), we create a rich prototype that
// includes metadata-derived class behavior, __get_*, __set_*, and
// function-valued entries from the source instance, chained to the original
// prototype for instanceof support.

// Forward declarations for %TypedArray% intrinsic (defined later in file)
JS_FORWARD_RETURN(bool, js_is_typed_array_ctor_name, (const char* name, int len), js_builtin_global_has_flag, (name, len, JS_BUILTIN_GLOBAL_TYPED_ARRAY))

// v90: GeneratorFunction.prototype singletons are realm slots, alongside the
// module namespace cache. They are observable identities, not intrinsic
// catalog entries, so keeping them in the dynamic realm store avoids another
// fixed singleton span (D6.3.5; JSCU29).
static Item* js_generator_function_proto_cache_slot(bool is_async) {
    return js_realm_slot(&js_runtime_state.realm_slots, is_async
        ? JS_REALM_SLOT_ASYNC_GENERATOR_FUNCTION_PROTOTYPE
        : JS_REALM_SLOT_GENERATOR_FUNCTION_PROTOTYPE);
}

static Item* js_async_function_proto_cache_slot(void) {
    return js_realm_slot(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_ASYNC_FUNCTION_PROTOTYPE);
}

static JsRealmSlotId js_suspended_constructor_slot(bool generator, bool asynchronous) {
    return !generator ? JS_REALM_SLOT_ASYNC_FUNCTION_CONSTRUCTOR
        : asynchronous ? JS_REALM_SLOT_ASYNC_GENERATOR_FUNCTION_CONSTRUCTOR
        : JS_REALM_SLOT_GENERATOR_FUNCTION_CONSTRUCTOR;
}

using JsFuncFlagsAccess = JsFunction;
#define JS_FUNC_FLAG_GENERATOR_EARLY 1

static Item js_setup_dynamic_function_prototype(Item proto, Item ctor_fn,
        const char* ctor_name) {
    if (get_type_id(proto) != LMD_TYPE_MAP) return ItemNull;
    Item function_ctor = js_get_constructor(js_name_item("Function", 8));
    if (get_type_id(function_ctor) == LMD_TYPE_FUNC) {
        Item function_proto = js_get_name_key(function_ctor, "prototype", 9);
        if (get_type_id(function_proto) == LMD_TYPE_MAP ||
                get_type_id(function_proto) == LMD_TYPE_FUNC) {
            js_set_prototype(proto, function_proto);
        }
    }
    if (get_type_id(ctor_fn) == LMD_TYPE_FUNC) {
        JsFuncFlagsAccess* fn = (JsFuncFlagsAccess*)ctor_fn.function;
        js_set_function_name(ctor_fn, js_name_item(ctor_name, strlen(ctor_name)));
        JsCallableCode* code = js_fn_code_ensure(fn);
        if (code) code->intrinsic_class = JS_CLASS_FUNCTION;
        function_ctor = js_get_constructor(js_name_item("Function", 8));
        if (get_type_id(function_ctor) == LMD_TYPE_FUNC) {
            js_set_prototype(ctor_fn, function_ctor);
        }
    }
    Item ctor_key = js_name_item("constructor", 11);
    js_set_key_default(proto, ctor_key, ctor_fn);
    js_mark_non_writable(proto, ctor_key);
    js_mark_non_enumerable(proto, ctor_key);
    Item tag_key = js_well_known_symbol_key(4);
    Item tag_val = js_name_item(ctor_name, strlen(ctor_name));
    js_set_key_default(proto, tag_key, tag_val);
    js_mark_non_writable(proto, tag_key);
    js_mark_non_enumerable(proto, tag_key);
    if (get_type_id(ctor_fn) == LMD_TYPE_FUNC) {
        JsFuncFlagsAccess* cfn = (JsFuncFlagsAccess*)ctor_fn.function;
        cfn->prototype = proto;
    }
    return proto;
}

static Item js_get_generator_function_prototype(bool is_async) {
    Item shared = mvp_lmd_suspended_intrinsic(is_async ? LMD_DYNAMIC_ASYNC_GENERATOR
        : LMD_DYNAMIC_GENERATOR, LMD_SUSPENDED_FUNCTION_PROTOTYPE);
    if (shared.item != ITEM_NULL) return shared;
    Item* cache = js_generator_function_proto_cache_slot(is_async);
    if (!cache) return ItemNull;
    if (cache->item != 0) return *cache;

    // Create a MAP to serve as GeneratorFunction.prototype (or AsyncGeneratorFunction.prototype)
    RootFrame roots(3);
    Rooted<Item> proto_root(roots, js_object_create(ItemNull));
    if (get_type_id(proto_root.get()) != LMD_TYPE_MAP) return ItemNull;

    const char* ctor_name = is_async ? "AsyncGeneratorFunction" : "GeneratorFunction";
    Rooted<Item> ctor_root(roots, is_async
        ? js_new_native_body_constructor(
            js_dynamic_async_generator_function_call_body,
            js_dynamic_async_generator_function_construct_body, 1)
        : js_new_native_body_constructor(js_dynamic_generator_function_call_body,
            js_dynamic_generator_function_construct_body, 1));
    if (item_is_error(ctor_root.get())) return ctor_root.get();
    proto_root.set(js_setup_dynamic_function_prototype(proto_root.get(),
        ctor_root.get(), ctor_name));
    if (item_is_error(proto_root.get())) return proto_root.get();

    // Per ES spec §27.6.3.1 / §27.3.3.1:
    // GeneratorFunction.prototype.prototype === %AsyncGeneratorPrototype% / %GeneratorPrototype%
    // This means: Object.getPrototypeOf(genFunc).prototype === depth-2
    {
        Rooted<Item> depth2_root(roots, js_get_generator_shared_proto(is_async));
        Item proto_key = js_name_item("prototype", 9);
        js_set_key_default(proto_root.get(), proto_key, depth2_root.get());
        js_mark_non_writable(proto_root.get(), proto_key);
        js_mark_non_enumerable(proto_root.get(), proto_key);
        if (get_type_id(depth2_root.get()) == LMD_TYPE_MAP) {
            Item ctor_key = js_name_item("constructor", 11);
            js_set_key_default(depth2_root.get(), ctor_key, proto_root.get());
            js_mark_non_writable(depth2_root.get(), ctor_key);
            js_mark_non_enumerable(depth2_root.get(), ctor_key);
        }
    }

    // retain the intrinsic constructor independently of the mutable prototype property.
    Item* constructor_slot = js_realm_slot(&js_runtime_state.realm_slots,
        js_suspended_constructor_slot(true, is_async));
    if (!constructor_slot) return ItemError;
    *constructor_slot = ctor_root.get();
    *cache = proto_root.get();
    return proto_root.get();
}

// AsyncFunction.prototype singleton — analog of generator-function prototype but for
// non-generator async functions. Object.getPrototypeOf(asyncFn) === this.
static Item js_get_async_function_prototype() {
    Item shared = mvp_lmd_suspended_intrinsic(LMD_DYNAMIC_ASYNC_FUNCTION, LMD_SUSPENDED_FUNCTION_PROTOTYPE);
    if (shared.item != ITEM_NULL) return shared;
    Item* cache = js_async_function_proto_cache_slot();
    if (!cache) return ItemNull;
    if (cache->item != 0) return *cache;
    RootFrame roots(2);
    Rooted<Item> proto_root(roots, js_object_create(ItemNull));
    if (get_type_id(proto_root.get()) != LMD_TYPE_MAP) return ItemNull;
    Rooted<Item> ctor_root(roots, js_new_native_body_constructor(
        js_dynamic_async_function_call_body,
        js_dynamic_async_function_construct_body, 1));
    if (item_is_error(ctor_root.get())) return ctor_root.get();
    proto_root.set(js_setup_dynamic_function_prototype(proto_root.get(),
        ctor_root.get(), "AsyncFunction"));
    if (item_is_error(proto_root.get())) return proto_root.get();
    Item* constructor_slot = js_realm_slot(&js_runtime_state.realm_slots,
        js_suspended_constructor_slot(false, true));
    if (!constructor_slot) return ItemError;
    *constructor_slot = ctor_root.get();
    *cache = proto_root.get();
    return proto_root.get();
}

Item js_suspended_function_intrinsic(bool generator, bool asynchronous, bool constructor) {
    auto kind = !generator ? LMD_DYNAMIC_ASYNC_FUNCTION
        : asynchronous ? LMD_DYNAMIC_ASYNC_GENERATOR : LMD_DYNAMIC_GENERATOR;
    Item shared = mvp_lmd_suspended_intrinsic(kind, constructor
        ? LMD_SUSPENDED_CONSTRUCTOR : LMD_SUSPENDED_FUNCTION_PROTOTYPE);
    if (shared.item != ITEM_NULL) return shared;
    Item prototype = generator ? js_get_generator_function_prototype(asynchronous)
        : js_get_async_function_prototype();
    if (!constructor || item_is_error(prototype)) return prototype;
    Item* slot = js_realm_slot(&js_runtime_state.realm_slots,
        js_suspended_constructor_slot(generator, asynchronous));
    return slot ? *slot : ItemError;
}
extern "C" Item js_get_prototype_of(Item object) {
    MvpLmdRealmScope mvp_owner_scope(mvp_lmd_property_program(object));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(object))
        return mvp_lmd_get_prototype(object);
    // Proxy [[GetPrototypeOf]] trap
    if (js_is_proxy(object)) {
        return js_proxy_trap_get_prototype_of(object);
    }
    // ES6: ToObject for primitives
    TypeId ot = get_type_id(object);
    if (ot == LMD_TYPE_STRING) {
        return js_get_intrinsic_prototype_for_class(JS_CLASS_STRING);
    }
    if (js_is_symbol(object)) {
        return js_get_intrinsic_prototype_for_class(JS_CLASS_SYMBOL);
    }
    if (ot == LMD_TYPE_INT || ot == LMD_TYPE_FLOAT) {
        return js_get_intrinsic_prototype_for_class(JS_CLASS_NUMBER);
    }
    if (ot == LMD_TYPE_BOOL) {
        return js_get_intrinsic_prototype_for_class(JS_CLASS_BOOLEAN);
    }
    if (js_global_is_bigint(object)) {
        return js_get_intrinsic_prototype_for_class(JS_CLASS_BIGINT);
    }
    JS_RETURN_IF_ERROR(js_require_object_type(object, "getPrototypeOf"));
    if (ot == LMD_TYPE_ERROR || js_is_resting_error(object)) {
        // preserve custom NewTarget prototypes stored in the error side map;
        // js_get_prototype supplies the intrinsic NativeError fallback.
        return js_get_prototype(object);
    }
    if (is_virtual_container_type_id(ot)) {
        if (ot == LMD_TYPE_VMAP && js_promise_vmap_is(object)) {
            return js_get_prototype(object);
        }
        Item host_proto = ItemNull;
        if (js_host_object_prototype(object, &host_proto)) {
            return get_type_id(host_proto) == LMD_TYPE_MAP ? host_proto : ItemNull;
        }
    }
    // v18g: Arrays → return Array.prototype (or custom if set via Object.setPrototypeOf)
    if (get_type_id(object) == LMD_TYPE_ARRAY ||
            js_is_ordinary_numeric_array(object)) {
        if (js_is_arguments_exotic_array(object)) {
            return js_get_intrinsic_prototype_for_class(JS_CLASS_OBJECT);
        }
        Item custom_proto = js_elements_get_custom_proto(object);
        if (custom_proto.item != ItemNull.item) return custom_proto;
        return js_get_intrinsic_prototype_for_class(JS_CLASS_ARRAY);
    }
    // Functions → return Function.prototype (or Error for NativeError constructors)
    if (get_type_id(object) == LMD_TYPE_FUNC) {
        // Check for custom __proto__ set via Object.setPrototypeOf
        Item custom_proto = js_func_get_custom_proto(object);
        if (custom_proto.item != ItemNull.item) {
            // The function side map uses undefined only as the internal
            // explicit-null sentinel. Exposing it made getPrototypeOf(f)
            // return undefined after Object.setPrototypeOf(f, null).
            return custom_proto.item == ITEM_JS_UNDEFINED
                ? ItemNull : custom_proto;
        }
        JsFuncFlagsAccess* intrinsic_fn = (JsFuncFlagsAccess*)object.function;
        JsClass intrinsic_class = (JsClass)js_fn_intrinsic_class(intrinsic_fn);
        bool is_native_error = intrinsic_class == JS_CLASS_TYPE_ERROR ||
            intrinsic_class == JS_CLASS_RANGE_ERROR ||
            intrinsic_class == JS_CLASS_REFERENCE_ERROR ||
            intrinsic_class == JS_CLASS_SYNTAX_ERROR ||
            intrinsic_class == JS_CLASS_URI_ERROR ||
            intrinsic_class == JS_CLASS_EVAL_ERROR ||
            intrinsic_class == JS_CLASS_AGGREGATE_ERROR;
        if (is_native_error) {
            return js_get_constructor(js_name_item("Error", 5));
        }
        if (intrinsic_class == JS_CLASS_TYPED_ARRAY) {
            Item typed_array_base = js_get_typed_array_base();
            if (typed_array_base.item != object.item) return typed_array_base;
            // Concrete constructors inherit from %TypedArray%, but the base
            // intrinsic itself inherits from Function.prototype. Returning
            // %TypedArray% for both created a self-cycle once ordinary
            // callable property lookup began walking the real chain
            // (D7.2.2).
            return js_get_intrinsic_prototype_for_class(JS_CLASS_FUNCTION);
        }
        // v90: Generator functions → return GeneratorFunction.prototype
        {
            JsFuncFlagsAccess* fn = (JsFuncFlagsAccess*)object.function;
            if (fn->flags & JS_FUNC_FLAG_GENERATOR_EARLY) {
                // Check if it's an async generator (ASYNC_GEN flag = 64)
                bool is_async_gen = (fn->flags & 64) != 0;
                return js_get_generator_function_prototype(is_async_gen);
            }
            // Async (non-generator) functions → AsyncFunction.prototype (flag 128)
            if (fn->flags & 128) {
                return js_get_async_function_prototype();
            }
        }
        return js_get_intrinsic_prototype_for_class(JS_CLASS_FUNCTION);
    }
    if (get_type_id(object) != LMD_TYPE_MAP) return ItemNull;

    if (js_is_fixed_layout_iterator(object)) {
        return js_iterator_prototype_for_object(object);
    }

    // TypedArray instances → check custom __proto__ first, then %TypedArray%.prototype
    if (js_object_has_class(object, JS_CLASS_TYPED_ARRAY)) {
        Item custom = js_get_prototype(object);
        if (custom.item != ItemNull.item && custom.item != ITEM_JS_UNDEFINED) return custom;
        return js_get_typed_array_base_proto();
    }

    // v18l: Check __proto__ first — Object.create sets this explicitly
    {
        Item raw_proto = js_get_prototype(object);
        // Object.create(null) stores undefined as sentinel for null prototype
        if (raw_proto.item == ITEM_JS_UNDEFINED) return ItemNull;
        if (raw_proto.item != ItemNull.item) return raw_proto;
    }

    // No __proto__ found — return Object.prototype for plain objects
    Item obj_proto = js_get_intrinsic_prototype_for_class(JS_CLASS_OBJECT);
    // if object IS Object.prototype itself, return null (end of chain)
    if (get_type_id(obj_proto) == LMD_TYPE_MAP) {
        if (obj_proto.map == object.map) return ItemNull;
        return obj_proto;
    }
    return ItemNull;
}

// =============================================================================
// Reflect.construct(target, argumentsList[, newTarget])
// Equivalent to: new target(...argumentsList)
// =============================================================================

// js_array_push already declared above as extern "C" Item js_array_push(Item, Item)

// Check if a function value is a constructor (has [[Construct]] internal method).
// Arrow functions, generators, and built-in prototype methods are NOT constructors.

using JsFunctionLayout = JsFunction;
JS_FORWARD_STATIC_RETURN(bool, js_func_is_constructor, (Item func_item), js_has_construct_capability, (func_item))

extern "C" Item js_reflect_construct(Item target, Item args_array, Item new_target) {
    if (!js_func_is_constructor(target)) {
        return js_throw_type_error("target is not a constructor");
    }
    if (!js_func_is_constructor(new_target)) {
        return js_throw_type_error("newTarget is not a constructor");
    }
    // D7.2.2: Reflect.construct is only an operand producer. Proxy, bound,
    // class-map, intrinsic validation, prototype selection, and new.target
    // substitution all belong to the target's stored construct capability.
    return js_construct_array_like(target, args_array, new_target);
}
// Forward declaration; defined later in this file.
static int64_t js_parse_array_index(const char* s, int len);

// Comparator used by qsort in js_reflect_own_keys to order integer indices ASC.
static int js_idx_pair_cmp(const void* a, const void* b) {
    int64_t ia = ((const int64_t*)a)[0];
    int64_t ib = ((const int64_t*)b)[0];
    if (ia < ib) return -1;
    if (ia > ib) return 1;
    return 0;
}

static Item js_error_own_property_names(Item object, bool include_symbols) {
    RootFrame roots(6);
    Rooted<Item> object_root(roots, object);
    Rooted<Item> result_root(roots, js_array_new(0));
    Rooted<Item> properties_root(roots, ItemNull);
    Rooted<Item> names_root(roots, ItemNull);
    Rooted<Item> symbols_root(roots, ItemNull);
    const char* names[] = {"message", "stack", "cause", "name"};
    const int lengths[] = {7, 5, 5, 4};
    properties_root.set(js_error_properties_map(object_root.get(), false));
    for (int i = 0; i < 4; i++) {
        // redefined standard fields are enumerated once by the property Map.
        if (get_type_id(properties_root.get()) == LMD_TYPE_MAP &&
                js_ordinary_has_own(properties_root.get(), names[i], lengths[i])) continue;
        Item value = ItemNull;
        if (js_error_own_property(object_root.get(), names[i], lengths[i], &value)) {
            js_array_push(result_root.get(), js_name_item(
                names[i], lengths[i]));
        }
    }
    if (get_type_id(properties_root.get()) == LMD_TYPE_MAP) {
        names_root.set(js_object_get_own_property_names(properties_root.get()));
        for (int64_t i = 0; i < js_array_length(names_root.get()); i++) {
            js_array_push(result_root.get(), js_elements_get_int(names_root.get(), i));
        }
        if (include_symbols) {
            symbols_root.set(js_object_get_own_property_symbols(properties_root.get()));
            for (int64_t i = 0; i < js_array_length(symbols_root.get()); i++) {
                js_array_push(result_root.get(), js_elements_get_int(symbols_root.get(), i));
            }
        }
    }
    return result_root.get();
}

// Reflect.ownKeys(obj) — returns array of all own property keys (strings + symbols)
extern "C" Item js_reflect_own_keys(Item obj) {
    JS_ROOTS(roots,
        object_root, obj,
        names_root, ItemNull,
        symbols_root, ItemNull,
        result_root, ItemNull);
    TypeId type = get_type_id(obj);
    MvpLmdRealmScope mvp_owner_scope(mvp_lmd_property_program(obj));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(obj)) {
        // native consumers retain the owning engine's Symbol identities and private-key filtering.
        if (type == LMD_TYPE_FUNC && !mvp_lmd_foreign_candidate(obj))
            JS_RETURN_IF_ERROR(mvp_lmd_function_prepare(object_root.get()));
        return mvp_lmd_own_keys(object_root.get());
    }
    // ES §28.1.13 Reflect.ownKeys: target must be an Object.
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "ownKeys"));
    if (js_is_resting_error(obj)) {
        return js_error_own_property_names(obj, true);
    }
    // Proxy [[OwnKeys]] trap is owned by the same adapter as host and typed
    // array key enumeration.
    if (js_is_proxy(obj)) {
        Item proxy_result = ItemNull;
        if (js_dispatch_property_op(JS_EXOTIC_OWN_KEYS, obj, 0, ItemNull,
                obj, ItemNull, ItemNull, false, &proxy_result)) return proxy_result;
    }
    // get string keys via getOwnPropertyNames
    Item names = js_object_get_own_property_names(object_root.get());
    names_root.set(names);
    JS_RETURN_IF_ERROR(names_root.get());
    // get symbol keys via getOwnPropertySymbols
    Item symbols = js_object_get_own_property_symbols(object_root.get());
    symbols_root.set(symbols);
    JS_RETURN_IF_ERROR(symbols_root.get());
    // source indices survive collection while sorting; raw key Items do not.
    // Reorder per ES §10.1.11.1 OrdinaryOwnPropertyKeys:
    //   1) integer indices in ascending numeric order
    //   2) other string keys in insertion order
    //   3) symbols in insertion order
    Item result = js_array_new(0);
    result_root.set(result);
    if (get_type_id(names_root.get()) == LMD_TYPE_ARRAY) {
        int n = (int)js_array_length(names_root.get());
        int64_t* idx_pairs = n > 0 ? (int64_t*)mem_alloc(sizeof(int64_t) * 2 * n, MEM_CAT_JS_RUNTIME) : NULL;
        if (n > 0 && !idx_pairs) return ItemError;
        int idx_count = 0;
        for (int i = 0; i < n; i++) {
            Item k = js_elements_get_int(names_root.get(), i);
            if (get_type_id(k) == LMD_TYPE_STRING) {
                String* ks = it2s(k);
                int64_t parsed = js_parse_array_index(ks->chars, (int)ks->len);
                if (parsed >= 0) {
                    idx_pairs[idx_count * 2 + 0] = parsed;
                    idx_pairs[idx_count * 2 + 1] = i;
                    idx_count++;
                }
            }
        }
        if (idx_count > 1) qsort(idx_pairs, idx_count, sizeof(int64_t) * 2, js_idx_pair_cmp);
        for (int i = 0; i < idx_count; i++) {
            Item k = js_elements_get_int(names_root.get(), idx_pairs[i * 2 + 1]);
            js_array_push(result_root.get(), k);
        }
        // Then string keys (skipping integer indices) in insertion order.
        for (int i = 0; i < n; i++) {
            Item k = js_elements_get_int(names_root.get(), i);
            if (get_type_id(k) == LMD_TYPE_STRING) {
                String* ks = it2s(k);
                if (js_parse_array_index(ks->chars, (int)ks->len) >= 0) continue;
            }
            js_array_push(result_root.get(), k);
        }
        if (idx_pairs) mem_free(idx_pairs);
    }
    // Symbols last, in insertion order.
    if (get_type_id(symbols_root.get()) == LMD_TYPE_ARRAY) {
        int sym_len = (int)js_array_length(symbols_root.get());
        for (int i = 0; i < sym_len; i++) {
            Item sym = js_elements_get_int(symbols_root.get(), i);
            js_array_push(result_root.get(), sym);
        }
    }
    return result_root.get();
}

static Item js_make_reflect_set_value_desc(Item value, bool include_create_attrs) {
    JS_ROOTS(roots, value_root, value, desc_root, js_new_object());
    // Descriptor assembly allocates several shape transitions; keep both the
    // descriptor and its caller-provided value live through the whole build.
    // Descriptor construction is DefineOwn storage, not another ordinary Set:
    // routing these fields through completion would recursively create a
    // receiver descriptor for the descriptor object itself.
    js_define_own_key_storage(desc_root.get(), js_name_item("value", 5), value_root.get());
    if (include_create_attrs) {
        js_define_own_key_storage(desc_root.get(),
            js_name_item("writable", 8), (Item){.item = b2it(true)});
        js_define_own_key_storage(desc_root.get(),
            js_name_item("enumerable", 10), (Item){.item = b2it(true)});
        js_define_own_key_storage(desc_root.get(),
            js_name_item("configurable", 12), (Item){.item = b2it(true)});
    }
    return desc_root.get();
}

static bool js_virtual_define_uses_exotic_storage(Item receiver) {
    TypeId type = get_type_id(receiver);
    // Preserve VMap's established behavior (including Promise carriers).
    // VArray/Velmt use this route only when Jube metadata owns their writes.
    return type == LMD_TYPE_VMAP ||
        ((type == LMD_TYPE_VARRAY || type == LMD_TYPE_VELMT) &&
            js_host_object_type(receiver));
}

static Item js_reflect_set_define_receiver(Item receiver, Item key, Item value, bool include_create_attrs) {
    RootFrame roots(4);
    Rooted<Item> receiver_root(roots, receiver);
    Rooted<Item> key_root(roots, key);
    Rooted<Item> value_root(roots, value);
    const JsClassMeta* receiver_meta = js_object_meta(receiver_root.get());
    if (js_virtual_define_uses_exotic_storage(receiver_root.get()) &&
            (!receiver_meta || !receiver_meta->ops || !receiver_meta->ops->define_own)) {
        // carriers with DefineOwn callbacks must reach them; raw storage drops
        // Promise expando writes just as it bypasses declared host descriptors.
        Item stored = js_define_own_key_storage(receiver_root.get(),
            key_root.get(), value_root.get());
        return item_is_error(stored) ? stored : (Item){.item = b2it(true)};
    }
    Rooted<Item> desc_root(
        roots, js_make_reflect_set_value_desc(value_root.get(), include_create_attrs));
    return js_reflect_define_property(
        receiver_root.get(), key_root.get(), desc_root.get());
}

// Reflect.set(target, key, value [, receiver]) — returns boolean.
// ES §28.1.14 → §10.1.9.1 OrdinarySet → §10.1.9.2 OrdinarySetWithOwnDescriptor.
static bool js_reflect_receiver_accepts_data(Item receiver_descriptor,
        Item set_key, Item get_key, Item writable_key) {
    if (get_type_id(receiver_descriptor) != LMD_TYPE_MAP) return true;
    bool has_set = false, has_get = false;
    js_map_shape_lookup_ext(receiver_descriptor.map,
        it2s(set_key)->chars, (int)it2s(set_key)->len, &has_set);
    js_map_shape_lookup_ext(receiver_descriptor.map,
        it2s(get_key)->chars, (int)it2s(get_key)->len, &has_get);
    if (has_set || has_get) return false;
    bool has_writable = false;
    Item writable = js_map_shape_lookup_ext(receiver_descriptor.map,
        it2s(writable_key)->chars, (int)it2s(writable_key)->len, &has_writable);
    return !has_writable || it2b(js_to_boolean(writable));
}

// preventExtensions/seal/freeze are recorded as ordinary own marker properties,
// so IsExtensible is the same three probes on every receiver kind. One table
// keeps the spellings together — including the 17 that every writer and reader
// in this file uses for `__non_extensible__` — instead of a fifth copy that can
// drift, and answers from shape storage without interning the names per call
// (9.4% of an object-literal allocation before this).
static const struct { const char* name; int len; } kJsExtensibilityMarkers[3] = {
    {"__non_extensible__", 17}, {"__sealed__", 10}, {"__frozen__", 10},
};

static bool js_map_is_extensible_storage(Map* m) {
    if (!m) return true;
    for (int i = 0; i < 3; i++) {
        bool found = false;
        Item marker = js_map_shape_lookup_ext(m, kJsExtensibilityMarkers[i].name,
            kJsExtensibilityMarkers[i].len, &found);
        if (found && js_is_truthy(marker)) return false;
    }
    return true;
}

// T10-3/D-B: OrdinarySet that creates a new own data property on an ordinary
// extensible object. The general algorithm below proves the same facts by
// materializing a descriptor object per prototype link and then re-parsing one
// in Reflect.defineProperty; that cost lands on every constructor store and
// every object-literal-shaped add (~7us per `new P(x,y)` in Result38, against
// 200ns in QuickJS). This kernel proves them from shape storage alone and then
// performs the single slot write. Anything it cannot prove cheaply returns
// false, leaving the unchanged algorithm as the semantics.
// Input-owned shape entries carry NAME_ID_NONE, so absence is only proved once
// the byte-confirmed seam has also missed (same two probes as
// js_named_fast_lookup).
static ShapeEntry* js_ordinary_shape_entry_for(TypeMap* tm, NameId name_id,
        uint32_t name_hash, const char* name, int name_len) {
    if (!tm || !typemap_ptr_is_plausible(tm) || !tm->shape) return NULL;
    ShapeEntry* entry = typemap_hash_lookup_by_name_id(tm, name_id, name_hash);
    return entry ? entry : typemap_hash_lookup_idless(tm, name, name_len);
}

static void js_ordinary_add_trace_reserved_constructor_store(
        bool reserved_constructor_slot, bool taken) {
    if (!reserved_constructor_slot) return;
    js_opt_trace_record(JS_OPT_RESERVED_CONSTRUCTOR_STORE,
        JS_OPT_REASON_NAMED_FAST_RESERVED,
        taken ? JS_OPT_OUTCOME_TAKEN : JS_OPT_OUTCOME_FALLBACK);
}

static bool js_ordinary_add_prototype_chain_is_clear(Item target, NameId name_id,
        uint32_t name_hash, const char* name, int name_len) {
    Item cur = js_get_prototype_of(target);
    for (int depth = 0; depth < 64; depth++) {
        TypeId t = get_type_id(cur);
        if (t == LMD_TYPE_NULL || t == LMD_TYPE_UNDEFINED) return true;
        // Only ordinary shape-backed maps can be cleared this cheaply: an
        // exotic or branded prototype may synthesize a governing descriptor
        // (String indices, RegExp flags, Proxy traps) that shape storage does
        // not hold.
        if (t != LMD_TYPE_MAP || !cur.map) return false;
        uint8_t kind = cur.map->map_kind;
        if (kind != MAP_KIND_PLAIN && kind != MAP_KIND_DESC) return false;
        if (!js_object_uses_ordinary_shape(cur)) return false;
        TypeMap* tm = (TypeMap*)cur.map->type;
        if (!tm || !typemap_ptr_is_plausible(tm)) return false;
        if (js_ordinary_shape_entry_for(tm, name_id, name_hash, name, name_len)) {
            // An inherited entry governs this Set (accessor, non-writable, or
            // a plain shadowed data property); let the full algorithm decide.
            return false;
        }
        cur = js_get_prototype_of(cur);
    }
    return false;
}

bool js_ordinary_reserved_constructor_slot_can_initialize(Item target, Item key,
        ShapeEntry* entry) {
    if (get_type_id(target) != LMD_TYPE_MAP || !target.map || !entry ||
            target.map->map_kind != MAP_KIND_PLAIN ||
            !js_object_uses_ordinary_shape(target) ||
            entry->byte_offset < 0 || entry->flags != 0 || entry->accessor ||
            !map_ctor_offset_is_reserved(target.map, entry->byte_offset) ||
            get_type_id(key) != LMD_TYPE_STRING) {
        return false;
    }
    NameRef key_ref = it2s(key);
    if (!key_ref || property_key_kind(key_ref) != NAME_KEY_STRING ||
            property_key_id(key_ref) == NAME_ID_NONE ||
            !shape_field_name_equals(entry, key_ref->chars, key_ref->len)) {
        return false;
    }
    if (key_ref->len == 9 && memcmp(key_ref->chars, "__proto__", 9) == 0) {
        return false;
    }
    if (!js_map_is_extensible_storage(target.map)) return false;
    return js_ordinary_add_prototype_chain_is_clear(target,
        property_key_id(key_ref), property_key_hash(key_ref), key_ref->chars,
        (int)key_ref->len);
}

bool js_ordinary_add_own_data_property(Item target, Item key, Item value) {
    if (get_type_id(target) != LMD_TYPE_MAP || !target.map) return false;
    // Ordinary objects that already contain an accessor can still add a
    // different, absent key without allocating descriptor objects.
    uint8_t kind = target.map->map_kind;
    if (kind != MAP_KIND_PLAIN && kind != MAP_KIND_DESC) return false;
    if (get_type_id(key) != LMD_TYPE_STRING) return false;
    NameRef key_ref = it2s(key);
    if (!key_ref || property_key_kind(key_ref) != NAME_KEY_STRING) return false;
    NameId name_id = property_key_id(key_ref);
    if (name_id == NAME_ID_NONE) return false;
    // `__proto__` is an accessor on Object.prototype, not an own data slot.
    if (key_ref->len == 9 && memcmp(key_ref->chars, "__proto__", 9) == 0) {
        return false;
    }
    if (!js_object_uses_ordinary_shape(target)) return false;
    uint32_t name_hash = property_key_hash(key_ref);
    const char* name = key_ref->chars;
    int name_len = (int)key_ref->len;
    ShapeEntry* entry = js_ordinary_shape_entry_for((TypeMap*)target.map->type,
        name_id, name_hash, name, name_len);
    // Existing entries in descriptor storage still use the descriptor path.
    if (entry && kind == MAP_KIND_DESC) return false;
    bool reserved_constructor_slot = entry && entry->byte_offset >= 0 &&
        map_ctor_offset_is_reserved(target.map, entry->byte_offset);
    if (entry && !reserved_constructor_slot && entry->byte_offset >= 0 &&
            entry->flags == 0 && !entry->accessor) {
        TypeMap* shape = (TypeMap*)target.map->type;
        TypeId value_type = get_type_id(value);
        // an existing default data slot needs no descriptor/storage redispatch.
        // keep global binding synchronization and storage transitions on their owners.
        if (!target.map->is_static && !shape->nominal && !item_is_list(value) &&
                entry->type == type_info[value_type].type &&
                shape_entry_storage_fits_data(entry, target.map->data_cap) &&
                !js_is_global_this_object_value(target) &&
                js_map_is_extensible_storage(target.map) &&
                js_shape_write_same_size_slot(shape, entry, target.map->data, value)) {
            js_intrinsic_note_property_mutation(target, key);
            js_note_event_handler_property_set(target, key, value);
            js_opt_trace_record(JS_OPT_NAMED_FAST_HIT, JS_OPT_REASON_NONE,
                JS_OPT_OUTCOME_TAKEN);
            js_opt_trace_record(JS_OPT_ORDINARY_DATA_STORE, JS_OPT_REASON_NONE,
                JS_OPT_OUTCOME_TAKEN);
            return true;
        }
        // A default own data property wins before the prototype chain. Reuse
        // the storage writer because it owns TypeMap transitions for a value
        // whose type no longer fits the named same-slot fast path.
        Item stored = js_define_own_key_storage(target, key, value);
        bool stored_ok = !item_is_error(stored);
        js_opt_trace_record(JS_OPT_ORDINARY_DATA_STORE, JS_OPT_REASON_NONE,
            stored_ok ? JS_OPT_OUTCOME_TAKEN : JS_OPT_OUTCOME_FALLBACK);
        return stored_ok;
    }
    if (entry && (!reserved_constructor_slot || entry->flags != 0 ||
            entry->accessor)) {
        // A live own slot has its own writability and stored-type rules, which
        // the named fast path already tried. A reserved constructor slot is
        // different: it is shape storage for a future source write, not yet an
        // observable own property.
        js_ordinary_add_trace_reserved_constructor_store(
            reserved_constructor_slot, false);
        return false;
    }
    if (reserved_constructor_slot &&
            !js_ordinary_reserved_constructor_slot_can_initialize(target, key,
                entry)) {
        js_ordinary_add_trace_reserved_constructor_store(
            reserved_constructor_slot, false);
        return false;
    }
    if (!reserved_constructor_slot && !js_map_is_extensible_storage(target.map)) {
        return false;
    }
    if (!reserved_constructor_slot &&
            !js_ordinary_add_prototype_chain_is_clear(target, name_id, name_hash,
                name, name_len)) {
        return false;
    }
    Item stored = js_define_own_key_storage(target, key, value);
    bool stored_ok = !item_is_error(stored);
    js_ordinary_add_trace_reserved_constructor_store(reserved_constructor_slot,
        stored_ok);
    return stored_ok;
}

extern "C" Item js_set_completion_with_key(Item target, Item key, Item value,
                                             Item receiver) {
    JS_ROOTS(roots,
        target_root, target,
        key_root, key,
        value_root, value,
        receiver_root, receiver,
        descriptor_root, ItemNull,
        current_root, ItemNull,
        receiver_descriptor_root, ItemNull);
    MvpLmdRealmScope mvp_owner_scope(mvp_lmd_property_program(target_root.get()));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(target_root.get())) {
        // native Set must not append fields to the MVP family's immutable shape.
        if (receiver_root.get().item == ITEM_NULL) receiver_root.set(target_root.get());
        key_root.set(mvp_lmd_property_key(key_root.get()));
        return item_is_error(key_root.get()) ? key_root.get() :
            mvp_lmd_set_completion(target_root.get(), key_root.get(), value_root.get(), receiver_root.get());
    }
    TypeId target_type = get_type_id(target_root.get());
    bool primitive_target = target_type == LMD_TYPE_BOOL ||
        target_type == LMD_TYPE_NUM_SIZED || target_type == LMD_TYPE_INT ||
        target_type == LMD_TYPE_INT64 || target_type == LMD_TYPE_UINT64 ||
        target_type == LMD_TYPE_FLOAT ||
        target_type == LMD_TYPE_DECIMAL || target_type == LMD_TYPE_SYMBOL ||
        target_type == LMD_TYPE_STRING;
    if (primitive_target) {
        // Ordinary Set boxes primitive bases so prototype accessors and Proxy
        // traps still observe the write; strictness is applied by the caller
        // after this boolean completion (S#7.4).
        return js_set_primitive_completion(target_root.get(), key_root.get(),
            value_root.get());
    }
    if ((target_type == LMD_TYPE_ERROR || js_is_resting_error(target_root.get())) &&
        receiver_root.get().item == target_root.get().item) {
        // Error values use a tagged carrier plus a traced property side-map;
        // they are ECMAScript Objects even though they are not ordinary Maps.
        // Handle their own Set before the generic object-type guard (S#7.3.2).
        JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key_root.get()));
        key_root.set(key);
        Item stored = js_set_error_property_completion(target_root.get(),
            key_root.get(), value_root.get());
        return item_is_error(stored) ? stored : (Item){.item = b2it(true)};
    }
    JS_RETURN_IF_ERROR(js_require_object_type(target_root.get(), "set"));
    // 3-arg call sites (old transpiler path) pass ItemNull; treat as receiver = target.
    if (receiver.item == ItemNull.item) {
        receiver = target;
        receiver_root.set(receiver);
    }
    if (receiver.item == target.item && get_type_id(target_root.get()) == LMD_TYPE_FUNC &&
        get_type_id(key_root.get()) == LMD_TYPE_STRING) {
        String* function_key = it2s(key_root.get());
        if (function_key && function_key->len == 9 &&
            memcmp(function_key->chars, "prototype", 9) == 0) {
            Item function_result = js_set_function_prototype_completion(
                target_root.get(), value_root.get());
            return item_is_error(function_result) ? function_result :
                (Item){.item = b2it(true)};
        }
    }

    // Proxy/TypedArray fast paths BEFORE ToPropertyKey: integer index dispatch
    // in js_set_key_default requires the original int key, not stringified.
    if (js_is_proxy(target)) {
        // Private references are not ordinary Proxy properties: field
        // definition and PrivateSet must reach the Proxy's private-slot
        // carrier without invoking a public set trap (D7.2.2).
        if (get_type_id(key) == LMD_TYPE_STRING &&
                property_key_requires_identity(it2s(key)) &&
                property_key_kind(it2s(key)) == NAME_KEY_PRIVATE) {
            return js_set_private_proxy_property(target_root.get(),
                key_root.get(), value_root.get());
        }
        return js_proxy_trap_set_with_receiver(target_root.get(), key_root.get(),
            value_root.get(), receiver_root.get());
    }
    if (get_type_id(target) == LMD_TYPE_MAP &&
        js_object_has_class(target, JS_CLASS_TYPED_ARRAY)) {
        double numeric_index = 0;
        bool is_negative_zero = false;
        if (js_ta_key_canonical_numeric(key, &numeric_index, &is_negative_zero)) {
            if (receiver.item == target.item) {
                // Integer-indexed Set must write the backing bytes; generic
                // DefineOwn storage only publishes a map slot, which made
                // shared-buffer Atomics observe the old zero after the MIR
                // specialization was removed (S#7.3.32).
                JS_ASSIGN_OR_RETURN(set_result, js_typed_array_set_numeric(target,
                    numeric_index, is_negative_zero, value));
                return (Item){.item = b2it(true)};
            }
            bool target_valid_index = js_ta_numeric_index_valid(target, numeric_index, is_negative_zero, NULL);
            // An altered receiver returns before value coercion when the
            // target index is invalid; only the same-receiver path performs
            // TypedArraySetElement (S#7.3.32).
            if (!target_valid_index) return (Item){.item = b2it(true)};
            TypeId rt = get_type_id(receiver);
            if (!js_is_object_value(receiver)) return (Item){.item = b2it(false)};
            if (rt == LMD_TYPE_MAP && js_object_has_class(receiver, JS_CLASS_TYPED_ARRAY)) {
                bool receiver_valid_index = js_ta_numeric_index_valid(receiver, numeric_index, is_negative_zero, NULL);
                if (!receiver_valid_index) return (Item){.item = b2it(false)};
                JS_ASSIGN_OR_RETURN(set_result, js_typed_array_set_numeric(receiver,
                    numeric_index, is_negative_zero, value));
                return (Item){.item = b2it(true)};
            }
            Item recv_own = js_object_get_own_property_descriptor(receiver, key);
            receiver_descriptor_root.set(recv_own);
            if (get_type_id(recv_own) == LMD_TYPE_MAP) {
                Item set_key = js_name_item("set", 3);
                Item get_key = js_name_item("get", 3);
                Item writable_key = js_name_item("writable", 8);
                bool has_set = false, has_get = false, has_writable = false;
                js_map_shape_lookup_ext(recv_own.map, it2s(set_key)->chars, (int)it2s(set_key)->len, &has_set);
                js_map_shape_lookup_ext(recv_own.map, it2s(get_key)->chars, (int)it2s(get_key)->len, &has_get);
                if (has_set || has_get) return (Item){.item = b2it(false)};
                Item writable = js_map_shape_lookup_ext(recv_own.map,
                    it2s(writable_key)->chars, (int)it2s(writable_key)->len, &has_writable);
                if (has_writable && !js_is_truthy(writable)) return (Item){.item = b2it(false)};
            } else if (!js_is_truthy(js_object_is_extensible(receiver))) {
                return (Item){.item = b2it(false)};
            }
            JS_ASSIGN_OR_RETURN(def, js_reflect_set_define_receiver(receiver, key, value,
                get_type_id(recv_own) != LMD_TYPE_MAP));
            return def;
        }
    }
    key = js_to_property_key(key_root.get());
    key_root.set(key);
    if (item_is_error(key)) return key;
    // ToPropertyKey and the descriptor probes may compact the heap; the raw
    // local key is only a snapshot, so all later property calls must consume
    // the relocated root value (D6.4.3).
    target = target_root.get();
    key = key_root.get();
    value = value_root.get();
    receiver = receiver_root.get();
    Item dataset_result = ItemNull;
    if (receiver.item == target.item &&
            js_dataset_property_via_api(target_root.get(), key_root.get(),
                value_root.get(), true, &dataset_result)) {
        // dataset writes cross the same owner-backed path as ordinary assignment.
        return item_is_error(dataset_result) ? dataset_result : (Item){.item = b2it(true)};
    }
    if ((get_type_id(target_root.get()) == LMD_TYPE_ERROR ||
         js_is_resting_error(target_root.get())) &&
        receiver_root.get().item == target_root.get().item) {
        Item stored = js_set_error_property_completion(target_root.get(),
            key_root.get(), value_root.get());
        return item_is_error(stored) ? stored : (Item){.item = b2it(true)};
    }
    if (receiver.item == target.item && js_is_js_array(target) &&
        !js_is_arguments_exotic_array(target) &&
        get_type_id(key) == LMD_TYPE_STRING) {
        String* set_key = it2s(key);
        if (set_key && set_key->len == 6 && strncmp(set_key->chars, "length", 6) == 0) {
            // Reflect.set uses ArraySetLength too; raw extraction would turn an
            // object with Symbol.toPrimitive into NaN and raise a false RangeError.
            JS_ASSIGN_OR_RETURN(value_num, js_to_number(value));
            JS_ASSIGN_OR_RETURN(second_value_num, js_to_number(value));
            double u32_num = js_get_number(value_num);
            uint32_t u32_len = 0;
            if (isfinite(u32_num)) {
                double u32_mod = fmod(u32_num, 4294967296.0);
                if (u32_mod < 0.0) u32_mod += 4294967296.0;
                u32_len = (uint32_t)u32_mod;
            }
            double number_len = js_get_number(second_value_num);
            if ((double)u32_len != number_len) {
            return js_throw_range_error("Invalid array length");
            }
            bool nw_len = !js_props_obj_query_writable(target, "length", 6);
            if (nw_len && target.array && (uint32_t)target.array->length != u32_len) {
                return (Item){.item = b2it(false)};
            }
            JS_ASSIGN_OR_RETURN(set_result, js_define_own_key_storage(target, key, (Item){.item = i2it((int64_t)u32_len)}));
            return (Item){.item = b2it(true)};
        }
    }
    if (js_virtual_define_uses_exotic_storage(target_root.get()) &&
            receiver.item == target.item) {
        Item exotic_result = ItemNull;
        // Virtual carriers have no ordinary Map descriptor to drive the
        // receiver fast path. Dispatch their metadata-owned Set operation before the
        // descriptor walk, otherwise Promise expando writes (including an
        // overridden `then`) are diverted into a discarded DefineOwn shell.
        if (js_dispatch_property_op(JS_EXOTIC_SET, target_root.get(), 0,
                key_root.get(), receiver_root.get(), ItemNull, value_root.get(),
                false, &exotic_result)) {
            return exotic_result;
        }
    }
    // If receiver != target, fall back to OrdinarySetWithOwnDescriptor below.
    // If receiver == target and target is plain Array/Map without indexed
    // accessor traps, the legacy fast path is correct and preserves prior
    // behavior (avoids subtle regressions in shape-keyed array writes).
    bool target_is_typed_array = get_type_id(target) == LMD_TYPE_MAP &&
        js_object_has_class(target, JS_CLASS_TYPED_ARRAY);
    if (receiver.item == target.item && !target_is_typed_array) {
        // T10-3: the ordinary "create a new own data property" case, decided
        // from shape storage before any descriptor object is built.
        if (js_ordinary_add_own_data_property(target_root.get(), key_root.get(),
                value_root.get())) {
            return (Item){.item = b2it(true)};
        }
        bool can_fast_set = true;
        // Shape-flag shortcut. js_object_get_own_property_descriptor allocates a
        // whole descriptor Map (js_new_object plus four interned-key writes)
        // that this branch immediately probes with three string lookups and
        // throws away — purely to recover three booleans the ShapeEntry already
        // holds. That cost lands on every Set that misses the named fast path
        // (new property, any non-default attribute, stored-type change, or any
        // computed key): measured 42ns -> 1570ns per set, a 37x cliff.
        //
        // The POD kernel answers only for plain shape storage, and it returns
        // false both for "no such property" and for "cannot describe this"
        // (array dense slots, unmaterialized FUNC prototype, string-exotic
        // indices). Only a definite `true` is therefore usable; everything else
        // falls through to the object path below, unchanged. Classes whose
        // object-form descriptor overrides shape storage are excluded outright:
        // String wrappers synthesize length/indices from __primitiveValue__,
        // RegExp suppresses virtual flag properties, Error overrides `stack`'s
        // enumerability, and `__proto__` is not an own property at all.
        bool pod_answered = false;
        if (get_type_id(target) == LMD_TYPE_MAP &&
                get_type_id(key_root.get()) == LMD_TYPE_STRING) {
            JsClass tcls = js_class_id(target_root.get());
            String* ks = it2s(key_root.get());
            bool guarded_class = tcls == JS_CLASS_STRING || tcls == JS_CLASS_ERROR ||
                tcls == JS_CLASS_REGEXP;
            bool guarded_key = ks->len == 9 && memcmp(ks->chars, "__proto__", 9) == 0;
            if (!guarded_class && !guarded_key) {
                JsPropertyDescriptor pd;
                if (js_get_own_property_descriptor(target_root.get(), ks->chars,
                        (int)ks->len, &pd)) {
                    pod_answered = true;
                    if (js_pd_is_accessor(&pd)) {
                        if ((pd.flags & JS_PD_HAS_SET) && js_is_callable(pd.setter)) {
                            // Root the setter: the call can allocate, and the
                            // shape entry it came from is only reachable via target.
                            descriptor_root.set(pd.setter);
                            Item set_args[1] = { value };
                            JS_ASSIGN_OR_RETURN(pod_setter_result,
                                js_call_function(descriptor_root.get(), receiver, set_args, 1));
                            return (Item){.item = b2it(true)};
                        }
                        can_fast_set = false;   // accessor with no callable setter
                    } else if ((pd.flags & JS_PD_HAS_WRITABLE) &&
                               !(pd.flags & JS_PD_WRITABLE)) {
                        can_fast_set = false;   // non-writable data property
                    }
                    if (can_fast_set) {
                        JS_ASSIGN_OR_RETURN(pod_set_result,
                            js_define_own_key_storage(target, key, value));
                        return (Item){.item = b2it(true)};
                    }
                    // Not fast-settable: fall through to the prototype walk,
                    // exactly as the object path does when can_fast_set is false.
                }
            }
        }
        if (!pod_answered) {
        Item fast_desc = js_object_get_own_property_descriptor(
            target_root.get(), key_root.get());
        descriptor_root.set(fast_desc);
        if (item_is_error(fast_desc)) return fast_desc;
        if (get_type_id(fast_desc) == LMD_TYPE_MAP) {
            bool has_set = false, has_get = false, has_writable = false;
            Item set_probe = js_map_shape_lookup_ext(fast_desc.map, "set", 3, &has_set);
            js_map_shape_lookup_ext(fast_desc.map, "get", 3, &has_get);
            Item writable_probe = js_map_shape_lookup_ext(fast_desc.map, "writable", 8, &has_writable);
            if (has_set || has_get) {
                if (has_set && js_is_callable(set_probe)) {
                    // An accessor descriptor is never a storage fast path;
                    // bypassing its setter turns the JsAccessorPair payload
                    // into a data value and corrupts the next property read.
                    Item set_args[1] = { value };
                    JS_ASSIGN_OR_RETURN(setter_result,
                        js_call_function(set_probe, receiver, set_args, 1));
                    return (Item){.item = b2it(true)};
                }
                can_fast_set = false;
            } else if (has_writable && !it2b(js_to_boolean(writable_probe))) {
                can_fast_set = false;
            }
        } else if (!js_is_truthy(js_object_is_extensible(target))) {
            can_fast_set = false;
        }
        if (can_fast_set && get_type_id(fast_desc) == LMD_TYPE_MAP) {
            JS_ASSIGN_OR_RETURN(set_result, js_define_own_key_storage(target, key, value));
            return (Item){.item = b2it(true)};
        }
        // An absent own descriptor is not a storage fast path: an inherited
        // setter or non-writable data property still governs OrdinarySet.
        // Let the prototype walk below decide before creating a receiver slot.
        }
    }

    // Walk prototype chain to find the descriptor that governs this Set.
    Item ownDesc = ItemNull;
    Item cur = target_root.get();
    current_root.set(cur);
    int depth = 0;
    while (cur.item != ItemNull.item && depth < 100) {
        cur = current_root.get();
        if (js_is_proxy(cur)) {
            return js_proxy_trap_set_with_receiver(cur, key, value, receiver);
        }
        if (get_type_id(cur) == LMD_TYPE_MAP &&
            js_object_has_class(cur, JS_CLASS_TYPED_ARRAY)) {
            double numeric_index = 0;
            bool is_negative_zero = false;
            if (js_ta_key_canonical_numeric(key, &numeric_index, &is_negative_zero)) {
                return js_set_completion_with_key(cur, key, value, receiver);
            }
        }
        ownDesc = js_object_get_own_property_descriptor(
            current_root.get(), key_root.get());
        descriptor_root.set(ownDesc);
        if (get_type_id(ownDesc) == LMD_TYPE_MAP) break;
        cur = js_get_prototype_of(current_root.get());
        current_root.set(cur);
        cur = current_root.get();
        depth++;
    }

    bool desc_present = (get_type_id(ownDesc) == LMD_TYPE_MAP);
    Item set_key = js_name_item("set", 3);
    Item get_key = js_name_item("get", 3);
    heap_create_name("value", 5);
    Item writable_key = js_name_item("writable", 8);

    if (desc_present) {
        // Accessor descriptor? has `set` or `get` field on the descriptor object.
        bool has_set = false, has_get = false;
        Item set_fn = ItemNull, get_fn = ItemNull;
        // Use shape lookup directly — js_get_key_default may walk prototype.
        if (get_type_id(ownDesc) == LMD_TYPE_MAP) {
            String* sks = it2s(set_key);
            Item sv = js_map_shape_lookup_ext(ownDesc.map, sks->chars, (int)sks->len, &has_set);
            if (has_set) set_fn = sv;
            String* gks = it2s(get_key);
            Item gv = js_map_shape_lookup_ext(ownDesc.map, gks->chars, (int)gks->len, &has_get);
            if (has_get) get_fn = gv;
        }
        if (has_set || has_get) {
            // Accessor descriptor.
            if (!has_set || !js_is_callable(set_fn)) {
                return (Item){.item = b2it(false)};
            }
            Item args[1] = { value };
            JS_ASSIGN_OR_RETURN(setter_result, js_call_function(set_fn, receiver, args, 1));
            return (Item){.item = b2it(true)};
        }
        // Data descriptor: check writable.
        bool writable = js_map_own_flag(ownDesc.map,
            it2s(writable_key)->chars, (int)it2s(writable_key)->len, true);
        if (!writable) return (Item){.item = b2it(false)};
        // Receiver must be an Object.
        // native elements and collections are ECMAScript Objects too (S1.11).
        if (!js_is_object_value(receiver)) return (Item){.item = b2it(false)};
        // If receiver != target, write to receiver per OrdinarySetWithOwnDescriptor.
        if (receiver.item != target.item) {
            // Existing own descriptor on receiver?
            Item recv_own = js_object_get_own_property_descriptor(receiver, key);
            receiver_descriptor_root.set(recv_own);
            if (!js_reflect_receiver_accepts_data(recv_own, set_key,
                    get_key, writable_key)) return (Item){.item = b2it(false)};
            JS_ASSIGN_OR_RETURN(def, js_reflect_set_define_receiver(
                receiver_root.get(), key_root.get(), value_root.get(),
                get_type_id(recv_own) != LMD_TYPE_MAP));
            return def;
        }
        // receiver == target: ordinary write.
        JS_ASSIGN_OR_RETURN(set_result, js_define_own_key_storage(
            target_root.get(), key_root.get(), value_root.get()));
        return (Item){.item = b2it(true)};
    }
    // No descriptor anywhere on chain → CreateDataProperty(receiver, key, value).
    {
        // native elements and collections are ECMAScript Objects too (S1.11).
        if (!js_is_object_value(receiver)) return (Item){.item = b2it(false)};
        Item recv_own = js_object_get_own_property_descriptor(
            receiver_root.get(), key_root.get());
        receiver_descriptor_root.set(recv_own);
        if (!js_reflect_receiver_accepts_data(recv_own, set_key,
                get_key, writable_key)) return (Item){.item = b2it(false)};
        JS_ASSIGN_OR_RETURN(def, js_reflect_set_define_receiver(
            receiver_root.get(), key_root.get(), value_root.get(),
            get_type_id(recv_own) != LMD_TYPE_MAP));
        return def;
    }
}

// Reflect.defineProperty(obj, key, desc) — returns boolean (no throw)
extern "C" Item js_reflect_define_property(Item obj, Item key, Item desc) {
    JS_ROOTS(roots, object_root, obj, key_root, key, descriptor_root, desc);
    MvpLmdRealmScope mvp_owner_scope(mvp_lmd_property_program(object_root.get()));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(object_root.get())) {
        key_root.set(mvp_lmd_property_key(key_root.get()));
        if (item_is_error(key_root.get())) return key_root.get();
        JsPropertyDescriptor converted = {}; uint64_t home = 0;
        Item status = mvp_lmd_descriptor_from_object(descriptor_root.get(), &converted, &home);
        return item_is_error(status) ? status : mvp_lmd_define_own_property(object_root.get(), key_root.get(), &converted);
    }
    // ES §28.1.3 Reflect.defineProperty: target must be an Object.
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "defineProperty"));
    // step 2: Let key be ? ToPropertyKey(propertyKey).
    key = js_to_property_key(key);
    key_root.set(key);
    if (item_is_error(key)) return key;
    {
        Item exotic_result = ItemNull;
        if (js_dispatch_property_op(JS_EXOTIC_DEFINE_OWN, obj, 0, key, obj,
                desc, ItemNull, false, &exotic_result)) {
            if (get_type_id(exotic_result) == LMD_TYPE_BOOL) return exotic_result;
            return item_is_error(exotic_result) ? exotic_result :
                (Item){.item = b2it(it2b(js_to_boolean(exotic_result)))};
        }
    }
    if (!js_is_truthy(js_object_is_extensible(obj)) &&
        !js_define_property_has_existing_own(obj, key)) {
        return (Item){.item = b2it(false)};
    }
    bool prev_reflect_mode = js_reflect_define_property_mode;
    bool prev_reflect_failed = js_reflect_define_property_failed;
    js_reflect_define_property_mode = true;
    js_reflect_define_property_failed = false;
    Item define_result = js_object_define_property(obj, key, desc);
    bool define_failed = js_reflect_define_property_failed;
    js_reflect_define_property_mode = prev_reflect_mode;
    js_reflect_define_property_failed = prev_reflect_failed;
    if (define_failed) return (Item){.item = b2it(false)};
    if (item_is_error(define_result)) return define_result;
    return (Item){.item = b2it(true)};
}

// Reflect.set owns target validation and ToPropertyKey conversion; the
// completion algorithm is shared with the lane-based Set shell above.
extern "C" Item js_reflect_set(Item target, Item key, Item value, Item receiver) {
    JS_ROOTS(roots, target_root, target, key_root, key, value_root, value, receiver_root, receiver);
    JS_RETURN_IF_ERROR(js_require_object_type(target, "set"));
    key_root.set(js_to_property_key(key_root.get()));
    if (item_is_error(key_root.get())) return key_root.get();
    if (receiver_root.get().item == ItemNull.item) receiver_root.set(target_root.get());
    return js_set_completion_with_key(target_root.get(), key_root.get(),
        value_root.get(), receiver_root.get());
}

// Reflect.deleteProperty(obj, key) — returns boolean
extern "C" Item js_reflect_delete_property(Item obj, Item key) {
    JS_ROOTS(roots, object_root, obj, key_root, key);
    // ES §28.1.4 Reflect.deleteProperty: target must be an Object.
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "deleteProperty"));
    // step 2: Let key be ? ToPropertyKey(propertyKey).
    key = js_to_property_key(key);
    key_root.set(key);
    if (item_is_error(key)) return key;
    // Reflect.deleteProperty consumes the boolean completion directly; the
    // semantic delete helpers receive explicit policy and never borrow the
    // caller's ambient strict-mode cell.
    return js_delete_property(obj, key);
}

// Reflect.setPrototypeOf(obj, proto) — returns boolean
extern "C" Item js_reflect_set_prototype_of(Item obj, Item proto) {
    // ES §28.1.15 Reflect.setPrototypeOf: target must be an Object.
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "setPrototypeOf"));
    // proto must be Object or null; otherwise TypeError (covers Symbol too).
    bool proto_is_null = (proto.item == ItemNull.item);
    bool proto_is_obj = js_is_object_value(proto);
    if (!proto_is_null && !proto_is_obj) {
        return js_throw_type_error("Object prototype may only be an Object or null");
    }
    if (js_is_proxy(obj)) {
        return js_proxy_trap_set_prototype_of(obj, proto);
    }
    // OrdinarySetPrototypeOf (ES §10.1.2.1):
    // 4. If SameValue(proto, current) is true, return true.
    Item current = js_get_prototype_of(obj);
    if (current.item == proto.item) return (Item){.item = b2it(true)};
    {
        Item obj_ctor = js_get_constructor(js_name_item("Object", 6));
        if (get_type_id(obj_ctor) == LMD_TYPE_FUNC) {
            Item object_proto = js_get_name_key(obj_ctor, "prototype", 9);
            if (object_proto.item == obj.item) {
                return (Item){.item = b2it(false)};
            }
        }
    }
    // 5. If [[Extensible]] is false, return false.
    bool extensible = it2b(js_to_boolean(js_object_is_extensible(obj)));
    if (!extensible) return (Item){.item = b2it(false)};
    // 8. Cycle check: walk proto chain; if it contains target, return false.
    if (proto_is_obj) {
        Item p = proto;
        int depth = 0;
        while (p.item != ItemNull.item && depth < 100) {
            if (p.item == obj.item) return (Item){.item = b2it(false)};
            if (js_is_proxy(p)) break;  // would need trap; skip
            p = js_get_prototype_of(p);
            depth++;
        }
    }
    js_set_prototype(obj, proto);
    return (Item){.item = b2it(true)};
}

// Object.setPrototypeOf(obj, proto) — ES §20.1.2.21
// Differences from Reflect.setPrototypeOf:
// - target null/undefined → TypeError (RequireObjectCoercible)
// - proto not Object/null → TypeError (already true above)
// - SetPrototypeOf returning false (cycle/non-extensible) → TypeError
// - Returns the (possibly-coerced) object on success.
extern "C" Item js_object_set_prototype_of(Item obj, Item proto) {
    // 1. RequireObjectCoercible
    if (obj.item == ItemNull.item || obj.item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Object.setPrototypeOf called on null or undefined");
    }
    // 2. proto must be Object or null (undefined throws TypeError).
    bool proto_is_null = (proto.item == ItemNull.item);
    bool proto_is_obj = js_is_object_value(proto);
    if (!proto_is_null && !proto_is_obj) {
        return js_throw_type_error("Object prototype may only be an Object or null");
    }
    // 3. If O is not Object, return O (primitives pass through).
    // native virtual carriers are Objects and must reach the host's prototype protocol.
    if (!js_is_object_value(obj)) {
        return obj;
    }
    // 4. Delegate to Reflect.setPrototypeOf semantics; throw on false.
    JS_ASSIGN_OR_RETURN(r, js_reflect_set_prototype_of(obj, proto));
    if (r.item == (uint64_t)b2it(false)) {
        return js_throw_type_error("Object.setPrototypeOf: cyclic __proto__ value or non-extensible target");
    }
    return obj;
}

// Reflect.preventExtensions(obj) — returns boolean
extern "C" Item js_reflect_prevent_extensions(Item obj) {
    // ES §28.1.12 Reflect.preventExtensions: target must be an Object.
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "preventExtensions"));
    if (js_is_proxy(obj)) {
        JS_ASSIGN_OR_RETURN(result, js_proxy_trap_prevent_extensions(obj));
        if (get_type_id(result) == LMD_TYPE_BOOL) return result;
        return (Item){.item = b2it(it2b(js_to_boolean(result)))};
    }
    js_object_prevent_extensions(obj);
    return (Item){.item = b2it(true)};
}

// Reflect.getPrototypeOf(target) — ES §28.1.8
extern "C" Item js_reflect_get_prototype_of(Item target) {
    JS_RETURN_IF_ERROR(js_require_object_type(target, "getPrototypeOf"));
    return js_get_prototype_of(target);
}

// Reflect.isExtensible(target) — ES §28.1.10
extern "C" Item js_reflect_is_extensible(Item target) {
    JS_RETURN_IF_ERROR(js_require_object_type(target, "isExtensible"));
    return js_object_is_extensible(target);
}

// Reflect.getOwnPropertyDescriptor(target, key) — ES §28.1.7
extern "C" Item js_reflect_get_own_property_descriptor(Item target, Item key) {
    JS_RETURN_IF_ERROR(js_require_object_type(target, "getOwnPropertyDescriptor"));
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    return js_object_get_own_property_descriptor(target, key);
}

// Reflect.apply(target, thisArg, argsList) — call target with thisArg and args
extern "C" Item js_reflect_apply(Item target, Item this_arg, Item args_array) {
    if (!js_is_callable(target)) {
        Item tn = js_name_item("TypeError");
        Item em = js_name_item("Reflect.apply requires a function");
        return js_throw_value(js_new_error_with_name(tn, em));
    }
    if (!js_is_object_value(args_array)) {
        return js_throw_type_error("CreateListFromArrayLike requires an object");
    }
    // D7.2.2: Reflect.apply owns only list creation; the common kernel owns
    // ordinary and Proxy [[Call]] capability dispatch and precise arg rooting.
    return js_apply_function(target, this_arg, args_array);
}

// =============================================================================
// Object.getOwnPropertyDescriptor — return descriptor for an own property
// =============================================================================

// Forward declarations for array companion map helpers (defined before defineProperty)
static Map* js_array_props_map(Array* arr);
static Item js_defprop_get_internal_state(Item obj, const char* key, int keylen, bool* found);
static Item js_make_data_descriptor(Item value, bool writable, bool enumerable,
                                    bool configurable);

using JsFuncProps = JsFunction;


// ES spec: built-in constructor's `prototype` data property is non-writable,
// non-enumerable, non-configurable. This helper is consulted by both
// js_object_get_own_property_descriptor (descriptor synthesis) and
// js_set_key_default (to silently reject writes to a non-writable prototype).
extern "C" bool js_func_is_builtin_ctor(Item fn) {
    if (get_type_id(fn) != LMD_TYPE_FUNC) return false;
    JsFuncProps* efn = (JsFuncProps*)fn.function;
    // Builtin constructor descriptors follow the stored construct target;
    // mutating `.name` cannot change prototype attributes (D7.2.2).
    return efn && (js_fn_native(efn)->construct != NULL ||
        js_fn_intrinsic_class(efn) != JS_CLASS_NONE);
}

static Item js_make_data_descriptor(Item value, bool writable, bool enumerable,
                                    bool configurable) {
    JS_ROOTS(roots, value_root, value, desc_root, js_new_object());
    // Descriptor construction changes object shapes; root the result and value
    // so a GC during any property transition cannot invalidate either handle.
    // Descriptor construction is DefineOwn storage, not another ordinary Set:
    // routing these fields through completion would recursively create a
    // receiver descriptor for the descriptor object itself.
    // These are internal record fields: ordinary Set would consult a user
    // mutated Object.prototype and recurse while synthesizing that prototype's
    // own descriptor (D3.4.7).
    js_define_own_key_storage(desc_root.get(), js_name_item("value", 5), value_root.get());
    js_define_own_key_storage(desc_root.get(), js_name_item("writable", 8),
                    (Item){.item = b2it(writable)});
    js_define_own_key_storage(desc_root.get(), js_name_item("enumerable", 10),
                    (Item){.item = b2it(enumerable)});
    js_define_own_key_storage(desc_root.get(), js_name_item("configurable", 12),
                    (Item){.item = b2it(configurable)});
    return desc_root.get();
}

static Item js_make_accessor_descriptor(Item getter, Item setter, bool enumerable,
                                        bool configurable) {
    JS_ROOTS(roots, getter_root, getter, setter_root, setter, desc_root, js_new_object());
    // Accessor values can be heap objects too, so keep both callbacks rooted
    // while descriptor shape transitions allocate.
    // Accessor descriptor fields are installed directly to avoid invoking an
    // inherited setter from a polluted Object.prototype (S#7.3.2).
    js_define_own_key_storage(desc_root.get(), js_name_item("get", 3), getter_root.get());
    js_define_own_key_storage(desc_root.get(), js_name_item("set", 3), setter_root.get());
    js_define_own_key_storage(desc_root.get(), js_name_item("enumerable", 10),
                    (Item){.item = b2it(enumerable)});
    js_define_own_key_storage(desc_root.get(), js_name_item("configurable", 12),
                    (Item){.item = b2it(configurable)});
    return desc_root.get();
}

static Item js_property_descriptor_from_pd(const JsPropertyDescriptor* pd) {
    if (!pd) return ItemNull;
    if (js_pd_is_accessor(pd)) {
        return js_make_accessor_descriptor(
            (pd->flags & JS_PD_HAS_GET) ? pd->getter : make_js_undefined(),
            (pd->flags & JS_PD_HAS_SET) ? pd->setter : make_js_undefined(),
            (pd->flags & JS_PD_ENUMERABLE) != 0, js_pd_is_configurable(pd));
    }
    return js_make_data_descriptor(
        (pd->flags & JS_PD_HAS_VALUE) ? pd->value : make_js_undefined(),
        (pd->flags & JS_PD_WRITABLE) != 0,
        (pd->flags & JS_PD_ENUMERABLE) != 0, js_pd_is_configurable(pd));
}

extern "C" Item js_object_get_own_property_descriptor(Item obj, Item name) {
    RootFrame roots(5);
    Rooted<Item> object_root(roots, obj);
    Rooted<Item> name_root(roots, name);
    Rooted<Item> original_name_root(roots, name);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> descriptor_root(roots, ItemNull);
    MvpLmdRealmScope mvp_owner_scope(mvp_lmd_property_program(object_root.get()));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(object_root.get())) {
        name_root.set(mvp_lmd_property_key(name_root.get()));
        return item_is_error(name_root.get()) ? name_root.get() :
            mvp_lmd_get_own_descriptor(object_root.get(), name_root.get());
    }
    // v20: GOPD should accept primitives (ES spec uses ToObject internally)
    // Only null/undefined throw TypeError
    TypeId type = get_type_id(obj);
    if (type == LMD_TYPE_NULL || type == LMD_TYPE_UNDEFINED ||
        (obj.item == 0 && type != LMD_TYPE_INT)) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    bool original_name_is_symbol = js_key_is_symbol(name);
    {
        Item proxy_result = ItemNull;
        // ItemNull is both the Lambda null property key and the historical
        // "no observable key" sentinel used by the metadata dispatcher. Let
        // ToPropertyKey resolve a real null key before dispatching, otherwise
        // a plain object reports the sentinel as an internal error (D3.4.7).
        if (name_root.get().item != ItemNull.item &&
                js_dispatch_property_op(
                    JS_EXOTIC_GET_OWN_PROPERTY_DESCRIPTOR, object_root.get(), 0,
                    name_root.get(), object_root.get(),
                    ItemNull, ItemNull, false, &proxy_result)) return proxy_result;
    }

    // Exotic descriptor hooks may allocate while inspecting the original key;
    // reload both operands before ToPropertyKey so no pre-hook Item points at
    // a compacted heap string (D6.4.3).
    obj = object_root.get();
    name = name_root.get();

    // Property reflection preserves Symbol identity through ToPropertyKey and
    // both exotic hooks. Ordinary descriptor storage lowers it only after
    // those observable boundaries.
    Item name_str_item = js_to_property_key(name);
    if (item_is_error(name_str_item)) return name_str_item;
    Item storage_name = js_property_storage_key(name_str_item);
    if (storage_name.item == ItemNull.item && js_key_is_symbol(name_str_item)) {
        return ItemError;
    }
    name_root.set(storage_name);
    if (get_type_id(storage_name) != LMD_TYPE_STRING) return ItemNull;
    // ToPropertyKey may collect; reload both operands from their exact roots
    // before any exotic-object hook observes them (D6.1.1).
    obj = object_root.get();
    name = name_root.get();
    type = get_type_id(obj);
    String* name_str = it2s(name);
    // ES §7.1.19 ToPropertyKey: name is already coerced; replace `name` so all
    // downstream lookups (js_has_own_property, js_get_key_default, etc.) use the
    // coerced string key rather than the raw input (which may be an object
    // whose toString returns the actual key — see test
    // built-ins/Object/getOwnPropertyDescriptor/15.2.3.3-2-42).
    name = name_root.get();

    {
        Item proxy_result = ItemNull;
        if (js_dispatch_property_op(
                JS_EXOTIC_GET_OWN_PROPERTY_DESCRIPTOR, object_root.get(), 0,
                original_name_is_symbol ? original_name_root.get() : name_root.get(),
                object_root.get(),
                ItemNull, ItemNull, false, &proxy_result)) return proxy_result;
    }

    if (property_key_requires_identity(name_str)) {
        JsPropertyDescriptor pd = {};
        if (js_get_own_property_descriptor_name_id(obj, property_key_id(name_str), &pd)) {
            // Symbol keys carry identity in their NameRecord; rebuilding a
            // descriptor from diagnostic text loses the installed slot.
            descriptor_root.set(js_new_object());
            return js_property_descriptor_from_pd(&pd);
        }
        // A missing Symbol/private key cannot fall through to byte-based
        // builtin reflection: a same-spelling string property is distinct.
        return make_js_undefined();
    }

    Item exotic_result = ItemNull;
    if (js_dispatch_property_op(JS_EXOTIC_GET_OWN_PROPERTY_DESCRIPTOR,
            object_root.get(), 0, name_root.get(), object_root.get(),
            ItemNull, ItemNull, false, &exotic_result)) {
        return exotic_result;
    }

    // The second exotic probe is also an allocating boundary (Proxy and host
    // descriptor hooks can construct values); refresh the raw name view before
    // the ordinary descriptor branches consume its bytes (D6.4.3).
    obj = object_root.get();
    name = name_root.get();
    type = get_type_id(obj);
    name_str = it2s(name);

    // [[Prototype]] has separate internal storage; a public __proto__ data
    // property must retain its ordinary descriptor and Set behavior (D3.4.7).

    if (type == LMD_TYPE_MAP && js_class_id(obj) == JS_CLASS_REGEXP &&
        js_regexp_virtual_prop_name(name_str->chars, (int)name_str->len)) {
        ShapeEntry* regexp_prop = js_find_shape_entry(obj, name_str->chars, (int)name_str->len);
        if ((!regexp_prop || !jspd_is_accessor(regexp_prop)) &&
                !js_regexp_virtual_property_is_overridden(
                    obj, name_str->chars, (int)name_str->len)) {
            return make_js_undefined();
        }
    }
    // Function properties: length, name, prototype
    if (type == LMD_TYPE_FUNC) {
        // D7.2.2: FUNC descriptors come only from the real backing shape.
        {
            JsPropertyDescriptor pd = {};
            if (js_get_own_property_descriptor(obj, name_str->chars,
                                                (int)name_str->len, &pd)) {
                return js_property_descriptor_from_pd(&pd);
            }
        }
        if (js_function_materialize_lazy_metadata_property(
                object_root.get(), name_root.get())) {
            obj = object_root.get();
            name = name_root.get();
            name_str = it2s(name);
            JsPropertyDescriptor pd = {};
            if (name_str && js_get_own_property_descriptor(obj,
                    name_str->chars, (int)name_str->len, &pd)) {
                return js_property_descriptor_from_pd(&pd);
            }
        }
        if (name_str->len == 9 && strncmp(name_str->chars, "prototype", 9) == 0) {
            if (!js_function_has_own_prototype(obj)) return make_js_undefined();
            JS_ASSIGN_OR_RETURN(materialized, js_get_key_default(obj, name));
            JsPropertyDescriptor pd = {};
            if (js_get_own_property_descriptor(obj, name_str->chars,
                    (int)name_str->len, &pd)) {
                return js_make_data_descriptor(
                    (pd.flags & JS_PD_HAS_VALUE) ? pd.value : make_js_undefined(),
                    (pd.flags & JS_PD_WRITABLE) != 0,
                    (pd.flags & JS_PD_ENUMERABLE) != 0,
                    js_pd_is_configurable(&pd));
            }
        }
        return make_js_undefined();
    }

    // String properties: length, numeric indices
    if (type == LMD_TYPE_STRING) {
        String* s = it2s(obj);
        if (name_str->len == 6 && strncmp(name_str->chars, "length", 6) == 0) {
            return js_make_data_descriptor((Item){.item = i2it(s->len)}, false, false, false);
        }
        // numeric index → character at that position
        if (name_str->len > 0 && name_str->chars[0] >= '0' && name_str->chars[0] <= '9') {
            int idx = 0;
            bool valid = true;
            for (int i = 0; i < (int)name_str->len; i++) {
                if (name_str->chars[i] < '0' || name_str->chars[i] > '9') { valid = false; break; }
                idx = idx * 10 + (name_str->chars[i] - '0');
            }
            if (valid && idx >= 0 && idx < (int)s->len) {
                Item ch = item_at(obj, (int64_t)idx);
                return js_make_data_descriptor(ch, false, true, false);
            }
        }
        return make_js_undefined();
    }

    // Array properties: length, numeric indices
    if (type == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(obj)) {
        if (name_str->len == 6 && strncmp(name_str->chars, "length", 6) == 0) {
            if (js_is_arguments_exotic_array(obj)) {
                Item companion = (Item){.map = js_array_props(obj.array)};
                JsPropertyDescriptor pd = {};
                if (js_get_own_property_descriptor(companion, name_str->chars,
                                                    (int)name_str->len, &pd)) {
                    return js_property_descriptor_from_pd(&pd);
                }
            }
            bool writable = js_props_obj_query_writable(obj, "length", 6);
            return js_make_data_descriptor((Item){.item = i2it(obj.array->length)},
                writable, false, false);
        }
        // numeric index
        if (name_str->len > 0 && name_str->chars[0] >= '0' && name_str->chars[0] <= '9') {
            int64_t idx = 0;
            for (int i = 0; i < (int)name_str->len; i++) {
                if (name_str->chars[i] < '0' || name_str->chars[i] > '9') { idx = -1; break; }
                idx = idx * 10 + (int64_t)(name_str->chars[i] - '0');
            }
            // check for accessor properties in companion map (even when idx >= length)
            if (idx >= 0 && js_array_has_props(obj.array)) {
                Map* props = js_array_props(obj.array);
                // Phase 5D: IS_ACCESSOR shape-flag dispatch under digit-string name.
                Item pm_item = (Item){.map = props};
                ShapeEntry* _se_idx = js_find_shape_entry(pm_item, name_str->chars, (int)name_str->len);
                if (_se_idx && jspd_is_accessor(_se_idx)) {
                    Item slot_val = ItemNull;
                    JsShapeSlotStatus status = js_own_shape_slot_status(
                        pm_item, name_str->chars, (int)name_str->len, &slot_val, NULL);
                    if (status == JS_SHAPE_SLOT_ACCESSOR) {
                        JsAccessorPair* pair = js_shape_entry_accessor_pair(_se_idx);
                        bool is_enumerable = jspd_is_enumerable(_se_idx);
                        bool is_configurable = jspd_is_configurable(_se_idx);
                        return js_make_accessor_descriptor(
                            (pair && pair->getter.item != ItemNull.item) ? pair->getter : make_js_undefined(),
                            (pair && pair->setter.item != ItemNull.item) ? pair->setter : make_js_undefined(),
                            is_enumerable, is_configurable);
                    }
                }
                // AT-3: legacy __get_<idx>/__set_<idx> marker fallback retired
                // (post-AT-1 IS_ACCESSOR shape probe above always succeeds).
            }
            if (idx >= 0 && idx < obj.array->length &&
                    idx < container_dense_capacity(obj.array)) {
                // v25: deleted elements (holes) have no descriptor
                if (obj.array->items[idx].item == JS_DELETED_SENTINEL_VAL) {
                    if (js_array_has_props(obj.array)) {
                        Map* pm = js_array_props(obj.array);
                        Item pm_item = (Item){.map = pm};
                        JsPropertyDescriptor pd = {};
                        if (js_get_own_property_descriptor(pm_item, name_str->chars,
                                                            (int)name_str->len, &pd)) {
                            return js_property_descriptor_from_pd(&pd);
                        }
                    }
                    return make_js_undefined();
                }
                // Stage A3.2: shape-flag-first attribute query.
                ShapeEntry* _se = js_find_shape_entry(obj, name_str->chars, (int)name_str->len);
                Map* arr_props = js_array_props(obj.array);
                bool is_writable = js_props_query_writable(arr_props, _se, name_str->chars, (int)name_str->len);
                bool is_configurable = js_props_query_configurable(arr_props, _se, name_str->chars, (int)name_str->len);
                bool is_enumerable = js_props_query_enumerable(arr_props, _se, name_str->chars, (int)name_str->len);
                return js_make_data_descriptor(obj.array->items[idx], is_writable,
                    is_enumerable, is_configurable);
            }
        }
        // Named properties on companion map (e.g., arguments.callee, Symbol.toStringTag)
        if (js_array_has_props(obj.array)) {
            Map* companion = js_array_props(obj.array);
            Item comp_item = (Item){.map = companion};
            Item name_key = js_name_item(name_str->chars, name_str->len);
            {
                JsPropertyDescriptor pd = {};
                if (js_get_own_property_descriptor(comp_item, name_str->chars,
                                                    (int)name_str->len, &pd) &&
                    js_pd_is_accessor(&pd)) {
                    return js_property_descriptor_from_pd(&pd);
                }
            }
            Item val = js_has_own_property(comp_item, name_key);
            if (js_is_truthy(val)) {
                Item prop_val = js_get_key_default(comp_item, name_key);
                // Stage A3.2: shape-flag-first attribute query on companion map.
                ShapeEntry* _se = js_find_shape_entry(comp_item, name_str->chars, (int)name_str->len);
                bool wr = js_props_query_writable(companion, _se, name_str->chars, (int)name_str->len);
                bool cf = js_props_query_configurable(companion, _se, name_str->chars, (int)name_str->len);
                bool en = js_props_query_enumerable(companion, _se, name_str->chars, (int)name_str->len);
                return js_make_data_descriptor(prop_val, wr, en, cf);
            }
        }
        return make_js_undefined();
    }

    // Map (object) properties
    if (type == LMD_TYPE_MAP) {
        Map* m = obj.map;
        if (js_is_resting_error(obj)) {
            JsPropertyDescriptor pd = {};
            if (!js_get_own_property_descriptor(obj, name_str->chars,
                                                (int)name_str->len, &pd)) {
                return make_js_undefined();
            }
            // user fields in Error's side map retain their accessor/data kind.
            return js_property_descriptor_from_pd(&pd);
        }
        if (!m || !m->type) return make_js_undefined();

        // String wrappers expose `length` through the String exotic object
        // even though the ordinary shape may not retain the synthetic slot
        // after the Tune5 Set migration.  Descriptor lookup must therefore
        // consult [[StringData]] before the ordinary own-property probe.
        if (name_str->len == 6 &&
            memcmp(name_str->chars, "length", 6) == 0) {
            bool primitive_found = false;
            Item primitive = js_map_shape_lookup_ext(
                m, "__primitiveValue__", 18, &primitive_found);
            if (primitive_found && get_type_id(primitive) == LMD_TYPE_STRING) {
                String* primitive_string = it2s(primitive);
                int string_length = primitive_string
                    ? js_string_utf16_length(primitive_string) : 0;
                return js_make_data_descriptor(
                    (Item){.item = i2it(string_length)}, false, false, false);
            }
        }

        // Stage A2.1: route accessor/legacy-marker descriptor synthesis
        // through unified js_get_own_property_descriptor inspector. Falls
        // through to the data-property + virtual-builtin paths below when
        // the kernel reports an own data property (or no own property at
        // all).
        {
            JsPropertyDescriptor pd = {};
            if (js_get_own_property_descriptor(obj, name_str->chars,
                    (int)name_str->len, &pd)) {
                if (js_pd_is_data(&pd) && pd.value.item == ITEM_JS_LAZY_GLOBAL_SENTINEL &&
                        js_is_global_this_object_value(obj)) {
                    Item resolved = ItemNull;
                    if (js_resolve_lazy_global_impl(object_root.get(), name_root.get(), &resolved, false)) {
                        value_root.set(resolved);
                        if (item_is_error(value_root.get())) return value_root.get();
                        // a host marker may become an accessor; inspect its published kind without invoking its getter.
                        obj = object_root.get(); name = name_root.get(); name_str = it2s(name); m = obj.map;
                        pd = {};
                        if (!js_get_own_property_descriptor(obj, name_str->chars, (int)name_str->len, &pd))
                            return make_js_undefined();
                    }
                }
                if (js_pd_is_accessor(&pd)) {
                    return js_property_descriptor_from_pd(&pd);
                }
                // Data descriptor — fall through to the data-property path,
                // including stamped prototype virtual builtins.
            }
        }

        // Check for own data property
        // String wrapper indices and length are exotic own properties even
        // though the wrapper's ordinary shape does not expose every virtual
        // slot through the generic own-slot probe.
        if (js_class_id((Item){.map = m}) == JS_CLASS_STRING) {
            bool is_length = name_str->len == 6 &&
                memcmp(name_str->chars, "length", 6) == 0;
            bool is_index = !is_length &&
                js_string_exotic_index_in_range(obj, name_str);
            if (is_length || is_index) {
                value_root.set(js_get_key_default(object_root.get(), name_root.get()));
                if (item_is_error(value_root.get())) return value_root.get();
                return js_make_data_descriptor(value_root.get(), false,
                    is_index, false);
            }
        }
        Item has_own = js_has_own_property(obj, name);
        if (!it2b(has_own)) {
            return make_js_undefined();
        }

        value_root.set(js_get_key_default(object_root.get(), name_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        // D6.1.1: property reads may collect; every subsequent shape/name
        // query must reload the object and key from their exact roots.
        obj = object_root.get();
        name = name_root.get();
        name_str = it2s(name);
        m = obj.map;
        bool is_writable = true;
        bool is_configurable = true;
        bool is_enumerable = true;
        // Stage A3.2: shape-flag-first attribute query.
        ShapeEntry* _se = js_find_shape_entry(obj, name_str->chars, (int)name_str->len);
        is_writable = js_props_query_writable(m, _se, name_str->chars, (int)name_str->len);
        is_configurable = js_props_query_configurable(m, _se, name_str->chars, (int)name_str->len);
        is_enumerable = js_props_query_enumerable(m, _se, name_str->chars, (int)name_str->len);
        if (js_class_id((Item){.map = m}) == JS_CLASS_ERROR &&
            name_str->len == 5 && strncmp(name_str->chars, "stack", 5) == 0) {
            is_enumerable = false;
        }
        return js_make_data_descriptor(value_root.get(), is_writable,
            is_enumerable, is_configurable);
    }

    return make_js_undefined();
}

// =============================================================================
// Object.getOwnPropertyDescriptors — return descriptors for all own properties
// =============================================================================

extern "C" Item js_object_get_own_property_descriptors(Item obj) {
    // ES6: primitives get ToObject; null/undefined throw
    TypeId ot = get_type_id(obj);
    if (ot == LMD_TYPE_INT || ot == LMD_TYPE_FLOAT || ot == LMD_TYPE_BOOL) return js_new_object();
    if (ot == LMD_TYPE_STRING) {
        // String: describe each character index + length
        // Delegate to getOwnPropertyNames + getOwnPropertyDescriptor
        Item result = js_new_object();
        String* str = it2s(obj);
        int slen = str ? (int)str->len : 0;
        for (int i = 0; i < slen; i++) {
            Item key = js_property_index_key(i);
            Item desc = js_make_data_descriptor(
                js_name_item(str->chars + i, 1),
                false, true, false);
            js_set_key_default(result, key, desc);
        }
        Item len_key = js_name_item("length", 6);
        Item len_desc = js_make_data_descriptor((Item){.item = i2it(slen)},
            false, false, false);
        js_set_key_default(result, len_key, len_desc);
        return result;
    }
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "getOwnPropertyDescriptors"));
    Item result = js_new_object();
    Item keys = js_reflect_own_keys(obj);
    if (get_type_id(keys) != LMD_TYPE_ARRAY) return result;
    for (int i = 0; i < keys.array->length; i++) {
        Item key = keys.array->items[i];
        Item desc = js_object_get_own_property_descriptor(obj, key);
        if (desc.item != make_js_undefined().item) {
            js_set_key_default(result, key, desc);
        }
    }
    return result;
}

static bool js_create_data_property_initialize_reserved_literal_slot(Item object,
        String* name, Item value) {
    if (!name || get_type_id(object) != LMD_TYPE_MAP || !object.map ||
            !js_object_uses_ordinary_shape(object) ||
            (name->len >= 2 && name->chars[0] == '_' && name->chars[1] == '_')) {
        return false;
    }
    Map* map = object.map;
    TypeMap* shape = (TypeMap*)map->type;
    ShapeEntry* entry = js_find_shape_entry(object, name->chars, (int)name->len);
    if (!shape || !shape->is_transition_shared_shape || !entry ||
            entry->flags != 0 || entry->accessor ||
            shape_entry_storage_size(entry) != (int)sizeof(void*) ||
            !map_ctor_offset_is_reserved(map, entry->byte_offset)) {
        return false;
    }
    // A literal's source-order CreateDataProperty publishes its pre-reserved
    // ordinary data slot. Going through DefineOwnProperty would detach the
    // shared recipe before that slot is observable, defeating its MIR guard.
    Item stored = fn_map_set(object, (Item){.item = s2it(name)}, value);
    return !item_is_error(stored);
}

extern "C" Item js_create_data_property(Item obj, Item name, Item value) {
    RootFrame roots(10);
    Rooted<Item> obj_root(roots, obj);
    Rooted<Item> name_root(roots, name);
    Rooted<Item> value_root(roots, value);
    Rooted<Item> desc_root(roots, ItemNull);
    Rooted<Item> attr_key_root(roots, ItemNull);
    // Fast path (object-literal / spread / fromEntries hot path):
    // CreateDataProperty == [[DefineOwnProperty]] of a data property with default
    // attributes (writable/enumerable/configurable = true). [[DefineOwnProperty]]
    // NEVER consults the prototype chain — so for a brand-new own key on an
    // ordinary, extensible plain object it is exactly a raw own-field store via
    // map_put: no throwaway descriptor object, no interning of the four attribute
    // names, no prototype walk. This is the correct primitive — unlike
    // js_set_key_default, which implements [[Set]] and would honour inherited
    // non-writable / accessor properties (wrong for CreateDataProperty, and the
    // reason an earlier js_set_key_default-based attempt was reverted).
    //
    // Guards keep it strictly equivalent to the slow descriptor path below:
    //  - ordinary plain object (MAP_KIND_PLAIN, class NONE/OBJECT): excludes
    //    proxies, typed arrays, String/Array/Date/etc. exotics with special
    //    [[DefineOwnProperty]] behaviour;
    //  - string key not "__"-prefixed: excludes __proto__ (own-proto marking),
    //    identity symbol/private keys and attribute markers;
    //  - an existing key must pass predicted-slot admission (live default data,
    //    valid storage, no reserved constructor slot); incompatible lanes use
    //    Lambda's shared transition writer;
    //  - a new key requires an extensible target. Deleted entries count as
    //    existing so redefinition retains its descriptor/insertion-order path.
    if (get_type_id(name_root.get()) == LMD_TYPE_STRING) {
        String* identity_name = it2s(name_root.get());
        if (identity_name && property_key_requires_identity(identity_name)) {
            // Descriptor helpers historically accepted (chars,len) and would
            // recreate Symbol.iterator as an ordinary spelling.  A unique key
            // is already canonical here; install its own default data slot
            // through the identity-aware property writer.
            if (property_key_kind(identity_name) == NAME_KEY_PRIVATE) {
                // Class evaluation defines a private slot before its brand is
                // observable, so this must use PrivateFieldAdd rather than Set.
                js_private_field_define(obj_root.get(), name_root.get(), value_root.get());
            } else {
                // CreateDataProperty ignores inherited non-writable properties;
                // using OrdinarySet here made Function.prototype[@@hasInstance]
                // swallow a class's own computed static method.
                js_define_own_key_storage(obj_root.get(), name_root.get(), value_root.get());
            }
            return obj_root.get();
        }
        if (js_create_data_property_initialize_reserved_literal_slot(
                obj_root.get(), identity_name, value_root.get())) {
            return obj_root.get();
        }
    }
    if (js_input && get_type_id(obj_root.get()) == LMD_TYPE_MAP &&
            get_type_id(name_root.get()) == LMD_TYPE_STRING) {
        JsClass cls = js_class_id(obj_root.get());
        if (js_object_uses_ordinary_shape(obj_root.get()) &&
            (cls == JS_CLASS_NONE || cls == JS_CLASS_OBJECT)) {
            Map* m = obj_root.get().map;
            String* nm = it2s(name_root.get());
            if (nm && !(nm->len >= 2 && nm->chars[0] == '_' && nm->chars[1] == '_')) {
                bool key_exists = false;
                js_map_shape_lookup_ext(m, nm->chars, (int)nm->len, &key_exists);
                if (!key_exists && js_is_truthy(js_object_is_extensible(obj_root.get()))) {
                    // Extensibility is an allocating host query; reload the
                    // map after it because GC may relocate the receiver's
                    // managed header before the pool-backed store (D6.4.3).
                    m = obj_root.get().map;
                    map_put_heap(m, nm, value_root.get(), js_input);
                    return obj_root.get();
                }
            }
        }
    }
    if (get_type_id(obj_root.get()) == LMD_TYPE_MAP &&
            get_type_id(name_root.get()) == LMD_TYPE_STRING) {
        String* name_str = it2s(name_root.get());
        if (name_str && name_str->len == 9 && strncmp(name_str->chars, "__proto__", 9) == 0) {
            js_mark_own_proto_property(obj_root.get());
            ShapeEntry* proto_entry = js_find_shape_entry(obj_root.get(), "__proto__", 9);
            if (proto_entry && !jspd_is_accessor(proto_entry)) {
                // the marker preserves [[Prototype]] in __internal_proto__; replace
                // the public slot directly so CreateDataProperty cannot invoke the
                // inherited __proto__ setter and overwrite that preserved value.
                fn_map_set(obj_root.get(), name_root.get(), value_root.get());
                js_attr_set_writable(obj_root.get(), "__proto__", 9, /*writable=*/true);
                js_attr_set_enumerable(obj_root.get(), "__proto__", 9, /*enumerable=*/true);
                js_attr_set_configurable(obj_root.get(), "__proto__", 9, /*configurable=*/true);
                return obj_root.get();
            }
        }
    }
    // The slow path performs multiple allocations after constructing the
    // descriptor. Keep the descriptor and each attribute key exact until
    // DefineOwnProperty has consumed the completed object.
    desc_root.set(js_new_object());
    js_set_prototype(desc_root.get(), ItemNull);
    attr_key_root.set(js_name_item("value", 5));
    js_set_key_default(desc_root.get(), attr_key_root.get(), value_root.get());
    attr_key_root.set(js_name_item("writable", 8));
    js_set_key_default(desc_root.get(), attr_key_root.get(), (Item){.item = b2it(true)});
    attr_key_root.set(js_name_item("enumerable", 10));
    js_set_key_default(desc_root.get(), attr_key_root.get(), (Item){.item = b2it(true)});
    attr_key_root.set(js_name_item("configurable", 12));
    js_set_key_default(desc_root.get(), attr_key_root.get(), (Item){.item = b2it(true)});
    Item result = js_object_define_property(obj_root.get(), name_root.get(), desc_root.get());
    return result;
}

// =============================================================================
// Array companion property map (stored in the reserved props tail slot)
// Arrays don't have inline Map storage for arbitrary string keys. Descriptor-
// special indices, `length` flags, accessors, and custom properties live in a
// lazily-created companion Map with normal ShapeEntry metadata.
// =============================================================================

JS_FORWARD_STATIC_RETURN(Map*, js_array_props_map, (Array* arr), js_array_props, (arr))

static bool js_array_own_dense_index(Item object, int64_t index,
        bool enumerable_only) {
    Array* array = object.array;
    Map* props = js_array_props_map(array);
    if (array->items[index].item == JS_DELETED_SENTINEL_VAL) {
        int key_len = 0;
        const char* key = js_property_index_chars(index, &key_len);
        if (!key || !props) return false;
        Item props_item = (Item){.map = props};
        JsShapeSlotStatus status = js_own_shape_slot_status(
            props_item, key, key_len, NULL, NULL);
        if (status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR) {
            return false;
        }
    }
    if (enumerable_only && props) {
        int key_len = 0;
        const char* key = js_property_index_chars(index, &key_len);
        if (!key) return false;
        Item props_item = (Item){.map = props};
        ShapeEntry* entry = js_find_shape_entry(props_item, key, key_len);
        if (entry && !jspd_is_enumerable(entry)) return false;
    }
    return true;
}

static void js_array_append_companion_keys(Item object, Item result,
        int64_t dense_lim, bool enumerable_only, bool include_length) {
    JS_ROOTS(roots, object_root, object, result_root, result);
    Map* props = js_array_props_map(object_root.get().array);
    if (!props || !props->type) {
        // Array length is an own property even before the companion map exists.
        if (include_length) js_array_push(result_root.get(), (Item){.item = s2it(
            heap_create_name("length", 6))});
        return;
    }
    TypeMap* type_map = (TypeMap*)props->type;
    for (int pass = 0; pass < 2; pass++) {
        if (pass == 1 && include_length) {
            js_array_push(result_root.get(), (Item){.item = s2it(
                heap_create_name("length", 6))});
        }
        FOR_EACH_MAP_FIELD(type_map, entry) {
            if (entry->key_kind != NAME_KEY_STRING || !entry->name) continue;
            const char* name = entry->name->str;
            int name_len = (int)entry->name->length;
            int64_t index = js_parse_array_index(name, name_len);
            bool is_index = index >= 0;
            if (is_index != (pass == 0)) continue;
            if (is_index && (index < dense_lim ||
                    js_array_sparse_has_index(object_root.get(), index))) continue;
            if (!is_index && name_len == 6 && memcmp(name, "length", 6) == 0) continue;
            if (js_is_engine_internal_enumeration_key(name, name_len)) continue;
            Item props_item = (Item){.map = props};
            JsShapeSlotStatus status = js_own_shape_slot_status(
                props_item, name, name_len, NULL, NULL);
            if (status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR) continue;
            if (enumerable_only && !js_props_query_enumerable(
                    props, entry, name, name_len)) continue;
            js_array_push(result_root.get(), (Item){.item = s2it(
                heap_create_name(name, name_len))});
        }
    }
}

static Map* js_array_ensure_props_map(Array* arr) {
    if (!js_array_has_props(arr)) {
        Item obj = js_new_object();
        // Tag as companion storage so array helpers can distinguish descriptor
        // entries from ordinary objects.
        obj.map->map_kind = MAP_KIND_ARRAY_PROPS;
        js_elements_set_props(arr, obj.map);
    }
    return js_array_props(arr);
}

// Internal object-state helper. Js59 no longer uses this for accessor,
// attribute, or class metadata; the remaining callers store freeze/seal state.
extern "C" void js_defprop_set_internal_state(Item obj, Item key, Item value) {
    if (get_type_id(obj) == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(obj)) {
        Map* m = js_array_ensure_props_map(obj.array);
        Item map_item = (Item){.map = m};
        js_define_own_key_storage(map_item, key, value);
    } else if (js_is_resting_error(obj)) {
        Item properties = js_error_properties_map(obj, true);
        if (get_type_id(properties) == LMD_TYPE_MAP)
            js_define_own_key_storage(properties, key, value);
    } else {
        js_define_own_key_storage(obj, key, value);
    }
}

// Read an internal object-state slot. For arrays, reads from the companion map;
// for functions, reads from properties_map.
static Item js_defprop_get_internal_state(Item obj, const char* key, int keylen, bool* found) {
    Item v = ItemNull;
    if (js_is_resting_error(obj)) {
        Item properties = js_error_properties_map(obj, false);
        if (get_type_id(properties) == LMD_TYPE_MAP) {
            JsShapeSlotStatus status = js_own_shape_slot_status(properties, key, keylen, &v, NULL);
            *found = status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR;
            return *found ? v : ItemNull;
        }
        *found = false;
        return ItemNull;
    }
    JsShapeSlotStatus status = js_own_shape_slot_status(obj, key, keylen, &v, NULL);
    *found = (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR);
    return *found ? v : ItemNull;
}

// =============================================================================
// Object.defineProperty — define a property on an object
// =============================================================================

static bool js_string_exotic_index_in_range(Item obj, String* key) {
    if (!key || key->len == 0 || key->len > 18) return false;
    bool all_digits = true;
    int64_t index = 0;
    for (int i = 0; i < (int)key->len; i++) {
        if (key->chars[i] < '0' || key->chars[i] > '9') {
            all_digits = false;
            break;
        }
        index = index * 10 + (key->chars[i] - '0');
    }
    if (!all_digits || (key->len > 1 && key->chars[0] == '0')) return false;
    bool primitive_found = false;
    Item primitive = js_map_shape_lookup_ext(obj.map, "__primitiveValue__", 18, &primitive_found);
    if (!primitive_found || get_type_id(primitive) != LMD_TYPE_STRING) return false;
    String* primitive_string = it2s(primitive);
    int64_t length = primitive_string
        ? js_string_utf16_length(primitive_string) : 0;
    return index >= 0 && index < length;
}

extern "C" Item js_object_define_property(Item obj, Item name, Item descriptor) {
    JS_ROOTS(roots,
        object_root, obj,
        name_root, name,
        descriptor_root, descriptor,
        result_root, ItemNull);
    MvpLmdRealmScope mvp_owner_scope(mvp_lmd_property_program(object_root.get()));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(object_root.get())) {
        name_root.set(mvp_lmd_property_key(name_root.get()));
        return item_is_error(name_root.get()) ? name_root.get() :
            mvp_lmd_define_property(object_root.get(), name_root.get(), descriptor_root.get());
    }
    obj = object_root.get();
    name = name_root.get();
    descriptor = descriptor_root.get();
    // Proxy [[DefineOwnProperty]] trap
    if (js_is_proxy(obj)) {
        // Proxy [[DefineOwnProperty]] observes Symbol keys by identity; only
        // ordinary targets canonicalize them to NameRecords (S#10.5.6).
        if (!js_key_is_symbol(name)) {
            JS_ASSIGN_OR_RETURN_INTO(name, js_to_property_key(name));
        }
        name_root.set(name);
        Item proxy_key = name_root.get();
        Item public_symbol = ItemNull;
        if (js_property_key_to_public_symbol(proxy_key, &public_symbol)) {
            proxy_key = public_symbol;
        }
        obj = object_root.get();
        descriptor = descriptor_root.get();
        Item proxy_result = ItemNull;
        if (js_dispatch_property_op(JS_EXOTIC_DEFINE_OWN, obj, 0, proxy_key,
                obj, descriptor_root.get(), ItemNull, false, &proxy_result)) {
            if (item_is_error(proxy_result)) return proxy_result;
            if (!js_is_truthy(proxy_result)) {
                return js_throw_type_error("Proxy defineProperty returned false");
            }
            return obj;
        }
        if (!js_is_truthy(proxy_result)) {
            return js_throw_type_error("Proxy defineProperty returned false");
        }
        return obj;
    }
    obj = object_root.get();
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "defineProperty"));
    if (obj.item == 0) return obj;
    JS_ASSIGN_OR_RETURN_INTO(name, js_to_property_key(name));
    name_root.set(name);
    obj = object_root.get();
    descriptor = descriptor_root.get();
    if (is_virtual_container_type_id(get_type_id(obj))) {
        Item host_result = ItemNull;
        // Host wrappers own arbitrary fields in their expando map, which the
        // ordinary shape path cannot observe through subsequent DOM reads.
        if (js_dispatch_property_op(JS_EXOTIC_DEFINE_OWN, obj, 0, name, obj,
                descriptor, ItemNull, false, &host_result)) {
            if (item_is_error(host_result)) return host_result;
            if (!js_is_truthy(host_result)) {
                return js_throw_type_error("Cannot define host object property");
            }
            return obj;
        }
    }
    if (get_type_id(obj) == LMD_TYPE_FUNC) {
        // DefineOwnProperty can create a user field without passing through
        // ordinary Set; preserve function metadata's creation order first.
        js_function_materialize_all_lazy_metadata_properties(object_root.get());
        obj = object_root.get();
        name = name_root.get();
        descriptor = descriptor_root.get();
    }
    bool regexp_virtual_define = false;
    String* regexp_define_name = NULL;
    if (get_type_id(obj) == LMD_TYPE_MAP && js_class_id(obj) == JS_CLASS_REGEXP &&
            get_type_id(name) == LMD_TYPE_STRING) {
        regexp_define_name = it2s(name);
        regexp_virtual_define = regexp_define_name &&
            js_regexp_virtual_prop_name(regexp_define_name->chars,
                (int)regexp_define_name->len) &&
            !js_regexp_virtual_property_is_overridden(
                obj, regexp_define_name->chars, (int)regexp_define_name->len);
    }
    if (js_is_ordinary_numeric_array(obj) && get_type_id(name) == LMD_TYPE_STRING) {
        String* property_name = it2s(name);
        uint32_t index = 0;
        bool is_length = property_name && property_name->len == 6 &&
            strncmp(property_name->chars, "length", 6) == 0;
        if (is_length || js_property_key_to_array_index(name, &index)) {
            // DefineOwnProperty needs descriptor storage and attribute bits;
            // promote before it can install those tagged-array invariants, while
            // named companion properties remain numeric-lane operations.
            if (!js_array_promote_numeric(obj)) return ItemError;
        }
    }
    obj = object_root.get();
    name = name_root.get();
    descriptor = descriptor_root.get();
    js_intrinsic_note_property_mutation(obj, name);
    obj = object_root.get();
    name = name_root.get();
    descriptor = descriptor_root.get();
    if (get_type_id(obj) == LMD_TYPE_MAP &&
            js_object_has_class(obj, JS_CLASS_TYPED_ARRAY)) {
        Item ta_result = ItemNull;
        if (js_dispatch_property_op(JS_EXOTIC_DEFINE_OWN, obj, 0, name,
                obj, descriptor_root.get(), ItemNull, false, &ta_result)) {
            if (item_is_error(ta_result)) return ta_result;
            if (!js_is_truthy(ta_result)) {
                return js_throw_type_error("Cannot define TypedArray integer-indexed property");
            }
            return obj;
        }
    }
    {
        if (get_type_id(obj) == LMD_TYPE_VMAP && js_promise_vmap_is(obj)) {
            Item promise_result = ItemNull;
            if (js_dispatch_property_op(JS_EXOTIC_DEFINE_OWN, obj, 0, name,
                    obj, descriptor_root.get(), ItemNull, false,
                    &promise_result)) {
                if (item_is_error(promise_result)) return promise_result;
                if (!js_is_truthy(promise_result)) {
                    return js_throw_type_error("Cannot define Promise property");
                }
                return obj;
            }
        }
    }

    if (get_type_id(obj) == LMD_TYPE_MAP && js_class_id(obj) == JS_CLASS_STRING) {
        JS_ASSIGN_OR_RETURN(prop_key, js_to_property_key(name));
        obj = object_root.get();
        name = name_root.get();
        descriptor = descriptor_root.get();
        if (get_type_id(prop_key) == LMD_TYPE_STRING && get_type_id(descriptor) == LMD_TYPE_MAP) {
            String* sk = it2s(prop_key);
            bool is_string_exotic_key = false;
            bool current_enumerable = false;
            if (sk && sk->len == 6 && strncmp(sk->chars, "length", 6) == 0) {
                is_string_exotic_key = true;
                current_enumerable = false;
            } else if (js_string_exotic_index_in_range(obj, sk)) {
                is_string_exotic_key = true;
                current_enumerable = true;
            }
            if (is_string_exotic_key) {
                bool reject = false;
                Item value_key = js_name_item("value", 5);
                Item writable_key = js_name_item("writable", 8);
                Item enumerable_key = js_name_item("enumerable", 10);
                Item configurable_key = js_name_item("configurable", 12);
                Item get_key = js_name_item("get", 3);
                Item set_key = js_name_item("set", 3);
                if (it2b(js_in(get_key, descriptor)) || it2b(js_in(set_key, descriptor))) reject = true;
                if (it2b(js_in(configurable_key, descriptor)) &&
                    js_is_truthy(js_get_key_default(descriptor, configurable_key))) reject = true;
                if (it2b(js_in(writable_key, descriptor)) &&
                    js_is_truthy(js_get_key_default(descriptor, writable_key))) reject = true;
                if (it2b(js_in(enumerable_key, descriptor))) {
                    bool desc_enum = js_is_truthy(js_get_key_default(descriptor, enumerable_key));
                    if (desc_enum != current_enumerable) reject = true;
                }
                if (it2b(js_in(value_key, descriptor))) {
                    Item new_value = js_get_key_default(descriptor, value_key);
                    Item cur_value = js_get_key_default(obj, prop_key);
                    if (!it2b(js_object_is(cur_value, new_value))) reject = true;
                }
                if (reject) {
                    JS_ASSIGN_OR_RETURN(rejection, js_define_property_reject_false_type_error("Cannot redefine property: string exotic"));
                    return obj;
                }
            }
        }
    }

    // v18l: Non-extensible check — cannot add new properties to non-extensible objects
    obj = object_root.get();
    name = name_root.get();
    descriptor = descriptor_root.get();
    TypeId obj_type = get_type_id(obj);
    if (obj_type == LMD_TYPE_MAP || js_is_js_array(obj)) {
        Item is_ext = js_object_is_extensible(obj);
        if (!js_is_truthy(is_ext)) {
            // Coerce name for property existence check
            JS_ASSIGN_OR_RETURN(check_name, js_to_property_key(name));
            bool has_existing = js_define_property_has_existing_own(obj, check_name);
            if (!has_existing) {
                // Phase-5D: legacy __get_<name> probe removed. js_has_own_property
                // already returns true for IS_ACCESSOR shape entries.
            return js_throw_type_error("Cannot define property, object is not extensible");
            }
        }
    }
    obj = object_root.get();
    name = name_root.get();
    descriptor = descriptor_root.get();

    int64_t argument_unmap_index = -1;
    Item argument_unmap_value = ItemNull;
    bool have_argument_unmap_value = false;
    if (get_type_id(obj) == LMD_TYPE_ARRAY && obj.array->is_js_arguments == 1 &&
        js_array_has_props(obj.array) && get_type_id(name) == LMD_TYPE_STRING &&
        get_type_id(descriptor) == LMD_TYPE_MAP) {
        String* str_name = it2s(name);
        int64_t arg_index = str_name ? js_parse_array_index(str_name->chars, (int)str_name->len) : -1;
        if (arg_index >= 0 && arg_index < obj.array->length) {
            argument_unmap_index = arg_index;
            argument_unmap_value = js_get_key_default(obj, name);
            have_argument_unmap_value = !item_is_error(argument_unmap_value);
        }
    }

    result_root.set(ValidateAndApplyPropertyDescriptor(object_root.get(),
        name_root.get(), descriptor_root.get()));
    obj = object_root.get();
    name = name_root.get();
    descriptor = descriptor_root.get();
    Item result = result_root.get();
    if (!item_is_error(result) && regexp_virtual_define && regexp_define_name) {
        js_regexp_mark_virtual_property_overridden(obj,
            regexp_define_name->chars, (int)regexp_define_name->len);
        Item value_key = js_name_item("value", 5);
        Item get_key = js_name_item("get", 3);
        Item set_key = js_name_item("set", 3);
        // A virtual RegExp flag is backed by an internal native slot, not an
        // ECMAScript own property. Initialize that slot only for a data
        // descriptor; writing undefined after an accessor install would leave
        // JSPD_IS_ACCESSOR pointing at a non-pair value (D3.4.7).
        if (!it2b(js_in(value_key, descriptor)) &&
                !it2b(js_in(get_key, descriptor)) &&
                !it2b(js_in(set_key, descriptor))) {
            // A new data property with no explicit value starts as undefined;
            // the native flag slot must not leak its internal default value.
            js_define_own_key_storage(obj, name, make_js_undefined());
        }
    }
    if (!item_is_error(result) && get_type_id(obj) == LMD_TYPE_ARRAY && obj.array->is_js_arguments == 1 &&
        js_array_has_props(obj.array) && get_type_id(name) == LMD_TYPE_STRING && get_type_id(descriptor) == LMD_TYPE_MAP) {
        String* str_name = it2s(name);
        int64_t arg_index = str_name ? js_parse_array_index(str_name->chars, (int)str_name->len) : -1;
        if (arg_index >= 0 && arg_index < obj.array->length) {
            bool writable_found = false;
            Item writable = js_map_shape_lookup_ext(descriptor.map, "writable", 8, &writable_found);
            bool getter_found = false, setter_found = false;
            js_map_shape_lookup_ext(descriptor.map, "get", 3, &getter_found);
            js_map_shape_lookup_ext(descriptor.map, "set", 3, &setter_found);
            if ((writable_found && !js_is_truthy(writable)) || getter_found || setter_found) {
                Item companion = {.map = js_array_props(obj.array)};
                char marker_key[64];
                snprintf(marker_key, sizeof(marker_key), "__arg_unmapped_%lld", (long long)arg_index);
                bool already_unmapped = false;
                Item existing_marker = js_map_shape_lookup_ext(companion.map, marker_key, (int)strlen(marker_key), &already_unmapped);
                bool was_mapped = !(already_unmapped && js_is_truthy(existing_marker));
                if (was_mapped && ((writable_found && !js_is_truthy(writable)) || getter_found || setter_found) &&
                    have_argument_unmap_value && argument_unmap_index == arg_index) {
                    bool value_found = false;
                    Item value = js_map_shape_lookup_ext(descriptor.map, "value", 5, &value_found);
                    if (!value_found || getter_found || setter_found) value = argument_unmap_value;
                    char value_key[64];
                    snprintf(value_key, sizeof(value_key), "__arg_value_%lld", (long long)arg_index);
                    js_set_key_default(companion, js_name_item(value_key, strlen(value_key)), value);
                }
                js_set_key_default(companion, js_name_item(marker_key, strlen(marker_key)),
                                (Item){.item = b2it(true)});
            }
        }
    }
    return result_root.get();
}

// =============================================================================
// Object.defineProperties — define multiple properties on an object
// =============================================================================

static void js_define_properties_cleanup(Item* desc_keys, Item* desc_objs) {
    if (desc_keys) {
        heap_unregister_gc_root_range((uint64_t*)desc_keys);
        mem_free(desc_keys);
    }
    if (desc_objs) {
        heap_unregister_gc_root_range((uint64_t*)desc_objs);
        mem_free(desc_objs);
    }
}

extern "C" Item js_object_define_properties(Item obj, Item props) {
    JS_ROOTS(roots,
        object_root, obj,
        properties_root, props,
        properties_object_root, props,
        keys_root, ItemNull,
        descriptor_root, ItemNull);
    JS_RETURN_IF_ERROR(js_require_object_type(obj, "defineProperties"));
    // ES spec §19.1.2.3 step 1: Let props be ? ToObject(Properties).
    // ToObject throws TypeError on null/undefined.
    TypeId pt = get_type_id(props);
    if (pt == LMD_TYPE_NULL || pt == LMD_TYPE_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    if (obj.item == 0) return obj;
    Item props_obj = props;
    if (pt != LMD_TYPE_MAP && pt != LMD_TYPE_ARRAY && pt != LMD_TYPE_FUNC &&
        pt != LMD_TYPE_ELEMENT &&
        pt != LMD_TYPE_VMAP) {
        props_obj = js_to_object(props);
        properties_object_root.set(props_obj);
        if (item_is_error(props_obj)) return props_obj;
        pt = get_type_id(props_obj);
    }
    if (pt != LMD_TYPE_MAP && pt != LMD_TYPE_ARRAY && pt != LMD_TYPE_FUNC &&
        pt != LMD_TYPE_ELEMENT &&
        pt != LMD_TYPE_VMAP) {
        return obj;
    }
    Item keys = js_reflect_own_keys(props_obj);
    keys_root.set(keys);
    // ObjectDefineProperties propagates own-key enumeration abrupt completion;
    // returning the target here converted a thrown proxy/key error into success.
    if (item_is_error(keys)) return keys;
    if (get_type_id(keys) != LMD_TYPE_ARRAY) return obj;
    int n = keys.array->length;
    if (n == 0) return obj;

    // J39-7: ES §19.1.2.3 ObjectDefineProperties is two-phase per spec:
    //   Phase 1 (step 4): for each key, fetch descObj (may invoke getter) and
    //     validate via ToPropertyDescriptor — collect into descriptors list.
    //   Phase 2 (step 5): for each (key, desc), DefinePropertyOrThrow.
    // If any ToPropertyDescriptor throws in phase 1, no defines happen.
    Item* desc_keys = (Item*)mem_calloc((size_t)n, sizeof(Item), MEM_CAT_JS_RUNTIME);
    Item* desc_objs = (Item*)mem_calloc((size_t)n, sizeof(Item), MEM_CAT_JS_RUNTIME);
    if (!desc_keys || !desc_objs) {
        if (desc_keys) mem_free(desc_keys);
        if (desc_objs) mem_free(desc_objs);
        return obj;
    }
    heap_register_gc_root_range((uint64_t*)desc_keys, n);
    heap_register_gc_root_range((uint64_t*)desc_objs, n);
    int desc_count = 0;
    for (int i = 0; i < n; i++) {
        Item key = keys.array->items[i];
        Item prop_desc = js_object_get_own_property_descriptor(props_obj, key);
        descriptor_root.set(prop_desc);
        if (item_is_error(prop_desc)) {
            js_define_properties_cleanup(desc_keys, desc_objs);
            return prop_desc;
        }
        if (get_type_id(prop_desc) == LMD_TYPE_UNDEFINED || get_type_id(prop_desc) == LMD_TYPE_NULL) {
            continue;
        }
        bool enumerable = false;
        if (get_type_id(prop_desc) == LMD_TYPE_MAP) {
            bool enum_found = false;
            Item enum_val = js_map_shape_lookup_ext(prop_desc.map, "enumerable", 10, &enum_found);
            enumerable = enum_found && js_is_truthy(enum_val);
        }
        if (!enumerable) continue;
        Item desc = js_get_key_default(props_obj, key);
        descriptor_root.set(desc);
        if (item_is_error(desc)) {
            js_define_properties_cleanup(desc_keys, desc_objs);
            return desc;
        }
        JsPropertyDescriptor tmp;
        Item descriptor_status = js_descriptor_from_object(desc, &tmp);
        if (item_is_error(descriptor_status)) {
            js_define_properties_cleanup(desc_keys, desc_objs);
            return descriptor_status; // ToPropertyDescriptor threw — abort before any define
        }
        desc_keys[desc_count] = key;
        desc_objs[desc_count] = desc;
        desc_count++;
    }
    for (int i = 0; i < desc_count; i++) {
        Item key = desc_keys[i];
        Item define_result = js_object_define_property(obj, key, desc_objs[i]);
        if (item_is_error(define_result)) {
            js_define_properties_cleanup(desc_keys, desc_objs);
            return define_result; // DefinePropertyOrThrow failure
        }
    }
    js_define_properties_cleanup(desc_keys, desc_objs);
    return obj;
}

// =============================================================================
// Array.isArray — check if value is an array
// =============================================================================

static Item js_unwrap_proxy_chain(Item value) {
    int depth = 0;
    while (js_is_proxy(value) && depth < 32) {
        JsProxyData* pd = js_get_proxy_data(value);
        if (!pd || pd->revoked) {
            return js_throw_type_error("Cannot perform operation on a revoked proxy");
        }
        value = (Item){.item = pd->target};
        depth++;
    }
    return value;
}

extern "C" Item js_array_is_array(Item value) {
    JS_ASSIGN_OR_RETURN(unwrapped, js_unwrap_proxy_chain(value));
    value = unwrapped;
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_MAP) {
        bool is_proto = false;
        Item proto_flag = js_map_shape_lookup_ext(value.map, "__is_proto__", 12, &is_proto);
        if (is_proto && js_is_truthy(proto_flag) && js_class_id(value) == JS_CLASS_ARRAY) {
            return (Item){.item = ITEM_TRUE};
        }
    }
    // Arguments exotic objects use LMD_TYPE_ARRAY internally but are not arrays per spec.
    // ARRAY_NUM is the physical packed representation of an ordinary Array and
    // must keep the same IsArray result until its identity-preserving promotion.
    if (type == LMD_TYPE_ARRAY && js_is_arguments_exotic_array(value)) return (Item){.item = ITEM_FALSE};
    return (Item){.item = js_is_js_array(value) ? ITEM_TRUE : ITEM_FALSE};
}

// =============================================================================
// Object.keys — return array of property names
// =============================================================================

// Object.getOwnPropertyNames — includes non-enumerable own properties
static bool js_get_string_wrapper_primitive(Map* map, String** primitive) {
    bool own_value = false;
    Item value = js_map_shape_lookup_ext(map, "__primitiveValue__", 18, &own_value);
    if (!own_value || get_type_id(value) != LMD_TYPE_STRING) return false;
    *primitive = it2s(value);
    return *primitive != NULL;
}

static Item js_append_string_wrapper_indices(Item result, int length) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> output(roots, result);
    for (int i = 0; i < length; i++) {
        String* name = js_property_index_name(i);
        if (!name) return ItemError;
        JS_RETURN_IF_ERROR(js_array_push(output.get(), (Item){.item = s2it(name)}));
    }
    return ItemNull;
}

static Item js_filter_own_keys_kind(Item keys, TypeId kind) {
    RootFrame roots(2);
    Rooted<Item> source(roots, keys), result(roots, ItemNull);
    JS_RETURN_IF_ERROR(source.get());
    result.set(js_array_new(0));
    for (int64_t i = 0, count = js_array_length(source.get()); i < count; i++) {
        Item key = js_elements_get_int(source.get(), i);
        if (get_type_id(key) == kind) JS_RETURN_IF_ERROR(js_array_push(result.get(), key));
    }
    return result.get();
}

extern "C" Item js_object_get_own_property_names(Item object) {
    JS_ROOTS(roots, object_root, object, result_root, ItemNull, names_root, ItemNull);
    MvpLmdRealmScope owner(mvp_lmd_property_program(object));
    // guest callables have their own ABI; native reflection must use their property owner.
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(object))
        return js_filter_own_keys_kind(js_reflect_own_keys(object), LMD_TYPE_STRING);

    Item exotic_result = ItemNull;
    if (js_dispatch_property_op(JS_EXOTIC_OWN_KEYS, object, 0, ItemNull,
            object, ItemNull, ItemNull, false, &exotic_result))
        return js_filter_own_keys_kind(exotic_result, LMD_TYPE_STRING);
    // ES6: ToObject for primitives
    TypeId ot = get_type_id(object);
    if (ot == LMD_TYPE_STRING) {
        String* str = it2s(object);
        int slen = str ? (int)str->len : 0;
        Item result = js_array_new(slen + 1);
        result_root.set(result);
        for (int i = 0; i < slen; i++) {
            String* name = js_property_index_name(i);
            if (!name) return ItemError;
            js_elements_set(result, (Item){.item = i2it(i)}, (Item){.item = s2it(name)});
        }
        js_elements_set(result, (Item){.item = i2it(slen)}, js_name_item("length", 6));
        return result;
    }
    if (ot == LMD_TYPE_INT || ot == LMD_TYPE_FLOAT || ot == LMD_TYPE_BOOL) {
        return js_array_new(0);
    }
    JS_RETURN_IF_ERROR(js_require_object_type(object, "getOwnPropertyNames"));
    if (js_is_resting_error(object)) {
        return js_error_own_property_names(object, false);
    }
    TypeId type = get_type_id(object);
    if (type == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(object)) {
        // indices + "length" + companion map custom properties
        int64_t len = object.array->length;
        // v26: use push approach to skip deleted sentinel elements
        Item result = js_array_new(0);
        result_root.set(result);
        int64_t dense_lim = len;
        int64_t dense_capacity = container_dense_capacity(object.array);
        if (dense_capacity < dense_lim) dense_lim = dense_capacity;
        for (int64_t i = 0; i < dense_lim; i++) {
            if (!js_array_own_dense_index(object, i, false)) continue;
            String* name = js_property_index_name(i);
            if (!name) return ItemError;
            js_array_push(result, (Item){.item = s2it(name)});
        }
        js_array_append_companion_keys(object, result, dense_lim, false, true);
        return result_root.get();
    }
    if (type == LMD_TYPE_FUNC) {
        JsFuncProps* fn_props = (JsFuncProps*)object.function;
        js_function_materialize_all_lazy_metadata_properties(
            object_root.get());
        fn_props = (JsFuncProps*)object_root.get().function;
        // Reflection observes the ordinary length/name descriptors before the
        // lazily created constructor prototype, preserving their key order.
        if (js_function_has_own_prototype(object_root.get())) {
            JS_ASSIGN_OR_RETURN(materialized, js_get_name_key(
                object_root.get(), "prototype", 9));
        }
        // D7.2.2: FUNC OwnPropertyKeys is the ordinary key order of its
        // backing shape; length, name, prototype, statics, and user fields do
        // not have a second synthetic enumeration source.
        return get_type_id(fn_props->properties_map) == LMD_TYPE_MAP
            ? js_object_get_own_property_names(fn_props->properties_map)
            : js_array_new(0);
    }
    if (type != LMD_TYPE_MAP && type != LMD_TYPE_FUNC) return js_array_new(0);
    Map* m = object.map;
    if (!m || !m->type) return js_array_new(0);

    // v25: String wrapper objects — character indices + "length"
    {
        if (js_class_id((Item){.map = m}) == JS_CLASS_STRING) {
                String* pv_s = NULL;
                if (js_get_string_wrapper_primitive(m, &pv_s)) {
                    int slen = (int)pv_s->len;
                    result_root.set(js_array_new(0));
                    JS_RETURN_IF_ERROR(js_append_string_wrapper_indices(result_root.get(), slen));
                    m = object_root.get().map;
                    // J39-7: also include any extra own properties added after construction.
                    // Per ES §10.4.3.4 [[OwnPropertyKeys]] of String exotic: integer-index
                    // properties up to length come first, then other own properties (which
                    // includes both extra numeric indices like str[5] and named properties
                    // added via defineProperty), then inherited "length" placeholder.
                    // Pass A: extra numeric indices >= slen, in numeric order.
                    // Pass B: named (non-numeric, non-internal) shape entries.
                    TypeMap* _tm = (TypeMap*)m->type;
                    // Collect extra integer indices from shape, sort ascending.
                    int extra_idx_count = 0;
                    int extra_idx_capacity = 8;
                    int* extra_idx = LAMBDA_ALLOCA(extra_idx_capacity, int);
                    {
                        ShapeEntry* se = _tm ? _tm->shape : NULL;
                        while (se) {
                            const char* s = se->name->str;
                            int len = (int)se->name->length;
                            if (len > 0 && len < 12 && s[0] >= '0' && s[0] <= '9') {
                                bool all_digit = true;
                                int v = 0;
                                for (int i = 0; i < len; i++) {
                                    if (s[i] < '0' || s[i] > '9') { all_digit = false; break; }
                                    v = v * 10 + (s[i] - '0');
                                }
                                if (all_digit && v >= slen) {
                                    JsShapeSlotStatus status = js_own_shape_slot_status(object_root.get(), s, len, NULL, NULL);
                                    if (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) {
                                        if (extra_idx_count >= extra_idx_capacity) {
                                            int new_cap = extra_idx_capacity * 2;
                                            int* nb = LAMBDA_ALLOCA(new_cap, int);
                                            memcpy(nb, extra_idx, extra_idx_count * sizeof(int));
                                            extra_idx = nb;
                                            extra_idx_capacity = new_cap;
                                        }
                                        extra_idx[extra_idx_count++] = v;
                                    }
                                }
                            }
                            se = typemap_next_field(_tm, se);
                        }
                    }
                    // simple insertion sort (small N)
                    for (int i = 1; i < extra_idx_count; i++) {
                        int v = extra_idx[i]; int j = i - 1;
                        while (j >= 0 && extra_idx[j] > v) { extra_idx[j+1] = extra_idx[j]; j--; }
                        extra_idx[j+1] = v;
                    }
                    for (int i = 0; i < extra_idx_count; i++) {
                        String* name = js_property_index_name(extra_idx[i]);
                        if (!name) return ItemError;
                        js_array_push(result_root.get(), (Item){.item = s2it(name)});
                    }
                    js_array_push(result_root.get(), js_name_item("length", 6));
                    // Pass B: named (non-numeric, non-internal) own properties.
                    {
                        ShapeEntry* se = _tm ? _tm->shape : NULL;
                        while (se) {
                            const char* s = se->name->str;
                            int len = (int)se->name->length;
                            bool skip = js_is_engine_internal_enumeration_key(s, len);
                            // skip "length" (already added) and numeric-only names
                            if (!skip && len == 6 && memcmp(s, "length", 6) == 0) skip = true;
                            if (!skip && len > 0 && s[0] >= '0' && s[0] <= '9') {
                                bool all_digit = true;
                                for (int i = 0; i < len; i++) {
                                    if (s[i] < '0' || s[i] > '9') { all_digit = false; break; }
                                }
                                if (all_digit) skip = true;
                            }
                            if (!skip) {
                                JsShapeSlotStatus status = js_own_shape_slot_status(object_root.get(), s, len, NULL, NULL);
                                if (status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR) skip = true;
                            }
                            if (!skip) {
                                js_array_push(result_root.get(), js_name_item(s, len));
                            }
                            se = typemap_next_field(_tm, se);
                        }
                    }
                    return result_root.get();
                }
        }
    }

    return js_map_own_string_keys(object, false);
}

// v20: helper — check if a property name is a valid ES array index (0..2^32-2)
// Returns the numeric index, or -1 if not a valid index
static int64_t js_parse_array_index(const char* s, int len) {
    uint32_t index = 0;
    return js_property_name_to_array_index(s, len, &index)
        ? (int64_t)index : -1;
}

static bool js_is_engine_internal_enumeration_key(const char* name, int name_len) {
    if (!name || name_len < 2 || name[0] != '_' || name[1] != '_') return false;
    if ((name_len == 9 && strncmp(name, "__proto__", 9) == 0) ||
        // Callable [[Prototype]] moved to an ordinary companion-map slot;
        // heterogeneous for-in walking must not expose that runtime key.
        (name_len == JS_INTERNAL_PROTO_KEY_LEN &&
            strncmp(name, JS_INTERNAL_PROTO_KEY, JS_INTERNAL_PROTO_KEY_LEN) == 0) ||
        // collection backing data is an internal slot, not a public own key;
        // exposing it lets generic object clones copy the native table pointer.
        (name_len == 4 && strncmp(name, "__cd", 4) == 0) ||
        (name_len == 15 && strncmp(name, "__source_text__", 15) == 0) ||
        (name_len == 18 && strncmp(name, "__primitiveValue__", 18) == 0) ||
        (name_len == 17 && strncmp(name, "__non_extensible__", 17) == 0) ||
        (name_len == 10 && strncmp(name, "__sealed__", 10) == 0) ||
        (name_len == 10 && strncmp(name, "__frozen__", 10) == 0) ||
        (name_len == 12 && strncmp(name, "__is_proto__", 12) == 0) ||
        // Math keeps its native state in an ordinary map slot; that
        // implementation slot must not enter Object.keys or descriptor enumeration.
        (name_len == 11 && strncmp(name, "__is_math__", 11) == 0) ||
        (name_len == 18 && strncmp(name, "__weakref_target__", 18) == 0) ||
        (name_len == 14 && strncmp(name, "__fr_cleanup__", 14) == 0) ||
        (name_len == 12 && strncmp(name, "__fr_cells__", 12) == 0)) {
        return true;
    }
    return false;
}

static bool js_shape_name_seen_before(const TypeMap* type, ShapeEntry* current, const char* name, int name_len) {
    for (ShapeEntry* entry = typemap_first_field(type); entry && entry != current;
            entry = typemap_next_field(type, entry))
        if (entry->name && (int)entry->name->length == name_len && memcmp(entry->name->str, name, (size_t)name_len) == 0) return true;
    return false;
}

static Item js_map_own_string_keys(Item object, bool enumerable_only) {
    JS_ROOTS(roots, object_root, object, result_root, js_array_new(0));
    Map* map = object_root.get().map;
    if (!map || !map->type) return result_root.get();
    TypeMap* type_map = (TypeMap*)map->type;
    bool is_regexp = js_class_id(object_root.get()) == JS_CLASS_REGEXP;
    bool skip_error_stack = enumerable_only &&
        js_class_id(object_root.get()) == JS_CLASS_ERROR;
    int entry_count = 0;
    FOR_EACH_MAP_FIELD(type_map, entry) {
        entry_count++;
    }
    int64_t* index_pairs = entry_count > 0
        ? (int64_t*)mem_alloc(sizeof(int64_t) * 2 * entry_count, MEM_CAT_JS_RUNTIME)
        : NULL;
    int index_count = 0;
    ShapeEntry* entry = type_map->shape;
    while (entry) {
        if (entry->key_kind != NAME_KEY_STRING || !entry->name) {
            entry = typemap_next_field(type_map, entry);
            continue;
        }
        const char* name = entry->name->str;
        int name_len = (int)entry->name->length;
        bool skip = js_is_engine_internal_enumeration_key(name, name_len) ||
            (is_regexp && js_regexp_virtual_prop_name(name, name_len)) ||
            (skip_error_stack && name_len == 5 && strncmp(name, "stack", 5) == 0);
        // repeated JSON names share one logical string slot; numeric shape
        // transitions remain distinct because integer-key order is observable.
        if (!skip && js_parse_array_index(name, name_len) < 0 &&
                js_shape_name_seen_before(type_map, entry, name, name_len)) {
            skip = true;
        }
        if (!skip) {
            JsShapeSlotStatus status = js_own_shape_slot_status(
                object_root.get(), name, name_len, NULL, NULL);
            skip = status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR;
        }
        if (!skip && enumerable_only &&
                !js_props_query_enumerable(map, entry, name, name_len)) {
            skip = true;
        }
        if (!skip && index_pairs) {
            int64_t index = js_parse_array_index(name, name_len);
            if (index >= 0) {
                index_pairs[index_count * 2 + 0] = index;
                index_pairs[index_count * 2 + 1] = (int64_t)(uintptr_t)entry;
                index_count++;
            }
        }
        entry = typemap_next_field(type_map, entry);
    }
    if (index_count > 1) {
        qsort(index_pairs, index_count, sizeof(int64_t) * 2, js_idx_pair_cmp);
    }
    for (int i = 0; i < index_count; i++) {
        ShapeEntry* index_entry = (ShapeEntry*)(uintptr_t)index_pairs[i * 2 + 1];
        const char* name = index_entry->name->str;
        int name_len = (int)index_entry->name->length;
        js_array_push(result_root.get(), js_name_item(name, name_len));
    }
    entry = type_map->shape;
    while (entry) {
        if (entry->key_kind != NAME_KEY_STRING || !entry->name) {
            entry = typemap_next_field(type_map, entry);
            continue;
        }
        const char* name = entry->name->str;
        int name_len = (int)entry->name->length;
        bool skip = js_is_engine_internal_enumeration_key(name, name_len) ||
            (is_regexp && js_regexp_virtual_prop_name(name, name_len)) ||
            js_parse_array_index(name, name_len) >= 0 ||
            (skip_error_stack && name_len == 5 && strncmp(name, "stack", 5) == 0);
        if (!skip && js_shape_name_seen_before(type_map, entry, name, name_len)) {
            skip = true;
        }
        if (!skip) {
            JsShapeSlotStatus status = js_own_shape_slot_status(
                object_root.get(), name, name_len, NULL, NULL);
            skip = status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR;
        }
        if (!skip && enumerable_only &&
                !js_props_query_enumerable(map, entry, name, name_len)) {
            skip = true;
        }
        if (!skip) {
            js_array_push(result_root.get(), js_name_item(name, name_len));
        }
        entry = typemap_next_field(type_map, entry);
    }
    if (index_pairs) mem_free(index_pairs);
    return result_root.get();
}

static bool js_property_key_to_public_symbol(Item key, Item* out_symbol) {
    if (js_key_is_symbol_c(key)) {
        *out_symbol = key;
        return true;
    }
    if (get_type_id(key) != LMD_TYPE_STRING) return false;
    String* key_str = it2s(key);
    if (!key_str) return false;
    return js_symbol_from_name_id(property_key_id(key_str), out_symbol);
}

static void js_collect_own_symbol_keys_from_map(Item result, Map* m) {
    if (!m || !m->type) return;
    TypeMap* tm = (TypeMap*)m->type;
    ShapeEntry* e = tm->shape;
    while (e) {
        if (e->name) {
            Item symbol = ItemNull;
            bool semantic_symbol = e->key_kind == NAME_KEY_SYMBOL &&
                js_symbol_from_name_id(e->name_id, &symbol);
            if (semantic_symbol) {
                Item map_item = (Item){.map = m};
                JsShapeSlotStatus status = js_own_shape_slot_status_name_id(
                    map_item, e->name_id, NULL, NULL);
                if (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) {
                    js_array_push(result, symbol);
                }
            }
        }
        e = typemap_next_field(tm, e);
    }
}

static Item js_filter_enumerable_own_keys(Item object, Item all_keys) {
    JS_ROOTS(roots, object_root, object, keys_root, all_keys, result_root, js_array_new(0));
    if (get_type_id(keys_root.get()) != LMD_TYPE_ARRAY) return keys_root.get();
    for (int64_t i = 0; i < js_array_length(keys_root.get()); i++) {
        Item key = js_elements_get_int(keys_root.get(), i);
        if (get_type_id(key) != LMD_TYPE_STRING) continue;
        Item descriptor = js_object_get_own_property_descriptor(
            object_root.get(), key);
        if (item_is_error(descriptor)) return descriptor;
        if (get_type_id(descriptor) != LMD_TYPE_MAP) continue;
        if (js_map_own_flag(
            descriptor.map, "enumerable", 10, false)) {
            js_array_push(result_root.get(), key);
        }
    }
    return result_root.get();
}


extern "C" Item js_object_keys(Item object) {
    // Proxy [[OwnKeys]] trap — returns enumerable string keys
    if (js_is_proxy(object)) {
        Item proxy_keys = ItemNull;
        if (!js_dispatch_property_op(JS_EXOTIC_OWN_KEYS, object, 0,
                ItemNull, object, ItemNull, ItemNull, false, &proxy_keys)) {
            return ItemError;
        }
        if (item_is_error(proxy_keys)) return proxy_keys;
        return js_filter_enumerable_own_keys(object, proxy_keys);
    }
    // ES6: ToObject for primitives
    TypeId ot = get_type_id(object);
    if (ot == LMD_TYPE_STRING) {
        String* str = it2s(object);
        int slen = str ? (int)str->len : 0;
        Item result = js_array_new(slen);
        for (int i = 0; i < slen; i++) {
            String* name = js_property_index_name(i);
            if (!name) return ItemError;
            js_elements_set(result, (Item){.item = i2it(i)}, (Item){.item = s2it(name)});
        }
        return result;
    }
    if (ot == LMD_TYPE_INT || ot == LMD_TYPE_FLOAT || ot == LMD_TYPE_BOOL) {
        return js_array_new(0);
    }
    JS_RETURN_IF_ERROR(js_require_object_type(object, "keys"));
    if (js_is_resting_error(object)) {
        // Standard Error fields are non-enumerable; ordinary Error fields are
        // stored in the carrier's backing Map and use its descriptor flags.
        Item properties = js_error_properties_map(object, false);
        return get_type_id(properties) == LMD_TYPE_MAP
            ? js_object_keys(properties) : js_array_new(0);
    }
    TypeId type = get_type_id(object);
    if (is_virtual_container_type_id(type)) {
        Item host_keys = ItemNull;
        if (!js_host_object_own_property_names(object, &host_keys) ||
                get_type_id(host_keys) != LMD_TYPE_ARRAY || !host_keys.array) {
            return js_array_new(0);
        }
        return js_filter_enumerable_own_keys(object, host_keys);
    }

    // Js55 P16: TypedArray integer-indexed properties are enumerable own
    // properties per ES2024 §10.4.5. Enumerate them in numeric order first,
    // then any custom (non-index, non-internal, enumerable) properties.
    if (type == LMD_TYPE_MAP && js_object_has_class(object, JS_CLASS_TYPED_ARRAY)) {
        int ta_len = js_typed_array_length(object);
        Item result = js_array_new(0);
        for (int i = 0; i < ta_len; i++) {
            String* name = js_property_index_name(i);
            if (!name) return ItemError;
            js_array_push(result, (Item){.item = s2it(name)});
        }
        Item custom_keys = js_typed_array_enumerable_custom_keys(object);
        if (get_type_id(custom_keys) == LMD_TYPE_ARRAY && custom_keys.array) {
            for (int i = 0; i < custom_keys.array->length; i++) {
                js_array_push(result, custom_keys.array->items[i]);
            }
        }
        return result;
    }

    // For arrays, return indices as string keys: ["0", "1", "2", ...]
    if (type == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(object)) {
        // D6.3/D6.4.3: array-key collection appends while allocation may
        // collect, so neither the source array nor the result snapshot may
        // live only in native locals during enumeration.
        JS_ROOTS(roots, object_root, object, result_root, js_array_new(0));
        int64_t len = object_root.get().array->length;
        // Limit iteration to logical dense storage; sparse entries are picked
        // up by the companion-map walk below and the owned tail is excluded.
        int64_t dense_lim = len;
        int64_t dense_capacity = container_dense_capacity(object_root.get().array);
        if (dense_capacity < dense_lim) dense_lim = dense_capacity;
        for (int64_t i = 0; i < dense_lim; i++) {
            if (!js_array_own_dense_index(object_root.get(), i, true)) continue;
            String* index_name = js_property_index_name(i);
            if (!index_name) return ItemError;
            Item key_str = (Item){.item = s2it(index_name)};
            js_array_push(result_root.get(), key_str);
        }
        int64_t sparse_hash_count = js_array_sparse_collect_indices(
            object_root.get(), dense_lim, object_root.get().array->length, NULL, 0);
        if (sparse_hash_count > 0) {
            int64_t* sparse_hash_indices =
                (int64_t*)mem_alloc((size_t)sparse_hash_count * sizeof(int64_t), MEM_CAT_JS_RUNTIME);
            if (sparse_hash_indices) {
                int64_t written = js_array_sparse_collect_indices(
                    object_root.get(), dense_lim, object_root.get().array->length,
                    sparse_hash_indices, sparse_hash_count);
                for (int64_t si = 0; si < written; si++) {
                    String* index_name = js_property_index_name(sparse_hash_indices[si]);
                    if (!index_name) return ItemError;
                    js_array_push(result_root.get(), (Item){.item = s2it(index_name)});
                }
                mem_free(sparse_hash_indices);
            }
        }
        js_array_append_companion_keys(object_root.get(), result_root.get(),
            dense_lim, true, false);
        return result_root.get();
    }

    // Functions: return enumerable properties from properties_map
    if (type == LMD_TYPE_FUNC) {
        JsFuncProps* fn_props = (JsFuncProps*)object.function;
        return get_type_id(fn_props->properties_map) == LMD_TYPE_MAP
            ? js_object_keys(fn_props->properties_map) : js_array_new(0);
    }

    if (type != LMD_TYPE_MAP) {
        return js_array_new(0);
    }

    Map* m = object.map;
    if (!m || !m->type) return js_array_new(0);

    // v25: String wrapper objects — enumerate character indices then non-internal properties
    {
        if (js_class_id((Item){.map = m}) == JS_CLASS_STRING) {
                JS_ROOTS(roots, object_root, object, result_root, ItemNull);
                String* pv_s = NULL;
                if (js_get_string_wrapper_primitive(m, &pv_s)) {
                    int slen = (int)pv_s->len;
                    result_root.set(js_array_new(0));
                    JS_RETURN_IF_ERROR(js_append_string_wrapper_indices(result_root.get(), slen));
                    m = object_root.get().map;
                    TypeMap* stm = (TypeMap*)m->type;
                    ShapeEntry* se = stm ? stm->shape : NULL;
                    while (se) {
                        const char* s = se->name->str;
                        int len = (int)se->name->length;
                        if (!js_is_engine_internal_enumeration_key(s, len)) {
                            JsShapeSlotStatus status = js_own_shape_slot_status(object_root.get(), s, len, NULL, NULL);
                            if ((status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) &&
                                js_props_query_enumerable(object_root.get().map, se, s, len)) {
                                int64_t idx = js_parse_array_index(s, len);
                                if (idx < 0 || idx >= slen) {
                                    js_array_push(result_root.get(), js_name_item(s, len));
                                }
                            }
                        }
                        se = typemap_next_field(stm, se);
                    }
                    return result_root.get();
                }
        }
    }

    return js_map_own_string_keys(object, true);
}

extern "C" Item js_typed_array_enumerable_custom_keys(Item object) {
    Item result = js_array_new(0);
    if (get_type_id(object) != LMD_TYPE_MAP ||
        !js_object_has_class(object, JS_CLASS_TYPED_ARRAY)) {
        return result;
    }

    int ta_len = js_typed_array_length(object);
    Map* m = object.map;
    TypeMap* tm = (TypeMap*)m->type;
    ShapeEntry* e = tm ? tm->shape : NULL;
    while (e) {
        const char* s = e->name->str;
        int slen = (int)e->name->length;
        if (!js_is_engine_internal_enumeration_key(s, slen)) {
            JsShapeSlotStatus status = js_own_shape_slot_status(object, s, slen, NULL, NULL);
            if ((status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) &&
                js_props_query_enumerable(m, e, s, slen)) {
                int64_t num_idx = js_parse_array_index(s, slen);
                if (num_idx < 0 || num_idx >= ta_len) {
                    js_array_push(result, js_name_item(s, slen));
                }
            }
        }
        e = typemap_next_field(tm, e);
    }
    return result;
}

// =============================================================================
// js_to_string_val — convert any value to string (returns Item)
// =============================================================================

struct JsForInSeenEntry {
    const char* name;
    int len;
};

static void js_for_in_seen_entry_set(JsForInSeenEntry* entry, const char* name, int len) {
    entry->name = name;
    entry->len = len;
}

static uint64_t js_for_in_seen_hash(const void* item, uint64_t s0, uint64_t s1) {
    const JsForInSeenEntry* entry = (const JsForInSeenEntry*)item;
    return hashmap_hash_lenstr(entry->name, (size_t)entry->len, s0, s1);
}

static int js_for_in_seen_compare(const void* a, const void* b, void*) {
    const JsForInSeenEntry* ea = (const JsForInSeenEntry*)a;
    const JsForInSeenEntry* eb = (const JsForInSeenEntry*)b;
    if (ea->len != eb->len) return ea->len - eb->len;
    return memcmp(ea->name, eb->name, (size_t)ea->len);
}

struct JsForInSeenMap {
    HashMap* map = hashmap_new(sizeof(JsForInSeenEntry), 64, 0, 0,
        js_for_in_seen_hash, js_for_in_seen_compare, NULL, NULL);
    ~JsForInSeenMap() { hashmap_free(map); }
};

static Item js_for_in_reflected_keys(Item object) {
    JS_ROOTS(roots, current_root, object, result_root, js_array_new(0),
        keys_root, ItemNull, key_root, ItemNull, descriptor_root, ItemNull,
        visited_root, js_array_new(0));
    JsForInSeenMap seen;
    if (!seen.map) return ItemError;
    while (current_root.get().item != ITEM_NULL &&
            get_type_id(current_root.get()) != LMD_TYPE_UNDEFINED) {
        keys_root.set(js_reflect_own_keys(current_root.get()));
        if (item_is_error(keys_root.get())) return keys_root.get();
        int64_t count = js_array_length(keys_root.get());
        for (int64_t i = 0; i < count; i++) {
            key_root.set(js_elements_get_int(keys_root.get(), i));
            if (get_type_id(key_root.get()) != LMD_TYPE_STRING) continue;
            String* key = it2s(key_root.get());
            JsForInSeenEntry entry = {key->chars, (int)key->len};
            if (hashmap_get(seen.map, &entry)) continue;
            descriptor_root.set(js_object_get_own_property_descriptor(
                current_root.get(), key_root.get()));
            if (item_is_error(descriptor_root.get())) return descriptor_root.get();
            if (get_type_id(descriptor_root.get()) == LMD_TYPE_UNDEFINED) continue;
            // non-enumerable keys shadow prototypes too; retain their strings
            // because Proxy-provided key arrays can die at the next level.
            js_array_push(visited_root.get(), key_root.get());
            hashmap_set(seen.map, &entry);
            JS_ASSIGN_OR_RETURN(enumerable, js_get_key_cstr(descriptor_root.get(), "enumerable"));
            if (js_is_truthy(enumerable)) js_array_push(result_root.get(), key_root.get());
        }
        current_root.set(js_get_prototype_of(current_root.get()));
        if (item_is_error(current_root.get())) return current_root.get();
    }
    return result_root.get();
}

// v17: for-in enumeration — walks prototype chain to collect all enumerable string keys
extern "C" Item js_for_in_keys(Item object) {
    TypeId type = get_type_id(object);

    // for-in over null/undefined: 0 iterations
    if (object.item == ItemNull.item || type == LMD_TYPE_UNDEFINED) {
        return js_array_new(0);
    }

    // for arrays: return indices as string keys (own only, same as before)
    if (type == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(object)) {
        return js_object_keys(object);
    }

    // reflection owns Proxy traps and projected function/host properties;
    // unwrapping a Proxy here silently bypassed its ownKeys oracle.
    if (type == LMD_TYPE_FUNC || is_virtual_container_type_id(type) || js_is_proxy(object)) {
        return js_for_in_reflected_keys(object);
    }

    // for non-map primitives (string, number, bool): coerce
    if (type == LMD_TYPE_STRING) {
        // enumerate string indices "0", "1", ... "length-1"
        String* s = it2s(object);
        int len = (int)s->len;
        Item result = js_array_new(len);
        for (int i = 0; i < len; i++) {
            String* index_name = js_property_index_name(i);
            if (!index_name) return ItemError;
            Item key_str = (Item){.item = s2it(index_name)};
            js_elements_set(result, (Item){.item = i2it(i)}, key_str);
        }
        return result;
    }

    if (type != LMD_TYPE_MAP) {
        return js_array_new(0);
    }

    // String exotic objects expose their character indices as enumerable own
    // properties even though the backing map only stores the primitive value.
    if (js_class_id(object) == JS_CLASS_STRING) {
        return js_object_keys(object);
    }

    RootFrame roots(5);
    Rooted<Item> object_root(roots, object);
    Rooted<Item> str_result_root(roots, js_array_new(0));
    Rooted<Item> current_root(roots, object_root.get());
    Rooted<Item> result_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    if (!roots.valid()) return ItemError;

    // walk prototype chain collecting enumerable string keys
    // use a simple seen-set via hashmap to deduplicate
    HashMap* seen = hashmap_new(sizeof(JsForInSeenEntry), 64, 0, 0,
        js_for_in_seen_hash, js_for_in_seen_compare, NULL, NULL);

    // v20: separate index keys and string keys for spec-compliant ordering
    int idx_cap = 16, idx_count = 0;
    int64_t* idx_vals = LAMBDA_ALLOCA(idx_cap, int64_t);

    // Js55 P16: TypedArray integer-indexed properties are enumerable own
    // properties per ES2024 §10.4.5 — seed the index pass with them so the
    // for-in loop yields "0", "1", ..., "length-1" before falling through
    // to shape and prototype enumeration. Marks them as seen so non-numeric
    // shape entries with collision names don't reappear.
    if (js_object_has_class(object, JS_CLASS_TYPED_ARRAY)) {
        int ta_len = js_typed_array_length(object);
        if (ta_len > idx_cap) {
            int new_cap = idx_cap;
            while (new_cap < ta_len) new_cap *= 2;
            int64_t* new_vals = LAMBDA_ALLOCA(new_cap, int64_t);
            idx_vals = new_vals;
            idx_cap = new_cap;
        }
        for (int i = 0; i < ta_len; i++) {
            int blen = 0;
            const char* buf = js_property_index_chars(i, &blen);
            if (!buf) return ItemError;
            idx_vals[idx_count] = i;
            idx_count++;
            JsForInSeenEntry probe;
            js_for_in_seen_entry_set(&probe, buf, blen);
            hashmap_set(seen, &probe);
        }
    }

    // ordinary prototype chains are acyclic; inherited keys have no arbitrary depth cutoff.
    while (current_root.get().item != ItemNull.item &&
            get_type_id(current_root.get()) == LMD_TYPE_MAP) {
        Map* m = current_root.get().map;
        if (m && m->type) {
            TypeMap* tm = (TypeMap*)m->type;
            ShapeEntry* e = tm->shape;
            while (e) {
                const char* s = e->name->str;
                int len = (int)e->name->length;

                // skip engine-internal marker properties.
                // 'constructor' is not unconditionally skipped here — its
                // enumerability is determined by the shape flags below
                // (default-set non-enumerable on class/object prototypes;
                //  user-defined static class fields override to enumerable).
                bool skip = false;
                if (js_is_engine_internal_enumeration_key(s, len)) {
                    skip = true;
                }

                if (!skip) {
                    // skip deleted properties
                    JsShapeSlotStatus status = js_own_shape_slot_status(
                        current_root.get(), s, len, NULL, NULL);
                    if (status != JS_SHAPE_SLOT_DATA && status != JS_SHAPE_SLOT_ACCESSOR) skip = true;
                }

                if (!skip) {
                    // For-in visited-name tracking sees all own string keys,
                    // including non-enumerable keys which shadow prototypes.
                    JsForInSeenEntry probe;
                    js_for_in_seen_entry_set(&probe, s, len);
                    const JsForInSeenEntry* existing = (const JsForInSeenEntry*)hashmap_get(seen, &probe);
                    if (!existing) {
                        hashmap_set(seen, &probe);
                        if (js_props_query_enumerable(m, e, s, len)) {
                            // v20: classify as index or string key
                            int64_t idx = js_parse_array_index(s, len);
                            if (idx >= 0 && idx_count < idx_cap) {
                                idx_vals[idx_count] = idx;
                                idx_count++;
                            } else {
                                // D6.3.3: heap_create_name and array growth are
                                // safepoints; keep the key and result rooted.
                                key_root.set((Item){.item = s2it(
                                    heap_create_name(s, len))});
                                js_array_push(str_result_root.get(), key_root.get());
                            }
                        }
                    }
                }
                e = typemap_next_field(tm, e);
            }
        }
        // Phase-5D: legacy __get_<name>/__set_<name> pass-2 scan removed.
        // Accessor properties use IS_ACCESSOR shape flag with bare-name
        // shape entries — pass 1 above already enumerates them.

        // walk up prototype chain
        current_root.set(js_get_prototype(current_root.get()));
    }

    hashmap_free(seen);

    // v20: sort index keys numerically (insertion sort, typically few)
    for (int i = 1; i < idx_count; i++) {
        int64_t iv = idx_vals[i];
        int j = i - 1;
        while (j >= 0 && idx_vals[j] > iv) {
            idx_vals[j + 1] = idx_vals[j];
            j--;
        }
        idx_vals[j + 1] = iv;
    }

    // Build final result: index keys first, then string keys
    int string_count = str_result_root.get().array->length;
    result_root.set(js_array_new(idx_count + string_count));
    result_root.get().array->length = 0;
    for (int i = 0; i < idx_count; i++) {
        String* index_name = js_property_index_name(idx_vals[i]);
        if (!index_name) return ItemError;
        key_root.set((Item){.item = s2it(index_name)});
        array_push(result_root.get().array, key_root.get());
    }
    for (int i = 0; i < string_count; i++) {
        key_root.set(str_result_root.get().array->items[i]);
        array_push(result_root.get().array, key_root.get());
    }

    return result_root.get();
}

typedef enum JsOwnEnumerability {
    JS_OWN_ENUMERABILITY_UNSUPPORTED,
    JS_OWN_ENUMERABILITY_ABSENT,
    JS_OWN_ENUMERABILITY_PRESENT,
} JsOwnEnumerability;

// Reads the same companion/shape authority used by descriptor construction,
// but avoids creating a descriptor object when callers only need one bit.
// Arrays are admitted only when their dense storage is ordinary; arguments,
// numeric arrays, proxies, and class-specific virtual properties retain the
// complete descriptor path below.
static JsOwnEnumerability js_own_enumerability_inspect(Item object, Item key,
        bool* out_enumerable) {
    if (out_enumerable) *out_enumerable = false;
    if (get_type_id(key) != LMD_TYPE_STRING || js_is_proxy(object)) {
        return JS_OWN_ENUMERABILITY_UNSUPPORTED;
    }
    String* name = it2s(key);
    if (!name || name->len > (uint32_t)INT_MAX) {
        return JS_OWN_ENUMERABILITY_UNSUPPORTED;
    }

    TypeId type = get_type_id(object);
    if (type == LMD_TYPE_ARRAY && !js_is_arguments_exotic_array(object)) {
        if (name->len == 6 && memcmp(name->chars, "length", 6) == 0) {
            return JS_OWN_ENUMERABILITY_PRESENT;
        }
        uint32_t index = 0;
        Array* array = object.array;
        if (js_property_key_to_array_index(key, &index)) {
            // A non-dense index can be sparse or companion-owned. Let the
            // complete descriptor path distinguish those observable cases.
            if (!array || (int64_t)index >= array->length ||
                    (int64_t)index >= container_dense_capacity(array) ||
                    !array->items ||
                    array->items[index].item == JS_DELETED_SENTINEL_VAL) {
                return JS_OWN_ENUMERABILITY_UNSUPPORTED;
            }
            ShapeEntry* entry = js_find_shape_entry(object, name->chars,
                (int)name->len);
            // An accessor can shadow a dense index, so its public descriptor
            // must remain the authority for the enumerability decision.
            if (entry && jspd_is_accessor(entry)) {
                return JS_OWN_ENUMERABILITY_UNSUPPORTED;
            }
            if (out_enumerable) {
                *out_enumerable = js_props_query_enumerable(
                    js_array_props(array), entry, name->chars, (int)name->len);
            }
            return JS_OWN_ENUMERABILITY_PRESENT;
        }

        if (!array || !js_array_has_props(array)) {
            return JS_OWN_ENUMERABILITY_ABSENT;
        }
        Item props = (Item){.map = js_array_props(array)};
        ShapeEntry* entry = NULL;
        JsShapeSlotStatus status = js_own_shape_slot_status(props,
            name->chars, (int)name->len, NULL, &entry);
        if (status == JS_SHAPE_SLOT_ACCESSOR) {
            return JS_OWN_ENUMERABILITY_UNSUPPORTED;
        }
        if (status != JS_SHAPE_SLOT_DATA) {
            return JS_OWN_ENUMERABILITY_ABSENT;
        }
        if (out_enumerable) {
            *out_enumerable = js_props_query_enumerable(
                props.map, entry, name->chars, (int)name->len);
        }
        return JS_OWN_ENUMERABILITY_PRESENT;
    }

    if (type != LMD_TYPE_MAP) return JS_OWN_ENUMERABILITY_UNSUPPORTED;
    JsClass cls = js_class_id(object);
    if (cls == JS_CLASS_STRING || cls == JS_CLASS_ERROR ||
            cls == JS_CLASS_REGEXP || cls == JS_CLASS_TYPED_ARRAY ||
            (name->len == 9 && memcmp(name->chars, "__proto__", 9) == 0)) {
        return JS_OWN_ENUMERABILITY_UNSUPPORTED;
    }
    JsPropertyDescriptor descriptor = {};
    if (!js_get_own_property_descriptor(object, name->chars,
            (int)name->len, &descriptor)) {
        return JS_OWN_ENUMERABILITY_ABSENT;
    }
    if (out_enumerable) {
        *out_enumerable = (descriptor.flags & JS_PD_HAS_ENUMERABLE)
            ? (descriptor.flags & JS_PD_ENUMERABLE) != 0 : true;
    }
    return JS_OWN_ENUMERABILITY_PRESENT;
}

extern "C" Item js_for_in_key_is_live_with_ops(Item object, Item key,
        const JsForInOps* ops) {
    RootFrame roots(4);
    Rooted<Item> object_root(roots, object);
    Rooted<Item> key_root(roots, key);
    Rooted<Item> current_root(roots, ItemNull);
    Rooted<Item> desc_root(roots, ItemNull);
    if (!roots.valid()) return ItemError;

    TypeId key_type = get_type_id(key_root.get());
    // host policies receive string keys from their own internal enumeration snapshot.
    if (!ops && key_type != LMD_TYPE_STRING && key_type != LMD_TYPE_SYMBOL) {
        key_root.set(js_to_property_key(key_root.get()));
        if (item_is_error(key_root.get())) return key_root.get();
        key_type = get_type_id(key_root.get());
    }
    if (key_type != LMD_TYPE_STRING) return (Item){.item = ITEM_FALSE};

    TypeId object_type = get_type_id(object_root.get());
    if (object_root.get().item == ItemNull.item || object_type == LMD_TYPE_UNDEFINED)
        return (Item){.item = ITEM_FALSE};
    object_root.set(ops ? ops->to_object(object_root.get()) : js_to_object(object_root.get()));
    if (item_is_error(object_root.get())) return object_root.get();

    current_root.set(object_root.get());
    while (current_root.get().item != ItemNull.item) {
        TypeId current_type = get_type_id(current_root.get());
        if (ops) {
            desc_root.set(ops->own_enumerability(current_root.get(), key_root.get()));
            if (item_is_error(desc_root.get())) return desc_root.get();
            if (desc_root.get().item != ITEM_JS_UNDEFINED) return desc_root.get();
        } else {
            if (current_type != LMD_TYPE_MAP && !js_is_js_array(current_root.get()) &&
                    current_type != LMD_TYPE_FUNC && current_type != LMD_TYPE_ELEMENT &&
                    !is_virtual_container_type_id(current_type)) break;
            // preserve the ordinary shape fast path without allocating a descriptor.
            bool enumerable = false;
            JsOwnEnumerability inspection = js_own_enumerability_inspect(
                current_root.get(), key_root.get(), &enumerable);
            js_opt_trace_record(JS_OPT_OWN_ENUMERABILITY_INSPECT,
                JS_OPT_REASON_NONE, inspection == JS_OWN_ENUMERABILITY_UNSUPPORTED
                    ? JS_OPT_OUTCOME_FALLBACK : JS_OPT_OUTCOME_TAKEN);
            if (inspection == JS_OWN_ENUMERABILITY_PRESENT)
                return (Item){.item = enumerable ? ITEM_TRUE : ITEM_FALSE};
            if (inspection == JS_OWN_ENUMERABILITY_UNSUPPORTED) {
                desc_root.set(js_object_get_own_property_descriptor(
                    current_root.get(), key_root.get()));
                if (item_is_error(desc_root.get())) return desc_root.get();
                if (desc_root.get().item != ITEM_JS_UNDEFINED &&
                        desc_root.get().item != ItemNull.item) {
                    Item enumerable = js_get_key_cstr(desc_root.get(), "enumerable");
                    if (item_is_error(enumerable)) return enumerable;
                    return (Item){.item = js_is_truthy(enumerable) ? ITEM_TRUE : ITEM_FALSE};
                }
            }
        }
        // proxy failures must remain abrupt; an absent own key continues up the chain.
        current_root.set(ops ? ops->prototype(current_root.get())
            : (current_type == LMD_TYPE_FUNC || is_virtual_container_type_id(current_type) ||
                js_is_proxy(current_root.get()))
                ? js_get_prototype_of(current_root.get()) : js_get_prototype(current_root.get()));
        if (item_is_error(current_root.get())) return current_root.get();
    }
    return (Item){.item = ITEM_FALSE};
}

extern "C" bool js_for_in_key_is_live(Item object, Item key) {
    Item live = js_for_in_key_is_live_with_ops(object, key, NULL);
    return !item_is_error(live) && js_is_truthy(live);
}

extern "C" Item js_object_get_own_property_symbols(Item object) {
    JS_ROOTS(roots, object_root, object, result_root, ItemNull);
    MvpLmdRealmScope owner(mvp_lmd_property_program(object));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(object))
        return js_filter_own_keys_kind(js_reflect_own_keys(object), LMD_TYPE_SYMBOL);
    TypeId object_type = get_type_id(object);
    if (object_type == LMD_TYPE_NULL || object_type == LMD_TYPE_UNDEFINED ||
        object.item == ITEM_NULL || object.item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    Item exotic_keys = ItemNull;
    if (js_dispatch_property_op(JS_EXOTIC_OWN_KEYS, object, 0, ItemNull,
            object, ItemNull, ItemNull, false, &exotic_keys))
        return js_filter_own_keys_kind(exotic_keys, LMD_TYPE_SYMBOL);

    Item object_value = object;
    if (object_type != LMD_TYPE_MAP && !js_is_js_array(object) &&
        object_type != LMD_TYPE_FUNC && object_type != LMD_TYPE_ELEMENT) {
        object_value = js_to_object(object);
        object_type = get_type_id(object_value);
    }

    object_root.set(object_value);
    Item result_arr = js_array_new(0);
    result_root.set(result_arr);

    if (js_is_proxy(object_value)) {
        return js_filter_own_keys_kind(js_reflect_own_keys(object_value), LMD_TYPE_SYMBOL);
    }

    if (js_is_js_array(object_value)) {
        js_collect_own_symbol_keys_from_map(result_arr, js_array_props_map(object_value.array));
        return result_arr;
    }

    if (object_type == LMD_TYPE_FUNC) {
        JsFuncProps* fn_props = (JsFuncProps*)object_value.function;
        if (fn_props->properties_map.item != 0 &&
            get_type_id(fn_props->properties_map) == LMD_TYPE_MAP) {
            js_collect_own_symbol_keys_from_map(result_arr, fn_props->properties_map.map);
        }
        return result_arr;
    }

    if (object_type == LMD_TYPE_MAP) {
        js_collect_own_symbol_keys_from_map(result_arr, object_value.map);
    }

    return result_arr;
}

extern "C" Item js_to_string_val(Item value) {
    // String(Symbol()) is allowed — explicit conversion (ES spec 19.1.1)
    if (js_key_is_symbol(value)) {
        return js_symbol_to_string(value);
    }
    return js_to_string(value);
}

// =============================================================================
// Object.values — return array of property values
// =============================================================================

static Item js_object_collect_enumerable_own(Item object, bool entries) {
    RootFrame roots(7);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, object), keys(roots, ItemNull), result(roots, ItemNull);
    Rooted<Item> key(roots, ItemNull), value(roots, ItemNull), descriptor(roots, ItemNull);
    Rooted<Item> pair(roots, ItemNull);
    // enumerable own properties snapshot keys, then recheck each descriptor.
    // Getters and Proxy traps may collect every temporary in this traversal.
    owner.set(js_to_object(owner.get()));
    JS_RETURN_IF_ERROR(owner.get());
    keys.set(js_reflect_own_keys(owner.get()));
    JS_RETURN_IF_ERROR(keys.get());
    int64_t length = js_array_length(keys.get());
    result.set(js_array_new(0));
    for (int64_t index = 0; index < length; index++) {
        key.set(js_elements_get_int(keys.get(), index));
        if (js_key_is_symbol_c(key.get())) continue;
        bool enumerable = false;
        JsOwnEnumerability inspection = js_own_enumerability_inspect(owner.get(),
            key.get(), &enumerable);
        if (inspection == JS_OWN_ENUMERABILITY_PRESENT) {
            js_opt_trace_record(JS_OPT_OWN_ENUMERABILITY_INSPECT,
                JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
            if (!enumerable) continue;
        } else if (inspection == JS_OWN_ENUMERABILITY_ABSENT) {
            js_opt_trace_record(JS_OPT_OWN_ENUMERABILITY_INSPECT,
                JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
            continue;
        } else {
            js_opt_trace_record(JS_OPT_OWN_ENUMERABILITY_INSPECT,
                JS_OPT_REASON_NONE, JS_OPT_OUTCOME_FALLBACK);
            descriptor.set(js_object_get_own_property_descriptor(owner.get(), key.get()));
            JS_RETURN_IF_ERROR(descriptor.get());
            if (get_type_id(descriptor.get()) != LMD_TYPE_MAP) continue;
            bool found = false;
            Item flag = js_map_shape_lookup_ext(descriptor.get().map, "enumerable", 10, &found);
            if (!found || !js_is_truthy(flag)) continue;
        }
        value.set(js_get_reference(owner.get(), key.get()));
        JS_RETURN_IF_ERROR(value.get());
        if (entries) {
            pair.set(js_array_new(2));
            JS_RETURN_IF_ERROR(js_elements_set_int(pair.get(), 0, key.get()));
            JS_RETURN_IF_ERROR(js_elements_set_int(pair.get(), 1, value.get()));
        }
        JS_RETURN_IF_ERROR(js_array_push(result.get(), entries ? pair.get() : value.get()));
    }
    return result.get();
}

JS_FORWARD_ITEM(js_object_values, (Item object), js_object_collect_enumerable_own, (object, false))
JS_FORWARD_ITEM(js_object_entries, (Item object), js_object_collect_enumerable_own, (object, true))

// =============================================================================
// Object.fromEntries(iterable) — create object from [key, value] pairs
// =============================================================================

Item js_object_from_entries_with_ops(Item iterable, const JsGroupByOps* properties,
        const JsCollectionOps* supplied) {
    const JsCollectionOps* ops = supplied ? supplied : &js_collection_default_ops;
    RootFrame roots(6);
    if (!roots.valid()) return ItemError;
    Rooted<Item> input(roots, iterable), result(roots, properties->create()), iterator(roots, ItemNull),
        entry(roots, ItemNull), key(roots, ItemNull), value(roots, ItemNull);
    if (item_is_error(result.get())) return result.get();
    iterator.set(ops->iterator(input.get()));
    if (item_is_error(iterator.get())) return iterator.get();
    uint64_t homes[2] = {};
    while (true) {
        entry.set(ops->step(iterator.get()));
        if (item_is_error(entry.get())) return entry.get();
        if (entry.get().item == JS_ITER_DONE_SENTINEL) return result.get();
        if (!ops->is_object(entry.get()))
            return ops->close(iterator.get(), ops->error(false, "Iterator value is not an entry object"));
        key.set(lambda_item_adopt_scalar_home(ops->get(entry.get(), "0"), &homes[0]));
        if (item_is_error(key.get())) return ops->close(iterator.get(), key.get());
        value.set(lambda_item_adopt_scalar_home(ops->get(entry.get(), "1"), &homes[1]));
        if (item_is_error(value.get())) return ops->close(iterator.get(), value.get());
        key.set(properties->key_of(key.get()));
        if (item_is_error(key.get())) return ops->close(iterator.get(), key.get());
        Item status = properties->put(result.get(), key.get(), value.get());
        if (item_is_error(status)) return ops->close(iterator.get(), status);
    }
}
extern "C" Item js_object_from_entries(Item iterable) {
    static const JsGroupByOps properties = {
        NULL, js_create_data_property, js_to_property_key, js_new_object, NULL, NULL
    };
    return js_object_from_entries_with_ops(iterable, &properties, NULL);
}

// =============================================================================
// Object.groupBy(items, callbackFn) — groups items into plain object by key
// =============================================================================


// Object.groupBy and Map.groupBy walk the iterable identically and differ only
// in how a group is addressed: Object keys through ToPropertyKey into a
// null-prototype object, Map uses the callback's key value as-is.
Item js_group_by_with_ops(Item items, Item callback, const JsGroupByOps* groups,
        const JsCollectionOps* supplied_ops) {
    const JsCollectionOps* ops = supplied_ops ? supplied_ops : &js_collection_default_ops;
    RootFrame roots(7);
    if (!roots.valid()) return ItemError;
    Rooted<Item> input(roots, items), function(roots, callback), result(roots, ItemNull),
        iterator(roots, ItemNull), element(roots, ItemNull), key(roots, ItemNull), group(roots, ItemNull);
    if (input.get().item == ITEM_NULL || input.get().item == ITEM_JS_UNDEFINED)
        return ops->error(false, "groupBy input is null or undefined");
    if (!ops->is_callable(function.get())) return ops->error(false, "groupBy callback is not callable");
    result.set(groups->create());
    if (item_is_error(result.get())) return result.get();
    iterator.set(ops->iterator(input.get()));
    if (item_is_error(iterator.get())) return iterator.get();
    uint64_t homes[2] = {};
    for (int64_t index = 0;; index++) {
        if (index >= INT53_MAX) return ops->close(iterator.get(), ops->error(false, "groupBy index exceeds safe integer range"));
        element.set(lambda_item_adopt_scalar_home(ops->step(iterator.get()), &homes[0]));
        if (item_is_error(element.get())) return element.get();
        if (element.get().item == JS_ITER_DONE_SENTINEL) return result.get();
        Item arguments[] = {element.get(), Item{.item = i2it(index)}};
        key.set(lambda_item_adopt_scalar_home(ops->call(function.get(), make_js_undefined(), arguments, 2), &homes[1]));
        if (item_is_error(key.get())) return ops->close(iterator.get(), key.get());
        key.set(lambda_item_adopt_scalar_home(groups->key_of(key.get()), &homes[1]));
        if (item_is_error(key.get())) return ops->close(iterator.get(), key.get());
        group.set(groups->find(result.get(), key.get()));
        if (item_is_error(group.get())) return ops->close(iterator.get(), group.get());
        if (group.get().item == ITEM_NULL) {
            group.set(groups->new_array());
            if (item_is_error(group.get())) return ops->close(iterator.get(), group.get());
            Item stored = groups->put(result.get(), key.get(), group.get());
            if (item_is_error(stored)) return ops->close(iterator.get(), stored);
        }
        Item appended = groups->append(group.get(), element.get());
        if (item_is_error(appended)) return ops->close(iterator.get(), appended);
    }
}

static Item js_group_by_object_find(Item result, Item key) {
    // The null-prototype result has own data groups; the property kernel also
    // preserves Symbol identity instead of reducing its key to description text.
    JS_ASSIGN_OR_RETURN(group, js_get_key_default(result, key));
    return group.item == ITEM_JS_UNDEFINED ? ItemNull : group;
}
JS_FORWARD_STATIC_ITEM(js_group_by_object_put, (Item result, Item key, Item group),
    js_create_data_property, (result, key, group))

// Object.groupBy preserves a Symbol returned from ToPropertyKey until the
// ordinary object lookup/store boundary.
static Item js_group_by_object_key(Item raw_key) {
    JS_ASSIGN_OR_RETURN(key, js_to_property_key(raw_key));
    return (get_type_id(key) == LMD_TYPE_STRING || js_key_is_symbol(key))
        ? key : ItemNull;
}

extern "C" Item js_object_group_by(Item items, Item callback) {
    static const JsGroupByOps ops = {
        js_group_by_object_find, js_group_by_object_put, js_group_by_object_key,
        []() { return js_object_create(ItemNull); }, []() { return js_array_new(0); }, js_array_push
    };
    // null-prototype result object per spec
    return js_group_by_with_ops(items, callback, &ops, NULL);
}

// Map.groupBy addresses groups through the collection methods: 2=has, 1=get,
// 0=set.
static Item js_group_by_map_find(Item result, Item key) {
    JS_ASSIGN_OR_RETURN(has, js_collection_method(result, 2, key, ItemNull));
    if (!it2b(has)) return ItemNull;
    return js_collection_method(result, 1, key, ItemNull);
}
JS_FORWARD_STATIC_ITEM(js_group_by_map_put, (Item result, Item key, Item group),
    js_collection_method, (result, 0, key, group))
static Item js_group_by_map_key(Item raw_key) { return raw_key; }

extern "C" Item js_map_group_by(Item items, Item callback) {
    static const JsGroupByOps ops = {
        js_group_by_map_find, js_group_by_map_put, js_group_by_map_key,
        js_map_collection_new, []() { return js_array_new(0); }, js_array_push
    };
    return js_group_by_with_ops(items, callback, &ops, NULL);
}

// =============================================================================
// Object.is(value1, value2) — SameValue comparison (handles NaN, +0/-0)
// =============================================================================

extern "C" Item js_object_is(Item left, Item right) {
    if (left.item == right.item) return (Item){.item = b2it(true)};

    TypeId left_type = get_type_id(left);
    TypeId right_type = get_type_id(right);

    bool left_is_num = (left_type == LMD_TYPE_INT || left_type == LMD_TYPE_FLOAT ||
                        left_type == LMD_TYPE_NUM_SIZED);
    bool right_is_num = (right_type == LMD_TYPE_INT || right_type == LMD_TYPE_FLOAT ||
                         right_type == LMD_TYPE_NUM_SIZED);
    if (left_is_num && right_is_num) {
        // JS Numbers are boxed FLOAT Items after the number-model migration.
        double l = js_get_number(left);
        double r = js_get_number(right);
        // Object.is(NaN, NaN) → true (unlike ===)
        if (isnan(l) && isnan(r)) return (Item){.item = b2it(true)};
        if (isnan(l) || isnan(r)) return (Item){.item = b2it(false)};
        // Object.is(+0, -0) → false (unlike ===)
        if (l == 0.0 && r == 0.0) {
            return (Item){.item = b2it(signbit(l) == signbit(r))};
        }
        return (Item){.item = b2it(l == r)};
    }

    // Fall back to strict equality for non-numeric types
    return js_strict_equal(left, right);
}

#if JS_TEST262_FAST_PATHS
static bool js_test262_item_to_uint32(Item item, uint32_t* out) {
    uint32_t value = 0;
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT) {
        value = (uint32_t)it2i(item);
    } else if (type == LMD_TYPE_INT64) {
        value = (uint32_t)it2l(item);
    } else {
        Item num_item = js_to_number(item);
        if (item_is_error(num_item)) return false;
        double d = js_get_number(num_item);
        if (!isnan(d) && !isinf(d) && d != 0.0) {
            double integral = d < 0 ? ceil(d) : floor(d);
            double mod = fmod(integral, 4294967296.0);
            if (mod < 0) mod += 4294967296.0;
            value = (uint32_t)mod;
        }
    }
    *out = value;
    return true;
}

extern "C" Item js_test262_decimal_to_percent_hex_string(Item n_item) {
    uint32_t n = 0;
    if (!js_test262_item_to_uint32(n_item, &n)) return ItemNull;
    uint32_t byte = n & 0xFF;
    // These strings survive hot-batch resets; store them in the context root
    // range so a later collection cannot turn the 256-entry table into stale Items.
    bool cache_rooted = js_global_string_caches_ensure_roots();
    Item* cached = js_runtime_state.string_caches->test262_percent_hex;
    if (cache_rooted && cached[byte].item) return cached[byte];
    char buf[3];
    buf[0] = '%';
    buf[1] = hex_encode_nibble_upper((byte >> 4) & 0xF);
    buf[2] = hex_encode_nibble_upper(byte & 0xF);
    Item result = js_make_small_string(buf, 3, true);
    if (cache_rooted) cached[byte] = result;
    return result;
}




// =============================================================================
// Native assert.sameValue / assert.notSameValue for test262 batch mode
// =============================================================================
// These bypass the JS-level assert.sameValue/notSameValue, avoiding:
//   - full JS function dispatch overhead (property lookup, args array, etc.)
//   - string concatenation for error messages on the hot (passing) path
// The transpiler intercepts assert.sameValue(a,b,msg) calls and emits direct
// calls to these C++ functions instead.

// helper: build error message string for assert.sameValue/notSameValue
static Item assert_build_error_msg(Item actual, Item expected, Item message, bool same) {

    Item actual_str = js_to_string_val(actual);
    Item expected_str = js_to_string_val(expected);
    String* a_s = it2s(actual_str);
    String* e_s = it2s(expected_str);
    const char* a_chars = a_s ? a_s->chars : "undefined";
    int a_len = a_s ? (int)a_s->len : 9;
    const char* e_chars = e_s ? e_s->chars : "undefined";
    int e_len = e_s ? (int)e_s->len : 9;

    // format: "[<message> ]Expected SameValue(«<actual>», «<expected>») to be true/false"
    const char* tail = same ? "\xC2\xBB) to be true" : "\xC2\xBB) to be false";
    const char* mid = "\xC2\xBB, \xC2\xAB";
    const char* head = "Expected SameValue(\xC2\xAB";

    // get optional message prefix
    const char* msg_chars = NULL;
    int msg_len = 0;
    if (get_type_id(message) == LMD_TYPE_STRING) {
        String* m_s = it2s(message);
        if (m_s && m_s->len > 0) { msg_chars = m_s->chars; msg_len = (int)m_s->len; }
    }

    int total = msg_len + (msg_len > 0 ? 1 : 0) + (int)strlen(head) + a_len +
                (int)strlen(mid) + e_len + (int)strlen(tail) + 1;
    char* buf = (char*)mem_alloc(total, MEM_CAT_JS_RUNTIME);
    int pos = 0;
    if (msg_chars) {
        memcpy(buf + pos, msg_chars, msg_len); pos += msg_len;
        buf[pos++] = ' ';
    }
    int hlen = (int)strlen(head);
    memcpy(buf + pos, head, hlen); pos += hlen;
    memcpy(buf + pos, a_chars, a_len); pos += a_len;
    int mlen = (int)strlen(mid);
    memcpy(buf + pos, mid, mlen); pos += mlen;
    memcpy(buf + pos, e_chars, e_len); pos += e_len;
    int tlen = (int)strlen(tail);
    memcpy(buf + pos, tail, tlen); pos += tlen;
    buf[pos] = '\0';

    Item result = js_name_item(buf, pos);
    mem_free(buf);
    return result;
}

extern "C" Item js_assert_same_value(Item actual, Item expected, Item message) {
    if (actual.item == expected.item) return js_status_ok();

    // SameValue semantics: NaN === NaN, +0 !== -0
    Item result = js_object_is(actual, expected);
    if (it2b(result)) return js_status_ok();  // fast path: values are the same



    Item msg = assert_build_error_msg(actual, expected, message, true);
    Item err_name = js_name_item("Test262Error");
    return js_throw_value(js_new_error_with_name(err_name, msg));
}

extern "C" Item js_assert_not_same_value(Item actual, Item unexpected, Item message) {
    Item result = js_object_is(actual, unexpected);
    if (!it2b(result)) return js_status_ok();  // fast path: values are different


    Item msg = assert_build_error_msg(actual, unexpected, message, false);
    Item err_name = js_name_item("Test262Error");
    return js_throw_value(js_new_error_with_name(err_name, msg));
}

// =============================================================================
// Native compareArray / assert.compareArray for test262 batch mode
// =============================================================================

// check if item is an array or typed array (array-like for comparison)
static bool is_array_like(Item v) {
    int depth = 0;
    while (js_is_proxy(v) && depth < 32) {
        JsProxyData* pd = js_get_proxy_data(v);
        if (!pd || pd->revoked) return false;
        v = (Item){.item = pd->target};
        depth++;
    }
    TypeId t = get_type_id(v);
    if (js_is_js_array(v)) return true;
    if (t == LMD_TYPE_MAP && js_object_has_class(v, JS_CLASS_TYPED_ARRAY)) return true;
    if (t == LMD_TYPE_MAP && (js_object_has_class(v, JS_CLASS_ARRAY_BUFFER) ||
                              js_object_has_class(v, JS_CLASS_SHARED_ARRAY_BUFFER))) return true;
    return false;
}

// get length of array or typed array (for compareArray)
static int64_t array_like_length(Item v) {
    TypeId t = get_type_id(v);
    if (js_is_proxy(v)) {
        Item len_key = js_name_item("length", 6);
        Item len_val = js_get_reference(v, len_key);
        if (get_type_id(len_val) == LMD_TYPE_INT) return (int64_t)it2i(len_val);
        Item len_num = js_to_number(len_val);
        if (get_type_id(len_num) == LMD_TYPE_INT) return (int64_t)it2i(len_num);
        return 0;
    }
    if (js_is_js_array(v)) return js_array_length(v);
    // for typed arrays, use property access for "length"
    if (t == LMD_TYPE_MAP) {
        Item len_key = js_name_item("length");
        Item len_val = js_get_reference(v, len_key);
        TypeId len_type = get_type_id(len_val);
        if (len_type == LMD_TYPE_INT) return (int64_t)it2i(len_val);
        if (len_type == LMD_TYPE_INT64) return it2l(len_val);
        if (len_type == LMD_TYPE_FLOAT) {
            // Callable accessors may return a destination-homed numeric scalar;
            // treating only inline ints as lengths made the Test262 native
            // compareArray fast path disagree with the JS harness (D6.2.1).
            double number = js_get_number(len_val);
            if (number > (double)INT64_MAX) return INT64_MAX;
            if (number < (double)INT64_MIN) return INT64_MIN;
            return (int64_t)number;
        }
    }
    return 0;
}

// compareArray(a, b): element-wise SameValue comparison, returns bool Item.
// Replicates the test262 harness `compareArray`, which reads a.length / b.length
// directly and iterates by index — so operands that are not arrays still compare
// by their `length`. Two plain objects (both length === undefined) therefore
// compare vacuously equal (0 iterations), matching the harness. The native batch
// fast-path must not reject non-array operands outright, or it diverges from the
// JS harness for tests like RegExp/named-groups/unicode-match (compares .groups).
extern "C" Item js_compare_array(Item a, Item b) {

    bool a_arr = is_array_like(a), b_arr = is_array_like(b);
    if (a_arr && b_arr) {
        int64_t len_a = array_like_length(a);
        int64_t len_b = array_like_length(b);
        if (len_a != len_b) return (Item){.item = b2it(false)};
        for (int64_t i = 0; i < len_a; i++) {
            Item ai = js_elements_get_int(a, i);
            Item bi = js_elements_get_int(b, i);
            if (!it2b(js_object_is(ai, bi))) return (Item){.item = b2it(false)};
        }
        return (Item){.item = b2it(true)};
    }

    // Non-array operand(s): follow the harness algorithm verbatim.
    Item len_key = js_name_item("length", 6);
    Item la = js_get_reference(a, len_key);
    Item lb = js_get_reference(b, len_key);
    // harness: if (b.length !== a.length) return false;
    if (!it2b(js_strict_equal(lb, la))) return (Item){.item = b2it(false)};
    // for (i = 0; i < a.length; i++) — non-numeric a.length yields no iterations.
    TypeId lat = get_type_id(la);
    int64_t len;
    if (lat == LMD_TYPE_INT) len = it2i(la);
    else if (lat == LMD_TYPE_INT64) len = it2l(la);
    else if (lat == LMD_TYPE_FLOAT) len = (int64_t)it2d(la);
    else return (Item){.item = b2it(true)};
    for (int64_t i = 0; i < len; i++) {
        Item key = (Item){.item = i2it(i)};
        Item ai = a_arr ? js_elements_get_int(a, i) : js_get_reference(a, key);
        Item bi = b_arr ? js_elements_get_int(b, i) : js_get_reference(b, key);
        if (!it2b(js_object_is(ai, bi))) return (Item){.item = b2it(false)};
    }
    return (Item){.item = b2it(true)};
}

// helper: format array as "[elem1, elem2, ...]" for error messages
static Item assert_format_array(Item arr) {

    if (!is_array_like(arr)) {
        return js_name_item("(not an array)");
    }
    int64_t len = array_like_length(arr);
    // pre-pass: compute total length
    int total = 2; // "[]"
    char* strs[256];
    int slens[256];
    int maxn = len > 256 ? 256 : (int)len;
    for (int i = 0; i < maxn; i++) {
        Item elem = js_elements_get_int(arr, i);
        Item s = js_to_string_val(elem);
        String* ss = it2s(s);
        strs[i] = ss ? ss->chars : (char*)"undefined";
        slens[i] = ss ? (int)ss->len : 9;
        total += slens[i] + (i > 0 ? 2 : 0); // ", " separator
    }
    char* buf = (char*)mem_alloc(total + 1, MEM_CAT_JS_RUNTIME);
    int pos = 0;
    buf[pos++] = '[';
    for (int i = 0; i < maxn; i++) {
        if (i > 0) { buf[pos++] = ','; buf[pos++] = ' '; }
        memcpy(buf + pos, strs[i], slens[i]); pos += slens[i];
    }
    buf[pos++] = ']';
    buf[pos] = '\0';
    Item result = js_name_item(buf, pos);
    mem_free(buf);
    return result;
}

static Item js_test262_error_with_message(const char* prefix, Item message) {
    String* ms = (get_type_id(message) == LMD_TYPE_STRING) ? it2s(message) : NULL;
    int prefix_len = (int)strlen(prefix);
    int total = prefix_len + (ms ? (int)ms->len : 0);
    char* buf = mem_join2(prefix, (size_t)prefix_len, ms ? ms->chars : "",
                          ms ? ms->len : 0, MEM_CAT_JS_RUNTIME);
    Item err_name = js_name_item("Test262Error");
    Item err_msg = js_name_item(buf, total);
    mem_free(buf);
    return js_new_error_with_name(err_name, err_msg);
}

static Item js_test262_error_with_values(Item left, const char* between,
        Item right, const char* suffix, Item message) {
    String* ls = it2s(left);
    String* rs = it2s(right);
    String* ms = (get_type_id(message) == LMD_TYPE_STRING) ? it2s(message) : NULL;
    int total = (int)strlen(between) + (int)strlen(suffix) +
        (ls ? (int)ls->len : 0) + (rs ? (int)rs->len : 0) +
        (ms ? (int)ms->len : 0);
    const char* parts[] = {ls ? ls->chars : "", between, rs ? rs->chars : "", suffix,
                           ms ? ms->chars : ""};
    const size_t lengths[] = {ls ? ls->len : 0, strlen(between), rs ? rs->len : 0,
                              strlen(suffix), ms ? ms->len : 0};
    char* buf = mem_join_parts(parts, lengths, 5, MEM_CAT_JS_RUNTIME);
    Item err_name = js_name_item("Test262Error");
    Item err_msg = js_name_item(buf, total);
    mem_free(buf);
    return js_new_error_with_name(err_name, err_msg);
}

// assert.compareArray(actual, expected, message): throws on mismatch
extern "C" Item js_assert_compare_array(Item actual, Item expected, Item message) {

    // null checks
    TypeId at = get_type_id(actual);
    if (at == LMD_TYPE_NULL || at == LMD_TYPE_UNDEFINED) {
        return js_throw_value(js_test262_error_with_message(
            "Actual argument shouldn't be nullish. ", message));
    }

    TypeId et = get_type_id(expected);
    if (et == LMD_TYPE_NULL || et == LMD_TYPE_UNDEFINED) {
        return js_throw_value(js_test262_error_with_message(
            "Expected argument shouldn't be nullish. ", message));
    }

    Item result = js_compare_array(actual, expected);
    if (it2b(result)) return js_status_ok(); // pass

    // build error message: "Actual [...] and expected [...] should have the same contents. <message>"
    Item a_fmt = assert_format_array(actual);
    Item e_fmt = assert_format_array(expected);
    return js_throw_value(js_test262_error_with_values(a_fmt, " and expected ", e_fmt,
        " should have the same contents. ", message));
}

// =============================================================================
// Native verifyProperty for test262 (debug builds only)
// =============================================================================
// descriptor metadata alone cannot verify a Proxy's actual write/delete/ownKeys
// behavior; run the canonical helper's observable probes through JS kernels.

static Item js_test262_probe_exception(Item result) {
    if (!item_is_error(result)) return js_status_ok();
    JS_ROOTS(roots, error_root, js_error_lane_payload(result),
        constructor_root, ItemNull);
    constructor_root.set(js_get_key_cstr(js_get_global_this(), "TypeError"));
    if (item_is_error(constructor_root.get())) return constructor_root.get();
    JS_ASSIGN_OR_RETURN(matches, js_instanceof(error_root.get(), constructor_root.get()));
    if (js_is_truthy(matches)) return js_status_ok();
    return js_throw_value(js_test262_error_with_message(
        "Expected TypeError from property probe", ItemNull));
}

static Item js_test262_property_probe(Item obj, Item name, int probe) {
    JS_ROOTS(roots, object_root, obj, name_root, name,
        old_root, ItemNull, value_root, ItemNull, keys_root, ItemNull);
    if (probe == 0) { // enumeration must observe the same live for-in keys
        bool found = get_type_id(name_root.get()) != LMD_TYPE_STRING;
        if (!found) {
            keys_root.set(js_for_in_keys(object_root.get()));
            if (item_is_error(keys_root.get())) return keys_root.get();
            for (int64_t i = 0; i < js_array_length(keys_root.get()); i++) {
                value_root.set(js_elements_get_int(keys_root.get(), i));
                if (js_for_in_key_is_live(object_root.get(), value_root.get()) &&
                        it2b(js_strict_equal(value_root.get(), name_root.get()))) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) return (Item){.item = ITEM_FALSE};
        JS_ASSIGN_OR_RETURN(own, js_has_own_property(object_root.get(), name_root.get()));
        if (!js_is_truthy(own)) return (Item){.item = ITEM_FALSE};
        value_root.set(js_object_get_own_property_descriptor(object_root.get(), name_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        if (get_type_id(value_root.get()) == LMD_TYPE_UNDEFINED) return (Item){.item = ITEM_FALSE};
        return js_get_key_cstr(value_root.get(), "enumerable");
    }
    if (probe == 2) {
        JS_ASSIGN_OR_RETURN(checked, js_test262_probe_exception(
            js_delete_property(object_root.get(), name_root.get())));
        JS_ASSIGN_OR_RETURN(own, js_has_own_property(object_root.get(), name_root.get()));
        return (Item){.item = b2it(!js_is_truthy(own))};
    }
    JS_ASSIGN_OR_RETURN(is_array, js_array_is_array(object_root.get()));
    value_root.set(js_is_truthy(is_array) && js_string_equals(name_root.get(), "length")
        ? push_d(4294967295.0) : js_name_item("unlikelyValue"));
    JS_ASSIGN_OR_RETURN(had_value, js_has_own_property(object_root.get(), name_root.get()));
    bool had_own_value = js_is_truthy(had_value);
    old_root.set(js_get_key_default(object_root.get(), name_root.get()));
    if (item_is_error(old_root.get())) return old_root.get();
    if (it2b(js_strict_equal(value_root.get(), old_root.get()))) {
        value_root.set(js_add(value_root.get(), js_name_item("2")));
        if (item_is_error(value_root.get())) return value_root.get();
    }
    JS_ASSIGN_OR_RETURN(checked, js_test262_probe_exception(js_set_key_policy(
        object_root.get(), name_root.get(), value_root.get(), 0)));
    keys_root.set(js_get_key_default(object_root.get(), name_root.get()));
    if (item_is_error(keys_root.get())) return keys_root.get();
    bool wrote = it2b(js_object_is(keys_root.get(), value_root.get()));
    if (wrote) {
        // restoration is conditional: an ignored write must not call a setter twice.
        JS_ASSIGN_OR_RETURN(restored, had_own_value
            ? js_set_key_policy(object_root.get(), name_root.get(), old_root.get(), 0)
            : js_delete_property(object_root.get(), name_root.get()));
    }
    return (Item){.item = b2it(wrote)};
}

static Item js_test262_string(Item value) {
    JS_ROOTS(roots, value_root, value, constructor_root, ItemNull);
    constructor_root.set(js_get_key_cstr(js_get_global_this(), "String"));
    if (item_is_error(constructor_root.get())) return constructor_root.get();
    Item argument = value_root.get();
    return js_call_function(constructor_root.get(), make_js_undefined(), &argument, 1);
}

extern "C" Item js_verify_property(Item obj, Item name, Item desc, Item options) {

    JS_ROOTS(inputs, object_root, obj, name_root, name, desc_root, desc, options_root, options);
    JS_ROOTS(roots, original_root, ItemNull, expected_root, ItemNull,
        actual_root, ItemNull, names_root, ItemNull, key_root, ItemNull, label_root, ItemNull);

    Item err_name = js_name_item("Test262Error");

    // verifyProperty requires at least 3 arguments: obj, name, desc
    // (always true when called from transpiler)

    // labels and descriptor diagnostics are evaluated eagerly by the JS
    // oracle; their getters/coercions may mutate the property under test.
    if (js_is_truthy(options)) {
        label_root.set(js_get_key_cstr(options, "label"));
        if (item_is_error(label_root.get())) return label_root.get();
    }
    if (!js_is_truthy(label_root.get())) {
        label_root.set(js_test262_string(name));
        if (item_is_error(label_root.get())) return label_root.get();
    }

    original_root.set(js_object_get_own_property_descriptor(obj, name));
    if (item_is_error(original_root.get())) return original_root.get();
    Item originalDesc = original_root.get();

    // desc === undefined → verify property doesn't exist
    if (get_type_id(desc) == LMD_TYPE_UNDEFINED) {
        if (get_type_id(originalDesc) != LMD_TYPE_UNDEFINED) {
            Item name_str = js_to_string_val(name);
            String* ns = it2s(name_str);
            char buf[256];
            int len = snprintf(buf, sizeof(buf), "obj['%.*s'] descriptor should be undefined",
                              ns ? (int)ns->len : 0, ns ? ns->chars : "");
            return js_throw_value(js_new_error_with_name(err_name, js_name_item(buf, len)));
        }
        return (Item){.item = ITEM_TRUE};
    }

    // assert(hasOwnProperty(obj, name))
    JS_ASSIGN_OR_RETURN(has_own, js_has_own_property(obj, name));
    if (!it2b(has_own)) {
        Item name_str = js_to_string_val(name);
        String* ns = it2s(name_str);
        char buf[256];
        int len = snprintf(buf, sizeof(buf), "obj should have an own property %.*s",
                          ns ? (int)ns->len : 0, ns ? ns->chars : "");
        return js_throw_value(js_new_error_with_name(err_name, js_name_item(buf, len)));
    }

    if (get_type_id(desc) != LMD_TYPE_NULL) {
        JS_ASSIGN_OR_RETURN(desc_string, js_test262_string(desc));
    }

    // desc must be an object
    if (!js_is_object_value(desc) || js_is_callable(desc)) {
        return js_throw_value(js_new_error_with_name(err_name,
            js_name_item("The desc argument should be an object or undefined")));
    }

    names_root.set(js_object_get_own_property_names(desc));
    if (item_is_error(names_root.get())) return names_root.get();
    for (int64_t i = 0; i < js_array_length(names_root.get()); i++) {
        key_root.set(js_elements_get_int(names_root.get(), i));
        if (!js_string_equals(key_root.get(), "value") &&
                !js_string_equals(key_root.get(), "writable") &&
                !js_string_equals(key_root.get(), "enumerable") &&
                !js_string_equals(key_root.get(), "configurable") &&
                !js_string_equals(key_root.get(), "get") &&
                !js_string_equals(key_root.get(), "set")) {
            return js_throw_value(js_test262_error_with_message(
                "Invalid descriptor field: ", key_root.get()));
        }
    }

    if (get_type_id(originalDesc) == LMD_TYPE_UNDEFINED) {
        // property should exist but getOwnPropertyDescriptor returned undefined
        return js_throw_value(js_new_error_with_name(err_name,
            js_name_item("property descriptor is undefined but property should exist")));
    }

    // check each descriptor field
    Item value_key = js_name_item("value", 5);

    // collect failure messages
    char failures[1024];
    int fpos = 0;
    failures[0] = '\0';

    auto append_failure = [&](const char* msg) {
        if (fpos > 0) {
            memcpy(failures + fpos, "; ", 2);
            fpos += 2;
        }
        int ml = (int)strlen(msg);
        if (fpos + ml < (int)sizeof(failures) - 1) {
            memcpy(failures + fpos, msg, ml);
            fpos += ml;
        }
        failures[fpos] = '\0';
    };

    JS_ASSIGN_OR_RETURN(has_value, js_has_own_property(desc, value_key));
    if (it2b(has_value)) {
        expected_root.set(js_get_key_default(desc, value_key));
        if (item_is_error(expected_root.get())) return expected_root.get();
        actual_root.set(js_get_key_default(originalDesc, value_key));
        if (item_is_error(actual_root.get())) return actual_root.get();
        if (!it2b(js_object_is(expected_root.get(), actual_root.get()))) {
            append_failure("descriptor value mismatch");
        }
        // also check obj[name] matches
        expected_root.set(js_get_key_default(desc, value_key));
        if (item_is_error(expected_root.get())) return expected_root.get();
        actual_root.set(js_get_key_default(obj, name));
        if (item_is_error(actual_root.get())) return actual_root.get();
        if (!it2b(js_object_is(expected_root.get(), actual_root.get()))) {
            append_failure("object value mismatch");
        }
    }

    static const char* fields[] = {"enumerable", "writable", "configurable"};
    for (int probe = 0; probe < 3; probe++) {
        key_root.set(js_name_item(fields[probe]));
        JS_ASSIGN_OR_RETURN(present, js_has_own_property(desc, key_root.get()));
        if (!it2b(present)) continue;
        expected_root.set(js_get_key_default(desc, key_root.get()));
        if (item_is_error(expected_root.get())) return expected_root.get();
        if (get_type_id(expected_root.get()) == LMD_TYPE_UNDEFINED) continue;
        // Canonical verifyProperty uses strict equality and short-circuits the
        // destructive probe when the reported descriptor already disagrees.
        expected_root.set(js_get_key_default(desc, key_root.get()));
        if (item_is_error(expected_root.get())) return expected_root.get();
        actual_root.set(js_get_key_default(original_root.get(), key_root.get()));
        if (item_is_error(actual_root.get())) return actual_root.get();
        bool matches = it2b(js_strict_equal(expected_root.get(), actual_root.get()));
        if (matches) {
            expected_root.set(js_get_key_default(desc, key_root.get()));
            if (item_is_error(expected_root.get())) return expected_root.get();
            actual_root.set(js_test262_property_probe(obj, name, probe));
            if (item_is_error(actual_root.get())) return actual_root.get();
            matches = it2b(js_strict_equal(expected_root.get(), actual_root.get()));
        }
        if (!matches) append_failure(fields[probe]);
    }

    if (fpos > 0) {
        return js_throw_value(js_new_error_with_name(err_name, js_name_item(failures, fpos)));
    }

    if (js_is_truthy(options)) {
        actual_root.set(js_get_key_cstr(options, "restore"));
        if (item_is_error(actual_root.get())) return actual_root.get();
        if (js_is_truthy(actual_root.get())) {
            JS_ASSIGN_OR_RETURN(restored, js_object_define_property(obj, name, original_root.get()));
        }
    }
    return (Item){.item = ITEM_TRUE};
}

// =============================================================================
// Native assert.deepEqual for test262 (debug builds only)
// =============================================================================

// forward declaration for recursive call
static bool js_deep_equal_compare(Item a, Item b, int depth);

static bool js_deep_equal_compare(Item a, Item b, int depth) {

    if (depth > 100) return false; // prevent infinite recursion

    // fast path: strict equality (same reference, same primitives)
    if (it2b(js_strict_equal(a, b))) return true;

    TypeId ta = get_type_id(a);
    TypeId tb = get_type_id(b);

    // null/undefined: only equal if both the same
    if (ta == LMD_TYPE_NULL || ta == LMD_TYPE_UNDEFINED ||
        tb == LMD_TYPE_NULL || tb == LMD_TYPE_UNDEFINED) {
        return ta == tb && a.item == b.item;
    }

    // NaN handling: NaN === NaN for deepEqual
    if (ta == LMD_TYPE_FLOAT && tb == LMD_TYPE_FLOAT) {
        double da = it2d(a);
        double db = it2d(b);
        if (da != da && db != db) return true; // both NaN
        return da == db;
    }

    // different primitive types
    if ((ta == LMD_TYPE_BOOL || ta == LMD_TYPE_INT || ta == LMD_TYPE_FLOAT ||
         ta == LMD_TYPE_STRING) &&
        (tb == LMD_TYPE_BOOL || tb == LMD_TYPE_INT || tb == LMD_TYPE_FLOAT ||
         tb == LMD_TYPE_STRING)) {
        // both primitives but not strict equal — not deep equal
        // (cross-type like int/float: 1 === 1.0 should have passed strict equal)
        return false;
    }

    // both arrays: element-wise deep comparison
    if (js_is_js_array(a) && js_is_js_array(b)) {
        int64_t len_a = js_array_length(a);
        int64_t len_b = js_array_length(b);
        if (len_a != len_b) return false;
        for (int64_t i = 0; i < len_a; i++) {
            if (!js_deep_equal_compare(js_elements_get_int(a, i), js_elements_get_int(b, i), depth + 1))
                return false;
        }
        return true;
    }

    if (js_is_typed_array(a) || js_is_typed_array(b)) {
        if (!js_is_typed_array(a) || !js_is_typed_array(b)) return false;
        JsTypedArray* arr_a = js_get_typed_array_ptr(a.map);
        JsTypedArray* arr_b = js_get_typed_array_ptr(b.map);
        if (!arr_a || !arr_b) return false;
        if (arr_a->element_type != arr_b->element_type) return false;
        if (js_typed_array_is_out_of_bounds_item(a) || js_typed_array_is_out_of_bounds_item(b)) {
            return false;
        }
        int bytes_a = js_typed_array_byte_length(a);
        int bytes_b = js_typed_array_byte_length(b);
        if (bytes_a != bytes_b) return false;
        if (bytes_a == 0) return true;
        void* data_a = js_typed_array_current_data_ptr(a);
        void* data_b = js_typed_array_current_data_ptr(b);
        if (!data_a || !data_b) return false;
        return memcmp(data_a, data_b, (size_t)bytes_a) == 0;
    }

    // both objects/maps: structural comparison
    if (ta == LMD_TYPE_MAP && tb == LMD_TYPE_MAP) {
        Item keys_a = js_object_keys(a);
        Item keys_b = js_object_keys(b);
        int64_t len_a = js_array_length(keys_a);
        int64_t len_b = js_array_length(keys_b);
        if (len_a != len_b) return false;

        for (int64_t i = 0; i < len_a; i++) {
            Item key = js_elements_get_int(keys_a, i);
            // check same key exists in b
            Item val_a = js_get_key_default(a, key);
            Item val_b = js_get_key_default(b, key);
            if (!js_deep_equal_compare(val_a, val_b, depth + 1))
                return false;
        }
        return true;
    }

    // mismatched types (array vs object, etc.)
    return false;
}

extern "C" Item js_assert_deep_equal(Item actual, Item expected, Item message) {

    bool equal = js_deep_equal_compare(actual, expected, 0);
    if (equal) return js_status_ok();

    // build error message
    Item a_str = js_to_string_val(actual);
    Item e_str = js_to_string_val(expected);
    return js_throw_value(js_test262_error_with_values(a_str,
        " to be structurally equal to ", e_str, ". ", message));
}

// =============================================================================
// Native assert.throws for test262 (debug builds only)
// assert.throws(expectedErrorConstructor, func [, message])
// =============================================================================

extern "C" Item js_assert_throws(Item expected_ctor, Item func, Item message) {

    // assert.throws calls arbitrary user code, then compares constructor identity and
    // property lookups while the callback, expected constructor, and thrown
    // object are still live. Precise GC cannot recover those values from the
    // native stack, so keep every cross-call Item in explicit roots.
    RootFrame roots(10);
    Rooted<Item> expected_root(roots, expected_ctor);
    Rooted<Item> func_root(roots, func);
    Rooted<Item> message_root(roots, message);

    // validate func argument
    if (!js_is_callable(func_root.get())) {
        Item err_name = js_name_item("Test262Error");
        Item err_msg  = js_name_item("assert.throws requires two arguments: the error constructor and a function to run");
        return js_throw_value(js_new_error_with_name(err_name, err_msg));
    }

    // get message prefix
    const char* msg_chars = "";
    int msg_len = 0;
    if (get_type_id(message_root.get()) == LMD_TYPE_STRING) {
        String* ms = it2s(message_root.get());
        if (ms && ms->len > 0) { msg_chars = ms->chars; msg_len = (int)ms->len; }
    }

    // call the function — expect it to throw
    Item call_result = js_call_function(func_root.get(), make_js_undefined(), NULL, 0);
    Rooted<Item> call_result_root(roots, call_result);

    if (item_is_error(call_result_root.get())) {
        // good — an exception was thrown. check its type.
        Rooted<Item> thrown_root(roots, js_error_lane_payload(call_result_root.get()));
        Item thrown = thrown_root.get();

        // thrown must be an object
        if (!js_is_object_value(thrown) || js_is_callable(thrown)) {
            char buf[1200];
            int pos = 0;
            if (msg_len > 0) { memcpy(buf, msg_chars, msg_len < 1000 ? msg_len : 1000); pos = msg_len < 1000 ? msg_len : 1000; buf[pos++] = ' '; }
            const char* t = "Thrown value was not an object!";
            int tl = (int)strlen(t);
            memcpy(buf + pos, t, tl); pos += tl;
            buf[pos] = '\0';
            Item err_name = js_name_item("Test262Error");
            Item err_msg  = js_name_item(buf, pos);
            return js_throw_value(js_new_error_with_name(err_name, err_msg));
        }

        // instanceof accepts subclasses and forged @@hasInstance hooks. The
        // Test262 oracle requires the thrown object's actual constructor.
        Rooted<Item> actual_constructor(roots, js_get_key_cstr(thrown_root.get(), "constructor"));
        if (item_is_error(actual_constructor.get())) return actual_constructor.get();
        bool is_instance = it2b(js_strict_equal(actual_constructor.get(), expected_root.get()));

        if (!is_instance) {
            // type mismatch — build error message
            Item name_key = js_name_item("name");
            Rooted<Item> exp_name_root(roots, js_get_reference(expected_root.get(), name_key));
            if (item_is_error(exp_name_root.get())) return exp_name_root.get();
            // get actual constructor name via prototype chain
            Item ctor_key = js_name_item("constructor");
            Rooted<Item> thrown_ctor_root(roots, js_get_key_default(thrown_root.get(), ctor_key));
            if (item_is_error(thrown_ctor_root.get())) return thrown_ctor_root.get();
            Rooted<Item> act_name_root(roots,
                js_get_reference(thrown_ctor_root.get(), name_key));
            if (item_is_error(act_name_root.get())) return act_name_root.get();
            Item exp_name = exp_name_root.get();
            Item act_name = act_name_root.get();
            String* ens = (get_type_id(exp_name) == LMD_TYPE_STRING) ? it2s(exp_name) : NULL;
            String* ans = (get_type_id(act_name) == LMD_TYPE_STRING) ? it2s(act_name) : NULL;
            const char* en = ens ? ens->chars : "?";
            int enl = ens ? (int)ens->len : 1;
            const char* an = ans ? ans->chars : "?";
            int anl = ans ? (int)ans->len : 1;

            char buf[1200];
            int pos = 0;
            if (msg_len > 0) { memcpy(buf, msg_chars, msg_len < 900 ? msg_len : 900); pos = msg_len < 900 ? msg_len : 900; buf[pos++] = ' '; }

            if (enl == anl && strncmp(en, an, enl) == 0) {
                const char* t = "Expected a ";
                int tl = (int)strlen(t);
                memcpy(buf + pos, t, tl); pos += tl;
                memcpy(buf + pos, en, enl < 100 ? enl : 100); pos += enl < 100 ? enl : 100;
                const char* t2 = " but got a different error constructor with the same name";
                int t2l = (int)strlen(t2);
                memcpy(buf + pos, t2, t2l); pos += t2l;
            } else {
                const char* t = "Expected a ";
                int tl = (int)strlen(t);
                memcpy(buf + pos, t, tl); pos += tl;
                memcpy(buf + pos, en, enl < 100 ? enl : 100); pos += enl < 100 ? enl : 100;
                const char* t2 = " but got a ";
                int t2l = (int)strlen(t2);
                memcpy(buf + pos, t2, t2l); pos += t2l;
                memcpy(buf + pos, an, anl < 100 ? anl : 100); pos += anl < 100 ? anl : 100;
            }
            buf[pos] = '\0';
            Item err_name = js_name_item("Test262Error");
            Item err_msg  = js_name_item(buf, pos);
            return js_throw_value(js_new_error_with_name(err_name, err_msg));
        }
        return js_status_ok();
    }

    // no exception was thrown — that's a failure
    {
        Rooted<Item> exp_name_root(roots, js_get_reference(expected_root.get(), js_name_item("name")));
        if (item_is_error(exp_name_root.get())) return exp_name_root.get();
        Item exp_name = exp_name_root.get();
        String* ens = (get_type_id(exp_name) == LMD_TYPE_STRING) ? it2s(exp_name) : NULL;
        const char* en = ens ? ens->chars : "?";
        int enl = ens ? (int)ens->len : 1;

        char buf[1200];
        int pos = 0;
        if (msg_len > 0) { memcpy(buf, msg_chars, msg_len < 900 ? msg_len : 900); pos = msg_len < 900 ? msg_len : 900; buf[pos++] = ' '; }
        const char* t = "Expected a ";
        int tl = (int)strlen(t);
        memcpy(buf + pos, t, tl); pos += tl;
        memcpy(buf + pos, en, enl < 100 ? enl : 100); pos += enl < 100 ? enl : 100;
        const char* t2 = " to be thrown but no exception was thrown at all";
        int t2l = (int)strlen(t2);
        memcpy(buf + pos, t2, t2l); pos += t2l;
        buf[pos] = '\0';
        Item err_name = js_name_item("Test262Error");
        Item err_msg  = js_name_item(buf, pos);
        return js_throw_value(js_new_error_with_name(err_name, err_msg));
    }
}

// =============================================================================
// Native assert() base function for test262 (debug builds only)
// assert(mustBeTrue [, message])
// =============================================================================

extern "C" Item js_assert_base(Item must_be_true, Item message) {

    // check mustBeTrue === true
    if (get_type_id(must_be_true) == LMD_TYPE_BOOL && it2b(must_be_true)) return js_status_ok();

    // build error message
    if (get_type_id(message) == LMD_TYPE_STRING) {
        String* ms = it2s(message);
        if (ms && ms->len > 0) {
            Item err_name = js_name_item("Test262Error");
            return js_throw_value(js_new_error_with_name(err_name, message));
        }
    }

    // default message: "Expected true but got <value>"
    Item val_str = js_to_string_val(must_be_true);
    String* vs = it2s(val_str);
    const char* prefix = "Expected true but got ";
    int plen = (int)strlen(prefix);
    int vlen = vs ? (int)vs->len : 9;
    const char* vchars = vs ? vs->chars : "undefined";
    char* buf = mem_join2(prefix, plen, vchars, vlen, MEM_CAT_JS_RUNTIME);
    Item err_name = js_name_item("Test262Error");
    Item err_msg  = js_name_item(buf, plen + vlen);
    mem_free(buf);
    return js_throw_value(js_new_error_with_name(err_name, err_msg));
}

// =============================================================================
// Native $DONOTEVALUATE for test262 (debug builds only)
// =============================================================================

extern "C" Item js_donotevaluate(void) {
    Item err_name = js_name_item("Test262Error");
    Item err_msg  = js_name_item("Test262: This statement should not be evaluated.");
    return js_throw_value(js_new_error_with_name(err_name, err_msg));
}

// isConstructor(fn) — test262 harness helper
// Checks if fn is a constructor by examining function flags
extern "C" Item js_is_constructor(Item fn) {

    // per harness spec: throw Test262Error for non-function arguments
    TypeId tid = get_type_id(fn);
    if (tid != LMD_TYPE_FUNC) {
        if (js_is_proxy(fn) && js_proxy_has_callable_target(fn)) {
            return (Item){.item = js_func_is_constructor(fn) ? ITEM_TRUE : ITEM_FALSE};
        }
        Item err_name = js_name_item("Test262Error");
        Item err_msg  = js_name_item("isConstructor: argument must be a function");
        return js_throw_value(js_new_error_with_name(err_name, err_msg));
    }

    return (Item){.item = js_has_construct_capability(fn) ? ITEM_TRUE : ITEM_FALSE};
}

static Item js_test262_is_primitive(Item value) {
    bool primitive = !js_is_truthy(value) ||
        (!js_is_object_value(value) && !js_is_callable(value));
    return (Item){.item = b2it(primitive)};
}

static Item js_test262_verify_property_call(Item* args, int argc) {
    if (argc < 3) return js_throw_value(js_test262_error_with_message(
        "verifyProperty should receive at least 3 arguments: obj, name, and descriptor",
        ItemNull));
    return js_verify_property(args[0], args[1], args[2],
        argc > 3 ? args[3] : make_js_undefined());
}

static Item js_test262_complete(Item error) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> reason(roots, error), global(roots, js_get_global_this());
    JS_ASSIGN_OR_RETURN(done, js_get_key_cstr(global.get(), "__lambda_test262_async_done"));
    if (js_is_truthy(done))
        return js_throw_value(js_test262_error_with_message("$DONE called multiple times", ItemNull));
    JS_ASSIGN_OR_RETURN(stored, js_set_key_cstr(global.get(), "__lambda_test262_async_done",
        Item{.item = ITEM_TRUE}));
    return js_is_truthy(reason.get()) ? js_throw_value(reason.get()) : make_js_undefined();
}

extern "C" Item js_test262_native_harness_install(void) {
    // Native-harness jobs run in a fresh realm. Publishing real callable
    // helpers preserves ordinary lookup, aliasing, and method dispatch while
    // avoiding a JavaScript evaluation of sta.js/assert.js for safe tests.
    RootFrame roots(3);
    Rooted<Item> global_root(roots, js_get_global_this());
    Rooted<Item> assert_root(roots, js_new_native_function(js_assert_base));
    if (item_is_error(global_root.get()) || item_is_error(assert_root.get())) {
        return item_is_error(global_root.get()) ? global_root.get() : assert_root.get();
    }

    js_set_native_method(assert_root.get(), "sameValue", js_assert_same_value);
    js_set_native_method(assert_root.get(), "notSameValue", js_assert_not_same_value);
    js_set_native_method(assert_root.get(), "compareArray", js_assert_compare_array);
    js_set_native_method(assert_root.get(), "deepEqual", js_assert_deep_equal);
    js_set_native_method(assert_root.get(), "throws", js_assert_throws);
    Item stored = js_set_key_cstr(global_root.get(), "assert", assert_root.get());
    if (item_is_error(stored)) return stored;

    js_set_native_method(global_root.get(), "compareArray", js_compare_array);
    // a span preserves the distinction between a missing descriptor argument
    // and an explicitly supplied undefined descriptor.
    Rooted<Item> verify_root(roots,
        js_new_native_span_function(js_test262_verify_property_call));
    if (item_is_error(verify_root.get())) return verify_root.get();
    js_set_formal_length(verify_root.get(), 4);
    js_set_function_name(verify_root.get(), js_name_item("verifyProperty"));
    JS_ASSIGN_OR_RETURN(verify_stored,
        js_set_key_cstr(global_root.get(), "verifyProperty", verify_root.get()));
    js_set_native_method(global_root.get(), "$DONOTEVALUATE", js_donotevaluate);
    // dependencies may register the completion callback before the root module body runs.
    js_set_native_method(global_root.get(), "$DONE", js_test262_complete);
    js_set_native_method(global_root.get(), "isConstructor", js_is_constructor);
    js_set_native_method(global_root.get(), "isPrimitive", js_test262_is_primitive);
    js_set_native_method(global_root.get(), "buildString", js_test262_build_string);
    js_set_native_method(global_root.get(), "decimalToPercentHexString",
        js_test262_decimal_to_percent_hex_string);
    return js_status_ok();
}


#endif

// =============================================================================
// Object.assign(target, ...sources)
// =============================================================================

static Item js_object_assign_rejects_own_data_write(Item target, Item key) {
    JS_ASSIGN_OR_RETURN(desc, js_object_get_own_property_descriptor(target, key));
    if (get_type_id(desc) != LMD_TYPE_MAP) return ItemNull;
    if (!js_map_own_flag(desc.map, "writable", 8, true)) {
        return js_throw_type_error("Cannot assign to read only property");
    }
    return ItemNull;
}

static Item js_object_copy_enumerable_own(Item target, Item source,
        bool assign_mode) {
    JS_ROOTS(roots,
        target_root, target,
        source_root, source,
        keys_root, ItemNull,
        key_root, ItemNull,
        descriptor_root, ItemNull,
        value_root, ItemNull);
    keys_root.set(js_reflect_own_keys(source_root.get()));
    if (item_is_error(keys_root.get())) return keys_root.get();
    if (get_type_id(keys_root.get()) != LMD_TYPE_ARRAY) return target_root.get();
    int key_count = (int)js_array_length(keys_root.get());
    for (int key_index = 0; key_index < key_count; key_index++) {
        key_root.set(js_elements_get_int(keys_root.get(), key_index));
        descriptor_root.set(js_object_get_own_property_descriptor(
            source_root.get(), key_root.get()));
        if (item_is_error(descriptor_root.get())) return descriptor_root.get();
        if (get_type_id(descriptor_root.get()) != LMD_TYPE_MAP) continue;
        Item enumerable = js_get_key_cstr(descriptor_root.get(), "enumerable");
        if (item_is_error(enumerable)) return enumerable;
        if (!it2b(js_to_boolean(enumerable))) continue;
        value_root.set(js_get_key_default(source_root.get(), key_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        if (assign_mode) {
            Item reject_status = js_object_assign_rejects_own_data_write(
                target_root.get(), key_root.get());
            if (item_is_error(reject_status)) return reject_status;
            Item set_result = js_set_key_strict_policy(target_root.get(),
                key_root.get(), value_root.get());
            if (item_is_error(set_result)) return set_result;
        } else {
            JS_ASSIGN_OR_RETURN(define_result, js_create_data_property(
                target_root.get(), key_root.get(), value_root.get()));
        }
    }
    return target_root.get();
}

extern "C" Item js_object_assign(Item target, Item* sources, int count) {
    JS_ROOTS(roots, target_root, target, source_root, ItemNull, from_root, ItemNull);
    TypeId tid = get_type_id(target);
    if (tid == LMD_TYPE_NULL || tid == LMD_TYPE_UNDEFINED ||
        (target.item == 0 && tid != LMD_TYPE_INT)) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    bool keep_host_target = is_virtual_container_type_id(tid) &&
        js_host_object_type(target);
    if (tid != LMD_TYPE_MAP && !js_is_js_array(target) && tid != LMD_TYPE_FUNC &&
            !keep_host_target) {
        // host VMAPs expose setters; boxing them would strand Object.assign() writes.
        target_root.set(js_to_object(target_root.get()));
        if (item_is_error(target_root.get())) return target_root.get();
    }
    for (int i = 0; i < count; i++) {
        source_root.set(sources[i]);
        TypeId stid = get_type_id(source_root.get());
        if (stid == LMD_TYPE_NULL || stid == LMD_TYPE_UNDEFINED) continue;
        from_root.set(js_to_object(source_root.get()));
        if (item_is_error(from_root.get())) return from_root.get();
        Item copied = js_object_copy_enumerable_own(target_root.get(),
            from_root.get(), true);
        if (item_is_error(copied)) return copied;
        target_root.set(copied);
    }
    return target_root.get();
}

// Object spread: copy all own enumerable properties from source into target
// Used for { ...source } in object literals


// =============================================================================
// obj.hasOwnProperty(key) / Object.hasOwn(obj, key)
// =============================================================================

extern "C" Item js_has_own_property(Item obj, Item key) {
    MvpLmdRealmScope owner(mvp_lmd_property_program(obj));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(obj)) {
        RootFrame roots(2);
        if (!roots.valid()) return ItemError;
        Rooted<Item> object(roots, obj), name(roots, key);
        name.set(mvp_lmd_property_key(name.get()));
        JsPropertyDescriptor descriptor = {};
        return item_is_error(name.get()) ? name.get() :
            mvp_lmd_get_own_property(object.get(), name.get(), &descriptor);
    }
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    // Proxy: forward to getOwnPropertyDescriptor trap through the common
    // exotic seam so HasOwn cannot diverge from descriptor lookup.
    if (js_is_proxy(obj)) {
        Item proxy_result = ItemNull;
        if (js_dispatch_property_op(JS_EXOTIC_HAS_OWN, obj, 0, key, obj,
                ItemNull, ItemNull, false, &proxy_result)) return proxy_result;
    }
    if (is_virtual_container_type_id(get_type_id(obj)) ||
            (get_type_id(obj) == LMD_TYPE_MAP &&
                js_object_has_class(obj, JS_CLASS_TYPED_ARRAY))) {
        Item exotic_result = ItemNull;
        // TypedArray index presence and host own-property presence are not
        // represented by ordinary Map shapes; bypassing the adapter here
        // made HasOwn disagree with the descriptor and OwnKeys operations.
        if (js_dispatch_property_op(JS_EXOTIC_HAS_OWN, obj, 0, key, obj,
                ItemNull, ItemNull, false, &exotic_result)) return exotic_result;
    }
    Item storage_key = js_property_storage_key(key);
    if (storage_key.item == ItemNull.item && js_key_is_symbol(key)) {
        return (Item){.item = b2it(false)};
    }
    key = storage_key;
    if (js_is_resting_error(obj)) {
        if (get_type_id(key) != LMD_TYPE_STRING) return (Item){.item = b2it(false)};
        String* error_key = it2s(key);
        Item value = ItemNull;
        return (Item){.item = b2it(error_key && js_error_own_property(
            obj, error_key->chars, (int)error_key->len, &value))};
    }
    // v23: handle array objects — numeric indices and "length"
    if (get_type_id(obj) == LMD_TYPE_ARRAY ||
            js_is_ordinary_numeric_array(obj)) {
        // Stage A1: ToPropertyKey — symbol keys may be present on companion map.
        Item k = js_to_property_key(key);
        if (get_type_id(k) != LMD_TYPE_STRING) return (Item){.item = b2it(false)};
        String* ks = it2s(k);
        if (!ks) return (Item){.item = b2it(false)};
        uint32_t ordinary_index = 0;
        bool is_ordinary_index = js_property_key_to_array_index(
            k, &ordinary_index);
        if (!is_ordinary_index && string_is_pooled(ks) &&
                property_key_requires_identity(ks)) {
            Array* arr = obj.array;
            if (!js_array_has_props(arr)) return (Item){.item = b2it(false)};
            // Array dense indices are STRING-only; a unique key lives solely
            // in the companion-map shape and must bypass byte-key probes.
            Item props_item = (Item){.map = js_array_props(arr)};
            JsShapeSlotStatus status = js_own_shape_slot_status_name_id(
                props_item, property_key_id(ks), NULL, NULL);
            return (Item){.item = b2it(status == JS_SHAPE_SLOT_DATA ||
                status == JS_SHAPE_SLOT_ACCESSOR)};
        }
        // Arguments objects keep their physical element count in Array::length,
        // but expose a configurable ordinary `length` property in the
        // companion map.  A deleted companion slot must not resurrect the
        // internal array length as an own property.
        if (ks->len == 6 && strncmp(ks->chars, "length", 6) == 0) {
            Array* arr = obj.array;
            if (arr->is_js_arguments == 1) {
                if (!js_array_has_props(arr)) {
                    return (Item){.item = b2it(false)};
                }
                Item props_item = (Item){.map = js_array_props(arr)};
                JsShapeSlotStatus status = js_own_shape_slot_status(props_item,
                    "length", 6, NULL, NULL);
                return (Item){.item = b2it(status == JS_SHAPE_SLOT_DATA ||
                    status == JS_SHAPE_SLOT_ACCESSOR)};
            }
            return (Item){.item = b2it(true)};
        }
        // Check if it's a valid numeric index within bounds
        // Parse as integer directly to avoid depending on static js_get_number
        bool is_numeric = is_ordinary_index;
        int64_t idx = (int64_t)ordinary_index;
        if (is_numeric) {
            Array* arr = obj.array;
            if (idx >= 0 && idx < arr->length && idx < container_dense_capacity(arr)) {
                if (js_is_ordinary_numeric_array(obj)) {
                    // Numeric storage has scalar lanes, not Item slots; every
                    // in-range element is present until the first tagged transition.
                    return (Item){.item = b2it(true)};
                }
                // v25: check for deleted sentinel (array hole)
                if (arr->items[idx].item == JS_DELETED_SENTINEL_VAL) {
                    // still check for accessor marker
                    if (js_array_has_props(arr)) {
                        Map* pm = js_array_props(arr);
                        // Phase 5D: IS_ACCESSOR shape-flag dispatch under digit-string name.
                        Item pm_item = (Item){.map = pm};
                        JsShapeSlotStatus status = js_own_shape_slot_status(pm_item, ks->chars, (int)ks->len, NULL, NULL);
                        if (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) {
                            return (Item){.item = b2it(true)};
                        }
                        if (js_array_sparse_has_index(obj, idx)) {
                            return (Item){.item = b2it(true)};
                        }
                        // AT-3: legacy __get_X/__set_X marker fallback retired
                        // (post-AT-1 IS_ACCESSOR shape probe above always succeeds).
                    }
                    return (Item){.item = b2it(false)};
                }
                return (Item){.item = b2it(true)};
            }
            // index out of bounds or sparse logical slot — check companion map
            if (js_array_has_props(arr)) {
                Map* pm = js_array_props(arr);
                // Phase 5D: IS_ACCESSOR shape-flag dispatch under digit-string name.
                Item pm_item = (Item){.map = pm};
                JsShapeSlotStatus status = js_own_shape_slot_status(pm_item, ks->chars, (int)ks->len, NULL, NULL);
                if (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) {
                    return (Item){.item = b2it(true)};
                }
                if (js_array_sparse_has_index(obj, idx)) {
                    return (Item){.item = b2it(true)};
                }
                // AT-3: legacy __get_X/__set_X marker fallback retired.
            }
        }
        // check companion map for named (non-index) properties
        {
            Array* arr = obj.array;
            if (js_array_has_props(arr)) {
                Map* pm = js_array_props(arr);
                Item pm_item = (Item){.map = pm};
                JsShapeSlotStatus status = js_own_shape_slot_status(pm_item, ks->chars, (int)ks->len, NULL, NULL);
                if (status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR) return (Item){.item = b2it(true)};
            }
        }
        return (Item){.item = b2it(false)};
    }
    // v18: handle function objects — prototype, name, length, and custom properties
    if (get_type_id(obj) == LMD_TYPE_FUNC) {
        Item k = js_to_property_key(key);
        if (get_type_id(k) != LMD_TYPE_STRING) return (Item){.item = b2it(false)};
        String* ks = it2s(k);
        if (!ks) return (Item){.item = b2it(false)};
        bool identity_key = string_is_pooled(ks) && property_key_requires_identity(ks);
        // D7.2.2: inspect the one real function-property shape.
        JsFuncProps* fn = (JsFuncProps*)obj.function;
        if (fn->properties_map.item != 0) {
            NameId identity_id = identity_key ? property_key_id(ks) : NAME_ID_NONE;
            JsShapeSlotStatus status = identity_key
                ? js_own_shape_slot_status_name_id(fn->properties_map, identity_id, NULL, NULL)
                : js_own_shape_slot_status(fn->properties_map, ks->chars, (int)ks->len, NULL, NULL);
            if (status != JS_SHAPE_SLOT_ABSENT) {
                return (Item){.item = b2it(status == JS_SHAPE_SLOT_DATA ||
                    status == JS_SHAPE_SLOT_ACCESSOR)};
            }
            // Phase-5D: legacy __get_/__set_ accessor-marker probes removed.
            // Function-property accessors are virtual bare-name descriptors.
            // The shape-status probe above reports them as own properties
            // without exposing their cells as values.
        }
        if (!identity_key && ks->len == 9 && strncmp(ks->chars, "prototype", 9) == 0) {
            if (!js_function_has_own_prototype(obj)) return (Item){.item = b2it(false)};
            JS_ASSIGN_OR_RETURN(materialized, js_get_key_default(obj, k));
            JsShapeSlotStatus status = js_own_shape_slot_status(
                fn->properties_map, "prototype", 9, NULL, NULL);
            return (Item){.item = b2it(status == JS_SHAPE_SLOT_DATA ||
                status == JS_SHAPE_SLOT_ACCESSOR)};
        }
        if (!identity_key && js_function_has_lazy_metadata_property(obj, k)) {
            return (Item){.item = b2it(true)};
        }
        return (Item){.item = b2it(false)};
    }
    if (get_type_id(obj) != LMD_TYPE_MAP) return (Item){.item = b2it(false)};
    Item k = js_to_property_key(key);
    if (get_type_id(k) != LMD_TYPE_STRING) return (Item){.item = b2it(false)};
    String* ks = it2s(k);
    if (!ks) return (Item){.item = b2it(false)};
    bool identity_key = string_is_pooled(ks) && property_key_requires_identity(ks);
    Map* m = obj.map;
    if (!m || !m->type) return (Item){.item = b2it(false)};
    if (ks->len == 6 && strncmp(ks->chars, "length", 6) == 0) {
        bool primitive_found = false;
        Item primitive = js_map_shape_lookup_ext(
            m, "__primitiveValue__", 18, &primitive_found);
        if (primitive_found && get_type_id(primitive) == LMD_TYPE_STRING) {
            // String exotic objects always own the immutable length slot;
            // it is derived from [[StringData]] even when the synthetic map
            // slot was not retained through a shape transition.
            return (Item){.item = b2it(true)};
        }
    }
    if (!identity_key && ks->len == 9 && strncmp(ks->chars, "__proto__", 9) == 0) {
        bool own_proto_marker = false;
        Item own_proto_val = js_map_shape_lookup_ext(m, "__json_own_proto__", 18, &own_proto_marker);
        if (own_proto_marker && !js_is_truthy(own_proto_val)) return (Item){.item = b2it(false)};
    }
    // Stage A1.8b (R4 routing): tri-state kernel chokepoint.
    //   PRESENT — own own slot, non-sentinel → property exists.
    //   DELETED — own slot is tombstoned; per spec the property does NOT
    //             exist and we MUST NOT fall through to the builtin /
    //             String-wrapper probe (would resurrect deleted builtin).
    //   ABSENT  — no own slot at all; fall through to builtin / String-wrapper.
    {
        NameId identity_id = identity_key ? property_key_id(ks) : NAME_ID_NONE;
        JsShapeSlotStatus status = identity_key
            ? js_own_shape_slot_status_name_id(obj, identity_id, NULL, NULL)
            : js_own_shape_slot_status(obj, ks->chars, (int)ks->len, NULL, NULL);
        JsOwnSlotStatus st = status == JS_SHAPE_SLOT_DELETED ? JS_HAS_DELETED :
            ((status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR)
                ? JS_HAS_PRESENT : JS_HAS_ABSENT);
        if (st == JS_HAS_PRESENT) return (Item){.item = b2it(true)};
        if (st == JS_HAS_DELETED) return (Item){.item = b2it(false)};
        // JS_HAS_ABSENT — fall through.
    }
    // Slot truly absent: only String-wrapper indexed access remains virtual.
    {
        // String wrapper indexed access and length are virtual own properties.
        if (js_class_id((Item){.map = m}) == JS_CLASS_STRING) {
            if (ks->len == 6 && strncmp(ks->chars, "length", 6) == 0) {
                return (Item){.item = b2it(true)};
            }
            if (js_string_exotic_index_in_range(obj, ks)) {
                return (Item){.item = b2it(true)};
            }
        }
        return (Item){.item = b2it(false)};
    }
}

extern "C" Item js_object_has_own(Item obj, Item key) {
    TypeId obj_type = get_type_id(obj);
    if (obj.item == ITEM_JS_UNDEFINED || obj_type == LMD_TYPE_UNDEFINED || obj_type == LMD_TYPE_NULL) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    JS_ASSIGN_OR_RETURN(object, js_to_object(obj));
    JS_ASSIGN_OR_RETURN(prop_key, js_to_property_key(key));
    return js_has_own_property(object, prop_key);
}

extern "C" Item js_object_prototype_has_own_property(Item this_val, Item key) {
    JS_ASSIGN_OR_RETURN(prop_key, js_to_property_key(key));
    TypeId this_type = get_type_id(this_val);
    if (this_val.item == ITEM_JS_UNDEFINED || this_type == LMD_TYPE_UNDEFINED || this_type == LMD_TYPE_NULL) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    Item object = js_to_object(this_val);
    return js_has_own_property(object, prop_key);
}

// =============================================================================
// Object.freeze(obj) — set __frozen__ flag, Object.isFrozen(obj)
// =============================================================================

static bool js_object_apply_integrity_descriptor(Item obj, Item key, bool frozen) {
    JS_ROOTS(roots, object_root, obj, key_root, key, descriptor_root, ItemNull);

    Item current_desc = js_object_get_own_property_descriptor(
        object_root.get(), key_root.get());
    if (item_is_error(current_desc)) return false;
    TypeId desc_type = get_type_id(current_desc);
    if (current_desc.item == ItemNull.item || desc_type == LMD_TYPE_UNDEFINED) return true;
    if (desc_type != LMD_TYPE_MAP) return true;

    descriptor_root.set(js_new_object());
    js_set_name_key(descriptor_root.get(), "configurable", 12, (Item){.item = b2it(false)});
    if (frozen) {
        Item get_key = js_name_item("get", 3);
        Item set_key = js_name_item("set", 3);
        bool is_accessor = it2b(js_in(get_key, current_desc)) || it2b(js_in(set_key, current_desc));
        if (!is_accessor) {
            js_set_name_key(descriptor_root.get(), "writable", 8, (Item){.item = b2it(false)});
        }
    }
    // SetIntegrityLevel must pass the original key through DefineProperty;
    // reconstructing a Symbol from its text mutates an unrelated property.
    Item define_result = js_object_define_property(object_root.get(), key_root.get(), descriptor_root.get());
    return !item_is_error(define_result);
}

static Item js_object_set_integrity(Item obj, bool frozen) {
    JS_ROOTS(roots, object_root, obj, keys_root, ItemNull);
    // ES6: non-objects return the argument
    TypeId ot = get_type_id(object_root.get());
    if (ot != LMD_TYPE_MAP && ot != LMD_TYPE_ARRAY &&
            !js_is_ordinary_numeric_array(object_root.get()) && ot != LMD_TYPE_FUNC &&
            ot != LMD_TYPE_ELEMENT) return object_root.get();
    // Js55 P12: per ES2024 §10.4.5.16 IntegerIndexedDefineOwnProperty step 3.c
    // and SetIntegrityLevel("frozen") at §7.3.16, freezing a TypedArray that's
    // backed by a resizable ArrayBuffer always throws TypeError — the integer-
    // indexed properties can't be redefined as {writable: false, configurable:
    // false} because the buffer can resize behind them. Applies even for
    // currently-zero-length TAs (the buffer could grow). Tracking buffer-
    // backed TA detection via js_is_typed_array + the buffer handle flags.
    if (frozen && js_is_typed_array(object_root.get())) {
        JsTypedArray* ta = js_get_typed_array_ptr(object_root.get().map);
        if (ta && js_arraybuffer_resizable(ta->base.buffer)) {
            return js_throw_type_error("Cannot freeze a TypedArray backed by a resizable ArrayBuffer");
        }
    }
    JS_ASSIGN_OR_RETURN(prevent_status, js_object_prevent_extensions(object_root.get()));
    if (get_type_id(prevent_status) == LMD_TYPE_BOOL && !it2b(prevent_status)) {
        return js_throw_type_error(frozen
            ? "Object.freeze: preventExtensions returned false"
            : "Object.seal: preventExtensions returned false");
    }
    // ES §7.3.16 SetIntegrityLevel: one key walk keeps seal and freeze aligned.
    // Descriptor application may allocate, so keep the reflected key carrier
    // alive for the whole walk rather than dereferencing a collected array.
    keys_root.set(js_reflect_own_keys(object_root.get()));
    if (get_type_id(keys_root.get()) == LMD_TYPE_ARRAY) {
        for (int i = 0; i < keys_root.get().array->length; i++) {
            Item key = keys_root.get().array->items[i];
            if (!js_object_apply_integrity_descriptor(object_root.get(), key, frozen)) {
                return object_root.get();
            }
        }
    }
    // Proxies need the integrity descriptor updates above, but the internal
    // marker belongs only to ordinary storage and would leak through ownKeys.
    if (js_is_proxy(object_root.get())) return object_root.get();
    const char* marker = frozen ? "__frozen__" : "__sealed__";
    Item key = js_name_item(marker, 10);
    js_defprop_set_internal_state(object_root.get(), key, (Item){.item = b2it(true)});
    return object_root.get();
}
JS_FORWARD_ITEM(js_object_freeze, (Item obj), js_object_set_integrity, (obj, true))

static Item js_object_test_proxy_integrity(Item obj, bool frozen) {
    JS_ASSIGN_OR_RETURN(extensible, js_object_is_extensible(obj));
    if (js_is_truthy(extensible)) return (Item){.item = b2it(false)};

    JS_ASSIGN_OR_RETURN(keys, js_reflect_own_keys(obj));
    if (get_type_id(keys) != LMD_TYPE_ARRAY) return (Item){.item = b2it(true)};

    int key_count = js_array_length(keys);
    for (int i = 0; i < key_count; i++) {
        Item key = js_elements_get_int(keys, i);
        JS_ASSIGN_OR_RETURN(desc, js_object_get_own_property_descriptor(obj, key));
        TypeId desc_type = get_type_id(desc);
        if (desc.item == ItemNull.item || desc_type == LMD_TYPE_UNDEFINED) continue;
        if (desc_type != LMD_TYPE_MAP) continue;

        if (js_map_own_flag(desc.map, "configurable", 12, false)) {
            return (Item){.item = b2it(false)};
        }

        if (frozen) {
            if (js_map_own_flag(desc.map, "writable", 8, false)) {
                return (Item){.item = b2it(false)};
            }
        }
    }

    return (Item){.item = b2it(true)};
}

static Item js_object_test_integrity(Item obj, bool frozen) {
    // ES6: non-objects are frozen
    TypeId ot = get_type_id(obj);
    if (ot != LMD_TYPE_MAP && ot != LMD_TYPE_ARRAY &&
            !js_is_ordinary_numeric_array(obj) && ot != LMD_TYPE_FUNC &&
            ot != LMD_TYPE_ELEMENT)
        return (Item){.item = b2it(true)};
    if (js_is_proxy(obj)) return js_object_test_proxy_integrity(obj, frozen);
    if (js_is_resting_error(obj)) {
        bool found = false;
        const char* marker = frozen ? "__frozen__" : "__sealed__";
        int marker_len = frozen ? 10 : 10;
        Item marker_value = js_defprop_get_internal_state(obj, marker, marker_len, &found);
        if (found && js_is_truthy(marker_value)) return (Item){.item = b2it(true)};
        // SetIntegrityLevel records the completed transition only after every
        // own descriptor was updated; an Error carrier has no ordinary shape
        // table, so its side-map marker is the authoritative integrity state.
        if (js_is_truthy(js_object_is_extensible(obj))) return (Item){.item = b2it(false)};
        return (Item){.item = b2it(false)};
    }
    // For arrays and functions, check via marker system
    if (ot == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(obj) ||
            ot == LMD_TYPE_FUNC) {
        bool found = false;
        if (!frozen) {
            Item sv = js_defprop_get_internal_state(obj, "__sealed__", 10, &found);
            if (found && js_is_truthy(sv)) return (Item){.item = b2it(true)};
        }
        Item fv = js_defprop_get_internal_state(obj, "__frozen__", 10, &found);
        if (found && js_is_truthy(fv)) return (Item){.item = b2it(true)};
        return (Item){.item = b2it(false)};
    }
    if (ot != LMD_TYPE_MAP) return (Item){.item = b2it(true)};
    // fast path: explicitly sealed or frozen
    bool sk_found = false;
    if (!frozen) {
        Item sv = js_map_shape_lookup_ext(obj.map, "__sealed__", 10, &sk_found);
        if (sk_found && js_is_truthy(sv)) return (Item){.item = b2it(true)};
    }
    bool fk_found = false;
    Item fv = js_map_shape_lookup_ext(obj.map, "__frozen__", 10, &fk_found);
    if (fk_found && js_is_truthy(fv)) return (Item){.item = b2it(true)};
    // must be non-extensible
    bool ne_found = false;
    Item nev = js_map_shape_lookup_ext(obj.map, "__non_extensible__", 17, &ne_found);
    if (!ne_found || !js_is_truthy(nev)) return (Item){.item = b2it(false)};
    // check all own properties are non-configurable and, when frozen, non-writable (or accessor)
    Map* m = obj.map;
    if (!m || !m->type) return (Item){.item = b2it(true)}; // no shape = no properties
    TypeMap* tm = (TypeMap*)m->type;
    ShapeEntry* e = tm->shape;
    while (e) {
        if (e->name) {
            const char* n = e->name->str;
            int nlen = (int)e->name->length;
            if (nlen >= 2 && n[0] == '_' && n[1] == '_') { e = typemap_next_field(tm, e); continue; }
            // Stage A3.4: shape-flag-first via helper (falls back to legacy markers).
            // check non-configurable
            if (js_props_query_configurable(m, e, n, nlen)) return (Item){.item = b2it(false)};
            if (frozen) {
                // accessor properties don't need to be non-writable per ES spec
                bool is_accessor = jspd_is_accessor(e);
                // Phase-5D: legacy __get_/__set_ fallback probe removed.
                // Accessors are detected via IS_ACCESSOR shape flag on the bare-name entry.
                if (!is_accessor) {
                    if (js_props_query_writable(m, e, n, nlen)) return (Item){.item = b2it(false)};
                }
            }
        }
        e = typemap_next_field(tm, e);
    }
    return (Item){.item = b2it(true)};
}
JS_FORWARD_ITEM(js_object_is_frozen, (Item obj), js_object_test_integrity, (obj, true))

// =============================================================================
// Object.seal — mark all properties non-configurable, mark object non-extensible
// =============================================================================
JS_FORWARD_ITEM(js_object_seal, (Item obj), js_object_set_integrity, (obj, false))
JS_FORWARD_ITEM(js_object_is_sealed, (Item obj), js_object_test_integrity, (obj, false))

// =============================================================================
// Object.preventExtensions / Object.isExtensible
// =============================================================================

extern "C" Item js_object_prevent_extensions(Item obj) {
    // Proxy [[PreventExtensions]] trap
    if (js_is_proxy(obj)) {
        JS_ASSIGN_OR_RETURN(result, js_proxy_trap_prevent_extensions(obj));
        if (!js_is_truthy(result)) {
            return js_throw_type_error("Object.preventExtensions: proxy trap returned false");
        }
        return result;
    }
    // native internal-slot carriers own extensibility through their metadata protocol.
    Item native_result = ItemNull;
    if (js_dispatch_property_op(JS_EXOTIC_PREVENT_EXTENSIONS, obj, 0, ItemNull,
            obj, ItemNull, ItemNull, false, &native_result)) {
        JS_RETURN_IF_ERROR(native_result);
        return js_is_truthy(native_result) ? obj :
            js_throw_type_error("Object.preventExtensions: target rejected the operation");
    }
    Item host_result = ItemNull;
    if (jube_member_extensibility(obj, true, &host_result)) return host_result;
    // ES6: non-objects return the argument
    TypeId ot = get_type_id(obj);
    if (ot != LMD_TYPE_MAP && ot != LMD_TYPE_ARRAY &&
            !js_is_ordinary_numeric_array(obj) && ot != LMD_TYPE_FUNC &&
            ot != LMD_TYPE_ELEMENT) return obj;
    Item key = js_name_item("__non_extensible__", 17);
    js_defprop_set_internal_state(obj, key, (Item){.item = b2it(true)});
    return obj;
}

extern "C" Item js_object_is_extensible(Item obj) {
    // Proxy [[IsExtensible]] trap
    if (js_is_proxy(obj)) {
        return js_proxy_trap_is_extensible(obj);
    }
    Item native_result = ItemNull;
    if (js_dispatch_property_op(JS_EXOTIC_IS_EXTENSIBLE, obj, 0, ItemNull,
            obj, ItemNull, ItemNull, false, &native_result)) return native_result;
    Item host_result = ItemNull;
    if (jube_member_extensibility(obj, false, &host_result)) return host_result;
    // ES6: non-objects are not extensible
    TypeId ot = get_type_id(obj);
    if (ot != LMD_TYPE_MAP && ot != LMD_TYPE_ARRAY &&
            !js_is_ordinary_numeric_array(obj) && ot != LMD_TYPE_FUNC &&
            ot != LMD_TYPE_ELEMENT)
        return (Item){.item = b2it(false)};
    if (ot == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(obj)) {
        // Arrays keep the markers in the companion map.
        Array* arr = obj.array;
        bool extensible = !js_array_has_props(arr) ||
            js_map_is_extensible_storage(js_array_props(arr));
        return (Item){.item = b2it(extensible)};
    }
    if (ot == LMD_TYPE_FUNC) {
        JsFuncProps* fn = (JsFuncProps*)obj.function;
        bool extensible = get_type_id(fn->properties_map) != LMD_TYPE_MAP ||
            js_map_is_extensible_storage(fn->properties_map.map);
        return (Item){.item = b2it(extensible)};
    }
    if (js_is_resting_error(obj)) {
        // Error carriers reach the same own slots through their side map.
        for (int i = 0; i < 3; i++) {
            bool found = false;
            Item marker = js_defprop_get_internal_state(obj,
                kJsExtensibilityMarkers[i].name, kJsExtensibilityMarkers[i].len,
                &found);
            if (found && js_is_truthy(marker)) return (Item){.item = b2it(false)};
        }
        return (Item){.item = b2it(true)};
    }
    if (ot != LMD_TYPE_MAP) return (Item){.item = b2it(false)};
    return (Item){.item = b2it(js_map_is_extensible_storage(obj.map))};
}

// =============================================================================
// Number static methods — Number.isInteger, Number.isFinite, Number.isNaN, Number.isSafeInteger
// =============================================================================

extern "C" Item js_number_is_integer(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT) {
        return (Item){.item = b2it(true)};
    }
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(value);
        return (Item){.item = b2it(isfinite(d) && d == floor(d))};
    }
    return (Item){.item = b2it(false)};
}

extern "C" Item js_number_is_finite(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT) {
        return (Item){.item = b2it(true)};
    }
    if (type == LMD_TYPE_FLOAT) {
        return (Item){.item = b2it(isfinite(it2d(value)))};
    }
    return (Item){.item = b2it(false)};
}

extern "C" Item js_number_is_nan(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_FLOAT) {
        double number = it2d(value);
        return (Item){.item = b2it(isnan(number))};
    }
    return (Item){.item = b2it(false)};
}

extern "C" Item js_number_is_safe_integer(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT) {
        int64_t v = it2i(value);
        return (Item){.item = b2it(v >= -9007199254740991LL && v <= 9007199254740991LL)};
    }
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(value);
        return (Item){.item = b2it(isfinite(d) && d == floor(d) && fabs(d) <= 9007199254740991.0)};
    }
    return (Item){.item = b2it(false)};
}

// =============================================================================
// Array.from(iterable) — convert array-like to array
// =============================================================================

// J39-7 / ES §22.1.2.1: when Array.from is invoked with a mapper and the
// source provides Symbol.iterator, fuse the iterator step + mapper call so
// that an abrupt completion from mapfn triggers IteratorClose on the
// in-progress iterator (per IfAbruptCloseIterator).

static Item js_array_from_apply_mapper(Item map_fn, Item this_arg, Item value,
        int64_t index, uint64_t* result_home) {
    Item index_item = (Item){.item = i2it(index)};
    Item args[2] = {value, index_item};
    // A mapper may return a pointer-backed scalar such as Number.MIN_VALUE.
    // Its caller-owned home must survive until Array.from stores the value;
    // js_call_function() would otherwise leave the Item in a dead callee frame.
    return js_call_function_into(map_fn, this_arg, args, 2, result_home);
}

static Item js_array_from_close_preserve_exception(Item iterator, Item original);

static Item js_array_from_iter_mapped(Item iterable, Item mapFn, Item this_arg) {
    RootFrame roots(7);
    Rooted<Item> iterable_root(roots, iterable);
    Rooted<Item> map_fn_root(roots, mapFn);
    Rooted<Item> this_arg_root(roots, this_arg);
    Rooted<Item> iterator_root(roots, ItemNull);
    Rooted<Item> result_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> saved_root(roots, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    // iterator callbacks can collect; retain every value needed after a step
    // or mapper invocation in side-stack roots instead of native locals.
    iterator_root.set(js_get_iterator(iterable_root.get()));
    if (item_is_error(iterator_root.get())) return iterator_root.get();
    result_root.set(js_array_new(0));
    int64_t k = 0;
    while (true) {
        value_root.set(js_iterator_step(iterator_root.get()));
        if (item_is_error(value_root.get())) {
            // step itself threw — iterator is already done, do not close.
            return value_root.get();
        }
        if (value_root.get().item == JS_ITER_DONE_SENTINEL) break;
        value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
            value_root.get(), k, &mapped_result_home));
        if (item_is_error(value_root.get())) {
            // mapfn threw — IfAbruptCloseIterator: invoke iterator.return().
            // The original abrupt completion is preserved; any exception from
            // .return() is discarded.
            saved_root.set(value_root.get());
            return js_array_from_close_preserve_exception(
                iterator_root.get(), saved_root.get());
        }
        JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        k++;
    }
    return result_root.get();
}

// Returns true if `iterable` exposes a callable Symbol.iterator.
static Item js_has_sym_iterator(Item iterable, bool* out_has_iterator) {
    if (out_has_iterator) *out_has_iterator = false;
    JS_ROOTS(roots, iterable_root, iterable, key_root, ItemNull, factory_root, ItemNull);
    TypeId tid = get_type_id(iterable_root.get());
    if (tid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) return js_status_ok();
    key_root.set(js_well_known_symbol_key(1));
    factory_root.set(js_get_key_default(iterable_root.get(), key_root.get()));
    if (item_is_error(factory_root.get())) return factory_root.get();
    TypeId ft = get_type_id(factory_root.get());
    if (factory_root.get().item == ITEM_JS_UNDEFINED || ft == LMD_TYPE_UNDEFINED || ft == LMD_TYPE_NULL) {
        return js_status_ok();
    }
    if (!js_is_callable(factory_root.get())) {
        // GetMethod tests [[Call]], not the proxy carrier TypeId
        // (D7.2.2).
        return js_throw_type_error("Symbol.iterator is not a function");
    }
    if (out_has_iterator) *out_has_iterator = true;
    return js_status_ok();
}

static Item js_array_from_define_index_or_throw(Item object, int64_t index, Item value) {
    JS_ROOTS(roots,
        object_root, object,
        value_root, value,
        key_root, ItemNull,
        desc_root, ItemNull);
    key_root.set(js_property_index_key(index));
    desc_root.set(js_new_object());
    js_set_key_cstr(desc_root.get(), "value", value_root.get());
    js_set_key_cstr(desc_root.get(), "writable", (Item){.item = b2it(true)});
    js_set_key_cstr(desc_root.get(), "enumerable", (Item){.item = b2it(true)});
    js_set_key_cstr(desc_root.get(), "configurable", (Item){.item = b2it(true)});
    return js_object_define_property(object_root.get(), key_root.get(), desc_root.get());
}

static Item js_array_from_close_preserve_exception(Item iterator, Item original) {
    JS_ROOTS(roots, iterator_root, iterator, original_root, original);
    Item close_result = js_iterator_close(iterator_root.get());
    (void)close_result;
    return js_throw_value(original_root.get());
}

static Item js_array_from_array_like_length(Item object, int64_t* out_length) {
    JS_ROOTS(roots,
        object_root, object,
        key_root, ItemNull,
        value_root, ItemNull,
        number_root, ItemNull);
    key_root.set(js_name_item("length", 6));
    value_root.set(js_get_key_default(object_root.get(), key_root.get()));
    if (item_is_error(value_root.get())) return value_root.get();
    if (value_root.get().item == ITEM_JS_UNDEFINED || get_type_id(value_root.get()) == LMD_TYPE_UNDEFINED) {
        *out_length = 0;
        return ItemNull;
    }
    number_root.set(js_to_number(value_root.get()));
    if (item_is_error(number_root.get())) return number_root.get();
    TypeId len_tid = get_type_id(number_root.get());
    double len_d = 0;
    if (len_tid == LMD_TYPE_INT) len_d = (double)it2i(number_root.get());
    else if (len_tid == LMD_TYPE_INT64) len_d = (double)it2l(number_root.get());
    else if (len_tid == LMD_TYPE_FLOAT) len_d = it2d(number_root.get());
    if (!(len_d > 0)) {
        *out_length = 0;
    } else if (len_d > 9007199254740991.0) {
        *out_length = 9007199254740991LL;
    } else {
        *out_length = (int64_t)len_d;
    }
    return ItemNull;
}

static Item js_array_from_array_like_into(Item result, Item iterable, int64_t len, Item mapFn, Item this_arg, bool mapping) {
    RootFrame roots(7);
    Rooted<Item> result_root(roots, result);
    Rooted<Item> iterable_root(roots, iterable);
    Rooted<Item> map_fn_root(roots, mapFn);
    Rooted<Item> this_arg_root(roots, this_arg);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    for (int64_t k = 0; k < len; k++) {
        key_root.set(js_property_index_key(k));
        value_root.set(js_get_key_default(iterable_root.get(), key_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        if (mapping) {
            value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
                value_root.get(), k, &mapped_result_home));
            if (item_is_error(value_root.get())) return value_root.get();
        }
        JS_ASSIGN_OR_RETURN(define_result, js_array_from_define_index_or_throw(
            result_root.get(), k, value_root.get()));
    }
    JS_ASSIGN_OR_RETURN(length_result, js_set_key_cstr(result_root.get(), "length", (Item){.item = i2it((int)len)}));
    return ItemNull;
}

extern "C" Item js_array_from_with_constructor(Item ctor, Item iterable, Item mapFn, Item this_arg, bool mapping) {
    JS_ROOTS(roots,
        ctor_root, ctor,
        iterable_root, iterable,
        map_fn_root, mapFn,
        this_arg_root, this_arg,
        result_root, ItemNull,
        iterator_root, ItemNull,
        value_root, ItemNull,
        mapped_root, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    // constructor, iterator, and destination all survive user callbacks here.
    if (mapping && !js_is_callable(map_fn_root.get())) {
        return js_throw_type_error("Array.from: mapFn is not a function");
    }
    TypeId tid = get_type_id(iterable_root.get());
    if (tid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }

    bool has_iterator = false;
    JS_ASSIGN_OR_RETURN(iterator_status, js_has_sym_iterator(iterable_root.get(), &has_iterator));
    if (!has_iterator) {
        int64_t len = 0;
        JS_ASSIGN_OR_RETURN(len_status, js_array_from_array_like_length(iterable_root.get(), &len));
        Item len_arg = (Item){.item = i2it(len)};
        result_root.set(js_construct_value(ctor_root.get(), &len_arg, 1,
            ctor_root.get(), NULL, false));
        if (item_is_error(result_root.get())) return result_root.get();
        JS_ASSIGN_OR_RETURN(fill_status, js_array_from_array_like_into(result_root.get(), iterable_root.get(), len,
            map_fn_root.get(), this_arg_root.get(), mapping));
        return result_root.get();
    }

    result_root.set(js_construct_value(ctor_root.get(), NULL, 0,
        ctor_root.get(), NULL, false));
    if (item_is_error(result_root.get())) return result_root.get();

    iterator_root.set(js_get_iterator(iterable_root.get()));
    if (item_is_error(iterator_root.get())) return iterator_root.get();
    int64_t k = 0;
    while (true) {
        value_root.set(js_iterator_step(iterator_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        if (value_root.get().item == JS_ITER_DONE_SENTINEL) break;

        mapped_root.set(value_root.get());
        if (mapping) {
            mapped_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
                value_root.get(), k, &mapped_result_home));
            if (item_is_error(mapped_root.get())) {
                return js_array_from_close_preserve_exception(iterator_root.get(), mapped_root.get());
            }
        }

        Item define_result = js_array_from_define_index_or_throw(
            result_root.get(), k, mapped_root.get());
        if (item_is_error(define_result)) {
            return js_array_from_close_preserve_exception(iterator_root.get(), define_result);
        }
        k++;
    }
    JS_ASSIGN_OR_RETURN(length_result, js_set_key_cstr(result_root.get(), "length", (Item){.item = i2it((int)k)}));
    return result_root.get();
}

extern "C" Item js_array_from(Item iterable) {
    JS_ROOTS(roots,
        iterable_root, iterable,
        converted_root, ItemNull,
        result_root, ItemNull,
        value_root, ItemNull);
    TypeId tid = get_type_id(iterable_root.get());
    // spec: TypeError if items is null or undefined
    if (tid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    if (js_is_js_array(iterable_root.get())) {
        // Array.from crosses an ownership boundary: reading and pushing each
        // value both preserves sparse/prototype semantics and re-homes wide
        // scalar payloads instead of retaining the source array's tail.
        result_root.set(js_array_new(0));
        for (int64_t i = 0; i < js_array_length(iterable_root.get()); i++) {
            value_root.set(js_elements_get_int(iterable_root.get(), i));
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    // TypedArray: convert each element to a JS number in a regular array
    if (js_is_typed_array(iterable_root.get())) {
        int len = js_typed_array_length(iterable_root.get());
        result_root.set(js_array_new(0));
        for (int i = 0; i < len; i++) {
            Item idx = (Item){.item = i2it(i)};
            value_root.set(js_typed_array_get(iterable_root.get(), idx));
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    if (tid == LMD_TYPE_STRING) {
        // split string into individual code points (not bytes)
        String* s = it2s(iterable_root.get());
        if (!s) return js_array_new(0);
        result_root.set(js_array_new(0));
        int i = 0;
        while (i < (int)s->len) {
            unsigned char lead = (unsigned char)s->chars[i];
            int cp_len = 1;
            if (lead >= 0xF0 && i + 4 <= (int)s->len)      cp_len = 4;
            else if (lead >= 0xE0 && i + 3 <= (int)s->len)  cp_len = 3;
            else if (lead >= 0xC0 && i + 2 <= (int)s->len)  cp_len = 2;
            int total_len = cp_len;
            // combine WTF-8/CESU-8 surrogate pairs
            if (cp_len == 3 && lead == 0xED && i + 1 < (int)s->len) {
                unsigned char second = (unsigned char)s->chars[i + 1];
                if (second >= 0xA0 && second <= 0xAF) {
                    int next = i + 3;
                    if (next + 2 < (int)s->len &&
                        (unsigned char)s->chars[next] == 0xED) {
                        unsigned char ns = (unsigned char)s->chars[next + 1];
                        if (ns >= 0xB0 && ns <= 0xBF) {
                            total_len = 6;
                        }
                    }
                }
            }
            String* ch = heap_strcpy(&s->chars[i], total_len);
            value_root.set((Item){.item = s2it(ch)});
            js_array_push(result_root.get(), value_root.get());
            i += total_len;
        }
        return result_root.get();
    }
    // v20: Array-like objects with .length property (e.g. {0: 'a', 1: 'b', length: 2})
    if (tid == LMD_TYPE_MAP || tid == LMD_TYPE_ELEMENT) {
        bool has_iterator = false;
        JS_ASSIGN_OR_RETURN(iterator_status, js_has_sym_iterator(iterable_root.get(), &has_iterator));
        if (!has_iterator) {
            int64_t len = 0;
            JS_ASSIGN_OR_RETURN(len_status, js_array_from_array_like_length(iterable_root.get(), &len));
            result_root.set(js_array_new(0));
            for (int64_t i = 0; i < len; i++) {
                converted_root.set(js_property_index_key(i));
                value_root.set(js_get_key_default(iterable_root.get(), converted_root.get()));
                if (item_is_error(value_root.get())) return value_root.get();
                JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
            }
            return result_root.get();
        }
    }
    // Use js_iterable_to_array for Map, Set, generators, and other iterables
    converted_root.set(js_iterable_to_array(iterable_root.get()));
    // Array.from propagates IterableToList abrupt completions instead of
    // silently replacing an ERROR Item with an empty result.
    if (item_is_error(converted_root.get())) return converted_root.get();
    if (js_is_js_array(converted_root.get())) {
        // The iterable fallback returns an independent array too; push through
        // the same owned-store path. Root the converted array before creating
        // the destination because that allocation previously collected it.
        result_root.set(js_array_new(0));
        for (int64_t i = 0; i < js_array_length(converted_root.get()); i++) {
            value_root.set(js_elements_get_int(converted_root.get(), i));
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    return js_array_new(0);
}

static Item js_array_from_with_mapper_impl(Item iterable, Item mapFn, Item this_arg) {
    JS_ROOTS(roots,
        iterable_root, iterable,
        map_fn_root, mapFn,
        this_arg_root, this_arg,
        result_root, ItemNull,
        value_root, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    // mapper callbacks may collect and mutate the source, so root both arrays
    // and re-read the source length through the rooted owner every iteration.
    bool has_iterator = false;
    JS_ASSIGN_OR_RETURN(iterator_status, js_has_sym_iterator(iterable_root.get(), &has_iterator));
    if (has_iterator) {
        return js_array_from_iter_mapped(iterable_root.get(), map_fn_root.get(), this_arg_root.get());
    }
    TypeId stid = get_type_id(iterable_root.get());
    if (stid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    if (js_is_js_array(iterable_root.get())) {
        result_root.set(js_array_new(0));
        // Per Array iterator protocol: re-check length each iteration so that
        // iteration stops if source is shrunk by callback.
        for (int64_t i = 0; i < js_array_length(iterable_root.get()); i++) {
            value_root.set(js_elements_get(iterable_root.get(), (Item){.item = i2it((int)i)}));
            value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
                value_root.get(), i, &mapped_result_home));
            if (item_is_error(value_root.get())) return value_root.get();
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    // Fallback: pre-materialize and map.
    result_root.set(js_array_from(iterable_root.get()));
    if (item_is_error(result_root.get())) return result_root.get();
    int64_t len = js_array_length(result_root.get());
    for (int64_t i = 0; i < len; i++) {
        value_root.set(js_elements_get(result_root.get(), (Item){.item = i2it(i)}));
        value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
            value_root.get(), i, &mapped_result_home));
        if (item_is_error(value_root.get())) return value_root.get();
        JS_ASSIGN_OR_RETURN(set_result, js_elements_set(result_root.get(), (Item){.item = i2it(i)}, value_root.get()));
    }
    return result_root.get();
}

// Array.from(iterable, mapFn) — with optional mapper function
static Item js_array_from_check_mapper(Item iterable, Item mapFn, Item this_arg) {
    TypeId mft = get_type_id(mapFn);
    bool is_undef = (mapFn.item == ITEM_JS_UNDEFINED) || mft == LMD_TYPE_UNDEFINED;
    if (!is_undef && !js_is_callable(mapFn)) {
        return js_throw_type_error("Array.from: mapFn is not a function");
    }
    if (!js_is_callable(mapFn)) return js_array_from(iterable);
    return js_array_from_with_mapper_impl(iterable, mapFn, this_arg);
}
// Array.from(iterable, mapFn, thisArg) — with mapper and explicit this value
JS_FORWARD_ITEM(js_array_from_with_mapper_this, (Item iterable, Item mapFn, Item this_arg), js_array_from_check_mapper, (iterable, mapFn, this_arg))

// =============================================================================
// JSON.parse(str) — parse JSON string to Lambda object
// =============================================================================
JS_FORWARD_STATIC_EXPRESSION(bool, js_json_is_hex_digit, (char c), ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))

static bool js_json_has_invalid_unicode_escape(const char* chars, size_t len) {
    bool in_string = false;
    bool escaped = false;
    for (size_t i = 0; i < len; i++) {
        char c = chars[i];
        if (!in_string) {
            if (c == '"') in_string = true;
            continue;
        }
        if (escaped) {
            if (c == 'u') {
                if (i + 4 >= len) return true;
                for (size_t j = 1; j <= 4; j++) {
                    if (!js_json_is_hex_digit(chars[i + j])) return true;
                }
                i += 4;
            }
            escaped = false;
            continue;
        }
        if (c == '\\') {
            escaped = true;
        } else if (c == '"') {
            in_string = false;
        }
    }
    return false;
}

struct JsJsonSourceList {
    lam::ArrayList<Item> items{MEM_CAT_JS_RUNTIME, 0};
};

struct JsJsonSourceEntry {
    uint64_t holder_item;
    Item key;
    int source_index;
    Item original_value;
};

struct JsJsonReviveState {
    const JsJsonSourceList* sources;
    lam::ArrayList<JsJsonSourceEntry> entries{MEM_CAT_JS_RUNTIME, 0};

    explicit JsJsonReviveState(const JsJsonSourceList* source_list)
        : sources(source_list) {}
};

static void js_json_skip_ws(const char** p) {
    *p = str_skip_ascii_space(*p);
}

static void js_json_scan_string_token(const char** p) {
    if (**p == '"') *p = str_scan_quoted(*p, '"', true, NULL);
}

static void js_json_scan_number_token(const char** p) {
    if (**p == '-') (*p)++;
    while (**p >= '0' && **p <= '9') (*p)++;
    if (**p == '.') {
        (*p)++;
        while (**p >= '0' && **p <= '9') (*p)++;
    }
    if (**p == 'e' || **p == 'E') {
        (*p)++;
        if (**p == '+' || **p == '-') (*p)++;
        while (**p >= '0' && **p <= '9') (*p)++;
    }
}

static void js_json_source_list_add(JsJsonSourceList* list, const char* start, int len) {
    if (!list) return;
    (void)list->items.append(js_name_item(start, len));
}

static void js_json_collect_sources_value(const char** p, JsJsonSourceList* list, bool emit) {
    js_json_skip_ws(p);
    const char* start = *p;
    if (**p == '"') {
        js_json_scan_string_token(p);
        if (emit) js_json_source_list_add(list, start, (int)(*p - start));
        return;
    }
    if (**p == '{') {
        (*p)++;
        js_json_skip_ws(p);
        if (**p == '}') { (*p)++; return; }
        while (**p) {
            js_json_skip_ws(p);
            js_json_scan_string_token(p);
            js_json_skip_ws(p);
            if (**p == ':') (*p)++;
            js_json_collect_sources_value(p, list, true);
            js_json_skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == '}') { (*p)++; return; }
            return;
        }
        return;
    }
    if (**p == '[') {
        (*p)++;
        js_json_skip_ws(p);
        if (**p == ']') { (*p)++; return; }
        while (**p) {
            js_json_collect_sources_value(p, list, true);
            js_json_skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == ']') { (*p)++; return; }
            return;
        }
        return;
    }
    if (strncmp(*p, "true", 4) == 0) {
        *p += 4;
        if (emit) js_json_source_list_add(list, start, 4);
        return;
    }
    if (strncmp(*p, "false", 5) == 0) {
        *p += 5;
        if (emit) js_json_source_list_add(list, start, 5);
        return;
    }
    if (strncmp(*p, "null", 4) == 0) {
        *p += 4;
        if (emit) js_json_source_list_add(list, start, 4);
        return;
    }
    js_json_scan_number_token(p);
    if (emit && *p > start) js_json_source_list_add(list, start, (int)(*p - start));
}

static JsJsonSourceList js_json_collect_sources(const char* chars) {
    JsJsonSourceList list;
    const char* p = chars;
    js_json_collect_sources_value(&p, &list, true);
    return list;
}

static bool js_json_value_has_source(Item value) {
    TypeId type = get_type_id(value);
    return !js_is_js_array(value) && type != LMD_TYPE_MAP && !js_is_proxy(value);
}

static void js_json_source_entry_add(JsJsonReviveState* state, Item holder, Item key,
        int source_index, Item original_value) {
    if (!state) return;
    JsJsonSourceEntry entry = {holder.item, key, source_index, original_value};
    (void)state->entries.append(entry);
}

static void js_json_build_source_entries(JsJsonReviveState* state, Item holder, Item key,
        Item value, int* source_index) {
    if (!state || !source_index) return;
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(value)) {
        int64_t len = js_array_length(value);
        for (int64_t i = 0; i < len; i++) {
            Item idx_str = js_to_string((Item){.item = i2it((int)i)});
            Item child = js_elements_get(value, (Item){.item = i2it((int)i)});
            js_json_build_source_entries(state, value, idx_str, child, source_index);
        }
        return;
    }
    if (type == LMD_TYPE_MAP) {
        Item keys = js_object_keys(value);
        int64_t len = js_array_length(keys);
        for (int64_t i = 0; i < len; i++) {
            Item child_key = js_elements_get(keys, (Item){.item = i2it((int)i)});
            Item child = js_get_reference(value, child_key);
            js_json_build_source_entries(state, value, child_key, child, source_index);
        }
        return;
    }
    if (state->sources && *source_index >= 0 &&
            (size_t)*source_index < state->sources->items.size()) {
        js_json_source_entry_add(state, holder, key, *source_index, value);
    }
    (*source_index)++;
}

extern "C" Item js_json_parse(Item str_item) {
    Item str_val = js_to_string(str_item);
    // ToPrimitive failures already occupy the returned Item; discarding it would
    // turn the caller's actual error into a misleading null result.
    if (item_is_error(str_val)) return str_val;
    String* s = it2s(str_val);
    if (!s || s->len == 0) {
        // empty string is not valid JSON
        return js_throw_syntax_error(js_name_item("Unexpected end of JSON input"));
    }

    if (js_json_has_invalid_unicode_escape(s->chars, s->len)) {
        return js_throw_syntax_error(js_name_item("Unexpected token in JSON"));
    }

    if (!js_input) {
        log_error("js_json_parse: no input context");
        return ItemNull;
    }

    // large JSON payloads still need a nul copy, but must not overflow
    // the bounded stack buffer.
    size_t buf_len = (size_t)s->len + 1;
    bool heap_buf = buf_len > LAMBDA_ALLOCA_MAX_BYTES;
    char* buf = heap_buf
        ? (char*)mem_alloc(buf_len, MEM_CAT_JS_RUNTIME)
        : LAMBDA_ALLOCA(buf_len, char);
    if (!buf) {
        return js_throw_range_error("Invalid string length");
    }
    str_copy(buf, buf_len, s->chars, s->len);

    bool ok = false;
    // JSON numbers have the JS Number face; this is not a Lambda numeric FFI crossing.
    Item result = parse_json_to_item_strict(js_input, buf, &ok, true);
    if (heap_buf) mem_free(buf);
    if (!ok) {
        return js_throw_syntax_error(js_name_item("Unexpected token in JSON"));
    }
    // parsed Input containers cannot trace later GC-owned property replacements (D6.3.3).
    return fn_mutable_value(result);
}

// v20: walk parsed JSON tree bottom-up, applying reviver function

static Item js_json_make_reviver_context(JsJsonReviveState* state, Item holder, Item key,
        Item value, bool has_source) {
    Item context = js_new_object();
    if (!has_source || !state) return context;
    for (size_t i = 0; i < state->entries.size(); i++) {
        JsJsonSourceEntry* entry = &state->entries[i];
        if (entry->holder_item != holder.item) continue;
        if (!it2b(js_strict_equal(key, entry->key))) continue;
        if (!it2b(js_strict_equal(value, entry->original_value))) return context;
        if (!state->sources || entry->source_index < 0 ||
                (size_t)entry->source_index >= state->sources->items.size()) return context;
        js_set_name_key(context, "source", 6,
                        state->sources->items[(size_t)entry->source_index]);
        return context;
    }
    return context;
}


static Item js_json_create_data_property(Item obj, Item key, Item value) {
    if (js_is_proxy(obj)) {
        return js_create_data_property(obj, key, value);
    }
    JS_ASSIGN_OR_RETURN(prop_key, js_to_property_key(key));
    if (get_type_id(prop_key) == LMD_TYPE_STRING && it2b(js_has_own_property(obj, prop_key))) {
        String* name = it2s(prop_key);
        if (name && !js_props_obj_query_configurable(obj, name->chars, (int)name->len)) {
            return (Item){.item = ITEM_FALSE};
        }
    }
    return js_create_data_property(obj, prop_key, value);
}

static Item js_json_is_array(Item value, bool* out_is_array);
Item js_json_revive_with_ops(Item holder, Item key, Item reviver, void* state,
        const JsJsonReviveOps* supplied) {
    static const JsJsonReviveOps defaults = {
        &js_collection_default_ops, js_get_reference,
        [](Item value) {
            bool array = false;
            Item status = js_json_is_array(value, &array);
            return item_is_error(status) ? status : Item{.item = b2it(array)};
        },
        js_object_keys,
        [](Item object, Item key, Item value) {
            return value.item == ITEM_JS_UNDEFINED ? js_delete_property(object, key) :
                js_json_create_data_property(object, key, value);
        },
        [](void* state, Item holder, Item key, Item value) {
            return js_json_make_reviver_context((JsJsonReviveState*)state, holder, key,
                value, js_json_value_has_source(value));
        }
    };
    const JsJsonReviveOps* ops = supplied ? supplied : &defaults;
    RootFrame roots(7);
    if (!roots.valid()) return ItemError;
    uint64_t value_home = 0, child_home = 0;
    Rooted<Item> owner(roots, holder), property(roots, key), function(roots, reviver), value(roots, ItemNull),
        keys(roots, ItemNull), child_key(roots, ItemNull), child(roots, ItemNull);
    value.set(lambda_item_adopt_scalar_home(ops->get(owner.get(), property.get()), &value_home));
    if (item_is_error(value.get())) return value.get();
    if (ops->values->is_object(value.get())) {
        Item array = ops->is_array(value.get());
        if (item_is_error(array)) return array;
        bool indexed = array.item == ITEM_TRUE;
        int64_t length = 0;
        if (indexed) {
            child.set(ops->values->get(value.get(), "length"));
            if (item_is_error(child.get())) return child.get();
            child.set(ops->values->number(child.get()));
            if (item_is_error(child.get())) return child.get();
            double extent = it2d(child.get());
            length = isnan(extent) || extent <= 0 ? 0 : extent >= 9007199254740991.0 ?
                INT64_C(9007199254740991) : (int64_t)floor(extent);
        } else {
            keys.set(ops->keys(value.get()));
            if (item_is_error(keys.get())) return keys.get();
            length = js_array_length(keys.get());
        }
        for (int64_t index = 0; index < length; index++) {
            child_key.set(indexed ? js_to_string(Item{.item = i2it(index)}) : js_elements_get(keys.get(), Item{.item = i2it(index)}));
            if (item_is_error(child_key.get())) return child_key.get();
            child.set(lambda_item_adopt_scalar_home(js_json_revive_with_ops(value.get(), child_key.get(), function.get(), state, ops), &child_home));
            if (item_is_error(child.get())) return child.get();
            // InternalizeJSONProperty ignores a refused delete/definition, but propagates an abrupt completion.
            Item status = ops->write(value.get(), child_key.get(), child.get());
            if (item_is_error(status)) return status;
        }
    }
    child.set(ops->context(state, owner.get(), property.get(), value.get()));
    if (item_is_error(child.get())) return child.get();
    Item args[] = {property.get(), value.get(), child.get()};
    return ops->values->call(function.get(), owner.get(), args, 3);
}

extern "C" Item js_json_parse_full(Item str_item, Item reviver) {
    Item result = js_json_parse(str_item);
    if (result.item == ItemNull.item) return result;

    if (js_is_callable(reviver)) {
        JS_ASSIGN_OR_RETURN(str_val, js_to_string(str_item));
        String* s = it2s(str_val);
        JsJsonSourceList sources;
        if (s) sources = js_json_collect_sources(s->chars);
        JsJsonReviveState state(&sources);
        // Create a wrapper object {"": result} as the root holder
        Item wrapper = js_new_object();
        Item empty_key = ItemEmptyString;
        JS_ASSIGN_OR_RETURN(create_result, js_create_data_property(wrapper, empty_key, result));
        int source_index = 0;
        js_json_build_source_entries(&state, wrapper, empty_key, result, &source_index);
        result = js_json_revive_with_ops(wrapper, empty_key, reviver, &state, NULL);
    }
    return result;
}

// =============================================================================
// JSON.stringify(value, replacer?, space?) — convert Lambda object to JSON string
// =============================================================================

// v20: forward declarations for recursive JSON serialization
// Circular reference detection for JSON.stringify
#define JSON_STRINGIFY_MAX_DEPTH 1024

// Forward declaration: check whether an Item is a hosted pointer-backed JS Symbol.
static bool js_is_symbol_item(Item item);

static Item js_stringify_value(StrBuf* sb, Item value, Item replacer, Item replacer_array,
                               String* gap, int depth, Item holder, Item key,
                               void** visited, int visited_count, bool* out_wrote, const JsJsonStringifyOps* ops);
static void js_stringify_escape_string(StrBuf* sb, const char* s, int len);
JS_FORWARD_STATIC_VOID( js_stringify_escape_string, (StrBuf* sb, const char* s, int len), escape_append_json_string, (sb, s, (size_t)len, true, true))
JS_FORWARD_STATIC_EXPRESSION(bool, js_json_is_raw_json_object, (Item value), (get_type_id(value) == LMD_TYPE_MAP && js_class_id(value) == JS_CLASS_RAW_JSON))

static bool js_json_raw_text_has_illegal_boundary(String* s) {
    if (!s || s->len == 0) return true;
    char first = s->chars[0];
    char last = s->chars[s->len - 1];
    return first == ' ' || first == '\t' || first == '\n' || first == '\r' ||
        last == ' ' || last == '\t' || last == '\n' || last == '\r';
}

static bool js_json_validate_raw_text(String* s) {
    if (js_json_raw_text_has_illegal_boundary(s)) return false;
    char first = s->chars[0];
    if (first == '{' || first == '[') return false;
    if (!js_input) {
        log_error("json rawJSON validation: no input context");
        return false;
    }
    char* buf = LAMBDA_ALLOCA(s->len + 1, char);
    str_copy(buf, s->len + 1, s->chars, s->len);
    bool ok = false;
    parse_json_to_item_strict(js_input, buf, &ok);
    return ok;
}

extern "C" Item js_json_raw_json(Item text) {
    JS_ASSIGN_OR_RETURN(str_val, js_to_string(text));
    String* s = it2s(str_val);
    if (!js_json_validate_raw_text(s)) {
        return js_throw_syntax_error(js_name_item("Unexpected token in JSON"));
    }
    Item obj = js_new_object_with_class(JS_CLASS_RAW_JSON);
    js_set_prototype(obj, ItemNull);
    Item raw_key = js_name_item("rawJSON", 7);
    JS_ASSIGN_OR_RETURN(create_result, js_create_data_property(obj, raw_key, str_val));
    return js_object_freeze(obj);
}

JS_FORWARD_EXPRESSION(Item, js_json_is_raw_json_builtin, (Item value),
    (Item){.item = b2it(js_json_is_raw_json_object(value))})

static Item js_json_array_index_key(int64_t index) {
    // JSON SerializeJSONProperty passes array indices to toJSON/replacer as
    // property-key strings; the packed integer key is only an internal lookup
    // representation and leaked the wrong callback argument type (D7.2.2).
    if (index <= (int64_t)JS_PROPERTY_INDEX_MAX) {
        return js_to_property_key(js_property_index_key(index));
    }
    char key_buf[32];
    int key_len = snprintf(key_buf, sizeof(key_buf), "%lld", (long long)index);
    if (key_len < 0 || key_len >= (int)sizeof(key_buf)) return ItemError;
    return js_name_item(key_buf, (size_t)key_len);
}

static Item js_json_is_array(Item value, bool* out_is_array) {
    *out_is_array = false;
    JS_ASSIGN_OR_RETURN(unwrapped, js_unwrap_proxy_chain(value));
    value = unwrapped;
    TypeId type = get_type_id(value);
    *out_is_array = js_is_js_array(value) &&
        !(type == LMD_TYPE_ARRAY && value.array->is_js_arguments == 1);
    return ItemNull;
}

static Item js_json_length_of_array_like(Item value, int64_t* out_len, const JsJsonStringifyOps* ops) {
    JS_ASSIGN_OR_RETURN(len_value, ops->values->get(value, "length"));
    JS_ASSIGN_OR_RETURN(num_value, ops->values->number(len_value));
    double length = it2d(num_value);
    *out_len = isnan(length) || length <= 0 ? 0 : length >= 9007199254740991.0 ?
        INT64_C(9007199254740991) : (int64_t)floor(length);
    return ItemNull;
}

static void js_stringify_indent(StrBuf* sb, String* gap, int depth) {
    if (!gap || !gap->len) return;
    strbuf_append_char(sb, '\n');
    for (int i = 0; i < depth; i++) strbuf_append_str_n(sb, gap->chars, gap->len);
}

// values and keys stay rooted through toJSON/replacer and recursive property reads.
static Item js_stringify_value(StrBuf* sb, Item value, Item replacer, Item replacer_array,
        String* gap, int depth, Item holder, Item key, void** visited, int visited_count,
        bool* out_wrote, const JsJsonStringifyOps* ops) {
    RootFrame roots(8);
    if (!roots.valid()) return ItemError;
    uint64_t home = 0;
    Rooted<Item> current(roots, lambda_item_adopt_scalar_home(value, &home)),
        function(roots, replacer), property_list(roots, replacer_array), owner(roots, holder),
        property(roots, key), keys(roots, ItemNull), child_key(roots, ItemNull), callback(roots, ItemNull);
    *out_wrote = false;
    if (ops->values->is_object(current.get()) || js_global_is_bigint(current.get())) {
        callback.set(ops->values->get(current.get(), "toJSON"));
        if (item_is_error(callback.get())) return callback.get();
        if (ops->values->is_callable(callback.get())) {
            Item argument = property.get();
            current.set(lambda_item_adopt_scalar_home(ops->values->call(callback.get(), current.get(), &argument, 1), &home));
            if (item_is_error(current.get())) return current.get();
        }
    }
    if (ops->values->is_callable(function.get())) {
        Item args[] = {property.get(), current.get()};
        current.set(lambda_item_adopt_scalar_home(ops->values->call(function.get(), owner.get(), args, 2), &home));
        if (item_is_error(current.get())) return current.get();
    }
    Item payload = ops->unbox(current.get());
    TypeId wrapped = get_type_id(payload);
    if (wrapped == LMD_TYPE_INT || wrapped == LMD_TYPE_FLOAT)
        current.set(lambda_item_adopt_scalar_home(ops->values->number(current.get()), &home));
    else if (wrapped == LMD_TYPE_STRING) current.set(ops->string(current.get()));
    else if (wrapped == LMD_TYPE_BOOL || wrapped == LMD_TYPE_DECIMAL) current.set(payload);
    if (item_is_error(current.get())) return current.get();
    TypeId type = get_type_id(current.get());
    if (ops->raw) {
        callback.set(ops->raw(current.get()));
        if (item_is_error(callback.get())) return callback.get();
        if (get_type_id(callback.get()) == LMD_TYPE_STRING) {
            String* text = it2s(callback.get());
            strbuf_append_str_n(sb, text->chars, text->len);
            *out_wrote = true;
            return ItemNull;
        }
    }
    if (type == LMD_TYPE_UNDEFINED || js_is_symbol_item(current.get()) ||
            ops->values->is_callable(current.get())) return ItemNull;
    if (js_global_is_bigint(current.get()))
        return ops->values->error(false, "Do not know how to serialize a BigInt");
    if (type == LMD_TYPE_NULL) strbuf_append_str(sb, "null");
    else if (type == LMD_TYPE_BOOL) strbuf_append_str(sb, it2b(current.get()) ? "true" : "false");
    else if (type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT) {
        double number = it2d(current.get());
        char text[64];
        if (!isfinite(number)) strbuf_append_str(sb, "null");
        else {
            lambda_finite_double_to_shortest(number, text, sizeof(text));
            strbuf_append_str(sb, text);
        }
    } else if (type == LMD_TYPE_STRING) {
        String* text = it2s(current.get());
        js_stringify_escape_string(sb, text->chars, text->len);
    } else if (ops->values->is_object(current.get())) {
        void* pointer = (void*)(uintptr_t)current.get().item;
        for (int i = 0; i < visited_count; i++)
            if (visited[i] == pointer) return ops->values->error(false, "Converting circular structure to JSON");
        if (depth >= JSON_STRINGIFY_MAX_DEPTH) return ops->values->error(true, "JSON nesting is too deep");
        visited[visited_count++] = pointer;
        JS_ASSIGN_OR_RETURN(brand, ops->is_array(current.get()));
        bool indexed = brand.item == ITEM_TRUE, first = true;
        int64_t length = 0;
        if (indexed) {
            JS_RETURN_IF_ERROR(js_json_length_of_array_like(current.get(), &length, ops));
        } else {
            keys.set(property_list.get().item != ITEM_NULL ? property_list.get() : ops->keys(current.get()));
            if (item_is_error(keys.get())) return keys.get();
            length = js_array_length(keys.get());
        }
        strbuf_append_char(sb, indexed ? '[' : '{');
        for (int64_t i = 0; i < length; i++) {
            child_key.set(indexed ? js_json_array_index_key(i) : js_elements_get(keys.get(), Item{.item = i2it(i)}));
            if (item_is_error(child_key.get())) return child_key.get();
            callback.set(ops->get(current.get(), child_key.get()));
            if (item_is_error(callback.get())) return callback.get();
            // roll back an omitted object member without allocating a buffer for every field.
            size_t previous = sb->length;
            if (!first) strbuf_append_char(sb, ',');
            js_stringify_indent(sb, gap, depth + 1);
            if (!indexed) {
                String* name = it2s(child_key.get());
                js_stringify_escape_string(sb, name->chars, name->len);
                strbuf_append_char(sb, ':');
                if (gap && gap->len) strbuf_append_char(sb, ' ');
            }
            bool wrote = false;
            JS_RETURN_IF_ERROR(js_stringify_value(sb, callback.get(), function.get(), property_list.get(),
                gap, depth + 1, current.get(), child_key.get(), visited, visited_count, &wrote, ops));
            if (!wrote && !indexed) {
                sb->length = previous;
                sb->str[previous] = 0;
            } else {
                if (!wrote) strbuf_append_str(sb, "null");
                first = false;
            }
        }
        if (!first) js_stringify_indent(sb, gap, depth);
        strbuf_append_char(sb, indexed ? ']' : '}');
    } else return ItemNull;
    *out_wrote = true;
    return ItemNull;
}

// Strict-mode delete rejection: same TypeError shape for a frozen object, a
// non-configurable own property, and a nullish base.
static Item js_throw_delete_rejected(Item key, const char* owner) {
    String* sk = (get_type_id(key) == LMD_TYPE_STRING) ? it2s(key) : NULL;
    char msg[256];
    snprintf(msg, sizeof(msg), "Cannot delete property '%.*s' of %s",
             sk ? (int)sk->len : 0, sk ? sk->chars : "", owner);
    return js_throw_value(js_new_error_with_name(js_name_item("TypeError"),
        js_name_item(msg)));
}

Item js_json_stringify_with_ops(Item value, Item replacer, Item space, const JsJsonStringifyOps* supplied) {
    static const JsJsonStringifyOps defaults = {
        &js_collection_default_ops, js_get_reference,
        [](Item value) {
            bool indexed = false;
            Item status = js_json_is_array(value, &indexed);
            return item_is_error(status) ? status : Item{.item = b2it(indexed)};
        },
        js_object_keys, js_to_string,
        [](Item value) {
            if (get_type_id(value) == LMD_TYPE_MAP) {
                JsClass kind = js_class_id(value);
                if (kind == JS_CLASS_NUMBER || kind == JS_CLASS_STRING || kind == JS_CLASS_BOOLEAN || kind == JS_CLASS_BIGINT) {
                    bool own = false;
                    Item payload = js_map_shape_lookup_ext(value.map, "__primitiveValue__", 18, &own);
                    if (own) return payload;
                }
            }
            return Item{.item = ITEM_JS_UNDEFINED};
        },
        js_new_object, js_create_data_property,
        [](Item value) {
            return js_json_is_raw_json_object(value) ? js_get_reference(value, js_name_item("rawJSON", 7)) :
                Item{.item = ITEM_JS_UNDEFINED};
        }
    };
    const JsJsonStringifyOps* ops = supplied ? supplied : &defaults;
    RootFrame roots(7);
    if (!roots.valid()) return ItemError;
    uint64_t home = 0, space_home = 0;
    Rooted<Item> input(roots, lambda_item_adopt_scalar_home(value, &home)), function(roots, replacer),
        spacing(roots, lambda_item_adopt_scalar_home(space, &space_home)), properties(roots, ItemNull),
        name(roots, ItemNull), owner(roots, ItemNull), gap(roots, ItemNull);
    // PropertyList processing precedes observable coercion of the space argument.
    if (!ops->values->is_callable(function.get())) {
        JS_ASSIGN_OR_RETURN(brand, ops->is_array(function.get()));
        if (brand.item == ITEM_TRUE) {
            int64_t length = 0;
            JS_RETURN_IF_ERROR(js_json_length_of_array_like(function.get(), &length, ops));
            properties.set(Item{.array = array_plain()});
            if (!properties.get().array) return ItemError;
            for (int64_t i = 0; i < length; i++) {
                name.set(js_json_array_index_key(i));
                if (item_is_error(name.get())) return name.get();
                name.set(ops->get(function.get(), name.get()));
                if (item_is_error(name.get())) return name.get();
                TypeId type = get_type_id(name.get());
                TypeId wrapped = get_type_id(ops->unbox(name.get()));
                if (type != LMD_TYPE_STRING && type != LMD_TYPE_INT && type != LMD_TYPE_FLOAT &&
                        wrapped != LMD_TYPE_STRING && wrapped != LMD_TYPE_INT && wrapped != LMD_TYPE_FLOAT) continue;
                name.set(ops->string(name.get()));
                if (item_is_error(name.get())) return name.get();
                String* text = it2s(name.get());
                bool duplicate = false;
                Array* list = properties.get().array;
                for (int64_t j = 0; j < list->length; j++) {
                    String* previous = it2s(list->items[j]);
                    if (previous->len == text->len && !memcmp(previous->chars, text->chars, text->len)) { duplicate = true; break; }
                }
                if (!duplicate) {
                    if (!array_reserve_append_slots(list, 1)) return ItemError;
                    array_push_verbatim(list, name.get());
                }
            }
        }
        function.set(ItemNull);
    }
    TypeId wrapped = get_type_id(ops->unbox(spacing.get()));
    if (wrapped == LMD_TYPE_INT || wrapped == LMD_TYPE_FLOAT) spacing.set(ops->values->number(spacing.get()));
    else if (wrapped == LMD_TYPE_STRING) spacing.set(ops->string(spacing.get()));
    if (item_is_error(spacing.get())) return spacing.get();
    TypeId space_type = get_type_id(spacing.get());
    if (space_type == LMD_TYPE_INT || space_type == LMD_TYPE_FLOAT) {
        double number = it2d(spacing.get());
        int count = isnan(number) || number <= 0 ? 0 : number >= 10 ? 10 : (int)number;
        gap.set(Item{.item = s2it(heap_create_name("          ", count))});
    } else if (space_type == LMD_TYPE_STRING) {
        gap.set(js_str_substring_utf16(spacing.get(), 0, 10));
        if (item_is_error(gap.get())) return gap.get();
    }
    owner.set(ops->object());
    if (item_is_error(owner.get())) return owner.get();
    name.set(ItemEmptyString);
    JS_RETURN_IF_ERROR(ops->create(owner.get(), name.get(), input.get()));
    StrBuf* buffer = strbuf_new();
    if (!buffer) return ItemError;
    void* visited[JSON_STRINGIFY_MAX_DEPTH];
    bool wrote = false;
    Item result = js_stringify_value(buffer, input.get(), function.get(), properties.get(),
        gap.get().item == ITEM_NULL ? NULL : it2s(gap.get()), 0, owner.get(), name.get(), visited, 0, &wrote, ops);
    if (!item_is_error(result)) {
        String* output = wrote ? heap_strcpy(buffer->str, buffer->length) : NULL;
        result = !wrote ? Item{.item = ITEM_JS_UNDEFINED} : output ? Item{.item = s2it(output)} : ItemError;
    }
    strbuf_free(buffer);
    return result;
}
extern "C" Item js_json_stringify_full(Item value, Item replacer, Item space) {
    return js_json_stringify_with_ops(value, replacer, space, NULL);
}
JS_FORWARD_ITEM(js_json_stringify, (Item value), js_json_stringify_full, (value, ItemNull, ItemNull))

// =============================================================================
// delete operator — remove property from object
// =============================================================================

static Item js_delete_map_property(Item obj, Item key, bool strict) {
    if (get_type_id(obj) != LMD_TYPE_MAP) return (Item){.item = b2it(true)};
    // Canonicalize key via ToPropertyKey so tombstones match the shape entry
    // created by the corresponding get/set/defineProperty path.
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    js_intrinsic_note_property_mutation(obj, key);
    key = js_property_storage_key(key);
    // v16: Frozen objects reject property deletion
    {
        Map* m = obj.map;
        if (js_map_own_flag(m, "__frozen__", 10, false)) {
            if (strict) return js_throw_delete_rejected(key, "a frozen object");
            return (Item){.item = b2it(false)};
        }
    }
    // v16: Non-configurable properties cannot be deleted
    if (get_type_id(key) == LMD_TYPE_STRING) {
        String* str_key = it2s(key);
        if (str_key && property_key_requires_identity(str_key)) {
            NameId identity_id = property_key_id(str_key);
            ShapeEntry* entry = js_find_shape_entry_name_id(obj, identity_id);
            if (!entry) return (Item){.item = b2it(true)};
            // A Symbol's diagnostic text cannot identify its descriptor; use
            // the installed record for both the configurability check and tombstone.
            if (!jspd_is_configurable(entry)) {
                if (strict) return js_throw_type_error("Cannot delete non-configurable property");
                return (Item){.item = b2it(false)};
            }
            js_shape_entry_update_flags_name_id(obj, identity_id, JSPD_DELETED, 0);
            return (Item){.item = b2it(true)};
        }
        if (str_key && str_key->len < 200) {
            // The empty string is an ordinary PropertyKey (JSON's root
            // holder uses it), so it must take the same descriptor path.
            // Phase 2c fast path: consult ShapeEntry::flags first.
            int fp = js_prop_attrs_fast_path(obj, str_key->chars, (int)str_key->len, JSPD_NON_CONFIGURABLE);
            bool is_nc = false;
            if (fp == 0) {
                is_nc = true;
            }
            if (is_nc) {
                if (strict) return js_throw_delete_rejected(key, "#<Object>");
                return (Item){.item = b2it(false)};
            }
        }
    }
    // Mark property as deleted through ShapeEntry flags. Object.keys,
    // hasOwnProperty, in, JSON.stringify, and prototype lookup all read this
    // through js_own_shape_slot_status/js_ordinary_* helpers.
    if (get_type_id(key) == LMD_TYPE_STRING) {
        String* str_key = it2s(key);
        if (str_key && str_key->len > 0 && str_key->len < 200) {
            // Probe-then-clear pattern. `js_props_query_*` is shape-first, so
            // clear each non-default flag only when the current descriptor
            // state requires it.
            int kl = (int)str_key->len;
            const char* kc = str_key->chars;
            ShapeEntry* _se = js_find_shape_entry(obj, kc, kl);
            if (!js_props_query_writable(obj.map, _se, kc, kl))
                js_attr_set_writable(obj, kc, kl, /*writable=*/true);
            // Clear non-configurable
            if (!js_props_query_configurable(obj.map, _se, kc, kl))
                js_attr_set_configurable(obj, kc, kl, /*configurable=*/true);
            // Clear non-enumerable
            if (!js_props_query_enumerable(obj.map, _se, kc, kl))
                js_attr_set_enumerable(obj, kc, kl, /*enumerable=*/true);
            // AT-3: legacy __get_<name>/__set_<name> tombstone writes retired.
            // Post-AT-1 accessors are stored as IS_ACCESSOR shape entry under
            // the property name; the helper below clears IS_ACCESSOR and sets
            // JSPD_DELETED.
        }
    }
    Map* m = obj.map;
    TypeMap* map_type = m ? (TypeMap*)m->type : NULL;
#ifndef NDEBUG
    assert(!map_type || typemap_ptr_is_plausible(map_type));
#endif
    if (m && get_type_id(key) == LMD_TYPE_STRING) {
        String* str_key = it2s(key);
        if (str_key) {
            if (map_type && map_type->shape) {
                js_shape_mark_deleted_own(obj, str_key->chars, (int)str_key->len,
                                           false);
            }
        }
    }
    return (Item){.item = b2it(true)};
}

static Item js_delete_string_exotic_property(Item obj, Item key,
                                             bool strict, Item* out_result,
                                             bool* out_handled) {
    if (out_result) *out_result = ItemNull;
    if (out_handled) *out_handled = false;
    if (get_type_id(obj) != LMD_TYPE_MAP || js_class_id(obj) != JS_CLASS_STRING ||
        get_type_id(key) != LMD_TYPE_STRING) {
        return js_status_ok();
    }
    String* sk = it2s(key);
    bool reject = false;
    if (sk && sk->len == 6 && strncmp(sk->chars, "length", 6) == 0) {
        reject = true;
    } else if (js_string_exotic_index_in_range(obj, sk)) {
        reject = true;
    }
    if (reject) {
        if (strict) return js_throw_type_error("Cannot delete non-configurable property");
        if (out_result) *out_result = (Item){.item = b2it(false)};
        if (out_handled) *out_handled = true;
        return js_status_ok();
    }
    return js_status_ok();
}

static Item js_delete_function_property(Item obj, Item key) {
    JsFuncProps* fn = (JsFuncProps*)obj.function;
    if (fn && (fn->flags & JS_FUNC_FLAG_LAZY_METADATA) != 0) {
        // A tombstone can later be re-added, so it needs the same prefix as an
        // eagerly finalized function before it changes ordinary key order.
        js_function_materialize_all_lazy_metadata_properties(obj);
        fn = (JsFuncProps*)obj.function;
    }
    // Ensure properties_map exists
    if (fn->properties_map.item == 0) {
        fn->properties_map = js_new_object();
        js_function_root_item_if_needed(fn, &fn->properties_map);
    }
    Item prop_key = js_property_storage_key(js_to_property_key(key));
    if (get_type_id(prop_key) == LMD_TYPE_STRING) {
        String* prototype_key = it2s(prop_key);
        if (prototype_key && prototype_key->len == 9 &&
            memcmp(prototype_key->chars, "prototype", 9) == 0 &&
            js_function_has_own_prototype(obj)) {
            // The non-configurable decision must come from the materialized
            // descriptor, not from an executable-side virtual property.
            Item materialized = js_get_key_default(obj, prop_key);
            if (item_is_error(materialized)) return materialized;
        }
    }
    if (get_type_id(prop_key) == LMD_TYPE_STRING) {
        String* identity_key = it2s(prop_key);
        if (identity_key && property_key_requires_identity(identity_key)) {
            NameId identity_id = property_key_id(identity_key);
            ShapeEntry* entry = js_find_shape_entry_name_id(fn->properties_map, identity_id);
            if (!entry) return (Item){.item = b2it(true)};
            if (!jspd_is_configurable(entry)) return (Item){.item = b2it(false)};
            js_shape_entry_update_flags_name_id(fn->properties_map, identity_id,
                JSPD_DELETED, 0);
            return (Item){.item = b2it(true)};
        }
    }
    if (get_type_id(key) == LMD_TYPE_STRING) {
        String* sk = it2s(key);
        // Honor non-configurable shape flags on properties_map.
        if (sk && sk->len > 0 && sk->len < 200 &&
            fn->properties_map.item != 0 &&
            get_type_id(fn->properties_map) == LMD_TYPE_MAP) {
            // Stage A3.2: shape-flag-first non-configurable check on fn props map.
            ShapeEntry* _se = js_find_shape_entry(fn->properties_map, sk->chars, (int)sk->len);
            if (!js_props_query_configurable(fn->properties_map.map, _se,
                                              sk->chars, (int)sk->len)) {
                return (Item){.item = b2it(false)};
            }

        }
    }
    // Mark the real backing property deleted after descriptor validation.
    if (get_type_id(prop_key) == LMD_TYPE_STRING) {
        String* sk = it2s(prop_key);
        if (sk && sk->len > 0) {
            js_shape_mark_deleted_own(fn->properties_map, sk->chars, (int)sk->len,
                                       /*create_if_missing=*/true);
        }
    }
    return (Item){.item = b2it(true)};
}

static Item js_delete_array_property(Item obj, Item key, bool strict) {
    Array* arr = obj.array;
    Item property_key = js_property_storage_key(js_to_property_key(key));
    key = property_key;
    if (get_type_id(property_key) == LMD_TYPE_STRING) {
        String* identity_key = it2s(property_key);
        if (identity_key && property_key_requires_identity(identity_key)) {
            if (!js_array_has_props(arr)) return (Item){.item = b2it(true)};
            Item props_item = (Item){.map = js_array_props(arr)};
            NameId identity_id = property_key_id(identity_key);
            ShapeEntry* entry = js_find_shape_entry_name_id(props_item, identity_id);
            if (!entry) return (Item){.item = b2it(true)};
            if (!jspd_is_configurable(entry)) {
                if (strict) return js_throw_type_error("Cannot delete non-configurable property");
                return (Item){.item = b2it(false)};
            }
            js_shape_entry_update_flags_name_id(props_item, identity_id,
                JSPD_DELETED, 0);
            return (Item){.item = b2it(true)};
        }
    }
    if (get_type_id(key) == LMD_TYPE_STRING) {
        String* sk = it2s(key);
        if (sk && sk->len == 6 && strncmp(sk->chars, "length", 6) == 0) {
            if (arr->is_js_arguments == 1 && js_array_has_props(arr)) {
                Item pm_item = (Item){.map = js_array_props(arr)};
                js_shape_mark_deleted_own(pm_item, "length", 6, /*create_if_missing=*/true);
                return (Item){.item = b2it(true)};
            }
            if (strict) {
                return js_throw_type_error("Cannot delete non-configurable property");
            }
            return (Item){.item = b2it(false)};
        }
    }
    // Convert key to numeric index
    int64_t idx = -1;
    js_array_item_to_index(key, &idx);
    if (idx >= 0 && idx < arr->length) {
        if (js_is_ordinary_numeric_array(obj)) {
            // A numeric buffer cannot encode a hole; promote before publishing
            // the deleted sentinel so its physical tag and elements state stay
            // consistent with the new sparse value.
            if (!js_array_promote_numeric(obj)) return (Item){.item = b2it(false)};
            arr = obj.array;
        }
        // Check companion-map ShapeEntry flags before deleting.
        if (js_array_has_props(arr)) {
            // Stage A1: ToPropertyKey — uniform stringification.
            Item k_str = js_property_storage_key(js_to_property_key(key));
            if (get_type_id(k_str) == LMD_TYPE_STRING) {
                String* ks = it2s(k_str);
                if (ks) {
                    Map* pm = js_array_props(arr);
                    // Stage A3.2: shape-flag-first non-configurable check.
                    Item pm_item = (Item){.map = pm};
                    ShapeEntry* _se = js_find_shape_entry(pm_item, ks->chars, (int)ks->len);
                    if (!js_props_query_configurable(pm, _se, ks->chars, (int)ks->len)) {
                        if (strict) {
                            return js_throw_type_error("Cannot delete non-configurable property");
                        }
                        return (Item){.item = b2it(false)};
                    }
                }
            }
        }
        if (idx < container_dense_capacity(arr)) {
            arr->items[idx] = (Item){.item = JS_DELETED_SENTINEL_VAL};
        }
        js_array_sparse_delete_index(obj, idx);
        // Arguments exotic objects: deleting a mapped index breaks the
        // ParameterMap link, so later re-defining the index must not
        // update the formal parameter binding.
        if (arr->is_js_arguments == 1 && js_array_has_props(arr)) {
            Item pm_item = (Item){.map = js_array_props(arr)};
            char marker_key[64];
            snprintf(marker_key, sizeof(marker_key), "__arg_unmapped_%lld", (long long)idx);
            js_set_key_default(pm_item,
                js_name_item(marker_key, strlen(marker_key)),
                (Item){.item = b2it(true)});
        }
        // Clear descriptor state in the companion map so the index is no
        // longer treated as an own property after delete.
        if (js_array_has_props(arr)) {
            // Stage A1: ToPropertyKey — uniform stringification.
            Item k_str = js_property_storage_key(js_to_property_key(key));
            if (get_type_id(k_str) == LMD_TYPE_STRING) {
                String* ks = it2s(k_str);
                if (ks && ks->len > 0 && ks->len < 200) {
                    Item pm_item = (Item){.map = js_array_props(arr)};
                    // A virtual accessor remains descriptor-owned while
                    // tombstoned. js_own_shape_slot_status checks DELETED
                    // before IS_ACCESSOR, preserving the -1 offset invariant.
                    ShapeEntry* _se = js_find_shape_entry(pm_item, ks->chars, (int)ks->len);
                    if (_se) {
                        js_shape_entry_update_flags(pm_item, ks->chars, (int)ks->len, 0,
                            (uint8_t)(JSPD_NON_WRITABLE | JSPD_NON_ENUMERABLE | JSPD_NON_CONFIGURABLE));
                    }
                    js_shape_mark_deleted_own(pm_item, ks->chars, (int)ks->len,
                                               /*create_if_missing=*/false);
                }
            }
        }
        if (!arr->is_js_arguments &&
                container_js_elements_kind((Container*)arr) != JS_ELEMENTS_SPARSE_TAGGED) {
            // Deleting a present indexed element creates a hole; packed
            // states therefore transition monotonically to holey storage.
            container_set_js_elements_kind((Container*)arr,
                                           JS_ELEMENTS_HOLEY_TAGGED);
        }
        return (Item){.item = b2it(true)};
    }
    // Non-numeric or out-of-range key: route through Stage A1.12 kernel
    // on the array's companion map. Kernel performs the same configurable
    // check (via js_props_query_configurable), tombstones the 5 marker
    // prefixes, clears IS_ACCESSOR shape-flag, and writes the bare-key
    // sentinel — superset of what the legacy code did inline.
    if (js_array_has_props(arr)) {
        Map* pm = js_array_props(arr);
        Item pm_item = (Item){.map = pm};
        // Stage A1: ToPropertyKey so Symbol NameId routes and FLOAT keys
        // are canonicalized identically to define-property time.
        Item k = js_property_storage_key(js_to_property_key(key));
        if (get_type_id(k) == LMD_TYPE_STRING) {
            String* ks = it2s(k);
            if (ks && ks->len > 0 && ks->len < 200) {
                if (!js_ordinary_delete(pm_item, ks->chars, (int)ks->len)) {
                    if (strict) {
                        return js_throw_type_error("Cannot delete non-configurable property");
                    }
                    return (Item){.item = b2it(false)};
                }
            }
        }
    }
    return (Item){.item = b2it(true)};
}

extern "C" Item js_delete_property(Item obj, Item key) {
    MvpLmdRealmScope mvp_owner_scope(mvp_lmd_property_program(obj));
    if (mvp_lmd_program_library() && mvp_lmd_owns_properties(obj)) {
        RootFrame roots(2);
        Rooted<Item> owner_root(roots, obj), key_root(roots, key);
        key_root.set(mvp_lmd_property_key(key_root.get()));
        // MVP deletes rebuild storage; native tombstones are invisible to its shape reads.
        return item_is_error(key_root.get()) ? key_root.get() :
            mvp_lmd_property_with_receiver(owner_root.get(), key_root.get(), ItemNull,
                LMD_PROP_DELETE, owner_root.get());
    }
    // TypeError if base is null or undefined (non-object-coercible)
    // But only when the preceding operation did not return an ERROR Item.
    if (obj.item == ITEM_NULL || obj.item == ITEM_JS_UNDEFINED) {
        return js_throw_delete_rejected(key,
            (obj.item == ITEM_NULL) ? "null" : "undefined");
    }
    if (js_is_resting_error(obj)) {
        JS_ASSIGN_OR_RETURN(property_key, js_to_property_key(key));
        String* name = get_type_id(property_key) == LMD_TYPE_STRING ? it2s(property_key) : NULL;
        return (Item){.item = b2it(!name || js_error_delete_own_property(obj,
            name->chars, (int)name->len))};
    }
    Item exotic_result = ItemNull;
    if (js_dispatch_property_op(JS_EXOTIC_DELETE, obj, 0, key, obj,
            ItemNull, ItemNull, false, &exotic_result)) return exotic_result;
    bool string_exotic_handled = false;
    JS_ASSIGN_OR_RETURN(string_exotic_status, js_delete_string_exotic_property(
        obj, key, false, &exotic_result, &string_exotic_handled));
    if (string_exotic_handled) return exotic_result;
    // v23: Handle function property deletion (name, length, prototype, custom)
    if (get_type_id(obj) == LMD_TYPE_FUNC) {
        return js_delete_function_property(obj, key);
    }
    // v25: Handle array element deletion — set element to sentinel to create "hole"
    if (js_is_js_array(obj)) {
        // ARRAY_NUM shares ordinary Array identity, so deletion must enter the
        // hole-producing array path before the generic Map fallback; otherwise
        // a successful delete leaves the numeric slot present.
        return js_delete_array_property(obj, key, false);
    }
    return js_delete_map_property(obj, key, false);
}

// =============================================================================
// v12: encodeURIComponent / decodeURIComponent / atob / btoa
// =============================================================================

// helper: throw DOMException with InvalidCharacterError
static Item js_throw_domexception_invalid_char(const char* msg) {
    Item msg_item = js_name_item(msg, strlen(msg));
    Item name_item = js_name_item("InvalidCharacterError", 21);
    Item ex = js_domexception_new(msg_item, name_item);
    return js_throw_value(ex);
}

extern "C" Item js_string_from_latin1(const unsigned char* bytes, size_t length) {
    if (length > (SIZE_MAX - 1) / 2) return ItemError;
    lam::Temp<char> text = lam::temp_array<char>(length * 2 + 1, MEM_CAT_JS_RUNTIME);
    if (!text) return ItemError;
    size_t written = 0;
    for (size_t i = 0; i < length; i++) {
        char encoded[4];
        size_t size = utf8_encode(bytes[i], encoded);
        memcpy(text.get() + written, encoded, size);
        written += size;
    }
    return (Item){.item = s2it(heap_create_name(text.get(), written))};
}

extern "C" Item js_atob(Item str_item) {
    RootFrame roots(1);
    Rooted<Item> text(roots, js_to_string(str_item));
    JS_RETURN_IF_ERROR(text.get());
    String* s = it2s(text.get());
    if (!s || s->len == 0) return ItemEmptyString;

    const char* src = s->chars;
    int src_len = s->len;

    // Step 1: remove ASCII whitespace from data
    char* cleaned = (char*)mem_alloc(src_len + 1, MEM_CAT_JS_RUNTIME);
    if (!cleaned) return ItemEmptyString;
    int clen = 0;
    for (int i = 0; i < src_len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') continue;
        cleaned[clen++] = (char)c;
    }

    // Step 2: if length % 4 == 0, remove 1-2 trailing '='
    if (clen % 4 == 0) {
        if (clen > 0 && cleaned[clen - 1] == '=') clen--;
        if (clen > 0 && cleaned[clen - 1] == '=') clen--;
    }

    // HTML ignores only ASCII whitespace; the shared decoder also accepts VT.
    for (int i = 0; i < clen; i++) {
        unsigned char c = (unsigned char)cleaned[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '+' || c == '/') continue;
        mem_free(cleaned);
        return js_throw_domexception_invalid_char("Invalid character");
    }

    // Step 3: if length % 4 == 1, throw InvalidCharacterError
    if (clen % 4 == 1) {
        mem_free(cleaned);
        return js_throw_domexception_invalid_char("Invalid character");
    }

    size_t out_len = 0;
    uint8_t* decoded = clen == 0 ? NULL :
        base64_decode_variant(cleaned, (size_t)clen, &out_len, BASE64_STD);
    if (clen != 0 && !decoded) {
        mem_free(cleaned);
        return js_throw_domexception_invalid_char("Invalid character");
    }

    // decoded bytes are Latin1 code units, even when they resemble valid UTF-8.
    Item result = js_string_from_latin1(decoded, out_len);
    if (decoded) mem_free(decoded);
    mem_free(cleaned);
    return result;
}

extern "C" Item js_btoa(Item str_item) {
    RootFrame roots(1);
    Rooted<Item> text(roots, js_to_string(str_item));
    JS_RETURN_IF_ERROR(text.get());
    String* s = it2s(text.get());
    if (!s || s->len == 0) return ItemEmptyString;

    // btoa encodes Latin1 units rather than their internal UTF-8 storage bytes.
    lam::Temp<uint8_t> bytes = lam::temp_array<uint8_t>(s->len, MEM_CAT_JS_RUNTIME);
    if (!bytes) return ItemError;
    Utf16Iterator iterator = {(const unsigned char*)s->chars, (int64_t)s->len, 0, -1};
    uint16_t unit;
    size_t src_len = 0;
    while (utf16_iterator_next(&iterator, &unit)) {
        if (unit > 255) {
            return js_throw_domexception_invalid_char(
                "The string to be encoded contains characters outside of the Latin1 range.");
        }
        bytes.get()[src_len++] = (uint8_t)unit;
    }
    size_t out_len = base64_encoded_len((size_t)src_len, BASE64_STD);
    char* buf = (char*)mem_alloc(out_len + 1, MEM_CAT_JS_RUNTIME);
    if (!buf) return ItemEmptyString;

    size_t out = base64_encode(bytes.get(), src_len, buf, BASE64_STD);

    String* result = heap_create_name(buf, (int)out);
    mem_free(buf);
    return (Item){.item = s2it(result)};
}

// ES spec: encodeURI/encodeURIComponent must throw URIError for lone surrogates.
// In CESU-8 (how Lambda stores JS strings), surrogates appear as:
//   High surrogates U+D800-U+DBFF: ED A0 80 - ED AF BF
//   Low surrogates  U+DC00-U+DFFF: ED B0 80 - ED BF BF
// A valid pair is high followed immediately by low. Anything else is lone.
static bool js_has_lone_surrogate(const char* s, int len) {
    for (int i = 0; i < len; ) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0xED && i + 2 < len) {
            unsigned char b1 = (unsigned char)s[i + 1];
            if (b1 >= 0xA0 && b1 <= 0xAF) {
                // high surrogate — check for following low surrogate
                if (i + 5 < len && (unsigned char)s[i + 3] == 0xED) {
                    unsigned char nb1 = (unsigned char)s[i + 4];
                    if (nb1 >= 0xB0 && nb1 <= 0xBF) {
                        i += 6; // valid pair, skip both
                        continue;
                    }
                }
                return true; // lone high surrogate
            } else if (b1 >= 0xB0 && b1 <= 0xBF) {
                return true; // lone low surrogate (not preceded by high)
            }
            i += 3; // non-surrogate ED sequence
        } else if (c >= 0xF0) { i += 4; }
        else if (c >= 0xE0) { i += 3; }
        else if (c >= 0xC0) { i += 2; }
        else { i += 1; }
    }
    return false;
}

// Percent-encode / decode straight into a stack buffer where the string fits.
// The byte-level rules (keep sets, %XX emission, strict UTF-8 validation) live
// in lib/url.c; what stays here is Item/String boxing and the identity
// short-circuit, which only the JS value model can express.
#define JS_URI_DECODE_STACK_BYTES 512
#define JS_URI_ENCODE_STACK_BYTES 768

// Decode into `result`. Returns false only when the input is malformed, which
// is the caller's cue to raise URIError — there is no second decoder to retry
// with, so a rejected string is parsed exactly once.
static bool js_uri_decode_to_item(String* s, bool component, Item* result) {
    if (!s || s->len <= 0) return false;
    char stack_buf[JS_URI_DECODE_STACK_BYTES];
    char* out = stack_buf;
    bool heap_out = false;
    // percent-decoding never grows its input, so s->len bytes always suffice
    if ((size_t)s->len > sizeof(stack_buf)) {
        out = (char*)mem_alloc((size_t)s->len + 1, MEM_CAT_TEMP);
        if (!out) return false;
        heap_out = true;
    }
    size_t out_len = 0;
    bool ok = url_decode_strict(s->chars, (size_t)s->len, component, out, &out_len);
    if (ok) {
        // Decoded URI text is value data and may contain non-ASCII UTF-8.
        *result = js_make_small_string(out, (int)out_len,
            str_is_ascii(out, out_len));
    }
    if (heap_out) mem_free(out);
    return ok;
}

// Encode cannot fail: the lone-surrogate URIError check runs before this.
static Item js_uri_encode_to_item(Item str_val, String* s, bool component) {
    const uint8_t* keep = component ? URL_KEEP_COMPONENT : URL_KEEP_URI;
    bool changed = false;
    size_t out_len = url_encode_measure(s->chars, (size_t)s->len, keep, false, &changed);
    // nothing needed escaping: hand back the original immutable string uncopied
    if (!changed) return str_val;

    char stack_buf[JS_URI_ENCODE_STACK_BYTES];
    char* out = stack_buf;
    bool heap_out = false;
    if (out_len > sizeof(stack_buf)) {
        out = (char*)mem_alloc(out_len + 1, MEM_CAT_TEMP);
        // parity with the previous allocating encoder, which also degraded to ""
        if (!out) return ItemEmptyString;
        heap_out = true;
    }
    size_t j = url_encode_write(s->chars, (size_t)s->len, keep, false, out);
    // URI output is ASCII value data, not a structural name. Interning every
    // distinct result retained exhaustive-call intermediates for the batch.
    Item encoded = js_make_small_string(out, (int)j, true);
    if (heap_out) mem_free(out);
    return encoded;
}

static bool js_uri_try_decode_four_byte_cp(String* s, uint32_t* cp_out) {
    if (!s || s->len != 12) return false;
    if (s->chars[0] != '%' || s->chars[3] != '%' ||
        s->chars[6] != '%' || s->chars[9] != '%') return false;

#define JS_URI_FAST_HEX_VALUE(ch) \
    (((ch) >= '0' && (ch) <= '9') ? ((ch) - '0') : \
    (((ch) >= 'A' && (ch) <= 'F') ? ((ch) - 'A' + 10) : \
    (((ch) >= 'a' && (ch) <= 'f') ? ((ch) - 'a' + 10) : -1)))

    int b0_high = JS_URI_FAST_HEX_VALUE(s->chars[1]);
    int b0_low = JS_URI_FAST_HEX_VALUE(s->chars[2]);
    int b1_high = JS_URI_FAST_HEX_VALUE(s->chars[4]);
    int b1_low = JS_URI_FAST_HEX_VALUE(s->chars[5]);
    int b2_high = JS_URI_FAST_HEX_VALUE(s->chars[7]);
    int b2_low = JS_URI_FAST_HEX_VALUE(s->chars[8]);
    int b3_high = JS_URI_FAST_HEX_VALUE(s->chars[10]);
    int b3_low = JS_URI_FAST_HEX_VALUE(s->chars[11]);
    if ((b0_high | b0_low | b1_high | b1_low | b2_high | b2_low | b3_high | b3_low) < 0) return false;
    unsigned int byte0 = (unsigned int)((b0_high << 4) | b0_low);
    unsigned int byte1 = (unsigned int)((b1_high << 4) | b1_low);
    unsigned int byte2 = (unsigned int)((b2_high << 4) | b2_low);
    unsigned int byte3 = (unsigned int)((b3_high << 4) | b3_low);

#undef JS_URI_FAST_HEX_VALUE

    if (byte0 < 0xF0 || byte0 > 0xF4) return false;
    if ((byte1 & 0xC0) != 0x80 || (byte2 & 0xC0) != 0x80 || (byte3 & 0xC0) != 0x80) {
        return false;
    }
    unsigned int cp = ((byte0 & 0x07) << 18) | ((byte1 & 0x3F) << 12) |
                      ((byte2 & 0x3F) << 6) | (byte3 & 0x3F);
    if (cp < 0x10000 || cp > 0x10FFFF) return false;
    *cp_out = (uint32_t)cp;
    return true;
}

static bool js_uri_try_decode_four_byte_escape(String* s, Item* result) {
    uint32_t cp = 0;
    if (!js_uri_try_decode_four_byte_cp(s, &cp)) return false;
    *result = js_uri_make_four_byte_string_from_cp(cp);
    return true;
}

static Item js_uri_make_four_byte_string_from_cp(uint32_t cp) {
    int b0 = 0xF0 | (int)(cp >> 18);
    int b1 = 0x80 | (int)((cp >> 12) & 0x3F);
    int b2 = 0x80 | (int)((cp >> 6) & 0x3F);
    int b3 = 0x80 | (int)(cp & 0x3F);
    char decoded[4];
    decoded[0] = (char)b0;
    decoded[1] = (char)b1;
    decoded[2] = (char)b2;
    decoded[3] = (char)b3;
    Item result = js_uri_make_four_byte_string(decoded);
    if (js_global_string_caches_ensure_roots()) {
        g_uri_last_four_byte_string = result;
        g_uri_last_four_byte_cp = cp;
        g_uri_last_four_byte_epoch = js_get_heap_epoch();
    }
    return result;
}

Item js_uri_transform_string(Item text, bool component, bool decode,
        Item (*malformed)(const char*)) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> source(roots, text);
    String* s = it2s(source.get());
    if (!decode) {
        if (!s || s->len == 0) return ItemEmptyString;
        if (js_has_lone_surrogate(s->chars, s->len))
            return malformed ? malformed("URI malformed") : js_throw_named_error_text("URIError", "URI malformed");
        return js_uri_encode_to_item(source.get(), s, component);
    }
    bool cache_rooted = js_global_string_caches_ensure_roots();
    if (!s || s->len == 0) return ItemEmptyString;
    if (!js_string_has_percent(s)) return source.get();
    int64_t cached_cp = js_string_last_four_byte_uri_escape_cp(source.get());
    if (cached_cp >= 0) return js_uri_make_four_byte_string_from_cp((uint32_t)cached_cp);
    Item decoded_result = ItemNull;
    if (js_uri_try_decode_four_byte_escape(s, &decoded_result)) return decoded_result;
    if (js_uri_decode_to_item(s, component, &decoded_result)) return decoded_result;

    // the decode core already rejected this string; malformed input reaches the
    // URIError path without a second parse by a fallback decoder
    if (malformed) return malformed("URI malformed");
    if (!cache_rooted) return js_throw_named_error_text("URIError", "URI malformed");
    // only the default LJS path owns these realm cache slots.
    Item* error_cache = component ? &js_decode_uri_component_error : &js_decode_uri_error;
    uint64_t* error_epoch = component ? &js_decode_uri_component_error_epoch : &js_decode_uri_error_epoch;
    bool cache_hit = error_cache->item &&
        *error_epoch == js_get_heap_epoch();
    js_opt_trace_record(cache_hit ? JS_OPT_URI_ERROR_CACHE_HIT :
        JS_OPT_URI_ERROR_CACHE_MISS, JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
    // Cache URIError object per-epoch to avoid expensive error creation
    // in hot loops (e.g., test262 tests that iterate 65000+ code points).
    if (!cache_hit) {
        // D6.3.3: the canonical constructor roots name and message across
        // both allocations; two local heap_create_name calls did not.
        *error_cache = js_new_named_error("URIError", "URI malformed");
        *error_epoch = js_get_heap_epoch();
    }
    return js_throw_value(*error_cache);
}
// ToString belongs to the frontend; never inspect an abrupt completion as a String.
static Item js_uri_common(Item value, bool component, bool decode) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> text(roots, value);
    text.set(js_to_string(text.get()));
    if (item_is_error(text.get())) return text.get();
    return js_uri_transform_string(text.get(), component, decode, NULL);
}
JS_FORWARD_ITEM(js_encodeURIComponent, (Item value), js_uri_common, (value, true, false))
JS_FORWARD_ITEM(js_decodeURIComponent, (Item value), js_uri_common, (value, true, true))
JS_FORWARD_ITEM(js_encodeURI, (Item value), js_uri_common, (value, false, false))
JS_FORWARD_ITEM(js_decodeURI, (Item value), js_uri_common, (value, false, true))

// =============================================================================
// unescape(string) — legacy percent-decoding (%XX and %uXXXX)
// =============================================================================

extern "C" Item js_unescape(Item str_item) {
    Item str_val = js_to_string(str_item);
    // ToString is observable and may throw from user coercion; do not turn its
    // ERROR Item into the empty result below.
    if (item_is_error(str_val)) return str_val;
    String* s = it2s(str_val);
    if (!s || s->len == 0) return ItemEmptyString;

    const char* src = s->chars;
    int src_len = s->len;

    // allocate output buffer (worst case: all %XX with values >= 0x80 → 2 bytes each,
    // but that's still ≤ src_len since 3 input bytes → 2 output bytes)
    char* buf = (char*)mem_alloc(src_len * 2 + 1, MEM_CAT_JS_RUNTIME);
    if (!buf) return ItemEmptyString;

    int out = 0;
    int i = 0;
    while (i < src_len) {
        if (src[i] == '%' && i + 2 < src_len) {
            if (src[i + 1] == 'u' && i + 5 < src_len) {
                // %uXXXX
                int d0 = str_hex_val(src[i + 2]);
                int d1 = str_hex_val(src[i + 3]);
                int d2 = str_hex_val(src[i + 4]);
                int d3 = str_hex_val(src[i + 5]);
                if (d0 >= 0 && d1 >= 0 && d2 >= 0 && d3 >= 0) {
                    int cp = (d0 << 12) | (d1 << 8) | (d2 << 4) | d3;
                    if (cp <= 0x7F) {
                        buf[out++] = (char)cp;
                    } else if (cp <= 0x7FF) {
                        buf[out++] = (char)(0xC0 | (cp >> 6));
                        buf[out++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        buf[out++] = (char)(0xE0 | (cp >> 12));
                        buf[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        buf[out++] = (char)(0x80 | (cp & 0x3F));
                    }
                    i += 6;
                    continue;
                }
            }
            // %XX
            int d0 = str_hex_val(src[i + 1]);
            int d1 = str_hex_val(src[i + 2]);
            if (d0 >= 0 && d1 >= 0) {
                int cp = (d0 << 4) | d1;
                if (cp <= 0x7F) {
                    buf[out++] = (char)cp;
                } else {
                    // UTF-8 encode values 0x80-0xFF as 2-byte sequences
                    buf[out++] = (char)(0xC0 | (cp >> 6));
                    buf[out++] = (char)(0x80 | (cp & 0x3F));
                }
                i += 3;
                continue;
            }
        }
        buf[out++] = src[i++];
    }

    String* result = heap_create_name(buf, out);
    mem_free(buf);
    return (Item){.item = s2it(result)};
}

// =============================================================================
// escape(string) — legacy percent-encoding (%XX and %uXXXX)
// Characters NOT escaped: A-Z a-z 0-9 @ * _ + - . /
// =============================================================================

static bool js_escape_is_passthrough(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= 'a' && c <= 'z') return true;
    if (c >= '0' && c <= '9') return true;
    // @*_+-./
    return c == '@' || c == '*' || c == '_' || c == '+' || c == '-' || c == '.' || c == '/';
}

extern "C" Item js_escape(Item str_item) {
    Item str_val = js_to_string(str_item);
    // ToString is observable and may throw from user coercion; preserve that
    // abrupt completion instead of treating the failed value as an empty string.
    if (item_is_error(str_val)) return str_val;
    String* s = it2s(str_val);
    if (!s || s->len == 0) return ItemEmptyString;

    const char* src = s->chars;
    int src_len = s->len;

    // worst case: every char becomes %uXXXX (6 bytes per input byte)
    char* buf = (char*)mem_alloc(src_len * 6 + 1, MEM_CAT_JS_RUNTIME);
    if (!buf) return ItemEmptyString;

    static const char hex[] = "0123456789ABCDEF";
    int out = 0;
    int i = 0;
    while (i < src_len) {
        unsigned char c = (unsigned char)src[i];

        if (js_escape_is_passthrough(c)) {
            buf[out++] = (char)c;
            i++;
            continue;
        }

        // decode UTF-8 codepoint
        uint32_t cp;
        int bytes;
        if (c < 0x80) {
            cp = c; bytes = 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < src_len) {
            cp = (c & 0x1F) << 6 | ((unsigned char)src[i+1] & 0x3F);
            bytes = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < src_len) {
            cp = (c & 0x0F) << 12 | ((unsigned char)src[i+1] & 0x3F) << 6 | ((unsigned char)src[i+2] & 0x3F);
            bytes = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < src_len) {
            // surrogate pair for codepoints above 0xFFFF
            cp = (c & 0x07) << 18 | ((unsigned char)src[i+1] & 0x3F) << 12 | ((unsigned char)src[i+2] & 0x3F) << 6 | ((unsigned char)src[i+3] & 0x3F);
            bytes = 4;
        } else {
            cp = c; bytes = 1;
        }

        if (cp > 0xFFFF) {
            // encode as surrogate pair: %uD800-style
            uint16_t units[2];
            utf16_encode(cp, units);
            buf[out++] = '%'; buf[out++] = 'u';
            buf[out++] = hex[(units[0] >> 12) & 0xF]; buf[out++] = hex[(units[0] >> 8) & 0xF];
            buf[out++] = hex[(units[0] >> 4) & 0xF]; buf[out++] = hex[units[0] & 0xF];
            buf[out++] = '%'; buf[out++] = 'u';
            buf[out++] = hex[(units[1] >> 12) & 0xF]; buf[out++] = hex[(units[1] >> 8) & 0xF];
            buf[out++] = hex[(units[1] >> 4) & 0xF]; buf[out++] = hex[units[1] & 0xF];
        } else if (cp > 0xFF) {
            // %uXXXX
            buf[out++] = '%'; buf[out++] = 'u';
            buf[out++] = hex[(cp >> 12) & 0xF]; buf[out++] = hex[(cp >> 8) & 0xF];
            buf[out++] = hex[(cp >> 4) & 0xF]; buf[out++] = hex[cp & 0xF];
        } else {
            // %XX
            buf[out++] = '%';
            buf[out++] = hex[(cp >> 4) & 0xF];
            buf[out++] = hex[cp & 0xF];
        }
        i += bytes;
    }

    String* result = heap_create_name(buf, out);
    mem_free(buf);
    return (Item){.item = s2it(result)};
}

// =============================================================================
// v12: globalThis
// =============================================================================

// Global object identity and every global binding row use the one realm-owned
// RootVector. Their public paths remain owner-thread direct loads/stores.
#define js_global_environment_state (js_global_environment_current())
#define js_global_this_obj (js_global_environment_slot(js_global_environment_state, \
    JS_GLOBAL_ENV_GLOBAL_THIS))
#define js_window_event_value (js_global_environment_slot(js_global_environment_state, \
    JS_GLOBAL_ENV_WINDOW_EVENT))
#define js_window_event_intercept_enabled \
    (js_global_environment_state->window_event_intercept_enabled)

static bool js_global_bindings_ensure_roots() {
    return js_active_runtime_state &&
        js_global_environment_ensure(js_global_environment_state);
}

static bool js_key_is_event_name(Item key) {
    if (get_type_id(key) != LMD_TYPE_STRING) return false;
    String* s = it2s(key);
    return s && s->len == 5 && strncmp(s->chars, "event", 5) == 0;
}

static void js_window_event_ensure_rooted() {
    js_global_bindings_ensure_roots();
}

// native DOM hit-testing can build JS-shaped objects outside an eval frame;
// window.event interception has no meaning until the owning runtime is bound.
JS_FORWARD_EXPRESSION(int, js_is_window_event_global_property, (Item object, Item key),
    js_active_runtime_state && js_window_event_intercept_enabled &&
        js_global_this_obj.item != 0 && object.item == js_global_this_obj.item &&
        js_key_is_event_name(key))
JS_FORWARD_EXPRESSION(int, js_is_global_this_object_value, (Item object),
    js_active_runtime_state && (js_runtime_state.formal_mir_owner
        ? object.item == mvp_lmd_dynamic_global_this(NULL, false).item
        : js_global_this_obj.item != 0 && object.item == js_global_this_obj.item))

extern "C" Item js_get_window_event_global_value(void) {
    js_window_event_ensure_rooted();
    return js_window_event_value.item == 0 ? make_js_undefined() : js_window_event_value;
}

extern "C" void js_set_window_event_global_value(Item value) {
    js_window_event_ensure_rooted();
    js_window_event_value = value;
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

static void js_reset_existing_root_slot(RootVector* roots, int64_t index, Item value) {
    // D6.4.2: teardown observes the retired heap generation without publishing roots.
    Item* slot = root_vector_at(roots, index);
    if (slot) *slot = value;
}

static void js_global_var_define_cache_reset() {
    if (!js_global_environment_state) return;
    js_global_environment_remove_kind(js_global_environment_state,
        JS_GLOBAL_BINDING_OBJECT_VAR);
    js_global_environment_state->object_var_epoch = 0;
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_OBJECT_VAR_GLOBAL, ItemNull);
}

/**
 * Reset globalThis for batch mode. Forces re-creation on next access
 * so element IDs and variables from previous files don't leak.
 */
extern "C" void js_globals_batch_reset() {
    if (!js_active_runtime_state) return;
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_GLOBAL_THIS, (Item){0});
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_WINDOW_EVENT, make_js_undefined());
    js_window_event_intercept_enabled = false;
    js_global_environment_clear_bindings(js_global_environment_state);
    // Partial batch resets retain the heap but recreate realm builtins; clear
    // string-cache Items so no fast path retains an old realm graph.
    js_runtime_state.string_caches->last_four_byte_escape = (Item){0};
    memset(js_runtime_state.string_caches->percent_prefixes, 0,
           sizeof(js_runtime_state.string_caches->percent_prefixes));
    memset(js_runtime_state.string_caches->percent_bytes, 0,
           sizeof(js_runtime_state.string_caches->percent_bytes));
    js_runtime_state.string_caches->uri_last_four_byte_string = (Item){0};
    js_runtime_state.string_caches->last_from_char_code_string = (Item){0};
    js_runtime_state.string_caches->decode_uri_component_error = (Item){0};
    js_runtime_state.string_caches->decode_uri_error = (Item){0};
    memset(js_runtime_state.string_caches->ascii_chars, 0,
           sizeof(js_runtime_state.string_caches->ascii_chars));
    memset(js_runtime_state.string_caches->test262_percent_hex, 0,
           sizeof(js_runtime_state.string_caches->test262_percent_hex));
    js_runtime_state.string_caches->test262_cached_percent_left = (Item){0};
    memset(js_runtime_state.string_caches->ascii_substrings, 0,
           sizeof(js_runtime_state.string_caches->ascii_substrings));
    memset(js_runtime_state.string_caches->ascii_substring_hashes, 0,
           sizeof(js_runtime_state.string_caches->ascii_substring_hashes));
    js_runtime_state.string_caches->last_four_byte_cp = 0;
    js_runtime_state.string_caches->last_four_byte_epoch = 0;
    js_runtime_state.string_caches->uri_last_four_byte_epoch = 0;
    js_runtime_state.string_caches->last_from_char_code_cp = -1;
    js_runtime_state.string_caches->last_from_char_code_epoch = 0;
    js_runtime_state.string_caches->ascii_chars_epoch = ~0ULL;
    js_runtime_state.string_caches->decode_uri_component_error_epoch = 0;
    js_runtime_state.string_caches->decode_uri_error_epoch = 0;
    js_global_var_define_cache_reset();
    // reset constructor cache (function objects from old pool)
    extern void js_ctor_cache_reset();
    js_ctor_cache_reset();
    // reset global builtin function cache (JsFunctionLayout* in old pool)
    extern void js_global_builtin_fn_cache_reset();
    js_global_builtin_fn_cache_reset();
    // reset process.argv cache and process object
    js_process_argv_items = (Item){.item = ITEM_NULL};
    js_process_exec_argv_items = (Item){.item = ITEM_NULL};
    js_process_object = (Item){.item = ITEM_NULL};
    js_permission_reset();
    // Preserve immutable CLI bootstrap inputs across realm teardown. Clearing
    // them here made a newly created process object lose its script arguments.
    // reset with-statement scope stack — stale Items become dangling after heap reset
    extern void js_with_batch_reset(void);
    js_with_batch_reset();
    // reset GeneratorFunction.prototype caches — objects live in old heap after reset
    Item* generator_proto = js_realm_slot_existing(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_GENERATOR_FUNCTION_PROTOTYPE);
    Item* async_generator_proto = js_realm_slot_existing(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_ASYNC_GENERATOR_FUNCTION_PROTOTYPE);
    Item* async_proto = js_realm_slot_existing(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_ASYNC_FUNCTION_PROTOTYPE);
    if (generator_proto) *generator_proto = (Item){0};
    if (async_generator_proto) *async_generator_proto = (Item){0};
    if (async_proto) *async_proto = (Item){0};
    const JsRealmSlotId constructors[] = {JS_REALM_SLOT_GENERATOR_FUNCTION_CONSTRUCTOR,
        JS_REALM_SLOT_ASYNC_GENERATOR_FUNCTION_CONSTRUCTOR, JS_REALM_SLOT_ASYNC_FUNCTION_CONSTRUCTOR};
    for (JsRealmSlotId id : constructors) {
        Item* slot = js_realm_slot_existing(&js_runtime_state.realm_slots, id);
        if (slot) *slot = (Item){0};
    }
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
    case JS_HOST_GROUP_PERFORMANCE: {
        // globalThis.performance shares the document clock used by rAF/events.
        {
            extern Item js_performance_observer_new(Item callback);
            RootFrame performance_roots(8);
            // complete the existing MVP namespace when its public host family is observed.
            Item perf = mvp_lmd_realm_intrinsic("performance", 11);
            bool shared = get_type_id(perf) == LMD_TYPE_MAP;
            if (!shared) perf = js_new_object();
            Rooted<Item> perf_root(performance_roots, perf);
            Rooted<Item> timing_root(performance_roots, ItemNull);
            Rooted<Item> origin_root(performance_roots, ItemNull);
            Rooted<Item> observer_root(performance_roots, ItemNull);
            Rooted<Item> supported_types_root(performance_roots, ItemNull);
            JsPerformanceState* performance = js_performance_resources();
            if (!performance) return ItemError;
            performance->object = perf_root.get();
            js_set_key_cstr(perf_root.get(), "onresourcetimingbufferfull", ItemNull);
            if (!shared) js_install_native_method(perf_root.get(), "now", js_performance_now);
            JS_RETURN_IF_ERROR(js_install_user_timing(global.get()));
            const struct { const char* name; JsNativeThisSpan body; } timing_methods[] = {
                {"mark", js_performance_mark}, {"measure", js_performance_measure}
            };
            for (const auto& method : timing_methods) {
                observer_root.set(js_new_native_this_span_function(method.body));
                js_set_formal_length(observer_root.get(), 1);
                js_set_function_name(observer_root.get(), js_name_item(method.name));
                js_set_key_cstr(perf_root.get(), method.name, observer_root.get());
            }
            observer_root.set(js_new_native_payload_function(js_performance_clear_user, 0, 0));
            js_set_function_name(observer_root.get(), js_name_item("clearMarks"));
            js_set_key_cstr(perf_root.get(), "clearMarks", observer_root.get());
            observer_root.set(js_new_native_payload_function(js_performance_clear_user, 1, 0));
            js_set_function_name(observer_root.get(), js_name_item("clearMeasures"));
            js_set_key_cstr(perf_root.get(), "clearMeasures", observer_root.get());
            js_install_native_method(perf_root.get(), "getEntries", js_performance_entries);
            js_install_native_method(perf_root.get(), "getEntriesByName",
                js_performance_entries_by_name);
            js_install_native_method(perf_root.get(), "getEntriesByType",
                js_performance_entries_by_type);
            js_install_native_method(perf_root.get(), "clearResourceTimings", js_performance_clear_resources);
            observer_root.set(js_new_native_this_span_function(js_performance_set_resource_limit));
            js_set_formal_length(observer_root.get(), 1);
            js_set_function_name(observer_root.get(), js_name_item("setResourceTimingBufferSize"));
            js_set_key_cstr(perf_root.get(), "setResourceTimingBufferSize", observer_root.get());
            if (!shared) {
                origin_root.set(push_d(js_performance_time_origin_ms()));
                js_set_key_cstr(perf_root.get(), "timeOrigin", origin_root.get());
            }
            timing_root.set(js_new_object());
            js_set_key_cstr(perf_root.get(), "timing", timing_root.get());
            Rooted<Item> constructor_root(performance_roots, js_install_native_constructor(
                global.get(), "Performance", js_host_illegal_constructor));
            Rooted<Item> prototype_root(performance_roots, js_new_object());
            Rooted<Item> method_root(performance_roots, ItemNull);
            js_set_function_name(constructor_root.get(), js_name_item("Performance"));
            js_initialize_native_constructor_prototype(constructor_root.get(), prototype_root.get());
            js_set_prototype(prototype_root.get(), js_get_intrinsic_prototype_for_class(JS_CLASS_EVENT_TARGET));
            js_set_key_cstr(prototype_root.get(), "constructor", constructor_root.get());
            js_set_key_default(prototype_root.get(), js_well_known_symbol_key(4), js_name_item("Performance"));
            // MVP namespaces keep their traced prototype in the realm's private slot.
            if (shared) JS_RETURN_IF_ERROR(mvp_lmd_set_prototype(perf_root.get(), prototype_root.get()));
            else js_set_prototype(perf_root.get(), prototype_root.get());
            // libraries capture IDL methods before using the instance. Keep one
            // namespace and move its existing implementations to that prototype.
            static const char* const methods[] = {
                "now", "mark", "measure", "clearMarks", "clearMeasures", "getEntries", "getEntriesByName", "getEntriesByType",
                "clearResourceTimings", "setResourceTimingBufferSize"
            };
            for (const char* name : methods) {
                method_root.set(js_get_key_cstr(perf_root.get(), name));
                js_set_key_cstr(prototype_root.get(), name, method_root.get());
                if (shared) JS_RETURN_IF_ERROR(mvp_lmd_property_delete(perf_root.get(), js_name_item(name)));
                else js_delete_property(perf_root.get(), js_name_item(name));
            }
            js_set_key_cstr(global.get(), "performance", perf_root.get());
            observer_root.set(js_install_native_constructor(global.get(), "PerformanceObserver",
                js_performance_observer_new));
            performance->observer_prototype = js_get_key_cstr(observer_root.get(), "prototype");
            js_install_native_method(performance->observer_prototype, "observe", js_performance_observer_observe);
            js_set_formal_length(js_get_key_cstr(performance->observer_prototype, "observe"), 0);
            js_install_native_method(performance->observer_prototype, "disconnect", js_performance_observer_disconnect);
            js_install_native_method(performance->observer_prototype, "takeRecords", js_performance_observer_take_records);
            js_set_key_default(performance->observer_prototype, js_well_known_symbol_key(4), js_name_item("PerformanceObserver"));
            supported_types_root.set(js_array_new(0));
            js_array_push(supported_types_root.get(), js_name_item("mark"));
            js_array_push(supported_types_root.get(), js_name_item("measure"));
            js_array_push(supported_types_root.get(), js_name_item("resource"));
            js_object_freeze(supported_types_root.get());
            js_set_key_cstr(observer_root.get(), "supportedEntryTypes", supported_types_root.get());
            js_attr_set_writable(observer_root.get(), "supportedEntryTypes", 19, false);
            constructor_root.set(js_install_native_constructor(global.get(), "PerformanceObserverEntryList",
                js_host_illegal_constructor));
            performance->observer_list_prototype = js_get_key_cstr(constructor_root.get(), "prototype");
            js_install_native_method(performance->observer_list_prototype, "getEntries",
                js_performance_observer_list_get_entries);
            js_install_native_method(performance->observer_list_prototype, "getEntriesByName",
                js_performance_observer_list_filter);
            js_install_native_method(performance->observer_list_prototype, "getEntriesByType",
                js_performance_observer_list_by_type);
            js_set_key_default(performance->observer_list_prototype, js_well_known_symbol_key(4),
                js_name_item("PerformanceObserverEntryList"));
        }
        break;
    }
    case JS_HOST_GROUP_MESSAGING: {
        // globalThis.MessageChannel / MessagePort stubs
        {
            extern Item js_message_channel_new(void);
            extern Item js_message_port_new(void);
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
            if (!js_activate_url_primitives()) return ItemError;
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

// cumulative thread-local timing survives nested eval resetting phase counters.
static __thread uint64_t js_realm_init_us = 0;

extern "C" uint64_t js_realm_init_time_us(void) {
    return js_realm_init_us;
}

extern "C" Item js_get_global_this() {
    // public host reads must observe the same global as compiled Scripts.
    if (js_runtime_state.formal_mir_owner)
        return mvp_lmd_dynamic_global_this(NULL);
    if (js_global_this_obj.item == 0) {
        uint64_t realm_start = time_now_us();
        if (!js_global_bindings_ensure_roots()) return ItemNull;
        js_global_this_obj = js_new_object();
        // populate standard globals
        // realm birth defines own slots; ordinary Set would traverse and materialize prototypes.
        js_define_own_key_storage(js_global_this_obj, js_name_item("undefined"), make_js_undefined());
        js_define_own_key_storage(js_global_this_obj, js_name_item("NaN"), push_d(NAN));
        js_define_own_key_storage(js_global_this_obj, js_name_item("Infinity"), push_d(INFINITY));

        // ES spec: NaN, Infinity, undefined are non-writable, non-enumerable, non-configurable
        static const char* ro_globals[] = {"NaN", "Infinity", "undefined", NULL};
        for (int i = 0; ro_globals[i]; i++) {
            int nlen = (int)strlen(ro_globals[i]);
            Item key = js_name_item(ro_globals[i], nlen);
            js_mark_non_enumerable(js_global_this_obj, key);
            js_mark_non_writable(js_global_this_obj, key);
            js_mark_non_configurable(js_global_this_obj, key);
        }

        // the catalog owns callable names shared by registration and MIR lookup.
        for (int i = 0; i < js_builtin_global_count(); i++) {
            const JsBuiltinGlobalSpec* spec = js_builtin_global_at(i);
            if (!spec || (spec->kind != JS_BUILTIN_GLOBAL_CONSTRUCTOR &&
                    spec->kind != JS_BUILTIN_GLOBAL_FUNCTION) ||
                !(spec->flags & JS_BUILTIN_GLOBAL_INSTALL)) continue;
            Item name_item = js_name_item(spec->name, spec->len);
            // the ordinary own slot preserves reflection/deletion semantics;
            // its callable graph is built only when the value is observed.
            js_define_own_key_storage(js_global_this_obj, name_item,
                (Item){.item = ITEM_JS_LAZY_GLOBAL_SENTINEL});
            if (spec->flags & JS_BUILTIN_GLOBAL_NON_ENUMERABLE) {
                js_mark_non_enumerable(js_global_this_obj, name_item);
            }
        }
        // Node compatibility namespaces are ordinary own data slots, but their
        // large method graphs are built only when read. Tune4 requires this
        // whole-object transaction when eager real properties exceed the realm
        // startup budget (D7.2.2).
        js_install_host_namespace_slots(js_global_this_obj, js_define_host_namespace_slot, false);
        // ES spec: all standard global properties are non-enumerable
        js_mark_all_non_enumerable(js_global_this_obj);
        js_window_event_value = make_js_undefined();
        js_window_event_ensure_rooted();
        js_window_event_intercept_enabled = true;
        js_realm_init_us += time_now_us() - realm_start;
    }
    return js_global_this_obj;
}

extern "C" Item js_vm_swap_global_this(Item next_global) {
    Item previous = js_get_global_this();
    TypeId type = get_type_id(next_global);
    if (type == LMD_TYPE_MAP || type == LMD_TYPE_VMAP) {
        js_global_this_obj = next_global;
        js_global_var_define_cache_reset();
    }
    return previous;
}

// ============================================================================
// With-scope stack for 'with' statement support
// ============================================================================
#define js_with_head (js_runtime_state.with_head)
#define js_with_stack_depth (js_with_head ? js_with_head->base_depth + js_with_head->count : 0)
#define js_with_stack_at(i) js_with_scope_at((int)(i))
#define js_last_with_binding_scope (js_with_head->base[js_with_head->count])
#define js_last_with_binding_key (js_with_head->base[js_with_head->count + 1])
#define js_last_with_binding_valid (js_runtime_state.with_memo_valid)

// Absolute index into the chain, innermost first. One frame per open `with`
// plus at most one borrowed frame for the inherited chain, so this walk is
// shorter than the property probe every caller performs on the result.
static Item js_with_scope_at(int index) {
    for (JsWithFrame* frame = js_with_head; frame; frame = frame->parent) {
        if (index >= frame->base_depth) {
            int offset = index - frame->base_depth;
            return offset < frame->count ? frame->base[offset] : ItemNull;
        }
    }
    return ItemNull;
}

// JSCU44: the pusher owns the storage -- a generated function's `with` frame
// suffix, or a native RootSpan -- so a frame only ever releases its own POD
// record. The slot is nulled first: it stays inside the pusher's published root
// range after the scope closes, and must not retain a dead scope object.


// The memo lives in the head frame, so it is available exactly when a chain is.
static inline bool js_with_memo_ready(void) {
    return js_with_head != NULL;
}

static Item js_throw_binding_reference_error(Item key);

static bool js_with_binding_key_same(Item a, Item b) {
    if (a.item == b.item) return true;
    if (get_type_id(a) != LMD_TYPE_STRING || get_type_id(b) != LMD_TYPE_STRING) return false;
    String* sa = it2s(a);
    String* sb = it2s(b);
    if (!sa || !sb || sa->len != sb->len) return false;
    return memcmp(sa->chars, sb->chars, sa->len) == 0;
}

static bool js_with_scope_is_object(Item value) {
    TypeId type = get_type_id(value);
    return type == LMD_TYPE_MAP || js_is_js_array(value) ||
           type == LMD_TYPE_FUNC || type == LMD_TYPE_ELEMENT ||
           is_virtual_container_type_id(type);
}

// hosted eval shares the scope chain; its object operations retain its realm.
static Item js_with_property(Item object, Item key, Item value, int operation, bool strict = false) {
    if (js_interp_host) return js_interp_host->property(js_interp_host->state,
        object, key, value, operation, strict, object);
    switch (operation) {
    case JS_INTERP_HOST_HAS: return js_in(key, object);
    case JS_INTERP_HOST_GET: return js_get_key_default(object, key);
    case JS_INTERP_HOST_SET: return js_set_key_policy(object, key, value, strict);
    case JS_INTERP_HOST_DELETE: return js_delete_property(object, key);
    default: return ItemError;
    }
}

// Unlink without touching the pushers' storage. This runs at a script boundary
// where the chain should already be empty, and at a fault landing where the
// recovery checkpoint has rewound past those frames entirely.
extern "C" void js_with_chain_reset(void) {
    while (js_with_head) {
        JsWithFrame* frame = js_with_head;
        js_with_head = frame->parent;
        if (frame->owns_record) mem_free(frame);
    }
    js_last_with_binding_valid = false;
}

extern "C" void js_with_batch_reset(void) {
    js_with_chain_reset();
}

// `slot` is a root cell owned by the caller and live for the scope's whole
// extent. Returns the *coerced* scope, not the operand: `with (5)` wraps once,
// and a re-push on resume must restore that wrapper rather than make another.


// A borrowed frame is the activation's base, installed by its caller; only the
// installer may unlink it.




// Closures and suspensions both snapshot the object list: the chain structure
// is immutable once created, and the scope objects are shared by reference.
extern "C" Item* js_with_capture_stack(int* out_depth) {
    int depth = js_with_stack_depth;
    if (out_depth) *out_depth = depth;
    if (depth <= 0) return NULL;
    Item* captured = js_alloc_env(js_with_frame_slots(depth));
    // async cleanup can create handlers after the input pool stops accepting
    // allocations; a missing capture is safer than dereferencing null storage.
    if (!captured) {
        if (out_depth) *out_depth = 0;
        return NULL;
    }
    for (int i = 0; i < depth; i++) captured[i] = js_with_scope_at(i);
    return captured;
}

// JSCU44: an activation resolves names against exactly its own captured chain.
// The caller's frames stay linked below the saved head and are unreachable
// while the callee runs, so no copy is needed in either direction.
extern "C" JsWithFrame* js_with_activation_enter(Item* captured, int depth,
        JsWithFrame* storage) {
    JsWithFrame* previous = js_with_head;
    if (captured && depth > 0 && storage) {
        storage->base = captured;
        storage->count = depth;
        storage->base_depth = 0;
        storage->owns_record = false;
        storage->parent = NULL;
        js_with_head = storage;
    } else {
        js_with_head = NULL;
    }
    js_last_with_binding_valid = false;
    return previous;
}

// The callee unwinds its own `with` scopes at every completion, so the boundary
// only has to reinstate the caller's chain -- it never releases frames.
extern "C" void js_with_activation_leave(JsWithFrame* saved_head) {
    js_with_head = saved_head;
    js_last_with_binding_valid = false;
}

JS_FORWARD_EXPRESSION(int64_t, js_with_depth_active, (void), js_with_stack_depth > 0 ? 1 : 0)

static Item js_with_unscopables_symbol(void) {
    return js_interp_host ? Item{.item = s2it(well_known_name_ref(JS_SYMBOL_UNSCOPABLES))}
        : js_symbol_well_known(js_name_item("unscopables", 11));
}

extern "C" Item js_with_binding_is_visible_with_ops(Item key, Item object,
        Item unscopables_symbol, const JsWithBindingOps* ops) {
    RootFrame roots(4);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, object), name(roots, key), symbol(roots, unscopables_symbol), excluded(roots, ItemNull);
    Item present = ops->has(owner.get(), name.get());
    if (item_is_error(present) || !ops->truthy(present)) return present;
    excluded.set(ops->get(owner.get(), symbol.get()));
    if (item_is_error(excluded.get())) return excluded.get();
    if (ops->is_object(excluded.get())) {
        Item blocked = ops->get(excluded.get(), name.get());
        if (item_is_error(blocked)) return blocked;
        if (ops->truthy(blocked)) return Item{.item = ITEM_FALSE};
    }
    return Item{.item = ITEM_TRUE};
}
extern "C" Item js_with_binding_is_visible(Item key, Item scope_obj) {
    static const JsWithBindingOps ops = {
        [](Item object, Item key) { return js_with_property(object, key, ItemNull, JS_INTERP_HOST_HAS); },
        [](Item object, Item key) { return js_with_property(object, key, ItemNull, JS_INTERP_HOST_GET); },
        js_with_scope_is_object,
        [](Item value) -> int64_t { return js_is_truthy(value); }
    };
    return js_with_binding_is_visible_with_ops(key, scope_obj, js_with_unscopables_symbol(), &ops);
}

extern "C" Item js_with_get_binding_value(Item object, Item key, bool strict) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, object), name(roots, key);
    // recheck HasProperty after HasBinding's observable unscopables getter.
    JS_ASSIGN_OR_RETURN(present, js_with_property(owner.get(), name.get(), ItemNull, JS_INTERP_HOST_HAS));
    if (!js_is_truthy(present)) return strict
        ? (js_interp_host ? js_interp_host->fail(JS_INTERP_HOST_REFERENCE)
            : js_throw_binding_reference_error(name.get())) : make_js_undefined();
    return js_with_property(owner.get(), name.get(), ItemNull, JS_INTERP_HOST_GET);
}

// Check with-scope stack for a property (most recent scope first)
static Item js_with_scope_lookup(Item key, bool* found, bool strict_get) {
    *found = false;
    for (int i = js_with_stack_depth - 1; i >= 0; i--) {
        Item scope_obj = js_with_stack_at(i);
        if (js_with_scope_is_object(scope_obj)) {
            Item in_result = js_with_binding_is_visible(key, scope_obj);
            if (item_is_error(in_result)) {
                *found = true;
                return in_result;
            }
            if (it2b(in_result)) {
                *found = true;
                // HasBinding and GetBindingValue are separate Object Environment
                // Record operations. Re-run HasProperty after @@unscopables:
                // its getter may have deleted the binding, and Proxy `has` traps
                // must observe both abstract operations.
                JS_ASSIGN_OR_RETURN(value, js_with_get_binding_value(scope_obj, key, strict_get));
                if (js_with_memo_ready()) {
                    js_last_with_binding_scope = scope_obj;
                    js_last_with_binding_key = key;
                    js_last_with_binding_valid = true;
                }
                return value;
            }
        }
    }
    return make_js_undefined();
}

static Item js_get_with_binding_or_fallback_impl(Item key, Item fallback,
        bool strict) {
    if (js_with_stack_depth <= 0) return fallback;
    bool found = false;
    Item result = js_with_scope_lookup(key, &found, strict);
    if (item_is_error(result)) return result;
    return found ? result : fallback;
}
JS_FORWARD_ITEM(js_get_with_binding_or_fallback, (Item key, Item fallback), js_get_with_binding_or_fallback_impl, (key, fallback, false))

extern "C" Item js_get_last_with_binding_base_or_undefined(Item key) {
    // plain identifier calls inside `with` keep the Object Environment Record as
    // the call reference base; reuse the exact binding found while reading the
    // callee so argument side effects cannot change the chosen `this`.
    if (!js_with_memo_ready() || !js_last_with_binding_valid ||
            !js_with_binding_key_same(js_last_with_binding_key, key)) {
        return make_js_undefined();
    }
    Item scope_obj = js_last_with_binding_scope;
    if (!js_with_scope_is_object(scope_obj)) return make_js_undefined();
    return scope_obj;
}

// Innermost scope whose binding for `key` is visible, or ItemNull when the
// chain has none. `minimum_depth` skips the closure-captured prefix when a
// lexical binding shadows it. A throwing @@unscopables getter or Proxy trap
// propagates as an error Item, which is neither a scope nor "not found".
static Item js_with_resolve_scope(Item key, int64_t minimum_depth) {
    int start = minimum_depth < 0 ? 0 : (int)minimum_depth;
    for (int i = js_with_stack_depth - 1; i >= start; i--) {
        Item scope_obj = js_with_stack_at(i);
        if (!js_with_scope_is_object(scope_obj)) continue;
        JS_ASSIGN_OR_RETURN(visible, js_with_binding_is_visible(key, scope_obj));
        if (it2b(visible)) return scope_obj;
    }
    return ItemNull;
}

extern "C" Item js_probe_with_binding(Item key) {
    return js_probe_with_binding_from(key, 0);
}

extern "C" Item js_probe_with_binding_from(Item key, int64_t minimum_depth) {
    JS_ASSIGN_OR_RETURN(scope_obj, js_with_resolve_scope(key, minimum_depth));
    return (Item){.item = b2it(scope_obj.item != ItemNull.item)};
}


extern "C" Item js_capture_with_binding_from(Item key, int64_t minimum_depth) {
    js_last_with_binding_valid = false;
    JS_ASSIGN_OR_RETURN(scope_obj, js_with_resolve_scope(key, minimum_depth));
    if (scope_obj.item == ItemNull.item) return (Item){.item = b2it(false)};
    js_last_with_binding_scope = scope_obj;
    js_last_with_binding_key = key;
    js_last_with_binding_valid = true;
    return (Item){.item = b2it(true)};
}

static Item js_set_with_binding_resolved(Item scope_obj, Item key, Item value,
                                         int64_t strict) {
    // SetMutableBinding rechecks HasProperty: an earlier @@unscopables getter
    // or compound-read accessor may have removed the resolved binding.
    JS_ASSIGN_OR_RETURN(still_exists, js_with_property(scope_obj, key, ItemNull, JS_INTERP_HOST_HAS));
    if (!it2b(still_exists)) {
        if (strict) return js_throw_binding_reference_error(key);
    }
    JS_ASSIGN_OR_RETURN(set_result, js_with_property(scope_obj, key, value, JS_INTERP_HOST_SET, strict != 0));
    return (Item){.item = b2it(true)};
}

extern "C" Item js_set_last_with_binding_if_valid(Item key, Item value, int64_t strict) {
    if (!js_with_memo_ready() || !js_last_with_binding_valid ||
            !js_with_binding_key_same(js_last_with_binding_key, key)) {
        return (Item){.item = b2it(false)};
    }
    Item scope_obj = js_last_with_binding_scope;
    js_last_with_binding_valid = false;
    if (!js_with_scope_is_object(scope_obj)) return (Item){.item = b2it(false)};
    return js_set_with_binding_resolved(scope_obj, key, value, strict);
}

extern "C" Item js_set_with_binding_base(Item scope_obj, Item key, Item value, int64_t strict) {
    // A reference keeps the resolved Object Environment Record base across
    // RHS evaluation, but SetMutableBinding must still recheck HasProperty.
    // Accessors and @@unscopables can delete the binding between resolution
    // and PutValue, which is a strict-mode ReferenceError rather than a new
    // own property on the saved object.
    if (!js_with_scope_is_object(scope_obj)) return (Item){.item = b2it(false)};
    return js_set_with_binding_resolved(scope_obj, key, value, strict);
}


extern "C" Item js_delete_identifier_with_binding(Item key, int64_t declared_binding) {
    JS_ASSIGN_OR_RETURN(with_scope, js_with_resolve_scope(key, 0));
    if (with_scope.item != ItemNull.item) return js_with_property(with_scope, key, ItemNull, JS_INTERP_HOST_DELETE);
    if (declared_binding) return (Item){.item = b2it(false)};
    if (js_global_lexical_binding_exists(key)) return (Item){.item = b2it(false)};
    Item global = js_get_global_this();
    return js_delete_property(global, key);
}


static void js_global_lexical_refresh(void) {
    if (!js_global_bindings_ensure_roots()) return;
    Item global = js_get_global_this();
    uint64_t epoch = js_get_heap_epoch();
    Item& lexical_global = js_global_environment_slot(js_global_environment_state,
        JS_GLOBAL_ENV_LEXICAL_GLOBAL);
    if (js_global_environment_state->lexical_epoch == epoch &&
        lexical_global.item == global.item) {
        return;
    }
    js_global_environment_state->lexical_epoch = epoch;
    lexical_global = global;
    js_global_environment_remove_kind(js_global_environment_state,
        JS_GLOBAL_BINDING_LEXICAL);
}

static int js_global_lexical_find(Item key) {
    js_global_lexical_refresh();
    return js_global_environment_find(js_global_environment_state,
        JS_GLOBAL_BINDING_LEXICAL, key);
}

extern "C" int64_t js_global_lexical_binding_exists(Item key) {
    key = js_to_property_key(key);
    if (item_is_error(key)) return 0;
    return js_global_lexical_find(key) >= 0 ? 1 : 0;
}

extern "C" Item js_global_lexical_get_or_fallback(Item key, Item fallback) {
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    int idx = js_global_lexical_find(key);
    JsGlobalBinding* binding = js_global_environment_binding_at(
        js_global_environment_state, idx);
    return js_global_environment_read_binding(js_global_environment_state, binding, fallback);
}

extern "C" Item js_global_lexical_set_if_exists(Item key, Item value) {
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    int idx = js_global_lexical_find(key);
    if (idx < 0) return (Item){.item = b2it(false)};
    JsGlobalBinding* binding = js_global_environment_binding_at(
        js_global_environment_state, idx);
    if (!binding) return (Item){.item = b2it(false)};
    if (js_global_environment_read_binding(js_global_environment_state, binding, ItemNull).item == ITEM_JS_TDZ)
        return js_throw_binding_reference_error(key);
    if (binding->immutable) {
        return js_throw_type_error("Assignment to constant variable");
    }
    js_global_environment_write_binding(js_global_environment_state, binding, value);
    return (Item){.item = b2it(true)};
}

extern "C" void js_global_lexical_declare_module_slot(Item key, int64_t index,
        int64_t immutable) {
    key = js_to_property_key(key);
    if (item_is_error(key) || index < 0) return;
    js_global_environment_upsert(js_global_environment_state,
        JS_GLOBAL_BINDING_LEXICAL, key, make_js_undefined(), immutable != 0,
        (int)index, lambda_active_module_state_id());
}


// js_get_global_property: look up a property on the global object by name string
// Used as fallback for unresolved identifiers — implements browser-like named access
extern "C" Item js_get_global_property(Item key) {
    // Check with-scope stack first
    if (js_with_stack_depth > 0) {
        bool found = false;
        Item result = js_with_scope_lookup(key, &found, false);
        if (found) return result;
    }
    if (js_runtime_state.formal_mir_owner) {
        Item present = mvp_lmd_dynamic_global(NULL, key, ItemNull, JS_INTERP_HOST_HAS, false);
        return item_is_error(present) || present.item == ITEM_FALSE
            ? (item_is_error(present) ? present : make_js_undefined())
            : mvp_lmd_dynamic_global(NULL, key, ItemNull, JS_INTERP_HOST_GET, false);
    }
    Item lex = js_global_lexical_get_or_fallback(key, ItemError);
    if (lex.item != ItemError.item) return lex;
    Item global = js_get_global_this();
    Item result = js_get_key_default(global, key);
    return result;
}



// js_get_global_property_strict: like js_get_global_property but throws ReferenceError
// for properties that don't exist on the global object. Used for bare identifier reads
// (e.g. `x` as opposed to `obj.x`), which per ES spec must throw ReferenceError.


extern "C" int64_t js_global_binding_exists_after_with_lookup(Item key) {
    if (js_runtime_state.formal_mir_owner) {
        Item present = mvp_lmd_dynamic_global(NULL, key, ItemNull, JS_INTERP_HOST_HAS, false);
        return present.item == ITEM_TRUE;
    }
    // Script global lexical declarations are bindings in the realm record,
    // not properties on globalThis. Later classic Scripts (including a
    // Test262 test after its harness) must find them before probing the
    // object environment.
    if (js_global_lexical_binding_exists(key)) return 1;
    Item global = js_get_global_this();
    Item exists = js_in(key, global);
    if (item_is_error(exists)) return 0;
    return it2b(exists) ? 1 : 0;
}

extern "C" int64_t js_global_binding_exists(Item key) {
    if (js_with_stack_depth > 0) {
        bool found = false;
        Item with_result = js_with_scope_lookup(key, &found, false);
        if (found) return 1;
        if (item_is_error(with_result)) return 0;
    }
    return js_global_binding_exists_after_with_lookup(key);
}

static Item js_throw_binding_reference_error(Item key) {
    if (js_interp_host) return js_interp_host->fail(JS_INTERP_HOST_REFERENCE);
    String* sk = it2s(key);
    char msg[256];
    if (sk) {
        snprintf(msg, sizeof(msg), "%.*s is not defined", (int)sk->len, sk->chars);
    } else {
        snprintf(msg, sizeof(msg), "binding is not defined");
    }
    return js_throw_reference_error(js_name_item(msg, strlen(msg)));
}

static Item js_set_global_target_property(Item target, Item key, Item value,
        bool strict) {
    Item set_result = js_set_completion_with_key(target, key, value, target);
    if (item_is_error(set_result)) return set_result;
    if (strict && !it2b(set_result)) {
        // The old global-assignment bridge discarded OrdinarySet's false
        // completion by calling the value-returning Set adapter, so strict
        // writes to read-only globals silently succeeded (S#7.4).
        return js_throw_type_error("Cannot set read-only global property");
    }
    return js_status_ok();
}

static Item js_set_global_property_after_with_lookup_impl(Item key, Item value,
        bool strict) {
    js_last_with_binding_valid = false;
    if (js_runtime_state.formal_mir_owner) {
        Item result = mvp_lmd_dynamic_global(NULL, key, value, JS_INTERP_HOST_SET, strict);
        return item_is_error(result) ? result : js_status_ok();
    }
    JS_ASSIGN_OR_RETURN(lexical_result, js_global_lexical_set_if_exists(key, value));
    if (it2b(lexical_result)) return js_status_ok();
    Item global = js_get_global_this();
    JS_ASSIGN_OR_RETURN(global_in, js_in(key, global));
    if (strict && !it2b(global_in)) {
        return js_throw_binding_reference_error(key);
    }
    return js_set_global_target_property(global, key, value, strict);
}

static Item js_set_global_property_impl(Item key, Item value, bool strict) {
    // Check with-scope stack first — assignments inside 'with' resolve to scope object
    if (js_with_stack_depth > 0) {
        for (int i = js_with_stack_depth - 1; i >= 0; i--) {
            Item scope_obj = js_with_stack_at(i);
            if (js_with_scope_is_object(scope_obj)) {
                if (js_last_with_binding_valid &&
                    js_last_with_binding_scope.item == scope_obj.item &&
                    js_with_binding_key_same(js_last_with_binding_key, key)) {
                    js_last_with_binding_valid = false;
                    JS_ASSIGN_OR_RETURN(in_result, js_in(key, scope_obj));
                    if (it2b(in_result)) {
                        return js_set_global_target_property(scope_obj, key, value, strict);
                    }
                    if (strict) {
                        return js_throw_binding_reference_error(key);
                    }
                    return js_set_global_target_property(scope_obj, key, value, strict);
                }
                JS_ASSIGN_OR_RETURN(in_result, js_with_binding_is_visible(key, scope_obj));
                if (it2b(in_result)) {
                    JS_ASSIGN_OR_RETURN(second_in, js_in(key, scope_obj));
                    if (!it2b(second_in)) {
                        continue;
                    }
                    return js_set_global_target_property(scope_obj, key, value, strict);
                }
            }
        }
    }
    return js_set_global_property_after_with_lookup_impl(key, value, strict);
}

// Tune8 §2.2: js_set_global_property absorbs js_set_global_property_strict.
// The JIT passes `strict` as a constant operand (0 = sloppy implicit global,
// 1 = strict throw-on-undeclared). The hot variant js_set_global_var_property_fast
// stays direct because it has a substantially different fast-path body.
JS_FORWARD_ITEM(js_set_global_property, (Item key, Item value, int64_t strict), js_set_global_property_impl, (key, value, strict != 0))

extern "C" Item js_set_global_property_after_with_lookup(Item key, Item value,
        int64_t strict) {
    return js_set_global_property_after_with_lookup_impl(key, value, strict != 0);
}


// Tune8 §2.2: js_set_global_property_strict removed — call
// js_set_global_property(key, value, 1) instead. No C-side callers existed.


// Tune8 §2.2: dispatcher for JIT-emitted define-global-property calls. The
// three existing C functions (var / eval-var / function) have substantially
// different bodies, so the fold is a runtime switch routing to the originals.
// Net registry: 3 entries → 1 (the C functions stay as named symbols for any
// other internal use). Cost: one well-predicted switch on the constant kind
// operand.
//
//   kind = 0  → var-property      (cached, non-configurable; module-init hot path)
//   kind = 1  → eval-var-property (configurable, special undefined handling)
//   kind = 2  → function-property (complex existing-check + descriptor merge)

extern "C" void js_define_global_var_property(Item key, Item value) {
    if (!js_global_bindings_ensure_roots()) return;
    Item global = js_get_global_this();
    uint64_t epoch = js_get_heap_epoch();
    if (js_global_environment_state->object_var_epoch != epoch ||
        js_global_environment_slot(js_global_environment_state,
            JS_GLOBAL_ENV_OBJECT_VAR_GLOBAL).item != global.item) {
        js_global_var_define_cache_reset();
        js_global_environment_state->object_var_epoch = epoch;
        js_global_environment_slot(js_global_environment_state,
            JS_GLOBAL_ENV_OBJECT_VAR_GLOBAL) = global;
    }
    if (js_global_environment_find(js_global_environment_state,
            JS_GLOBAL_BINDING_OBJECT_VAR, key) >= 0) return;

    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return;
    String* str = it2s(name);
    if (!str || str->len <= 0 || str->len >= 200) return;
    JsPropertyDescriptor pd;
    memset(&pd, 0, sizeof(pd));
    pd.flags = JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE | JS_PD_HAS_ENUMERABLE |
        JS_PD_HAS_CONFIGURABLE | JS_PD_WRITABLE | JS_PD_ENUMERABLE;
    js_pd_set_configurable(&pd, false);
    pd.value = value;
    bool is_new_property = !it2b(js_has_own_property(global, key));
    if (!is_new_property) return;
    // Keep the descriptor path authoritative for global `var`: pre-inserting
    // undefined makes the property look existing, which skips the
    // non-configurable attribute required by CreateGlobalVarBinding.
    js_define_own_property_from_descriptor(global, str->chars, (int)str->len, &pd,
        is_new_property, /*existing_accessor*/false);
    js_global_environment_upsert(js_global_environment_state,
        JS_GLOBAL_BINDING_OBJECT_VAR, key, ItemNull, false, -1,
        UINT32_MAX);
}





extern "C" void js_define_global_eval_var_property(Item key, Item value) {
    Item global = js_get_global_this();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return;
    String* str = it2s(name);
    if (!str || str->len <= 0 || str->len >= 200) return;
    JsPropertyDescriptor pd;
    memset(&pd, 0, sizeof(pd));
    pd.flags = JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE | JS_PD_HAS_ENUMERABLE |
        JS_PD_HAS_CONFIGURABLE | JS_PD_WRITABLE | JS_PD_ENUMERABLE;
    js_pd_set_configurable(&pd, true);
    pd.value = value;
    bool is_new_property = !it2b(js_has_own_property(global, key));
    if (!is_new_property) return;
    if (is_new_property && get_type_id(value) == LMD_TYPE_UNDEFINED && get_type_id(global) == LMD_TYPE_MAP) {
        map_put_heap(global.map, str, value, js_input);
        is_new_property = false;
    }
    js_define_own_property_from_descriptor(global, str->chars, (int)str->len, &pd,
        is_new_property, /*existing_accessor*/false);
}

extern "C" void js_define_global_function_property(Item key, Item value) {
    Item global = js_get_global_this();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return;
    String* str = it2s(name);
    if (!str || str->len <= 0 || str->len >= 200) return;
    JsPropertyDescriptor existing;
    bool has_existing = js_get_own_property_descriptor(global, str->chars, (int)str->len, &existing);
    JsPropertyDescriptor pd;
    memset(&pd, 0, sizeof(pd));
    pd.flags = JS_PD_HAS_VALUE;
    pd.value = value;
    bool is_new_property = !has_existing;
    if (!has_existing || js_pd_is_configurable(&existing)) {
        // CreateGlobalFunctionBinding turns absent/configurable properties into
        // writable+enumerable+non-configurable globals. Non-configurable data
        // properties that passed CanDeclareGlobalFunction keep their attributes.
        pd.flags |= JS_PD_HAS_WRITABLE | JS_PD_HAS_ENUMERABLE |
            JS_PD_HAS_CONFIGURABLE | JS_PD_WRITABLE | JS_PD_ENUMERABLE;
        js_pd_set_configurable(&pd, false);
    }
    js_define_own_property_from_descriptor(global, str->chars, (int)str->len, &pd,
        is_new_property, has_existing && js_pd_is_accessor(&existing));
}

extern "C" Item js_evalscript_check_global_var_decl(Item key) {
    if (!js_262_eval_script_is_active()) return js_status_ok();
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    if (js_global_lexical_binding_exists(key)) {
        const char* msg_str = "Var declaration conflicts with existing lexical declaration";
        return js_throw_syntax_error(js_name_item(msg_str, strlen(msg_str)));
    }
    Item global = js_get_global_this();
    if (it2b(js_has_own_property(global, key))) return js_status_ok();
    if (js_is_truthy(js_object_is_extensible(global))) return js_status_ok();
    return js_throw_type_error("Cannot declare global var on non-extensible global object");
}

extern "C" Item js_evalscript_check_global_function_decl(Item key) {
    if (!js_262_eval_script_is_active()) return js_status_ok();
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    if (js_global_lexical_binding_exists(key)) {
        const char* msg_str = "Function declaration conflicts with existing lexical declaration";
        return js_throw_syntax_error(js_name_item(msg_str, strlen(msg_str)));
    }
    Item global = js_get_global_this();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return js_status_ok();
    String* str = it2s(name);
    JsPropertyDescriptor desc;
    bool has_desc = js_get_own_property_descriptor(global, str->chars, (int)str->len, &desc);
    if (!has_desc) {
        if (js_is_truthy(js_object_is_extensible(global))) return js_status_ok();
        return js_throw_type_error("Cannot declare global function on non-extensible global object");
    }
    if (js_pd_is_configurable(&desc)) return js_status_ok();
    if (js_pd_is_data(&desc) &&
        (desc.flags & JS_PD_WRITABLE) &&
        (desc.flags & JS_PD_ENUMERABLE)) return js_status_ok();
    return js_throw_type_error("Cannot declare global function over incompatible global property");
}

extern "C" Item js_evalscript_check_global_lex_decl(Item key) {
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    if (js_global_lexical_binding_exists(key)) {
        const char* msg_str = "Lexical declaration conflicts with existing lexical declaration";
        return js_throw_syntax_error(js_name_item(msg_str, strlen(msg_str)));
    }
    Item global = js_get_global_this();
    if (!it2b(js_has_own_property(global, key))) return js_status_ok();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return js_status_ok();
    String* str = it2s(name);
    JsPropertyDescriptor desc;
    if (js_get_own_property_descriptor(global, str->chars, (int)str->len, &desc) &&
        js_pd_is_configurable(&desc)) {
        return js_status_ok();
    }
    const char* msg_str = "Lexical declaration conflicts with existing global var declaration";
    Item msg = js_name_item(msg_str, strlen(msg_str));
    return js_throw_syntax_error(msg);
}

// private-name identities are projected only while parsing direct eval.
#define js_eval_private (&js_runtime_state.eval.private_names)
#define js_eval_private_binding_count ((int)root_vector_count(&js_eval_private->unscoped_keys))

struct JsEvalPrivateFrame {
    int binding_mark;
};

static int js_eval_private_frame_count(void) {
    return js_eval_private->frames ? js_eval_private->frames->length : 0;
}

static JsEvalPrivateFrame* js_eval_private_current_frame(void) {
    int frame_count = js_eval_private_frame_count();
    return frame_count > 0
        ? (JsEvalPrivateFrame*)arraylist_get(js_eval_private->frames, frame_count - 1)
        : NULL;
}

#define js_eval_private_frame_depth js_eval_private_frame_count()

extern "C" void js_eval_private_push_frame(void) {
    if (!js_eval_private->frames) js_eval_private->frames = arraylist_new(8);
    JsEvalPrivateFrame* frame = (JsEvalPrivateFrame*)mem_calloc(1,
        sizeof(JsEvalPrivateFrame), MEM_CAT_JS_RUNTIME);
    if (!frame || !js_eval_private->frames ||
        !arraylist_append(js_eval_private->frames, frame)) {
        mem_free(frame);
        log_error("js-eval-private: cannot grow frame journal");
        return;
    }
    frame->binding_mark = js_eval_private_binding_count;
}

extern "C" void js_eval_private_pop_frame(void) {
    if (js_eval_private_frame_depth <= 0) return;
    int frame_index = js_eval_private_frame_depth - 1;
    JsEvalPrivateFrame frame = *js_eval_private_current_frame();
    root_vector_shrink(&js_eval_private->unscoped_keys, frame.binding_mark);
    root_vector_shrink(&js_eval_private->scoped_keys, frame.binding_mark);
    mem_free(arraylist_get(js_eval_private->frames, frame_index));
    arraylist_remove(js_eval_private->frames, frame_index);
}

extern "C" void js_eval_private_bind(Item unscoped_key, Item scoped_key) {
    if (js_eval_private_frame_depth <= 0) return;
    if (get_type_id(unscoped_key) != LMD_TYPE_STRING || get_type_id(scoped_key) != LMD_TYPE_STRING) return;
    if (!root_vector_push(&js_eval_private->unscoped_keys, unscoped_key)) {
        log_error("js-eval-private: cannot grow name journal");
        return;
    }
    if (!root_vector_push(&js_eval_private->scoped_keys, scoped_key)) {
        root_vector_pop(&js_eval_private->unscoped_keys);
        log_error("js-eval-private: cannot grow scoped-name journal");
    }
}

extern "C" Item js_eval_private_resolve(Item unscoped_key) {
    // static validation can run before an LJS realm exists; only eval has ambient private bindings.
    if (!js_active_runtime_state) return ItemNull;
    if (js_eval_private_frame_depth <= 0 || get_type_id(unscoped_key) != LMD_TYPE_STRING) return ItemNull;
    JsEvalPrivateFrame* frame = js_eval_private_current_frame();
    if (!frame) return ItemNull;
    int frame_start = frame->binding_mark;
    for (int i = js_eval_private_binding_count - 1; i >= frame_start; i--) {
        if (js_with_binding_key_same((*root_vector_at(&js_eval_private->unscoped_keys, (i))), unscoped_key)) {
            return (*root_vector_at(&js_eval_private->scoped_keys, (i)));
        }
    }
    return ItemNull;
}

// Global builtin function values retain the catalog ID that selected them.
// The registry is the sole owner of names, arities, and cache identity.
#define global_builtin_fn_cache_at(index) (*js_realm_intrinsic_slot(JS_REALM_SLOT_GLOBAL_BUILTIN_BASE, (index)))
#define global_builtin_fn_cache_init (js_runtime_state.intrinsics->global_builtin_initialized)

// The preamble snapshot owns the realm's catalog-backed global functions too;
// partial reset must keep their identity alongside Number.parseFloat and the
// Function.prototype restricted accessors (D7.2.2).

// Intrinsic caches seed their slots with ItemNull but a root-range clear zeroes
// them, so both patterns mean "nothing cached here".
static inline bool js_intrinsic_cache_slot_empty(Item slot) {
    return slot.item == 0 || slot.item == ItemNull.item;
}

void js_global_builtin_fn_cache_reset() {
    if (js_proto_snapshot_is_valid()) return;
    global_builtin_fn_cache_init = false;
}

extern "C" Item js_get_global_builtin_fn_by_id(Item global_id_item) {
    int global_id = (int)it2i(global_id_item);
    if (global_id <= JS_BUILTIN_GLOBAL_NONE || global_id >= JS_BUILTIN_GLOBAL_MAX) {
        return ItemNull;
    }
    const JsBuiltinGlobalSpec* spec = js_builtin_global_at(global_id - 1);
    if (!spec || spec->id != global_id || spec->kind != JS_BUILTIN_GLOBAL_FUNCTION) {
        return ItemNull;
    }
    // the active realm's immutable callable owns identity across both execution entries.
    Item shared = mvp_lmd_realm_intrinsic(spec->name, spec->len);
    if (get_type_id(shared) == LMD_TYPE_FUNC) return shared;
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (!global_builtin_fn_cache_init) {
        for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) global_builtin_fn_cache_at(i) = ItemNull;
        global_builtin_fn_cache_init = true;
    }
    if (!js_intrinsic_cache_slot_empty(global_builtin_fn_cache_at(spec->id))) {
        return global_builtin_fn_cache_at(spec->id);
    }

    const JsIntrinsicTargetSpec* target = js_intrinsic_target_find(spec->target_id);
    if (!target || !target->call_body) return ItemNull;
    // D7.2.2: publish the catalog-selected direct capability before the
    // function becomes observable; global IDs no longer select behavior at call time.
    JsFunctionLayout* fn = (JsFunctionLayout*)pool_calloc(js_input->pool, sizeof(JsFunctionLayout));
    js_function_init_abi(fn);
    js_function_init_native_module_scope(fn);
    JsCallableCode* code = js_fn_code_ensure(fn);
    if (!code) return ItemError;
    code->func_ptr = NULL;
    code->param_count = spec->param_count;
    code->formal_length = -1; // -1 = use param_count for .length
    code->catalog_id = spec->target_id;
    js_fn_native_ensure(fn)->call = target->call_body;
    js_fn_native_ensure(fn)->construct = target->construct_body;
    js_fn_native_ensure(fn)->policy = JS_NATIVE_CALL_BODY;
    fn->name = heap_create_name(spec->name, spec->len);
    // The catalog object becomes observable through the global cache below;
    // publish its executable capabilities before that ownership transfer.
    js_function_finalize_capabilities(fn);
    // prototype and properties_map left as zero (pool_calloc)
    Item result = {.function = (Function*)fn};
    global_builtin_fn_cache_at(spec->id) = result;
    return result;
}

// =============================================================================
// Built-in constructor cache: Array, Object, Function, String, Number, Boolean, etc.
// These return JsFunction objects so that `typeof Array === "function"` and
// `Array.prototype.push` work correctly.
// =============================================================================

#define js_constructor_cache_at(index) (*js_realm_intrinsic_slot(JS_REALM_SLOT_CONSTRUCTOR_BASE, (index)))
#define js_ctor_cache_init (js_runtime_state.intrinsics->constructors_initialized)
static void js_typed_array_base_reset();

// Forward declaration: snapshot mechanism preserves ctor identity across batch resets.

static uint64_t js_intrinsic_next_mutation_version() {
    uint64_t version = ++js_intrinsic_state.mutation_serial;
    if (version == 0) version = ++js_intrinsic_state.mutation_serial;
    return version;
}

static Item* js_intrinsic_prototype_slot_existing(int class_id) {
    if (!js_active_runtime_state || class_id < 0 ||
            class_id >= (int)JS_CLASS__COUNT) return NULL;
    return js_realm_slot_existing(&js_runtime_state.realm_slots,
        (JsRealmSlotId)(JS_REALM_SLOT_INTRINSIC_PROTOTYPE_BASE + class_id));
}

static Item* js_intrinsic_prototype_slot(int class_id) {
    if (class_id < 0 || class_id >= (int)JS_CLASS__COUNT ||
            !js_realm_intrinsic_slots_ensure_roots()) return NULL;
    return js_realm_intrinsic_slot(JS_REALM_SLOT_INTRINSIC_PROTOTYPE_BASE,
        class_id);
}

static void js_intrinsic_clear_prototype_slots() {
    for (int class_id = 0; class_id < (int)JS_CLASS__COUNT; class_id++) {
        Item* slot = js_intrinsic_prototype_slot_existing(class_id);
        if (slot) *slot = ItemNull;
    }
}

static void js_intrinsic_state_ensure_epoch() {
    if (js_intrinsic_state.owner_heap_epoch == js_heap_epoch) return;
    // Heap/name-pool replacement invalidates every rooted cached Item as one owner unit.
    js_intrinsic_clear_prototype_slots();
    memset(js_intrinsic_state.prototype_resolving, 0,
        sizeof(js_intrinsic_state.prototype_resolving));
    js_intrinsic_state.initialization_depth = 0;
    js_intrinsic_state.array_proto_clean_epoch = 0;
    js_intrinsic_state.array_proto_clean = false;
    js_intrinsic_state.array_sym_iter_ever_set = 0;
    js_intrinsic_state.owner_heap_epoch = js_heap_epoch;
    uint64_t version = js_intrinsic_next_mutation_version();
    // Snapshot restore can reset pristine content without changing heap_epoch;
    // publishing a fresh version for every class prevents an ABA cache match.
    for (int class_id = 0; class_id < (int)JS_CLASS__COUNT; class_id++) {
        js_intrinsic_state.mutation_versions[class_id] = version;
    }
}

extern "C" int js_intrinsic_initialization_begin_for_constructor(Item constructor) {
    js_intrinsic_state_ensure_epoch();
    for (int ctor_id = 0; ctor_id < JS_CTOR_MAX; ctor_id++) {
        if (js_constructor_cache_at(ctor_id).item == constructor.item) {
            js_intrinsic_state.initialization_depth++;
            return 1;
        }
    }
    return 0;
}

extern "C" void js_intrinsic_initialization_end_for_constructor(int active) {
    if (!active) return;
    if (js_intrinsic_state.initialization_depth > 0) {
        js_intrinsic_state.initialization_depth--;
    }
}

static void js_intrinsic_proto_cache_reset() {
    js_intrinsic_clear_prototype_slots();
    js_intrinsic_state.owner_heap_epoch = 0;
    js_intrinsic_state_ensure_epoch();
}

extern "C" void js_intrinsic_state_reset() {
    js_intrinsic_proto_cache_reset();
}

extern "C" void js_intrinsic_state_teardown() {
    js_intrinsic_clear_prototype_slots();
    memset(&js_intrinsic_state, 0, sizeof(js_intrinsic_state));
}

void js_ctor_cache_reset() {
    // If snapshot is valid, the harness preamble has already cached references to
    // the constructor Items in its module-vars. Zeroing the cache would force
    // re-creation of new JsFunction objects on next access, breaking identity with
    // the harness-cached references. Skip the reset; snapshot/restore handles state.
    if (js_proto_snapshot_is_valid()) return;
    for (int i = 0; i < JS_CTOR_MAX; i++)
        js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
            JS_REALM_SLOT_CONSTRUCTOR_BASE + i, (Item){0});
    js_intrinsic_proto_cache_reset();
    js_ctor_cache_init = false;
    js_typed_array_base_reset();
}

// Dummy func_ptr for constructors (makes typeof return "function")
JS_FORWARD_STATIC_EXPRESSION(Item, js_ctor_placeholder, (void), ItemNull)

// Event(type, init) / CustomEvent(type, init) -- called without 'new' too.
// Honours EventInitDict {bubbles, cancelable, composed [, detail]} per spec.
static Item js_ctor_event_fn(Item type_arg, Item init_arg) {
    const char* type = fn_to_cstr(type_arg);
    bool bub = false, can = false, comp = false;
    if (get_type_id(init_arg) == LMD_TYPE_MAP) {
        Item bk = js_name_item("bubbles");
        Item ck = js_name_item("cancelable");
        Item ok = js_name_item("composed");
        Item bv = js_get_key_default(init_arg, bk);
        Item cv = js_get_key_default(init_arg, ck);
        Item ov = js_get_key_default(init_arg, ok);
        if (bv.item != 0 && get_type_id(bv) != LMD_TYPE_UNDEFINED) bub = js_is_truthy(bv);
        if (cv.item != 0 && get_type_id(cv) != LMD_TYPE_UNDEFINED) can = js_is_truthy(cv);
        if (ov.item != 0 && get_type_id(ov) != LMD_TYPE_UNDEFINED) comp = js_is_truthy(ov);
    }
    return js_create_event_init(type ? type : "", bub, can, comp);
}
static Item js_ctor_custom_event_fn(Item type_arg, Item init_arg) {
    const char* type = fn_to_cstr(type_arg);
    bool bub = false, can = false, comp = false;
    Item detail = ItemNull;
    if (get_type_id(init_arg) == LMD_TYPE_MAP) {
        Item bk = js_name_item("bubbles");
        Item ck = js_name_item("cancelable");
        Item ok = js_name_item("composed");
        Item dk = js_name_item("detail");
        Item bv = js_get_key_default(init_arg, bk);
        Item cv = js_get_key_default(init_arg, ck);
        Item ov = js_get_key_default(init_arg, ok);
        Item dv = js_get_key_default(init_arg, dk);
        if (bv.item != 0 && get_type_id(bv) != LMD_TYPE_UNDEFINED) bub = js_is_truthy(bv);
        if (cv.item != 0 && get_type_id(cv) != LMD_TYPE_UNDEFINED) can = js_is_truthy(cv);
        if (ov.item != 0 && get_type_id(ov) != LMD_TYPE_UNDEFINED) comp = js_is_truthy(ov);
        if (dv.item != 0) detail = dv;
    }
    return js_create_custom_event_init(type ? type : "", bub, can, comp, detail);
}

// EventTarget() — fresh JS object with addEventListener / removeEventListener /
// dispatchEvent methods. Per spec, callable with `new` only; called as a
// function still returns a fresh target (matches V8 / Firefox behaviour for
// historical EventTarget extension semantics).
JS_FORWARD_STATIC_ITEM(js_ctor_event_target_fn, (), js_create_event_target, ())

#define JS_DEFINE_HOST_CTOR_BODY_0(token, target) \
    Item js_intrinsic_ctor_##token##_call_body(Item callee, Item this_value, \
            Item* args, int argc, uint64_t* result_home) { \
        (void)callee; (void)this_value; (void)args; (void)argc; \
        (void)result_home; \
        return target(); \
    }

#define JS_DEFINE_HOST_CTOR_BODY_1(token, target) \
    Item js_intrinsic_ctor_##token##_call_body(Item callee, Item this_value, \
            Item* args, int argc, uint64_t* result_home) { \
        (void)callee; (void)this_value; (void)result_home; \
        return target(argc > 0 && args ? args[0] : make_js_undefined()); \
    }

#define JS_DEFINE_HOST_CTOR_BODY_2(token, target) \
    Item js_intrinsic_ctor_##token##_call_body(Item callee, Item this_value, \
            Item* args, int argc, uint64_t* result_home) { \
        (void)callee; (void)this_value; (void)result_home; \
        Item first = argc > 0 && args ? args[0] : make_js_undefined(); \
        Item second = argc > 1 && args ? args[1] : make_js_undefined(); \
        return target(first, second); \
    }

JS_DEFINE_HOST_CTOR_BODY_2(event, js_ctor_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(custom_event, js_ctor_custom_event_fn)
JS_DEFINE_HOST_CTOR_BODY_0(event_target, js_ctor_event_target_fn)
JS_DEFINE_HOST_CTOR_BODY_2(ui_event, js_ctor_ui_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(focus_event, js_ctor_focus_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(mouse_event, js_ctor_mouse_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(wheel_event, js_ctor_wheel_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(keyboard_event, js_ctor_keyboard_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(composition_event, js_ctor_composition_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(input_event, js_ctor_input_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(pointer_event, js_ctor_pointer_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(touch_event, js_ctor_touch_event_fn)
JS_DEFINE_HOST_CTOR_BODY_1(static_range, js_ctor_static_range_fn)
JS_DEFINE_HOST_CTOR_BODY_2(transition_event, js_ctor_transition_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(animation_event, js_ctor_animation_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(webgl_context_event, js_ctor_webgl_context_event_fn)

static Item js_construct_payload_event(Item* args, int argc, Item new_target,
        JsClass cls, Item (*create)(Item, Item), const char* missing_type) {
    if (argc < 1) return js_throw_type_error(missing_type);
    RootFrame roots(2);
    Rooted<Item> target(roots, new_target);
    Rooted<Item> result(roots, create(args[0], argc > 1 ? args[1] : make_js_undefined()));
    JS_RETURN_IF_ERROR(result.get());
    return js_apply_constructed_default_prototype(result.get(), target.get(), cls);
}

#define JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(name, cls, create, label) \
    Item js_intrinsic_ctor_##name##_construct_body(Item, Item* args, int argc, Item target, uint64_t*) { \
        return js_construct_payload_event(args, argc, target, cls, create, label " requires a type argument"); \
    }
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(content_visibility_auto_state_change_event,
    JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT, js_ctor_content_visibility_auto_state_change_event,
    "ContentVisibilityAutoStateChangeEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(security_policy_violation_event,
    JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT, js_ctor_security_policy_violation_event, "SecurityPolicyViolationEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(message_event, JS_CLASS_MESSAGE_EVENT, js_ctor_message_event_fn, "MessageEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(storage_event, JS_CLASS_STORAGE_EVENT, js_ctor_storage_event_fn, "StorageEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(submit_event, JS_CLASS_SUBMIT_EVENT, js_ctor_submit_event_fn, "SubmitEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(form_data_event, JS_CLASS_FORM_DATA_EVENT, js_ctor_form_data_event_fn, "FormDataEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(toggle_event, JS_CLASS_TOGGLE_EVENT, js_ctor_toggle_event_fn, "ToggleEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(progress_event, JS_CLASS_PROGRESS_EVENT, js_ctor_progress_event_fn, "ProgressEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(command_event, JS_CLASS_COMMAND_EVENT, js_ctor_command_event_fn, "CommandEvent")
#undef JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT

Item js_intrinsic_ctor_placeholder_call_body(Item callee, Item this_value,
        Item* args, int argc, uint64_t* result_home) {
    return ItemNull;
}

#undef JS_DEFINE_HOST_CTOR_BODY_2
#undef JS_DEFINE_HOST_CTOR_BODY_1
#undef JS_DEFINE_HOST_CTOR_BODY_0

// Reset constructor prototype objects between batch tests.
//
// Strategy: snapshot+restore (preserves Map* identity across batch tests).
//
// The harness preamble caches references like `var TypedArray = Object.getPrototypeOf(Int8Array)`.
// If we destroy these prototypes between tests and lazily recreate them, the harness's
// cached references diverge from fresh `Int8Array.prototype` lookups → identity asserts fail
// downstream (~1400 typed-array test failures).
//
// Instead, on the first reset (post-preamble), we take a deep snapshot of each
// ctor's prototype Map contents. On subsequent resets we restore that snapshot
// in-place, preserving the Map* address. Tests that mutate built-in prototypes
// are isolated from each other.
static void js_typed_array_base_reset(); // forward declaration

// %TypedArray% intrinsic: shared base constructor for all TypedArray types.
// (Forward declarations moved up so the snapshot code below can reference them.)
#define js_typed_array_base (*js_realm_slot(&js_runtime_state.realm_slots, JS_REALM_SLOT_TYPED_ARRAY_BASE))
#define js_typed_array_base_proto (*js_realm_slot(&js_runtime_state.realm_slots, JS_REALM_SLOT_TYPED_ARRAY_BASE_PROTOTYPE))
// float16array is still part of the typed-array surface; the prototype snapshot
// table must cover every JsTypedArrayType enum slot.
#define JS_TYPED_ARRAY_TYPE_COUNT JS_TYPED_ARRAY_CACHE_TYPE_COUNT
static inline Item& js_typed_array_per_type_proto_at(int element_type) {
    return *js_realm_slot(&js_runtime_state.realm_slots,
        (JsRealmSlotId)(JS_REALM_SLOT_TYPED_ARRAY_PROTO_INT8 + element_type));
}

// Map snapshot: the pristine shadow is a rooted GC Map, rather than untraced raw
// bytes, so accessors and other pointer fields remain alive across collections.
// On restore, the observable Map's address is preserved; only its contents reset.
struct MapSnapshot {
    Map*     m;          // observable identity (NULL = no snapshot)
    Item     pristine;   // rooted, private shadow Map carrying pristine data
    void*    type;       // TypeMap* at preamble
    int      data_cap;   // data buffer capacity at preamble
    uint8_t  flags;      // packed Map flags at the snapshot boundary
};

// Global catalog functions only need their own property map. Constructors and
// intrinsic methods extend this compact common carrier with prototype state.
struct JsFunctionSnapshot {
    JsFunction* function;
    Item        properties_map;   // Item value (preserved)
    MapSnapshot props_map;        // contents snapshot of properties_map Map
    bool        valid;
};

struct JsPrototypeFunctionSnapshot : JsFunctionSnapshot {
    Item        prototype;        // Item value (preserved)
    MapSnapshot proto_map;        // contents snapshot of function.prototype
};

struct JsPrototypeSnapshotState {
    JsPrototypeFunctionSnapshot ctor_snapshots[JS_CTOR_MAX] = {};
    JsFunctionSnapshot global_builtin_fn_snapshots[JS_BUILTIN_GLOBAL_MAX] = {};
    JsPrototypeFunctionSnapshot* intrinsic_function_snapshots = NULL;
    int intrinsic_function_snapshot_count = 0;
    int intrinsic_function_snapshot_capacity = 0;
    MapSnapshot typed_array_base_proto_snap = {};
    Item typed_array_base_snap = {};
    Item typed_array_base_proto_item_snap = {};
    Item typed_array_per_type_proto_snap[JS_TYPED_ARRAY_TYPE_COUNT] = {};
    MapSnapshot typed_array_per_type_proto_map_snap[JS_TYPED_ARRAY_TYPE_COUNT] = {};
    bool valid = false;
    uint64_t roots_epoch = 0;
    uint64_t intrinsic_function_roots_epoch = 0;
};

static JsPrototypeSnapshotState* js_proto_snapshot_state() {
    if (!js_active_runtime_state) return NULL;
    JsPrototypeSnapshotState* state = js_runtime_state.prototype_snapshot_state;
    if (!state) {
        state = (JsPrototypeSnapshotState*)mem_calloc(1,
            sizeof(JsPrototypeSnapshotState), MEM_CAT_JS_RUNTIME);
        if (!state) {
            log_error("prototype-snapshot: failed to allocate context state");
            return NULL;
        }
        js_runtime_state.prototype_snapshot_state = state;
    }
    return state;
}

#define js_ctor_snapshots (js_proto_snapshot_state()->ctor_snapshots)
#define js_global_builtin_fn_snapshots (js_proto_snapshot_state()->global_builtin_fn_snapshots)
#define js_typed_array_base_proto_snap (js_proto_snapshot_state()->typed_array_base_proto_snap)
#define js_typed_array_base_snap (js_proto_snapshot_state()->typed_array_base_snap)
#define js_typed_array_base_proto_item_snap (js_proto_snapshot_state()->typed_array_base_proto_item_snap)
#define js_typed_array_per_type_proto_snap (js_proto_snapshot_state()->typed_array_per_type_proto_snap)
#define js_typed_array_per_type_proto_map_snap (js_proto_snapshot_state()->typed_array_per_type_proto_map_snap)
#define js_proto_snapshot_valid (js_proto_snapshot_state()->valid)

typedef void (*JsSnapshotRootSlotOp)(uint64_t* slot);

static void js_proto_snapshot_visit_root_slots(JsPrototypeSnapshotState* state,
        JsSnapshotRootSlotOp op) {
    if (!state || !op) return;
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        op(&state->ctor_snapshots[i].prototype.item);
        op(&state->ctor_snapshots[i].properties_map.item);
        op(&state->ctor_snapshots[i].proto_map.pristine.item);
        op(&state->ctor_snapshots[i].props_map.pristine.item);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        op(&state->global_builtin_fn_snapshots[i].properties_map.item);
        op(&state->global_builtin_fn_snapshots[i].props_map.pristine.item);
    }
    op(&state->typed_array_base_snap.item);
    op(&state->typed_array_base_proto_item_snap.item);
    op(&state->typed_array_base_proto_snap.pristine.item);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        op(&state->typed_array_per_type_proto_map_snap[i].pristine.item);
    }
}

static void js_proto_snapshot_visit_intrinsic_function_root_slots(
        JsPrototypeSnapshotState* state, JsSnapshotRootSlotOp op) {
    if (!state || !op) return;
    for (int i = 0; i < state->intrinsic_function_snapshot_capacity; i++) {
        JsPrototypeFunctionSnapshot* snap =
            &state->intrinsic_function_snapshots[i];
        op(&snap->prototype.item);
        op(&snap->properties_map.item);
        op(&snap->proto_map.pristine.item);
        op(&snap->props_map.pristine.item);
    }
}

static void js_proto_snapshot_ensure_roots() {
    JsPrototypeSnapshotState* state = js_proto_snapshot_state();
    if (!state || !context || !context->heap || !context->heap->gc) return;
    uint64_t epoch = js_get_heap_epoch();
    if (state->roots_epoch != epoch) {
        js_proto_snapshot_visit_root_slots(state, heap_register_gc_root);
        heap_register_gc_root_range((uint64_t*)state->typed_array_per_type_proto_snap,
            JS_TYPED_ARRAY_TYPE_COUNT);
        state->roots_epoch = epoch;
    }
    if (state->intrinsic_function_roots_epoch != epoch) {
        js_proto_snapshot_visit_intrinsic_function_root_slots(state,
            heap_register_gc_root);
        state->intrinsic_function_roots_epoch = epoch;
    }
}

extern "C" void js_runtime_prototype_snapshot_destroy_context(JsRuntimeState* runtime_state) {
    if (!runtime_state || !runtime_state->prototype_snapshot_state) return;
    JsPrototypeSnapshotState* state = runtime_state->prototype_snapshot_state;
    if (state->roots_epoch != 0 && context && context->heap &&
            context->heap->gc && state->roots_epoch == js_get_heap_epoch()) {
        js_proto_snapshot_visit_root_slots(state, heap_unregister_gc_root);
        heap_unregister_gc_root_range(
            (uint64_t*)state->typed_array_per_type_proto_snap);
    }
    if (state->intrinsic_function_roots_epoch != 0 && context && context->heap &&
            context->heap->gc &&
            state->intrinsic_function_roots_epoch == js_get_heap_epoch()) {
        js_proto_snapshot_visit_intrinsic_function_root_slots(state,
            heap_unregister_gc_root);
    }
    if (state->intrinsic_function_snapshots) {
        mem_free(state->intrinsic_function_snapshots);
    }
    mem_free(state);
    runtime_state->prototype_snapshot_state = NULL;
}

extern "C" Item js_get_typed_array_base();

static void js_proto_snapshot_bootstrap_constructors() {
    static const int intrinsic_classes[] = {
        JS_CLASS_OBJECT, JS_CLASS_ARRAY, JS_CLASS_FUNCTION,
        JS_CLASS_STRING, JS_CLASS_NUMBER, JS_CLASS_BOOLEAN,
        JS_CLASS_SYMBOL, JS_CLASS_BIGINT, JS_CLASS_ERROR,
        JS_CLASS_TYPE_ERROR, JS_CLASS_RANGE_ERROR, JS_CLASS_REFERENCE_ERROR,
        JS_CLASS_SYNTAX_ERROR, JS_CLASS_URI_ERROR, JS_CLASS_EVAL_ERROR,
        JS_CLASS_AGGREGATE_ERROR, JS_CLASS_REGEXP, JS_CLASS_DATE,
        JS_CLASS_PROMISE, JS_CLASS_MAP, JS_CLASS_SET, JS_CLASS_WEAK_MAP,
        JS_CLASS_WEAK_SET, JS_CLASS_WEAK_REF, JS_CLASS_FINALIZATION_REGISTRY,
        JS_CLASS_ARRAY_BUFFER, JS_CLASS_SHARED_ARRAY_BUFFER, JS_CLASS_DATA_VIEW,
        JS_CLASS_EVENT, JS_CLASS_CUSTOM_EVENT, JS_CLASS_EVENT_TARGET,
        JS_CLASS_UI_EVENT, JS_CLASS_FOCUS_EVENT, JS_CLASS_MOUSE_EVENT,
        JS_CLASS_WHEEL_EVENT, JS_CLASS_KEYBOARD_EVENT, JS_CLASS_COMPOSITION_EVENT,
        JS_CLASS_INPUT_EVENT, JS_CLASS_POINTER_EVENT, JS_CLASS_TOUCH_EVENT,
        JS_CLASS_STATIC_RANGE,
        JS_CLASS_TRANSITION_EVENT, JS_CLASS_ANIMATION_EVENT, JS_CLASS_WEBGL_CONTEXT_EVENT,
        JS_CLASS_MESSAGE_EVENT, JS_CLASS_STORAGE_EVENT, JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT,
        JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT,
        JS_CLASS_SUBMIT_EVENT, JS_CLASS_FORM_DATA_EVENT, JS_CLASS_TOGGLE_EVENT,
        JS_CLASS_PROGRESS_EVENT, JS_CLASS_COMMAND_EVENT,
        0
    };
    for (int i = 0; intrinsic_classes[i]; i++) {
        js_get_intrinsic_prototype_for_class(intrinsic_classes[i]);
    }
    js_get_typed_array_base();
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        js_get_typed_array_per_type_proto(i);
    }
    // The harness is compiled before its first test executes, so the initial
    // reset can otherwise snapshot an empty global-function cache. Materialize
    // the catalog functions here; later tests may delete configurable metadata
    // such as encodeURI.length, which must be restored at the snapshot boundary
    // (D7.2.2).
    for (int i = 0; i < js_builtin_global_count(); i++) {
        const JsBuiltinGlobalSpec* spec = js_builtin_global_at(i);
        if (!spec || spec->kind != JS_BUILTIN_GLOBAL_FUNCTION ||
                !(spec->flags & JS_BUILTIN_GLOBAL_INSTALL)) continue;
        js_get_global_builtin_fn_by_id((Item){.item = i2it(spec->id)});
    }
}

static void js_proto_snapshot_clear_map(MapSnapshot* snap) {
    if (!snap) return;
    snap->m = NULL;
    snap->pristine = (Item){0};
    snap->type = NULL;
    snap->data_cap = 0;
    snap->flags = 0;
}

static void js_proto_snapshot_map(MapSnapshot* snap, Map* m) {
    js_proto_snapshot_clear_map(snap);
    if (!m) return;
    snap->m = m;
    snap->type = m->type;
    snap->data_cap = m->data_cap;
    snap->flags = m->flags;

    Map* pristine = (Map*)heap_calloc(sizeof(Map), LMD_TYPE_MAP);
    if (!pristine) {
        log_error("prototype-snapshot: failed to allocate pristine Map");
        snap->m = NULL;
        return;
    }
    pristine->type_id = LMD_TYPE_MAP;
    pristine->flags = m->flags;
    // The shadow owns only packed shape data, never a source Map's trailing
    // native payload; descriptor kind keeps GC tracing on that exact contract.
    pristine->map_kind = MAP_KIND_DESC;
    pristine->type = m->type;
    pristine->data_cap = m->data_cap;
    snap->pristine = (Item){.map = pristine};
    if (m->data_cap > 0 && m->data) {
        pristine->data = heap_data_calloc((size_t)m->data_cap);
        if (!pristine->data) {
            log_error("prototype-snapshot: failed to allocate pristine Map data");
            js_proto_snapshot_clear_map(snap);
            return;
        }
        // D5.3.1: data_cap is the complete allocation contract, including
        // constructor-reserved slots beyond the packed TypeMap byte_size.
        memcpy(pristine->data, m->data, (size_t)m->data_cap);
    }
}

static void js_proto_restore_map(const MapSnapshot* snap) {
    if (!snap->m || get_type_id(snap->pristine) != LMD_TYPE_MAP ||
            !snap->pristine.map) {
        return;
    }
    Map* m = snap->m;
    if (snap->data_cap > 0 && (!m->data || m->data_cap < snap->data_cap)) {
        void* data = heap_data_calloc((size_t)snap->data_cap);
        if (!data) {
            log_error("prototype-snapshot: failed to restore map data buffer");
            return;
        }
        m->data = data;
        m->data_cap = snap->data_cap;
    }
    m->type = snap->type;
    m->data_cap = snap->data_cap;
    m->flags = snap->flags;
    if (snap->data_cap > 0 && m->data && snap->pristine.map->data) {
        // Raw external bytes do not participate in precise GC and allowed
        // accessor pairs to be swept. The rooted shadow Map keeps every edge
        // traced while its data buffer follows compaction (D5.3.1, D7.2.2).
        memcpy(m->data, snap->pristine.map->data, (size_t)snap->data_cap);
    }
}

static void js_proto_snapshot_clear_function(JsFunctionSnapshot* snap) {
    if (!snap) return;
    snap->function = NULL;
    snap->properties_map = (Item){0};
    snap->valid = false;
    js_proto_snapshot_clear_map(&snap->props_map);
}

static void js_proto_snapshot_capture_function(JsFunctionSnapshot* snap,
        JsFunction* function) {
    if (!snap || !function) return;
    snap->function = function;
    snap->properties_map = function->properties_map;
    snap->valid = true;
    if (get_type_id(function->properties_map) == LMD_TYPE_MAP) {
        js_proto_snapshot_map(&snap->props_map, function->properties_map.map);
    }
}

static void js_proto_snapshot_restore_function(const JsFunctionSnapshot* snap) {
    if (!snap || !snap->valid || !snap->function) return;
    snap->function->properties_map = snap->properties_map;
    if (snap->props_map.m) js_proto_restore_map(&snap->props_map);
}

static void js_proto_snapshot_clear_prototype_function(
        JsPrototypeFunctionSnapshot* snap) {
    if (!snap) return;
    js_proto_snapshot_clear_function(snap);
    snap->prototype = (Item){0};
    js_proto_snapshot_clear_map(&snap->proto_map);
}

static void js_proto_snapshot_capture_prototype_function(
        JsPrototypeFunctionSnapshot* snap, JsFunction* function) {
    if (!snap || !function) return;
    js_proto_snapshot_capture_function(snap, function);
    snap->prototype = function->prototype;
    if (get_type_id(function->prototype) == LMD_TYPE_MAP) {
        js_proto_snapshot_map(&snap->proto_map, function->prototype.map);
    } else if (get_type_id(function->prototype) == LMD_TYPE_FUNC) {
        // %Function.prototype% is callable; its observable own state lives in
        // the function properties map rather than in a standalone Map.
        JsFunction* prototype_function =
            (JsFunction*)function->prototype.function;
        if (prototype_function &&
                get_type_id(prototype_function->properties_map) == LMD_TYPE_MAP) {
            js_proto_snapshot_map(&snap->proto_map,
                prototype_function->properties_map.map);
        }
    }
}

static void js_proto_snapshot_restore_prototype_function(
        const JsPrototypeFunctionSnapshot* snap) {
    if (!snap || !snap->valid || !snap->function) return;
    snap->function->prototype = snap->prototype;
    snap->function->properties_map = snap->properties_map;
    if (snap->proto_map.m) js_proto_restore_map(&snap->proto_map);
    if (snap->props_map.m) js_proto_restore_map(&snap->props_map);
}

typedef void (*JsSnapshotMapVisitor)(MapSnapshot* snap, void* data);

static void js_proto_snapshot_visit_intrinsic_source_maps(
        JsPrototypeSnapshotState* state, JsSnapshotMapVisitor visit, void* data) {
    if (!state || !visit) return;
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        visit(&state->ctor_snapshots[i].proto_map, data);
        visit(&state->ctor_snapshots[i].props_map, data);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        visit(&state->global_builtin_fn_snapshots[i].props_map, data);
    }
    visit(&state->typed_array_base_proto_snap, data);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        visit(&state->typed_array_per_type_proto_map_snap[i], data);
    }
}

static void js_proto_snapshot_count_function_slots(MapSnapshot* snap,
        void* data) {
    if (!snap || !snap->m || !snap->m->type || !data) return;
    TypeMap* type = (TypeMap*)snap->m->type;
    int* count = (int*)data;
    if (type->length <= 0) return;
    // Every data entry can contribute one function and every virtual accessor
    // can contribute a getter plus a setter, so this is an exact safe bound.
    *count += (int)(type->length * 2);
}

static void js_proto_snapshot_clear_intrinsic_function_snapshots(
        JsPrototypeSnapshotState* state) {
    if (!state) return;
    for (int i = 0; i < state->intrinsic_function_snapshot_capacity; i++) {
        JsPrototypeFunctionSnapshot* snap =
            &state->intrinsic_function_snapshots[i];
        js_proto_snapshot_clear_prototype_function(snap);
    }
    state->intrinsic_function_snapshot_count = 0;
}

static bool js_proto_snapshot_reserve_intrinsic_functions(
        JsPrototypeSnapshotState* state, int capacity) {
    if (!state || capacity <= state->intrinsic_function_snapshot_capacity) {
        return true;
    }
    JsPrototypeFunctionSnapshot* snapshots =
        (JsPrototypeFunctionSnapshot*)mem_calloc((size_t)capacity,
            sizeof(JsPrototypeFunctionSnapshot), MEM_CAT_JS_RUNTIME);
    if (!snapshots) {
        log_error("prototype-snapshot: failed to reserve intrinsic function snapshots");
        return false;
    }
    if (state->intrinsic_function_roots_epoch != 0 && context && context->heap &&
            context->heap->gc &&
            state->intrinsic_function_roots_epoch == js_get_heap_epoch()) {
        js_proto_snapshot_visit_intrinsic_function_root_slots(state,
            heap_unregister_gc_root);
    }
    if (state->intrinsic_function_snapshots) {
        mem_free(state->intrinsic_function_snapshots);
    }
    state->intrinsic_function_snapshots = snapshots;
    state->intrinsic_function_snapshot_capacity = capacity;
    state->intrinsic_function_snapshot_count = 0;
    state->intrinsic_function_roots_epoch = 0;
    return true;
}

static void js_proto_snapshot_add_intrinsic_function(
        JsPrototypeSnapshotState* state, Item function_item) {
    if (!state || get_type_id(function_item) != LMD_TYPE_FUNC) return;
    for (int i = 0; i < state->intrinsic_function_snapshot_count; i++) {
        if (state->intrinsic_function_snapshots[i].function ==
                (JsFunction*)function_item.function) {
            return;
        }
    }
    if (state->intrinsic_function_snapshot_count >=
            state->intrinsic_function_snapshot_capacity) {
        log_error("prototype-snapshot: intrinsic function snapshot capacity exhausted");
        return;
    }

    RootFrame roots(1);
    Rooted<Item> function_root(roots, function_item);
    JsPrototypeFunctionSnapshot* snap =
        &state->intrinsic_function_snapshots[
            state->intrinsic_function_snapshot_count++];
    JsFunction* function = (JsFunction*)function_root.get().function;
    if (!function) {
        state->intrinsic_function_snapshot_count--;
        return;
    }
    js_proto_snapshot_capture_prototype_function(snap, function);
    // Built-in method functions remain reachable through a pristine prototype
    // map. Their own descriptor maps must also reset, or a prior test's
    // `delete method.length` leaks into the next hot-batch realm (D7.2.2).
    snap->function = (JsFunction*)function_root.get().function;
}

static void js_proto_snapshot_collect_intrinsic_functions(MapSnapshot* snap,
        void* data) {
    JsPrototypeSnapshotState* state = (JsPrototypeSnapshotState*)data;
    if (!state || !snap || !snap->m || !snap->m->type) return;
    TypeMap* type = (TypeMap*)snap->m->type;
    FOR_EACH_MAP_FIELD(type, entry) {
        if (jspd_is_deleted(entry)) continue;
        if (jspd_is_accessor(entry)) {
            JsAccessorPair* pair = js_shape_entry_accessor_pair(entry);
            if (!pair) continue;
            js_proto_snapshot_add_intrinsic_function(state, pair->getter);
            js_proto_snapshot_add_intrinsic_function(state, pair->setter);
        } else {
            if (!snap->m->data || entry->byte_offset < 0) continue;
            Item value = _map_read_field(entry, snap->m->data);
            js_proto_snapshot_add_intrinsic_function(state, value);
        }
    }
}

static void js_proto_snapshot_take_intrinsic_function_maps(
        JsPrototypeSnapshotState* state) {
    int capacity = 0;
    js_proto_snapshot_visit_intrinsic_source_maps(state,
        js_proto_snapshot_count_function_slots, &capacity);
    if (!js_proto_snapshot_reserve_intrinsic_functions(state, capacity)) return;
    // The dynamic snapshot slots are native storage, so publish them as exact
    // roots before their pristine Map allocations can trigger collection.
    js_proto_snapshot_ensure_roots();
    js_proto_snapshot_visit_intrinsic_source_maps(state,
        js_proto_snapshot_collect_intrinsic_functions, state);
}

JS_FORWARD_STATIC_EXPRESSION(bool, js_proto_snapshot_map_requires_typemap_detach,
    (const MapSnapshot* snap, Map* map), snap && map && snap->m == map && snap->type == map->type)

extern "C" bool js_proto_snapshot_requires_typemap_detach(Item object) {
    if (!js_active_runtime_state) return false;
    JsPrototypeSnapshotState* state =
        (JsPrototypeSnapshotState*)js_runtime_state.prototype_snapshot_state;
    if (!state || !state->valid) return false;
    Map* map = js_obj_underlying_map(object);
    if (!map) return false;
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        const JsPrototypeFunctionSnapshot* snap = &state->ctor_snapshots[i];
        if (snap->valid &&
                (js_proto_snapshot_map_requires_typemap_detach(&snap->proto_map, map) ||
                 js_proto_snapshot_map_requires_typemap_detach(&snap->props_map, map))) {
            return true;
        }
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        const JsFunctionSnapshot* snap =
            &state->global_builtin_fn_snapshots[i];
        if (snap->valid &&
                js_proto_snapshot_map_requires_typemap_detach(&snap->props_map, map)) {
            return true;
        }
    }
    for (int i = 0; i < state->intrinsic_function_snapshot_count; i++) {
        const JsPrototypeFunctionSnapshot* snap =
            &state->intrinsic_function_snapshots[i];
        if (snap->valid &&
                (js_proto_snapshot_map_requires_typemap_detach(&snap->proto_map, map) ||
                 js_proto_snapshot_map_requires_typemap_detach(&snap->props_map, map))) {
            return true;
        }
    }
    if (js_proto_snapshot_map_requires_typemap_detach(
            &state->typed_array_base_proto_snap, map)) {
        return true;
    }
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        if (js_proto_snapshot_map_requires_typemap_detach(
                &state->typed_array_per_type_proto_map_snap[i], map)) {
            return true;
        }
    }
    return false;
}

static void js_proto_snapshot_take_locked() {
    js_proto_snapshot_ensure_roots();
    js_proto_snapshot_valid = true;
    js_proto_snapshot_clear_intrinsic_function_snapshots(
        js_proto_snapshot_state());
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        JsPrototypeFunctionSnapshot* s = &js_ctor_snapshots[i];
        js_proto_snapshot_clear_prototype_function(s);
        Item ci = js_constructor_cache_at(i);
        if (ci.item == 0 || ci.item == ItemNull.item) continue;
        JsFunction* ctor = (JsFunction*)ci.function;
        if (!ctor) continue;
        js_proto_snapshot_capture_prototype_function(s, ctor);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        JsFunctionSnapshot* s = &js_global_builtin_fn_snapshots[i];
        js_proto_snapshot_clear_function(s);
        Item function_item = global_builtin_fn_cache_at(i);
        if (get_type_id(function_item) != LMD_TYPE_FUNC) continue;
        JsFunction* function = (JsFunction*)function_item.function;
        if (!function) continue;
        js_proto_snapshot_capture_function(s, function);
    }
    // %TypedArray% intrinsic + its prototype + per-type prototypes
    js_typed_array_base_snap = js_typed_array_base;
    js_typed_array_base_proto_item_snap = js_typed_array_base_proto;
    js_proto_snapshot_clear_map(&js_typed_array_base_proto_snap);
    if (js_typed_array_base_proto.item != 0 && get_type_id(js_typed_array_base_proto) == LMD_TYPE_MAP) {
        js_proto_snapshot_map(&js_typed_array_base_proto_snap, js_typed_array_base_proto.map);
    }
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        Item p = js_typed_array_per_type_proto_at(i);
        js_typed_array_per_type_proto_snap[i] = p;
        js_proto_snapshot_clear_map(
            &js_typed_array_per_type_proto_map_snap[i]);
        if (p.item != 0 && get_type_id(p) == LMD_TYPE_MAP) {
            js_proto_snapshot_map(&js_typed_array_per_type_proto_map_snap[i], p.map);
        }
    }
    js_proto_snapshot_take_intrinsic_function_maps(js_proto_snapshot_state());
}

static void js_proto_snapshot_restore_locked() {
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        JsPrototypeFunctionSnapshot* s = &js_ctor_snapshots[i];
        js_proto_snapshot_restore_prototype_function(s);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        JsFunctionSnapshot* s = &js_global_builtin_fn_snapshots[i];
        // Global catalog functions survive hot reset for identity. Their own
        // maps must therefore be restored too: a test-local delete of
        // encodeURI.length otherwise poisons the next test (D7.2.2).
        js_proto_snapshot_restore_function(s);
    }
    JsPrototypeSnapshotState* state = js_proto_snapshot_state();
    for (int i = 0; state && i < state->intrinsic_function_snapshot_count; i++) {
        JsPrototypeFunctionSnapshot* s =
            &state->intrinsic_function_snapshots[i];
        js_proto_snapshot_restore_prototype_function(s);
    }
    js_typed_array_base = js_typed_array_base_snap;
    js_typed_array_base_proto = js_typed_array_base_proto_item_snap;
    if (js_typed_array_base_proto_snap.m) js_proto_restore_map(&js_typed_array_base_proto_snap);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        js_typed_array_per_type_proto_at(i) = js_typed_array_per_type_proto_snap[i];
        if (js_typed_array_per_type_proto_map_snap[i].m)
            js_proto_restore_map(&js_typed_array_per_type_proto_map_snap[i]);
    }
}

extern "C" void js_reset_constructor_prototypes() {
    if (!js_proto_snapshot_valid) {
        if (!js_input || !js_input->pool) return;
        js_proto_snapshot_bootstrap_constructors();
        if (!js_ctor_cache_init) return;
        // First call after preamble: capture snapshot. State is already correct.
        js_proto_snapshot_take_locked();
        js_intrinsic_state_reset();
        // Still clear globalThis so it's regenerated against the snapshotted prototypes.
        js_reset_existing_root_slot(&js_global_environment_state->roots,
            JS_GLOBAL_ENV_GLOBAL_THIS, (Item){0});
        return;
    }
    // Subsequent calls: restore snapshot (preserves Map* identity).
    js_proto_snapshot_restore_locked();
    js_intrinsic_state_reset();
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_GLOBAL_THIS, (Item){0});
}

JS_FORWARD_EXPRESSION(bool, js_proto_snapshot_is_valid, (void), js_proto_snapshot_valid)

// Invalidate snapshot — must be called before pool/heap teardown that frees
// the underlying ctor / Map allocations (e.g. crash recovery in batch mode).
// After this, the next js_reset_constructor_prototypes() will take a fresh
// snapshot rather than restore from stale pointers.
extern "C" void js_proto_snapshot_invalidate() {
    js_proto_snapshot_valid = false;
    js_intrinsic_proto_cache_reset();
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        js_proto_snapshot_clear_prototype_function(&js_ctor_snapshots[i]);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        js_proto_snapshot_clear_function(&js_global_builtin_fn_snapshots[i]);
    }
    js_proto_snapshot_clear_intrinsic_function_snapshots(
        js_proto_snapshot_state());
    js_typed_array_base_snap = (Item){0};
    js_typed_array_base_proto_item_snap = (Item){0};
    js_proto_snapshot_clear_map(&js_typed_array_base_proto_snap);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        js_typed_array_per_type_proto_snap[i] = (Item){0};
        js_proto_snapshot_clear_map(
            &js_typed_array_per_type_proto_map_snap[i]);
    }
}

// Get the per-type prototype for a given typed array element type.
// Creates it lazily if needed.



extern "C" Item js_get_typed_array_base() {
    Item shared = mvp_lmd_realm_intrinsic("TypedArray", 10);
    if (get_type_id(shared) == LMD_TYPE_FUNC) return shared;
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (js_typed_array_base.item != 0) return js_typed_array_base;
    // Create the %TypedArray% intrinsic function object
    JsFunctionLayout* fn = (JsFunctionLayout*)pool_calloc(js_input->pool, sizeof(JsFunctionLayout));
    js_function_init_abi(fn);
    JsCallableCode* code = js_fn_code_ensure(fn);
    if (!code) return ItemError;
    code->func_ptr = (void*)js_ctor_placeholder;
    code->param_count = 0;
    code->formal_length = -1;
    code->intrinsic_class = JS_CLASS_TYPED_ARRAY;
    fn->name = heap_create_name("TypedArray", 10);
    js_fn_native_ensure(fn)->call = js_typed_array_base_call_body;
    js_fn_native_ensure(fn)->construct = js_typed_array_base_construct_body;
    js_fn_native_ensure(fn)->policy = JS_NATIVE_CALL_BODY;
    // %TypedArray% is cached immediately, so its capability slots must already
    // be final even though its prototype is initialized lazily afterwards.
    js_function_finalize_capabilities(fn);
    js_typed_array_base = (Item){.function = (Function*)fn};
    // Eagerly initialize %TypedArray%.prototype so it's available before any
    // concrete TypedArray prototype chain is set up (e.g., Object.getPrototypeOf(Int8Array).prototype)
    js_get_typed_array_base_proto();
    return js_typed_array_base;
}

// Defined in js_runtime.cpp — populates %TypedArray%.prototype with proper Array builtins
extern "C" void js_populate_typed_array_base_proto(Item proto, Item base_ctor);

extern "C" Item js_get_typed_array_base_proto() {
    Item shared = mvp_lmd_realm_intrinsic("TypedArray", 10);
    if (get_type_id(shared) == LMD_TYPE_FUNC) return js_get_name_id(shared, JS_NAME_PROTOTYPE);
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (js_typed_array_base_proto.item != 0) return js_typed_array_base_proto;
    js_typed_array_base_proto = js_new_object();
    // Set __is_proto__ marker
    js_set_name_key(js_typed_array_base_proto, "__is_proto__", 12, (Item){.item = b2it(true)});
    // Connect %TypedArray%.prototype to %TypedArray%
    Item base = js_get_typed_array_base();
    JsFunctionLayout* base_fn = (JsFunctionLayout*)base.function;
    base_fn->prototype = js_typed_array_base_proto;
    heap_register_gc_root(&base_fn->prototype.item);
    Item proto_key = js_name_item("prototype", 9);
    js_func_init_property(base, proto_key, js_typed_array_base_proto);
    js_mark_non_writable(base, proto_key);
    js_mark_non_enumerable(base, proto_key);
    js_mark_non_configurable(base, proto_key);

    // Populate methods on %TypedArray%.prototype and static methods on %TypedArray%
    js_populate_typed_array_base_proto(js_typed_array_base_proto, base);

    return js_typed_array_base_proto;
}

static void js_typed_array_base_reset() {
    js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
        JS_REALM_SLOT_TYPED_ARRAY_BASE, (Item){0});
    js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
        JS_REALM_SLOT_TYPED_ARRAY_BASE_PROTOTYPE, (Item){0});
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++)
        js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
            JS_REALM_SLOT_TYPED_ARRAY_PROTO_INT8 + i, (Item){0});
}

// Get/create per-type prototype for a typed array element type.
// Sets constructor → concrete constructor, BYTES_PER_ELEMENT, __proto__ → %TypedArray%.prototype
extern "C" Item js_get_typed_array_per_type_proto(int element_type) {
    if (element_type >= 0 && element_type < JS_TYPED_ARRAY_TYPE_COUNT) {
        const JsTypedArraySpec* spec = js_typed_array_spec((JsTypedArrayType)element_type);
        Item shared = mvp_lmd_realm_intrinsic(spec->name, strlen(spec->name));
        if (get_type_id(shared) == LMD_TYPE_FUNC) return js_get_name_id(shared, JS_NAME_PROTOTYPE);
    }
    if (element_type < 0 || element_type >= JS_TYPED_ARRAY_TYPE_COUNT) return js_get_typed_array_base_proto();
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (js_typed_array_per_type_proto_at(element_type).item != 0) {
        return js_typed_array_per_type_proto_at(element_type);
    }

    // Determine constructor name and BYTES_PER_ELEMENT
    const char* ctor_name = NULL;
    int ctor_name_len = 0;
    int bytes_per = 0;
    switch (element_type) {
        case JS_TYPED_INT8: ctor_name = "Int8Array";                   ctor_name_len = 9;  bytes_per = 1; break;
        case JS_TYPED_UINT8: ctor_name = "Uint8Array";                 ctor_name_len = 10; bytes_per = 1; break;
        case JS_TYPED_INT16: ctor_name = "Int16Array";                 ctor_name_len = 10; bytes_per = 2; break;
        case JS_TYPED_UINT16: ctor_name = "Uint16Array";               ctor_name_len = 11; bytes_per = 2; break;
        case JS_TYPED_INT32: ctor_name = "Int32Array";                 ctor_name_len = 10; bytes_per = 4; break;
        case JS_TYPED_UINT32: ctor_name = "Uint32Array";               ctor_name_len = 11; bytes_per = 4; break;
        case JS_TYPED_FLOAT32: ctor_name = "Float32Array";             ctor_name_len = 12; bytes_per = 4; break;
        case JS_TYPED_FLOAT64: ctor_name = "Float64Array";             ctor_name_len = 12; bytes_per = 8; break;
        case JS_TYPED_UINT8_CLAMPED: ctor_name = "Uint8ClampedArray";  ctor_name_len = 17; bytes_per = 1; break;
        case JS_TYPED_BIGINT64: ctor_name = "BigInt64Array";           ctor_name_len = 13; bytes_per = 8; break;
        case JS_TYPED_BIGUINT64: ctor_name = "BigUint64Array";         ctor_name_len = 14; bytes_per = 8; break;
        case JS_TYPED_FLOAT16: ctor_name = "Float16Array";             ctor_name_len = 12; bytes_per = 2; break;
        default: return js_get_typed_array_base_proto();
    }

    Item base_proto = js_get_typed_array_base_proto();
    if (item_is_error(base_proto)) return base_proto;
    Item per_type = js_new_object();
    js_typed_array_per_type_proto_at(element_type) = per_type;

    // Set __proto__ to %TypedArray%.prototype
    js_set_name_key(per_type, "__proto__", 9, base_proto);

    // Get the concrete constructor (e.g., Int8Array) and set it as .constructor
    Item ctor_name_item = js_name_item(ctor_name, ctor_name_len);
    Item ctor = js_get_constructor(ctor_name_item);
    Item ctor_key = js_name_item("constructor", 11);
    js_set_key_default(per_type, ctor_key, ctor);
    js_mark_non_enumerable(per_type, ctor_key);

    // Set BYTES_PER_ELEMENT on the per-type prototype
    Item bpe_key = js_name_item("BYTES_PER_ELEMENT", 17);
    Item bpe_val = (Item){.item = i2it(bytes_per)};
    js_set_key_default(per_type, bpe_key, bpe_val);
    js_mark_non_enumerable(per_type, bpe_key);
    js_mark_non_writable(per_type, bpe_key);
    js_mark_non_configurable(per_type, bpe_key);

    // Also set BYTES_PER_ELEMENT on the constructor itself (static property)
    js_func_init_property(ctor, bpe_key, bpe_val);
    js_mark_non_enumerable(ctor, bpe_key);
    js_mark_non_writable(ctor, bpe_key);
    js_mark_non_configurable(ctor, bpe_key);

    // Publishing only the hidden construct payload left the public prototype
    // slot null after a hot snapshot restore. Initialize both views in the
    // shared native-constructor transaction (D6.4.3, D7.2.2).
    Item initialized_proto =
        js_initialize_native_constructor_prototype(ctor, per_type);
    if (item_is_error(initialized_proto)) return initialized_proto;

    return per_type;
}

// Forward declarations for functions in js_runtime.cpp used by constructor population
extern "C" void js_populate_constructor_statics(Item ctor_item, const char* ctor_name, int ctor_len);

// Populate Number constructor with own properties (constants + static methods)
// so they appear via hasOwnProperty, Object.getOwnPropertyDescriptor, etc.
static void js_populate_number_ctor(Item fn_item) {
    // Constants: non-enumerable, non-writable, non-configurable
    struct { const char* name; int len; double value; } constants[] = {
        {"NEGATIVE_INFINITY", 17, -1.0/0.0},
        {"POSITIVE_INFINITY", 17, 1.0/0.0},
        {"NaN", 3, 0.0/0.0},
        {"MAX_VALUE", 9, 1.7976931348623157e+308},
        {"MIN_VALUE", 9, 5e-324},
        {"MAX_SAFE_INTEGER", 16, 9007199254740991.0},
        {"MIN_SAFE_INTEGER", 16, -9007199254740991.0},
        {"EPSILON", 7, 2.220446049250313e-16},
    };
    for (int i = 0; i < 8; i++) {
        Item key = js_name_item(constants[i].name, constants[i].len);
        js_func_init_property(fn_item, key, push_d(constants[i].value));
        js_mark_non_enumerable(fn_item, key);
        js_mark_non_writable(fn_item, key);
        js_mark_non_configurable(fn_item, key);
    }
    // Static methods: non-enumerable (writable, configurable by default)
    // Fetch via js_get_key_default which triggers js_lookup_constructor_static
    const char* methods[] = {"isFinite", "isNaN", "isInteger", "isSafeInteger", "parseInt", "parseFloat"};
    int method_lens[] = {8, 5, 9, 13, 8, 10};
    for (int i = 0; i < 6; i++) {
        Item key = js_name_item(methods[i], method_lens[i]);
        Item method;
        // ES spec: Number.parseInt === parseInt, Number.parseFloat === parseFloat
        // Use the same global builtin function objects for identity equality
        if (i >= 4) { // parseInt (i=4) and parseFloat (i=5)
            method = js_get_global_builtin_fn_by_id((Item){.item = i2it(
                i == 4 ? JS_BUILTIN_GLOBAL_FN_PARSE_INT : JS_BUILTIN_GLOBAL_FN_PARSE_FLOAT)});
        } else {
            method = js_get_key_default(fn_item, key);
        }
        if (method.item != ItemNull.item && method.item != make_js_undefined().item) {
            js_func_init_property(fn_item, key, method);
            js_mark_non_enumerable(fn_item, key);
        }
    }
}

// Populate Symbol constructor with well-known symbol properties (deferred — called from js_create_constructor)
static void js_populate_symbol_ctor(Item fn_item);

static int js_typed_array_element_type_for_constructor_id(int ctor_id) {
    switch (ctor_id) {
    case JS_CTOR_INT8ARRAY: return JS_TYPED_INT8;
    case JS_CTOR_UINT8ARRAY: return JS_TYPED_UINT8;
    case JS_CTOR_UINT8CLAMPEDARRAY: return JS_TYPED_UINT8_CLAMPED;
    case JS_CTOR_INT16ARRAY: return JS_TYPED_INT16;
    case JS_CTOR_UINT16ARRAY: return JS_TYPED_UINT16;
    case JS_CTOR_INT32ARRAY: return JS_TYPED_INT32;
    case JS_CTOR_UINT32ARRAY: return JS_TYPED_UINT32;
    case JS_CTOR_FLOAT16ARRAY: return JS_TYPED_FLOAT16;
    case JS_CTOR_FLOAT32ARRAY: return JS_TYPED_FLOAT32;
    case JS_CTOR_FLOAT64ARRAY: return JS_TYPED_FLOAT64;
    case JS_CTOR_BIGINT64ARRAY: return JS_TYPED_BIGINT64;
    case JS_CTOR_BIGUINT64ARRAY: return JS_TYPED_BIGUINT64;
    default: return -1;
    }
}

static Item js_create_constructor(const JsBuiltinGlobalSpec* spec) {
    if (!spec || spec->kind != JS_BUILTIN_GLOBAL_CONSTRUCTOR ||
            spec->runtime_id <= 0) return ItemError;
    // Intrinsic constructors are allocated from the realm's own pool, so there
    // is nothing to build without a realm. Saying so is the difference between
    // an absent intrinsic and a null dereference: the DOM core is realm-neutral
    // (ES33) and is reached by Lambda-only documents that have no js_input, and
    // every route into here from such a script -- an element property with no
    // handler, getBoundingClientRect, a keyed result object -- used to fault on
    // js_input->pool a few lines below (ESO81).
    if (!js_input || !js_input->pool) return ItemNull;
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    int ctor_id = spec->runtime_id;
    const char* name = spec->name;
    int param_count = spec->param_count;
    if (!js_ctor_cache_init) {
        for (int i = 0; i < JS_CTOR_MAX; i++) js_constructor_cache_at(i) = ItemNull;
        js_ctor_cache_init = true;
    }
    // A cleared root-range slot is zero, not ItemNull, so an emptiness test that
    // only knows ItemNull reads a wiped slot as a cached null and hands it out
    // forever. Zero means empty here, as it does for the generator caches in
    // the same record.
    if (!js_intrinsic_cache_slot_empty(js_constructor_cache_at(ctor_id))) {
        return js_constructor_cache_at(ctor_id);
    }
    js_intrinsic_state_ensure_epoch();
    js_intrinsic_state.initialization_depth++;
    // Allocate directly because intrinsic constructor identity is binding-owned;
    // the shared placeholder body is not a valid cache identity.
    JsFunction* fn = (JsFunction*)pool_calloc(js_input->pool, sizeof(JsFunction));
    js_function_init_abi(fn);
    JsCallableCode* code = js_fn_code_ensure(fn);
    if (!code) return ItemError;
    const JsIntrinsicTargetSpec* target =
        js_intrinsic_target_find(spec->target_id);
    if (!target || !target->call_body) return ItemError;
    // The binding chooses its immutable call/construct capabilities once;
    // runtime_id remains cache/prototype linkage only (D7.2.2).
    js_fn_native_ensure(fn)->call = target->call_body;
    js_fn_native_ensure(fn)->construct = target->construct_body;
    js_fn_native_ensure(fn)->policy = JS_NATIVE_CALL_BODY;
    code->catalog_id = target->catalog_id;
    code->param_count = param_count;
    int typed_array_element_type =
        js_typed_array_element_type_for_constructor_id(ctor_id);
    code->intrinsic_class = (uint8_t)(typed_array_element_type >= 0
        ? JS_CLASS_TYPED_ARRAY
        : (name ? js_class_from_name(name, (int)strlen(name)) : JS_CLASS_NONE));
    if (typed_array_element_type >= 0) {
        // The target owns its concrete element policy; changing `.name` can
        // never redirect TypedArray allocation or species behavior (D7.2.2).
        code->typed_array_element_type_plus_one =
            (uint8_t)(typed_array_element_type + 1);
    }
    code->formal_length = -1; // -1 = use param_count for .length
    fn->env = NULL;
    fn->env_size = 0;
    fn->prototype = ItemNull;
    // NOTE: bound_this left as 0 (from pool_calloc). Do NOT set to ItemNull
    // because ItemNull.item is non-zero and bound check uses truthy test.
    fn->name = heap_create_name(name, strlen(name));
    // Constructor-cache publication is the point where call and construct
    // capabilities become immutable executable metadata under D7.2.2.
    js_function_finalize_capabilities(fn);
    Item fn_item = (Item){.function = (Function*)fn};
    js_constructor_cache_at(ctor_id) = fn_item;
    // Populate constructor-specific own properties
    if (ctor_id == JS_CTOR_NUMBER) js_populate_number_ctor(fn_item);
    if (ctor_id == JS_CTOR_SYMBOL) js_populate_symbol_ctor(fn_item);
    if (ctor_id == JS_CTOR_EVENT || ctor_id == JS_CTOR_CUSTOM_EVENT) {
        RootFrame roots(1);
        // Static phase constants on Event / CustomEvent constructor + prototype.
        struct { const char* n; int v; } ph[] = {
            {"NONE", 0}, {"CAPTURING_PHASE", 1}, {"AT_TARGET", 2}, {"BUBBLING_PHASE", 3}
        };
        Rooted<Item> proto_root(roots, js_new_object());
        for (int i = 0; i < 4; i++) {
            Item k = js_name_item(ph[i].n, strlen(ph[i].n));
            Item v = (Item){.item = i2it(ph[i].v)};
            js_func_init_property(fn_item, k, v);
            js_set_key_default(proto_root.get(), k, v);
        }
        // .constructor on prototype points back to the function.
        js_set_name_key(proto_root.get(), "constructor", 11, fn_item);
        JsFunction* event_ctor = (JsFunction*)fn_item.function;
        event_ctor->prototype = proto_root.get();
        // Constructors are pool-owned and invisible to precise GC; their
        // lazily built Event prototype therefore needs an explicit root slot.
        js_function_root_item_if_needed(event_ctor, &event_ctor->prototype);
    }
    // Populate static methods as own properties for all constructors
    if (ctor_id == JS_CTOR_EVENT_TARGET || ctor_id == JS_CTOR_MESSAGE_EVENT ||
            ctor_id == JS_CTOR_STORAGE_EVENT ||
            ctor_id == JS_CTOR_SUBMIT_EVENT || ctor_id == JS_CTOR_FORM_DATA_EVENT ||
            ctor_id == JS_CTOR_TOGGLE_EVENT || ctor_id == JS_CTOR_PROGRESS_EVENT ||
            ctor_id == JS_CTOR_COMMAND_EVENT ||
            ctor_id == JS_CTOR_SECURITY_POLICY_VIOLATION_EVENT ||
            ctor_id == JS_CTOR_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT) {
        RootFrame roots(1);
        Rooted<Item> prototype(roots, js_new_object());
        js_initialize_native_constructor_prototype(fn_item, prototype.get());
        js_set_key_cstr(prototype.get(), "constructor", fn_item);
        js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
        if (ctor_id != JS_CTOR_EVENT_TARGET) {
            // Publish Web IDL inheritance before script can see the constructor.
            // A first instance must not overwrite an author's prototype edits.
            js_set_prototype(fn_item, js_get_constructor(js_name_item("Event")));
            js_set_prototype(prototype.get(), js_get_intrinsic_prototype_for_class(JS_CLASS_EVENT));
            Item* slot = js_intrinsic_prototype_slot(code->intrinsic_class);
            if (slot) *slot = prototype.get();
        }
        if (ctor_id == JS_CTOR_EVENT_TARGET) js_event_target_install_methods(prototype.get());
        else if (ctor_id == JS_CTOR_MESSAGE_EVENT) js_message_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_STORAGE_EVENT) js_storage_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_SUBMIT_EVENT || ctor_id == JS_CTOR_FORM_DATA_EVENT)
            js_form_event_install_prototype(prototype.get(), ctor_id == JS_CTOR_FORM_DATA_EVENT);
        else if (ctor_id == JS_CTOR_TOGGLE_EVENT) js_toggle_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_PROGRESS_EVENT) js_progress_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_COMMAND_EVENT) js_command_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_SECURITY_POLICY_VIOLATION_EVENT)
            js_security_policy_violation_event_install_prototype(prototype.get());
        else js_content_visibility_event_install_prototype(prototype.get());
    }
    js_populate_constructor_statics(fn_item, name, strlen(name));
    if (ctor_id == JS_CTOR_REGEXP) {
        Item initialized = js_regexp_install_legacy_properties(fn_item);
        if (item_is_error(initialized)) {
            js_intrinsic_state.initialization_depth--;
            return initialized;
        }
    }
    // TypedArray constructors: set up per-type prototype with constructor + BYTES_PER_ELEMENT
    if (typed_array_element_type >= 0) {
        // js_get_typed_array_per_type_proto sets fn->prototype and adds BYTES_PER_ELEMENT
        js_get_typed_array_per_type_proto(typed_array_element_type);
    }
    // Error.captureStackTrace — V8-specific no-op stub (sets .stack on target)
    if (ctor_id == JS_CTOR_ERROR) {
        Item cst_fn = js_new_native_function(js_error_captureStackTrace);
        Item cst_key = js_name_item("captureStackTrace", 17);
        js_func_init_property(fn_item, cst_key, cst_fn);
        // stack capture is eager in LambdaJS, so the V8 default limit must be
        // materialized on Error before diagnostic-heavy tests recurse deeply.
        js_func_init_property(fn_item,
            js_name_item("stackTraceLimit", 15),
            (Item){.item = i2it(10)});
    }
    js_intrinsic_state.initialization_depth--;
    return fn_item;
}

extern "C" Item js_get_constructor(Item name_item) {
    if (get_type_id(name_item) != LMD_TYPE_STRING) return make_js_undefined();
    String* name = it2s(name_item);
    if (!name) return make_js_undefined();

    const JsBuiltinGlobalSpec* spec = js_builtin_global_find(name->chars, (int)name->len);
    if (spec && spec->kind == JS_BUILTIN_GLOBAL_CONSTRUCTOR && spec->runtime_id > 0) {
        Item shared = mvp_lmd_realm_intrinsic(name->chars, name->len);
        if (get_type_id(shared) == LMD_TYPE_FUNC) return shared;
        return js_create_constructor(spec);
    }
    return make_js_undefined();
}

static bool js_intrinsic_proto_ctor_name_for_class(JsClass cls, const char** out_name, int* out_len) {
    const char* name = js_class_to_name(cls);
    if (!name) return false;
    *out_name = name;
    *out_len = (int)strlen(name);
    return true;
}

Item js_get_constructor_intrinsic_prototype(Item ctor) {
    if (get_type_id(ctor) != LMD_TYPE_FUNC) return ItemNull;
    // the intrinsic owner may expose an MVP callable with no JsFunction tail.
    JsFunction* fn = function_has_abi(ctor.function, FN_ENTRY_ABI_JS_FUNCTION)
        ? (JsFunction*)ctor.function : NULL;
    if (fn && (get_type_id(fn->prototype) == LMD_TYPE_MAP ||
            get_type_id(fn->prototype) == LMD_TYPE_FUNC)) return fn->prototype;
    Item proto = js_get_name_id(ctor, JS_NAME_PROTOTYPE);
    if (js_is_object_value(proto)) return proto;
    if (fn && (get_type_id(fn->prototype) == LMD_TYPE_MAP ||
            get_type_id(fn->prototype) == LMD_TYPE_FUNC)) return fn->prototype;
    return ItemNull;
}

static JsClass js_intrinsic_prototype_parent_class(JsClass cls) {
    switch (cls) {
        case JS_CLASS_CUSTOM_EVENT:
        case JS_CLASS_UI_EVENT:
        case JS_CLASS_TRANSITION_EVENT:
        case JS_CLASS_ANIMATION_EVENT:
        case JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT:
        case JS_CLASS_WEBGL_CONTEXT_EVENT:
        case JS_CLASS_MESSAGE_EVENT:
        case JS_CLASS_STORAGE_EVENT:
        case JS_CLASS_SUBMIT_EVENT:
        case JS_CLASS_FORM_DATA_EVENT:
        case JS_CLASS_TOGGLE_EVENT:
        case JS_CLASS_PROGRESS_EVENT:
        case JS_CLASS_COMMAND_EVENT:
        case JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT:
            return JS_CLASS_EVENT;
        case JS_CLASS_FOCUS_EVENT:
        case JS_CLASS_MOUSE_EVENT:
        case JS_CLASS_KEYBOARD_EVENT:
        case JS_CLASS_COMPOSITION_EVENT:
        case JS_CLASS_INPUT_EVENT:
        case JS_CLASS_TOUCH_EVENT:
            return JS_CLASS_UI_EVENT;
        case JS_CLASS_WHEEL_EVENT:
        case JS_CLASS_POINTER_EVENT:
            return JS_CLASS_MOUSE_EVENT;
        default:
            return JS_CLASS_NONE;
    }
}

Item js_set_intrinsic_prototype_for_class(int class_id, Item prototype) {
    if (class_id <= (int)JS_CLASS_NONE || class_id >= (int)JS_CLASS__COUNT ||
            !js_is_object_value(prototype)) return ItemError;
    RootFrame roots(1);
    Rooted<Item> value(roots, prototype);
    js_intrinsic_state_ensure_epoch();
    Item* slot = js_intrinsic_prototype_slot(class_id);
    if (!slot) return ItemError;
    // dynamically installed interfaces are absent from the static constructor catalog.
    *slot = value.get();
    return value.get();
}

extern "C" Item js_get_intrinsic_prototype_for_class(int class_id) {
    if (class_id <= (int)JS_CLASS_NONE || class_id >= (int)JS_CLASS__COUNT) return ItemNull;
    js_intrinsic_state_ensure_epoch();
    JsClass cls = (JsClass)class_id;
    if (cls == JS_CLASS_TYPED_ARRAY) return js_get_typed_array_base_proto();
    if (cls == JS_CLASS_PERFORMANCE_ENTRY) return js_performance_resources()->entry_prototype;
    if (cls == JS_CLASS_PERFORMANCE_RESOURCE_TIMING)
        return js_get_constructor_intrinsic_prototype(*js_realm_slot(&js_runtime_state.realm_slots,
            JS_REALM_SLOT_PERFORMANCE_RESOURCE_TIMING_CONSTRUCTOR));
    if (cls == JS_CLASS_PERFORMANCE_MARK || cls == JS_CLASS_PERFORMANCE_MEASURE) {
        JsPerformanceState* state = js_performance_resources();
        return js_get_constructor_intrinsic_prototype(cls == JS_CLASS_PERFORMANCE_MARK ? state->mark_constructor : state->measure_constructor);
    }
    static const struct { JsClass brand; const char* name; } intl_types[] = {
        {JS_CLASS_INTL_LOCALE, "Locale"}, {JS_CLASS_INTL_NUMBER_FORMAT, "NumberFormat"},
        {JS_CLASS_INTL_PLURAL_RULES, "PluralRules"},
        {JS_CLASS_INTL_LIST_FORMAT, "ListFormat"},
    };
    for (const auto& type : intl_types) if (cls == type.brand)
        return js_get_constructor_intrinsic_prototype(js_get_key_cstr(js_get_intl_object_value(), type.name));
    const char* name = NULL;
    int len = 0;
    if (!js_intrinsic_proto_ctor_name_for_class(cls, &name, &len)) return ItemNull;
    Item shared = mvp_lmd_realm_intrinsic(name, len);
    if (get_type_id(shared) == LMD_TYPE_FUNC)
        return js_get_constructor_intrinsic_prototype(shared);
    Item* cached_slot = js_intrinsic_prototype_slot(class_id);
    if (!cached_slot) return ItemNull;
    if (!js_intrinsic_cache_slot_empty(*cached_slot)) return *cached_slot;
    if (js_intrinsic_state.prototype_resolving[class_id]) return ItemNull;
    js_intrinsic_state.prototype_resolving[class_id] = true;
    Item ctor = js_get_constructor(js_name_item(name, len));
    if (!js_intrinsic_cache_slot_empty(*cached_slot)) {
        js_intrinsic_state.prototype_resolving[class_id] = false;
        return *cached_slot;
    }
    Item proto = js_get_constructor_intrinsic_prototype(ctor);
    JsClass parent_class = js_intrinsic_prototype_parent_class(cls);
    if (get_type_id(proto) == LMD_TYPE_MAP && parent_class != JS_CLASS_NONE) {
        RootFrame roots(2);
        Rooted<Item> proto_root(roots, proto);
        Rooted<Item> parent_root(roots,
            js_get_intrinsic_prototype_for_class((int)parent_class));
        // Intrinsic subclass prototypes need their actual parent identity;
        // class bytes cannot substitute for OrdinaryHasInstance (D7.2.2).
        if (get_type_id(parent_root.get()) == LMD_TYPE_MAP) {
            js_set_prototype(proto_root.get(), parent_root.get());
        }
        proto = proto_root.get();
    }
    if (js_is_object_value(proto)) {
        *cached_slot = proto;
    }
    js_intrinsic_state.prototype_resolving[class_id] = false;
    return proto;
}

static void js_intrinsic_invalidate_class(int class_id, Item key) {
    if (class_id <= (int)JS_CLASS_NONE || class_id >= (int)JS_CLASS__COUNT) return;
    js_intrinsic_state.mutation_versions[class_id] =
        js_intrinsic_next_mutation_version();
    if (class_id != (int)JS_CLASS_ARRAY) return;

    NameId key_name_id = js_key_is_symbol(key) ? js_symbol_name_id(key)
        : (get_type_id(key) == LMD_TYPE_STRING ? property_key_id(it2s(key)) : NAME_ID_NONE);
    if (key_name_id == js_well_known_symbol_name_id(1)) {
        g_array_sym_iter_ever_set = 1;
    }
}

static bool js_intrinsic_cached_prototype_matches(Item object,
        int class_id) {
    Item* prototype = js_intrinsic_prototype_slot_existing(class_id);
    return prototype && prototype->item != 0 &&
        prototype->item == object.item;
}

static bool js_intrinsic_invalidate_cached_prototype(Item object, Item key) {
    JsClass class_id = js_class_id(object);
    if (class_id <= JS_CLASS_NONE || class_id >= JS_CLASS__COUNT) return false;
    if (!js_intrinsic_cached_prototype_matches(object, class_id)) return false;
    js_intrinsic_invalidate_class((int)class_id, key);
    // The guarded Array hole path includes Object.prototype. Its mutation
    // therefore also invalidates Array's clean-chain fact.
    if (class_id == JS_CLASS_OBJECT) {
        js_intrinsic_invalidate_class((int)JS_CLASS_ARRAY, key);
    }
    return true;
}

static bool js_intrinsic_invalidate_unknown_prototype(Item object, Item key) {
    // Input-built Maps without JS class metadata are not common runtime
    // receivers. Retain the complete identity scan for them rather than
    // treating an absent class tag as proof that no intrinsic can observe it.
    if (get_type_id(object) != LMD_TYPE_MAP ||
            js_class_id(object) != JS_CLASS_NONE) return false;
    for (int class_id = (int)JS_CLASS_NONE + 1;
         class_id < (int)JS_CLASS__COUNT; class_id++) {
        if (!js_intrinsic_cached_prototype_matches(object, class_id)) continue;
        js_intrinsic_invalidate_class(class_id, key);
        return true;
    }
    return false;
}

extern "C" void js_intrinsic_note_property_mutation(Item object, Item key) {
    // Lazy intrinsic construction uses ordinary property writers; treating
    // those bootstrap stores as user tampering permanently disabled pristine paths.
    if (js_intrinsic_state.initialization_depth > 0) return;
    // Ordinary writes only need to compare against the one intrinsic prototype
    // selected by their immutable class metadata. The legacy all-class scan is
    // retained solely for classless Input Maps, whose representation does not
    // carry a safe class proof.
    js_intrinsic_state_ensure_epoch();
    bool invalidated = js_intrinsic_invalidate_cached_prototype(object, key) ||
        js_intrinsic_invalidate_unknown_prototype(object, key);
    if (!invalidated && get_type_id(object) == LMD_TYPE_MAP &&
        js_class_id(object) == JS_CLASS_ARRAY) {
        if (js_map_own_flag(
            object.map, "__is_proto__", 12, false)) {
            js_intrinsic_invalidate_class((int)JS_CLASS_ARRAY, key);
        }
    }

    if (!js_string_equals(key, "prototype")) return;
    if (get_type_id(object) != LMD_TYPE_FUNC) return;
    for (int ctor_id = 0; ctor_id < JS_CTOR_MAX; ctor_id++) {
        if (js_constructor_cache_at(ctor_id).item == 0 ||
            js_constructor_cache_at(ctor_id).item != object.item) {
            continue;
        }
        // Replacing a constructor prototype invalidates cached identity for all
        // classes because several constructors share intrinsic ancestors.
        js_intrinsic_clear_prototype_slots();
        g_array_sym_iter_ever_set = 1;
        for (int class_id = (int)JS_CLASS_NONE + 1;
             class_id < (int)JS_CLASS__COUNT; class_id++) {
            js_intrinsic_invalidate_class(class_id, key);
        }
        break;
    }
}

extern "C" void js_intrinsic_note_prototype_mutation(Item object) {
    js_intrinsic_note_property_mutation(object, ItemNull);
}

// =============================================================================
// v12: Symbol API
// =============================================================================

#include "lib/hashmap.h"

#define js_symbol_registry (js_runtime_state.operations.symbol_registry)
#define js_symbol_name_index (js_runtime_state.operations.symbol_name_index)

// Indexes are access paths to core Symbols, never a second JS-owned record.
static Symbol* js_symbol_index_entry(const void* entry) {
    return entry ? *(Symbol* const*)entry : NULL;
}

static uint64_t js_symbol_name_index_hash(const void* entry,
        uint64_t seed0, uint64_t seed1) {
    Symbol* symbol = js_symbol_index_entry(entry);
    NameId name_id = symbol ? symbol->name_id : NAME_ID_NONE;
    return hashmap_hash_bytes(&name_id, sizeof(name_id), seed0, seed1);
}

static int js_symbol_name_index_compare(const void* first, const void* second,
        void* udata) {
    (void)udata;
    Symbol* first_symbol = js_symbol_index_entry(first);
    Symbol* second_symbol = js_symbol_index_entry(second);
    return first_symbol && second_symbol &&
        first_symbol->name_id == second_symbol->name_id ? 0 : 1;
}

static uint64_t js_symbol_text_index_hash(const void* entry,
        uint64_t seed0, uint64_t seed1) {
    Symbol* symbol = js_symbol_index_entry(entry);
    return symbol ? hashmap_hash_lenstr(symbol->chars, symbol->len, seed0, seed1) : 0;
}

static int js_symbol_text_index_compare(const void* first, const void* second,
        void* udata) {
    (void)udata;
    Symbol* first_symbol = js_symbol_index_entry(first);
    Symbol* second_symbol = js_symbol_index_entry(second);
    if (!first_symbol || !second_symbol) return 1;
    return hashmap_compare_lenstr(first_symbol->chars, first_symbol->len,
        second_symbol->chars, second_symbol->len);
}

static void js_symbol_name_index_init() {
    if (!js_symbol_name_index) {
        js_symbol_name_index = hashmap_new(sizeof(Symbol*), 16, 0, 0,
            js_symbol_name_index_hash, js_symbol_name_index_compare, NULL, NULL);
    }
}

// well-known symbol IDs (pre-allocated)
#define JS_SYMBOL_ID_ITERATOR       1
#define JS_SYMBOL_ID_TO_PRIMITIVE   2
#define JS_SYMBOL_ID_HAS_INSTANCE   3
#define JS_SYMBOL_ID_TO_STRING_TAG  4
#define JS_SYMBOL_ID_ASYNC_ITERATOR 5
#define JS_SYMBOL_ID_SPECIES        6
#define JS_SYMBOL_ID_MATCH          7
#define JS_SYMBOL_ID_REPLACE        8
#define JS_SYMBOL_ID_SEARCH         9
#define JS_SYMBOL_ID_SPLIT          10
#define JS_SYMBOL_ID_UNSCOPABLES    11
#define JS_SYMBOL_ID_IS_CONCAT_SPREADABLE 12
#define JS_SYMBOL_ID_MATCH_ALL     13
#define JS_SYMBOL_ID_ASYNC_DISPOSE 14
#define JS_SYMBOL_ID_DISPOSE       15

static void js_symbol_text_index_init() {
    if (!js_symbol_registry) {
        js_symbol_registry = hashmap_new(sizeof(Symbol*), 16, 0, 0,
            js_symbol_text_index_hash, js_symbol_text_index_compare, NULL, NULL);
    }
}

extern "C" void js_symbol_registry_batch_reset(void) {
    if (!js_active_runtime_state) return;
    // Indexes borrow Symbols and NamePool records from the active realm Input.
    // Drop them before that Input releases either owner.
    if (js_symbol_registry) {
        hashmap_free(js_symbol_registry);
        js_symbol_registry = NULL;
    }
    if (js_symbol_name_index) {
        hashmap_free(js_symbol_name_index);
        js_symbol_name_index = NULL;
    }
}

JS_FORWARD_STATIC_EXPRESSION(Item, js_make_symbol_item, (Symbol* symbol),
    (Item){.item = y2it(symbol)})

static bool js_is_symbol_item(Item item) {
    if (get_type_id(item) != LMD_TYPE_SYMBOL) return false;
    Symbol* symbol = item.get_safe_symbol();
    return symbol && symbol->kind != SYMBOL_LAMBDA_NAME;
}

static Symbol* js_symbol_item_ptr(Item item) {
    return js_is_symbol_item(item) ? item.get_safe_symbol() : NULL;
}

struct JsWellKnownSymbolSpec {
    const char* name;
    int name_len;
    int symbol_id;
};

static const JsWellKnownSymbolSpec js_well_known_symbol_specs[] = {
    {"iterator", 8, JS_SYMBOL_ID_ITERATOR},
    {"toPrimitive", 11, JS_SYMBOL_ID_TO_PRIMITIVE},
    {"hasInstance", 11, JS_SYMBOL_ID_HAS_INSTANCE},
    {"toStringTag", 11, JS_SYMBOL_ID_TO_STRING_TAG},
    {"asyncIterator", 13, JS_SYMBOL_ID_ASYNC_ITERATOR},
    {"species", 7, JS_SYMBOL_ID_SPECIES},
    {"match", 5, JS_SYMBOL_ID_MATCH},
    {"replace", 7, JS_SYMBOL_ID_REPLACE},
    {"search", 6, JS_SYMBOL_ID_SEARCH},
    {"split", 5, JS_SYMBOL_ID_SPLIT},
    {"unscopables", 11, JS_SYMBOL_ID_UNSCOPABLES},
    {"isConcatSpreadable", 18, JS_SYMBOL_ID_IS_CONCAT_SPREADABLE},
    {"matchAll", 8, JS_SYMBOL_ID_MATCH_ALL},
    {"asyncDispose", 12, JS_SYMBOL_ID_ASYNC_DISPOSE},
    {"dispose", 7, JS_SYMBOL_ID_DISPOSE},
};

static const JsWellKnownSymbolSpec* js_well_known_symbol_spec(uint64_t id) {
    if (id < JS_SYMBOL_ID_ITERATOR || id > JS_SYMBOL_ID_DISPOSE) return NULL;
    return &js_well_known_symbol_specs[id - JS_SYMBOL_ID_ITERATOR];
}

static Symbol* js_symbol_alloc(SymbolKind kind, NameId name_id,
        const char* chars, uint32_t len) {
    if (!js_input || !js_input->pool || (len > 0 && !chars)) return NULL;
    Symbol* symbol = (Symbol*)pool_calloc(js_input->pool, sizeof(Symbol) + len + 1);
    if (!symbol) return NULL;
    symbol->len = len;
    symbol->kind = kind;
    symbol->name_id = name_id;
    if (len > 0) memcpy(symbol->chars, chars, len);
    symbol->chars[len] = '\0';
    return symbol;
}

static NameId js_symbol_create_name_id(const char* chars, uint32_t len) {
    NameRef name = context && context->name_pool
        ? name_pool_create_unique_symbol(context->name_pool, {chars, len}) : NULL;
    return name_ref_id(name);
}

static Symbol* js_symbol_lookup_name_id(NameId name_id) {
    if (name_id == NAME_ID_NONE || !js_symbol_name_index) return NULL;
    Symbol lookup = {};
    lookup.name_id = name_id;
    Symbol* lookup_ptr = &lookup;
    const Symbol* const* found = (const Symbol* const*)hashmap_get(
        js_symbol_name_index, &lookup_ptr);
    return found ? (Symbol*)*found : NULL;
}

static bool js_symbol_index(Symbol* symbol) {
    if (!symbol || symbol->name_id == NAME_ID_NONE) return false;
    js_symbol_name_index_init();
    if (!js_symbol_name_index) return false;
    const Symbol* const* existing = (const Symbol* const*)hashmap_get(
        js_symbol_name_index, &symbol);
    if (existing) return *existing == symbol;
    // hashmap_set returns NULL when it inserts a new entry; only its OOM flag
    // distinguishes that successful insertion from allocation failure.
    (void)hashmap_set(js_symbol_name_index, &symbol);
    return !hashmap_oom(js_symbol_name_index);
}

static bool js_symbol_registry_index(Symbol* symbol) {
    if (!symbol || !js_symbol_registry) return false;
    const Symbol* const* existing = (const Symbol* const*)hashmap_get(
        js_symbol_registry, &symbol);
    if (existing) return *existing == symbol;
    (void)hashmap_set(js_symbol_registry, &symbol);
    return !hashmap_oom(js_symbol_registry);
}

static Symbol* js_well_known_symbol(uint64_t id) {
    const JsWellKnownSymbolSpec* spec = js_well_known_symbol_spec(id);
    NameId name_id = spec ? js_well_known_symbol_name_id((int64_t)id) : NAME_ID_NONE;
    if (!spec || name_id == NAME_ID_NONE) return NULL;
    Symbol* symbol = js_symbol_lookup_name_id(name_id);
    if (symbol) return symbol;

    char chars[64];
    int len = snprintf(chars, sizeof(chars), "Symbol.%s", spec->name);
    if (len < 0 || len >= (int)sizeof(chars)) return NULL;
    symbol = js_symbol_alloc(SYMBOL_JS_WELL_KNOWN, name_id, chars, (uint32_t)len);
    return js_symbol_index(symbol) ? symbol : NULL;
}

extern "C" Item js_well_known_symbol_key(int64_t symbol_id) {
    if (!js_active_runtime_state) return ItemNull;
    Symbol* symbol = js_well_known_symbol((uint64_t)symbol_id);
    return symbol ? js_make_symbol_item(symbol) : ItemNull;
}

extern "C" NameId js_symbol_name_id(Item sym) {
    Symbol* symbol = js_symbol_item_ptr(sym);
    return symbol ? symbol->name_id : NAME_ID_NONE;
}

bool js_symbol_from_name_id(NameId name_id, Item* out_symbol) {
    if (!js_active_runtime_state || name_id == NAME_ID_NONE || !out_symbol) return false;
    Symbol* symbol = js_symbol_lookup_name_id(name_id);
    if (!symbol) {
        for (uint64_t id = JS_SYMBOL_ID_ITERATOR; id <= JS_SYMBOL_ID_DISPOSE; id++) {
            if (js_well_known_symbol_name_id((int64_t)id) != name_id) continue;
            symbol = js_well_known_symbol(id);
            break;
        }
    }
    if (!symbol) return false;
    *out_symbol = js_make_symbol_item(symbol);
    return true;
}

// Populate Symbol constructor with well-known symbol properties
// so they appear via hasOwnProperty, Object.getOwnPropertyDescriptor, etc.
// Per ES §19.4.2: each is {writable: false, enumerable: false, configurable: false}
static void js_populate_symbol_ctor(Item fn_item) {
    for (size_t i = 0; i < sizeof(js_well_known_symbol_specs) /
            sizeof(js_well_known_symbol_specs[0]); i++) {
        const JsWellKnownSymbolSpec* spec = &js_well_known_symbol_specs[i];
        Item key = js_name_item(spec->name, spec->name_len);
        Item value = js_make_symbol_item(js_well_known_symbol(spec->symbol_id));
        js_func_init_property(fn_item, key, value);
        js_mark_non_enumerable(fn_item, key);
        js_mark_non_writable(fn_item, key);
        js_mark_non_configurable(fn_item, key);
    }
}

extern "C" Item js_symbol_create(Item description) {
    return js_symbol_create_with_ops(description, NULL);
}

static const JsSymbolOps js_symbol_default_ops = {js_to_string, js_throw_type_error};

Item js_symbol_create_with_ops(Item description, const JsSymbolOps* supplied_ops) {
    const JsSymbolOps* ops = supplied_ops ? supplied_ops : &js_symbol_default_ops;
    JS_ROOTS(roots, description_root, description, string_root, ItemNull);
    if (description_root.get().item != ITEM_JS_UNDEFINED) {
        string_root.set(ops->string(description_root.get()));
        // Symbol creation performs ToString before allocating its identity;
        // returning a fresh symbol after an abrupt coercion would swallow the
        // user-thrown value and leave a registry entry behind.
        if (item_is_error(string_root.get())) return string_root.get();
    }
    bool has_description = description_root.get().item != ITEM_JS_UNDEFINED;
    String* description_text = has_description ? it2s(string_root.get()) : NULL;
    const char* chars = description_text ? description_text->chars : "";
    uint32_t len = description_text ? description_text->len : 0;
    NameId name_id = js_symbol_create_name_id(chars, len);
    if (name_id == NAME_ID_NONE) {
        return ops->error("failed to allocate symbol property key");
    }
    SymbolKind kind = has_description ? SYMBOL_JS_UNIQUE :
        SYMBOL_JS_UNIQUE_UNDESCRIBED;
    Symbol* symbol = js_symbol_alloc(kind, name_id, chars, len);
    if (!js_symbol_index(symbol)) {
        return ops->error("failed to allocate symbol value");
    }
    return js_make_symbol_item(symbol);
}

extern "C" Item js_symbol_for(Item key) {
    return js_symbol_for_with_ops(key, NULL);
}

Item js_symbol_for_with_ops(Item key, const JsSymbolOps* supplied_ops) {
    const JsSymbolOps* ops = supplied_ops ? supplied_ops : &js_symbol_default_ops;
    JS_ROOTS(roots, key_root, key, string_root, ops->string(key_root.get()));
    if (item_is_error(string_root.get())) return string_root.get();
    if (!js_active_runtime_state) return ops->error("Symbol registry has no active realm");
    js_symbol_text_index_init();
    if (!js_symbol_registry) return ops->error("failed to allocate symbol registry");
    String* s = it2s(string_root.get());
    if (!s) return ops->error("Symbol registry key is not a string");

    size_t iter = 0;
    void* raw = NULL;
    while (hashmap_iter(js_symbol_registry, &iter, &raw)) {
        Symbol* symbol = *(Symbol**)raw;
        if (symbol && hashmap_compare_lenstr(symbol->chars, symbol->len,
                s->chars, s->len) == 0) {
            return js_make_symbol_item(symbol);
        }
    }

    // Registered keys preserve every byte; truncation would merge distinct
    // Symbol.for keys and violate their process-wide identity contract.
    NameId name_id = js_symbol_create_name_id(s->chars, s->len);
    if (name_id == NAME_ID_NONE) {
        return ops->error("failed to allocate registry symbol property key");
    }
    Symbol* symbol = js_symbol_alloc(SYMBOL_JS_REGISTERED, name_id,
        s->chars, s->len);
    if (!js_symbol_index(symbol) || !js_symbol_registry_index(symbol)) {
        return ops->error("failed to allocate registry symbol value");
    }
    return js_make_symbol_item(symbol);
}

extern "C" Item js_symbol_key_for(Item sym) {
    return js_symbol_key_for_with_ops(sym, NULL);
}

Item js_symbol_key_for_with_ops(Item sym, const JsSymbolOps* supplied_ops) {
    const JsSymbolOps* ops = supplied_ops ? supplied_ops : &js_symbol_default_ops;
    if (!js_is_symbol_item(sym))
        return ops->error("Symbol.keyFor requires a Symbol argument");
    if (!js_active_runtime_state) return ops->error("Symbol registry has no active realm");
    js_symbol_text_index_init();
    if (!js_symbol_registry) return ops->error("failed to allocate symbol registry");
    Symbol* symbol = js_symbol_item_ptr(sym);
    // linear scan — the registry is small and entries directly own no record.
    size_t iter = 0;
    void* entry;
    while (hashmap_iter(js_symbol_registry, &iter, &entry)) {
        Symbol* registered = *(Symbol**)entry;
        if (registered == symbol) {
            return js_name_item(registered->chars, registered->len);
        }
    }
    return make_js_undefined();  // not in global registry → undefined per spec
}

static Item js_symbol_render(const Symbol* symbol) {
    if (!symbol || symbol->kind == SYMBOL_JS_UNIQUE_UNDESCRIBED) {
        return js_name_item("Symbol()", 8);
    }
    StrBuf* buffer = strbuf_new_cap((size_t)symbol->len + 8);
    if (!buffer) return ItemError;
    strbuf_append_str(buffer, "Symbol(");
    strbuf_append_str_n(buffer, symbol->chars, symbol->len);
    strbuf_append_char(buffer, ')');
    return js_strbuf_take_item(buffer);
}

extern "C" Item js_symbol_to_string(Item sym) {
    if (!js_is_symbol_item(sym)) {
        return js_name_item("Symbol()", 8);
    }
    return js_symbol_render(js_symbol_item_ptr(sym));
}

// Return the description of a symbol, or undefined if none
extern "C" Item js_symbol_get_description(Item sym) {
    if (!js_is_symbol_item(sym)) return make_js_undefined();
    Symbol* symbol = js_symbol_item_ptr(sym);
    if (!symbol || symbol->kind == SYMBOL_JS_UNIQUE_UNDESCRIBED) {
        return make_js_undefined();
    }
    return js_name_item(symbol->chars, symbol->len);
}

// Return a well-known symbol by its property name on the Symbol constructor.
// e.g. Symbol.iterator → fixed ID=1, Symbol.toPrimitive → fixed ID=2, etc.
// Unlike js_symbol_create(), this always returns the SAME item for a given name.
extern "C" Item js_symbol_builtin_method(int which);

extern "C" Item js_symbol_well_known(Item name) {
    String* s = it2s(name);
    if (s) {
        // Symbol static methods — return builtin functions, not well-known symbols
        if (s->len == 3 && strncmp(s->chars, "for", 3) == 0)
            return js_symbol_builtin_method(0);
        if (s->len == 6 && strncmp(s->chars, "keyFor", 6) == 0)
            return js_symbol_builtin_method(1);
        for (size_t i = 0; i < sizeof(js_well_known_symbol_specs) /
                sizeof(js_well_known_symbol_specs[0]); i++) {
            const JsWellKnownSymbolSpec* spec = &js_well_known_symbol_specs[i];
            if (s->len == (uint32_t)spec->name_len && strncmp(s->chars, spec->name,
                    spec->name_len) == 0) {
                return js_make_symbol_item(js_well_known_symbol(spec->symbol_id));
            }
        }
    }
    // Unknown well-known symbol — create a stable entry via Symbol.for semantics
    return js_symbol_for(name);
}

// =============================================================================
// URL Constructor — wraps lib/url.c
// =============================================================================


// URL globals are installed before node-core; initialize their shared host
// primitives without turning on the optional Node compatibility namespace.
JS_FORWARD_STATIC_RETURN(bool, js_activate_url_primitives, (void),
    jube_activate_node_shared_primitives, ())

extern "C" Item js_global_url_search_params_new(Item init) {
    if (!js_activate_url_primitives()) {
        log_error("js_global_url_search_params_new: shared URL primitive initialization failed");
        return ItemNull;
    }
    return js_url_search_params_new(init);
}

static char* js_url_string_to_cstr(String* s) {
    if (!s) return NULL;
    size_t cap = (size_t)s->len * 3 + 1;
    char* out = (char*)mem_alloc(cap, MEM_CAT_JS_RUNTIME);
    if (!out) return NULL;
    size_t pos = 0;
    for (int i = 0; i < (int)s->len; i++) {
        unsigned char ch = (unsigned char)s->chars[i];
        if (ch == '\0') {
            out[pos++] = '%';
            out[pos++] = '0';
            out[pos++] = '0';
        } else {
            out[pos++] = (char)ch;
        }
    }
    out[pos] = '\0';
    return out;
}

struct JsUrlField {
    const char* name;
    const char* (*get)(const Url*);
    bool readonly;
};
static const JsUrlField js_url_fields[] = {
    {"href", url_get_href, false}, {"origin", url_get_origin, true},
    {"protocol", url_get_protocol, false}, {"username", url_get_username, false},
    {"password", url_get_password, false}, {"host", url_get_host, false},
    {"hostname", url_get_hostname, false}, {"port", url_get_port, false},
    {"pathname", url_get_pathname, false}, {"search", url_get_search, false},
    {"hash", url_get_hash, false}, {"searchParams", nullptr, true}
};
static constexpr int js_url_field_count = sizeof(js_url_fields) / sizeof(js_url_fields[0]);

static Item js_url_record(Item receiver) {
    return js_native_private_array_state(receiver, JS_CLASS_URL,
        js_url_field_count, "Illegal URL receiver");
}

Item js_url_get_component(Item receiver, const char* name) {
    JS_ASSIGN_OR_RETURN(record, js_url_record(receiver));
    for (int index = 0; index < js_url_field_count; index++) {
        if (!strcmp(name, js_url_fields[index].name)) return js_elements_get_int(record, index);
    }
    return make_js_undefined();
}

static Item js_url_field_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    size_t index = js_fn_native((JsFunction*)callee.function)->target.bits;
    JS_ASSIGN_OR_RETURN(record, js_url_record(receiver));
    return js_elements_get_int(record, index);
}

static constexpr size_t JS_URL_PATHNAME_INDEX = 8;
static constexpr size_t JS_URL_SEARCH_INDEX = 9;
static constexpr size_t JS_URL_PARAMS_INDEX = js_url_field_count - 1;
static Item js_url_record_from_native(const Url* url, Item params);

static Item js_url_replace_component(Item receiver, size_t index, Item input, bool refresh_params) {
    RootFrame roots(6);
    Rooted<Item> owner(roots, receiver), text(roots, input);
    Rooted<Item> record(roots, js_url_record(owner.get())), replacement(roots, ItemNull);
    Rooted<Item> params(roots, ItemNull), key(roots, ItemNull);
    JS_RETURN_IF_ERROR(record.get());
    params.set(js_elements_get_int(record.get(), JS_URL_PARAMS_INDEX));
    char* value = js_url_string_to_cstr(it2s(text.get()));
    if (!value) return ItemError;
    Url* parsed = nullptr;
    if (index == 0) parsed = url_parse(value);
    else {
        parsed = url_parse(it2s(js_elements_get_int(record.get(), 0))->chars);
        if (parsed && index == JS_URL_PATHNAME_INDEX) {
            if (url_set_pathname(parsed, value) != URL_OK) {
                url_destroy(parsed); mem_free(value); return ItemError;
            }
        } else if (parsed) {
            const char* query = value[0] == '?' ? value + 1 : value;
            uint8_t keep[256];
            // the URL query set preserves escapes, while form serialization comes from URLSearchParams.
            for (size_t ch = 0; ch < sizeof(keep); ++ch)
                keep[ch] = ch > 0x20 && ch < 0x7f && ch != '"' && ch != '#' && ch != '<' && ch != '>' &&
                    !(ch == '\'' && url_scheme_is_special(parsed->scheme));
            char* encoded = url_encode_with_table(query, strlen(query), keep);
            StrBuf* search = strbuf_new();
            if (!encoded || !search) {
                if (encoded) mem_free(encoded);
                if (search) strbuf_free(search);
                url_destroy(parsed); mem_free(value); return ItemError;
            }
            if (value[0]) strbuf_append_char(search, '?');
            strbuf_append_str(search, encoded);
            mem_free(encoded);
            UrlError status = url_set_search(parsed, search->str);
            strbuf_free(search);
            String* href = status == URL_OK ? url_construct_href(parsed) : nullptr;
            Url* updated = href ? url_parse(href->chars) : nullptr;
            if (href) mem_free(href);
            url_destroy(parsed);
            parsed = updated;
        }
    }
    mem_free(value);
    if (!parsed || !parsed->is_valid) {
        if (parsed) url_destroy(parsed);
        return js_throw_type_error("Invalid URL");
    }
    replacement.set(js_url_record_from_native(parsed, params.get()));
    if (item_is_error(replacement.get())) { url_destroy(parsed); return replacement.get(); }
    key.set({.item = s2it(mvp_lmd_internal_name(LMD_INTERNAL_URL))});
    Item result = js_private_property_set(owner.get(), key.get(), replacement.get(), 0);
    if (!item_is_error(result) && refresh_params) {
        const char* search = url_get_search(parsed);
        result = node_url_search_params_replace_query(params.get(), search ? search : "",
            search ? (int)strlen(search) : 0);
    }
    url_destroy(parsed);
    return item_is_error(result) ? result : make_js_undefined();
}

Item js_url_search_params_update(Item params_item) {
    RootFrame roots(4);
    Rooted<Item> params(roots, params_item), owner(roots, ItemNull), query(roots, ItemNull);
    Rooted<Item> key(roots, {.item = s2it(mvp_lmd_internal_name(LMD_INTERNAL_URL))});
    Item found = ItemNull;
    if (js_ordinary_get_own(params.get(), key.get(), params.get(), &found) != JS_OWN_READY)
        return make_js_undefined();
    owner.set(found);
    if (!js_object_has_class(owner.get(), JS_CLASS_URL)) return make_js_undefined();
    query.set(node_url_search_params_string(params.get()));
    JS_RETURN_IF_ERROR(query.get());
    return js_url_replace_component(owner.get(), JS_URL_SEARCH_INDEX, query.get(), false);
}

static Item js_url_field_set(Item callee, Item receiver, Item* args, int argc, uint64_t*) {
    size_t index = js_fn_native((JsFunction*)callee.function)->target.bits;
    RootFrame roots(3);
    Rooted<Item> owner(roots, receiver), record(roots, js_url_record(receiver));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> value(roots, js_to_string(argc ? args[0] : make_js_undefined()));
    JS_RETURN_IF_ERROR(value.get());
    if (index == 0 || index == JS_URL_SEARCH_INDEX || index == JS_URL_PATHNAME_INDEX)
        return js_url_replace_component(owner.get(), index, value.get(), index != JS_URL_PATHNAME_INDEX);
    JS_RETURN_IF_ERROR(js_elements_set_int(record.get(), index, value.get()));
    return make_js_undefined();
}

static Item js_url_to_string(void) {
    JS_ASSIGN_OR_RETURN(record, js_url_record(js_get_this()));
    return js_elements_get_int(record, 0);
}

static Item js_install_url_constructor(Item global) {
    RootFrame roots(4);
    if (!roots.valid()) return ItemError;
    Rooted<Item> constructor(roots, js_install_native_constructor(global, "URL",
        js_url_construct_with_base));
    Rooted<Item> prototype(roots, js_get_key_cstr(constructor.get(), "prototype"));
    Rooted<Item> getter(roots, ItemNull), setter(roots, ItemNull);
    for (size_t index = 0; index < js_url_field_count; index++) {
        const JsUrlField* field = &js_url_fields[index];
        getter.set(js_new_native_payload_function(js_url_field_get, index, 0));
        setter.set(field->readonly ? ItemNull :
            js_new_native_payload_function(js_url_field_set, index, 1));
        js_install_native_accessor(prototype.get(), js_name_item(field->name),
            getter.get(), setter.get(), 0);
    }
    js_install_native_method(prototype.get(), "toString", js_url_to_string);
    js_install_native_method(prototype.get(), "toJSON", js_url_to_string);
    return constructor.get();
}

static Item js_url_record_from_native(const Url* url, Item existing_params) {
    RootFrame roots(3);
    Rooted<Item> record(roots, js_array_new(0)), params(roots, existing_params), value(roots, ItemNull);
    for (size_t index = 0; index < js_url_field_count; ++index) {
        const JsUrlField* field = &js_url_fields[index];
        const char* text = field->get ? field->get(url) : url_get_search(url);
        value.set(text ? js_name_item(text, strlen(text)) : ItemEmptyString);
        if (!field->get) {
            if (params.get().item == ITEM_NULL) params.set(js_url_search_params_new(value.get()));
            value.set(params.get());
        }
        JS_RETURN_IF_ERROR(value.get());
        JS_RETURN_IF_ERROR(js_array_push(record.get(), value.get()));
    }
    return record.get();
}

static Item js_url_to_object(Url* url) {
    if (!url || !url->is_valid) {
        if (url) url_destroy(url);
        return js_throw_type_error("Invalid URL");
    }
    if (!js_activate_url_primitives()) { url_destroy(url); return ItemError; }
    RootFrame roots(4);
    Rooted<Item> record(roots, js_url_record_from_native(url, ItemNull));
    url_destroy(url);
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> key(roots, {.item = s2it(mvp_lmd_internal_name(LMD_INTERNAL_URL))});
    Rooted<Item> object(roots, js_native_private_array_object(JS_CLASS_URL, key.get(), record.get(), ItemNull));
    JS_RETURN_IF_ERROR(object.get());
    Rooted<Item> params(roots, js_elements_get_int(record.get(), JS_URL_PARAMS_INDEX));
    // the live parameter object retains its URL owner through an unforgeable, traced private edge.
    JS_RETURN_IF_ERROR(js_private_field_define(params.get(), key.get(), object.get()));
    return object.get();
}

extern "C" Item js_url_construct(Item input) {
    RootFrame roots(2);
    Rooted<Item> input_root(roots, input);
    Rooted<Item> input_text_root(roots, js_to_string(input_root.get()));
    if (item_is_error(input_text_root.get())) return input_text_root.get();
    String* s = it2s(input_text_root.get());
    if (!s || s->len == 0) return js_throw_type_error("Invalid URL");

    char* input_str = js_url_string_to_cstr(s);
    if (!input_str) return ItemError;
    Url* url = url_parse(input_str);
    mem_free(input_str);
    return js_url_to_object(url);
}

extern "C" Item js_url_construct_with_base(Item input, Item base) {
    TypeId tid_base = get_type_id(base);
    if (tid_base != LMD_TYPE_STRING) {
        if (tid_base == LMD_TYPE_UNDEFINED) {
            return js_url_construct(input);
        }
    }

    RootFrame roots(4);
    Rooted<Item> input_root(roots, input);
    Rooted<Item> base_root(roots, base);
    Rooted<Item> input_text_root(roots, js_to_string(input_root.get()));
    if (item_is_error(input_text_root.get())) return input_text_root.get();

    Rooted<Item> base_text_root(roots, js_to_string(base_root.get()));
    if (item_is_error(base_text_root.get())) return base_text_root.get();

    String* base_str = it2s(base_text_root.get());
    if (!base_str || base_str->len == 0) {
        return js_throw_type_error("Invalid URL");
    }

    String* s = it2s(input_text_root.get());
    if (!s) return ItemError;

    char* base_cstr = js_url_string_to_cstr(base_str);
    if (!base_cstr) return ItemError;
    Url* base_url = url_parse(base_cstr);
    mem_free(base_cstr);
    if (!base_url || !base_url->is_valid) {
        if (base_url) url_destroy(base_url);
        return js_throw_type_error("Invalid URL");
    }
    char* input_cstr = js_url_string_to_cstr(s);
    if (!input_cstr) {
        url_destroy(base_url);
        return ItemError;
    }
    Url* url = url_parse_with_base(input_cstr, base_url);
    mem_free(input_cstr);
    url_destroy(base_url);
    return js_url_to_object(url);
}

static Item js_web_stream_key(const char* name) {
    return js_name_item(name, (int)strlen(name));
}

static Item js_readable_stream_pipe_writer_call(Item writer, const char* method,
        Item* args, int arg_count) {
    Item function = js_get_key_cstr(writer, method);
    if (!js_is_callable(function)) {
        return js_throw_type_error("stream destination writer is unavailable");
    }
    return js_call_function(function, writer, args, arg_count);
}

enum JsReadableStreamSlot {
    JS_READ_REQUESTS, JS_READ_REQUEST_INDEX, JS_READ_STARTED, JS_READ_PULLING,
    JS_READ_PULL_AGAIN, JS_READ_ERRORED, JS_READ_ERROR, JS_READ_CONTROLLER,
    JS_READ_READER, JS_READ_BYTE_STREAM, JS_READ_CANCEL_ALGORITHM,
    JS_READ_SLOT_COUNT
};

enum JsReadableReaderSlot {
    JS_READER_STREAM, JS_READER_BYOB, JS_READER_OBJECT, JS_READER_CLOSED,
    JS_READER_SLOT_COUNT
};

static Item js_web_stream_callback(Item (*body)(Item, Item), Item owner, int tag) {
    Item* env = js_alloc_env2(owner, (Item){.item = i2it(tag)});
    return env ? js_new_native_closure(body, 1, env, 2) : ItemError;
}

static Item js_readable_stream_state(Item stream) {
    return js_native_private_array_state(stream, JS_CLASS_READABLE_STREAM,
        JS_READ_SLOT_COUNT, "Illegal ReadableStream receiver");
}

static Item js_readable_stream_pull_if_needed(Item stream);
static Item js_readable_stream_drain_reads(Item stream);
static Item js_readable_stream_tee(Item);

static Item js_readable_stream_settle_reader(Item state, bool closed, bool failed, bool empty) {
    RootFrame roots(2);
    Rooted<Item> record(roots, js_elements_get_int(state, JS_READ_READER));
    Rooted<Item> promise(roots, ItemNull);
    if (get_type_id(record.get()) != LMD_TYPE_ARRAY) return make_js_undefined();
    promise.set(js_elements_get_int(record.get(), JS_READER_CLOSED));
    if (failed) {
        js_promise_reject_existing(promise.get(), js_elements_get_int(state, JS_READ_ERROR));
        js_promise_mark_handled(promise.get());
    }
    else if (closed && empty) js_promise_fulfill_existing(promise.get(), make_js_undefined());
    return make_js_undefined();
}

static Item js_readable_stream_enqueue(Item owner, Item chunk) {
    RootFrame roots(5);
    Rooted<Item> stream_root(roots, owner), chunk_root(roots, chunk);
    Rooted<Item> state(roots, js_readable_stream_state(stream_root.get()));
    JS_RETURN_IF_ERROR(state.get());
    // a completed cancellation cannot be reopened by a late source callback.
    if (js_is_truthy(js_get_key_cstr(stream_root.get(), "__closed__")) ||
        js_is_truthy(js_elements_get_int(state.get(), JS_READ_ERRORED)))
        return js_throw_type_error("ReadableStream is closed or errored");
    Rooted<Item> writer_root(roots, ItemNull), chunks(roots, ItemNull);
    chunks.set(js_get_key_cstr(stream_root.get(), "__chunks__"));
    JS_RETURN_IF_ERROR(js_array_push(chunks.get(), chunk_root.get()));
    JS_RETURN_IF_ERROR(js_readable_stream_drain_reads(stream_root.get()));
    writer_root.set(js_get_key_cstr(stream_root.get(), "__pipe_writer__"));
    if (js_is_callable(js_get_key_cstr(writer_root.get(), "write"))) {
        Item args[] = {chunk_root.get()};
        JS_RETURN_IF_ERROR(js_readable_stream_pipe_writer_call(writer_root.get(), "write", args, 1));
    }
    return js_readable_stream_pull_if_needed(stream_root.get());
}

static Item js_readable_stream_close(Item owner, Item) {
    RootFrame roots(2);
    Rooted<Item> stream_root(roots, owner);
    Rooted<Item> writer_root(roots,
        js_get_key_cstr(stream_root.get(), "__pipe_writer__"));
    JS_RETURN_IF_ERROR(js_set_key_cstr(stream_root.get(), "__closed__", (Item){.item = b2it(true)}));
    JS_RETURN_IF_ERROR(js_readable_stream_drain_reads(stream_root.get()));
    if (js_is_callable(js_get_key_cstr(writer_root.get(), "close"))) {
        JS_RETURN_IF_ERROR(js_readable_stream_pipe_writer_call(writer_root.get(), "close", NULL, 0));
    }
    return make_js_undefined();
}

static Item js_readable_stream_error(Item owner, Item reason) {
    RootFrame roots(3);
    Rooted<Item> stream(roots, owner), error(roots, reason);
    Rooted<Item> state(roots, js_readable_stream_state(stream.get()));
    JS_RETURN_IF_ERROR(state.get());
    if (js_is_truthy(js_elements_get_int(state.get(), JS_READ_ERRORED)) ||
            js_is_truthy(js_get_key_cstr(stream.get(), "__closed__"))) return make_js_undefined();
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_ERROR, error.get()));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_ERRORED, (Item){.item = ITEM_TRUE}));
    return js_readable_stream_drain_reads(stream.get());
}

template <Item (*Operation)(Item, Item)>
static Item js_readable_stream_controller_callback(Item env_item, Item value) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    return Operation(env[0], value);
}

static Item js_readable_stream_controller_enqueue(Item env_item, Item value) {
    return js_readable_stream_controller_callback<js_readable_stream_enqueue>(env_item, value);
}

static Item js_readable_stream_controller_error(Item env_item, Item value) {
    return js_readable_stream_controller_callback<js_readable_stream_error>(env_item, value);
}

static Item js_readable_stream_controller_close(Item env_item) {
    return js_readable_stream_controller_callback<js_readable_stream_close>(env_item, ItemNull);
}

static Item js_readable_stream_error_with_code(const char* name, const char* code, const char* message) {
    Item err = js_new_error_with_name(js_web_stream_key(name), js_web_stream_key(message));
    js_set_key_cstr(err, "code", js_web_stream_key(code));
    return err;
}

JS_FORWARD_STATIC_EXPRESSION(bool, js_web_stream_item_is_true, (Item item),
    get_type_id(item) == LMD_TYPE_BOOL && it2b(item))

static bool js_readable_stream_view_is_detached(Item view) {
    if (!js_is_typed_array(view)) return true;
    JsTypedArray* ta = js_get_typed_array_ptr(view.map);
    return !ta || !ta->base.buffer || js_arraybuffer_detached(ta->base.buffer) ||
           js_typed_array_is_out_of_bounds_item(view);
}

static void js_readable_stream_detach_byob_view(Item view) {
    if (!js_is_typed_array(view)) return;
    JsTypedArray* ta = js_get_typed_array_ptr(view.map);
    if (!ta || !ta->base.buffer || js_arraybuffer_detached(ta->base.buffer)) return;
    if (ta->base.buffer_item) {
        js_arraybuffer_detach((Item){.item = ta->base.buffer_item});
    } else {
        byte_buffer_detach(ta->base.buffer);
    }
}

static int js_readable_stream_view_buffer_length(Item view) {
    if (!js_is_typed_array(view)) return -1;
    JsTypedArray* ta = js_get_typed_array_ptr(view.map);
    if (!ta || !ta->base.buffer || js_arraybuffer_detached(ta->base.buffer)) return -1;
    return js_arraybuffer_length(ta->base.buffer);
}

static Item js_readable_stream_byob_respond_with_new_view(Item env_item, Item view) {
    Item* env = (Item*)(uintptr_t)env_item.item;
    Item stream = env ? env[0] : make_js_undefined();
    if (!js_is_typed_array(view) || js_readable_stream_view_is_detached(view)) {
        return js_throw_type_error_code("ERR_INVALID_STATE",
            "Invalid state: View buffer is detached");
    }
    if (js_web_stream_item_is_true(js_get_key_cstr(stream, "__closed__"))) {
        int view_len = js_typed_array_byte_length(view);
        int buffer_len = js_readable_stream_view_buffer_length(view);
        // Byte-stream BYOB close keeps the read request's backing store invariant;
        // zero-length views over non-empty buffers are invalid instead of empty.
        if (view_len == 0 && buffer_len != 0) {
            return js_throw_range_error_code("ERR_INVALID_ARG_VALUE",
                "The argument 'view' is invalid");
        }
    }
    return make_js_undefined();
}

static Item js_readable_stream_make_byob_request(Item stream, Item view) {
    Item* env = js_alloc_env2(stream, view);
    Item request = js_new_object();
    js_set_key_cstr(request, "respondWithNewView", js_new_native_closure(js_readable_stream_byob_respond_with_new_view,
                                   1, env, 2));
    return request;
}

static Item js_readable_stream_drain_reads(Item stream) {
    RootFrame roots(7);
    Rooted<Item> owner(roots, stream), state(roots, js_readable_stream_state(owner.get()));
    JS_RETURN_IF_ERROR(state.get());
    Rooted<Item> requests(roots, js_elements_get_int(state.get(), JS_READ_REQUESTS));
    Rooted<Item> chunks(roots, js_get_key_cstr(owner.get(), "__chunks__"));
    Rooted<Item> request(roots, ItemNull), result(roots, ItemNull), value(roots, ItemNull);
    int64_t pending = it2i(js_elements_get_int(state.get(), JS_READ_REQUEST_INDEX));
    int64_t index = it2i(js_get_key_cstr(owner.get(), "__read_index__"));
    bool closed = js_is_truthy(js_get_key_cstr(owner.get(), "__closed__"));
    bool failed = js_is_truthy(js_elements_get_int(state.get(), JS_READ_ERRORED));
    while (pending < js_array_length(requests.get())) {
        request.set(js_elements_get_int(requests.get(), pending));
        // releasing a reader rejects only its requests; later readers keep the queue.
        if (get_type_id(request.get()) != LMD_TYPE_ARRAY) {
            JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_REQUEST_INDEX,
                (Item){.item = i2it(++pending)}));
            continue;
        }
        bool has_chunk = index < js_array_length(chunks.get());
        if (!failed && !has_chunk && !closed) break;
        pending++;
        JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_REQUEST_INDEX, (Item){.item = i2it(pending)}));
        JS_RETURN_IF_ERROR(js_elements_set_int(requests.get(), pending - 1, ItemNull));
        if (failed) {
            js_promise_reject_existing(js_elements_get_int(request.get(), 0),
                js_elements_get_int(state.get(), JS_READ_ERROR));
            continue;
        }
        result.set(js_new_object());
        value.set(has_chunk ? js_elements_get_int(chunks.get(), index) : make_js_undefined());
        JS_RETURN_IF_ERROR(js_set_key_cstr(result.get(), "value", value.get()));
        JS_RETURN_IF_ERROR(js_set_key_cstr(result.get(), "done", (Item){.item = b2it(!has_chunk)}));
        if (has_chunk) {
            JS_RETURN_IF_ERROR(js_elements_set_int(chunks.get(), index++, ItemNull));
            JS_RETURN_IF_ERROR(js_set_key_cstr(owner.get(), "__read_index__", (Item){.item = i2it(index)}));
        } else if (js_is_truthy(js_elements_get_int(request.get(), 2))) {
            js_readable_stream_detach_byob_view(js_elements_get_int(request.get(), 1));
        }
        js_promise_fulfill_existing(js_elements_get_int(request.get(), 0), result.get());
    }
    if (pending == js_array_length(requests.get())) {
        requests.set(js_array_new(0));
        JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_REQUESTS, requests.get()));
        JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_REQUEST_INDEX, (Item){.item = i2it(0)}));
    }
    return js_readable_stream_settle_reader(state.get(), closed, failed, index >= js_array_length(chunks.get()));
}

static Item js_readable_stream_algorithm_fulfilled(Item env_item, Item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(2);
    Rooted<Item> stream(roots, env[0]), state(roots, js_readable_stream_state(stream.get()));
    JS_RETURN_IF_ERROR(state.get());
    bool start = js_is_truthy(env[1]);
    bool again = start || js_is_truthy(js_elements_get_int(state.get(), JS_READ_PULL_AGAIN));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), start ? JS_READ_STARTED : JS_READ_PULLING,
        (Item){.item = b2it(start)}));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_PULL_AGAIN, (Item){.item = ITEM_FALSE}));
    return again ? js_readable_stream_pull_if_needed(stream.get()) : make_js_undefined();
}

static Item js_readable_stream_observe_algorithm(Item stream, Item completion, bool start) {
    RootFrame roots(4);
    Rooted<Item> owner(roots, stream), promise(roots, js_promise_from_completion(completion));
    JS_RETURN_IF_ERROR(promise.get());
    Item* env = js_alloc_env2(owner.get(), (Item){.item = b2it(start)});
    if (!env) return ItemError;
    Rooted<Item> fulfilled(roots, js_new_native_closure(js_readable_stream_algorithm_fulfilled, 1, env, 2));
    JS_RETURN_IF_ERROR(fulfilled.get());
    Rooted<Item> rejected(roots, js_new_native_closure(js_readable_stream_controller_error, 1, env, 2));
    JS_RETURN_IF_ERROR(rejected.get());
    return js_promise_observe(promise.get(), fulfilled.get(), rejected.get(), ItemNull)
        ? make_js_undefined() : ItemError;
}

static Item js_readable_stream_pull_if_needed(Item stream) {
    RootFrame roots(6);
    Rooted<Item> owner(roots, stream), state(roots, js_readable_stream_state(owner.get()));
    JS_RETURN_IF_ERROR(state.get());
    Rooted<Item> requests(roots, js_elements_get_int(state.get(), JS_READ_REQUESTS));
    if (!js_is_truthy(js_elements_get_int(state.get(), JS_READ_STARTED)) ||
            js_is_truthy(js_elements_get_int(state.get(), JS_READ_ERRORED)) ||
            js_is_truthy(js_get_key_cstr(owner.get(), "__closed__")) ||
            it2i(js_elements_get_int(state.get(), JS_READ_REQUEST_INDEX)) >= js_array_length(requests.get()))
        return make_js_undefined();
    if (js_is_truthy(js_elements_get_int(state.get(), JS_READ_PULLING))) {
        JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_PULL_AGAIN, (Item){.item = ITEM_TRUE}));
        return make_js_undefined();
    }
    Rooted<Item> method(roots, js_get_key_cstr(owner.get(), "__pull__"));
    if (!js_is_callable(method.get())) return make_js_undefined();
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_PULLING, (Item){.item = ITEM_TRUE}));
    Rooted<Item> controller(roots, js_elements_get_int(state.get(), JS_READ_CONTROLLER));
    Rooted<Item> source(roots, js_get_key_cstr(owner.get(), "__source__"));
    Item argument = controller.get();
    // the pending request survives the async pull; queue emptiness is not EOF.
    Item completion = js_call_function(method.get(), source.get(), &argument, 1);
    return js_readable_stream_observe_algorithm(owner.get(), completion, false);
}

static Item js_readable_stream_read(Item owner, Item view, bool byob, Item reader) {
    RootFrame roots(7);
    Rooted<Item> stream(roots, owner), view_root(roots, view), reader_root(roots, reader);
    if (byob && js_is_typed_array(view_root.get()) && js_typed_array_byte_length(view_root.get()) == 0)
        return js_promise_reject(js_readable_stream_error_with_code("TypeError",
            "ERR_INVALID_STATE", "Invalid state: View has zero byteLength"));
    Rooted<Item> state(roots, js_readable_stream_state(stream.get()));
    JS_RETURN_IF_ERROR(state.get());
    Rooted<Item> promise(roots, js_promise_create_pending()), request(roots, js_array_new(0));
    JS_RETURN_IF_ERROR(promise.get());
    JS_RETURN_IF_ERROR(js_array_push(request.get(), promise.get()));
    JS_RETURN_IF_ERROR(js_array_push(request.get(), view_root.get()));
    JS_RETURN_IF_ERROR(js_array_push(request.get(), (Item){.item = b2it(byob)}));
    JS_RETURN_IF_ERROR(js_array_push(request.get(), reader_root.get()));
    JS_RETURN_IF_ERROR(js_array_push(js_elements_get_int(state.get(), JS_READ_REQUESTS), request.get()));
    if (byob) {
        Rooted<Item> controller(roots, js_elements_get_int(state.get(), JS_READ_CONTROLLER));
        request.set(js_readable_stream_make_byob_request(stream.get(), view_root.get()));
        JS_RETURN_IF_ERROR(js_set_key_cstr(controller.get(), "byobRequest", request.get()));
    }
    JS_RETURN_IF_ERROR(js_readable_stream_drain_reads(stream.get()));
    JS_RETURN_IF_ERROR(js_readable_stream_pull_if_needed(stream.get()));
    return promise.get();
}

static Item js_readable_stream_reader_record(Item env_item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    Item record = env[0];
    return js_get_this().item == js_elements_get_int(record, JS_READER_OBJECT).item
        ? record : js_throw_type_error("Illegal ReadableStream reader receiver");
}

static Item js_readable_stream_reader_read(Item env_item, Item view) {
    RootFrame roots(2);
    Rooted<Item> record(roots, js_readable_stream_reader_record(env_item)), value(roots, view);
    if (item_is_error(record.get())) return js_promise_from_completion(record.get());
    Item stream = js_elements_get_int(record.get(), JS_READER_STREAM);
    if (get_type_id(stream) == LMD_TYPE_NULL)
        return js_promise_from_completion(js_throw_type_error("Reader has released its lock"));
    return js_readable_stream_read(stream, value.get(),
        js_is_truthy(js_elements_get_int(record.get(), JS_READER_BYOB)), record.get());
}

static Item js_readable_stream_cancel_finish(Item) { return make_js_undefined(); }

static Item js_readable_stream_cancel_internal(Item owner, Item reason) {
    RootFrame roots(6);
    Rooted<Item> stream(roots, owner), value(roots, reason), state(roots, js_readable_stream_state(stream.get()));
    if (item_is_error(state.get())) return js_promise_from_completion(state.get());
    if (js_is_truthy(js_elements_get_int(state.get(), JS_READ_ERRORED)))
        return js_promise_reject(js_elements_get_int(state.get(), JS_READ_ERROR));
    if (js_is_truthy(js_get_key_cstr(stream.get(), "__closed__")) &&
        it2i(js_get_key_cstr(stream.get(), "__read_index__")) >=
            js_array_length(js_get_key_cstr(stream.get(), "__chunks__")))
        return js_promise_resolve(make_js_undefined());
    JS_RETURN_IF_ERROR(js_set_key_cstr(stream.get(), "__chunks__", js_array_new(0)));
    JS_RETURN_IF_ERROR(js_set_key_cstr(stream.get(), "__read_index__", (Item){.item = i2it(0)}));
    JS_RETURN_IF_ERROR(js_set_key_cstr(stream.get(), "__closed__", (Item){.item = ITEM_TRUE}));
    JS_RETURN_IF_ERROR(js_readable_stream_drain_reads(stream.get()));
    Rooted<Item> source(roots, js_get_key_cstr(stream.get(), "__source__"));
    Rooted<Item> method(roots, js_elements_get_int(state.get(), JS_READ_CANCEL_ALGORITHM));
    if (!js_is_callable(method.get())) return js_promise_resolve(make_js_undefined());
    Item argument = value.get();
    value.set(js_promise_from_completion(js_call_function(method.get(), source.get(), &argument, 1)));
    JS_RETURN_IF_ERROR(value.get());
    method.set(js_new_native_function(js_readable_stream_cancel_finish));
    return js_promise_then(value.get(), method.get(), ItemNull);
}

static Item js_readable_stream_cancel(Item reason) {
    RootFrame roots(3);
    Rooted<Item> stream(roots, js_get_this()), value(roots, reason);
    Rooted<Item> state(roots, js_readable_stream_state(stream.get()));
    if (item_is_error(state.get())) return js_promise_from_completion(state.get());
    if (get_type_id(js_elements_get_int(state.get(), JS_READ_READER)) != LMD_TYPE_NULL)
        return js_promise_from_completion(js_throw_type_error("ReadableStream is locked"));
    return js_readable_stream_cancel_internal(stream.get(), value.get());
}

static Item js_readable_stream_reader_cancel(Item env_item, Item reason) {
    RootFrame roots(2);
    Rooted<Item> record(roots, js_readable_stream_reader_record(env_item)), value(roots, reason);
    if (item_is_error(record.get())) return js_promise_from_completion(record.get());
    Item stream = js_elements_get_int(record.get(), JS_READER_STREAM);
    if (get_type_id(stream) == LMD_TYPE_NULL)
        return js_promise_from_completion(js_throw_type_error("Reader has released its lock"));
    return js_readable_stream_cancel_internal(stream, value.get());
}

static Item js_readable_stream_reader_closed(Item env_item) {
    Item record = js_readable_stream_reader_record(env_item);
    return item_is_error(record) ? js_promise_from_completion(record)
        : js_elements_get_int(record, JS_READER_CLOSED);
}

static Item js_readable_stream_reader_release(Item env_item) {
    RootFrame roots(6);
    Rooted<Item> record(roots, js_readable_stream_reader_record(env_item));
    JS_RETURN_IF_ERROR(record.get());
    Rooted<Item> stream(roots, js_elements_get_int(record.get(), JS_READER_STREAM));
    if (get_type_id(stream.get()) == LMD_TYPE_NULL) return make_js_undefined();
    Rooted<Item> state(roots, js_readable_stream_state(stream.get()));
    JS_RETURN_IF_ERROR(state.get());
    Rooted<Item> error(roots, js_new_error_with_name(js_web_stream_key("TypeError"),
        js_web_stream_key("Reader has released its lock")));
    Rooted<Item> closed(roots, js_elements_get_int(record.get(), JS_READER_CLOSED));
    if (strcmp(js_promise_state_name(closed.get()), "pending") == 0)
        js_promise_reject_existing(closed.get(), error.get());
    else {
        closed.set(js_promise_reject(error.get()));
        JS_RETURN_IF_ERROR(js_elements_set_int(record.get(), JS_READER_CLOSED, closed.get()));
    }
    js_promise_mark_handled(closed.get());
    Rooted<Item> requests(roots, js_elements_get_int(state.get(), JS_READ_REQUESTS));
    for (int64_t i = it2i(js_elements_get_int(state.get(), JS_READ_REQUEST_INDEX)); i < js_array_length(requests.get()); i++) {
        Item request = js_elements_get_int(requests.get(), i);
        if (get_type_id(request) != LMD_TYPE_ARRAY ||
            js_elements_get_int(request, 3).item != record.get().item) continue;
        js_promise_reject_existing(js_elements_get_int(request, 0), error.get());
        JS_RETURN_IF_ERROR(js_elements_set_int(requests.get(), i, ItemNull));
    }
    JS_RETURN_IF_ERROR(js_elements_set_int(record.get(), JS_READER_STREAM, ItemNull));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_READER, ItemNull));
    return js_readable_stream_drain_reads(stream.get());
}

static Item js_readable_stream_acquire_reader(Item owner, bool byob) {
    RootFrame roots(6);
    Rooted<Item> stream(roots, owner), state(roots, js_readable_stream_state(stream.get()));
    JS_RETURN_IF_ERROR(state.get());
    if (get_type_id(js_elements_get_int(state.get(), JS_READ_READER)) != LMD_TYPE_NULL)
        return js_throw_type_error("ReadableStream is locked");
    Rooted<Item> record(roots, js_array_new(0)), reader(roots, js_new_object());
    Rooted<Item> method(roots, ItemNull), promise(roots, js_promise_create_pending());
    JS_RETURN_IF_ERROR(js_array_push(record.get(), stream.get()));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), (Item){.item = b2it(byob)}));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), reader.get()));
    JS_RETURN_IF_ERROR(js_array_push(record.get(), promise.get()));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_READER, record.get()));
    static const struct { const char* name; Item (*body)(Item, Item); } methods[] = {
        {"read", js_readable_stream_reader_read}, {"cancel", js_readable_stream_reader_cancel}
    };
    for (const auto& entry : methods) {
        method.set(js_web_stream_callback(entry.body, record.get(), 0));
        JS_RETURN_IF_ERROR(js_set_key_cstr(reader.get(), entry.name, method.get()));
    }
    Item* env = js_alloc_env1(record.get());
    if (!env) return ItemError;
    method.set(js_new_native_closure(js_readable_stream_reader_release, 0, env, 1));
    JS_RETURN_IF_ERROR(js_set_key_cstr(reader.get(), "releaseLock", method.get()));
    method.set(js_new_native_closure(js_readable_stream_reader_closed, 0, env, 1));
    js_install_native_accessor(reader.get(), js_web_stream_key("closed"), method.get(), ItemNull, 0);
    JS_RETURN_IF_ERROR(js_readable_stream_drain_reads(stream.get()));
    return reader.get();
}

static Item js_readable_stream_get_reader_stub(Item options) {
    RootFrame roots(2);
    Rooted<Item> stream_root(roots, js_get_this()), options_root(roots, options);
    bool byob = false;
    if (get_type_id(options) == LMD_TYPE_MAP || get_type_id(options) == LMD_TYPE_ELEMENT) {
        Item mode = js_get_key_cstr(options, "mode");
        if (get_type_id(mode) == LMD_TYPE_STRING) {
            String* s = it2s(mode);
            byob = s && s->len == 4 && memcmp(s->chars, "byob", 4) == 0;
        }
    }
    return js_readable_stream_acquire_reader(stream_root.get(), byob);
}

static Item js_readable_stream_locked(Item) {
    Item state = js_readable_stream_state(js_get_this());
    JS_RETURN_IF_ERROR(state);
    return (Item){.item = b2it(get_type_id(js_elements_get_int(state, JS_READ_READER)) != LMD_TYPE_NULL)};
}

static Item js_readable_stream_pipe_to_destination(Item source, Item destination) {
    RootFrame roots(6);
    Rooted<Item> source_root(roots, source);
    Rooted<Item> destination_root(roots, destination);
    Rooted<Item> get_writer_root(roots,
        js_get_key_cstr(destination_root.get(), "getWriter"));
    Rooted<Item> writer_root(roots, ItemNull);
    Rooted<Item> chunks_root(roots,
        js_get_key_cstr(source_root.get(), "__chunks__"));
    Rooted<Item> chunk_root(roots, ItemNull);
    Item readable_state = js_readable_stream_state(source_root.get());
    JS_RETURN_IF_ERROR(readable_state);
    if (get_type_id(js_elements_get_int(readable_state, JS_READ_READER)) != LMD_TYPE_NULL)
        return js_promise_from_completion(js_throw_type_error("ReadableStream is locked"));
    if (!js_is_callable(get_writer_root.get())) {
        return js_throw_type_error("pipeTo destination is not a WritableStream");
    }
    writer_root.set(js_call_function(get_writer_root.get(), destination_root.get(), NULL, 0));
    if (item_is_error(writer_root.get())) return writer_root.get();
    Item bound = js_set_key_cstr(source_root.get(), "__pipe_writer__", writer_root.get());
    if (item_is_error(bound)) return bound;
    int64_t start = 0;
    Item index = js_get_key_cstr(source_root.get(), "__read_index__");
    if (get_type_id(index) == LMD_TYPE_INT) start = it2i(index);
    int64_t count = get_type_id(chunks_root.get()) == LMD_TYPE_ARRAY
        ? js_array_length(chunks_root.get()) : 0;
    for (int64_t current = start; current < count; current++) {
        chunk_root.set(js_elements_get_int(chunks_root.get(), current));
        if (item_is_error(chunk_root.get())) return chunk_root.get();
        Item args[] = {chunk_root.get()};
        Item write_result = js_readable_stream_pipe_writer_call(
            writer_root.get(), "write", args, 1);
        if (item_is_error(write_result)) return write_result;
    }
    js_set_key_cstr(source_root.get(), "__read_index__", (Item){.item = i2it(count)});
    if (js_web_stream_item_is_true(js_get_key_cstr(source_root.get(), "__closed__"))) {
        Item close_result = js_readable_stream_pipe_writer_call(
            writer_root.get(), "close", NULL, 0);
        if (item_is_error(close_result)) return close_result;
    }
    return js_promise_resolve(make_js_undefined());
}

static Item js_readable_stream_pipe_to(Item destination) {
    return js_readable_stream_pipe_to_destination(js_get_this(), destination);
}

static Item js_readable_stream_pipe_through(Item transform) {
    RootFrame roots(3);
    Rooted<Item> source_root(roots, js_get_this());
    Rooted<Item> transform_root(roots, transform);
    Rooted<Item> writable_root(roots,
        js_get_key_cstr(transform_root.get(), "writable"));
    Item pipe_result = js_readable_stream_pipe_to_destination(source_root.get(),
        writable_root.get());
    if (item_is_error(pipe_result)) return pipe_result;
    return js_get_key_cstr(transform_root.get(), "readable");
}

extern "C" Item js_readable_stream_new(Item underlying_source) {
    RootFrame roots(7);
    Rooted<Item> source(roots, underlying_source);
    Rooted<Item> obj(roots, js_new_object_with_class(JS_CLASS_READABLE_STREAM));
    Rooted<Item> state(roots, js_array_new(0)), controller(roots, js_new_object());
    Rooted<Item> method(roots, ItemNull), key(roots,
        {.item = s2it(mvp_lmd_internal_name(LMD_INTERNAL_READABLE_STREAM))});
    Rooted<Item> completion(roots, ItemNull);
    for (int slot = 0; slot < JS_READ_SLOT_COUNT; slot++)
        JS_RETURN_IF_ERROR(js_array_push(state.get(), ItemNull));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_REQUESTS, js_array_new(0)));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_REQUEST_INDEX, (Item){.item = i2it(0)}));
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_CONTROLLER, controller.get()));
    JS_RETURN_IF_ERROR(js_private_field_define(obj.get(), key.get(), state.get()));
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "__chunks__", js_array_new(0)));
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "__closed__", (Item){.item = ITEM_FALSE}));
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "__read_index__", (Item){.item = i2it(0)}));
    static const struct {const char* name; Item (*body)(Item);} methods[] = {
        {"getReader", js_readable_stream_get_reader_stub}, {"pipeTo", js_readable_stream_pipe_to},
        {"pipeThrough", js_readable_stream_pipe_through}, {"tee", js_readable_stream_tee},
        {"cancel", js_readable_stream_cancel}
    };
    for (const auto& entry : methods) {
        method.set(js_new_native_function(entry.body));
        JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), entry.name, method.get()));
    }
    method.set(js_new_native_function(js_readable_stream_locked));
    js_install_native_accessor(obj.get(), js_web_stream_key("locked"), method.get(), ItemNull, 0);
    method.set(js_get_key_cstr(source.get(), "type"));
    JS_RETURN_IF_ERROR(method.get());
    String* type = get_type_id(method.get()) == LMD_TYPE_STRING ? it2s(method.get()) : nullptr;
    bool bytes = type && type->len == 5 && memcmp(type->chars, "bytes", 5) == 0;
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_BYTE_STREAM, (Item){.item = b2it(bytes)}));
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "__source__", source.get()));
    // retain the construction-time algorithm, as with the existing pull callback.
    method.set(js_get_key_cstr(source.get(), "cancel"));
    JS_RETURN_IF_ERROR(method.get());
    if (!js_is_nullish(method.get()) && !js_is_callable(method.get()))
        return js_throw_type_error("ReadableStream cancel is not callable");
    JS_RETURN_IF_ERROR(js_elements_set_int(state.get(), JS_READ_CANCEL_ALGORITHM, method.get()));
    method.set(js_get_key_cstr(source.get(), "pull"));
    JS_RETURN_IF_ERROR(method.get());
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "__pull__", method.get()));
    Item* env = js_alloc_env1(obj.get());
    if (!env) return ItemError;
    static const struct {const char* name; Item (*body)(Item, Item);} callbacks[] = {
        {"enqueue", js_readable_stream_controller_enqueue}, {"error", js_readable_stream_controller_error}
    };
    // the first published closure owns the environment across later allocations.
    for (const auto& entry : callbacks) {
        method.set(js_new_native_closure(entry.body, 1, env, 1));
        JS_RETURN_IF_ERROR(js_set_key_cstr(controller.get(), entry.name, method.get()));
    }
    method.set(js_new_native_closure(js_readable_stream_controller_close, 0, env, 1));
    JS_RETURN_IF_ERROR(js_set_key_cstr(controller.get(), "close", method.get()));
    method.set(js_get_key_cstr(source.get(), "start"));
    JS_RETURN_IF_ERROR(method.get());
    if (js_is_callable(method.get())) {
        Item argument = controller.get();
        completion.set(js_call_function(method.get(), source.get(), &argument, 1));
        JS_RETURN_IF_ERROR(completion.get());
    }
    JS_RETURN_IF_ERROR(js_readable_stream_observe_algorithm(obj.get(), completion.get(), true));
    return obj.get();
}

enum JsReadableTeeSlot {
    JS_TEE_READER, JS_TEE_BRANCH_0, JS_TEE_BRANCH_1, JS_TEE_READING, JS_TEE_READ_AGAIN,
    JS_TEE_CANCELED_0, JS_TEE_CANCELED_1, JS_TEE_REASON_0, JS_TEE_REASON_1,
    JS_TEE_CANCEL_PROMISE, JS_TEE_FINISHED, JS_TEE_SOURCE_CLOSED, JS_TEE_SLOT_COUNT
};

static Item js_readable_tee_pull(Item env_item, Item);

static Item js_readable_tee_finish(Item record, Item reason, bool failed) {
    RootFrame roots(3);
    Rooted<Item> tee(roots, record), error(roots, reason), branch(roots, ItemNull);
    if (js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_FINISHED))) return make_js_undefined();
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_FINISHED, (Item){.item = ITEM_TRUE}));
    for (int index = 0; index < 2; index++) {
        if (js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_CANCELED_0 + index))) continue;
        branch.set(js_elements_get_int(tee.get(), JS_TEE_BRANCH_0 + index));
        JS_RETURN_IF_ERROR(failed ? js_readable_stream_error(branch.get(), error.get())
            : js_readable_stream_close(branch.get(), ItemNull));
    }
    // two canceled branches await the source's real cancellation result.
    if (!(js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_CANCELED_0)) &&
          js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_CANCELED_1))))
        js_promise_fulfill_existing(js_elements_get_int(tee.get(), JS_TEE_CANCEL_PROMISE), make_js_undefined());
    return make_js_undefined();
}

static Item js_readable_tee_source_error(Item env_item, Item reason) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    return js_readable_tee_finish(env[0], reason, true);
}

static Item js_readable_tee_source_closed(Item env_item, Item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(1);
    Rooted<Item> tee(roots, env[0]);
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_SOURCE_CLOSED, (Item){.item = ITEM_TRUE}));
    // the final read reaction must distribute its chunk before branch closure.
    return js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_READING)) ? make_js_undefined()
        : js_readable_tee_finish(tee.get(), ItemNull, false);
}

static Item js_readable_tee_chunk(Item env_item, Item result) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(4);
    Rooted<Item> tee(roots, env[0]), value(roots, result), branch(roots, ItemNull), chunk(roots, ItemNull);
    if (js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_FINISHED))) return make_js_undefined();
    if (js_is_truthy(js_get_key_cstr(value.get(), "done")))
        return js_readable_tee_finish(tee.get(), ItemNull, false);
    chunk.set(js_get_key_cstr(value.get(), "value"));
    JS_RETURN_IF_ERROR(chunk.get());
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_READ_AGAIN, (Item){.item = ITEM_FALSE}));
    for (int index = 0; index < 2; index++) {
        if (js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_CANCELED_0 + index))) continue;
        branch.set(js_elements_get_int(tee.get(), JS_TEE_BRANCH_0 + index));
        // default-stream branches share chunk identity, with independent queues.
        JS_RETURN_IF_ERROR(js_readable_stream_enqueue(branch.get(), chunk.get()));
    }
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_READING, (Item){.item = ITEM_FALSE}));
    if (js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_SOURCE_CLOSED)))
        return js_readable_tee_finish(tee.get(), ItemNull, false);
    return js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_READ_AGAIN))
        ? js_readable_tee_pull(env_item, ItemNull) : make_js_undefined();
}

static Item js_readable_tee_pull(Item env_item, Item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(5);
    Rooted<Item> tee(roots, env[0]), reader(roots, js_elements_get_int(tee.get(), JS_TEE_READER));
    if (js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_FINISHED))) return make_js_undefined();
    if (js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_READING))) {
        JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_READ_AGAIN, (Item){.item = ITEM_TRUE}));
        return make_js_undefined();
    }
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_READING, (Item){.item = ITEM_TRUE}));
    Rooted<Item> promise(roots, js_readable_stream_read(
        js_elements_get_int(reader.get(), JS_READER_STREAM), make_js_undefined(), false, reader.get()));
    JS_RETURN_IF_ERROR(promise.get());
    Rooted<Item> fulfilled(roots, js_web_stream_callback(js_readable_tee_chunk, tee.get(), 0));
    Rooted<Item> rejected(roots, js_web_stream_callback(js_readable_tee_source_error, tee.get(), 0));
    return js_promise_observe(promise.get(), fulfilled.get(), rejected.get(), ItemNull)
        ? make_js_undefined() : ItemError;
}

static Item js_readable_tee_cancel_settled(Item env_item, Item value) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(2);
    Rooted<Item> tee(roots, env[0]), result(roots, value);
    Item promise = js_elements_get_int(tee.get(), JS_TEE_CANCEL_PROMISE);
    if (js_is_truthy(env[1])) js_promise_reject_existing(promise, result.get());
    else js_promise_fulfill_existing(promise, make_js_undefined());
    return make_js_undefined();
}

static Item js_readable_tee_cancel(Item env_item, Item reason) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(6);
    Rooted<Item> tee(roots, env[0]), value(roots, reason);
    int index = (int)it2i(env[1]);
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_CANCELED_0 + index, (Item){.item = ITEM_TRUE}));
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_REASON_0 + index, value.get()));
    Rooted<Item> promise(roots, js_elements_get_int(tee.get(), JS_TEE_CANCEL_PROMISE));
    if (!(js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_CANCELED_0)) &&
          js_is_truthy(js_elements_get_int(tee.get(), JS_TEE_CANCELED_1)))) return promise.get();
    Rooted<Item> reasons(roots, js_array_new(0));
    for (int branch = 0; branch < 2; branch++)
        JS_RETURN_IF_ERROR(js_array_push(reasons.get(), js_elements_get_int(tee.get(), JS_TEE_REASON_0 + branch)));
    value.set(js_elements_get_int(tee.get(), JS_TEE_READER));
    value.set(js_readable_stream_cancel_internal(js_elements_get_int(value.get(), JS_READER_STREAM), reasons.get()));
    JS_RETURN_IF_ERROR(value.get());
    Rooted<Item> fulfilled(roots, js_web_stream_callback(js_readable_tee_cancel_settled, tee.get(), 0));
    Rooted<Item> rejected(roots, js_web_stream_callback(js_readable_tee_cancel_settled, tee.get(), 1));
    return js_promise_observe(value.get(), fulfilled.get(), rejected.get(), ItemNull) ? promise.get() : ItemError;
}

static Item js_readable_stream_tee(Item) {
    RootFrame roots(7);
    Rooted<Item> stream(roots, js_get_this()), state(roots, js_readable_stream_state(stream.get()));
    JS_RETURN_IF_ERROR(state.get());
    if (js_is_truthy(js_elements_get_int(state.get(), JS_READ_BYTE_STREAM)))
        return js_throw_type_error("Byte-stream tee is not supported");
    Rooted<Item> reader(roots, js_readable_stream_acquire_reader(stream.get(), false));
    JS_RETURN_IF_ERROR(reader.get());
    Rooted<Item> tee(roots, js_array_new(0)), result(roots, js_array_new(0));
    Rooted<Item> source(roots, ItemNull), method(roots, ItemNull);
    for (int slot = 0; slot < JS_TEE_SLOT_COUNT; slot++) JS_RETURN_IF_ERROR(js_array_push(tee.get(), ItemNull));
    reader.set(js_elements_get_int(state.get(), JS_READ_READER));
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_READER, reader.get()));
    JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_CANCEL_PROMISE, js_promise_create_pending()));
    static const struct {const char* name; Item (*body)(Item, Item);} methods[] = {
        {"pull", js_readable_tee_pull}, {"cancel", js_readable_tee_cancel}
    };
    for (int index = 0; index < 2; index++) {
        source.set(js_new_object());
        for (const auto& entry : methods) {
            method.set(js_web_stream_callback(entry.body, tee.get(), index));
            JS_RETURN_IF_ERROR(js_set_key_cstr(source.get(), entry.name, method.get()));
        }
        source.set(js_readable_stream_new(source.get()));
        JS_RETURN_IF_ERROR(source.get());
        JS_RETURN_IF_ERROR(js_elements_set_int(tee.get(), JS_TEE_BRANCH_0 + index, source.get()));
        JS_RETURN_IF_ERROR(js_array_push(result.get(), source.get()));
    }
    source.set(js_web_stream_callback(js_readable_tee_source_closed, tee.get(), 0));
    method.set(js_web_stream_callback(js_readable_tee_source_error, tee.get(), 0));
    if (!js_promise_observe(js_elements_get_int(reader.get(), JS_READER_CLOSED), source.get(), method.get(), ItemNull))
        return ItemError;
    return result.get();
}

static Item js_writable_stream_writer_call(Item stream, const char* method, Item chunk, int argc) {
    RootFrame roots(6);
    Rooted<Item> owner(roots, stream), value(roots, chunk);
    Rooted<Item> error_key(roots, js_name_item("__error__"));
    if (it2b(js_has_own_property(owner.get(), error_key.get())))
        return js_promise_reject(js_get_key_default(owner.get(), error_key.get()));
    if (js_is_truthy(js_get_key_cstr(owner.get(), "__closed__")))
        return js_promise_from_completion(js_throw_type_error("WritableStream is closed"));
    Rooted<Item> sink(roots, js_get_key_cstr(owner.get(), "__sink__"));
    Rooted<Item> function(roots, js_get_key_cstr(sink.get(), method));
    Rooted<Item> result(roots, function.get());
    if (js_is_callable(function.get())) {
        Item args[] = {value.get()};
        result.set(js_call_function(function.get(), sink.get(), args, argc));
    }
    // A failing sink retains its error for later writes and close.
    if (item_is_error(result.get())) {
        JS_RETURN_IF_ERROR(js_set_key_default(owner.get(), error_key.get(), js_error_lane_payload(result.get())));
        return js_promise_from_completion(result.get());
    }
    if (argc == 0) JS_RETURN_IF_ERROR(js_set_key_cstr(owner.get(), "__closed__", (Item){.item = ITEM_TRUE}));
    return js_promise_resolve(make_js_undefined());
}

static Item js_writable_stream_writer_write(Item env_item, Item chunk) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    return js_writable_stream_writer_call(env[0], "write", chunk, 1);
}

static Item js_writable_stream_writer_close(Item env_item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    return js_writable_stream_writer_call(env[0], "close", make_js_undefined(), 0);
}

static Item js_writable_stream_get_writer_stub(void) {
    RootFrame roots(4);
    Rooted<Item> stream(roots, js_get_this()), writer(roots, js_new_object());
    Item* env = js_alloc_env1(stream.get());
    if (!env) return ItemError;
    Rooted<Item> write(roots, js_new_native_closure(js_writable_stream_writer_write, 1, env, 1));
    Rooted<Item> close(roots, js_new_native_closure(js_writable_stream_writer_close, 0, env, 1));
    JS_RETURN_IF_ERROR(js_set_key_cstr(writer.get(), "write", write.get()));
    JS_RETURN_IF_ERROR(js_set_key_cstr(writer.get(), "close", close.get()));
    return writer.get();
}

extern "C" Item js_writable_stream_new(Item underlying_sink) {
    RootFrame roots(3);
    Rooted<Item> sink(roots, underlying_sink), obj(roots, js_new_object_with_class(JS_CLASS_WRITABLE_STREAM));
    Rooted<Item> get_writer(roots, js_new_native_function(js_writable_stream_get_writer_stub));
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "__sink__", sink.get()));
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "__closed__", (Item){.item = ITEM_FALSE}));
    JS_RETURN_IF_ERROR(js_set_key_cstr(obj.get(), "getWriter", get_writer.get()));
    return obj.get();
}

static Item js_transform_stream_controller_terminate(Item env_item) {
    return js_readable_stream_controller_close(env_item);
}

static Item js_transform_stream_make_controller(Item readable) {
    RootFrame roots(4);
    Rooted<Item> readable_root(roots, readable);
    Rooted<Item> controller_root(roots, js_new_object());
    Item* env = js_alloc_env1(readable_root.get());
    Rooted<Item> enqueue_root(roots, js_new_native_closure(
        js_readable_stream_controller_enqueue, 1, env, 1));
    Rooted<Item> terminate_root(roots, js_new_native_closure(
        js_transform_stream_controller_terminate, 0, env, 1));
    js_set_key_cstr(controller_root.get(), "enqueue", enqueue_root.get());
    js_set_key_cstr(controller_root.get(), "terminate", terminate_root.get());
    return controller_root.get();
}

static Item js_transform_stream_enqueue(Item readable, Item chunk) {
    Item* env = js_alloc_env1(readable);
    if (!env) return make_js_undefined();
    return js_readable_stream_controller_enqueue(
        (Item){.item = (uint64_t)(uintptr_t)env}, chunk);
}

static Item js_transform_stream_close_readable(Item readable) {
    Item* env = js_alloc_env1(readable);
    if (!env) return make_js_undefined();
    return js_readable_stream_controller_close(
        (Item){.item = (uint64_t)(uintptr_t)env});
}

static Item js_transform_stream_apply(Item method, Item transformer, Item readable,
        Item* args, int argc) {
    RootFrame roots(2);
    Rooted<Item> output(roots, js_call_function(method, transformer, args, argc));
    if (item_is_error(output.get())) {
        Rooted<Item> reason(roots, js_error_lane_payload(output.get()));
        JS_RETURN_IF_ERROR(js_readable_stream_error(readable, reason.get()));
    }
    return output.get();
}

static Item js_transform_stream_sink_write(Item env_item, Item chunk) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(5);
    Rooted<Item> transformer_root(roots, env[0]);
    Rooted<Item> readable_root(roots, env[1]);
    Rooted<Item> chunk_root(roots, chunk);
    Rooted<Item> controller_root(roots,
        js_transform_stream_make_controller(readable_root.get()));
    Rooted<Item> transform_root(roots,
        js_get_key_cstr(transformer_root.get(), "transform"));
    if (js_is_callable(transform_root.get())) {
        Item args[] = {chunk_root.get(), controller_root.get()};
        return js_transform_stream_apply(transform_root.get(), transformer_root.get(), readable_root.get(), args, 2);
    }
    return js_transform_stream_enqueue(readable_root.get(), chunk_root.get());
}

static Item js_transform_stream_sink_close(Item env_item) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(4);
    Rooted<Item> transformer_root(roots, env[0]);
    Rooted<Item> readable_root(roots, env[1]);
    Rooted<Item> controller_root(roots,
        js_transform_stream_make_controller(readable_root.get()));
    Rooted<Item> flush_root(roots,
        js_get_key_cstr(transformer_root.get(), "flush"));
    if (js_is_callable(flush_root.get())) {
        Item args[] = {controller_root.get()};
        JS_RETURN_IF_ERROR(js_transform_stream_apply(flush_root.get(), transformer_root.get(), readable_root.get(), args, 1));
    }
    return js_transform_stream_close_readable(readable_root.get());
}

extern "C" Item js_transform_stream_new(Item transformer) {
    RootFrame roots(8);
    Rooted<Item> transformer_root(roots, transformer);
    Rooted<Item> source_root(roots, js_new_object());
    Rooted<Item> readable_root(roots, js_readable_stream_new(source_root.get()));
    Rooted<Item> sink_root(roots, js_new_object());
    Item* env = js_alloc_env2(transformer_root.get(), readable_root.get());
    Rooted<Item> write_root(roots, js_new_native_closure(
        js_transform_stream_sink_write, 1, env, 2));
    Rooted<Item> close_root(roots, js_new_native_closure(
        js_transform_stream_sink_close, 0, env, 2));
    js_set_key_cstr(sink_root.get(), "write", write_root.get());
    js_set_key_cstr(sink_root.get(), "close", close_root.get());
    Rooted<Item> writable_root(roots, js_writable_stream_new(sink_root.get()));
    Rooted<Item> stream_root(roots, js_new_object());
    js_set_key_cstr(stream_root.get(), "readable", readable_root.get());
    js_set_key_cstr(stream_root.get(), "writable", writable_root.get());
    return stream_root.get();
}

static Item js_text_encoder_stream_transform(Item env_item, Item chunk,
                                             Item controller) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(5);
    Rooted<Item> encoder_root(roots, env[0]);
    Rooted<Item> chunk_root(roots, chunk);
    Rooted<Item> controller_root(roots, controller);
    Rooted<Item> encoded_root(roots,
        js_text_encoder_encode(encoder_root.get(), chunk_root.get()));
    Rooted<Item> enqueue_root(roots,
        js_get_key_cstr(controller_root.get(), "enqueue"));
    if (!js_is_callable(enqueue_root.get())) return make_js_undefined();
    Item args[] = {encoded_root.get()};
    return js_call_function(enqueue_root.get(), controller_root.get(), args, 1);
}

static Item js_text_decoder_stream_transform(Item env_item, Item chunk,
                                             Item controller) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    RootFrame roots(5);
    Rooted<Item> decoder_root(roots, env[0]);
    Rooted<Item> chunk_root(roots, chunk);
    Rooted<Item> controller_root(roots, controller);
    Rooted<Item> decoded_root(roots,
        js_text_decoder_decode(decoder_root.get(), chunk_root.get()));
    Rooted<Item> enqueue_root(roots,
        js_get_key_cstr(controller_root.get(), "enqueue"));
    if (!js_is_callable(enqueue_root.get())) return make_js_undefined();
    Item args[] = {decoded_root.get()};
    return js_call_function(enqueue_root.get(), controller_root.get(), args, 1);
}

extern "C" Item js_text_encoder_stream_new(void) {
    RootFrame roots(3);
    Rooted<Item> encoder_root(roots, js_text_encoder_new());
    Rooted<Item> transformer_root(roots, js_new_object());
    Item* env = js_alloc_env1(encoder_root.get());
    Rooted<Item> transform_root(roots, js_new_native_closure(
        js_text_encoder_stream_transform, 2, env, 1));
    js_set_key_cstr(transformer_root.get(), "transform", transform_root.get());
    return js_transform_stream_new(transformer_root.get());
}

extern "C" Item js_text_decoder_stream_new(Item encoding, Item options) {
    RootFrame roots(3);
    Rooted<Item> decoder_root(roots,
        js_text_decoder_new(encoding, options));
    Rooted<Item> transformer_root(roots, js_new_object());
    Item* env = js_alloc_env1(decoder_root.get());
    Rooted<Item> transform_root(roots, js_new_native_closure(
        js_text_decoder_stream_transform, 2, env, 1));
    js_set_key_cstr(transformer_root.get(), "transform", transform_root.get());
    return js_transform_stream_new(transformer_root.get());
}

static VMapVtable js_decompression_state_vtable = {
    nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, node_zlib_stream_free, nullptr,
};

static bool js_decompression_bytes(Item chunk, const char** data, int* length) {
    JsArrayBuffer* buffer = nullptr;
    if (js_is_typed_array(chunk)) {
        buffer = js_get_typed_array_ptr(chunk.map)->base.buffer;
    } else if (js_is_dataview(chunk)) {
        JsDataView* view = js_get_dataview_ptr(chunk);
        if (js_arraybuffer_view_is_out_of_bounds(view)) return false;
        buffer = view->buffer;
    } else if (js_is_arraybuffer(chunk)) {
        buffer = js_get_arraybuffer_ptr_item(chunk);
    }
    return buffer && !js_arraybuffer_shared(buffer) && !js_arraybuffer_detached(buffer) &&
        js_item_bytes(chunk, data, length);
}

static Item js_decompression_enqueue(Item controller, const NodeZlibBytes* decoded) {
    if (decoded->length == 0) return make_js_undefined();
    RootFrame roots(4);
    Rooted<Item> owner(roots, controller);
    Rooted<Item> buffer(roots, js_arraybuffer_from_bytes(decoded->data, decoded->length));
    JS_RETURN_IF_ERROR(buffer.get());
    Rooted<Item> bytes(roots, js_typed_array_new_from_buffer(JS_TYPED_UINT8, buffer.get(), 0, decoded->length));
    JS_RETURN_IF_ERROR(bytes.get());
    Rooted<Item> enqueue(roots, js_get_key_cstr(owner.get(), "enqueue"));
    Item args[] = {bytes.get()};
    return js_call_function(enqueue.get(), owner.get(), args, 1);
}

static Item js_decompression_run(Item owner, Item chunk, Item controller, bool final) {
    RootFrame roots(3);
    Rooted<Item> state(roots, owner), source(roots, chunk), destination(roots, controller);
    VMap* carrier = state.get().vmap;
    const char* input = nullptr;
    int length = 0;
    if (!carrier->data) return js_throw_type_error("DecompressionStream is closed or errored");
    if (!final && !js_decompression_bytes(source.get(), &input, &length)) {
        node_zlib_stream_free(carrier->data);
        carrier->data = nullptr;
        return js_throw_type_error("DecompressionStream requires a BufferSource");
    }
    NodeZlibBytes decoded;
    // The codec borrows the rooted source only until it returns native output bytes.
    bool success = node_zlib_stream_run(carrier->data, (const uint8_t*)input, length,
        final ? Z_FINISH : Z_NO_FLUSH, &decoded);
    if (final || !success) {
        node_zlib_stream_free(carrier->data);
        carrier->data = nullptr;
    }
    if (!success) return decoded.status == Z_MEM_ERROR ? ItemError
        : js_throw_type_error("Invalid or incomplete compressed data");
    Item output = js_decompression_enqueue(destination.get(), &decoded);
    node_zlib_bytes_free(&decoded);
    return output;
}

static Item js_decompression_transform(Item env_item, Item chunk, Item controller) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    return js_decompression_run(env[0], chunk, controller, false);
}

static Item js_decompression_flush(Item env_item, Item controller) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    return js_decompression_run(env[0], make_js_undefined(), controller, true);
}

static Item js_decompression_stream_new(Item format) {
    if (get_type_id(js_get_new_target()) != LMD_TYPE_FUNC)
        return js_throw_type_error("DecompressionStream requires new");
    RootFrame roots(7);
    Rooted<Item> name(roots, format);
    name.set(js_to_string(name.get()));
    JS_RETURN_IF_ERROR(name.get());
    String* value = name.get().get_string();
    static const struct { const char* name; NodeZlibCodecMode mode; int window_bits; } formats[] = {
        {"deflate", NODE_ZLIB_CODEC_INFLATE, MAX_WBITS},
        {"deflate-raw", NODE_ZLIB_CODEC_INFLATE_RAW, -MAX_WBITS},
        {"gzip", NODE_ZLIB_CODEC_GUNZIP, MAX_WBITS + 16},
    };
    const auto* selected = &formats[0];
    for (; selected != formats + sizeof(formats) / sizeof(formats[0]); ++selected) {
        size_t length = strlen(selected->name);
        if (value->len == length && memcmp(value->chars, selected->name, length) == 0) break;
    }
    if (selected == formats + sizeof(formats) / sizeof(formats[0]))
        return js_throw_type_error("Unsupported DecompressionStream format");
    Rooted<Item> prototype(roots, js_get_prototype_from_constructor_default(js_get_new_target(), JS_CLASS_OBJECT, -1));
    JS_RETURN_IF_ERROR(prototype.get());
    // The two transform callbacks share a precise GC owner for abandoned streams.
    Rooted<Item> state(roots, vmap_new());
    JS_RETURN_IF_ERROR(state.get());
    VMap* carrier = state.get().vmap;
    carrier->vtable = &js_decompression_state_vtable;
    if (!node_zlib_stream_init(selected->mode, selected->window_bits, Z_DEFAULT_COMPRESSION,
            8, Z_DEFAULT_STRATEGY, &carrier->data, nullptr, ZlibMemberPolicy::Single)) return ItemError;
    Rooted<Item> transformer(roots, js_new_object());
    JS_RETURN_IF_ERROR(transformer.get());
    Item* env = js_alloc_env1(state.get());
    if (!env) return ItemError;
    Rooted<Item> transform(roots, js_new_native_closure(js_decompression_transform, 2, env, 1));
    Rooted<Item> flush(roots, js_new_native_closure(js_decompression_flush, 1, env, 1));
    JS_RETURN_IF_ERROR(js_set_key_cstr(transformer.get(), "transform", transform.get()));
    JS_RETURN_IF_ERROR(js_set_key_cstr(transformer.get(), "flush", flush.get()));
    Rooted<Item> stream(roots, js_transform_stream_new(transformer.get()));
    JS_RETURN_IF_ERROR(stream.get());
    js_set_prototype(stream.get(), prototype.get());
    return stream.get();
}
