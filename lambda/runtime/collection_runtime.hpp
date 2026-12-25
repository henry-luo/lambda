#pragma once

#include "../lambda-data.hpp"

bool array_store_boxed_slow(Array* array, int64_t index, Item value, const Item* fill);

// A materializing caller supplies a fill for gaps and publishes length here.
// No scalar home, growth or gap means a single non-collecting slot write.
static inline bool array_store_boxed(Array* array, int64_t index, Item value, const Item* fill) {
    if (!array || index < 0 || index == INT64_MAX || array_has_native_lane(array)) return false;
    if (array->items && index <= array->length && index < array->capacity - array->extra &&
            !lambda_item_uses_scalar_home(value)) {
        array->items[index] = value;
        if (fill && index == array->length) array->length++;
        return true;
    }
    return array_store_boxed_slow(array, index, value, fill);
}
