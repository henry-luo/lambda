#include "dom_observers.h"
#include "realm/dom_realm.h"
#include "dom_ops.h"
#include "dom_core.h"
#include "dom.h"
#include "dom_events.h"
#include "dom_engine.h"
#include "dom_realm_hooks.h"
#include "../js/js_runtime.h"
#include "../js/js_runtime_state.hpp"
#include "../js/js_function.hpp"
#include "../jube/jube.h"
#include "lambda/input/css/dom_node.hpp"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/input/css/dom_lifecycle.hpp"
#include "radiant/view.hpp"
#include "lib/log.h"
#include "lib/str.h"
#include "lib/mem_grow.hpp"
#include "lib/arraylist.hpp"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "../runtime/heap_api.h"
extern Item js_make_number(double d);


typedef struct JsObserverTarget {
    DomNode* node;
    DomDocument* owner_doc;
    DomNodeRef node_ref;
    bool child_list;
    bool attributes;
    bool character_data;
    bool subtree;
    bool attribute_old_value;
    bool character_data_old_value;
    char attribute_filter[8][64];
    int attribute_filter_count;
    DomNode* transient_roots[8];
    DomNodeRef transient_refs[8];
    int transient_root_count;
    float last_inline_size;
    float last_block_size;
    float last_ratio;
    bool last_intersecting;
    bool sampled;
} JsObserverTarget;

typedef struct JsObserverState {
    Item object;
    Item callback;
    JsObserverKind kind;
    DomElement* root;
    DomNodeRef root_ref;
    float root_margin[4];
    bool root_margin_percent[4];
    float thresholds[16];
    int threshold_count;
    // JSCUO5: grown on demand. A target is 776 B and the fixed 32-slot table
    // made every observer 24,976 B whether it watched anything or not.
    JsObserverTarget* targets;
    int target_count;
    int target_capacity;
} JsObserverState;

// JSCUO5: observers are individually allocated and held by pointer, not
// inlined into a 64-slot table. Two reasons, and the second is the binding one:
// the table cost 1,598,480 B in every realm that merely *could* observe, and
// each observer's `object`/`callback` slots are registered GC roots, so the
// array holding them must be address-stable — growing an array of embedded
// records by realloc would leave every registered root dangling. Growing an
// array of *pointers* moves nothing the collector knows about.
struct JsObserverRuntimeState {
    JsObserverState** observers = nullptr;
    int observer_count = 0;
    int observer_capacity = 0;
    Item signal_slots;
    bool signal_slots_rooted = false;
    bool delivery_scheduled = false;
    bool geometry_sample_scheduled = false;
    bool geometry_sampling = false;
    uint64_t roots_epoch = 0;
};

extern __thread EvalContext* context;
static void dom_observer_capsule_destroy(void* capsule);
static const ContextCapsuleOps dom_observer_capsule_ops = {
    "dom-observer", CONTEXT_CAPSULE_LIFETIME_REALM, sizeof(JsObserverRuntimeState),
    NULL, NULL, dom_observer_capsule_destroy
};

// Releases every live observer's pins, target array and record. `free_array`
// also drops the pointer array itself, which only capsule teardown wants —
// a batch reset keeps it so the next script reuses the capacity.
static void observer_state_release_all(JsObserverRuntimeState* state, bool free_array);

static JsObserverRuntimeState* js_observer_runtime_state() {
    if (!js_active_runtime_state) return nullptr;
    return (JsObserverRuntimeState*)context_capsule_ensure(
        context, CONTEXT_CAPSULE_DOM_OBSERVER, &dom_observer_capsule_ops);
}

#define observers (js_observer_runtime_state()->observers)
#define observer_count (js_observer_runtime_state()->observer_count)
#define observer_delivery_scheduled (js_observer_runtime_state()->delivery_scheduled)
#define observer_roots_epoch (js_observer_runtime_state()->roots_epoch)
#define observer_capacity (js_observer_runtime_state()->observer_capacity)
extern __thread EvalContext* context;
extern "C" uint64_t js_get_heap_epoch(void);

// Re-register every live observer's two Item slots after a heap replacement.
// Only live observers are walked now; the old table registered 128 slots up
// front, most of them for observers that never existed.
static void observer_register_roots(void) {
    uint64_t epoch = js_get_heap_epoch();
    if (observer_roots_epoch == epoch) return;
    for (int i = 0; i < observer_count; i++) {
        heap_register_gc_root(&observers[i]->object.item);
        heap_register_gc_root(&observers[i]->callback.item);
    }
    observer_roots_epoch = epoch;
}

// Append one observer. The record is allocated on its own so its registered
// root slots keep a stable address; only the pointer array grows.
static JsObserverState* observer_append(void) {
    if (!js_observer_runtime_state()) return nullptr;
    if (observer_count >= observer_capacity &&
            !lam::mem_grow_array(&observers, &observer_capacity,
                                 observer_count + 1, 4, MEM_CAT_JS_RUNTIME)) return nullptr;
    JsObserverState* observer = (JsObserverState*)mem_calloc(1, sizeof(JsObserverState),
                                                            MEM_CAT_JS_RUNTIME);
    if (!observer) return nullptr;
    observers[observer_count++] = observer;
    // the slots must be roots before either Item is published into them
    heap_register_gc_root(&observer->object.item);
    heap_register_gc_root(&observer->callback.item);
    return observer;
}

// Reserve one more target slot. Targets hold DOM pointers and pinned refs, not
// Items, so this array may move freely.
static JsObserverTarget* observer_append_target(JsObserverState* observer) {
    if (!observer) return nullptr;
    if (observer->target_count >= observer->target_capacity &&
            !lam::mem_grow_array(&observer->targets, &observer->target_capacity,
                                 observer->target_count + 1, 4, MEM_CAT_JS_RUNTIME)) return nullptr;
    JsObserverTarget* target = &observer->targets[observer->target_count++];
    memset(target, 0, sizeof(*target));
    return target;
}
JS_FORWARD_STATIC_ITEM(observer_pending, (JsObserverState* observer), dom_realm_get_name, (observer->object, "__lambdaObserverRecords"))

static void observer_replace_pending(JsObserverState* observer) {
    if (!observer) return;
    RootFrame roots(2);
    Rooted<Item> object_root(roots, observer->object);
    Rooted<Item> pending_root(roots, js_array_new(0));
    dom_realm_set_name(object_root.get(), "__lambdaObserverRecords", pending_root.get());
}

static JsObserverState* observer_from_this(void) {
    Item receiver = dom_realm_receiver();
    for (int i = 0; i < observer_count; i++) {
        if (observers[i]->object.item == receiver.item) return observers[i];
    }
    return nullptr;
}

static DomDocument* observer_node_document(DomNode* node) {
    // detached foreign nodes must be pinned in their registry owner, not the active document.
    return (DomDocument*)dom_node_owner_document_bridge(node);
}

static bool observer_pin_node(DomDocument* doc, DomNode* node, DomNodeRef* out) {
    if (!doc || !node || !out) return false;
    *out = dom_node_ref(node);
    if (!dom_node_ref_validate(doc, *out)) return false;
    return dom_node_pin(doc, *out, DOM_NODE_PIN_OBSERVER);
}

static void observer_release_target(JsObserverTarget* target) {
    if (!target) return;
    if (target->owner_doc && target->node_ref.address) {
        dom_node_unpin(target->owner_doc, target->node_ref, DOM_NODE_PIN_OBSERVER);
    }
    for (int i = 0; i < target->transient_root_count; i++) {
        if (target->owner_doc && target->transient_refs[i].address) {
            dom_node_unpin(target->owner_doc, target->transient_refs[i],
                           DOM_NODE_PIN_OBSERVER);
        }
    }
    memset(target, 0, sizeof(*target));
}

static void observer_remove_target(JsObserverState* observer, int index) {
    observer_release_target(&observer->targets[index]);
    for (int i = index; i + 1 < observer->target_count; i++)
        observer->targets[i] = observer->targets[i + 1];
    observer->target_count--;
    memset(&observer->targets[observer->target_count], 0, sizeof(JsObserverTarget));
}

static void observer_release_transient_roots(JsObserverTarget* target) {
    if (!target) return;
    for (int i = 0; i < target->transient_root_count; i++) {
        if (target->owner_doc && target->transient_refs[i].address) {
            dom_node_unpin(target->owner_doc, target->transient_refs[i],
                           DOM_NODE_PIN_OBSERVER);
        }
    }
    memset(target->transient_roots, 0, sizeof(target->transient_roots));
    memset(target->transient_refs, 0, sizeof(target->transient_refs));
    target->transient_root_count = 0;
}

static Item observer_create(JsObserverKind kind, Item callback, JsObserverState** out_observer) {
    if (!out_observer) return dom_realm_throw_type_error("Observer output is unavailable");
    *out_observer = nullptr;
    if (!dom_realm_is_callable(callback)) {
        return dom_realm_throw_type_error("Observer callback must be callable");
    }
    observer_register_roots();
    JS_ROOTS(roots, callback_root, callback, object_root, ItemNull);
    JsObserverState* observer = observer_append();
    if (!observer) return dom_realm_throw_type_error("Observer allocation failed");
    observer->kind = kind;
    observer->callback = callback_root.get();
    object_root.set(js_new_object());
    observer->object = object_root.get();
    // Native state is indexed by object identity; keeping callback and records
    // on that object makes the GC ownership match the observable lifetime.
    dom_realm_set_name(observer->object, "__lambdaObserverCallback", callback_root.get());
    observer_replace_pending(observer);
    *out_observer = observer;
    return js_status_ok();
}

static bool observer_option_bool(Item options, const char* name) {
    TypeId type = get_type_id(options);
    if (type != LMD_TYPE_MAP && type != LMD_TYPE_VMAP) return false;
    return js_is_truthy(dom_realm_get_name(options, name));
}

static Item observer_option(Item options, const char* name) {
    TypeId type = get_type_id(options);
    if (type != LMD_TYPE_MAP && type != LMD_TYPE_VMAP) {
        return ItemNull;
    }
    return dom_realm_get_name(options, name);
}

static int observer_parse_root_margin(const char* text, float* values,
                                      bool* percents) {
    if (!text || !values || !percents) return 0;
    float parsed_values[4] = {};
    bool parsed_percents[4] = {};
    int count = 0;
    const char* cursor = text;
    while (*cursor && count < 4) {
        while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') cursor++;
        if (!*cursor) break;
        char* end = nullptr;
        double value = strtod(cursor, &end);
        if (end == cursor) return 0;
        cursor = end;
        bool percent = *cursor == '%';
        if (percent) {
            cursor++;
        } else if (cursor[0] == 'p' && cursor[1] == 'x') {
            cursor += 2;
        } else if (value != 0.0) {
            return 0;
        }
        parsed_values[count] = (float)value;
        parsed_percents[count] = percent;
        count++;
        while (*cursor == ' ' || *cursor == '\t' || *cursor == '\n' || *cursor == '\r') cursor++;
    }
    if (*cursor || count == 0) return 0;

    int source[4] = {0, 0, 0, 0};
    if (count == 2) {
        source[1] = source[3] = 1;
    } else if (count == 3) {
        source[1] = source[3] = 1;
        source[2] = 2;
    } else if (count == 4) {
        source[1] = 1;
        source[2] = 2;
        source[3] = 3;
    }
    for (int i = 0; i < 4; i++) {
        values[i] = parsed_values[source[i]];
        percents[i] = parsed_percents[source[i]];
    }
    return count;
}

static void observer_add_threshold(JsObserverState* observer, double value) {
    if (!observer || value < 0.0 || value > 1.0 ||
        observer->threshold_count >= 16) return;
    int insert = observer->threshold_count;
    while (insert > 0 && observer->thresholds[insert - 1] > value) {
        observer->thresholds[insert] = observer->thresholds[insert - 1];
        insert--;
    }
    observer->thresholds[insert] = (float)value;
    observer->threshold_count++;
}

static void observer_parse_thresholds(JsObserverState* observer, Item options) {
    Item threshold = observer_option(options, "threshold");
    if (get_type_id(threshold) == LMD_TYPE_ARRAY) {
        int64_t count = js_array_length(threshold);
        for (int64_t i = 0; i < count; i++) {
            Item number = js_to_number(js_elements_get_int(threshold, i));
            if (get_type_id(number) == LMD_TYPE_INT) {
                observer_add_threshold(observer, (double)it2i(number));
            } else if (get_type_id(number) == LMD_TYPE_FLOAT) {
                observer_add_threshold(observer, it2d(number));
            }
        }
    } else {
        Item number = js_to_number(threshold);
        if (get_type_id(number) == LMD_TYPE_INT) {
            observer_add_threshold(observer, (double)it2i(number));
        } else if (get_type_id(number) == LMD_TYPE_FLOAT) {
            observer_add_threshold(observer, it2d(number));
        }
    }
    if (observer->threshold_count == 0) observer_add_threshold(observer, 0.0);
}

static JsObserverTarget* observer_find_target(JsObserverState* observer, DomNode* node) {
    for (int i = 0; i < observer->target_count; i++) {
        if (observer->targets[i].node == node) return &observer->targets[i];
    }
    return nullptr;
}

template <JsObserverKind Kind>
static Item js_observer_disconnect(void) {
    JsObserverState* observer = observer_from_this();
    if (!observer || observer->kind != Kind) {
        return dom_realm_throw_type_error("Illegal Observer receiver");
    }
    for (int i = 0; i < observer->target_count; i++) {
        observer_release_target(&observer->targets[i]);
    }
    observer->target_count = 0;
    observer_replace_pending(observer);
    return make_js_undefined();
}

template <JsObserverKind Kind>
static Item js_observer_take_records(void) {
    JsObserverState* observer = observer_from_this();
    if (!observer || observer->kind != Kind) {
        return dom_realm_throw_type_error("Illegal Observer receiver");
    }
    RootFrame roots(1);
    Rooted<Item> records_root(roots, observer_pending(observer));
    if (!roots.valid()) return ItemError;
    observer_replace_pending(observer);
    return records_root.get();
}

static Item js_mutation_observer_observe(Item target_item, Item options) {
    JsObserverState* observer = observer_from_this();
    DomNode* node = (DomNode*)dom_unwrap_element(target_item);
    if (!observer || observer->kind != JS_OBSERVER_MUTATION || !node) {
        return dom_realm_throw_type_error("MutationObserver.observe requires a native observer and Node");
    }
    bool child_list = observer_option_bool(options, "childList");
    bool attributes = observer_option_bool(options, "attributes");
    bool character_data = observer_option_bool(options, "characterData");
    bool attribute_old_value = observer_option_bool(options, "attributeOldValue");
    bool character_data_old_value = observer_option_bool(options, "characterDataOldValue");
    Item filter = dom_realm_get_name(options, "attributeFilter");
    if (attribute_old_value) attributes = true;
    // DOM Standard: supplying a filter requests attribute records even when
    // the attributes option itself was omitted.
    if (get_type_id(filter) == LMD_TYPE_ARRAY) attributes = true;
    if (character_data_old_value) character_data = true;
    if (!child_list && !attributes && !character_data) {
        return dom_realm_throw_type_error("MutationObserver options must enable a mutation type");
    }
    JsObserverTarget* target = observer_find_target(observer, node);
    if (!target) {
        target = observer_append_target(observer);
        if (!target) return make_js_undefined();
        target->node = node;
        target->owner_doc = observer_node_document(node);
        if (!observer_pin_node(target->owner_doc, node, &target->node_ref)) {
            memset(target, 0, sizeof(*target));
            observer->target_count--;
            return make_js_undefined();
        }
    }
    target->child_list = child_list;
    target->attributes = attributes;
    target->character_data = character_data;
    target->subtree = observer_option_bool(options, "subtree");
    target->attribute_old_value = attribute_old_value;
    target->character_data_old_value = character_data_old_value;
    target->attribute_filter_count = 0;
    if (get_type_id(filter) == LMD_TYPE_ARRAY) {
        int64_t count = js_array_length(filter);
        for (int64_t i = 0; i < count && target->attribute_filter_count < 8; i++) {
            const char* name = fn_to_cstr(js_elements_get_int(filter, i));
            if (!name) continue;
            size_t len = strlen(name);
            if (len >= sizeof(target->attribute_filter[0])) {
                len = sizeof(target->attribute_filter[0]) - 1;
            }
            str_copy(target->attribute_filter[target->attribute_filter_count],
                     sizeof(target->attribute_filter[0]), name, len);
            target->attribute_filter_count++;
        }
        if (target->attribute_filter_count > 0) target->attributes = true;
    }
    return make_js_undefined();
}

template <JsObserverKind Kind>
static Item js_observer_unobserve(Item target_item) {
    JsObserverState* observer = observer_from_this();
    if (!observer || observer->kind != Kind) {
        return dom_realm_throw_type_error("Illegal Observer receiver");
    }
    DomNode* node = (DomNode*)dom_unwrap_element(target_item);
    if (!observer || !node) return make_js_undefined();
    for (int i = 0; i < observer->target_count; i++) {
        if (observer->targets[i].node != node) continue;
        observer_remove_target(observer, i);
        break;
    }
    return make_js_undefined();
}

template <JsObserverKind Kind>
static Item js_geometry_observer_observe(Item target_item) {
    JsObserverState* observer = observer_from_this();
    DomNode* node = (DomNode*)dom_unwrap_element(target_item);
    if (!observer || observer->kind != Kind || !node) {
        return dom_realm_throw_type_error("Observer.observe requires a native observer and Element");
    }
    if (observer_find_target(observer, node)) return make_js_undefined();
    JsObserverTarget* target = observer_append_target(observer);
    if (!target) return make_js_undefined();
    target->node = node;
    target->owner_doc = observer_node_document(node);
    if (!observer_pin_node(target->owner_doc, node, &target->node_ref)) {
        memset(target, 0, sizeof(*target));
        observer->target_count--;
        return make_js_undefined();
    }
    // Geometry observation requires an initial sample even when observe() did
    // not dirty layout, but sampling waits until the current script's writes
    // settle so ResizeObserver reports the latest box once per checkpoint.
    dom_observers_post_layout();
    return make_js_undefined();
}

static Item js_observer_deliver(void) {
    observer_delivery_scheduled = false;
    JsObserverRuntimeState* state = js_observer_runtime_state();
    RootFrame slot_roots(3);
    Rooted<Item> slots(slot_roots, state->signal_slots);
    Rooted<Item> slot(slot_roots, ItemNull), event(slot_roots, ItemNull);
    // Snapshot the pending sets before author code can queue the next delivery.
    state->signal_slots = ItemNull;
    lam::ArrayList<JsObserverState*> pending(MEM_CAT_JS_RUNTIME, 0);
    for (int i = 0; i < observer_count; i++) {
        JsObserverState* observer = observers[i];
        if (js_array_length(observer_pending(observer)) > 0) pending.push_back(observer);
    }
    // JSCUO5: this deduplicates owner documents across every observed target.
    // It used to be a 2,048-pointer stack array sized from the two capacities;
    // with those gone it would be unbounded, so it grows on the heap instead.
    // The distinct-document count is normally one.
    DomDocument** sweep_docs = nullptr;
    int sweep_doc_count = 0;
    int sweep_doc_capacity = 0;
    for (JsObserverState* observer : pending) {
        RootFrame roots(3);
        Rooted<Item> records_root(roots, observer_pending(observer));
        Rooted<Item> object_root(roots, observer->object);
        Rooted<Item> callback_root(roots, observer->callback);
        if (js_array_length(records_root.get()) <= 0) continue;
        // Replacing the observer-owned pending slot removes its last ordinary
        // edge to the delivery array, so retain it explicitly across the
        // allocating replacement and callback boundary (D6.1.1).
        observer_replace_pending(observer);
        Item args[2] = {records_root.get(), object_root.get()};
        dom_realm_call(callback_root.get(), make_js_undefined(), args, 2);
        if (observer->kind == JS_OBSERVER_MUTATION) {
            for (int j = 0; j < observer->target_count; j++) {
                DomDocument* owner_doc = observer->targets[j].owner_doc;
                observer_release_transient_roots(&observer->targets[j]);
                bool known = false;
                for (int d = 0; d < sweep_doc_count; d++) {
                    if (sweep_docs[d] == owner_doc) {
                        known = true;
                        break;
                    }
                }
                if (!owner_doc || known) continue;
                if (sweep_doc_count >= sweep_doc_capacity &&
                        !lam::mem_grow_array(&sweep_docs, &sweep_doc_capacity,
                                             sweep_doc_count + 1, 8, MEM_CAT_JS_RUNTIME)) break;
                sweep_docs[sweep_doc_count++] = owner_doc;
            }
        }
    }
    for (int i = 0; i < sweep_doc_count; i++) dom_retire_sweep(sweep_docs[i]);
    if (sweep_docs) mem_free(sweep_docs);
    int64_t slot_count = js_array_length(slots.get());
    for (int64_t i = 0; i < slot_count; i++) {
        slot.set(js_elements_get_int(slots.get(), i));
        if (!dom_unwrap_element(slot.get())) continue;
        event.set(js_create_native_event("slotchange", true, false));
        if (!item_is_error(event.get())) dom_dispatch_event(slot.get(), event.get());
    }
    return make_js_undefined();
}

static void observer_schedule_delivery(void) {
    if (observer_delivery_scheduled) return;
    observer_delivery_scheduled = true;
    dom_schedule_microtask(dom_realm_new_function(js_observer_deliver));
}

extern "C" void dom_observers_signal_slot_change(DomElement* slot) {
    JsObserverRuntimeState* state = js_observer_runtime_state();
    if (!state || !slot) return;
    RootFrame roots(1);
    Rooted<Item> wrapped(roots, dom_wrap_element(slot));
    if (get_type_id(wrapped.get()) != LMD_TYPE_VELMT) return;
    if (!state->signal_slots_rooted) {
        if (!heap_try_register_gc_root(&state->signal_slots.item)) return;
        state->signal_slots_rooted = true;
    }
    if (get_type_id(state->signal_slots) != LMD_TYPE_ARRAY) {
        state->signal_slots = js_array_new(0);
        if (get_type_id(state->signal_slots) != LMD_TYPE_ARRAY) return;
    }
    int64_t length = js_array_length(state->signal_slots);
    for (int64_t i = 0; i < length; i++) {
        if (js_elements_get_int(state->signal_slots, i).item == wrapped.get().item) return;
    }
    js_array_push(state->signal_slots, wrapped.get());
    observer_schedule_delivery();
}

static void observer_queue_record(JsObserverState* observer, Item record) {
    js_array_push(observer_pending(observer), record);
    observer_schedule_delivery();
}

extern "C" const char* dom_observer_interface_name(JsObserverKind kind) {
    static const char* names[] = {"MutationObserver", "ResizeObserver", "IntersectionObserver"};
    return names[kind];
}

template <JsObserverKind Kind>
static void observer_install_interface_members(Item prototype) {
    RootFrame roots(1);
    Rooted<Item> prototype_root(roots, prototype);
    if (!roots.valid()) return;
    // shared prototype methods validate their receiver's native observer kind
    // rather than trusting a forged prototype or mutable string tag (D7.2.2).
    dom_realm_install_method(prototype_root.get(), "disconnect", js_observer_disconnect<Kind>);
    if (Kind == JS_OBSERVER_MUTATION) {
        dom_realm_install_method(prototype_root.get(), "observe", js_mutation_observer_observe);
    } else {
        dom_realm_install_method(prototype_root.get(), "observe", js_geometry_observer_observe<Kind>);
        dom_realm_install_method(prototype_root.get(), "unobserve", js_observer_unobserve<Kind>);
    }
    if (Kind != JS_OBSERVER_RESIZE) {
        dom_realm_install_method(prototype_root.get(), "takeRecords", js_observer_take_records<Kind>);
    }
}

extern "C" void dom_observer_install_interface(Item prototype, JsObserverKind kind) {
    switch (kind) {
        case JS_OBSERVER_MUTATION: observer_install_interface_members<JS_OBSERVER_MUTATION>(prototype); break;
        case JS_OBSERVER_RESIZE: observer_install_interface_members<JS_OBSERVER_RESIZE>(prototype); break;
        case JS_OBSERVER_INTERSECTION: observer_install_interface_members<JS_OBSERVER_INTERSECTION>(prototype); break;
    }
}

static Item js_observer_new(JsObserverKind kind, Item callback) {
    JsObserverState* observer = nullptr;
    JS_RETURN_IF_ERROR(observer_create(kind, callback, &observer));
    if (!observer) return ItemNull;
    dom_bind_interface_prototype(dom_realm_global(), observer->object,
        dom_observer_interface_name(kind));
    return observer->object;
}
JS_FORWARD_ITEM(dom_mutation_observer_new, (Item callback), js_observer_new,
    (JS_OBSERVER_MUTATION, callback))
JS_FORWARD_ITEM(dom_resize_observer_new, (Item callback), js_observer_new,
    (JS_OBSERVER_RESIZE, callback))

extern "C" Item dom_intersection_observer_new(Item callback, Item options) {
    // option getters may return unpublished values; retain them through
    // later allocations, and use interned field keys across GC (D6.3.5).
    JS_ROOTS(roots, options_root, options, root_root, ItemNull,
        margin_root, ItemNull, thresholds_root, ItemNull);
    JsObserverState* observer = nullptr;
    JS_RETURN_IF_ERROR(observer_create(JS_OBSERVER_INTERSECTION, callback, &observer));
    if (!observer) return ItemNull;
    dom_bind_interface_prototype(dom_realm_global(), observer->object,
        dom_observer_interface_name(JS_OBSERVER_INTERSECTION));
    root_root.set(observer_option(options_root.get(), "root"));
    observer->root = (DomElement*)dom_unwrap_element(root_root.get());
    if (observer->root) {
        observer_pin_node(observer->root->doc, (DomNode*)observer->root,
                          &observer->root_ref);
    }
    dom_realm_set_name(observer->object, "root",
        observer->root ? root_root.get() : ItemNull);
    margin_root.set(observer_option(options_root.get(), "rootMargin"));
    const char* margin = fn_to_cstr(margin_root.get());
    if (!observer_parse_root_margin(margin ? margin : "0px", observer->root_margin,
                                    observer->root_margin_percent)) {
        observer_parse_root_margin("0px", observer->root_margin,
                                   observer->root_margin_percent);
        margin = "0px";
    }
    dom_realm_set_name(observer->object, "rootMargin",
        js_make_string(margin ? margin : "0px"));
    observer_parse_thresholds(observer, options_root.get());
    thresholds_root.set(js_array_new(0));
    dom_realm_set_name(observer->object, "thresholds", thresholds_root.get());
    for (int i = 0; i < observer->threshold_count; i++) {
        js_array_push(thresholds_root.get(), js_make_number(observer->thresholds[i]));
    }
    return observer->object;
}

static bool observer_node_matches(DomNode* changed, DomNode* registered, bool subtree) {
    if (changed == registered) return true;
    if (!subtree) return false;
    for (DomNode* node = changed ? changed->parent : nullptr; node; node = node->parent) {
        if (node == registered) return true;
    }
    return false;
}

static bool observer_node_is_descendant_of(DomNode* changed, DomNode* root) {
    for (DomNode* node = changed; node; node = node->parent) {
        if (node == root) return true;
    }
    return false;
}

static bool observer_registration_matches(JsObserverTarget* registration,
                                          DomNode* changed) {
    if (observer_node_matches(changed, registration->node, registration->subtree)) return true;
    if (!registration->subtree) return false;
    for (int i = 0; i < registration->transient_root_count; i++) {
        if (observer_node_is_descendant_of(changed, registration->transient_roots[i])) return true;
    }
    return false;
}

static bool observer_attribute_filter_matches(JsObserverTarget* registration,
                                              const char* attribute_name) {
    if (registration->attribute_filter_count <= 0) return true;
    if (!attribute_name) return false;
    for (int i = 0; i < registration->attribute_filter_count; i++) {
        if (str_icmp_cstr(registration->attribute_filter[i], attribute_name) == 0) return true;
    }
    return false;
}

static void observer_set_record_fields(Item record, Item type, Item target,
                                       Item added, Item removed, Item attribute,
                                       Item old_value, Item previous = ItemNull, Item next = ItemNull) {
    dom_realm_set_name(record, "type", type);
    dom_realm_set_name(record, "target", target);
    dom_realm_set_name(record, "addedNodes", added);
    dom_realm_set_name(record, "removedNodes", removed);
    dom_realm_set_name(record, "previousSibling", previous);
    dom_realm_set_name(record, "nextSibling", next);
    dom_realm_set_name(record, "attributeName", attribute);
    dom_realm_set_name(record, "attributeNamespace", ItemNull);
    dom_realm_set_name(record, "oldValue", old_value);
}

static Item observer_record_node_list(Item nodes) {
    // bulk insertion can omit the removed snapshot, but both fields expose NodeLists.
    return dom_static_node_list_from_array(nodes.item == ITEM_NULL ? js_array_new(0) : nodes);
}

static void observer_queue_children_record(JsObserverState* observer,
                                        JsObserverTarget* registration,
                                        DomNode* parent,
                                        Item added, Item removed,
                                        Item previous = ItemNull, Item next = ItemNull) {
    RootFrame roots(6);
    Rooted<Item> added_root(roots, added);
    Rooted<Item> removed_root(roots, removed);
    Rooted<Item> record_root(roots, js_new_object());
    Rooted<Item> node_root(roots, ItemNull);
    Rooted<Item> parent_root(roots, ItemNull);
    Rooted<Item> type_root(roots, ItemNull);
    // transient registration needs the materialized snapshot after NodeList publication.
    node_root.set(removed_root.get());
    added_root.set(observer_record_node_list(added_root.get()));
    removed_root.set(observer_record_node_list(removed_root.get()));
    type_root.set(js_make_string("childList"));
    parent_root.set(dom_wrap_element(parent));
    observer_set_record_fields(record_root.get(), type_root.get(),
        parent_root.get(), added_root.get(), removed_root.get(), ItemNull, ItemNull, previous, next);
    observer_queue_record(observer, record_root.get());

    // A removed subtree remains observed through the microtask checkpoint,
    // which is why mutations made before delivery still belong to this observer's batch.
    for (int64_t i = 0; registration->subtree && i < js_array_length(node_root.get()) &&
            registration->transient_root_count < 8; i++) {
        DomNode* removed_node = (DomNode*)dom_unwrap_element(js_elements_get_int(node_root.get(), i));
        if (!removed_node) continue;
        int transient_index = registration->transient_root_count;
        if (observer_pin_node(registration->owner_doc, removed_node,
                &registration->transient_refs[transient_index])) {
            registration->transient_roots[transient_index] = removed_node;
            registration->transient_root_count++;
        }
    }
}

extern "C" Item dom_observers_node_snapshot(void* first, bool siblings) {
    RootFrame roots(3);
    Rooted<Item> owner(roots, first ? dom_wrap_element(first) : ItemNull);
    Rooted<Item> nodes(roots, js_array_new(0)), wrapped(roots, ItemNull);
    for (DomNode* node = (DomNode*)first; node; node = siblings ? node->next_sibling.get() : nullptr) {
        wrapped.set(dom_wrap_element(node));
        js_array_push(nodes.get(), wrapped.get());
    }
    return nodes.get();
}

static void observer_queue_child_record(JsObserverState* observer,
        JsObserverTarget* registration, DomNode* parent, DomNode* added, DomNode* removed) {
    RootFrame roots(2);
    Rooted<Item> added_root(roots, dom_observers_node_snapshot(added, false));
    Rooted<Item> removed_root(roots, dom_observers_node_snapshot(removed, false));
    observer_queue_children_record(observer, registration, parent, added_root.get(), removed_root.get());
}

extern "C" void dom_observers_mutation_notify(DomJsMutationKind kind,
    void* target_ptr, void* parent_ptr, const char* attribute_name, const char* old_value,
    size_t old_value_length)
{
    // native CSSOM defaults can mutate a document before it has an observer realm.
    if (!js_observer_runtime_state()) return;
    DomNode* target = (DomNode*)target_ptr;
    DomNode* parent = (DomNode*)parent_ptr;
    bool child = kind == DOM_JS_MUTATION_CHILD_INSERT ||
                 kind == DOM_JS_MUTATION_CHILD_REMOVE ||
                 kind == DOM_JS_MUTATION_TREE_REPLACE;
    bool attribute = kind == DOM_JS_MUTATION_ATTRIBUTE ||
                     kind == DOM_JS_MUTATION_STYLE ||
                     kind == DOM_JS_MUTATION_INLINE_STYLE ||
                     kind == DOM_JS_MUTATION_STYLE_REPAINT;
    bool character = kind == DOM_JS_MUTATION_TEXT;
    // Live control values affect rendering without mutating the observed DOM tree.
    if (!child && !attribute && !character) return;
    DomNode* observed_node = child ? parent : target;
    if (!observed_node) return;

    for (int i = 0; i < observer_count; i++) {
        JsObserverState* observer = observers[i];
        if (observer->kind != JS_OBSERVER_MUTATION) continue;
        for (int j = 0; j < observer->target_count; j++) {
            JsObserverTarget* registration = &observer->targets[j];
            if (!observer_registration_matches(registration, observed_node)) continue;
            if ((child && !registration->child_list) ||
                (attribute && !registration->attributes) ||
                (character && !registration->character_data)) continue;
            if (attribute &&
                !observer_attribute_filter_matches(registration, attribute_name)) continue;
            if (child) {
                DomNode* added = kind == DOM_JS_MUTATION_CHILD_INSERT ? target : nullptr;
                DomNode* removed = kind == DOM_JS_MUTATION_CHILD_REMOVE ? target : nullptr;
                observer_queue_child_record(observer, registration, observed_node,
                                            added, removed);
                break;
            }
            // every record field survives later allocations before the pending array owns it (D6.3.3).
            RootFrame roots(7);
            Rooted<Item> record(roots, js_new_object());
            Rooted<Item> added(roots, observer_record_node_list(ItemNull));
            Rooted<Item> removed(roots, observer_record_node_list(ItemNull));
            Rooted<Item> type(roots, js_make_string(attribute ? "attributes" : "characterData"));
            Rooted<Item> target_item(roots, dom_wrap_element(observed_node));
            Rooted<Item> attribute_item(roots, attribute_name ? js_make_string(attribute_name) : ItemNull);
            bool include_old = (attribute && registration->attribute_old_value) ||
                               (character && registration->character_data_old_value);
            Rooted<Item> old_item(roots, ItemNull);
            if (include_old && old_value) {
                size_t length = old_value_length == SIZE_MAX ? strlen(old_value) : old_value_length;
                old_item.set(Item{.item = s2it(heap_strcpy(old_value, length))});
            }
            observer_set_record_fields(record.get(), type.get(), target_item.get(), added.get(), removed.get(),
                attribute_item.get(), old_item.get());
            observer_queue_record(observer, record.get());
            break;
        }
    }
}

extern "C" void dom_observers_child_replace_notify(void* parent_ptr,
                                                         void* added_ptr,
                                                         void* removed_ptr) {
    RootFrame roots(2);
    Rooted<Item> added_root(roots, dom_observers_node_snapshot(added_ptr, false));
    Rooted<Item> removed_root(roots, dom_observers_node_snapshot(removed_ptr, false));
    dom_observers_children_replace_notify(parent_ptr, added_root.get(), removed_root.get());
}

extern "C" void dom_observers_children_replace_notify(void* parent_ptr, Item added, Item removed,
                                                        Item previous, Item next) {
    DomNode* parent = (DomNode*)parent_ptr;
    if (!parent || (!js_array_length(added) && !js_array_length(removed))) return;
    RootFrame roots(4);
    Rooted<Item> added_root(roots, added), removed_root(roots, removed);
    Rooted<Item> previous_root(roots, previous), next_root(roots, next);
    for (int i = 0; i < observer_count; i++) {
        JsObserverState* observer = observers[i];
        if (observer->kind != JS_OBSERVER_MUTATION) continue;
        for (int j = 0; j < observer->target_count; j++) {
            JsObserverTarget* registration = &observer->targets[j];
            if (!registration->child_list || !observer_registration_matches(registration, parent)) continue;
            observer_queue_children_record(observer, registration, parent, added_root.get(), removed_root.get(),
                previous_root.get(), next_root.get());
            break;
        }
    }
}

static double observer_number_property(Item object, const char* name) {
    Item number = js_to_number(dom_realm_get_name(object, name));
    TypeId type = get_type_id(number);
    if (type == LMD_TYPE_INT) return (double)it2i(number);
    if (type == LMD_TYPE_FLOAT) return it2d(number);
    return 0.0;
}

static Item observer_rect(Item target_item, float* x, float* y, float* width, float* height) {
    // The executor's own handler, not the module's: the module intercepts no
    // geometry operation, so going out to it and back was a round trip.
    Item rect = dom_element_operation_impl(target_item,
        JUBE_DOM_GET_BOUNDING_CLIENT_RECT, nullptr, 0);
    *x = (float)observer_number_property(rect, "x");
    *y = (float)observer_number_property(rect, "y");
    *width = (float)observer_number_property(rect, "width");
    *height = (float)observer_number_property(rect, "height");
    return rect;
}

JS_FORWARD_STATIC_ITEM(observer_make_rect,
    (float x, float y, float width, float height),
    dom_make_rect, ((double)x, (double)y, (double)width, (double)height))

static Item observer_make_box_sizes(float width, float height, bool vertical) {
    RootFrame roots(2);
    Rooted<Item> box_root(roots, js_new_object());
    Rooted<Item> boxes_root(roots, ItemNull);
    dom_realm_set_name(box_root.get(), "inlineSize", js_make_number(vertical ? height : width));
    dom_realm_set_name(box_root.get(), "blockSize", js_make_number(vertical ? width : height));
    boxes_root.set(js_array_new(0));
    js_array_push(boxes_root.get(), box_root.get());
    return boxes_root.get();
}

static float observer_resolve_margin(JsObserverState* observer, int side,
                                     float root_width, float root_height) {
    float basis = (side == 0 || side == 2) ? root_height : root_width;
    return observer->root_margin_percent[side]
        ? observer->root_margin[side] * basis / 100.0f
        : observer->root_margin[side];
}

static bool observer_threshold_crossed(JsObserverState* observer,
                                       float old_ratio, float new_ratio) {
    for (int i = 0; i < observer->threshold_count; i++) {
        float threshold = observer->thresholds[i];
        if ((old_ratio < threshold && new_ratio >= threshold) ||
            (old_ratio >= threshold && new_ratio < threshold)) {
            return true;
        }
    }
    return false;
}

static bool observer_has_principal_box(DomNode* node) {
    if (!node || !node->is_element() || !dom_is_connected(node)) return false;
    DomElement* element = node->as_element();
    if (element->view_type == RDT_VIEW_NONE ||
        element->display.outer == CSS_VALUE_CONTENTS) return false;
    for (DomNode* ancestor = node; ancestor && ancestor->is_element(); ancestor = ancestor->parent) {
        if (ancestor->as_element()->display.inner == CSS_VALUE_NONE) return false;
    }
    return true;
}

enum IntersectionEntrySlot {
    INTERSECTION_TIME, INTERSECTION_ROOT_BOUNDS, INTERSECTION_BOUNDING_RECT,
    INTERSECTION_RECT, INTERSECTION_IS_INTERSECTING, INTERSECTION_RATIO,
    INTERSECTION_TARGET, INTERSECTION_FIELD_COUNT
};

static Item observer_intersection_entry_get(Item callee, Item receiver, Item*, int, uint64_t*) {
    JS_ASSIGN_OR_RETURN(fields, dom_realm_native_private_array_state(receiver,
        JS_CLASS_INTERSECTION_OBSERVER_ENTRY, INTERSECTION_FIELD_COUNT,
        "Illegal IntersectionObserverEntry receiver"));
    return js_elements_get_int(fields, js_fn_native((JsFunction*)callee.function)->target.bits);
}

void dom_intersection_entry_install_interface(Item prototype) {
    static const char* const fields[] = {"time", "rootBounds", "boundingClientRect",
        "intersectionRect", "isIntersecting", "intersectionRatio", "target"};
    dom_install_event_payload_getters(prototype, fields, INTERSECTION_FIELD_COUNT,
        observer_intersection_entry_get);
}

static Item observer_new_intersection_entry(Item fields) {
    RootFrame roots(3);
    Rooted<Item> data(roots, fields), prototype(roots,
        dom_realm_intrinsic_prototype(JS_CLASS_INTERSECTION_OBSERVER_ENTRY)), key(roots, ItemNull);
    if (get_type_id(prototype.get()) != LMD_TYPE_MAP) {
        JS_RETURN_IF_ERROR(dom_realm_ensure_host_global_family("IntersectionObserverEntry"));
        prototype.set(dom_realm_intrinsic_prototype(JS_CLASS_INTERSECTION_OBSERVER_ENTRY));
    }
    key.set(dom_realm_private_key_for_class(prototype.get(), js_name_item("#IntersectionObserverEntry")));
    JS_RETURN_IF_ERROR(key.get());
    // geometry records use private slots, so captured prototype getters cannot be forged by public fields.
    return dom_realm_native_private_array_object(JS_CLASS_INTERSECTION_OBSERVER_ENTRY,
        key.get(), data.get(), prototype.get());
}

static void observer_sample_geometry(void) {
    // Host-driven layout can finish after the loader restored its JS context;
    // sampling is deferred until the retained runtime is installed by the pump.
    if (!context) return;
    UiContext* uicon = (UiContext*)dom_get_ui_context();
    if (!uicon) return;
    for (int i = 0; i < observer_count; i++) {
        JsObserverState* observer = observers[i];
        if (observer->kind == JS_OBSERVER_MUTATION) continue;
        for (int j = 0; j < observer->target_count; j++) {
            JsObserverTarget* target = &observer->targets[j];
            DomDocument* document = target->node->is_element()
                ? target->node->as_element()->doc.get() : target->owner_doc;
            // standalone exports need the first layout even without a page geometry read;
            // host-driven loads still wait for their normal commit boundary.
            if (!document || !dom_ensure_geometry_snapshot(document)) continue;
            RootFrame roots(5);
            Rooted<Item> target_root(roots, dom_wrap_element(target->node));
            float x = 0.0f, y = 0.0f, width = 0.0f, height = 0.0f;
            Rooted<Item> rect_root(roots, observer_rect(target_root.get(),
                &x, &y, &width, &height));
            // the first geometry read can establish the layout that determines skipping.
            bool skipped = target->node->is_element() &&
                dom_engine_content_is_skipped(target->node->as_element(), false);
            if (skipped && observer->kind == JS_OBSERVER_RESIZE) continue;
            Rooted<Item> entry_root(roots, ItemNull);
            Rooted<Item> boxes_root(roots, ItemNull);
            Rooted<Item> intersection_root(roots, ItemNull);
            if (observer->kind == JS_OBSERVER_RESIZE) {
                DomCssBoxSizes sizes = {width, height, width, height, 0.0f, 0.0f, false};
                if (target->node->is_element() &&
                    dom_engine_element_css_boxes(target->node->as_element(), &sizes)) {
                    width = sizes.content_width;
                    height = sizes.content_height;
                    rect_root.set(observer_make_rect(sizes.padding_left, sizes.padding_top, width, height));
                }
                float inline_size = sizes.vertical ? height : width;
                float block_size = sizes.vertical ? width : height;
                if (target->sampled && fabsf(inline_size - target->last_inline_size) < 0.01f &&
                    fabsf(block_size - target->last_block_size) < 0.01f) continue;
                target->sampled = true;
                target->last_inline_size = inline_size;
                target->last_block_size = block_size;
                entry_root.set(js_new_object());
                dom_realm_set_name(entry_root.get(), "target", target_root.get());
                dom_realm_set_name(entry_root.get(), "contentRect", rect_root.get());
                boxes_root.set(observer_make_box_sizes(width, height, sizes.vertical));
                dom_realm_set_name(entry_root.get(), "contentBoxSize", boxes_root.get());
                boxes_root.set(observer_make_box_sizes(sizes.border_width, sizes.border_height, sizes.vertical));
                dom_realm_set_name(entry_root.get(), "borderBoxSize", boxes_root.get());
                observer_queue_record(observer, entry_root.get());
                continue;
            }

            float root_x = 0.0f;
            float root_y = 0.0f;
            float root_width = uicon->viewport_width;
            float root_height = uicon->viewport_height;
            if (observer->root) {
                observer_rect(dom_wrap_element(observer->root), &root_x, &root_y,
                              &root_width, &root_height);
            }
            float root_top = root_y - observer_resolve_margin(observer, 0,
                root_width, root_height);
            float root_right = root_x + root_width + observer_resolve_margin(observer, 1,
                root_width, root_height);
            float root_bottom = root_y + root_height + observer_resolve_margin(observer, 2,
                root_width, root_height);
            float root_left = root_x - observer_resolve_margin(observer, 3,
                root_width, root_height);
            float left = x > root_left ? x : root_left;
            float top = y > root_top ? y : root_top;
            float right = x + width < root_right ? x + width : root_right;
            float bottom = y + height < root_bottom ? y + height : root_bottom;
            // even a root inside the same skipped subtree cannot intersect its descendants.
            if (skipped) left = top = right = bottom = 0.0f;
            float intersection_width = right > left ? right - left : 0.0f;
            float intersection_height = bottom > top ? bottom - top : 0.0f;
            // edge contact and collapsed boxes still intersect; absent or skipped boxes do not.
            bool intersecting = !skipped && observer_has_principal_box(target->node) &&
                right >= left && bottom >= top;
            float area = width * height;
            float ratio = area > 0.0f ? (intersection_width * intersection_height) / area
                : (intersecting ? 1.0f : 0.0f);
            if (target->sampled && target->last_intersecting == intersecting &&
                !observer_threshold_crossed(observer, target->last_ratio, ratio)) continue;
            target->sampled = true;
            target->last_intersecting = intersecting;
            target->last_ratio = ratio;
            intersection_root.set(observer_make_rect(left, top,
                intersection_width, intersection_height));
            boxes_root.set(observer_make_rect(root_left, root_top,
                root_right - root_left, root_bottom - root_top));
            entry_root.set(js_array_new(INTERSECTION_FIELD_COUNT));
            js_elements_set_int(entry_root.get(), INTERSECTION_TIME, js_make_number(js_performance_now_ms()));
            js_elements_set_int(entry_root.get(), INTERSECTION_ROOT_BOUNDS, boxes_root.get());
            js_elements_set_int(entry_root.get(), INTERSECTION_BOUNDING_RECT, rect_root.get());
            js_elements_set_int(entry_root.get(), INTERSECTION_RECT, intersection_root.get());
            js_elements_set_int(entry_root.get(), INTERSECTION_IS_INTERSECTING, (Item){.item = b2it(intersecting)});
            js_elements_set_int(entry_root.get(), INTERSECTION_RATIO, js_make_number(ratio));
            js_elements_set_int(entry_root.get(), INTERSECTION_TARGET, target_root.get());
            entry_root.set(observer_new_intersection_entry(entry_root.get()));
            if (item_is_error(entry_root.get())) continue;
            observer_queue_record(observer, entry_root.get());
        }
    }
}

extern "C" void dom_observers_post_layout(void) {
    if (!context || !js_active_runtime_state ||
        !context_capsule(context, CONTEXT_CAPSULE_DOM_OBSERVER)) return;
    JsObserverRuntimeState* state = js_observer_runtime_state();
    if (state->geometry_sampling || state->geometry_sample_scheduled) return;
    for (int i = 0; i < observer_count; i++) {
        if (observers[i]->kind != JS_OBSERVER_MUTATION && observers[i]->target_count) {
            // A later rendering opportunity samples the geometry after Promise
            // jobs and frame callbacks have finished their writes.
            state->geometry_sample_scheduled = true;
            return;
        }
    }
}

extern "C" bool dom_observers_geometry_pending(void) {
    auto* state = context && js_active_runtime_state
        ? (JsObserverRuntimeState*)context_capsule(context, CONTEXT_CAPSULE_DOM_OBSERVER) : nullptr;
    return state && state->geometry_sample_scheduled;
}

extern "C" bool dom_observers_sample_frame(void) {
    if (!dom_observers_geometry_pending()) return false;
    JsObserverRuntimeState* state = js_observer_runtime_state();
    state->geometry_sample_scheduled = false;
    state->geometry_sampling = true;
    observer_sample_geometry();
    state->geometry_sampling = false;
    return true;
}

extern "C" void dom_observers_release_document(DomDocument* document) {
    if (!document || !js_active_runtime_state || !context_capsule(context, CONTEXT_CAPSULE_DOM_OBSERVER)) return;
    for (int i = 0; i < observer_count; i++) {
        JsObserverState* observer = observers[i];
        if (!observer) continue;
        for (int j = 0; j < observer->target_count;) {
            if (observer->targets[j].owner_doc == document) observer_remove_target(observer, j);
            else j++;
        }
        if (observer->root && observer->root->doc == document) {
            if (observer->root_ref.address)
                dom_node_unpin(document, observer->root_ref, DOM_NODE_PIN_OBSERVER);
            observer->root = nullptr;
            observer->root_ref = {};
        }
    }
}

extern "C" void dom_observers_reset(void) {
    // Batch teardown must not instantiate the 64-observer table for scripts
    // that never used an observer; doing so made every test262 reset pay its
    // full zeroing cost.
    if (!js_active_runtime_state || !context_capsule(context, CONTEXT_CAPSULE_DOM_OBSERVER)) return;
    // JSCUO5: observers are individual allocations now, so this releases each
    // one. The old code zeroed the embedded table with `sizeof(observers)`,
    // which after the change would memset eight bytes through a pointer.
    observer_state_release_all(js_observer_runtime_state(), false);
    observer_delivery_scheduled = false;
    js_observer_runtime_state()->geometry_sample_scheduled = false;
    js_observer_runtime_state()->geometry_sampling = false;
}

#undef observers
#undef observer_count
#undef observer_delivery_scheduled
#undef observer_roots_epoch
#undef observer_capacity

static void observer_state_release_all(JsObserverRuntimeState* state, bool free_array) {
    if (!state) return;
    if (state->signal_slots_rooted) {
        heap_unregister_gc_root(&state->signal_slots.item);
        state->signal_slots = ItemNull;
        state->signal_slots_rooted = false;
    }
    for (int i = 0; i < state->observer_count; i++) {
        JsObserverState* observer = state->observers[i];
        if (!observer) continue;
        for (int j = 0; j < observer->target_count; j++) {
            observer_release_target(&observer->targets[j]);
        }
        if (observer->root && observer->root_ref.address) {
            dom_node_unpin(observer->root->doc, observer->root_ref,
                           DOM_NODE_PIN_OBSERVER);
        }
        // JSCUO5: the target array and the observer are separate allocations
        // now and die here rather than with the enclosing struct.
        if (observer->targets) mem_free(observer->targets);
        mem_free(observer);
        state->observers[i] = nullptr;
    }
    state->observer_count = 0;
    if (free_array && state->observers) {
        mem_free(state->observers);
        state->observers = nullptr;
        state->observer_capacity = 0;
    }
}

static void dom_observer_capsule_destroy(void* capsule) {
    JsObserverRuntimeState* state = (JsObserverRuntimeState*)capsule;
    observer_state_release_all(state, true);
    mem_free(state);
}
