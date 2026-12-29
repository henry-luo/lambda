// js_props.cpp — ECMAScript ordinary property operations.
// [[Get]], [[Set]], [[Delete]], and [[HasProperty]] share these kernels so
// accessor and tombstone invariants are enforced at one boundary.

#include "js_props.h"
#include "js_runtime.h"
#include "js_exec_profile.h"
#include "js_property_attrs.h"
#include "js_function.hpp"
#include "js_state_guards.h"
#include "../lambda.hpp"
#include "js_runtime_state.hpp"
#include "js_runtime_internal.hpp"
#include "js_host_hooks.h"
#include "js_typed_array.h"
#include "../lambda-data.hpp"
#include "lambda/core/name_pool.hpp"
#include "../runtime/lambda-root-frame.hpp"
#include <math.h>

extern String* heap_create_name(const char* name, size_t len);
extern "C" NameId js_symbol_name_id(Item sym);

// js_runtime.cpp internals we need. Public header counterparts:
//   js_map_shape_lookup_ext   — js_runtime.h
//   js_call_function      — js_runtime.h
//   js_throw_type_error   — js_runtime.h
//   js_find_shape_entry   — js_property_attrs.h
//   js_shape_entry_accessor_pair, jspd_is_accessor — js_property_attrs.h (inline)
//
// Item helpers (encoding-private to js_runtime.cpp at present): replicate the
// constants we need here. Keep these in lockstep with js_runtime.cpp:188 and
// the Item value layout — these are stable ABI.
#ifndef JS_DELETED_SENTINEL_VAL
#  include "lambda/lambda.h"
#endif

JS_FORWARD_STATIC_EXPRESSION(bool, js_props_is_deleted_sentinel, (Item v),
    v.item == JS_DELETED_SENTINEL_VAL)

JS_FORWARD_STATIC_EXPRESSION(bool, js_props_is_array, (Item object),
    get_type_id(object) == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(object))

static inline Item js_props_undefined() {
    return (Item){.item = ITEM_JS_UNDEFINED};
}

JS_FORWARD_STATIC_EXPRESSION(bool, js_props_key_is_symbol, (Item key),
    get_type_id(key) == LMD_TYPE_SYMBOL && key.get_safe_symbol() &&
        key.get_safe_symbol()->kind != SYMBOL_LAMBDA_NAME)

extern "C" bool js_property_name_to_array_index(const char* name,
                                                   int name_len,
                                                   uint32_t* out_index) {
    // An index-only query need not hash a nonnumeric field name.
    if (!name || name_len <= 0 || name_len > 10 || (unsigned)(name[0] - '0') > 9) return false;
    NameClassification classification = name_classify_ordinary(
        name, (size_t)name_len);
    if (classification.array_index == NAME_ARRAY_INDEX_NONE) return false;
    if (out_index) *out_index = classification.array_index;
    return true;
}

extern "C" bool js_property_key_to_array_index(Item key,
                                                  uint32_t* out_index) {
    TypeId type = get_type_id(key);
    if (type == LMD_TYPE_STRING) {
        String* string_key = it2s(key);
        return string_key && js_property_name_to_array_index(
            string_key->chars, (int)string_key->len, out_index);
    }
    if (type == LMD_TYPE_INT) {
        int64_t index = it2i(key);
        if (index < 0 || index > (int64_t)JS_PROPERTY_INDEX_MAX) return false;
        if (out_index) *out_index = (uint32_t)index;
        return true;
    }
    if (type == LMD_TYPE_INT64) {
        int64_t index = it2l(key);
        if (index < 0 || index > (int64_t)JS_PROPERTY_INDEX_MAX) return false;
        if (out_index) *out_index = (uint32_t)index;
        return true;
    }
    if (type == LMD_TYPE_FLOAT) {
        double index = it2d(key);
        if (!isfinite(index) || index < 0.0 || floor(index) != index ||
                index > (double)JS_PROPERTY_INDEX_MAX) return false;
        uint32_t result = (uint32_t)index;
        if ((double)result != index) return false;
        if (out_index) *out_index = result;
        return true;
    }
    return false;
}

extern "C" bool js_property_lane_from_key(Item key,
                                             JsPropertyLane* out_lane) {
    if (!out_lane) return false;
    *out_lane = 0;
    uint32_t index = 0;
    if (js_property_key_to_array_index(key, &index)) {
        *out_lane = js_property_lane_from_index(index);
        return true;
    }
    NameId name_id = NAME_ID_NONE;
    if (js_props_key_is_symbol(key)) {
        name_id = js_symbol_name_id(key);
    } else if (get_type_id(key) == LMD_TYPE_STRING) {
        String* string_key = it2s(key);
        name_id = string_key ? property_key_id(string_key) : NAME_ID_NONE;
    }
    if (name_id == NAME_ID_NONE) return false;
    *out_lane = js_property_lane_from_name_id(name_id);
    return true;
}

extern "C" JsPropertyLane js_property_lane_for_canonical_key(Item key) {
    JsPropertyLane lane = 0;
    return js_property_lane_from_key(key, &lane) ? lane : 0;
}

extern "C" Item js_property_key_from_lane(JsPropertyLane lane) {
    if (!js_property_lane_is_valid(lane)) return ItemNull;
    if (js_property_lane_is_index(lane)) {
        return (Item){.item = i2it((int64_t)js_property_lane_payload(lane))};
    }
    NameRef name = name_pool_resolve_id(context ? context->name_pool : NULL,
                                        (NameId)js_property_lane_payload(lane));
    return name ? (Item){.item = s2it(name)} : ItemNull;
}

extern "C" Item js_property_index_key(int64_t index) {
    if (index < 0 || index > (int64_t)JS_PROPERTY_INDEX_MAX) return ItemError;
    return (Item){.item = i2it(index)};
}

extern "C" String* js_property_index_name(int64_t index) {
    Item key = js_property_index_key(index);
    if (item_is_error(key)) return NULL;
    Item property_key = js_to_property_key(key);
    return item_is_error(property_key) || get_type_id(property_key) != LMD_TYPE_STRING
        ? NULL : it2s(property_key);
}

extern "C" const char* js_property_index_chars(int64_t index, int* out_len) {
    String* name = js_property_index_name(index);
    if (out_len) *out_len = name ? (int)name->len : 0;
    return name ? name->chars : NULL;
}

// 2-arg heap_create_name lives in transpiler.hpp (defined in lambda-mem.cpp);
// forward-declare here so the kernels below can build name keys.

// Debug-only property-storage invariants. Empty-string keys are valid.
#ifndef NDEBUG
#  include <cassert>
#  define JS_PROPS_ASSERT_KEY(name, len)      assert((name) != NULL && (len) >= 0)
#  define JS_PROPS_ASSERT_NOT_DEL_ACCESSOR(slot, se) \
       assert(!(js_props_is_deleted_sentinel(slot) && (se) && jspd_is_accessor(se)))
#  define JS_PROPS_ASSERT_ACCESSOR_PAIR(slot, se) \
       assert(!((se) && jspd_is_accessor(se)) || \
              js_shape_entry_accessor_pair(se) != NULL)
#else
#  define JS_PROPS_ASSERT_KEY(name, len)            ((void)0)
#  define JS_PROPS_ASSERT_NOT_DEL_ACCESSOR(slot, se) ((void)0)
#  define JS_PROPS_ASSERT_ACCESSOR_PAIR(slot, se)    ((void)0)
#endif

static Map* js_props_storage_map_fallback(Item object);

// D3.1.1: an object is element-shaped, so it has no valid Map* view. Callers
// need only the packed buffer and its capacity, so those are returned directly;
// returning `object.map` for an object read its `items` pointer as `type` and
// made private-field Set miss the actual slot.
static bool js_props_storage(Item object, void** out_data, int* out_cap) {
    TypeId t = get_type_id(object);
    if (out_data) *out_data = NULL;
    if (out_cap) *out_cap = 0;
    if (t == LMD_TYPE_MAP) {
        if (out_data) *out_data = lambda_attr_data(t, object.map);
        if (out_cap) {
            *out_cap = is_element_family_type_id(t)
                ? object.element->data_cap : object.map->data_cap;
        }
        return lambda_attr_shape(t, object.map) != NULL;
    }
    Map* fallback = js_props_storage_map_fallback(object);
    if (!fallback) return false;
    if (out_data) *out_data = fallback->data;
    if (out_cap) *out_cap = fallback->data_cap;
    return true;
}

static Map* js_props_storage_map_fallback(Item object) {
    TypeId t = get_type_id(object);
    if (t == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(object)) {
        Array* arr = object.array;
        return js_array_props(arr);
    }
    if (t == LMD_TYPE_FUNC) {
        JsFunction* fn = (JsFunction*)object.function;
        if (!fn || fn->properties_map.item == 0) return NULL;
        if (get_type_id(fn->properties_map) != LMD_TYPE_MAP) return NULL;
        return fn->properties_map.map;
    }
    return NULL;
}

extern "C" Item js_read_resolved_data(void* data, ShapeEntry* field) {
    Item value = map_shape_field_to_item(data, field);
    if (value.item != ITEM_JS_LAZY_GLOBAL_SENTINEL && field->key_kind == NAME_KEY_STRING &&
            field->byte_offset >= 0 && !(field->flags & JSPD_IS_ACCESSOR))
        js_opt_trace_record(JS_OPT_NAMED_FAST_HIT, JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
    return value;
}

extern "C" bool js_store_resolved_data(Map* map, Item name, ShapeEntry* field,
        Item value, bool preserve_storage, bool notify) {
    if (get_type_id(value) == LMD_TYPE_ERROR) return false;
    void* previous = map->type;
    TypeMap* shape = (TypeMap*)map->type;
    if (!field && map->is_heap && shape && !shape->js_meta && shape->is_private_clone &&
            !typemap_verified_contract(shape) && !typemap_hash_lookup_key(shape, name.get_string())) {
        // JS private shapes have one receiver; keep bounded-tree fallback growth linear (D3.4.3).
        Input* owner = runtime_shape_tree();
        if (!owner) return false;
        int64_t length = shape->length;
        map_put_heap(map, name.get_string(), value, owner);
        if (((TypeMap*)map->type)->length != length + 1) return false;
    } else if (!map_shape_set_resolved(map, name.get_string(), field, value, preserve_storage)) return false;
    if (field && map->type == previous && field->key_kind == NAME_KEY_STRING &&
            field->byte_offset >= 0 && !(field->flags & JSPD_IS_ACCESSOR))
        js_opt_trace_record(JS_OPT_NAMED_FAST_HIT, JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
    // The ordinary Set owner publishes after synchronizing module cells.
    // Packed callers have no such bridge. Notification can change the shape.
    if (notify) js_note_event_handler_property_set(Item{.map = map}, name, value);
    return true;
}
// A slot with no live lane needs the owner-specific dictionary or exotic
// algorithm. Never pass its offset to Lambda's packed-field reader.
static JsShapeSlotStatus js_resolved_shape_slot(Item object, ShapeEntry* se,
        Item* out_slot, bool* out_borrowed) {
    if (!se) return JS_SHAPE_SLOT_ABSENT;
    if (jspd_is_deleted(se)) return JS_SHAPE_SLOT_DELETED;
    if (jspd_is_accessor(se)) return JS_SHAPE_SLOT_ACCESSOR;
    void* data = NULL;
    int capacity = 0;
    if (!js_props_storage(object, &data, &capacity) || !data ||
            !shape_entry_storage_fits_data(se, capacity)) return JS_SHAPE_SLOT_DEFER;
    // Preallocated constructor storage becomes visible at its first assignment.
    if (get_type_id(object) == LMD_TYPE_MAP && map_ctor_offset_is_reserved(object.map, se->byte_offset))
        return JS_SHAPE_SLOT_ABSENT;
    Item slot = js_read_resolved_data(data, se);
    if (out_slot) *out_slot = slot;
    if (js_props_is_deleted_sentinel(slot)) return JS_SHAPE_SLOT_DELETED;
    if (out_borrowed) *out_borrowed = lambda_item_uses_scalar_home(slot);
    return JS_SHAPE_SLOT_DATA;
}

static JsShapeSlotStatus js_own_shape_slot_status_impl(Item object,
        const char* name, int name_len, NameId name_id, bool allow_ext,
        Item* out_slot, ShapeEntry** out_se, bool* out_borrowed) {
    if (name_id == NAME_ID_NONE) JS_PROPS_ASSERT_KEY(name, name_len);
    if (out_slot) *out_slot = ItemNull;
    if (out_se) *out_se = NULL;
    if (out_borrowed) *out_borrowed = false;

    ShapeEntry* se = name_id != NAME_ID_NONE
        ? js_find_shape_entry_name_id(object, name_id)
        : js_find_shape_entry(object, name, name_len);
    if (out_se) *out_se = se;

    JsShapeSlotStatus status = js_resolved_shape_slot(object, se, out_slot, out_borrowed);
    if (se && status != JS_SHAPE_SLOT_DEFER) return status;
    if (!allow_ext || !name) return JS_SHAPE_SLOT_ABSENT;
    // The extension table is a Map-only structure; a nominal Lambda object has
    // a fixed declared shape and no JS extension slots, and is element-shaped
    // so it has no Map* view at all (D3.1.1).
    if (get_type_id(object) != LMD_TYPE_MAP) return JS_SHAPE_SLOT_ABSENT;
    bool found = false;
    Item slot = js_map_shape_lookup_ext(object.map, name, name_len, &found);
    if (out_slot) *out_slot = slot;

    if (!found) return JS_SHAPE_SLOT_ABSENT;
    if (js_props_is_deleted_sentinel(slot)) return JS_SHAPE_SLOT_DELETED;
    return JS_SHAPE_SLOT_DATA;
}

extern "C" JsShapeSlotStatus js_own_shape_slot_status(Item object,
        const char* name, int name_len, Item* out_slot, ShapeEntry** out_se) {
    return js_own_shape_slot_status_impl(object, name, name_len,
        NAME_ID_NONE, true, out_slot, out_se, NULL);
}

extern "C" JsShapeSlotStatus js_own_shape_slot_status_name_id(Item object,
        NameId name_id, Item* out_slot, ShapeEntry** out_se) {
    if (name_id == NAME_ID_NONE) return JS_SHAPE_SLOT_ABSENT;
    NameRef key = name_pool_resolve_id(context ? context->name_pool : NULL,
        name_id);
    bool allow_ext = key && property_key_kind(key) == NAME_KEY_STRING;
    return js_own_shape_slot_status_impl(object,
        allow_ext ? key->chars : NULL, allow_ext ? (int)key->len : 0,
        name_id, allow_ext, out_slot, out_se, NULL);
}

JS_FORWARD_RETURN(JsShapeSlotStatus, js_own_shape_slot_status_key, (Item object, Item key, Item* out_slot, ShapeEntry** out_se), js_own_shape_slot_status_key_ex, (object, key, out_slot, out_se, NULL))

extern "C" JsShapeSlotStatus js_own_shape_slot_status_key_ex(Item object, Item key,
        Item* out_slot, ShapeEntry** out_se, bool* out_borrowed) {
    if (out_borrowed) *out_borrowed = false;
    TypeId type = get_type_id(key);
    if (js_props_key_is_symbol(key)) {
        return js_own_shape_slot_status_name_id(object, js_symbol_name_id(key),
            out_slot, out_se);
    }
    if (type != LMD_TYPE_STRING) {
        if (out_slot) *out_slot = ItemNull;
        if (out_se) *out_se = NULL;
        return JS_SHAPE_SLOT_ABSENT;
    }
    String* name = it2s(key);
    if (!name) return JS_SHAPE_SLOT_ABSENT;
    NameId name_id = name && string_is_pooled(name) ? name_ref_id(name)
        : NAME_ID_NONE;
    // Preserve the legacy extension-map allowance for pooled NameIds.  A
    // pooled key may move from the primary shape to the extension map after a
    // shape transition; disabling that probe loses valid properties.
    if (name_id != NAME_ID_NONE) {
        NameRef resolved = name_pool_resolve_id(context ? context->name_pool : NULL,
            name_id);
        bool allow_ext = resolved && property_key_kind(resolved) == NAME_KEY_STRING;
        return js_own_shape_slot_status_impl(object,
            allow_ext ? resolved->chars : NULL,
            allow_ext ? (int)resolved->len : 0, name_id, allow_ext,
            out_slot, out_se, out_borrowed);
    }
    return js_own_shape_slot_status_impl(object, name->chars, (int)name->len,
        NAME_ID_NONE, true, out_slot, out_se, out_borrowed);
}

extern "C" bool js_canonicalize_property_string(Item key, Item* out_key) {
    if (out_key) *out_key = key;
    if (get_type_id(key) != LMD_TYPE_STRING) return true;
    String* string_key = it2s(key);
    if (!string_key || property_key_id(string_key) != NAME_ID_NONE) return true;
    NameRef canonical_key = heap_create_name(string_key->chars, string_key->len);
    if (!canonical_key) return false;
    if (out_key) *out_key = (Item){.item = s2it(canonical_key)};
    return true;
}

extern "C" JsOwnGetStatus js_ordinary_get_own_ex(Item object, Item key,
        Item Receiver, Item* out_value, bool* out_borrowed) {
    JS_ROOTS(roots, object_root, object, key_root, key, receiver_root, Receiver);
    object = object_root.get();
    key = key_root.get();
    Receiver = receiver_root.get();

    if (out_borrowed) *out_borrowed = false;
    // this is the shared property-key boundary for direct and generic gets.
    // parser/Input STRING records are pooled but not runtime-canonical, so
    // canonicalize by bytes before resolving the shape's NameId.  The
    // canonicalization allocates and may collect, so keep all incoming values
    // rooted across it.
    TypeId kt = key._type_id;
    if (kt == LMD_TYPE_STRING && !js_canonicalize_property_string(key, &key)) {
        return JS_OWN_NOT_FOUND;
    }
    // retained dataset views read their owner's current attributes, not snapshot slots.
    Item dataset_value = ItemNull;
    if (js_dataset_property_via_api(object_root.get(), key, ItemNull, false, &dataset_value)) {
        if (dataset_value.item == ITEM_JS_UNDEFINED) return JS_OWN_NOT_FOUND;
        *out_value = dataset_value;
        return JS_OWN_READY;
    }
    // String and JS Symbol keys use the central shape/slot status helper so MAP
    // storage, FUNC properties_map storage, and ARRAY companion-map storage
    // share the same deleted/accessor rules.
    if (kt == LMD_TYPE_STRING || js_props_key_is_symbol(key)) {
        String* string_key = kt == LMD_TYPE_STRING ? it2s(key) : NULL;
        const char* kc = string_key ? string_key->chars : NULL;
        int kl = string_key ? (int)string_key->len : 0;
        Item slot = ItemNull;
        ShapeEntry* se = NULL;
        JsShapeSlotStatus status = js_own_shape_slot_status_key_ex(object, key,
            &slot, &se, out_borrowed);
        if (status == JS_SHAPE_SLOT_ABSENT) return JS_OWN_NOT_FOUND;
        if (status == JS_SHAPE_SLOT_DELETED) return JS_OWN_DELETED;
        if (status == JS_SHAPE_SLOT_ACCESSOR) {
            JsAccessorPair* pair = js_shape_entry_accessor_pair(se);
            if (pair && pair->getter.item != ItemNull.item) {
                Item this_val = (Receiver.item ? Receiver : object);
                Item getter_result = js_call_accessor_getter(pair->getter, this_val);
                *out_value = getter_result;
                return JS_OWN_READY;
            }
            // Setter-only accessor:
            //  - private field (#x): TypeError per ES §PrivateFieldGet.
            //  - public         : returns undefined per ES §9.1.8.1.
            String* property_key = get_type_id(key) == LMD_TYPE_STRING ? it2s(key) : NULL;
            if (property_key && property_key_requires_identity(property_key) &&
                property_key_kind(property_key) == NAME_KEY_PRIVATE) {
                char msg[256];
                snprintf(msg, sizeof(msg),
                         "'%.*s' was defined without a getter",
                         kl, kc);
                *out_value = js_throw_type_error(msg);
                return JS_OWN_READY;
            }
            *out_value = js_props_undefined();
            return JS_OWN_READY;
        }
        *out_value = slot;
        return JS_OWN_READY;
    }

    Map* m = object.map;
    Item slot = map_get(m, key);
    bool own_found = (slot.item != ItemNull.item);
    if (!own_found) return JS_OWN_NOT_FOUND;
    if (js_props_is_deleted_sentinel(slot)) return JS_OWN_DELETED;
    *out_value = slot;
    return JS_OWN_READY;
}

JS_FORWARD_RETURN(JsOwnGetStatus, js_ordinary_get_own,
    (Item object, Item key, Item Receiver, Item* out_value), js_ordinary_get_own_ex,
    (object, key, Receiver, out_value, NULL))

// External: defined in js_property_attrs.cpp; walks own + proto chain looking
// for an IS_ACCESSOR pair under `name`. Returns nullptr if no own/inherited
// accessor pair is found, or terminates early at an own data property.
extern "C" JsAccessorPair* js_find_accessor_pair_inheritable(Item obj,
                                                              const char* name,
                                                              int name_len);
static JsSetterDispatchResult js_setter_dispatch_result(
        JsSetterDispatchStatus status, Item error_lane) {
    return {status, error_lane};
}

static JsSetterDispatchResult js_dispatch_accessor_setter(Item object,
                                                          JsAccessorPair* ap,
                                                          Item value,
                                                          Item Receiver) {
    if (!ap) return js_setter_dispatch_result(JS_SET_NOT_FOUND, ItemNull);

    if (ap->setter.item != ItemNull.item && js_is_callable(ap->setter)) {
        Item args[1] = { value };
        Item this_val = (Receiver.item ? Receiver : object);
        Item setter_result = js_call_function(ap->setter, this_val, args, 1);
        if (item_is_error(setter_result)) {
            return js_setter_dispatch_result(JS_SET_DISPATCH_ERROR, setter_result);
        }
        return js_setter_dispatch_result(JS_SET_DISPATCHED, ItemNull);
    }
    return js_setter_dispatch_result(JS_SET_NO_SETTER, ItemNull);
}

JS_FORWARD_RETURN(JsSetterDispatchResult, js_ordinary_set_via_accessor,
    (Item object, const char* name, int name_len, Item value, Item Receiver),
    js_dispatch_accessor_setter,
    (object, js_find_accessor_pair_inheritable(object, name, name_len), value, Receiver))
JS_FORWARD_RETURN(JsSetterDispatchResult, js_ordinary_set_via_accessor_name_id,
    (Item object, NameId name_id, Item value, Item Receiver), js_dispatch_accessor_setter,
    (object, js_find_accessor_pair_inheritable_name_id(object, name_id), value, Receiver))

extern "C" JsOwnDescKind js_ordinary_get_own_descriptor(Item object,
                                                         const char* name,
                                                         int name_len,
                                                         JsAccessorPair** out_pair,
                                                         Item* out_value) {
    JS_PROPS_ASSERT_KEY(name, name_len);
    if (out_pair) *out_pair = NULL;
    Item slot = ItemNull;
    ShapeEntry* se = NULL;
    JsShapeSlotStatus status = js_own_shape_slot_status(object, name, name_len, &slot, &se);
    if (status == JS_SHAPE_SLOT_ABSENT) return JS_DESC_NONE;
    if (status == JS_SHAPE_SLOT_DELETED) return JS_DESC_DELETED;
    JS_PROPS_ASSERT_NOT_DEL_ACCESSOR(slot, se);
    JS_PROPS_ASSERT_ACCESSOR_PAIR(slot, se);
    if (status == JS_SHAPE_SLOT_ACCESSOR) {
        JsAccessorPair* pair = js_shape_entry_accessor_pair(se);
        if (pair) {
            if (out_pair) *out_pair = pair;
            return JS_DESC_ACCESSOR;
        }
        // Shape says accessor but has no cell — treat as data
        // (defensive; should not happen with intact invariants).
    }
    if (out_value) *out_value = slot;
    return JS_DESC_DATA;
}

// Own HasProperty for Map, Function, and Array companion storage.
extern "C" bool js_ordinary_has_own(Item object, const char* name, int name_len) {
    JS_PROPS_ASSERT_KEY(name, name_len);
    JsShapeSlotStatus status = js_own_shape_slot_status(object, name, name_len, NULL, NULL);
    return status == JS_SHAPE_SLOT_DATA || status == JS_SHAPE_SLOT_ACCESSOR;
}

// Tri-state own-slot status; see the header for the caller contract.

// Ordinary HasProperty; proxy and builtin fallbacks stay with their callers.
extern "C" bool js_ordinary_has_property(Item object, const char* name, int name_len) {
    JS_PROPS_ASSERT_KEY(name, name_len);
    Item cur = object;
    int depth = 0;
    while (cur.item != ItemNull.item && get_type_id(cur) == LMD_TYPE_MAP && depth < 32) {
        if (js_ordinary_has_own(cur, name, name_len)) return true;
        cur = js_get_prototype_of(cur);
        depth++;
    }
    return false;
}

extern "C" bool js_shape_mark_deleted_own(Item object, const char* name, int name_len,
                                           bool create_if_missing) {
    JS_PROPS_ASSERT_KEY(name, name_len);
    ShapeEntry* se = js_find_shape_entry(object, name, name_len);
    if (!se && create_if_missing) {
        Item key = js_name_item(name, (size_t)name_len);
        {
            js_define_own_key_storage(object, key, js_props_undefined());
        }
        se = js_find_shape_entry(object, name, name_len);
    }
    if (!se) return false;
    js_shape_entry_update_flags(object, name, name_len, 0,
        (uint8_t)(JSPD_NON_WRITABLE | JSPD_NON_ENUMERABLE | JSPD_NON_CONFIGURABLE));
    js_shape_entry_set_deleted(object, name, name_len, /*is_deleted=*/true);
    return true;
}

// Ordinary Map own-property delete.
extern "C" bool js_ordinary_delete(Item object, const char* name, int name_len) {
    JS_PROPS_ASSERT_KEY(name, name_len);
    if (get_type_id(object) != LMD_TYPE_MAP) return true;
    Map* m = object.map;
    Item slot = ItemNull;
    ShapeEntry* se = NULL;
    JsShapeSlotStatus status = js_own_shape_slot_status(object, name, name_len, &slot, &se);
    // Absent or tombstoned: per spec, delete of non-existent property succeeds.
    if (status == JS_SHAPE_SLOT_ABSENT || status == JS_SHAPE_SLOT_DELETED) return true;

    // Non-configurable check (shape-flag-first via existing helper).
    JS_PROPS_ASSERT_NOT_DEL_ACCESSOR(slot, se);
    JS_PROPS_ASSERT_ACCESSOR_PAIR(slot, se);
    if (!js_props_query_configurable(m, se, name, name_len)) return false;

    return js_shape_mark_deleted_own(object, name, name_len, /*create_if_missing=*/false);
}

// Synthesize descriptor from (obj, storage_map). `obj` is used for shape
// lookup (which delegates to obj.function for FUNC objects); `m` is the
// underlying Map* used for slot reads. For LMD_TYPE_MAP these are the same;
// for LMD_TYPE_FUNC, `m` is fn->properties_map.map.
static bool js_props_desc_from_shape_slot(JsShapeSlotStatus status, Item slot,
                                          ShapeEntry* se,
                                          JsPropertyDescriptor* out) {
    if (status == JS_SHAPE_SLOT_ABSENT || status == JS_SHAPE_SLOT_DELETED) return false;

    if (status == JS_SHAPE_SLOT_ACCESSOR) {
        JsAccessorPair* pair = js_shape_entry_accessor_pair(se);
        if (pair) {
            out->flags |= JS_PD_HAS_GET;
            out->getter = (pair->getter.item != ItemNull.item)
                            ? pair->getter : js_props_undefined();
            out->flags |= JS_PD_HAS_SET;
            out->setter = (pair->setter.item != ItemNull.item)
                            ? pair->setter : js_props_undefined();
        }
        out->flags |= JS_PD_HAS_ENUMERABLE | JS_PD_HAS_CONFIGURABLE;
        if (jspd_is_enumerable(se))   out->flags |= JS_PD_ENUMERABLE;
        if (jspd_is_configurable(se)) out->flags2 |= 0x01u;
        return true;
    }

    // Phase-5D: legacy __get_X/__set_X probe removed. IS_ACCESSOR own-path
    // above is the sole accessor-detection path. Producers no longer create
    // these magic-key markers (Phase 4 intercept routes them to JsAccessorPair).

    out->flags |= JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE
                | JS_PD_HAS_ENUMERABLE | JS_PD_HAS_CONFIGURABLE;
    out->value = slot;
    if (se) {
        if (jspd_is_writable(se))     out->flags |= JS_PD_WRITABLE;
        if (jspd_is_enumerable(se))   out->flags |= JS_PD_ENUMERABLE;
        if (jspd_is_configurable(se)) out->flags2 |= 0x01u;
    } else {
        out->flags |= JS_PD_WRITABLE | JS_PD_ENUMERABLE;
        out->flags2 |= 0x01u;
    }
    return true;
}

static bool js_props_desc_from_storage(Item obj, Map* m,
                                        const char* name, int name_len,
                                        JsPropertyDescriptor* out) {
    if (!m) return false;
    Item slot = ItemNull;
    ShapeEntry* se = NULL;
    JsShapeSlotStatus status = js_own_shape_slot_status(obj, name, name_len, &slot, &se);
    return js_props_desc_from_shape_slot(status, slot, se, out);
}

static bool js_props_desc_from_storage_name_id(Item obj, Map* m,
        NameId name_id, JsPropertyDescriptor* out) {
    if (!m || name_id == NAME_ID_NONE) return false;
    Item slot = ItemNull;
    ShapeEntry* se = NULL;
    JsShapeSlotStatus status = js_own_shape_slot_status_name_id(obj, name_id,
        &slot, &se);
    return js_props_desc_from_shape_slot(status, slot, se, out);
}
JS_FORWARD_STATIC_EXPRESSION(bool, js_props_error_standard_field, (const char* name, int name_len), ((name_len == 4 && memcmp(name, "name", 4) == 0) || (name_len == 7 && memcmp(name, "message", 7) == 0) || (name_len == 5 && memcmp(name, "cause", 5) == 0) || (name_len == 5 && memcmp(name, "stack", 5) == 0)))

static bool js_get_own_property_descriptor_impl(Item object, NameId name_id,
        const char* name, int name_len, JsPropertyDescriptor* out,
        bool include_error_fields) {
    TypeId t = get_type_id(object);
    if (include_error_fields && js_is_resting_error(object)) {
        Item properties = js_error_properties_map(object, false);
        if (get_type_id(properties) == LMD_TYPE_MAP &&
                (name_id != NAME_ID_NONE
                    ? js_props_desc_from_storage_name_id(properties, properties.map, name_id, out)
                    : js_props_desc_from_storage(properties, properties.map, name, name_len, out))) {
            return true;
        }
        Item value = ItemNull;
        if (js_props_error_standard_field(name, name_len)) {
            if (!js_error_own_property(object, name, name_len, &value)) return false;
            // Error's standard own fields are writable/configurable but hidden
            // from enumeration; they bypass ordinary shape storage by design.
            out->flags = JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE;
            out->flags |= JS_PD_WRITABLE;
            out->flags2 |= 0x01u;
            out->value = value;
            return true;
        }
        return false;
    }
    if (t == LMD_TYPE_MAP) {
        return name_id != NAME_ID_NONE
            ? js_props_desc_from_storage_name_id(object, object.map, name_id, out)
            : js_props_desc_from_storage(object, object.map, name, name_len, out);
    }
    if (t == LMD_TYPE_FUNC) {
        // D7.2.2: every public FUNC property lives in properties_map; the
        // executable payload supplies behavior, never synthetic descriptors.
        JsFunction* fn = (JsFunction*)object.function;
        if (!fn || fn->properties_map.item == 0) return false;
        return name_id != NAME_ID_NONE
            ? js_props_desc_from_storage_name_id(object, fn->properties_map.map,
                name_id, out)
            : js_props_desc_from_storage(object, fn->properties_map.map,
                name, name_len, out);
    }
    if (t == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(object)) {
        // ARRAY: own properties (named keys + numeric-index accessors) live
        // in the companion map. The bare-data slot at arr->items[idx] is
        // synthesized as a data descriptor when no accessor is present.
        Array* arr = object.array;
        if (js_array_has_props(arr)) {
            Map* pm = js_array_props(arr);
            Item pm_item = (Item){.map = pm};
            bool found = name_id != NAME_ID_NONE
                ? js_props_desc_from_storage_name_id(pm_item, pm, name_id, out)
                : js_props_desc_from_storage(pm_item, pm, name, name_len, out);
            if (found) {
                return true;
            }
        }
        return false;
    }
    return false;
}

extern "C" bool js_get_own_property_descriptor(Item object,
        const char* name, int name_len, JsPropertyDescriptor* out) {
    if (!out) return false;
    *out = (JsPropertyDescriptor){};
    return js_get_own_property_descriptor_impl(object, NAME_ID_NONE,
        name, name_len, out, true);
}

extern "C" bool js_get_own_property_descriptor_name_id(Item object,
        NameId name_id, JsPropertyDescriptor* out) {
    if (!out || name_id == NAME_ID_NONE) return false;
    *out = (JsPropertyDescriptor){};
    NameRef key = name_pool_resolve_id(context ? context->name_pool : NULL,
        name_id);
    return key && js_get_own_property_descriptor_impl(object, name_id,
        key->chars, (int)key->len, out, false);
}

// Property-descriptor parser and apply kernel.


// 2-arg heap_create_name lives in transpiler.hpp (defined in lambda-mem.cpp);
// forward-declare here to avoid pulling the heavy transpiler header.

static inline Item js_props_str(const char* s, int len) {
    return js_name_item(s, (size_t)len);
}

static void js_props_finish_array_accessor_index(Item object,
                                                 const char* name,
                                                 int name_len,
                                                 bool is_accessor_desc) {
    if (!is_accessor_desc || !js_props_is_array(object) ||
        name_len <= 0 || name_len > 10) {
        return;
    }

    uint32_t index = 0;
    if (!js_property_name_to_array_index(name, name_len, &index)) return;
    int64_t idx = (int64_t)index;

    Array* arr = object.array;
    // the companion descriptor owns this index; a stale element would let
    // compiled dense reads bypass the accessor after native-to-MVP promotion.
    if (idx < arr->length && idx < container_dense_capacity(arr)) {
        arr->items[idx] = (Item){.item = JS_DELETED_SENTINEL_VAL};
    }
    js_array_sparse_delete_index(object, idx);

    // new accessor indices still extend the array's existing hole storage.
    int64_t gap = idx - (int64_t)arr->length;
    if (gap < 0 || gap >= 100000) return;

    Item hole = (Item){.item = JS_DELETED_SENTINEL_VAL};
    while ((int64_t)arr->length <= idx) {
        js_array_push_item_direct(arr, hole);
    }
}

static Item js_props_array_numeric_storage_target(Item object,
                                                  const char* name,
                                                  int name_len) {
    uint32_t index = 0;
    if (!js_property_name_to_array_index(name, name_len, &index)) {
        return ItemNull;
    }

    if (js_props_is_array(object)) {
        Array* arr = object.array;
        if (!js_array_has_props(arr)) return ItemNull;
        return (Item){.map = js_array_props(arr)};
    }
    if (get_type_id(object) == LMD_TYPE_MAP && object.map &&
            map_kind_is_array_props(object.map->map_kind)) {
        return object;
    }
    return ItemNull;
}

static Item js_props_array_companion_storage_target(Item object) {
    if (js_props_is_array(object)) {
        Array* arr = object.array;
        if (!js_array_has_props(arr)) return ItemNull;
        return (Item){.map = js_array_props(arr)};
    }
    if (get_type_id(object) == LMD_TYPE_MAP && object.map &&
            map_kind_is_array_props(object.map->map_kind)) {
        return object;
    }
    return ItemNull;
}

static Item js_props_function_properties_storage_target(Item object) {
    if (get_type_id(object) != LMD_TYPE_FUNC) return ItemNull;
    JsFunction* fn = (JsFunction*)object.function;
    if (!fn || fn->properties_map.item == 0 ||
            get_type_id(fn->properties_map) != LMD_TYPE_MAP) {
        return ItemNull;
    }
    return fn->properties_map;
}

static Item js_props_existing_accessor_storage_target(Item object) {
    Item target = js_props_array_companion_storage_target(object);
    if (target.item != ItemNull.item) return target;
    target = js_props_function_properties_storage_target(object);
    if (target.item != ItemNull.item) return target;
    return object;
}

static bool js_props_store_raw_data_slot(Item target, ShapeEntry* entry, Item value) {
    if (get_type_id(target) != LMD_TYPE_MAP || !target.map || !entry ||
            !target.map->data || entry->byte_offset < 0) {
        return false;
    }

    TypeId value_type = get_type_id(value);
    TypeId entry_type = entry->type ? entry->type->type_id : LMD_TYPE_NULL;
    if (entry_type != value_type) {
        NameId entry_name_id = entry->name_id;
        const char* entry_name = entry->name ? entry->name->str : NULL;
        int entry_name_len = entry->name ? (int)entry->name->length : 0;
        // Accessor-to-data conversion changes the descriptor's tracing/read type.
        // Detach the intrinsic snapshot blueprint before retagging it, or a
        // later reset inherits this test's descriptor mutation (D7.2.2).
        if (!js_typemap_clone_for_mutation_pub(target)) return false;
        entry = entry_name_id != NAME_ID_NONE
            ? js_find_shape_entry_name_id(target, entry_name_id)
            : js_find_shape_entry(target, entry_name, entry_name_len);
        if (!entry) return false;
    }
    int value_size = type_info[value_type].byte_size;
    if (value_size <= 0 ||
            entry->byte_offset + value_size > (int64_t)target.map->data_cap) {
        return false;
    }

    void* field_ptr = (char*)target.map->data + entry->byte_offset;
    if (value_type == LMD_TYPE_ERROR) {
        *(void**)field_ptr = NULL;
    } else if (!map_field_store(field_ptr, value, value_type)) {
        return false;
    }

    if (shape_entry_retag_is_safe((TypeMap*)target.map->type, value_type)) {
        shape_entry_set_type(entry, type_info[value_type].type);
    }
    return true;
}

static inline Item js_props_throw_type(const char* msg) {
    return js_throw_type_error(msg);
}

extern "C" Item js_descriptor_from_object(Item desc_obj, JsPropertyDescriptor* out) {
    return js_descriptor_from_object_with_reader(desc_obj, out, NULL, NULL);
}
extern "C" Item js_descriptor_from_object_with_reader(Item desc_obj, JsPropertyDescriptor* out,
        const JsDescriptorReader* reader, uint64_t* value_home) {
    if (!out) return js_status_ok();
    auto fail = reader ? reader->type_error : js_props_throw_type;
    *out = (JsPropertyDescriptor){};

    // Reject primitive descriptors per ES §6.2.5.5 step 1 (Type(Obj) is Object).
    if (!js_is_object_value(desc_obj)) {
        return fail("Property description must be an object");
    }
    RootFrame roots(6);
    Rooted<Item> descriptor_root(roots, desc_obj), key_root(roots, ItemNull);
    Rooted<Item> field_root(roots, ItemNull), value_root(roots, ItemNull);
    Rooted<Item> getter_root(roots, ItemNull), setter_root(roots, ItemNull);
    static const struct {
        const char* name;
        size_t length;
        uint8_t present_flag;
        uint8_t true_flag;
    } fields[] = {
        {"enumerable", 10, JS_PD_HAS_ENUMERABLE, JS_PD_ENUMERABLE},
        {"configurable", 12, JS_PD_HAS_CONFIGURABLE, 0},
        {"value", 5, JS_PD_HAS_VALUE, 0},
        {"writable", 8, JS_PD_HAS_WRITABLE, JS_PD_WRITABLE},
        {"get", 3, JS_PD_HAS_GET, 0},
        {"set", 3, JS_PD_HAS_SET, 0},
    };
    JsPropertyDescriptor descriptor = {};
    // each HasProperty/Get pair is observable; later callbacks may collect earlier values.
    for (size_t i = 0; i < sizeof(fields) / sizeof(fields[0]); i++) {
        key_root.set(js_name_item(fields[i].name, fields[i].length));
        JS_ASSIGN_OR_RETURN(present, reader ? reader->property(descriptor_root.get(), key_root.get(), true) : js_in(key_root.get(), descriptor_root.get()));
        if (!it2b(present)) continue;
        field_root.set(reader ? reader->property(descriptor_root.get(), key_root.get(), false) : js_get_key_default(descriptor_root.get(), key_root.get()));
        if (item_is_error(field_root.get())) return field_root.get();
        uint8_t flag = fields[i].present_flag;
        descriptor.flags |= flag;
        if (flag == JS_PD_HAS_VALUE) {
            value_root.set(value_home ? lambda_item_adopt_scalar_home(field_root.get(), value_home) : field_root.get());
        } else if (flag == JS_PD_HAS_GET || flag == JS_PD_HAS_SET) {
            if (get_type_id(field_root.get()) != LMD_TYPE_UNDEFINED &&
                    !(reader ? reader->callable(field_root.get()) : js_is_callable(field_root.get()))) {
                return fail(flag == JS_PD_HAS_GET
                    ? "Getter must be a function" : "Setter must be a function");
            }
            if (flag == JS_PD_HAS_GET) getter_root.set(field_root.get());
            else setter_root.set(field_root.get());
        } else if (js_is_truthy(field_root.get())) {
            if (flag == JS_PD_HAS_CONFIGURABLE) js_pd_set_configurable(&descriptor, true);
            else descriptor.flags |= fields[i].true_flag;
        }
    }
    // conflicting fields are rejected after their required observable reads.
    if (js_pd_is_accessor(&descriptor) && js_pd_is_data(&descriptor)) {
        return fail(
            "Invalid property descriptor. Cannot both specify accessors and a value or writable attribute");
    }
    descriptor.value = value_root.get();
    descriptor.getter = getter_root.get();
    descriptor.setter = setter_root.get();
    *out = descriptor;
    return js_status_ok();
}

static ShapeEntry* js_props_find_descriptor_shape(Item object, Item name_item,
                                                   const char* name, int name_len) {
    String* key = it2s(name_item);
    return key && property_key_id(key) != NAME_ID_NONE
        ? js_find_shape_entry_name_id(object, property_key_id(key))
        : js_find_shape_entry(object, name, name_len);
}

static int js_props_descriptor_attr_fast_path(Item object, Item name_item,
                                              const char* name, int name_len,
                                              uint8_t attr_flag) {
    String* key = it2s(name_item);
    return key && property_key_id(key) != NAME_ID_NONE
        ? js_prop_attrs_fast_path_name_id(object, property_key_id(key), attr_flag)
        : js_prop_attrs_fast_path(object, name, name_len, attr_flag);
}

static void js_props_set_descriptor_attribute(Item object, Item name_item,
                                              const char* name, int name_len,
                                              uint8_t attr_flag, bool enabled) {
    // Array dense indices and length have no initial ShapeEntry; routing their
    // pooled names through the identity path skipped companion-map materialization.
    bool array_exotic_name = js_props_is_array(object) && name && name_len > 0 &&
        ((name_len == 6 && strncmp(name, "length", 6) == 0) ||
         (name[0] >= '0' && name[0] <= '9'));
    if (array_exotic_name) {
        if (attr_flag == JSPD_NON_WRITABLE) {
            js_attr_set_writable(object, name, name_len, enabled);
        } else if (attr_flag == JSPD_NON_ENUMERABLE) {
            js_attr_set_enumerable(object, name, name_len, enabled);
        } else if (attr_flag == JSPD_NON_CONFIGURABLE) {
            js_attr_set_configurable(object, name, name_len, enabled);
        }
        return;
    }
    String* key = it2s(name_item);
    // array index and length attributes must materialize in the companion map;
    // the identity-key fast path only updates the array's primary shape.
    if (!js_props_is_array(object) &&
        key && property_key_id(key) != NAME_ID_NONE) {
        js_shape_entry_update_flags_name_id(object, property_key_id(key),
            enabled ? 0 : attr_flag, enabled ? attr_flag : 0);
        return;
    }
    // Dense Array indices and `length` acquire descriptor entries in their
    // companion map. A NameId update against the Array itself finds no shape,
    // silently dropping every attribute requested by DefineProperty (D3.4.4).
    if (attr_flag == JSPD_NON_WRITABLE) {
        js_attr_set_writable(object, name, name_len, enabled);
    } else if (attr_flag == JSPD_NON_ENUMERABLE) {
        js_attr_set_enumerable(object, name, name_len, enabled);
    } else if (attr_flag == JSPD_NON_CONFIGURABLE) {
        js_attr_set_configurable(object, name, name_len, enabled);
    }
}

static void js_props_clear_descriptor_accessor(Item object, Item name_item,
                                               const char* name, int name_len) {
    String* key = it2s(name_item);
    if (key && property_key_id(key) != NAME_ID_NONE) {
        js_shape_entry_update_flags_name_id(object, property_key_id(key),
            0, JSPD_IS_ACCESSOR);
    } else {
        js_shape_entry_set_accessor(object, name, name_len, /*is_accessor=*/false);
    }
}

static Item js_define_own_property_from_descriptor_impl(Item object,
                                                        Item name_item,
                                                        const char* name,
                                                        int name_len,
                                                        const JsPropertyDescriptor* pd,
                                                        bool is_new_property,
                                                        bool existing_accessor) {
    if (!pd) return js_status_ok();
    if (name_len < 0) return js_status_ok();
    if (js_is_resting_error(object)) {
        RootFrame roots(7);
        if (!roots.valid()) return ItemError;
        Rooted<Item> error_root(roots, object);
        Rooted<Item> name_root(roots, name_item);
        Rooted<Item> old_value_root(roots, ItemNull);
        Rooted<Item> value_root(roots, (pd->flags & JS_PD_HAS_VALUE) ? pd->value : ItemNull);
        Rooted<Item> getter_root(roots, (pd->flags & JS_PD_HAS_GET) ? pd->getter : ItemNull);
        Rooted<Item> setter_root(roots, (pd->flags & JS_PD_HAS_SET) ? pd->setter : ItemNull);
        Rooted<Item> properties_root(roots, js_error_properties_map(error_root.get(), true));
        if (get_type_id(properties_root.get()) != LMD_TYPE_MAP) return js_status_ok();
        // D7.4.3: the Error carrier is not a full Map. Move a standard field
        // into its property Map before changing descriptors, preserving its defaults.
        Item old_value = ItemNull;
        if (js_props_error_standard_field(name, name_len) &&
                !js_find_shape_entry(properties_root.get(), name, name_len) &&
                js_error_own_property(error_root.get(), name, name_len, &old_value)) {
            old_value_root.set(js_get_key_default(error_root.get(), name_root.get()));
            if (item_is_error(old_value_root.get())) return old_value_root.get();
            JsPropertyDescriptor initial = {};
            initial.flags = JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE | JS_PD_WRITABLE |
                JS_PD_HAS_ENUMERABLE | JS_PD_HAS_CONFIGURABLE;
            js_pd_set_configurable(&initial, true);
            initial.value = old_value_root.get();
            JS_RETURN_IF_ERROR(js_define_own_property_from_descriptor_impl(
                properties_root.get(), name_root.get(), name, name_len, &initial, true, false));
            js_error_clear_standard_own_property(error_root.get(), name, name_len);
        }
        JsPropertyDescriptor rooted_pd = *pd;
        rooted_pd.value = value_root.get();
        rooted_pd.getter = getter_root.get();
        rooted_pd.setter = setter_root.get();
        return js_define_own_property_from_descriptor_impl(properties_root.get(), name_root.get(),
            name, name_len, &rooted_pd, is_new_property, existing_accessor);
    }
    JsPropertyDescriptor data_update;
    if (existing_accessor && js_pd_is_data(pd) && !(pd->flags & JS_PD_HAS_VALUE)) {
        // writable alone converts an accessor to data with an undefined value;
        // materialize that default through the same storage path as an explicit value.
        data_update = *pd;
        data_update.flags |= JS_PD_HAS_VALUE;
        data_update.value = make_js_undefined();
        pd = &data_update;
    }
    String* name_key = it2s(name_item);
    bool identity_key = name_key && property_key_id(name_key) != NAME_ID_NONE;

    if (is_new_property &&
            !js_typemap_detach_snapshot_for_mutation(object)) {
        // Adding a property appends to the active TypeMap. Detach the reset
        // blueprint first, or the next test restores the enlarged shape and
        // inherits this property (D7.2.2).
        return js_throw_range_error("Out of memory while detaching property shape");
    }

    // [[DefineOwnProperty]] — must NOT trigger inherited accessor logic.

    bool is_accessor_desc = js_pd_is_accessor(pd);
    bool was_accessor = false;  // accessor→data conversion track
    Item accessor_data_target = ItemNull;

    // Generic descriptor (no value, no get/set) — pre-create the property
    // with `undefined` if it doesn't already exist. This MUST happen before
    // the attribute section runs so that js_attr_set_* can find or materialize
    // the shape entry and update JSPD_NON_* flags on it.
    bool is_data_desc = (pd->flags & JS_PD_HAS_VALUE) != 0;
    if (!is_accessor_desc && !is_data_desc) {
        JS_ASSIGN_OR_RETURN(has_own, js_has_own_property(object, name_item));
        if (!it2b(has_own)) {
            JS_ASSIGN_OR_RETURN(set_result, js_define_own_key_storage(
                object, name_item, (Item){.item = ITEM_JS_UNDEFINED}));
        }
    }

    // ----- Accessor descriptor: install via the IS_ACCESSOR chokepoint.
    if (is_accessor_desc) {
        // Detect array exotic: dense array slots do not carry shape entries, so
        // numeric-index accessors are stored under the digit-string key in the
        // array companion map with IS_ACCESSOR set there.
        bool is_array_exotic = js_props_is_array(object) ||
            (get_type_id(object) == LMD_TYPE_MAP && object.map &&
             map_kind_is_array_props(object.map->map_kind));

        if (is_array_exotic) {
            // Numeric (index) array properties: use the companion map digit
            // entry. Writing the pair into arr->items[idx] would clobber a data
            // dense element/hole, so the companion-map shape entry owns the
            // virtual IS_ACCESSOR descriptor.
            //
            // Non-numeric (named) array properties: route through the IS_ACCESSOR
            // chokepoint just like regular objects. The companion map carries
            // the bare-name shape entry, and js_obj_typemap() returns it for
            // arrays via the reserved props slot, so JSPD_IS_ACCESSOR works end-to-end.
            // Ordinary array-index spelling is owned by the shared classifier;
            // a digit-only test would incorrectly admit 01 and 4294967295.
            bool is_numeric_index = js_property_name_to_array_index(
                name, name_len, NULL);

            if (is_numeric_index) {
                // Route numeric-index accessors through the IS_ACCESSOR
                // chokepoint *on the companion map* (not the array itself).
                // Calling js_define_accessor_partial(arr, ...) would recurse into
                // js_set_key_default(arr, "<idx>", pair) which routes to js_elements_set
                // and clobbers arr->items[idx]. Targeting the companion map keeps
                // the digit-string descriptor on its private shape entry.
                Item target;
                if (js_props_is_array(object)) {
                    Array* arr = object.array;
                    target = (Item){.map = js_array_props_ensure(arr)};
                } else {
                    // object IS the companion map (MAP_KIND_ARRAY_PROPS); use it.
                    target = object;
                }
                if (pd->flags & JS_PD_HAS_GET) {
                    JS_RETURN_IF_ERROR(js_define_accessor_partial(
                        target, name_item, pd->getter, /*is_setter*/0, /*attrs*/0));
                }
                if (pd->flags & JS_PD_HAS_SET) {
                    JS_RETURN_IF_ERROR(js_define_accessor_partial(
                        target, name_item, pd->setter, /*is_setter*/1, /*attrs*/0));
                }
            } else {
                // Named-key path: IS_ACCESSOR + JsAccessorPair via chokepoint.
                if (pd->flags & JS_PD_HAS_GET) {
                    JS_RETURN_IF_ERROR(js_define_accessor_partial(
                        object, name_item, pd->getter, /*is_setter*/0, /*attrs*/0));
                }
                if (pd->flags & JS_PD_HAS_SET) {
                    JS_RETURN_IF_ERROR(js_define_accessor_partial(
                        object, name_item, pd->setter, /*is_setter*/1, /*attrs*/0));
                }
            }
        } else {
            // Install getter/setter halves via Scheme B chokepoint.
            if (pd->flags & JS_PD_HAS_GET) {
                JS_RETURN_IF_ERROR(js_define_accessor_partial(
                    object, name_item, pd->getter, /*is_setter*/0, /*attrs*/0));
            }
            if (pd->flags & JS_PD_HAS_SET) {
                JS_RETURN_IF_ERROR(js_define_accessor_partial(
                    object, name_item, pd->setter, /*is_setter*/1, /*attrs*/0));
            }
        }
    } else if (pd->flags & JS_PD_HAS_VALUE) {
        // ----- Data descriptor: write the value, clearing IS_ACCESSOR if
        //       the previous descriptor was an accessor.
        Item value_storage_target = ItemNull;
        if (!is_new_property) {
            Item accessor_target = existing_accessor ?
                js_props_existing_accessor_storage_target(object) :
                js_props_array_numeric_storage_target(object, name, name_len);
            value_storage_target =
                (accessor_target.item != ItemNull.item) ? accessor_target : object;
            ShapeEntry* se = js_props_find_descriptor_shape(
                value_storage_target, name_item, name, name_len);
            if ((se && jspd_is_accessor(se)) || existing_accessor) {
                was_accessor = true;
                accessor_data_target = value_storage_target;
            }
        }

        // Temporarily clear non-writable so js_set_key_default's writable guard
        // does not block the [[DefineOwnProperty]] write (validation already
        // performed by caller). Probe + clear via the flag helper; restore
        // after the value write only if it was originally set.
        bool had_nw = false;
        if (!is_new_property && js_props_descriptor_attr_fast_path(
                object, name_item, name, name_len, JSPD_NON_WRITABLE) == 0) {
            // [[DefineOwnProperty]] may legally replace the value of an existing
            // configurable/non-writable property while also making it writable.
            // The writable guard in js_set_key_default is shape-flag aware, so this
            // descriptor kernel must clear the shape bit before writing the value.
            had_nw = true;
            js_props_set_descriptor_attribute(object, name_item, name, name_len,
                JSPD_NON_WRITABLE, /*enabled=*/true);
        }

        if (!is_new_property && value_storage_target.item == ItemNull.item) {
            Item accessor_target = existing_accessor ?
                js_props_existing_accessor_storage_target(object) :
                js_props_array_numeric_storage_target(object, name, name_len);
            value_storage_target =
                (accessor_target.item != ItemNull.item) ? accessor_target : object;
        }
        ShapeEntry* value_se = !is_new_property ? js_props_find_descriptor_shape(
            (value_storage_target.item != ItemNull.item) ? value_storage_target : object,
            name_item, name, name_len) : NULL;
        if (!was_accessor && value_se && jspd_is_accessor(value_se)) {
            accessor_data_target =
                (value_storage_target.item != ItemNull.item) ? value_storage_target : object;
            was_accessor = true;
        }
        if (was_accessor && get_type_id(accessor_data_target) == LMD_TYPE_MAP) {
            ShapeEntry* accessor_value_se = js_props_find_descriptor_shape(
                accessor_data_target, name_item, name, name_len);
            if (!js_props_store_raw_data_slot(accessor_data_target, accessor_value_se, pd->value)) {
                JS_ASSIGN_OR_RETURN(set_result, js_define_own_key_storage(
                    accessor_data_target, name_item, pd->value));
            }
            // Clear IS_ACCESSOR only after materializing the physical data lane.
            // Attribute probes between the two operations must still dispatch
            // through the virtual descriptor rather than decode stale bytes.
            js_props_clear_descriptor_accessor(accessor_data_target, name_item,
                name, name_len);
        } else if (!is_new_property && get_type_id(object) == LMD_TYPE_MAP &&
                value_se && !jspd_is_accessor(value_se)) {
            // [[DefineOwnProperty]] performs an internal slot replacement after
            // validation. Do not route existing map properties through ordinary
            // [[Set]], which can still reject on writability/non-extensibility.
            // Guard on a real shape entry so virtual/special properties stay on
            // their established setter path.
            if (jspd_is_deleted(value_se)) {
                if (identity_key) {
                    js_shape_entry_update_flags_name_id(object,
                        property_key_id(name_key), 0, JSPD_DELETED);
                } else {
                    js_shape_entry_set_deleted(object, name, name_len, /*is_deleted=*/false);
                }
            }
            fn_map_set(object, name_item, pd->value);
        } else if (get_type_id(object) == LMD_TYPE_FUNC) {
            ShapeEntry* fn_se = js_props_find_descriptor_shape(object, name_item, name, name_len);
            if (fn_se && jspd_is_deleted(fn_se)) {
                if (identity_key) {
                    js_shape_entry_update_flags_name_id(object,
                        property_key_id(name_key), 0, JSPD_DELETED);
                } else {
                    js_shape_entry_set_deleted(object, name, name_len, /*is_deleted=*/false);
                }
            }
            js_func_init_property(object, name_item, pd->value);
        } else {
            JS_ASSIGN_OR_RETURN(set_result, js_define_own_key_storage(
                object, name_item, pd->value));
        }

        // AT-3: legacy __get_/__set_ marker cleanup retired. Post-AT-1 accessors
        // are stored under the property name with IS_ACCESSOR shape flag; the
        // accessor→data conversion above already cleared the flag.

        if (had_nw) js_props_set_descriptor_attribute(object, name_item, name, name_len,
            JSPD_NON_WRITABLE, /*enabled=*/false);
    }

    // ----- Attribute flags: inverse "non-*" bits on ShapeEntry.
    // Routed through js_attr_set_* helpers. Array index/length attributes are
    // materialized in the companion map before the ShapeEntry flags are set.

    // writable — only for data descriptors (accessor descriptors have no writable bit).
    if (!is_accessor_desc) {
        if (pd->flags & JS_PD_HAS_WRITABLE) {
            bool w = (pd->flags & JS_PD_WRITABLE) != 0;
            js_props_set_descriptor_attribute(object, name_item, name, name_len,
                JSPD_NON_WRITABLE, w);
        } else if (is_new_property || was_accessor) {
            // ES §6.2.5.5: default for new data property is writable=false.
            // accessor→data conversion without explicit writable also defaults
            // to non-writable (matches original ValidateAndApplyPropertyDescriptor).
            js_props_set_descriptor_attribute(object, name_item, name, name_len,
                JSPD_NON_WRITABLE, /*enabled=*/false);
        }
    }

    if (pd->flags & JS_PD_HAS_ENUMERABLE) {
        bool e = (pd->flags & JS_PD_ENUMERABLE) != 0;
        js_props_set_descriptor_attribute(object, name_item, name, name_len,
            JSPD_NON_ENUMERABLE, e);
    } else if (is_new_property) {
        js_props_set_descriptor_attribute(object, name_item, name, name_len,
            JSPD_NON_ENUMERABLE, /*enabled=*/false);
    }

    if (pd->flags & JS_PD_HAS_CONFIGURABLE) {
        bool c = (pd->flags2 & 0x01u) != 0;
        js_props_set_descriptor_attribute(object, name_item, name, name_len,
            JSPD_NON_CONFIGURABLE, c);
    } else if (is_new_property) {
        js_props_set_descriptor_attribute(object, name_item, name, name_len,
            JSPD_NON_CONFIGURABLE, /*enabled=*/false);
    }

    js_props_finish_array_accessor_index(object, name, name_len, is_accessor_desc);
    return js_status_ok();
}
JS_FORWARD_ITEM(js_define_own_property_from_descriptor, (Item object,                                                         const char* name,                                                         int name_len,                                                         const JsPropertyDescriptor* pd,                                                         bool is_new_property,                                                         bool existing_accessor), js_define_own_property_from_descriptor_impl, (object, js_props_str(name, name_len), name, name_len, pd, is_new_property, existing_accessor))

extern "C" Item js_define_own_property_from_descriptor_name_id(Item object,
        NameId name_id, const JsPropertyDescriptor* pd, bool is_new_property,
        bool existing_accessor) {
    NameRef key = name_pool_resolve_id(context ? context->name_pool : NULL,
        name_id);
    if (!key) return js_status_ok();
    Item key_item = (Item){.item = s2it(key)};
    return js_define_own_property_from_descriptor_impl(object, key_item,
        key->chars, (int)key->len, pd, is_new_property, existing_accessor);
}

// Tune5 P1 bridge: the semantic entry points below own the lane/key boundary
// while the old public callers are migrated.  Keeping the bridge in this
// module prevents a second property algorithm from forming during migration.
JS_FORWARD_STATIC_EXPRESSION(Item, js_property_lane_bridge_key, (JsPropertyLane lane,                                         Item observable_key), (observable_key.item != ItemNull.item ? observable_key : js_property_key_from_lane(lane)))

static Item js_property_lane_bridge_key_or_error(JsPropertyLane lane,
                                                  Item observable_key) {
    Item key = js_property_lane_bridge_key(lane, observable_key);
    return key.item == ItemNull.item ? ItemError : key;
}



extern "C" Item js_set(Item target, JsPropertyLane lane, Item observable_key,
                        Item value, Item receiver) {
    // A present ordinary own data element neither consults its prototype nor
    // tests extensibility. Keep scalar-home writes on the rooted slow path.
    if (js_is_js_array(target) &&
            (receiver.item == ItemNull.item || receiver.item == target.item) &&
            js_property_lane_is_index(lane) &&
            js_array_try_set_existing_own_dense_no_gc(target,
                (int64_t)js_property_lane_payload(lane), value)) {
        return (Item){.item = b2it(true)};
    }
    RootFrame roots(4);
    Rooted<Item> target_root(roots, target);
    Rooted<Item> key_root(roots,
        js_property_lane_bridge_key_or_error(lane, observable_key));
    Rooted<Item> value_root(roots, value);
    Rooted<Item> receiver_root(roots,
        receiver.item == ItemNull.item ? target_root.get() : receiver);
    if (!roots.valid() || key_root.get().item == ItemError.item) return ItemError;
    TypeId target_type = get_type_id(target_root.get());
    bool primitive_target = target_type == LMD_TYPE_BOOL ||
        target_type == LMD_TYPE_NUM_SIZED || target_type == LMD_TYPE_INT ||
        target_type == LMD_TYPE_INT64 || target_type == LMD_TYPE_UINT64 ||
        target_type == LMD_TYPE_FLOAT ||
        target_type == LMD_TYPE_DECIMAL || target_type == LMD_TYPE_SYMBOL ||
        target_type == LMD_TYPE_STRING;
    if (primitive_target) {
        return js_set_primitive_completion(target_root.get(), key_root.get(),
            value_root.get());
    }
    if (js_is_js_array(target_root.get()) &&
            receiver_root.get().item == target_root.get().item &&
            js_property_lane_is_index(lane)) {
        Item fast_result = js_elements_set_int_completion(target_root.get(),
            (int64_t)js_property_lane_payload(lane), value_root.get());
        if (fast_result.item != ItemNull.item) return fast_result;
    }
    // Set owns the completion; Reflect.set is only a public caller policy.
    return js_set_completion_with_key(target_root.get(), key_root.get(),
                                      value_root.get(), receiver_root.get());
}

extern "C" Item js_delete(Item target, JsPropertyLane lane,
                           Item observable_key) {
    RootFrame roots(2);
    Rooted<Item> target_root(roots, target);
    Rooted<Item> key_root(roots,
        js_property_lane_bridge_key_or_error(lane, observable_key));
    if (!roots.valid() || key_root.get().item == ItemError.item) return ItemError;
    TypeId target_type = get_type_id(target_root.get());
    bool object_like = target_type == LMD_TYPE_MAP ||
        js_props_is_array(target_root.get()) || target_type == LMD_TYPE_FUNC ||
        target_type == LMD_TYPE_ELEMENT ||
        is_virtual_container_type_id(target_type) || target_type == LMD_TYPE_ERROR;
    if (!object_like && target_type != LMD_TYPE_NULL &&
            target_type != LMD_TYPE_UNDEFINED) {
        // DeleteProperty on a primitive property reference succeeds after the
        // reference base has been evaluated; only nullish bases throw (D7.4.3).
        return (Item){.item = b2it(true)};
    }
    return js_reflect_delete_property(target_root.get(), key_root.get());
}

extern "C" Item js_has_property(Item target, JsPropertyLane lane,
                                 Item observable_key) {
    RootFrame roots(2);
    Rooted<Item> target_root(roots, target);
    Rooted<Item> key_root(roots,
        js_property_lane_bridge_key_or_error(lane, observable_key));
    if (!roots.valid() || key_root.get().item == ItemError.item) return ItemError;
    return js_in(key_root.get(), target_root.get());
}

extern "C" Item js_define_property_reject_false_type_error(const char* message) {
    if (js_runtime_state.operations.reflect_define_property_mode) {
        js_runtime_state.operations.reflect_define_property_failed = true;
        return (Item){.item = b2it(false)};
    }
    return js_throw_type_error(message);
}

extern "C" bool js_descriptor_compatible(bool extensible, const JsPropertyDescriptor* update,
        const JsPropertyDescriptor* current, bool (*same_value)(Item, Item)) {
    if (!current) return extensible;
    if (js_pd_is_configurable(current)) return true;
    if (((update->flags & JS_PD_HAS_CONFIGURABLE) && js_pd_is_configurable(update)) ||
            ((update->flags & JS_PD_HAS_ENUMERABLE) && ((update->flags ^ current->flags) & JS_PD_ENUMERABLE))) return false;
    bool accessor = js_pd_is_accessor(update), data = js_pd_is_data(update);
    if (!accessor && !data) return true;
    if (accessor != js_pd_is_accessor(current)) return false;
    if (accessor) {
        return (!(update->flags & JS_PD_HAS_GET) || same_value(update->getter, current->getter)) &&
            (!(update->flags & JS_PD_HAS_SET) || same_value(update->setter, current->setter));
    }
    if (current->flags & JS_PD_WRITABLE) return true;
    return !((update->flags & JS_PD_HAS_WRITABLE) && (update->flags & JS_PD_WRITABLE)) &&
        (!(update->flags & JS_PD_HAS_VALUE) || same_value(update->value, current->value));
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
        uint32_t index = 0;
        if (!js_property_name_to_array_index(name, name_len, &index)) continue;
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
                uint32_t index = 0;
                if (!js_property_name_to_array_index(name, name_len, &index)) continue;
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
static Item js_define_property_validate_array_exotic(Item obj, Item name,
                                                     JsPropertyDescriptor* pd,
                                                     bool is_arguments_exotic) {
    // ES §9.4.2.1: Array exotic objects — special [[DefineOwnProperty]] for "length"
    // If obj is an array and name is "length", validate the value as a valid array length.
    if (get_type_id(obj) != LMD_TYPE_ARRAY || is_arguments_exotic ||
        get_type_id(name) != LMD_TYPE_STRING) {
        return (Item){.item = b2it(true)};
    }

    String* ns = it2s(name);
    uint32_t index = 0;
    if (js_property_key_to_array_index(name, &index) && obj.array && index >= obj.array->length &&
            !js_props_obj_query_writable(obj, "length", 6)) {
        return js_define_property_reject_false_type_error("Cannot add property: array length is non-writable");
    }
    if (!ns || ns->len != 6 || strncmp(ns->chars, "length", 6) != 0) {
        return (Item){.item = b2it(true)};
    }

    if (pd->flags & JS_PD_HAS_VALUE) {
        // ArraySetLength deliberately converts twice. Store the numeric result
        // so the data write cannot coerce a user object a third time.
        Item len_val = pd->value;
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
            bool make_non_writable = (pd->flags & JS_PD_HAS_WRITABLE) && !(pd->flags & JS_PD_WRITABLE);
            js_array_apply_failed_length_shrink(obj, (int64_t)u32, make_non_writable);
            return js_define_property_reject_false_type_error(
                "Cannot shrink array length past non-configurable index");
        }
        pd->value = js_make_number((double)u32);
    }
    if (js_pd_is_configurable(pd) || (pd->flags & JS_PD_ENUMERABLE) || js_pd_is_accessor(pd) ||
            ((pd->flags & JS_PD_WRITABLE) && !js_props_obj_query_writable(obj, "length", 6)))
        return js_define_property_reject_false_type_error("Cannot redefine property: length");
    return (Item){.item = b2it(true)};
}

// Read a synthesized descriptor by own fields. An inherited descriptor
// key on Object.prototype must not affect this internal snapshot.
static void js_snapshot_own_descriptor(Map* map, JsPropertyDescriptor* out) {
    bool found = false;
    auto get = [&](const char* name, int length) {
        found = false;
        return js_map_shape_lookup_ext(map, name, length, &found);
    };
    out->flags = JS_PD_HAS_CONFIGURABLE | JS_PD_HAS_ENUMERABLE;
    js_pd_set_configurable(out, js_is_truthy(get("configurable", 12)));
    if (js_is_truthy(get("enumerable", 10))) out->flags |= JS_PD_ENUMERABLE;
    out->value = get("value", 5);
    if (found) {
        out->flags |= JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE;
        if (js_is_truthy(get("writable", 8))) out->flags |= JS_PD_WRITABLE;
    } else {
        out->flags |= JS_PD_HAS_GET | JS_PD_HAS_SET;
        out->getter = get("get", 3);
        out->setter = get("set", 3);
    }
}

// ES ValidateAndApplyPropertyDescriptor. Callers already performed
// ToPropertyKey and dispatched proxy, host and integer-indexed exotics.
extern "C" Item js_validate_and_apply_property_descriptor(Item obj, Item key,
        Item descriptor, bool new_virtual) {
    RootFrame roots(6);
    if (!roots.valid()) return ItemError;
    Rooted<Item> name_root(roots, js_property_storage_key(key));
    Item name = name_root.get();
    if (get_type_id(name) != LMD_TYPE_STRING) return ItemError;
    JsPropertyDescriptor pd = {};
    uint64_t home = 0;
    JS_RETURN_IF_ERROR(js_descriptor_from_object_with_reader(descriptor, &pd, NULL, &home));
    // A descriptor field can be the only owner of a newly returned value.
    Rooted<Item> value(roots, pd.value), getter(roots, pd.getter), setter(roots, pd.setter);
    bool is_arguments_exotic = js_is_arguments_exotic_array(obj);
    JS_ASSIGN_OR_RETURN(valid, js_define_property_validate_array_exotic(obj, name, &pd, is_arguments_exotic));
    if (!it2b(valid)) return js_status_ok();
    value.set(pd.value);

    String* nm_s = it2s(name);
    const char* nm_chars = nm_s->chars;
    int nm_len = (int)nm_s->len;
    bool identity_key = property_key_requires_identity(nm_s);
    JsPropertyDescriptor current = {};
    // D3.4.7. A virtual RegExp flag is an inherited property. Only an
    // explicit override can supply an own descriptor.
    bool present = !new_virtual && (identity_key
        ? js_get_own_property_descriptor_name_id(obj, property_key_id(nm_s), &current)
        : js_get_own_property_descriptor(obj, nm_chars, nm_len, &current));
    Rooted<Item> snapshot(roots, ItemNull);
    if (!new_virtual && !present) {
        // Dense array elements, length and lazy function metadata may not
        // occupy an ordinary slot. A hole is distinct from a present undefined.
        snapshot.set(js_object_get_own_property_descriptor(obj, name));
        if (item_is_error(snapshot.get())) return snapshot.get();
        if (get_type_id(snapshot.get()) == LMD_TYPE_MAP) {
            js_snapshot_own_descriptor(snapshot.get().map, &current);
            present = true;
        }
    }
    if (present && !js_descriptor_compatible(true, &pd, &current,
            [](Item a, Item b) { return it2b(js_object_is(a, b)) != 0; }))
        return js_define_property_reject_false_type_error("Cannot redefine property");
    bool is_new_property = !present;
    bool existing_accessor = present && js_pd_is_accessor(&current);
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
    value.set(pd.value);
    if (identity_key) {
        return js_define_own_property_from_descriptor_name_id(define_target,
            property_key_id(nm_s), &pd,
            is_new_property, existing_accessor);
    } else {
        return js_define_own_property_from_descriptor(define_target, nm_chars, nm_len, &pd,
            is_new_property, existing_accessor);
    }
}
