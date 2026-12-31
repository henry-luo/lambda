#pragma once

// js_runtime_internal.hpp - shared declarations for the split JS runtime.

#include "js_runtime.h"
#include "../runtime/collection_key.hpp"
#include "../dom/dom.h"
#include "../dom/dom_events.h"
#include "../dom/dom_cssom.h"
#include "js_typed_array.h"
#include "js_event_loop.h"
#include "js_error_codes.h"
#include "js_property_attrs.h"
#include "js_props.h"
#include "js_class.h"
#include "js_coerce.h"
#include "js_runtime_state.hpp"
#include "js_function.hpp"
#include "js_builtin_catalog.hpp"
#include "../lambda-data.hpp"
#include "lambda/core/name_pool.hpp"

ModuleDescriptor* js_module_find(Item specifier);
Item js_iterator_close_preserve_exception(Item iterator, Item original);


// A released root range clears to zero. A live realm reset uses ItemNull.
static inline bool js_namespace_cache_is_empty(Item value) {
    return value.item == 0 || value.item == ITEM_NULL;
}

static inline bool js_is_whitespace_cp(uint32_t c) {
    return c == 0x20 || (c >= 9 && c <= 13) || c == 0xa0 || c == 0xfeff ||
        c == 0x1680 || (c >= 0x2000 && c <= 0x200a) || c == 0x2028 ||
        c == 0x2029 || c == 0x202f || c == 0x205f || c == 0x3000;
}

// decode one UTF-8 codepoint starting at s[i], return codepoint and advance i
static inline uint32_t js_decode_utf8(const char* s, size_t len, size_t* i) {
    unsigned char c = (unsigned char)s[*i];
    uint32_t cp;
    int extra;
    if (c < 0x80)      { cp = c; extra = 0; }
    else if (c < 0xC0) { (*i)++; return 0xFFFD; }
    else if (c < 0xE0) { cp = c & 0x1F; extra = 1; }
    else if (c < 0xF0) { cp = c & 0x0F; extra = 2; }
    else               { cp = c & 0x07; extra = 3; }
    for (int j = 0; j < extra; j++) {
        if (*i + 1 + j >= len) { *i += 1; return 0xFFFD; }
        cp = (cp << 6) | ((unsigned char)s[*i + 1 + j] & 0x3F);
    }
    *i += 1 + extra;
    return cp;
}

bool js_proto_chain_has_nonwritable_data(Item object, const char* name, int name_len);
Item js_get_regexp_prototype();
bool js_has_regexp_payload(Item obj);
bool js_regex_internal_has_indices(Item obj);
Item js_string_replace_impl(Item str, Item* args, int argc, bool is_replace_all);
int js_typemap_storage_capacity(TypeMap* tm);
Item js_apply_resolved_constructed_prototype(Item result,
        Item prototype);
int js_utf16_idx_to_byte(String* string, int64_t index);
String* js_string_expand_utf16_subject(String* s);
int64_t js_utf16_index_from_byte(String* string, int byte_pos);
Item js_array_to_length_status(Item value, int64_t* out,
    const JsBufferViewOps* ops = &js_buffer_view_default_ops);

double js_performance_epoch_ms();
bool js_same_value_zero(Item left, Item right);
Item js_array_get_length_status(Item object, Item* length_key, int64_t* length,
    const JsArrayOps* ops = NULL);
int js_utf8_decode_codepoint(const char* chars, int str_len, int pos, uint32_t* out_codepoint);

struct JsIntlServiceMethod { const char* name; JsNativeCallBody body; int arity; bool is_static; };
Item js_intl_install_service(Item owner, const char* name, const char* tag,
                              JsNativeConstructBody construct, const JsIntlServiceMethod* methods,
                              size_t method_count);
#include "lambda/core/lambda-decimal.hpp"
#include "../runtime/transpiler.hpp"
#include "../runtime/module_registry.h"
#include "lambda/core/lambda_typed.hpp"
#include "lib/log.h"
#include "lib/hashmap.h"
#include "lib/str.h"
#include "lib/utf.h"
#include "lib/windows_compat.h"
#include <cstring>
#include <cmath>
#include "lib/mem.h"
#include <cstdio>
#include <cstdlib>
#include <uv.h>
#include <cctype>
#include <string>
#include <unordered_map>
#include <map>
#include <re2/re2.h>
#include <utf8proc.h>
#ifndef _WIN32
#include <execinfo.h>
#endif



#ifndef JS_RUNTIME_INTERNAL_HPP_DECLS
#define JS_RUNTIME_INTERNAL_HPP_DECLS

extern "C" Item js_get_generator_shared_proto(bool is_async);
Item js_suspended_function_intrinsic(bool generator, bool asynchronous, bool constructor);
Item js_get_constructor_intrinsic_prototype(Item constructor);
Item js_get_regexp_string_iterator_proto();
Item js_get_array_iterator_proto();
Item js_get_string_iterator_proto();
Item js_get_map_iterator_proto();
Item js_get_set_iterator_proto();
extern "C" JsFunction* js_alloc_gc_function_object(void);
// JC14: the body entry finalization publishes for `fn`'s current metadata.
JsBodyEntry js_function_select_body_entry(const JsFunction* fn);
// The generic dispatcher in its call-entry form; the classifier's fallback
// stamps this when no narrower finalized protocol covers the function.
Item js_call_entry_compiled_light(Item fn_item, Item this_val, Item* args, int argc,
        uint64_t* result_home, bool args_prerooted);
Item js_call_entry_compiled_this(Item fn_item, Item this_val, Item* args, int argc,
        uint64_t* result_home, bool args_prerooted);
Item js_call_entry_generic(Item fn_item, Item this_val, Item* args, int argc,
        uint64_t* result_home, bool args_prerooted);
Item js_call_entry_bound(Item fn_item, Item this_val, Item* args, int argc,
        uint64_t* result_home, bool args_prerooted);
Item js_construct_entry_ordinary(Item fn_item, Item* args, int argc,
        Item new_target, uint64_t* result_home, bool args_prerooted);
Item js_construct_entry_native(Item fn_item, Item* args, int argc,
        Item new_target, uint64_t* result_home, bool args_prerooted);
Item js_construct_entry_bound(Item fn_item, Item* args, int argc,
        Item new_target, uint64_t* result_home, bool args_prerooted);
Item js_native_construct_via_call_body(Item callee, Item* args, int argc,
    Item new_target, uint64_t* result_home);
Item js_apply_constructed_default_prototype(Item result,
    Item new_target, int default_class);
Item js_typed_array_base_call_body(Item callee, Item this_value,
    Item* args, int argc, uint64_t* result_home);
Item js_typed_array_base_construct_body(Item callee, Item* args, int argc,
    Item new_target, uint64_t* result_home);
bool js_property_ops_has_property(Item object, Item key, TypeId type,
                                Item* out_result);
bool js_property_ops_delete_property(Item object, Item key, Item* out_result);
bool js_property_ops_own_keys(Item object, Item* out_result);
bool js_property_ops_own_property_descriptor(Item object, Item name,
    String* name_str, TypeId type, Item* out_result);
bool js_ta_define_own_numeric_index(Item object, Item key, Item desc,
    bool* out_handled, Item* out_error);
// Pick the thinnest entry whose protocol still covers this callee's shape.
// Only the classifier above may call this.

// v22 / P8 + Js58.2: Maximum index/capacity gap considered for dense array
// expansion before forcing sparse companion-map storage. Js58.2 restores the
// ES-scale cap and relies on density conversion in js_runtime.cpp to keep
// low-density writes such as `arr[999999] = ...` sparse instead of
// dense-filling almost one million holes.
#define SPARSE_GAP_MAX 1000000

// own storage writes also serve internal lexical cells, without prototype dispatch.
bool js_array_reserve_runtime_items(Array* array, int64_t length);
bool js_array_store_owned(Array* array, int64_t index, Item value);

// Forward declarations for Unicode normalization (implemented in utf_string.cpp)
extern "C" char* normalize_utf8proc_nfc(const char* str, int len, int* out_len);
extern "C" char* normalize_utf8proc_nfd(const char* str, int len, int* out_len);
extern "C" char* normalize_utf8proc_nfkc(const char* str, int len, int* out_len);
extern "C" char* normalize_utf8proc_nfkd(const char* str, int len, int* out_len);

extern TypeMap EmptyMap;

extern "C" bool js_func_is_builtin_ctor(Item fn);
extern "C" bool js_function_has_own_prototype(Item fn);
extern "C" Item js_elements_get_custom_proto(Item arr);
extern "C" Item js_func_get_custom_proto(Item func);
extern "C" void js_mark_own_proto_property(Item object);
extern "C" Item js_proxy_trap_set_with_receiver(Item proxy, Item key, Item value, Item receiver);
Item _map_read_field(ShapeEntry* field, void* map_data);
Item _map_get(TypeMap* map_type, void* map_data, const char *key, bool *is_found);

Map* js_resolve_object_prototype();
Item js_map_shape_lookup(Map* m, const char* key_str, int key_len, bool* out_found = nullptr);
// Own-property lookup that folds the "was it present?" flag into the result.
// js_map_own_or yields `fallback` for an absent property; js_map_own_flag
// coerces to boolean, yielding `dflt` when absent.
static inline Item js_map_own_or(Map* m, const char* key_str, int key_len, Item fallback) {
    bool found = false;
    Item value = js_map_shape_lookup(m, key_str, key_len, &found);
    return found ? value : fallback;
}
static inline bool js_map_own_flag(Map* m, const char* key_str, int key_len, bool dflt) {
    bool found = false;
    Item value = js_map_shape_lookup(m, key_str, key_len, &found);
    return found ? it2b(js_to_boolean(value)) : dflt;
}
Item js_check_array_sym_iterator();
extern "C" void js_intrinsic_note_property_mutation(Item object, Item key);
void js_note_event_handler_property_set(Item object, Item key, Item value);
bool js_shape_write_same_size_slot(TypeMap* tm, ShapeEntry* entry, void* data, Item value);
void js_regex_cache_reset();
void js_module_cache_reset(bool reset_provider_namespaces);
void js_reset_transient_call_state();
void js_decimal_number_egress_warning_reset();
void js_262_agent_reset_state();
extern "C" void js_cjs_metadata_reset(void);
extern "C" void js_proto_snapshot_invalidate(void);
extern "C" void js_process_reset_listeners(void);
void js_func_cache_reset();
extern "C" void js_function_set_prototype(Item fn_item, Item proto);
void js_builtin_cache_reset();
double js_get_number(Item value);

extern "C" Item js_number_function(Item value);
enum JsNumericPrototypeOp {
    JS_NUMERIC_TO_STRING,
    JS_NUMERIC_VALUE_OF,
    JS_NUMERIC_TO_FIXED,
    JS_NUMERIC_TO_PRECISION,
    JS_NUMERIC_TO_EXPONENTIAL,
    JS_NUMERIC_TO_LOCALE_STRING,
};
Item js_numeric_prototype_algorithm(Item number, JsNumericPrototypeOp operation,
    Item* args, int arg_count);
Item js_iterator_prototype_for_object(Item object);
Item js_abort_signal_follow(Item source);
extern "C" bool js_typed_array_is_out_of_bounds_item(Item ta_item);
extern "C" Item js_object_define_property(Item obj, Item name, Item descriptor);
extern "C" Item js_has_own_property(Item obj, Item key);
extern "C" Item js_object_has_own(Item obj, Item key);
extern "C" Item js_object_prototype_has_own_property(Item this_val, Item key);

void js_double_to_string(double d, char* out, int out_size);
bool js_ta_proto_chain_set(Item object, Item key, Item value, Item receiver,
                           bool bypass_accessor_dispatch, Item* out_result);
bool js_array_ta_proto_numeric_set(Item array, Item key, bool* no_op);

static inline bool js_is_symbol(Item v) {
    return get_type_id(v) == LMD_TYPE_SYMBOL &&
        symbol_has_js_identity(v.get_safe_symbol());
}

static inline bool js_is_native_bigint_egress(Item v) {
    TypeId type = get_type_id(v);
    return type == LMD_TYPE_INT64 || type == LMD_TYPE_UINT64;
}

static inline bool js_is_bigint_egress(Item v) {
    return collection_bigint(v) || js_is_native_bigint_egress(v);
}

static inline Item js_native_bigint_to_bigint(Item v) {
    TypeId type = get_type_id(v);
    // Lambda int64/uint64 have a JS BigInt FFI face; canonicalize before using
    // BigInt runtime helpers, which operate on the mpdec-unlimited backing.
    if (type == LMD_TYPE_INT64) return bigint_from_int64(it2l(v));
    if (type == LMD_TYPE_UINT64) {
        uint64_t* ptr = (uint64_t*)(uintptr_t)(v.item & 0x00FFFFFFFFFFFFFFULL);
        if (!ptr) return ItemError;
        char buf[32];
        int len = snprintf(buf, sizeof(buf), "%llu", (unsigned long long)*ptr);
        return bigint_from_string(buf, len);
    }
    return v;
}

static inline Item js_check_bigint_arithmetic(Item left, Item right) {
    bool lbig = collection_bigint(left);
    bool rbig = collection_bigint(right);
    if (lbig != rbig) {
        return js_throw_type_error("Cannot mix BigInt and other types, use explicit conversions");
    }
    return ItemNull;
}

static inline bool js_is_deleted_sentinel(Item val) {
    return lam::is_hole_sentinel(val);
}

static inline bool js_key_is_symbol(Item key) {
    Symbol* symbol = get_type_id(key) == LMD_TYPE_SYMBOL ? key.get_safe_symbol() : NULL;
    return symbol && symbol->kind != SYMBOL_LAMBDA_NAME;
}

extern "C" NameId js_symbol_name_id(Item sym);

static inline Item js_symbol_to_key(Item sym) {
    NameId semantic_id = js_symbol_name_id(sym);
    if (semantic_id != NAME_ID_NONE) {
        // Every JS Symbol retains the transitional NameId property route.
        // Value identity stays on its core Symbol pointer.
        NameRef semantic_key = name_pool_resolve_id(
            context ? context->name_pool : NULL, semantic_id);
        if (semantic_key) return (Item){.item = s2it(semantic_key)};
    }
    // A Symbol without a registered NameId is invalid runtime
    // state; manufacturing a printable string here would alias a user key.
    return ItemNull;
}

// Ordinary shapes retain NameId-backed keys while a JavaScript Symbol stays a
// direct Symbol value at every ECMAScript-observable boundary.  Call this only
// immediately before shape/slot storage or lookup; Proxy traps and
// ToPropertyKey must retain the original Symbol.
static inline Item js_property_storage_key(Item key) {
    return js_key_is_symbol(key) ? js_symbol_to_key(key) : key;
}

#endif

bool js_runtime_owner_is_current(Context* runtime, const char* boundary);
extern "C" Item js_vm_swap_global_this(Item next_global);
extern "C" Item js_bound_function_target(Item func_item);
