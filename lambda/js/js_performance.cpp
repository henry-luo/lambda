#include "js_runtime_internal.hpp"
#include "js_host_globals.hpp"
#include "js_host_hooks.h"
#include "js_object_meta.h"
#include "js_state_guards.h"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/lambda-root-frame.hpp"
#include "js_realm.hpp"
#include "lib/mem_grow.hpp"
#include "lib/time_util.h"
#include "lib/uv_loop.h"
#include "../dom/dom_platform.h"

// Performance time is realm semantics, not thread semantics: browser document
// callbacks can share a worker thread while retaining distinct time origins.
JS_FORWARD_STATIC_EXPRESSION(JsPerformanceState*, js_performance_state, (void),
    js_active_runtime_state ? &js_runtime_state.performance : NULL)

extern "C" double js_performance_monotonic_now_ms(void) {
    JsPerformanceState* state = js_performance_state();
    if (state && state->frame_clock_active) return state->frame_clock_ms;
    if (state && state->virtual_clock_enabled) return state->virtual_clock_ms;
    return (double)time_now_ns() / 1e6;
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

JsPerformanceState* js_performance_resources(void) {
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

double js_performance_epoch_ms() {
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
        ms = js_performance_epoch_now_ms();
    }
    return ms;
}

Item js_install_performance(Item target) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> global(roots, target);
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
    return ItemNull;
}
