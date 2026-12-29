#include "loader_runtime_adapter.hpp"
/**
 * Script Runner for Radiant Layout Engine
 *
 * Extracts inline and external <script> source from the HTML Element* tree
 * and executes it via the Lambda JS transpiler with the DomDocument as the
 * DOM context.
 *
 * External scripts are downloaded (HTTP) or read from disk using the same
 * URL resolution infrastructure as CSS and image loading.
 *
 * Pipeline position:
 *   HTML parse → Element* tree → DomElement* tree → CSS cascade
 *   → execute_document_scripts() → optional post-script recascade → layout
 */
#include "lib/memtrack.h"

#include "radiant/radiant.hpp"
#include "radiant/network_integration.h"
#include "script_timeout.hpp"
#include "script_runner_host.hpp"
#include <assert.h>
#include "../../lambda-data.hpp"
#include "../../js/js_interp.hpp"
#include "../../js/js_source_module.hpp"
#include "../../dom/dom.h"
#include "../../dom/dom_events.h"
#include "../../dom/dom_observers.h"
#include "../../dom/realm/dom_realm.h"
#include "../../js/js_runtime.h"
#include "../../js/js_runtime_state.hpp"
#include "../../js/js_execution.hpp"
#include "../../js/js_host_hooks.h"
#include "../../dom/dom_xhr.h"
#include "../../runtime/transpiler.hpp"
#include "../../runtime/runtime-state.h"
#include "../../runtime/edit_bridge.h"
#include "../../runtime/module_registry.h"
#include "../../runtime/template_registry.h"
#include "../../runtime/concurrency.h"
#include "../../runtime/gc/gc_heap.h"
#include "../../runtime/side_stack.h"
#include "../../runtime/render_map.h"
#include "../../runtime/template_state.h"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/input/css/dom_node.hpp"
#include "lambda/core/mark_reader.hpp"
#include "lambda/input/input.hpp"
#include "lambda/input/input-parsers.h"
#include "lambda/io/mark_builder.hpp"
#include "lib/log.h"
#include "lib/mem_factory.h"
#include "radiant/layout.hpp"  // MAX_LAYOUT_DEPTH — shared DOM-recursion depth cap
#include "lib/arraylist.h"
#include "lib/strbuf.h"
#include "lib/str.h"
#include "lib/dom_image.h"
#include "lib/url.h"
#include "lib/file.h"
#include "lib/hashmap.h"
#include "lib/hashmap_typed.hpp"
#include "radiant/tagged.hpp"
#include "lib/time_util.h"
#include "../../js/js_event_loop.h"
#include "lambda/network/network_resource_manager.h"

#include <cstring>
#include <cstdlib>
#include <signal.h>
#include <setjmp.h>
#ifndef _WIN32
#include <pthread.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <unistd.h>
#include <time.h>
#include <uv.h>
#endif

extern __thread EvalContext* context;
extern __thread Context* input_context;
extern unsigned int g_js_mir_optimize_level;
extern Item transpile_js_module_to_mir(Runtime* runtime, const char* js_source, const char* filename);
extern void js_abandon_active_compile_after_signal(void);

// Crash guard for JS JIT execution (catches SIGSEGV/SIGBUS in compiled code)
// Keep the teardown flag platform-wide because the public cleanup query and
// reset path run on Windows even though the POSIX signal watchdog does not.
static volatile sig_atomic_t js_batch_cleanup_unsafe = 0;
// A watchdog interrupts JIT execution, not libuv queue mutation. Preserve the
// shared loop for its scheduler and fetch-work teardown; only a recovered
// memory fault must abandon native handles without closing them.
static volatile sig_atomic_t js_event_loop_cleanup_unsafe = 0;

#ifndef _WIN32
// nested iframe scripts need their own recovery destination and native owners;
// a child must not overwrite the outer document's guard or watchdog thread.
struct JsExecGuard {
    JsExecGuard* previous;
    sigjmp_buf jmpbuf;
    struct sigaction old_segv, old_bus, old_prof;
    volatile sig_atomic_t guarded, timed_out, started;
    int budget_ms;
    size_t source_len;
    pthread_t watchdog_thread, owner;
    uv_mutex_t watchdog_lock;
    uv_cond_t watchdog_wake;
    bool running, thread_active, handler_installed;
    uint64_t elapsed_cpu_us, arm_cpu_us;
};
static __thread JsExecGuard* js_exec_current = nullptr;

static void js_exec_timeout_handler(int sig) {
    (void)sig;
    JsExecGuard* guard = js_exec_current;
    if (guard && guard->guarded) {
        guard->timed_out = 1;
        // D7.4.3: the next guest boundary returns an error on its own stack.
    }
}

static bool js_exec_watchdog_expired(void) {
    return js_exec_current && js_exec_current->guarded && js_exec_current->timed_out;
}

static void js_exec_crash_handler(int sig, siginfo_t* info, void* ctx) {
    JsExecGuard* guard = js_exec_current;
    if (guard && guard->guarded) {
        // async-signal-safe: use write() instead of log_error()
        const char* msg = (sig == SIGBUS)
            ? "execute_document_scripts: caught SIGBUS during JS execution\n"
            : "execute_document_scripts: caught SIGSEGV during JS execution\n";
        write(STDERR_FILENO, msg, strlen(msg));
        guard->guarded = 0;
        sigaction(SIGSEGV, &guard->old_segv, NULL);
        sigaction(SIGBUS, &guard->old_bus, NULL);
        siglongjmp(guard->jmpbuf, 1);
    }
    // not guarded — forward to previous handler
    // a nested guard may have saved this dispatcher as its previous handler.
    while (guard && guard->previous) guard = guard->previous;
    if (!guard) { signal(sig, SIG_DFL); raise(sig); return; }
    struct sigaction* old = (sig == SIGSEGV) ? &guard->old_segv : &guard->old_bus;
    if (old->sa_flags & SA_SIGINFO) {
        old->sa_sigaction(sig, info, ctx);
    } else if (old->sa_handler != SIG_DFL && old->sa_handler != SIG_IGN) {
        old->sa_handler(sig);
    } else {
        signal(sig, SIG_DFL);
        raise(sig);
    }
}

static bool js_exec_watchdog_process_cpu_us(uint64_t* out_cpu_us) {
    if (!out_cpu_us) return false;
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) != 0) return false;
    *out_cpu_us = (uint64_t)usage.ru_utime.tv_sec * 1000000ULL +
        (uint64_t)usage.ru_utime.tv_usec +
        (uint64_t)usage.ru_stime.tv_sec * 1000000ULL +
        (uint64_t)usage.ru_stime.tv_usec;
    return true;
}

static void* js_exec_watchdog_main(void* arg) {
    JsExecGuard* guard = (JsExecGuard*)arg;
    const uint64_t poll_interval_ns = 10000000;
    uv_mutex_lock(&guard->watchdog_lock);
    while (guard->running) {
        uint64_t current_cpu_us = 0;
        if (!js_exec_watchdog_process_cpu_us(&current_cpu_us)) {
            log_error("script_runner_timeout: process CPU clock became unavailable");
            break;
        }
        uint64_t budget_cpu_us =
            (uint64_t)guard->budget_ms * 1000ULL;
        if (current_cpu_us >= guard->arm_cpu_us &&
                guard->elapsed_cpu_us + current_cpu_us - guard->arm_cpu_us >= budget_cpu_us) {
            // Targeting the owner preserves the sigsetjmp/siglongjmp thread
            // pairing; process-directed SIGPROF can instead hit a compiler worker.
            int signal_status = pthread_kill(guard->owner, SIGPROF);
            if (signal_status != 0) {
                log_error("script_runner_timeout: failed to signal watchdog owner (%d)",
                          signal_status);
            }
            break;
        }
        // Retain periodic CPU checks but wake immediately at a host-layout boundary.
        uv_cond_timedwait(&guard->watchdog_wake, &guard->watchdog_lock, poll_interval_ns);
    }
    uv_mutex_unlock(&guard->watchdog_lock);
    return NULL;
}

static bool js_exec_watchdog_arm(int timeout_ms) {
    JsExecGuard* guard = js_exec_current;
    if (!guard || timeout_ms <= 0 || guard->thread_active) return false;
    if (!js_exec_watchdog_process_cpu_us(&guard->arm_cpu_us)) return false;
    struct sigaction timeout_action;
    memset(&timeout_action, 0, sizeof(timeout_action));
    timeout_action.sa_handler = js_exec_timeout_handler;
    if (sigaction(SIGPROF, &timeout_action, &guard->old_prof) != 0) {
        log_error("script_runner_timeout: failed to install SIGPROF handler");
        return false;
    }
    int sync_status = uv_mutex_init(&guard->watchdog_lock);
    if (sync_status == 0) {
        sync_status = uv_cond_init(&guard->watchdog_wake);
        if (sync_status != 0) uv_mutex_destroy(&guard->watchdog_lock);
    }
    if (sync_status != 0) {
        sigaction(SIGPROF, &guard->old_prof, NULL);
        log_error("script_runner_timeout: failed to initialize watchdog wait (%d)", sync_status);
        return false;
    }
    guard->handler_installed = true;
    guard->owner = pthread_self();
    guard->budget_ms = timeout_ms;
    guard->running = true;
    int create_status = pthread_create(&guard->watchdog_thread, NULL,
                                       js_exec_watchdog_main, guard);
    if (create_status != 0) {
        guard->running = false;
        uv_cond_destroy(&guard->watchdog_wake);
        uv_mutex_destroy(&guard->watchdog_lock);
        sigaction(SIGPROF, &guard->old_prof, NULL);
        guard->handler_installed = false;
        log_error("script_runner_timeout: failed to create CPU watchdog thread (%d)",
                  create_status);
        return false;
    }
    guard->thread_active = true;
    return true;
}

static void js_exec_watchdog_disarm(JsExecGuard* guard = js_exec_current) {
    if (!guard) return;
    // Joining the sender closes the signal-delivery race before the previous
    // action is restored, so a completed document cannot die from late SIGPROF.
    if (guard->thread_active) {
        uv_mutex_lock(&guard->watchdog_lock);
        guard->running = false;
        uv_cond_signal(&guard->watchdog_wake);
        uv_mutex_unlock(&guard->watchdog_lock);
        pthread_join(guard->watchdog_thread, NULL);
        uv_cond_destroy(&guard->watchdog_wake);
        uv_mutex_destroy(&guard->watchdog_lock);
        uint64_t now = 0;
        if (js_exec_watchdog_process_cpu_us(&now) && now >= guard->arm_cpu_us) {
            guard->elapsed_cpu_us += now - guard->arm_cpu_us;
        }
        guard->thread_active = false;
    }
    if (guard->handler_installed) {
        sigaction(SIGPROF, &guard->old_prof, NULL);
        guard->handler_installed = false;
    }
}

static void js_exec_watchdog_add_module_source(size_t source_length) {
    JsExecGuard* guard = js_exec_current;
    if (!guard || !guard->guarded || source_length == 0) return;
    if (source_length > SIZE_MAX - guard->source_len) {
        guard->source_len = SIZE_MAX;
    } else {
        guard->source_len += source_length;
    }
    if (!guard->started) return;
    int expanded_budget = radiant_script_exec_timeout_ms(
        guard->source_len);
    if (expanded_budget <= guard->budget_ms) return;

    uv_mutex_lock(&guard->watchdog_lock);
    guard->budget_ms = expanded_budget;
    uv_mutex_unlock(&guard->watchdog_lock);
    log_info("script_runner_timeout: module graph %zu bytes gets %dms watchdog",
        guard->source_len, expanded_budget);
}

static void js_exec_watchdog_begin_user_code(void) {
    if (js_exec_current) {
        js_exec_current->started = js_exec_watchdog_arm(js_exec_current->budget_ms);
    }
}

class JsExecGuardScope {
    // recovery changes fields after sigsetjmp; heap storage keeps them defined
    // after the jump and gives the watchdog thread a stable owner.
    lam::Temp<JsExecGuard> guard;
public:
    JsExecGuardScope() : guard((JsExecGuard*)mem_calloc(1, sizeof(JsExecGuard), MEM_CAT_EVAL)) {
        if (!guard) return;
        guard->previous = js_exec_current;
        js_exec_watchdog_disarm(guard->previous);
        js_exec_current = guard.get();
        js_set_execution_interrupt_check(js_exec_watchdog_expired);
    }
    ~JsExecGuardScope() {
        if (!guard) return;
        js_exec_watchdog_disarm(guard.get());
        js_exec_current = guard->previous;
        js_set_execution_interrupt_check(js_exec_current ? js_exec_watchdog_expired : nullptr);
        js_set_document_source_load_observer(js_exec_current && js_exec_current->guarded
            ? js_exec_watchdog_add_module_source : nullptr);
        if (js_exec_current && js_exec_current->guarded &&
                js_exec_current->started && !js_exec_current->timed_out) {
            js_exec_watchdog_begin_user_code();
        }
    }
    bool valid() const { return (bool)guard; }
    JsExecGuardScope(const JsExecGuardScope&) = delete;
    JsExecGuardScope& operator=(const JsExecGuardScope&) = delete;
};
#endif  // !_WIN32

extern "C" bool script_runner_suspend_js_watchdog(void) {
#ifndef _WIN32
    if (!js_exec_current || !js_exec_current->guarded || !js_exec_current->started) return false;
    js_exec_current->started = 0;
    js_exec_watchdog_disarm();
    return true;
#else
    return false;
#endif
}

extern "C" void script_runner_resume_js_watchdog(void) {
#ifndef _WIN32
    if (!js_exec_current || !js_exec_current->guarded || js_exec_current->timed_out ||
            js_exec_current->started) return;
    js_exec_watchdog_begin_user_code();
#endif
}

static thread_local bool script_runner_host_layout_pending = false;

ScriptRunnerHostLayoutScope::ScriptRunnerHostLayoutScope()
    : previous(script_runner_host_layout_pending) {
    script_runner_host_layout_pending = true;
}

ScriptRunnerHostLayoutScope::~ScriptRunnerHostLayoutScope() {
    script_runner_host_layout_pending = previous;
}

bool ScriptRunnerHostLayoutScope::suspend_watchdog_for_layout() {
    if (!script_runner_host_layout_pending) return false;
    // consume the host request before callbacks can force their own reflows.
    script_runner_host_layout_pending = false;
    return script_runner_suspend_js_watchdog();
}

static bool s_retain_js_state = true;
static bool s_execute_external_scripts = true;
static bool s_static_headless_snapshot = false;


extern "C" void script_runner_set_retain_js_state(bool retain) {
    s_retain_js_state = retain;
}

extern "C" void script_runner_set_static_headless_snapshot(bool snapshot) {
    s_static_headless_snapshot = snapshot;
}

extern "C" void script_runner_set_execute_external_scripts(bool execute) {
    s_execute_external_scripts = execute;
}

extern "C" void script_runner_cleanup_heap() {
}

typedef enum JsScriptTaskKind {
    JS_SCRIPT_TASK_CLASSIC,
    JS_SCRIPT_TASK_MODULE,
    JS_SCRIPT_TASK_BODY_ONLOAD
} JsScriptTaskKind;

typedef enum JsScriptTaskScheduling {
    JS_SCRIPT_SCHED_POST_DOM,
    JS_SCRIPT_SCHED_ASYNC,
    JS_SCRIPT_SCHED_DEFER,
    JS_SCRIPT_SCHED_AFTER_SCRIPTS
} JsScriptTaskScheduling;

typedef enum JsScriptCompilePolicy {
    JS_SCRIPT_COMPILE_INLINE_IMMEDIATE,
    JS_SCRIPT_COMPILE_EXTERNAL_SEPARATE,
    JS_SCRIPT_COMPILE_MODULE_SEPARATE,
    JS_SCRIPT_COMPILE_HANDLER_EAGER
} JsScriptCompilePolicy;

typedef enum JsScriptTaskStatus {
    JS_SCRIPT_TASK_READY,
    JS_SCRIPT_TASK_SKIPPED_UNSUPPORTED_TYPE,
    JS_SCRIPT_TASK_SKIPPED_NON_SCRIPT_RESPONSE,
    JS_SCRIPT_TASK_SKIPPED_EXTERNAL_DISABLED,
    JS_SCRIPT_TASK_SKIPPED_RESOURCE_POLICY,
    JS_SCRIPT_TASK_SKIPPED_MODULE_UNSUPPORTED,
    JS_SCRIPT_TASK_SKIPPED_NOMODULE,
    JS_SCRIPT_TASK_SKIPPED_LARGE_DEFER,
    JS_SCRIPT_TASK_SKIPPED_TESTHARNESS_INLINE,
    JS_SCRIPT_TASK_SKIPPED_PREPARATION,
    JS_SCRIPT_TASK_LOAD_FAILED
} JsScriptTaskStatus;

typedef struct JsScriptTask {
    JsScriptTaskKind kind;
    JsScriptTaskScheduling scheduling;
    JsScriptCompilePolicy compile_policy;
    JsScriptTaskStatus status;
    Element* script_element;
    DomElement* inline_script; // native identity, including prepared parser tasks.
    DomDocument* script_document;
    DomNodeRef script_ref;
    char* type_attr;
    char* src_attr;
    char* resolved_url;
    char* source;
    NetworkResource* network_resource;
    size_t source_len;
    bool external;
    bool parser_inserted;
    bool async_attr;
    bool defer_attr;
    bool nomodule_attr;
    bool ready_to_execute;
    bool load_blocking;
    bool executed;
    bool prepared;
    int source_line;
    int source_column;
    int document_order;
    int completion_order;
} JsScriptTask;

typedef struct EventHandlerAttribute {
    const char* attr_name;   // HTML attribute: "onclick", "onmouseover", etc.
    const char* event_type;  // event type: "click", "mouseover", etc.
} EventHandlerAttribute;

static const EventHandlerAttribute EVENT_HANDLER_ATTRS[] = {
    {"onclick",      "click"},
    {"ondblclick",   "dblclick"},
    {"onmousedown",  "mousedown"},
    {"onmouseup",    "mouseup"},
    {"onmouseover",  "mouseover"},
    {"onmouseout",   "mouseout"},
    {"onmousemove",  "mousemove"},
    {"onkeydown",    "keydown"},
    {"onkeyup",      "keyup"},
    {"onfocus",      "focus"},
    // focusin/focusout bubble, unlike focus/blur, and need distinct IDL slots.
    {"onfocusin",    "focusin"},
    {"onblur",       "blur"},
    {"onfocusout",   "focusout"},
    {"onchange",     "change"},
    {"oninput",      "input"},
    // textarea onselect must use the retained handler context; the generic
    // event-attribute fallback can otherwise expose a stale pre-reconcile fn.
    {"onselect",     "select"},
    {"onsubmit",     "submit"},
    {"onformdata",   "formdata"},
    {"oncommand",    "command"},
    {"onbeforetoggle", "beforetoggle"},
    {"ontoggle",     "toggle"},
    {"onreset",      "reset"},
    {"onscroll",     "scroll"},
    {nullptr,           nullptr}
};

typedef struct JsScriptTaskCollection {
    ArrayList* scripts;
    ArrayList* onload_handlers;
    int total_script_elements;
    int inline_scripts;
    int external_scripts;
    int skipped_scripts;
    int onload_handlers_count;
    int inline_event_handler_count;
    int async_ready_scripts;
    int defer_scripts;
    int load_blocking_scripts;
    size_t inline_source_bytes;
    size_t external_source_bytes;
    size_t onload_source_bytes;
    bool testharness_seen;
    InputResourcePolicy resource_policy;
} JsScriptTaskCollection;

typedef struct JsScriptSchedulerQueues {
    ArrayList* post_dom;
    ArrayList* async_ready;
    ArrayList* defer;
} JsScriptSchedulerQueues;

#ifndef NDEBUG
static long script_runner_wall_now_us();
static bool script_task_timing_enabled();
#endif

// forward declaration from dom_element.cpp / cmd_layout.cpp
extern const char* extract_element_attribute(Element* elem, const char* attr_name, Arena* arena);

// ============================================================================
// Helper: get element tag name from TypeElmt
// ============================================================================

/**
 * Get the tag name string from an Element's TypeElmt.
 * Returns nullptr if the element has no type info.
 */
static const char* get_elem_tag(Element* elem) {
    if (!elem || !elem->type) return nullptr;
    TypeElmt* type = (TypeElmt*)elem->type;
    return type->name.str;
}

static size_t get_elem_tag_len(Element* elem) {
    if (!elem || !elem->type) return 0;
    TypeElmt* type = (TypeElmt*)elem->type;
    return type->name.length;
}

/**
 * Check if a Lambda Element has the tag name "script" (case-insensitive).
 */
static bool is_script_element(Element* elem) {
    const char* tag = get_elem_tag(elem);
    if (!tag) return false;
    return str_ieq_const(tag, get_elem_tag_len(elem), "script");
}

/**
 * Check if a Lambda Element has the tag name "body" (case-insensitive).
 */
static bool is_body_element(Element* elem) {
    const char* tag = get_elem_tag(elem);
    if (!tag) return false;
    return str_ieq_const(tag, get_elem_tag_len(elem), "body");
}

/**
 * Extract the text content of a <script> Element.
 * Script elements store their source as child String items in the Element.
 */
static bool script_source_is_space(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r';
}

static void script_source_trim_end(const char* start, const char** end) {
    while (*end > start && script_source_is_space((*end)[-1])) (*end)--;
}

static void extract_script_text(Element* script_elem, StrBuf* buf) {
    if (!script_elem) return;
    for (int64_t i = 0; i < script_elem->length; i++) {
        Item child = script_elem->items[i];
        TypeId tid = get_type_id(child);
        if (tid == LMD_TYPE_STRING) {
            String* s = it2s(child);
            if (s && s->len > 0) {
                const char* start = s->chars;
                int len = s->len;
                // WordPress uses `/* <![CDATA[ */` wrappers; leaving its closing `*/`
                // at offset zero turns otherwise valid configuration scripts into syntax errors.
                const char* cdata_open = strstr(start, "<![CDATA[");
                const char* before_open = cdata_open;
                if (before_open) {
                    while (before_open > start && script_source_is_space(before_open[-1])) before_open--;
                }
                bool wordpress_cdata_wrapper = cdata_open && cdata_open - start < 40 &&
                    before_open >= start + 2 && before_open[-2] == '/' && before_open[-1] == '*';
                if (wordpress_cdata_wrapper) {
                    const char* source_end = start + len;
                    const char* after_open = cdata_open + 9;
                    while (after_open < source_end && script_source_is_space(*after_open)) after_open++;
                    if (after_open + 2 <= source_end && after_open[0] == '*' && after_open[1] == '/') {
                        after_open += 2;
                        script_source_trim_end(after_open, &source_end);
                        if (source_end >= after_open + 2 && source_end[-2] == '*' && source_end[-1] == '/') {
                            source_end -= 2;
                            script_source_trim_end(after_open, &source_end);
                        }
                        if (source_end >= after_open + 3 && source_end[-3] == ']' &&
                            source_end[-2] == ']' && source_end[-1] == '>') {
                            source_end -= 3;
                            script_source_trim_end(after_open, &source_end);
                            if (source_end >= after_open + 2 && source_end[-2] == '/' && source_end[-1] == '*') {
                                source_end -= 2;
                                script_source_trim_end(after_open, &source_end);
                            }
                            start = after_open;
                            len = (int)(source_end - start); // INT_CAST_OK: script String length is int-sized.
                        }
                    }
                } else if (cdata_open && cdata_open - start < 40) {
                    // find the actual CDATA open, skip past it
                    const char* after_open = cdata_open + 9; // skip "<![CDATA["
                    // skip optional newline after CDATA open
                    if (*after_open == '\n') after_open++;
                    else if (*after_open == '\r' && *(after_open + 1) == '\n') after_open += 2;
                    int prefix_len = (int)(after_open - start);
                    start = after_open;
                    len -= prefix_len;
                    // strip trailing ]]> (with optional preceding whitespace)
                    while (len > 3) {
                        const char* end_ptr = start + len - 3;
                        if (end_ptr[0] == ']' && end_ptr[1] == ']' && end_ptr[2] == '>') {
                            // trim trailing whitespace before ]]>
                            while (len > 3 && (start[len - 4] == ' ' || start[len - 4] == '\t' ||
                                                start[len - 4] == '\n' || start[len - 4] == '\r')) {
                                len--;
                            }
                            len -= 3; // remove "]]>"
                            break;
                        }
                        break;
                    }
                }
                strbuf_append_str_n(buf, start, len);
            }
        }
    }
}

static char* resolve_wpt_absolute_script_path(const char* src, Url* base_url) {
    if (!src || src[0] != '/' || src[1] == '/') return nullptr;

    // Local layout has no WPT server substitution pass; executing a `.sub.js`
    // helper with its unresolved origin data changes cross-origin fixtures that
    // the static browser reference captured before the remote setup exists.
    if (strstr(src, ".sub.js") != nullptr) return nullptr;

    if (strcmp(src, "/resources/testharness.js") == 0) {
        return mem_strdup("builtin:wpt-testharness.js", MEM_CAT_JS_RUNTIME);
    }
    if (strcmp(src, "/resources/testharnessreport.js") == 0) {
        return mem_strdup("builtin:wpt-testharnessreport.js", MEM_CAT_JS_RUNTIME);
    }
    if (strcmp(src, "/css/support/interpolation-testcommon.js") == 0) {
        return mem_strdup("builtin:wpt-interpolation-testcommon.js", MEM_CAT_JS_RUNTIME);
    }
    if (strcmp(src, "/resources/testdriver-vendor.js") == 0) {
        return mem_strdup("builtin:wpt-testdriver-vendor.js", MEM_CAT_JS_RUNTIME);
    }

    return radiant_resolve_wpt_resource_path(src, base_url, MEM_CAT_JS_RUNTIME);
}

/**
 * Resolve a script src attribute to a loadable path/URL, following the same
 * URL resolution logic as CSS stylesheet loading in collect_linked_stylesheets.
 *
 * @param src        The src attribute value (absolute, relative, or full URL)
 * @param base_url   The document base URL for resolving relative paths
 * @param out_is_http Set to true if the resolved path is an HTTP(S) URL
 * @return           Resolved path string owned by the caller, or nullptr on OOM.
 */
static char* resolve_script_url(const char* src, Url* base_url, bool* out_is_http) {
    if (!src) return nullptr;
    *out_is_http = false;
    if (src[0] == '/' && src[1] != '/') {
        char* wpt_path = resolve_wpt_absolute_script_path(src, base_url);
        if (wpt_path) return wpt_path;
    }
    const char* base_href = base_url ? url_get_href(base_url) : nullptr;
    char* resolved = radiant_resolve_resource_path(
        src, base_href, false, MEM_CAT_JS_RUNTIME);
    if (!resolved) return mem_strdup(src, MEM_CAT_JS_RUNTIME);
    char fixture_path[4096];
    // mirrored WPT pages retain relative support scripts in the canonical source tree.
    if (base_href && radiant_resolve_layout_relative_resource_path(
            resolved, base_href, fixture_path, sizeof(fixture_path))) {
        mem_free(resolved);
        resolved = mem_strdup(fixture_path, MEM_CAT_JS_RUNTIME);
        if (!resolved) return nullptr;
    }
    *out_is_http = radiant_url_is_http(resolved);
    return resolved;
}

static bool script_source_is_html_document(const char* source) {
    if (!source) return false;
    while (*source && str_char_is_ascii_space(*source)) source++;
    return strncasecmp(source, "<!doctype html", 14) == 0 ||
           strncasecmp(source, "<html", 5) == 0;
}

/**
 * Load external script content from a resolved path or URL.
 *
 * @param resolved_path  The resolved file path or URL
 * @param is_http        Whether the path is an HTTP(S) URL
 * @return               Allocated string with script content, or nullptr on failure.
 *                       Caller must free() the returned string.
 */
static char* load_script_content(const char* resolved_path, bool is_http,
                                 bool module_mode, NetworkResourceManager* resource_manager,
                                 NetworkResource* network_resource,
                                 DocumentScriptPhaseTiming* timing) {
    char* content = nullptr;
    if (!is_http && resolved_path && strcmp(resolved_path, "builtin:wpt-testharness.js") == 0) {
        // layout snapshots collect explicit WPT setup and completion without a report DOM.
        return mem_strdup(R"JS((function() {
    if (window.setup) return;
    const tests = [], callbacks = [];
    let configured = false, loaded = false, explicit = false, finished = false;
    let active = 0, sequence;

    function finish() {
        if (finished) return;
        setup.waitingForDone = explicit || active !== 0;
        if (!loaded || setup.waitingForDone) return;
        finished = true;
        for (const callback of callbacks) callback(tests);
    }

    function check(valid, description) {
        if (!valid) throw new Error(description || 'WPT assertion failed');
    }

    function configure() {
        if (configured) return;
        configured = true;
        loaded = document.readyState === 'complete';
        if (!loaded) window.addEventListener('load', function() { loaded = true; finish(); });
        window.assert_true = (v, d) => check(v === true, d);
        window.assert_false = (v, d) => check(v === false, d);
        window.assert_equals = (a, b, d) => check(Object.is(a, b), d);
        window.assert_greater_than_equal = (a, b, d) => check(a >= b, d);
        window.assert_approx_equals = (a, b, e, d) => check(Math.abs(a - b) <= e, d);
    }

    function setup(callback, options) {
        if (arguments.length === 1 && typeof callback !== 'function') options = callback;
        configure();
        if (options && options.explicit_done) {
            explicit = true;
            setup.waitingForDone = true;
        }
        if (typeof callback === 'function') callback();
    }
    window.setup = setup;
    window.done = function() { explicit = false; finish(); };
    window.add_completion_callback = function(callback) {
        configure();
        if (finished) callback(tests);
        else callbacks.push(callback);
    };

    function start(name, promiseTest) {
        const t = {name:name, status:0, message:null};
        const cleanups = [];
        let ended = false;
        tests.push(t);
        active++;
        setup.waitingForDone = true;
        function report(error) {
            t.status = 1;
            t.message = String(error);
            console.error('WPT assertion failed', name, t.message);
        }
        function complete() {
            active--;
            finish();
        }
        t.add_cleanup = callback => { cleanups.push(callback); };
        t.done = function() {
            if (ended) return;
            ended = true;
            // restore fixture state even on assertion failure. Only promise tests can defer cleanup.
            const pending = [];
            for (const cleanup of cleanups) {
                try {
                    const value = cleanup();
                    if (value === undefined) continue;
                    if (promiseTest && value && typeof value.then === 'function')
                        pending.push(Promise.resolve(value).then(undefined, report));
                    else report('invalid WPT cleanup result');
                } catch (error) { report(error); }
            }
            if (pending.length) return Promise.all(pending).then(complete);
            complete();
        };
        t.fail = function(error) {
            if (ended) return;
            report(error);
            return t.done();
        };
        function wrap(fn, last) {
            return function(...args) {
                if (ended) return;
                try {
                    const value = fn.apply(this, args);
                    if (last) t.done();
                    return value;
                } catch (e) { t.fail(e); }
            };
        }
        t.step_func = fn => wrap(fn, false);
        t.step_func_done = fn => wrap(fn || noop, true);
        t.step = fn => t.step_func(fn).call(t, t);
        return t;
    }

    // without setup the snapshot host only runs synchronous fixture construction.
    const noop = function() {};
    window.test = window.test || function(callback, name) {
        if (!configured) { if (typeof callback === 'function') callback(); return; }
        const t = start(name);
        t.step(callback);
        t.done();
    };
    window.async_test = window.async_test || function(callback, name) {
        if (!configured) {
            const t = {done:noop};
            t.step_func = fn => function(...args) { return fn.apply(t, args); };
            t.step_func_done = fn => function(...args) {
                const value = fn.apply(this, args);
                t.done();
                return value;
            };
            return t;
        }
        const hasCallback = typeof callback === 'function';
        const t = start(hasCallback ? name : callback);
        if (hasCallback) t.step(callback);
        return t;
    };
    window.promise_test = window.promise_test || function(callback, name) {
        if (!configured) return;
        const t = start(name, true);
        if (!sequence) sequence = Promise.resolve();
        sequence = sequence.then(() => callback(t)).then(t.done, t.fail);
    };
    window.assert_true = window.assert_true || noop;
    window.assert_false = window.assert_false || noop;
    window.assert_equals = window.assert_equals || noop;
    window.assert_not_equals = window.assert_not_equals || ((a, b, d) => check(!Object.is(a, b), d));
})();)JS", MEM_CAT_JS_RUNTIME);
    }
    if (!is_http && resolved_path && strcmp(resolved_path, "builtin:wpt-testharnessreport.js") == 0) {
        return mem_strdup("", MEM_CAT_JS_RUNTIME);
    }
    if (!is_http && resolved_path && strcmp(resolved_path, "builtin:wpt-interpolation-testcommon.js") == 0) {
        // The upstream helper spends most of its source budget on assertions;
        // layout needs its generic fixture/effect construction, not harness I/O.
        return mem_strdup(
            "(function(){\n"
            "var tests=[],compositions=[],next_id=0,neutralKeyframe={},active_root=null;\n"
            "function neutral(v){return v===neutralKeyframe;}\n"
            "function el(p,t){var e=document.createElement(t||'div');p.appendChild(e);return e;}\n"
            "function target(p,c){var box=el(p);box.classList.add('container');var tpl=document.querySelector('#target-template');if(tpl)box.appendChild(tpl.content.cloneNode(true));var t=box.querySelector('.target')||box;t.classList.add('target',c);t.parentElement.classList.add('parent');box.target=t;return box;}\n"
            "function easing(y){if(y===0)return'steps(1,end)';if(y===1)return'steps(1,start)';if(y===.5)return'linear';var b=(8*y-1)/6;return'cubic-bezier(0,'+b+',1,'+b+')';}\n"
            "function nameListed(names,name){if(!names)return true;for(var i=0;i<names.length;i++)if(names[i]===name)return true;return false;}\n"
            "function key(prop,v,comp,off){var f={offset:off,composite:comp};if(!neutral(v))f[prop]=v;return f;}\n"
            "function styleValue(t,p,v){if(!neutral(v))t.style.setProperty(p,v);}\n"
            "/* no-interpolation tests still need targets, but unsupported computed properties have no visual target. */\n"
            "function supportedValue(p,v){if(neutral(v))return true;var e=document.createElement('div');document.body.appendChild(e);e.style.setProperty(p,v);var ok=e.style.getPropertyValue(p)!==''&&getComputedStyle(e).getPropertyValue(p)!=='';document.body.removeChild(e);return ok;}\n"
            "function cssTransition(p,from,to,at,t,all,behavior){t.style.setProperty(p,neutral(from)?'':from);getComputedStyle(t).getPropertyValue(p);t.style.transitionDuration='100s';t.style.transitionDelay='-50s';t.style.transitionTimingFunction=easing(at);t.style.transitionProperty=all?'all':p;if(behavior)t.style.transitionBehavior=behavior;styleValue(t,p,to);}\n"
            "function cssAnimation(p,from,to,at,t,compFrom,compTo){var id=next_id++,s=document.createElement('style');document.head.appendChild(s);s.textContent='@keyframes a'+id+' {'+(neutral(from)?'':'from {'+p+':'+from+';animation-composition:'+compFrom+'}')+(neutral(to)?'':'to {'+p+':'+to+';animation-composition:'+compTo+'}');t.style.animationName='a'+id;t.style.animationDuration='100s';t.style.animationDelay='-50s';t.style.animationTimingFunction=easing(at);}\n"
            "function webAnimation(p,from,to,at,t,compFrom,compTo){var frames=[];if(!neutral(from))frames.push(key(p,from,compFrom,0));if(!neutral(to))frames.push(key(p,to,compTo,1));var a=t.animate(frames,{fill:'forwards',duration:100000,easing:easing(at)});a.pause();a.currentTime=50000;}\n"
            "function setupExpected(box,p,v){var e=box.target;if(typeof v==='object'&&v!==null){for(var k in v)styleValue(e,k,v[k]);}else styleValue(e,p,v);}\n"
            "function run(addDiscrete){if(active_root)return;var root=el(document.body),createdTarget=false;active_root=root;var methods=addDiscrete?[{n:'CSS Transitions with transition-behavior:allow-discrete',f:function(p,a,b,x,t){cssTransition(p,a,b,x,t,false,'allow-discrete')}},{n:'CSS Transitions with transition-property:all and transition-behavior:allow-discrete',f:function(p,a,b,x,t){cssTransition(p,a,b,x,t,true,'allow-discrete')}}]:[];methods=methods.concat([{n:'CSS Transitions',f:function(p,a,b,x,t){cssTransition(p,a,b,x,t,false)}},{n:'CSS Transitions with transition: all',f:function(p,a,b,x,t){cssTransition(p,a,b,x,t,true)}},{n:'CSS Animations',f:function(p,a,b,x,t,ca,cb){cssAnimation(p,a,b,x,t,ca,cb)}},{n:'Web Animations',f:function(p,a,b,x,t,ca,cb){webAnimation(p,a,b,x,t,ca,cb)}}]);\n"
            "function expectedFor(test,method,at){var o=test.o;if(test.kind==='not'&&method.n.indexOf('CSS Transitions')===0&&method.n.indexOf('allow-discrete')<0)return o.to;if(test.kind==='not')return o.underlying;return at<.5?o.from:o.to;}\n"
            // Composition-only registrations populate the root after the interpolation phase.
            "for(var m=0;m<methods.length;m++){var mr=el(root);var method=methods[m];for(var q=0;q<tests.length;q++){var test=tests[q],o=test.o;if(o.method&&o.method!==method.n)continue;if(!nameListed(o.target_names,method.n))continue;if(method.n==='Web Animations'&&(o.from===''||o.to===''))continue;if(!supportedValue(o.property,o.from)||!supportedValue(o.property,o.to))continue;var tr=el(mr);el(tr);var ex=test.x;if(!ex){ex=[-.3,0,.3,.5,.6,1,1.5].map(function(x){return{at:x,expect:expectedFor(test,method,x)};});}for(var i=0;i<ex.length;i++){var ac=target(tr,'actual'),ee=target(tr,'expected');createdTarget=true;if(test.kind==='not'&&typeof o.underlying!=='undefined')styleValue(ac.target,o.property,o.underlying);method.f(o.property,o.from,o.to,ex[i].at,ac.target,'replace','replace');setupExpected(ee,o.property,ex[i].expect);}}}if(!createdTarget&&compositions.length===0){root.remove();active_root=null;}\n"
            "for(var c=0;c<2;c++){var list=compositions;if(!root){if(list.length===0)continue;root=el(document.body);active_root=root;}var cm=el(root);for(var q=0;q<list.length;q++){var o=list[q].o,tr=el(cm);el(tr);var from=o.accumulateFrom||o.addFrom||o.replaceFrom,to=o.accumulateTo||o.addTo||o.replaceTo,fc='accumulateFrom'in o?'accumulate':'addFrom'in o?'add':'replace',tc='accumulateTo'in o?'accumulate':'addTo'in o?'add':'replace';for(var i=0;i<list[q].x.length;i++){var ac=target(tr,'actual'),ee=target(tr,'expected');styleValue(ac.target,o.property,o.underlying);if(c===0)cssAnimation(o.property,from,to,list[q].x[i].at,ac.target,fc,tc);else webAnimation(o.property,from,to,list[q].x[i].at,ac.target,fc,tc);setupExpected(ee,o.property,list[q].x[i].expect);}}}\n"
            "}\n"
            "window.test_interpolation=function(o,x){tests=[{o:o,x:x,kind:'interpolation'}];run(!x);tests=[];};\n"
            "window.test_no_interpolation=function(o){tests=[{o:o,x:null,kind:'no'}];run(true);tests=[];};\n"
            "window.test_composition=function(o,x){compositions=[{o:o,x:x}];run(false);compositions=[];};\n"
            "window.test_not_animatable=function(o){tests=[{o:o,x:null,kind:'not'}];run(true);tests=[];};window.neutralKeyframe=neutralKeyframe;\n"
            "})();\n",
            MEM_CAT_JS_RUNTIME);
    }
    if (!is_http && resolved_path && strcmp(resolved_path, "builtin:wpt-testdriver-vendor.js") == 0) {
        // keep WPT's public action builder; its vendor bridge delivers real platform input.
        return mem_strdup(R"JS((function() {
const driver = window.test_driver_internal;
driver.in_automation = true;
driver.action_sequence = async function(sources, context) {
    if (context && context !== window) throw new Error('Cross-context actions are unavailable');
    let ticks = 0;
    const states = sources.map(source => {
        ticks = Math.max(ticks, source.actions.length);
        if (source.type === 'pointer' && source.parameters.pointerType !== 'mouse')
            throw new Error('This action bridge requires a mouse pointer');
        return {x: 0, y: 0};
    });
    const modifiers = {shift: false, ctrl: false, alt: false, meta: false};
    for (let tick = 0; tick < ticks; tick++) {
        let duration = 0;
        for (let index = 0; index < sources.length; index++) {
            const source = sources[index], state = states[index], action = source.actions[tick];
            if (!action) continue;
            duration = Math.max(duration, action.duration || 0);
            if (action.type === 'pause') continue;
            let accepted = false;
            if (source.type === 'key') {
                const code = action.value.codePointAt(0), down = action.type === 'keyDown';
                if (action.type !== 'keyDown' && action.type !== 'keyUp') throw new Error('Invalid key action');
                const modifier = code === 0xE008 ? 'shift' : code === 0xE009 ? 'ctrl' :
                    code === 0xE00A ? 'alt' : code === 0xE03D ? 'meta' : '';
                if (modifier) modifiers[modifier] = down;
                accepted = (down ? __lambda_testdriver_key : __lambda_testdriver_key_up)(
                    code, modifiers.shift, modifiers.ctrl, modifiers.alt, modifiers.meta);
            } else if (source.type === 'pointer') {
                if (action.type === 'pointerMove') {
                    let x = action.x || 0, y = action.y || 0;
                    if (action.origin === 'pointer') { x += state.x; y += state.y; }
                    else if (action.origin && action.origin !== 'viewport') {
                        // WebDriver uses the floored center of the first in-view box.
                        const rect = action.origin.getClientRects()[0];
                        if (!rect) throw new Error('Pointer origin has no client rectangle');
                        x += Math.floor((Math.max(0, rect.left) + Math.min(innerWidth, rect.right)) / 2);
                        y += Math.floor((Math.max(0, rect.top) + Math.min(innerHeight, rect.bottom)) / 2);
                    }
                    state.x = x; state.y = y;
                }
                accepted = __lambda_testdriver_pointer(action.type, state.x, state.y, action.button || 0);
            } else if (source.type === 'wheel' && action.type === 'scroll') {
                accepted = __lambda_testdriver_scroll(action.x, action.y, action.deltaX, action.deltaY);
            }
            if (!accepted) throw new Error('Unsupported native input action');
        }
        if (duration > 0) await new Promise(resolve => setTimeout(resolve, duration));
    }
};
driver.click = async function(element) {
    await driver.action_sequence([{type:'pointer', parameters:{pointerType:'mouse'}, actions:[
        {type:'pointerMove', origin:element, x:0, y:0},
        {type:'pointerDown', button:0}, {type:'pointerUp', button:0}]}]);
};
driver.send_keys = async function(element, keys) {
    element.focus();
    const actions = [];
    for (const value of keys) actions.push({type:'keyDown', value}, {type:'keyUp', value});
    await driver.action_sequence([{type:'key', actions}]);
};
})();)JS", MEM_CAT_JS_RUNTIME);
    }
    if (is_http && resource_manager) {
        NetworkResource* resource = network_resource;
        if (!resource) {
            // Dynamic callers retain the batched admission contract when the
            // document scanner could not see this script source.
            resource = resource_manager_prefetch(resource_manager, resolved_path, PRIORITY_NORMAL);
        }
        uint64_t wait_start_us = timing ? time_now_us() : 0;
        bool ready = resource_manager_wait_for_resource(resource_manager, resource);
        if (timing) timing->source_wait_us += time_now_us() - wait_start_us;
        if (!ready) return nullptr;

        uint64_t read_start_us = timing ? time_now_us() : 0;
        content = resource_manager_copy_ready_resource_content(resource_manager, resolved_path, NULL);
        if (content && module_mode) {
            // strict MIME admission uses the same final-response snapshot as imports.
            mem_free(content);
            content = js_load_script_source_from_cache(resolved_path, "radiant-external",
                "module", true, NULL);
        }
        if (timing) {
            timing->source_read_us += time_now_us() - read_start_us;
            if (content) timing->source_loaded_tasks++;
        }
        if (content) {
            log_debug("script_runner: loaded external URL from document resource manager: %s",
                      resolved_path);
        }
        return content;
    }
    size_t source_length = 0;
    content = js_load_script_source_from_cache(
        resolved_path, "radiant-external",
        module_mode ? "module" : "classic", module_mode, &source_length);
    if (content) {
        log_debug("script_runner: loaded external %s script from common cache: %s (%zu bytes)",
                  is_http ? "URL" : "file", resolved_path, source_length);
    } else {
        log_warn("script_runner: optional external %s script unavailable: %s",
                 is_http ? "URL" : "file", resolved_path);
    }
    return content;
}

static char* load_script_content_profiled(const char* resolved_path, bool is_http,
                                          bool module_mode,
                                          NetworkResourceManager* resource_manager,
                                          NetworkResource* network_resource,
                                          DocumentScriptPhaseTiming* timing) {
#ifndef NDEBUG
    bool timing_enabled = script_task_timing_enabled();
    long load_start_us = timing_enabled ? script_runner_wall_now_us() : 0;
#endif
    char* content = load_script_content(resolved_path, is_http, module_mode,
                                        resource_manager, network_resource, timing);
#ifndef NDEBUG
    if (timing_enabled) {
        log_notice("script_runner_timing: phase=source-load kind=%s status=%s wall_us=%ld bytes=%zu src=%s",
                   is_http ? "remote" : "local",
                   content ? "loaded" : "load-failed",
                   script_runner_wall_now_us() - load_start_us,
                   content ? strlen(content) : 0,
                   resolved_path ? resolved_path : "<null>");
    }
#endif
    return content;
}

static const char* script_task_kind_name(JsScriptTaskKind kind) {
    switch (kind) {
        case JS_SCRIPT_TASK_CLASSIC: return "classic";
        case JS_SCRIPT_TASK_MODULE: return "module";
        case JS_SCRIPT_TASK_BODY_ONLOAD: return "body-onload";
        default: return "unknown";
    }
}

static const char* script_task_scheduling_name(JsScriptTaskScheduling scheduling) {
    switch (scheduling) {
        case JS_SCRIPT_SCHED_POST_DOM: return "post-dom";
        case JS_SCRIPT_SCHED_ASYNC: return "async";
        case JS_SCRIPT_SCHED_DEFER: return "defer";
        case JS_SCRIPT_SCHED_AFTER_SCRIPTS: return "after-scripts";
        default: return "unknown";
    }
}

static const char* script_compile_policy_name(JsScriptCompilePolicy policy) {
    switch (policy) {
        case JS_SCRIPT_COMPILE_INLINE_IMMEDIATE: return "inline-immediate";
        case JS_SCRIPT_COMPILE_EXTERNAL_SEPARATE: return "external-separate";
        case JS_SCRIPT_COMPILE_MODULE_SEPARATE: return "module-separate";
        case JS_SCRIPT_COMPILE_HANDLER_EAGER: return "handler-eager";
        default: return "unknown";
    }
}

static const char* script_task_status_name(JsScriptTaskStatus status) {
    switch (status) {
        case JS_SCRIPT_TASK_READY: return "ready";
        case JS_SCRIPT_TASK_SKIPPED_UNSUPPORTED_TYPE: return "skipped-unsupported-type";
        case JS_SCRIPT_TASK_SKIPPED_NON_SCRIPT_RESPONSE: return "skipped-non-script-response";
        case JS_SCRIPT_TASK_SKIPPED_EXTERNAL_DISABLED: return "skipped-external-disabled";
        case JS_SCRIPT_TASK_SKIPPED_RESOURCE_POLICY: return "skipped-resource-policy";
        case JS_SCRIPT_TASK_SKIPPED_MODULE_UNSUPPORTED: return "skipped-module-unsupported";
        case JS_SCRIPT_TASK_SKIPPED_NOMODULE: return "skipped-nomodule";
        case JS_SCRIPT_TASK_SKIPPED_LARGE_DEFER: return "skipped-large-defer";
        case JS_SCRIPT_TASK_SKIPPED_TESTHARNESS_INLINE: return "skipped-testharness-inline";
        case JS_SCRIPT_TASK_SKIPPED_PREPARATION: return "skipped-preparation";
        case JS_SCRIPT_TASK_LOAD_FAILED: return "load-failed";
        default: return "unknown";
    }
}

static bool script_task_diagnostics_enabled() {
    const char* env = getenv("RADIANT_JS_TASK_DIAGNOSTICS");
    return env && env[0] && strcmp(env, "0") != 0;
}

#ifndef NDEBUG
static bool script_task_timing_enabled() {
    const char* env = getenv("RADIANT_JS_TASK_TIMING");
    return env && env[0] && strcmp(env, "0") != 0;
}
#endif

// LambdaJS expands production bundles substantially while building their AST
// and browser realm. Keep headless rendering below the memory envelope.
static const size_t JS_TOTAL_SCRIPT_BUDGET_BYTES = 20u * 1024u * 1024u;
// Static snapshot viewers have no interaction turn that can use a page bundle.
static const size_t JS_STATIC_HEADLESS_TOTAL_SCRIPT_BUDGET_BYTES = 512u * 1024u;
// Static viewers bound pre-layout work to show their first window promptly.
// Normal document loads must not permanently discard deferred startup scripts.
static const size_t JS_PRELAYOUT_DEFER_BUDGET_BYTES = 128u * 1024u;

static size_t script_byte_limit_from_env(const char* name, size_t fallback) {
    const char* env = getenv(name);
    if (env && env[0]) {
        char* end = nullptr;
        long parsed = strtol(env, &end, 10);
        if (end != env) {
            if (parsed <= 0) return (size_t)-1;
            return (size_t)parsed;
        }
    }
    return fallback;
}

static size_t script_prelayout_defer_limit_bytes() {
    return script_byte_limit_from_env(
        "RADIANT_JS_PRELAYOUT_DEFER_BYTES",
        s_static_headless_snapshot ? JS_PRELAYOUT_DEFER_BUDGET_BYTES : (size_t)-1);
}

static size_t script_external_compile_limit_bytes(bool use_document_budget, size_t document_limit) {
    // This is a renderer admission budget, not a browser language restriction.
    // Users may raise it explicitly when investigating a particular library.
    return script_byte_limit_from_env(
        "RADIANT_JS_EXTERNAL_SCRIPT_BYTES", use_document_budget ? document_limit : JS_BROWSER_EXTERNAL_SCRIPT_BUDGET_BYTES);
}

static size_t script_total_compile_limit_bytes() {
    // Several individually acceptable bundles can exhaust the same document
    // realm, so bound their aggregate before runtime initialization.
    return script_byte_limit_from_env(
        "RADIANT_JS_TOTAL_SCRIPT_BYTES",
        s_static_headless_snapshot ? JS_STATIC_HEADLESS_TOTAL_SCRIPT_BUDGET_BYTES
                                   : JS_TOTAL_SCRIPT_BUDGET_BYTES);
}

#ifndef NDEBUG
static long script_runner_wall_now_us() {
#ifndef _WIN32
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return (long)tv.tv_sec * 1000000L + (long)tv.tv_usec;
#else
    return 0;
#endif
}

static long script_runner_timing_total_us(const JsMirPhaseTiming* timing) {
    if (!timing) return 0;
    return timing->parse_us + timing->ast_us + timing->early_us +
        timing->imports_us + timing->mir_us + timing->link_us +
        timing->execute_us + timing->cleanup_us;
}
#endif  // !NDEBUG

static bool element_has_attr_ci(Element* elem, const char* attr_name) {
    if (!elem || !attr_name || !attr_name[0]) return false;

    char lower_name[128];
    size_t i = 0;
    for (; attr_name[i] && i < sizeof(lower_name) - 1; i++) {
        char c = attr_name[i];
        lower_name[i] = (c >= 'A' && c <= 'Z') ? (char)(c + 0x20) : c;
    }
    lower_name[i] = '\0';

    if (elem->has_attr(lower_name)) return true;
    return elem->has_attr(attr_name);
}

static int element_inline_event_handler_count(Element* elem) {
    int count = 0;
    for (int i = 0; EVENT_HANDLER_ATTRS[i].attr_name; i++) {
        const char* value = extract_element_attribute(elem,
            EVENT_HANDLER_ATTRS[i].attr_name, nullptr);
        if (value && value[0]) count++;
    }
    return count;
}

static bool script_runner_module_scripts_enabled() {
    // DOM3 ships the bounded browser module pipeline. Keeping this behind an
    // environment switch made identical documents execute differently across
    // hosts and prevented ordinary `<script type="module">` from being a DOM
    // capability at all.
    return true;
}

static JsScriptTask* script_task_new(JsScriptTaskKind kind, int document_order) {
    JsScriptTask* task = (JsScriptTask*)mem_calloc(1, sizeof(JsScriptTask), MEM_CAT_JS_RUNTIME);
    if (!task) return nullptr;
    task->kind = kind;
    task->scheduling = (kind == JS_SCRIPT_TASK_BODY_ONLOAD)
        ? JS_SCRIPT_SCHED_AFTER_SCRIPTS
        : JS_SCRIPT_SCHED_POST_DOM;
    task->compile_policy = (kind == JS_SCRIPT_TASK_BODY_ONLOAD)
        ? JS_SCRIPT_COMPILE_HANDLER_EAGER
        : JS_SCRIPT_COMPILE_INLINE_IMMEDIATE;
    task->status = JS_SCRIPT_TASK_READY;
    task->parser_inserted = true;
    task->document_order = document_order;
    return task;
}

static ResourcePriority script_task_resource_priority(const JsScriptTask* task) {
    if (task && (task->async_attr || task->defer_attr ||
                 task->kind == JS_SCRIPT_TASK_MODULE)) {
        return PRIORITY_NORMAL;
    }
    return PRIORITY_HIGH;
}

static void script_task_release_source(JsScriptTask* task) {
    if (!task) return;
    if (task->type_attr) mem_free(task->type_attr);
    if (task->src_attr) mem_free(task->src_attr);
    if (task->resolved_url) mem_free(task->resolved_url);
    if (task->source) mem_free(task->source);
}

static void script_task_free(JsScriptTask* task) {
    if (!task) return;
    script_task_release_source(task);
    if (task->script_document) {
        dom_node_unpin(task->script_document, task->script_ref, DOM_NODE_PIN_EVENT_QUEUE);
    }
    mem_free(task);
}

static bool script_task_list_append(ArrayList* list, JsScriptTask* task) {
    if (!list || !task) return false;
    if (!arraylist_append(list, task)) {
        script_task_free(task);
        return false;
    }
    return true;
}

static void script_task_list_free(ArrayList* list) {
    if (!list) return;
    for (int i = 0; i < list->length; i++) {
        script_task_free((JsScriptTask*)arraylist_get(list, i));
    }
    arraylist_free(list);
}

static bool script_task_collection_init(JsScriptTaskCollection* collection) {
    if (!collection) return false;
    memset(collection, 0, sizeof(JsScriptTaskCollection));
    collection->scripts = arraylist_new(8);
    collection->onload_handlers = arraylist_new(1);
    if (!collection->scripts || !collection->onload_handlers) {
        script_task_list_free(collection->scripts);
        script_task_list_free(collection->onload_handlers);
        memset(collection, 0, sizeof(JsScriptTaskCollection));
        return false;
    }
    return true;
}

static bool script_scheduler_queues_init(JsScriptSchedulerQueues* queues) {
    if (!queues) return false;
    memset(queues, 0, sizeof(JsScriptSchedulerQueues));
    queues->post_dom = arraylist_new(8);
    queues->async_ready = arraylist_new(4);
    queues->defer = arraylist_new(4);
    if (!queues->post_dom || !queues->async_ready || !queues->defer) {
        if (queues->post_dom) arraylist_free(queues->post_dom);
        if (queues->async_ready) arraylist_free(queues->async_ready);
        if (queues->defer) arraylist_free(queues->defer);
        memset(queues, 0, sizeof(JsScriptSchedulerQueues));
        return false;
    }
    return true;
}

static void script_scheduler_queues_free(JsScriptSchedulerQueues* queues) {
    if (!queues) return;
    if (queues->post_dom) arraylist_free(queues->post_dom);
    if (queues->async_ready) arraylist_free(queues->async_ready);
    if (queues->defer) arraylist_free(queues->defer);
    memset(queues, 0, sizeof(JsScriptSchedulerQueues));
}

static void script_task_collection_free(JsScriptTaskCollection* collection) {
    if (!collection) return;
    script_task_list_free(collection->scripts);
    script_task_list_free(collection->onload_handlers);
    memset(collection, 0, sizeof(JsScriptTaskCollection));
}

static bool script_task_is_executable_classic(JsScriptTask* task) {
    return task && task->status == JS_SCRIPT_TASK_READY &&
        task->kind == JS_SCRIPT_TASK_CLASSIC && task->ready_to_execute;
}

static bool script_task_is_executable_module(JsScriptTask* task) {
    return task && task->status == JS_SCRIPT_TASK_READY &&
        task->kind == JS_SCRIPT_TASK_MODULE && task->ready_to_execute;
}

static bool script_task_is_executable(JsScriptTask* task) {
    return script_task_is_executable_classic(task) || script_task_is_executable_module(task);
}

static bool script_task_has_load_failure(JsScriptTask* task) {
    return task && task->external && task->status == JS_SCRIPT_TASK_LOAD_FAILED;
}

static void script_task_mark_ready(JsScriptTaskCollection* collection, JsScriptTask* task) {
    if (!task || task->status != JS_SCRIPT_TASK_READY) return;

    task->ready_to_execute = true;
    if (task->scheduling == JS_SCRIPT_SCHED_ASYNC) {
        if (collection) collection->async_ready_scripts++;
    } else if (task->scheduling == JS_SCRIPT_SCHED_DEFER) {
        if (collection) collection->defer_scripts++;
    }
    if (task->load_blocking && collection) {
        collection->load_blocking_scripts++;
    }
}

static char* script_source_from_strbuf(StrBuf* buf) {
    if (!buf || !buf->str || buf->length == 0) {
        return mem_strdup("", MEM_CAT_JS_RUNTIME);
    }
    return mem_strndup(buf->str, buf->length, MEM_CAT_JS_RUNTIME);
}

static bool is_js_identifier_start_char(char ch) {
    return (ch >= 'A' && ch <= 'Z') || (ch >= 'a' && ch <= 'z') ||
        ch == '_' || ch == '$';
}

static bool is_js_identifier_part_char(char ch) {
    return is_js_identifier_start_char(ch) || (ch >= '0' && ch <= '9');
}

static void append_body_onload_source(const char* onload, StrBuf* onload_buf) {
    if (!onload || !onload[0] || !onload_buf) return;

    // The MIR transpiler cannot eval() strings, so the common pattern
    // setTimeout('code()', delay) must be transformed: extract the string
    // content and emit it as direct code. Function-reference forms keep their
    // source unchanged because the preamble timer stubs call them directly.
    const char* st = strstr(onload, "setTimeout(");
    if (!st) st = strstr(onload, "setInterval(");
    if (st) {
        int skip_len = (st[3] == 'T' || st[3] == 't') ? 11 : 12; // "setTimeout(" vs "setInterval("
        const char* p = st + skip_len;
        if (*p == '\'' || *p == '"') {
            char quote = *p++;
            const char* code_start = p;
            while (*p && *p != quote) p++;
            if (*p == quote) {
                strbuf_append_str_n(onload_buf, code_start, (size_t)(p - code_start));
                strbuf_append_str(onload_buf, "\n");
                return;
            }
        }

        // onload="setTimeout(test, 0)" depends on resolving a prior classic
        // script's top-level function as a later task callback. Static layout
        // drains zero-delay onload timers before capture, so emit a direct call.
        p = str_skip_ascii_space(p);
        if (p && is_js_identifier_start_char(*p)) {
            const char* name_start = p;
            p++;
            while (is_js_identifier_part_char(*p)) p++;
            const char* after_name = str_skip_ascii_space(p);
            if (after_name && *after_name == ',') {
                strbuf_append_str(onload_buf, "if (typeof window !== 'undefined' && typeof window.");
                strbuf_append_str_n(onload_buf, name_start, (size_t)(p - name_start));
                strbuf_append_str(onload_buf, " === 'function') { window.");
                strbuf_append_str_n(onload_buf, name_start, (size_t)(p - name_start));
                strbuf_append_str(onload_buf, "(); } else if (typeof ");
                strbuf_append_str_n(onload_buf, name_start, (size_t)(p - name_start));
                strbuf_append_str(onload_buf, " === 'function') { ");
                strbuf_append_str_n(onload_buf, name_start, (size_t)(p - name_start));
                strbuf_append_str(onload_buf, "(); }\n");
                return;
            }
        }
    }

    strbuf_append_all(onload_buf, 2, onload, "\n");
}

static bool is_supported_classic_script_type(const char* type_attr) {
    if (!type_attr || !type_attr[0]) return true;
    return str_icmp_cstr(type_attr, "text/javascript") == 0 ||
           str_icmp_cstr(type_attr, "application/javascript") == 0 ||
           str_icmp_cstr(type_attr, "text/ecmascript") == 0 ||
           str_icmp_cstr(type_attr, "application/ecmascript") == 0;
}

static bool is_module_script_type(const char* type_attr) {
    return type_attr && str_icmp_cstr(type_attr, "module") == 0;
}

static void emit_body_onload_source(StrBuf* script_buf, ArrayList* onload_tasks) {
    if (!script_buf || !onload_tasks || onload_tasks->length == 0) return;

    for (int i = 0; i < onload_tasks->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(onload_tasks, i);
        if (!task || task->status != JS_SCRIPT_TASK_READY ||
            task->kind != JS_SCRIPT_TASK_BODY_ONLOAD) {
            continue;
        }
        if (task->source && task->source_len > 0) {
            strbuf_append_str_n(script_buf, task->source, task->source_len);
            strbuf_append_char(script_buf, '\n');
        }
    }
}

static void append_browser_document_preamble(StrBuf* script_buf, const DomDocument* doc) {
    if (!script_buf) return;
    const UiContext* uicon = doc ? (const UiContext*)doc->js.host_ui_context : nullptr;
    float viewport_width = uicon ? uicon->viewport_width : 0.0f;
    float viewport_height = uicon ? uicon->viewport_height : 0.0f;
    strbuf_append_str(script_buf,
        "var window = globalThis;\n"
        // Third-party libraries export these names through window. Do not
        // predeclare module slots here: later classic scripts must resolve the
        // live global properties instead of a stale preamble-local undefined.
        // PointerEvent is installed natively; advertise the matching touch
        // capability so libraries select their pointer branch in headless UI.
        // Extend the native Navigator instead of replacing it. The realm
        // installs clipboard and permissions before this preamble runs, and
        // third-party scripts also feature-detect serviceWorker on that same
        // object.
        "var navigator = window.navigator;\n"
        "navigator.sendBeacon = navigator.sendBeacon || function(){ return false; };\n"
        // Java applets are unavailable in the embedded browser surface, but
        // the legacy Navigator API must still be callable for feature probes.
        "navigator.javaEnabled = navigator.javaEnabled || function(){ return false; };\n"
        "window.navigator = navigator;\n"
        // Do not manufacture an AMD loader. UMD bundles select that branch
        // when `define.amd` exists, then await a loader the page never chose.
        "window.document = document;\n"
        "document.hidden = false;\n"
        "document.prerendering = false;\n"
        "document.visibilityState = 'visible';\n"
        "document.fonts = document.fonts || {};\n"
        "function FontFace(family, source, descriptors) {\n"
        "  if (!(this instanceof FontFace)) throw new TypeError('FontFace constructor requires new');\n"
        "  descriptors = descriptors || {};\n"
        "  this.family = String(family);\n"
        "  this.style = descriptors.style || 'normal';\n"
        "  this.weight = descriptors.weight || 'normal';\n"
        "  this.stretch = descriptors.stretch || 'normal';\n"
        "  this.unicodeRange = descriptors.unicodeRange || 'U+0-10FFFF';\n"
        "  this.variant = descriptors.variant || 'normal';\n"
        "  this.featureSettings = descriptors.featureSettings || 'normal';\n"
        "  this.variationSettings = descriptors.variationSettings || 'normal';\n"
        "  this.display = descriptors.display || 'auto';\n"
        "  this.status = 'unloaded';\n"
        "  var face = this;\n"
        "  this.loaded = new Promise(function(resolve, reject) { face.__fontResolve = resolve; face.__fontReject = reject; });\n"
        "}\n"
        "FontFace.prototype.load = function(){ if (this.status === 'unloaded') this.status = 'loading'; return this.loaded; };\n"
        "window.FontFace = FontFace;\n"
        "window.setTimeout = setTimeout;\n"
        "window.setInterval = setInterval;\n"
        "window.clearTimeout = clearTimeout;\n"
        "window.clearInterval = clearInterval;\n"
        "window.requestAnimationFrame = requestAnimationFrame;\n"
        "window.cancelAnimationFrame = cancelAnimationFrame;\n"
        // An idle task is a cooperative timer in the headless event loop.  It
        // keeps browser feature probes and deferred page initialization on the
        // same callback queue as other document tasks.
        "function requestIdleCallback(callback, options) {\n"
        "  if (typeof callback !== 'function') throw new TypeError('requestIdleCallback callback must be a function');\n"
        "  return setTimeout(function(){ callback({ didTimeout: false, timeRemaining: function(){ return 0; } }); }, 0);\n"
        "}\n"
        "function cancelIdleCallback(handle) { clearTimeout(handle); }\n"
        "window.requestIdleCallback = requestIdleCallback;\n"
        "window.cancelIdleCallback = cancelIdleCallback;\n"
    );
    // Bootstrap screen metrics come from the host viewport, not a CSSOM read
    // that would synchronously lay out an otherwise uncommitted document.
    strbuf_append_format(script_buf,
        "var screen = { width: %g, height: %g, availWidth: %g, availHeight: %g };\n",
        (double)viewport_width, (double)viewport_height,
        (double)viewport_width, (double)viewport_height);
    strbuf_append_str(script_buf,
        "window.screen = screen;\n"
        // Workers are unsupported. Do not publish an inert constructor: feature
        // detection must select a page's main-thread fallback instead of waiting.
        "// Keep native window EventTarget methods: aliasing them to document splits listener storage from native window dispatch.\n"
        "// getComputedStyle is installed natively; wrapping it here recurses through global lookup.\n"
        // Window scrolling is installed natively for CLI and rendered documents.
        "window.innerWidth = undefined;\n"
        "window.innerHeight = undefined;\n"
        "window.outerWidth = undefined;\n"
        "window.outerHeight = undefined;\n"
        "window.devicePixelRatio = undefined;\n"
        "window.pageXOffset = undefined;\n"
        "window.pageYOffset = undefined;\n"
        "window.scrollX = undefined;\n"
        "window.scrollY = undefined;\n"
        "document.defaultView = window;\n"
    );
}

static bool script_task_collection_has_executable_tasks(JsScriptTaskCollection* collection) {
    if (!collection) return false;
    // Inline event attributes are executable JavaScript even without a script
    // element, so they need the document realm before wrapper initialization.
    if (collection->inline_event_handler_count > 0) return true;
    for (int i = 0; i < collection->scripts->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(collection->scripts, i);
        if (script_task_is_executable(task) || script_task_has_load_failure(task)) {
            return true;
        }
    }
    for (int i = 0; i < collection->onload_handlers->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(collection->onload_handlers, i);
        if (task && task->status == JS_SCRIPT_TASK_READY &&
            task->kind == JS_SCRIPT_TASK_BODY_ONLOAD && task->source_len > 0) {
            return true;
        }
    }
    return false;
}

static size_t script_task_collection_source_bytes(JsScriptTaskCollection* collection) {
    if (!collection) return 0;
    size_t bytes = collection->inline_source_bytes + collection->external_source_bytes +
        collection->onload_source_bytes + 4096;
    bytes += (size_t)collection->scripts->length * 128;
    bytes += (size_t)collection->onload_handlers->length * 64;
    return bytes;
}

static int loaded_external_scripts = 0;
static int failed_external_scripts = 0;

static void log_script_task_diagnostics(JsScriptTaskCollection* collection, const char* phase) {
    if (!collection) return;

    log_debug("script_runner_tasks: scripts=%d inline=%d external=%d loaded=%d failed=%d skipped=%d onload=%d event_attrs=%d async_ready=%d defer=%d load_blocking=%d bytes inline=%zu external=%zu onload=%zu",
        collection->total_script_elements, collection->inline_scripts,
        collection->external_scripts, loaded_external_scripts,
        failed_external_scripts, collection->skipped_scripts,
        collection->onload_handlers_count, collection->inline_event_handler_count,
        collection->async_ready_scripts,
        collection->defer_scripts, collection->load_blocking_scripts,
        collection->inline_source_bytes,
        collection->external_source_bytes, collection->onload_source_bytes);

    // admission diagnostics must remain available in optimized captures, where INFO is stripped.
    if (!script_task_diagnostics_enabled()) return;

    for (int i = 0; i < collection->scripts->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(collection->scripts, i);
        log_notice("script_runner_task: #%d phase=%s executed=%d kind=%s scheduling=%s compile=%s status=%s external=%d ready=%d load_blocking=%d attrs=[async:%d defer:%d nomodule:%d] src=%s bytes=%zu",
            task ? task->document_order : -1,
            phase, task && task->executed ? 1 : 0,
            task ? script_task_kind_name(task->kind) : "null",
            task ? script_task_scheduling_name(task->scheduling) : "null",
            task ? script_compile_policy_name(task->compile_policy) : "null",
            task ? script_task_status_name(task->status) : "null",
            task && task->external ? 1 : 0,
            task && task->ready_to_execute ? 1 : 0,
            task && task->load_blocking ? 1 : 0,
            task && task->async_attr ? 1 : 0,
            task && task->defer_attr ? 1 : 0,
            task && task->nomodule_attr ? 1 : 0,
            task && task->resolved_url ? task->resolved_url :
                (task && task->src_attr ? task->src_attr : "<inline>"),
            task ? task->source_len : 0);
    }

    for (int i = 0; i < collection->onload_handlers->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(collection->onload_handlers, i);
        log_notice("script_runner_task: #%d phase=%s executed=%d kind=%s compile=%s status=%s external=0 src=<body onload> bytes=%zu",
            task ? task->document_order : -1,
            phase, task && task->executed ? 1 : 0,
            task ? script_task_kind_name(task->kind) : "null",
            task ? script_compile_policy_name(task->compile_policy) : "null",
            task ? script_task_status_name(task->status) : "null",
            task ? task->source_len : 0);
    }
}

/**
 * Recursively walk the Element* tree, collecting <script> metadata and inline
 * source in document order. External source admission follows the complete
 * walk so independent requests can overlap before ordered consumption.
 */
static Url* script_document_base_url(DomDocument* document, Url* fallback) {
    return document && document->url ? dom_document_resolve_url(document)
        : fallback ? url_clone(fallback) : nullptr;
}

static void collect_scripts_recursive(Element* elem, JsScriptTaskCollection* collection,
                                      DomElement* dom_root, Url* base_url, int depth) {
    if (!elem) return;

    // guard against stack overflow from deeply nested DOM (fuzzer-found): this
    // pre-order walk runs before layout and uses the native stack per level.
    // Cap at the same depth as layout — content deeper than this is not laid
    // out anyway, so scripts there would never run.
    if (depth >= MAX_LAYOUT_DEPTH) {
        log_error("collect_scripts_recursive: max depth %d exceeded, skipping deeper nodes",
                  MAX_LAYOUT_DEPTH);
        return;
    }

    collection->inline_event_handler_count += element_inline_event_handler_count(elem);
    // the template element owns handlers, while its contents stay inert.
    TypeElmt* source_type = (TypeElmt*)elem->type;
    if (source_type && str_ieq_cstr(source_type->name.str, "template")) {
        // source tags alone cannot distinguish inert HTML from active foreign elements.
        DomElement* identity = dom_find_element_for_source(dom_root, elem);
        if (identity && !strcmp(dom_element_namespace_uri(identity),
                "http://www.w3.org/1999/xhtml")) return;
    }

    // check for <body onload="...">
    if (is_body_element(elem)) {
        const char* onload = extract_element_attribute(elem, "onload", nullptr);
        if (onload && onload[0]) {
            StrBuf* onload_buf = strbuf_new_cap(256);
            append_body_onload_source(onload, onload_buf);
            JsScriptTask* task = script_task_new(JS_SCRIPT_TASK_BODY_ONLOAD,
                collection->total_script_elements + collection->onload_handlers_count);
            if (task) {
                task->source = script_source_from_strbuf(onload_buf);
                task->source_len = onload_buf->length;
                collection->onload_handlers_count++;
                collection->onload_source_bytes += task->source_len;
                script_task_list_append(collection->onload_handlers, task);
            }
            strbuf_free(onload_buf);
        }
    }

    // check for <script> elements
    if (is_script_element(elem)) {
        int document_order = collection->total_script_elements++;
        JsScriptTask* task = script_task_new(JS_SCRIPT_TASK_CLASSIC, document_order);
        if (!task) return;
        task->script_element = elem;

        const char* type_attr = extract_element_attribute(elem, "type", nullptr);
        if (type_attr && type_attr[0]) {
            task->type_attr = mem_strdup(type_attr, MEM_CAT_JS_RUNTIME);
        }
        task->async_attr = element_has_attr_ci(elem, "async");
        task->defer_attr = element_has_attr_ci(elem, "defer");
        task->nomodule_attr = element_has_attr_ci(elem, "nomodule");
        bool module_pipeline_enabled = script_runner_module_scripts_enabled();
        bool module_script = is_module_script_type(type_attr);
        if (module_script) {
            task->kind = JS_SCRIPT_TASK_MODULE;
            task->scheduling = task->async_attr ? JS_SCRIPT_SCHED_ASYNC : JS_SCRIPT_SCHED_DEFER;
            task->compile_policy = JS_SCRIPT_COMPILE_MODULE_SEPARATE;
            task->load_blocking = true;
            if (!module_pipeline_enabled) {
                task->status = JS_SCRIPT_TASK_SKIPPED_MODULE_UNSUPPORTED;
                collection->skipped_scripts++;
                script_task_list_append(collection->scripts, task);
                return;
            }
        }
        if (!module_script && module_pipeline_enabled && task->nomodule_attr) {
            task->status = JS_SCRIPT_TASK_SKIPPED_NOMODULE;
            collection->skipped_scripts++;
            script_task_list_append(collection->scripts, task);
            return;
        }
        if (!module_script && !is_supported_classic_script_type(type_attr)) {
            task->status = JS_SCRIPT_TASK_SKIPPED_UNSUPPORTED_TYPE;
            collection->skipped_scripts++;
            script_task_list_append(collection->scripts, task);
            return;
        }

        const char* src_attr = extract_element_attribute(elem, "src", nullptr);
        if (src_attr) {
            task->external = true;
            task->src_attr = mem_strdup(src_attr, MEM_CAT_JS_RUNTIME);
            task->load_blocking = true;
            if (task->async_attr) {
                task->scheduling = JS_SCRIPT_SCHED_ASYNC;
            } else if (task->defer_attr) {
                task->scheduling = JS_SCRIPT_SCHED_DEFER;
            }
            task->compile_policy = task->kind == JS_SCRIPT_TASK_MODULE
                ? JS_SCRIPT_COMPILE_MODULE_SEPARATE
                : JS_SCRIPT_COMPILE_EXTERNAL_SEPARATE;
            collection->external_scripts++;
            if (!src_attr[0]) {
                task->load_blocking = false;
                task->status = JS_SCRIPT_TASK_LOAD_FAILED;
                script_task_list_append(collection->scripts, task);
                return;
            }
            if (!s_execute_external_scripts) {
                task->status = JS_SCRIPT_TASK_SKIPPED_EXTERNAL_DISABLED;
                collection->skipped_scripts++;
                script_task_list_append(collection->scripts, task);
                return;
            }
            bool is_http = false;
            char* resolved = resolve_script_url(src_attr, base_url, &is_http);
            if (!resolved) {
                task->status = JS_SCRIPT_TASK_LOAD_FAILED;
                failed_external_scripts++;
                script_task_list_append(collection->scripts, task);
                return;
            }
            task->resolved_url = resolved;
            if (!input_resource_policy_admits(collection->resource_policy, resolved)) {
                task->status = JS_SCRIPT_TASK_SKIPPED_RESOURCE_POLICY;
                collection->skipped_scripts++;
                script_task_list_append(collection->scripts, task);
                return;
            }
            if (strcmp(task->resolved_url, "builtin:wpt-testharness.js") == 0) {
                collection->testharness_seen = true;
            }
            script_task_list_append(collection->scripts, task);
            return;
        }

        StrBuf* inline_buf = strbuf_new_cap(256);
        extract_script_text(elem, inline_buf);
        // the realm's declaration instantiation owns exports; keep author source unchanged.
        task->source = script_source_from_strbuf(inline_buf);
        task->source_len = inline_buf->length;
        collection->inline_scripts++;
        collection->inline_source_bytes += task->source_len;
        script_task_mark_ready(collection, task);
        strbuf_free(inline_buf);
        script_task_list_append(collection->scripts, task);
        return;  // don't recurse into script children
    }

    // recurse into child elements
    DomParsedChildren children = dom_parsed_children(dom_root ? dom_root->doc.get() : nullptr, elem);
    for (int64_t i = 0; i < children.length(); i++) {
        Item child = children.at(i);
        TypeId tid = get_type_id(child);
        if (tid == LMD_TYPE_ELEMENT) {
            collect_scripts_recursive(child.element, collection, dom_root, base_url, depth + 1);
        }
    }
}

static void prefetch_external_script_sources(JsScriptTaskCollection* collection,
                                             NetworkResourceManager* resource_manager,
                                             DocumentScriptPhaseTiming* timing) {
    if (!collection || !resource_manager) return;
    uint64_t prefetch_start_us = timing ? time_now_us() : 0;
    for (int i = 0; i < collection->scripts->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(collection->scripts, i);
        if (!task || !task->external || task->status != JS_SCRIPT_TASK_READY ||
            !task->resolved_url || !radiant_url_is_http(task->resolved_url)) {
            continue;
        }
        task->network_resource = resource_manager_prefetch(
            resource_manager, task->resolved_url, script_task_resource_priority(task));
        if (task->network_resource && timing) timing->source_prefetch_tasks++;
    }
    if (timing) timing->source_prefetch_us += time_now_us() - prefetch_start_us;
}

static void load_external_script_sources(JsScriptTaskCollection* collection,
                                         NetworkResourceManager* resource_manager,
                                         DocumentScriptPhaseTiming* timing) {
    if (!collection) return;
    for (int i = 0; i < collection->scripts->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(collection->scripts, i);
        if (!task || !task->external || task->status != JS_SCRIPT_TASK_READY ||
            !task->resolved_url) {
            continue;
        }
        bool is_http = radiant_url_is_http(task->resolved_url);
        char* content = load_script_content_profiled(
            task->resolved_url, is_http, task->kind == JS_SCRIPT_TASK_MODULE,
            resource_manager, task->network_resource, timing);
        if (content) {
            if (script_source_is_html_document(content)) {
                // A changed or redirected script endpoint can return an HTML
                // document with a successful status; never feed it to LambdaJS.
                log_info("script_runner: skipping HTML response for external script: %s",
                         task->resolved_url);
                mem_free(content);
                task->status = JS_SCRIPT_TASK_SKIPPED_NON_SCRIPT_RESPONSE;
                collection->skipped_scripts++;
                continue;
            }
            task->source = content;
            task->source_len = strlen(content);
            collection->external_source_bytes += task->source_len;
            script_task_mark_ready(collection, task);
            loaded_external_scripts++;
        } else {
            task->status = JS_SCRIPT_TASK_LOAD_FAILED;
            failed_external_scripts++;
        }
    }
}

static const char* script_task_filename(JsScriptTask* task, char* scratch, size_t scratch_len) {
    if (!task) return "<script-task>";
    if (task->resolved_url && task->resolved_url[0]) return task->resolved_url;
    if (task->src_attr && task->src_attr[0]) return task->src_attr;
    if (task->kind == JS_SCRIPT_TASK_BODY_ONLOAD) return "<body-onload>";
    snprintf(scratch, scratch_len, "<inline-script-%d>", task->document_order);
    return scratch;
}

static EvalContext* script_eval_context_prepare(Runtime* runtime) {
    EvalContext* eval_context = runtime_get_eval_context(runtime);
    if (!eval_context) return nullptr;
    eval_context->heap = runtime_heap(runtime);
    eval_context->name_pool = runtime_name_pool(runtime);
    if (!runtime_type_list(runtime)) runtime_set_type_list(runtime, arraylist_new(64));
    eval_context->type_list = runtime_type_list(runtime);
    eval_context->pool = runtime_heap(runtime) ? runtime_heap(runtime)->pool : nullptr;
    return eval_context;
}

static bool script_eval_context_activate(Runtime* runtime) {
    EvalContext* task_context = script_eval_context_prepare(runtime);
    if (!task_context || !eval_context_init(task_context)) return false;
    if (js_runtime_state_for(task_context) &&
            !js_runtime_state_init(task_context)) {
        return false;
    }
    // Recovery clears heap-bound transient state after a script fault. Every
    // following task still needs the document realm's Input owner before
    // it can install properties.
    return js_runtime_state_ensure_input(task_context);
}

static Item execute_js_source_with_preamble(Runtime* runtime, JsPreambleState* preamble,
                                            const char* source, size_t source_len,
                                            const char* filename, bool refresh_snapshot,
                                            uint64_t* result_home) {
    if (!runtime || (!preamble && !runtime->js_ast_backend && !js_ast_interpreter_forced())) return ItemError;
    if (!source) {
        source = "";
        source_len = 0;
    }

    if (!script_eval_context_activate(runtime)) return ItemError;
    Item result = transpile_js_to_mir_with_preamble_len(runtime, source, source_len, filename,
                                                        preamble, result_home);
    js_mir_accumulate_last_phase_timing(false);

    if (refresh_snapshot && get_type_id(result) != LMD_TYPE_ERROR) {
        preamble_state_update_from_eval_snapshot(preamble);
    }
    return result;
}

static Item execute_js_module_source(Runtime* runtime, const char* source, size_t source_len,
                                     const char* filename) {
    if (!runtime) return ItemError;
    if (!source) {
        source = "";
        source_len = 0;
    }
    (void)source_len;

    if (!script_eval_context_activate(runtime)) return ItemError;
    Item result = transpile_js_module_to_mir(runtime, source, filename);
    js_mir_accumulate_last_phase_timing(false);

    if (result.item == 0 || get_type_id(result) == LMD_TYPE_NULL) {
        return ItemError;
    }
    return result;
}

static void script_runner_set_ready_state(Runtime* runtime, const char* ready_state) {
    DomDocument* doc = runtime ? (DomDocument*)runtime->dom_doc : nullptr;
    if (doc) {
        doc->js.ready_state = ready_state ? ready_state : "complete";
    }
}

static const char LIFECYCLE_INTERACTIVE_SOURCE[] =
    "if (document && document.dispatchEvent && typeof Event === 'function') {\n"
    "  document.dispatchEvent(new Event('readystatechange'));\n"
    "}\n";
static const char LIFECYCLE_DOM_CONTENT_LOADED_SOURCE[] =
    "if (document && document.dispatchEvent && typeof Event === 'function') {\n"
    // DOMContentLoaded is observable through Window because the browser event
    // bubbles from Document; the default Event constructor flag is false.
    "  document.dispatchEvent(new Event('DOMContentLoaded', { bubbles: true }));\n"
    "}\n";
static const char LIFECYCLE_WINDOW_LOAD_SOURCE[] =
    "if (window && window.dispatchEvent && typeof Event === 'function') {\n"
    "  window.dispatchEvent(new Event('load'));\n"
    // EventTarget dispatch invokes the window `onload` event-handler property
    // after registered listeners; calling it again here duplicated the handler
    // and placed the first invocation before addEventListener callbacks.
    "}\n";
static const char LIFECYCLE_WINDOW_PAGE_SHOW_SOURCE[] =
    "if (window && window.dispatchEvent && typeof Event === 'function') {\n"
    // The initial document is not restored from the back-forward cache.
    "  var event = new Event('pageshow'); event.persisted = false;\n"
    "  window.dispatchEvent(event);\n"
    "}\n";

static const char LIFECYCLE_INTERACTIVE_FILENAME[] =
    "<document-readystatechange-interactive>";
static const char LIFECYCLE_DOM_CONTENT_LOADED_FILENAME[] =
    "<document-domcontentloaded>";
static const char LIFECYCLE_COMPLETE_FILENAME[] =
    "<document-readystatechange-complete>";
static const char LIFECYCLE_WINDOW_LOAD_FILENAME[] = "<window-load>";
static const char LIFECYCLE_WINDOW_PAGE_SHOW_FILENAME[] = "<window-pageshow>";

static bool execute_lifecycle_snippet(Runtime* runtime, JsPreambleState* preamble,
                                      const char* source, const char* filename) {
    if (item_is_error(js_execution_interrupt_status())) return false;
    Item result;
    uint64_t result_home = 0;
    // Lifecycle dispatch targets the current document's listener graph; keep
    // it in the document realm instead of reusing a cross-document MIR unit.
    result = execute_js_source_with_preamble(
        runtime, preamble, source, strlen(source), filename, false, &result_home);
    js_microtask_flush();
    if (get_type_id(result) == LMD_TYPE_ERROR) {
        log_error("execute_document_scripts: lifecycle task failed: %s", filename);
        return false;
    }
    return true;
}

static bool prepare_browser_preamble_consumer(const JsPreambleState* preamble) {
    if (preamble && preamble->mvp_realm) return true;
    if (!preamble || preamble->module_state_id == UINT32_MAX) return false;
    uint32_t active_state_id = lambda_active_module_state_id();
    if (active_state_id != preamble->module_state_id) return true;

    uint32_t preamble_state_id = preamble->module_state_id;
    if (!lambda_module_state_reserve_and_activate(
                    (uint32_t)preamble->module_var_count) ||
            !lambda_module_state_copy_var_prefix(preamble_state_id,
                lambda_active_module_state_id(),
                (uint32_t)preamble->module_var_count)) {
        return false;
    }
    // Browser scripts share one document-local consumer slab. Keeping the
    // immutable preamble slab separate prevents later declarations from
    // contaminating cached preamble instances or subsequent documents.
    return true;
}

static void script_runner_report_result(Item result, const char* phase_name, const char* filename) {
    if (!item_is_error(result)) return;

    char message[1024];
    js_error_lane_format(result, message, sizeof(message));
    log_error("execute_document_scripts: %s exception in %s%s%s",
              phase_name ? phase_name : "script",
              filename ? filename : "<unknown>",
              message[0] ? ": " : "",
              message[0] ? message : "");
}

static DomElement* script_task_element(DomDocument* document, JsScriptTask* task) {
    if (!task) return nullptr;
    if (task->inline_script) return task->inline_script;
    return document ? dom_find_element_for_source(document->root, task->script_element) : nullptr;
}

static bool script_task_bind_element(DomDocument* document, JsScriptTask* task, DomElement* element) {
    if (!element) return true;
    task->script_ref = dom_node_ref(element);
    if (!dom_node_pin(document, task->script_ref, DOM_NODE_PIN_EVENT_QUEUE)) return false;
    task->script_document = document;
    task->inline_script = element;
    return true;
}

static JsScriptTask* script_task_collect_current(DomDocument* document, DomElement* script) {
    JsScriptTaskCollection current;
    if (!script_task_collection_init(&current)) return nullptr;
    current.resource_policy = document->resource_policy;
    Url* base = script_document_base_url(document, document->url);
    collect_scripts_recursive(dom_element_to_element(script), &current, document->root, base, 0);
    if (base) url_destroy(base);
    JsScriptTask* task = (JsScriptTask*)arraylist_get(current.scripts, 0);
    if (task) current.scripts->data[0] = nullptr;
    script_task_collection_free(&current);
    return task;
}

static void script_task_load_source(DomDocument* document, JsScriptTask* task) {
    void* entries[] = {task};
    ArrayList scripts = {};
    scripts.data = entries;
    scripts.length = 1;
    JsScriptTaskCollection current = {};
    current.scripts = &scripts;
    load_external_script_sources(&current, document->resource_manager, nullptr);
}

static bool script_scheduler_enqueue(DomDocument* document, JsScriptTaskCollection* collection,
                                     JsScriptSchedulerQueues* queues) {
    if (!collection || !queues) return false;

    for (int i = 0; i < collection->scripts->length; i++) {
        JsScriptTask* task = (JsScriptTask*)arraylist_get(collection->scripts, i);
        DomElement* element = script_task_element(document, task);
        if (!script_task_bind_element(document, task, element)) return false;
        if (dom_element_is_html_tag(element, MARKUP_NAME_SCRIPT)) {
            if (DomStyleRareExt* state = element->ensure_rare_ext()) {
                state->script_parser_pending = true;
                state->script_parser_inserted = true;
            }
        }
        // preparation visits every parser candidate before assigning its execution phase.
        if (!arraylist_append(queues->post_dom, task)) {
            return false;
        }
    }
    return true;
}

static bool script_task_prepare(DomDocument* document, JsScriptTask* task) {
    if (!task || task->prepared) return true;
    task->prepared = true;
    DomElement* script = script_task_element(document, task);
    DomStyleRareExt* state = dom_element_is_html_tag(script, MARKUP_NAME_SCRIPT)
        ? script->ensure_rare_ext() : nullptr;
    if (state) state->script_parser_pending = false;
    if (!script || script->doc.get() != document || !dom_element_is_connected(script) ||
            (state && state->script_already_started)) {
        task->status = JS_SCRIPT_TASK_SKIPPED_PREPARATION;
        task->ready_to_execute = false;
        return true;
    }

    // the preload scan is not preparation: earlier scripts and their observers can
    // change this element. Snapshot once here, before deferring execution.
    JsScriptTask* fresh = script_task_collect_current(document, script);
    if (!fresh) return false;
    if (fresh->external && fresh->status == JS_SCRIPT_TASK_READY) {
        if (task->resolved_url && fresh->resolved_url &&
                !strcmp(task->resolved_url, fresh->resolved_url)) {
            // reuse the speculative fetch, including failures, when preparation keeps its URL.
            fresh->source = task->source;
            fresh->source_len = task->source_len;
            fresh->network_resource = task->network_resource;
            fresh->status = task->status;
            fresh->ready_to_execute = task->ready_to_execute;
            task->source = nullptr;
        } else {
            script_task_load_source(document, fresh);
        }
    }
    fresh->inline_script = script;
    fresh->script_document = task->script_document;
    fresh->script_ref = task->script_ref;
    fresh->document_order = task->document_order;
    fresh->prepared = true;
    script_task_release_source(task);
    *task = *fresh;
    mem_free(fresh);
    if (state && (script_task_is_executable(task) || script_task_has_load_failure(task))) {
        state->script_already_started = task->external || task->source_len > 0;
    }
    return true;
}

class DocumentCurrentScriptScope {
public:
    DocumentCurrentScriptScope(Runtime* runtime, JsScriptTask* task, bool preparing = false)
        : roots(3), pending_head(roots, ItemNull), moving_child(roots, ItemNull), script_target(roots, ItemNull),
          document(nullptr), previous(nullptr), previous_cursor(nullptr), head(nullptr),
          active(false), current_script_restored(false), parser_inserted(false),
          publish_parser_arrivals(preparing), ready(true) {
        if (!runtime || !task) return;
        DomDocument* doc = (DomDocument*)runtime->dom_doc;
        DomElement* script = script_task_element(doc, task);
        if (!doc || !script) return;
        if (!roots.valid()) { ready = false; return; }
        // completion still targets this element if evaluation removes it and triggers a layout sweep.
        script_target.set(dom_wrap_element(script));
        if (!preparing && task->kind != JS_SCRIPT_TASK_CLASSIC) return;
        document = doc;
        if (task->parser_inserted && (preparing || task->scheduling == JS_SCRIPT_SCHED_POST_DOM) &&
                !doc->js.current_script && script->parent && script->parent->is_element() &&
                script->parent->as_element()->tag_id == MARKUP_NAME_HEAD && script->next_sibling) {
            // parser-blocking head scripts must append before the unparsed head tail.
            head = script->parent->as_element();
            DomElement* fragment = dom_document_fragment_create(doc);
            if (!fragment || !roots.valid()) { ready = false; return; }
            pending_head.set(dom_wrap_element(fragment));
            while (DomNode* next = script->next_sibling) {
                moving_child.set(dom_wrap_element(next));
                if (!dom_parser_move_child(fragment, next)) {
                    ready = false;
                    return;
                }
            }
        }
        if (preparing) return;
        previous = dom_document_swap_current_script(document, dom_shadow_root(script) ? nullptr : script);
        previous_cursor = doc->js.write_cursor;
        parser_inserted = task->parser_inserted;
        if (parser_inserted) doc->js.write_cursor = script;
        active = true;
    }

    ~DocumentCurrentScriptScope() {
        if (active) {
            restore_current_script();
            if (parser_inserted && !previous) ((DomDocument*)document)->js.write_cursor = previous_cursor;
        }
        if (head && pending_head.get().item != ItemNull.item) {
            DomElement* fragment = (DomElement*)dom_unwrap_element(pending_head.get());
            bool publish = publish_parser_arrivals;
            while (DomNode* next = fragment->first_child) {
                moving_child.set(dom_wrap_element(next));
                if (!dom_parser_move_child(head, next)) {
                    log_error("script_parser_head: could not resume the pending head nodes");
                    break;
                }
                if (publish) {
                    // the initial cascade already saw these nodes. Only observers see their parser arrival.
                    dom_observers_mutation_notify(DOM_JS_MUTATION_CHILD_INSERT,
                        next, head, nullptr, nullptr);
                    if (next->is_element() &&
                            dom_element_is_html_tag(next->as_element(), MARKUP_NAME_SCRIPT)) publish = false;
                }
            }
        }
    }

    void restore_current_script() {
        if (active && !current_script_restored) {
            dom_document_swap_current_script(document, previous);
            current_script_restored = true;
        }
    }

    DomElement* event_target() const {
        return (DomElement*)dom_unwrap_element(script_target.get());
    }

    bool valid() const { return ready; }

private:
    RootFrame roots;
    Rooted<Item> pending_head;
    Rooted<Item> moving_child;
    Rooted<Item> script_target;
    void* document;
    void* previous;
    DomNode* previous_cursor;
    DomElement* head;
    bool active;
    bool current_script_restored;
    bool parser_inserted;
    bool publish_parser_arrivals;
    bool ready;
};

static void script_task_dispatch_resource_event(Runtime* runtime, DomElement* element,
        const char* type, const char* filename) {
    // completion shares bootstrap's mutation batch, including evaluation's pending stylesheet writes.
    RuntimeExecutionScope execution_scope(runtime_get_eval_context(runtime));
    script_runner_report_result(dom_dispatch_resource_event(element, type), "script-resource", filename);
    script_runner_report_result(js_microtask_flush_result(), "script-resource", filename);
}

static void script_task_report_load_failure(Runtime* runtime, JsScriptTask* task,
        const char* filename) {
    DomDocument* doc = (DomDocument*)runtime->dom_doc;
    DomElement* element = script_task_element(doc, task);
    script_task_dispatch_resource_event(runtime, element, "error", filename);
    log_error("script_runner: script source load failed: %s", filename);
}

static Item execute_classic_script_task(Runtime* runtime, JsPreambleState* preamble,
                                       JsScriptTask* task, const char* filename, uint64_t* result_home) {
    return execute_js_source_with_preamble(runtime, preamble, task->source, task->source_len,
                                          filename, true, result_home);
}

static void prepare_connected_external_script(DomElement* script);

static void prepare_connected_inline_script(DomElement* script, StrBuf** source_owner) {
    DomDocument* document = script->doc;
    if (!document || document->scripting_disabled || !dom_node_is_connected(script)) return;
    DomStyleRareExt* state = script->ensure_rare_ext();
    if (!state || state->script_parser_pending || state->script_already_started) return;
    const char* type = dom_element_attribute_value_ns(script, "", "type");
    char legacy_type[64];
    if (!type) {
        const char* language = dom_element_attribute_value_ns(script, "", "language");
        if (language && *language) {
            snprintf(legacy_type, sizeof(legacy_type), "text/%s", language);
            type = legacy_type;
        }
    }
    const char* src = dom_element_attribute_value_ns(script, "", "src");
    // external modules use the same prepared-source queue and existing graph evaluator.
    if (!is_supported_classic_script_type(type) &&
        !(src && is_module_script_type(type))) return;

    Runtime* runtime = document->js.runtime;
    if (!runtime && context && context->runtime && context->runtime->dom_doc == document)
        runtime = context->runtime;
    if (!runtime || !context || context->runtime != runtime) return;
    if (src) {
        state->script_already_started = true;
        prepare_connected_external_script(script);
        return;
    }
    auto* preamble = (JsPreambleState*)(document->js.preparing_script_preamble
        ? document->js.preparing_script_preamble : document->js.preamble_state);

    StrBuf* source = strbuf_new_cap(256);
    if (!source) return;
    // The reaction owns the source even when watchdog recovery interrupts evaluation.
    *source_owner = source;
    for (DomNode* child = dom_source_child(script, true); child; child = dom_source_sibling(child, true)) {
        DomText* text = child->as_text();
        if (text && text->text && text->length > 0) strbuf_append_str_n(source, text->text, text->length);
    }
    if (!source->length) return;
    state->script_already_started = true;
    if (script_runner_module_scripts_enabled() && dom_element_attribute_value_ns(script, "", "nomodule")) return;
    JsScriptTask task = {};
    task.kind = JS_SCRIPT_TASK_CLASSIC;
    task.inline_script = script;
    task.source_len = source->length;
    task.source = source->str;

    static const char filename[] = "<dynamic-inline-script>";
    DocumentCurrentScriptScope current_script(runtime, &task);
    if (!current_script.valid()) return;
    uint64_t result_home = 0;
    Item result = execute_classic_script_task(runtime, preamble, &task, filename, &result_home);
    script_runner_report_result(result, "dynamic inline", filename);
    // The enclosing host task owns the microtask checkpoint.
}

static bool execute_script_task_queue(Runtime* runtime, ArrayList* queue,
                                      JsPreambleState* preamble,
                                      const char* phase_name,
                                      JsScriptSchedulerQueues* parser_queues = nullptr,
                                      size_t* source_total = nullptr) {
    if (!queue) return true;
    size_t local_source_bytes = 0;
    size_t& accepted_source_bytes = source_total ? *source_total : local_source_bytes;
    size_t total_compile_limit = script_total_compile_limit_bytes();
    for (int i = 0; i < queue->length; i++) {
        if (item_is_error(js_execution_interrupt_status())) return false;
        JsScriptTask* task = (JsScriptTask*)arraylist_get(queue, i);
        if (!parser_queues && task->scheduling == JS_SCRIPT_SCHED_ASYNC) {
            // Ready async scripts run as separate tasks. Give elapsed loading
            // its rendering opportunity before installing the next currentScript.
            RuntimeExecutionScope turn(runtime_get_eval_context(runtime));
            js_event_loop_pump_loading();
            if (item_is_error(js_execution_interrupt_status())) return false;
        }
        DocumentCurrentScriptScope preparation(runtime, parser_queues ? task : nullptr, true);
        if (!preparation.valid()) return false;
        if (parser_queues) {
            // restoring the parser tail can enqueue observers that must run before preparation.
            Item checkpoint = js_microtask_flush_result();
            script_runner_report_result(checkpoint, "script-preparation", nullptr);
            if (item_is_error(js_execution_interrupt_status()) ||
                    !script_task_prepare((DomDocument*)runtime->dom_doc, task)) return false;
            if ((script_task_is_executable(task) || script_task_has_load_failure(task)) &&
                    task->scheduling != JS_SCRIPT_SCHED_POST_DOM) {
                ArrayList* scheduled = task->scheduling == JS_SCRIPT_SCHED_ASYNC
                    ? parser_queues->async_ready : parser_queues->defer;
                if (!arraylist_append(scheduled, task)) return false;
                continue;
            }
        }
        if (task->script_document && task->inline_script->doc.get() != task->script_document) {
            // a prepared script belongs to its preparation document after adoption too.
            task->status = JS_SCRIPT_TASK_SKIPPED_PREPARATION;
            task->ready_to_execute = false;
        }
        if (script_task_has_load_failure(task)) {
            char filename_buf[64];
            script_task_report_load_failure(runtime, task,
                script_task_filename(task, filename_buf, sizeof(filename_buf)));
            task->executed = true;
            continue;
        }
        if (!script_task_is_executable(task)) continue;

        char filename_buf[64];
        const char* filename = script_task_filename(task, filename_buf, sizeof(filename_buf));
        const char* source = task->source ? task->source : "";
        const char* external_override = getenv("RADIANT_JS_EXTERNAL_SCRIPT_BYTES");
        // Normal loads use the AST executor. Its process memory check and the
        // document source budget replace the older per-script MIR safeguard.
        bool use_document_budget = runtime->js_ast_backend && !s_static_headless_snapshot &&
            (!external_override || !external_override[0]);
        size_t external_compile_limit = script_external_compile_limit_bytes(use_document_budget, total_compile_limit);
        if (task->external && task->source_len > external_compile_limit) {
            // Some modern sites ship multi-megabyte bundles that exceed the
            // current LambdaJS browser-compat budget; skip them before MIR
            // compilation can exhaust memory or crash the smoke viewer.
            task->status = JS_SCRIPT_TASK_SKIPPED_LARGE_DEFER;
            log_info("execute_document_scripts: skipping large external script before layout: %zu bytes > %zu (%s)",
                     task->source_len,
                     external_compile_limit,
                     filename ? filename : "<external-script>");
            continue;
        }
        if (total_compile_limit != (size_t)-1 &&
            (accepted_source_bytes >= total_compile_limit ||
             task->source_len > total_compile_limit - accepted_source_bytes)) {
            // Browser smoke loads should keep rendering after the current JS
            // compatibility budget is exhausted, rather than crashing in JIT.
            task->status = JS_SCRIPT_TASK_SKIPPED_LARGE_DEFER;
            log_info("execute_document_scripts: skipping script after total browser JS budget: %zu + %zu > %zu (%s)",
                     accepted_source_bytes,
                     task->source_len,
                     total_compile_limit,
                     filename ? filename : "<script>");
            continue;
        }
        size_t prelayout_defer_limit = script_prelayout_defer_limit_bytes();
        if (task->external &&
            (task->scheduling == JS_SCRIPT_SCHED_DEFER ||
             task->scheduling == JS_SCRIPT_SCHED_ASYNC) &&
            task->source_len > prelayout_defer_limit) {
            task->status = JS_SCRIPT_TASK_SKIPPED_LARGE_DEFER;
            log_info("execute_document_scripts: skipping large %s external script before layout: %zu bytes > %zu (%s)",
                     phase_name ? phase_name : "scheduled",
                     task->source_len,
                     prelayout_defer_limit,
                     filename ? filename : "<external-script>");
            continue;
        }
        accepted_source_bytes += task->source_len;
#ifndef NDEBUG
        bool timing_enabled = script_task_timing_enabled();
        long task_start_us = timing_enabled ? script_runner_wall_now_us() : 0;
#endif
        uint64_t result_home = 0;
        Item result;
        DocumentCurrentScriptScope current_script(runtime, task);
        if (!current_script.valid()) return false;
        if (task->kind == JS_SCRIPT_TASK_MODULE) {
            // each inline module owns a distinct record; URL resolution and
            // import.meta use the document snapshot behind its task label.
            result = execute_js_module_source(
                runtime, source, task->source_len, filename);
        } else {
            result = execute_classic_script_task(runtime, preamble, task, filename, &result_home);
        }
#ifndef NDEBUG
        if (timing_enabled) {
            long task_wall_us = script_runner_wall_now_us() - task_start_us;
            JsMirPhaseTiming phase_timing = {};
            js_mir_get_last_phase_timing(&phase_timing);
            log_notice("script_runner_timing: phase=%s order=%d kind=%s status=%s wall_us=%ld mir_total_us=%ld mir_recorded_total_us=%ld parse_us=%ld ast_us=%ld early_us=%ld imports_us=%ld mir_us=%ld link_us=%ld execute_us=%ld cleanup_us=%ld bytes=%zu src=%s",
                     phase_name ? phase_name : "scheduled",
                     task->document_order,
                     script_task_kind_name(task->kind),
                     get_type_id(result) == LMD_TYPE_ERROR ? "error" : "ok",
                     task_wall_us,
                     script_runner_timing_total_us(&phase_timing),
                     phase_timing.total_us,
                     phase_timing.parse_us,
                     phase_timing.ast_us,
                     phase_timing.early_us,
                     phase_timing.imports_us,
                     phase_timing.mir_us,
                     phase_timing.link_us,
                     phase_timing.execute_us,
                     phase_timing.cleanup_us,
                     task->source_len,
                     filename);
        }
#endif
        bool load_failed = get_type_id(result) == LMD_TYPE_ERROR &&
            task->kind == JS_SCRIPT_TASK_MODULE && js_module_source_fetch_failed(runtime, filename);
        if (get_type_id(result) == LMD_TYPE_ERROR) {
            if (load_failed) {
                // HTML reports a failed graph fetch on the script element, not as an executed exception.
                script_task_report_load_failure(runtime, task, filename);
            } else {
                script_runner_report_result(result, phase_name, filename);
                log_error("execute_document_scripts: %s script task failed: %s",
                          phase_name ? phase_name : "scheduled", filename);
            }
        }
        // classic bindings already share the realm; task boundaries must not inspect author globals.
        Item microtask_result = js_microtask_flush_result();
        script_runner_report_result(microtask_result, phase_name, filename);
        task->executed = true;
        if (task->external && !load_failed) {
            // load follows evaluation, including runtime throws, while parser tail/cursor stay suspended.
            current_script.restore_current_script();
            script_task_dispatch_resource_event(runtime, current_script.event_target(), "load", filename);
        }
    }
    return true;
}

struct DynamicScriptTasks : DomDocumentResourceData {
    DomDocument* document;
    ArrayList* tasks;
    size_t accepted_source_bytes;
    int pending;
    int completion_order;
    bool scheduled;
};

static void dynamic_script_tasks_destroy(DomDocumentResourceData* data) {
    auto* state = (DynamicScriptTasks*)data;
    // queued callbacks resolve through the document resource, never a borrowed state pointer.
    script_task_list_free(state->tasks);
    mem_free(state);
}

static DynamicScriptTasks* dynamic_script_tasks(DomDocument* document, bool create) {
    if (!document || document->destroying) return nullptr;
    for (DomDocumentResource* resource = document->resources; resource; resource = resource->next) {
        if (resource->destroy == dynamic_script_tasks_destroy)
            return (DynamicScriptTasks*)resource->data.get();
    }
    if (!create) return nullptr;
    auto* state = (DynamicScriptTasks*)mem_calloc(1, sizeof(DynamicScriptTasks), MEM_CAT_JS_RUNTIME);
    if (!state) return nullptr;
    state->document = document;
    state->tasks = arraylist_new(4);
    if (!state->tasks || !dom_document_add_resource(document, state, dynamic_script_tasks_destroy, context)) {
        dynamic_script_tasks_destroy(state);
        return nullptr;
    }
    return state;
}

static JsScriptTask* dynamic_script_callback_task(Item token, DynamicScriptTasks** owner) {
    Runtime* runtime = context ? context->runtime : nullptr;
    auto* document = runtime ? (DomDocument*)runtime->dom_doc : nullptr;
    DynamicScriptTasks* state = dynamic_script_tasks(document, false);
    if (!state || get_type_id(token) != LMD_TYPE_INT) return nullptr;
    int64_t index = it2i(token);
    if (index < 0 || index >= state->tasks->length) return nullptr;
    auto* task = (JsScriptTask*)arraylist_get(state->tasks, (int)index);
    if (!task || task->inline_script != dom_unwrap_element(js_get_this())) return nullptr;
    *owner = state;
    return task;
}

static JsScriptTask* dynamic_script_next_ready(DynamicScriptTasks* state) {
    JsScriptTask* next = nullptr;
    bool ordered_seen = false;
    for (int i = 0; i < state->tasks->length; i++) {
        auto* task = (JsScriptTask*)arraylist_get(state->tasks, i);
        if (!task) continue;
        if (task->scheduling != JS_SCRIPT_SCHED_ASYNC) {
            if (ordered_seen) continue;
            ordered_seen = true;
        }
        if (task->completion_order && (!next || task->completion_order < next->completion_order)) next = task;
    }
    return next;
}

static Item dynamic_script_dispatch(Item token);

static void dynamic_script_schedule(DynamicScriptTasks* state) {
    if (state->scheduled) return;
    JsScriptTask* task = dynamic_script_next_ready(state);
    if (!task) return;
    RootFrame roots(2);
    Rooted<Item> target(roots, dom_wrap_element(task->inline_script));
    Item index = {.item = i2it(task->document_order)};
    Rooted<Item> callback(roots, js_bind_function(dom_realm_new_function(dynamic_script_dispatch),
        target.get(), &index, 1));
    if (!dom_realm_is_callable(callback.get())) return;
    state->scheduled = true;
    dom_schedule_task(callback.get());
}

static Item dynamic_script_dispatch(Item token) {
    DynamicScriptTasks* state = nullptr;
    if (!dynamic_script_callback_task(token, &state)) return ItemNull;
    JsScriptTask* task = dynamic_script_next_ready(state);
    if (!task) {
        state->scheduled = false;
        return ItemNull;
    }
    void* entries[] = {task};
    ArrayList queue = {};
    queue.data = entries;
    queue.length = 1;
    Runtime* runtime = context->runtime;
    auto* preamble = (JsPreambleState*)(state->document->js.preparing_script_preamble
        ? state->document->js.preparing_script_preamble : state->document->js.preamble_state);
    // keep the dispatch reserved while evaluation can pump another source's
    // completion. The currently running task remains owned until it returns.
    execute_script_task_queue(runtime, &queue, preamble, "dynamic script", nullptr,
        &state->accepted_source_bytes);
    if (script_task_diagnostics_enabled()) {
        log_notice("script_runner_dynamic: order=%d executed=%d status=%s bytes=%zu src=%s",
            task->document_order, task->executed ? 1 : 0, script_task_status_name(task->status),
            task->source_len, task->resolved_url ? task->resolved_url : "<empty-src>");
    }
    state->tasks->data[task->document_order] = nullptr;
    state->pending--;
    script_task_free(task);
    state->scheduled = false;
    if (!item_is_error(js_execution_interrupt_status())) dynamic_script_schedule(state);
    return ItemNull;
}

static Item dynamic_script_failed(Item token, Item reason) {
    (void)reason;
    DynamicScriptTasks* state = nullptr;
    JsScriptTask* task = dynamic_script_callback_task(token, &state);
    if (!task) return ItemNull;
    task->status = JS_SCRIPT_TASK_LOAD_FAILED;
    task->completion_order = ++state->completion_order;
    dynamic_script_schedule(state);
    return ItemNull;
}

static Item dynamic_script_body(Item token, Item body) {
    DynamicScriptTasks* state = nullptr;
    JsScriptTask* task = dynamic_script_callback_task(token, &state);
    if (!task) return ItemNull;
    if (get_type_id(body) != LMD_TYPE_STRING || script_source_is_html_document(it2s(body)->chars))
        return dynamic_script_failed(token, ItemNull);
    String* source = it2s(body);
    task->source = mem_strndup(source->chars, source->len, MEM_CAT_JS_RUNTIME);
    if (!task->source) return dynamic_script_failed(token, ItemNull);
    task->source_len = source->len;
    script_task_mark_ready(nullptr, task);
    task->completion_order = ++state->completion_order;
    dynamic_script_schedule(state);
    return ItemNull;
}

static Item dynamic_script_response(Item token, Item response) {
    DynamicScriptTasks* state = nullptr;
    if (!dynamic_script_callback_task(token, &state)) return ItemNull;
    RootFrame roots(5);
    Rooted<Item> result(roots, response);
    Item status = dom_realm_get_cstr(result.get(), "status");
    if (get_type_id(status) != LMD_TYPE_INT || it2i(status) < 200 || it2i(status) >= 300)
        return dynamic_script_failed(token, ItemNull);
    Rooted<Item> method(roots, dom_realm_get_cstr(result.get(), "text"));
    Rooted<Item> body(roots, dom_realm_call(method.get(), result.get(), nullptr, 0));
    Rooted<Item> success(roots, js_bind_function(dom_realm_new_function(dynamic_script_body),
        js_get_this(), &token, 1));
    Rooted<Item> failure(roots, js_bind_function(dom_realm_new_function(dynamic_script_failed),
        js_get_this(), &token, 1));
    if (item_is_error(body.get()) || item_is_error(dom_realm_promise_then(body.get(), success.get(), failure.get())))
        return dynamic_script_failed(token, ItemNull);
    return ItemNull;
}

static void prepare_connected_external_script(DomElement* script) {
    DomDocument* document = script->doc;
    JsScriptTask* task = script_task_collect_current(document, script);
    if (!task) return;
    if ((task->kind != JS_SCRIPT_TASK_CLASSIC && task->kind != JS_SCRIPT_TASK_MODULE) ||
            (task->status != JS_SCRIPT_TASK_READY && !script_task_has_load_failure(task))) {
        script_task_free(task);
        return;
    }
    DynamicScriptTasks* state = dynamic_script_tasks(document, true);
    if (!state || !script_task_bind_element(document, task, script)) {
        script_task_free(task);
        return;
    }
    task->parser_inserted = false;
    task->prepared = true;
    // dynamic defer attributes do not order execution; only the async IDL setter clears force-async.
    task->scheduling = task->async_attr || !script->rare_ext->script_force_async_cleared
        ? JS_SCRIPT_SCHED_ASYNC : JS_SCRIPT_SCHED_DEFER;
    task->document_order = state->tasks->length;
    if (!script_task_list_append(state->tasks, task)) return;
    state->pending++;
    if (script_task_has_load_failure(task)) {
        task->completion_order = ++state->completion_order;
        dynamic_script_schedule(state);
        return;
    }
    RootFrame roots(5);
    Rooted<Item> url(roots, make_string_item(task->resolved_url));
    Rooted<Item> promise(roots, js_fetch_with_initiator(url.get(), ItemNull, "script"));
    Rooted<Item> target(roots, dom_wrap_element(script));
    Item token = {.item = i2it(task->document_order)};
    Rooted<Item> success(roots, js_bind_function(dom_realm_new_function(dynamic_script_response),
        target.get(), &token, 1));
    Rooted<Item> failure(roots, js_bind_function(dom_realm_new_function(dynamic_script_failed),
        target.get(), &token, 1));
    if (item_is_error(promise.get()) ||
            item_is_error(dom_realm_promise_then(promise.get(), success.get(), failure.get()))) {
        task->status = JS_SCRIPT_TASK_LOAD_FAILED;
        task->completion_order = ++state->completion_order;
        dynamic_script_schedule(state);
    }
}

struct DocumentWriteScripts {
    Runtime* runtime;
    JsPreambleState* preamble;
    JsScriptTaskCollection* collection;
    JsScriptSchedulerQueues* queues;
};

static void execute_document_written_scripts(void* context, DomElement* element) {
    DocumentWriteScripts* writer = (DocumentWriteScripts*)context;
    DomDocument* doc = element ? element->doc.get() : nullptr;
    if (!writer || !doc || element->tag() == MARKUP_NAME_TEMPLATE) return;
    JsScriptTaskCollection written;
    if (!script_task_collection_init(&written)) return;
    written.resource_policy = doc->resource_policy;
    Url* resource_base = script_document_base_url(doc, doc->url);
    collect_scripts_recursive(dom_element_to_element(element), &written, doc->root, resource_base, 0);
    if (resource_base) url_destroy(resource_base);
    load_external_script_sources(&written, doc->resource_manager, nullptr);
    JsScriptSchedulerQueues queues;
    if (script_scheduler_queues_init(&queues)) {
        if (script_scheduler_enqueue(doc, &written, &queues)) {
            execute_script_task_queue(writer->runtime, queues.post_dom, writer->preamble,
                "document-write", &queues);
            // scheduled written scripts share the document's lifecycle queues and source owner.
            for (int i = 0; i < written.scripts->length; i++) {
                JsScriptTask* task = (JsScriptTask*)written.scripts->data[i];
                if (!task || task->executed || task->scheduling == JS_SCRIPT_SCHED_POST_DOM ||
                        !(script_task_is_executable(task) || script_task_has_load_failure(task))) continue;
                ArrayList* target = task->scheduling == JS_SCRIPT_SCHED_ASYNC
                    ? writer->queues->async_ready : writer->queues->defer;
                if (arraylist_append(writer->collection->scripts, task)) {
                    written.scripts->data[i] = nullptr;
                    arraylist_append(target, task);
                }
            }
        }
        script_scheduler_queues_free(&queues);
    }
    script_task_collection_free(&written);
}

static bool execute_body_onload_tasks(Runtime* runtime, JsScriptTaskCollection* collection,
                                      JsPreambleState* preamble) {
    StrBuf* onload_buf = strbuf_new_cap(512);
    emit_body_onload_source(onload_buf, collection->onload_handlers);
    if (onload_buf->length == 0) {
        strbuf_free(onload_buf);
        return true;
    }

    uint64_t result_home = 0;
    Item result = execute_js_source_with_preamble(runtime, preamble, onload_buf->str,
                                                 onload_buf->length, "<body-onload>", true, &result_home);
    strbuf_free(onload_buf);
    Item microtask_result = js_microtask_flush_result();
    if (item_is_error(result)) {
        script_runner_report_result(result, "body-onload", "<body-onload>");
        log_error("execute_document_scripts: body onload task failed");
        return true;
    }
    script_runner_report_result(microtask_result, "body-onload", "<body-onload>");
    return true;
}

static int script_runner_load_block_timeout_ms(NetworkResourceManager* mgr) {
    const char* env = getenv("RADIANT_JS_LOAD_BLOCK_TIMEOUT_MS");
    if (env && env[0]) {
        char* end = nullptr;
        long parsed = strtol(env, &end, 10);
        if (end != env && parsed >= 0) {
            if (parsed > 30000) return 30000;
            return (int)parsed; // INT_CAST_OK: timeout is bounded to a small millisecond count
        }
    }
    // required resources use the existing navigation budget, not an optional snapshot grace.
    return mgr ? mgr->page_load_timeout_ms : 250;
}

static bool script_runner_find_embedded_navigation(DomNode* node, void* context) {
    if (!node->is_element()) return true;
    DomElement* element = node->as_element();
    if (view_is_document_frame(element) ||
        (element->tag() == MARKUP_NAME_OBJECT && element->get_attribute("data")))
        *(bool*)context = true;
    return true;
}

static bool script_runner_prepare_image_request(DomNode* node, void*) {
    DomElement* element = node->as_element();
    // Startup discovery must leave lazy requests to the layout path.
    if (element && element->tag() == MARKUP_NAME_IMG && radiant_image_is_eager(element))
        dom_engine_image_request_info(element);
    return true;
}

static bool script_runner_wait_for_load_blockers(Runtime* runtime, DomDocument* doc,
                                                  JsScriptTaskCollection* collection) {
    if (!doc) return true;

    EvalContext* owner = runtime ? runtime_get_eval_context(runtime) : nullptr;
    if (runtime) {
        bool has_embedded_navigation = false;
        view_geometry_walk_dom_tree(doc->root, script_runner_find_embedded_navigation,
            &has_embedded_navigation);
        if (has_embedded_navigation && runtime->dom_ui_context) {
            // D6.4.1: child evaluators may switch only after the parent's script frames returned.
            if (!owner || owner->execution_depth) return false;
            UiContext* ui = (UiContext*)runtime->dom_ui_context;
            DomDocument* previous_document = ui->document;
            ui->document = lam::up(doc);
            script_runner_suspend_js_watchdog();
            layout_update_document(ui, doc);
            script_runner_resume_js_watchdog();
            ui->document = lam::up(previous_document);
            if (!radiant_eval_context_switch(owner) || !js_runtime_state_init(owner)) return false;
            dom_set_document(doc);
            RuntimeExecutionScope execution_scope(owner);
            dom_dispatch_pending_resource_loads();
            js_microtask_flush();
        }

        RuntimeExecutionScope execution_scope(owner);
        // parsed images share the scripted completion path before window.load.
        view_geometry_walk_dom_tree(doc->root, script_runner_prepare_image_request, nullptr);
        dom_dispatch_pending_resource_loads();
        if (item_is_error(js_microtask_flush_result())) return false;
    } else if (!doc->resource_manager) {
        // only discover bytes here. Layout owns decoding and animation registration without JS.
        radiant_prefetch_document_eager_images(doc);
    }

    auto scripts_pending = [&]() -> bool {
        if (!runtime) return false;
        auto* state = dynamic_script_tasks(doc, false);
        if (!state || !state->pending) return false;
        for (int i = 0; i < state->tasks->length; i++) {
            auto* task = (JsScriptTask*)arraylist_get(state->tasks, i);
            if (task && task->load_blocking) return true;
        }
        return false;
    };
    // CSS can establish the first manager even when the document has no executable script.
    radiant_prefetch_document_stylesheet_resources(doc);
    radiant_discover_document_resources(doc);
    if (!doc->resource_manager && !scripts_pending()) {
        doc->fully_loaded = true;
        if (collection && collection->load_blocking_scripts > 0) {
            log_debug("script_runner_lifecycle: %d script load blockers completed synchronously",
                      collection->load_blocking_scripts);
        }
        return true;
    }

    NetworkResourceManager* mgr = doc->resource_manager;
    // source mutations admitted during scripts participate in the ordinary load boundary.
    uint64_t source_sequence = doc->js.mutation_sequence;
    auto flush_resource_completions = [&]() -> bool {
        // load callbacks share bootstrap's mutation batch until the loader commits its cascade.
        RuntimeExecutionScope execution_scope(owner);
        if (mgr) resource_manager_flush_layout_updates(mgr);
        dom_document_has_pending_work(doc);
        if (runtime) {
            if (!js_event_loop_pump_loading() && scripts_pending()) js_event_loop_pump_nowait();
            if (item_is_error(js_execution_interrupt_status())) return false;
            // element completion precedes window.load; its promise jobs may add another stylesheet.
            dom_dispatch_pending_resource_loads();
            if (item_is_error(js_microtask_flush_result())) return false;
        }
        if (source_sequence != doc->js.mutation_sequence) {
            source_sequence = doc->js.mutation_sequence;
            radiant_discover_document_resources(doc);
            if (runtime) view_geometry_walk_dom_tree(doc->root, script_runner_prepare_image_request, nullptr);
        }
        mgr = doc->resource_manager;
        return true;
    };
    if (!flush_resource_completions()) return false;
    auto resources_loaded = [&]() -> bool {
        // completion polling also visits optional work; only modeled load blockers delay window.load.
        return !radiant_document_has_pending_load_resources(doc) && !scripts_pending();
    };
    if (resources_loaded()) {
        doc->fully_loaded = true;
        return true;
    }

    int timeout_ms = script_runner_load_block_timeout_ms(mgr);
    int waited_ms = 0;
    const int poll_ms = 10;
    while (timeout_ms > 0 && waited_ms < timeout_ms) {
        if (!flush_resource_completions()) return false;
        if (resources_loaded()) {
            doc->fully_loaded = true;
            return true;
        }
        if (mgr && resource_manager_check_page_timeout(mgr)) break;
#ifndef _WIN32
        usleep((useconds_t)poll_ms * 1000);
#endif
        waited_ms += poll_ms;
    }

    int pending = mgr ? resource_manager_get_pending_count(mgr) : 0;
    if (pending > 0) {
        log_warn("script_runner_lifecycle: proceeding to load with %d pending modeled resources after %dms",
                 pending, waited_ms);
    }
    doc->fully_loaded = true;
    return true;
}

static Item execute_document_script_tasks_postdom(Runtime* runtime, JsScriptTaskCollection* collection,
                                                  JsPreambleState* preamble,
                                                  DocumentScriptPhaseTiming* timing) {
    if (!runtime || !collection || !preamble) return ItemError;

    uint64_t phase_start_us = timing ? time_now_us() : 0;
    StrBuf* preamble_buf = nullptr;
#ifndef NDEBUG
    size_t preamble_source_len = 0;
    bool timing_enabled = script_task_timing_enabled();
    long preamble_start_us = timing_enabled ? script_runner_wall_now_us() : 0;
#endif
    Item result;
    // Parser-blocking classic scripts execute while the document is loading;
    // the previous post-DOM scheduler entered interactive before user code.
    script_runner_set_ready_state(runtime, "loading");
    preamble_buf = strbuf_new_cap(4096);
    append_browser_document_preamble(preamble_buf, (DomDocument*)runtime->dom_doc);
#ifndef NDEBUG
    preamble_source_len = preamble_buf->length;
#endif
    const char* preamble_filename = "<document-preamble>";
    uint64_t result_home = 0;
    result = transpile_js_to_mir_preamble_len(runtime, preamble_buf->str, preamble_buf->length,
                                              preamble_filename, preamble, &result_home);
    js_mir_accumulate_last_phase_timing(true);
#ifndef NDEBUG
    if (timing_enabled) {
        long preamble_wall_us = script_runner_wall_now_us() - preamble_start_us;
        JsMirPhaseTiming phase_timing = {};
        js_mir_get_last_phase_timing(&phase_timing);
        log_notice("script_runner_timing: phase=preamble order=-1 kind=preamble status=%s wall_us=%ld mir_total_us=%ld mir_recorded_total_us=%ld parse_us=%ld ast_us=%ld early_us=%ld imports_us=%ld mir_us=%ld link_us=%ld execute_us=%ld cleanup_us=%ld bytes=%zu src=<document-preamble>",
                   get_type_id(result) == LMD_TYPE_ERROR ? "error" : "ok",
                   preamble_wall_us,
                   script_runner_timing_total_us(&phase_timing),
                   phase_timing.total_us,
                   phase_timing.parse_us,
                   phase_timing.ast_us,
                   phase_timing.early_us,
                   phase_timing.imports_us,
                   phase_timing.mir_us,
                   phase_timing.link_us,
                   phase_timing.execute_us,
                   phase_timing.cleanup_us,
                   preamble_source_len);
    }
#endif
    if (preamble_buf) strbuf_free(preamble_buf);
    if (timing) timing->preamble_us += time_now_us() - phase_start_us;
    if (get_type_id(result) == LMD_TYPE_ERROR) {
        log_error("execute_document_scripts: document preamble execution failed");
        return result;
    }
    if (!prepare_browser_preamble_consumer(preamble)) {
        log_error("execute_document_scripts: failed to initialize preamble consumer");
        return ItemError;
    }
    // D6.4.1: load-time layout and native input resolve this same live realm, including child loads.
    DomDocument* executing_document = (DomDocument*)runtime->dom_doc;
    executing_document->js.runtime = runtime;
    executing_document->js_has_dom_realm = true;

#ifndef _WIN32
    // The preamble and its Lambda-owned module graph are trusted realm setup.
    // Arm only before page-controlled source can parse or execute: SIGPROF is
    // process-scoped while preamble preparation can use helper threads.
    js_exec_watchdog_begin_user_code();
#endif

    bool any_error = false;
    phase_start_us = timing ? time_now_us() : 0;
    JsScriptSchedulerQueues queues;
    if (!script_scheduler_queues_init(&queues)) {
        log_error("execute_document_scripts: failed to initialize scheduler queues");
        return ItemError;
    }
    if (!script_scheduler_enqueue(executing_document, collection, &queues)) {
        script_scheduler_queues_free(&queues);
        log_error("execute_document_scripts: failed to build scheduler queues");
        return ItemError;
    }
    if (timing) timing->scheduler_us += time_now_us() - phase_start_us;

    DocumentWriteScripts writer = {runtime, preamble, collection, &queues};
    executing_document->js.write_script_subtree = execute_document_written_scripts;
    executing_document->js.write_script_context = &writer;
    executing_document->js.preparing_script_preamble = preamble;
    executing_document->js.prepare_inline_script = prepare_connected_inline_script;

    phase_start_us = timing ? time_now_us() : 0;
    if (!execute_script_task_queue(
            runtime, queues.post_dom, preamble, "post-dom", &queues)) {
        any_error = true;
    }
    if (timing) timing->user_scripts_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    script_runner_set_ready_state(runtime, "interactive");
    if (!execute_lifecycle_snippet(
        runtime, preamble, LIFECYCLE_INTERACTIVE_SOURCE,
        LIFECYCLE_INTERACTIVE_FILENAME)) {
        any_error = true;
    }
    if (timing) timing->interactive_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    if (!execute_script_task_queue(
            runtime, queues.defer, preamble, "defer")) {
        any_error = true;
    }
    if (timing) timing->user_scripts_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    if (!execute_lifecycle_snippet(
        runtime, preamble, LIFECYCLE_DOM_CONTENT_LOADED_SOURCE,
        LIFECYCLE_DOM_CONTENT_LOADED_FILENAME)) {
        any_error = true;
    }
    if (timing) timing->dom_content_loaded_us += time_now_us() - phase_start_us;

    // Async classics do not block DOMContentLoaded in Radiant's post-DOM
    // model, but ready async tasks still run before the window load boundary.
    phase_start_us = timing ? time_now_us() : 0;
    if (!execute_script_task_queue(
            runtime, queues.async_ready, preamble, "async-ready")) {
        any_error = true;
    }
    if (timing) timing->async_scripts_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    if (!script_runner_wait_for_load_blockers(runtime, executing_document, collection)) {
        any_error = true;
    }
    if (timing) timing->load_blockers_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    script_runner_set_ready_state(runtime, "complete");
    if (!execute_lifecycle_snippet(
        runtime, preamble, LIFECYCLE_INTERACTIVE_SOURCE,
        LIFECYCLE_COMPLETE_FILENAME)) {
        any_error = true;
    }
    if (timing) timing->complete_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    if (!execute_body_onload_tasks(runtime, collection, preamble)) {
        any_error = true;
    }
    if (timing) timing->body_onload_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    if (!execute_lifecycle_snippet(
        runtime, preamble, LIFECYCLE_WINDOW_LOAD_SOURCE,
        LIFECYCLE_WINDOW_LOAD_FILENAME)) {
        any_error = true;
    }
    if (timing) timing->window_load_us += time_now_us() - phase_start_us;

    // HTML lifecycle: pageshow follows load for an initially displayed document.
    if (!execute_lifecycle_snippet(
        runtime, preamble, LIFECYCLE_WINDOW_PAGE_SHOW_SOURCE,
        LIFECYCLE_WINDOW_PAGE_SHOW_FILENAME)) {
        any_error = true;
    }

    executing_document->js.write_script_subtree = nullptr;
    executing_document->js.write_script_context = nullptr;
    script_scheduler_queues_free(&queues);
    return any_error ? ItemError : result;
}

// ============================================================================
// Main entry point
// ============================================================================

// import maps are document data, not executable scripts; collect before module instantiation.
static void collect_document_import_maps(Element* element,Input* input,ArrayBuilder& maps,unsigned depth=0) {
    if (!element || depth>MAX_LAYOUT_DEPTH) return;
    if (is_script_element(element)) {
        const char* type=extract_element_attribute(element,"type",nullptr);
        if (type && str_icmp_cstr(type,"importmap")==0) {
            StrBuf* source=strbuf_new();if(!source) return;extract_script_text(element,source);
            bool valid=false;Item map=parse_json_to_item_strict(input,source->str,&valid);
            if (valid && get_type_id(map)==LMD_TYPE_MAP) maps.append(map);
            else log_error("script import map: expected a JSON object");
            strbuf_free(source);
        }
        return;
    }
    for (int64_t i=0;i<element->length;i++) {
        Item child=element->items[i];if (get_type_id(child)==LMD_TYPE_ELEMENT) collect_document_import_maps(child.element,input,maps,depth+1);
    }
}

struct DocumentSnapshotWait {
    DomDocument* document;
    bool testharness;
};

static int document_snapshot_ready_predicate(void* user) {
    auto* wait = static_cast<DocumentSnapshotWait*>(user);
    if (!document_snapshot_is_ready(wait->document)) return 0;
    if (!wait->testharness) return 1;
    // explicit_done is a script readiness signal. Keep it out of the rendered DOM.
    RootFrame roots(1);
    Rooted<Item> setup(roots, js_get_key_default(js_get_global_this(), js_name_item("setup")));
    if (get_type_id(setup.get()) != LMD_TYPE_FUNC) return 1;
    Item pending = js_get_key_default(setup.get(), js_name_item("waitingForDone"));
    return get_type_id(pending) != LMD_TYPE_BOOL || !it2b(pending);
}

static bool document_pending_navigation_leaves_current_document(DomDocument* document) {
    if (!document->pending_navigation_url || !document->pending_navigation_url[0] || !document->url)
        return false;
    Url* target = url_parse_with_base(document->pending_navigation_url, document->url);
    bool leaves = target && url_is_valid(target) && !url_equals_without_fragment(target, document->url);
    if (target) url_destroy(target);
    return leaves;
}

extern "C" void execute_document_scripts_profiled(Element* html_root, DomDocument* dom_doc,
                                                  Pool* pool, Url* base_url,
                                                  DocumentScriptPhaseTiming* timing) {
    if (timing) memset(timing, 0, sizeof(*timing));
    uint64_t phase_start_us = timing ? time_now_us() : 0;
    if (!html_root || !dom_doc) {
        log_debug("execute_document_scripts: null parameters, skipping");
        return;
    }
    js_batch_cleanup_unsafe = 0;
    js_event_loop_cleanup_unsafe = 0;

    // reset counters
    loaded_external_scripts = 0;
    failed_external_scripts = 0;

    // collect script task metadata first. The Phase 4 pipeline runs these
    // tasks as separate post-DOM units in one persistent document realm.
    JsScriptTaskCollection script_tasks;
    if (!script_task_collection_init(&script_tasks)) {
        log_error("execute_document_scripts: failed to initialize script task collection");
        return;
    }
    script_tasks.resource_policy = dom_doc->resource_policy;
    Url* resource_base = script_document_base_url(dom_doc, base_url);
    collect_scripts_recursive(html_root, &script_tasks, dom_doc->root, resource_base, 0);
    if (resource_base) url_destroy(resource_base);
    prefetch_external_script_sources(&script_tasks, dom_doc->resource_manager, timing);
    load_external_script_sources(&script_tasks, dom_doc->resource_manager, timing);
    log_script_task_diagnostics(&script_tasks, "collected");
    if (timing) timing->collect_us += time_now_us() - phase_start_us;

    size_t watchdog_source_len = script_task_collection_source_bytes(&script_tasks);

    // log external script loading stats
    if (loaded_external_scripts > 0 || failed_external_scripts > 0) {
        log_info("script_runner: external scripts: %d loaded, %d failed",
            loaded_external_scripts, failed_external_scripts);
    }

    size_t browser_js_limit = script_total_compile_limit_bytes();
    bool over_source_budget = browser_js_limit != (size_t)-1 && watchdog_source_len > browser_js_limit;
    if (!script_task_collection_has_executable_tasks(&script_tasks) || over_source_budget) {
        // Large browser-app bundles still exercise unsupported LambdaJS/runtime
        // paths; skip document JS before JIT setup and render the parsed DOM/CSS.
        if (over_source_budget) log_info("execute_document_scripts: skipping document JS after browser source budget: %zu > %zu",
                 watchdog_source_len,
                 browser_js_limit);
        // a live document can publish before image bytes arrive when there is no window.load to dispatch.
        // static captures still need the required bytes before their snapshot grace period.
        if (!dom_doc->js.host_driven_loop) {
            phase_start_us = timing ? time_now_us() : 0;
            script_runner_wait_for_load_blockers(nullptr, dom_doc, &script_tasks);
            if (timing) timing->load_blockers_us += time_now_us() - phase_start_us;
        }
        script_task_collection_free(&script_tasks);
        return;
    }

#ifndef _WIN32
    JsExecGuardScope exec_guard_scope;
    if (!exec_guard_scope.valid()) {
        log_error("script_runner_timeout: failed to allocate execution guard");
        script_task_collection_free(&script_tasks);
        return;
    }
#endif

#ifndef NDEBUG
    log_info("execute_document_scripts: executing JS with tasks-postdom pipeline (%zu source bytes)",
        watchdog_source_len);
#endif

    phase_start_us = timing ? time_now_us() : 0;
    // The document retains this owner when handlers are enabled.  Do not put
    // a semantic runtime on this stack: later timer/event turns must enter the
    // same canonical EvalContext that compiled the document.
    // generated HTML already owns an evaluator; callbacks and Lambda templates
    // must share it rather than switching owners inside a nested DOM event.
    Runtime* runtime = dom_document_script_runtime(dom_doc);
    bool new_runtime = runtime == nullptr;
    if (new_runtime) runtime = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
    if (!runtime) {
        log_error("execute_document_scripts: failed to allocate document runtime");
        script_task_collection_free(&script_tasks);
        return;
    }
    // Initialize it as a real Runtime. It was previously left as bare zeroed
    // memory, which silently disabled everything keyed off the script list:
    // registration no-opped (so every Lambda module loaded into this document
    // kept module_state_id 0 and collided on one module-state slab, ESO34),
    // path dedup never hit, and nothing owned the Scripts to free them.
    // runtime_init memsets, so it must run before the fields set below.
    if (new_runtime) runtime_init(runtime);
    // D8.3.5: the shared DOM package uses this document's result arena.
    runtime_set_ui_result_input(runtime, dom_doc->input);
    runtime->dom_doc = (void*)dom_doc;
    runtime->resource_policy = dom_doc->resource_policy;
    runtime->dom_ui_context = dom_doc->js.host_ui_context;
    resource_base = script_document_base_url(dom_doc, base_url);
    const char* document_base_url = resource_base ? url_get_href(resource_base) : nullptr;
    // history updates replace Url storage; module resolution retains the
    // document's original base in its document-lifetime pool (D5.5.1).
    runtime->js_document_base_url = document_base_url
        ? pool_strdup(dom_doc->document_pool, document_base_url) : nullptr;
    if (resource_base) url_destroy(resource_base);
    // Browser documents use the AST executor throughout one DOM realm. This
    // avoids a throwaway parse merely to select a backend and keeps callbacks
    // on one closure ABI.
    runtime->js_ast_backend = true;
    MarkBuilder import_builder(dom_doc->input);
    ArrayBuilder import_maps=import_builder.array();
    collect_document_import_maps(html_root,dom_doc->input,import_maps);
    runtime->js_import_maps=import_maps.final();
    Context* saved_input_context = input_context;
    EvalContext* document_context = runtime_get_eval_context(runtime);
    if (!document_context) {
        if (new_runtime) mem_free(runtime);
        script_task_collection_free(&script_tasks);
        return;
    }
    // EO5v2: this document — a top-level page or an iframe's — manages its own
    // Runtime and EvalContext, and takes the thread for its script execution.
    // Script setup is a quiescent point, so the binding switches here rather
    // than being refused; nothing is saved for later restore.
    if (!radiant_eval_context_switch(document_context) ||
            !js_runtime_state_init(document_context)) {
        if (new_runtime && runtime->eval_context) {
            js_runtime_state_destroy_context();
            if (eval_context_matches(runtime->eval_context)) {
                eval_context_shutdown(runtime->eval_context);
            }
            mem_free(runtime->eval_context);
            runtime->eval_context = nullptr;
        }
        if (new_runtime) mem_free(runtime);
        script_task_collection_free(&script_tasks);
        return;
    }
    js_host_hooks_set_redirect_stdout_to_stderr(dom_doc->js.redirect_stdout_to_stderr);
    dom_set_ui_context(runtime->dom_ui_context);
    dom_set_host_driven_loop(dom_doc->js.host_driven_loop);

    // Initialize the JS event loop so setTimeout/setInterval timers are queued
    // rather than silently dropped. The loop is drained after script execution.
    js_xhr_set_base_url(runtime->js_document_base_url);
    js_event_loop_init();
    // auto-close belongs to the bound document Runtime; applying it before
    // creation loses the setting and lets recursive page timers block layout.
    js_event_loop_set_auto_close_mode(dom_doc->js.auto_close_event_loop);
    js_event_loop_set_auto_close_after_load(false);
    js_event_loop_set_auto_close_settle_ms(dom_doc->js.post_load_settle_ms);
    // A virtual clock is semantic state of this document's event-loop capsule.
    // Configure it only after that capsule is bound, before the first script
    // can create a timer.
    const char* load_clock = getenv("LAMBDA_CAPTURE_LOAD_CLOCK");
    bool elapsed_load_clock = dom_doc->js.auto_close_event_loop && dom_doc->js.virtual_clock_enabled &&
        load_clock && strcmp(load_clock, "elapsed") == 0;
    // browser capture pauses CSS timelines while JavaScript timers continue during load.
    js_event_loop_set_virtual_clock(dom_doc->js.virtual_clock_enabled && !elapsed_load_clock,
                                    dom_doc->js.virtual_clock_ms);
    if (elapsed_load_clock) (void)js_performance_time_origin_ms();

    DocState* script_state = (DocState*)dom_doc->state;
    bool script_state_batch = script_state != nullptr;
    if (script_state_batch) {
        // A document lifecycle handler is one browser task. Deferring debug
        // invariant validation avoids rescanning the interaction tree after
        // every style write made by a large page's DOMContentLoaded handler.
        state_begin_batch(script_state);
    }

    // execute document scripts via JIT transpiler
    // Install crash guard around JIT execution (catches SIGSEGV/SIGBUS in compiled code)
    // and per-script CPU-time watchdog
#ifndef _WIN32
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = js_exec_crash_handler;
    sa.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &sa, &js_exec_current->old_segv);
    sigaction(SIGBUS, &sa, &js_exec_current->old_bus);

    js_exec_current->timed_out = 0;
    js_exec_current->started = 0;
    js_exec_current->guarded = 1;
    int timeout_ms = radiant_script_exec_timeout_ms(watchdog_source_len);
    js_exec_current->source_len = watchdog_source_len;
    js_exec_current->budget_ms = timeout_ms;
    js_set_document_source_load_observer(js_exec_watchdog_add_module_source);
    if (timeout_ms > RADIANT_SCRIPT_EXEC_TIMEOUT_BASE_SECONDS * 1000) {
        log_info("script_runner_timeout: source %zu bytes gets %dms watchdog",
                 watchdog_source_len, timeout_ms);
    }
    // Parse/transpile/JIT are synchronous CPU work. A wall-clock alarm made
    // valid parallel fixtures time out while descheduled under CPU contention.
#endif

    Item result = ItemNull;
    // siglongjmp may land after this owner is assigned. Keep the pointer
    // volatile so recovery can release the preamble state it bypassed.
    JsPreambleState* volatile preamble = nullptr;
#ifndef _WIN32
    LambdaRecoveryCheckpoint recovery_checkpoint = lambda_recovery_checkpoint_capture();
    int jmp_val = sigsetjmp(js_exec_current->jmpbuf, 1);
    if (jmp_val == 0) {
#else
    {
        int jmp_val = 0; (void)jmp_val;
#endif
        // interactive documents need preamble mode so event handlers can call
        // compiled functions later. Static headless smoke loads only need
        // load-time DOM mutations, so use transient mode and avoid retaining
        // large MIR/transpiler pools for pages with big inline scripts.
        preamble = (JsPreambleState*)mem_calloc(1, sizeof(JsPreambleState), MEM_CAT_EVAL);
        log_mem_stage("js: before transpile/exec");
        if (timing) timing->runtime_setup_us += time_now_us() - phase_start_us;
        phase_start_us = timing ? time_now_us() : 0;
        result = execute_document_script_tasks_postdom(runtime, &script_tasks, preamble, timing);
#ifndef _WIN32
        if (js_exec_current->timed_out) {
            log_error("execute_document_scripts: JS execution timed out after %dms",
                js_exec_current->budget_ms);
            result = ItemError;
        }
#endif
        if (timing) timing->postdom_total_us += time_now_us() - phase_start_us;
        log_mem_stage("js: after transpile/exec");
#ifndef _WIN32
	    } else {
	        lambda_recovery_checkpoint_restore(&recovery_checkpoint);
	        dom_doc->js.prepare_inline_script = nullptr;
	        dom_doc->js.preparing_script_preamble = nullptr;
	        dom_clear_script_reactions(dom_doc);
	        log_error("execute_document_scripts: recovered from crash in JS JIT code");
	        result = ItemError;
	        // recovered JS crashes can leave timer/runtime state inconsistent; let
	        // document teardown abandon handles instead of re-entering them later.
	        js_batch_cleanup_unsafe = 1;
	        js_event_loop_cleanup_unsafe = 1;
	        // siglongjmp skips the normal guarded-execution epilogue; restore
	        // handlers here so teardown does not run under the JS crash guard.
	        js_exec_current->guarded = 0;
	        js_exec_current->started = 0;
	        js_exec_watchdog_disarm();
        sigaction(SIGSEGV, &js_exec_current->old_segv, NULL);
        sigaction(SIGBUS, &js_exec_current->old_bus, NULL);
		        // the native signal may have interrupted MIR/JIT state in-place;
		        // abandon active MIR contexts instead of finalizing corrupted lists.
		        js_abandon_active_compile_after_signal();
	        if (preamble) {
	            // siglongjmp can land after MIR preamble ownership was transferred;
	            // use the normal destroyer so source_buffer/MIR/pools are released.
	            preamble_state_destroy(preamble);
	            mem_free(preamble);
	            preamble = nullptr;
	        }
	    }
#else
    }
#endif
    // A signal watchdog bypasses C++ scope destructors. Never let an aborted
    // task expose a stale currentScript during later lifecycle callbacks.
    dom_document_swap_current_script(dom_doc, nullptr);
    dom_doc->js.write_cursor = nullptr;
    dom_doc->js.write_script_subtree = nullptr;
    dom_doc->js.write_script_context = nullptr;

    phase_start_us = timing ? time_now_us() : 0;
    // Keep the document's canonical context current through its initial task
    // drain.  Promise and timer callbacks allocate and must never observe the
    // caller's restored (or null) context.
    if (!eval_context_matches(document_context) ||
            !js_runtime_state_thread_matches(document_context)) {
        log_error("execute_document_scripts: eval-thread owner changed during execution");
        result = ItemError;
    }
    dom_set_document(dom_doc);

    TypeId result_type = get_type_id(result);
    if (result_type == LMD_TYPE_ERROR) {
        log_error("execute_document_scripts: JS execution failed");
    } else {
        log_info("execute_document_scripts: JS execution completed successfully");
        // Capture settlement starts only after window.load has queued its tasks.
        if (elapsed_load_clock) js_event_loop_freeze_load_clock();
        js_event_loop_set_auto_close_after_load(true);
        // finish the current task before deciding which document owns the next turn.
        js_microtask_flush();
        if (dom_is_host_driven_loop() || document_pending_navigation_leaves_current_document(dom_doc)) {
            // A long-lived host (Radiant `view`) pumps the event loop AFTER it
            // commits the first layout. Draining timers here — still inside the
            // loader, before @font-face processing and the first layout pass —
            // fires load-time setTimeout(0) callbacks against an uncommitted
            // document, so geometry APIs (getBoundingClientRect) read zero boxes
            // (e.g. an editor's post-mount overlay re-sync mis-anchors its table
            // column resizers). Flush only microtasks and leave timers queued so
            // they run post-commit with real geometry (browser semantics: a
            // setTimeout(0) queued during load fires after layout).
            // the loader retires a redirecting document before settling its old background jobs.
            log_info("execute_document_scripts: microtasks flushed; timers deferred to host/navigation");
        } else {
            // readiness must finish before the ordinary snapshot drain closes pending timers.
            DocumentSnapshotWait wait = {dom_doc, script_tasks.testharness_seen};
            if (dom_doc->js.auto_close_event_loop && !document_snapshot_ready_predicate(&wait)) {
                // explicit readiness can require more frames than the ordinary snapshot sample.
                RuntimeExecutionScope execution_scope(document_context);
                // only reftests request the TestRendered event before releasing their barrier.
                bool reftest_wait = !document_snapshot_is_ready(dom_doc);
                if (dom_ensure_geometry_snapshot(dom_doc) && reftest_wait) {
                    RootFrame roots(2);
                    Rooted<Item> target(roots, dom_wrap_element(dom_doc->root));
                    Rooted<Item> event(roots, js_create_event("TestRendered", true, false));
                    dom_dispatch_event(target.get(), event.get());
                }
                int settled = js_event_loop_wait_until(document_snapshot_ready_predicate, &wait,
                    radiant_script_exec_timeout_ms(watchdog_source_len));
                if (settled < 0) {
                    log_error("script snapshot readiness: explicit wait remains pending after bounded drain");
                    result = ItemError;
                }
            }
            if (dom_doc->js.auto_close_event_loop && dom_doc->js.virtual_clock_enabled &&
                    dom_doc->js.post_load_settle_ms > 0.0) {
                // establish CSS timelines before the selected interval, even when scripts never read geometry.
                dom_ensure_geometry_snapshot(dom_doc);
            }
            js_event_loop_drain();
            log_mem_stage("js: after event loop drain");
            log_info("execute_document_scripts: timer queue drained");
        }
    }
#ifndef _WIN32
    if (jmp_val == 0) {
        // queued load-time callbacks share the document's CPU budget and the
        // D7.4.3 cooperative error path used by its synchronous scripts.
        if (js_exec_current->timed_out && get_type_id(result) != LMD_TYPE_ERROR) {
            log_error("execute_document_scripts: JS execution timed out after %dms",
                js_exec_current->budget_ms);
            result = ItemError;
        }
        js_exec_current->guarded = 0;
        js_exec_current->started = 0;
        js_exec_watchdog_disarm();
        sigaction(SIGSEGV, &js_exec_current->old_segv, NULL);
        sigaction(SIGBUS, &js_exec_current->old_bus, NULL);
        lambda_recovery_checkpoint_disarm(&recovery_checkpoint);
    }
#endif
    js_set_document_source_load_observer(NULL);
    dom_doc->js.preparing_script_preamble = nullptr;
    if (timing) timing->event_loop_us += time_now_us() - phase_start_us;

    if (script_state_batch) {
        state_end_batch(script_state);
        script_state_batch = false;
    }

    phase_start_us = timing ? time_now_us() : 0;
    // Retain JS state on DomDocument for interactive event handler dispatch.
    // The MIR context, heap, and name_pool stay alive so compiled
    // functions (clicked(), toggle(), setFontFamily(), etc.) can be invoked
    // at event time without re-compilation.
    bool retain_for_autofocus = dom_doc->root &&
        radiant_document_has_autofocus(dom_doc->root);
    if (preamble && preamble->mir_ctx) {
        dom_doc->js.preamble_state = preamble;
        dom_doc->js.mir_ctx = preamble->mir_ctx;
        dom_doc->js.runtime = runtime;
        // the preamble installed document/window bindings: this document now
        // owns a real DOM script realm, which routing gates test explicitly.
        dom_doc->js_has_dom_realm = true;
        if (s_retain_js_state || retain_for_autofocus) {
            log_info("execute_document_scripts: retained MIR context for event handlers");
            // Do NOT destroy heap/pool — they're retained on the document
        } else {
            log_info("execute_document_scripts: releasing transient JS context");
            // Preserve this ownership fact after cleanup. A post-layout UA
            // hook must not bind a second evaluator to a document whose JS
            // realm was intentionally destroyed for a one-shot render.
            dom_doc->js_realm_released_after_load = true;
            // transient scripts can leave timers rooted in this heap, sometimes
            // without a document pointer; shut down the loop before heap free.
            js_event_loop_shutdown();
            js_batch_reset();
            script_runner_cleanup_js_state(dom_doc);
        }
    } else if ((s_retain_js_state || retain_for_autofocus) &&
            js_ast_interpreter_requested() && runtime) {
        // The AST tier has no MIR preamble, but its JsScript functions still
        // belong to the retained document Runtime and can service DOM events.
        if (preamble) {
            preamble_state_destroy(preamble);
            mem_free(preamble);
        }
        dom_doc->js.preamble_state = nullptr;
        dom_doc->js.mir_ctx = nullptr;
        dom_doc->js.runtime = runtime;
        dom_doc->js_has_dom_realm = true;
        log_info("execute_document_scripts: retained AST context for event handlers");
    } else {
        // Fallback: no valid preamble — destroy as before
        if (preamble) {
            preamble_state_destroy(preamble);
            mem_free(preamble);
        }
        // A failed preamble never becomes document state.  Tear down the
        // complete owner so no context fragment survives the failed batch.
        dom_doc->js.runtime = runtime;
        if (js_event_loop_cleanup_unsafe) {
            js_event_loop_abandon_all_timers();
        } else {
            js_event_loop_shutdown();
        }
        js_batch_reset();
        script_runner_cleanup_js_state(dom_doc);
    }
    input_context = saved_input_context;
    if (timing) timing->runtime_cleanup_us += time_now_us() - phase_start_us;

    phase_start_us = timing ? time_now_us() : 0;
    log_script_task_diagnostics(&script_tasks, "settled");
    script_task_collection_free(&script_tasks);
    // A recovery jump may have interrupted allocator or JIT ownership.  Keep
    // this sticky until the outer document teardown has declined batch reset.
    // Clearing it here made view teardown re-enter a contaminated JS batch.
    if (timing) timing->source_cleanup_us += time_now_us() - phase_start_us;
}

extern "C" void execute_document_scripts(Element* html_root, DomDocument* dom_doc, Pool* pool,
                                         Url* base_url) {
    execute_document_scripts_profiled(html_root, dom_doc, pool, base_url, nullptr);
}

extern "C" bool script_runner_js_batch_cleanup_unsafe(void) {
    return js_batch_cleanup_unsafe != 0;
}

// ============================================================================
// Phase 2: Event handler collection and compilation
// ============================================================================

typedef struct InlineHandlerInstallEntry {
    DomElement* element;
    const char* event_type;
    const char* function_name;
    struct InlineHandlerInstallEntry* next;
} InlineHandlerInstallEntry;

typedef struct InlineHandlerInstallCollection {
    struct hashmap* element_map;
    int count;
    Pool* pool;
} InlineHandlerInstallCollection;

typedef TypedHashMap<InlineHandlerInstallEntry,
    HashMapPointerMemberKeyOps<InlineHandlerInstallEntry,
        &InlineHandlerInstallEntry::element>> InlineHandlerInstallMap;

static bool inline_handler_ident_start(char c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
           c == '_' || c == '$';
}

static bool inline_handler_ident_part(char c) {
    return inline_handler_ident_start(c) || (c >= '0' && c <= '9');
}

static bool append_global_call_inline_handler(StrBuf* compile_buf,
                                              const char* attr_val) {
    const char* p = str_skip_chars(attr_val, " \t\n\r");
    if (strncmp(p, "return", 6) == 0 && !inline_handler_ident_part(p[6])) {
        p = str_skip_chars(p + 6, " \t\n\r");
    }
    if (!inline_handler_ident_start(*p)) return false;

    const char* name_start = p;
    p++;
    while (inline_handler_ident_part(*p)) p++;
    size_t name_len = (size_t)(p - name_start);
    if (name_len == 0 || name_len > 128) return false;

    p = str_skip_chars(p, " \t\n\r");
    if (*p != '(') return false;
    p = str_skip_chars(p + 1, " \t\n\r");

    bool pass_event = false;
    if (strncmp(p, "event", 5) == 0 && !inline_handler_ident_part(p[5])) {
        pass_event = true;
        p = str_skip_chars(p + 5, " \t\n\r");
    }
    if (*p != ')') return false;
    p = str_skip_chars(p + 1, " \t\n\r");
    if (*p == ';') p = str_skip_chars(p + 1, " \t\n\r");
    if (*p != '\0') return false;

    strbuf_append_str(compile_buf,
        "var __lambda_inline_fn = (typeof globalThis !== 'undefined') ? globalThis[\"");
    strbuf_append_str_n(compile_buf, name_start, name_len);
    strbuf_append_str(compile_buf,
        "\"] : null; if (typeof __lambda_inline_fn !== 'function' && typeof window !== 'undefined') { __lambda_inline_fn = window[\"");
    strbuf_append_str_n(compile_buf, name_start, name_len);
    strbuf_append_str(compile_buf,
        "\"]; } if (typeof __lambda_inline_fn === 'function') { return __lambda_inline_fn.call(this");
    strbuf_append_all(compile_buf, 2, pass_event ? ", event" : "",
                      "); } return undefined;");
    return true;
}

static void collect_handlers_recursive(DomElement* elem,
                                        InlineHandlerInstallCollection* handlers,
                                        StrBuf* compile_buf, int* handler_id, int depth) {
    if (!elem || depth > 100) return;

    for (int i = 0; EVENT_HANDLER_ATTRS[i].attr_name; i++) {
        const char* attr_val = elem->get_attribute(EVENT_HANDLER_ATTRS[i].attr_name);
        if (attr_val && attr_val[0]) {
            // Allocate handler entry from the transient collection pool.
            InlineHandlerInstallEntry* handler =
                (InlineHandlerInstallEntry*)pool_calloc(handlers->pool, sizeof(InlineHandlerInstallEntry));
            handler->element = elem;
            handler->event_type = EVENT_HANDLER_ATTRS[i].event_type;

            // Generate an IDL-handler-shaped function. The EventTarget
            // dispatcher calls it with `this` set to the target element and
            // the real Event as the first argument.
            int id = (*handler_id)++;
            char func_name[64];
            snprintf(func_name, sizeof(func_name), "__evt_handler_%d", id);

            strbuf_append_all(compile_buf, 2, "function ", func_name);
            strbuf_append_str(compile_buf, "(event) { ");
            if (!append_global_call_inline_handler(compile_buf, attr_val)) {
                strbuf_append_str(compile_buf, attr_val);
            }
            strbuf_append_str(compile_buf, " }\n");

            // store func_name on pool for later lookup
            handler->function_name = pool_strdup(handlers->pool, func_name);

            // Link into collection: find existing chain or create new.
            InlineHandlerInstallEntry key = {};
            key.element = elem;
            InlineHandlerInstallEntry* existing = InlineHandlerInstallMap::get(
                handlers->element_map, key);
            if (existing) {
                // append to linked list
                InlineHandlerInstallEntry* tail = existing;
                while (tail->next) tail = tail->next;
                tail->next = handler;
            } else {
                InlineHandlerInstallMap::set(handlers->element_map, *handler);
            }
            handlers->count++;

            log_debug("collect_handlers: %s on <%s> → %s()",
                      EVENT_HANDLER_ATTRS[i].attr_name,
                      elem->tag_name() ? elem->tag_name() : "?",
                      func_name);
        }
    }

    // recurse into children
    DomNode* child = elem->first_child;
    while (child) {
        if (child->node_type == DOM_NODE_ELEMENT) {
            collect_handlers_recursive(lam::dom_require_element(child), handlers, compile_buf, handler_id, depth + 1);
        }
        child = child->next_sibling;
    }
}

extern "C" void collect_and_compile_event_handlers(DomDocument* dom_doc) {
    if (!dom_doc || !dom_doc->root || !dom_doc->js.mir_ctx || !dom_doc->js.runtime) {
        return;
    }

    // Create a transient collection used only during compile/install.
    Pool* handlers_pool = mem_pool_create((MemContext*)dom_doc->services.mem_ctx,
                                               MEM_ROLE_TEMP,
                                               "script.inline_handlers");
    InlineHandlerInstallCollection* handlers =
        (InlineHandlerInstallCollection*)pool_calloc(handlers_pool, sizeof(InlineHandlerInstallCollection));
    handlers->pool = handlers_pool;
    handlers->element_map = InlineHandlerInstallMap::create(32);
    handlers->count = 0;

    // Collect all inline event handler attributes.
    StrBuf* compile_buf = strbuf_new_cap(4096);
    int handler_id = 0;
    collect_handlers_recursive(dom_doc->root, handlers, compile_buf, &handler_id, 0);

    if (handlers->count == 0) {
        log_debug("collect_and_compile_event_handlers: no event handlers found");
        strbuf_free(compile_buf);
        InlineHandlerInstallMap::destroy(handlers->element_map);
        mem_pool_destroy(handlers_pool);
        return;
    }

    log_info("collect_and_compile_event_handlers: found %d handlers, policy=handler-eager, compiling",
             handlers->count);

    // Compile handler wrapper functions using the retained MIR preamble context.
    // The with_preamble call creates a new MIR context that can see preamble-defined
    // functions (clicked(), toggle(), etc.).  Bind the document's retained
    // canonical EvalContext so reuse is an owner property, never a stack
    // snapshot reconstructed from its heap fields.
    JsPreambleState* preamble = (JsPreambleState*)dom_doc->js.preamble_state;
    Runtime* runtime = dom_doc->js.runtime;
    EvalContext* handler_compile_ctx = runtime_get_eval_context(runtime);
    if (!handler_compile_ctx || !runtime_heap(runtime) || !runtime_name_pool(runtime)) {
        log_error("collect_and_compile_event_handlers: document runtime is incomplete");
        strbuf_free(compile_buf);
        InlineHandlerInstallMap::destroy(handlers->element_map);
        mem_pool_destroy(handlers_pool);
        return;
    }
    if (!runtime_context_bind_retained(runtime, handler_compile_ctx) ||
            (js_runtime_state_for(handler_compile_ctx) &&
             !js_runtime_state_init(handler_compile_ctx))) {
        strbuf_free(compile_buf);
        InlineHandlerInstallMap::destroy(handlers->element_map);
        mem_pool_destroy(handlers_pool);
        return;
    }

    uint64_t compile_result_home = 0;
    Item compile_result = transpile_js_to_mir_with_preamble_len(runtime,
        compile_buf->str, (size_t)compile_buf->length, "<event-handlers>",
        preamble, &compile_result_home);
    strbuf_free(compile_buf);

    TypeId result_type = get_type_id(compile_result);
    if (result_type == LMD_TYPE_ERROR) {
        log_error("collect_and_compile_event_handlers: compilation failed");
        InlineHandlerInstallMap::destroy(handlers->element_map);
        mem_pool_destroy(handlers_pool);
        return;
    }

    // the document Runtime retains MVP units and their escaping handler Functions (D6.3).
    // Install the compiled functions into each element's on<type> IDL slot.
    // From this point on, normal dom_dispatch_event() handles `this`,
    // `event`, return-false default prevention, and propagation ordering.
    Item global = js_get_global_this();
    [[maybe_unused]] int installed = 0;  // only consumed by log_info, which is a no-op in release
    size_t iter = 0;
    InlineHandlerInstallEntry* h = nullptr;
    while (InlineHandlerInstallMap::next(handlers->element_map, &iter, &h)) {
        while (h) {
            Item fn_key = (Item){.item = s2it(heap_create_name(h->function_name))};
            Item fn_item = js_get_key_default(global, fn_key);
            char attr_name[64];
            snprintf(attr_name, sizeof(attr_name), "on%s", h->event_type);
            if (get_type_id(fn_item) == LMD_TYPE_FUNC &&
                dom_set_event_handler_function(h->element, attr_name, fn_item)) {
                installed++;
                log_debug("collect_and_compile_event_handlers: installed %s on <%s>",
                          attr_name,
                          h->element && h->element->tag_name() ? h->element->tag_name() : "?");
            } else {
                log_error("collect_and_compile_event_handlers: failed to install %s on <%s>",
                          attr_name,
                          h->element && h->element->tag_name() ? h->element->tag_name() : "?");
            }
            h = h->next;
        }
    }

    log_info("collect_and_compile_event_handlers: installed %d/%d handlers into EventTarget path",
             installed, handlers->count);

    InlineHandlerInstallMap::destroy(handlers->element_map);
    mem_pool_destroy(handlers_pool);
}

// ============================================================================
// Cleanup
// ============================================================================

static Runtime* script_runner_cleanup_js_state_impl(DomDocument* dom_doc, bool defer_runtime) {
    if (!dom_doc) return nullptr;

    Runtime* runtime = dom_doc->js.runtime;
    // An outer document retirement owns this runtime until its resource walk ends.
    if (!defer_runtime && runtime && runtime->document_retirement_pins) {
        log_error("script-runner: document runtime is pinned for retirement");
        return nullptr;
    }
    JsRuntimeState* state = runtime
        ? js_runtime_state_for(runtime_get_eval_context(runtime)) : nullptr;
    if (state && state == js_active_runtime_state && state->dom.main_document == dom_doc) {
        // foreign documents can own adopted nodes backed by this document's pool;
        // retire them before deferred runtime cleanup outlives that native storage.
        dom_foreign_documents_release_context();
    }
    dom_doc->js.prepare_inline_script = nullptr;
    dom_doc->js.preparing_script_preamble = nullptr;
    dom_clear_script_reactions(dom_doc);
    if (runtime && runtime != dom_doc->lambda_runtime) {
        // native callback roots must unregister before their evaluator and code retire (D6.3.3).
        dom_document_release_runtime_resources(dom_doc,
            (Context*)runtime_get_eval_context(runtime));
        state_store_retire_runtime(dom_doc, runtime_get_eval_context(runtime));
    }

    // the realm dies with the state torn down below; clear before any early
    // return so a partially cleaned document never reports a live realm.
    dom_doc->js_has_dom_realm = false;

    // Destroy retained MIR context via preamble_state_destroy
    if (dom_doc->js.preamble_state) {
        JsPreambleState* preamble = (JsPreambleState*)dom_doc->js.preamble_state;
        preamble_state_destroy(preamble);
        mem_free(preamble);
        dom_doc->js.preamble_state = nullptr;
        dom_doc->js.mir_ctx = nullptr;
    }
    if (!runtime) return nullptr;

    // detach the borrowed document before either owner can tear down the runtime.
    dom_doc->js.runtime = nullptr;
    runtime->dom_doc = nullptr;
    runtime->dom_ui_context = nullptr;
    runtime->js_document_base_url = nullptr;
    runtime->js_import_maps = ItemNull;
    if (runtime == dom_doc->lambda_runtime) {
        // the generated tree and its custom layouts retain this owner until
        // DomDocument::destroy; releasing the JS alias must not free it twice.
        return nullptr;
    }
    dom_lifecycle_release_backing_roots(dom_doc);
    // The outer cleanup owns this runtime until document teardown returns.
    if (runtime->cleanup_in_progress) return nullptr;
    // A retiring window keeps the runtime alive through its document resource walk.
    if (defer_runtime) return runtime;
    runtime_cleanup(runtime);
    mem_free(runtime);

    log_debug("script_runner_cleanup_js_state: cleaned up JS state");
    return nullptr;
}

extern "C" void script_runner_cleanup_js_state(DomDocument* dom_doc) {
    (void)script_runner_cleanup_js_state_impl(dom_doc, false);
}

extern "C" Runtime* script_runner_defer_js_state_cleanup(DomDocument* dom_doc) {
    return script_runner_cleanup_js_state_impl(dom_doc, true);
}
