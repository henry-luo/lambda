// Object and Reflect share JS own-property, receiver, enumeration and integrity rules.
// js_props owns slot resolution and normalization. Lambda owns packed field storage.
#include "js_runtime.h"
#include "js_props.h"
#include "js_property_attrs.h"
#include "js_class.h"
#include "js_object_meta.h"
#include "js_coerce.h"
#include "js_typed_array.h"
#include "js_error_codes.h"
#include "js_runtime_state.hpp"
#include "js_runtime_internal.hpp"
#include "js_function.hpp"
#include "js_builtin_catalog.hpp"
#include "js_state_guards.h"
#include "js_realm.hpp"
#include "js_host_hooks.h"
#include "js_host_globals.hpp"
#include "js_exec_profile.h"
#include "../jube/jube_interface.h"
#include "lib/alloca.h"
#include "mir/js_mir_dynamic.h"
#include "../lambda.hpp"
#include "lambda/core/name_pool.hpp"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/heap_api.h"
#include "lib/hashmap_helpers.h"
#include "lib/log.h"
#include "lib/mem.h"
#include "lib/str.h"
#include "lib/utf.h"
#include <cmath>

static bool js_string_exotic_index_in_range(Item obj, String* key);

#define js_reflect_define_property_mode (js_runtime_state.operations.reflect_define_property_mode)
#define js_reflect_define_property_failed (js_runtime_state.operations.reflect_define_property_failed)

static bool js_define_property_has_existing_own(Item obj, Item key) {
    if (it2b(js_has_own_property(obj, key))) return true;
    Item existing_desc = js_object_get_own_property_descriptor(obj, key);
    if (item_is_error(existing_desc)) return false;
    return get_type_id(existing_desc) == LMD_TYPE_MAP;
}

static Item js_defprop_get_internal_state(Item obj, const char* key, int keylen, bool* found);
static bool js_property_key_to_public_symbol(Item key, Item* out_symbol);
static void js_collect_own_symbol_keys_from_map(Item result, Map* map);

static Item js_map_own_string_keys(Item object, bool enumerable_only);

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
    if (!js_ta_numeric_index_valid(obj, numeric_index, is_negative_zero, &idx)) {
        return false;
    }
    if (!js_pd_allows_typed_index(&pd)) return false;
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
JS_FORWARD_STATIC_EXPRESSION(bool, js_regexp_virtual_prop_name, (const char* name, int len), ((len == 6 && (strncmp(name, "source", 6) == 0 || strncmp(name, "global", 6) == 0 || strncmp(name, "dotAll", 6) == 0 || strncmp(name, "sticky", 6) == 0)) || (len == 5 && strncmp(name, "flags", 5) == 0) || (len == 10 && strncmp(name, "ignoreCase", 10) == 0) || (len == 9 && strncmp(name, "multiline", 9) == 0) || (len == 7 && strncmp(name, "unicode", 7) == 0) || (len == 11 && strncmp(name, "unicodeSets", 11) == 0)))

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
            if (!js_ta_numeric_index_valid(obj, numeric_index, is_negative_zero, &idx)) {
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
        uint32_t idx = 0;
        bool indexed = js_property_key_to_array_index(key, &idx);
        if (get_type_id(key) == LMD_TYPE_STRING) {
            String* sk = it2s(key);
            // Also check "length" for arrays
            if (sk && sk->len == 6 && strncmp(sk->chars, "length", 6) == 0) {
                return (Item){.item = b2it(true)};
            }
        }
        Array* arr = object.array;
        // The owned tail is not part of the JS indexed-element range.
        if (indexed && idx < arr->length && idx < container_dense_capacity(arr)) {
            // v25: check for deleted sentinel (array hole) — fall through to prototype
            if (arr->items[idx].item != JS_DELETED_SENTINEL_VAL) {
                return (Item){.item = b2it(true)};
            }
            // hole — fall through to prototype chain check
        }
        // Check companion map for own properties (e.g. arguments overflow)
        if (indexed && js_array_has_props(arr)) {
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
        if (indexed) {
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
        JsFunction* fn = (JsFunction*)ctor_fn.function;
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
        JsFunction* cfn = (JsFunction*)ctor_fn.function;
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
    if (js_is_bigint_egress(object)) {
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
        JsFunction* intrinsic_fn = (JsFunction*)object.function;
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
        if (intrinsic_fn->flags & JS_FUNC_FLAG_GENERATOR)
            return js_get_generator_function_prototype((intrinsic_fn->flags & JS_FUNC_FLAG_ASYNC_GEN) != 0);
        if (intrinsic_fn->flags & JS_FUNC_FLAG_ASYNC) return js_get_async_function_prototype();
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


extern "C" Item js_reflect_construct(Item target, Item args_array, Item new_target) {
    if (!js_has_construct_capability(target)) {
        return js_throw_type_error("target is not a constructor");
    }
    if (!js_has_construct_capability(new_target)) {
        return js_throw_type_error("newTarget is not a constructor");
    }
    // D7.2.2: Reflect.construct is only an operand producer. Proxy, bound,
    // class-map, intrinsic validation, prototype selection, and new.target
    // substitution all belong to the target's stored construct capability.
    return js_construct_array_like(target, args_array, new_target);
}
// Forward declaration; defined later in this file.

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
                uint32_t parsed = 0;
                if (js_property_name_to_array_index(ks->chars, (int)ks->len, &parsed)) {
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
                if (js_property_name_to_array_index(ks->chars, (int)ks->len, NULL)) continue;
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

static Map* js_array_props_map(Array* arr);



// ES spec: built-in constructor's `prototype` data property is non-writable,
// non-enumerable, non-configurable. This helper is consulted by both
// js_object_get_own_property_descriptor (descriptor synthesis) and
// js_set_key_default (to silently reject writes to a non-writable prototype).
extern "C" bool js_func_is_builtin_ctor(Item fn) {
    if (get_type_id(fn) != LMD_TYPE_FUNC) return false;
    JsFunction* efn = (JsFunction*)fn.function;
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
            uint32_t index = 0;
            bool is_index = js_property_name_to_array_index(name, name_len, &index);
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
static void js_defprop_set_internal_state(Item obj, Item key, Item value) {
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
        descriptor_root, descriptor);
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
        uint32_t arg_index = 0;
        if (str_name && js_property_name_to_array_index(str_name->chars, (int)str_name->len, &arg_index) && arg_index < obj.array->length) {
            argument_unmap_index = arg_index;
            argument_unmap_value = js_get_key_default(obj, name);
            have_argument_unmap_value = !item_is_error(argument_unmap_value);
        }
    }

    // the storage helper returns completion status. Object.defineProperty returns its target.
    JS_RETURN_IF_ERROR(js_validate_and_apply_property_descriptor(object_root.get(),
        name_root.get(), descriptor_root.get(), regexp_virtual_define));
    obj = object_root.get();
    name = name_root.get();
    descriptor = descriptor_root.get();
    if (regexp_virtual_define && regexp_define_name) {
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
    if (get_type_id(obj) == LMD_TYPE_ARRAY && obj.array->is_js_arguments == 1 &&
        js_array_has_props(obj.array) && get_type_id(name) == LMD_TYPE_STRING && get_type_id(descriptor) == LMD_TYPE_MAP) {
        String* str_name = it2s(name);
        uint32_t arg_index = 0;
        if (str_name && js_property_name_to_array_index(str_name->chars, (int)str_name->len, &arg_index) && arg_index < obj.array->length) {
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
    return object_root.get();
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
        JsFunction* fn_props = (JsFunction*)object.function;
        js_function_materialize_all_lazy_metadata_properties(
            object_root.get());
        fn_props = (JsFunction*)object_root.get().function;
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
        if (!skip && !js_property_name_to_array_index(name, name_len, NULL) &&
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
            uint32_t index = 0;
            if (js_property_name_to_array_index(name, name_len, &index)) {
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
            js_property_name_to_array_index(name, name_len, NULL) ||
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
        JsFunction* fn_props = (JsFunction*)object.function;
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
                                uint32_t idx = 0;
                                if (!js_property_name_to_array_index(s, len, &idx) || (int64_t)idx >= slen) {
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
                uint32_t num_idx = 0;
                if (!js_property_name_to_array_index(s, slen, &num_idx) || (int64_t)num_idx >= ta_len) {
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
                            uint32_t idx = 0;
                            if (js_property_name_to_array_index(s, len, &idx) && idx_count < idx_cap) {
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
        JsFunction* fn_props = (JsFunction*)object_value.function;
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
        return Item{.item = b2it(collection_numbers_equal(l, r, true))};
    }

    // Fall back to strict equality for non-numeric types
    return js_strict_equal(left, right);
}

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
        JsFunction* fn = (JsFunction*)obj.function;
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
        JsFunction* fn = (JsFunction*)obj.function;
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
    JsFunction* fn = (JsFunction*)obj.function;
    if (fn && (fn->flags & JS_FUNC_FLAG_LAZY_METADATA) != 0) {
        // A tombstone can later be re-added, so it needs the same prefix as an
        // eagerly finalized function before it changes ordinary key order.
        js_function_materialize_all_lazy_metadata_properties(obj);
        fn = (JsFunction*)obj.function;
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
    uint32_t idx = 0;
    if (js_property_key_to_array_index(key, &idx) && idx < arr->length) {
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
