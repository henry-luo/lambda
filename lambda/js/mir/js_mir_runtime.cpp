#include "js_mir_runtime.h"
#include "../js_runtime.h"
#include "../js_runtime_internal.hpp"
#include "../js_host_hooks.h"
#include "lambda/input/input.hpp"
#include "../../runtime/lambda-root-frame.hpp"
#include "../../runtime/collection_runtime.hpp"
#include "../../runtime/lambda-error.h"
#include "lambda/core/lambda-decimal.hpp"
#include "../../runtime/ast-core.hpp"
#include "lib/utf.h"
#include "lib/str.h"
#include "lib/strbuf.h"
#include "lib/mem.h"

extern "C" int64_t mvp_lmd_truthy(Item value) {
    return js_is_truthy(value);
}

extern "C" Item mvp_lmd_fail(int64_t kind, int64_t site, const char* detail) {
    static const char* messages[] = {"MVP capability error", "ReferenceError",
        "TypeError", "RangeError", "MVP allocation failed", "SyntaxError"};
    static const LambdaErrorCode codes[] = {ERR_NOT_IMPLEMENTED,
        ERR_UNDEFINED_VARIABLE, ERR_TYPE_MISMATCH, ERR_INDEX_OUT_OF_BOUNDS,
        ERR_POOL_EXHAUSTED, ERR_SYNTAX_ERROR};
    SourceLocation location = {};
    location.column = (int)site + 1;
    if (kind < 0 || kind > LMD_MVP_SYNTAX) kind = LMD_MVP_CAPABILITY;
    if (kind == LMD_MVP_CAPABILITY || kind == LMD_MVP_MEMORY) {
        MvpLmdLibraryState* state = mvp_lmd_program_library();
        // an engine admission/allocation failure is not a JS throw that finally may replace.
        if (state && !state->abort_kind) {
            state->abort_kind = (int)kind + 1;
            state->abort_site = site;
        }
    }
    char message[96];
    snprintf(message, sizeof(message), "%s at byte %lld", messages[kind], (long long)site);
    LambdaError* error = err_create_heap(codes[kind], detail ? detail : message, &location);
    return error ? err2it(error) : Item{.item = ITEM_ERROR};
}

extern "C" Item mvp_lmd_number_to_radix_string(double value, double radix) {
    // ordinary String conversion always supplies radix ten; validate only the optional radix path.
    if (radix != 10) {
        radix = trunc(radix);
        if (!isfinite(radix) || radix < 2 || radix > 36) return mvp_lmd_fail(LMD_MVP_RANGE, 0);
        if (radix != 10 && isfinite(value)) {
            // fractional radix conversion shares the ordinary Number algorithm.
            if (value != trunc(value)) {
                RootFrame roots(1);
                Rooted<Item> number(roots, push_d(value));
                Item argument = {.item = i2it((int64_t)radix)};
                return js_numeric_prototype_algorithm(number.get(), JS_NUMERIC_TO_STRING, &argument, 1);
            }
            Item integer = bigint_from_double(value);
            return item_is_error(integer) ? integer : mvp_lmd_bigint_to_string(integer, radix);
        }
    }
    return mvp_lmd_number_to_string(value);
}

extern "C" Item mvp_lmd_number_to_string(double value) {
    // small array keys share Lambda's immortal ASCII strings, including -0 -> "0".
    if (value >= 0 && value <= 9 && value == (int)value) {
        String* digit = get_ascii_char_string((unsigned char)('0' + (int)value));
        if (digit) return Item{.item = s2it(digit)};
    }
    char buffer[64];
    js_double_to_string(value, buffer, sizeof(buffer));
    String* string = heap_strcpy(buffer, strlen(buffer));
    return string ? Item{.item = s2it(string)} : mvp_lmd_fail(LMD_MVP_MEMORY, 0);
}

extern "C" Item mvp_lmd_number_to_fixed(double value, double digits) {
    digits = isnan(digits) ? 0 : trunc(digits);
    if (digits < 0 || digits > 100) return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    if (!isfinite(value) || fabs(value) >= 1e21) return mvp_lmd_number_to_string(value);
    char buffer[128];
    if (!lambda_finite_double_to_fixed(value, (int)digits, true, buffer, sizeof(buffer)))
        return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    String* result = heap_strcpy(buffer, strlen(buffer));
    return result ? Item{.item = s2it(result)} : mvp_lmd_fail(LMD_MVP_MEMORY, 0);
}

extern "C" Item mvp_lmd_primitive_to_number(Item value, int64_t explicit_number) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_SYMBOL) return mvp_lmd_fail(LMD_MVP_TYPE, 0);
    if (mvp_lmd_is_object(value)) {
        RootFrame roots(1);
        if (!roots.valid()) return ItemError;
        Rooted<Item> primitive(roots, mvp_lmd_to_primitive(value, 1));
        return item_is_error(primitive.get()) ? primitive.get() : mvp_lmd_primitive_to_number(primitive.get(), explicit_number);
    }
    if (type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT) return value;
    if (type == LMD_TYPE_DECIMAL) return explicit_number ? push_d(bigint_to_double(value)) : mvp_lmd_fail(LMD_MVP_TYPE, 0);
    if (type == LMD_TYPE_STRING) return push_d(js_string_to_number(value.get_string()));
    if (type == LMD_TYPE_NULL) return Item{.item = i2it(0)};
    if (type == LMD_TYPE_BOOL) return Item{.item = i2it(value.bool_val)};
    if (type == LMD_TYPE_UNDEFINED) return push_d(NAN);
    return mvp_lmd_fail(LMD_MVP_CAPABILITY, 0);
}
extern "C" Item mvp_lmd_primitive_to_string(Item value, int64_t library_objects) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_SYMBOL) {
        if (!(library_objects & 2)) return mvp_lmd_fail(LMD_MVP_TYPE, 0);
        StrBuf* buffer = strbuf_new();
        if (!buffer) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
        strbuf_append_str(buffer, "Symbol(");
        strbuf_append_str_n(buffer, value.get_symbol()->chars, value.get_symbol()->len);
        strbuf_append_char(buffer, ')');
        String* result = heap_strcpy(buffer->str, buffer->length); strbuf_free(buffer);
        return result ? Item{.item = s2it(result)} : mvp_lmd_fail(LMD_MVP_MEMORY, 0);
    }
    if (type == LMD_TYPE_STRING) return value;
    if (mvp_lmd_is_object(value)) {
        RootFrame roots(1);
        if (!roots.valid()) return ItemError;
        Rooted<Item> primitive(roots, mvp_lmd_to_primitive(value, 2, library_objects & 1));
        // String(symbol) permits only a directly supplied Symbol; an object's
        // ToPrimitive result still undergoes ordinary ToString.
        return item_is_error(primitive.get()) ? primitive.get() : mvp_lmd_primitive_to_string(primitive.get(), library_objects & 1);
    }
    if (type == LMD_TYPE_DECIMAL) return mvp_lmd_bigint_to_string(value, 10);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT) return mvp_lmd_number_to_string(it2d(value));
    // foreign scalar formatting uses the shared membrane; i64/u64 keep their
    // exact BigInt representation (S4.9.1), and datetime keeps host semantics.
    if (type == LMD_TYPE_INT64 || type == LMD_TYPE_UINT64 || type == LMD_TYPE_DTIME)
        return js_to_string(value);
    const char* text = type == LMD_TYPE_NULL ? "null" : type == LMD_TYPE_UNDEFINED ? "undefined" :
        type == LMD_TYPE_BOOL ? (value.bool_val ? "true" : "false") : NULL;
    if (!text) return mvp_lmd_fail(LMD_MVP_CAPABILITY, 0);
    String* result = heap_strcpy(text, strlen(text));
    return result ? Item{.item = s2it(result)} : mvp_lmd_fail(LMD_MVP_MEMORY, 0);
}

extern "C" Item mvp_lmd_bigint_to_string(Item value, double radix) {
    if (get_type_id(value) != LMD_TYPE_DECIMAL) return mvp_lmd_fail(LMD_MVP_TYPE, 0);
    radix = trunc(radix);
    if (!(radix >= 2 && radix <= 36)) return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    char* bytes = bigint_to_cstring_radix(value, (int)radix);
    if (!bytes) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
    String* result = heap_strcpy(bytes, strlen(bytes));
    mem_free(bytes);
    return result ? Item{.item = s2it(result)} : mvp_lmd_fail(LMD_MVP_MEMORY, 0);
}

extern "C" Item mvp_lmd_bigint_binary(Item left, Item right, int64_t operation) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> a(roots, left), b(roots, right);
    bool lb = get_type_id(left) == LMD_TYPE_DECIMAL, rb = get_type_id(right) == LMD_TYPE_DECIMAL;
    if (lb) {
        if (operation == OPERATOR_NEG) return bigint_neg(a.get());
        if (operation == OPERATOR_JS_BIT_NOT) return bigint_bitwise_not(a.get());
        if (operation == OPERATOR_JS_INCREMENT) return bigint_inc(a.get());
        if (operation == OPERATOR_JS_DECREMENT) return bigint_dec(a.get());
    }
    bool equality = operation == OPERATOR_EQ || operation == OPERATOR_NE ||
        operation == OPERATOR_JS_STRICT_EQ || operation == OPERATOR_JS_STRICT_NE;
    bool comparison = equality || operation == OPERATOR_LT || operation == OPERATOR_LE ||
        operation == OPERATOR_GT || operation == OPERATOR_GE;
    if (comparison) {
        int order = 0; bool unordered = false;
        if (lb && rb) order = bigint_cmp(a.get(), b.get());
        else {
            Item other = lb ? b.get() : a.get();
            TypeId type = get_type_id(other);
            if (operation == OPERATOR_JS_STRICT_EQ || operation == OPERATOR_JS_STRICT_NE ||
                    (equality && (type == LMD_TYPE_NULL || type == LMD_TYPE_UNDEFINED || type == LMD_TYPE_SYMBOL))) unordered = true;
            else if (type == LMD_TYPE_SYMBOL) return mvp_lmd_fail(LMD_MVP_TYPE, 0);
            else if (type == LMD_TYPE_STRING) {
                Item parsed = bigint_from_string(other.get_string()->chars, other.get_string()->len);
                if (item_is_error(parsed)) unordered = true;
                else { if (lb) b.set(parsed); else a.set(parsed); order = bigint_cmp(a.get(), b.get()); }
            } else {
                double number = type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT ? it2d(other) :
                    type == LMD_TYPE_BOOL ? (double)(other.item & 1) : type == LMD_TYPE_NULL ? 0 : NAN;
                if (type != LMD_TYPE_INT && type != LMD_TYPE_FLOAT && type != LMD_TYPE_BOOL &&
                        type != LMD_TYPE_NULL && type != LMD_TYPE_UNDEFINED)
                    return mvp_lmd_fail(LMD_MVP_CAPABILITY, 0);
                unordered = isnan(number);
                if (!unordered) order = lb ? bigint_cmp_double(a.get(), number) : -bigint_cmp_double(b.get(), number);
            }
        }
        bool result = !unordered && (equality ? order == 0 : operation == OPERATOR_LT ? order < 0 :
            operation == OPERATOR_LE ? order <= 0 : operation == OPERATOR_GT ? order > 0 : order >= 0);
        if (operation == OPERATOR_NE || operation == OPERATOR_JS_STRICT_NE) result = !result;
        return Item{.item = b2it(result)};
    }
    if (!lb || !rb) return mvp_lmd_fail(LMD_MVP_TYPE, 0);
    if ((operation == OPERATOR_DIV || operation == OPERATOR_MOD) && bigint_is_zero(b.get()))
        return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    if (operation == OPERATOR_JS_EXP && bigint_is_negative(b.get())) return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    // Lambda owns integer storage and arithmetic; this adapter only selects JS operations and errors.
    static const struct { int operation; Item (*apply)(Item, Item); } operations[] = {
        {OPERATOR_ADD, bigint_add}, {OPERATOR_SUB, bigint_sub}, {OPERATOR_MUL, bigint_mul},
        {OPERATOR_DIV, bigint_div}, {OPERATOR_MOD, bigint_mod}, {OPERATOR_JS_EXP, bigint_pow},
        {OPERATOR_JS_BIT_AND, bigint_bitwise_and}, {OPERATOR_JS_BIT_OR, bigint_bitwise_or},
        {OPERATOR_JS_BIT_XOR, bigint_bitwise_xor}, {OPERATOR_JS_LSHIFT, bigint_left_shift},
        {OPERATOR_JS_RSHIFT, bigint_right_shift}};
    for (const auto& entry : operations) if (entry.operation == operation) return entry.apply(a.get(), b.get());
    return mvp_lmd_fail(LMD_MVP_TYPE, 0);
}

extern "C" Item mvp_lmd_string_concat(Item left, Item right) {
    // audited MIR callers precisely root both arguments across the shared join's allocation.
    // strings are immutable; the shared buffer join may reuse only exclusive buffers.
    String* joined = fn_strcat(fn_string_freeze(left.get_string()),
        fn_string_freeze(right.get_string()));
    if (!joined || joined == &STR_ERROR) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
    return Item{.item = s2it(fn_string_freeze(joined))};
}

extern "C" int64_t mvp_lmd_string_compare(Item left, Item right) {
    String* l = left.get_string();
    String* r = right.get_string();
    if (l == r) return 0;
    // ASCII byte order is UTF-16 order; retain the shared decoder for all other strings.
    if (l->is_ascii && r->is_ascii) return str_cmp(l->chars, l->len, r->chars, r->len);
    return utf16_compare(l->chars, l->len, r->chars, r->len);
}

extern "C" Item mvp_lmd_string_at(Item value, double index, int64_t mode) {
    uint32_t unit = 0;
    bool present = mode == LMD_STRING_FROM_CODE || mode == LMD_STRING_FROM_POINT;
    if (mode == LMD_STRING_FROM_POINT && !(index >= 0 && index <= 0x10ffff && index == trunc(index)))
        return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    if (present) unit = mode == LMD_STRING_FROM_POINT ? (uint32_t)index : (uint16_t)(uint32_t)index;
    else {
        String* string = value.get_string();
        index = isnan(index) ? 0 : trunc(index);
        if (index >= 0 && index < string->len) {
            if (string->is_ascii) { unit = (uint8_t)string->chars[(uint32_t)index]; present = true; }
            else {
                // both executors retain the same precisely rooted UTF-16 cursor.
                int decoded = js_string_utf16_code_unit_at(string, (int64_t)index);
                present = decoded >= 0;
                unit = (uint32_t)decoded;
            }
        }
    }
    if (mode == LMD_STRING_CODE) return Item{.item = present ? i2it(unit) : LAMBDA_IEEE_NAN_BITS};
    if (!present && mode == LMD_STRING_INDEX) return Item{.item = ITEM_JS_UNDEFINED};
    // share Lambda's immutable character table; UTF-16 non-ASCII units retain WTF-8 allocation.
    if (present && unit < 128) {
        String* shared = get_ascii_char_string((unsigned char)unit);
        if (shared) return Item{.item = s2it(shared)};
    }
    char bytes[4];
    size_t length = present ? utf8_encode_wtf8(unit, bytes) : 0;
    String* result = heap_strcpy(bytes, length);
    return result ? Item{.item = s2it(result)} : mvp_lmd_fail(LMD_MVP_MEMORY, 0);
}

static bool mvp_lmd_array_prepare_sparse(Array* array) {
    if (container_js_elements_kind(array) == JS_ELEMENTS_SPARSE_TAGGED) return true;
    RootFrame roots(1);
    if (!roots.valid()) return false;
    Rooted<Array*> owner(roots, array);
    Map* properties = js_array_has_props(array) ? js_array_props(array) : array;
    SparseArrayMap* sparse = js_sparse_array_map_new(properties, type_tree_map_root(runtime_shape_tree()));
    if (!sparse) return false;
    js_elements_set_props(owner.get(), sparse);
    if (js_array_props(owner.get()) != sparse) return false;
    array = owner.get();
    for (int64_t i = array->length; i < container_dense_capacity(array); i++)
        array->items[i].item = ITEM_JS_DELETED_SENTINEL;
    container_set_js_elements_kind(array, JS_ELEMENTS_SPARSE_TAGGED);
    return true;
}
Item mvp_lmd_array_own_item(Array* array, int64_t index) {
    if (index < 0 || index >= array->length) return Item{.item = ITEM_JS_DELETED_SENTINEL};
    Item value;
    if (container_js_elements_kind(array) == JS_ELEMENTS_SPARSE_TAGGED && js_array_sparse_get(array, index, &value)) return value;
    return index < container_dense_capacity(array) ? array->items[index] : Item{.item = ITEM_JS_DELETED_SENTINEL};
}
Item mvp_lmd_array_adopt_realm(Item value) {
    if (item_is_error(value)) return value;
    // host initialization can allocate private arrays before the realm's slots exist.
    if (mvp_lmd_foreign_library && mvp_lmd_foreign_library->values) {
        Item prototype = mvp_lmd_foreign_library->values[LMD_LIBRARY_ARRAY_PROTOTYPE];
        if (mvp_lmd_is_object(prototype)) {
            Item linked = mvp_lmd_set_prototype(value, prototype);
            if (item_is_error(linked)) return linked;
        }
    }
    return value;
}
extern "C" Item mvp_lmd_array_new(int64_t length) {
    if (length < 0 || length > UINT32_MAX) return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    Array* result = array();
    if (!result) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
    Item linked = mvp_lmd_array_adopt_realm(Item{.array = result});
    if (item_is_error(linked)) return linked;
    // empty arrays need no handoff buffer; both growth helpers own precise roots during allocation.
    if (!length) return Item{.array = result};
    if (js_array_should_keep_length_sparse(result, length)) {
        if (!mvp_lmd_array_prepare_sparse(result)) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
        result->length = length;
        return Item{.array = result};
    }
    if (!array_reserve_append_slots(result, length))
        return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
    // reuse the shared non-value sentinel; explicit undefined remains an own element.
    for (int64_t i = 0; i < length; i++) result->items[i].item = ITEM_JS_DELETED_SENTINEL;
    result->length = length;
    return Item{.array = result};
}

extern "C" Item mvp_lmd_array_from_recipe(const JsStaticLiteralRecipe* recipe) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Array*> output(roots, array());
    Rooted<Item> value(roots, ItemNull);
    if (!output.get() || !array_reserve_append_slots(output.get(), (int64_t)recipe->length * 2))
        return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
    for (int i = 0; i < recipe->length; i++) {
        const JsStaticLiteralRecipe* child = &recipe->children[i];
        value.set(child->kind == JS_STATIC_LITERAL_ARRAY ? mvp_lmd_array_from_recipe(child)
            : Item{.item = child->immediate});
        if (item_is_error(value.get())) return value.get();
        // array_set gives wide scalars destination-owned homes; publish only initialized slots to GC.
        array_set(output.get(), i, value.get());
        output.get()->length = i + 1;
    }
    return Item{.array = output.get()};
}

extern "C" Item mvp_lmd_array_resize(Item owner, int64_t length) {
    if (length < 0 || length > UINT32_MAX) return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> held(roots, owner);
    int64_t old_length = owner.array->length;
    if (container_js_elements_kind(owner.array) == JS_ELEMENTS_SPARSE_TAGGED ||
            js_array_should_keep_length_sparse(owner.array, length)) {
        if (!mvp_lmd_array_prepare_sparse(held.get().array)) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
        if (length < old_length) {
            int64_t count = js_array_sparse_collect_indices(held.get(), length, old_length, NULL, 0);
            int64_t* indices = count ? (int64_t*)mem_alloc(count * sizeof(int64_t), MEM_CAT_TEMP) : NULL;
            if (count && !indices) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
            js_array_sparse_collect_indices(held.get(), length, old_length, indices, count);
            for (int64_t i = 0; i < count; i++) js_array_sparse_delete_index(held.get(), indices[i]);
            mem_free(indices);
            int64_t end = container_dense_capacity(held.get().array);
            for (int64_t i = length; i < end; i++) held.get().array->items[i].item = ITEM_JS_DELETED_SENTINEL;
        }
        held.get().array->length = length;
        return held.get();
    }
    if (length > old_length) {
        if (!array_reserve_append_slots(held.get().array, length - old_length))
            return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
        // shrinking then regrowing must never resurrect removed elements or scalar homes.
        for (int64_t i = old_length; i < length; i++)
            held.get().array->items[i].item = ITEM_JS_DELETED_SENTINEL;
    }
    held.get().array->length = length;
    return held.get();
}

template<bool Mapping = false>
static Item flatten_into(Item output, Item source, double depth, int nesting, int64_t* destination,
        bool fresh, int64_t length = -1, Item* mapping = nullptr) {
    // nested arrays remain roots across destination growth; holes have no flattened element.
    if (nesting > 512) return mvp_lmd_fail(LMD_MVP_RANGE, 0);
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> target(roots, output), input(roots, source), element(roots, ItemNull);
    uint64_t home = 0;
    if (length < 0) {
        Item extent = mvp_lmd_sequence_length(input.get());
        if (item_is_error(extent)) return extent;
        length = it2i(extent);
    }
    for (int64_t i = 0; i < length; i++) {
        Item value = mvp_lmd_array_index_property(input.get(), i, ItemNull, LMD_PROP_PRESENT);
        if (item_is_error(value)) return value;
        if (value.item == ITEM_JS_DELETED_SENTINEL) continue;
        element.set(lambda_item_adopt_scalar_home(value, &home));
        if constexpr (Mapping) {
            Item args[] = {element.get(), Item{.item = i2it(i)}, input.get()};
            Item mapped = mvp_lmd_class_invoke(mapping[0], mapping[1], args, 3, Item{.item = ITEM_JS_UNDEFINED});
            if (item_is_error(mapped)) return mapped;
            element.set(lambda_item_adopt_scalar_home(mapped, &home));
        }
        Item nested = depth > 0 ? mvp_lmd_array_is_array(element.get()) : Item{.item = ITEM_FALSE};
        if (item_is_error(nested)) return nested;
        Item result;
        if (nested.item == ITEM_TRUE)
            result = flatten_into(target.get(), element.get(), depth - 1, nesting + 1, destination, fresh);
        else {
            if (*destination >= 9007199254740991LL) return mvp_lmd_fail(LMD_MVP_TYPE, 0);
            result = mvp_lmd_array_index_property(target.get(), (*destination)++, element.get(),
                LMD_PROP_CREATE_DATA | (fresh ? LMD_PROP_OWN_STORAGE : 0));
        }
        if (item_is_error(result)) return result;
    }
    return target.get();
}
extern "C" Item mvp_lmd_array_flatten(Item source, double depth, int64_t length, Item* mapping) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> input(roots, source);
    if (length < 0) {
        Item extent = mvp_lmd_sequence_length(input.get());
        if (item_is_error(extent)) return extent;
        length = it2i(extent);
    }
    // intrinsic targets stay private throughout recursion; user species retain full definition semantics.
    bool fresh = false;
    Item output = mvp_lmd_array_species_create(input.get(), 0, &fresh);
    if (item_is_error(output)) return output;
    int64_t destination = 0;
    if (mapping) return flatten_into<true>(output, input.get(), depth, 0, &destination, fresh, length, mapping);
    return flatten_into(output, input.get(), isnan(depth) ? 0 : fmax(0, trunc(depth)), 0, &destination, fresh, length);
}

extern "C" double mvp_lmd_number_pow(double base, double exponent) {
    if (exponent == 0) return 1;
    if (isnan(exponent) || isnan(base)) return NAN;
    if (isinf(exponent) && fabs(base) == 1) return NAN;
    return pow(base, exponent);
}

extern "C" int64_t mvp_lmd_string_key(String* s, int64_t typed) {
    if (property_key_requires_identity(s)) return -2;
    if (s->len == 6 && memcmp(s->chars, "length", 6) == 0) return -1;
    if (typed) {
        if (s->len == 4 && memcmp(s->chars, "fill", 4) == 0) return -4;
        double value;
        bool negative_zero;
        if (!js_ta_key_canonical_numeric(Item{.item = s2it(s)}, &value, &negative_zero)) return -2;
        if (negative_zero) return -3;
        // canonical but invalid indices must not become ordinary named properties.
        return value >= 0 && value <= INT53_MAX && value == trunc(value) ? (int64_t)value : -3;
    }
    uint32_t index;
    return js_property_name_to_array_index(s->chars, (int)s->len, &index) ? (int64_t)index : -2;
}

static inline Item store_dense_element(Array* array, uint32_t index, Item value) {
    const Item hole = {.item = ITEM_JS_DELETED_SENTINEL};
    if (!array_store_boxed(array, index, value, &hole)) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
    return array->items[index];
}

extern "C" Item mvp_lmd_array_store(Item owner, uint32_t index, Item value) {
    Array* immediate = owner.array;
    bool sparse = container_js_elements_kind(immediate) == JS_ELEMENTS_SPARSE_TAGGED;
    // existing dense slots and an append within capacity require no density scan.
    if (!sparse && index <= (uint64_t)immediate->length &&
            index < (uint64_t)(immediate->capacity - immediate->extra)) {
        return store_dense_element(immediate, index, value);
    }
    if (sparse ||
            js_array_should_store_sparse_for_index(owner.array, index)) {
        RootFrame roots(2);
        if (!roots.valid()) return ItemError;
        uint64_t home = 0;
        Rooted<Item> held(roots, owner), item(roots, lambda_item_adopt_scalar_home(value, &home));
        if (!mvp_lmd_array_prepare_sparse(held.get().array)) return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
        if (value.item == ITEM_JS_DELETED_SENTINEL) js_array_sparse_delete_index(held.get(), index);
        else if (!js_sparse_array_map_set((SparseArrayMap*)js_array_props(held.get().array), index, item.get()))
            return mvp_lmd_fail(LMD_MVP_MEMORY, 0);
        Array* array = held.get().array;
        if (index < container_dense_capacity(array)) array->items[index].item = ITEM_JS_DELETED_SENTINEL;
        if (index >= array->length) array->length = (int64_t)index + 1;
        js_array_try_promote_sparse_dense(held.get(), true);
        return lambda_item_uses_scalar_home(item.get()) ? push_d(it2d(item.get())) : item.get();
    }
    return store_dense_element(owner.array, index, value);
}
