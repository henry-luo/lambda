#include "js_runtime_internal.hpp"
#include "js_host_globals.hpp"
#include "js_host_hooks.h"
#include "js_object_meta.h"
#include "js_state_guards.h"
#include "lambda/core/js_well_known_names.h"
#include "../runtime/lambda-root-frame.hpp"
#include "js_realm.hpp"
#include "lib/mem_grow.hpp"
#include "../jube/jube_node_zlib_codec.hpp"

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
    Item err = js_new_error_with_name(js_name_item(name), js_name_item(message));
    js_set_key_cstr(err, "code", js_name_item(code));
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
    Rooted<Item> error(roots, js_new_error_with_name(js_name_item("TypeError"),
        js_name_item("Reader has released its lock")));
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
    js_install_native_accessor(reader.get(), js_name_item("closed"), method.get(), ItemNull, 0);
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
    js_install_native_accessor(obj.get(), js_name_item("locked"), method.get(), ItemNull, 0);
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

Item js_decompression_stream_new(Item format) {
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
