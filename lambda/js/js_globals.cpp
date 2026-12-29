/**
 * JavaScript Process I/O and Global Functions for Lambda v5
 *
 * Implements:
 * - process.stdout.write(str)
 * - process.hrtime.bigint() (as float64 nanoseconds)
 * - process.argv
 * - parseInt, parseFloat, isNaN, isFinite
 * - console.log with multiple arguments
 */
#include "js_runtime.h"
#include "js_host_globals.hpp"
#include "js_typed_array.h"
#include "lambda/core/js_well_known_names.h"
#include "../dom/dom_events.h"
#include "js_error_codes.h"
#include "../jube/jube_node_permission.h"
#include "js_property_attrs.h"
#include "js_host_hooks.h"
#include "js_props.h"
#include "js_class.h"
#include "js_object_meta.h"
#include "js_coerce.h"
#include "js_runtime_state.hpp"
#include "js_runtime_internal.hpp"
#include "js_exec_profile.h"
#include "js_interp.hpp"
#include "mir/js_mir_dynamic.h"

#include "js_function.hpp"
#include "js_builtin_catalog.hpp"
#include "js_state_guards.h"
#include "js_test262_fast_paths.h"
#include "../lambda-data.hpp"
#include "lambda/core/lambda-decimal.hpp"
#include "../lambda.hpp"
#include "lambda/input/input-parsers.h"
#include "lambda/core/name_pool.hpp"
#include "../runtime/heap_api.h"
#include "../runtime/transpiler.hpp"
#include "lambda/input/css/dom_element.hpp"
#include "../jube/jube_interface.h"
#include "lib/base64.h"
#include "lib/arraylist.hpp"
#include "lib/digest.h"
#include "lib/escape.h"
#include "lib/hashmap_helpers.h"
#include "lib/log.h"
#include "lib/mem_grow.hpp"
#include "lib/str.h"
#include "lib/time_util.h"
#include "lib/utf.h"
#include "lib/uv_loop.h"
#include <assert.h>
#include <limits.h>
#include "../dom/dom.h"


#include "lambda/format/format.h"
#include "lib/alloca.h"
#include "lib/url.h"
#include "lib/hex.h"
#include "lib/file.h"
#include "lib/mem.h"
#include <cstring>
#include <cstdio>
#include <cmath>
#include <cstdlib>
#include <cerrno>
#include <time.h>

#ifdef _WIN32
#include <process.h>
#include <windows.h>
#include <tlhelp32.h>
#include <psapi.h>
#define getpid _getpid
#include <direct.h>
#include <io.h>
#define chdir _chdir
#define isatty _isatty
#define realpath(p, r) (_fullpath((r), (p), _MAX_PATH))
#else
#include <unistd.h>
#include <sys/resource.h>
#include <sys/stat.h>
#endif

#ifdef _WIN32
static int js_get_parent_pid_win32(void) {
    DWORD current_pid = GetCurrentProcessId();
    HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snapshot == INVALID_HANDLE_VALUE) return 0;
    PROCESSENTRY32 entry;
    memset(&entry, 0, sizeof(entry));
    entry.dwSize = sizeof(entry);
    int parent_pid = 0;
    if (Process32First(snapshot, &entry)) {
        do {
            if (entry.th32ProcessID == current_pid) {
                parent_pid = (int)entry.th32ParentProcessID;
                break;
            }
        } while (Process32Next(snapshot, &entry));
    }
    CloseHandle(snapshot);
    return parent_pid;
}
#endif

static bool js_is_symbol_item(Item item);


#ifdef __APPLE__
#include <mach/mach.h>
#include <mach/task_info.h>
#endif
// =============================================================================
// Process I/O
// =============================================================================
JS_FORWARD_STATIC_EXPRESSION(Item, js_process_stdio_key, (const char* key, int len), (js_name_item(key, len)))

static Item js_process_stdio_write(Item str_item, FILE* stream) {
    // A host may reserve stdout for a machine protocol; page output remains
    // observable on stderr without corrupting that protocol.
    if (stream == stdout && js_host_hooks_redirect_stdout_to_stderr()) stream = stderr;
    TypeId type = get_type_id(str_item);
    if (type == LMD_TYPE_STRING) {
        String* s = it2s(str_item);
        if (s && s->len > 0) {
            fwrite(s->chars, 1, s->len, stream);
            fflush(stream);
        }
    } else {
        Item str = js_to_string(str_item);
        String* s = it2s(str);
        if (s && s->len > 0) {
            fwrite(s->chars, 1, s->len, stream);
            fflush(stream);
        }
    }
    return (Item){.item = ITEM_TRUE};
}
JS_FORWARD_ITEM(js_process_stdout_write, (Item str_item), js_process_stdio_write, (str_item, stdout))

// process.stderr.write(string) — writes to stderr (fd 2)
JS_FORWARD_ITEM(js_process_stderr_write, (Item str_item), js_process_stdio_write, (str_item, stderr))

// process.stdin.read() — read a line from stdin
extern "C" Item js_process_stdin_read(void) {
    char buf[4096];
    if (fgets(buf, sizeof(buf), stdin) == NULL) {
        return ItemNull;
    }
    int len = (int)strlen(buf);
    String* s = heap_create_name(buf, (size_t)len);
    return (Item){.item = s2it(s)};
}
JS_FORWARD_ITEM(js_process_stdin_destroy, (void), make_js_undefined, ())

extern "C" Item js_process_stdin_setRawMode(Item mode_item) {
    return make_js_undefined();
}

static void js_process_stdin_add_listener(Item self, const char* event_name,
                                          int event_len, Item callback) {
    Item key = event_len == 4 && memcmp(event_name, "data", 4) == 0
        ? js_process_stdio_key("__stdin_data__", 14)
        : js_process_stdio_key("__stdin_end__", 13);
    Item existing = js_get_key_default(self, key);
    if (get_type_id(existing) != LMD_TYPE_ARRAY) {
        existing = js_array_new(0);
        js_set_key_default(self, key, existing);
    }
    js_array_push(existing, callback);
}

static Item js_process_stdin_emit_list(Item listeners, Item arg, bool has_arg) {
    if (get_type_id(listeners) != LMD_TYPE_ARRAY) return ItemNull;
    JS_ARRAY_FOREACH(cb, listeners) {
        if (!js_is_callable(cb)) continue;
        // callback exceptions are returned by the call ABI; callers own the
        // returned lane and must stop dispatch before invoking later listeners.
        JS_ASSIGN_OR_RETURN(callback_result, has_arg
            ? js_call_function(cb, make_js_undefined(), &arg, 1)
            : js_call_function(cb, make_js_undefined(), NULL, 0));
    }
    return ItemNull;
}

static Item js_process_stdin_drain(Item self, Item dest, bool pipe_to_dest) {
    Item drained_key = js_process_stdio_key("__stdin_drained__", 17);
    Item drained = js_get_key_default(self, drained_key);
    if (get_type_id(drained) == LMD_TYPE_BOOL && it2b(drained)) return ItemNull;
    js_set_key_default(self, drained_key, (Item){.item = b2it(true)});

    Item data_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_data__", 14));
    Item end_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_end__", 13));
    Item write_fn = pipe_to_dest
        ? js_get_key_default(dest, js_process_stdio_key("write", 5))
        : make_js_undefined();

    char buf[65536];
    while (true) {
        size_t nread = fread(buf, 1, sizeof(buf), stdin);
        if (nread > 0) {
            if (pipe_to_dest && js_is_callable(write_fn)) {
                Item chunk_str = js_name_item(buf, nread);
                JS_ASSIGN_OR_RETURN(write_result, js_call_function(write_fn, dest, &chunk_str, 1));
            }
            if (get_type_id(data_listeners) == LMD_TYPE_ARRAY) {
                Item chunk = js_buffer_from_bytes(buf, (int)nread);
                JS_ASSIGN_OR_RETURN(emit_result, js_process_stdin_emit_list(data_listeners, chunk, true));
            }
        }
        if (nread < sizeof(buf)) break;
    }
    return js_process_stdin_emit_list(end_listeners, make_js_undefined(), false);
}

extern "C" Item js_process_stdin_on(Item event_item, Item callback) {
    Item self = js_get_this();
    if (!js_is_callable(callback)) return self;
    if (js_string_equals(event_item, "data")) {
        js_process_stdin_add_listener(self, "data", 4, callback);
    } else if (js_string_equals(event_item, "end")) {
        js_process_stdin_add_listener(self, "end", 3, callback);
    } else {
        return self;
    }

    Item data_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_data__", 14));
    Item end_listeners = js_get_key_default(self, js_process_stdio_key("__stdin_end__", 13));
    if (!isatty(0) && get_type_id(data_listeners) == LMD_TYPE_ARRAY &&
        get_type_id(end_listeners) == LMD_TYPE_ARRAY) {
        // Non-TTY child stdin has no libuv reader yet; drain after data/end
        // listeners are present so short child processes do not exit early.
        JS_ASSIGN_OR_RETURN(drain_result, js_process_stdin_drain(self, make_js_undefined(), false));
    }
    return self;
}
JS_FORWARD_ITEM(js_process_stdin_resume, (void), js_get_this, ())
JS_FORWARD_ITEM(js_process_stdin_pause, (void), js_get_this, ())

extern "C" Item js_process_stdin_pipe(Item dest) {
    Item self = js_get_this();
    if (!isatty(0)) {
        JS_ASSIGN_OR_RETURN(drain_result, js_process_stdin_drain(self, dest, true));
    }
    return dest;
}

// process realm state is private to the active EvalContext. OS argv remains
// immutable input; each realm decides when to materialize its JS arrays.
// CLI setup occurs before an EvalContext exists, so these four bootstrap
// inputs deliberately remain control-plane configuration, never JS values.
static const char** js_process_bootstrap_argv_raw = NULL;
static const char** js_process_bootstrap_exec_argv_raw = NULL;
static int js_process_bootstrap_argc_raw = 0;
static int js_process_bootstrap_exec_argc_raw = 0;

JS_FORWARD_STATIC_EXPRESSION(bool*, js_process_exit_requested_slot, (void),
    js_active_runtime_state && js_process_state_ensure(&js_runtime_state)
        ? &js_runtime_state.process->exit_requested : NULL)
#define js_process_state (js_process_state_ensure(&js_runtime_state))
#define js_process_argv_items (js_process_state->argv)
#define js_process_exec_argv_items (js_process_state->exec_argv)
#define js_process_argv_raw js_process_bootstrap_argv_raw
#define js_process_exec_argv_raw js_process_bootstrap_exec_argv_raw
#define js_process_argc_raw js_process_bootstrap_argc_raw
#define js_process_exec_argc_raw js_process_bootstrap_exec_argc_raw
#define js_process_object (js_process_state->object)
#define js_process_exit_code_value (js_process_state->exit_code)
#define js_process_exit_requested_value (js_process_state->exit_requested)
#define js_process_exiting (js_process_state->exiting)
#define process_listener_map (js_process_state->listener_map)
#define process_total_listener_count (js_process_state->total_listener_count)
JS_FORWARD_STATIC_EXPRESSION(bool, js_process_ensure_roots, (void),
    (js_process_state && js_root_vector_ensure_registered(js_process_state)))

extern "C" void js_store_process_argv(int argc, const char** argv) {
    // Store C-level copy — no heap allocation (safe before runtime context is ready)
    js_process_argc_raw = argc;
    js_process_argv_raw = argv;
}

extern "C" const char* const* js_process_bootstrap_arguments(int* argc) {
    if (argc) *argc = js_process_argc_raw;
    return js_process_argv_raw;
}

extern "C" void js_store_process_exec_argv(int argc, const char** argv) {
    js_process_exec_argc_raw = argc;
    js_process_exec_argv_raw = argv;
    js_permission_init_from_argv(argc, argv);
}

static void js_set_process_argv_items(int argc, const char** argv, Item* slot) {
    RootFrame roots(1);
    Array* arr = array();
    Rooted<Item> arr_root(roots, (Item){.array = arr});
    for (int i = 0; i < argc; i++) {
        array_push(arr_root.get().array, js_name_item(argv[i]));
    }
    *slot = array_end(arr_root.get().array);
}

static Item js_get_process_argv_item(Item* slot, int raw_argc,
        const char** raw_argv, void (*set_items)(int, const char**)) {
    if (js_namespace_cache_is_empty(*slot) && raw_argc > 0) {
        set_items(raw_argc, raw_argv);
    }
    if (js_namespace_cache_is_empty(*slot)) {
        RootFrame roots(1);
        Array* arr = array();
        Rooted<Item> arr_root(roots, (Item){.array = arr});
        *slot = array_end(arr_root.get().array);
    }
    return *slot;
}
JS_FORWARD_VOID( js_set_process_argv, (int argc, const char** argv), js_set_process_argv_items, (argc, argv, &js_process_argv_items))
JS_FORWARD_VOID( js_set_process_exec_argv, (int argc, const char** argv), js_set_process_argv_items, (argc, argv, &js_process_exec_argv_items))
JS_FORWARD_ITEM(js_get_process_argv, (void), js_get_process_argv_item, (&js_process_argv_items, js_process_argc_raw, js_process_argv_raw, js_set_process_argv))
JS_FORWARD_ITEM(js_get_process_exec_argv, (void), js_get_process_argv_item, (&js_process_exec_argv_items, js_process_exec_argc_raw, js_process_exec_argv_raw, js_set_process_exec_argv))

JS_FORWARD_EXPRESSION(int, js_is_process_object_value, (Item object),
    !js_namespace_cache_is_empty(js_process_object) && object.item == js_process_object.item)

// process.exit([code])
extern "C" void js_process_emit_exit(int code); // forward declaration

extern "C" bool js_process_exit_requested(void) {
    bool* value = js_process_exit_requested_slot();
    return value && *value;
}

extern "C" Item js_process_exit(Item code_item) {
    int code = js_process_exit_code_value; // default to exitCode
    TypeId type = get_type_id(code_item);
    if (type == LMD_TYPE_INT) code = (int)it2i(code_item);
    else if (type == LMD_TYPE_FLOAT) code = (int)it2d(code_item);
    else if (type == LMD_TYPE_STRING) {
        String* s = it2s(code_item);
        char buf[64];
        int len = (int)s->len < (int)sizeof(buf) - 1 ? (int)s->len : (int)sizeof(buf) - 1;
        str_copy(buf, sizeof(buf), s->chars, len);
        code = atoi(buf);
    }
    // process.exit is a hard termination request; any remaining refed handles
    // are cleanup work, not event-loop liveness roots.
    js_process_exit_requested_value = true;
    // Fire 'exit' listeners before terminating (Node.js compatibility)
    js_process_emit_exit(code);
    exit(code);
}

extern "C" int js_process_current_exit_code(void) {
    if (!js_active_runtime_state) return 0;
    int code = js_process_exit_code_value;
    if (!js_namespace_cache_is_empty(js_process_object) &&
        context && context->name_pool) {
        Item prop = js_get_key_cstr(js_process_object, "exitCode");
        TypeId type = get_type_id(prop);
        if (type == LMD_TYPE_INT) code = (int)it2i(prop);
        else if (type == LMD_TYPE_FLOAT) code = (int)it2d(prop);
    }
    // The CLI rebinds the Runtime-owned context before querying this value;
    // exit status therefore stays local to the realm that executed the script.
    js_process_exit_code_value = code;
    return code;
}

// build process.env as a map of environment variables
static Item build_process_env(void) {
    // D6.3/D6.4.3: process sub-objects are published only after construction,
    // so their builder locals must remain exact roots across every property write.
    RootFrame roots(1);
    Rooted<Item> env_root(roots, js_new_object_with_class(JS_CLASS_PROCESS_ENV));
    Item env = env_root.get();
    extern char** environ;
    if (environ) {
        for (char** e = environ; *e; e++) {
            char* eq = strchr(*e, '=');
            if (eq) {
                Item key = js_name_item(*e, (size_t)(eq - *e));
                Item val = js_name_item(eq + 1, strlen(eq + 1));
                js_set_key_default(env, key, val);
            }
        }
    }
    const char* path_env = getenv("PATH");
    if (path_env && path_env[0]) {
        Item path_key = js_name_item("PATH", 4);
        if (!it2b(js_has_own_property(env, path_key))) {
            Item path_val = js_name_item(path_env, strlen(path_env));
            js_set_key_default(env, path_key, path_val);
        }
    }
    // Skip Node.js flag-checking in common test module — Lambda doesn't support V8 flags
    js_set_key_cstr(env, "NODE_SKIP_FLAG_CHECK", js_name_item("1", 1));
    return env_root.get();
}

static Item build_process_stdio(JsNativeP1 write_target, int fd) {
    RootFrame roots(1);
    Rooted<Item> stream_root(roots, js_new_object());
    js_set_key_cstr(stream_root.get(), "write", js_new_native_function(write_target));
    js_set_key_cstr(stream_root.get(), "fd", (Item){.item = i2it(fd)});
    js_set_key_cstr(stream_root.get(), "isTTY", (Item){.item = b2it(isatty(fd))});
    return stream_root.get();
}
JS_FORWARD_STATIC_ITEM(build_process_stderr, (void), build_process_stdio, (js_process_stderr_write, 2))
JS_FORWARD_STATIC_ITEM(build_process_stdout, (void), build_process_stdio, (js_process_stdout_write, 1))

// build process.stdin object with read() method and basic Readable-like interface
static Item build_process_stdin(void) {
    RootFrame roots(1);
    Rooted<Item> stdin_root(roots, js_new_object());
#define JS_PROCESS_STDIN_METHODS(M) \
    M("read", js_process_stdin_read) M("destroy", js_process_stdin_destroy) \
    M("setRawMode", js_process_stdin_setRawMode) M("on", js_process_stdin_on) \
    M("addListener", js_process_stdin_on) M("pipe", js_process_stdin_pipe) \
    M("resume", js_process_stdin_resume) M("pause", js_process_stdin_pause)
#define JS_PROCESS_STDIN_METHOD(name, target) \
    js_set_key_cstr(stdin_root.get(), name, js_new_native_function(target));
    JS_PROCESS_STDIN_METHODS(JS_PROCESS_STDIN_METHOD)
#undef JS_PROCESS_STDIN_METHOD
#undef JS_PROCESS_STDIN_METHODS
    js_set_key_cstr(stdin_root.get(), "fd", (Item){.item = i2it(0)});
    js_set_key_cstr(stdin_root.get(), "isTTY",
        (Item){.item = b2it(isatty(0))});
    return stdin_root.get();
}

// process.nextTick(callback, ...args) — queue callback before microtasks
extern "C" Item js_process_nextTick(Item rest_args) {
    int argc = js_array_length(rest_args);
    if (argc == 0) return make_js_undefined();
    Item callback = js_elements_get_int(rest_args, 0);
    if (!js_is_callable(callback)) {
        return js_throw_type_error("The \"callback\" argument must be of type function");
    }
    if (argc == 1) {
        // no extra args — enqueue callback directly
        js_next_tick_enqueue(callback);
    } else {
        // bind extra args: callback.bind(undefined, arg1, arg2, ...)
        int extra = argc - 1;
        Item* bound_args = LAMBDA_ALLOCA(extra, Item);
        for (int i = 0; i < extra; i++) {
            bound_args[i] = js_elements_get_int(rest_args, i + 1);
        }
        Item bound = js_bind_function(callback, make_js_undefined(), bound_args, extra);
        js_next_tick_enqueue(bound);
    }
    return make_js_undefined();
}

// process.binding(name) — deprecated, returns empty objects or specific bindings
extern "C" Item js_process_binding(Item name) {
    if (get_type_id(name) != LMD_TYPE_STRING) return js_new_object();
    String* s = it2s(name);
    // process.binding('natives') — return empty object (tests check it exists)
    // process.binding('config') — return config object
    if (s->len == 6 && memcmp(s->chars, "config", 6) == 0) {
        Item cfg = js_new_object();
        js_set_key_cstr(cfg, "hasOpenSSL", (Item){.item = ITEM_FALSE});
        js_set_key_cstr(cfg, "hasCrypto", (Item){.item = ITEM_TRUE});
        js_set_key_cstr(cfg, "fipsMode", (Item){.item = ITEM_FALSE});
        return cfg;
    }
    return js_new_object();
}

// process.dlopen(module, filename) — stub for native addon loading
JS_FORWARD_ITEM(js_process_dlopen, (Item module, Item filename), js_throw_type_error_code, ("ERR_DLOPEN_FAILED", "process.dlopen is not supported in Lambda"))

// Set.has() stub — always returns false (for allowedNodeEnvironmentFlags)
extern "C" Item js_set_has_stub(Item self, Item key) {
    (void)key;
    return (Item){.item = ITEM_FALSE};
}

// process.report.getReport() — return minimal diagnostic report
extern "C" Item js_process_report_getReport(void) {
    Item report = js_new_object();
    Item header = js_new_object();
    js_set_key_cstr(header, "nodeVersion", make_string_item("v20.0.0"));
    js_set_key_cstr(header, "platform",
#ifdef __APPLE__
        make_string_item("darwin"));
#elif defined(__linux__)
        make_string_item("linux"));
#else
        make_string_item("win32"));
#endif
    js_set_key_cstr(report, "header", header);
    return report;
}

// process.emitWarning(warning, type, code) — emit a warning
// Node.js: emits 'warning' event on process after the default stderr write.
extern "C" Item js_process_emitWarning(Item warning, Item type_item, Item code_item) {
    // Build a Warning object if warning is a string
    Item warning_obj;
    if (get_type_id(warning) == LMD_TYPE_STRING) {
        warning_obj = js_new_object();
        js_set_key_cstr(warning_obj, "message", warning);

        // Check if type_item is an options object { type, code, detail }
        if (get_type_id(type_item) == LMD_TYPE_MAP) {
            Item opt_type = js_get_key_cstr(type_item, "type");
            Item opt_code = js_get_key_cstr(type_item, "code");
            Item opt_detail = js_get_key_cstr(type_item, "detail");
            js_set_key_cstr(warning_obj, "name",
                get_type_id(opt_type) == LMD_TYPE_STRING ? opt_type :
                    make_string_item("Warning"));
            if (get_type_id(opt_code) == LMD_TYPE_STRING)
                js_set_key_cstr(warning_obj, "code", opt_code);
            if (get_type_id(opt_detail) == LMD_TYPE_STRING)
                js_set_key_cstr(warning_obj, "detail", opt_detail);
        } else {
            js_set_key_cstr(warning_obj, "name",
                get_type_id(type_item) == LMD_TYPE_STRING ? type_item :
                    make_string_item("Warning"));
            if (get_type_id(code_item) == LMD_TYPE_STRING) {
                js_set_key_cstr(warning_obj, "code", code_item);
            }
        }
    } else {
        warning_obj = warning;
    }

    Item warning_message = js_get_key_cstr(warning_obj, "message");
    if (get_type_id(warning_message) == LMD_TYPE_STRING) {
        String* msg = it2s(warning_message);
        if (msg) {
            char* line = mem_join2(msg->chars, msg->len, "\n", 1, MEM_CAT_JS_RUNTIME);
            Item line_item = (Item){.item = s2it(heap_strcpy(line, msg->len + 1))};
            mem_free(line);

            // warning observers expect the default stderr write to happen
            // before process emits the public 'warning' event.
            Item stderr_obj = js_get_key_cstr(js_process_object, "stderr");
            Item write_fn = js_get_key_cstr(stderr_obj, "write");
            if (js_is_callable(write_fn)) {
                JS_ASSIGN_OR_RETURN(write_result, js_call_function(write_fn, stderr_obj, &line_item, 1));
            } else {
                js_process_stderr_write(line_item);
            }
        }
    }

    js_process_emit(js_name_item("warning", 7), warning_obj);
    return make_js_undefined();
}

extern "C" Item js_node_throw_system_error(const char* syscall, int error_number) {
    if (!syscall) return ItemNull;
#ifndef _WIN32
    const char* code = error_number == ESRCH ? "ESRCH" :
        uv_err_name(uv_translate_sys_error(error_number));
#else
    const char* code = uv_err_name(uv_translate_sys_error(error_number));
#endif
    char message[128];
    snprintf(message, sizeof(message), "%s %s", syscall, code ? code : "UNKNOWN");
    RootFrame roots(4);
    Rooted<Item> message_root(roots, js_name_item(message, (int)strlen(message)));
    Rooted<Item> error_root(roots, js_new_error(message_root.get()));
    Rooted<Item> key_root(roots, js_name_item("code", 4));
    Rooted<Item> value_root(roots,
        js_name_item(code ? code : "UNKNOWN", (int)strlen(code ? code : "UNKNOWN")));
    js_set_key_default(error_root.get(), key_root.get(), value_root.get());
    key_root.set(js_name_item("errno", 5));
    js_set_key_default(error_root.get(), key_root.get(),
        (Item){.item = i2it((int64_t)-error_number)});
    key_root.set(js_name_item("syscall", 7));
    value_root.set(js_name_item(syscall, (int)strlen(syscall)));
    js_set_key_default(error_root.get(), key_root.get(), value_root.get());
    return js_throw_value(error_root.get());
}

// POSIX: process.getuid/getgid/geteuid/getegid
#ifndef _WIN32
#include <signal.h>
#endif

// build process.versions object
static Item build_process_versions(void) {
    RootFrame roots(1);
    Rooted<Item> versions_root(roots, js_new_object());
    js_set_key_cstr(versions_root.get(), "node", make_string_item("20.0.0"));
    js_set_key_cstr(versions_root.get(), "lambda", make_string_item("1.0.0"));
    js_set_key_cstr(versions_root.get(), "v8", make_string_item("0.0.0"));
    js_set_key_cstr(versions_root.get(), "uv", make_string_item("1.0.0"));
    js_set_key_cstr(versions_root.get(), "modules", make_string_item("115"));
    // the native crypto provider is mbedTLS; never advertise OpenSSL.
    js_set_key_cstr(versions_root.get(), "zlib", make_string_item("1.3.0"));
    js_set_key_cstr(versions_root.get(), "napi", make_string_item("9"));
    return versions_root.get();
}

template <typename Target>
JS_FORWARD_STATIC_VOID( js_process_set_method, (Item ns, const char* name, Target target,         int adapter_arity), js_install_native_method, (ns, name, target, adapter_arity))

// ─── process.on(event, listener) ────────────────────────────────────────────
// One dynamic event map owns every process listener, including lifecycle
// events, so delivery cannot diverge from process.listeners().

static void js_process_update_events_count(void);

static Item get_process_listener_map() {
    if (process_listener_map.item == 0) {
        if (!js_process_ensure_roots()) return ItemNull;
        process_listener_map = js_new_object();
    }
    return process_listener_map;
}

static void js_process_record_uncaught_handler_failure(void) {
    js_process_exit_code_value = 1;
    if (js_process_object.item != ITEM_NULL) {
        js_set_key_cstr(js_process_object, "exitCode", (Item){.item = i2it(1)});
    }
    log_error("js-process-uncaught-fatal: uncaughtException listener threw");
}

extern "C" Item js_process_on(Item event_name, Item listener) {
    TypeId etype = get_type_id(event_name);
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;
    if (!js_is_callable(listener)) return js_process_object;
    // also store in general listener map
    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) {
        arr = js_array_new(0);
        js_set_key_default(map, event_name, arr);
    }
    js_array_push(arr, listener);
    process_total_listener_count++;
    js_process_update_events_count();

    // return process for chaining
    return js_process_object;
}

static Item js_process_emit_args(Item event_name, Item* args, int arg_count) {
    TypeId etype = get_type_id(event_name);
    if (etype != LMD_TYPE_STRING && !js_key_is_symbol_c(event_name)) return (Item){.item = b2it(false)};

    bool is_uncaught = js_string_equals(event_name, "uncaughtException");

    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) return (Item){.item = b2it(false)};
    int64_t len = js_array_length(arr);
    if (len == 0) return (Item){.item = b2it(false)};
    for (int64_t i = 0; i < len; i++) {
        Item listener = js_elements_get_int(arr, i);
        if (js_is_callable(listener)) {
            Item listener_result = js_call_function(listener, js_process_object, args, arg_count);
            if (item_is_error(listener_result)) {
                if (is_uncaught) js_process_record_uncaught_handler_failure();
                return listener_result;
            }
        }
    }
    return (Item){.item = b2it(true)};
}

// process.emit(event, ...args) — emit an event on process
JS_FORWARD_ITEM(js_process_emit, (Item event_name, Item arg1), js_process_emit_args, (event_name, &arg1, 1))

extern "C" Item js_process_emit2(Item event_name, Item arg1, Item arg2) {
    Item args[2] = { arg1, arg2 };
    return js_process_emit_args(event_name, args, 2);
}

extern "C" void js_process_emit_exit(int code) {
    // Guard against double-firing (process.exit() fires then transpiler cleanup fires)
    if (js_process_exiting) return;
    js_process_exiting = true;
    Item code_item = (Item){.item = i2it((int64_t)code)};
    Item map = get_process_listener_map();
    Item listeners = js_get_key_default(map, js_name_item("exit", 4));
    if (get_type_id(listeners) != LMD_TYPE_ARRAY) return;
    JS_ARRAY_FOREACH(listener, listeners) {
        if (js_is_callable(listener)) {
            // Exit delivery has historically ignored listener failures while
            // continuing the remaining callbacks.
            js_call_function(listener, js_process_object, &code_item, 1);
        }
    }
}

extern "C" Item js_process_emit_before_exit(int code) {
    if (js_process_exiting) return ItemNull;
    Item code_item = (Item){.item = i2it((int64_t)code)};
    return js_process_emit_args(js_name_item("beforeExit", 10), &code_item, 1);
}

extern "C" void js_process_reset_listeners(void) {
    if (!js_active_runtime_state || !js_runtime_state.process) return;
    js_process_exiting = false;
    js_process_exit_requested_value = false;
    process_total_listener_count = 0;
    // don't reset process_listener_map — it'll be GC'd
    process_listener_map = (Item){0};
}

extern "C" Item js_process_removeListener(Item event_name, Item listener);

static Item js_process_once_wrapper(Item env_item, Item arg1, Item arg2) {
    JS_ENV_OR_UNDEFINED(env, env_item);
    Item event_name = env[0];
    Item listener = env[1];
    Item wrapper = env[2];
    js_process_removeListener(event_name, wrapper);
    if (js_is_callable(listener)) {
        Item args[2] = { arg1, arg2 };
        return js_call_function(listener, js_process_object, args, 2);
    }
    return make_js_undefined();
}

// process.once(event, listener) — like process.on but fires only once
extern "C" Item js_process_once(Item event_name, Item listener) {
    TypeId etype = get_type_id(event_name);
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;
    if (!js_is_callable(listener)) return js_process_object;

    Item* env = js_alloc_env(3);
    env[0] = event_name;
    env[1] = listener;
    Item wrapper = js_new_native_closure(js_process_once_wrapper, 2, env, 3);
    env[2] = wrapper;
    return js_process_on(event_name, wrapper);
}

static void js_process_update_events_count(void) {
    js_set_key_cstr(js_process_object, "_eventsCount", (Item){.item = i2it((int64_t)process_total_listener_count)});
}

// process.removeListener(event, listener)
extern "C" Item js_process_removeListener(Item event_name, Item listener) {
    TypeId etype = get_type_id(event_name);
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;
    if (!js_is_callable(listener)) return js_process_object;

    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY || !arr.array) return js_process_object;

    int64_t len = js_array_length(arr);
    int64_t write = 0;
    int64_t removed = 0;
    for (int64_t read = 0; read < len; read++) {
        Item current = js_elements_get_int(arr, read);
        if (current.item == listener.item) {
            removed++;
            continue;
        }
        if (write != read) arr.array->items[write] = current;
        write++;
    }
    arr.array->length = write;
    if (removed > 0) {
        process_total_listener_count -= (int)removed;
        if (process_total_listener_count < 0) process_total_listener_count = 0;
        js_process_update_events_count();
    }
    return js_process_object;
}

// process.removeAllListeners(event)
extern "C" Item js_process_removeAllListeners(Item event_name) {
    extern void js_promise_note_unhandled_listener_reset(void);
    TypeId etype = get_type_id(event_name);
    if (etype == LMD_TYPE_UNDEFINED || event_name.item == ITEM_JS_UNDEFINED || event_name.item == ItemNull.item) {
        process_total_listener_count = 0;
        if (!js_process_ensure_roots()) return ItemNull;
        process_listener_map = js_new_object();
        js_process_update_events_count();
        js_promise_note_unhandled_listener_reset();
        return js_process_object;
    }
    bool is_sym = js_key_is_symbol_c(event_name);
    if (etype != LMD_TYPE_STRING && !is_sym) return js_process_object;

    if (etype == LMD_TYPE_STRING &&
            js_string_equals(event_name, "unhandledRejection")) {
        js_promise_note_unhandled_listener_reset();
    }

    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) == LMD_TYPE_ARRAY && arr.array) {
        int64_t removed = js_array_length(arr);
        arr.array->length = 0;
        process_total_listener_count -= (int)removed;
        if (process_total_listener_count < 0) process_total_listener_count = 0;
        js_process_update_events_count();
    }
    return js_process_object;
}

// process.listenerCount(event) — return count of listeners for event
extern "C" Item js_process_listenerCount(Item event_name) {
    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) return (Item){.item = i2it(0)};
    return (Item){.item = i2it(js_array_length(arr))};
}

// process.listeners(event) — return array of listeners
extern "C" Item js_process_listeners(Item event_name) {
    Item map = get_process_listener_map();
    Item arr = js_get_key_default(map, event_name);
    if (get_type_id(arr) != LMD_TYPE_ARRAY) return js_array_new(0);
    return arr;
}


extern "C" Item js_get_process_object_value(void) {
    if (js_namespace_cache_is_empty(js_process_object)) {
        if (!js_process_ensure_roots()) return ItemNull;
        js_process_object = js_object_create(ItemNull);

        // argv
        js_set_name_key(js_process_object, "argv", 4, js_get_process_argv());

        // pid, ppid
        js_set_key_cstr(js_process_object, "pid",
            (Item){.item = i2it((int64_t)getpid())});
        js_set_key_cstr(js_process_object, "ppid",
#ifdef _WIN32
            (Item){.item = i2it((int64_t)js_get_parent_pid_win32())});
#else
            (Item){.item = i2it((int64_t)getppid())});
#endif

        // platform, arch, version
#ifdef __APPLE__
        js_set_key_cstr(js_process_object, "platform", make_string_item("darwin"));
#elif defined(__linux__)
        js_set_key_cstr(js_process_object, "platform", make_string_item("linux"));
#elif defined(_WIN32)
        js_set_key_cstr(js_process_object, "platform", make_string_item("win32"));
#endif

#if defined(__aarch64__) || defined(_M_ARM64)
        js_set_key_cstr(js_process_object, "arch", make_string_item("arm64"));
#elif defined(__x86_64__) || defined(_M_X64)
        js_set_key_cstr(js_process_object, "arch", make_string_item("x64"));
#endif

        js_set_key_cstr(js_process_object, "version", make_string_item("v20.0.0"));

        // Host-owned process lifecycle and event-loop methods.
        js_process_set_method(js_process_object, "exit", js_process_exit, 1);
        js_process_set_method(js_process_object, "nextTick", js_process_nextTick, -1);
#define JS_PROCESS_EVENT_METHODS(M) \
        M("on", js_process_on, 2) M("addListener", js_process_on, 2) \
        M("once", js_process_once, 2) M("emit", js_process_emit, 2) \
        M("off", js_process_removeListener, 2) M("removeListener", js_process_removeListener, 2) \
        M("removeAllListeners", js_process_removeAllListeners, 1) \
        M("listenerCount", js_process_listenerCount, 1) M("listeners", js_process_listeners, 1) \
        M("prependListener", js_process_on, 2) M("prependOnceListener", js_process_once, 2)
#define JS_PROCESS_INSTALL_EVENT_METHOD(name, target, arity) \
        js_process_set_method(js_process_object, name, target, arity);
        JS_PROCESS_EVENT_METHODS(JS_PROCESS_INSTALL_EVENT_METHOD)
#undef JS_PROCESS_INSTALL_EVENT_METHOD
#undef JS_PROCESS_EVENT_METHODS

        // versions object
        js_set_key_cstr(js_process_object, "versions", build_process_versions());

        // title
        js_set_key_cstr(js_process_object, "title", make_string_item("lambda"));

        // env
        js_set_key_cstr(js_process_object, "env", build_process_env());

        // stdout, stderr, stdin
        js_set_key_cstr(js_process_object, "stdout", build_process_stdout());
        js_set_key_cstr(js_process_object, "stderr", build_process_stderr());
        js_set_key_cstr(js_process_object, "stdin", build_process_stdin());

        // exitCode — default 0
        js_set_key_cstr(js_process_object, "exitCode", (Item){.item = i2it(0)});

        // execPath — absolute path to the lambda.exe binary
        if (js_process_argv_raw && js_process_argc_raw > 0) {
            char execpath_buf[1024];
            if (realpath(js_process_argv_raw[0], execpath_buf)) {
                js_set_key_cstr(js_process_object, "execPath",
                    js_name_item(execpath_buf, (int)strlen(execpath_buf)));
            } else {
                js_set_key_cstr(js_process_object, "execPath",
                    js_name_item(js_process_argv_raw[0]));
            }
        }

        js_set_key_cstr(js_process_object, "execArgv", js_get_process_exec_argv());

        // config — minimal process.config for Node.js compat
        {
            JS_ROOTS(roots, config_root, js_new_object(), variables_root, js_new_object());
            js_set_key_cstr(variables_root.get(), "v8_enable_i18n_support", (Item){.item = i2it(0)});
            js_set_key_cstr(variables_root.get(), "node_shared", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(variables_root.get(), "node_use_ffi", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(config_root.get(), "variables", variables_root.get());
            js_set_key_cstr(js_process_object, "config", config_root.get());
        }

        // features — minimal process.features for Node.js compat
        {
            RootFrame roots(1);
            Rooted<Item> features_root(roots, js_new_object());
#define JS_PROCESS_FEATURES(M) \
            M("inspector", ITEM_FALSE) M("debug", ITEM_FALSE) M("uv", ITEM_TRUE) \
            M("tls_alpn", ITEM_FALSE) M("tls_sni", ITEM_FALSE) M("tls_ocsp", ITEM_FALSE) \
            M("tls", ITEM_FALSE) M("ipv6", ITEM_TRUE) M("openssl_is_boringssl", ITEM_TRUE) \
            M("quic", ITEM_FALSE) M("cached_builtins", ITEM_TRUE) \
            M("require_module", ITEM_TRUE) M("typescript", ITEM_FALSE)
#define JS_PROCESS_SET_FEATURE(name, value) \
            js_set_key_cstr(features_root.get(), name, (Item){.item = value});
            JS_PROCESS_FEATURES(JS_PROCESS_SET_FEATURE)
#undef JS_PROCESS_SET_FEATURE
#undef JS_PROCESS_FEATURES
            js_set_key_cstr(js_process_object, "features", features_root.get());
        }

        // POSIX: process.getuid(), getgid(), geteuid(), getegid()
        // process.argv0 — the original argv[0] value
        js_set_key_cstr(js_process_object, "argv0", make_string_item("lambda"));

        // process.emitWarning(warning, type, code)
        js_set_native_key(js_process_object, js_name_item("emitWarning", 11), js_process_emitWarning);

        // process.release — Node.js compat
        {
            RootFrame roots(1);
            Rooted<Item> release_root(roots, js_new_object());
            js_set_key_cstr(release_root.get(), "name", js_name_item("node", 4));
            js_set_key_cstr(js_process_object, "release", release_root.get());
        }

        // process.binding(name) — deprecated, but tests check it exists
        {
            extern Item js_process_binding(Item name);
            js_set_native_key(js_process_object, js_name_item("binding", 7), js_process_binding);
            extern Item js_process_dlopen(Item module, Item filename);
            js_set_native_key(js_process_object, js_name_item("dlopen", 6), js_process_dlopen);
        }

        // process.allowedNodeEnvironmentFlags — Set of known flags
        {
            // Create an empty Set-like object with .has() method
            RootFrame roots(1);
            Rooted<Item> flags_root(roots, js_new_object());
            extern Item js_set_has_stub(Item self, Item key);
            js_set_key_cstr(flags_root.get(), "has", js_new_native_function(js_set_has_stub));
            js_set_key_cstr(js_process_object, "allowedNodeEnvironmentFlags", flags_root.get());
        }

        // process.report — diagnostic report stub
        {
            RootFrame roots(1);
            Rooted<Item> report_root(roots, js_new_object());
            extern Item js_process_report_getReport(void);
            js_set_key_cstr(report_root.get(), "getReport",
                js_new_native_function(js_process_report_getReport));
            js_set_key_cstr(report_root.get(), "directory", make_string_item(""));
            js_set_key_cstr(report_root.get(), "filename", make_string_item(""));
            js_set_key_cstr(report_root.get(), "compact", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(report_root.get(), "reportOnFatalError", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(report_root.get(), "reportOnSignal", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(report_root.get(), "reportOnUncaughtException", (Item){.item = ITEM_FALSE});
            js_set_key_cstr(js_process_object, "report", report_root.get());
        }

        // `process` itself is an ordinary JS global. Activating node-core here
        // made every fresh realm retain Jube-owned caches despite never using a
        // Node API; require("process") performs the activation on actual use.
    }
    return js_process_object;
}

// =============================================================================
// setImmediate / clearImmediate
// =============================================================================

// setImmediate(callback) — schedule callback as a microtask (next tick)
extern "C" Item js_setImmediate(Item callback) {
    if (!js_is_callable(callback)) {
        return js_throw_type_error_code("ERR_INVALID_ARG_TYPE",
            "The \"callback\" argument must be of type function.");
    }
    extern Item js_setImmediate_timer(Item cb);
    return js_setImmediate_timer(callback);
}

// setImmediate with extra args passed as a JS array (used by transpiler)
extern "C" Item js_setImmediate_with_args(Item callback, Item args_array) {
    if (!js_is_callable(callback)) {
        return js_throw_type_error_code("ERR_INVALID_ARG_TYPE",
            "The \"callback\" argument must be of type function.");
    }
    extern Item js_setImmediate_timer_args(Item cb, Item args_array);
    return js_setImmediate_timer_args(callback, args_array);
}

// clearImmediate(id) — cancel a setImmediate
JS_FORWARD_VOID( js_clearImmediate, (Item id), js_clearTimeout, (id))

// =============================================================================
// Global Functions
// =============================================================================

extern "C" Item js_parseInt(Item str_item, Item radix_item) {
    // ToInt32 may run guest code, even when the input string is empty.
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> radix(roots, radix_item), text(roots, js_to_string(str_item));
    JS_RETURN_IF_ERROR(text.get());
    int32_t base = 0;
    if (get_type_id(radix.get()) != LMD_TYPE_UNDEFINED) {
        JS_ASSIGN_OR_RETURN(number, js_to_number(radix.get()));
        base = js_to_int32(js_get_number(number));
    }
    return js_make_number(js_parse_integer_text(it2s(text.get()), base));
}

extern "C" Item js_parseFloat(Item str_item) {
    JS_ASSIGN_OR_RETURN(text, js_to_string(str_item));
    return js_make_number(js_parse_number_text(it2s(text), 1));
}

static Item js_prepare_number_predicate(Item value, Item* number) {
    // ES numeric predicates reject Symbols before invoking ToNumber.
    if (js_is_symbol(value)) {
        return js_throw_type_error("Cannot convert a Symbol value to a number");
    }
    *number = js_to_number(value);
    return item_is_error(*number) ? *number : js_status_ok();
}

extern "C" Item js_isNaN(Item value) {
    // ES spec: ToNumber(Symbol) throws TypeError
    Item num;
    JS_RETURN_IF_ERROR(js_prepare_number_predicate(value, &num));
    TypeId type = get_type_id(num);
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(num);
        return (Item){.item = isnan(d) ? ITEM_TRUE : ITEM_FALSE};
    }
    return (Item){.item = ITEM_FALSE};
}

extern "C" Item js_isFinite(Item value) {
    // ES spec: ToNumber(Symbol) throws TypeError
    Item num;
    JS_RETURN_IF_ERROR(js_prepare_number_predicate(value, &num));
    TypeId type = get_type_id(num);
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(num);
        return (Item){.item = isfinite(d) ? ITEM_TRUE : ITEM_FALSE};
    }
    if (type == LMD_TYPE_INT) {
        return (Item){.item = ITEM_TRUE};
    }
    return (Item){.item = ITEM_FALSE};
}

// =============================================================================
// Number Methods
// =============================================================================

// ES-spec rounding helper: round to 'keep' significant digits using round-half-up.
// Uses string-based rounding on snprintf output to avoid intermediate FP precision loss.
// out_digits: receives the rounded significant digit characters
// out_len: receives the count of significant digits
// out_exp: receives the (possibly adjusted) base-10 exponent
static void js_round_sig_digits(double abs_d, int keep,
                                char* out_digits, int* out_len, int* out_exp) {
    // Format with full double precision (20 decimal places = 21 sig digits)
    char wide[64];
    snprintf(wide, sizeof(wide), "%.20e", abs_d);

    // Parse: digit.digits e [+/-] exp
    char all_digits[32];
    int all_count = 0;
    char* p = wide;
    all_digits[all_count++] = *p++; // first significant digit
    if (*p == '.') p++;
    while (*p && *p != 'e' && all_count < 30) {
        all_digits[all_count++] = *p++;
    }
    int exp_val = 0;
    if (*p == 'e') exp_val = atoi(p + 1);

    // Copy first 'keep' digits (pad with '0' if needed)
    for (int i = 0; i < keep; i++) {
        out_digits[i] = (i < all_count) ? all_digits[i] : '0';
    }
    *out_len = keep;
    *out_exp = exp_val;

    // Check rounding digit at position 'keep'
    if (keep < all_count) {
        int rd = all_digits[keep] - '0';
        bool round_up = false;
        if (rd > 5) {
            round_up = true;
        } else if (rd == 5) {
            // ES spec: ties round up (pick larger n)
            // But first check if remaining digits make it > 0.5
            round_up = true; // assume tie → round up
            for (int i = keep + 1; i < all_count; i++) {
                if (all_digits[i] != '0') {
                    round_up = true; // definitely > 0.5
                    break;
                }
            }
        }
        if (round_up) {
            for (int i = keep - 1; i >= 0; i--) {
                out_digits[i]++;
                if (out_digits[i] <= '9') break;
                out_digits[i] = '0';
                if (i == 0) {
                    // Carry out: result becomes 10...0, adjust exponent
                    out_digits[0] = '1';
                    for (int j = 1; j < keep; j++) out_digits[j] = '0';
                    (*out_exp)++;
                }
            }
        }
    }
}

extern "C" Item js_toFixed(Item num_item, Item digits_item) {
    double num;
    TypeId type = get_type_id(num_item);
    if (type == LMD_TYPE_FLOAT) {
        num = it2d(num_item);
    } else if (type == LMD_TYPE_INT) {
        num = (double)it2i(num_item);
    } else {
        return js_to_string(num_item);
    }

    // Step 1-4 per spec: validate fractionDigits BEFORE checking NaN
    // ES spec: ToInteger(fractionDigits) — call ToNumber first, then truncate
    int digits = 0;
    TypeId dtype = get_type_id(digits_item);
    if (dtype == LMD_TYPE_UNDEFINED) {
        digits = 0;
    } else {
        // ES §7.1.4 ToNumber: Symbol → TypeError. Some js_to_number paths
        // currently return NaN silently for Symbols, which would let toFixed
        // fall through to digits=0 — spec mandates TypeError before any
        // RangeError checks.
        if (js_key_is_symbol_c(digits_item)) {
            return js_throw_type_error("Cannot convert a Symbol value to a number");
        }
        JS_ASSIGN_OR_RETURN(coerced, js_to_number(digits_item));
        TypeId ct = get_type_id(coerced);
        double fd = 0;
        if (ct == LMD_TYPE_INT) fd = (double)it2i(coerced);
        else if (ct == LMD_TYPE_FLOAT) fd = it2d(coerced);
        if (isnan(fd)) fd = 0;
        digits = (int)fd;
    }

    // ES spec: RangeError if digits < 0 or > 100
    if (digits < 0 || digits > 100) {
        return js_throw_range_error("toFixed() digits argument must be between 0 and 100");
    }

    // Step 5: If x is NaN, return "NaN"
    if (isnan(num)) return js_name_item("NaN", 3);

    // Step 6: If x is not finite, format Infinity
    if (isinf(num)) return num > 0
        ? js_name_item("Infinity", 8)
        : js_name_item("-Infinity", 9);

    // ES spec step 9: If x >= 10^21, return ToString(x)
    if (fabs(num) >= 1e21) {
        return js_to_string(num_item);
    }

    char buf[128];
    bool negative = num < 0;
    double abs_num = fabs(num);

    // Use string-based rounding: format with full precision, then round manually
    // to avoid intermediate floating-point precision loss
    if (abs_num == 0.0) {
        char* p = buf;
        if (negative) *p++ = '-';
        *p++ = '0';
        if (digits > 0) {
            *p++ = '.';
            for (int i = 0; i < digits; i++) *p++ = '0';
        }
        *p = '\0';
    } else {
        // Get significant digits and exponent via helper
        char sig[128];
        int sig_len, exp_val;
        // Number of significant digits needed: exponent + 1 + digits
        int exp_est = (int)floor(log10(abs_num));
        int keep = exp_est + 1 + digits;
        if (keep <= 0) {
            // Value is too small for any digit at this precision
            // Check if we should round up to 10^(-digits)
            char wide[64];
            snprintf(wide, sizeof(wide), "%.20e", abs_num);
            // The value is abs_num = sig * 10^we, we need to check if abs_num * 10^digits >= 0.5
            // i.e., if the (digits+1)th decimal place rounds up
            // Simplified: if keep == 0, check the first sig digit for >= 5
            // if keep < 0, result is always 0
            bool round_up = false;
            if (keep == 0) {
                // First sig digit determines rounding
                int first_digit = wide[0] - '0';
                if (first_digit > 5) round_up = true;
                else if (first_digit == 5) {
                    // Check remaining digits
                    round_up = true;
                    char* dp = wide + 2; // skip first digit and '.'
                    while (*dp && *dp != 'e') {
                        if (*dp != '0') { round_up = true; break; }
                        dp++;
                    }
                }
            }
            char* p = buf;
            if (round_up) {
                if (negative) *p++ = '-';
                // Result: 0.00...01 with digits decimal places
                *p++ = '0';
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < digits - 1; i++) *p++ = '0';
                    *p++ = '1';
                } else {
                    *p++ = '1'; // shouldn't happen since keep=0 implies exp+1+d=0
                }
            } else {
                *p++ = '0';
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < digits; i++) *p++ = '0';
                }
            }
            *p = '\0';
        } else {
            if (keep > 21) keep = 21; // clamp to double precision
            js_round_sig_digits(abs_num, keep, sig, &sig_len, &exp_val);
            // Build fixed-point string from significant digits and exponent
            // The number is: sig_digits * 10^(exp_val - sig_len + 1)
            // Integer part has exp_val + 1 digits, fractional part has digits digits
            char* p = buf;
            if (negative) *p++ = '-';
            int int_part_len = exp_val + 1; // number of digits before decimal
            if (int_part_len <= 0) {
                *p++ = '0';
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < -int_part_len && i < digits; i++) *p++ = '0';
                    int remaining = digits - (-int_part_len);
                    for (int i = 0; i < remaining && i < sig_len; i++) *p++ = sig[i];
                    int written = (-int_part_len) + (remaining < sig_len ? remaining : sig_len);
                    for (int i = written; i < digits; i++) *p++ = '0';
                }
            } else {
                for (int i = 0; i < int_part_len; i++) {
                    *p++ = (i < sig_len) ? sig[i] : '0';
                }
                if (digits > 0) {
                    *p++ = '.';
                    for (int i = 0; i < digits; i++) {
                        int si = int_part_len + i;
                        *p++ = (si < sig_len) ? sig[si] : '0';
                    }
                }
            }
            *p = '\0';
        }
    }
    return js_name_item(buf);
}

Item js_numeric_prototype_algorithm(Item num,
        JsNumericPrototypeOp operation, Item* args, int argc) {
    // D7.2.2: a direct intrinsic target supplies immutable operation policy;
    // observable method spelling cannot choose numeric semantics.
    // BigInt prototype methods
    if (get_type_id(num) == LMD_TYPE_DECIMAL) {
        Decimal* dec = (Decimal*)(num.item & 0x00FFFFFFFFFFFFFF);
        if (dec && dec->storage_kind == DECIMAL_BIGINT) {
            if (operation == JS_NUMERIC_TO_STRING) {
                int radix = 10;
                if (argc > 0 && get_type_id(args[0]) != LMD_TYPE_UNDEFINED) {
                    if (js_is_symbol_item(args[0])) {
                        return js_throw_type_error("Cannot convert a Symbol value to a number");
                    }
                    JS_ASSIGN_OR_RETURN(radix_item, js_to_number(args[0]));
                    TypeId rt = get_type_id(radix_item);
                    if (rt == LMD_TYPE_INT) radix = (int)it2i(radix_item);
                    else if (rt == LMD_TYPE_FLOAT) radix = (int)it2d(radix_item);
                    if (radix < 2 || radix > 36) {
                        return js_throw_range_error("toString() radix must be between 2 and 36");
                    }
                }
                char* s = bigint_to_cstring_radix(num, radix);
                if (!s) return ItemNull;
                Item result = js_name_item(s);
                mem_free(s);
                return result;
            }
            if (operation == JS_NUMERIC_VALUE_OF) {
                return num;
            }
            if (operation == JS_NUMERIC_TO_LOCALE_STRING) {
                return js_to_string(num);
            }
            // BigInt doesn't have toFixed, toPrecision, toExponential
            return js_throw_type_error("is not a function");
        }
    }

    if (operation == JS_NUMERIC_TO_FIXED) {
        Item digits = (argc > 0) ? args[0] : (Item){.item = i2it(0)};
        return js_toFixed(num, digits);
    }
    if (operation == JS_NUMERIC_TO_STRING) {
        // per spec: ToInteger(radix) + range check BEFORE NaN/Infinity handling
        if (argc > 0 && get_type_id(args[0]) != LMD_TYPE_UNDEFINED) {
            JS_ASSIGN_OR_RETURN(radix_item, js_to_number(args[0]));
            int radix = 10;
            TypeId rt = get_type_id(radix_item);
            if (rt == LMD_TYPE_INT) radix = (int)it2i(radix_item);
            else if (rt == LMD_TYPE_FLOAT) {
                double rd = it2d(radix_item);
                if (isnan(rd)) radix = 0; // will trigger RangeError
                else radix = (int)rd;
            }
            // v20: RangeError for invalid radix
            if (radix < 2 || radix > 36) {
                return js_throw_range_error("toString() radix must be between 2 and 36");
            }
            if (radix != 10) {
                // v20: Handle float-to-radix conversion (integer + fractional parts)
                TypeId nt = get_type_id(num);
                // Fast path: small non-negative integer with hex radix (0-255)
                // Avoids double conversion and division loop for the common case
                // of n.toString(16) in encoding loops.
                if (radix == 16 && nt == LMD_TYPE_INT) {
                    int64_t iv = it2i(num);
                    if (iv >= 0 && iv <= 0xFFFF) {
                        const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
                        char buf[8];
                        int pos = 8;
                        do {
                            buf[--pos] = digits[iv & 0xF];
                            iv >>= 4;
                        } while (iv > 0);
                        return js_name_item(buf + pos, 8 - pos);
                    }
                }
                if (radix == 16 && nt == LMD_TYPE_FLOAT) {
                    double fd = it2d(num);
                    if (fd >= 0.0 && fd <= 65535.0 && fd == floor(fd)) {
                        int64_t iv = (int64_t)fd;
                        const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
                        char buf[8];
                        int pos = 8;
                        do {
                            buf[--pos] = digits[iv & 0xF];
                            iv >>= 4;
                        } while (iv > 0);
                        return js_name_item(buf + pos, 8 - pos);
                    }
                }
                double dval = 0;
                if (nt == LMD_TYPE_INT) dval = (double)it2i(num);
                else if (nt == LMD_TYPE_FLOAT) dval = it2d(num);
                // Handle NaN/Infinity for non-10 radix
                if (isnan(dval)) return js_name_item("NaN", 3);
                if (isinf(dval)) return dval > 0
                    ? js_name_item("Infinity", 8)
                    : js_name_item("-Infinity", 9);
                bool negative = dval < 0;
                if (negative) dval = -dval;

                // Integer part
                uint64_t int_part = (uint64_t)dval;
                double frac_part = dval - (double)int_part;

                const char digits[] = "0123456789abcdefghijklmnopqrstuvwxyz";
                char buf[256];
                int pos = 128;
                buf[pos] = '\0';

                // Convert integer part
                if (int_part == 0) {
                    buf[--pos] = '0';
                } else {
                    while (int_part > 0) {
                        buf[--pos] = digits[int_part % radix];
                        int_part /= radix;
                    }
                }
                if (negative) buf[--pos] = '-';

                // Convert fractional part
                if (frac_part > 0) {
                    int frac_pos = 128;
                    buf[frac_pos++] = '.';
                    // Emit up to 20 fractional digits (sufficient precision)
                    int max_frac = 20;
                    for (int i = 0; i < max_frac && frac_part > 0; i++) {
                        frac_part *= radix;
                        int digit = (int)frac_part;
                        buf[frac_pos++] = digits[digit];
                        frac_part -= digit;
                        // Stop if remaining fraction is negligible
                        if (frac_part < 1e-15) break;
                    }
                    buf[frac_pos] = '\0';
                    return js_name_item(&buf[pos], frac_pos - pos);
                }
                return js_name_item(&buf[pos], 128 - pos);
            }
        }
        return js_to_string(num);
    }

    if (operation == JS_NUMERIC_VALUE_OF) {
        return num;
    }
    if (operation == JS_NUMERIC_TO_PRECISION) {
        if (argc < 1 || get_type_id(args[0]) == LMD_TYPE_UNDEFINED) return js_to_string(num);
        // per spec ES §21.1.3.5 step 3: ToNumber(precision) must throw TypeError on Symbol
        if (js_key_is_symbol_c(args[0])) {
            return js_throw_type_error("Cannot convert a Symbol value to a number");
        }
        // per spec: step 3 ToInteger(precision) before step 4 NaN/Infinity check
        JS_ASSIGN_OR_RETURN(prec_item, js_to_number(args[0]));
        int precision = 1;
        TypeId pt = get_type_id(prec_item);
        if (pt == LMD_TYPE_INT) precision = (int)it2i(prec_item);
        else if (pt == LMD_TYPE_FLOAT) precision = (int)it2d(prec_item);
        double d = 0;
        TypeId nt = get_type_id(num);
        if (nt == LMD_TYPE_INT) d = (double)it2i(num);
        else if (nt == LMD_TYPE_FLOAT) d = it2d(num);
        // Handle special cases (after ToInteger per spec)
        if (isnan(d)) return js_name_item("NaN", 3);
        if (isinf(d)) return d > 0
            ? js_name_item("Infinity", 8)
            : js_name_item("-Infinity", 9);
        // Range check after NaN/Infinity per spec
        if (precision < 1 || precision > 100) {
            return js_throw_range_error("toPrecision() argument must be between 1 and 100");
        }
        bool negative = d < 0;
        double abs_d = fabs(d);
        if (abs_d == 0.0) {
            // Handle ±0: 0, 0.0, 0.00, etc.
            char buf[128];
            char* p = buf;
            if (negative) *p++ = '-';
            *p++ = '0';
            if (precision > 1) {
                *p++ = '.';
                for (int i = 1; i < precision; i++) *p++ = '0';
            }
            *p = '\0';
            return js_name_item(buf, strlen(buf));
        }
        int exponent = (int)floor(log10(abs_d));
        char buf[256];
        // Use string-based rounding for all precisions
        char sig[128];
        int sig_len, sig_exp;
        js_round_sig_digits(abs_d, precision, sig, &sig_len, &sig_exp);
        exponent = sig_exp; // may be adjusted by carry

        // Format: choose fixed-point, small-decimal, or exponential
        if (exponent >= 0 && exponent < precision) {
            // Fixed-point: e.g. 123, 1.23, 12.3
            char* p = buf;
            if (negative) *p++ = '-';
            int int_digits = exponent + 1;
            for (int i = 0; i < int_digits && i < sig_len; i++) *p++ = sig[i];
            if (int_digits < sig_len) {
                *p++ = '.';
                for (int i = int_digits; i < sig_len; i++) *p++ = sig[i];
            }
            *p = '\0';
        } else if (exponent < 0 && exponent >= -6) {
            // Small number: 0.00123
            char* p = buf;
            if (negative) *p++ = '-';
            *p++ = '0';
            *p++ = '.';
            for (int i = 0; i < -(exponent + 1); i++) *p++ = '0';
            for (int i = 0; i < sig_len; i++) *p++ = sig[i];
            *p = '\0';
        } else {
            // Exponential: 1.23e+5 or 1.23e-7
            char* p = buf;
            if (negative) *p++ = '-';
            *p++ = sig[0];
            if (sig_len > 1) {
                *p++ = '.';
                for (int i = 1; i < sig_len; i++) *p++ = sig[i];
            }
            snprintf(p, sizeof(buf) - (size_t)(p - buf), "e%c%d",
                exponent >= 0 ? '+' : '-', exponent >= 0 ? exponent : -exponent);
        }
        return js_name_item(buf, strlen(buf));
    }
    if (operation == JS_NUMERIC_TO_EXPONENTIAL) {
        // per spec: step 2 ToInteger(fractionDigits) before step 4 NaN check
        bool has_frac = (argc >= 1 && get_type_id(args[0]) != LMD_TYPE_UNDEFINED);
        int frac = 0;
        if (has_frac) {
            // per spec ES §21.1.3.2 step 2: ToNumber(fractionDigits) must throw TypeError on Symbol
            if (js_key_is_symbol_c(args[0])) {
                return js_throw_type_error("Cannot convert a Symbol value to a number");
            }
            JS_ASSIGN_OR_RETURN(frac_item, js_to_number(args[0]));
            TypeId ft = get_type_id(frac_item);
            if (ft == LMD_TYPE_INT) frac = (int)it2i(frac_item);
            else if (ft == LMD_TYPE_FLOAT) frac = (int)it2d(frac_item);
        }
        double d = 0;
        TypeId nt = get_type_id(num);
        if (nt == LMD_TYPE_INT) d = (double)it2i(num);
        else if (nt == LMD_TYPE_FLOAT) d = it2d(num);
        // Handle special cases per spec (after ToInteger)
        if (isnan(d)) return js_name_item("NaN", 3);
        if (isinf(d)) return d > 0
            ? js_name_item("Infinity", 8)
            : js_name_item("-Infinity", 9);
        // Range check after NaN/Infinity per spec
        if (has_frac && (frac < 0 || frac > 100)) {
            return js_throw_range_error("toExponential() argument must be between 0 and 100");
        }
        char buf[256];
        bool negative = d < 0;
        double abs_d = fabs(d);
        if (abs_d == 0.0) {
            // Handle ±0 specially
            if (!has_frac) {
                snprintf(buf, sizeof(buf), "%s0e+0", negative ? "-" : "");
            } else {
                char* p = buf;
                if (negative) *p++ = '-';
                *p++ = '0';
                if (frac > 0) {
                    *p++ = '.';
                    for (int i = 0; i < frac; i++) *p++ = '0';
                }
                snprintf(p, sizeof(buf) - (size_t)(p - buf), "e+0");
            }
        } else {
            // ES spec: find e,n such that n × 10^(e-f) ≈ x, round half up
            if (!has_frac) {
                // No fractionDigits: use shortest unique representation
                // Try increasing precision until round-trip matches
                char* p = buf;
                if (negative) *p++ = '-';
                char tbuf[64];
                int best_frac = 0;
                for (int try_frac = 0; try_frac <= 20; try_frac++) {
                    snprintf(tbuf, sizeof(tbuf), "%.*e", try_frac, abs_d);
                    double roundtrip;
                    sscanf(tbuf, "%lf", &roundtrip);
                    if (roundtrip == abs_d) {
                        best_frac = try_frac;
                        break;
                    }
                    best_frac = try_frac;
                }
                snprintf(p, sizeof(buf) - (size_t)(p - buf), "%.*e", best_frac, abs_d);
            } else {
                // Use string-based rounding for ES-spec round-half-up
                char sig[128];
                int sig_len, sig_exp;
                js_round_sig_digits(abs_d, frac + 1, sig, &sig_len, &sig_exp);
                // Build exponential string
                char* p = buf;
                if (negative) *p++ = '-';
                *p++ = sig[0];
                if (frac > 0) {
                    *p++ = '.';
                    for (int i = 1; i < sig_len && i <= frac; i++) *p++ = sig[i];
                    // Pad with zeros if needed
                    for (int i = sig_len; i <= frac; i++) *p++ = '0';
                }
                snprintf(p, sizeof(buf) - (size_t)(p - buf), "e%c%d",
                    sig_exp >= 0 ? '+' : '-', sig_exp >= 0 ? sig_exp : -sig_exp);
            }
        }
        // Normalize exponent: remove leading zeros (e+07 -> e+7)
        char* e = strchr(buf, 'e');
        if (e) {
            char sign = e[1]; // '+' or '-'
            char* digits_p = e + 2;
            while (*digits_p == '0' && *(digits_p + 1)) digits_p++;
            char norm[16];
            snprintf(norm, sizeof(norm), "e%c%s", sign, digits_p);
            snprintf(e, sizeof(buf) - (size_t)(e - buf), "%s", norm);
        }
        return js_name_item(buf, strlen(buf));
    }

    if (operation == JS_NUMERIC_TO_LOCALE_STRING) {
        return js_to_string(num);
    }
    log_error("numeric-prototype-algorithm: unknown operation %d",
        (int)operation);
    return ItemError;
}

// =============================================================================
// String Methods (v5 additions)
// =============================================================================

static bool js_uri_try_decode_four_byte_cp(String* s, uint32_t* cp_out);
static Item js_uri_make_four_byte_string_from_cp(uint32_t cp);
extern "C" int64_t js_string_last_four_byte_uri_escape_cp(Item str_item);

#define g_uri_last_four_byte_string (js_runtime_state.string_caches->uri_last_four_byte_string)
#define g_uri_last_four_byte_cp (js_runtime_state.string_caches->uri_last_four_byte_cp)
#define g_uri_last_four_byte_epoch (js_runtime_state.string_caches->uri_last_four_byte_epoch)
#define g_last_from_char_code_string (js_runtime_state.string_caches->last_from_char_code_string)
#define g_last_from_char_code_cp (js_runtime_state.string_caches->last_from_char_code_cp)
#define g_last_from_char_code_epoch (js_runtime_state.string_caches->last_from_char_code_epoch)
#define g_ascii_char_pool (js_runtime_state.string_caches->ascii_chars)
#define g_ascii_char_pool_epoch (js_runtime_state.string_caches->ascii_chars_epoch)
#define js_decode_uri_component_error (js_runtime_state.string_caches->decode_uri_component_error)
#define js_decode_uri_component_error_epoch (js_runtime_state.string_caches->decode_uri_component_error_epoch)
#define js_decode_uri_error (js_runtime_state.string_caches->decode_uri_error)
#define js_decode_uri_error_epoch (js_runtime_state.string_caches->decode_uri_error_epoch)

static bool js_global_string_caches_ensure_roots(void) {
    if (!js_active_runtime_state) return false;
    RootVector* roots = js_runtime_state.string_caches;
    return js_root_vector_ensure_registered(roots);
}

static inline Item js_uri_make_four_byte_string(char* decoded) {
    String* result = (String*)heap_alloc(sizeof(String) + 5, LMD_TYPE_STRING);
    result->len = 4;
    result->flags = 0;
    result->is_ascii = false;
    str_copy(result->chars, 5, decoded, 4);
    return (Item){.item = s2it(result)};
}

// §7.2.B: per-epoch intern table for 1-byte ASCII strings.
// `heap_create_name` already interns by content via the name pool, but it does
// a content-keyed lookup on every call. For the only-128-possible-outputs case
// of 1-byte ASCII (returned by `str[i]`, `charAt`, `String.fromCharCode(n<128)`,
// and any single-char `js_make_small_string` allocator) we cache the pointer
// directly. Reset is keyed on the heap epoch so a batch-test heap rebuild
// invalidates the cache automatically — same idiom used by the four-byte URI
// and fromCharCode caches above.
static inline String* js_ascii_char_intern(int code) {
    bool cache_rooted = js_global_string_caches_ensure_roots();
    // shared string kernels also run without an LJS realm; an unrooted cache is not an owner.
    if (!cache_rooted) {
        char byte = (char)code;
        return heap_create_name(&byte, 1);
    }
    uint64_t epoch = js_get_heap_epoch();
    if (epoch != g_ascii_char_pool_epoch) {
        for (int i = 0; i < 128; i++) g_ascii_char_pool[i] = ItemNull;
        g_ascii_char_pool_epoch = epoch;
    }
    String* s = g_ascii_char_pool[code].item ? it2s(g_ascii_char_pool[code]) : NULL;
    if (!s) {
        char c = (char)code;
        s = heap_create_name(&c, 1);
        // D6.3.3: a context cache is an owning GC edge only after its exact
        // slot range is registered; otherwise collection can leave stale Items.
        if (cache_rooted) g_ascii_char_pool[code] = (Item){.item = s2it(s)};
    }
    return s;
}

static inline Item js_make_small_string(char* chars, int len, bool is_ascii) {
    if (len == 0) return ItemEmptyString;
    // §7.2.B fast path: a single ASCII byte has only 128 possible values, all
    // immutable; share the interned String* instead of heap-allocating.
    if (len == 1 && is_ascii) {
        unsigned char b = (unsigned char)chars[0];
        if (b < 128) {
            String* s = js_ascii_char_intern(b);
            if (s) return (Item){.item = s2it(s)};
        }
    }
    String* result = (String*)heap_alloc(sizeof(String) + len + 1, LMD_TYPE_STRING);
    result->len = len;
    result->flags = 0;
    result->is_ascii = is_ascii;
    str_copy(result->chars, len + 1, chars, len);
    return (Item){.item = s2it(result)};
}

// Public entrypoint so callers in other translation units (e.g. the substring
// path in js_runtime.cpp) can share the same interned 1-byte ASCII strings.
extern "C" Item js_intern_ascii_char(int code) {
    if (code < 0 || code > 127) return ItemNull;
    String* s = js_ascii_char_intern(code);
    if (!s) return ItemNull;
    return (Item){.item = s2it(s)};
}

static inline bool js_string_has_percent(String* s) {
    if (!s) return false;
    for (int i = 0; i < (int)s->len; i++) {
        if (s->chars[i] == '%') return true;
    }
    return false;
}

static Item js_from_char_code_to_uint16(Item code_item) {
    TypeId code_type = get_type_id(code_item);
    if (code_type == LMD_TYPE_INT) {
        int64_t value = it2i(code_item);
        int64_t mod = value % 65536;
        if (mod < 0) mod += 65536;
        return (Item){.item = i2it(mod)};
    }
    if (code_type == LMD_TYPE_INT64) {
        int64_t value = it2l(code_item);
        int64_t mod = value % 65536;
        if (mod < 0) mod += 65536;
        return (Item){.item = i2it(mod)};
    }
    JS_ASSIGN_OR_RETURN(num_item, js_to_number(code_item));
    double d = js_get_number(num_item);
    if (isnan(d) || isinf(d) || d == 0) return (Item){.item = i2it(0)};
    double integral = d < 0 ? ceil(d) : floor(d);
    double mod = fmod(integral, 65536.0);
    if (mod < 0) mod += 65536.0;
    return (Item){.item = i2it(((int64_t)mod) & 0xFFFF)};
}

static Item js_string_from_char_code_uint16(int code) {
    char buf[5]; // max 4 bytes for UTF-8 + null
    int len = (int)utf8_encode_wtf8((uint32_t)code, buf);
    buf[len] = '\0';

    Item result = js_make_small_string(buf, len, code < 128);
    if (js_global_string_caches_ensure_roots()) {
        g_last_from_char_code_string = result;
        g_last_from_char_code_cp = code;
        g_last_from_char_code_epoch = js_get_heap_epoch();
    }
    return result;
}

extern "C" Item js_string_fromCharCode(Item code_item) {
    JS_ASSIGN_OR_RETURN(code_value, js_from_char_code_to_uint16(code_item));
    int code = (int)it2i(code_value);
    return js_string_from_char_code_uint16(code);
}

extern "C" int64_t js_string_last_fromCharCode_cp(Item str_item) {
    if (str_item.item == g_last_from_char_code_string.item &&
        g_last_from_char_code_epoch == js_get_heap_epoch()) {
        return (int64_t)g_last_from_char_code_cp;
    }
    return -1;
}



extern "C" Item js_string_from_codes_with_ops(void* source, int64_t count, bool code_points,
        const JsStringCodeOps* ops) {
    if (count < 0 || count > (INT_MAX - (int64_t)sizeof(String) - 1) / 4) return ops->range_error();
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> value(roots, ItemNull);
    StrBuf* buffer = strbuf_new_cap((size_t)count * 4 + 1);
    if (!buffer) return ItemError;
    for (int64_t i = 0; i < count; i++) {
        value.set(ops->read(source, i));
        if (!item_is_error(value.get())) value.set(ops->to_number(value.get()));
        if (item_is_error(value.get())) { strbuf_free(buffer); return value.get(); }
        double number = it2d(value.get());
        if (code_points && (!isfinite(number) || trunc(number) != number || number < 0 || number > 0x10ffff)) {
            strbuf_free(buffer); return ops->range_error();
        }
        uint32_t code = code_points ? (uint32_t)number : (uint16_t)js_to_int32(number);
        char bytes[4];
        size_t length = utf8_encode_wtf8(code, bytes);
        strbuf_append_str_n(buffer, bytes, length);
    }
    // coerce once in source order; canonicalization joins adjacent surrogate arguments afterwards.
    if (!utf8_key_is_canonical(buffer->str, buffer->length)) {
        StrBuf* canonical = strbuf_new_cap(buffer->length + 1);
        if (!canonical) { strbuf_free(buffer); return ItemError; }
        canonical->length = utf8_canonical_key(buffer->str, buffer->length, canonical->str);
        canonical->str[canonical->length] = 0;
        strbuf_free(buffer); buffer = canonical;
    }
    return js_strbuf_take_item(buffer);
}
static Item js_string_from_code_sequence(Item source, bool typed_array, bool code_points = false) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, source);
    int64_t count = typed_array ? js_typed_array_length(source) : source.array->length;
    const JsStringCodeOps ops = {
        [](void* source, int64_t index) {
            Item owner = ((Rooted<Item>*)source)->get();
            return get_type_id(owner) == LMD_TYPE_MAP ? js_typed_array_get(owner, Item{.item = i2it(index)}) :
                owner.array->items[index];
        },
        code_points ? js_to_number : js_from_char_code_to_uint16,
        []() { return js_throw_range_error("Invalid code point or string length"); }
    };
    return js_string_from_codes_with_ops(&owner, count, code_points, &ops);
}

// Multi-argument String.fromCharCode accepts both ordinary arrays and typed arrays.
extern "C" Item js_string_fromCharCode_array(Item arr_item) {
    TypeId type = get_type_id(arr_item);
    if (type == LMD_TYPE_MAP && js_is_typed_array(arr_item)) {
        return js_string_from_code_sequence(arr_item, true);
    }
    if (!js_is_js_array(arr_item)) return js_string_fromCharCode(arr_item);
    return js_string_from_code_sequence(arr_item, false);
}

// String.fromCodePoint(cp) — single code point
extern "C" Item js_string_fromCodePoint(Item code_item) {
    JS_ASSIGN_OR_RETURN(num_item, js_to_number(code_item));
    double code_num = js_get_number(num_item);
    if (!isfinite(code_num) || floor(code_num) != code_num || code_num < 0 || code_num > 0x10FFFF) {
        return js_throw_range_error("Invalid code point");
    }
    int code = (int)code_num;
    char buf[5];
    int len = (int)utf8_encode_wtf8((uint32_t)code, buf);
    buf[len] = '\0';
    return (Item){.item = s2it(heap_strcpy(buf, len))};
}

// String.fromCodePoint(cp1, cp2, ...) — multiple code points via array
extern "C" Item js_string_fromCodePoint_array(Item arr_item) {
    if (!js_is_js_array(arr_item)) return js_string_fromCodePoint(arr_item);
    return js_string_from_code_sequence(arr_item, false, true);
}

#if JS_TEST262_FAST_PATHS
static int js_test262_item_to_int(Item item) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT) return (int)it2i(item);
    if (type == LMD_TYPE_FLOAT) return (int)it2d(item);
    if (type == LMD_TYPE_INT64) return (int)it2l(item);
    return 0;
}

static int64_t js_test262_build_string_count_range(Item range_item) {
    if (get_type_id(range_item) != LMD_TYPE_ARRAY || !range_item.array || range_item.array->length < 2) {
        return 0;
    }
    int start = js_test262_item_to_int(range_item.array->items[0]);
    int end = js_test262_item_to_int(range_item.array->items[1]);
    if (start < 0) start = 0;
    if (end > 0x10FFFF) end = 0x10FFFF;
    if (end < start) return 0;
    return (int64_t)end - start + 1;
}

static int js_test262_build_string_append_cp(char* buf, int pos, int cp) {
    if (cp < 0 || cp > 0x10FFFF) return pos;
    return pos + (int)utf8_encode_wtf8((uint32_t)cp, buf + pos);
}

// buildString(args) — test262 RegExp property-escape harness helper.
extern "C" Item js_test262_build_string(Item args_item) {
    Item lone_key = js_name_item("loneCodePoints", 14);
    Item ranges_key = js_name_item("ranges", 6);
    Item lone = js_get_key_default(args_item, lone_key);
    Item ranges = js_get_key_default(args_item, ranges_key);

    int64_t lone_len = (get_type_id(lone) == LMD_TYPE_ARRAY && lone.array) ? lone.array->length : 0;
    int64_t range_count = (get_type_id(ranges) == LMD_TYPE_ARRAY && ranges.array) ? ranges.array->length : 0;
    int64_t cp_count = lone_len;
    for (int64_t i = 0; i < range_count; i++) {
        cp_count += js_test262_build_string_count_range(ranges.array->items[i]);
    }
    if (cp_count <= 0) return (Item){.item = s2it(heap_strcpy("", 0))};

    char* buf = (char*)mem_alloc((size_t)cp_count * 4 + 1, MEM_CAT_JS_RUNTIME);
    int pos = 0;
    if (get_type_id(lone) == LMD_TYPE_ARRAY && lone.array) {
        for (int i = 0; i < lone.array->length; i++) {
            pos = js_test262_build_string_append_cp(buf, pos, js_test262_item_to_int(lone.array->items[i]));
        }
    }
    if (get_type_id(ranges) == LMD_TYPE_ARRAY && ranges.array) {
        for (int i = 0; i < ranges.array->length; i++) {
            Item range_item = ranges.array->items[i];
            if (get_type_id(range_item) != LMD_TYPE_ARRAY || !range_item.array || range_item.array->length < 2) continue;
            int start = js_test262_item_to_int(range_item.array->items[0]);
            int end = js_test262_item_to_int(range_item.array->items[1]);
            if (start < 0) start = 0;
            if (end > 0x10FFFF) end = 0x10FFFF;
            for (int cp = start; cp <= end; cp++) {
                pos = js_test262_build_string_append_cp(buf, pos, cp);
            }
        }
    }
    buf[pos] = '\0';
    Item result = (Item){.item = s2it(heap_strcpy(buf, pos))};
    mem_free(buf);
    return result;
}
#endif

// String.raw(template, ...substitutions) — tagged template literal
// Called with args[0]=template_object (has .raw property), args[1..]=substitutions
extern "C" Item js_string_raw(Item* args, int argc) {
    static const JsStringRawOps ops = {
        [](Item value) {
            // legacy boxing accepts nullish values; String.raw requires the throwing ToObject operation.
            JS_RETURN_IF_ERROR(js_require_object_coercible(value));
            return js_to_object(value);
        }, js_get_reference, js_to_number, js_to_string
    };
    return js_string_raw_with_ops(args, argc, &ops);
}
extern "C" Item js_string_raw_with_ops(Item* args, int argc, const JsStringRawOps* ops) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> object(roots, argc ? args[0] : Item{.item = ITEM_JS_UNDEFINED});
    Rooted<Item> raw(roots, ItemNull), value(roots, ItemNull);
    object.set(ops->to_object(object.get()));
    if (item_is_error(object.get())) return object.get();
    raw.set(ops->get(object.get(), js_name_item("raw", 3)));
    if (item_is_error(raw.get())) return raw.get();
    raw.set(ops->to_object(raw.get()));
    if (item_is_error(raw.get())) return raw.get();
    value.set(ops->get(raw.get(), js_name_item("length", 6)));
    if (item_is_error(value.get())) return value.get();
    value.set(ops->to_number(value.get()));
    if (item_is_error(value.get())) return value.get();
    double number = it2d(value.get());
    int64_t length = isnan(number) || number <= 0 ? 0 : (int64_t)fmin(floor(number), 9007199254740991.0);
    StrBuf* buffer = strbuf_new();
    if (!buffer) return ItemError;
    // each raw segment is read/coerced before the corresponding substitution.
    for (int64_t i = 0; i < length; i++) {
        value.set(ops->get(raw.get(), Item{.item = i2it(i)}));
        if (!item_is_error(value.get())) value.set(ops->to_string(value.get()));
        if (item_is_error(value.get())) { strbuf_free(buffer); return value.get(); }
        strbuf_append_str_n(buffer, value.get().get_string()->chars, value.get().get_string()->len);
        if (i + 1 < length && i + 1 < argc) {
            value.set(ops->to_string(args[i + 1]));
            if (item_is_error(value.get())) { strbuf_free(buffer); return value.get(); }
            strbuf_append_str_n(buffer, value.get().get_string()->chars, value.get().get_string()->len);
        }
    }
    return js_strbuf_take_item(buffer);
}


// =============================================================================
// Console output helpers
// =============================================================================

static void js_console_write_to_stream(const char* data, int len, FILE* stream) {
    if (stream == stdout && js_host_hooks_redirect_stdout_to_stderr()) stream = stderr;
    fwrite(data, 1, len, stream);
    fflush(stream);
}
JS_FORWARD_VOID( js_console_write_to_stdout, (const char* data, int len), js_console_write_to_stream, (data, len, stdout))
JS_FORWARD_VOID( js_console_write_to_stderr, (const char* data, int len), js_console_write_to_stream, (data, len, stderr))

// =============================================================================
// Console multi-argument log
// =============================================================================

// check if a string contains printf-style format specifiers
static bool has_format_specifiers(String* s) {
    for (int i = 0; i < (int)s->len - 1; i++) {
        if (s->chars[i] == '%') {
            char next = s->chars[i + 1];
            if (next == 's' || next == 'd' || next == 'i' || next == 'f' ||
                next == 'j' || next == 'o' || next == 'O') {
                return true;
            }
        }
    }
    return false;
}

typedef enum JsConsoleLevel {
    JS_CONSOLE_DEBUG,
    JS_CONSOLE_INFO,
    JS_CONSOLE_WARN,
    JS_CONSOLE_ERROR,
} JsConsoleLevel;

static Item js_console_arg_to_string(Item value) {
    if (get_type_id(value) == LMD_TYPE_MAP &&
        js_class_is_error_like(js_class_id(value))) {
        Item name = js_get_key_cstr(value, "name");
        Item message = js_get_key_cstr(value, "message");
        String* name_string = get_type_id(name) == LMD_TYPE_STRING
            ? it2s(name) : nullptr;
        String* message_string = get_type_id(message) == LMD_TYPE_STRING
            ? it2s(message) : nullptr;
        StrBuf* rendered = strbuf_new();
        if (!rendered) return js_to_string(value);
        if (name_string && name_string->len > 0) {
            strbuf_append_str_n(rendered, name_string->chars, name_string->len);
        } else {
            strbuf_append_str(rendered, "Error");
        }
        if (message_string && message_string->len > 0) {
            strbuf_append_str(rendered, ": ");
            strbuf_append_str_n(rendered, message_string->chars,
                                message_string->len);
        }
        return js_strbuf_take_item(rendered);
    }
    return js_to_string(value);
}

static int js_console_format_args(Item* args, int argc, char* buf, int capacity) {
    // if first arg is a string with format specifiers and there are more args,
    // use util.format-style substitution (matches Node.js console.log behavior)
    int pos = 0;
    if (argc >= 2 && get_type_id(args[0]) == LMD_TYPE_STRING &&
        has_format_specifiers(it2s(args[0]))) {
        RootFrame roots(1);
        if (!roots.valid()) return 0;
        Rooted<Item> arr(roots, js_array_new(0));
        for (int i = 0; i < argc; i++) {
            js_array_push(arr.get(), args[i]);
        }
        Item formatted = js_host_hooks_format_console(arr.get());
        if (get_type_id(formatted) == LMD_TYPE_STRING) {
            String* s = it2s(formatted);
            if (s && s->len > 0) {
                int copy = (int)s->len < capacity - 1 ? (int)s->len : capacity - 1;
                memcpy(buf, s->chars, copy);
                pos = copy;
                return pos;
            }
        }
    }
    for (int i = 0; i < argc; i++) {
        if (i > 0 && pos < capacity - 1) buf[pos++] = ' ';
        // Error.prototype.toString can be shadowed or unavailable while an
        // exception sink is itself reporting a plugin failure. Console
        // diagnostics must still retain the error name and message.
        Item str = js_console_arg_to_string(args[i]);
        String* s = it2s(str);
        if (s && s->len > 0) {
            int copy = (int)s->len < capacity - 1 - pos ? (int)s->len : capacity - 1 - pos;
            memcpy(buf + pos, s->chars, copy);
            pos += copy;
        }
    }
    return pos;
}

static void js_console_emit(Item* args, int argc, JsConsoleLevel level,
                            const char* prefix = nullptr) {
    char buf[4096];
    int prefix_len = prefix ? (int)strlen(prefix) : 0;
    if (prefix_len) memcpy(buf, prefix, prefix_len);
    int message_len = prefix_len + js_console_format_args(args, argc,
        buf + prefix_len, (int)sizeof(buf) - prefix_len);

    // Browser documents and command-line scripts share one formatter so their
    // captured output cannot drift from the diagnostic log representation.
    switch (level) {
        case JS_CONSOLE_DEBUG: log_debug("js-console: %.*s", message_len, buf); break;
        case JS_CONSOLE_INFO: log_info("js-console: %.*s", message_len, buf); break;
        case JS_CONSOLE_WARN: log_warn("js-console: %.*s", message_len, buf); break;
        case JS_CONSOLE_ERROR: log_error("js-console: %.*s", message_len, buf); break;
    }

    if (message_len < (int)sizeof(buf) - 1) buf[message_len++] = '\n';
    if (level == JS_CONSOLE_WARN || level == JS_CONSOLE_ERROR) {
        js_console_write_to_stderr(buf, message_len);
    } else {
        js_console_write_to_stdout(buf, message_len);
    }
}
JS_FORWARD_VOID( js_console_log_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_INFO))
JS_FORWARD_VOID( js_console_warn_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_WARN))
JS_FORWARD_VOID( js_console_error_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_ERROR))
JS_FORWARD_VOID( js_console_debug_multi, (Item* args, int argc), js_console_emit, (args, argc, JS_CONSOLE_DEBUG))

// =============================================================================
// Console stub methods (count, clear, group, time, trace, assert, dir, table)
// =============================================================================

// console.count / console.countReset / console.time share one label record.
#define js_console_labels (js_runtime_state.console.labels)
#define js_console_group_depth (js_runtime_state.console.group_depth)

static JsConsoleLabel* js_console_label_find(const char* chars, int length) {
    if (!js_console_labels || !chars || length < 0) return NULL;
    for (int i = 0; i < js_console_labels->length; i++) {
        JsConsoleLabel* label = (JsConsoleLabel*)arraylist_get(js_console_labels, i);
        if (label && label->length == length &&
                memcmp(label->chars, chars, (size_t)length) == 0) return label;
    }
    return NULL;
}

static JsConsoleLabel* js_console_label_get_or_create(const char* chars, int length) {
    JsConsoleLabel* found = js_console_label_find(chars, length);
    if (found) return found;
    if (!chars || length < 0) return NULL;
    JsConsoleLabel* label = (JsConsoleLabel*)mem_calloc(1, sizeof(JsConsoleLabel),
        MEM_CAT_JS_RUNTIME);
    if (!label) return NULL;
    label->chars = mem_dup_n(chars, (size_t)length, MEM_CAT_JS_RUNTIME);
    if (!label->chars) {
        mem_free(label);
        return NULL;
    }
    label->length = length;
    if (!js_console_labels) js_console_labels = arraylist_new(8);
    if (!js_console_labels || !arraylist_append(js_console_labels, label)) {
        mem_free(label->chars);
        mem_free(label);
        return NULL;
    }
    return label;
}

static void js_console_resolve_label(Item label_item, bool coerce, char* label_buf,
        int label_buf_len, const char** label, int* label_len) {
    *label = "default";
    *label_len = 7;
    TypeId type = get_type_id(label_item);
    if (type == LMD_TYPE_STRING) {
        String* s = it2s(label_item);
        if (s && s->len > 0) {
            *label = s->chars;
            *label_len = (int)s->len;
        }
    } else if (coerce && type != LMD_TYPE_UNDEFINED) {
        Item string_item = js_to_string(label_item);
        String* s = it2s(string_item);
        if (s && s->len > 0) {
            int copy = (int)s->len < label_buf_len - 1 ? (int)s->len : label_buf_len - 1;
            str_copy(label_buf, label_buf_len, s->chars, copy);
            *label = label_buf;
            *label_len = copy;
        }
    }
}

extern "C" Item js_console_count_fn(Item label_item) {
    char buf[256];
    char label_buf[128];
    const char* label;
    int label_len;
    js_console_resolve_label(label_item, true, label_buf, (int)sizeof(label_buf), &label, &label_len);
    JsConsoleLabel* state = js_console_label_get_or_create(label, label_len);
    if (!state) return (Item){.item = ITEM_JS_UNDEFINED};
    state->count++;
    int n = snprintf(buf, sizeof(buf), "%.*s: %d\n", label_len, label, state->count);
    js_console_write_to_stdout(buf, n);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_countReset_fn(Item label_item) {
    char label_buf[128];
    const char* label;
    int label_len;
    js_console_resolve_label(label_item, true, label_buf, (int)sizeof(label_buf), &label, &label_len);
    JsConsoleLabel* state = js_console_label_get_or_create(label, label_len);
    if (state) state->count = 0;
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.time / console.timeEnd / console.timeLog
static double js_console_monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (double)ts.tv_sec * 1000.0 + (double)ts.tv_nsec / 1e6;
}

extern "C" Item js_console_time_fn(Item label_item) {
    const char* label;
    int label_len;
    char label_buf[1];
    js_console_resolve_label(label_item, false, label_buf, 1, &label, &label_len);
    JsConsoleLabel* state = js_console_label_get_or_create(label, label_len);
    if (state) {
        state->timer_started_ms = js_console_monotonic_ms();
        state->timer_active = true;
    }
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_timeEnd_fn(Item label_item) {
    const char* label;
    int label_len;
    char label_buf[1];
    js_console_resolve_label(label_item, false, label_buf, 1, &label, &label_len);
    JsConsoleLabel* state = js_console_label_find(label, label_len);
    if (state && state->timer_active) {
        double elapsed = js_console_monotonic_ms() - state->timer_started_ms;
        char buf[256];
        int n = snprintf(buf, sizeof(buf), "%.*s: %.3fms\n", label_len, label, elapsed);
        js_console_write_to_stdout(buf, n);
    }
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_timeLog_fn(Item label_item) {
    return js_console_timeEnd_fn(label_item); // same output, but doesn't clear timer
}

// console.clear — sends escape sequence when TTY, through process.stdout.write
extern "C" Item js_console_clear_fn(void) {
    // check process.stdout.isTTY
    Item process = js_get_process_object_value();
    if (process.item != ITEM_NULL) {
        Item stdout_obj = js_get_key_cstr(process, "stdout");
        if (stdout_obj.item != ITEM_NULL && get_type_id(stdout_obj) != LMD_TYPE_UNDEFINED) {
            Item isTTY = js_get_key_cstr(stdout_obj, "isTTY");
            if (js_is_truthy(isTTY)) {
                // ESC[1;1H ESC[0J — move cursor to 1,1 and clear screen down
                Item write_fn = js_get_key_cstr(stdout_obj, "write");
                if (js_is_callable(write_fn)) {
                    Item seq = js_name_item("\x1b[1;1H\x1b[0J", 10);
                    js_call_function(write_fn, stdout_obj, &seq, 1);
                }
            }
        }
    }
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.group / console.groupEnd — stubs
extern "C" Item js_console_group_fn(Item label_item) {
    if (get_type_id(label_item) == LMD_TYPE_STRING) {
        String* s = it2s(label_item);
        if (s && s->len > 0) {
            char buf[4096];
            int n = snprintf(buf, sizeof(buf), "%.*s\n", (int)s->len, s->chars);
            js_console_write_to_stdout(buf, n);
        }
    }
    js_console_group_depth++;
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_groupEnd_fn(void) {
    if (js_console_group_depth > 0) js_console_group_depth--;
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.trace — print stack trace stub
extern "C" Item js_console_trace_fn(Item label_item) {
    char buf[256];
    int n = 0;
    n += snprintf(buf + n, sizeof(buf) - n, "Trace");
    if (get_type_id(label_item) == LMD_TYPE_STRING) {
        String* s = it2s(label_item);
        if (s && s->len > 0) n += snprintf(buf + n, sizeof(buf) - n, ": %.*s", (int)s->len, s->chars);
    }
    n += snprintf(buf + n, sizeof(buf) - n, "\n");
    js_console_write_to_stdout(buf, n);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.dir — uses util.inspect-like output
extern "C" Item js_console_dir_fn(Item obj) {
    js_console_log(obj);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

// console.table — simplified stub, just logs the value
extern "C" Item js_console_table_fn(Item data) {
    js_console_log(data);
    return (Item){.item = ITEM_JS_UNDEFINED};
}

extern "C" Item js_console_assert_span(Item* args, int argc) {
    if (argc && js_is_truthy(args[0])) return make_js_undefined();
    // Keep the message arguments in the shared formatter and only add the
    // Console Standard's separator when the first diagnostic value is a string.
    if (argc < 2) {
        js_console_emit(nullptr, 0, JS_CONSOLE_ERROR, "Assertion failed");
    } else {
        const char* prefix = get_type_id(args[1]) == LMD_TYPE_STRING
            ? "Assertion failed: " : "Assertion failed ";
        js_console_emit(args + 1, argc - 1, JS_CONSOLE_ERROR, prefix);
    }
    return make_js_undefined();
}

// =============================================================================
// instanceof operator — walks prototype chain
// =============================================================================


static Item js_instanceof_impl(Item left, Item right, bool skip_symbol);
JS_FORWARD_STATIC_EXPRESSION(bool, js_instanceof_is_object_like_type, (TypeId type), (type == LMD_TYPE_MAP || type == LMD_TYPE_ARRAY || type == LMD_TYPE_FUNC || type == LMD_TYPE_ELEMENT || is_virtual_container_type_id(type)))
JS_FORWARD_STATIC_RETURN(bool, js_instanceof_can_walk_prototype, (Item item), js_is_js_array, (item) || js_instanceof_is_object_like_type(get_type_id(item)))

static Item js_prototype_chain_contains(Item left, Item target_proto) {
    TypeId target_type = get_type_id(target_proto);
    if (!js_instanceof_is_object_like_type(target_type)) {
        return (Item){.item = b2it(false)};
    }
    JS_ASSIGN_OR_RETURN(obj, js_get_prototype_of(left));
    int depth = 0;
    while (obj.item != 0 && obj.item != ItemNull.item && depth < 32) {
        if (obj.item == target_proto.item) return (Item){.item = b2it(true)};
        JS_ASSIGN_OR_RETURN_INTO(obj, js_get_prototype_of(obj));
        depth++;
    }
    return (Item){.item = b2it(false)};
}

static Item js_map_constructor_prototype_for_instanceof(Item right, bool* out_is_constructor) {
    if (out_is_constructor) *out_is_constructor = false;
    if (get_type_id(right) != LMD_TYPE_MAP) return ItemNull;

    JS_ASSIGN_OR_RETURN(public_proto, js_get_name_key(right, "prototype", 9));
    TypeId pt = get_type_id(public_proto);
    if (js_instanceof_is_object_like_type(pt)) {
        if (pt == LMD_TYPE_MAP) {
            JS_ASSIGN_OR_RETURN(public_ctor, js_get_name_key(public_proto, "constructor", 11));
            if (public_ctor.item == right.item) {
                if (out_is_constructor) *out_is_constructor = true;
                return public_proto;
            }
        }
    }
    return ItemNull;
}


// cross-realm VM errors are classified by the constructor's immutable
// intrinsic policy; observable `.name` is freely redefinable (D7.2.2).
JS_FORWARD_STATIC_EXPRESSION(bool, js_instanceof_is_host_error_constructor,
    (JsFunction* fn), fn && js_class_is_error_like((JsClass)js_fn_intrinsic_class(fn)))

#define js_instanceof_is_vm_context_error js_is_vm_context_error
JS_FORWARD_ITEM(js_instanceof, (Item left, Item right), js_instanceof_impl, (left, right, false))

// OrdinaryHasInstance — same as instanceof but skips Symbol.hasInstance check
JS_FORWARD_ITEM(js_ordinary_has_instance, (Item left, Item right), js_instanceof_impl, (left, right, true))

static Item js_instanceof_impl(Item left, Item right, bool skip_symbol) {
    // right should be a constructor (a class). We check if left's prototype chain
    // contains right's prototype, with enum-backed built-in fallback for native
    // constructor functions.

    // ES spec: if right is not an object, throw TypeError
    TypeId rt = get_type_id(right);
    if (rt != LMD_TYPE_MAP && rt != LMD_TYPE_FUNC) {
        return js_throw_type_error("Right-hand side of 'instanceof' is not an object");
    }



    // v16: Check for Symbol.hasInstance on the right-hand constructor FIRST (before type check)
    // Per ES spec §7.3.21: if right[@@hasInstance] exists, call it
    if (!skip_symbol) {
        if (rt == LMD_TYPE_MAP || rt == LMD_TYPE_FUNC) {
            // @@hasInstance is a generated Symbol identity, not a byte key.
            Item sym_key = js_well_known_symbol_key(3);
            Item has_instance_fn = js_get_key_default(right, sym_key);
            // ES §12.10.4 step 3: ReturnIfAbrupt — propagate getter errors
            if (item_is_error(has_instance_fn)) return has_instance_fn;
            if (has_instance_fn.item != ItemNull.item &&
                get_type_id(has_instance_fn) != LMD_TYPE_UNDEFINED) {
                if (!js_is_callable(has_instance_fn)) {
                    return js_throw_type_error("@@hasInstance is not callable");
                }
                Item args[1] = { left };
                JS_ASSIGN_OR_RETURN(result, js_call_function(has_instance_fn, right, args, 1));
                return (Item){.item = b2it(js_is_truthy(result))};
            }
        }
    }

    if (js_is_proxy(right)) {
        if (!js_proxy_has_callable_target(right)) {
            return js_throw_type_error("Right-hand side of 'instanceof' is not callable");
        }
        JS_ASSIGN_OR_RETURN(proxy_proto, js_get_name_key(right, "prototype", 9));
        if (!js_instanceof_is_object_like_type(get_type_id(proxy_proto))) {
            // OrdinaryHasInstance observes the Proxy's property trap, but the
            // carrier MAP is not a legacy class object (D7.2.2).
            return js_throw_type_error("Function has non-object prototype in instanceof check");
        }
        return js_prototype_chain_contains(left, proxy_proto);
    }

    Item right_map_proto = ItemNull;
    bool right_map_is_constructor = false;
    if (rt == LMD_TYPE_MAP) {
        JS_ASSIGN_OR_RETURN_INTO(right_map_proto, js_map_constructor_prototype_for_instanceof(right, &right_map_is_constructor));
        if (!right_map_is_constructor) {
            return js_throw_type_error("Right-hand side of 'instanceof' is not callable");
        }
    }

    if (!js_instanceof_can_walk_prototype(left)) return (Item){.item = b2it(false)};

    if (rt == LMD_TYPE_MAP) {
        JS_ASSIGN_OR_RETURN(public_proto, js_get_name_key(right, "prototype", 9));
        if (js_instanceof_is_object_like_type(get_type_id(public_proto))) {
            JS_ASSIGN_OR_RETURN(contains, js_prototype_chain_contains(left, public_proto));
            if (js_is_truthy(contains)) return contains;
        }
    }

    // If right is a function, use ES spec OrdinaryHasInstance:
    // Walk left's __proto__ chain comparing against right.prototype
    TypeId right_type = get_type_id(right);
    if (right_type == LMD_TYPE_FUNC) {
        // v20: Get Func.prototype via property access (handles both Function and JsFunction)
        Item proto_key = js_name_item("prototype", 9);
        JsFunction* right_fn = (JsFunction*)right.function;
        if (right_fn->flags & JS_FUNC_FLAG_HAS_BOUND_THIS) {
            // Bound functions deliberately have no own `prototype`; ordinary
            // instance testing delegates to the stored target's instanceof
            // algorithm instead of interpreting the absent payload as data.
            RootFrame roots(1);
            Rooted<Item> target_root(roots, js_fn_bound(right_fn)->target);
            if (target_root.get().item == ItemNull.item ||
                    target_root.get().item == right.item) {
                return js_throw_type_error("Bound target is not callable");
            }
            return js_instanceof_impl(left, target_root.get(), false);
        }
        JS_ASSIGN_OR_RETURN(func_proto, js_get_key_default(right, proto_key));
        // ES spec 7.3.19 step 6: If Type(P) is not Object, throw TypeError
        TypeId fp_type = get_type_id(func_proto);
        if (!js_instanceof_is_object_like_type(fp_type)) {
            return js_throw_type_error("Function has non-object prototype in instanceof check");
        }
        if (js_instanceof_is_vm_context_error(left) &&
                js_instanceof_is_host_error_constructor(right_fn)) {
            // VM-created Errors are same-named but cross-realm; the shared host
            // prototype is an implementation detail, not an instanceof match.
            return (Item){.item = b2it(false)};
        }
        JS_ASSIGN_OR_RETURN(contains_func_proto, func_proto.item != ItemNull.item
            ? js_prototype_chain_contains(left, func_proto)
            : (Item){.item = b2it(false)});
        if (js_is_truthy(contains_func_proto)) {
            return contains_func_proto;
        }
        // Constructor display names are mutable metadata; prototype identity is
        // the only ordinary-instance fallback permitted by D7.2.2.
        return (Item){.item = b2it(false)};
    }

    if (right_type != LMD_TYPE_MAP) return (Item){.item = b2it(false)};

    TypeId rp_type = get_type_id(right_map_proto);
    if (!js_instanceof_is_object_like_type(rp_type)) {
        return js_throw_type_error("Function has non-object prototype in instanceof check");
    }
    JS_ASSIGN_OR_RETURN(contains_map_proto, js_prototype_chain_contains(left, right_map_proto));
    return contains_map_proto;
}


#if JS_TEST262_FAST_PATHS
static bool js_test262_item_to_uint32(Item item, uint32_t* out) {
    uint32_t value = 0;
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT) {
        value = (uint32_t)it2i(item);
    } else if (type == LMD_TYPE_INT64) {
        value = (uint32_t)it2l(item);
    } else {
        Item num_item = js_to_number(item);
        if (item_is_error(num_item)) return false;
        double d = js_get_number(num_item);
        if (!isnan(d) && !isinf(d) && d != 0.0) {
            double integral = d < 0 ? ceil(d) : floor(d);
            double mod = fmod(integral, 4294967296.0);
            if (mod < 0) mod += 4294967296.0;
            value = (uint32_t)mod;
        }
    }
    *out = value;
    return true;
}

extern "C" Item js_test262_decimal_to_percent_hex_string(Item n_item) {
    uint32_t n = 0;
    if (!js_test262_item_to_uint32(n_item, &n)) return ItemNull;
    uint32_t byte = n & 0xFF;
    // These strings survive hot-batch resets; store them in the context root
    // range so a later collection cannot turn the 256-entry table into stale Items.
    bool cache_rooted = js_global_string_caches_ensure_roots();
    Item* cached = js_runtime_state.string_caches->test262_percent_hex;
    if (cache_rooted && cached[byte].item) return cached[byte];
    char buf[3];
    buf[0] = '%';
    buf[1] = hex_encode_nibble_upper((byte >> 4) & 0xF);
    buf[2] = hex_encode_nibble_upper(byte & 0xF);
    Item result = js_make_small_string(buf, 3, true);
    if (cache_rooted) cached[byte] = result;
    return result;
}




// =============================================================================
// Native assert.sameValue / assert.notSameValue for test262 batch mode
// =============================================================================
// These bypass the JS-level assert.sameValue/notSameValue, avoiding:
//   - full JS function dispatch overhead (property lookup, args array, etc.)
//   - string concatenation for error messages on the hot (passing) path
// The transpiler intercepts assert.sameValue(a,b,msg) calls and emits direct
// calls to these C++ functions instead.

// helper: build error message string for assert.sameValue/notSameValue
static Item assert_build_error_msg(Item actual, Item expected, Item message, bool same) {

    Item actual_str = js_to_string_val(actual);
    Item expected_str = js_to_string_val(expected);
    String* a_s = it2s(actual_str);
    String* e_s = it2s(expected_str);
    const char* a_chars = a_s ? a_s->chars : "undefined";
    int a_len = a_s ? (int)a_s->len : 9;
    const char* e_chars = e_s ? e_s->chars : "undefined";
    int e_len = e_s ? (int)e_s->len : 9;

    // format: "[<message> ]Expected SameValue(«<actual>», «<expected>») to be true/false"
    const char* tail = same ? "\xC2\xBB) to be true" : "\xC2\xBB) to be false";
    const char* mid = "\xC2\xBB, \xC2\xAB";
    const char* head = "Expected SameValue(\xC2\xAB";

    // get optional message prefix
    const char* msg_chars = NULL;
    int msg_len = 0;
    if (get_type_id(message) == LMD_TYPE_STRING) {
        String* m_s = it2s(message);
        if (m_s && m_s->len > 0) { msg_chars = m_s->chars; msg_len = (int)m_s->len; }
    }

    int total = msg_len + (msg_len > 0 ? 1 : 0) + (int)strlen(head) + a_len +
                (int)strlen(mid) + e_len + (int)strlen(tail) + 1;
    char* buf = (char*)mem_alloc(total, MEM_CAT_JS_RUNTIME);
    int pos = 0;
    if (msg_chars) {
        memcpy(buf + pos, msg_chars, msg_len); pos += msg_len;
        buf[pos++] = ' ';
    }
    int hlen = (int)strlen(head);
    memcpy(buf + pos, head, hlen); pos += hlen;
    memcpy(buf + pos, a_chars, a_len); pos += a_len;
    int mlen = (int)strlen(mid);
    memcpy(buf + pos, mid, mlen); pos += mlen;
    memcpy(buf + pos, e_chars, e_len); pos += e_len;
    int tlen = (int)strlen(tail);
    memcpy(buf + pos, tail, tlen); pos += tlen;
    buf[pos] = '\0';

    Item result = js_name_item(buf, pos);
    mem_free(buf);
    return result;
}

extern "C" Item js_assert_same_value(Item actual, Item expected, Item message) {
    if (actual.item == expected.item) return js_status_ok();

    // SameValue semantics: NaN === NaN, +0 !== -0
    Item result = js_object_is(actual, expected);
    if (it2b(result)) return js_status_ok();  // fast path: values are the same



    Item msg = assert_build_error_msg(actual, expected, message, true);
    Item err_name = js_name_item("Test262Error");
    return js_throw_value(js_new_error_with_name(err_name, msg));
}

extern "C" Item js_assert_not_same_value(Item actual, Item unexpected, Item message) {
    Item result = js_object_is(actual, unexpected);
    if (!it2b(result)) return js_status_ok();  // fast path: values are different


    Item msg = assert_build_error_msg(actual, unexpected, message, false);
    Item err_name = js_name_item("Test262Error");
    return js_throw_value(js_new_error_with_name(err_name, msg));
}

// =============================================================================
// Native compareArray / assert.compareArray for test262 batch mode
// =============================================================================

// check if item is an array or typed array (array-like for comparison)
static bool is_array_like(Item v) {
    int depth = 0;
    while (js_is_proxy(v) && depth < 32) {
        JsProxyData* pd = js_get_proxy_data(v);
        if (!pd || pd->revoked) return false;
        v = (Item){.item = pd->target};
        depth++;
    }
    TypeId t = get_type_id(v);
    if (js_is_js_array(v)) return true;
    if (t == LMD_TYPE_MAP && js_object_has_class(v, JS_CLASS_TYPED_ARRAY)) return true;
    if (t == LMD_TYPE_MAP && (js_object_has_class(v, JS_CLASS_ARRAY_BUFFER) ||
                              js_object_has_class(v, JS_CLASS_SHARED_ARRAY_BUFFER))) return true;
    return false;
}

// get length of array or typed array (for compareArray)
static int64_t array_like_length(Item v) {
    TypeId t = get_type_id(v);
    if (js_is_proxy(v)) {
        Item len_key = js_name_item("length", 6);
        Item len_val = js_get_reference(v, len_key);
        if (get_type_id(len_val) == LMD_TYPE_INT) return (int64_t)it2i(len_val);
        Item len_num = js_to_number(len_val);
        if (get_type_id(len_num) == LMD_TYPE_INT) return (int64_t)it2i(len_num);
        return 0;
    }
    if (js_is_js_array(v)) return js_array_length(v);
    // for typed arrays, use property access for "length"
    if (t == LMD_TYPE_MAP) {
        Item len_key = js_name_item("length");
        Item len_val = js_get_reference(v, len_key);
        TypeId len_type = get_type_id(len_val);
        if (len_type == LMD_TYPE_INT) return (int64_t)it2i(len_val);
        if (len_type == LMD_TYPE_INT64) return it2l(len_val);
        if (len_type == LMD_TYPE_FLOAT) {
            // Callable accessors may return a destination-homed numeric scalar;
            // treating only inline ints as lengths made the Test262 native
            // compareArray fast path disagree with the JS harness (D6.2.1).
            double number = js_get_number(len_val);
            if (number > (double)INT64_MAX) return INT64_MAX;
            if (number < (double)INT64_MIN) return INT64_MIN;
            return (int64_t)number;
        }
    }
    return 0;
}

// compareArray(a, b): element-wise SameValue comparison, returns bool Item.
// Replicates the test262 harness `compareArray`, which reads a.length / b.length
// directly and iterates by index — so operands that are not arrays still compare
// by their `length`. Two plain objects (both length === undefined) therefore
// compare vacuously equal (0 iterations), matching the harness. The native batch
// fast-path must not reject non-array operands outright, or it diverges from the
// JS harness for tests like RegExp/named-groups/unicode-match (compares .groups).
extern "C" Item js_compare_array(Item a, Item b) {

    bool a_arr = is_array_like(a), b_arr = is_array_like(b);
    if (a_arr && b_arr) {
        int64_t len_a = array_like_length(a);
        int64_t len_b = array_like_length(b);
        if (len_a != len_b) return (Item){.item = b2it(false)};
        for (int64_t i = 0; i < len_a; i++) {
            Item ai = js_elements_get_int(a, i);
            Item bi = js_elements_get_int(b, i);
            if (!it2b(js_object_is(ai, bi))) return (Item){.item = b2it(false)};
        }
        return (Item){.item = b2it(true)};
    }

    // Non-array operand(s): follow the harness algorithm verbatim.
    Item len_key = js_name_item("length", 6);
    Item la = js_get_reference(a, len_key);
    Item lb = js_get_reference(b, len_key);
    // harness: if (b.length !== a.length) return false;
    if (!it2b(js_strict_equal(lb, la))) return (Item){.item = b2it(false)};
    // for (i = 0; i < a.length; i++) — non-numeric a.length yields no iterations.
    TypeId lat = get_type_id(la);
    int64_t len;
    if (lat == LMD_TYPE_INT) len = it2i(la);
    else if (lat == LMD_TYPE_INT64) len = it2l(la);
    else if (lat == LMD_TYPE_FLOAT) len = (int64_t)it2d(la);
    else return (Item){.item = b2it(true)};
    for (int64_t i = 0; i < len; i++) {
        Item key = (Item){.item = i2it(i)};
        Item ai = a_arr ? js_elements_get_int(a, i) : js_get_reference(a, key);
        Item bi = b_arr ? js_elements_get_int(b, i) : js_get_reference(b, key);
        if (!it2b(js_object_is(ai, bi))) return (Item){.item = b2it(false)};
    }
    return (Item){.item = b2it(true)};
}

// helper: format array as "[elem1, elem2, ...]" for error messages
static Item assert_format_array(Item arr) {

    if (!is_array_like(arr)) {
        return js_name_item("(not an array)");
    }
    int64_t len = array_like_length(arr);
    // pre-pass: compute total length
    int total = 2; // "[]"
    char* strs[256];
    int slens[256];
    int maxn = len > 256 ? 256 : (int)len;
    for (int i = 0; i < maxn; i++) {
        Item elem = js_elements_get_int(arr, i);
        Item s = js_to_string_val(elem);
        String* ss = it2s(s);
        strs[i] = ss ? ss->chars : (char*)"undefined";
        slens[i] = ss ? (int)ss->len : 9;
        total += slens[i] + (i > 0 ? 2 : 0); // ", " separator
    }
    char* buf = (char*)mem_alloc(total + 1, MEM_CAT_JS_RUNTIME);
    int pos = 0;
    buf[pos++] = '[';
    for (int i = 0; i < maxn; i++) {
        if (i > 0) { buf[pos++] = ','; buf[pos++] = ' '; }
        memcpy(buf + pos, strs[i], slens[i]); pos += slens[i];
    }
    buf[pos++] = ']';
    buf[pos] = '\0';
    Item result = js_name_item(buf, pos);
    mem_free(buf);
    return result;
}

static Item js_test262_error_with_message(const char* prefix, Item message) {
    String* ms = (get_type_id(message) == LMD_TYPE_STRING) ? it2s(message) : NULL;
    int prefix_len = (int)strlen(prefix);
    int total = prefix_len + (ms ? (int)ms->len : 0);
    char* buf = mem_join2(prefix, (size_t)prefix_len, ms ? ms->chars : "",
                          ms ? ms->len : 0, MEM_CAT_JS_RUNTIME);
    Item err_name = js_name_item("Test262Error");
    Item err_msg = js_name_item(buf, total);
    mem_free(buf);
    return js_new_error_with_name(err_name, err_msg);
}

static Item js_test262_error_with_values(Item left, const char* between,
        Item right, const char* suffix, Item message) {
    String* ls = it2s(left);
    String* rs = it2s(right);
    String* ms = (get_type_id(message) == LMD_TYPE_STRING) ? it2s(message) : NULL;
    int total = (int)strlen(between) + (int)strlen(suffix) +
        (ls ? (int)ls->len : 0) + (rs ? (int)rs->len : 0) +
        (ms ? (int)ms->len : 0);
    const char* parts[] = {ls ? ls->chars : "", between, rs ? rs->chars : "", suffix,
                           ms ? ms->chars : ""};
    const size_t lengths[] = {ls ? ls->len : 0, strlen(between), rs ? rs->len : 0,
                              strlen(suffix), ms ? ms->len : 0};
    char* buf = mem_join_parts(parts, lengths, 5, MEM_CAT_JS_RUNTIME);
    Item err_name = js_name_item("Test262Error");
    Item err_msg = js_name_item(buf, total);
    mem_free(buf);
    return js_new_error_with_name(err_name, err_msg);
}

// assert.compareArray(actual, expected, message): throws on mismatch
extern "C" Item js_assert_compare_array(Item actual, Item expected, Item message) {

    // null checks
    TypeId at = get_type_id(actual);
    if (at == LMD_TYPE_NULL || at == LMD_TYPE_UNDEFINED) {
        return js_throw_value(js_test262_error_with_message(
            "Actual argument shouldn't be nullish. ", message));
    }

    TypeId et = get_type_id(expected);
    if (et == LMD_TYPE_NULL || et == LMD_TYPE_UNDEFINED) {
        return js_throw_value(js_test262_error_with_message(
            "Expected argument shouldn't be nullish. ", message));
    }

    Item result = js_compare_array(actual, expected);
    if (it2b(result)) return js_status_ok(); // pass

    // build error message: "Actual [...] and expected [...] should have the same contents. <message>"
    Item a_fmt = assert_format_array(actual);
    Item e_fmt = assert_format_array(expected);
    return js_throw_value(js_test262_error_with_values(a_fmt, " and expected ", e_fmt,
        " should have the same contents. ", message));
}

// =============================================================================
// Native verifyProperty for test262 (debug builds only)
// =============================================================================
// descriptor metadata alone cannot verify a Proxy's actual write/delete/ownKeys
// behavior; run the canonical helper's observable probes through JS kernels.

static Item js_test262_probe_exception(Item result) {
    if (!item_is_error(result)) return js_status_ok();
    JS_ROOTS(roots, error_root, js_error_lane_payload(result),
        constructor_root, ItemNull);
    constructor_root.set(js_get_key_cstr(js_get_global_this(), "TypeError"));
    if (item_is_error(constructor_root.get())) return constructor_root.get();
    JS_ASSIGN_OR_RETURN(matches, js_instanceof(error_root.get(), constructor_root.get()));
    if (js_is_truthy(matches)) return js_status_ok();
    return js_throw_value(js_test262_error_with_message(
        "Expected TypeError from property probe", ItemNull));
}

static Item js_test262_property_probe(Item obj, Item name, int probe) {
    JS_ROOTS(roots, object_root, obj, name_root, name,
        old_root, ItemNull, value_root, ItemNull, keys_root, ItemNull);
    if (probe == 0) { // enumeration must observe the same live for-in keys
        bool found = get_type_id(name_root.get()) != LMD_TYPE_STRING;
        if (!found) {
            keys_root.set(js_for_in_keys(object_root.get()));
            if (item_is_error(keys_root.get())) return keys_root.get();
            for (int64_t i = 0; i < js_array_length(keys_root.get()); i++) {
                value_root.set(js_elements_get_int(keys_root.get(), i));
                if (js_for_in_key_is_live(object_root.get(), value_root.get()) &&
                        it2b(js_strict_equal(value_root.get(), name_root.get()))) {
                    found = true;
                    break;
                }
            }
        }
        if (!found) return (Item){.item = ITEM_FALSE};
        JS_ASSIGN_OR_RETURN(own, js_has_own_property(object_root.get(), name_root.get()));
        if (!js_is_truthy(own)) return (Item){.item = ITEM_FALSE};
        value_root.set(js_object_get_own_property_descriptor(object_root.get(), name_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        if (get_type_id(value_root.get()) == LMD_TYPE_UNDEFINED) return (Item){.item = ITEM_FALSE};
        return js_get_key_cstr(value_root.get(), "enumerable");
    }
    if (probe == 2) {
        JS_ASSIGN_OR_RETURN(checked, js_test262_probe_exception(
            js_delete_property(object_root.get(), name_root.get())));
        JS_ASSIGN_OR_RETURN(own, js_has_own_property(object_root.get(), name_root.get()));
        return (Item){.item = b2it(!js_is_truthy(own))};
    }
    JS_ASSIGN_OR_RETURN(is_array, js_array_is_array(object_root.get()));
    value_root.set(js_is_truthy(is_array) && js_string_equals(name_root.get(), "length")
        ? push_d(4294967295.0) : js_name_item("unlikelyValue"));
    JS_ASSIGN_OR_RETURN(had_value, js_has_own_property(object_root.get(), name_root.get()));
    bool had_own_value = js_is_truthy(had_value);
    old_root.set(js_get_key_default(object_root.get(), name_root.get()));
    if (item_is_error(old_root.get())) return old_root.get();
    if (it2b(js_strict_equal(value_root.get(), old_root.get()))) {
        value_root.set(js_add(value_root.get(), js_name_item("2")));
        if (item_is_error(value_root.get())) return value_root.get();
    }
    JS_ASSIGN_OR_RETURN(checked, js_test262_probe_exception(js_set_key_policy(
        object_root.get(), name_root.get(), value_root.get(), 0)));
    keys_root.set(js_get_key_default(object_root.get(), name_root.get()));
    if (item_is_error(keys_root.get())) return keys_root.get();
    bool wrote = it2b(js_object_is(keys_root.get(), value_root.get()));
    if (wrote) {
        // restoration is conditional: an ignored write must not call a setter twice.
        JS_ASSIGN_OR_RETURN(restored, had_own_value
            ? js_set_key_policy(object_root.get(), name_root.get(), old_root.get(), 0)
            : js_delete_property(object_root.get(), name_root.get()));
    }
    return (Item){.item = b2it(wrote)};
}

static Item js_test262_string(Item value) {
    JS_ROOTS(roots, value_root, value, constructor_root, ItemNull);
    constructor_root.set(js_get_key_cstr(js_get_global_this(), "String"));
    if (item_is_error(constructor_root.get())) return constructor_root.get();
    Item argument = value_root.get();
    return js_call_function(constructor_root.get(), make_js_undefined(), &argument, 1);
}

extern "C" Item js_verify_property(Item obj, Item name, Item desc, Item options) {

    JS_ROOTS(inputs, object_root, obj, name_root, name, desc_root, desc, options_root, options);
    JS_ROOTS(roots, original_root, ItemNull, expected_root, ItemNull,
        actual_root, ItemNull, names_root, ItemNull, key_root, ItemNull, label_root, ItemNull);

    Item err_name = js_name_item("Test262Error");

    // verifyProperty requires at least 3 arguments: obj, name, desc
    // (always true when called from transpiler)

    // labels and descriptor diagnostics are evaluated eagerly by the JS
    // oracle; their getters/coercions may mutate the property under test.
    if (js_is_truthy(options)) {
        label_root.set(js_get_key_cstr(options, "label"));
        if (item_is_error(label_root.get())) return label_root.get();
    }
    if (!js_is_truthy(label_root.get())) {
        label_root.set(js_test262_string(name));
        if (item_is_error(label_root.get())) return label_root.get();
    }

    original_root.set(js_object_get_own_property_descriptor(obj, name));
    if (item_is_error(original_root.get())) return original_root.get();
    Item originalDesc = original_root.get();

    // desc === undefined → verify property doesn't exist
    if (get_type_id(desc) == LMD_TYPE_UNDEFINED) {
        if (get_type_id(originalDesc) != LMD_TYPE_UNDEFINED) {
            Item name_str = js_to_string_val(name);
            String* ns = it2s(name_str);
            char buf[256];
            int len = snprintf(buf, sizeof(buf), "obj['%.*s'] descriptor should be undefined",
                              ns ? (int)ns->len : 0, ns ? ns->chars : "");
            return js_throw_value(js_new_error_with_name(err_name, js_name_item(buf, len)));
        }
        return (Item){.item = ITEM_TRUE};
    }

    // assert(hasOwnProperty(obj, name))
    JS_ASSIGN_OR_RETURN(has_own, js_has_own_property(obj, name));
    if (!it2b(has_own)) {
        Item name_str = js_to_string_val(name);
        String* ns = it2s(name_str);
        char buf[256];
        int len = snprintf(buf, sizeof(buf), "obj should have an own property %.*s",
                          ns ? (int)ns->len : 0, ns ? ns->chars : "");
        return js_throw_value(js_new_error_with_name(err_name, js_name_item(buf, len)));
    }

    if (get_type_id(desc) != LMD_TYPE_NULL) {
        JS_ASSIGN_OR_RETURN(desc_string, js_test262_string(desc));
    }

    // desc must be an object
    if (!js_is_object_value(desc) || js_is_callable(desc)) {
        return js_throw_value(js_new_error_with_name(err_name,
            js_name_item("The desc argument should be an object or undefined")));
    }

    names_root.set(js_object_get_own_property_names(desc));
    if (item_is_error(names_root.get())) return names_root.get();
    for (int64_t i = 0; i < js_array_length(names_root.get()); i++) {
        key_root.set(js_elements_get_int(names_root.get(), i));
        if (!js_string_equals(key_root.get(), "value") &&
                !js_string_equals(key_root.get(), "writable") &&
                !js_string_equals(key_root.get(), "enumerable") &&
                !js_string_equals(key_root.get(), "configurable") &&
                !js_string_equals(key_root.get(), "get") &&
                !js_string_equals(key_root.get(), "set")) {
            return js_throw_value(js_test262_error_with_message(
                "Invalid descriptor field: ", key_root.get()));
        }
    }

    if (get_type_id(originalDesc) == LMD_TYPE_UNDEFINED) {
        // property should exist but getOwnPropertyDescriptor returned undefined
        return js_throw_value(js_new_error_with_name(err_name,
            js_name_item("property descriptor is undefined but property should exist")));
    }

    // check each descriptor field
    Item value_key = js_name_item("value", 5);

    // collect failure messages
    char failures[1024];
    int fpos = 0;
    failures[0] = '\0';

    auto append_failure = [&](const char* msg) {
        if (fpos > 0) {
            memcpy(failures + fpos, "; ", 2);
            fpos += 2;
        }
        int ml = (int)strlen(msg);
        if (fpos + ml < (int)sizeof(failures) - 1) {
            memcpy(failures + fpos, msg, ml);
            fpos += ml;
        }
        failures[fpos] = '\0';
    };

    JS_ASSIGN_OR_RETURN(has_value, js_has_own_property(desc, value_key));
    if (it2b(has_value)) {
        expected_root.set(js_get_key_default(desc, value_key));
        if (item_is_error(expected_root.get())) return expected_root.get();
        actual_root.set(js_get_key_default(originalDesc, value_key));
        if (item_is_error(actual_root.get())) return actual_root.get();
        if (!it2b(js_object_is(expected_root.get(), actual_root.get()))) {
            append_failure("descriptor value mismatch");
        }
        // also check obj[name] matches
        expected_root.set(js_get_key_default(desc, value_key));
        if (item_is_error(expected_root.get())) return expected_root.get();
        actual_root.set(js_get_key_default(obj, name));
        if (item_is_error(actual_root.get())) return actual_root.get();
        if (!it2b(js_object_is(expected_root.get(), actual_root.get()))) {
            append_failure("object value mismatch");
        }
    }

    static const char* fields[] = {"enumerable", "writable", "configurable"};
    for (int probe = 0; probe < 3; probe++) {
        key_root.set(js_name_item(fields[probe]));
        JS_ASSIGN_OR_RETURN(present, js_has_own_property(desc, key_root.get()));
        if (!it2b(present)) continue;
        expected_root.set(js_get_key_default(desc, key_root.get()));
        if (item_is_error(expected_root.get())) return expected_root.get();
        if (get_type_id(expected_root.get()) == LMD_TYPE_UNDEFINED) continue;
        // Canonical verifyProperty uses strict equality and short-circuits the
        // destructive probe when the reported descriptor already disagrees.
        expected_root.set(js_get_key_default(desc, key_root.get()));
        if (item_is_error(expected_root.get())) return expected_root.get();
        actual_root.set(js_get_key_default(original_root.get(), key_root.get()));
        if (item_is_error(actual_root.get())) return actual_root.get();
        bool matches = it2b(js_strict_equal(expected_root.get(), actual_root.get()));
        if (matches) {
            expected_root.set(js_get_key_default(desc, key_root.get()));
            if (item_is_error(expected_root.get())) return expected_root.get();
            actual_root.set(js_test262_property_probe(obj, name, probe));
            if (item_is_error(actual_root.get())) return actual_root.get();
            matches = it2b(js_strict_equal(expected_root.get(), actual_root.get()));
        }
        if (!matches) append_failure(fields[probe]);
    }

    if (fpos > 0) {
        return js_throw_value(js_new_error_with_name(err_name, js_name_item(failures, fpos)));
    }

    if (js_is_truthy(options)) {
        actual_root.set(js_get_key_cstr(options, "restore"));
        if (item_is_error(actual_root.get())) return actual_root.get();
        if (js_is_truthy(actual_root.get())) {
            JS_ASSIGN_OR_RETURN(restored, js_object_define_property(obj, name, original_root.get()));
        }
    }
    return (Item){.item = ITEM_TRUE};
}

// =============================================================================
// Native assert.deepEqual for test262 (debug builds only)
// =============================================================================

// forward declaration for recursive call
static bool js_deep_equal_compare(Item a, Item b, int depth);

static bool js_deep_equal_compare(Item a, Item b, int depth) {

    if (depth > 100) return false; // prevent infinite recursion

    // fast path: strict equality (same reference, same primitives)
    if (it2b(js_strict_equal(a, b))) return true;

    TypeId ta = get_type_id(a);
    TypeId tb = get_type_id(b);

    // null/undefined: only equal if both the same
    if (ta == LMD_TYPE_NULL || ta == LMD_TYPE_UNDEFINED ||
        tb == LMD_TYPE_NULL || tb == LMD_TYPE_UNDEFINED) {
        return ta == tb && a.item == b.item;
    }

    // NaN handling: NaN === NaN for deepEqual
    if (ta == LMD_TYPE_FLOAT && tb == LMD_TYPE_FLOAT) {
        double da = it2d(a);
        double db = it2d(b);
        if (da != da && db != db) return true; // both NaN
        return da == db;
    }

    // different primitive types
    if ((ta == LMD_TYPE_BOOL || ta == LMD_TYPE_INT || ta == LMD_TYPE_FLOAT ||
         ta == LMD_TYPE_STRING) &&
        (tb == LMD_TYPE_BOOL || tb == LMD_TYPE_INT || tb == LMD_TYPE_FLOAT ||
         tb == LMD_TYPE_STRING)) {
        // both primitives but not strict equal — not deep equal
        // (cross-type like int/float: 1 === 1.0 should have passed strict equal)
        return false;
    }

    // both arrays: element-wise deep comparison
    if (js_is_js_array(a) && js_is_js_array(b)) {
        int64_t len_a = js_array_length(a);
        int64_t len_b = js_array_length(b);
        if (len_a != len_b) return false;
        for (int64_t i = 0; i < len_a; i++) {
            if (!js_deep_equal_compare(js_elements_get_int(a, i), js_elements_get_int(b, i), depth + 1))
                return false;
        }
        return true;
    }

    if (js_is_typed_array(a) || js_is_typed_array(b)) {
        if (!js_is_typed_array(a) || !js_is_typed_array(b)) return false;
        JsTypedArray* arr_a = js_get_typed_array_ptr(a.map);
        JsTypedArray* arr_b = js_get_typed_array_ptr(b.map);
        if (!arr_a || !arr_b) return false;
        if (arr_a->element_type != arr_b->element_type) return false;
        if (js_typed_array_is_out_of_bounds_item(a) || js_typed_array_is_out_of_bounds_item(b)) {
            return false;
        }
        int bytes_a = js_typed_array_byte_length(a);
        int bytes_b = js_typed_array_byte_length(b);
        if (bytes_a != bytes_b) return false;
        if (bytes_a == 0) return true;
        void* data_a = js_typed_array_current_data_ptr(a);
        void* data_b = js_typed_array_current_data_ptr(b);
        if (!data_a || !data_b) return false;
        return memcmp(data_a, data_b, (size_t)bytes_a) == 0;
    }

    // both objects/maps: structural comparison
    if (ta == LMD_TYPE_MAP && tb == LMD_TYPE_MAP) {
        Item keys_a = js_object_keys(a);
        Item keys_b = js_object_keys(b);
        int64_t len_a = js_array_length(keys_a);
        int64_t len_b = js_array_length(keys_b);
        if (len_a != len_b) return false;

        for (int64_t i = 0; i < len_a; i++) {
            Item key = js_elements_get_int(keys_a, i);
            // check same key exists in b
            Item val_a = js_get_key_default(a, key);
            Item val_b = js_get_key_default(b, key);
            if (!js_deep_equal_compare(val_a, val_b, depth + 1))
                return false;
        }
        return true;
    }

    // mismatched types (array vs object, etc.)
    return false;
}

extern "C" Item js_assert_deep_equal(Item actual, Item expected, Item message) {

    bool equal = js_deep_equal_compare(actual, expected, 0);
    if (equal) return js_status_ok();

    // build error message
    Item a_str = js_to_string_val(actual);
    Item e_str = js_to_string_val(expected);
    return js_throw_value(js_test262_error_with_values(a_str,
        " to be structurally equal to ", e_str, ". ", message));
}

// =============================================================================
// Native assert.throws for test262 (debug builds only)
// assert.throws(expectedErrorConstructor, func [, message])
// =============================================================================

extern "C" Item js_assert_throws(Item expected_ctor, Item func, Item message) {

    // assert.throws calls arbitrary user code, then compares constructor identity and
    // property lookups while the callback, expected constructor, and thrown
    // object are still live. Precise GC cannot recover those values from the
    // native stack, so keep every cross-call Item in explicit roots.
    RootFrame roots(10);
    Rooted<Item> expected_root(roots, expected_ctor);
    Rooted<Item> func_root(roots, func);
    Rooted<Item> message_root(roots, message);

    // validate func argument
    if (!js_is_callable(func_root.get())) {
        Item err_name = js_name_item("Test262Error");
        Item err_msg  = js_name_item("assert.throws requires two arguments: the error constructor and a function to run");
        return js_throw_value(js_new_error_with_name(err_name, err_msg));
    }

    // get message prefix
    const char* msg_chars = "";
    int msg_len = 0;
    if (get_type_id(message_root.get()) == LMD_TYPE_STRING) {
        String* ms = it2s(message_root.get());
        if (ms && ms->len > 0) { msg_chars = ms->chars; msg_len = (int)ms->len; }
    }

    // call the function — expect it to throw
    Item call_result = js_call_function(func_root.get(), make_js_undefined(), NULL, 0);
    Rooted<Item> call_result_root(roots, call_result);

    if (item_is_error(call_result_root.get())) {
        // good — an exception was thrown. check its type.
        Rooted<Item> thrown_root(roots, js_error_lane_payload(call_result_root.get()));
        Item thrown = thrown_root.get();

        // thrown must be an object
        if (!js_is_object_value(thrown) || js_is_callable(thrown)) {
            char buf[1200];
            int pos = 0;
            if (msg_len > 0) { memcpy(buf, msg_chars, msg_len < 1000 ? msg_len : 1000); pos = msg_len < 1000 ? msg_len : 1000; buf[pos++] = ' '; }
            const char* t = "Thrown value was not an object!";
            int tl = (int)strlen(t);
            memcpy(buf + pos, t, tl); pos += tl;
            buf[pos] = '\0';
            Item err_name = js_name_item("Test262Error");
            Item err_msg  = js_name_item(buf, pos);
            return js_throw_value(js_new_error_with_name(err_name, err_msg));
        }

        // instanceof accepts subclasses and forged @@hasInstance hooks. The
        // Test262 oracle requires the thrown object's actual constructor.
        Rooted<Item> actual_constructor(roots, js_get_key_cstr(thrown_root.get(), "constructor"));
        if (item_is_error(actual_constructor.get())) return actual_constructor.get();
        bool is_instance = it2b(js_strict_equal(actual_constructor.get(), expected_root.get()));

        if (!is_instance) {
            // type mismatch — build error message
            Item name_key = js_name_item("name");
            Rooted<Item> exp_name_root(roots, js_get_reference(expected_root.get(), name_key));
            if (item_is_error(exp_name_root.get())) return exp_name_root.get();
            // get actual constructor name via prototype chain
            Item ctor_key = js_name_item("constructor");
            Rooted<Item> thrown_ctor_root(roots, js_get_key_default(thrown_root.get(), ctor_key));
            if (item_is_error(thrown_ctor_root.get())) return thrown_ctor_root.get();
            Rooted<Item> act_name_root(roots,
                js_get_reference(thrown_ctor_root.get(), name_key));
            if (item_is_error(act_name_root.get())) return act_name_root.get();
            Item exp_name = exp_name_root.get();
            Item act_name = act_name_root.get();
            String* ens = (get_type_id(exp_name) == LMD_TYPE_STRING) ? it2s(exp_name) : NULL;
            String* ans = (get_type_id(act_name) == LMD_TYPE_STRING) ? it2s(act_name) : NULL;
            const char* en = ens ? ens->chars : "?";
            int enl = ens ? (int)ens->len : 1;
            const char* an = ans ? ans->chars : "?";
            int anl = ans ? (int)ans->len : 1;

            char buf[1200];
            int pos = 0;
            if (msg_len > 0) { memcpy(buf, msg_chars, msg_len < 900 ? msg_len : 900); pos = msg_len < 900 ? msg_len : 900; buf[pos++] = ' '; }

            if (enl == anl && strncmp(en, an, enl) == 0) {
                const char* t = "Expected a ";
                int tl = (int)strlen(t);
                memcpy(buf + pos, t, tl); pos += tl;
                memcpy(buf + pos, en, enl < 100 ? enl : 100); pos += enl < 100 ? enl : 100;
                const char* t2 = " but got a different error constructor with the same name";
                int t2l = (int)strlen(t2);
                memcpy(buf + pos, t2, t2l); pos += t2l;
            } else {
                const char* t = "Expected a ";
                int tl = (int)strlen(t);
                memcpy(buf + pos, t, tl); pos += tl;
                memcpy(buf + pos, en, enl < 100 ? enl : 100); pos += enl < 100 ? enl : 100;
                const char* t2 = " but got a ";
                int t2l = (int)strlen(t2);
                memcpy(buf + pos, t2, t2l); pos += t2l;
                memcpy(buf + pos, an, anl < 100 ? anl : 100); pos += anl < 100 ? anl : 100;
            }
            buf[pos] = '\0';
            Item err_name = js_name_item("Test262Error");
            Item err_msg  = js_name_item(buf, pos);
            return js_throw_value(js_new_error_with_name(err_name, err_msg));
        }
        return js_status_ok();
    }

    // no exception was thrown — that's a failure
    {
        Rooted<Item> exp_name_root(roots, js_get_reference(expected_root.get(), js_name_item("name")));
        if (item_is_error(exp_name_root.get())) return exp_name_root.get();
        Item exp_name = exp_name_root.get();
        String* ens = (get_type_id(exp_name) == LMD_TYPE_STRING) ? it2s(exp_name) : NULL;
        const char* en = ens ? ens->chars : "?";
        int enl = ens ? (int)ens->len : 1;

        char buf[1200];
        int pos = 0;
        if (msg_len > 0) { memcpy(buf, msg_chars, msg_len < 900 ? msg_len : 900); pos = msg_len < 900 ? msg_len : 900; buf[pos++] = ' '; }
        const char* t = "Expected a ";
        int tl = (int)strlen(t);
        memcpy(buf + pos, t, tl); pos += tl;
        memcpy(buf + pos, en, enl < 100 ? enl : 100); pos += enl < 100 ? enl : 100;
        const char* t2 = " to be thrown but no exception was thrown at all";
        int t2l = (int)strlen(t2);
        memcpy(buf + pos, t2, t2l); pos += t2l;
        buf[pos] = '\0';
        Item err_name = js_name_item("Test262Error");
        Item err_msg  = js_name_item(buf, pos);
        return js_throw_value(js_new_error_with_name(err_name, err_msg));
    }
}

// =============================================================================
// Native assert() base function for test262 (debug builds only)
// assert(mustBeTrue [, message])
// =============================================================================

extern "C" Item js_assert_base(Item must_be_true, Item message) {

    // check mustBeTrue === true
    if (get_type_id(must_be_true) == LMD_TYPE_BOOL && it2b(must_be_true)) return js_status_ok();

    // build error message
    if (get_type_id(message) == LMD_TYPE_STRING) {
        String* ms = it2s(message);
        if (ms && ms->len > 0) {
            Item err_name = js_name_item("Test262Error");
            return js_throw_value(js_new_error_with_name(err_name, message));
        }
    }

    // default message: "Expected true but got <value>"
    Item val_str = js_to_string_val(must_be_true);
    String* vs = it2s(val_str);
    const char* prefix = "Expected true but got ";
    int plen = (int)strlen(prefix);
    int vlen = vs ? (int)vs->len : 9;
    const char* vchars = vs ? vs->chars : "undefined";
    char* buf = mem_join2(prefix, plen, vchars, vlen, MEM_CAT_JS_RUNTIME);
    Item err_name = js_name_item("Test262Error");
    Item err_msg  = js_name_item(buf, plen + vlen);
    mem_free(buf);
    return js_throw_value(js_new_error_with_name(err_name, err_msg));
}

// =============================================================================
// Native $DONOTEVALUATE for test262 (debug builds only)
// =============================================================================

extern "C" Item js_donotevaluate(void) {
    Item err_name = js_name_item("Test262Error");
    Item err_msg  = js_name_item("Test262: This statement should not be evaluated.");
    return js_throw_value(js_new_error_with_name(err_name, err_msg));
}

// isConstructor(fn) — test262 harness helper
// Checks if fn is a constructor by examining function flags
extern "C" Item js_is_constructor(Item fn) {

    // per harness spec: throw Test262Error for non-function arguments
    TypeId tid = get_type_id(fn);
    if (tid != LMD_TYPE_FUNC) {
        if (js_is_proxy(fn) && js_proxy_has_callable_target(fn)) {
            return (Item){.item = js_has_construct_capability(fn) ? ITEM_TRUE : ITEM_FALSE};
        }
        Item err_name = js_name_item("Test262Error");
        Item err_msg  = js_name_item("isConstructor: argument must be a function");
        return js_throw_value(js_new_error_with_name(err_name, err_msg));
    }

    return (Item){.item = js_has_construct_capability(fn) ? ITEM_TRUE : ITEM_FALSE};
}

static Item js_test262_is_primitive(Item value) {
    bool primitive = !js_is_truthy(value) ||
        (!js_is_object_value(value) && !js_is_callable(value));
    return (Item){.item = b2it(primitive)};
}

static Item js_test262_verify_property_call(Item* args, int argc) {
    if (argc < 3) return js_throw_value(js_test262_error_with_message(
        "verifyProperty should receive at least 3 arguments: obj, name, and descriptor",
        ItemNull));
    return js_verify_property(args[0], args[1], args[2],
        argc > 3 ? args[3] : make_js_undefined());
}

static Item js_test262_complete(Item error) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> reason(roots, error), global(roots, js_get_global_this());
    JS_ASSIGN_OR_RETURN(done, js_get_key_cstr(global.get(), "__lambda_test262_async_done"));
    if (js_is_truthy(done))
        return js_throw_value(js_test262_error_with_message("$DONE called multiple times", ItemNull));
    JS_ASSIGN_OR_RETURN(stored, js_set_key_cstr(global.get(), "__lambda_test262_async_done",
        Item{.item = ITEM_TRUE}));
    return js_is_truthy(reason.get()) ? js_throw_value(reason.get()) : make_js_undefined();
}

extern "C" Item js_test262_native_harness_install(void) {
    // Native-harness jobs run in a fresh realm. Publishing real callable
    // helpers preserves ordinary lookup, aliasing, and method dispatch while
    // avoiding a JavaScript evaluation of sta.js/assert.js for safe tests.
    RootFrame roots(3);
    Rooted<Item> global_root(roots, js_get_global_this());
    Rooted<Item> assert_root(roots, js_new_native_function(js_assert_base));
    if (item_is_error(global_root.get()) || item_is_error(assert_root.get())) {
        return item_is_error(global_root.get()) ? global_root.get() : assert_root.get();
    }

    js_set_native_method(assert_root.get(), "sameValue", js_assert_same_value);
    js_set_native_method(assert_root.get(), "notSameValue", js_assert_not_same_value);
    js_set_native_method(assert_root.get(), "compareArray", js_assert_compare_array);
    js_set_native_method(assert_root.get(), "deepEqual", js_assert_deep_equal);
    js_set_native_method(assert_root.get(), "throws", js_assert_throws);
    Item stored = js_set_key_cstr(global_root.get(), "assert", assert_root.get());
    if (item_is_error(stored)) return stored;

    js_set_native_method(global_root.get(), "compareArray", js_compare_array);
    // a span preserves the distinction between a missing descriptor argument
    // and an explicitly supplied undefined descriptor.
    Rooted<Item> verify_root(roots,
        js_new_native_span_function(js_test262_verify_property_call));
    if (item_is_error(verify_root.get())) return verify_root.get();
    js_set_formal_length(verify_root.get(), 4);
    js_set_function_name(verify_root.get(), js_name_item("verifyProperty"));
    JS_ASSIGN_OR_RETURN(verify_stored,
        js_set_key_cstr(global_root.get(), "verifyProperty", verify_root.get()));
    js_set_native_method(global_root.get(), "$DONOTEVALUATE", js_donotevaluate);
    // dependencies may register the completion callback before the root module body runs.
    js_set_native_method(global_root.get(), "$DONE", js_test262_complete);
    js_set_native_method(global_root.get(), "isConstructor", js_is_constructor);
    js_set_native_method(global_root.get(), "isPrimitive", js_test262_is_primitive);
    js_set_native_method(global_root.get(), "buildString", js_test262_build_string);
    js_set_native_method(global_root.get(), "decimalToPercentHexString",
        js_test262_decimal_to_percent_hex_string);
    return js_status_ok();
}


#endif

// =============================================================================
// Number static methods — Number.isInteger, Number.isFinite, Number.isNaN, Number.isSafeInteger
// =============================================================================

extern "C" Item js_number_is_integer(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT) {
        return (Item){.item = b2it(true)};
    }
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(value);
        return (Item){.item = b2it(isfinite(d) && d == floor(d))};
    }
    return (Item){.item = b2it(false)};
}

extern "C" Item js_number_is_finite(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT) {
        return (Item){.item = b2it(true)};
    }
    if (type == LMD_TYPE_FLOAT) {
        return (Item){.item = b2it(isfinite(it2d(value)))};
    }
    return (Item){.item = b2it(false)};
}

extern "C" Item js_number_is_nan(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_FLOAT) {
        double number = it2d(value);
        return (Item){.item = b2it(isnan(number))};
    }
    return (Item){.item = b2it(false)};
}

extern "C" Item js_number_is_safe_integer(Item value) {
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_INT) {
        int64_t v = it2i(value);
        return (Item){.item = b2it(v >= -9007199254740991LL && v <= 9007199254740991LL)};
    }
    if (type == LMD_TYPE_FLOAT) {
        double d = it2d(value);
        return (Item){.item = b2it(isfinite(d) && d == floor(d) && fabs(d) <= 9007199254740991.0)};
    }
    return (Item){.item = b2it(false)};
}

// =============================================================================
// Array.from(iterable) — convert array-like to array
// =============================================================================

// J39-7 / ES §22.1.2.1: when Array.from is invoked with a mapper and the
// source provides Symbol.iterator, fuse the iterator step + mapper call so
// that an abrupt completion from mapfn triggers IteratorClose on the
// in-progress iterator (per IfAbruptCloseIterator).

static Item js_array_from_apply_mapper(Item map_fn, Item this_arg, Item value,
        int64_t index, uint64_t* result_home) {
    Item index_item = (Item){.item = i2it(index)};
    Item args[2] = {value, index_item};
    // A mapper may return a pointer-backed scalar such as Number.MIN_VALUE.
    // Its caller-owned home must survive until Array.from stores the value;
    // js_call_function() would otherwise leave the Item in a dead callee frame.
    return js_call_function_into(map_fn, this_arg, args, 2, result_home);
}

static Item js_array_from_close_preserve_exception(Item iterator, Item original);

static Item js_array_from_iter_mapped(Item iterable, Item mapFn, Item this_arg) {
    RootFrame roots(7);
    Rooted<Item> iterable_root(roots, iterable);
    Rooted<Item> map_fn_root(roots, mapFn);
    Rooted<Item> this_arg_root(roots, this_arg);
    Rooted<Item> iterator_root(roots, ItemNull);
    Rooted<Item> result_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> saved_root(roots, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    // iterator callbacks can collect; retain every value needed after a step
    // or mapper invocation in side-stack roots instead of native locals.
    iterator_root.set(js_get_iterator(iterable_root.get()));
    if (item_is_error(iterator_root.get())) return iterator_root.get();
    result_root.set(js_array_new(0));
    int64_t k = 0;
    while (true) {
        value_root.set(js_iterator_step(iterator_root.get()));
        if (item_is_error(value_root.get())) {
            // step itself threw — iterator is already done, do not close.
            return value_root.get();
        }
        if (value_root.get().item == JS_ITER_DONE_SENTINEL) break;
        value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
            value_root.get(), k, &mapped_result_home));
        if (item_is_error(value_root.get())) {
            // mapfn threw — IfAbruptCloseIterator: invoke iterator.return().
            // The original abrupt completion is preserved; any exception from
            // .return() is discarded.
            saved_root.set(value_root.get());
            return js_array_from_close_preserve_exception(
                iterator_root.get(), saved_root.get());
        }
        JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        k++;
    }
    return result_root.get();
}

// Returns true if `iterable` exposes a callable Symbol.iterator.
static Item js_has_sym_iterator(Item iterable, bool* out_has_iterator) {
    if (out_has_iterator) *out_has_iterator = false;
    JS_ROOTS(roots, iterable_root, iterable, key_root, ItemNull, factory_root, ItemNull);
    TypeId tid = get_type_id(iterable_root.get());
    if (tid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) return js_status_ok();
    key_root.set(js_well_known_symbol_key(1));
    factory_root.set(js_get_key_default(iterable_root.get(), key_root.get()));
    if (item_is_error(factory_root.get())) return factory_root.get();
    TypeId ft = get_type_id(factory_root.get());
    if (factory_root.get().item == ITEM_JS_UNDEFINED || ft == LMD_TYPE_UNDEFINED || ft == LMD_TYPE_NULL) {
        return js_status_ok();
    }
    if (!js_is_callable(factory_root.get())) {
        // GetMethod tests [[Call]], not the proxy carrier TypeId
        // (D7.2.2).
        return js_throw_type_error("Symbol.iterator is not a function");
    }
    if (out_has_iterator) *out_has_iterator = true;
    return js_status_ok();
}

static Item js_array_from_define_index_or_throw(Item object, int64_t index, Item value) {
    JS_ROOTS(roots,
        object_root, object,
        value_root, value,
        key_root, ItemNull,
        desc_root, ItemNull);
    key_root.set(js_property_index_key(index));
    desc_root.set(js_new_object());
    js_set_key_cstr(desc_root.get(), "value", value_root.get());
    js_set_key_cstr(desc_root.get(), "writable", (Item){.item = b2it(true)});
    js_set_key_cstr(desc_root.get(), "enumerable", (Item){.item = b2it(true)});
    js_set_key_cstr(desc_root.get(), "configurable", (Item){.item = b2it(true)});
    return js_object_define_property(object_root.get(), key_root.get(), desc_root.get());
}

static Item js_array_from_close_preserve_exception(Item iterator, Item original) {
    JS_ROOTS(roots, iterator_root, iterator, original_root, original);
    Item close_result = js_iterator_close(iterator_root.get());
    (void)close_result;
    return js_throw_value(original_root.get());
}

static Item js_array_from_array_like_length(Item object, int64_t* out_length) {
    JS_ROOTS(roots,
        object_root, object,
        key_root, ItemNull,
        value_root, ItemNull,
        number_root, ItemNull);
    key_root.set(js_name_item("length", 6));
    value_root.set(js_get_key_default(object_root.get(), key_root.get()));
    if (item_is_error(value_root.get())) return value_root.get();
    if (value_root.get().item == ITEM_JS_UNDEFINED || get_type_id(value_root.get()) == LMD_TYPE_UNDEFINED) {
        *out_length = 0;
        return ItemNull;
    }
    number_root.set(js_to_number(value_root.get()));
    if (item_is_error(number_root.get())) return number_root.get();
    TypeId len_tid = get_type_id(number_root.get());
    double len_d = 0;
    if (len_tid == LMD_TYPE_INT) len_d = (double)it2i(number_root.get());
    else if (len_tid == LMD_TYPE_INT64) len_d = (double)it2l(number_root.get());
    else if (len_tid == LMD_TYPE_FLOAT) len_d = it2d(number_root.get());
    if (!(len_d > 0)) {
        *out_length = 0;
    } else if (len_d > 9007199254740991.0) {
        *out_length = 9007199254740991LL;
    } else {
        *out_length = (int64_t)len_d;
    }
    return ItemNull;
}

static Item js_array_from_array_like_into(Item result, Item iterable, int64_t len, Item mapFn, Item this_arg, bool mapping) {
    RootFrame roots(7);
    Rooted<Item> result_root(roots, result);
    Rooted<Item> iterable_root(roots, iterable);
    Rooted<Item> map_fn_root(roots, mapFn);
    Rooted<Item> this_arg_root(roots, this_arg);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    for (int64_t k = 0; k < len; k++) {
        key_root.set(js_property_index_key(k));
        value_root.set(js_get_key_default(iterable_root.get(), key_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        if (mapping) {
            value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
                value_root.get(), k, &mapped_result_home));
            if (item_is_error(value_root.get())) return value_root.get();
        }
        JS_ASSIGN_OR_RETURN(define_result, js_array_from_define_index_or_throw(
            result_root.get(), k, value_root.get()));
    }
    JS_ASSIGN_OR_RETURN(length_result, js_set_key_cstr(result_root.get(), "length", (Item){.item = i2it((int)len)}));
    return ItemNull;
}

extern "C" Item js_array_from_with_constructor(Item ctor, Item iterable, Item mapFn, Item this_arg, bool mapping) {
    JS_ROOTS(roots,
        ctor_root, ctor,
        iterable_root, iterable,
        map_fn_root, mapFn,
        this_arg_root, this_arg,
        result_root, ItemNull,
        iterator_root, ItemNull,
        value_root, ItemNull,
        mapped_root, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    // constructor, iterator, and destination all survive user callbacks here.
    if (mapping && !js_is_callable(map_fn_root.get())) {
        return js_throw_type_error("Array.from: mapFn is not a function");
    }
    TypeId tid = get_type_id(iterable_root.get());
    if (tid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }

    bool has_iterator = false;
    JS_ASSIGN_OR_RETURN(iterator_status, js_has_sym_iterator(iterable_root.get(), &has_iterator));
    if (!has_iterator) {
        int64_t len = 0;
        JS_ASSIGN_OR_RETURN(len_status, js_array_from_array_like_length(iterable_root.get(), &len));
        Item len_arg = (Item){.item = i2it(len)};
        result_root.set(js_construct_value(ctor_root.get(), &len_arg, 1,
            ctor_root.get(), NULL, false));
        if (item_is_error(result_root.get())) return result_root.get();
        JS_ASSIGN_OR_RETURN(fill_status, js_array_from_array_like_into(result_root.get(), iterable_root.get(), len,
            map_fn_root.get(), this_arg_root.get(), mapping));
        return result_root.get();
    }

    result_root.set(js_construct_value(ctor_root.get(), NULL, 0,
        ctor_root.get(), NULL, false));
    if (item_is_error(result_root.get())) return result_root.get();

    iterator_root.set(js_get_iterator(iterable_root.get()));
    if (item_is_error(iterator_root.get())) return iterator_root.get();
    int64_t k = 0;
    while (true) {
        value_root.set(js_iterator_step(iterator_root.get()));
        if (item_is_error(value_root.get())) return value_root.get();
        if (value_root.get().item == JS_ITER_DONE_SENTINEL) break;

        mapped_root.set(value_root.get());
        if (mapping) {
            mapped_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
                value_root.get(), k, &mapped_result_home));
            if (item_is_error(mapped_root.get())) {
                return js_array_from_close_preserve_exception(iterator_root.get(), mapped_root.get());
            }
        }

        Item define_result = js_array_from_define_index_or_throw(
            result_root.get(), k, mapped_root.get());
        if (item_is_error(define_result)) {
            return js_array_from_close_preserve_exception(iterator_root.get(), define_result);
        }
        k++;
    }
    JS_ASSIGN_OR_RETURN(length_result, js_set_key_cstr(result_root.get(), "length", (Item){.item = i2it((int)k)}));
    return result_root.get();
}

extern "C" Item js_array_from(Item iterable) {
    JS_ROOTS(roots,
        iterable_root, iterable,
        converted_root, ItemNull,
        result_root, ItemNull,
        value_root, ItemNull);
    TypeId tid = get_type_id(iterable_root.get());
    // spec: TypeError if items is null or undefined
    if (tid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    if (js_is_js_array(iterable_root.get())) {
        // Array.from crosses an ownership boundary: reading and pushing each
        // value both preserves sparse/prototype semantics and re-homes wide
        // scalar payloads instead of retaining the source array's tail.
        result_root.set(js_array_new(0));
        for (int64_t i = 0; i < js_array_length(iterable_root.get()); i++) {
            value_root.set(js_elements_get_int(iterable_root.get(), i));
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    // TypedArray: convert each element to a JS number in a regular array
    if (js_is_typed_array(iterable_root.get())) {
        int len = js_typed_array_length(iterable_root.get());
        result_root.set(js_array_new(0));
        for (int i = 0; i < len; i++) {
            Item idx = (Item){.item = i2it(i)};
            value_root.set(js_typed_array_get(iterable_root.get(), idx));
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    if (tid == LMD_TYPE_STRING) {
        // split string into individual code points (not bytes)
        String* s = it2s(iterable_root.get());
        if (!s) return js_array_new(0);
        result_root.set(js_array_new(0));
        int i = 0;
        while (i < (int)s->len) {
            unsigned char lead = (unsigned char)s->chars[i];
            int cp_len = 1;
            if (lead >= 0xF0 && i + 4 <= (int)s->len)      cp_len = 4;
            else if (lead >= 0xE0 && i + 3 <= (int)s->len)  cp_len = 3;
            else if (lead >= 0xC0 && i + 2 <= (int)s->len)  cp_len = 2;
            int total_len = cp_len;
            // combine WTF-8/CESU-8 surrogate pairs
            if (cp_len == 3 && lead == 0xED && i + 1 < (int)s->len) {
                unsigned char second = (unsigned char)s->chars[i + 1];
                if (second >= 0xA0 && second <= 0xAF) {
                    int next = i + 3;
                    if (next + 2 < (int)s->len &&
                        (unsigned char)s->chars[next] == 0xED) {
                        unsigned char ns = (unsigned char)s->chars[next + 1];
                        if (ns >= 0xB0 && ns <= 0xBF) {
                            total_len = 6;
                        }
                    }
                }
            }
            String* ch = heap_strcpy(&s->chars[i], total_len);
            value_root.set((Item){.item = s2it(ch)});
            js_array_push(result_root.get(), value_root.get());
            i += total_len;
        }
        return result_root.get();
    }
    // v20: Array-like objects with .length property (e.g. {0: 'a', 1: 'b', length: 2})
    if (tid == LMD_TYPE_MAP || tid == LMD_TYPE_ELEMENT) {
        bool has_iterator = false;
        JS_ASSIGN_OR_RETURN(iterator_status, js_has_sym_iterator(iterable_root.get(), &has_iterator));
        if (!has_iterator) {
            int64_t len = 0;
            JS_ASSIGN_OR_RETURN(len_status, js_array_from_array_like_length(iterable_root.get(), &len));
            result_root.set(js_array_new(0));
            for (int64_t i = 0; i < len; i++) {
                converted_root.set(js_property_index_key(i));
                value_root.set(js_get_key_default(iterable_root.get(), converted_root.get()));
                if (item_is_error(value_root.get())) return value_root.get();
                JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
            }
            return result_root.get();
        }
    }
    // Use js_iterable_to_array for Map, Set, generators, and other iterables
    converted_root.set(js_iterable_to_array(iterable_root.get()));
    // Array.from propagates IterableToList abrupt completions instead of
    // silently replacing an ERROR Item with an empty result.
    if (item_is_error(converted_root.get())) return converted_root.get();
    if (js_is_js_array(converted_root.get())) {
        // The iterable fallback returns an independent array too; push through
        // the same owned-store path. Root the converted array before creating
        // the destination because that allocation previously collected it.
        result_root.set(js_array_new(0));
        for (int64_t i = 0; i < js_array_length(converted_root.get()); i++) {
            value_root.set(js_elements_get_int(converted_root.get(), i));
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    return js_array_new(0);
}

static Item js_array_from_with_mapper_impl(Item iterable, Item mapFn, Item this_arg) {
    JS_ROOTS(roots,
        iterable_root, iterable,
        map_fn_root, mapFn,
        this_arg_root, this_arg,
        result_root, ItemNull,
        value_root, ItemNull);
    LAMBDA_SCALAR_HOME(mapped_result_home);
    // mapper callbacks may collect and mutate the source, so root both arrays
    // and re-read the source length through the rooted owner every iteration.
    bool has_iterator = false;
    JS_ASSIGN_OR_RETURN(iterator_status, js_has_sym_iterator(iterable_root.get(), &has_iterator));
    if (has_iterator) {
        return js_array_from_iter_mapped(iterable_root.get(), map_fn_root.get(), this_arg_root.get());
    }
    TypeId stid = get_type_id(iterable_root.get());
    if (stid == LMD_TYPE_NULL || iterable_root.get().item == ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Cannot convert undefined or null to object");
    }
    if (js_is_js_array(iterable_root.get())) {
        result_root.set(js_array_new(0));
        // Per Array iterator protocol: re-check length each iteration so that
        // iteration stops if source is shrunk by callback.
        for (int64_t i = 0; i < js_array_length(iterable_root.get()); i++) {
            value_root.set(js_elements_get(iterable_root.get(), (Item){.item = i2it((int)i)}));
            value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
                value_root.get(), i, &mapped_result_home));
            if (item_is_error(value_root.get())) return value_root.get();
            JS_ASSIGN_OR_RETURN(push_result, js_array_push(result_root.get(), value_root.get()));
        }
        return result_root.get();
    }
    // Fallback: pre-materialize and map.
    result_root.set(js_array_from(iterable_root.get()));
    if (item_is_error(result_root.get())) return result_root.get();
    int64_t len = js_array_length(result_root.get());
    for (int64_t i = 0; i < len; i++) {
        value_root.set(js_elements_get(result_root.get(), (Item){.item = i2it(i)}));
        value_root.set(js_array_from_apply_mapper(map_fn_root.get(), this_arg_root.get(),
            value_root.get(), i, &mapped_result_home));
        if (item_is_error(value_root.get())) return value_root.get();
        JS_ASSIGN_OR_RETURN(set_result, js_elements_set(result_root.get(), (Item){.item = i2it(i)}, value_root.get()));
    }
    return result_root.get();
}

// Array.from(iterable, mapFn) — with optional mapper function
static Item js_array_from_check_mapper(Item iterable, Item mapFn, Item this_arg) {
    TypeId mft = get_type_id(mapFn);
    bool is_undef = (mapFn.item == ITEM_JS_UNDEFINED) || mft == LMD_TYPE_UNDEFINED;
    if (!is_undef && !js_is_callable(mapFn)) {
        return js_throw_type_error("Array.from: mapFn is not a function");
    }
    if (!js_is_callable(mapFn)) return js_array_from(iterable);
    return js_array_from_with_mapper_impl(iterable, mapFn, this_arg);
}
// Array.from(iterable, mapFn, thisArg) — with mapper and explicit this value
JS_FORWARD_ITEM(js_array_from_with_mapper_this, (Item iterable, Item mapFn, Item this_arg), js_array_from_check_mapper, (iterable, mapFn, this_arg))

// =============================================================================
// JSON.parse(str) — parse JSON string to Lambda object
// =============================================================================
JS_FORWARD_STATIC_EXPRESSION(bool, js_json_is_hex_digit, (char c), ((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))

static bool js_json_has_invalid_unicode_escape(const char* chars, size_t len) {
    bool in_string = false;
    bool escaped = false;
    for (size_t i = 0; i < len; i++) {
        char c = chars[i];
        if (!in_string) {
            if (c == '"') in_string = true;
            continue;
        }
        if (escaped) {
            if (c == 'u') {
                if (i + 4 >= len) return true;
                for (size_t j = 1; j <= 4; j++) {
                    if (!js_json_is_hex_digit(chars[i + j])) return true;
                }
                i += 4;
            }
            escaped = false;
            continue;
        }
        if (c == '\\') {
            escaped = true;
        } else if (c == '"') {
            in_string = false;
        }
    }
    return false;
}

struct JsJsonSourceList {
    lam::ArrayList<Item> items{MEM_CAT_JS_RUNTIME, 0};
};

struct JsJsonSourceEntry {
    uint64_t holder_item;
    Item key;
    int source_index;
    Item original_value;
};

struct JsJsonReviveState {
    const JsJsonSourceList* sources;
    lam::ArrayList<JsJsonSourceEntry> entries{MEM_CAT_JS_RUNTIME, 0};

    explicit JsJsonReviveState(const JsJsonSourceList* source_list)
        : sources(source_list) {}
};

static void js_json_skip_ws(const char** p) {
    *p = str_skip_ascii_space(*p);
}

static void js_json_scan_string_token(const char** p) {
    if (**p == '"') *p = str_scan_quoted(*p, '"', true, NULL);
}

static void js_json_scan_number_token(const char** p) {
    if (**p == '-') (*p)++;
    while (**p >= '0' && **p <= '9') (*p)++;
    if (**p == '.') {
        (*p)++;
        while (**p >= '0' && **p <= '9') (*p)++;
    }
    if (**p == 'e' || **p == 'E') {
        (*p)++;
        if (**p == '+' || **p == '-') (*p)++;
        while (**p >= '0' && **p <= '9') (*p)++;
    }
}

static void js_json_source_list_add(JsJsonSourceList* list, const char* start, int len) {
    if (!list) return;
    (void)list->items.append(js_name_item(start, len));
}

static void js_json_collect_sources_value(const char** p, JsJsonSourceList* list, bool emit) {
    js_json_skip_ws(p);
    const char* start = *p;
    if (**p == '"') {
        js_json_scan_string_token(p);
        if (emit) js_json_source_list_add(list, start, (int)(*p - start));
        return;
    }
    if (**p == '{') {
        (*p)++;
        js_json_skip_ws(p);
        if (**p == '}') { (*p)++; return; }
        while (**p) {
            js_json_skip_ws(p);
            js_json_scan_string_token(p);
            js_json_skip_ws(p);
            if (**p == ':') (*p)++;
            js_json_collect_sources_value(p, list, true);
            js_json_skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == '}') { (*p)++; return; }
            return;
        }
        return;
    }
    if (**p == '[') {
        (*p)++;
        js_json_skip_ws(p);
        if (**p == ']') { (*p)++; return; }
        while (**p) {
            js_json_collect_sources_value(p, list, true);
            js_json_skip_ws(p);
            if (**p == ',') { (*p)++; continue; }
            if (**p == ']') { (*p)++; return; }
            return;
        }
        return;
    }
    if (strncmp(*p, "true", 4) == 0) {
        *p += 4;
        if (emit) js_json_source_list_add(list, start, 4);
        return;
    }
    if (strncmp(*p, "false", 5) == 0) {
        *p += 5;
        if (emit) js_json_source_list_add(list, start, 5);
        return;
    }
    if (strncmp(*p, "null", 4) == 0) {
        *p += 4;
        if (emit) js_json_source_list_add(list, start, 4);
        return;
    }
    js_json_scan_number_token(p);
    if (emit && *p > start) js_json_source_list_add(list, start, (int)(*p - start));
}

static JsJsonSourceList js_json_collect_sources(const char* chars) {
    JsJsonSourceList list;
    const char* p = chars;
    js_json_collect_sources_value(&p, &list, true);
    return list;
}

static bool js_json_value_has_source(Item value) {
    TypeId type = get_type_id(value);
    return !js_is_js_array(value) && type != LMD_TYPE_MAP && !js_is_proxy(value);
}

static void js_json_source_entry_add(JsJsonReviveState* state, Item holder, Item key,
        int source_index, Item original_value) {
    if (!state) return;
    JsJsonSourceEntry entry = {holder.item, key, source_index, original_value};
    (void)state->entries.append(entry);
}

static void js_json_build_source_entries(JsJsonReviveState* state, Item holder, Item key,
        Item value, int* source_index) {
    if (!state || !source_index) return;
    TypeId type = get_type_id(value);
    if (type == LMD_TYPE_ARRAY || js_is_ordinary_numeric_array(value)) {
        int64_t len = js_array_length(value);
        for (int64_t i = 0; i < len; i++) {
            Item idx_str = js_to_string((Item){.item = i2it((int)i)});
            Item child = js_elements_get(value, (Item){.item = i2it((int)i)});
            js_json_build_source_entries(state, value, idx_str, child, source_index);
        }
        return;
    }
    if (type == LMD_TYPE_MAP) {
        Item keys = js_object_keys(value);
        int64_t len = js_array_length(keys);
        for (int64_t i = 0; i < len; i++) {
            Item child_key = js_elements_get(keys, (Item){.item = i2it((int)i)});
            Item child = js_get_reference(value, child_key);
            js_json_build_source_entries(state, value, child_key, child, source_index);
        }
        return;
    }
    if (state->sources && *source_index >= 0 &&
            (size_t)*source_index < state->sources->items.size()) {
        js_json_source_entry_add(state, holder, key, *source_index, value);
    }
    (*source_index)++;
}

extern "C" Item js_json_parse(Item str_item) {
    Item str_val = js_to_string(str_item);
    // ToPrimitive failures already occupy the returned Item; discarding it would
    // turn the caller's actual error into a misleading null result.
    if (item_is_error(str_val)) return str_val;
    String* s = it2s(str_val);
    if (!s || s->len == 0) {
        // empty string is not valid JSON
        return js_throw_syntax_error(js_name_item("Unexpected end of JSON input"));
    }

    if (js_json_has_invalid_unicode_escape(s->chars, s->len)) {
        return js_throw_syntax_error(js_name_item("Unexpected token in JSON"));
    }

    if (!js_input) {
        log_error("js_json_parse: no input context");
        return ItemNull;
    }

    // large JSON payloads still need a nul copy, but must not overflow
    // the bounded stack buffer.
    size_t buf_len = (size_t)s->len + 1;
    bool heap_buf = buf_len > LAMBDA_ALLOCA_MAX_BYTES;
    char* buf = heap_buf
        ? (char*)mem_alloc(buf_len, MEM_CAT_JS_RUNTIME)
        : LAMBDA_ALLOCA(buf_len, char);
    if (!buf) {
        return js_throw_range_error("Invalid string length");
    }
    str_copy(buf, buf_len, s->chars, s->len);

    bool ok = false;
    // JSON numbers have the JS Number face; this is not a Lambda numeric FFI crossing.
    Item result = parse_json_to_item_strict(js_input, buf, &ok, true);
    if (heap_buf) mem_free(buf);
    if (!ok) {
        return js_throw_syntax_error(js_name_item("Unexpected token in JSON"));
    }
    // parsed Input containers cannot trace later GC-owned property replacements (D6.3.3).
    return fn_mutable_value(result);
}

// v20: walk parsed JSON tree bottom-up, applying reviver function

static Item js_json_make_reviver_context(JsJsonReviveState* state, Item holder, Item key,
        Item value, bool has_source) {
    Item context = js_new_object();
    if (!has_source || !state) return context;
    for (size_t i = 0; i < state->entries.size(); i++) {
        JsJsonSourceEntry* entry = &state->entries[i];
        if (entry->holder_item != holder.item) continue;
        if (!it2b(js_strict_equal(key, entry->key))) continue;
        if (!it2b(js_strict_equal(value, entry->original_value))) return context;
        if (!state->sources || entry->source_index < 0 ||
                (size_t)entry->source_index >= state->sources->items.size()) return context;
        js_set_name_key(context, "source", 6,
                        state->sources->items[(size_t)entry->source_index]);
        return context;
    }
    return context;
}


static Item js_json_create_data_property(Item obj, Item key, Item value) {
    if (js_is_proxy(obj)) {
        return js_create_data_property(obj, key, value);
    }
    JS_ASSIGN_OR_RETURN(prop_key, js_to_property_key(key));
    if (get_type_id(prop_key) == LMD_TYPE_STRING && it2b(js_has_own_property(obj, prop_key))) {
        String* name = it2s(prop_key);
        if (name && !js_props_obj_query_configurable(obj, name->chars, (int)name->len)) {
            return (Item){.item = ITEM_FALSE};
        }
    }
    return js_create_data_property(obj, prop_key, value);
}

static Item js_json_is_array(Item value, bool* out_is_array);
Item js_json_revive_with_ops(Item holder, Item key, Item reviver, void* state,
        const JsJsonReviveOps* supplied) {
    static const JsJsonReviveOps defaults = {
        &js_collection_default_ops, js_get_reference,
        [](Item value) {
            bool array = false;
            Item status = js_json_is_array(value, &array);
            return item_is_error(status) ? status : Item{.item = b2it(array)};
        },
        js_object_keys,
        [](Item object, Item key, Item value) {
            return value.item == ITEM_JS_UNDEFINED ? js_delete_property(object, key) :
                js_json_create_data_property(object, key, value);
        },
        [](void* state, Item holder, Item key, Item value) {
            return js_json_make_reviver_context((JsJsonReviveState*)state, holder, key,
                value, js_json_value_has_source(value));
        }
    };
    const JsJsonReviveOps* ops = supplied ? supplied : &defaults;
    RootFrame roots(7);
    if (!roots.valid()) return ItemError;
    uint64_t value_home = 0, child_home = 0;
    Rooted<Item> owner(roots, holder), property(roots, key), function(roots, reviver), value(roots, ItemNull),
        keys(roots, ItemNull), child_key(roots, ItemNull), child(roots, ItemNull);
    value.set(lambda_item_adopt_scalar_home(ops->get(owner.get(), property.get()), &value_home));
    if (item_is_error(value.get())) return value.get();
    if (ops->values->is_object(value.get())) {
        Item array = ops->is_array(value.get());
        if (item_is_error(array)) return array;
        bool indexed = array.item == ITEM_TRUE;
        int64_t length = 0;
        if (indexed) {
            child.set(ops->values->get(value.get(), "length"));
            if (item_is_error(child.get())) return child.get();
            child.set(ops->values->number(child.get()));
            if (item_is_error(child.get())) return child.get();
            double extent = it2d(child.get());
            length = isnan(extent) || extent <= 0 ? 0 : extent >= 9007199254740991.0 ?
                INT64_C(9007199254740991) : (int64_t)floor(extent);
        } else {
            keys.set(ops->keys(value.get()));
            if (item_is_error(keys.get())) return keys.get();
            length = js_array_length(keys.get());
        }
        for (int64_t index = 0; index < length; index++) {
            child_key.set(indexed ? js_to_string(Item{.item = i2it(index)}) : js_elements_get(keys.get(), Item{.item = i2it(index)}));
            if (item_is_error(child_key.get())) return child_key.get();
            child.set(lambda_item_adopt_scalar_home(js_json_revive_with_ops(value.get(), child_key.get(), function.get(), state, ops), &child_home));
            if (item_is_error(child.get())) return child.get();
            // InternalizeJSONProperty ignores a refused delete/definition, but propagates an abrupt completion.
            Item status = ops->write(value.get(), child_key.get(), child.get());
            if (item_is_error(status)) return status;
        }
    }
    child.set(ops->context(state, owner.get(), property.get(), value.get()));
    if (item_is_error(child.get())) return child.get();
    Item args[] = {property.get(), value.get(), child.get()};
    return ops->values->call(function.get(), owner.get(), args, 3);
}

extern "C" Item js_json_parse_full(Item str_item, Item reviver) {
    Item result = js_json_parse(str_item);
    if (result.item == ItemNull.item) return result;

    if (js_is_callable(reviver)) {
        JS_ASSIGN_OR_RETURN(str_val, js_to_string(str_item));
        String* s = it2s(str_val);
        JsJsonSourceList sources;
        if (s) sources = js_json_collect_sources(s->chars);
        JsJsonReviveState state(&sources);
        // Create a wrapper object {"": result} as the root holder
        Item wrapper = js_new_object();
        Item empty_key = ItemEmptyString;
        JS_ASSIGN_OR_RETURN(create_result, js_create_data_property(wrapper, empty_key, result));
        int source_index = 0;
        js_json_build_source_entries(&state, wrapper, empty_key, result, &source_index);
        result = js_json_revive_with_ops(wrapper, empty_key, reviver, &state, NULL);
    }
    return result;
}

// =============================================================================
// JSON.stringify(value, replacer?, space?) — convert Lambda object to JSON string
// =============================================================================

// v20: forward declarations for recursive JSON serialization
// Circular reference detection for JSON.stringify
#define JSON_STRINGIFY_MAX_DEPTH 1024

static Item js_stringify_value(StrBuf* sb, Item value, Item replacer, Item replacer_array,
                               String* gap, int depth, Item holder, Item key,
                               void** visited, int visited_count, bool* out_wrote, const JsJsonStringifyOps* ops);
static void js_stringify_escape_string(StrBuf* sb, const char* s, int len);
JS_FORWARD_STATIC_VOID( js_stringify_escape_string, (StrBuf* sb, const char* s, int len), escape_append_json_string, (sb, s, (size_t)len, true, true))
JS_FORWARD_STATIC_EXPRESSION(bool, js_json_is_raw_json_object, (Item value), (get_type_id(value) == LMD_TYPE_MAP && js_class_id(value) == JS_CLASS_RAW_JSON))

static bool js_json_raw_text_has_illegal_boundary(String* s) {
    if (!s || s->len == 0) return true;
    char first = s->chars[0];
    char last = s->chars[s->len - 1];
    return first == ' ' || first == '\t' || first == '\n' || first == '\r' ||
        last == ' ' || last == '\t' || last == '\n' || last == '\r';
}

static bool js_json_validate_raw_text(String* s) {
    if (js_json_raw_text_has_illegal_boundary(s)) return false;
    char first = s->chars[0];
    if (first == '{' || first == '[') return false;
    if (!js_input) {
        log_error("json rawJSON validation: no input context");
        return false;
    }
    char* buf = LAMBDA_ALLOCA(s->len + 1, char);
    str_copy(buf, s->len + 1, s->chars, s->len);
    bool ok = false;
    parse_json_to_item_strict(js_input, buf, &ok);
    return ok;
}

extern "C" Item js_json_raw_json(Item text) {
    JS_ASSIGN_OR_RETURN(str_val, js_to_string(text));
    String* s = it2s(str_val);
    if (!js_json_validate_raw_text(s)) {
        return js_throw_syntax_error(js_name_item("Unexpected token in JSON"));
    }
    Item obj = js_new_object_with_class(JS_CLASS_RAW_JSON);
    js_set_prototype(obj, ItemNull);
    Item raw_key = js_name_item("rawJSON", 7);
    JS_ASSIGN_OR_RETURN(create_result, js_create_data_property(obj, raw_key, str_val));
    return js_object_freeze(obj);
}

JS_FORWARD_EXPRESSION(Item, js_json_is_raw_json_builtin, (Item value),
    (Item){.item = b2it(js_json_is_raw_json_object(value))})

static Item js_json_array_index_key(int64_t index) {
    // JSON SerializeJSONProperty passes array indices to toJSON/replacer as
    // property-key strings; the packed integer key is only an internal lookup
    // representation and leaked the wrong callback argument type (D7.2.2).
    if (index <= (int64_t)JS_PROPERTY_INDEX_MAX) {
        return js_to_property_key(js_property_index_key(index));
    }
    char key_buf[32];
    int key_len = snprintf(key_buf, sizeof(key_buf), "%lld", (long long)index);
    if (key_len < 0 || key_len >= (int)sizeof(key_buf)) return ItemError;
    return js_name_item(key_buf, (size_t)key_len);
}

static Item js_json_is_array(Item value, bool* out_is_array) {
    JS_ASSIGN_OR_RETURN(result, js_array_is_array(value));
    *out_is_array = it2b(result);
    return ItemNull;
}

static Item js_json_length_of_array_like(Item value, int64_t* out_len, const JsJsonStringifyOps* ops) {
    JS_ASSIGN_OR_RETURN(len_value, ops->values->get(value, "length"));
    JS_ASSIGN_OR_RETURN(num_value, ops->values->number(len_value));
    double length = it2d(num_value);
    *out_len = isnan(length) || length <= 0 ? 0 : length >= 9007199254740991.0 ?
        INT64_C(9007199254740991) : (int64_t)floor(length);
    return ItemNull;
}

static void js_stringify_indent(StrBuf* sb, String* gap, int depth) {
    if (!gap || !gap->len) return;
    strbuf_append_char(sb, '\n');
    for (int i = 0; i < depth; i++) strbuf_append_str_n(sb, gap->chars, gap->len);
}

// values and keys stay rooted through toJSON/replacer and recursive property reads.
static Item js_stringify_value(StrBuf* sb, Item value, Item replacer, Item replacer_array,
        String* gap, int depth, Item holder, Item key, void** visited, int visited_count,
        bool* out_wrote, const JsJsonStringifyOps* ops) {
    RootFrame roots(8);
    if (!roots.valid()) return ItemError;
    uint64_t home = 0;
    Rooted<Item> current(roots, lambda_item_adopt_scalar_home(value, &home)),
        function(roots, replacer), property_list(roots, replacer_array), owner(roots, holder),
        property(roots, key), keys(roots, ItemNull), child_key(roots, ItemNull), callback(roots, ItemNull);
    *out_wrote = false;
    if (ops->values->is_object(current.get()) || js_is_bigint_egress(current.get())) {
        callback.set(ops->values->get(current.get(), "toJSON"));
        if (item_is_error(callback.get())) return callback.get();
        if (ops->values->is_callable(callback.get())) {
            Item argument = property.get();
            current.set(lambda_item_adopt_scalar_home(ops->values->call(callback.get(), current.get(), &argument, 1), &home));
            if (item_is_error(current.get())) return current.get();
        }
    }
    if (ops->values->is_callable(function.get())) {
        Item args[] = {property.get(), current.get()};
        current.set(lambda_item_adopt_scalar_home(ops->values->call(function.get(), owner.get(), args, 2), &home));
        if (item_is_error(current.get())) return current.get();
    }
    Item payload = ops->unbox(current.get());
    TypeId wrapped = get_type_id(payload);
    if (wrapped == LMD_TYPE_INT || wrapped == LMD_TYPE_FLOAT)
        current.set(lambda_item_adopt_scalar_home(ops->values->number(current.get()), &home));
    else if (wrapped == LMD_TYPE_STRING) current.set(ops->string(current.get()));
    else if (wrapped == LMD_TYPE_BOOL || wrapped == LMD_TYPE_DECIMAL) current.set(payload);
    if (item_is_error(current.get())) return current.get();
    TypeId type = get_type_id(current.get());
    if (ops->raw) {
        callback.set(ops->raw(current.get()));
        if (item_is_error(callback.get())) return callback.get();
        if (get_type_id(callback.get()) == LMD_TYPE_STRING) {
            String* text = it2s(callback.get());
            strbuf_append_str_n(sb, text->chars, text->len);
            *out_wrote = true;
            return ItemNull;
        }
    }
    if (type == LMD_TYPE_UNDEFINED || js_is_symbol_item(current.get()) ||
            ops->values->is_callable(current.get())) return ItemNull;
    if (js_is_bigint_egress(current.get()))
        return ops->values->error(false, "Do not know how to serialize a BigInt");
    if (type == LMD_TYPE_NULL) strbuf_append_str(sb, "null");
    else if (type == LMD_TYPE_BOOL) strbuf_append_str(sb, it2b(current.get()) ? "true" : "false");
    else if (type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT) {
        double number = it2d(current.get());
        char text[64];
        if (!isfinite(number)) strbuf_append_str(sb, "null");
        else {
            lambda_finite_double_to_shortest(number, text, sizeof(text));
            strbuf_append_str(sb, text);
        }
    } else if (type == LMD_TYPE_STRING) {
        String* text = it2s(current.get());
        js_stringify_escape_string(sb, text->chars, text->len);
    } else if (ops->values->is_object(current.get())) {
        void* pointer = (void*)(uintptr_t)current.get().item;
        for (int i = 0; i < visited_count; i++)
            if (visited[i] == pointer) return ops->values->error(false, "Converting circular structure to JSON");
        if (depth >= JSON_STRINGIFY_MAX_DEPTH) return ops->values->error(true, "JSON nesting is too deep");
        visited[visited_count++] = pointer;
        JS_ASSIGN_OR_RETURN(brand, ops->is_array(current.get()));
        bool indexed = brand.item == ITEM_TRUE, first = true;
        int64_t length = 0;
        if (indexed) {
            JS_RETURN_IF_ERROR(js_json_length_of_array_like(current.get(), &length, ops));
        } else {
            keys.set(property_list.get().item != ITEM_NULL ? property_list.get() : ops->keys(current.get()));
            if (item_is_error(keys.get())) return keys.get();
            length = js_array_length(keys.get());
        }
        strbuf_append_char(sb, indexed ? '[' : '{');
        for (int64_t i = 0; i < length; i++) {
            child_key.set(indexed ? js_json_array_index_key(i) : js_elements_get(keys.get(), Item{.item = i2it(i)}));
            if (item_is_error(child_key.get())) return child_key.get();
            callback.set(ops->get(current.get(), child_key.get()));
            if (item_is_error(callback.get())) return callback.get();
            // roll back an omitted object member without allocating a buffer for every field.
            size_t previous = sb->length;
            if (!first) strbuf_append_char(sb, ',');
            js_stringify_indent(sb, gap, depth + 1);
            if (!indexed) {
                String* name = it2s(child_key.get());
                js_stringify_escape_string(sb, name->chars, name->len);
                strbuf_append_char(sb, ':');
                if (gap && gap->len) strbuf_append_char(sb, ' ');
            }
            bool wrote = false;
            JS_RETURN_IF_ERROR(js_stringify_value(sb, callback.get(), function.get(), property_list.get(),
                gap, depth + 1, current.get(), child_key.get(), visited, visited_count, &wrote, ops));
            if (!wrote && !indexed) {
                sb->length = previous;
                sb->str[previous] = 0;
            } else {
                if (!wrote) strbuf_append_str(sb, "null");
                first = false;
            }
        }
        if (!first) js_stringify_indent(sb, gap, depth);
        strbuf_append_char(sb, indexed ? ']' : '}');
    } else return ItemNull;
    *out_wrote = true;
    return ItemNull;
}

Item js_json_stringify_with_ops(Item value, Item replacer, Item space, const JsJsonStringifyOps* supplied) {
    static const JsJsonStringifyOps defaults = {
        &js_collection_default_ops, js_get_reference,
        [](Item value) {
            bool indexed = false;
            Item status = js_json_is_array(value, &indexed);
            return item_is_error(status) ? status : Item{.item = b2it(indexed)};
        },
        js_object_keys, js_to_string,
        [](Item value) {
            if (get_type_id(value) == LMD_TYPE_MAP) {
                JsClass kind = js_class_id(value);
                if (kind == JS_CLASS_NUMBER || kind == JS_CLASS_STRING || kind == JS_CLASS_BOOLEAN || kind == JS_CLASS_BIGINT) {
                    bool own = false;
                    Item payload = js_map_shape_lookup_ext(value.map, "__primitiveValue__", 18, &own);
                    if (own) return payload;
                }
            }
            return Item{.item = ITEM_JS_UNDEFINED};
        },
        js_new_object, js_create_data_property,
        [](Item value) {
            return js_json_is_raw_json_object(value) ? js_get_reference(value, js_name_item("rawJSON", 7)) :
                Item{.item = ITEM_JS_UNDEFINED};
        }
    };
    const JsJsonStringifyOps* ops = supplied ? supplied : &defaults;
    RootFrame roots(7);
    if (!roots.valid()) return ItemError;
    uint64_t home = 0, space_home = 0;
    Rooted<Item> input(roots, lambda_item_adopt_scalar_home(value, &home)), function(roots, replacer),
        spacing(roots, lambda_item_adopt_scalar_home(space, &space_home)), properties(roots, ItemNull),
        name(roots, ItemNull), owner(roots, ItemNull), gap(roots, ItemNull);
    // PropertyList processing precedes observable coercion of the space argument.
    if (!ops->values->is_callable(function.get())) {
        JS_ASSIGN_OR_RETURN(brand, ops->is_array(function.get()));
        if (brand.item == ITEM_TRUE) {
            int64_t length = 0;
            JS_RETURN_IF_ERROR(js_json_length_of_array_like(function.get(), &length, ops));
            properties.set(Item{.array = array_plain()});
            if (!properties.get().array) return ItemError;
            for (int64_t i = 0; i < length; i++) {
                name.set(js_json_array_index_key(i));
                if (item_is_error(name.get())) return name.get();
                name.set(ops->get(function.get(), name.get()));
                if (item_is_error(name.get())) return name.get();
                TypeId type = get_type_id(name.get());
                TypeId wrapped = get_type_id(ops->unbox(name.get()));
                if (type != LMD_TYPE_STRING && type != LMD_TYPE_INT && type != LMD_TYPE_FLOAT &&
                        wrapped != LMD_TYPE_STRING && wrapped != LMD_TYPE_INT && wrapped != LMD_TYPE_FLOAT) continue;
                name.set(ops->string(name.get()));
                if (item_is_error(name.get())) return name.get();
                String* text = it2s(name.get());
                bool duplicate = false;
                Array* list = properties.get().array;
                for (int64_t j = 0; j < list->length; j++) {
                    String* previous = it2s(list->items[j]);
                    if (previous->len == text->len && !memcmp(previous->chars, text->chars, text->len)) { duplicate = true; break; }
                }
                if (!duplicate) {
                    if (!array_reserve_append_slots(list, 1)) return ItemError;
                    array_push_verbatim(list, name.get());
                }
            }
        }
        function.set(ItemNull);
    }
    TypeId wrapped = get_type_id(ops->unbox(spacing.get()));
    if (wrapped == LMD_TYPE_INT || wrapped == LMD_TYPE_FLOAT) spacing.set(ops->values->number(spacing.get()));
    else if (wrapped == LMD_TYPE_STRING) spacing.set(ops->string(spacing.get()));
    if (item_is_error(spacing.get())) return spacing.get();
    TypeId space_type = get_type_id(spacing.get());
    if (space_type == LMD_TYPE_INT || space_type == LMD_TYPE_FLOAT) {
        double number = it2d(spacing.get());
        int count = isnan(number) || number <= 0 ? 0 : number >= 10 ? 10 : (int)number;
        gap.set(Item{.item = s2it(heap_create_name("          ", count))});
    } else if (space_type == LMD_TYPE_STRING) {
        gap.set(js_str_substring_utf16(spacing.get(), 0, 10));
        if (item_is_error(gap.get())) return gap.get();
    }
    owner.set(ops->object());
    if (item_is_error(owner.get())) return owner.get();
    name.set(ItemEmptyString);
    JS_RETURN_IF_ERROR(ops->create(owner.get(), name.get(), input.get()));
    StrBuf* buffer = strbuf_new();
    if (!buffer) return ItemError;
    void* visited[JSON_STRINGIFY_MAX_DEPTH];
    bool wrote = false;
    Item result = js_stringify_value(buffer, input.get(), function.get(), properties.get(),
        gap.get().item == ITEM_NULL ? NULL : it2s(gap.get()), 0, owner.get(), name.get(), visited, 0, &wrote, ops);
    if (!item_is_error(result)) {
        String* output = wrote ? heap_strcpy(buffer->str, buffer->length) : NULL;
        result = !wrote ? Item{.item = ITEM_JS_UNDEFINED} : output ? Item{.item = s2it(output)} : ItemError;
    }
    strbuf_free(buffer);
    return result;
}
extern "C" Item js_json_stringify_full(Item value, Item replacer, Item space) {
    return js_json_stringify_with_ops(value, replacer, space, NULL);
}
JS_FORWARD_ITEM(js_json_stringify, (Item value), js_json_stringify_full, (value, ItemNull, ItemNull))

// =============================================================================
// v12: encodeURIComponent / decodeURIComponent / atob / btoa
// =============================================================================

// helper: throw DOMException with InvalidCharacterError
static Item js_throw_domexception_invalid_char(const char* msg) {
    Item msg_item = js_name_item(msg, strlen(msg));
    Item name_item = js_name_item("InvalidCharacterError", 21);
    Item ex = js_domexception_new(msg_item, name_item);
    return js_throw_value(ex);
}

extern "C" Item js_string_from_latin1(const unsigned char* bytes, size_t length) {
    if (length > (SIZE_MAX - 1) / 2) return ItemError;
    lam::Temp<char> text = lam::temp_array<char>(length * 2 + 1, MEM_CAT_JS_RUNTIME);
    if (!text) return ItemError;
    size_t written = 0;
    for (size_t i = 0; i < length; i++) {
        char encoded[4];
        size_t size = utf8_encode(bytes[i], encoded);
        memcpy(text.get() + written, encoded, size);
        written += size;
    }
    return (Item){.item = s2it(heap_create_name(text.get(), written))};
}

extern "C" Item js_atob(Item str_item) {
    RootFrame roots(1);
    Rooted<Item> text(roots, js_to_string(str_item));
    JS_RETURN_IF_ERROR(text.get());
    String* s = it2s(text.get());
    if (!s || s->len == 0) return ItemEmptyString;

    const char* src = s->chars;
    int src_len = s->len;

    // Step 1: remove ASCII whitespace from data
    char* cleaned = (char*)mem_alloc(src_len + 1, MEM_CAT_JS_RUNTIME);
    if (!cleaned) return ItemEmptyString;
    int clen = 0;
    for (int i = 0; i < src_len; i++) {
        unsigned char c = (unsigned char)src[i];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f') continue;
        cleaned[clen++] = (char)c;
    }

    // Step 2: if length % 4 == 0, remove 1-2 trailing '='
    if (clen % 4 == 0) {
        if (clen > 0 && cleaned[clen - 1] == '=') clen--;
        if (clen > 0 && cleaned[clen - 1] == '=') clen--;
    }

    // HTML ignores only ASCII whitespace; the shared decoder also accepts VT.
    for (int i = 0; i < clen; i++) {
        unsigned char c = (unsigned char)cleaned[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '+' || c == '/') continue;
        mem_free(cleaned);
        return js_throw_domexception_invalid_char("Invalid character");
    }

    // Step 3: if length % 4 == 1, throw InvalidCharacterError
    if (clen % 4 == 1) {
        mem_free(cleaned);
        return js_throw_domexception_invalid_char("Invalid character");
    }

    size_t out_len = 0;
    uint8_t* decoded = clen == 0 ? NULL :
        base64_decode_variant(cleaned, (size_t)clen, &out_len, BASE64_STD);
    if (clen != 0 && !decoded) {
        mem_free(cleaned);
        return js_throw_domexception_invalid_char("Invalid character");
    }

    // decoded bytes are Latin1 code units, even when they resemble valid UTF-8.
    Item result = js_string_from_latin1(decoded, out_len);
    if (decoded) mem_free(decoded);
    mem_free(cleaned);
    return result;
}

extern "C" Item js_btoa(Item str_item) {
    RootFrame roots(1);
    Rooted<Item> text(roots, js_to_string(str_item));
    JS_RETURN_IF_ERROR(text.get());
    String* s = it2s(text.get());
    if (!s || s->len == 0) return ItemEmptyString;

    // btoa encodes Latin1 units rather than their internal UTF-8 storage bytes.
    lam::Temp<uint8_t> bytes = lam::temp_array<uint8_t>(s->len, MEM_CAT_JS_RUNTIME);
    if (!bytes) return ItemError;
    Utf16Iterator iterator = {(const unsigned char*)s->chars, (int64_t)s->len, 0, -1};
    uint16_t unit;
    size_t src_len = 0;
    while (utf16_iterator_next(&iterator, &unit)) {
        if (unit > 255) {
            return js_throw_domexception_invalid_char(
                "The string to be encoded contains characters outside of the Latin1 range.");
        }
        bytes.get()[src_len++] = (uint8_t)unit;
    }
    size_t out_len = base64_encoded_len((size_t)src_len, BASE64_STD);
    char* buf = (char*)mem_alloc(out_len + 1, MEM_CAT_JS_RUNTIME);
    if (!buf) return ItemEmptyString;

    size_t out = base64_encode(bytes.get(), src_len, buf, BASE64_STD);

    String* result = heap_create_name(buf, (int)out);
    mem_free(buf);
    return (Item){.item = s2it(result)};
}

// ES spec: encodeURI/encodeURIComponent must throw URIError for lone surrogates.
// In CESU-8 (how Lambda stores JS strings), surrogates appear as:
//   High surrogates U+D800-U+DBFF: ED A0 80 - ED AF BF
//   Low surrogates  U+DC00-U+DFFF: ED B0 80 - ED BF BF
// A valid pair is high followed immediately by low. Anything else is lone.
static bool js_has_lone_surrogate(const char* s, int len) {
    for (int i = 0; i < len; ) {
        unsigned char c = (unsigned char)s[i];
        if (c == 0xED && i + 2 < len) {
            unsigned char b1 = (unsigned char)s[i + 1];
            if (b1 >= 0xA0 && b1 <= 0xAF) {
                // high surrogate — check for following low surrogate
                if (i + 5 < len && (unsigned char)s[i + 3] == 0xED) {
                    unsigned char nb1 = (unsigned char)s[i + 4];
                    if (nb1 >= 0xB0 && nb1 <= 0xBF) {
                        i += 6; // valid pair, skip both
                        continue;
                    }
                }
                return true; // lone high surrogate
            } else if (b1 >= 0xB0 && b1 <= 0xBF) {
                return true; // lone low surrogate (not preceded by high)
            }
            i += 3; // non-surrogate ED sequence
        } else if (c >= 0xF0) { i += 4; }
        else if (c >= 0xE0) { i += 3; }
        else if (c >= 0xC0) { i += 2; }
        else { i += 1; }
    }
    return false;
}

// Percent-encode / decode straight into a stack buffer where the string fits.
// The byte-level rules (keep sets, %XX emission, strict UTF-8 validation) live
// in lib/url.c; what stays here is Item/String boxing and the identity
// short-circuit, which only the JS value model can express.
#define JS_URI_DECODE_STACK_BYTES 512
#define JS_URI_ENCODE_STACK_BYTES 768

// Decode into `result`. Returns false only when the input is malformed, which
// is the caller's cue to raise URIError — there is no second decoder to retry
// with, so a rejected string is parsed exactly once.
static bool js_uri_decode_to_item(String* s, bool component, Item* result) {
    if (!s || s->len <= 0) return false;
    char stack_buf[JS_URI_DECODE_STACK_BYTES];
    char* out = stack_buf;
    bool heap_out = false;
    // percent-decoding never grows its input, so s->len bytes always suffice
    if ((size_t)s->len > sizeof(stack_buf)) {
        out = (char*)mem_alloc((size_t)s->len + 1, MEM_CAT_TEMP);
        if (!out) return false;
        heap_out = true;
    }
    size_t out_len = 0;
    bool ok = url_decode_strict(s->chars, (size_t)s->len, component, out, &out_len);
    if (ok) {
        // Decoded URI text is value data and may contain non-ASCII UTF-8.
        *result = js_make_small_string(out, (int)out_len,
            str_is_ascii(out, out_len));
    }
    if (heap_out) mem_free(out);
    return ok;
}

// Encode cannot fail: the lone-surrogate URIError check runs before this.
static Item js_uri_encode_to_item(Item str_val, String* s, bool component) {
    const uint8_t* keep = component ? URL_KEEP_COMPONENT : URL_KEEP_URI;
    bool changed = false;
    size_t out_len = url_encode_measure(s->chars, (size_t)s->len, keep, false, &changed);
    // nothing needed escaping: hand back the original immutable string uncopied
    if (!changed) return str_val;

    char stack_buf[JS_URI_ENCODE_STACK_BYTES];
    char* out = stack_buf;
    bool heap_out = false;
    if (out_len > sizeof(stack_buf)) {
        out = (char*)mem_alloc(out_len + 1, MEM_CAT_TEMP);
        // parity with the previous allocating encoder, which also degraded to ""
        if (!out) return ItemEmptyString;
        heap_out = true;
    }
    size_t j = url_encode_write(s->chars, (size_t)s->len, keep, false, out);
    // URI output is ASCII value data, not a structural name. Interning every
    // distinct result retained exhaustive-call intermediates for the batch.
    Item encoded = js_make_small_string(out, (int)j, true);
    if (heap_out) mem_free(out);
    return encoded;
}

static bool js_uri_try_decode_four_byte_cp(String* s, uint32_t* cp_out) {
    if (!s || s->len != 12) return false;
    if (s->chars[0] != '%' || s->chars[3] != '%' ||
        s->chars[6] != '%' || s->chars[9] != '%') return false;

#define JS_URI_FAST_HEX_VALUE(ch) \
    (((ch) >= '0' && (ch) <= '9') ? ((ch) - '0') : \
    (((ch) >= 'A' && (ch) <= 'F') ? ((ch) - 'A' + 10) : \
    (((ch) >= 'a' && (ch) <= 'f') ? ((ch) - 'a' + 10) : -1)))

    int b0_high = JS_URI_FAST_HEX_VALUE(s->chars[1]);
    int b0_low = JS_URI_FAST_HEX_VALUE(s->chars[2]);
    int b1_high = JS_URI_FAST_HEX_VALUE(s->chars[4]);
    int b1_low = JS_URI_FAST_HEX_VALUE(s->chars[5]);
    int b2_high = JS_URI_FAST_HEX_VALUE(s->chars[7]);
    int b2_low = JS_URI_FAST_HEX_VALUE(s->chars[8]);
    int b3_high = JS_URI_FAST_HEX_VALUE(s->chars[10]);
    int b3_low = JS_URI_FAST_HEX_VALUE(s->chars[11]);
    if ((b0_high | b0_low | b1_high | b1_low | b2_high | b2_low | b3_high | b3_low) < 0) return false;
    unsigned int byte0 = (unsigned int)((b0_high << 4) | b0_low);
    unsigned int byte1 = (unsigned int)((b1_high << 4) | b1_low);
    unsigned int byte2 = (unsigned int)((b2_high << 4) | b2_low);
    unsigned int byte3 = (unsigned int)((b3_high << 4) | b3_low);

#undef JS_URI_FAST_HEX_VALUE

    if (byte0 < 0xF0 || byte0 > 0xF4) return false;
    if ((byte1 & 0xC0) != 0x80 || (byte2 & 0xC0) != 0x80 || (byte3 & 0xC0) != 0x80) {
        return false;
    }
    unsigned int cp = ((byte0 & 0x07) << 18) | ((byte1 & 0x3F) << 12) |
                      ((byte2 & 0x3F) << 6) | (byte3 & 0x3F);
    if (cp < 0x10000 || cp > 0x10FFFF) return false;
    *cp_out = (uint32_t)cp;
    return true;
}

static bool js_uri_try_decode_four_byte_escape(String* s, Item* result) {
    uint32_t cp = 0;
    if (!js_uri_try_decode_four_byte_cp(s, &cp)) return false;
    *result = js_uri_make_four_byte_string_from_cp(cp);
    return true;
}

static Item js_uri_make_four_byte_string_from_cp(uint32_t cp) {
    int b0 = 0xF0 | (int)(cp >> 18);
    int b1 = 0x80 | (int)((cp >> 12) & 0x3F);
    int b2 = 0x80 | (int)((cp >> 6) & 0x3F);
    int b3 = 0x80 | (int)(cp & 0x3F);
    char decoded[4];
    decoded[0] = (char)b0;
    decoded[1] = (char)b1;
    decoded[2] = (char)b2;
    decoded[3] = (char)b3;
    Item result = js_uri_make_four_byte_string(decoded);
    if (js_global_string_caches_ensure_roots()) {
        g_uri_last_four_byte_string = result;
        g_uri_last_four_byte_cp = cp;
        g_uri_last_four_byte_epoch = js_get_heap_epoch();
    }
    return result;
}

Item js_uri_transform_string(Item text, bool component, bool decode,
        Item (*malformed)(const char*)) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> source(roots, text);
    String* s = it2s(source.get());
    if (!decode) {
        if (!s || s->len == 0) return ItemEmptyString;
        if (js_has_lone_surrogate(s->chars, s->len))
            return malformed ? malformed("URI malformed") : js_throw_named_error_text("URIError", "URI malformed");
        return js_uri_encode_to_item(source.get(), s, component);
    }
    bool cache_rooted = js_global_string_caches_ensure_roots();
    if (!s || s->len == 0) return ItemEmptyString;
    if (!js_string_has_percent(s)) return source.get();
    int64_t cached_cp = js_string_last_four_byte_uri_escape_cp(source.get());
    if (cached_cp >= 0) return js_uri_make_four_byte_string_from_cp((uint32_t)cached_cp);
    Item decoded_result = ItemNull;
    if (js_uri_try_decode_four_byte_escape(s, &decoded_result)) return decoded_result;
    if (js_uri_decode_to_item(s, component, &decoded_result)) return decoded_result;

    // the decode core already rejected this string; malformed input reaches the
    // URIError path without a second parse by a fallback decoder
    if (malformed) return malformed("URI malformed");
    if (!cache_rooted) return js_throw_named_error_text("URIError", "URI malformed");
    // only the default LJS path owns these realm cache slots.
    Item* error_cache = component ? &js_decode_uri_component_error : &js_decode_uri_error;
    uint64_t* error_epoch = component ? &js_decode_uri_component_error_epoch : &js_decode_uri_error_epoch;
    bool cache_hit = error_cache->item &&
        *error_epoch == js_get_heap_epoch();
    js_opt_trace_record(cache_hit ? JS_OPT_URI_ERROR_CACHE_HIT :
        JS_OPT_URI_ERROR_CACHE_MISS, JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
    // Cache URIError object per-epoch to avoid expensive error creation
    // in hot loops (e.g., test262 tests that iterate 65000+ code points).
    if (!cache_hit) {
        // D6.3.3: the canonical constructor roots name and message across
        // both allocations; two local heap_create_name calls did not.
        *error_cache = js_new_named_error("URIError", "URI malformed");
        *error_epoch = js_get_heap_epoch();
    }
    return js_throw_value(*error_cache);
}
// ToString belongs to the frontend; never inspect an abrupt completion as a String.
static Item js_uri_common(Item value, bool component, bool decode) {
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> text(roots, value);
    text.set(js_to_string(text.get()));
    if (item_is_error(text.get())) return text.get();
    return js_uri_transform_string(text.get(), component, decode, NULL);
}
JS_FORWARD_ITEM(js_encodeURIComponent, (Item value), js_uri_common, (value, true, false))
JS_FORWARD_ITEM(js_decodeURIComponent, (Item value), js_uri_common, (value, true, true))
JS_FORWARD_ITEM(js_encodeURI, (Item value), js_uri_common, (value, false, false))
JS_FORWARD_ITEM(js_decodeURI, (Item value), js_uri_common, (value, false, true))

// =============================================================================
// unescape(string) — legacy percent-decoding (%XX and %uXXXX)
// =============================================================================

extern "C" Item js_unescape(Item str_item) {
    Item str_val = js_to_string(str_item);
    // ToString is observable and may throw from user coercion; do not turn its
    // ERROR Item into the empty result below.
    if (item_is_error(str_val)) return str_val;
    String* s = it2s(str_val);
    if (!s || s->len == 0) return ItemEmptyString;

    const char* src = s->chars;
    int src_len = s->len;

    // allocate output buffer (worst case: all %XX with values >= 0x80 → 2 bytes each,
    // but that's still ≤ src_len since 3 input bytes → 2 output bytes)
    char* buf = (char*)mem_alloc(src_len * 2 + 1, MEM_CAT_JS_RUNTIME);
    if (!buf) return ItemEmptyString;

    int out = 0;
    int i = 0;
    while (i < src_len) {
        if (src[i] == '%' && i + 2 < src_len) {
            if (src[i + 1] == 'u' && i + 5 < src_len) {
                // %uXXXX
                int d0 = str_hex_val(src[i + 2]);
                int d1 = str_hex_val(src[i + 3]);
                int d2 = str_hex_val(src[i + 4]);
                int d3 = str_hex_val(src[i + 5]);
                if (d0 >= 0 && d1 >= 0 && d2 >= 0 && d3 >= 0) {
                    int cp = (d0 << 12) | (d1 << 8) | (d2 << 4) | d3;
                    if (cp <= 0x7F) {
                        buf[out++] = (char)cp;
                    } else if (cp <= 0x7FF) {
                        buf[out++] = (char)(0xC0 | (cp >> 6));
                        buf[out++] = (char)(0x80 | (cp & 0x3F));
                    } else {
                        buf[out++] = (char)(0xE0 | (cp >> 12));
                        buf[out++] = (char)(0x80 | ((cp >> 6) & 0x3F));
                        buf[out++] = (char)(0x80 | (cp & 0x3F));
                    }
                    i += 6;
                    continue;
                }
            }
            // %XX
            int d0 = str_hex_val(src[i + 1]);
            int d1 = str_hex_val(src[i + 2]);
            if (d0 >= 0 && d1 >= 0) {
                int cp = (d0 << 4) | d1;
                if (cp <= 0x7F) {
                    buf[out++] = (char)cp;
                } else {
                    // UTF-8 encode values 0x80-0xFF as 2-byte sequences
                    buf[out++] = (char)(0xC0 | (cp >> 6));
                    buf[out++] = (char)(0x80 | (cp & 0x3F));
                }
                i += 3;
                continue;
            }
        }
        buf[out++] = src[i++];
    }

    String* result = heap_create_name(buf, out);
    mem_free(buf);
    return (Item){.item = s2it(result)};
}

// =============================================================================
// escape(string) — legacy percent-encoding (%XX and %uXXXX)
// Characters NOT escaped: A-Z a-z 0-9 @ * _ + - . /
// =============================================================================

static bool js_escape_is_passthrough(unsigned char c) {
    if (c >= 'A' && c <= 'Z') return true;
    if (c >= 'a' && c <= 'z') return true;
    if (c >= '0' && c <= '9') return true;
    // @*_+-./
    return c == '@' || c == '*' || c == '_' || c == '+' || c == '-' || c == '.' || c == '/';
}

extern "C" Item js_escape(Item str_item) {
    Item str_val = js_to_string(str_item);
    // ToString is observable and may throw from user coercion; preserve that
    // abrupt completion instead of treating the failed value as an empty string.
    if (item_is_error(str_val)) return str_val;
    String* s = it2s(str_val);
    if (!s || s->len == 0) return ItemEmptyString;

    const char* src = s->chars;
    int src_len = s->len;

    // worst case: every char becomes %uXXXX (6 bytes per input byte)
    char* buf = (char*)mem_alloc(src_len * 6 + 1, MEM_CAT_JS_RUNTIME);
    if (!buf) return ItemEmptyString;

    static const char hex[] = "0123456789ABCDEF";
    int out = 0;
    int i = 0;
    while (i < src_len) {
        unsigned char c = (unsigned char)src[i];

        if (js_escape_is_passthrough(c)) {
            buf[out++] = (char)c;
            i++;
            continue;
        }

        // decode UTF-8 codepoint
        uint32_t cp;
        int bytes;
        if (c < 0x80) {
            cp = c; bytes = 1;
        } else if ((c & 0xE0) == 0xC0 && i + 1 < src_len) {
            cp = (c & 0x1F) << 6 | ((unsigned char)src[i+1] & 0x3F);
            bytes = 2;
        } else if ((c & 0xF0) == 0xE0 && i + 2 < src_len) {
            cp = (c & 0x0F) << 12 | ((unsigned char)src[i+1] & 0x3F) << 6 | ((unsigned char)src[i+2] & 0x3F);
            bytes = 3;
        } else if ((c & 0xF8) == 0xF0 && i + 3 < src_len) {
            // surrogate pair for codepoints above 0xFFFF
            cp = (c & 0x07) << 18 | ((unsigned char)src[i+1] & 0x3F) << 12 | ((unsigned char)src[i+2] & 0x3F) << 6 | ((unsigned char)src[i+3] & 0x3F);
            bytes = 4;
        } else {
            cp = c; bytes = 1;
        }

        if (cp > 0xFFFF) {
            // encode as surrogate pair: %uD800-style
            uint16_t units[2];
            utf16_encode(cp, units);
            buf[out++] = '%'; buf[out++] = 'u';
            buf[out++] = hex[(units[0] >> 12) & 0xF]; buf[out++] = hex[(units[0] >> 8) & 0xF];
            buf[out++] = hex[(units[0] >> 4) & 0xF]; buf[out++] = hex[units[0] & 0xF];
            buf[out++] = '%'; buf[out++] = 'u';
            buf[out++] = hex[(units[1] >> 12) & 0xF]; buf[out++] = hex[(units[1] >> 8) & 0xF];
            buf[out++] = hex[(units[1] >> 4) & 0xF]; buf[out++] = hex[units[1] & 0xF];
        } else if (cp > 0xFF) {
            // %uXXXX
            buf[out++] = '%'; buf[out++] = 'u';
            buf[out++] = hex[(cp >> 12) & 0xF]; buf[out++] = hex[(cp >> 8) & 0xF];
            buf[out++] = hex[(cp >> 4) & 0xF]; buf[out++] = hex[cp & 0xF];
        } else {
            // %XX
            buf[out++] = '%';
            buf[out++] = hex[(cp >> 4) & 0xF];
            buf[out++] = hex[cp & 0xF];
        }
        i += bytes;
    }

    String* result = heap_create_name(buf, out);
    mem_free(buf);
    return (Item){.item = s2it(result)};
}

// =============================================================================
// v12: globalThis
// =============================================================================

// Global object identity and every global binding row use the one realm-owned
// RootVector. Their public paths remain owner-thread direct loads/stores.
#define js_global_environment_state (js_global_environment_current())
#define js_global_this_obj (js_global_environment_slot(js_global_environment_state, \
    JS_GLOBAL_ENV_GLOBAL_THIS))
#define js_window_event_value (js_global_environment_slot(js_global_environment_state, \
    JS_GLOBAL_ENV_WINDOW_EVENT))
#define js_window_event_intercept_enabled \
    (js_global_environment_state->window_event_intercept_enabled)

static bool js_global_bindings_ensure_roots() {
    return js_active_runtime_state &&
        js_global_environment_ensure(js_global_environment_state);
}

static bool js_key_is_event_name(Item key) {
    if (get_type_id(key) != LMD_TYPE_STRING) return false;
    String* s = it2s(key);
    return s && s->len == 5 && strncmp(s->chars, "event", 5) == 0;
}

static void js_window_event_ensure_rooted() {
    js_global_bindings_ensure_roots();
}

// native DOM hit-testing can build JS-shaped objects outside an eval frame;
// window.event interception has no meaning until the owning runtime is bound.
JS_FORWARD_EXPRESSION(int, js_is_window_event_global_property, (Item object, Item key),
    js_active_runtime_state && js_window_event_intercept_enabled &&
        js_global_this_obj.item != 0 && object.item == js_global_this_obj.item &&
        js_key_is_event_name(key))
JS_FORWARD_EXPRESSION(int, js_is_global_this_object_value, (Item object),
    js_active_runtime_state && (js_runtime_state.formal_mir_owner
        ? object.item == mvp_lmd_dynamic_global_this(NULL, false).item
        : js_global_this_obj.item != 0 && object.item == js_global_this_obj.item))

extern "C" Item js_get_window_event_global_value(void) {
    js_window_event_ensure_rooted();
    return js_window_event_value.item == 0 ? make_js_undefined() : js_window_event_value;
}

extern "C" void js_set_window_event_global_value(Item value) {
    js_window_event_ensure_rooted();
    js_window_event_value = value;
}

static void js_reset_existing_root_slot(RootVector* roots, int64_t index, Item value) {
    // D6.4.2: teardown observes the retired heap generation without publishing roots.
    Item* slot = root_vector_at(roots, index);
    if (slot) *slot = value;
}

static void js_global_var_define_cache_reset() {
    if (!js_global_environment_state) return;
    js_global_environment_remove_kind(js_global_environment_state,
        JS_GLOBAL_BINDING_OBJECT_VAR);
    js_global_environment_state->object_var_epoch = 0;
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_OBJECT_VAR_GLOBAL, ItemNull);
}

/**
 * Reset globalThis for batch mode. Forces re-creation on next access
 * so element IDs and variables from previous files don't leak.
 */
extern "C" void js_globals_batch_reset() {
    if (!js_active_runtime_state) return;
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_GLOBAL_THIS, (Item){0});
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_WINDOW_EVENT, make_js_undefined());
    js_window_event_intercept_enabled = false;
    js_global_environment_clear_bindings(js_global_environment_state);
    // Partial batch resets retain the heap but recreate realm builtins; clear
    // string-cache Items so no fast path retains an old realm graph.
    js_runtime_state.string_caches->last_four_byte_escape = (Item){0};
    memset(js_runtime_state.string_caches->percent_prefixes, 0,
           sizeof(js_runtime_state.string_caches->percent_prefixes));
    memset(js_runtime_state.string_caches->percent_bytes, 0,
           sizeof(js_runtime_state.string_caches->percent_bytes));
    js_runtime_state.string_caches->uri_last_four_byte_string = (Item){0};
    js_runtime_state.string_caches->last_from_char_code_string = (Item){0};
    js_runtime_state.string_caches->decode_uri_component_error = (Item){0};
    js_runtime_state.string_caches->decode_uri_error = (Item){0};
    memset(js_runtime_state.string_caches->ascii_chars, 0,
           sizeof(js_runtime_state.string_caches->ascii_chars));
    memset(js_runtime_state.string_caches->test262_percent_hex, 0,
           sizeof(js_runtime_state.string_caches->test262_percent_hex));
    js_runtime_state.string_caches->test262_cached_percent_left = (Item){0};
    memset(js_runtime_state.string_caches->ascii_substrings, 0,
           sizeof(js_runtime_state.string_caches->ascii_substrings));
    memset(js_runtime_state.string_caches->ascii_substring_hashes, 0,
           sizeof(js_runtime_state.string_caches->ascii_substring_hashes));
    js_runtime_state.string_caches->last_four_byte_cp = 0;
    js_runtime_state.string_caches->last_four_byte_epoch = 0;
    js_runtime_state.string_caches->uri_last_four_byte_epoch = 0;
    js_runtime_state.string_caches->last_from_char_code_cp = -1;
    js_runtime_state.string_caches->last_from_char_code_epoch = 0;
    js_runtime_state.string_caches->ascii_chars_epoch = ~0ULL;
    js_runtime_state.string_caches->decode_uri_component_error_epoch = 0;
    js_runtime_state.string_caches->decode_uri_error_epoch = 0;
    js_global_var_define_cache_reset();
    // reset constructor cache (function objects from old pool)
    extern void js_ctor_cache_reset();
    js_ctor_cache_reset();
    // reset global builtin function cache (JsFunction* in old pool)
    extern void js_global_builtin_fn_cache_reset();
    js_global_builtin_fn_cache_reset();
    // reset process.argv cache and process object
    js_process_argv_items = (Item){.item = ITEM_NULL};
    js_process_exec_argv_items = (Item){.item = ITEM_NULL};
    js_process_object = (Item){.item = ITEM_NULL};
    js_permission_reset();
    // Preserve immutable CLI bootstrap inputs across realm teardown. Clearing
    // them here made a newly created process object lose its script arguments.
    // reset with-statement scope stack — stale Items become dangling after heap reset
    extern void js_with_batch_reset(void);
    js_with_batch_reset();
    // reset GeneratorFunction.prototype caches — objects live in old heap after reset
    Item* generator_proto = js_realm_slot_existing(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_GENERATOR_FUNCTION_PROTOTYPE);
    Item* async_generator_proto = js_realm_slot_existing(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_ASYNC_GENERATOR_FUNCTION_PROTOTYPE);
    Item* async_proto = js_realm_slot_existing(&js_runtime_state.realm_slots,
        JS_REALM_SLOT_ASYNC_FUNCTION_PROTOTYPE);
    if (generator_proto) *generator_proto = (Item){0};
    if (async_generator_proto) *async_generator_proto = (Item){0};
    if (async_proto) *async_proto = (Item){0};
    const JsRealmSlotId constructors[] = {JS_REALM_SLOT_GENERATOR_FUNCTION_CONSTRUCTOR,
        JS_REALM_SLOT_ASYNC_GENERATOR_FUNCTION_CONSTRUCTOR, JS_REALM_SLOT_ASYNC_FUNCTION_CONSTRUCTOR};
    for (JsRealmSlotId id : constructors) {
        Item* slot = js_realm_slot_existing(&js_runtime_state.realm_slots, id);
        if (slot) *slot = (Item){0};
    }
}

// cumulative thread-local timing survives nested eval resetting phase counters.
static __thread uint64_t js_realm_init_us = 0;

extern "C" uint64_t js_realm_init_time_us(void) {
    return js_realm_init_us;
}

extern "C" Item js_get_global_this() {
    // public host reads must observe the same global as compiled Scripts.
    if (js_runtime_state.formal_mir_owner)
        return mvp_lmd_dynamic_global_this(NULL);
    if (js_global_this_obj.item == 0) {
        uint64_t realm_start = time_now_us();
        if (!js_global_bindings_ensure_roots()) return ItemNull;
        js_global_this_obj = js_new_object();
        // populate standard globals
        // realm birth defines own slots; ordinary Set would traverse and materialize prototypes.
        js_define_own_key_storage(js_global_this_obj, js_name_item("undefined"), make_js_undefined());
        js_define_own_key_storage(js_global_this_obj, js_name_item("NaN"), push_d(NAN));
        js_define_own_key_storage(js_global_this_obj, js_name_item("Infinity"), push_d(INFINITY));

        // ES spec: NaN, Infinity, undefined are non-writable, non-enumerable, non-configurable
        static const char* ro_globals[] = {"NaN", "Infinity", "undefined", NULL};
        for (int i = 0; ro_globals[i]; i++) {
            int nlen = (int)strlen(ro_globals[i]);
            Item key = js_name_item(ro_globals[i], nlen);
            js_mark_non_enumerable(js_global_this_obj, key);
            js_mark_non_writable(js_global_this_obj, key);
            js_mark_non_configurable(js_global_this_obj, key);
        }

        // the catalog owns callable names shared by registration and MIR lookup.
        for (int i = 0; i < js_builtin_global_count(); i++) {
            const JsBuiltinGlobalSpec* spec = js_builtin_global_at(i);
            if (!spec || (spec->kind != JS_BUILTIN_GLOBAL_CONSTRUCTOR &&
                    spec->kind != JS_BUILTIN_GLOBAL_FUNCTION) ||
                !(spec->flags & JS_BUILTIN_GLOBAL_INSTALL)) continue;
            Item name_item = js_name_item(spec->name, spec->len);
            // the ordinary own slot preserves reflection/deletion semantics;
            // its callable graph is built only when the value is observed.
            js_define_own_key_storage(js_global_this_obj, name_item,
                (Item){.item = ITEM_JS_LAZY_GLOBAL_SENTINEL});
            if (spec->flags & JS_BUILTIN_GLOBAL_NON_ENUMERABLE) {
                js_mark_non_enumerable(js_global_this_obj, name_item);
            }
        }
        // Node compatibility namespaces are ordinary own data slots, but their
        // large method graphs are built only when read. Tune4 requires this
        // whole-object transaction when eager real properties exceed the realm
        // startup budget (D7.2.2).
        js_install_host_namespace_slots(js_global_this_obj, js_define_host_namespace_slot, false);
        // ES spec: all standard global properties are non-enumerable
        js_mark_all_non_enumerable(js_global_this_obj);
        js_window_event_value = make_js_undefined();
        js_window_event_ensure_rooted();
        js_window_event_intercept_enabled = true;
        js_realm_init_us += time_now_us() - realm_start;
    }
    return js_global_this_obj;
}

extern "C" Item js_vm_swap_global_this(Item next_global) {
    Item previous = js_get_global_this();
    TypeId type = get_type_id(next_global);
    if (type == LMD_TYPE_MAP || type == LMD_TYPE_VMAP) {
        js_global_this_obj = next_global;
        js_global_var_define_cache_reset();
    }
    return previous;
}

// ============================================================================
// With-scope stack for 'with' statement support
// ============================================================================
#define js_with_head (js_runtime_state.with_head)
#define js_with_stack_depth (js_with_head ? js_with_head->base_depth + js_with_head->count : 0)
#define js_with_stack_at(i) js_with_scope_at((int)(i))
#define js_last_with_binding_scope (js_with_head->base[js_with_head->count])
#define js_last_with_binding_key (js_with_head->base[js_with_head->count + 1])
#define js_last_with_binding_valid (js_runtime_state.with_memo_valid)

// Absolute index into the chain, innermost first. One frame per open `with`
// plus at most one borrowed frame for the inherited chain, so this walk is
// shorter than the property probe every caller performs on the result.
static Item js_with_scope_at(int index) {
    for (JsWithFrame* frame = js_with_head; frame; frame = frame->parent) {
        if (index >= frame->base_depth) {
            int offset = index - frame->base_depth;
            return offset < frame->count ? frame->base[offset] : ItemNull;
        }
    }
    return ItemNull;
}

// JSCU44: the pusher owns the storage -- a generated function's `with` frame
// suffix, or a native RootSpan -- so a frame only ever releases its own POD
// record. The slot is nulled first: it stays inside the pusher's published root
// range after the scope closes, and must not retain a dead scope object.


// The memo lives in the head frame, so it is available exactly when a chain is.
static inline bool js_with_memo_ready(void) {
    return js_with_head != NULL;
}

static Item js_throw_binding_reference_error(Item key);

static bool js_with_binding_key_same(Item a, Item b) {
    if (a.item == b.item) return true;
    if (get_type_id(a) != LMD_TYPE_STRING || get_type_id(b) != LMD_TYPE_STRING) return false;
    String* sa = it2s(a);
    String* sb = it2s(b);
    if (!sa || !sb || sa->len != sb->len) return false;
    return memcmp(sa->chars, sb->chars, sa->len) == 0;
}

static bool js_with_scope_is_object(Item value) {
    TypeId type = get_type_id(value);
    return type == LMD_TYPE_MAP || js_is_js_array(value) ||
           type == LMD_TYPE_FUNC || type == LMD_TYPE_ELEMENT ||
           is_virtual_container_type_id(type);
}

// hosted eval shares the scope chain; its object operations retain its realm.
static Item js_with_property(Item object, Item key, Item value, int operation, bool strict = false) {
    if (js_interp_host) return js_interp_host->property(js_interp_host->state,
        object, key, value, operation, strict, object);
    switch (operation) {
    case JS_INTERP_HOST_HAS: return js_in(key, object);
    case JS_INTERP_HOST_GET: return js_get_key_default(object, key);
    case JS_INTERP_HOST_SET: return js_set_key_policy(object, key, value, strict);
    case JS_INTERP_HOST_DELETE: return js_delete_property(object, key);
    default: return ItemError;
    }
}

// Unlink without touching the pushers' storage. This runs at a script boundary
// where the chain should already be empty, and at a fault landing where the
// recovery checkpoint has rewound past those frames entirely.
extern "C" void js_with_chain_reset(void) {
    while (js_with_head) {
        JsWithFrame* frame = js_with_head;
        js_with_head = frame->parent;
        if (frame->owns_record) mem_free(frame);
    }
    js_last_with_binding_valid = false;
}

extern "C" void js_with_batch_reset(void) {
    js_with_chain_reset();
}

// `slot` is a root cell owned by the caller and live for the scope's whole
// extent. Returns the *coerced* scope, not the operand: `with (5)` wraps once,
// and a re-push on resume must restore that wrapper rather than make another.


// A borrowed frame is the activation's base, installed by its caller; only the
// installer may unlink it.




// Closures and suspensions both snapshot the object list: the chain structure
// is immutable once created, and the scope objects are shared by reference.
extern "C" Item* js_with_capture_stack(int* out_depth) {
    int depth = js_with_stack_depth;
    if (out_depth) *out_depth = depth;
    if (depth <= 0) return NULL;
    Item* captured = js_alloc_env(js_with_frame_slots(depth));
    // async cleanup can create handlers after the input pool stops accepting
    // allocations; a missing capture is safer than dereferencing null storage.
    if (!captured) {
        if (out_depth) *out_depth = 0;
        return NULL;
    }
    for (int i = 0; i < depth; i++) captured[i] = js_with_scope_at(i);
    return captured;
}

// JSCU44: an activation resolves names against exactly its own captured chain.
// The caller's frames stay linked below the saved head and are unreachable
// while the callee runs, so no copy is needed in either direction.
extern "C" JsWithFrame* js_with_activation_enter(Item* captured, int depth,
        JsWithFrame* storage) {
    JsWithFrame* previous = js_with_head;
    if (captured && depth > 0 && storage) {
        storage->base = captured;
        storage->count = depth;
        storage->base_depth = 0;
        storage->owns_record = false;
        storage->parent = NULL;
        js_with_head = storage;
    } else {
        js_with_head = NULL;
    }
    js_last_with_binding_valid = false;
    return previous;
}

// The callee unwinds its own `with` scopes at every completion, so the boundary
// only has to reinstate the caller's chain -- it never releases frames.
extern "C" void js_with_activation_leave(JsWithFrame* saved_head) {
    js_with_head = saved_head;
    js_last_with_binding_valid = false;
}

JS_FORWARD_EXPRESSION(int64_t, js_with_depth_active, (void), js_with_stack_depth > 0 ? 1 : 0)

static Item js_with_unscopables_symbol(void) {
    return js_interp_host ? Item{.item = s2it(well_known_name_ref(JS_SYMBOL_UNSCOPABLES))}
        : js_symbol_well_known(js_name_item("unscopables", 11));
}

extern "C" Item js_with_binding_is_visible_with_ops(Item key, Item object,
        Item unscopables_symbol, const JsWithBindingOps* ops) {
    RootFrame roots(4);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, object), name(roots, key), symbol(roots, unscopables_symbol), excluded(roots, ItemNull);
    Item present = ops->has(owner.get(), name.get());
    if (item_is_error(present) || !ops->truthy(present)) return present;
    excluded.set(ops->get(owner.get(), symbol.get()));
    if (item_is_error(excluded.get())) return excluded.get();
    if (ops->is_object(excluded.get())) {
        Item blocked = ops->get(excluded.get(), name.get());
        if (item_is_error(blocked)) return blocked;
        if (ops->truthy(blocked)) return Item{.item = ITEM_FALSE};
    }
    return Item{.item = ITEM_TRUE};
}
extern "C" Item js_with_binding_is_visible(Item key, Item scope_obj) {
    static const JsWithBindingOps ops = {
        [](Item object, Item key) { return js_with_property(object, key, ItemNull, JS_INTERP_HOST_HAS); },
        [](Item object, Item key) { return js_with_property(object, key, ItemNull, JS_INTERP_HOST_GET); },
        js_with_scope_is_object,
        [](Item value) -> int64_t { return js_is_truthy(value); }
    };
    return js_with_binding_is_visible_with_ops(key, scope_obj, js_with_unscopables_symbol(), &ops);
}

extern "C" Item js_with_get_binding_value(Item object, Item key, bool strict) {
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> owner(roots, object), name(roots, key);
    // recheck HasProperty after HasBinding's observable unscopables getter.
    JS_ASSIGN_OR_RETURN(present, js_with_property(owner.get(), name.get(), ItemNull, JS_INTERP_HOST_HAS));
    if (!js_is_truthy(present)) return strict
        ? (js_interp_host ? js_interp_host->fail(JS_INTERP_HOST_REFERENCE)
            : js_throw_binding_reference_error(name.get())) : make_js_undefined();
    return js_with_property(owner.get(), name.get(), ItemNull, JS_INTERP_HOST_GET);
}

// Check with-scope stack for a property (most recent scope first)
static Item js_with_scope_lookup(Item key, bool* found, bool strict_get) {
    *found = false;
    for (int i = js_with_stack_depth - 1; i >= 0; i--) {
        Item scope_obj = js_with_stack_at(i);
        if (js_with_scope_is_object(scope_obj)) {
            Item in_result = js_with_binding_is_visible(key, scope_obj);
            if (item_is_error(in_result)) {
                *found = true;
                return in_result;
            }
            if (it2b(in_result)) {
                *found = true;
                // HasBinding and GetBindingValue are separate Object Environment
                // Record operations. Re-run HasProperty after @@unscopables:
                // its getter may have deleted the binding, and Proxy `has` traps
                // must observe both abstract operations.
                JS_ASSIGN_OR_RETURN(value, js_with_get_binding_value(scope_obj, key, strict_get));
                if (js_with_memo_ready()) {
                    js_last_with_binding_scope = scope_obj;
                    js_last_with_binding_key = key;
                    js_last_with_binding_valid = true;
                }
                return value;
            }
        }
    }
    return make_js_undefined();
}

static Item js_get_with_binding_or_fallback_impl(Item key, Item fallback,
        bool strict) {
    if (js_with_stack_depth <= 0) return fallback;
    bool found = false;
    Item result = js_with_scope_lookup(key, &found, strict);
    if (item_is_error(result)) return result;
    return found ? result : fallback;
}
JS_FORWARD_ITEM(js_get_with_binding_or_fallback, (Item key, Item fallback), js_get_with_binding_or_fallback_impl, (key, fallback, false))

extern "C" Item js_get_last_with_binding_base_or_undefined(Item key) {
    // plain identifier calls inside `with` keep the Object Environment Record as
    // the call reference base; reuse the exact binding found while reading the
    // callee so argument side effects cannot change the chosen `this`.
    if (!js_with_memo_ready() || !js_last_with_binding_valid ||
            !js_with_binding_key_same(js_last_with_binding_key, key)) {
        return make_js_undefined();
    }
    Item scope_obj = js_last_with_binding_scope;
    if (!js_with_scope_is_object(scope_obj)) return make_js_undefined();
    return scope_obj;
}

// Innermost scope whose binding for `key` is visible, or ItemNull when the
// chain has none. `minimum_depth` skips the closure-captured prefix when a
// lexical binding shadows it. A throwing @@unscopables getter or Proxy trap
// propagates as an error Item, which is neither a scope nor "not found".
static Item js_with_resolve_scope(Item key, int64_t minimum_depth) {
    int start = minimum_depth < 0 ? 0 : (int)minimum_depth;
    for (int i = js_with_stack_depth - 1; i >= start; i--) {
        Item scope_obj = js_with_stack_at(i);
        if (!js_with_scope_is_object(scope_obj)) continue;
        JS_ASSIGN_OR_RETURN(visible, js_with_binding_is_visible(key, scope_obj));
        if (it2b(visible)) return scope_obj;
    }
    return ItemNull;
}

extern "C" Item js_probe_with_binding(Item key) {
    return js_probe_with_binding_from(key, 0);
}

extern "C" Item js_probe_with_binding_from(Item key, int64_t minimum_depth) {
    JS_ASSIGN_OR_RETURN(scope_obj, js_with_resolve_scope(key, minimum_depth));
    return (Item){.item = b2it(scope_obj.item != ItemNull.item)};
}


extern "C" Item js_capture_with_binding_from(Item key, int64_t minimum_depth) {
    js_last_with_binding_valid = false;
    JS_ASSIGN_OR_RETURN(scope_obj, js_with_resolve_scope(key, minimum_depth));
    if (scope_obj.item == ItemNull.item) return (Item){.item = b2it(false)};
    js_last_with_binding_scope = scope_obj;
    js_last_with_binding_key = key;
    js_last_with_binding_valid = true;
    return (Item){.item = b2it(true)};
}

static Item js_set_with_binding_resolved(Item scope_obj, Item key, Item value,
                                         int64_t strict) {
    // SetMutableBinding rechecks HasProperty: an earlier @@unscopables getter
    // or compound-read accessor may have removed the resolved binding.
    JS_ASSIGN_OR_RETURN(still_exists, js_with_property(scope_obj, key, ItemNull, JS_INTERP_HOST_HAS));
    if (!it2b(still_exists)) {
        if (strict) return js_throw_binding_reference_error(key);
    }
    JS_ASSIGN_OR_RETURN(set_result, js_with_property(scope_obj, key, value, JS_INTERP_HOST_SET, strict != 0));
    return (Item){.item = b2it(true)};
}

extern "C" Item js_set_last_with_binding_if_valid(Item key, Item value, int64_t strict) {
    if (!js_with_memo_ready() || !js_last_with_binding_valid ||
            !js_with_binding_key_same(js_last_with_binding_key, key)) {
        return (Item){.item = b2it(false)};
    }
    Item scope_obj = js_last_with_binding_scope;
    js_last_with_binding_valid = false;
    if (!js_with_scope_is_object(scope_obj)) return (Item){.item = b2it(false)};
    return js_set_with_binding_resolved(scope_obj, key, value, strict);
}

extern "C" Item js_set_with_binding_base(Item scope_obj, Item key, Item value, int64_t strict) {
    // A reference keeps the resolved Object Environment Record base across
    // RHS evaluation, but SetMutableBinding must still recheck HasProperty.
    // Accessors and @@unscopables can delete the binding between resolution
    // and PutValue, which is a strict-mode ReferenceError rather than a new
    // own property on the saved object.
    if (!js_with_scope_is_object(scope_obj)) return (Item){.item = b2it(false)};
    return js_set_with_binding_resolved(scope_obj, key, value, strict);
}


extern "C" Item js_delete_identifier_with_binding(Item key, int64_t declared_binding) {
    JS_ASSIGN_OR_RETURN(with_scope, js_with_resolve_scope(key, 0));
    if (with_scope.item != ItemNull.item) return js_with_property(with_scope, key, ItemNull, JS_INTERP_HOST_DELETE);
    if (declared_binding) return (Item){.item = b2it(false)};
    if (js_global_lexical_binding_exists(key)) return (Item){.item = b2it(false)};
    Item global = js_get_global_this();
    return js_delete_property(global, key);
}


static void js_global_lexical_refresh(void) {
    if (!js_global_bindings_ensure_roots()) return;
    Item global = js_get_global_this();
    uint64_t epoch = js_get_heap_epoch();
    Item& lexical_global = js_global_environment_slot(js_global_environment_state,
        JS_GLOBAL_ENV_LEXICAL_GLOBAL);
    if (js_global_environment_state->lexical_epoch == epoch &&
        lexical_global.item == global.item) {
        return;
    }
    js_global_environment_state->lexical_epoch = epoch;
    lexical_global = global;
    js_global_environment_remove_kind(js_global_environment_state,
        JS_GLOBAL_BINDING_LEXICAL);
}

static int js_global_lexical_find(Item key) {
    js_global_lexical_refresh();
    return js_global_environment_find(js_global_environment_state,
        JS_GLOBAL_BINDING_LEXICAL, key);
}

extern "C" int64_t js_global_lexical_binding_exists(Item key) {
    key = js_to_property_key(key);
    if (item_is_error(key)) return 0;
    return js_global_lexical_find(key) >= 0 ? 1 : 0;
}

extern "C" Item js_global_lexical_get_or_fallback(Item key, Item fallback) {
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    int idx = js_global_lexical_find(key);
    JsGlobalBinding* binding = js_global_environment_binding_at(
        js_global_environment_state, idx);
    return js_global_environment_read_binding(js_global_environment_state, binding, fallback);
}

extern "C" Item js_global_lexical_set_if_exists(Item key, Item value) {
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    int idx = js_global_lexical_find(key);
    if (idx < 0) return (Item){.item = b2it(false)};
    JsGlobalBinding* binding = js_global_environment_binding_at(
        js_global_environment_state, idx);
    if (!binding) return (Item){.item = b2it(false)};
    if (js_global_environment_read_binding(js_global_environment_state, binding, ItemNull).item == ITEM_JS_TDZ)
        return js_throw_binding_reference_error(key);
    if (binding->immutable) {
        return js_throw_type_error("Assignment to constant variable");
    }
    js_global_environment_write_binding(js_global_environment_state, binding, value);
    return (Item){.item = b2it(true)};
}

extern "C" void js_global_lexical_declare_module_slot(Item key, int64_t index,
        int64_t immutable) {
    key = js_to_property_key(key);
    if (item_is_error(key) || index < 0) return;
    js_global_environment_upsert(js_global_environment_state,
        JS_GLOBAL_BINDING_LEXICAL, key, make_js_undefined(), immutable != 0,
        (int)index, lambda_active_module_state_id());
}


// js_get_global_property: look up a property on the global object by name string
// Used as fallback for unresolved identifiers — implements browser-like named access
extern "C" Item js_get_global_property(Item key) {
    // Check with-scope stack first
    if (js_with_stack_depth > 0) {
        bool found = false;
        Item result = js_with_scope_lookup(key, &found, false);
        if (found) return result;
    }
    if (js_runtime_state.formal_mir_owner) {
        Item present = mvp_lmd_dynamic_global(NULL, key, ItemNull, JS_INTERP_HOST_HAS, false);
        return item_is_error(present) || present.item == ITEM_FALSE
            ? (item_is_error(present) ? present : make_js_undefined())
            : mvp_lmd_dynamic_global(NULL, key, ItemNull, JS_INTERP_HOST_GET, false);
    }
    Item lex = js_global_lexical_get_or_fallback(key, ItemError);
    if (lex.item != ItemError.item) return lex;
    Item global = js_get_global_this();
    Item result = js_get_key_default(global, key);
    return result;
}



// js_get_global_property_strict: like js_get_global_property but throws ReferenceError
// for properties that don't exist on the global object. Used for bare identifier reads
// (e.g. `x` as opposed to `obj.x`), which per ES spec must throw ReferenceError.


extern "C" int64_t js_global_binding_exists_after_with_lookup(Item key) {
    if (js_runtime_state.formal_mir_owner) {
        Item present = mvp_lmd_dynamic_global(NULL, key, ItemNull, JS_INTERP_HOST_HAS, false);
        return present.item == ITEM_TRUE;
    }
    // Script global lexical declarations are bindings in the realm record,
    // not properties on globalThis. Later classic Scripts (including a
    // Test262 test after its harness) must find them before probing the
    // object environment.
    if (js_global_lexical_binding_exists(key)) return 1;
    Item global = js_get_global_this();
    Item exists = js_in(key, global);
    if (item_is_error(exists)) return 0;
    return it2b(exists) ? 1 : 0;
}

extern "C" int64_t js_global_binding_exists(Item key) {
    if (js_with_stack_depth > 0) {
        bool found = false;
        Item with_result = js_with_scope_lookup(key, &found, false);
        if (found) return 1;
        if (item_is_error(with_result)) return 0;
    }
    return js_global_binding_exists_after_with_lookup(key);
}

static Item js_throw_binding_reference_error(Item key) {
    if (js_interp_host) return js_interp_host->fail(JS_INTERP_HOST_REFERENCE);
    String* sk = it2s(key);
    char msg[256];
    if (sk) {
        snprintf(msg, sizeof(msg), "%.*s is not defined", (int)sk->len, sk->chars);
    } else {
        snprintf(msg, sizeof(msg), "binding is not defined");
    }
    return js_throw_reference_error(js_name_item(msg, strlen(msg)));
}

static Item js_set_global_target_property(Item target, Item key, Item value,
        bool strict) {
    Item set_result = js_set_completion_with_key(target, key, value, target);
    if (item_is_error(set_result)) return set_result;
    if (strict && !it2b(set_result)) {
        // The old global-assignment bridge discarded OrdinarySet's false
        // completion by calling the value-returning Set adapter, so strict
        // writes to read-only globals silently succeeded (S#7.4).
        return js_throw_type_error("Cannot set read-only global property");
    }
    return js_status_ok();
}

static Item js_set_global_property_after_with_lookup_impl(Item key, Item value,
        bool strict) {
    js_last_with_binding_valid = false;
    if (js_runtime_state.formal_mir_owner) {
        Item result = mvp_lmd_dynamic_global(NULL, key, value, JS_INTERP_HOST_SET, strict);
        return item_is_error(result) ? result : js_status_ok();
    }
    JS_ASSIGN_OR_RETURN(lexical_result, js_global_lexical_set_if_exists(key, value));
    if (it2b(lexical_result)) return js_status_ok();
    Item global = js_get_global_this();
    JS_ASSIGN_OR_RETURN(global_in, js_in(key, global));
    if (strict && !it2b(global_in)) {
        return js_throw_binding_reference_error(key);
    }
    return js_set_global_target_property(global, key, value, strict);
}

static Item js_set_global_property_impl(Item key, Item value, bool strict) {
    // Check with-scope stack first — assignments inside 'with' resolve to scope object
    if (js_with_stack_depth > 0) {
        for (int i = js_with_stack_depth - 1; i >= 0; i--) {
            Item scope_obj = js_with_stack_at(i);
            if (js_with_scope_is_object(scope_obj)) {
                if (js_last_with_binding_valid &&
                    js_last_with_binding_scope.item == scope_obj.item &&
                    js_with_binding_key_same(js_last_with_binding_key, key)) {
                    js_last_with_binding_valid = false;
                    JS_ASSIGN_OR_RETURN(in_result, js_in(key, scope_obj));
                    if (it2b(in_result)) {
                        return js_set_global_target_property(scope_obj, key, value, strict);
                    }
                    if (strict) {
                        return js_throw_binding_reference_error(key);
                    }
                    return js_set_global_target_property(scope_obj, key, value, strict);
                }
                JS_ASSIGN_OR_RETURN(in_result, js_with_binding_is_visible(key, scope_obj));
                if (it2b(in_result)) {
                    JS_ASSIGN_OR_RETURN(second_in, js_in(key, scope_obj));
                    if (!it2b(second_in)) {
                        continue;
                    }
                    return js_set_global_target_property(scope_obj, key, value, strict);
                }
            }
        }
    }
    return js_set_global_property_after_with_lookup_impl(key, value, strict);
}

// Tune8 §2.2: js_set_global_property absorbs js_set_global_property_strict.
// The JIT passes `strict` as a constant operand (0 = sloppy implicit global,
// 1 = strict throw-on-undeclared). The hot variant js_set_global_var_property_fast
// stays direct because it has a substantially different fast-path body.
JS_FORWARD_ITEM(js_set_global_property, (Item key, Item value, int64_t strict), js_set_global_property_impl, (key, value, strict != 0))

extern "C" Item js_set_global_property_after_with_lookup(Item key, Item value,
        int64_t strict) {
    return js_set_global_property_after_with_lookup_impl(key, value, strict != 0);
}


// Tune8 §2.2: js_set_global_property_strict removed — call
// js_set_global_property(key, value, 1) instead. No C-side callers existed.


// Tune8 §2.2: dispatcher for JIT-emitted define-global-property calls. The
// three existing C functions (var / eval-var / function) have substantially
// different bodies, so the fold is a runtime switch routing to the originals.
// Net registry: 3 entries → 1 (the C functions stay as named symbols for any
// other internal use). Cost: one well-predicted switch on the constant kind
// operand.
//
//   kind = 0  → var-property      (cached, non-configurable; module-init hot path)
//   kind = 1  → eval-var-property (configurable, special undefined handling)
//   kind = 2  → function-property (complex existing-check + descriptor merge)

extern "C" void js_define_global_var_property(Item key, Item value) {
    if (!js_global_bindings_ensure_roots()) return;
    Item global = js_get_global_this();
    uint64_t epoch = js_get_heap_epoch();
    if (js_global_environment_state->object_var_epoch != epoch ||
        js_global_environment_slot(js_global_environment_state,
            JS_GLOBAL_ENV_OBJECT_VAR_GLOBAL).item != global.item) {
        js_global_var_define_cache_reset();
        js_global_environment_state->object_var_epoch = epoch;
        js_global_environment_slot(js_global_environment_state,
            JS_GLOBAL_ENV_OBJECT_VAR_GLOBAL) = global;
    }
    if (js_global_environment_find(js_global_environment_state,
            JS_GLOBAL_BINDING_OBJECT_VAR, key) >= 0) return;

    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return;
    String* str = it2s(name);
    if (!str || str->len <= 0 || str->len >= 200) return;
    JsPropertyDescriptor pd;
    memset(&pd, 0, sizeof(pd));
    pd.flags = JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE | JS_PD_HAS_ENUMERABLE |
        JS_PD_HAS_CONFIGURABLE | JS_PD_WRITABLE | JS_PD_ENUMERABLE;
    js_pd_set_configurable(&pd, false);
    pd.value = value;
    bool is_new_property = !it2b(js_has_own_property(global, key));
    if (!is_new_property) return;
    // Keep the descriptor path authoritative for global `var`: pre-inserting
    // undefined makes the property look existing, which skips the
    // non-configurable attribute required by CreateGlobalVarBinding.
    js_define_own_property_from_descriptor(global, str->chars, (int)str->len, &pd,
        is_new_property, /*existing_accessor*/false);
    js_global_environment_upsert(js_global_environment_state,
        JS_GLOBAL_BINDING_OBJECT_VAR, key, ItemNull, false, -1,
        UINT32_MAX);
}





extern "C" void js_define_global_eval_var_property(Item key, Item value) {
    Item global = js_get_global_this();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return;
    String* str = it2s(name);
    if (!str || str->len <= 0 || str->len >= 200) return;
    JsPropertyDescriptor pd;
    memset(&pd, 0, sizeof(pd));
    pd.flags = JS_PD_HAS_VALUE | JS_PD_HAS_WRITABLE | JS_PD_HAS_ENUMERABLE |
        JS_PD_HAS_CONFIGURABLE | JS_PD_WRITABLE | JS_PD_ENUMERABLE;
    js_pd_set_configurable(&pd, true);
    pd.value = value;
    bool is_new_property = !it2b(js_has_own_property(global, key));
    if (!is_new_property) return;
    if (is_new_property && get_type_id(value) == LMD_TYPE_UNDEFINED && get_type_id(global) == LMD_TYPE_MAP) {
        map_put_heap(global.map, str, value, js_input);
        is_new_property = false;
    }
    js_define_own_property_from_descriptor(global, str->chars, (int)str->len, &pd,
        is_new_property, /*existing_accessor*/false);
}

extern "C" void js_define_global_function_property(Item key, Item value) {
    Item global = js_get_global_this();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return;
    String* str = it2s(name);
    if (!str || str->len <= 0 || str->len >= 200) return;
    JsPropertyDescriptor existing;
    bool has_existing = js_get_own_property_descriptor(global, str->chars, (int)str->len, &existing);
    JsPropertyDescriptor pd;
    memset(&pd, 0, sizeof(pd));
    pd.flags = JS_PD_HAS_VALUE;
    pd.value = value;
    bool is_new_property = !has_existing;
    if (!has_existing || js_pd_is_configurable(&existing)) {
        // CreateGlobalFunctionBinding turns absent/configurable properties into
        // writable+enumerable+non-configurable globals. Non-configurable data
        // properties that passed CanDeclareGlobalFunction keep their attributes.
        pd.flags |= JS_PD_HAS_WRITABLE | JS_PD_HAS_ENUMERABLE |
            JS_PD_HAS_CONFIGURABLE | JS_PD_WRITABLE | JS_PD_ENUMERABLE;
        js_pd_set_configurable(&pd, false);
    }
    js_define_own_property_from_descriptor(global, str->chars, (int)str->len, &pd,
        is_new_property, has_existing && js_pd_is_accessor(&existing));
}

extern "C" Item js_evalscript_check_global_var_decl(Item key) {
    if (!js_262_eval_script_is_active()) return js_status_ok();
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    if (js_global_lexical_binding_exists(key)) {
        const char* msg_str = "Var declaration conflicts with existing lexical declaration";
        return js_throw_syntax_error(js_name_item(msg_str, strlen(msg_str)));
    }
    Item global = js_get_global_this();
    if (it2b(js_has_own_property(global, key))) return js_status_ok();
    if (js_is_truthy(js_object_is_extensible(global))) return js_status_ok();
    return js_throw_type_error("Cannot declare global var on non-extensible global object");
}

extern "C" Item js_evalscript_check_global_function_decl(Item key) {
    if (!js_262_eval_script_is_active()) return js_status_ok();
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    if (js_global_lexical_binding_exists(key)) {
        const char* msg_str = "Function declaration conflicts with existing lexical declaration";
        return js_throw_syntax_error(js_name_item(msg_str, strlen(msg_str)));
    }
    Item global = js_get_global_this();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return js_status_ok();
    String* str = it2s(name);
    JsPropertyDescriptor desc;
    bool has_desc = js_get_own_property_descriptor(global, str->chars, (int)str->len, &desc);
    if (!has_desc) {
        if (js_is_truthy(js_object_is_extensible(global))) return js_status_ok();
        return js_throw_type_error("Cannot declare global function on non-extensible global object");
    }
    if (js_pd_is_configurable(&desc)) return js_status_ok();
    if (js_pd_is_data(&desc) &&
        (desc.flags & JS_PD_WRITABLE) &&
        (desc.flags & JS_PD_ENUMERABLE)) return js_status_ok();
    return js_throw_type_error("Cannot declare global function over incompatible global property");
}

extern "C" Item js_evalscript_check_global_lex_decl(Item key) {
    JS_ASSIGN_OR_RETURN_INTO(key, js_to_property_key(key));
    if (js_global_lexical_binding_exists(key)) {
        const char* msg_str = "Lexical declaration conflicts with existing lexical declaration";
        return js_throw_syntax_error(js_name_item(msg_str, strlen(msg_str)));
    }
    Item global = js_get_global_this();
    if (!it2b(js_has_own_property(global, key))) return js_status_ok();
    Item name = js_to_string(key);
    if (get_type_id(name) != LMD_TYPE_STRING) return js_status_ok();
    String* str = it2s(name);
    JsPropertyDescriptor desc;
    if (js_get_own_property_descriptor(global, str->chars, (int)str->len, &desc) &&
        js_pd_is_configurable(&desc)) {
        return js_status_ok();
    }
    const char* msg_str = "Lexical declaration conflicts with existing global var declaration";
    Item msg = js_name_item(msg_str, strlen(msg_str));
    return js_throw_syntax_error(msg);
}

// private-name identities are projected only while parsing direct eval.
#define js_eval_private (&js_runtime_state.eval.private_names)
#define js_eval_private_binding_count ((int)root_vector_count(&js_eval_private->unscoped_keys))

struct JsEvalPrivateFrame {
    int binding_mark;
};

static int js_eval_private_frame_count(void) {
    return js_eval_private->frames ? js_eval_private->frames->length : 0;
}

static JsEvalPrivateFrame* js_eval_private_current_frame(void) {
    int frame_count = js_eval_private_frame_count();
    return frame_count > 0
        ? (JsEvalPrivateFrame*)arraylist_get(js_eval_private->frames, frame_count - 1)
        : NULL;
}

#define js_eval_private_frame_depth js_eval_private_frame_count()

extern "C" void js_eval_private_push_frame(void) {
    if (!js_eval_private->frames) js_eval_private->frames = arraylist_new(8);
    JsEvalPrivateFrame* frame = (JsEvalPrivateFrame*)mem_calloc(1,
        sizeof(JsEvalPrivateFrame), MEM_CAT_JS_RUNTIME);
    if (!frame || !js_eval_private->frames ||
        !arraylist_append(js_eval_private->frames, frame)) {
        mem_free(frame);
        log_error("js-eval-private: cannot grow frame journal");
        return;
    }
    frame->binding_mark = js_eval_private_binding_count;
}

extern "C" void js_eval_private_pop_frame(void) {
    if (js_eval_private_frame_depth <= 0) return;
    int frame_index = js_eval_private_frame_depth - 1;
    JsEvalPrivateFrame frame = *js_eval_private_current_frame();
    root_vector_shrink(&js_eval_private->unscoped_keys, frame.binding_mark);
    root_vector_shrink(&js_eval_private->scoped_keys, frame.binding_mark);
    mem_free(arraylist_get(js_eval_private->frames, frame_index));
    arraylist_remove(js_eval_private->frames, frame_index);
}

extern "C" void js_eval_private_bind(Item unscoped_key, Item scoped_key) {
    if (js_eval_private_frame_depth <= 0) return;
    if (get_type_id(unscoped_key) != LMD_TYPE_STRING || get_type_id(scoped_key) != LMD_TYPE_STRING) return;
    if (!root_vector_push(&js_eval_private->unscoped_keys, unscoped_key)) {
        log_error("js-eval-private: cannot grow name journal");
        return;
    }
    if (!root_vector_push(&js_eval_private->scoped_keys, scoped_key)) {
        root_vector_pop(&js_eval_private->unscoped_keys);
        log_error("js-eval-private: cannot grow scoped-name journal");
    }
}

extern "C" Item js_eval_private_resolve(Item unscoped_key) {
    // static validation can run before an LJS realm exists; only eval has ambient private bindings.
    if (!js_active_runtime_state) return ItemNull;
    if (js_eval_private_frame_depth <= 0 || get_type_id(unscoped_key) != LMD_TYPE_STRING) return ItemNull;
    JsEvalPrivateFrame* frame = js_eval_private_current_frame();
    if (!frame) return ItemNull;
    int frame_start = frame->binding_mark;
    for (int i = js_eval_private_binding_count - 1; i >= frame_start; i--) {
        if (js_with_binding_key_same((*root_vector_at(&js_eval_private->unscoped_keys, (i))), unscoped_key)) {
            return (*root_vector_at(&js_eval_private->scoped_keys, (i)));
        }
    }
    return ItemNull;
}

// Global builtin function values retain the catalog ID that selected them.
// The registry is the sole owner of names, arities, and cache identity.
#define global_builtin_fn_cache_at(index) (*js_realm_intrinsic_slot(JS_REALM_SLOT_GLOBAL_BUILTIN_BASE, (index)))
#define global_builtin_fn_cache_init (js_runtime_state.intrinsics->global_builtin_initialized)

// The preamble snapshot owns the realm's catalog-backed global functions too;
// partial reset must keep their identity alongside Number.parseFloat and the
// Function.prototype restricted accessors (D7.2.2).

// Intrinsic caches seed their slots with ItemNull but a root-range clear zeroes
// them, so both patterns mean "nothing cached here".
static inline bool js_intrinsic_cache_slot_empty(Item slot) {
    return slot.item == 0 || slot.item == ItemNull.item;
}

void js_global_builtin_fn_cache_reset() {
    if (js_proto_snapshot_is_valid()) return;
    global_builtin_fn_cache_init = false;
}

extern "C" Item js_get_global_builtin_fn_by_id(Item global_id_item) {
    int global_id = (int)it2i(global_id_item);
    if (global_id <= JS_BUILTIN_GLOBAL_NONE || global_id >= JS_BUILTIN_GLOBAL_MAX) {
        return ItemNull;
    }
    const JsBuiltinGlobalSpec* spec = js_builtin_global_at(global_id - 1);
    if (!spec || spec->id != global_id || spec->kind != JS_BUILTIN_GLOBAL_FUNCTION) {
        return ItemNull;
    }
    // the active realm's immutable callable owns identity across both execution entries.
    Item shared = mvp_lmd_realm_intrinsic(spec->name, spec->len);
    if (get_type_id(shared) == LMD_TYPE_FUNC) return shared;
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (!global_builtin_fn_cache_init) {
        for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) global_builtin_fn_cache_at(i) = ItemNull;
        global_builtin_fn_cache_init = true;
    }
    if (!js_intrinsic_cache_slot_empty(global_builtin_fn_cache_at(spec->id))) {
        return global_builtin_fn_cache_at(spec->id);
    }

    const JsIntrinsicTargetSpec* target = js_intrinsic_target_find(spec->target_id);
    if (!target || !target->call_body) return ItemNull;
    // D7.2.2: publish the catalog-selected direct capability before the
    // function becomes observable; global IDs no longer select behavior at call time.
    JsFunction* fn = (JsFunction*)pool_calloc(js_input->pool, sizeof(JsFunction));
    js_function_init_abi(fn);
    js_function_init_native_module_scope(fn);
    JsCallableCode* code = js_fn_code_ensure(fn);
    if (!code) return ItemError;
    code->func_ptr = NULL;
    code->param_count = spec->param_count;
    code->formal_length = -1; // -1 = use param_count for .length
    code->catalog_id = spec->target_id;
    js_fn_native_ensure(fn)->call = target->call_body;
    js_fn_native_ensure(fn)->construct = target->construct_body;
    js_fn_native_ensure(fn)->policy = JS_NATIVE_CALL_BODY;
    fn->name = heap_create_name(spec->name, spec->len);
    // The catalog object becomes observable through the global cache below;
    // publish its executable capabilities before that ownership transfer.
    js_function_finalize_capabilities(fn);
    // prototype and properties_map left as zero (pool_calloc)
    Item result = {.function = (Function*)fn};
    global_builtin_fn_cache_at(spec->id) = result;
    return result;
}

// =============================================================================
// Built-in constructor cache: Array, Object, Function, String, Number, Boolean, etc.
// These return JsFunction objects so that `typeof Array === "function"` and
// `Array.prototype.push` work correctly.
// =============================================================================

#define js_constructor_cache_at(index) (*js_realm_intrinsic_slot(JS_REALM_SLOT_CONSTRUCTOR_BASE, (index)))
#define js_ctor_cache_init (js_runtime_state.intrinsics->constructors_initialized)
static void js_typed_array_base_reset();

// Forward declaration: snapshot mechanism preserves ctor identity across batch resets.

static uint64_t js_intrinsic_next_mutation_version() {
    uint64_t version = ++js_intrinsic_state.mutation_serial;
    if (version == 0) version = ++js_intrinsic_state.mutation_serial;
    return version;
}

static Item* js_intrinsic_prototype_slot_existing(int class_id) {
    if (!js_active_runtime_state || class_id < 0 ||
            class_id >= (int)JS_CLASS__COUNT) return NULL;
    return js_realm_slot_existing(&js_runtime_state.realm_slots,
        (JsRealmSlotId)(JS_REALM_SLOT_INTRINSIC_PROTOTYPE_BASE + class_id));
}

Item* js_intrinsic_prototype_slot(int class_id) {
    if (class_id < 0 || class_id >= (int)JS_CLASS__COUNT ||
            !js_realm_intrinsic_slots_ensure_roots()) return NULL;
    return js_realm_intrinsic_slot(JS_REALM_SLOT_INTRINSIC_PROTOTYPE_BASE,
        class_id);
}

static void js_intrinsic_clear_prototype_slots() {
    for (int class_id = 0; class_id < (int)JS_CLASS__COUNT; class_id++) {
        Item* slot = js_intrinsic_prototype_slot_existing(class_id);
        if (slot) *slot = ItemNull;
    }
}

static void js_intrinsic_state_ensure_epoch() {
    if (js_intrinsic_state.owner_heap_epoch == js_heap_epoch) return;
    // Heap/name-pool replacement invalidates every rooted cached Item as one owner unit.
    js_intrinsic_clear_prototype_slots();
    memset(js_intrinsic_state.prototype_resolving, 0,
        sizeof(js_intrinsic_state.prototype_resolving));
    js_intrinsic_state.initialization_depth = 0;
    js_intrinsic_state.array_proto_clean_epoch = 0;
    js_intrinsic_state.array_proto_clean = false;
    js_intrinsic_state.array_sym_iter_ever_set = 0;
    js_intrinsic_state.owner_heap_epoch = js_heap_epoch;
    uint64_t version = js_intrinsic_next_mutation_version();
    // Snapshot restore can reset pristine content without changing heap_epoch;
    // publishing a fresh version for every class prevents an ABA cache match.
    for (int class_id = 0; class_id < (int)JS_CLASS__COUNT; class_id++) {
        js_intrinsic_state.mutation_versions[class_id] = version;
    }
}

extern "C" int js_intrinsic_initialization_begin_for_constructor(Item constructor) {
    js_intrinsic_state_ensure_epoch();
    for (int ctor_id = 0; ctor_id < JS_CTOR_MAX; ctor_id++) {
        if (js_constructor_cache_at(ctor_id).item == constructor.item) {
            js_intrinsic_state.initialization_depth++;
            return 1;
        }
    }
    return 0;
}

extern "C" void js_intrinsic_initialization_end_for_constructor(int active) {
    if (!active) return;
    if (js_intrinsic_state.initialization_depth > 0) {
        js_intrinsic_state.initialization_depth--;
    }
}

static void js_intrinsic_proto_cache_reset() {
    js_intrinsic_clear_prototype_slots();
    js_intrinsic_state.owner_heap_epoch = 0;
    js_intrinsic_state_ensure_epoch();
}

extern "C" void js_intrinsic_state_reset() {
    js_intrinsic_proto_cache_reset();
}

extern "C" void js_intrinsic_state_teardown() {
    js_intrinsic_clear_prototype_slots();
    memset(&js_intrinsic_state, 0, sizeof(js_intrinsic_state));
}

void js_ctor_cache_reset() {
    // If snapshot is valid, the harness preamble has already cached references to
    // the constructor Items in its module-vars. Zeroing the cache would force
    // re-creation of new JsFunction objects on next access, breaking identity with
    // the harness-cached references. Skip the reset; snapshot/restore handles state.
    if (js_proto_snapshot_is_valid()) return;
    for (int i = 0; i < JS_CTOR_MAX; i++)
        js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
            JS_REALM_SLOT_CONSTRUCTOR_BASE + i, (Item){0});
    js_intrinsic_proto_cache_reset();
    js_ctor_cache_init = false;
    js_typed_array_base_reset();
}

// Dummy func_ptr for constructors (makes typeof return "function")
JS_FORWARD_STATIC_EXPRESSION(Item, js_ctor_placeholder, (void), ItemNull)

// Event(type, init) / CustomEvent(type, init) -- called without 'new' too.
// Honours EventInitDict {bubbles, cancelable, composed [, detail]} per spec.
static Item js_ctor_event_fn(Item type_arg, Item init_arg) {
    const char* type = fn_to_cstr(type_arg);
    bool bub = false, can = false, comp = false;
    if (get_type_id(init_arg) == LMD_TYPE_MAP) {
        Item bk = js_name_item("bubbles");
        Item ck = js_name_item("cancelable");
        Item ok = js_name_item("composed");
        Item bv = js_get_key_default(init_arg, bk);
        Item cv = js_get_key_default(init_arg, ck);
        Item ov = js_get_key_default(init_arg, ok);
        if (bv.item != 0 && get_type_id(bv) != LMD_TYPE_UNDEFINED) bub = js_is_truthy(bv);
        if (cv.item != 0 && get_type_id(cv) != LMD_TYPE_UNDEFINED) can = js_is_truthy(cv);
        if (ov.item != 0 && get_type_id(ov) != LMD_TYPE_UNDEFINED) comp = js_is_truthy(ov);
    }
    return js_create_event_init(type ? type : "", bub, can, comp);
}
static Item js_ctor_custom_event_fn(Item type_arg, Item init_arg) {
    const char* type = fn_to_cstr(type_arg);
    bool bub = false, can = false, comp = false;
    Item detail = ItemNull;
    if (get_type_id(init_arg) == LMD_TYPE_MAP) {
        Item bk = js_name_item("bubbles");
        Item ck = js_name_item("cancelable");
        Item ok = js_name_item("composed");
        Item dk = js_name_item("detail");
        Item bv = js_get_key_default(init_arg, bk);
        Item cv = js_get_key_default(init_arg, ck);
        Item ov = js_get_key_default(init_arg, ok);
        Item dv = js_get_key_default(init_arg, dk);
        if (bv.item != 0 && get_type_id(bv) != LMD_TYPE_UNDEFINED) bub = js_is_truthy(bv);
        if (cv.item != 0 && get_type_id(cv) != LMD_TYPE_UNDEFINED) can = js_is_truthy(cv);
        if (ov.item != 0 && get_type_id(ov) != LMD_TYPE_UNDEFINED) comp = js_is_truthy(ov);
        if (dv.item != 0) detail = dv;
    }
    return js_create_custom_event_init(type ? type : "", bub, can, comp, detail);
}

// EventTarget() — fresh JS object with addEventListener / removeEventListener /
// dispatchEvent methods. Per spec, callable with `new` only; called as a
// function still returns a fresh target (matches V8 / Firefox behaviour for
// historical EventTarget extension semantics).
JS_FORWARD_STATIC_ITEM(js_ctor_event_target_fn, (), js_create_event_target, ())

#define JS_DEFINE_HOST_CTOR_BODY_0(token, target) \
    Item js_intrinsic_ctor_##token##_call_body(Item callee, Item this_value, \
            Item* args, int argc, uint64_t* result_home) { \
        (void)callee; (void)this_value; (void)args; (void)argc; \
        (void)result_home; \
        return target(); \
    }

#define JS_DEFINE_HOST_CTOR_BODY_1(token, target) \
    Item js_intrinsic_ctor_##token##_call_body(Item callee, Item this_value, \
            Item* args, int argc, uint64_t* result_home) { \
        (void)callee; (void)this_value; (void)result_home; \
        return target(argc > 0 && args ? args[0] : make_js_undefined()); \
    }

#define JS_DEFINE_HOST_CTOR_BODY_2(token, target) \
    Item js_intrinsic_ctor_##token##_call_body(Item callee, Item this_value, \
            Item* args, int argc, uint64_t* result_home) { \
        (void)callee; (void)this_value; (void)result_home; \
        Item first = argc > 0 && args ? args[0] : make_js_undefined(); \
        Item second = argc > 1 && args ? args[1] : make_js_undefined(); \
        return target(first, second); \
    }

JS_DEFINE_HOST_CTOR_BODY_2(event, js_ctor_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(custom_event, js_ctor_custom_event_fn)
JS_DEFINE_HOST_CTOR_BODY_0(event_target, js_ctor_event_target_fn)
JS_DEFINE_HOST_CTOR_BODY_2(ui_event, js_ctor_ui_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(focus_event, js_ctor_focus_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(mouse_event, js_ctor_mouse_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(wheel_event, js_ctor_wheel_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(keyboard_event, js_ctor_keyboard_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(composition_event, js_ctor_composition_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(input_event, js_ctor_input_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(pointer_event, js_ctor_pointer_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(touch_event, js_ctor_touch_event_fn)
JS_DEFINE_HOST_CTOR_BODY_1(static_range, js_ctor_static_range_fn)
JS_DEFINE_HOST_CTOR_BODY_2(transition_event, js_ctor_transition_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(animation_event, js_ctor_animation_event_fn)
JS_DEFINE_HOST_CTOR_BODY_2(webgl_context_event, js_ctor_webgl_context_event_fn)

static Item js_construct_payload_event(Item* args, int argc, Item new_target,
        JsClass cls, Item (*create)(Item, Item), const char* missing_type) {
    if (argc < 1) return js_throw_type_error(missing_type);
    RootFrame roots(2);
    Rooted<Item> target(roots, new_target);
    Rooted<Item> result(roots, create(args[0], argc > 1 ? args[1] : make_js_undefined()));
    JS_RETURN_IF_ERROR(result.get());
    return js_apply_constructed_default_prototype(result.get(), target.get(), cls);
}

#define JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(name, cls, create, label) \
    Item js_intrinsic_ctor_##name##_construct_body(Item, Item* args, int argc, Item target, uint64_t*) { \
        return js_construct_payload_event(args, argc, target, cls, create, label " requires a type argument"); \
    }
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(content_visibility_auto_state_change_event,
    JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT, js_ctor_content_visibility_auto_state_change_event,
    "ContentVisibilityAutoStateChangeEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(security_policy_violation_event,
    JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT, js_ctor_security_policy_violation_event, "SecurityPolicyViolationEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(message_event, JS_CLASS_MESSAGE_EVENT, js_ctor_message_event_fn, "MessageEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(storage_event, JS_CLASS_STORAGE_EVENT, js_ctor_storage_event_fn, "StorageEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(submit_event, JS_CLASS_SUBMIT_EVENT, js_ctor_submit_event_fn, "SubmitEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(form_data_event, JS_CLASS_FORM_DATA_EVENT, js_ctor_form_data_event_fn, "FormDataEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(toggle_event, JS_CLASS_TOGGLE_EVENT, js_ctor_toggle_event_fn, "ToggleEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(progress_event, JS_CLASS_PROGRESS_EVENT, js_ctor_progress_event_fn, "ProgressEvent")
JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT(command_event, JS_CLASS_COMMAND_EVENT, js_ctor_command_event_fn, "CommandEvent")
#undef JS_DEFINE_PAYLOAD_EVENT_CONSTRUCT

Item js_intrinsic_ctor_placeholder_call_body(Item callee, Item this_value,
        Item* args, int argc, uint64_t* result_home) {
    return ItemNull;
}

#undef JS_DEFINE_HOST_CTOR_BODY_2
#undef JS_DEFINE_HOST_CTOR_BODY_1
#undef JS_DEFINE_HOST_CTOR_BODY_0

// Reset constructor prototype objects between batch tests.
//
// Strategy: snapshot+restore (preserves Map* identity across batch tests).
//
// The harness preamble caches references like `var TypedArray = Object.getPrototypeOf(Int8Array)`.
// If we destroy these prototypes between tests and lazily recreate them, the harness's
// cached references diverge from fresh `Int8Array.prototype` lookups → identity asserts fail
// downstream (~1400 typed-array test failures).
//
// Instead, on the first reset (post-preamble), we take a deep snapshot of each
// ctor's prototype Map contents. On subsequent resets we restore that snapshot
// in-place, preserving the Map* address. Tests that mutate built-in prototypes
// are isolated from each other.
static void js_typed_array_base_reset(); // forward declaration

// %TypedArray% intrinsic: shared base constructor for all TypedArray types.
// (Forward declarations moved up so the snapshot code below can reference them.)
#define js_typed_array_base (*js_realm_slot(&js_runtime_state.realm_slots, JS_REALM_SLOT_TYPED_ARRAY_BASE))
#define js_typed_array_base_proto (*js_realm_slot(&js_runtime_state.realm_slots, JS_REALM_SLOT_TYPED_ARRAY_BASE_PROTOTYPE))
// float16array is still part of the typed-array surface; the prototype snapshot
// table must cover every JsTypedArrayType enum slot.
#define JS_TYPED_ARRAY_TYPE_COUNT JS_TYPED_ARRAY_CACHE_TYPE_COUNT
static inline Item& js_typed_array_per_type_proto_at(int element_type) {
    return *js_realm_slot(&js_runtime_state.realm_slots,
        (JsRealmSlotId)(JS_REALM_SLOT_TYPED_ARRAY_PROTO_INT8 + element_type));
}

// Map snapshot: the pristine shadow is a rooted GC Map, rather than untraced raw
// bytes, so accessors and other pointer fields remain alive across collections.
// On restore, the observable Map's address is preserved; only its contents reset.
struct MapSnapshot {
    Map*     m;          // observable identity (NULL = no snapshot)
    Item     pristine;   // rooted, private shadow Map carrying pristine data
    void*    type;       // TypeMap* at preamble
    int      data_cap;   // data buffer capacity at preamble
    uint8_t  flags;      // packed Map flags at the snapshot boundary
};

// Global catalog functions only need their own property map. Constructors and
// intrinsic methods extend this compact common carrier with prototype state.
struct JsFunctionSnapshot {
    JsFunction* function;
    Item        properties_map;   // Item value (preserved)
    MapSnapshot props_map;        // contents snapshot of properties_map Map
    bool        valid;
};

struct JsPrototypeFunctionSnapshot : JsFunctionSnapshot {
    Item        prototype;        // Item value (preserved)
    MapSnapshot proto_map;        // contents snapshot of function.prototype
};

struct JsPrototypeSnapshotState {
    JsPrototypeFunctionSnapshot ctor_snapshots[JS_CTOR_MAX] = {};
    JsFunctionSnapshot global_builtin_fn_snapshots[JS_BUILTIN_GLOBAL_MAX] = {};
    JsPrototypeFunctionSnapshot* intrinsic_function_snapshots = NULL;
    int intrinsic_function_snapshot_count = 0;
    int intrinsic_function_snapshot_capacity = 0;
    MapSnapshot typed_array_base_proto_snap = {};
    Item typed_array_base_snap = {};
    Item typed_array_base_proto_item_snap = {};
    Item typed_array_per_type_proto_snap[JS_TYPED_ARRAY_TYPE_COUNT] = {};
    MapSnapshot typed_array_per_type_proto_map_snap[JS_TYPED_ARRAY_TYPE_COUNT] = {};
    bool valid = false;
    uint64_t roots_epoch = 0;
    uint64_t intrinsic_function_roots_epoch = 0;
};

static JsPrototypeSnapshotState* js_proto_snapshot_state() {
    if (!js_active_runtime_state) return NULL;
    JsPrototypeSnapshotState* state = js_runtime_state.prototype_snapshot_state;
    if (!state) {
        state = (JsPrototypeSnapshotState*)mem_calloc(1,
            sizeof(JsPrototypeSnapshotState), MEM_CAT_JS_RUNTIME);
        if (!state) {
            log_error("prototype-snapshot: failed to allocate context state");
            return NULL;
        }
        js_runtime_state.prototype_snapshot_state = state;
    }
    return state;
}

#define js_ctor_snapshots (js_proto_snapshot_state()->ctor_snapshots)
#define js_global_builtin_fn_snapshots (js_proto_snapshot_state()->global_builtin_fn_snapshots)
#define js_typed_array_base_proto_snap (js_proto_snapshot_state()->typed_array_base_proto_snap)
#define js_typed_array_base_snap (js_proto_snapshot_state()->typed_array_base_snap)
#define js_typed_array_base_proto_item_snap (js_proto_snapshot_state()->typed_array_base_proto_item_snap)
#define js_typed_array_per_type_proto_snap (js_proto_snapshot_state()->typed_array_per_type_proto_snap)
#define js_typed_array_per_type_proto_map_snap (js_proto_snapshot_state()->typed_array_per_type_proto_map_snap)
#define js_proto_snapshot_valid (js_proto_snapshot_state()->valid)

typedef void (*JsSnapshotRootSlotOp)(uint64_t* slot);

static void js_proto_snapshot_visit_root_slots(JsPrototypeSnapshotState* state,
        JsSnapshotRootSlotOp op) {
    if (!state || !op) return;
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        op(&state->ctor_snapshots[i].prototype.item);
        op(&state->ctor_snapshots[i].properties_map.item);
        op(&state->ctor_snapshots[i].proto_map.pristine.item);
        op(&state->ctor_snapshots[i].props_map.pristine.item);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        op(&state->global_builtin_fn_snapshots[i].properties_map.item);
        op(&state->global_builtin_fn_snapshots[i].props_map.pristine.item);
    }
    op(&state->typed_array_base_snap.item);
    op(&state->typed_array_base_proto_item_snap.item);
    op(&state->typed_array_base_proto_snap.pristine.item);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        op(&state->typed_array_per_type_proto_map_snap[i].pristine.item);
    }
}

static void js_proto_snapshot_visit_intrinsic_function_root_slots(
        JsPrototypeSnapshotState* state, JsSnapshotRootSlotOp op) {
    if (!state || !op) return;
    for (int i = 0; i < state->intrinsic_function_snapshot_capacity; i++) {
        JsPrototypeFunctionSnapshot* snap =
            &state->intrinsic_function_snapshots[i];
        op(&snap->prototype.item);
        op(&snap->properties_map.item);
        op(&snap->proto_map.pristine.item);
        op(&snap->props_map.pristine.item);
    }
}

static void js_proto_snapshot_ensure_roots() {
    JsPrototypeSnapshotState* state = js_proto_snapshot_state();
    if (!state || !context || !context->heap || !context->heap->gc) return;
    uint64_t epoch = js_get_heap_epoch();
    if (state->roots_epoch != epoch) {
        js_proto_snapshot_visit_root_slots(state, heap_register_gc_root);
        heap_register_gc_root_range((uint64_t*)state->typed_array_per_type_proto_snap,
            JS_TYPED_ARRAY_TYPE_COUNT);
        state->roots_epoch = epoch;
    }
    if (state->intrinsic_function_roots_epoch != epoch) {
        js_proto_snapshot_visit_intrinsic_function_root_slots(state,
            heap_register_gc_root);
        state->intrinsic_function_roots_epoch = epoch;
    }
}

extern "C" void js_runtime_prototype_snapshot_destroy_context(JsRuntimeState* runtime_state) {
    if (!runtime_state || !runtime_state->prototype_snapshot_state) return;
    JsPrototypeSnapshotState* state = runtime_state->prototype_snapshot_state;
    if (state->roots_epoch != 0 && context && context->heap &&
            context->heap->gc && state->roots_epoch == js_get_heap_epoch()) {
        js_proto_snapshot_visit_root_slots(state, heap_unregister_gc_root);
        heap_unregister_gc_root_range(
            (uint64_t*)state->typed_array_per_type_proto_snap);
    }
    if (state->intrinsic_function_roots_epoch != 0 && context && context->heap &&
            context->heap->gc &&
            state->intrinsic_function_roots_epoch == js_get_heap_epoch()) {
        js_proto_snapshot_visit_intrinsic_function_root_slots(state,
            heap_unregister_gc_root);
    }
    if (state->intrinsic_function_snapshots) {
        mem_free(state->intrinsic_function_snapshots);
    }
    mem_free(state);
    runtime_state->prototype_snapshot_state = NULL;
}


static void js_proto_snapshot_bootstrap_constructors() {
    static const int intrinsic_classes[] = {
        JS_CLASS_OBJECT, JS_CLASS_ARRAY, JS_CLASS_FUNCTION,
        JS_CLASS_STRING, JS_CLASS_NUMBER, JS_CLASS_BOOLEAN,
        JS_CLASS_SYMBOL, JS_CLASS_BIGINT, JS_CLASS_ERROR,
        JS_CLASS_TYPE_ERROR, JS_CLASS_RANGE_ERROR, JS_CLASS_REFERENCE_ERROR,
        JS_CLASS_SYNTAX_ERROR, JS_CLASS_URI_ERROR, JS_CLASS_EVAL_ERROR,
        JS_CLASS_AGGREGATE_ERROR, JS_CLASS_REGEXP, JS_CLASS_DATE,
        JS_CLASS_PROMISE, JS_CLASS_MAP, JS_CLASS_SET, JS_CLASS_WEAK_MAP,
        JS_CLASS_WEAK_SET, JS_CLASS_WEAK_REF, JS_CLASS_FINALIZATION_REGISTRY,
        JS_CLASS_ARRAY_BUFFER, JS_CLASS_SHARED_ARRAY_BUFFER, JS_CLASS_DATA_VIEW,
        JS_CLASS_EVENT, JS_CLASS_CUSTOM_EVENT, JS_CLASS_EVENT_TARGET,
        JS_CLASS_UI_EVENT, JS_CLASS_FOCUS_EVENT, JS_CLASS_MOUSE_EVENT,
        JS_CLASS_WHEEL_EVENT, JS_CLASS_KEYBOARD_EVENT, JS_CLASS_COMPOSITION_EVENT,
        JS_CLASS_INPUT_EVENT, JS_CLASS_POINTER_EVENT, JS_CLASS_TOUCH_EVENT,
        JS_CLASS_STATIC_RANGE,
        JS_CLASS_TRANSITION_EVENT, JS_CLASS_ANIMATION_EVENT, JS_CLASS_WEBGL_CONTEXT_EVENT,
        JS_CLASS_MESSAGE_EVENT, JS_CLASS_STORAGE_EVENT, JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT,
        JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT,
        JS_CLASS_SUBMIT_EVENT, JS_CLASS_FORM_DATA_EVENT, JS_CLASS_TOGGLE_EVENT,
        JS_CLASS_PROGRESS_EVENT, JS_CLASS_COMMAND_EVENT,
        0
    };
    for (int i = 0; intrinsic_classes[i]; i++) {
        js_get_intrinsic_prototype_for_class(intrinsic_classes[i]);
    }
    js_get_typed_array_base();
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        js_get_typed_array_per_type_proto(i);
    }
    // The harness is compiled before its first test executes, so the initial
    // reset can otherwise snapshot an empty global-function cache. Materialize
    // the catalog functions here; later tests may delete configurable metadata
    // such as encodeURI.length, which must be restored at the snapshot boundary
    // (D7.2.2).
    for (int i = 0; i < js_builtin_global_count(); i++) {
        const JsBuiltinGlobalSpec* spec = js_builtin_global_at(i);
        if (!spec || spec->kind != JS_BUILTIN_GLOBAL_FUNCTION ||
                !(spec->flags & JS_BUILTIN_GLOBAL_INSTALL)) continue;
        js_get_global_builtin_fn_by_id((Item){.item = i2it(spec->id)});
    }
}

static void js_proto_snapshot_clear_map(MapSnapshot* snap) {
    if (!snap) return;
    snap->m = NULL;
    snap->pristine = (Item){0};
    snap->type = NULL;
    snap->data_cap = 0;
    snap->flags = 0;
}

static void js_proto_snapshot_map(MapSnapshot* snap, Map* m) {
    js_proto_snapshot_clear_map(snap);
    if (!m) return;
    snap->m = m;
    snap->type = m->type;
    snap->data_cap = m->data_cap;
    snap->flags = m->flags;

    Map* pristine = (Map*)heap_calloc(sizeof(Map), LMD_TYPE_MAP);
    if (!pristine) {
        log_error("prototype-snapshot: failed to allocate pristine Map");
        snap->m = NULL;
        return;
    }
    pristine->type_id = LMD_TYPE_MAP;
    pristine->flags = m->flags;
    // The shadow owns only packed shape data, never a source Map's trailing
    // native payload; descriptor kind keeps GC tracing on that exact contract.
    pristine->map_kind = MAP_KIND_DESC;
    pristine->type = m->type;
    pristine->data_cap = m->data_cap;
    snap->pristine = (Item){.map = pristine};
    if (m->data_cap > 0 && m->data) {
        pristine->data = heap_data_calloc((size_t)m->data_cap);
        if (!pristine->data) {
            log_error("prototype-snapshot: failed to allocate pristine Map data");
            js_proto_snapshot_clear_map(snap);
            return;
        }
        // D5.3.1: data_cap is the complete allocation contract, including
        // constructor-reserved slots beyond the packed TypeMap byte_size.
        memcpy(pristine->data, m->data, (size_t)m->data_cap);
    }
}

static void js_proto_restore_map(const MapSnapshot* snap) {
    if (!snap->m || get_type_id(snap->pristine) != LMD_TYPE_MAP ||
            !snap->pristine.map) {
        return;
    }
    Map* m = snap->m;
    if (snap->data_cap > 0 && (!m->data || m->data_cap < snap->data_cap)) {
        void* data = heap_data_calloc((size_t)snap->data_cap);
        if (!data) {
            log_error("prototype-snapshot: failed to restore map data buffer");
            return;
        }
        m->data = data;
        m->data_cap = snap->data_cap;
    }
    m->type = snap->type;
    m->data_cap = snap->data_cap;
    m->flags = snap->flags;
    if (snap->data_cap > 0 && m->data && snap->pristine.map->data) {
        // Raw external bytes do not participate in precise GC and allowed
        // accessor pairs to be swept. The rooted shadow Map keeps every edge
        // traced while its data buffer follows compaction (D5.3.1, D7.2.2).
        memcpy(m->data, snap->pristine.map->data, (size_t)snap->data_cap);
    }
}

static void js_proto_snapshot_clear_function(JsFunctionSnapshot* snap) {
    if (!snap) return;
    snap->function = NULL;
    snap->properties_map = (Item){0};
    snap->valid = false;
    js_proto_snapshot_clear_map(&snap->props_map);
}

static void js_proto_snapshot_capture_function(JsFunctionSnapshot* snap,
        JsFunction* function) {
    if (!snap || !function) return;
    snap->function = function;
    snap->properties_map = function->properties_map;
    snap->valid = true;
    if (get_type_id(function->properties_map) == LMD_TYPE_MAP) {
        js_proto_snapshot_map(&snap->props_map, function->properties_map.map);
    }
}

static void js_proto_snapshot_restore_function(const JsFunctionSnapshot* snap) {
    if (!snap || !snap->valid || !snap->function) return;
    snap->function->properties_map = snap->properties_map;
    if (snap->props_map.m) js_proto_restore_map(&snap->props_map);
}

static void js_proto_snapshot_clear_prototype_function(
        JsPrototypeFunctionSnapshot* snap) {
    if (!snap) return;
    js_proto_snapshot_clear_function(snap);
    snap->prototype = (Item){0};
    js_proto_snapshot_clear_map(&snap->proto_map);
}

static void js_proto_snapshot_capture_prototype_function(
        JsPrototypeFunctionSnapshot* snap, JsFunction* function) {
    if (!snap || !function) return;
    js_proto_snapshot_capture_function(snap, function);
    snap->prototype = function->prototype;
    if (get_type_id(function->prototype) == LMD_TYPE_MAP) {
        js_proto_snapshot_map(&snap->proto_map, function->prototype.map);
    } else if (get_type_id(function->prototype) == LMD_TYPE_FUNC) {
        // %Function.prototype% is callable; its observable own state lives in
        // the function properties map rather than in a standalone Map.
        JsFunction* prototype_function =
            (JsFunction*)function->prototype.function;
        if (prototype_function &&
                get_type_id(prototype_function->properties_map) == LMD_TYPE_MAP) {
            js_proto_snapshot_map(&snap->proto_map,
                prototype_function->properties_map.map);
        }
    }
}

static void js_proto_snapshot_restore_prototype_function(
        const JsPrototypeFunctionSnapshot* snap) {
    if (!snap || !snap->valid || !snap->function) return;
    snap->function->prototype = snap->prototype;
    snap->function->properties_map = snap->properties_map;
    if (snap->proto_map.m) js_proto_restore_map(&snap->proto_map);
    if (snap->props_map.m) js_proto_restore_map(&snap->props_map);
}

typedef void (*JsSnapshotMapVisitor)(MapSnapshot* snap, void* data);

static void js_proto_snapshot_visit_intrinsic_source_maps(
        JsPrototypeSnapshotState* state, JsSnapshotMapVisitor visit, void* data) {
    if (!state || !visit) return;
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        visit(&state->ctor_snapshots[i].proto_map, data);
        visit(&state->ctor_snapshots[i].props_map, data);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        visit(&state->global_builtin_fn_snapshots[i].props_map, data);
    }
    visit(&state->typed_array_base_proto_snap, data);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        visit(&state->typed_array_per_type_proto_map_snap[i], data);
    }
}

static void js_proto_snapshot_count_function_slots(MapSnapshot* snap,
        void* data) {
    if (!snap || !snap->m || !snap->m->type || !data) return;
    TypeMap* type = (TypeMap*)snap->m->type;
    int* count = (int*)data;
    if (type->length <= 0) return;
    // Every data entry can contribute one function and every virtual accessor
    // can contribute a getter plus a setter, so this is an exact safe bound.
    *count += (int)(type->length * 2);
}

static void js_proto_snapshot_clear_intrinsic_function_snapshots(
        JsPrototypeSnapshotState* state) {
    if (!state) return;
    for (int i = 0; i < state->intrinsic_function_snapshot_capacity; i++) {
        JsPrototypeFunctionSnapshot* snap =
            &state->intrinsic_function_snapshots[i];
        js_proto_snapshot_clear_prototype_function(snap);
    }
    state->intrinsic_function_snapshot_count = 0;
}

static bool js_proto_snapshot_reserve_intrinsic_functions(
        JsPrototypeSnapshotState* state, int capacity) {
    if (!state || capacity <= state->intrinsic_function_snapshot_capacity) {
        return true;
    }
    JsPrototypeFunctionSnapshot* snapshots =
        (JsPrototypeFunctionSnapshot*)mem_calloc((size_t)capacity,
            sizeof(JsPrototypeFunctionSnapshot), MEM_CAT_JS_RUNTIME);
    if (!snapshots) {
        log_error("prototype-snapshot: failed to reserve intrinsic function snapshots");
        return false;
    }
    if (state->intrinsic_function_roots_epoch != 0 && context && context->heap &&
            context->heap->gc &&
            state->intrinsic_function_roots_epoch == js_get_heap_epoch()) {
        js_proto_snapshot_visit_intrinsic_function_root_slots(state,
            heap_unregister_gc_root);
    }
    if (state->intrinsic_function_snapshots) {
        mem_free(state->intrinsic_function_snapshots);
    }
    state->intrinsic_function_snapshots = snapshots;
    state->intrinsic_function_snapshot_capacity = capacity;
    state->intrinsic_function_snapshot_count = 0;
    state->intrinsic_function_roots_epoch = 0;
    return true;
}

static void js_proto_snapshot_add_intrinsic_function(
        JsPrototypeSnapshotState* state, Item function_item) {
    if (!state || get_type_id(function_item) != LMD_TYPE_FUNC) return;
    for (int i = 0; i < state->intrinsic_function_snapshot_count; i++) {
        if (state->intrinsic_function_snapshots[i].function ==
                (JsFunction*)function_item.function) {
            return;
        }
    }
    if (state->intrinsic_function_snapshot_count >=
            state->intrinsic_function_snapshot_capacity) {
        log_error("prototype-snapshot: intrinsic function snapshot capacity exhausted");
        return;
    }

    RootFrame roots(1);
    Rooted<Item> function_root(roots, function_item);
    JsPrototypeFunctionSnapshot* snap =
        &state->intrinsic_function_snapshots[
            state->intrinsic_function_snapshot_count++];
    JsFunction* function = (JsFunction*)function_root.get().function;
    if (!function) {
        state->intrinsic_function_snapshot_count--;
        return;
    }
    js_proto_snapshot_capture_prototype_function(snap, function);
    // Built-in method functions remain reachable through a pristine prototype
    // map. Their own descriptor maps must also reset, or a prior test's
    // `delete method.length` leaks into the next hot-batch realm (D7.2.2).
    snap->function = (JsFunction*)function_root.get().function;
}

static void js_proto_snapshot_collect_intrinsic_functions(MapSnapshot* snap,
        void* data) {
    JsPrototypeSnapshotState* state = (JsPrototypeSnapshotState*)data;
    if (!state || !snap || !snap->m || !snap->m->type) return;
    TypeMap* type = (TypeMap*)snap->m->type;
    FOR_EACH_MAP_FIELD(type, entry) {
        if (jspd_is_deleted(entry)) continue;
        if (jspd_is_accessor(entry)) {
            JsAccessorPair* pair = js_shape_entry_accessor_pair(entry);
            if (!pair) continue;
            js_proto_snapshot_add_intrinsic_function(state, pair->getter);
            js_proto_snapshot_add_intrinsic_function(state, pair->setter);
        } else {
            if (!snap->m->data || entry->byte_offset < 0) continue;
            Item value = _map_read_field(entry, snap->m->data);
            js_proto_snapshot_add_intrinsic_function(state, value);
        }
    }
}

static void js_proto_snapshot_take_intrinsic_function_maps(
        JsPrototypeSnapshotState* state) {
    int capacity = 0;
    js_proto_snapshot_visit_intrinsic_source_maps(state,
        js_proto_snapshot_count_function_slots, &capacity);
    if (!js_proto_snapshot_reserve_intrinsic_functions(state, capacity)) return;
    // The dynamic snapshot slots are native storage, so publish them as exact
    // roots before their pristine Map allocations can trigger collection.
    js_proto_snapshot_ensure_roots();
    js_proto_snapshot_visit_intrinsic_source_maps(state,
        js_proto_snapshot_collect_intrinsic_functions, state);
}

JS_FORWARD_STATIC_EXPRESSION(bool, js_proto_snapshot_map_requires_typemap_detach,
    (const MapSnapshot* snap, Map* map), snap && map && snap->m == map && snap->type == map->type)

extern "C" bool js_proto_snapshot_requires_typemap_detach(Item object) {
    if (!js_active_runtime_state) return false;
    JsPrototypeSnapshotState* state =
        (JsPrototypeSnapshotState*)js_runtime_state.prototype_snapshot_state;
    if (!state || !state->valid) return false;
    Map* map = js_obj_underlying_map(object);
    if (!map) return false;
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        const JsPrototypeFunctionSnapshot* snap = &state->ctor_snapshots[i];
        if (snap->valid &&
                (js_proto_snapshot_map_requires_typemap_detach(&snap->proto_map, map) ||
                 js_proto_snapshot_map_requires_typemap_detach(&snap->props_map, map))) {
            return true;
        }
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        const JsFunctionSnapshot* snap =
            &state->global_builtin_fn_snapshots[i];
        if (snap->valid &&
                js_proto_snapshot_map_requires_typemap_detach(&snap->props_map, map)) {
            return true;
        }
    }
    for (int i = 0; i < state->intrinsic_function_snapshot_count; i++) {
        const JsPrototypeFunctionSnapshot* snap =
            &state->intrinsic_function_snapshots[i];
        if (snap->valid &&
                (js_proto_snapshot_map_requires_typemap_detach(&snap->proto_map, map) ||
                 js_proto_snapshot_map_requires_typemap_detach(&snap->props_map, map))) {
            return true;
        }
    }
    if (js_proto_snapshot_map_requires_typemap_detach(
            &state->typed_array_base_proto_snap, map)) {
        return true;
    }
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        if (js_proto_snapshot_map_requires_typemap_detach(
                &state->typed_array_per_type_proto_map_snap[i], map)) {
            return true;
        }
    }
    return false;
}

static void js_proto_snapshot_take_locked() {
    js_proto_snapshot_ensure_roots();
    js_proto_snapshot_valid = true;
    js_proto_snapshot_clear_intrinsic_function_snapshots(
        js_proto_snapshot_state());
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        JsPrototypeFunctionSnapshot* s = &js_ctor_snapshots[i];
        js_proto_snapshot_clear_prototype_function(s);
        Item ci = js_constructor_cache_at(i);
        if (ci.item == 0 || ci.item == ItemNull.item) continue;
        JsFunction* ctor = (JsFunction*)ci.function;
        if (!ctor) continue;
        js_proto_snapshot_capture_prototype_function(s, ctor);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        JsFunctionSnapshot* s = &js_global_builtin_fn_snapshots[i];
        js_proto_snapshot_clear_function(s);
        Item function_item = global_builtin_fn_cache_at(i);
        if (get_type_id(function_item) != LMD_TYPE_FUNC) continue;
        JsFunction* function = (JsFunction*)function_item.function;
        if (!function) continue;
        js_proto_snapshot_capture_function(s, function);
    }
    // %TypedArray% intrinsic + its prototype + per-type prototypes
    js_typed_array_base_snap = js_typed_array_base;
    js_typed_array_base_proto_item_snap = js_typed_array_base_proto;
    js_proto_snapshot_clear_map(&js_typed_array_base_proto_snap);
    if (js_typed_array_base_proto.item != 0 && get_type_id(js_typed_array_base_proto) == LMD_TYPE_MAP) {
        js_proto_snapshot_map(&js_typed_array_base_proto_snap, js_typed_array_base_proto.map);
    }
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        Item p = js_typed_array_per_type_proto_at(i);
        js_typed_array_per_type_proto_snap[i] = p;
        js_proto_snapshot_clear_map(
            &js_typed_array_per_type_proto_map_snap[i]);
        if (p.item != 0 && get_type_id(p) == LMD_TYPE_MAP) {
            js_proto_snapshot_map(&js_typed_array_per_type_proto_map_snap[i], p.map);
        }
    }
    js_proto_snapshot_take_intrinsic_function_maps(js_proto_snapshot_state());
}

static void js_proto_snapshot_restore_locked() {
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        JsPrototypeFunctionSnapshot* s = &js_ctor_snapshots[i];
        js_proto_snapshot_restore_prototype_function(s);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        JsFunctionSnapshot* s = &js_global_builtin_fn_snapshots[i];
        // Global catalog functions survive hot reset for identity. Their own
        // maps must therefore be restored too: a test-local delete of
        // encodeURI.length otherwise poisons the next test (D7.2.2).
        js_proto_snapshot_restore_function(s);
    }
    JsPrototypeSnapshotState* state = js_proto_snapshot_state();
    for (int i = 0; state && i < state->intrinsic_function_snapshot_count; i++) {
        JsPrototypeFunctionSnapshot* s =
            &state->intrinsic_function_snapshots[i];
        js_proto_snapshot_restore_prototype_function(s);
    }
    js_typed_array_base = js_typed_array_base_snap;
    js_typed_array_base_proto = js_typed_array_base_proto_item_snap;
    if (js_typed_array_base_proto_snap.m) js_proto_restore_map(&js_typed_array_base_proto_snap);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        js_typed_array_per_type_proto_at(i) = js_typed_array_per_type_proto_snap[i];
        if (js_typed_array_per_type_proto_map_snap[i].m)
            js_proto_restore_map(&js_typed_array_per_type_proto_map_snap[i]);
    }
}

extern "C" void js_reset_constructor_prototypes() {
    if (!js_proto_snapshot_valid) {
        if (!js_input || !js_input->pool) return;
        js_proto_snapshot_bootstrap_constructors();
        if (!js_ctor_cache_init) return;
        // First call after preamble: capture snapshot. State is already correct.
        js_proto_snapshot_take_locked();
        js_intrinsic_state_reset();
        // Still clear globalThis so it's regenerated against the snapshotted prototypes.
        js_reset_existing_root_slot(&js_global_environment_state->roots,
            JS_GLOBAL_ENV_GLOBAL_THIS, (Item){0});
        return;
    }
    // Subsequent calls: restore snapshot (preserves Map* identity).
    js_proto_snapshot_restore_locked();
    js_intrinsic_state_reset();
    js_reset_existing_root_slot(&js_global_environment_state->roots,
        JS_GLOBAL_ENV_GLOBAL_THIS, (Item){0});
}

JS_FORWARD_EXPRESSION(bool, js_proto_snapshot_is_valid, (void), js_proto_snapshot_valid)

// Invalidate snapshot — must be called before pool/heap teardown that frees
// the underlying ctor / Map allocations (e.g. crash recovery in batch mode).
// After this, the next js_reset_constructor_prototypes() will take a fresh
// snapshot rather than restore from stale pointers.
extern "C" void js_proto_snapshot_invalidate() {
    js_proto_snapshot_valid = false;
    js_intrinsic_proto_cache_reset();
    for (int i = 0; i < JS_CTOR_MAX; i++) {
        js_proto_snapshot_clear_prototype_function(&js_ctor_snapshots[i]);
    }
    for (int i = 0; i < JS_BUILTIN_GLOBAL_MAX; i++) {
        js_proto_snapshot_clear_function(&js_global_builtin_fn_snapshots[i]);
    }
    js_proto_snapshot_clear_intrinsic_function_snapshots(
        js_proto_snapshot_state());
    js_typed_array_base_snap = (Item){0};
    js_typed_array_base_proto_item_snap = (Item){0};
    js_proto_snapshot_clear_map(&js_typed_array_base_proto_snap);
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++) {
        js_typed_array_per_type_proto_snap[i] = (Item){0};
        js_proto_snapshot_clear_map(
            &js_typed_array_per_type_proto_map_snap[i]);
    }
}

// Get the per-type prototype for a given typed array element type.
// Creates it lazily if needed.



extern "C" Item js_get_typed_array_base() {
    Item shared = mvp_lmd_realm_intrinsic("TypedArray", 10);
    if (get_type_id(shared) == LMD_TYPE_FUNC) return shared;
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (js_typed_array_base.item != 0) return js_typed_array_base;
    // Create the %TypedArray% intrinsic function object
    JsFunction* fn = (JsFunction*)pool_calloc(js_input->pool, sizeof(JsFunction));
    js_function_init_abi(fn);
    JsCallableCode* code = js_fn_code_ensure(fn);
    if (!code) return ItemError;
    code->func_ptr = (void*)js_ctor_placeholder;
    code->param_count = 0;
    code->formal_length = -1;
    code->intrinsic_class = JS_CLASS_TYPED_ARRAY;
    fn->name = heap_create_name("TypedArray", 10);
    js_fn_native_ensure(fn)->call = js_typed_array_base_call_body;
    js_fn_native_ensure(fn)->construct = js_typed_array_base_construct_body;
    js_fn_native_ensure(fn)->policy = JS_NATIVE_CALL_BODY;
    // %TypedArray% is cached immediately, so its capability slots must already
    // be final even though its prototype is initialized lazily afterwards.
    js_function_finalize_capabilities(fn);
    js_typed_array_base = (Item){.function = (Function*)fn};
    // Eagerly initialize %TypedArray%.prototype so it's available before any
    // concrete TypedArray prototype chain is set up (e.g., Object.getPrototypeOf(Int8Array).prototype)
    js_get_typed_array_base_proto();
    return js_typed_array_base;
}

// Defined in js_runtime.cpp — populates %TypedArray%.prototype with proper Array builtins
extern "C" void js_populate_typed_array_base_proto(Item proto, Item base_ctor);

extern "C" Item js_get_typed_array_base_proto() {
    Item shared = mvp_lmd_realm_intrinsic("TypedArray", 10);
    if (get_type_id(shared) == LMD_TYPE_FUNC) return js_get_name_id(shared, JS_NAME_PROTOTYPE);
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (js_typed_array_base_proto.item != 0) return js_typed_array_base_proto;
    js_typed_array_base_proto = js_new_object();
    // Set __is_proto__ marker
    js_set_name_key(js_typed_array_base_proto, "__is_proto__", 12, (Item){.item = b2it(true)});
    // publish the descriptor and its rooted constructor slot together (D6.3.3).
    Item base = js_get_typed_array_base();
    JS_RETURN_IF_ERROR(base);
    JS_RETURN_IF_ERROR(js_initialize_native_constructor_prototype(base, js_typed_array_base_proto));

    // Populate methods on %TypedArray%.prototype and static methods on %TypedArray%
    js_populate_typed_array_base_proto(js_typed_array_base_proto, base);

    return js_typed_array_base_proto;
}

static void js_typed_array_base_reset() {
    js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
        JS_REALM_SLOT_TYPED_ARRAY_BASE, (Item){0});
    js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
        JS_REALM_SLOT_TYPED_ARRAY_BASE_PROTOTYPE, (Item){0});
    for (int i = 0; i < JS_TYPED_ARRAY_TYPE_COUNT; i++)
        js_reset_existing_root_slot(&js_runtime_state.realm_slots.values,
            JS_REALM_SLOT_TYPED_ARRAY_PROTO_INT8 + i, (Item){0});
}

// Get/create per-type prototype for a typed array element type.
// Sets constructor → concrete constructor, BYTES_PER_ELEMENT, __proto__ → %TypedArray%.prototype
extern "C" Item js_get_typed_array_per_type_proto(int element_type) {
    if (element_type >= 0 && element_type < JS_TYPED_ARRAY_TYPE_COUNT) {
        const JsTypedArraySpec* spec = js_typed_array_spec((JsTypedArrayType)element_type);
        Item shared = mvp_lmd_realm_intrinsic(spec->name, strlen(spec->name));
        if (get_type_id(shared) == LMD_TYPE_FUNC) return js_get_name_id(shared, JS_NAME_PROTOTYPE);
    }
    if (element_type < 0 || element_type >= JS_TYPED_ARRAY_TYPE_COUNT) return js_get_typed_array_base_proto();
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    if (js_typed_array_per_type_proto_at(element_type).item != 0) {
        return js_typed_array_per_type_proto_at(element_type);
    }

    // Determine constructor name and BYTES_PER_ELEMENT
    const char* ctor_name = NULL;
    int ctor_name_len = 0;
    int bytes_per = 0;
    switch (element_type) {
        case JS_TYPED_INT8: ctor_name = "Int8Array";                   ctor_name_len = 9;  bytes_per = 1; break;
        case JS_TYPED_UINT8: ctor_name = "Uint8Array";                 ctor_name_len = 10; bytes_per = 1; break;
        case JS_TYPED_INT16: ctor_name = "Int16Array";                 ctor_name_len = 10; bytes_per = 2; break;
        case JS_TYPED_UINT16: ctor_name = "Uint16Array";               ctor_name_len = 11; bytes_per = 2; break;
        case JS_TYPED_INT32: ctor_name = "Int32Array";                 ctor_name_len = 10; bytes_per = 4; break;
        case JS_TYPED_UINT32: ctor_name = "Uint32Array";               ctor_name_len = 11; bytes_per = 4; break;
        case JS_TYPED_FLOAT32: ctor_name = "Float32Array";             ctor_name_len = 12; bytes_per = 4; break;
        case JS_TYPED_FLOAT64: ctor_name = "Float64Array";             ctor_name_len = 12; bytes_per = 8; break;
        case JS_TYPED_UINT8_CLAMPED: ctor_name = "Uint8ClampedArray";  ctor_name_len = 17; bytes_per = 1; break;
        case JS_TYPED_BIGINT64: ctor_name = "BigInt64Array";           ctor_name_len = 13; bytes_per = 8; break;
        case JS_TYPED_BIGUINT64: ctor_name = "BigUint64Array";         ctor_name_len = 14; bytes_per = 8; break;
        case JS_TYPED_FLOAT16: ctor_name = "Float16Array";             ctor_name_len = 12; bytes_per = 2; break;
        default: return js_get_typed_array_base_proto();
    }

    Item base_proto = js_get_typed_array_base_proto();
    if (item_is_error(base_proto)) return base_proto;
    Item per_type = js_new_object();
    js_typed_array_per_type_proto_at(element_type) = per_type;

    // Set __proto__ to %TypedArray%.prototype
    js_set_name_key(per_type, "__proto__", 9, base_proto);

    // Get the concrete constructor (e.g., Int8Array) and set it as .constructor
    Item ctor_name_item = js_name_item(ctor_name, ctor_name_len);
    Item ctor = js_get_constructor(ctor_name_item);
    Item ctor_key = js_name_item("constructor", 11);
    js_set_key_default(per_type, ctor_key, ctor);
    js_mark_non_enumerable(per_type, ctor_key);

    // Set BYTES_PER_ELEMENT on the per-type prototype
    Item bpe_key = js_name_item("BYTES_PER_ELEMENT", 17);
    Item bpe_val = (Item){.item = i2it(bytes_per)};
    js_set_key_default(per_type, bpe_key, bpe_val);
    js_mark_non_enumerable(per_type, bpe_key);
    js_mark_non_writable(per_type, bpe_key);
    js_mark_non_configurable(per_type, bpe_key);

    // Also set BYTES_PER_ELEMENT on the constructor itself (static property)
    js_func_init_property(ctor, bpe_key, bpe_val);
    js_mark_non_enumerable(ctor, bpe_key);
    js_mark_non_writable(ctor, bpe_key);
    js_mark_non_configurable(ctor, bpe_key);

    // Publishing only the hidden construct payload left the public prototype
    // slot null after a hot snapshot restore. Initialize both views in the
    // shared native-constructor transaction (D6.4.3, D7.2.2).
    Item initialized_proto =
        js_initialize_native_constructor_prototype(ctor, per_type);
    if (item_is_error(initialized_proto)) return initialized_proto;

    return per_type;
}

// Forward declarations for functions in js_runtime.cpp used by constructor population
extern "C" void js_populate_constructor_statics(Item ctor_item, const char* ctor_name, int ctor_len);

// Populate Number constructor with own properties (constants + static methods)
// so they appear via hasOwnProperty, Object.getOwnPropertyDescriptor, etc.
static void js_populate_number_ctor(Item fn_item) {
    // Constants: non-enumerable, non-writable, non-configurable
    struct { const char* name; int len; double value; } constants[] = {
        {"NEGATIVE_INFINITY", 17, -1.0/0.0},
        {"POSITIVE_INFINITY", 17, 1.0/0.0},
        {"NaN", 3, 0.0/0.0},
        {"MAX_VALUE", 9, 1.7976931348623157e+308},
        {"MIN_VALUE", 9, 5e-324},
        {"MAX_SAFE_INTEGER", 16, 9007199254740991.0},
        {"MIN_SAFE_INTEGER", 16, -9007199254740991.0},
        {"EPSILON", 7, 2.220446049250313e-16},
    };
    for (int i = 0; i < 8; i++) {
        Item key = js_name_item(constants[i].name, constants[i].len);
        js_func_init_property(fn_item, key, push_d(constants[i].value));
        js_mark_non_enumerable(fn_item, key);
        js_mark_non_writable(fn_item, key);
        js_mark_non_configurable(fn_item, key);
    }
    // Static methods: non-enumerable (writable, configurable by default)
    // Fetch via js_get_key_default which triggers js_lookup_constructor_static
    const char* methods[] = {"isFinite", "isNaN", "isInteger", "isSafeInteger", "parseInt", "parseFloat"};
    int method_lens[] = {8, 5, 9, 13, 8, 10};
    for (int i = 0; i < 6; i++) {
        Item key = js_name_item(methods[i], method_lens[i]);
        Item method;
        // ES spec: Number.parseInt === parseInt, Number.parseFloat === parseFloat
        // Use the same global builtin function objects for identity equality
        if (i >= 4) { // parseInt (i=4) and parseFloat (i=5)
            method = js_get_global_builtin_fn_by_id((Item){.item = i2it(
                i == 4 ? JS_BUILTIN_GLOBAL_FN_PARSE_INT : JS_BUILTIN_GLOBAL_FN_PARSE_FLOAT)});
        } else {
            method = js_get_key_default(fn_item, key);
        }
        if (method.item != ItemNull.item && method.item != make_js_undefined().item) {
            js_func_init_property(fn_item, key, method);
            js_mark_non_enumerable(fn_item, key);
        }
    }
}

// Populate Symbol constructor with well-known symbol properties (deferred — called from js_create_constructor)
static void js_populate_symbol_ctor(Item fn_item);

static int js_typed_array_element_type_for_constructor_id(int ctor_id) {
    switch (ctor_id) {
    case JS_CTOR_INT8ARRAY: return JS_TYPED_INT8;
    case JS_CTOR_UINT8ARRAY: return JS_TYPED_UINT8;
    case JS_CTOR_UINT8CLAMPEDARRAY: return JS_TYPED_UINT8_CLAMPED;
    case JS_CTOR_INT16ARRAY: return JS_TYPED_INT16;
    case JS_CTOR_UINT16ARRAY: return JS_TYPED_UINT16;
    case JS_CTOR_INT32ARRAY: return JS_TYPED_INT32;
    case JS_CTOR_UINT32ARRAY: return JS_TYPED_UINT32;
    case JS_CTOR_FLOAT16ARRAY: return JS_TYPED_FLOAT16;
    case JS_CTOR_FLOAT32ARRAY: return JS_TYPED_FLOAT32;
    case JS_CTOR_FLOAT64ARRAY: return JS_TYPED_FLOAT64;
    case JS_CTOR_BIGINT64ARRAY: return JS_TYPED_BIGINT64;
    case JS_CTOR_BIGUINT64ARRAY: return JS_TYPED_BIGUINT64;
    default: return -1;
    }
}

static Item js_create_constructor(const JsBuiltinGlobalSpec* spec) {
    if (!spec || spec->kind != JS_BUILTIN_GLOBAL_CONSTRUCTOR ||
            spec->runtime_id <= 0) return ItemError;
    // Intrinsic constructors are allocated from the realm's own pool, so there
    // is nothing to build without a realm. Saying so is the difference between
    // an absent intrinsic and a null dereference: the DOM core is realm-neutral
    // (ES33) and is reached by Lambda-only documents that have no js_input, and
    // every route into here from such a script -- an element property with no
    // handler, getBoundingClientRect, a keyed result object -- used to fault on
    // js_input->pool a few lines below (ESO81).
    if (!js_input || !js_input->pool) return ItemNull;
    if (!js_realm_intrinsic_slots_ensure_roots()) return ItemError;
    int ctor_id = spec->runtime_id;
    const char* name = spec->name;
    int param_count = spec->param_count;
    if (!js_ctor_cache_init) {
        for (int i = 0; i < JS_CTOR_MAX; i++) js_constructor_cache_at(i) = ItemNull;
        js_ctor_cache_init = true;
    }
    // A cleared root-range slot is zero, not ItemNull, so an emptiness test that
    // only knows ItemNull reads a wiped slot as a cached null and hands it out
    // forever. Zero means empty here, as it does for the generator caches in
    // the same record.
    if (!js_intrinsic_cache_slot_empty(js_constructor_cache_at(ctor_id))) {
        return js_constructor_cache_at(ctor_id);
    }
    js_intrinsic_state_ensure_epoch();
    js_intrinsic_state.initialization_depth++;
    // Allocate directly because intrinsic constructor identity is binding-owned;
    // the shared placeholder body is not a valid cache identity.
    JsFunction* fn = (JsFunction*)pool_calloc(js_input->pool, sizeof(JsFunction));
    js_function_init_abi(fn);
    JsCallableCode* code = js_fn_code_ensure(fn);
    if (!code) return ItemError;
    const JsIntrinsicTargetSpec* target =
        js_intrinsic_target_find(spec->target_id);
    if (!target || !target->call_body) return ItemError;
    // The binding chooses its immutable call/construct capabilities once;
    // runtime_id remains cache/prototype linkage only (D7.2.2).
    js_fn_native_ensure(fn)->call = target->call_body;
    js_fn_native_ensure(fn)->construct = target->construct_body;
    js_fn_native_ensure(fn)->policy = JS_NATIVE_CALL_BODY;
    code->catalog_id = target->catalog_id;
    code->param_count = param_count;
    int typed_array_element_type =
        js_typed_array_element_type_for_constructor_id(ctor_id);
    code->intrinsic_class = (uint8_t)(typed_array_element_type >= 0
        ? JS_CLASS_TYPED_ARRAY
        : (name ? js_class_from_name(name, (int)strlen(name)) : JS_CLASS_NONE));
    if (typed_array_element_type >= 0) {
        // The target owns its concrete element policy; changing `.name` can
        // never redirect TypedArray allocation or species behavior (D7.2.2).
        code->typed_array_element_type_plus_one =
            (uint8_t)(typed_array_element_type + 1);
    }
    code->formal_length = -1; // -1 = use param_count for .length
    fn->env = NULL;
    fn->env_size = 0;
    fn->prototype = ItemNull;
    // NOTE: bound_this left as 0 (from pool_calloc). Do NOT set to ItemNull
    // because ItemNull.item is non-zero and bound check uses truthy test.
    fn->name = heap_create_name(name, strlen(name));
    // Constructor-cache publication is the point where call and construct
    // capabilities become immutable executable metadata under D7.2.2.
    js_function_finalize_capabilities(fn);
    Item fn_item = (Item){.function = (Function*)fn};
    js_constructor_cache_at(ctor_id) = fn_item;
    // Populate constructor-specific own properties
    if (ctor_id == JS_CTOR_NUMBER) js_populate_number_ctor(fn_item);
    if (ctor_id == JS_CTOR_SYMBOL) js_populate_symbol_ctor(fn_item);
    if (ctor_id == JS_CTOR_EVENT || ctor_id == JS_CTOR_CUSTOM_EVENT) {
        RootFrame roots(1);
        // Static phase constants on Event / CustomEvent constructor + prototype.
        struct { const char* n; int v; } ph[] = {
            {"NONE", 0}, {"CAPTURING_PHASE", 1}, {"AT_TARGET", 2}, {"BUBBLING_PHASE", 3}
        };
        Rooted<Item> proto_root(roots, js_new_object());
        for (int i = 0; i < 4; i++) {
            Item k = js_name_item(ph[i].n, strlen(ph[i].n));
            Item v = (Item){.item = i2it(ph[i].v)};
            js_func_init_property(fn_item, k, v);
            js_set_key_default(proto_root.get(), k, v);
        }
        // .constructor on prototype points back to the function.
        js_set_name_key(proto_root.get(), "constructor", 11, fn_item);
        JsFunction* event_ctor = (JsFunction*)fn_item.function;
        event_ctor->prototype = proto_root.get();
        // Constructors are pool-owned and invisible to precise GC; their
        // lazily built Event prototype therefore needs an explicit root slot.
        js_function_root_item_if_needed(event_ctor, &event_ctor->prototype);
    }
    // Populate static methods as own properties for all constructors
    if (ctor_id == JS_CTOR_EVENT_TARGET || ctor_id == JS_CTOR_MESSAGE_EVENT ||
            ctor_id == JS_CTOR_STORAGE_EVENT ||
            ctor_id == JS_CTOR_SUBMIT_EVENT || ctor_id == JS_CTOR_FORM_DATA_EVENT ||
            ctor_id == JS_CTOR_TOGGLE_EVENT || ctor_id == JS_CTOR_PROGRESS_EVENT ||
            ctor_id == JS_CTOR_COMMAND_EVENT ||
            ctor_id == JS_CTOR_SECURITY_POLICY_VIOLATION_EVENT ||
            ctor_id == JS_CTOR_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT) {
        RootFrame roots(1);
        Rooted<Item> prototype(roots, js_new_object());
        js_initialize_native_constructor_prototype(fn_item, prototype.get());
        js_set_key_cstr(prototype.get(), "constructor", fn_item);
        js_mark_non_enumerable(prototype.get(), js_name_item("constructor"));
        if (ctor_id != JS_CTOR_EVENT_TARGET) {
            // Publish Web IDL inheritance before script can see the constructor.
            // A first instance must not overwrite an author's prototype edits.
            js_set_prototype(fn_item, js_get_constructor(js_name_item("Event")));
            js_set_prototype(prototype.get(), js_get_intrinsic_prototype_for_class(JS_CLASS_EVENT));
            Item* slot = js_intrinsic_prototype_slot(code->intrinsic_class);
            if (slot) *slot = prototype.get();
        }
        if (ctor_id == JS_CTOR_EVENT_TARGET) js_event_target_install_methods(prototype.get());
        else if (ctor_id == JS_CTOR_MESSAGE_EVENT) js_message_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_STORAGE_EVENT) js_storage_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_SUBMIT_EVENT || ctor_id == JS_CTOR_FORM_DATA_EVENT)
            js_form_event_install_prototype(prototype.get(), ctor_id == JS_CTOR_FORM_DATA_EVENT);
        else if (ctor_id == JS_CTOR_TOGGLE_EVENT) js_toggle_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_PROGRESS_EVENT) js_progress_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_COMMAND_EVENT) js_command_event_install_prototype(prototype.get());
        else if (ctor_id == JS_CTOR_SECURITY_POLICY_VIOLATION_EVENT)
            js_security_policy_violation_event_install_prototype(prototype.get());
        else js_content_visibility_event_install_prototype(prototype.get());
    }
    js_populate_constructor_statics(fn_item, name, strlen(name));
    if (ctor_id == JS_CTOR_REGEXP) {
        Item initialized = js_regexp_install_legacy_properties(fn_item);
        if (item_is_error(initialized)) {
            js_intrinsic_state.initialization_depth--;
            return initialized;
        }
    }
    // TypedArray constructors: set up per-type prototype with constructor + BYTES_PER_ELEMENT
    if (typed_array_element_type >= 0) {
        // js_get_typed_array_per_type_proto sets fn->prototype and adds BYTES_PER_ELEMENT
        js_get_typed_array_per_type_proto(typed_array_element_type);
    }
    // Error.captureStackTrace — V8-specific no-op stub (sets .stack on target)
    if (ctor_id == JS_CTOR_ERROR) {
        Item cst_fn = js_new_native_function(js_error_captureStackTrace);
        Item cst_key = js_name_item("captureStackTrace", 17);
        js_func_init_property(fn_item, cst_key, cst_fn);
        // stack capture is eager in LambdaJS, so the V8 default limit must be
        // materialized on Error before diagnostic-heavy tests recurse deeply.
        js_func_init_property(fn_item,
            js_name_item("stackTraceLimit", 15),
            (Item){.item = i2it(10)});
    }
    js_intrinsic_state.initialization_depth--;
    return fn_item;
}

extern "C" Item js_get_constructor(Item name_item) {
    if (get_type_id(name_item) != LMD_TYPE_STRING) return make_js_undefined();
    String* name = it2s(name_item);
    if (!name) return make_js_undefined();

    const JsBuiltinGlobalSpec* spec = js_builtin_global_find(name->chars, (int)name->len);
    if (spec && spec->kind == JS_BUILTIN_GLOBAL_CONSTRUCTOR && spec->runtime_id > 0) {
        Item shared = mvp_lmd_realm_intrinsic(name->chars, name->len);
        if (get_type_id(shared) == LMD_TYPE_FUNC) return shared;
        return js_create_constructor(spec);
    }
    return make_js_undefined();
}

static bool js_intrinsic_proto_ctor_name_for_class(JsClass cls, const char** out_name, int* out_len) {
    const char* name = js_class_to_name(cls);
    if (!name) return false;
    *out_name = name;
    *out_len = (int)strlen(name);
    return true;
}

Item js_get_constructor_intrinsic_prototype(Item ctor) {
    if (get_type_id(ctor) != LMD_TYPE_FUNC) return ItemNull;
    // the intrinsic owner may expose an MVP callable with no JsFunction tail.
    JsFunction* fn = function_has_abi(ctor.function, FN_ENTRY_ABI_JS_FUNCTION)
        ? (JsFunction*)ctor.function : NULL;
    if (fn && (get_type_id(fn->prototype) == LMD_TYPE_MAP ||
            get_type_id(fn->prototype) == LMD_TYPE_FUNC)) return fn->prototype;
    Item proto = js_get_name_id(ctor, JS_NAME_PROTOTYPE);
    if (js_is_object_value(proto)) return proto;
    if (fn && (get_type_id(fn->prototype) == LMD_TYPE_MAP ||
            get_type_id(fn->prototype) == LMD_TYPE_FUNC)) return fn->prototype;
    return ItemNull;
}

static JsClass js_intrinsic_prototype_parent_class(JsClass cls) {
    switch (cls) {
        case JS_CLASS_CUSTOM_EVENT:
        case JS_CLASS_UI_EVENT:
        case JS_CLASS_TRANSITION_EVENT:
        case JS_CLASS_ANIMATION_EVENT:
        case JS_CLASS_CONTENT_VISIBILITY_AUTO_STATE_CHANGE_EVENT:
        case JS_CLASS_WEBGL_CONTEXT_EVENT:
        case JS_CLASS_MESSAGE_EVENT:
        case JS_CLASS_STORAGE_EVENT:
        case JS_CLASS_SUBMIT_EVENT:
        case JS_CLASS_FORM_DATA_EVENT:
        case JS_CLASS_TOGGLE_EVENT:
        case JS_CLASS_PROGRESS_EVENT:
        case JS_CLASS_COMMAND_EVENT:
        case JS_CLASS_SECURITY_POLICY_VIOLATION_EVENT:
            return JS_CLASS_EVENT;
        case JS_CLASS_FOCUS_EVENT:
        case JS_CLASS_MOUSE_EVENT:
        case JS_CLASS_KEYBOARD_EVENT:
        case JS_CLASS_COMPOSITION_EVENT:
        case JS_CLASS_INPUT_EVENT:
        case JS_CLASS_TOUCH_EVENT:
            return JS_CLASS_UI_EVENT;
        case JS_CLASS_WHEEL_EVENT:
        case JS_CLASS_POINTER_EVENT:
            return JS_CLASS_MOUSE_EVENT;
        default:
            return JS_CLASS_NONE;
    }
}

Item js_set_intrinsic_prototype_for_class(int class_id, Item prototype) {
    if (class_id <= (int)JS_CLASS_NONE || class_id >= (int)JS_CLASS__COUNT ||
            !js_is_object_value(prototype)) return ItemError;
    RootFrame roots(1);
    Rooted<Item> value(roots, prototype);
    js_intrinsic_state_ensure_epoch();
    Item* slot = js_intrinsic_prototype_slot(class_id);
    if (!slot) return ItemError;
    // dynamically installed interfaces are absent from the static constructor catalog.
    *slot = value.get();
    return value.get();
}

extern "C" Item js_get_intrinsic_prototype_for_class(int class_id) {
    if (class_id <= (int)JS_CLASS_NONE || class_id >= (int)JS_CLASS__COUNT) return ItemNull;
    js_intrinsic_state_ensure_epoch();
    JsClass cls = (JsClass)class_id;
    if (cls == JS_CLASS_TYPED_ARRAY) return js_get_typed_array_base_proto();
    if (cls == JS_CLASS_PERFORMANCE_ENTRY) return js_performance_resources()->entry_prototype;
    if (cls == JS_CLASS_PERFORMANCE_RESOURCE_TIMING)
        return js_get_constructor_intrinsic_prototype(*js_realm_slot(&js_runtime_state.realm_slots,
            JS_REALM_SLOT_PERFORMANCE_RESOURCE_TIMING_CONSTRUCTOR));
    if (cls == JS_CLASS_PERFORMANCE_MARK || cls == JS_CLASS_PERFORMANCE_MEASURE) {
        JsPerformanceState* state = js_performance_resources();
        return js_get_constructor_intrinsic_prototype(cls == JS_CLASS_PERFORMANCE_MARK ? state->mark_constructor : state->measure_constructor);
    }
    static const struct { JsClass brand; const char* name; } intl_types[] = {
        {JS_CLASS_INTL_LOCALE, "Locale"}, {JS_CLASS_INTL_NUMBER_FORMAT, "NumberFormat"},
        {JS_CLASS_INTL_PLURAL_RULES, "PluralRules"},
        {JS_CLASS_INTL_LIST_FORMAT, "ListFormat"},
    };
    for (const auto& type : intl_types) if (cls == type.brand)
        return js_get_constructor_intrinsic_prototype(js_get_key_cstr(js_get_intl_object_value(), type.name));
    const char* name = NULL;
    int len = 0;
    if (!js_intrinsic_proto_ctor_name_for_class(cls, &name, &len)) return ItemNull;
    Item shared = mvp_lmd_realm_intrinsic(name, len);
    if (get_type_id(shared) == LMD_TYPE_FUNC)
        return js_get_constructor_intrinsic_prototype(shared);
    Item* cached_slot = js_intrinsic_prototype_slot(class_id);
    if (!cached_slot) return ItemNull;
    if (!js_intrinsic_cache_slot_empty(*cached_slot)) return *cached_slot;
    if (js_intrinsic_state.prototype_resolving[class_id]) return ItemNull;
    js_intrinsic_state.prototype_resolving[class_id] = true;
    Item ctor = js_get_constructor(js_name_item(name, len));
    if (!js_intrinsic_cache_slot_empty(*cached_slot)) {
        js_intrinsic_state.prototype_resolving[class_id] = false;
        return *cached_slot;
    }
    Item proto = js_get_constructor_intrinsic_prototype(ctor);
    JsClass parent_class = js_intrinsic_prototype_parent_class(cls);
    if (get_type_id(proto) == LMD_TYPE_MAP && parent_class != JS_CLASS_NONE) {
        RootFrame roots(2);
        Rooted<Item> proto_root(roots, proto);
        Rooted<Item> parent_root(roots,
            js_get_intrinsic_prototype_for_class((int)parent_class));
        // Intrinsic subclass prototypes need their actual parent identity;
        // class bytes cannot substitute for OrdinaryHasInstance (D7.2.2).
        if (get_type_id(parent_root.get()) == LMD_TYPE_MAP) {
            js_set_prototype(proto_root.get(), parent_root.get());
        }
        proto = proto_root.get();
    }
    if (js_is_object_value(proto)) {
        *cached_slot = proto;
    }
    js_intrinsic_state.prototype_resolving[class_id] = false;
    return proto;
}

static void js_intrinsic_invalidate_class(int class_id, Item key) {
    if (class_id <= (int)JS_CLASS_NONE || class_id >= (int)JS_CLASS__COUNT) return;
    js_intrinsic_state.mutation_versions[class_id] =
        js_intrinsic_next_mutation_version();
    if (class_id != (int)JS_CLASS_ARRAY) return;

    NameId key_name_id = js_key_is_symbol(key) ? js_symbol_name_id(key)
        : (get_type_id(key) == LMD_TYPE_STRING ? property_key_id(it2s(key)) : NAME_ID_NONE);
    if (key_name_id == js_well_known_symbol_name_id(1)) {
        g_array_sym_iter_ever_set = 1;
    }
}

static bool js_intrinsic_cached_prototype_matches(Item object,
        int class_id) {
    Item* prototype = js_intrinsic_prototype_slot_existing(class_id);
    return prototype && prototype->item != 0 &&
        prototype->item == object.item;
}

static bool js_intrinsic_invalidate_cached_prototype(Item object, Item key) {
    JsClass class_id = js_class_id(object);
    if (class_id <= JS_CLASS_NONE || class_id >= JS_CLASS__COUNT) return false;
    if (!js_intrinsic_cached_prototype_matches(object, class_id)) return false;
    js_intrinsic_invalidate_class((int)class_id, key);
    // The guarded Array hole path includes Object.prototype. Its mutation
    // therefore also invalidates Array's clean-chain fact.
    if (class_id == JS_CLASS_OBJECT) {
        js_intrinsic_invalidate_class((int)JS_CLASS_ARRAY, key);
    }
    return true;
}

static bool js_intrinsic_invalidate_unknown_prototype(Item object, Item key) {
    // Input-built Maps without JS class metadata are not common runtime
    // receivers. Retain the complete identity scan for them rather than
    // treating an absent class tag as proof that no intrinsic can observe it.
    if (get_type_id(object) != LMD_TYPE_MAP ||
            js_class_id(object) != JS_CLASS_NONE) return false;
    for (int class_id = (int)JS_CLASS_NONE + 1;
         class_id < (int)JS_CLASS__COUNT; class_id++) {
        if (!js_intrinsic_cached_prototype_matches(object, class_id)) continue;
        js_intrinsic_invalidate_class(class_id, key);
        return true;
    }
    return false;
}

extern "C" void js_intrinsic_note_property_mutation(Item object, Item key) {
    // Lazy intrinsic construction uses ordinary property writers; treating
    // those bootstrap stores as user tampering permanently disabled pristine paths.
    if (js_intrinsic_state.initialization_depth > 0) return;
    // Ordinary writes only need to compare against the one intrinsic prototype
    // selected by their immutable class metadata. The legacy all-class scan is
    // retained solely for classless Input Maps, whose representation does not
    // carry a safe class proof.
    js_intrinsic_state_ensure_epoch();
    bool invalidated = js_intrinsic_invalidate_cached_prototype(object, key) ||
        js_intrinsic_invalidate_unknown_prototype(object, key);
    if (!invalidated && get_type_id(object) == LMD_TYPE_MAP &&
        js_class_id(object) == JS_CLASS_ARRAY) {
        if (js_map_own_flag(
            object.map, "__is_proto__", 12, false)) {
            js_intrinsic_invalidate_class((int)JS_CLASS_ARRAY, key);
        }
    }

    if (!js_string_equals(key, "prototype")) return;
    if (get_type_id(object) != LMD_TYPE_FUNC) return;
    for (int ctor_id = 0; ctor_id < JS_CTOR_MAX; ctor_id++) {
        if (js_constructor_cache_at(ctor_id).item == 0 ||
            js_constructor_cache_at(ctor_id).item != object.item) {
            continue;
        }
        // Replacing a constructor prototype invalidates cached identity for all
        // classes because several constructors share intrinsic ancestors.
        js_intrinsic_clear_prototype_slots();
        g_array_sym_iter_ever_set = 1;
        for (int class_id = (int)JS_CLASS_NONE + 1;
             class_id < (int)JS_CLASS__COUNT; class_id++) {
            js_intrinsic_invalidate_class(class_id, key);
        }
        break;
    }
}

extern "C" void js_intrinsic_note_prototype_mutation(Item object) {
    js_intrinsic_note_property_mutation(object, ItemNull);
}

// =============================================================================
// v12: Symbol API
// =============================================================================

#include "lib/hashmap.h"

#define js_symbol_registry (js_runtime_state.operations.symbol_registry)
#define js_symbol_name_index (js_runtime_state.operations.symbol_name_index)

// Indexes are access paths to core Symbols, never a second JS-owned record.
static Symbol* js_symbol_index_entry(const void* entry) {
    return entry ? *(Symbol* const*)entry : NULL;
}

static uint64_t js_symbol_name_index_hash(const void* entry,
        uint64_t seed0, uint64_t seed1) {
    Symbol* symbol = js_symbol_index_entry(entry);
    NameId name_id = symbol ? symbol->name_id : NAME_ID_NONE;
    return hashmap_hash_bytes(&name_id, sizeof(name_id), seed0, seed1);
}

static int js_symbol_name_index_compare(const void* first, const void* second,
        void* udata) {
    (void)udata;
    Symbol* first_symbol = js_symbol_index_entry(first);
    Symbol* second_symbol = js_symbol_index_entry(second);
    return first_symbol && second_symbol &&
        first_symbol->name_id == second_symbol->name_id ? 0 : 1;
}

static uint64_t js_symbol_text_index_hash(const void* entry,
        uint64_t seed0, uint64_t seed1) {
    Symbol* symbol = js_symbol_index_entry(entry);
    return symbol ? hashmap_hash_lenstr(symbol->chars, symbol->len, seed0, seed1) : 0;
}

static int js_symbol_text_index_compare(const void* first, const void* second,
        void* udata) {
    (void)udata;
    Symbol* first_symbol = js_symbol_index_entry(first);
    Symbol* second_symbol = js_symbol_index_entry(second);
    if (!first_symbol || !second_symbol) return 1;
    return hashmap_compare_lenstr(first_symbol->chars, first_symbol->len,
        second_symbol->chars, second_symbol->len);
}

static void js_symbol_name_index_init() {
    if (!js_symbol_name_index) {
        js_symbol_name_index = hashmap_new(sizeof(Symbol*), 16, 0, 0,
            js_symbol_name_index_hash, js_symbol_name_index_compare, NULL, NULL);
    }
}

// well-known symbol IDs (pre-allocated)
#define JS_SYMBOL_ID_ITERATOR       1
#define JS_SYMBOL_ID_TO_PRIMITIVE   2
#define JS_SYMBOL_ID_HAS_INSTANCE   3
#define JS_SYMBOL_ID_TO_STRING_TAG  4
#define JS_SYMBOL_ID_ASYNC_ITERATOR 5
#define JS_SYMBOL_ID_SPECIES        6
#define JS_SYMBOL_ID_MATCH          7
#define JS_SYMBOL_ID_REPLACE        8
#define JS_SYMBOL_ID_SEARCH         9
#define JS_SYMBOL_ID_SPLIT          10
#define JS_SYMBOL_ID_UNSCOPABLES    11
#define JS_SYMBOL_ID_IS_CONCAT_SPREADABLE 12
#define JS_SYMBOL_ID_MATCH_ALL     13
#define JS_SYMBOL_ID_ASYNC_DISPOSE 14
#define JS_SYMBOL_ID_DISPOSE       15

static void js_symbol_text_index_init() {
    if (!js_symbol_registry) {
        js_symbol_registry = hashmap_new(sizeof(Symbol*), 16, 0, 0,
            js_symbol_text_index_hash, js_symbol_text_index_compare, NULL, NULL);
    }
}

extern "C" void js_symbol_registry_batch_reset(void) {
    if (!js_active_runtime_state) return;
    // Indexes borrow Symbols and NamePool records from the active realm Input.
    // Drop them before that Input releases either owner.
    if (js_symbol_registry) {
        hashmap_free(js_symbol_registry);
        js_symbol_registry = NULL;
    }
    if (js_symbol_name_index) {
        hashmap_free(js_symbol_name_index);
        js_symbol_name_index = NULL;
    }
}

JS_FORWARD_STATIC_EXPRESSION(Item, js_make_symbol_item, (Symbol* symbol),
    (Item){.item = y2it(symbol)})

static bool js_is_symbol_item(Item item) {
    if (get_type_id(item) != LMD_TYPE_SYMBOL) return false;
    Symbol* symbol = item.get_safe_symbol();
    return symbol && symbol->kind != SYMBOL_LAMBDA_NAME;
}

static Symbol* js_symbol_item_ptr(Item item) {
    return js_is_symbol_item(item) ? item.get_safe_symbol() : NULL;
}

struct JsWellKnownSymbolSpec {
    const char* name;
    int name_len;
    int symbol_id;
};

static const JsWellKnownSymbolSpec js_well_known_symbol_specs[] = {
    {"iterator", 8, JS_SYMBOL_ID_ITERATOR},
    {"toPrimitive", 11, JS_SYMBOL_ID_TO_PRIMITIVE},
    {"hasInstance", 11, JS_SYMBOL_ID_HAS_INSTANCE},
    {"toStringTag", 11, JS_SYMBOL_ID_TO_STRING_TAG},
    {"asyncIterator", 13, JS_SYMBOL_ID_ASYNC_ITERATOR},
    {"species", 7, JS_SYMBOL_ID_SPECIES},
    {"match", 5, JS_SYMBOL_ID_MATCH},
    {"replace", 7, JS_SYMBOL_ID_REPLACE},
    {"search", 6, JS_SYMBOL_ID_SEARCH},
    {"split", 5, JS_SYMBOL_ID_SPLIT},
    {"unscopables", 11, JS_SYMBOL_ID_UNSCOPABLES},
    {"isConcatSpreadable", 18, JS_SYMBOL_ID_IS_CONCAT_SPREADABLE},
    {"matchAll", 8, JS_SYMBOL_ID_MATCH_ALL},
    {"asyncDispose", 12, JS_SYMBOL_ID_ASYNC_DISPOSE},
    {"dispose", 7, JS_SYMBOL_ID_DISPOSE},
};

static const JsWellKnownSymbolSpec* js_well_known_symbol_spec(uint64_t id) {
    if (id < JS_SYMBOL_ID_ITERATOR || id > JS_SYMBOL_ID_DISPOSE) return NULL;
    return &js_well_known_symbol_specs[id - JS_SYMBOL_ID_ITERATOR];
}

static Symbol* js_symbol_alloc(SymbolKind kind, NameId name_id,
        const char* chars, uint32_t len) {
    if (!js_input || !js_input->pool || (len > 0 && !chars)) return NULL;
    Symbol* symbol = (Symbol*)pool_calloc(js_input->pool, sizeof(Symbol) + len + 1);
    if (!symbol) return NULL;
    symbol->len = len;
    symbol->kind = kind;
    symbol->name_id = name_id;
    if (len > 0) memcpy(symbol->chars, chars, len);
    symbol->chars[len] = '\0';
    return symbol;
}

static NameId js_symbol_create_name_id(const char* chars, uint32_t len) {
    NameRef name = context && context->name_pool
        ? name_pool_create_unique_symbol(context->name_pool, {chars, len}) : NULL;
    return name_ref_id(name);
}

static Symbol* js_symbol_lookup_name_id(NameId name_id) {
    if (name_id == NAME_ID_NONE || !js_symbol_name_index) return NULL;
    Symbol lookup = {};
    lookup.name_id = name_id;
    Symbol* lookup_ptr = &lookup;
    const Symbol* const* found = (const Symbol* const*)hashmap_get(
        js_symbol_name_index, &lookup_ptr);
    return found ? (Symbol*)*found : NULL;
}

static bool js_symbol_index(Symbol* symbol) {
    if (!symbol || symbol->name_id == NAME_ID_NONE) return false;
    js_symbol_name_index_init();
    if (!js_symbol_name_index) return false;
    const Symbol* const* existing = (const Symbol* const*)hashmap_get(
        js_symbol_name_index, &symbol);
    if (existing) return *existing == symbol;
    // hashmap_set returns NULL when it inserts a new entry; only its OOM flag
    // distinguishes that successful insertion from allocation failure.
    (void)hashmap_set(js_symbol_name_index, &symbol);
    return !hashmap_oom(js_symbol_name_index);
}

static bool js_symbol_registry_index(Symbol* symbol) {
    if (!symbol || !js_symbol_registry) return false;
    const Symbol* const* existing = (const Symbol* const*)hashmap_get(
        js_symbol_registry, &symbol);
    if (existing) return *existing == symbol;
    (void)hashmap_set(js_symbol_registry, &symbol);
    return !hashmap_oom(js_symbol_registry);
}

static Symbol* js_well_known_symbol(uint64_t id) {
    const JsWellKnownSymbolSpec* spec = js_well_known_symbol_spec(id);
    NameId name_id = spec ? js_well_known_symbol_name_id((int64_t)id) : NAME_ID_NONE;
    if (!spec || name_id == NAME_ID_NONE) return NULL;
    Symbol* symbol = js_symbol_lookup_name_id(name_id);
    if (symbol) return symbol;

    char chars[64];
    int len = snprintf(chars, sizeof(chars), "Symbol.%s", spec->name);
    if (len < 0 || len >= (int)sizeof(chars)) return NULL;
    symbol = js_symbol_alloc(SYMBOL_JS_WELL_KNOWN, name_id, chars, (uint32_t)len);
    return js_symbol_index(symbol) ? symbol : NULL;
}

extern "C" Item js_well_known_symbol_key(int64_t symbol_id) {
    if (!js_active_runtime_state) return ItemNull;
    Symbol* symbol = js_well_known_symbol((uint64_t)symbol_id);
    return symbol ? js_make_symbol_item(symbol) : ItemNull;
}

extern "C" NameId js_symbol_name_id(Item sym) {
    Symbol* symbol = js_symbol_item_ptr(sym);
    return symbol ? symbol->name_id : NAME_ID_NONE;
}

bool js_symbol_from_name_id(NameId name_id, Item* out_symbol) {
    if (!js_active_runtime_state || name_id == NAME_ID_NONE || !out_symbol) return false;
    Symbol* symbol = js_symbol_lookup_name_id(name_id);
    if (!symbol) {
        for (uint64_t id = JS_SYMBOL_ID_ITERATOR; id <= JS_SYMBOL_ID_DISPOSE; id++) {
            if (js_well_known_symbol_name_id((int64_t)id) != name_id) continue;
            symbol = js_well_known_symbol(id);
            break;
        }
    }
    if (!symbol) return false;
    *out_symbol = js_make_symbol_item(symbol);
    return true;
}

// Populate Symbol constructor with well-known symbol properties
// so they appear via hasOwnProperty, Object.getOwnPropertyDescriptor, etc.
// Per ES §19.4.2: each is {writable: false, enumerable: false, configurable: false}
static void js_populate_symbol_ctor(Item fn_item) {
    for (size_t i = 0; i < sizeof(js_well_known_symbol_specs) /
            sizeof(js_well_known_symbol_specs[0]); i++) {
        const JsWellKnownSymbolSpec* spec = &js_well_known_symbol_specs[i];
        Item key = js_name_item(spec->name, spec->name_len);
        Item value = js_make_symbol_item(js_well_known_symbol(spec->symbol_id));
        js_func_init_property(fn_item, key, value);
        js_mark_non_enumerable(fn_item, key);
        js_mark_non_writable(fn_item, key);
        js_mark_non_configurable(fn_item, key);
    }
}

extern "C" Item js_symbol_create(Item description) {
    return js_symbol_create_with_ops(description, NULL);
}

static const JsSymbolOps js_symbol_default_ops = {js_to_string, js_throw_type_error};

Item js_symbol_create_with_ops(Item description, const JsSymbolOps* supplied_ops) {
    const JsSymbolOps* ops = supplied_ops ? supplied_ops : &js_symbol_default_ops;
    JS_ROOTS(roots, description_root, description, string_root, ItemNull);
    if (description_root.get().item != ITEM_JS_UNDEFINED) {
        string_root.set(ops->string(description_root.get()));
        // Symbol creation performs ToString before allocating its identity;
        // returning a fresh symbol after an abrupt coercion would swallow the
        // user-thrown value and leave a registry entry behind.
        if (item_is_error(string_root.get())) return string_root.get();
    }
    bool has_description = description_root.get().item != ITEM_JS_UNDEFINED;
    String* description_text = has_description ? it2s(string_root.get()) : NULL;
    const char* chars = description_text ? description_text->chars : "";
    uint32_t len = description_text ? description_text->len : 0;
    NameId name_id = js_symbol_create_name_id(chars, len);
    if (name_id == NAME_ID_NONE) {
        return ops->error("failed to allocate symbol property key");
    }
    SymbolKind kind = has_description ? SYMBOL_JS_UNIQUE :
        SYMBOL_JS_UNIQUE_UNDESCRIBED;
    Symbol* symbol = js_symbol_alloc(kind, name_id, chars, len);
    if (!js_symbol_index(symbol)) {
        return ops->error("failed to allocate symbol value");
    }
    return js_make_symbol_item(symbol);
}

extern "C" Item js_symbol_for(Item key) {
    return js_symbol_for_with_ops(key, NULL);
}

Item js_symbol_for_with_ops(Item key, const JsSymbolOps* supplied_ops) {
    const JsSymbolOps* ops = supplied_ops ? supplied_ops : &js_symbol_default_ops;
    JS_ROOTS(roots, key_root, key, string_root, ops->string(key_root.get()));
    if (item_is_error(string_root.get())) return string_root.get();
    if (!js_active_runtime_state) return ops->error("Symbol registry has no active realm");
    js_symbol_text_index_init();
    if (!js_symbol_registry) return ops->error("failed to allocate symbol registry");
    String* s = it2s(string_root.get());
    if (!s) return ops->error("Symbol registry key is not a string");

    size_t iter = 0;
    void* raw = NULL;
    while (hashmap_iter(js_symbol_registry, &iter, &raw)) {
        Symbol* symbol = *(Symbol**)raw;
        if (symbol && hashmap_compare_lenstr(symbol->chars, symbol->len,
                s->chars, s->len) == 0) {
            return js_make_symbol_item(symbol);
        }
    }

    // Registered keys preserve every byte; truncation would merge distinct
    // Symbol.for keys and violate their process-wide identity contract.
    NameId name_id = js_symbol_create_name_id(s->chars, s->len);
    if (name_id == NAME_ID_NONE) {
        return ops->error("failed to allocate registry symbol property key");
    }
    Symbol* symbol = js_symbol_alloc(SYMBOL_JS_REGISTERED, name_id,
        s->chars, s->len);
    if (!js_symbol_index(symbol) || !js_symbol_registry_index(symbol)) {
        return ops->error("failed to allocate registry symbol value");
    }
    return js_make_symbol_item(symbol);
}

extern "C" Item js_symbol_key_for(Item sym) {
    return js_symbol_key_for_with_ops(sym, NULL);
}

Item js_symbol_key_for_with_ops(Item sym, const JsSymbolOps* supplied_ops) {
    const JsSymbolOps* ops = supplied_ops ? supplied_ops : &js_symbol_default_ops;
    if (!js_is_symbol_item(sym))
        return ops->error("Symbol.keyFor requires a Symbol argument");
    if (!js_active_runtime_state) return ops->error("Symbol registry has no active realm");
    js_symbol_text_index_init();
    if (!js_symbol_registry) return ops->error("failed to allocate symbol registry");
    Symbol* symbol = js_symbol_item_ptr(sym);
    // linear scan — the registry is small and entries directly own no record.
    size_t iter = 0;
    void* entry;
    while (hashmap_iter(js_symbol_registry, &iter, &entry)) {
        Symbol* registered = *(Symbol**)entry;
        if (registered == symbol) {
            return js_name_item(registered->chars, registered->len);
        }
    }
    return make_js_undefined();  // not in global registry → undefined per spec
}

static Item js_symbol_render(const Symbol* symbol) {
    if (!symbol || symbol->kind == SYMBOL_JS_UNIQUE_UNDESCRIBED) {
        return js_name_item("Symbol()", 8);
    }
    StrBuf* buffer = strbuf_new_cap((size_t)symbol->len + 8);
    if (!buffer) return ItemError;
    strbuf_append_str(buffer, "Symbol(");
    strbuf_append_str_n(buffer, symbol->chars, symbol->len);
    strbuf_append_char(buffer, ')');
    return js_strbuf_take_item(buffer);
}

extern "C" Item js_symbol_to_string(Item sym) {
    if (!js_is_symbol_item(sym)) {
        return js_name_item("Symbol()", 8);
    }
    return js_symbol_render(js_symbol_item_ptr(sym));
}

// Return the description of a symbol, or undefined if none
extern "C" Item js_symbol_get_description(Item sym) {
    if (!js_is_symbol_item(sym)) return make_js_undefined();
    Symbol* symbol = js_symbol_item_ptr(sym);
    if (!symbol || symbol->kind == SYMBOL_JS_UNIQUE_UNDESCRIBED) {
        return make_js_undefined();
    }
    return js_name_item(symbol->chars, symbol->len);
}

// Return a well-known symbol by its property name on the Symbol constructor.
// e.g. Symbol.iterator → fixed ID=1, Symbol.toPrimitive → fixed ID=2, etc.
// Unlike js_symbol_create(), this always returns the SAME item for a given name.
extern "C" Item js_symbol_builtin_method(int which);

extern "C" Item js_symbol_well_known(Item name) {
    String* s = it2s(name);
    if (s) {
        // Symbol static methods — return builtin functions, not well-known symbols
        if (s->len == 3 && strncmp(s->chars, "for", 3) == 0)
            return js_symbol_builtin_method(0);
        if (s->len == 6 && strncmp(s->chars, "keyFor", 6) == 0)
            return js_symbol_builtin_method(1);
        for (size_t i = 0; i < sizeof(js_well_known_symbol_specs) /
                sizeof(js_well_known_symbol_specs[0]); i++) {
            const JsWellKnownSymbolSpec* spec = &js_well_known_symbol_specs[i];
            if (s->len == (uint32_t)spec->name_len && strncmp(s->chars, spec->name,
                    spec->name_len) == 0) {
                return js_make_symbol_item(js_well_known_symbol(spec->symbol_id));
            }
        }
    }
    // Unknown well-known symbol — create a stable entry via Symbol.for semantics
    return js_symbol_for(name);
}
