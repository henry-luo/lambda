#include "type_contract.hpp"
#include "collection_runtime.hpp"
#include "../js/js_host_abi.h"
#include "../lambda-data.hpp"
#include "lambda-number-runtime.hpp"
#include "lambda/core/collection_storage.h"
#include "lambda/io/input-allocation-context.h"
#include "lambda/io/mark_output_builder.hpp"
#include "heap_api.h"
#include "render_map.h"
#include "lib/log.h"
#include <limits.h>

extern __thread EvalContext* context;
extern __thread Context* input_context;
static Arena* ui_collection_arena(const List* owner) {
    // UI-mode elements are arena-owned and therefore cannot keep a GC data
    // buffer alive. Every buffer reachable from one must use the same arena.
    if (context && context->ui_mode && context->arena && arena_owns(context->arena, owner)) {
        return context->arena;
    }
    if (input_allocation_context && input_allocation_context->ui_mode &&
            input_allocation_context->arena && arena_owns(input_allocation_context->arena, owner)) {
        return input_allocation_context->arena;
    }
    return nullptr;
}

static void list_release_js_runtime_items(List* list) {
    if (!list || list->type_id != LMD_TYPE_ARRAY ||
            (list->reserved_state & CONTAINER_STATE_JS_RUNTIME_ITEMS) == 0) {
        return;
    }
    // JS may hand a dense external buffer to generic collection growth. The
    // copied replacement is GC-owned, so unlink and free the old buffer before
    // publishing it rather than leaving a stale external owner record.
    js_array_runtime_items_release((Array*)list);
}

static bool list_reserve_capacity(List* list, int64_t required_capacity,
        Arena* arena) {
    if (!list || required_capacity <= list->capacity) return list != nullptr;
    if (required_capacity <= 0) return false;
    // Arena-owned UI elements are not GC roots. Keep their child buffers in
    // the result arena so a collection cannot reclaim a live DOM child list.
    if (!arena) {
        Arena* ui_arena = ui_collection_arena(list);
        // UI mode does not change ownership of temporary runtime arrays.
        if (ui_arena) arena = ui_arena;
    }
    // Markup parsers build Input-owned lists outside an EvalContext.
    if (!arena && input_allocation_context) {
        arena = input_allocation_context->arena;
    }
    int64_t previous_capacity = list->capacity;
    int64_t new_capacity = required_capacity;
    Item* old_items = list->items;
    size_t slot_size = array_has_native_lane((Array*)list)
        ? array_native_lane_slot_size((Array*)list) : sizeof(Item);
    if ((uint64_t)new_capacity > SIZE_MAX / slot_size) return false;
    size_t new_size = (size_t)new_capacity * slot_size;

    if (arena && (old_items == nullptr || arena_owns(arena, old_items))) {
        Item* new_items = (Item*)arena_alloc(arena, new_size);
        if (!new_items) return false;
        if (old_items && previous_capacity > 0) {
            memcpy(new_items, old_items, (size_t)previous_capacity * slot_size);
        }
        list_relocate_owned_tail(list, old_items, previous_capacity, new_items, new_capacity);
        list_release_js_runtime_items(list);
        list->items = new_items;
        list->capacity = new_capacity;
        return true;
    }

    RootFrame roots(1);
    Rooted<List*> rooted_list(roots, list);
    Item* new_items = (Item*)heap_data_alloc_uninit(new_size);
    list = rooted_list.get();
    if (!new_items) return false;

    // Collection may compact the old buffer. Reload the rooted owner before
    // copying so a runtime growth path never dereferences nursery storage.
    old_items = list->items;
    // only the uncopied slots need zeroing, including spare slots a JS
    // caller can expose later when it grows the logical length.
    size_t copied_size = old_items ? (size_t)previous_capacity * slot_size : 0;
    if (copied_size) memcpy(new_items, old_items, copied_size);
    memset((char*)new_items + copied_size, 0, new_size - copied_size);
    list_relocate_owned_tail(list, old_items, previous_capacity, new_items, new_capacity);
    list_release_js_runtime_items(list);
    list->items = new_items;
    list->capacity = new_capacity;
    return true;
}

void expand_list(List* list, Arena* arena) {
    if (!list) return;
    int64_t previous_capacity = list->capacity;
    int64_t new_capacity = previous_capacity == 0 ? 8 :
        (previous_capacity > INT64_MAX / 2 ? INT64_MAX : previous_capacity * 2);
    if (new_capacity <= previous_capacity) return;
    (void)list_reserve_capacity(list, new_capacity, arena);
}

static bool array_reserve_boxed_slots(Array* array, int64_t visible, int64_t additional) {
    if (!array || visible < 0 || additional < 0 || array->extra < 0 ||
            additional >= INT64_MAX - array->extra ||
            visible > INT64_MAX - array->extra - additional - 1) return false;
    // Keep one handoff slot between visible items and scalar payloads.
    int64_t required_capacity = visible + array->extra + additional + 1;
    if (required_capacity <= array->capacity) return true;
    // Appends must amortize like expand_list: an exact reserve made every
    // checked push onto a typed array (`push(nodes, n)` under `Node[]`)
    // reallocate and copy the whole buffer, O(n^2) to build n elements. A
    // one-shot reserve on a fresh array still gets exactly what it asked for.
    int64_t doubled = array->capacity > INT64_MAX / 2 ? INT64_MAX : array->capacity * 2;
    return list_reserve_capacity((List*)array,
        doubled > required_capacity ? doubled : required_capacity, nullptr);
}

bool array_reserve_append_slots(Array* array, int64_t append_count) {
    return array && array_reserve_boxed_slots(array, array->length, append_count);
}

// D3.2.1, D6.2.1. A scalar borrowed from this same array must survive
// growth and tail compaction. The rooted Item alone does not own its bits.
// Sequential append retains the initial eight slots and doubling policy of
// expand_list. Indexed stores can request a distant slot or compact a wide tail.
template<bool append>
static bool array_grow_for_store(Array** owner, int64_t visible, bool wide, Item* value, uint64_t* home) {
    RootFrame roots(2);
    if (!roots.valid()) return false;
    Rooted<Array*> array(roots, *owner);
    Rooted<Item> source(roots, lambda_item_adopt_scalar_home(*value, home));
    Array* a = array.get();
    if constexpr (append) {
        int64_t previous = a->capacity;
        expand_list((List*)a, nullptr);
        if (array.get()->capacity <= previous) return false;
    } else {
        // Retyping wide slots leaves retired payloads. Compact only a dense
        // runtime allocation and only on growth, never while iterating sparse data.
        if (wide && a->length > 0 && a->extra / 2 > a->length &&
                a->length <= a->capacity - a->extra && a->is_heap &&
                !(a->reserved_state & CONTAINER_STATE_JS_RUNTIME_ITEMS) &&
                !ui_collection_arena((List*)a) && !input_allocation_context) {
            Item* copy = (Item*)heap_data_alloc_uninit((size_t)a->capacity * sizeof(Item));
            if (!copy) return false;
            a = array.get();
            Item* previous = a->items;
            memset(copy, 0, (size_t)a->capacity * sizeof(Item));
            a->items = copy;
            a->extra = 0;
            array_copy_owned_items(a, 0, previous, a->length);
        }
        if (wide && a->length > a->capacity - a->extra && visible <= a->capacity - a->extra) {
            // Grow the payload tail alone. Widening the dense range would shadow
            // sparse properties, and borrowing the last dense slot loses its value.
            if (a->capacity == INT64_MAX || !list_reserve_capacity(a, a->capacity + 1, NULL)) return false;
        } else if (!array_reserve_boxed_slots(a, visible, wide ? 1 : 0)) return false;
    }
    *owner = array.get();
    *value = source.get();
    return true;
}

template<bool append>
static inline bool array_store_boxed_slot(Array* array, int64_t index, Item value, const Item* fill) {
    uint64_t home = 0;
    int64_t dense = array->capacity - array->extra;
    if constexpr (append) {
        // Leave the handoff slot available even for a narrow last element.
        if (dense - index < 2 && !array_grow_for_store<true>(&array, 0, false, &value, &home))
            return false;
    } else {
        bool wide = lambda_item_uses_scalar_home(value);
        if (array->items && index < dense && index < array->length && wide && array->extra) {
            Item previous = array->items[index];
            // The slot can move independently of its home through a reverse.
            if (lambda_item_uses_scalar_home(previous)) {
                uintptr_t pointer = previous.double_ptr;
                uintptr_t start = (uintptr_t)(array->items + dense);
                uintptr_t end = (uintptr_t)(array->items + array->capacity);
                if (pointer >= start && pointer < end && (end - pointer) % sizeof(Item) == 0) {
                    array->items[index] = lambda_item_adopt_scalar_home(value, (uint64_t*)pointer);
                    return true;
                }
            }
        }
        // A sparse logical length is not an allocation request. Only the caller
        // materializing a dense interval supplies a fill and publishes its length.
        int64_t visible = index + 1;
        int64_t existing = array->length < dense ? array->length : dense;
        if (existing > visible) visible = existing;
        if (!array->items || index >= dense || (wide && visible >= dense)) {
            if (!array_grow_for_store<false>(&array, visible, wide, &value, &home)) return false;
        }
        if (fill) for (int64_t i = array->length; i < index; i++) array->items[i] = *fill;
    }
    array_set(array, index, value);
    if (append || (fill && index >= array->length)) array->length = index + 1;
    return true;
}

bool array_store_boxed_slow(Array* array, int64_t index, Item value, const Item* fill) {
    return array_store_boxed_slot<false>(array, index, value, fill);
}

// D3.1.1: a JS array's companion property map now lives in the array's OWN
// attribute face — one tagged Item in an 8-byte buffer marked by
// ArrayPropsShape — instead of a reserved slot at the top of the elements
// buffer. The companion is still a real object (a sparse array's is a
// SparseArrayMap with extra fields); what moved inline is the pointer. This
// retires the `has_js_props` flag, the `extra` reservation, and the tail-shift
// machinery that had to rebase embedded scalars to make room.
bool js_array_has_props(const Array* arr) {
    return arr && arr->type == &ArrayPropsShape && arr->data;
}

Map* js_array_props(const Array* arr) {
    if (!js_array_has_props(arr)) return NULL;
    Item props_item = *(const Item*)arr->data;
    return get_type_id(props_item) == LMD_TYPE_MAP ? props_item.map : NULL;
}

int64_t container_dense_capacity(const Array* arr) {
    return arr && arr->capacity > arr->extra ? arr->capacity - arr->extra : 0;
}

void js_elements_set_props(Array* arr, Map* props) {
    if (!arr || !props) return;
    if (js_array_has_props(arr)) {   // replace in place
        *(Item*)arr->data = {.map = props};
        return;
    }
    // Input and constant arrays are not collector objects, so their companion
    // reference needs the JS realm's exact root rather than a nursery buffer.
    if (arr->is_immortal) {
        js_array_immortal_props_store(arr, props);
        return;
    }
    RootFrame roots(2);
    Rooted<Array*> rooted_arr(roots, arr);
    Rooted<Map*> rooted_props(roots, props);
    void* buffer = heap_data_calloc(sizeof(Item));
    if (!buffer) return;
    arr = rooted_arr.get();
    arr->type = &ArrayPropsShape;
    arr->data = buffer;
    arr->data_cap = (int)sizeof(Item);
    *(Item*)arr->data = {.map = rooted_props.get()};
}

bool array_widen_inferred_pointer_lane(Array* array) {
    if (!array || !array_has_native_lane(array) || array->rep_cert ||
            array_native_lane_kind(array) != LANE_STORAGE_POINTER) {
        return false;
    }
    // An inferred pointer lane is a representation choice, not a source
    // contract. Box its words in place before an open incompatible append so
    // erasing inference cannot change the result (D4.3.1, D4.3.3).
    for (int64_t index = 0; index < array->length; index++) {
        array->items[index] = array_native_lane_read(array, index);
    }
    array_native_lane_clear(array);
    return true;
}

// Store one value as one item: the tail shared by the sequence and verbatim
// appends (D3.3.1). A native lane stores in place or widens first; every
// other store goes through array_set, which rehomes 64-bit scalars into the
// array's own tail.
void array_append_one(Array* arr, Item item) {
    uint64_t scalar_home = 0;
    if (array_has_native_lane(arr)) {
        if (arr->length >= arr->capacity) {
            if (!array_grow_for_store<true>(&arr, 0, false, &item, &scalar_home)) return;
        }
        if (array_native_lane_store(arr, arr->length, item)) {
            arr->length++;
            return;
        }
        if (!array_widen_inferred_pointer_lane(arr)) {
            log_error("array_push: native lane rejected incompatible Item store");
            return;
        }
    }
    if (!array_store_boxed_slot<true>(arr, arr->length, item, NULL))
        log_error("array-append: cannot reserve boxed destination");
}

void array_push(Array* arr, Item item) {
    if (arr && arr->type_id == LMD_TYPE_ELEMENT) {
        list_push((List*)arr, item);
        return;
    }
    // The sequence append (D3.3.1): a list spreads wherever it lands as an
    // item (S2.5.1v2); the item-position marker of an empty list producer
    // contributes nothing (S2.5.5v2). Everything else is stored verbatim.
    // Both tests precede the native-lane store, which would otherwise keep a
    // list whole in a container lane or land the marker as `null`.
    if (item.item == ITEM_NULL_SPREADABLE) return;
    TypeId type_id = get_type_id(item);
    if (type_id == LMD_TYPE_ARRAY) {
        List* nested = item.array;
        if (nested && nested->is_spreadable) {
            RootFrame roots(2);
            Rooted<Array*> rooted_array(roots, arr);
            Rooted<Item> rooted_source(roots, item);
            for (int64_t i = 0; i < nested->length; i++) {
                arr = rooted_array.get();
                nested = rooted_source.get().array;
                // A source may carry a native lane, where `items[]` holds raw
                // payloads rather than tagged Items -- `split()` returns such a
                // list. Reading the slot directly reinterprets a `String*` as an
                // Item and yields null (D3.3.1).
                Item element = array_item_read((Array*)nested, i);
                cow_capture_value(element);  // S9.3.1: a spliced item is captured
                array_push(arr, element);
            }
            return;
        }
    } else if (type_id == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* nested = item.array_num;
        if (nested && nested->is_spreadable) {
            RootFrame roots(2);
            Rooted<Array*> rooted_array(roots, arr);
            Rooted<Item> rooted_source(roots, item);
            for (int64_t i = 0; i < rooted_source.get().array_num->length; i++) {
                array_push(rooted_array.get(), array_num_get(rooted_source.get().array_num, i));
            }
            return;
        }
    }
    array_append_one(arr, item);
}

Item pn_push(Item arr_item, Item value) {
    TypeId tid = get_type_id(arr_item);
    if (tid == LMD_TYPE_ELEMENT) {
        // S2.6.5: pushing onto an element appends content -- the content
        // append drops null and "", splices a list, and merges adjacent text
        Element* element = (Element*)arr_item.container;
        if (!element || element->is_static) {
            log_error("push: cannot mutate a static element");
            return ItemError;
        }
        cow_capture_value(value);  // S9.3.1: an inserted child is captured
        list_push((List*)element, value);
        return arr_item;
    }
    if (tid != LMD_TYPE_ARRAY && tid != LMD_TYPE_ARRAY_NUM) {
        log_error("push: expected a growable array, got %s", get_type_name(tid));
        // Invalid mutation is an error, never a successful unchanged owner
        // (S7.10.6). Keep the owner-returning success convention intact.
        return ItemError;
    }
    ArrayRepCert* cert = arr_item.array->rep_cert;
    if (cert && cert->array_contract) {
        // A direct caller owns this exact container. The checked entry admits
        // before growth and preserves the certificate on the same header.
        return lambda_array_push_checked_inplace(arr_item, value,
            cert->array_contract, "push");
    }
    if (tid != LMD_TYPE_ARRAY) {
        // no declared contract: keep the lane or widen, as an index write does
        return array_num_push_open(arr_item, value);
    }
    // Open growth is allowed to change the element set; it cannot retain a
    // proof that was not re-established by a typed append boundary.
    arr_item.array->rep_cert = NULL;
    array_push(arr_item.array, value);
    return arr_item;
}

Item pn_push_cow(Item owner, Item value) {
    // This entry is reached only from a binding with no declared array
    // contract, so a certificate here is a past read admission through some
    // alias -- including one stamped on a producer-inferred pointer lane. It is
    // not the open binding's write contract (SI3v2): an Array widens, and an
    // ArrayNum keeps its lane or widens as array_num_push_open does. Checking
    // a packed array against it made `push(u, "s")` fail once some `int[]`
    // parameter had admitted `u` (LR12-27).
    Item replacement = cow_prepare_write(owner);
    if (get_type_id(replacement) == LMD_TYPE_ERROR) return replacement;
    // Detach before clearing the certificate to preserve aliases (D4.3.3).
    lambda_array_clear_rep_cert(replacement);
    return pn_push(replacement, value);
}


Item pn_splice(Item arr_item, Item start_item, Item count_item) {
    TypeId tid = get_type_id(arr_item);
    if (tid != LMD_TYPE_ARRAY && tid != LMD_TYPE_ARRAY_NUM) {
        log_error("splice: expected a growable array, got %s", get_type_name(tid));
        return ItemError;
    }
    int64_t start = 0;
    int64_t count = 0;
    if (!lambda_item_to_int64_exact(start_item, &start) ||
            !lambda_item_to_int64_exact(count_item, &count)) {
        log_error("splice: start and count must be integer-valued numbers");
        return ItemError;
    }

    if (tid == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* arr = arr_item.array_num;
        if (arr->is_view || arr->is_ndim) {
            log_error("splice: cannot splice a view or N-D array; copy()/ravel() first");
            return ItemError;
        }
        int64_t length = arr->length;
        if (start < 0) start += length;
        if (start < 0) start = 0;
        if (start > length) start = length;
        if (count < 0) count = 0;
        if (count > length - start) count = length - start;
        if (count == 0) return arr_item;
        size_t element_size = ELEM_TYPE_SIZE[arr->get_elem_type() >> 4];
        char* base = (char*)arr->data;
        memmove(base + (size_t)start * element_size,
            base + (size_t)(start + count) * element_size,
            (size_t)(length - start - count) * element_size);
        arr->length = length - count;
        return arr_item;
    }

    Array* arr = arr_item.array;
    int64_t length = arr->length;
    if (start < 0) start += length;
    if (start < 0) start = 0;
    if (start > length) start = length;
    if (count < 0) count = 0;
    if (count > length - start) count = length - start;
    if (count == 0) return arr_item;
    for (int64_t i = start + count; i < length; i++) {
        arr->items[i - count] = arr->items[i];
    }
    arr->length = length - count;
    return arr_item;
}

Item pn_splice_cow(Item owner, Item start_item, Item count_item) {
    Item replacement = cow_prepare_write(owner);
    if (get_type_id(replacement) == LMD_TYPE_ERROR) return replacement;
    return pn_splice(replacement, start_item, count_item);
}

// The verbatim collection append (D3.3.1) stores one value without
// splicing, dropping or merging. Element destinations still normalize content.
// Positional structures use it:
// argument and rest lists, zip pairs, group/join/order keys and rows, path
// keys, and element copies (clones, transforms). array_push splices a list
// into its receiver (S2.5.1v2) and list_push also drops nulls, so a list
// argument reached fn_call_into as several arguments ("expects 4 arguments,
// got 5") and a rest list lost arity (`count_args(for …)` was 2, not 1).
void array_push_verbatim(Array* arr, Item item) {
    if (!arr) return;
    // S2.6.4: collection helpers cannot bypass element content normalization.
    if (arr->type_id == LMD_TYPE_ELEMENT) {
        list_push((List*)arr, item);
        return;
    }
    array_append_one(arr, item);
}

static void bind_spread_fragment_range(Item fragment, List* parent, int64_t first_child_index) {
    int64_t child_count = parent->length - first_child_index;
    if (first_child_index <= INT_MAX && child_count <= INT_MAX) {
        // A spread fragment has no node in the tree; retain its concrete range.
        render_map_bind_fragment_parent(fragment, {.array = parent},
                                        (int)first_child_index, (int)child_count);
    }
}

void list_push(List* list, Item item) {
    if (container_is_virtual_list(list)) {
        MarkOutputBuilder* builder = virtual_output_builder(list);
        if (builder) builder->ops->append(builder, item);
        return;
    }
    TypeId type_id = get_type_id(item);
    if (type_id == LMD_TYPE_NULL) return;

    if (type_id == LMD_TYPE_ARRAY) {
        List* nested = item.array;
        if (nested && (uintptr_t)nested >= 0x1000 && nested->is_spreadable) {
            if (!nested->items) {
                if (nested->length == 0) return;
                log_error("list_push: nested list has no backing storage");
                return;
            }
            RootFrame roots(2);
            Rooted<List*> rooted_list(roots, list);
            Rooted<Item> rooted_source(roots, item);
            int64_t first_child_index = list->length;
            for (int64_t i = 0; i < nested->length; i++) {
                list = rooted_list.get();
                nested = rooted_source.get().array;
                // same native-lane source rule as array_push's content spread
                list_push(list, array_item_read((Array*)nested, i));
            }
            list = rooted_list.get();
            bind_spread_fragment_range(rooted_source.get(), list, first_child_index);
            return;
        }
    }

    if (type_id == LMD_TYPE_STRING) {
        // S2.2.3/S2.6.2: an empty string contributes nothing to content
        String* text = item.get_safe_string();
        if (text && text->len == 0) return;

        Arena* ui_arena = ui_collection_arena(list);
        // UI element content is arena-owned even though elements are not
        // spreadable lists. A GC string here would outlive its traced owner.
        bool is_ui_content = ui_arena && list->type_id == LMD_TYPE_ELEMENT;
        if (is_ui_content) {
            item = ui_copy_string_to_arena(ui_arena, item);
        }

        // S2.6.4: adjacent strings merge wherever content is built; the
        // allocation follows the owner (UI arena, input pool, or runtime heap).
        // An active input parse owns the list it is building, whatever runtime
        // context called it: `parse()` from a script leaves input_context set
        // to the eval context, and taking that as the owner put the Markdown
        // parser's merged text runs on the heap inside an arena-owned element
        // nothing traces, so they were swept at the next collection.
        bool runtime_owned = !input_allocation_context &&
            (input_context ? input_context->consts != NULL : context != NULL);
        if (list->length > 0 && list->items) {
            Item previous_item = list->items[list->length - 1];
            if (get_type_id(previous_item) == LMD_TYPE_STRING) {
                String* previous = previous_item.get_safe_string();
                String* next = item.get_safe_string();
                if (previous && next) {
                    if (is_ui_content) {
                        list->items[list->length - 1] = ui_merge_strings_to_arena(
                            ui_arena, previous, next);
                        return;
                    }
                    size_t new_length = previous->len + next->len;
                    String* merged = NULL;
                    if (runtime_owned) {
                        // Runtime content (a script run, or a runtime caller
                        // with no input owner): the string lives on the heap.
                        // This allocation may compact the list and the incoming
                        // string. Root both owners before reading either again.
                        RootFrame roots(2);
                        Rooted<List*> rooted_list(roots, list);
                        Rooted<Item> rooted_item(roots, item);
                        int bytes = (int)(sizeof(String) + new_length + 1);
                        merged = (String*)(context->context_alloc
                            ? context->context_alloc(bytes, LMD_TYPE_STRING)
                            : heap_alloc(bytes, LMD_TYPE_STRING));
                        list = rooted_list.get();
                        item = rooted_item.get();
                        previous = list->items[list->length - 1].get_safe_string();
                        next = item.get_safe_string();
                    } else if (input_allocation_context) {
                        merged = (String*)pool_calloc(input_allocation_context->pool,
                            sizeof(String) + new_length + 1);
                    } else if (input_context) {
                        merged = (String*)pool_calloc(input_context->pool,
                            sizeof(String) + new_length + 1);
                    }
                    if (!merged || !previous || !next) return;
                    memcpy(merged->chars, previous->chars, previous->len);
                    memcpy(merged->chars + previous->len, next->chars, next->len);
                    merged->chars[new_length] = '\0';
                    merged->len = new_length;
                    merged->flags = 0;
                    list->items[list->length - 1] = {.item = s2it(merged)};
                    return;
                }
            }
        }
    }

    // D5.5.2: UI element content lives in the untraced result arena, so every
    // non-string value not already there is copied in (strings were above).
    Arena* ui_content_arena = type_id != LMD_TYPE_STRING && list->type_id == LMD_TYPE_ELEMENT
        ? ui_collection_arena(list) : nullptr;
    Input* ui_content_input = ui_content_arena ? ui_result_input(ui_content_arena) : nullptr;
    if (ui_content_input) item = ui_copy_content_to_input(ui_content_input, item);

    if (type_id == LMD_TYPE_BINARY && list->length > 0 && list->items &&
            get_type_id(list->items[list->length - 1]) == LMD_TYPE_BINARY) {
        // S2.6.4: adjacent binaries merge; the concatenation is a safepoint
        RootFrame roots(2);
        Rooted<List*> rooted_list(roots, list);
        Rooted<Item> rooted_item(roots, item);
        Binary* merged = heap_binary_concat(
            list->items[list->length - 1].get_safe_binary(), item.get_safe_binary());
        list = rooted_list.get();
        if (merged) {
            Item merged_item = {.item = x2it(merged)};
            // the concatenation is a GC binary; UI content keeps only arena data
            if (ui_content_input) merged_item = ui_copy_content_to_input(ui_content_input, merged_item);
            list->items[list->length - 1] = merged_item;
            return;
        }
        item = rooted_item.get();
    }

    if (list->length + list->extra + 2 > list->capacity) {
        // expand_list is a safepoint; the incoming value is not owned by the
        // list yet, so retain it independently across the allocation.
        RootFrame roots(1);
        Rooted<Item> rooted_item(roots, item);
        expand_list(list, nullptr);
        item = rooted_item.get();
    }
    if (!list->items) {
        log_error("list_push: collection growth did not provide backing storage");
        return;
    }
    array_set((Array*)list, list->length, item);
    list->length++;
}

void list_push_spread(List* list, Item item) {
    if (container_is_virtual_list(list)) {
        // Virtual destinations own spreading and have no concrete child ranges.
        list_push(list, item);
        return;
    }
    TypeId type_id = get_type_id(item);
    if (item.item == ITEM_NULL_SPREADABLE) return;
    if (type_id == LMD_TYPE_ARRAY) {
        Array* arr = item.array;
        if (arr && arr->is_spreadable) {
            RootFrame roots(2);
            Rooted<List*> rooted_list(roots, list);
            Rooted<Item> rooted_source(roots, item);
            int64_t first_child_index = list->length;
            for (int64_t i = 0; i < arr->length; i++) {
                list = rooted_list.get();
                arr = rooted_source.get().array;
                // S9.3.1: each spread element is captured into the destination.
                Item element = array_item_read(arr, i);
                cow_capture_value(element);
                list_push(list, element);
            }
            bind_spread_fragment_range(rooted_source.get(), rooted_list.get(),
                                       first_child_index);
            return;
        }
    }
    if (type_id == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* arr = item.array_num;
        if (arr && arr->is_spreadable) {
            RootFrame roots(2);
            Rooted<List*> rooted_list(roots, list);
            Rooted<Item> rooted_source(roots, item);
            if (array_num_rank(arr) > 1) {
                // an N-D array spreads its leading-axis rows (S11.1.1v3)
                int64_t count = array_num_iter_count(arr);
                for (int64_t i = 0; i < count; i++) {
                    Item row = array_num_get(rooted_source.get().array_num, i);
                    cow_capture_value(row);  // S9.3.1
                    list_push(rooted_list.get(), row);
                }
                return;
            }
            for (int64_t i = 0; i < arr->length; i++) {
                list = rooted_list.get();
                arr = rooted_source.get().array_num;
                list_push(list, array_num_read_borrowed_item(arr,
                    array_num_element_offset(arr, i)));
            }
            return;
        }
    }
    cow_capture_value(item);  // S9.3.1: content/list child capture
    list_push(list, item);
}
