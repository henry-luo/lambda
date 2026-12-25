#pragma once

#include "../lambda-data.hpp"
#include "lambda/core/lambda-decimal.hpp"
#include "lib/hashmap.h"
#include "lib/mem.h"
#include <math.h>
#include <string.h>

// SameValueZero for the common Number domain. Host INT64 values participate
// only in stores with that numeric contract. JS BigInt ingress is separate.
static inline bool collection_number_type(TypeId type, bool wide = false) {
    return type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT || (wide && type == LMD_TYPE_INT64);
}

static inline double collection_number(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT) return (double)it2i(value);
    return type == LMD_TYPE_INT64 ? (double)it2l(value) : it2d(value);
}

static inline uint64_t collection_number_bits(double number) {
    if (number == 0) return 0;
    if (isnan(number)) return UINT64_C(0x7ff8000000000000);
    uint64_t bits;
    memcpy(&bits, &number, sizeof(bits));
    return bits;
}

static inline bool collection_numbers_equal(double a, double b, bool signed_zero = false) {
    if (a != b) return isnan(a) && isnan(b);
    return !signed_zero || a != 0 || signbit(a) == signbit(b);
}

static inline bool collection_bigint(Item key) {
    if (get_type_id(key) != LMD_TYPE_DECIMAL) return false;
    Decimal* decimal = key.get_decimal();
    return decimal && decimal->storage_kind == DECIMAL_BIGINT;
}

static inline uint64_t collection_bigint_hash(Item key) {
    char* digits = bigint_to_cstring_radix(key, 10);
    uint64_t hash = digits ? hashmap_sip(digits, strlen(digits), 3, 0) : 0;
    mem_free(digits);
    return hash;
}

static inline bool collection_key_equal(Item a, Item b, bool wide, bool signed_zero = false) {
    if (a.item == b.item) return true;
    TypeId left = get_type_id(a), right = get_type_id(b);
    if (left == LMD_TYPE_INT && right == LMD_TYPE_INT) return false;
    if (collection_number_type(left, wide) && collection_number_type(right, wide))
        return collection_numbers_equal(collection_number(a), collection_number(b), signed_zero);
    if (left != right) return false;
    if (left == LMD_TYPE_STRING) {
        String* x = a.get_string();
        String* y = b.get_string();
        return x->len == y->len && !memcmp(x->chars, y->chars, x->len);
    }
    return collection_bigint(a) && collection_bigint(b) && bigint_cmp(a, b) == 0;
}
