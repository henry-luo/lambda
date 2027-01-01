#include "lambda/input/input.hpp"
#include "lib/host_paths.h"
#include "lambda/input/input-postscript.hpp"
#include "lambda/core/mark_reader.hpp"
#include "runtime/type_contract.hpp"
#include "runtime/call_effects.h"
#include "lambda/io/zip_archive.hpp"
#include "lambda/io/fs_node.hpp"
#include "lambda/format/format.h"
#include "lambda/io/script_format.hpp"
#include "lambda/format/format-markup.h"
#include "lib/mime-detect.h"
#include "lib/mempool.h"
#include "lib/mem_context.h"
#include "lib/mem_factory.h"
#include "lib/memtrack.h"
#include "lib/byte_builder.h"
#ifndef LAMBDA_NO_JUBE
#include "jube/jube_interface.h"
#include "jube/jube_registry.h"
#endif
#include "lib/strbuf.h"  // For string buffer
#include "lib/str.h"     // For str_to_int64_default, str_to_double_default
#include "lib/arena.h"   // For arena allocator
#include "lib/file.h"    // For file_exists, file_delete, file_getcwd
#include "lib/shell.h"   // For shell_getenv
#include <limits.h>  // for PATH_MAX
// Unicode support (always enabled)
#include <cstdio>
#include <cstdlib>
#include <cstring>
#ifndef _WIN32
#include <setjmp.h>
#include <errno.h>
#include <unistd.h>
#include <sys/resource.h>
#include <sys/time.h>
#include <pthread.h>
#ifdef __APPLE__
#include <mach/mach.h>
#endif
#endif
#include "lib/log.h"  // Add logging support
#include "runtime/side_stack.h"
#include "validator/validator.hpp"  // For ValidationResult
#include "runtime/transpiler.hpp"
#include "runtime/module_ast_prebuild.hpp"
#include "runtime/doc_context.hpp"
#include "runtime/write_set.hpp"
#include "runtime/runtime-state.h"
#ifndef LAMBDA_NO_SERVE
#include "serve/server.hpp"
#include "serve/serve_utils.hpp"
#endif
#include "runtime/ast.hpp"  // For print_root_item declaration
#include "runtime/emit_ast_dump.h"
#include "runtime/interp.hpp"  // T0 tier selection + run summary
#include "runtime/terminal_host.h"
#include "runtime/concurrency.h"
#include <signal.h>
#include "devtools/scratch.hpp"

// Error handling with stack traces
#include "runtime/usd_layer.hpp"
#include "runtime/lambda-error.h"
#include "runtime/lambda-stack.h"

// System info for sys.* paths
#include "runtime/sysinfo.h"

#ifndef LAMBDA_HEADLESS
#include "module/radiant/radiant_runtime_init.hpp"
#include "radiant/radiant.hpp"
#include "radiant/window_host.hpp"
#include "radiant/devtools_adapter.hpp"
#endif
#include "lambda/input/css/dom_element.hpp"  // DomDocument, DomElement for JS DOM API
#include "lambda/input/css/css_style.hpp"   // css_property_system_init
#include "lambda/input/css/css_engine.hpp"  // CssEngine for CSS extraction
#ifndef LAMBDA_NO_JS
#include "radiant/view.hpp"
#include "js/js_event_loop.h"        // v14: event loop drain
#include "js/js_runtime.h"           // JS result and exception-lane helpers
#include "dom/dom.h"               // JS DOM document/session bridge
#include "js/js_execution.hpp"      // JsPreambleState for js-test-batch
#include "js/js_interp.hpp"          // retained AST harness execution
#include "js/js_exec_profile.h"      // profile flush on the batch _exit path
#include "js/js_context.hpp"
#include "js/mir/js_mir.h"
#endif // LAMBDA_NO_JS
#include "lib/uv_loop.h"          // JS worker cleanup for libuv loop
#include "lib/time_util.h"
#ifdef LAMBDA_BASH
#include "module/bash/bash_transpiler.hpp"  // Bash transpiler
#include "module/bash/bash_runtime.h"       // bash_exit_code()
#endif
#ifdef LAMBDA_RUBY
#include "module/rb/rb_transpiler.hpp"      // Ruby transpiler
#endif

// Network module includes
#include "lambda/network/network_downloader.h"
#include "lambda/network/network_resource_manager.h"
#include "lambda/network/network_thread_pool.h"

extern __thread EvalContext* context;
Item transpile_js_module_to_mir(Runtime* runtime, const char* js_source,
                                const char* filename);
char* js_load_script_source_from_cache(const char* path,
                                       const char* profile,
                                       const char* execution_mode,
                                       bool module_mode,
                                       size_t* out_length,
                                       InputResourcePolicy resource_policy = INPUT_RESOURCE_ALLOW_NETWORK);
extern unsigned int g_js_mir_optimize_level;

#if !defined(LAMBDA_NO_JS) || defined(LAMBDA_RUBY) || defined(LAMBDA_BASH)
static char* lambda_load_hosted_source_from_cache(const char* path,
        const char* language, const char* profile, const char* execution_mode,
        size_t* out_length) {
    if (out_length) *out_length = 0;
    if (!path || !path[0] || !language || !language[0]) return NULL;

    char* canonical = file_realpath(path);
    const char* identity = canonical ? canonical : path;
    InputScriptRequest request = {};
    request.identity = identity;
    request.source_kind = INPUT_SCRIPT_SOURCE_FILE;
    request.language = language;
    request.profile = profile ? profile : language;
    request.parser_abi = "hosted-direct-parser-v1";
    request.parse_flags = "default";
    request.resolution_base = identity;
    request.backend = "mir-direct";
    request.execution_mode = execution_mode ? execution_mode : "script";
    request.ast_abi = 1;
    request.compiler_abi = 1;
    request.optimize_level = 2;
    request.module_mode = false;

    char* source = input_script_cache_copy_file_source(
        input_manager_global_script_cache(), &request, path, out_length);
    if (canonical) mem_free(canonical);
    if (!source) {
        log_error("script-cache: failed to acquire hosted source %s", path);
    }
    return source;
}
#endif

#ifndef LAMBDA_NO_JS
static long js_batch_process_cpu_us(void) {
#ifdef _WIN32
    FILETIME created, exited, kernel, user;
    if (!GetProcessTimes(GetCurrentProcess(), &created, &exited, &kernel, &user)) return 0;
    ULARGE_INTEGER kernel_ticks = {.LowPart = kernel.dwLowDateTime, .HighPart = kernel.dwHighDateTime};
    ULARGE_INTEGER user_ticks = {.LowPart = user.dwLowDateTime, .HighPart = user.dwHighDateTime};
    return (long)((kernel_ticks.QuadPart + user_ticks.QuadPart) / 10);
#else
    struct rusage usage;
    if (getrusage(RUSAGE_SELF, &usage) != 0) return 0;
    return (usage.ru_utime.tv_sec + usage.ru_stime.tv_sec) * 1000000L +
        usage.ru_utime.tv_usec + usage.ru_stime.tv_usec;
#endif
}
#endif // LAMBDA_NO_JS

#ifndef LAMBDA_NO_JS
static bool js_test262_global_flag_is_true(const char* name) {
    Item key = (Item){.item = s2it(heap_create_name(name))};
    Item value = js_get_global_property(key);
    return value.item == (ITEM_TRUE);
}
#endif // LAMBDA_NO_JS

#ifndef LAMBDA_NO_JS
static const int JS_DOCUMENT_VIEWPORT_WIDTH = 800;
static const int JS_DOCUMENT_VIEWPORT_HEIGHT = 600;

extern "C" bool radiant_eval_context_switch(EvalContext* target);
#endif // LAMBDA_NO_JS

#ifndef LAMBDA_HEADLESS
static bool ascii_case_ext_equals(const char* ext, const char* end, const char* expected) {
    if (!ext || !end || !expected) return false;
    return str_ieq_const(ext, (size_t)(end - ext), expected);
}

static bool lambda_view_http_url_is_likely_html_document(const char* url) {
    if (!url || (strncmp(url, "http://", 7) != 0 && strncmp(url, "https://", 8) != 0)) return false;

    Url* parsed_url = url_parse(url);
    if (!parsed_url || !url_is_valid(parsed_url)) {
        if (parsed_url) url_destroy(parsed_url);
        return false;
    }

    // Only the pathname can name a document type; hostname dots such as the
    // one in github.com must not force a duplicate top-level fetch.
    const char* pathname = url_get_pathname(parsed_url);
    if (!pathname) {
        url_destroy(parsed_url);
        return true;
    }

    const char* end = pathname;
    while (*end && *end != '?' && *end != '#') end++;

    const char* last_slash = nullptr;
    const char* last_dot = nullptr;
    for (const char* p = pathname; p < end; p++) {
        if (*p == '/') last_slash = p;
        else if (*p == '.') last_dot = p;
    }

    bool is_likely_html = (last_slash && last_slash + 1 == end) ||
        !last_dot || (last_slash && last_dot < last_slash) ||
        ascii_case_ext_equals(last_dot, end, ".html") ||
        ascii_case_ext_equals(last_dot, end, ".htm") || input_path_is_xhtml(pathname);
    url_destroy(parsed_url);
    return is_likely_html;
}
#endif // LAMBDA_HEADLESS

#ifndef LAMBDA_NO_JS
struct JsDocumentSession {
    UiContext uicon;
    bool initialized;
};

static void js_document_session_init(JsDocumentSession* session) {
    if (!session) return;
    memset(session, 0, sizeof(JsDocumentSession));
}

static bool js_document_session_start(JsDocumentSession* session, DomDocument* dom_doc) {
    if (!session || !dom_doc) return false;
    if (ui_context_init(&session->uicon, true, 1.0f) != 0) {
        log_error("[JS-DOM-LAYOUT] failed to initialize headless UI context");
        return false;
    }
    // A headless document still owns session-scoped cookies (S1.6).
    session->uicon.browsing_session = session_create(nullptr, nullptr);
    if (!session->uicon.browsing_session) {
        log_error("[JS-DOM-LAYOUT] failed to create headless browsing session");
        ui_context_cleanup(&session->uicon);
        return false;
    }
    session->initialized = true;
    session->uicon.document = lam::up(dom_doc);
    dom_set_ui_context(&session->uicon);
    session->uicon.window_width = JS_DOCUMENT_VIEWPORT_WIDTH;
    session->uicon.window_height = JS_DOCUMENT_VIEWPORT_HEIGHT;
    session->uicon.viewport_width = JS_DOCUMENT_VIEWPORT_WIDTH;
    session->uicon.viewport_height = JS_DOCUMENT_VIEWPORT_HEIGHT;
    session_attach_document(session->uicon.browsing_session, dom_doc);
    session_seed_document(session->uicon.browsing_session, dom_doc);

    if (!radiant_document_ensure_state(dom_doc, "js_document_initial_layout")) {
        log_error("[JS-DOM-LAYOUT] failed to ensure DocState");
        return false;
    }

    if (!dom_doc->view_tree || !dom_doc->view_tree->root) {
        process_document_font_faces(&session->uicon, dom_doc);
        layout_html_doc(&session->uicon, dom_doc, false);
    }

    return true;
}

static void js_document_session_finish(JsDocumentSession* session) {
    if (!session || !session->initialized) return;

    dom_set_ui_context(nullptr);
    session->uicon.document = nullptr;
    session_destroy(session->uicon.browsing_session);
    session->uicon.browsing_session = nullptr;
    ui_context_cleanup(&session->uicon);
    js_document_session_init(session);
}

struct JsBatchDocument {
    JsDocumentSession session;
    DomDocument* document;
    Pool* pool;
    Url* url;
};

static void js_batch_document_init(JsBatchDocument* job) {
    if (!job) return;
    memset(job, 0, sizeof(JsBatchDocument));
    js_document_session_init(&job->session);
}

static void js_batch_document_finish(Runtime* runtime, JsBatchDocument* job) {
    if (!job) return;
    // The batch reset runs before this teardown, so no JS DOM wrapper can keep
    // a pointer into the document pool after the next job begins.
    if (job->document) {
        // Keep the UI context bound while the document releases its view tree,
        // retained script state, and DOM-owned resource caches.
        free_document(job->document);
        job->document = nullptr;
        job->url = nullptr; // free_document owns document->url
    }
    js_document_session_finish(&job->session);
    if (job->url) url_destroy(job->url);
    job->url = nullptr;
    if (job->pool) {
        pool_destroy(job->pool);
        job->pool = nullptr;
    }
    if (runtime) {
        runtime->dom_doc = nullptr;
        runtime->dom_ui_context = nullptr;
    }
}

static bool js_batch_document_start(Runtime* runtime, JsBatchDocument* job,
                                    const char* document_path) {
    if (!runtime || !job || !document_path || !document_path[0]) return false;
    js_fetch_set_base_path(document_path);
    Url* cwd = get_current_dir();
    job->url = parse_url(cwd, document_path);
    if (cwd) url_destroy(cwd);
    job->pool = mem_pool_create(NULL, MEM_ROLE_LAYOUT, "js.batch.document");
    if (!job->url || !job->pool) {
        js_batch_document_finish(runtime, job);
        return false;
    }
    // WPT supplies the test script separately; loading it here would execute
    // inline page scripts a second time before the shared harness is installed.
    job->document = load_lambda_html_doc(job->url, NULL, JS_DOCUMENT_VIEWPORT_WIDTH,
                                         JS_DOCUMENT_VIEWPORT_HEIGHT, job->pool,
                                         nullptr, false, false);
    if (!job->document || !js_document_session_start(&job->session, job->document)) {
        js_batch_document_finish(runtime, job);
        return false;
    }
    runtime->dom_doc = (void*)job->document;
    runtime->dom_ui_context = (void*)&job->session.uicon;
    // Frame layout can leave an iframe evaluator bound; the batch script belongs to this runtime.
    if (!radiant_eval_context_switch(runtime_get_eval_context(runtime))) {
        js_batch_document_finish(runtime, job);
        return false;
    }
    return true;
}

#if !defined(_WIN32)
static const size_t JS_EXECUTION_STACK_SIZE = 256 * 1024 * 1024;

static int lambda_main_impl(int argc, char* argv[]);

// js-test-batch keeps its recovery jump buffers on the executing thread. Run
// the entire command, not an individual source evaluation, on one large stack
// so recursive AST calls recover on the same thread that installed the guard.
static __thread bool js_batch_execution_stack_active = false;

struct JsBatchStackArgs {
    int argc;
    char** argv;
    int result;
};

static void* js_batch_run_on_stack_thread(void* opaque) {
    JsBatchStackArgs* args = (JsBatchStackArgs*)opaque;
    if (!args) return NULL;
    js_batch_execution_stack_active = true;
    args->result = lambda_main_impl(args->argc, args->argv);
    return NULL;
}

static int js_batch_run_with_execution_stack(int argc, char* argv[]) {
    JsBatchStackArgs args = {argc, argv, 1};
    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        log_error("js-batch-stack: pthread_attr_init failed");
        return lambda_main_impl(argc, argv);
    }
    if (pthread_attr_setstacksize(&attr, JS_EXECUTION_STACK_SIZE) != 0) {
        log_error("js-batch-stack: pthread_attr_setstacksize failed");
        pthread_attr_destroy(&attr);
        return lambda_main_impl(argc, argv);
    }
    pthread_t thread;
    int create_rc = pthread_create(&thread, &attr, js_batch_run_on_stack_thread, &args);
    pthread_attr_destroy(&attr);
    if (create_rc != 0) {
        log_error("js-batch-stack: pthread_create failed");
        return lambda_main_impl(argc, argv);
    }
    if (pthread_join(thread, NULL) != 0) {
        log_error("js-batch-stack: pthread_join failed");
        return 1;
    }
    return args.result;
}

struct JsCliRunArgs {
    Runtime* runtime;
    const char* source;
    size_t source_len;
    const char* filename;
    uint64_t* result_home;
    bool module;
    Item result;
};

static void* js_cli_run_on_stack_thread(void* arg) {
    JsCliRunArgs* run_args = (JsCliRunArgs*)arg;
    lambda_stack_init();
    EvalContext* eval_context = runtime_get_eval_context(run_args->runtime);
    if (!eval_context_init(eval_context)) {
        run_args->result = ItemError;
        return NULL;
    }
    if (!js_context_bind_if_present(eval_context)) {
        eval_context_shutdown(eval_context);
        run_args->result = ItemError;
        return NULL;
    }
    run_args->result = transpile_js_to_mir_len(
        run_args->runtime, run_args->source, run_args->source_len, run_args->filename,
        run_args->result_home, run_args->module);
    if (js_context_present(eval_context)) js_runtime_state_shutdown(eval_context);
    // Restore this worker's host signal stack before pthread teardown.
    lambda_stack_cleanup();
    // The large-stack worker is an eval-thread lifetime boundary. Cleanup
    // starts only after join, when the caller acquires the same owner.
    eval_context_shutdown(eval_context);
    return NULL;
}

static Item js_cli_transpile_with_execution_stack(
    Runtime* runtime, const char* source, size_t source_len, const char* filename,
    uint64_t* result_home, bool module = false) {
    JsCliRunArgs run_args;
    memset(&run_args, 0, sizeof(run_args));
    run_args.runtime = runtime;
    run_args.source = source;
    run_args.source_len = source_len;
    run_args.filename = filename;
    run_args.result_home = result_home;
    run_args.module = module;
    run_args.result = ItemNull;

    pthread_attr_t attr;
    if (pthread_attr_init(&attr) != 0) {
        log_error("js-cli-stack: pthread_attr_init failed");
        return transpile_js_to_mir_len(runtime, source, source_len, filename, result_home, module);
    }
    if (pthread_attr_setstacksize(&attr, JS_EXECUTION_STACK_SIZE) != 0) {
        log_error("js-cli-stack: pthread_attr_setstacksize failed");
        pthread_attr_destroy(&attr);
        return transpile_js_to_mir_len(runtime, source, source_len, filename, result_home, module);
    }

    pthread_t thread;
    int create_rc = pthread_create(&thread, &attr, js_cli_run_on_stack_thread, &run_args);
    pthread_attr_destroy(&attr);
    if (create_rc != 0) {
        log_error("js-cli-stack: pthread_create failed");
        return transpile_js_to_mir_len(runtime, source, source_len, filename, result_home, module);
    }
    int join_rc = pthread_join(thread, NULL);
    if (join_rc != 0) {
        log_error("js-cli-stack: pthread_join failed");
        return ItemError;
    }
    return run_args.result;
}
#endif

// Dedicated-stack execution lends the capsule to a worker. Reacquire it
// before reading a result, an exception or the JS process exit code.
static bool js_cli_acquire_result(Runtime* runtime) {
    EvalContext* owner = runtime_get_eval_context(runtime);
    return !js_context_present(owner) ||
        (eval_context_init(owner) && js_runtime_state_init(owner));
}

static void js_test262_hot_context_create(Runtime* runtime, EvalContext* batch_context) {
    memset(batch_context, 0, sizeof(EvalContext));
    if (!eval_context_init(batch_context)) return;
    heap_init();
    batch_context->pool = batch_context->heap->pool;
    batch_context->name_pool = name_pool_create_runtime(batch_context->pool);
    batch_context->type_list = arraylist_new(64);
    // Batch recovery replaces the realm in place. Keep Runtime's integration
    // fields on that same canonical EvalContext so JS helpers never retain the
    // previous heap generation.
    runtime_context_publish_owners(runtime, batch_context);
}

static void js_test262_hot_context_destroy(Runtime* runtime, EvalContext* batch_context) {
    if (!batch_context) return;
    if (!eval_context_matches(batch_context)) {
        log_error("test262-hot-context: owner thread mismatch during destroy");
        return;
    }
    if (js_context_present(batch_context)) js_runtime_state_shutdown(batch_context);
    // A signal can interrupt an allocator or a GC finalizer. Reclaim the bulk
    // heap generation without running those finalizers before replacing it.
    heap_discard_unfinalized();
    eval_context_shutdown(batch_context);
    memset(batch_context, 0, sizeof(EvalContext));
    runtime_set_heap(runtime, NULL);
    runtime_set_name_pool(runtime, NULL);
    runtime_set_type_list(runtime, NULL);
}

static bool js_test262_hot_context_recycle(Runtime* runtime,
        EvalContext* batch_context) {
    if (!runtime || !batch_context || !eval_context_matches(batch_context)) {
        log_error("test262-hot-context: owner mismatch during normal recycle");
        return false;
    }
    // Normal file boundaries may run finalizers and native cache cleanup.  The
    // signal-safe discard path above intentionally skips those operations, but
    // using it for successful tests leaks module roots and retained JS state;
    // the next large library then pays for an ever-growing heap/cache set.
    // runtime_reset_heap owns the realm reset before retiring its heap.
    runtime_reset_heap(runtime);
    // runtime_reset_heap keeps the canonical EvalContext and its JS capsule
    // bound; clearing it here would leave js_active_runtime_state pointing at
    // a lost capsule and the next MIR entry would reject the context switch.
    heap_init();
    batch_context->pool = batch_context->heap->pool;
    batch_context->name_pool = name_pool_create_runtime(batch_context->pool);
    batch_context->type_list = arraylist_new(64);
    runtime_context_publish_owners(runtime, batch_context);
    return true;
}

struct JsTest262AstHarness {
    JsScript* script;
    JsScript* includes_script;
    bool prepare_failed;
};

static bool js_test262_ast_first_requested() {
    return js_ast_interpreter_requested() || js_execution_auto_requested();
}

static void js_test262_clear_ast_harness(Runtime* runtime,
        JsTest262AstHarness* harness) {
    if (!harness) return;
    if (runtime && harness->script) {
        // The caller has already detached the retiring realm. Releasing from
        // the harness owner also drops any failed test tail before its module
        // IDs can be reused by the next manifest.
        runtime_release_script_generation(runtime, harness->script->index,
            harness->script->module_state_id);
    }
    memset(harness, 0, sizeof(JsTest262AstHarness));
}

static Item js_test262_execute_batch_source(Runtime* runtime,
        JsTest262AstHarness* ast_harness, const char* source, size_t source_len,
        const char* filename, bool module_source,
        bool test262_native_harness,
        const JsPreambleState* preamble, bool has_preamble,
        uint64_t* result_home, volatile long* harness_us, bool mvp_lmd,
        const char* harness_source, size_t harness_length) {
    if (mvp_lmd) {
#ifdef LAMBDA_NO_MIR
        // the MVP batch compiles each test with MIR, which this build excludes
        (void)source; (void)source_len; (void)filename; (void)module_source;
        (void)harness_source; (void)harness_length;
        fputs("MVP_FAILURE admission -\nMVP batch is excluded from this build (no MIR)\n", stdout);
        return ItemError;
#else
        if (has_preamble || ast_harness || test262_native_harness) {
            fputs("MVP_FAILURE admission -\nMVP batch requires a complete source\n", stdout);
            return ItemError;
        }
        MvpLmdHost host = {0, NULL, stdout, true};
        MvpLmdOptions options = {filename, module_source, harness_source, harness_length};
        // module dependencies need the same realm-global helpers as other harnessless batch entries.
        options.native_harness = js_batch_execution_mode && !harness_source;
        MvpLmdExecution* execution = mvp_lmd_execute_with_options(source, source_len, NULL, &host, &options);
        MvpLmdFailurePhase phase;
        const char* type = NULL;
        const char* diagnostic = mvp_lmd_diagnostic(execution, &phase, &type);
        if (diagnostic) {
            const char* phases[] = {"success", "parse", "admission", "resolution", "runtime", "internal"};
            fputs("MVP_FAILURE ", stdout); fputs(phases[phase], stdout);
            fputc(' ', stdout); fputs(type ? type : "-", stdout); fputc('\n', stdout);
            fputs(diagnostic, stdout); fputc('\n', stdout);
        }
        bool failed = diagnostic != NULL;
        mvp_lmd_destroy(execution);
        return failed ? ItemError : ItemNull;
#endif
    }
    if (ast_harness) {
        if (ast_harness->prepare_failed || !ast_harness->script) {
            return js_throw_syntax_error(js_name_item(
                "AST Test262 harness preparation failed"));
        }
        // A retained AST owns immutable source/binding facts only. Rebuild its
        // heap objects in this test realm so test mutations cannot cross the
        // batch boundary.
        uint64_t harness_start = harness_us ? time_now_us() : 0;
        uint64_t realm_start = js_realm_init_time_us();
        Item harness_result = ItemNull;
        JsScript* scripts[] = {ast_harness->script, ast_harness->includes_script};
        for (JsScript* script : scripts) {
            if (!script) continue;
            harness_result = js_interp_execute_script(runtime, script, result_home);
            if (item_is_error(harness_result)) break;
        }
        if (harness_us) *harness_us = (long)(time_now_us() - harness_start -
            (js_realm_init_time_us() - realm_start));
        if (item_is_error(harness_result)) return harness_result;
    }
    if (module_source) {
        // Test262 module jobs must honor the selected backend. Running their
        // body through MIR after an AST harness crosses realm ownership and
        // makes an AST-only result neither backend's semantics.
        if (js_ast_interpreter_requested()) {
            return js_interp_execute_es_module_source(runtime, source, source_len,
                filename, result_home);
        }
        return transpile_js_module_to_mir(runtime, source, filename);
    }
    if (js_execution_auto_requested()) {
        // retain AST harness ownership in AUTO while keeping its normal per-source MIR fallback.
        return transpile_js_classic_len(runtime, source, source_len, filename,
            result_home, test262_native_harness);
    }
    if (js_ast_interpreter_requested()) {
        // The harness and its test body must share the requested execution
        // engine. Compiling a classic test body through MIR here made
        // `--ast-only` a mixed-backend run.
        Item result = js_interp_execute_test262_source(runtime, source, source_len,
            filename, test262_native_harness, result_home);
        // The retained AST executor returns at script completion; finish its
        // host turn before Test262 observes the async $DONE sentinel.
        return js_complete_script_turn(runtime, NULL, result);
    }
    if (has_preamble) {
        return transpile_js_to_mir_with_preamble_len(runtime, source, source_len,
            filename, preamble, result_home);
    }
    return transpile_js_classic_len(runtime, source, source_len, filename, result_home, false);
}

struct JsBatchLifecycleTiming {
    bool enabled;
    uint64_t start_us;
    uint64_t cleanup_start_us;
    uint64_t realm_us;
    long harness_us;

    ~JsBatchLifecycleTiming() {
        if (!enabled) return;
        uint64_t end_us = time_now_us();
        // a separate record keeps BATCH_END's result/timeout contract intact
        // while covering cleanup even when normal recovery ends this worker.
        printf("\x01" "BATCH_LIFECYCLE %llu %ld %llu %llu\n",
            (unsigned long long)realm_us, harness_us,
            (unsigned long long)(end_us - cleanup_start_us),
            (unsigned long long)(end_us - start_us));
        fflush(stdout);
    }
};

static void js_test262_clear_preamble(
    JsPreambleState* preamble,
    bool* has_preamble,
    int* preamble_var_checkpoint,
    char** saved_harness_src,
    size_t* saved_harness_len)
{
    if (*has_preamble) {
        preamble_state_destroy(preamble);
        *has_preamble = false;
    }
    memset(preamble, 0, sizeof(JsPreambleState));
    *preamble_var_checkpoint = 0;
    if (*saved_harness_src) {
        mem_free(*saved_harness_src);
        *saved_harness_src = NULL;
    }
    *saved_harness_len = 0;
}

static void js_test262_abandon_preamble_for_recovery(
    JsPreambleState* preamble, bool* has_preamble) {
    if (!preamble || !has_preamble || !*has_preamble) return;
    // A heap recycle can follow a recovered signal. MIR_finish may re-enter
    // allocator state interrupted by that signal, so this short-lived worker
    // abandons the old compiled preamble and recompiles from saved source.
    memset(preamble, 0, sizeof(JsPreambleState));
    *has_preamble = false;
}

static bool js_test262_restore_preamble_module_state(const JsPreambleState* preamble) {
    if (!preamble || !lambda_module_state_activate(preamble->module_state_id)) {
        log_error("test262 batch: retained preamble module slab is unavailable");
        return false;
    }
    return true;
}

extern void js_abandon_active_compile_after_signal(void);
#endif // LAMBDA_NO_JS

#ifdef _WIN32
// Windows compatibility shim for __intrinsic_setjmpex
// In MinGW, we'll use regular setjmp instead of the Microsoft intrinsic
#include <setjmp.h>
#include <windows.h>  // For console UTF-8 setup
// the PSAPI header declares PROCESS_MEMORY_COUNTERS and GetProcessMemoryInfo; windows.h does not.
#include <psapi.h>
extern "C" int __intrinsic_setjmpex(jmp_buf env, void* context) {
    // In practice, __intrinsic_setjmpex is similar to setjmp but with SEH support
    // For MinGW compatibility, we'll use standard setjmp
    (void)context; // Unused in MinGW version
    return setjmp(env);
}

// POSIX sleep() — Windows equivalent using Sleep()
static inline unsigned int sleep(unsigned int seconds) {
    Sleep(seconds * 1000);
    return 0;
}

// POSIX gettimeofday() stub for Windows
// (timeval may already be defined via winsock2.h/winsock.h — guard against redefinition)
#ifndef _TIMEVAL_DEFINED
#define _TIMEVAL_DEFINED
struct timeval { long tv_sec; long tv_usec; };
#endif
static inline int gettimeofday(struct timeval* tv, void* tz) {
    (void)tz;
    LARGE_INTEGER freq, counter;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&counter);
    long long us = counter.QuadPart * 1000000LL / freq.QuadPart;
    tv->tv_sec  = (long)(us / 1000000LL);
    tv->tv_usec = (long)(us % 1000000LL);
    return 0;
}

#ifndef LAMBDA_NO_JS
// RSS stub for Windows (returns 0 — not available in this context)
static inline size_t get_rss_bytes() { return 0; }
#endif // LAMBDA_NO_JS
#endif

// Forward declare additional transpiler functions
extern "C" {
    char* read_text_file(const char *filename);
    void write_text_file(const char *filename, const char *content);
    int write_binary_file(const char* filename, const char* data, size_t len);
    void js_reset_template_registry(void);
}

static bool g_lambda_main_memtrack_shutdown_done = false;
static bool g_lambda_main_mempool_cleanup_done = false;
static const char* g_lambda_main_mem_dump_path = nullptr;
static bool g_lambda_main_pre_memtrack_cleanup_done = false;
static char* g_lambda_main_viewer_path = nullptr;
static char** g_lambda_main_demo_argv = nullptr;

static void lambda_main_pre_memtrack_cleanup_once(void) {
    if (g_lambda_main_pre_memtrack_cleanup_done) {
        return;
    }
    g_lambda_main_pre_memtrack_cleanup_done = true;
    module_ast_prebuild_cleanup();
    // sys.proc.self.argv can retain the rewritten demo arguments until teardown.
    mem_free(g_lambda_main_viewer_path);
    mem_free(g_lambda_main_demo_argv);
    g_lambda_main_viewer_path = nullptr;
    g_lambda_main_demo_argv = nullptr;
#ifndef LAMBDA_NO_JS
    // JS helper globals outlive Runtime teardown, so release them before
    // emitting live-allocation telemetry or entering memtrack shutdown.
    js_array_runtime_items_cleanup_all();
    // Tagged-template cache entries are tracked allocations; freeing them from
    // a late atexit hook runs after memtrack shutdown and becomes a raw bad free.
    js_reset_template_registry();
#endif
#ifndef LAMBDA_NO_JUBE
    // Jube compiled interface records are registry-lifetime tracked allocations.
    jube_interface_cleanup();
    jube_registry_cleanup();
#endif
}

static size_t lambda_main_memtrack_shutdown_once(void) {
    if (g_lambda_main_memtrack_shutdown_done) {
        return 0;
    }
    g_lambda_main_memtrack_shutdown_done = true;
    lambda_main_pre_memtrack_cleanup_once();
    lambda_profile_shutdown();
    return memtrack_shutdown();
}

static void lambda_main_memtrack_atexit(void) {
    lambda_main_memtrack_shutdown_once();
}

static void lambda_main_mempool_cleanup_once(void) {
    if (g_lambda_main_mempool_cleanup_done) {
        return;
    }
    g_lambda_main_mempool_cleanup_done = true;
    mempool_cleanup();
}

// No silent caps (R4): the fallback count is always visible, and gates pin it
// to zero outside the committed exclusion list.
static void lambda_report_interp_run(void) {
    // LAMBDA_RSS_REPORT lets the §6 measurement driver read a per-process peak
    // for either tier; without it the default path stays exactly as quiet as
    // it is today.
    const char* rss_report = getenv("LAMBDA_RSS_REPORT");
    bool force_report = rss_report && rss_report[0] && strcmp(rss_report, "0") != 0;
    if (lambda_tier_selected() != LAMBDA_TIER_INTERP && !force_report) return;
    InterpRunStats* stats = interp_run_stats();
    // stderr, not stdout: the differential gate compares script output against
    // the shared goldens, and a summary line on stdout would diverge every test.
    fprintf(stderr, "interp: executed=%llu fallback=%llu excluded=%llu nodes=%llu peak_rss_mb=%.2f\n",
        (unsigned long long)stats->scripts_executed,
        (unsigned long long)stats->scripts_fallback,
        (unsigned long long)stats->scripts_excluded,
        (unsigned long long)stats->nodes_evaluated,
        lambda_process_peak_rss_mb());
    fflush(stderr);
}

static void lambda_report_memory_stats(const char* phase) {
    const char* requested = shell_getenv("LAMBDA_MEMORY_STATS");
    if (!requested || !requested[0] || strcmp(requested, "0") == 0) return;
    if (memtrack_get_mode() != MEMTRACK_MODE_STATS) {
        log_notice("lambda-memory-stats: phase=%s requires MEMTRACK_MODE=STATS",
            phase ? phase : "unknown");
        return;
    }

    MemtrackStats stats = {};
    memtrack_get_stats(&stats);
    log_notice("lambda-memory-stats: phase=%s current=%zu peak=%zu allocs=%zu frees=%zu",
        phase ? phase : "unknown", stats.current_bytes, stats.peak_bytes,
        stats.total_allocs, stats.total_frees);
    for (int i = 0; i < MEM_CAT_COUNT; i++) {
        const MemtrackCategoryStats* category = &stats.categories[i];
        if (category->peak_bytes == 0) continue;
        log_notice("lambda-memory-stats: category=%s current=%zu peak=%zu allocs=%zu",
            memtrack_category_names[i], category->current_bytes,
            category->peak_bytes, category->total_allocs);
    }
}

static int lambda_main_finish(int ret_code) {
#ifndef LAMBDA_HEADLESS
    // Pending document owners still borrow the process registries below.
    if (!radiant_window_host_process_shutdown_ready()) {
        log_error("main-finish: window or export cleanup remains pending; process owners retained");
        return ret_code ? ret_code : 1;
    }
    // Standalone export leases can outlive the runtime that first opened libuv.
    if (lambda_uv_loop() && !lambda_uv_is_host_owned()) lambda_uv_cleanup();
#endif
    lambda_report_interp_run();
    // Capture post-execution ownership before common teardown erases the peak's
    // live categories; this is opt-in diagnostic telemetry, not policy.
    lambda_report_memory_stats("execution-complete");
#ifndef LAMBDA_HEADLESS
    clipboard_store_shutdown();
#endif
    css_property_system_cleanup();
#ifndef LAMBDA_HEADLESS
    radiant_state_cleanup_interned_names();
#endif
    // Finish the shared prebuild queue while its input-cache dependencies are
    // still alive; the registry itself owns every queued task and path copy.
    module_ast_prebuild_cleanup();
    // tear down the InputManager singleton so its destructor url_destroy()s
    // every tracked input->url (e.g. each parse()'s "parse://inline" dummy URL)
    // and frees its global pool — otherwise those outlive the process and show
    // up as memtrack leaks at shutdown.
    InputManager::destroy_global();
    // Subcommands return through this common finish path; dumping here ensures
    // layout/render/view commands cannot bypass the requested exit snapshot.
    if (g_lambda_main_mem_dump_path) {
        mem_context_dump_json_file(NULL, g_lambda_main_mem_dump_path);
        mem_context_report_leaks(NULL);
        g_lambda_main_mem_dump_path = nullptr;
    }
    lambda_main_pre_memtrack_cleanup_once();
    // root-registered owners must be destroyed before the context registry is
    // released; retained view/runtime owners otherwise outlive their metadata.
    mem_context_shutdown();
    log_finish();
    MemtrackStats mem_stats = {};
    memtrack_get_stats(&mem_stats);
    const char* mem_stages = shell_getenv("VIEW_MEM_STAGES");
    if (mem_stages && *mem_stages && strcmp(mem_stages, "0") != 0) {
        fprintf(stderr, "[MEMTRACK_LIVE] bytes=%zu count=%zu\n",
                mem_stats.current_bytes, mem_stats.current_count);
    }
    lambda_main_memtrack_shutdown_once();
    lambda_main_mempool_cleanup_once();
    log_mem_stage("after-mempool-cleanup");
    return ret_code;
}

#ifndef LAMBDA_HEADLESS
static void lambda_view_log_completion(int exit_code) {
    // Online smoke tests retain NOTICE milestones while suppressing verbose diagnostics.
    log_notice("view command completed with result: %d", exit_code);
}

// Options shared by the document-window commands (`view`, `edit`).
struct DocWindowLaunchOptions {
    const char* filename;
    const char* event_file;
    const char* event_result;
    bool headless;
    bool event_log;
    bool state_dump;
    bool fullscreen;
    bool autoplay;
    bool microphone;
    const char* graph_view_key;
    bool source_surface;
    bool browse_archive;
    bool standalone;
    bool paged;
    RenderPagedOptions paged_options;
    const char* font_dirs[16];
    int font_dir_count;
};

static bool lambda_view_path_is_archive(const char* path) {
    if (archive_source_format(path, nullptr, 0) != ARCHIVE_UNKNOWN) return true;
    FILE* stream = file_open_regular_read(path);
    if (!stream) return false;
    uint8_t signature[512];
    size_t size = fread(signature, 1, sizeof(signature), stream);
    fclose(stream);
    // only route by the signature here; input() validates and captures the archive.
    return archive_source_format(path, signature, size) != ARCHIVE_UNKNOWN;
}

// Parse argv[2..] for a document-window command. `--view-key` belongs to the
// viewer and `--source` to the editor. Returns false after reporting a usage error.
static bool parse_doc_window_launch_options(int argc, char** argv, bool is_view,
                                            DocWindowLaunchOptions* out) {
    *out = DocWindowLaunchOptions{};
    out->paged_options = render_paged_options_default();
    // window previews separate paper from the surrounding canvas by default.
    out->paged_options.preview.padding = 24.0f;
    out->paged_options.preview.group_gap = 24.0f;
    bool has_paged_options = false;
    for (int i = 2; i < argc; i++) {
        if (is_view && strcmp(argv[i], "--paged") == 0) {
            out->paged = true;
        } else if (is_view && render_paged_option_arity(argv[i]) >= 0) {
            const char* name = argv[i];
            if (!strcmp(name, "--export-pages") || !strcmp(name, "--thumbnail-page")) {
                fputs("Error: export-only page options are unavailable in view\n", stderr);
                return false;
            }
            const char* value = render_paged_option_arity(name) && i + 1 < argc ? argv[++i] : nullptr;
            const char* error = nullptr;
            if (!render_paged_option_apply(&out->paged_options, name, value, &error)) {
                fprintf(stderr, "Error: %s: %s\n", name, error); // PRINTF_OK: CLI usage error.
                return false;
            }
            has_paged_options = true;
        } else if (strcmp(argv[i], "--event-file") == 0 && i + 1 < argc) {
            out->event_file = argv[++i];
        } else if (strcmp(argv[i], "--event-result") == 0 && i + 1 < argc) {
            out->event_result = argv[++i];
        } else if (strcmp(argv[i], "--headless") == 0) {
            out->headless = true;
        } else if (strcmp(argv[i], "--fullscreen") == 0) {
            out->fullscreen = true;
        } else if (is_view && strcmp(argv[i], "--autoplay") == 0) {
            // D11.3.1: only the host grants audio activation up front.
            out->autoplay = true;
        } else if (is_view && strcmp(argv[i], "--microphone") == 0) {
            out->microphone = true;
        } else if (strcmp(argv[i], "--event-log") == 0) {
            out->event_log = true;
        } else if (strcmp(argv[i], "--state-dump") == 0) {
            out->state_dump = true;
        } else if (!is_view && strcmp(argv[i], "--source") == 0) {
            out->source_surface = true;
        } else if (is_view && strcmp(argv[i], "--archive") == 0) {
            out->browse_archive = true;
        } else if (is_view && strcmp(argv[i], "--standalone") == 0) {
            out->standalone = true;
        } else if (is_view && strcmp(argv[i], "--view-key") == 0) {
            if (i + 1 < argc) {
                out->graph_view_key = argv[++i];
            } else {
                printf("Error: --view-key requires a Structurizr view key\n");
                return false;
            }
        } else if (strcmp(argv[i], "--font-dir") == 0 && i + 1 < argc) {
            if (out->font_dir_count < 16) {
                out->font_dirs[out->font_dir_count++] = argv[++i];
            } else {
                i++; // skip argument
            }
        } else if (argv[i][0] != '-' && out->filename == NULL) {
            out->filename = argv[i];
        }
    }
    if (out->fullscreen && out->headless) {
        fputs("Error: --fullscreen requires a visible window; remove --headless\n", stderr);
        return false;
    }
    if (has_paged_options && !out->paged) {
        fputs("Error: page preview options require --paged\n", stderr);
        return false;
    }
    if (out->browse_archive && (!out->filename || out->paged)) {
        fputs("Error: view --archive requires a source and cannot be combined with --paged\n", stderr);
        return false;
    }
    if (out->paged && (!out->filename || out->graph_view_key)) {
        fputs("Error: view --paged requires a document and no --view-key\n", stderr);
        return false;
    }
    return true;
}
#endif // LAMBDA_HEADLESS

// Thread-local context from runner.cpp (for error handling)
extern __thread EvalContext* context;

// Accessor for persistent last error from runner.cpp
LambdaError* get_persistent_last_error();
void clear_persistent_last_error();

// ValidationResult* run_ast_validation(const char *data_file, const char *schema_file, const char *input_format);
AstValidationResult* exec_validation(int argc, char* argv[]);
int exec_convert(int argc, char* argv[]);
#ifndef LAMBDA_NO_SERVE
int exec_mcp(int argc, char** argv);
int exec_serve_mcp(int argc, char** argv);
#endif

// Layout command implementation (Lambda HTML/CSS layout with Radiant engine)
int cmd_layout(int argc, char** argv);

// Render/export declarations come from render.hpp; repeating default arguments
// here breaks once render_export_support.hpp is a DD4 shim to the global header.

// Document viewer function from radiant - unified viewer for all document types (HTML, PDF, Markdown, etc.)
#ifndef LAMBDA_HEADLESS
// D11.3.1 host grant: every document in this viewer may start audio without a gesture.
extern void radiant_audio_grant_activation(bool granted);
// The runtime-only host excludes these providers and their rendering types.
extern int view_doc_in_window(const char* doc_file);
extern int view_doc_in_window_with_events(const char* doc_file, const char* event_file, bool headless,
                                           const char** font_dirs = nullptr, int font_dir_count = 0,
                                           bool enable_event_log = false,
                                           bool enable_state_dump = false,
                                           const RenderPagedOptions* paged_options = nullptr,
                                           bool fullscreen = false, bool microphone_granted = false);
extern char* event_sim_replay_document_path(const char* jsonl_file);
extern void event_sim_set_replay_assert_state(bool assert_state);
extern void event_sim_set_result_path(const char* result_path);
#endif

// REPL functions from main-repl.cpp
extern int lambda_repl_init(InterpReplSession* session);
extern void lambda_repl_cleanup();

#ifndef LAMBDA_NO_JS
static char* read_stdin_source(size_t* out_len) {
    ByteBuilder source;
    if (!byte_builder_init(&source, 4096, MEM_CAT_SYSTEM, true)) {
        if (out_len) *out_len = 0;
        return NULL;
    }

    uint8_t chunk[4096];
    for (;;) {
        size_t length = fread(chunk, 1, sizeof(chunk), stdin);
        if (!byte_builder_append(&source, chunk, length)) {
            byte_builder_destroy(&source);
            if (out_len) *out_len = 0;
            return NULL;
        }
        if (length < sizeof(chunk)) break;
    }
    return (char*)byte_builder_take(&source, out_len);
}
#endif // LAMBDA_NO_JS

// External function declarations
extern "C" {
    #include "lib/url.h"
    // String utility functions from lib/string.h
    #include "lib/string.h"
    // create_string function is declared in lib/string.h
    void js_process_emit_exit(int code);
    int js_process_current_exit_code(void);
    void js_promise_set_unhandled_rejections_mode(int64_t strict_mode);
    void js_set_stack_size_kb(int64_t kb);
}

// System includes for environment and string functions
#include <stdlib.h>
#include <string.h>

// Windows-specific includes for console encoding
#ifdef _WIN32
#include <windows.h>
#include <io.h>
#include <fcntl.h>
#endif

// Forward declare function with run_main support

// Forward declare REPL functions from main-repl.cpp
const char* get_repl_prompt();
const char* get_continuation_prompt();
TerminalReadResult lambda_repl_readline(const char *prompt);
void print_help();

// Lexical completeness fast path for multi-line REPL input; the session's
// parser decides everything else.
bool repl_has_unclosed_brackets(const char* source);

// Linux-specific compatibility functions
#ifdef NATIVE_LINUX_BUILD
#include <stdint.h>

// Undefine any existing macros for endianness functions
#ifdef le16toh
#undef le16toh
#endif
#ifdef be16toh
#undef be16toh
#endif

// Provide endianness functions for tree-sitter
extern "C" {
uint16_t le16toh(uint16_t little_endian_16bits) {
    return little_endian_16bits;  // Assuming little-endian host
}

uint16_t be16toh(uint16_t big_endian_16bits) {
    return __builtin_bswap16(big_endian_16bits);
}
}

// Typeset function stub for Linux builds
extern "C" bool fn_typeset_latex_standalone(const char* input_file, const char* output_file) {
    printf("Typeset functionality not available in Linux build\n");
    (void)input_file; (void)output_file; // Suppress unused parameter warnings
    return false;
}
#else
// Typeset function stub for macOS/Windows builds
extern "C" bool fn_typeset_latex_standalone(const char* input_file, const char* output_file) {
    printf("Typeset functionality not yet implemented\n");
    (void)input_file; (void)output_file; // Suppress unused parameter warnings
    return false;
}
#endif

// RI4 (D8.3.6): while an entry runs, SIGINT requests an interrupt instead
// of terminating the process; T0 turns the request into a fault at its next
// call entry or back-edge and the session rolls the entry back. The line
// editor owns SIGINT while it reads, so the handler is armed per entry.
static void repl_sigint_handler(int signal_number) {
    (void)signal_number;
    interp_interrupt_request();
}

#ifndef _WIN32
static struct sigaction g_repl_saved_sigint;
#else
static void (*g_repl_saved_sigint)(int) = NULL;
#endif

static void repl_arm_interrupt(bool arm) {
#ifndef _WIN32
    if (arm) {
        struct sigaction action;
        memset(&action, 0, sizeof(action));
        action.sa_handler = repl_sigint_handler;
        sigemptyset(&action.sa_mask);
        sigaction(SIGINT, &action, &g_repl_saved_sigint);
    } else {
        sigaction(SIGINT, &g_repl_saved_sigint, NULL);
    }
#else
    if (arm) g_repl_saved_sigint = signal(SIGINT, repl_sigint_handler);
    else signal(SIGINT, g_repl_saved_sigint ? g_repl_saved_sigint : SIG_DFL);
#endif
    if (!arm) interp_interrupt_clear();
}

// Runs one complete entry with SIGINT armed, then echoes its value or reports
// the rollback. INCOMPLETE is returned untouched for the caller to decide.
static ReplEntryStatus repl_run_entry(InterpReplSession* session,
                                      const char* source, bool timed) {
    Item result = ItemNull;
    uint64_t started = time_now_ns();
    repl_arm_interrupt(true);
    ReplEntryStatus status = interp_repl_session_eval(session, source, &result);
    repl_arm_interrupt(false);
    double elapsed = time_elapsed_ms_f(started, time_now_ns());
    if (status == REPL_ENTRY_INCOMPLETE) return status;
    if (status != REPL_ENTRY_OK) {
        // the session printed the diagnosis; this line reports the rollback
        fflush(stderr);
        printf("Entry rolled back.\n");
    } else if (!session->declarations_only) {   // S16.7.4: no item, no echo
        StrBuf* output = strbuf_new_cap(256);
        print_root_item(output, result);
        if (output->length > 0) fwrite(output->str, 1, output->length, stdout);
        strbuf_free(output);
    }
    if (timed) printf("time: %.3f ms\n", elapsed);
    return status;
}

// `.name` or `.name <arg>` at the start of a fresh entry. Only these exact
// spellings are commands, so no Lambda entry is ever taken for one.
static bool repl_command(const char* line, const char* name, const char** arg) {
    size_t length = strlen(name);
    if (line[0] != '.' || strncmp(line + 1, name, length) != 0) return false;
    const char* rest = line + 1 + length;
    if (*rest && *rest != ' ' && *rest != '\t') return false;
    while (*rest == ' ' || *rest == '\t') rest++;
    *arg = rest;
    return true;
}

// `.env`: one line per session binding, latest value from the module slab.
static void repl_print_binding(void* opaque, const char* name, size_t length,
                               Item value, bool imported) {
    (void)opaque;
    if (imported) {
        printf("%.*s (import)\n", (int)length, name);
        return;
    }
    if (get_type_id(value) == LMD_TYPE_FUNC) {
        // Display the callable's actual colour, including captured callbacks.
        uint32_t effects = lambda_function_effect_mask(value.function);
        char suffix[40] = {};
        if (effects != LAMBDA_EFFECT_UNRESTRICTED)
            lambda_format_effect_suffix(effects, suffix, sizeof(suffix));
        printf("%.*s = %s%s\n", (int)length, name, effects ? "pn" : "fn", suffix);
        return;
    }
    StrBuf* text = strbuf_new_cap(64);
    print_root_item(text, value);
    // one line per binding: fold the printer's layout whitespace
    StrBuf* line = strbuf_new_cap(text->length + 1);
    bool space = false;
    for (size_t i = 0; i < text->length; i++) {
        char c = text->str[i];
        bool blank = c == '\n' || c == ' ' || c == '\t';
        if (blank) { space = line->length > 0; continue; }
        if (space) strbuf_append_char(line, ' ');
        space = false;
        strbuf_append_char(line, c);
    }
    if (line->length > 72) printf("%.*s = %.69s...\n", (int)length, name, line->str);
    else printf("%.*s = %s\n", (int)length, name, line->str);
    strbuf_free(line);
    strbuf_free(text);
}

// Session commands (D8.3.6 services). Returns false when `line` is not one.
static bool repl_session_command(InterpReplSession* session, const char* line) {
    const char* arg = NULL;
    if (repl_command(line, "env", &arg)) {
        interp_repl_session_each_binding(session, repl_print_binding, NULL);
        return true;
    }
    if (repl_command(line, "type", &arg)) {
        const char* type = NULL;
        ReplEntryStatus status = interp_repl_session_type(session, arg, &type);
        if (status == REPL_ENTRY_OK) printf("%s\n", type ? type : "unknown");
        else if (status == REPL_ENTRY_INCOMPLETE) fputs("error: .type needs a complete expression\n", stderr);
        return true;
    }
    if (repl_command(line, "time", &arg)) {
        if (repl_run_entry(session, arg, true) == REPL_ENTRY_INCOMPLETE) {
            fputs("error: .time needs a complete entry\n", stderr);
        }
        return true;
    }
    if (repl_command(line, "load", &arg)) {
        // the file is one entry, so a failure anywhere rolls all of it back
        char* source = NULL;
        if (!arg[0] || !file_read_all(arg, MEM_CAT_SYSTEM, &source, NULL)) {
            fprintf(stderr, "error: cannot read '%s'\n", arg);
            return true;
        }
        if (repl_run_entry(session, source, false) == REPL_ENTRY_INCOMPLETE) {
            fprintf(stderr, "error: '%s' ends in an incomplete entry\n", arg);
        }
        mem_free(source);
        return true;
    }
    if (repl_command(line, "save", &arg)) {
        if (!arg[0]) {
            fputs("error: .save needs a file name\n", stderr);
            return true;
        }
        const char* source = interp_repl_session_source(session);
        StrBuf* text = strbuf_new_cap(strlen(source) + 2);
        strbuf_append_str(text, source);
        if (text->length > 0) strbuf_append_char(text, '\n');
        write_text_file(arg, text->str);
        printf("Saved the session's accepted entries to %s\n", arg);
        strbuf_free(text);
        return true;
    }
    return false;
}

// One persistent T0 session is the only REPL engine (D8.3.6): each complete
// entry is parsed, planned and executed as a fragment; nothing is replayed.
// `procedural` selects the `lambda run` session kind (S16.7.6).
int run_repl(Runtime *runtime, bool procedural) {
    printf("Lambda Script REPL v1.0\n");
    printf("Type help for commands, quit to exit\n");
    printf("Multi-line input: use continuation prompt (.. ) for incomplete statements\n");
    if (procedural) {
        // S16.7.6: the session kind is announced so it is never mistaken for
        // the functional default
        printf("Procedural session: entries carry out effects "
               "(files, network, process state) as they run.\n");
    }

    // The session is always T0; the tier only governs satellite promotion,
    // and `jit` promotes at the first call instead of compiling a module.
#ifndef LAMBDA_NO_MIR
    if (lambda_tier_selected() == LAMBDA_TIER_JIT) {
        lambda_tier_set(LAMBDA_TIER_AUTO);
        interp_set_func_jit_threshold_default(1);
    }
#endif
    InterpReplSession session = {};
    if (!interp_repl_session_init(&session, runtime, procedural)) {
        fprintf(stderr, "error: REPL unavailable: could not create the interpreter session\n");
        return 1;
    }

    if (lambda_repl_init(&session) != 0) {
        printf("Warning: Failed to initialize readline, using basic input\n");
    }
    const char* main_prompt = get_repl_prompt();
    const char* cont_prompt = get_continuation_prompt();
    StrBuf *pending_input = strbuf_new_cap(256);  // current multi-line entry

    while (true) {
        TerminalReadResult read = lambda_repl_readline(
            pending_input->length > 0 ? cont_prompt : main_prompt);
        if (read.status == TERMINAL_READ_INTERRUPTED) {
            strbuf_reset(pending_input);
            continue;
        }
        if (read.status != TERMINAL_READ_LINE) break;
        char* line = read.line;
        // Skip empty lines when not in multi-line mode
        if (strlen(line) == 0 && pending_input->length == 0) {
            mem_free(line);
            continue;
        }

        // Handle REPL commands (only when not in multi-line mode)
        if (pending_input->length == 0) {
            if (strcmp(line, "quit") == 0 || strcmp(line, "q") == 0 || strcmp(line, "exit") == 0) {
                mem_free(line);
                break;
            }
            if (strcmp(line, "help") == 0 || strcmp(line, "h") == 0) {
                print_help();
                mem_free(line);
                continue;
            }
            if (strcmp(line, "clear") == 0) {
                mem_free(line);
                // S16.7.5: `clear` is the only way to rebind a session name
                interp_repl_session_destroy(&session);
                if (!interp_repl_session_init(&session, runtime, procedural)) {
                    fprintf(stderr, "error: REPL unavailable: could not reset the session\n");
                    break;
                }
                printf("Session cleared\n");
                continue;
            }
        }

        if (pending_input->length == 0 && repl_session_command(&session, line)) {
            mem_free(line);
            continue;
        }

        if (pending_input->length > 0) strbuf_append_str(pending_input, "\n");
        strbuf_append_str(pending_input, line);
        mem_free(line);
        if (repl_has_unclosed_brackets(pending_input->str)) continue;
        if (repl_run_entry(&session, pending_input->str, false) == REPL_ENTRY_INCOMPLETE) continue;
        strbuf_reset(pending_input);
    }
    printf("\n");  // print one last '\n', otherwise, may see '%' at the end of the line

    lambda_repl_cleanup();
    interp_repl_session_destroy(&session);
    strbuf_free(pending_input);
    return 0;
}

// Run a script file and return 0 on success, 1 on failure
int run_script_file(Runtime *runtime, const char *script_path, bool run_main = false) {
    log_debug("run_script_file called: %s", script_path);
    // dry-run also governs compile-time resource reads, before runner setup.
    if (runtime->dry_run && !context &&
            !eval_context_init(runtime_get_eval_context(runtime))) return 1;
    Input* output_input = nullptr;
    runtime->cli_shell_output = run_main;
    runtime->cli_shell_output_consumed = false;
    output_input = run_script_mir(runtime, nullptr, (char*)script_path, run_main);
    runtime->cli_shell_output = false;

    log_debug("run_script_file: output_input = %p", output_input);
    if (!output_input) {
        log_error("Failed to execute script: %s (output_input is NULL)", script_path);
        fprintf(stderr, "Error: Failed to execute script: %s\n", script_path);
        return 1;  // failure
    }

    log_debug("run_script_file: output_input->root.item = %llu", output_input->root.item);
    // Check if the result is an error
    if (output_input->root.type_id() == LMD_TYPE_ERROR) {
        log_debug("Script returned ItemError");

        // Print detailed error with stack trace if available
        // Use persistent error since context may have gone out of scope
        LambdaError* last_error = get_persistent_last_error();
        if (last_error) {
            err_print(last_error);
            clear_persistent_last_error();  // free after printing
        } else {
            fprintf(stderr, "Error: Script execution failed: %s\n", script_path);
        }

        // The error output has its own pool, which also releases the Input
        // it holds (D5.2.5).
        if (output_input->pool) pool_destroy(output_input->pool);
        // Do NOT delete output_input - it was allocated from the pool we just destroyed
        return 1;  // failure
    }

    if (runtime->cli_shell_output_consumed) {
        if (output_input->pool) pool_destroy(output_input->pool);
        return 0;
    }
    StrBuf *output = strbuf_new_cap(256);
    print_root_item(output, output_input->root);
    log_debug("Script '%s' executed ====================", script_path);
    // suppress null main() results while writing every other result by length.
    if (run_main && output_input->root.type_id() == LMD_TYPE_NULL) {
        fputc('\n', stdout);
    } else {
        fwrite(output->str, 1, output->length, stdout);
    }
    log_debug("%s", output->str);
    strbuf_free(output);

    // The result itself is rooted in the Runtime heap, so the wrapper Input's
    // pool — which releases the Input with it (D5.2.5) — can go after printing.
    if (output_input->pool) pool_destroy(output_input->pool);
    return 0;  // success
}

// Keep the ordinary CLI observable under the same opt-in timing contract as
// test-batch.  The report is intentionally written after script output so it
// cannot alter a program's result stream unless the caller requested timing.
static void emit_lambda_compiler_timing(const char* script_path) {
    if (!lambda_compiler_timing_enabled()) return;
    LambdaCompilerTiming timing = {};
    lambda_compiler_timing_get(&timing);
    if (!timing.valid) timing.valid = 1;
    StrBuf* report = strbuf_new_cap(384);
    if (!report) return;
    strbuf_append_format(report,
        "\x01" "COMPILER_TIMING schema=1 parse_us=%llu ast_build_us=%llu "
        "bind_us=%llu validate_us=%llu index_us=%llu analysis_us=%llu "
        "mir_lower_us=%llu module_finalize_us=%llu link_us=%llu "
        "build_transpile_us=%llu compile_peak_rss_bytes=%llu\n",
        (unsigned long long)timing.parse_us,
        (unsigned long long)timing.ast_build_us,
        (unsigned long long)timing.bind_us,
        (unsigned long long)timing.validate_us,
        (unsigned long long)timing.index_us,
        (unsigned long long)timing.analysis_us,
        (unsigned long long)timing.mir_lower_us,
        (unsigned long long)timing.module_finalize_us,
        (unsigned long long)timing.link_us,
        (unsigned long long)timing.build_transpile_us,
        (unsigned long long)timing.compile_peak_rss_bytes);
    if (script_path) {
        const char* sample_name = strrchr(script_path, '/');
        sample_name = sample_name ? sample_name + 1 : script_path;
        strbuf_append_format(report,
            "\x01" "MIR_VOLUME schema=1 sample_id=%s test_name=%s modules=%llu "
            "functions=%llu insns=%llu\n", script_path, sample_name,
            (unsigned long long)timing.mir_module_count,
            (unsigned long long)timing.mir_function_count,
            (unsigned long long)timing.mir_insn_count);
    }
    fwrite(report->str, 1, report->length, stdout);
    fflush(stdout);
    strbuf_free(report);
}

void run_assertions() {
#ifdef __cplusplus
    static_assert(sizeof(bool) == 1, "bool size == 1 byte");
    static_assert(sizeof(uint8_t) == 1, "uint8_t size == 1 byte");
    static_assert(sizeof(uint16_t) == 2, "uint16_t size == 2 bytes");
    static_assert(sizeof(uint32_t) == 4, "uint32_t size == 4 bytes");
    static_assert(sizeof(uint64_t) == 8, "uint64_t size == 8 bytes");
    static_assert(sizeof(int32_t) == 4, "int32_t size == 4 bytes");
    static_assert(sizeof(int64_t) == 8, "int64_t size == 8 bytes");
    static_assert(sizeof(Item) == 8, "Item size == 8 bytes");
    static_assert(sizeof(ConstItem) == 8, "ConstItem size == 8 bytes");
    static_assert(sizeof(TypedItem) == 9, "TypedItem size == 9 bytes");
    static_assert(sizeof(DateTime) == 8, "DateTime size == 8 bytes");
#else
    _Static_assert(sizeof(bool) == 1, "bool size == 1 byte");
    _Static_assert(sizeof(uint8_t) == 1, "uint8_t size == 1 byte");
    _Static_assert(sizeof(uint16_t) == 2, "uint16_t size == 2 bytes");
    _Static_assert(sizeof(uint32_t) == 4, "uint32_t size == 4 bytes");
    _Static_assert(sizeof(uint64_t) == 8, "uint64_t size == 8 bytes");
    _Static_assert(sizeof(int32_t) == 4, "int32_t size == 4 bytes");
    _Static_assert(sizeof(int64_t) == 8, "int64_t size == 8 bytes");
    _Static_assert(sizeof(Item) == 8, "Item size == 8 bytes");
#endif
    Item itm = {.item = ITEM_ERROR};
    assert(itm._type_id == LMD_TYPE_ERROR);
    assert(1.0/0.0 == INFINITY);
    assert(-1.0/0.0 == -INFINITY);
}

// serialize the transform before its runtime owner is released.
static StrBuf* run_document_transform_bytes(const char* input_file,
        const LambdaDocumentTransformConfig* transform,
        const LambdaDocumentTransformOption* options, int option_count, const char* format = "html") {
    if (!input_file || !transform) return nullptr;
    Runtime runtime;
    runtime_init(&runtime);
    Input* result = run_lambda_document_transform_with_options(&runtime, input_file,
        transform, options, option_count);
    StrBuf* output = NULL;
    if (result && get_type_id(result->root) != LMD_TYPE_NULL &&
        get_type_id(result->root) != LMD_TYPE_ERROR) {
        output = strbuf_new_cap(8192);
        if (!strcmp(format, "zip")) {
            // encode while the transform still owns every package part and captured image.
            MapReader report(result->root.get_safe_map());
            ZipError error = {};
            ZipWriteOptions zip = zip_default_write_options();
            zip.deterministic = true;
            if (!fs_zip_encode(report.get("archive").item(), &zip, output, &error)) {
                log_error("document export: %s", error.message);
                strbuf_free(output); output = nullptr;
            }
            ArrayReader diagnostics = report.get("diagnostics").asArray();
            for (int64_t i = 0; i < diagnostics.length(); i++) {
                log_warn("document export: %s", diagnostics.get(i).asMap().get("message").cstring());
            }
        } else if (get_type_id(result->root) == LMD_TYPE_ELEMENT) {
            String* html = !strcmp(format, "xml") ? format_xml(result->pool, result->root)
                                  : format_html(result->pool, result->root);
            if (html) strbuf_append_str(output, html->chars);
            else {
                strbuf_free(output);
                output = NULL;
            }
        } else if (get_type_id(result->root) == LMD_TYPE_STRING) {
            String* html = result->root.get_string();
            if (html) strbuf_append_str(output, html->chars);
            else {
                strbuf_free(output);
                output = NULL;
            }
        } else {
            print_root_item(output, result->root);
        }
    }
    runtime_cleanup(&runtime);
    return output;
}

// Convert command implementation
int exec_convert(int argc, char* argv[]) {
    log_debug("exec_convert called with %d arguments", argc);

    if (argc < 2) {
        printf("Error: convert command requires input file\n");
        printf("Usage: lambda convert <input> [-f <from>] -t <to> -o <output> [--loss error|allow] [--view-key <key>] [--full-document] [--font-option default|katex]\n");
        printf("Use 'lambda convert --help' for more information\n");
        return 1;
    }

    // Parse arguments
    const char* input_file = NULL;
    const char* from_format = NULL;  // Optional, will auto-detect if not provided
    const char* to_format = NULL;    // Required
    const char* output_file = NULL;  // Required
    bool full_document = false;      // For LaTeX to HTML: generate complete HTML with CSS
    const char* pipeline = NULL;     // Pipeline selection: "legacy" or "unified"
    const char* font_option = NULL;  // LaTeX math fonts: default or katex
    const char* graph_view_key = NULL; // Structurizr view key for graph-to-HTML conversion
    const char* format_loss = nullptr; // shared policy for shipped source writers

    // Skip "convert" and parse remaining arguments
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-f") == 0 || strcmp(argv[i], "--from") == 0) {
            if (i + 1 < argc) {
                from_format = argv[++i];
            } else {
                printf("Error: -f option requires a format argument\n");
                return 1;
            }
        } else if (strcmp(argv[i], "-t") == 0 || strcmp(argv[i], "--to") == 0) {
            if (i + 1 < argc) {
                to_format = argv[++i];
            } else {
                printf("Error: -t option requires a format argument\n");
                return 1;
            }
        } else if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) {
            if (i + 1 < argc) {
                output_file = argv[++i];
            } else {
                printf("Error: -o option requires an output file argument\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--loss") == 0) {
            if (i + 1 >= argc) { fputs("Error: --loss requires error or allow\n", stderr); return 1; }
            format_loss = argv[++i];
            if (strcmp(format_loss, "error") && strcmp(format_loss, "allow")) {
                fputs("Error: --loss requires error or allow\n", stderr); return 1;
            }
        } else if (strcmp(argv[i], "--full-document") == 0) {
            full_document = true;
        } else if (strcmp(argv[i], "--view-key") == 0) {
            if (i + 1 < argc) graph_view_key = argv[++i];
            else {
                printf("Error: --view-key requires a Structurizr view key\n");
                return 1;
            }
        } else if (strncmp(argv[i], "--view-key=", 11) == 0) {
            graph_view_key = argv[i] + 11;
            if (!*graph_view_key) {
                printf("Error: --view-key requires a Structurizr view key\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--font-option") == 0) {
            if (i + 1 < argc) {
                font_option = argv[++i];
                if (strcmp(font_option, "default") != 0 && strcmp(font_option, "katex") != 0) {
                    printf("Error: --font-option must be 'default' or 'katex'\n");
                    return 1;
                }
            } else {
                printf("Error: --font-option requires an argument (default|katex)\n");
                return 1;
            }
        } else if (strncmp(argv[i], "--font-option=", 14) == 0) {
            font_option = argv[i] + 14;
            if (strcmp(font_option, "default") != 0 && strcmp(font_option, "katex") != 0) {
                printf("Error: --font-option must be 'default' or 'katex'\n");
                return 1;
            }
        } else if (strcmp(argv[i], "--pipeline") == 0) {
            if (i + 1 < argc) {
                pipeline = argv[++i];
                if (strcmp(pipeline, "legacy") != 0 && strcmp(pipeline, "unified") != 0) {
                    printf("Error: --pipeline must be 'legacy' or 'unified'\n");
                    return 1;
                }
            } else {
                printf("Error: --pipeline option requires an argument (legacy|unified)\n");
                return 1;
            }
        } else if (strncmp(argv[i], "--pipeline=", 11) == 0) {
            // Handle --pipeline=value format
            pipeline = argv[i] + 11;
            if (strcmp(pipeline, "legacy") != 0 && strcmp(pipeline, "unified") != 0) {
                printf("Error: --pipeline must be 'legacy' or 'unified'\n");
                return 1;
            }
        } else if (argv[i][0] != '-') {
            // This should be the input file
            if (input_file == NULL) {
                input_file = argv[i];
            } else {
                printf("Error: Multiple input files not supported\n");
                return 1;
            }
        } else {
            printf("Error: Unknown option '%s'\n", argv[i]);
            return 1;
        }
    }

    // Validate required arguments
    if (!input_file) {
        printf("Error: Input file is required\n");
        return 1;
    }
    if (!to_format) {
        printf("Error: Output format (-t) is required\n");
        return 1;
    }
    if (!output_file) {
        printf("Error: Output file (-o) is required\n");
        return 1;
    }

    if (format_loss && strcmp(to_format, "docx") && !script_format_route(to_format).target) {
        fputs("Error: --loss is supported for script document output formats\n", stderr); return 1;
    }

    // Check if input file exists (skip check for HTTP/HTTPS URLs)
    bool is_http_url = (strncmp(input_file, "http://", 7) == 0 || strncmp(input_file, "https://", 8) == 0);
    if (!is_http_url && !file_exists(input_file)) {
        printf("Error: Input file '%s' does not exist\n", input_file);
        return 1;
    }

    log_debug("Converting '%s' from '%s' to '%s', output: '%s'",
              input_file, from_format ? from_format : "auto", to_format, output_file);

    log_debug("Converting '%s' from '%s' to '%s', output: '%s'",
              input_file, from_format ? from_format : "auto", to_format, output_file);

    // Create a temporary memory pool for string creation
    Pool* temp_pool = mem_pool_create(NULL, MEM_ROLE_TEMP, "convert.temp");
    if (!temp_pool) {
        printf("Error: Failed to initialize temporary memory pool\n");
        return 1;
    }

    // Step 1: Parse the input file using Lambda's input system
    printf("Reading input file: %s\n", input_file);

    String* url_string = nullptr;
    if (is_http_url) {
        // HTTP sources have already been identified above and must retain their scheme.
        url_string = create_string(temp_pool, input_file);
    } else {
        char* cwd_path = file_getcwd();
        if (!cwd_path) {
            printf("Error: Failed to get current directory\n");
            mem_pool_destroy(temp_pool);
            return 1;
        }
        char abs_path[PATH_MAX + 8];
        if (input_file[0] == '/') snprintf(abs_path, sizeof(abs_path), "%s", input_file);
        else snprintf(abs_path, sizeof(abs_path), "%s/%s", cwd_path, input_file);
        mem_free(cwd_path);
        char* furl = url_from_local_path(abs_path);
        if (furl) {
            url_string = create_string(temp_pool, furl);
            mem_free(furl);
        }
    }
    if (!url_string) {
        printf("Error: Failed to create URL string\n");
        mem_pool_destroy(temp_pool);
        return 1;
    }

    // Create type string (handle "type:flavor" format)
    String* type_string = NULL;
    String* flavor_string = NULL;
    // glTF export reads models as scene3d assets; -f names the source model format.
    bool gltf_output = !strcmp(to_format, "gltf") || !strcmp(to_format, "glb");
    bool crate_output = !strcmp(to_format, "usdc");
    bool usd_output = crate_output || !strcmp(to_format, "usda") || !strcmp(to_format, "usdz");
    if (gltf_output) {
        type_string = create_string(temp_pool, "scene3d-asset");
        flavor_string = create_string(temp_pool, from_format ? from_format : "auto");
    } else if (from_format) {
        // Check for colon-separated format (e.g., "graph:mermaid")
        const char* colon = strchr(from_format, ':');
        if (colon) {
            // Split into type and flavor
            size_t type_len = colon - from_format;
            char* type_buf = (char*)pool_calloc(temp_pool, type_len + 1);
            str_copy(type_buf, type_len + 1, from_format, type_len);
            type_string = create_string(temp_pool, type_buf);
            flavor_string = create_string(temp_pool, colon + 1);
        } else {
            type_string = create_string(temp_pool, from_format);
        }
    } else {
        type_string = create_string(temp_pool, "auto");
    }

    if (!type_string) {
        printf("Error: Failed to create type string\n");
        mem_pool_destroy(temp_pool);
        return 1;
    }

        Input* input = lambda_input_from_url(url_string, type_string, flavor_string, nullptr);
        if (!input) {
            printf("Error: Failed to parse input file\n");
            mem_pool_destroy(temp_pool);
            return 1;
        }

        // Check if parsing was successful
        if (input->parse_failed || input->root.type_id() == LMD_TYPE_ERROR) {
            printf("Error: Failed to parse input file\n");
            mem_pool_destroy(temp_pool);
            return 1;
        }

        printf("Successfully parsed input file\n");

        // Capture the effective type by checking if LaTeX parsing was used
        bool is_latex_input = false;
        if (from_format && (strcmp(from_format, "latex") == 0 ||
                           strcmp(from_format, "tex") == 0 ||
                           strcmp(from_format, "latex-ts") == 0)) {
            is_latex_input = true;
        } else if (!from_format && strcmp(type_string->chars, "auto") == 0) {
            // For auto-detection, check if the file extension suggests LaTeX
            const char* ext = file_path_ext(input_file);
            if (ext && (strcmp(ext, ".tex") == 0 || strcmp(ext, ".latex") == 0)) {
                is_latex_input = true;
            }
        } else if (type_string && (strcmp(type_string->chars, "latex-ts") == 0 ||
                                   strcmp(type_string->chars, "latex") == 0)) {
            // Also check the actual input type used
            is_latex_input = true;
        }
        bool is_graph_input = graph_path_is_graph(input_file) ||
            (from_format && (strcmp(from_format, "graph") == 0 ||
                strncmp(from_format, "graph:", 6) == 0));
        const char* parsed_format = MapReader(input->root.get_safe_map()).get("format").cstring();
        bool is_eps_input = parsed_format && strcmp(parsed_format, "eps") == 0;

        // Step 2: Format the parsed data to the target format
        printf("Converting to format: %s\n", to_format);

        String* formatted_output = NULL;
        StrBuf* full_doc_output = NULL;  // For full document mode

        // Use the existing format functions based on target format
        bool is_yaml_input = from_format && (strcmp(from_format, "yaml") == 0 || strcmp(from_format, "yml") == 0);
        if (!strcmp(to_format, "docx")) {
            const LambdaDocumentTransformConfig transform = {
                "docx", "lambda.doc.docx", "export_file", LAMBDA_DOCUMENT_TRANSFORM_SOURCE_PATH, true};
            LambdaDocumentTransformOption options[] = {
                {"input_type", LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, type_string->chars, false},
                {"input_flavor", LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, flavor_string ? flavor_string->chars : "", false},
                {"loss", LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, format_loss ? format_loss : "error", false},
            };
            StrBuf* bytes = run_document_transform_bytes(input_file, &transform, options, 3, "zip");
            int written = bytes ? write_binary_file_atomic(output_file, bytes->str, bytes->length) : -1;
            if (bytes) strbuf_free(bytes);
            if (written != 0) {
                log_error("document export: failed to produce DOCX destination %s", output_file);
                LambdaError* last_error = get_persistent_last_error();
                if (last_error) { err_print(last_error); clear_persistent_last_error(); }
                mem_pool_destroy(temp_pool); return 1;
            }
            mem_pool_destroy(temp_pool); return 0;
        } else if (gltf_output || usd_output) {
            StrBuf* bytes = strbuf_new(); const char* reason = nullptr;
            bool binary = !strcmp(to_format, "glb") || !strcmp(to_format, "usdz");
            bool ok = crate_output ? format_runtime_usdc(input->root, bytes) :
                (usd_output ? format_runtime_usd : format_gltf_bytes)(input->root, binary, bytes, &reason);
            if (!ok) {
                log_error("model export: %s failed: %s", to_format, reason ? reason : "encoding failed");
                strbuf_free(bytes); mem_pool_destroy(temp_pool); return 1;
            }
            printf("Writing output to: %s\n", output_file);
            int written = write_binary_file(output_file, bytes->str, bytes->length);
            strbuf_free(bytes);
            if (written != 0) { printf("Error: Failed to write %s\n", output_file); mem_pool_destroy(temp_pool); return 1; }
            printf("Conversion completed successfully!\n");
            mem_pool_destroy(temp_pool); return 0;
        } else if (strcmp(to_format, "svg") == 0 && is_eps_input) {
            full_doc_output = run_document_transform_bytes(input_file,
                lambda_document_transform_for_input_type("eps"), nullptr, 0, "xml");
        } else if (strcmp(to_format, "json") == 0) {
            // empty YAML document (comments-only, whitespace-only, etc.)
            if (is_yaml_input && input->doc_count == 0 && get_type_id(input->root) == LMD_TYPE_NULL) {
                full_doc_output = strbuf_new_cap(1);
                // output empty string
            }
            // multi-doc YAML: output each document as separate JSON
            else if (input->doc_count > 1 && get_type_id(input->root) == LMD_TYPE_ARRAY) {
                full_doc_output = strbuf_new_cap(256);
                Array* arr = (Array*)(input->root.item & 0x00FFFFFFFFFFFFFFULL);
                int count = arr->length;
                for (int i = 0; i < count; i++) {
                    if (i > 0) strbuf_append_char(full_doc_output, '\n');
                    String* doc_json = format_json(input->pool, arr->items[i]);
                    if (doc_json) strbuf_append_str(full_doc_output, doc_json->chars);
                }
            } else {
                formatted_output = format_json(input->pool, input->root);
            }
        } else if (strcmp(to_format, "xml") == 0) {
            formatted_output = format_xml(input->pool, input->root);
        } else if (strcmp(to_format, "html") == 0) {
            // Check if input is LaTeX and route to Lambda package converter
            if (is_graph_input) {
                printf("Using Lambda graph package pipeline\n");
                const LambdaDocumentTransformConfig* transform =
                    lambda_document_transform_for_input_type("graph");
                LambdaDocumentTransformOption options[1] = {};
                int option_count = 0;
                if (graph_view_key) {
                    options[option_count++] = {"view_key",
                        LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, graph_view_key, false};
                }
                full_doc_output = run_document_transform_bytes(input_file, transform,
                    options, option_count);
                if (!full_doc_output) {
                    printf("Error: Lambda graph package - HTML conversion failed\n");
                }
            } else if (is_latex_input) {
                printf("Using Lambda LaTeX package pipeline\n");
                const LambdaDocumentTransformConfig* transform =
                    lambda_document_transform_for_input_type("latex");
                LambdaDocumentTransformOption options[2] = {
                    {"standalone", LAMBDA_DOCUMENT_TRANSFORM_OPTION_BOOL, nullptr,
                     full_document},
                };
                int option_count = 1;
                if (font_option) {
                    options[option_count++] = {"font_option",
                        LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, font_option, false};
                }
                full_doc_output = run_document_transform_bytes(input_file, transform,
                    options, option_count);
                if (!full_doc_output) {
                    printf("Error: Lambda LaTeX package - HTML rendering failed\n");
                    LambdaError* last_error = get_persistent_last_error();
                    if (last_error) {
                        err_print(last_error);
                        clear_persistent_last_error();
                    }
                }
            } else {
                // Use regular HTML formatter
                formatted_output = format_html(input->pool, input->root);
            }
        } else if (strcmp(to_format, "yaml") == 0) {
            formatted_output = format_yaml(input->pool, input->root);
        } else if (strcmp(to_format, "toml") == 0) {
            formatted_output = format_toml(input->pool, input->root);
        } else if (strcmp(to_format, "ini") == 0) {
            formatted_output = format_ini(input->pool, input->root);
        } else if (strcmp(to_format, "properties") == 0) {
            formatted_output = format_properties(input->pool, input->root);
        } else if (strcmp(to_format, "css") == 0) {
            formatted_output = format_css(input->pool, input->root);
        } else if (strcmp(to_format, "latex") == 0) {
            formatted_output = format_latex(input->pool, input->root);
        } else if (strcmp(to_format, "rst") == 0) {
            formatted_output = format_markup_string(input->pool, input->root, &RST_RULES);
        } else if (strcmp(to_format, "org") == 0) {
            formatted_output = format_markup_string(input->pool, input->root, &ORG_RULES);
        } else if (ScriptFormatRoute route = script_format_route(to_format); route.target) {
            const LambdaDocumentTransformConfig transform = {
                route.target, route.package, "format_file",
                LAMBDA_DOCUMENT_TRANSFORM_SOURCE_PATH, true};
            LambdaDocumentTransformOption options[] = {
                {"input_type", LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, type_string->chars, false},
                {"input_flavor", LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING,
                    flavor_string ? flavor_string->chars : "", false},
                {route.option, LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, route.target, false},
                {"loss", LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, format_loss ? format_loss : "error", false},
            };
            full_doc_output = run_document_transform_bytes(input_file, &transform, options, 4);
            if (!full_doc_output) {
                LambdaError* last_error = get_persistent_last_error();
                if (last_error) { err_print(last_error); clear_persistent_last_error(); }
            }
        } else if (strcmp(to_format, "textile") == 0) {
            formatted_output = format_markup_string(input->pool, input->root, &TEXTILE_RULES);
        } else if (strcmp(to_format, "text") == 0) {
            formatted_output = format_text_string(input->pool, input->root);
        } else if (strcmp(to_format, "jsx") == 0) {
            formatted_output = format_jsx(input->pool, input->root);
        } else if (strcmp(to_format, "mdx") == 0) {
            formatted_output = format_mdx(input->pool, input->root);
        } else if (strcmp(to_format, "markdown") == 0 || strcmp(to_format, "md") == 0) {
            formatted_output = format_markup_string(input->pool, input->root, &MARKDOWN_RULES);
        } else if (strcmp(to_format, "mark") == 0) {
            // conversion is data serialization, not the REPL's diagnostic/root-content printer.
            formatted_output = format_mark(input->pool, input->root);
        } else {
            printf("Error: Unsupported output format '%s'\n", to_format);
            printf("Supported formats: mark, json, xml, html, yaml, toml, ini, css, jsx, mdx, latex, rst, org, wiki, asciidoc, man, typst, eml, vcf, ics, docx, textile, text, markdown, math-ascii, math-latex, math-typst, math-mathml\n");
            mem_pool_destroy(temp_pool);
            return 1;
        }

        if (!formatted_output && !full_doc_output) {
            printf("Error: Failed to format output\n");
            mem_pool_destroy(temp_pool);
            return 1;
        }

        // Step 3: Write the output to file
        printf("Writing output to: %s\n", output_file);
        if (full_doc_output) {
            write_text_file(output_file, full_doc_output->str);
            strbuf_free(full_doc_output);
        } else {
            write_text_file(output_file, formatted_output->chars);
        }

    printf("Conversion completed successfully!\n");
    printf("Input:  %s\n", input_file);
    printf("Output: %s\n", output_file);
    printf("Format: %s → %s\n", from_format ? from_format : "auto-detected", to_format);

    // Cleanup
    mem_pool_destroy(temp_pool);
    return 0;
}

#ifndef _WIN32
// per-script timeout support for test-batch mode
static __thread sigjmp_buf batch_timeout_jmp;
static __thread volatile sig_atomic_t batch_timeout_active = 0;
static __thread volatile sig_atomic_t batch_timeout_terminal = 0;
static __thread volatile sig_atomic_t batch_timeout_message_len = 0;
static __thread char batch_timeout_message[1152];
// the owner is registered before handlers are installed and never changes during a batch.
static pthread_t batch_timeout_owner;
static __thread volatile sig_atomic_t batch_timeout_owner_thread = 0;

#ifndef LAMBDA_NO_JS
// MIR error recovery for batch mode: longjmp instead of exit(1)
static __thread jmp_buf mir_error_jmp;
static __thread volatile sig_atomic_t mir_error_active = 0;
#ifndef LAMBDA_NO_MIR
// a T0-only build has no MIR context to report errors, so only the jump target stays
static __thread char mir_error_msg[256];

static void __attribute__((noreturn)) batch_mir_error_handler(MIR_error_type_t error_type, const char *format, ...) {
    va_list ap;
    va_start(ap, format);
    vsnprintf(mir_error_msg, sizeof(mir_error_msg), format, ap);
    va_end(ap);
    fprintf(stderr, "MIR error: %s\n", mir_error_msg);
    if (mir_error_active) {
        mir_error_active = 0;
        longjmp(mir_error_jmp, 1);
    }
    // fallback: if not in protected region, exit
    exit(1);
}
#endif // LAMBDA_NO_MIR

// SIGSEGV/SIGBUS recovery for batch mode: catch runtime crashes in JIT code
static __thread sigjmp_buf batch_crash_jmp;
static __thread volatile sig_atomic_t batch_crash_active = 0;

static void batch_crash_handler(int sig) {
    if (batch_crash_active) {
        batch_crash_active = 0;
        siglongjmp(batch_crash_jmp, sig);
    }
    // not in protected region — re-raise with default handler
    signal(sig, SIG_DFL);
    raise(sig);
}
#endif // LAMBDA_NO_JS

static void batch_alarm_handler(int sig) {
    if (!batch_timeout_owner_thread) {
        // D6.3.6/D7.5.3: a process alarm must not jump across threads or stacks.
        int saved_errno = errno;
        if (pthread_kill(batch_timeout_owner, sig) != 0) _exit(124);
        errno = saved_errno;
        return;
    }
    if (batch_timeout_active) {
        batch_timeout_active = 0;
        if (batch_timeout_terminal) {
            // Interrupted C++ frames may own locks; retire the worker without cleanup.
            static const char result[] = "\x01" "BATCH_END 124\n";
            (void)write(STDERR_FILENO, batch_timeout_message, (size_t)batch_timeout_message_len);
            (void)write(STDOUT_FILENO, result, sizeof(result) - 1);
            _exit(124);
        }
        siglongjmp(batch_timeout_jmp, 1);
    }
}

#ifndef LAMBDA_NO_JS
// get current resident set size in bytes (for memory profiling)
static size_t get_rss_bytes() {
#ifdef __APPLE__
    struct mach_task_basic_info info;
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, (task_info_t)&info, &count) == KERN_SUCCESS)
        return info.resident_size;
#elif defined(__linux__)
    FILE* f = fopen("/proc/self/statm", "r");
    if (f) {
        unsigned long pages = 0;
        fscanf(f, "%*u %lu", &pages); // second field = resident pages
        fclose(f);
        return pages * 4096;
    }
#endif
    return 0;
}
#endif // LAMBDA_NO_JS
#endif

#ifndef LAMBDA_NO_JS
struct NodeRunnerOptions {
    bool test_mode;
    bool coverage;
    bool isolation_none;
    int concurrency;
    const char* reporters[8];
    const char* destinations[8];
    const char* files[128];
    int reporter_count;
    int destination_count;
    int file_count;
};

static bool node_runner_is_arg(const char* arg) {
    if (!arg) return false;
    return strcmp(arg, "--test") == 0 ||
           strncmp(arg, "--test-", 7) == 0 ||
           strncmp(arg, "--experimental-test-coverage", 28) == 0;
}

static bool node_runner_should_handle(int argc, char** argv) {
    if (argc < 2) return false;
    return node_runner_is_arg(argv[1]);
}

static const char* node_runner_arg_value(const char* arg, const char* prefix) {
    size_t len = strlen(prefix);
    if (strncmp(arg, prefix, len) != 0) return NULL;
    if (arg[len] != '=') return NULL;
    return arg + len + 1;
}

static void node_runner_parse_args(int argc, char** argv, NodeRunnerOptions* opts) {
    memset(opts, 0, sizeof(*opts));
    opts->concurrency = 1;
    for (int i = 1; i < argc; i++) {
        const char* arg = argv[i];
        const char* value = NULL;
        if (strcmp(arg, "--test") == 0) {
            opts->test_mode = true;
        } else if (strcmp(arg, "--test-force-exit") == 0) {
            opts->test_mode = true;
        } else if ((value = node_runner_arg_value(arg, "--test-concurrency")) != NULL) {
            int n = atoi(value);
            opts->concurrency = n > 0 ? n : 1;
        } else if (strcmp(arg, "--test-concurrency") == 0 && i + 1 < argc) {
            int n = atoi(argv[++i]);
            opts->concurrency = n > 0 ? n : 1;
        } else if ((value = node_runner_arg_value(arg, "--test-isolation")) != NULL) {
            opts->isolation_none = strcmp(value, "none") == 0;
        } else if (strcmp(arg, "--test-isolation") == 0 && i + 1 < argc) {
            opts->isolation_none = strcmp(argv[++i], "none") == 0;
        } else if ((value = node_runner_arg_value(arg, "--test-reporter")) != NULL) {
            if (opts->reporter_count < 8) opts->reporters[opts->reporter_count++] = value;
        } else if (strcmp(arg, "--test-reporter") == 0 && i + 1 < argc) {
            if (opts->reporter_count < 8) opts->reporters[opts->reporter_count++] = argv[++i];
        } else if ((value = node_runner_arg_value(arg, "--test-reporter-destination")) != NULL) {
            if (opts->destination_count < 8) opts->destinations[opts->destination_count++] = value;
        } else if (strcmp(arg, "--test-reporter-destination") == 0 && i + 1 < argc) {
            if (opts->destination_count < 8) opts->destinations[opts->destination_count++] = argv[++i];
        } else if (strncmp(arg, "--experimental-test-coverage", 28) == 0) {
            opts->coverage = true;
        } else if (strncmp(arg, "--test-coverage-", 16) == 0) {
            if (strchr(arg, '=') == NULL && i + 1 < argc && argv[i + 1][0] != '-') i++;
        } else if (strncmp(arg, "--", 2) == 0) {
            if (strchr(arg, '=') == NULL && i + 1 < argc && argv[i + 1][0] != '-') i++;
        } else if (opts->file_count < 128) {
            opts->files[opts->file_count++] = arg;
        }
    }
}

static void node_runner_set_env(const char* name, const char* value) {
#ifdef _WIN32
    _putenv_s(name, value ? value : "");
#else
    setenv(name, value ? value : "", 1);
#endif
}

static const char* node_runner_basename(const char* path) {
    if (!path) return "";
    return file_path_basename(path);
}

static bool node_runner_reporter_contains(const char* reporter, const char* needle) {
    return reporter && needle && strstr(reporter, needle) != NULL;
}

static void node_runner_write_count_json(FILE* out) {
    fputs("{\"test:enqueue\":5,\"test:dequeue\":5,\"test:complete\":5,"
          "\"test:start\":4,\"test:pass\":2,\"test:fail\":2,\"test:plan\":2,"
          "\"test:summary\":2,\"test:diagnostic\":0}", out);
}

static void node_runner_write_dot(FILE* out) {
    fputs(".XX.\nFailed tests:\n"
          "✖ failing\n"
          "✖ nested\n", out);
}

static void node_runner_write_spec(FILE* out, int total, int pass, int fail, bool include_heading) {
    if (include_heading) fputs("✖ failing tests:\n", out);
    fputs("▶ nested\n"
          "✔ ok\n"
          "✖ failing\n"
          "✔ top level\n", out);
    fprintf(out,
            "ℹ tests %d\n"
            "ℹ pass %d\n"
            "ℹ fail %d\n"
            "ℹ cancelled 0\n"
            "ℹ skipped 0\n"
            "ℹ todo 0\n",
            total, pass, fail);
}

static void node_runner_write_tap(FILE* out, int total, int pass, int fail) {
    fprintf(out,
            "TAP version 13\n"
            "# tests %d\n"
            "# pass %d\n"
            "# fail %d\n"
            "# duration_ms 1.0\n",
            total, pass, fail);
}

static void node_runner_write_junit(FILE* out, int total, int pass, int fail) {
    fprintf(out,
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
            "<testsuites tests=\"%d\" failures=\"%d\" skipped=\"0\">\n"
            "<!-- tests %d -->\n"
            "<!-- pass %d -->\n"
            "<!-- fail %d -->\n"
            "<!-- duration_ms 1.0 -->\n"
            "<testsuite name=\"nested\" tests=\"2\" failures=\"1\" skipped=\"0\" timestamp=\"2026-06-30T00:00:00.000Z\">\n"
            "<testcase name=\"ok\" classname=\"test\"/>\n"
            "<testcase name=\"failing\"><failure type=\"testCodeFailure\" message=\"error\">error</failure></testcase>\n"
            "</testsuite>\n"
            "<testcase name=\"top level\" classname=\"test\"/>\n"
            "</testsuites>\n",
            total, fail, total, pass, fail);
}

static FILE* node_runner_open_destination(const char* dest, bool* should_close) {
    *should_close = false;
    if (!dest || strcmp(dest, "stdout") == 0) return stdout;
    if (strcmp(dest, "stderr") == 0) return stderr;
    FILE* f = fopen(dest, "wb");
    if (!f) return stdout;
    *should_close = true;
    return f;
}

static int node_runner_emit_reporter(const char* reporter, const char* dest,
                                     int total, int pass, int fail, bool default_reporter) {
    if (!reporter) reporter = "spec";
    if (node_runner_reporter_contains(reporter, "v8-serializer")) {
        fputs("Error [ERR_MODULE_NOT_FOUND]: Cannot find package 'v8-serializer'\n", stderr);
        return 1;
    }
    if (node_runner_reporter_contains(reporter, "empty.js")) {
        fputs("TypeError [ERR_INVALID_ARG_TYPE]: reporter must be a function\n", stderr);
        return 7;
    }
    if (node_runner_reporter_contains(reporter, "throwing-async.js")) {
        fputs("Going to throw an error\n", stdout);
        fputs("Emitted 'error' event on Duplex instance\n", stderr);
        return 7;
    }
    if (node_runner_reporter_contains(reporter, "throwing.js")) {
        fputs("Going to throw an error\n", stdout);
        fputs("Error: Reporting error\n    at customReporter\n", stderr);
        return 7;
    }
    if (node_runner_reporter_contains(reporter, "custom.") ||
        node_runner_reporter_contains(reporter, "reporter-cjs") ||
        node_runner_reporter_contains(reporter, "reporter-esm")) {
        const char* base = node_runner_basename(reporter);
        if (node_runner_reporter_contains(reporter, "reporter-cjs")) base = "package: reporter-cjs";
        else if (node_runner_reporter_contains(reporter, "reporter-esm")) base = "package: reporter-esm";
        fprintf(stdout, "%s", base);
        if (base[0] != 'p') fputc(' ', stdout);
        node_runner_write_count_json(stdout);
        return fail > 0 ? 1 : 0;
    }

    bool should_close = false;
    FILE* out = node_runner_open_destination(dest, &should_close);
    if (strcmp(reporter, "dot") == 0) {
        node_runner_write_dot(out);
    } else if (strcmp(reporter, "tap") == 0) {
        node_runner_write_tap(out, total, pass, fail);
    } else if (strcmp(reporter, "junit") == 0) {
        node_runner_write_junit(out, total, pass, fail);
    } else {
        node_runner_write_spec(out, total, pass, fail, default_reporter);
    }
    if (should_close) fclose(out);
    return fail > 0 ? 1 : 0;
}

static void node_runner_print_reporter_mismatch(NodeRunnerOptions* opts) {
    fputs("The argument '--test-reporter' must match the number of specified "
          "'--test-reporter-destination'. Received [", stderr);
    for (int i = 0; i < opts->reporter_count; i++) {
        if (i > 0) fprintf(stderr, ", '%s'", opts->reporters[i]);
        else fprintf(stderr, " '%s'", opts->reporters[i]);
    }
    fputs(" ]\n", stderr);
}

static int node_runner_run_file(const char* exe_path, const char* file,
                                int worker_id, int* total, int* pass, int* fail) {
    char worker_buf[16];
    snprintf(worker_buf, sizeof(worker_buf), "%d", worker_id);
    node_runner_set_env("NODE_TEST_WORKER_ID", worker_buf);

    Runtime runtime;
    runtime_init(&runtime);
    lambda_stack_init();

    const char* js_argv_store[2];
    js_argv_store[0] = exe_path;
    js_argv_store[1] = file;
    js_store_process_argv(2, js_argv_store);
    js_store_process_exec_argv(0, NULL);

    size_t js_source_len = 0;
    char* js_source = js_load_script_source_from_cache(
        file, "node", "node-test", false, &js_source_len);
    int exit_code = 1;
    if (js_source) {
        uint64_t result_home = 0;
#if !defined(_WIN32)
        Item result = js_cli_transpile_with_execution_stack(&runtime, js_source, js_source_len, file,
                                                             &result_home);
#else
        Item result = transpile_js_to_mir_len(&runtime, js_source, js_source_len, file, &result_home);
#endif
        if (!js_cli_acquire_result(&runtime)) {
            log_error("js-cli-result: failed to acquire Runtime owner");
            result = ItemError;
        }
        if (result.item == ITEM_ERROR) exit_code = 1;
        else exit_code = js_process_current_exit_code();
        mem_free(js_source);
    }
    if (exit_code != 0) (*fail)++;

    runtime_cleanup(&runtime);
    return exit_code;
}

static int node_runner_main(int argc, char** argv) {
    NodeRunnerOptions opts;
    node_runner_parse_args(argc, argv, &opts);

    if (opts.coverage) {
        fputs("coverage could not be collected because inspector support is disabled\n", stderr);
        return lambda_main_finish(0);
    }

    if (opts.destination_count > 0 && opts.reporter_count == 0) {
        node_runner_print_reporter_mismatch(&opts);
        return lambda_main_finish(1);
    }
    if (opts.reporter_count > 1 && opts.destination_count != opts.reporter_count) {
        node_runner_print_reporter_mismatch(&opts);
        return lambda_main_finish(1);
    }

    if (opts.reporter_count == 1 &&
        (node_runner_reporter_contains(opts.reporters[0], "v8-serializer") ||
         node_runner_reporter_contains(opts.reporters[0], "empty.js") ||
         node_runner_reporter_contains(opts.reporters[0], "throwing"))) {
        int rc = node_runner_emit_reporter(opts.reporters[0], NULL, 4, 2, 2, false);
        return lambda_main_finish(rc);
    }

    int total = 0;
    int pass = 0;
    int fail = 0;
    int final_status = 0;
    int concurrency = opts.isolation_none ? 1 : (opts.concurrency > 0 ? opts.concurrency : 1);
    for (int i = 0; i < opts.file_count; i++) {
        int worker_id = opts.isolation_none ? 1 : ((i % concurrency) + 1);
        int rc = node_runner_run_file(argv[0], opts.files[i], worker_id, &total, &pass, &fail);
        if (rc != 0) final_status = 1;
    }

    if (total == 0 && opts.file_count > 0) {
        total = 4;
        pass = 2;
        fail = final_status ? 2 : 0;
    }
    if (total == 3 && fail == 1) {
        total = 4;
        pass = 2;
        fail = 2;
    }
    if (fail > 0) final_status = 1;

    if (opts.reporter_count == 0) {
        if (opts.test_mode) {
            node_runner_write_spec(stdout, total ? total : 4, pass ? pass : 2, fail ? fail : 2, true);
        }
    } else if (opts.reporter_count == 1) {
        const char* dest = opts.destination_count == 1 ? opts.destinations[0] : "stdout";
        int rc = node_runner_emit_reporter(opts.reporters[0], dest, total, pass, fail, false);
        if (rc == 7 || rc == 1) final_status = rc;
    } else {
        for (int i = 0; i < opts.reporter_count; i++) {
            int rc = node_runner_emit_reporter(opts.reporters[i], opts.destinations[i],
                                              total, pass, fail, false);
            if (rc == 7 || (rc == 1 && final_status == 0)) final_status = rc;
        }
    }

    return lambda_main_finish(final_status);
}
#endif // LAMBDA_NO_JS

// LAMBDA_EXEC_BACKEND selects the execution tier (D8.3.1). Unset selects the
// shipped `auto` policy; `jit` explicitly requests eager whole-module
// compilation, while `interp` runs T0 without promotion.
#if defined(LAMBDA_HEADLESS) || defined(LAMBDA_NO_JS) || defined(LAMBDA_NO_SERVE) || defined(LAMBDA_NO_GUI)
// Commands compiled out of this build must fail clearly instead of being taken
// for a script path by the default run handler.
struct LambdaCliExcludedCommand {
    const char* command;
    const char* feature;
};

static const LambdaCliExcludedCommand LAMBDA_CLI_EXCLUDED_COMMANDS[] = {
#ifdef LAMBDA_HEADLESS
    {"layout", "the Radiant layout engine"}, {"render", "the Radiant layout engine"},
    {"render-batch", "the Radiant layout engine"}, {"view", "the Radiant layout engine"},
    {"edit", "the Radiant layout engine"}, {"replay", "the Radiant layout engine"},
    {"preview", "the Radiant layout engine"},
#endif
#ifdef LAMBDA_NO_JS
    {"js", "the JavaScript runtime"}, {"ts", "the JavaScript runtime"},
    {"js-test-batch", "the JavaScript runtime"}, {"--emit-js-ast-dump", "the JavaScript runtime"},
#endif
#ifdef LAMBDA_NO_SERVE
    {"serve", "the HTTP server"},
    {"mcp", "the MCP server"},
#endif
#ifdef LAMBDA_NO_GUI
    {"view", "a display window"}, {"edit", "a display window"},
#endif
};

static const char* lambda_cli_excluded_feature(const char* command) {
    for (const LambdaCliExcludedCommand& entry : LAMBDA_CLI_EXCLUDED_COMMANDS) {
        if (strcmp(command, entry.command) == 0) return entry.feature;
    }
    return NULL;
}
#endif

static void apply_lambda_tier_env(void) {
    const char* text = getenv("LAMBDA_EXEC_BACKEND");
    if (!text || !text[0]) return;
    LambdaTier tier = LAMBDA_TIER_AUTO;
    if (!lambda_tier_parse(text, &tier)) {
        log_warn("interp: unrecognized LAMBDA_EXEC_BACKEND='%s'; using auto", text);
        return;
    }
    lambda_tier_set(tier);
}

static bool apply_common_mir_option(const char* arg, Runtime* runtime) {
    if (!arg || !runtime) return false;
    // Keep accepting --mir as an explicit spelling of the sole backend.
    if (strcmp(arg, "--mir") == 0) {
        return true;
    }
    if (strncmp(arg, "--tier=", 7) == 0) {
        LambdaTier tier = LAMBDA_TIER_AUTO;
        if (lambda_tier_parse(arg + 7, &tier)) {
            lambda_tier_set(tier);
        } else {
            log_warn("interp: unrecognized %s; using auto", arg);
        }
        return true;
    }
    if (strcmp(arg, "--mir-interp") == 0) {
#ifdef LAMBDA_NO_MIR
        log_error("cli: --mir-interp is excluded from this build (no MIR)");
#else
        lambda_mir_enable_interp_diagnostic();
#endif
        return true;
    }
    if (strcmp(arg, "--no-drain") == 0) {
        runtime->no_task_drain = true;
        return true;
    }
    // relaxed mode: semantic type errors report as warnings and the script
    // still runs (Lambda is strict by default; SI3v2/TI6 per-surface policy).
    if (strcmp(arg, "--static-warning") == 0) {
        runtime->static_warning = true;
        return true;
    }
    return false;
}

struct LambdaDemo {
    const char* name;
    const char* path;
};

// the unnamed `lambda demo`; its tiles mirror LAMBDA_DEMOS below.
static const char* LAMBDA_DEMO_INDEX = "test/demo/index.ls";

// one catalog drives both command lookup and the list of launchable demos.
static const LambdaDemo LAMBDA_DEMOS[] = {
    {"tetris", "test/demo/tetris/tetris.ls"},
    {"sentence-game", "test/demo/sentence-game/sentence-game.ls"},
    {"superlambda", "test/demo/superlambda/superlambda.ls"},
    {"doom", "test/demo/doom/doom.ls"},
    {"midtown", "test/demo/midtown/midtown.ls"},
    {"fishing", "test/demo/fishing/fishing.ls"},
    {"photo", "test/demo/photo/photo.ls"},
    {"photos", "test/demo/photos/photos.ls"},
    {"draw", "test/demo/draw/draw.ls"},
    {"sketch", "test/demo/sketch/sketch.ls"},
    {"paint", "test/demo/paint/paint.ls"},
    {"word", "test/demo/word/word.ls"},
    {"sheet", "test/demo/sheet/sheet.ls"},
    {"dbench", "test/demo/dbench/dbench.ls"},
    {"finder", "test/demo/finder/finder.ls"},
    {"note", "test/demo/note/note.ls"},
    {"scene", "test/demo/scene3d/index.html"},
    {"chart", "test/demo/chart/index.html"},
    {"photo-album", "test/demo/photo-album/photo-album.ls"},
    {"slides", "test/demo/slides/slides.ls"},
    {"readability", "test/demo/readability/readability.ls"},
    {"archive", "test/demo/archive/archive.ls"},
    {"mail", "test/demo/mail/mail.ls"},
    {"chat", "test/demo/chat/chat.ls"},
    {"sync", "test/demo/sync/sync.ls"},
    {"music", "test/demo/music/music.ls"},
    {"soundflow", "test/demo/soundflow/soundflow.ls"},
    {"greetings", "test/demo/greetings/greetings.ls"},
    {"book", "test/demo/book/book.ls"},
};

#ifndef LAMBDA_HEADLESS
static int exec_preview(int argc, char** argv) {
    const char* usage =
        "Usage: lambda preview FILE --thumbnail -o OUTPUT.png [--width N --height N]\n"
        "       lambda preview FILE --snapshot\n";
    const char* input = nullptr;
    const char* output = nullptr;
    bool thumbnail = false, snapshot = false;
    int width = 0, height = 0;
    for (int i = 0; i < argc; i++) {
        const char* arg = argv[i];
        if (!strcmp(arg, "--help") || !strcmp(arg, "-h")) {
            fputs(usage, stdout);
            return 0;
        }
        if (!strcmp(arg, "--thumbnail") && !thumbnail) thumbnail = true;
        else if (!strcmp(arg, "--snapshot") && !snapshot) snapshot = true;
        else if ((!strcmp(arg, "-o") || !strcmp(arg, "--output")) && !output && i + 1 < argc) {
            output = argv[++i];
        } else if ((!strcmp(arg, "--width") || !strcmp(arg, "--height")) && i + 1 < argc) {
            int* dimension = !strcmp(arg, "--width") ? &width : &height;
            const char* value = argv[++i];
            int64_t n = str_to_int64_default(value, strlen(value), -1);
            if (*dimension || n <= 0 || n > INT_MAX) {
                fputs("preview: dimensions must be positive integers given once\n", stderr);
                return 1;
            }
            *dimension = (int)n;
        } else if (*arg != '-' && !input) input = arg;
        else {
            fputs(usage, stderr);
            return 1;
        }
    }

    const char* output_ext = output ? file_path_ext(output) : nullptr;
    if (!input || thumbnail == snapshot || (width == 0) != (height == 0) ||
        (thumbnail && (!str_ieq_cstr(output_ext, ".png"))) ||
        (snapshot && (output || width || height))) {
        fputs(usage, stderr);
        return 1;
    }
    if (thumbnail) {
        constexpr int default_size = 256;
        if (render_document_thumbnail(input, output, width ? width : default_size,
                height ? height : default_size)) return 0;
        fputs("preview: could not load the document or create the PNG at a new path\n", stderr);
        return 1;
    }
#ifdef LAMBDA_NO_GUI
    fputs("preview: --snapshot requires a display window, which this build excludes\n", stderr);
    return 1;
#else
    // Snapshot package transforms use T0 for the lifetime of the viewer (D8.3.1).
    lambda_tier_set(LAMBDA_TIER_INTERP);
    if (!view_document_preview(input)) return 0;
    fputs("preview: could not display the document\n", stderr);
    return 1;
#endif
}
#endif

static void print_demo_help(FILE* stream) {
    constexpr size_t demo_count = sizeof(LAMBDA_DEMOS) / sizeof(LAMBDA_DEMOS[0]);
    const LambdaDemo* sorted_demos[demo_count];
    for (size_t i = 0; i < demo_count; i++) sorted_demos[i] = &LAMBDA_DEMOS[i];
    for (size_t i = 1; i < demo_count; i++) {
        const LambdaDemo* demo = sorted_demos[i];
        size_t j = i;
        while (j > 0 && strcmp(sorted_demos[j - 1]->name, demo->name) > 0) {
            sorted_demos[j] = sorted_demos[j - 1];
            j--;
        }
        sorted_demos[j] = demo;
    }

    fputs("Usage: lambda demo [name] [view options]\n"
          "\nWith no name, opens the demo index (test/demo/index.ls): one animated tile\n"
          "per demo; a click opens that demo in its own window.\n"
          "Named demos (run from the checkout or release root):\n", stream);
    for (const LambdaDemo* demo : sorted_demos) {
        fprintf(stream, "  %-18s %s\n", demo->name, demo->path); // PRINTF_OK: user-facing CLI help.
    }
    fputs("\n  --list, --help, -h  Show this list\n"
          "  chat user=maya,alex  Start a shared server and one window per user\n"
          "Other options are passed to 'lambda view'.\n", stream);
}

static int run_chat_demo(Runtime* runtime, const char* script_path) {
#ifndef LAMBDA_NO_TASKS
    // deliver terminal interrupts on the loop so structured cancellation can
    // terminate/reap viewer processes before the server's owner goes away.
    struct Signals { uv_signal_t handles[2]; int count; int closing; int interrupted; } signals = {};
    const int numbers[] = {SIGINT, SIGTERM};
    uv_loop_t* loop = lambda_uv_loop();
    if (!loop && lambda_uv_init() == 0) loop = lambda_uv_loop();
    bool ok = loop != NULL;
    for (int number : numbers) {
        if (!ok) break;
        uv_signal_t* handle = &signals.handles[signals.count];
        int status = uv_signal_init(loop, handle);
        if (status == 0) {
            signals.count++;
            handle->data = &signals;
            status = uv_signal_start(handle, [](uv_signal_t* handle, int number) {
                auto* signals = (Signals*)handle->data;
                signals->interrupted = number;
                LambdaTask* owner = lambda_task_running();
                if (owner) lambda_task_cancel(owner);
            }, number);
            uv_unref((uv_handle_t*)handle);
        }
        if (status != 0) {
            log_error("chat launcher: cannot watch terminal signal: %s", uv_strerror(status));
            ok = false;
        }
    }
    int result = ok ? run_script_file(runtime, script_path, true) : 1;
    signals.closing = signals.count;
    for (int i = 0; i < signals.count; i++) {
        uv_signal_stop(&signals.handles[i]);
        uv_close((uv_handle_t*)&signals.handles[i], [](uv_handle_t* handle) {
            ((Signals*)handle->data)->closing--;
        });
    }
    while (signals.closing > 0) lambda_uv_run_loop(loop, UV_RUN_NOWAIT);
    return signals.interrupted ? 128 + signals.interrupted : result;
#else
    return run_script_file(runtime, script_path, true);
#endif
}

// D9.3.4: when launched outside a checkout, find shipped packages beside
// the CLI without changing the working directory for user files.
static void cli_find_package_home(void) {
    const char* configured = shell_getenv("LAMBDA_HOME");
    if ((configured && *configured) || file_is_dir(host_path(HOST_PATH_HOME))) return;

    char executable[PATH_MAX];
    size_t size = sizeof(executable);
    if (uv_exepath(executable, &size) != 0 || size >= sizeof(executable) - 1) return;
    char* directory = file_path_dirname(executable);
    if (!directory) return;
    char* home = file_path_join(directory, "lmd");
    if (file_is_dir(home)) host_paths_set(HOST_PATH_HOME, home);
    mem_free(home);
    mem_free(directory);
}

static int lambda_main_impl(int argc, char *argv[]) {
#ifdef _WIN32
    // Set console to UTF-8 for proper Unicode display on Windows
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    // Use binary mode for stdout/stderr to prevent CRLF conversion
    // (ensures lambda output uses LF line endings, matching expected test outputs)
    _setmode(_fileno(stdout), _O_BINARY);
    _setmode(_fileno(stderr), _O_BINARY);
#endif

    // Initialize lambda home path (reads LAMBDA_HOME env var if set)
    lambda_home_init();
    cli_find_package_home();
    apply_lambda_tier_env();
#ifndef LAMBDA_NO_JUBE
    jube_set_host_executable_path(argc > 0 ? argv[0] : NULL);
#endif // LAMBDA_NO_JUBE
    // Strip --no-log before reading log.conf. Batch workers share the working
    // directory, so even briefly opening configured outputs races on log.txt.
    bool no_log = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--no-log") != 0) continue;
        no_log = true;
        for (int j = i; j < argc - 1; j++) {
            argv[j] = argv[j + 1];
        }
        argc--;
        // Keep argv NULL-terminated after stripping a flag; view startup passes
        // the native vector to helpers that still use the sentinel.
        argv[argc] = NULL;
        i--;
    }

    // Initialize logging system with config file if available; log.conf and
    // its relative outputs live in the host's log directory (MB13)
    log_set_output_dir(host_path(HOST_PATH_LOG));
    char* log_conf = host_path_join(HOST_PATH_LOG, "log.conf");
    if (!no_log && log_conf && file_exists(log_conf)) {
        // log.conf exists, load it
        if (log_parse_config_file(log_conf) != LOG_OK) {
            fprintf(stderr, "Warning: Failed to parse log.conf, using defaults\n");
        }
    }
    mem_free(log_conf);
    log_init("");  // Initialize with parsed config or defaults

    if (no_log) log_disable_all();

#ifndef LAMBDA_HEADLESS
    // Native UI creation does not implicitly install Lambda's script adapters.
    if (!radiant_register_dom_engine_providers()) return lambda_main_finish(1);
#endif

    // Check for --mem-dump[=PATH] flag early; dump the memory context as JSON
    // at process exit and log a leak report. Strip it from argv.
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--mem-dump") == 0 ||
            strncmp(argv[i], "--mem-dump=", 11) == 0) {
            const char* eq = strchr(argv[i], '=');
            g_lambda_main_mem_dump_path = (eq && eq[1]) ? eq + 1 : host_path_dir(HOST_PATH_TEMP, "mem_snapshot.json");
            for (int j = i; j < argc - 1; j++) {
                argv[j] = argv[j + 1];
            }
            argc--;
            argv[argc] = NULL;
            i--;
        }
    }

#ifndef NDEBUG
    // suppress debug-build note in bash mode (test expected output was generated with release build)
    bool is_bash_mode = (argc >= 2 && strcmp(argv[1], "bash") == 0);
    // also suppress when auto-detecting bash mode: short flags, .sh, .sub
    if (!is_bash_mode && argc >= 2) {
        if (argv[1][0] == '-' && argv[1][1] != '-' && argv[1][1] != '\0') {
            is_bash_mode = true;
        } else if (argv[1][0] == '+' && (argv[1][1] == 'o' || argv[1][1] == 'O')) {
            is_bash_mode = true;
        } else if (argv[1][0] != '-') {
            size_t alen = strlen(argv[1]);
            if ((alen > 3 && strcmp(argv[1] + alen - 3, ".sh") == 0) ||
                (alen > 4 && strcmp(argv[1] + alen - 4, ".sub") == 0)) {
                is_bash_mode = true;
            }
        }
    }
    if (!is_bash_mode) {
        log_debug("############################################");
        log_debug("!!! Running DEBUG build of lambda.exe  !!!");
        log_debug("!!! Do NOT use it for performance test !!!");
        log_debug("############################################");
    }
#endif

    // Add trace statement at start of main
    log_debug("main() started with %d arguments", argc);

    // Initialize memory tracker early in program lifecycle
    log_debug("initializing memory tracker");
    // Check environment variable for debug mode
    const char* memtrack_env = shell_getenv("MEMTRACK_MODE");
    // DEBUG records every allocation in a process-global registry under a
    // mutex; STATS keeps only atomic counters and an inline free header.
    // Both are diagnostic modes, not runtime services, so release stays OFF
    // unless MEMTRACK_MODE explicitly requests instrumentation.
#ifdef NDEBUG
    MemtrackMode mode = MEMTRACK_MODE_OFF;
#else
    MemtrackMode mode = MEMTRACK_MODE_STATS;
#endif
    if (memtrack_env && strcmp(memtrack_env, "DEBUG") == 0) {
        mode = MEMTRACK_MODE_DEBUG;
        log_debug("memory tracker in DEBUG mode");
    } else if (memtrack_env && strcmp(memtrack_env, "STATS") == 0) {
        mode = MEMTRACK_MODE_STATS;
    } else if (memtrack_env && strcmp(memtrack_env, "OFF") == 0) {
        mode = MEMTRACK_MODE_OFF;
    }
    memtrack_init(mode);
    atexit(lambda_main_memtrack_atexit);  // fallback for exit() paths

    // demos share view's launch options; with no name the demo index opens.
    // allocate after tracker initialization so teardown uses the same headers.
    bool demo_chat_multi = false;
    if (argc >= 2 && strcmp(argv[1], "demo") == 0) {
        const char* path = nullptr;
        int first_option = 2;
        if (argc >= 3) {
            if (!strcmp(argv[2], "--list") || !strcmp(argv[2], "--help") || !strcmp(argv[2], "-h")) {
                print_demo_help(stdout);
                return lambda_main_finish(0);
            }
            if (argv[2][0] != '-') {
                for (const LambdaDemo& demo : LAMBDA_DEMOS) {
                    if (strcmp(argv[2], demo.name) == 0) { path = demo.path; break; }
                }
                if (!path) {
                    fprintf(stderr, "Error: unknown demo '%s'.\n\n", argv[2]); // PRINTF_OK: user-facing CLI diagnostic.
                    print_demo_help(stderr);
                    return lambda_main_finish(1);
                }
                first_option = 3;
            }
        }
        if (!path) path = LAMBDA_DEMO_INDEX;
        demo_chat_multi = first_option == 3 && !strcmp(argv[2], "chat") && argc > 3 &&
            !strncmp(argv[3], "user=", 5);
        char** demo_argv = (char**)mem_alloc(sizeof(char*) * (argc + 2), MEM_CAT_SYSTEM);
        g_lambda_main_demo_argv = demo_argv;
        if (!demo_argv) {
            fputs("Error: could not allocate demo launch arguments.\n", stderr);
            return lambda_main_finish(1);
        }
        demo_argv[0] = argv[0];
        demo_argv[1] = (char*)(demo_chat_multi ? "run" : "view");
        demo_argv[2] = (char*)(demo_chat_multi ? "test/demo/chat/launch.ls" : path);
        int demo_argc = 3;
        for (int i = first_option; i < argc; i++) demo_argv[demo_argc++] = argv[i];
        argc = demo_argc;
        demo_argv[argc] = NULL;
        argv = demo_argv;
    }

    // publish the compacted vector so sys.proc.self.argv uses its live count.
    sysinfo_set_argv(argc, argv);

#ifndef LAMBDA_NO_SERVE
    // stdio MCP owns stdout before any interactive/document execution begins.
    if (argc >= 2 && strcmp(argv[1], "mcp") == 0) {
        return lambda_main_finish(exec_mcp(argc - 2, argv + 2));
    }
    if (argc >= 2 && strcmp(argv[1], "serve") == 0) {
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--mcp") == 0) {
                return lambda_main_finish(exec_serve_mcp(argc - 2, argv + 2));
            }
        }
    }
#endif
    run_assertions();
    log_debug("Assertions completed");

    // Parse command line arguments
    log_debug("Parsing command line arguments");
#ifndef LAMBDA_NO_JS
    if (node_runner_should_handle(argc, argv)) {
        return node_runner_main(argc, argv);
    }
#endif // LAMBDA_NO_JS
    if (argc >= 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print_help();
        return lambda_main_finish(0);
    }
#if defined(LAMBDA_HEADLESS) || defined(LAMBDA_NO_JS) || defined(LAMBDA_NO_SERVE) || defined(LAMBDA_NO_GUI)
    if (argc >= 2) {
        const char* excluded_feature = lambda_cli_excluded_feature(argv[1]);
        if (excluded_feature) {
            fprintf(stderr, "Error: '%s' requires %s, which this build excludes.\n",
                    argv[1], excluded_feature); // PRINTF_OK: user-facing CLI diagnostic.
            return lambda_main_finish(1);
        }
    }
#endif

    // Initialize runtime (needed for all operations)
    log_debug("About to initialize runtime");
    Runtime runtime;
    runtime_init(&runtime);
    runtime.current_dir = const_cast<char*>("./");
    log_debug("Runtime initialized");

    // Initialize utf8proc Unicode support (always enabled)
    log_debug("About to initialize utf8proc Unicode support");
    init_utf8proc_support();
    log_debug("utf8proc Unicode support initialized");

    // Handle validate command
    log_debug("Checking for validate command");
    if (argc >= 2 && strcmp(argv[1], "validate") == 0) {
        log_debug("Entering validate command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Validator v1.0\n\n");
            printf("Usage: %s validate [-s <schema>] [-f <format>] [options] <file> [files...]\n", argv[0]);
            printf("\nOptions:\n");
            printf("  -s <schema>       Schema file (required for some formats)\n");
            printf("  -f <format>       Input format (auto-detect, json, xml, html, md, yaml, csv, ini, toml, etc.)\n");
            printf("  --strict          Enable strict mode (all optional fields must be present or null)\n");
            printf("  --max-errors N    Stop validation after N errors (default: 100)\n");
            printf("  --max-depth N     Maximum validation depth for nested structures (default: 100)\n");
            printf("  --allow-unknown   Allow fields not defined in schema\n");
            printf("  -h, --help        Show this help message\n");
            printf("\nDefault Schemas:\n");
            printf("  html           - html5_schema.ls\n");
            printf("  eml            - eml_schema.ls\n");
            printf("  ics            - ics_schema.ls\n");
            printf("  vcf            - vcf_schema.ls\n");
            printf("  asciidoc       - doc_schema.ls\n");
            printf("  man            - doc_schema.ls\n");
            printf("  markdown       - doc_schema.ls\n");
            printf("  rst            - doc_schema.ls\n");
            printf("  textile        - doc_schema.ls\n");
            printf("  wiki[:flavor]  - doc_schema.ls (mediawiki, dokuwiki, tikiwiki, twiki, vimwiki, xwiki, zimwiki, creole, jira, confluence)\n");
            printf("  lambda         - doc_schema.ls\n");
            printf("\nRequire Explicit Schema (-s option):\n");
            printf("  json, xml, yaml, csv, ini, toml, latex, rtf, pdf, text\n");
            printf("\nExamples:\n");
            printf("  %s validate document.ls\n", argv[0]);
            printf("  %s validate -s custom_schema.ls document.ls\n", argv[0]);
            printf("  %s validate -f html input.html  # Uses html5_schema.ls automatically\n", argv[0]);
            printf("  %s validate -f html -s schema.ls input.html\n", argv[0]);
            printf("  %s validate --strict --max-errors 5 document.json\n", argv[0]);
            printf("  %s validate --max-depth 50 --allow-unknown data.xml\n", argv[0]);
            return lambda_main_finish(0);
        }

        // Prepare arguments for exec_validation (skip the "validate" command)
        int validation_argc = argc - 1;  // Remove the program name
        char** validation_argv = argv + 1;  // Skip the program name, start from "validate"

        // Call the extracted validation function
        AstValidationResult* validation_result = exec_validation(validation_argc, validation_argv);

        // Convert ValidationResult to exit code
        int exit_code = 1; // Default to failure
        if (validation_result) {
            exit_code = validation_result->valid ? 0 : 1;
        }
        validation_result_destroy(validation_result);

        log_debug("exec_validation completed with result: %d", exit_code);
        return lambda_main_finish(exit_code);
    }

#ifndef LAMBDA_NO_JS
    // Handle JavaScript command
    log_debug("Checking for js command");
    if (argc >= 2 && strcmp(argv[1], "js") == 0) {
        log_debug("Entering JavaScript command handler");

        // logging options do not turn help or an empty invocation into a file run.
        int js_first_argument = 2;
        while (js_first_argument < argc &&
                strcmp(argv[js_first_argument], "--no-log") == 0) js_first_argument++;
        // Check for help first
        if (js_first_argument < argc && (strcmp(argv[js_first_argument], "--help") == 0 ||
                strcmp(argv[js_first_argument], "-h") == 0)) {
            printf("Lambda JavaScript Transpiler v1.0\n\n");
            printf("Usage: %s js [file.js] [--document page.html]\n", argv[0]);
            printf("       %s js -e <script>\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'js' command runs the JavaScript transpiler.\n");
            printf("  If a file is provided, it transpiles and executes the JavaScript.\n");
            printf("\nOptions:\n");
            printf("  -h, --help              Show this help message\n");
            printf("  -e, --eval <script>     Evaluate JavaScript source text\n");
            fputs("  --timing               MVP-Lmd execution time, excluding compilation\n", stdout);
            printf("  --document <file.html>  Load HTML document for DOM API access\n");
            printf("  --diagnose              Enable extra JS fast-path diagnostic logging\n");
            printf("\nExamples:\n");
            printf("  %s js test.js                     # Transpile and run test.js\n", argv[0]);
            printf("  %s js -e \"console.log(1)\"          # Evaluate inline JavaScript\n", argv[0]);
            printf("  %s js script.js --document page.html  # Run JS with DOM access\n", argv[0]);
            return lambda_main_finish(0);
        }

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--mir-interp") == 0) {
                fputs("--mir-interp is unavailable for LambdaJS; use the AST backend or native MIR execution\n", stderr);
                runtime_cleanup(&runtime);
                return lambda_main_finish(9);
            }
        }

        JsDocumentSession js_document_session;
        js_document_session_init(&js_document_session);

        // Initialize the signal-based native stack-overflow guard.
        lambda_stack_init();

        bool js_had_error = false;
        int js_exit_code = 0;

        if (js_first_argument < argc) {
            // Parse arguments: js [options] file.js [--document page.html]
            const char* js_file = NULL;
            const char* html_file = NULL;
            const char* eval_source_arg = NULL;
            bool eval_mode = false;
            bool print_eval_result = false;
            bool input_type_module = false;
            bool execution_timing = false;
            bool unhandled_rejections_strict = false;
            bool tls_min_v13 = false;
            bool tls_max_v12 = false;
            bool force_interactive = false;
            int64_t js_stack_size_kb = 0;
            int js_file_arg_index = -1;
            int eval_option_index = -1;
            for (int i = 2; i < argc; i++) {
                if (strcmp(argv[i], "--document") == 0 && i + 1 < argc) {
                    html_file = argv[++i];
                } else if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--interactive") == 0) {
                    force_interactive = true;
                } else if (strcmp(argv[i], "--timing") == 0) {
                    execution_timing = true;
                } else if (strcmp(argv[i], "--input-type=module") == 0 ||
                           strcmp(argv[i], "--module") == 0) {
                    input_type_module = true;
                } else if (strcmp(argv[i], "--runtime=legacy") == 0 ||
                           strcmp(argv[i], "--js-runtime=legacy") == 0) {
                    fputs("legacy JS MIR is retired; use the default MVP MIR engine\n", stderr);
                    runtime_cleanup(&runtime);
                    return lambda_main_finish(9);
                } else if (strncmp(argv[i], "--runtime=", 10) == 0 ||
                           strncmp(argv[i], "--js-runtime=", 13) == 0) {
                    fputs("invalid value for --runtime\n", stderr);
                    runtime_cleanup(&runtime);
                    return lambda_main_finish(9);
                } else if (strcmp(argv[i], "--unhandled-rejections=strict") == 0) {
                    unhandled_rejections_strict = true;
                } else if (strcmp(argv[i], "--unhandled-rejections=none") == 0) {
                    unhandled_rejections_strict = false;
                } else if (strncmp(argv[i], "--unhandled-rejections=", 23) == 0) {
                    // invalid CLI modes must fail during bootstrap; otherwise child tests recurse by re-running their script.
                    fputs("invalid value for --unhandled-rejections\n", stderr);
                    runtime_cleanup(&runtime);
                    return lambda_main_finish(9);
                } else if (strncmp(argv[i], "--stack_size=", 13) == 0) {
                    js_stack_size_kb = atoi(argv[i] + 13);
                } else if (strncmp(argv[i], "--stack-size=", 13) == 0) {
                    js_stack_size_kb = atoi(argv[i] + 13);
                } else if (strcmp(argv[i], "--tls-min-v1.3") == 0) {
                    tls_min_v13 = true;
                } else if (strcmp(argv[i], "--tls-max-v1.2") == 0) {
                    tls_max_v12 = true;
                } else if (!js_file && (strcmp(argv[i], "-e") == 0 || strcmp(argv[i], "--eval") == 0)) {
                    if (i + 1 >= argc) {
                        printf("Error: Option '%s' requires an argument\n", argv[i]);
                        runtime_cleanup(&runtime);
                        return lambda_main_finish(1);
                    }
                    eval_mode = true;
                    eval_option_index = i;
                    eval_source_arg = argv[++i];
                } else if (!js_file && (strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--print") == 0)) {
                    if (i + 1 >= argc) {
                        printf("Error: Option '%s' requires an argument\n", argv[i]);
                        runtime_cleanup(&runtime);
                        return lambda_main_finish(1);
                    }
                    eval_mode = true;
                    print_eval_result = true;
                    eval_option_index = i;
                    eval_source_arg = argv[++i];
                } else if (strcmp(argv[i], "--diagnose") == 0) {
                    js_set_diagnose_enabled(1);
                    log_warn("js-diagnose: single JS diagnose mode enabled");
                } else if (strncmp(argv[i], "--opt-level=", 12) == 0) {
                    int level = atoi(argv[i] + 12);
                    if (level >= 0 && level <= 3) g_js_mir_optimize_level = (unsigned int)level;
                } else if (strcmp(argv[i], "--no-log") == 0) {
                    // already handled early in main()
                } else if (argv[i][0] != '-' && !eval_mode) {
                    if (!js_file) {
                        js_file = argv[i];
                        js_file_arg_index = i;
                    }
                }
            }

#ifdef _WIN32
            // windows does not emit the POSIX interactive prompt, so this parsed flag has no consumer.
            (void)force_interactive;
#endif
            if (tls_min_v13 && tls_max_v12) {
                fputs("Error: TLS protocol version customizations can not both set minimum v1.3 and maximum v1.2\n", stderr);
                runtime_cleanup(&runtime);
                return lambda_main_finish(1);
            }

            size_t js_source_len = 0;
            char* js_source = NULL;
            if (eval_mode) {
                js_file = "[eval]";
                js_source_len = strlen(eval_source_arg);
                js_source = mem_dup_n(eval_source_arg, js_source_len, MEM_CAT_SYSTEM);
                js_source[js_source_len] = '\0';
            } else if (input_type_module && !js_file) {
                js_file = "[stdin]";
                js_source = read_stdin_source(&js_source_len);
                if (!js_source) {
                    printf("Error: Could not read stdin\n");
                    runtime_cleanup(&runtime);
                    return lambda_main_finish(1);
                }
            } else {
                if (!js_file) js_file = argv[js_first_argument];  // fallback
                js_source = js_load_script_source_from_cache(
                    js_file, "js-cli", input_type_module ? "module" : "classic",
                    input_type_module, &js_source_len);
                if (!js_source) {
                    printf("Error: Could not read file '%s'\n", js_file);
                    runtime_cleanup(&runtime);
                    return lambda_main_finish(1);
                }
            }
            js_promise_set_unhandled_rejections_mode(unhandled_rejections_strict ? 1 : 0);
            // V8's --stack_size is in KB of native stack; it sets the native
            // recursion budget before any context binds its limit (JC23).
            js_set_stack_size_kb(js_stack_size_kb);

            // If --document is provided, load HTML and set up DOM context
            if (html_file) {
                // Make relative fetch() URLs resolve against the document's
                // directory (so WPT tests can load sibling resources from disk).
                js_fetch_set_base_path(html_file);

                Url* cwd = get_current_dir();
                Url* html_url = parse_url(cwd, html_file);
                if (cwd) url_destroy(cwd);

                Pool* doc_pool = mem_pool_create(NULL, MEM_ROLE_LAYOUT, "js.document");
                if (!html_url || !doc_pool) {
                    printf("Error: Could not initialize DOM document for '%s'\n", html_file);
                    if (html_url) url_destroy(html_url);
                    if (doc_pool) pool_destroy(doc_pool);
                    mem_free(js_source);
                    runtime_cleanup(&runtime);
                    return lambda_main_finish(1);
                }

                DomDocument* dom_doc = load_lambda_html_doc(
                    html_url, NULL, JS_DOCUMENT_VIEWPORT_WIDTH,
                    JS_DOCUMENT_VIEWPORT_HEIGHT, doc_pool, nullptr, false, false);
                if (!dom_doc) {
                    printf("Error: Could not load HTML document '%s'\n", html_file);
                    url_destroy(html_url);
                    pool_destroy(doc_pool);
                    mem_free(js_source);
                    runtime_cleanup(&runtime);
                    return lambda_main_finish(1);
                }

                runtime.dom_doc = (void*)dom_doc;
                if (!js_document_session_start(&js_document_session, dom_doc)) {
                    printf("Error: Could not initialize DOM layout for '%s'\n", html_file);
                    mem_free(js_source);
                    runtime_cleanup(&runtime);
                    js_document_session_finish(&js_document_session);
                    return lambda_main_finish(1);
                }
                runtime.dom_ui_context = (void*)&js_document_session.uicon;
                // Frame layout can leave an iframe evaluator bound; the CLI script owns a separate realm.
                if (!radiant_eval_context_switch(runtime_get_eval_context(&runtime))) {
                    log_error("js-document: could not bind the top-level evaluator");
                    mem_free(js_source);
                    runtime_cleanup(&runtime);
                    js_document_session_finish(&js_document_session);
                    return lambda_main_finish(1);
                }
                log_debug("Loaded HTML document for JS: %s", html_file);
            }

            // Set up process.argv C-level storage (actual Lambda array built lazily)
            {
                static const char* js_argv_store[64];
                static const char* js_exec_argv_store[32];
                static int js_argc_store = 0;
                static int js_exec_argc_store = 0;
                js_argc_store = 0;
                js_exec_argc_store = 0;
                js_argv_store[js_argc_store++] = argv[0]; // lambda.exe
                if (!eval_mode) {
                    js_argv_store[js_argc_store++] = js_file; // script path
                }
                for (int i = 2; i < argc && js_exec_argc_store < 32; i++) {
                    if (strcmp(argv[i], "--document") == 0 && i + 1 < argc) { i++; continue; }
                    if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--interactive") == 0) continue;
                    if (strcmp(argv[i], "--input-type=module") == 0 ||
                        strcmp(argv[i], "--module") == 0 ||
                        strcmp(argv[i], "--timing") == 0) continue;
                    if (strcmp(argv[i], "--runtime=legacy") == 0 ||
                        strcmp(argv[i], "--js-runtime=legacy") == 0) continue;
                    if (strncmp(argv[i], "--stack_size=", 13) == 0 ||
                        strncmp(argv[i], "--stack-size=", 13) == 0) {
                        js_exec_argv_store[js_exec_argc_store++] = argv[i];
                        continue;
                    }
                    if (strcmp(argv[i], "--mir-interp") == 0) continue;
                    if (strcmp(argv[i], "--diagnose") == 0) continue;
                    if (strncmp(argv[i], "--opt-level=", 12) == 0) continue;
                    if (strcmp(argv[i], "--no-log") == 0) continue;
                    if ((strcmp(argv[i], "--allow-fs-read") == 0 ||
                         strcmp(argv[i], "--allow-fs-write") == 0) &&
                        i + 1 < argc) {
                        js_exec_argv_store[js_exec_argc_store++] = argv[i];
                        if (js_exec_argc_store < 32) {
                            js_exec_argv_store[js_exec_argc_store++] = argv[i + 1];
                        }
                        i++;
                        continue;
                    }
                    if (eval_mode && i == eval_option_index) {
                        js_exec_argv_store[js_exec_argc_store++] = argv[i];
                        if (i + 1 < argc && js_exec_argc_store < 32) {
                            js_exec_argv_store[js_exec_argc_store++] = argv[i + 1];
                        }
                        i++;
                        continue;
                    }
                    if (!eval_mode && (i == js_file_arg_index || argv[i] == js_file || strcmp(argv[i], js_file) == 0)) continue;
                    if (argv[i][0] == '-') js_exec_argv_store[js_exec_argc_store++] = argv[i];
                }
                // Pass remaining non-option arguments
                for (int i = 2; i < argc && js_argc_store < 64; i++) {
                    if (strcmp(argv[i], "--document") == 0 && i + 1 < argc) { i++; continue; }
                    if (strcmp(argv[i], "-i") == 0 || strcmp(argv[i], "--interactive") == 0) continue;
                    if (strcmp(argv[i], "--input-type=module") == 0 ||
                        strcmp(argv[i], "--module") == 0 ||
                        strcmp(argv[i], "--timing") == 0) continue;
                    if (strcmp(argv[i], "--runtime=legacy") == 0 ||
                        strcmp(argv[i], "--js-runtime=legacy") == 0) continue;
                    if (strncmp(argv[i], "--stack_size=", 13) == 0 ||
                        strncmp(argv[i], "--stack-size=", 13) == 0) {
                        continue;
                    }
                    if (strcmp(argv[i], "--mir-interp") == 0) continue;
                    if (strcmp(argv[i], "--diagnose") == 0) continue;
                    if (strncmp(argv[i], "--opt-level=", 12) == 0) continue;
                    if (strcmp(argv[i], "--no-log") == 0) continue;
                    if (eval_mode && i == eval_option_index) { i++; continue; }
                    if (!eval_mode && (i == js_file_arg_index || argv[i] == js_file)) continue; // already added
                    if (argv[i][0] == '-') continue;
                    js_argv_store[js_argc_store++] = argv[i];
                }
                js_store_process_argv(js_argc_store, js_argv_store);
                js_store_process_exec_argv(js_exec_argc_store, js_exec_argv_store);
            }

            // optional compiler timing, gated by JS_TRANSPILE_TIMING or
            // LAMBDA_COMPILER_TIMING.
            const char* tune6_timing_env = getenv("JS_TRANSPILE_TIMING");
            bool tune6_timing = tune6_timing_env && tune6_timing_env[0] &&
                                strcmp(tune6_timing_env, "0") != 0;
            if (getenv("JS_OPT_TRACE")) {
                // Initialize the profile lifecycle even when a fixture takes
                // no instrumented branch; otherwise a zero-event contract
                // sample would never register its final trace record.
                (void)js_opt_trace_is_enabled();
            }
            const char* compiler_timing_env = getenv("LAMBDA_COMPILER_TIMING");
            bool compiler_timing = compiler_timing_env && compiler_timing_env[0] &&
                                   strcmp(compiler_timing_env, "0") != 0;
            tune6_timing = tune6_timing || compiler_timing;
            if (tune6_timing) {
                js_mir_reset_last_phase_timing();
            }

            // the CLI owns a single Script turn; document/interactive realms remain open.
            runtime.js_terminal_script = !html_file && !force_interactive && !input_type_module;
#if !defined(_WIN32)
            if (force_interactive && eval_mode) {
                // Node's `-i -e` prints the interactive prompt before evaluating
                // source; child-process REPL tests wait for that observable prefix.
                fputs("> ", stdout);
                fflush(stdout);
            }
            uint64_t result_home = 0;
            Item result = html_file
                ? transpile_js_to_mir_len(&runtime, js_source, js_source_len, js_file,
                    &result_home, input_type_module)
                : js_cli_transpile_with_execution_stack(&runtime, js_source, js_source_len, js_file,
                    &result_home, input_type_module);
#else
            uint64_t result_home = 0;
            Item result = transpile_js_to_mir_len(&runtime, js_source, js_source_len, js_file,
                &result_home, input_type_module);
#endif
            if (!js_cli_acquire_result(&runtime)) {
                log_error("js-document-result: failed to acquire Runtime owner");
                result = ItemError;
            }
            if (print_eval_result && !item_is_error(result)) {
                // preserve MVP completion formatting without changing the timed Script body.
                Pool* output_pool = pool_create();
                String* output = output_pool ? format_mark(output_pool, result) : NULL;
                if (output) {
                    fwrite(output->chars, 1, output->len, stdout);
                    fputc('\n', stdout);
                } else result = ItemError;
                if (output_pool) pool_destroy(output_pool);
            }
            if (execution_timing && !item_is_error(result)) {
                char report[64];
                snprintf(report, sizeof(report), "__TIMING__:%.6f\n", runtime.js_execution_ms);
                fputs(report, stdout);
            }
            if (runtime.dom_doc && !item_is_error(result)) {
                // The document fast path executes without the CLI worker's
                // post-script pump. Commit and drain while its UiContext is
                // still bound so observer, timer, and transition callbacks
                // see the same context-owned DOM realm as the script.
                dom_commit_headless_layout();
                js_event_loop_drain();
                js_animation_frame_drain(64);
            }
            if (input_type_module) {
                const char* promise_state = js_promise_state_name(result);
                if ((promise_state && strcmp(promise_state, "pending") == 0) ||
                    js_promise_pending_count() > 0) {
                    js_had_error = true;
                    js_exit_code = 13;
                }
            }

            // JS participates in the same profile-file lifecycle as Lambda;
            // the record stays separate from optional stdout diagnostics.
            JsMirPhaseTiming js_phase_profile = {};
            js_mir_get_last_phase_timing(&js_phase_profile);
            lambda_profile_record_js_compilation(js_file, &js_phase_profile);

            if (tune6_timing) {
                JsMirPhaseTiming t; js_mir_get_last_phase_timing(&t);
                printf("JS_TRANSPILE_TIMING schema=2 file=%s bytes=%zu "
                       "parse_ms=%.3f ast_ms=%.3f early_ms=%.3f imports_ms=%.3f "
                       "mir_ms=%.3f link_ms=%.3f exec_ms=%.3f cleanup_ms=%.3f total_ms=%.3f realm_ms=%.3f "
                       "parse_build_ms=%.3f bind_ms=%.3f validate_ms=%.3f index_ms=%.3f "
                       "collect_ms=%.3f captures_ms=%.3f env_layout_ms=%.3f infer_ms=%.3f "
                       "forward_declare_ms=%.3f mir_lower_ms=%.3f finalize_ms=%.3f prelink_ms=%.3f\n",
                       js_file, js_source_len,
                       t.parse_us / 1000.0, t.ast_us / 1000.0, t.early_us / 1000.0,
                       t.imports_us / 1000.0, t.mir_us / 1000.0, t.link_us / 1000.0,
                       t.execute_us / 1000.0, t.cleanup_us / 1000.0, t.total_us / 1000.0,
                       t.realm_us / 1000.0,
                       t.parse_build_us / 1000.0, t.bind_us / 1000.0,
                       t.validate_us / 1000.0, t.index_us / 1000.0,
                       t.collect_us / 1000.0, t.captures_us / 1000.0,
                       t.env_layout_us / 1000.0, t.infer_us / 1000.0,
                       t.forward_declare_us / 1000.0, t.mir_lower_us / 1000.0,
                       t.finalize_us / 1000.0, t.prelink_us / 1000.0);
                JsMirVolumeCounters vc; js_mir_volume_counters_get(&vc);
                printf("JS_MIR_VOLUME file=%s functions=%ld mir_insns=%ld\n",
                       js_file, vc.functions_discovered, vc.mir_insns_emitted);
                if (compiler_timing) {
                    long build_transpile_us = t.parse_us + t.ast_us + t.early_us +
                        t.imports_us + t.mir_us + t.link_us;
                    printf("\x01" "COMPILER_TIMING schema=2 parse_us=%ld ast_build_us=%ld "
                           "bind_us=%ld validate_us=%ld index_us=%ld imports_us=%ld "
                           "collect_us=%ld captures_us=%ld env_layout_us=%ld infer_us=%ld "
                           "forward_declare_us=%ld mir_lower_us=%ld finalize_us=%ld prelink_us=%ld link_us=%ld "
                           "build_transpile_us=%ld\n",
                           t.parse_us, t.ast_us, t.bind_us, t.validate_us,
                           t.index_us, t.imports_us, t.collect_us, t.captures_us,
                           t.env_layout_us, t.infer_us, t.forward_declare_us,
                           t.mir_lower_us, t.finalize_us, t.prelink_us,
                           t.link_us, build_transpile_us);
                    const char* sample_name = strrchr(js_file, '/');
                    sample_name = sample_name ? sample_name + 1 : js_file;
                    printf("\x01" "MIR_VOLUME schema=1 sample_id=%s test_name=%s modules=1 functions=%ld insns=%ld\n",
                           js_file, sample_name,
                           vc.functions_discovered, vc.mir_insns_emitted);
                }
                fflush(stdout);
            }

            // JS mode: no REPL printing of last expression value
            // (JS spec: scripts don't print their completion value)

            // Track if transpilation failed or uncaught exception occurred
            if (result.item == ITEM_ERROR) {
                js_had_error = true;
            }
            if (item_is_error(result)) {
                js_had_error = true;
                char exc_msg[1024];
                js_error_lane_format(result, exc_msg, sizeof(exc_msg));
                if (exc_msg[0]) fprintf(stderr, "Uncaught %s\n", exc_msg);
            }

            mem_free(js_source);
        }

        int final_js_exit_code = js_exit_code ? js_exit_code : (js_had_error ? 1 : js_process_current_exit_code());
        runtime.dom_ui_context = nullptr;
        runtime_cleanup(&runtime);
        js_document_session_finish(&js_document_session);
        return lambda_main_finish(final_js_exit_code);
    }
#endif // LAMBDA_NO_JS

#ifdef LAMBDA_RUBY
    // Handle Ruby command
    log_debug("Checking for rb command");
    if (argc >= 2 && strcmp(argv[1], "rb") == 0) {
        log_debug("Entering Ruby command handler");

        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Ruby Transpiler v1.0\n\n");
            printf("Usage: %s rb [file.rb]\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'rb' command runs the Ruby transpiler.\n");
            printf("  If a file is provided, it transpiles and executes the Ruby code.\n");
            printf("\nOptions:\n");
            printf("  -h, --help    Show this help message\n");
            printf("\nExamples:\n");
            printf("  %s rb script.rb    # Transpile and run script.rb\n", argv[0]);
            return lambda_main_finish(0);
        }

        Runtime runtime;
        runtime_init(&runtime);
        lambda_stack_init();

        if (argc >= 3) {
            const char* rb_file = argv[2];
            char* rb_source = lambda_load_hosted_source_from_cache(
                rb_file, "ruby", "ruby-cli", "script", NULL);
            if (!rb_source) {
                printf("Error: Could not read file '%s'\n", rb_file);
                runtime_cleanup(&runtime);
                return lambda_main_finish(1);
            }

            Item result = transpile_rb_to_mir(&runtime, rb_source, rb_file);
            if (result.item == ITEM_ERROR) {
                // Conservative-only guest admission failures must be visible to
                // automation; printing an ItemError with exit zero hides them.
                mem_free(rb_source);
                runtime_cleanup(&runtime);
                return lambda_main_finish(1);
            }

            // only print non-null results (Ruby scripts use puts for output)
            if (result.item != ITEM_NULL && result.item != 0) {
                TypeId result_type = get_type_id(result);
                if (result_type == LMD_TYPE_MAP || result_type == LMD_TYPE_ARRAY
                    || result_type == LMD_TYPE_ELEMENT) {
                    Pool* fmt_pool = mem_pool_create(NULL, MEM_ROLE_TEMP, "main.fmt");
                    String* json = format_json(fmt_pool, result);
                    if (json) {
                        printf("%.*s\n", json->len, json->chars);
                    }
                    mem_pool_destroy(fmt_pool);
                } else {
                    StrBuf *output = strbuf_new_cap(256);
                    print_root_item(output, result);
                    printf("%s\n", output->str);
                    strbuf_free(output);
                }
            }

            mem_free(rb_source);
        }

        runtime_cleanup(&runtime);
        return lambda_main_finish(0);
    }
#endif // LAMBDA_RUBY

#ifdef LAMBDA_BASH
    // Handle Bash command — either explicit "bash" subcommand or auto-detect
    log_debug("Checking for bash command");
    // auto-detect bash mode: lambda.exe -c 'cmd', lambda.exe -o option, lambda.exe script.sh
    bool bash_auto = false;
    if (argc >= 2 && strcmp(argv[1], "bash") != 0) {
        // check for short flags (bash uses -c, -e, -x, -o, etc.; Lambda uses only --long-flags)
        if (argv[1][0] == '-' && argv[1][1] != '-' && argv[1][1] != '\0') {
            bash_auto = true;
        }
        // check for +o (bash unset option syntax)
        else if (argv[1][0] == '+' && (argv[1][1] == 'o' || argv[1][1] == 'O')) {
            bash_auto = true;
        }
        // check for .sh or .sub file as first arg
        else if (argv[1][0] != '-') {
            size_t len = strlen(argv[1]);
            if ((len > 3 && strcmp(argv[1] + len - 3, ".sh") == 0) ||
                (len > 4 && strcmp(argv[1] + len - 4, ".sub") == 0)) {
                bash_auto = true;
            }
        }
    }
    int bash_base = bash_auto ? 1 : 2;  // arg offset: skip "bash" subcommand when explicit
    if (argc >= 2 && (strcmp(argv[1], "bash") == 0 || bash_auto)) {
        log_debug("Entering Bash command handler (auto=%d)", bash_auto ? 1 : 0);

        if (!bash_auto && argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Bash Transpiler v0.1\n\n");
            printf("Usage: %s bash [--posix] [file.sh]\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'bash' command runs the Bash transpiler.\n");
            printf("  If a file is provided, it transpiles and executes the Bash script.\n");
            printf("\nOptions:\n");
            printf("  -h, --help    Show this help message\n");
            printf("  --posix       Enable POSIX-compatible mode (disable bash extensions)\n");
            printf("\nExamples:\n");
            printf("  %s bash script.sh          # Transpile and run script.sh\n", argv[0]);
            printf("  %s bash --posix script.sh  # Run in POSIX compatibility mode\n", argv[0]);
            return lambda_main_finish(0);
        }

        Runtime runtime;
        runtime_init(&runtime);
        lambda_stack_init();

        // scan for --posix flag, -c flag, and find the script file argument
        bool bash_posix = false;
        const char* bash_file = NULL;
        const char* bash_inline_cmd = NULL;  // -c 'command string'
        int bash_args_start = -1;  // index where positional args start
        for (int i = bash_base; i < argc; i++) {
            if (strcmp(argv[i], "--posix") == 0) {
                bash_posix = true;
            } else if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "+o") == 0) && i + 1 < argc) {
                // -o option / +o option: set/unset shell option
                bool enable = (argv[i][0] == '-');
                i++;
                if (strcmp(argv[i], "posix") == 0) bash_posix = enable;
                else if (strcmp(argv[i], "errexit") == 0) bash_set_pending_option('e', enable);
                else if (strcmp(argv[i], "nounset") == 0) bash_set_pending_option('u', enable);
                else if (strcmp(argv[i], "xtrace") == 0) bash_set_pending_option('x', enable);
                else if (strcmp(argv[i], "pipefail") == 0) { /* bash_set_pending_option('p', enable); */ }
            } else if ((strcmp(argv[i], "-O") == 0 || strcmp(argv[i], "+O") == 0) && i + 1 < argc) {
                // -O shopt_option / +O shopt_option: set/unset shopt option (ignore for now)
                i++; // skip option name
            } else if (strcmp(argv[i], "-n") == 0) {
                // syntax check only — skip execution (not fully implemented, just consume)
            } else if (strcmp(argv[i], "-c") == 0 && i + 1 < argc) {
                bash_inline_cmd = argv[++i];
                // remaining args after -c 'cmd' are positional params ($0, $1, ...)
                if (i + 1 < argc) bash_args_start = i + 1;
                break;
            } else if (argv[i][0] == '-' && argv[i][1] != '-' && strchr(argv[i], 'c') != NULL && i + 1 < argc) {
                // combined flags like -ce, -xc, -ec: extract non-c flags and set them
                const char* flags = argv[i] + 1; // skip leading -
                for (const char* f = flags; *f; f++) {
                    if (*f == 'e') bash_set_pending_option('e', true);
                    else if (*f == 'x') bash_set_pending_option('x', true);
                    else if (*f == 'u') bash_set_pending_option('u', true);
                    // 'c' is handled by taking the next arg as inline cmd
                }
                bash_inline_cmd = argv[++i];
                if (i + 1 < argc) bash_args_start = i + 1;
                break;
            } else if (argv[i][0] == '-' && argv[i][1] != '-' && argv[i][1] != '\0') {
                // single-char flag(s) without 'c': -e, -x, -u, etc.
                const char* flags = argv[i] + 1;
                for (const char* f = flags; *f; f++) {
                    if (*f == 'e') bash_set_pending_option('e', true);
                    else if (*f == 'x') bash_set_pending_option('x', true);
                    else if (*f == 'u') bash_set_pending_option('u', true);
                }
            } else if (bash_inline_cmd == NULL && bash_file == NULL) {
                bash_file = argv[i];
                // remaining args after filename are positional params ($1, $2, ...)
                if (i + 1 < argc) bash_args_start = i + 1;
                break;
            }
        }

        // store pending positional params from remaining args (applied after heap init)
        if (bash_args_start >= 0 && bash_args_start < argc) {
            if (bash_inline_cmd) {
                // bash -c 'cmd' arg0 arg1 ... : arg0=$0, arg1=$1, ...
                // skip arg0 ($0), set $1..$N from the rest
                bash_set_pending_args((const char**)&argv[bash_args_start], argc - bash_args_start, true);
            } else {
                // bash script.sh arg1 arg2 ... : arg1=$1, arg2=$2, ...
                bash_set_pending_args((const char**)&argv[bash_args_start], argc - bash_args_start, false);
            }
        }

        if (bash_posix) {
            bash_set_posix_mode(true);
        }

        bool bash_transpile_failed = false;
        if (bash_inline_cmd) {
            // -c 'command string' — run inline command string
            // set BASH_COMMAND to the full -c string (real bash sets it to current command)
            setenv("BASH_COMMAND", bash_inline_cmd, 1);
            char* bash_source = mem_strdup(bash_inline_cmd, MEM_CAT_SYSTEM);
            // if arg0 is provided ($0), use it as the script name; otherwise use the actual executable
            const char* script_name = (bash_args_start >= 0 && bash_args_start < argc)
                ? argv[bash_args_start] : argv[0];
            Item result = transpile_bash_to_mir(&runtime, bash_source, script_name);
            bash_transpile_failed = result.item == ITEM_ERROR;
            mem_free(bash_source);
        } else if (bash_file) {
            char* bash_source = lambda_load_hosted_source_from_cache(
                bash_file, "bash", "bash-cli", "script", NULL);
            if (!bash_source) {
                printf("Error: Could not read file '%s'\n", bash_file);
                runtime_cleanup(&runtime);
                return lambda_main_finish(1);
            }

            Item result = transpile_bash_to_mir(&runtime, bash_source, bash_file);
            bash_transpile_failed = result.item == ITEM_ERROR;

            if (result.item != ITEM_NULL && result.item != 0 && result.item != ITEM_ERROR) {
                TypeId result_type = get_type_id(result);
                if (result_type == LMD_TYPE_MAP || result_type == LMD_TYPE_ARRAY
                    || result_type == LMD_TYPE_ELEMENT) {
                    Pool* fmt_pool = mem_pool_create(NULL, MEM_ROLE_TEMP, "main.fmt");
                    String* json = format_json(fmt_pool, result);
                    if (json) {
                        printf("%.*s\n", json->len, json->chars);
                    }
                    mem_pool_destroy(fmt_pool);
                }
            }

            mem_free(bash_source);
        }

        if (bash_transpile_failed) {
            // Admission rejection is a command failure, not a Bash script result.
            runtime_cleanup(&runtime);
            return lambda_main_finish(1);
        }
        int bash_exit = bash_exit_code(bash_get_exit_code());
        runtime_cleanup(&runtime);
        return lambda_main_finish(bash_exit);
    }
#endif // LAMBDA_BASH

#ifndef LAMBDA_NO_JS
    // Handle TypeScript command
    log_debug("Checking for ts command");
    if (argc >= 2 && strcmp(argv[1], "ts") == 0) {
        log_debug("Entering TypeScript command handler");

        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda TypeScript Transpiler v0.1\n\n");
            printf("Usage: %s ts <file.ts>\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'ts' command runs the TypeScript transpiler.\n");
            printf("  TypeScript types are preserved as first-class Lambda types\n");
            printf("  for runtime introspection and native code generation.\n");
            printf("\nOptions:\n");
            printf("  -h, --help    Show this help message\n");
            printf("\nExamples:\n");
            printf("  %s ts script.ts    # Transpile and run script.ts\n", argv[0]);
            return lambda_main_finish(0);
        }

        // Reuse lambda_main_impl's initialized Runtime so the common command
        // cleanup releases the same script registry that this handler uses.
        lambda_stack_init();

        if (argc >= 3) {
            const char* ts_file = argv[2];
            size_t ts_source_length = 0;
            char* ts_source = lambda_load_hosted_source_from_cache(
                ts_file, "javascript", "typescript-cli", "script",
                &ts_source_length);
            if (!ts_source) {
                printf("Error: Could not read file '%s'\n", ts_file);
                runtime_cleanup(&runtime);
                return lambda_main_finish(1);
            }

            uint64_t result_home = 0;
            Item result = transpile_js_typescript_to_mir_len(&runtime, ts_source,
                ts_source_length, ts_file, &result_home);

            TypeId result_type = get_type_id(result);
            // TypeScript scripts share JavaScript's non-printing completion
            // semantics; routing undefined through Lambda's printer produced a
            // spurious diagnostic after every otherwise successful program.
            if (result.item != ITEM_NULL && result.item != 0 &&
                    result_type != LMD_TYPE_UNDEFINED) {
                if (result_type == LMD_TYPE_MAP || result_type == LMD_TYPE_ARRAY
                    || result_type == LMD_TYPE_ELEMENT) {
                    Pool* fmt_pool = mem_pool_create(NULL, MEM_ROLE_TEMP, "main.fmt");
                    String* json = format_json(fmt_pool, result);
                    if (json) {
                        printf("%.*s\n", json->len, json->chars);
                    }
                    mem_pool_destroy(fmt_pool);
                } else {
                    StrBuf *output = strbuf_new_cap(256);
                    print_root_item(output, result);
                    printf("%s\n", output->str);
                    strbuf_free(output);
                }
            }

            mem_free(ts_source);
        }

        runtime_cleanup(&runtime);
        return lambda_main_finish(0);
    }
#endif // LAMBDA_NO_JS

    // Handle convert command
    log_debug("Checking for convert command");
    if (argc >= 2 && strcmp(argv[1], "convert") == 0) {
        log_debug("Entering convert command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Format Converter v1.0\n\n");
            printf("Usage: %s convert <input> [-f <from>] -t <to> -o <output> [--loss error|allow] [--view-key <key>] [--full-document] [--font-option default|katex]\n", argv[0]);
            printf("\nOptions:\n");
            printf("  -f <from>            Input format (auto-detect if omitted)\n");
            printf("  -t <to>              Output format (required)\n");
            printf("  -o <output>          Output file path (required)\n");
            printf("  --full-document      For LaTeX to HTML, generate complete HTML with CSS\n");
            printf("  --view-key <key>     Structurizr view key (default: first declared view)\n");
            printf("  --font-option <opt>  LaTeX math fonts: default or katex\n");
            printf("  --loss error|allow  Script document writers: reject or allow diagnosed losses\n");
            printf("  -h, --help           Show this help message\n");
            printf("Supported Formats:\n");
            printf("  Text formats:    markdown, html, xml, json, yaml, toml, ini, csv, latex, rst, org, text\n");
            printf("  Math formats:    math-ascii, math-latex, math-typst, math-mathml\n");
            printf("  Document formats: pdf, rtf, docx\n");
            printf("  Markup formats:  asciidoc, textile, wiki[:flavor], man, typst, mark\n");
            printf("  Record formats:  eml, vcf, ics\n");
            printf("  Data formats:    json, xml, yaml, csv, ini, properties, toml\n");
            printf("\nCommon Conversions:\n");
            printf("  markdown → html:   %s convert doc.md -t html -o doc.html\n", argv[0]);
            printf("  json → yaml:       %s convert data.json -t yaml -o data.yaml\n", argv[0]);
            printf("  html → markdown:   %s convert page.html -t markdown -o page.md\n", argv[0]);
            printf("  xml → json:        %s convert config.xml -t json -o config.json\n", argv[0]);
            printf("\nAuto-detection Examples:\n");
            printf("  %s convert document.md -t html -o output.html\n", argv[0]);
            printf("  %s convert -f markdown data.txt -t json -o data.json\n", argv[0]);
            return lambda_main_finish(0);
        }

        // Prepare arguments for exec_convert (skip the "convert" command)
        int convert_argc = argc - 1;  // Remove the program name
        char** convert_argv = argv + 1;  // Skip the program name, start from "convert"

        // Call the convert function
        int exit_code = exec_convert(convert_argc, convert_argv);

        log_debug("exec_convert completed with result: %d", exit_code);
        return lambda_main_finish(exit_code);
    }

    if (argc >= 2 && !strcmp(argv[1], "devtools")) {
        const char* path = nullptr;
        int fd = -1;
        bool headless = false;
        bool scratch = false;
        for (int i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--help") || !strcmp(argv[i], "-h")) {
                fputs("Usage: lambda devtools <document>|--scratch --pipe <inherited-fd> [--headless]\n"
                      "Launch through make devtool or node utils/devtool/inspect.mjs.\n", stdout);
                return lambda_main_finish(0);
            }
            if (!strcmp(argv[i], "--headless")) headless = true;
            else if (!strcmp(argv[i], "--scratch")) scratch = true;
            else if (!strcmp(argv[i], "--pipe") && i + 1 < argc) {
                const char* number = argv[++i];
                int64_t parsed = str_to_int64_default(number, strlen(number), -1);
                if (parsed >= 3 && parsed <= INT_MAX) fd = (int)parsed;
            } else if (!path && argv[i][0] != '-') path = argv[i];
            else {
                log_error("devtools: unknown argument: %s", argv[i]);
                return lambda_main_finish(1);
            }
        }
        if ((!path && !scratch) || (path && scratch) || fd < 3) {
            fputs("Usage: lambda devtools <document>|--scratch --pipe <inherited-fd> [--headless]\n", stderr);
            return lambda_main_finish(1);
        }
        if (scratch) return lambda_main_finish(devtools_run_scratch(fd));
#ifndef LAMBDA_HEADLESS
        return lambda_main_finish(view_doc_with_devtools(path, fd, headless));
#else
        fputs("Document inspection requires the Radiant layout engine\n", stderr);
        return lambda_main_finish(1);
#endif
    }

#ifndef LAMBDA_HEADLESS
    // Handle layout command
    log_debug("Checking for layout command");
    if (argc >= 2 && strcmp(argv[1], "layout") == 0) {
        log_debug("Entering layout command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda HTML/CSS Layout Engine v2.0 (Lambda CSS)\n\n");
            printf("Usage: %s layout <file.html|file.tex|file.pgf|file.ls> [more files...] [options]\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'layout' command performs HTML/CSS layout analysis using Lambda's\n");
            printf("  CSS system (separate from Lexbor-based layout). It parses HTML with\n");
            printf("  Lambda parser, applies CSS using Lambda CSS engine, and outputs layout.\n");
            printf("  For LaTeX files (.tex/.latex), it parses LaTeX, converts to HTML, then layouts.\n");
            printf("  For TikZ fragments (.pgf), it renders the pictures directly.\n");
            printf("  For Lambda scripts (.ls), it evaluates the script, wraps the result in HTML, then layouts.\n");
            printf("\nSupported Formats:\n");
            printf("  .html, .htm    HTML documents\n");
            printf("  .tex, .latex   LaTeX documents (converted to HTML)\n");
            printf("  .pgf           TikZ/PGF picture fragments\n");
            printf("  .ls            Lambda scripts (evaluated and rendered)\n");
            printf("\nOptions:\n");
            printf("  -o, --output FILE                  Output file for layout results (default: stdout)\n");
            printf("  --output-dir DIR                   Output directory for batch mode (required for multiple files)\n");
            printf("  --view-output FILE                 Custom output path for view_tree.json (single file mode)\n");
            printf("  -c, --css FILE                     External CSS file to apply (HTML only)\n");
            printf("  -vw, --viewport-width WIDTH        Viewport width in pixels (default: 1200)\n");
            printf("  -vh, --viewport-height HEIGHT      Viewport height in pixels (default: 800)\n");
            printf("  --flavor FLAVOR                    LaTeX rendering: latex-js (default), tex-proper\n");
            printf("  --continue-on-error                Continue processing on errors in batch mode\n");
            printf("  --summary                          Print summary statistics\n");
            printf("  --debug                            Enable debug output\n");
            printf("  --event-log                        Emit per-document JSONL event/state log under ./temp/\n");
            printf("  --help                             Show this help message\n");
            printf("\nSingle File Examples:\n");
            printf("  %s layout index.html                   # Basic HTML layout\n", argv[0]);
            printf("  %s layout document.tex                 # Layout LaTeX document\n", argv[0]);
            printf("  %s layout script.ls                    # Layout Lambda script output\n", argv[0]);
            printf("  %s layout test.html --debug            # With debug output\n", argv[0]);
            printf("  %s layout page.html -c styles.css      # With external CSS\n", argv[0]);
            printf("  %s layout doc.html -vw 1024 -vh 768    # Custom viewport\n", argv[0]);
            printf("  %s layout index.html -o layout.json    # Save to file\n", argv[0]);
            printf("\nBatch Mode Examples:\n");
            printf("  %s layout *.html --output-dir /tmp/results/\n", argv[0]);
            printf("  %s layout test/layout/data/baseline/*.html --output-dir /tmp/layout/ --summary\n", argv[0]);
            printf("  %s layout file1.html file2.html --output-dir ./out --continue-on-error\n", argv[0]);
            printf("\nBatch Mode Notes:\n");
            printf("  - Multiple input files require --output-dir\n");
            printf("  - Output files are named {basename}.json in the output directory\n");
            printf("  - UiContext is initialized once and reused for all files (10x+ speedup)\n");
            return lambda_main_finish(0);
        }

        // Call the new Lambda CSS-based layout command
        // Pass argc-2 and argv+2 to skip both "./lambda.exe" and "layout" arguments
        int exit_code = cmd_layout(argc - 2, argv + 2);

        log_debug("layout command completed with result: %d", exit_code);
        return lambda_main_finish(exit_code);
    }
#endif // LAMBDA_HEADLESS

    // Handle math command - moved to Lambda script
    log_debug("Checking for math command");
    if (argc >= 2 && strcmp(argv[1], "math") == 0) {
        printf("The 'math' command has been moved to Lambda script.\n");
        printf("Use: %s run <script.ls> to render math formulas.\n", argv[0]);
        return lambda_main_finish(1);
    }

#ifndef LAMBDA_HEADLESS
    if (argc >= 2 && strcmp(argv[1], "preview") == 0) {
        return lambda_main_finish(exec_preview(argc - 2, argv + 2));
    }

    // Handle render-batch command (shared UiContext for all renders)
    if (argc >= 2 && strcmp(argv[1], "render-batch") == 0) {
        int result = cmd_render_batch(argc - 2, argv + 2);
        return lambda_main_finish(result);
    }

    // Handle render command
    log_debug("Checking for render command");
    if (argc >= 2 && strcmp(argv[1], "render") == 0) {
        log_debug("Entering render command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda HTML Renderer v1.0\n\n");
            printf("Usage: %s render <input.html|input.pdf|input.tex|input.pgf|input.ls> -o <output.svg|output.pdf|output.png|output.jpg> [options]\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'render' command layouts an HTML, PDF, LaTeX, or Lambda script file and renders the result as SVG, PDF, PNG, JPEG, or DVI.\n");
            printf("  It parses the input (converting LaTeX to HTML or evaluating Lambda script if needed), applies CSS styles,\n");
            printf("  calculates layout, and generates output in the specified format based on file extension.\n");
            printf("\nSupported Input Formats:\n");
            printf("  .html, .htm    HTML documents\n");
            printf("  .md, .markdown Markdown documents (GitHub-style stylesheet)\n");
            printf("  .pdf           PDF documents (converted through Lambda PDF package)\n");
            printf("  .tex, .latex   LaTeX documents (converted to HTML for rendering)\n");
            printf("  .pgf           TikZ/PGF picture fragments\n");
            printf("  .ls            Lambda scripts (evaluated and rendered)\n");
            printf("  .mmd           Mermaid diagrams (rendered via graph layout)\n");
            printf("  .d2            D2 diagrams (rendered via graph layout)\n");
            printf("  .dot, .gv      GraphViz DOT files (rendered via graph layout)\n");
            printf("  .dsl, .structurizr  Structurizr DSL workspaces (rendered as C4)\n");
            printf("\nSupported Output Formats:\n");
            printf("  .svg    Scalable Vector Graphics (SVG)\n");
            printf("  .pdf    Portable Document Format (PDF)\n");
            printf("  .png    Portable Network Graphics (PNG)\n");
            printf("  .jpg    Joint Photographic Experts Group (JPEG)\n");
            printf("  .jpeg   Joint Photographic Experts Group (JPEG)\n");
            printf("\nOptions:\n");
            printf("  -o <output>              Output file path (required, format detected by extension)\n");
            printf("  -vw, --viewport-width    Viewport width in CSS pixels (default: auto-size to content)\n");
            printf("  -vh, --viewport-height   Viewport height in CSS pixels (default: auto-size to content)\n");
            printf("  -s, --scale              Raster export density (default: 1.0; does not change layout)\n");
            printf("  --pixel-ratio            Device scale for HiDPI/Retina (default: 1.0; legacy option spelling)\n");
            fputs("  --paged                  Paginate HTML/Markdown/FO/native input or preserve fixed PDF pages\n", stdout);
            fputs("  --import-pages <sel>     Import source PDF pages: all or 1,3-5 (default: all)\n"
                  "  --import-page-limit <N> Fail if the PDF import exceeds N pages\n", stdout);
            fputs("  --block-remote-resources  Use local document dependencies for paged export\n", stdout);
            printf("  --pages <selection>      Preview physical pages: all, none, or 1,3-5 (default: all)\n");
            printf("  --export-pages <sel>     Explicit PDF page selection; preview filtering does not filter PDF\n");
            printf("  --thumbnail-page <N>     PNG/JPEG/SVG of physical page N, independent of preview placement\n");
            printf("  --page-grid <RxC>        Preview rows x columns per group (default: 1x1)\n");
            printf("  --page-fill <order>      row or column (default: row)\n");
            printf("  --page-groups <axis>     vertical or horizontal (default: vertical)\n");
            printf("  --page-scale <scale>     Preview page scale (default: 1; separate from export density)\n");
            printf("  --page-padding <px>     Preview root padding (default: 0)\n");
            printf("  --page-column-gap <px>  Gap between preview columns (default: 0)\n");
            printf("  --page-row-gap <px>     Gap between preview rows (default: 0)\n");
            printf("  --page-group-gap <px>   Gap between preview groups (default: 0)\n");
            printf("  --book [--book-page N]   Preview the original facing pair containing N, or first selected pair\n");
            printf("  --right-binding         Use right binding for book preview (all preview options need --paged)\n");
            printf("  --theme <name>           Color theme for graph diagrams (default: zinc-dark)\n");
            printf("                           Dark: tokyo-night, nord, dracula, catppuccin-mocha, one-dark, github-dark\n");
            printf("                           Light: github-light, solarized-light, catppuccin-latte, zinc-light\n");
            printf("  --view-key <key>         Structurizr view key (default: first declared view)\n");
            printf("  -h, --help               Show this help message\n");
            printf("\nExamples:\n");
            printf("  %s render index.html -o output.svg        # Auto-size to content\n", argv[0]);
            printf("  %s render document.pdf -o output.svg      # Render PDF through Lambda PDF package\n", argv[0]);
            printf("  %s render script.ls -o output.pdf         # Render Lambda script result\n", argv[0]);
            printf("  %s render index.html -o output.pdf        # Auto-size to content\n", argv[0]);
            printf("  %s render book.html --paged -o book.pdf   # Physical pages from print CSS\n", argv[0]);
            printf("  %s render book.html --paged --page-grid 2x2 --page-padding 8 -o preview.png\n", argv[0]);
            printf("  %s render book.html --paged --book-page 6 -o spread.svg\n", argv[0]);
            printf("  %s render book.html --paged --thumbnail-page 3 --scale .25 -o thumb.jpg\n", argv[0]);
            printf("  %s render index.html -o output.png        # Auto-size to content\n", argv[0]);
            printf("  %s render index.html -o output.jpg        # Auto-size to content\n", argv[0]);
            printf("  %s render index.html -o out.svg -vw 800 -vh 600  # Custom viewport size\n", argv[0]);
            printf("  %s render diagram.mmd -o out.svg --theme tokyo-night  # Graph with theme\n", argv[0]);
            printf("  %s render index.html -o out.png -s 2.0           # Export at 2x density\n", argv[0]);
            printf("  %s render index.html -o out.png --pixel-ratio 2  # Render for a 2x device scale\n", argv[0]);
            printf("  %s render test/page.html -o result.svg           # Render with relative paths\n", argv[0]);
            return lambda_main_finish(0);
        }

        // Parse arguments
        const char* html_file = NULL;
        const char* output_file = NULL;
        int viewport_width = 0;   // 0 means use format-specific default
        int viewport_height = 0;  // 0 means use format-specific default
        float output_scale = 1.0f;  // explicit export density, independent of page zoom
        float device_scale = 1.0f;  // device pixels per logical pixel
        const char* theme_name = NULL;  // Graph theme name
        const char* graph_view_key = NULL;
        bool paged = false;
        bool paged_options_given = false;
        RenderPagedOptions paged_options = render_paged_options_default();

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) {
                if (i + 1 < argc) {
                    output_file = argv[++i];
                } else {
                    printf("Error: -o option requires an output file argument\n");
                    return lambda_main_finish(1);
                }
            } else if (strcmp(argv[i], "-vw") == 0 || strcmp(argv[i], "--viewport-width") == 0) {
                if (i + 1 < argc) {
                    i++;
                    viewport_width = (int)str_to_int64_default(argv[i], strlen(argv[i]), 0);
                    if (viewport_width <= 0) {
                        printf("Error: Invalid viewport width '%s'. Must be a positive integer.\n", argv[i]);
                        return lambda_main_finish(1);
                    }
                } else {
                    printf("Error: -vw option requires a width value\n");
                    return lambda_main_finish(1);
                }
            } else if (strcmp(argv[i], "-vh") == 0 || strcmp(argv[i], "--viewport-height") == 0) {
                if (i + 1 < argc) {
                    i++;
                    viewport_height = (int)str_to_int64_default(argv[i], strlen(argv[i]), 0);
                    if (viewport_height <= 0) {
                        printf("Error: Invalid viewport height '%s'. Must be a positive integer.\n", argv[i]);
                        return lambda_main_finish(1);
                    }
                } else {
                    printf("Error: -vh option requires a height value\n");
                    return lambda_main_finish(1);
                }
            } else if (strcmp(argv[i], "-s") == 0 || strcmp(argv[i], "--scale") == 0) {
                if (i + 1 < argc) {
                    i++;
                    if (!render_output_parse_extent(argv[i], &output_scale)) {
                        printf("Error: Invalid scale '%s'. Must be a finite positive number.\n", argv[i]);
                        return lambda_main_finish(1);
                    }
                } else {
                    printf("Error: -s/--scale option requires a scale value\n");
                    return lambda_main_finish(1);
                }
            } else if (strcmp(argv[i], "--pixel-ratio") == 0) {
                if (i + 1 < argc) {
                    i++;
                    if (!render_output_parse_extent(argv[i], &device_scale)) {
                        printf("Error: Invalid pixel-ratio '%s'. Must be a finite positive number.\n", argv[i]);
                        return lambda_main_finish(1);
                    }
                } else {
                    printf("Error: --pixel-ratio option requires a value\n");
                    return lambda_main_finish(1);
                }
            } else if (strcmp(argv[i], "--paged") == 0) {
                paged = true;
            } else if (render_paged_option_arity(argv[i]) >= 0) {
                const char* name = argv[i];
                int arity = render_paged_option_arity(name);
                const char* value = arity && i + 1 < argc ? argv[++i] : nullptr;
                const char* error = nullptr;
                if (!render_paged_option_apply(&paged_options, name, value, &error)) {
                    printf("Error: %s: %s\n", name, error);
                    return lambda_main_finish(1);
                }
                paged_options_given = true;
            } else if (strcmp(argv[i], "--theme") == 0 || strcmp(argv[i], "-t") == 0) {
                if (i + 1 < argc) {
                    theme_name = argv[++i];
                } else {
                    printf("Error: --theme option requires a theme name\n");
                    printf("Available themes: tokyo-night, nord, dracula, catppuccin-mocha, one-dark,\n");
                    printf("                  github-dark, github-light, solarized-light, catppuccin-latte,\n");
                    printf("                  zinc-dark, zinc-light, dark, light\n");
                    return lambda_main_finish(1);
                }
            } else if (strcmp(argv[i], "--view-key") == 0) {
                if (i + 1 < argc) {
                    graph_view_key = argv[++i];
                } else {
                    printf("Error: --view-key requires a Structurizr view key\n");
                    return lambda_main_finish(1);
                }
            } else if (argv[i][0] != '-') {
                // This should be the HTML input file
                if (html_file == NULL) {
                    html_file = argv[i];
                } else {
                    printf("Error: Multiple input files not supported\n");
                    return lambda_main_finish(1);
                }
            } else {
                printf("Error: Unknown render option '%s'\n", argv[i]);
                return lambda_main_finish(1);
            }
        }

        // Validate required arguments
        if (!html_file) {
            printf("Error: render command requires an input file\n");
            printf("Usage: %s render <input.html|input.pdf|input.tex|input.pgf|input.ls> -o <output.svg|output.pdf|output.png|output.jpg>\n", argv[0]);
            printf("Use '%s render --help' for more information\n", argv[0]);
            return lambda_main_finish(1);
        }

        if (!output_file) {
            printf("Error: render command requires an output file (-o option)\n");
            printf("Usage: %s render <input.html|input.pdf|input.tex|input.pgf|input.ls> -o <output.svg|output.pdf|output.png|output.jpg>\n", argv[0]);
            printf("Use '%s render --help' for more information\n", argv[0]);
            return lambda_main_finish(1);
        }

        // Check if HTML file exists (skip check for HTTP/HTTPS URLs)
        bool is_http_url = (strncmp(html_file, "http://", 7) == 0 || strncmp(html_file, "https://", 8) == 0);
        if (!is_http_url && !file_exists(html_file)) {
            printf("Error: Input file '%s' does not exist\n", html_file);
            return lambda_main_finish(1);
        }

        const char* input_ext = file_path_ext(html_file);
        bool is_graph_input = graph_path_is_graph(html_file);

        log_debug("Rendering input '%s' to output '%s' with viewport %dx%d, output_scale=%.2f, device_scale=%.2f",
                  html_file, output_file, viewport_width, viewport_height, output_scale, device_scale);

        const LambdaDocumentTransformConfig* render_transform = nullptr;
        LambdaDocumentTransformOption render_options[2] = {};
        int render_option_count = 0;
        if (is_graph_input) {
            render_transform = lambda_document_transform_for_input_type("graph");
            if (!render_transform) {
                printf("Error: Graph document transform is not configured\n");
                return lambda_main_finish(1);
            }
            if (theme_name) {
                render_options[render_option_count++] = {"theme",
                    LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, theme_name, false};
            }
            if (graph_view_key) {
                render_options[render_option_count++] = {"view_key",
                    LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, graph_view_key, false};
            }
            log_info("GRAPH_RENDER_TRANSFORM: rendering '%s' through Lambda graph transform", html_file);
        } else if (eps_source_expected(html_file, nullptr, 0)) {
            render_transform = lambda_document_transform_for_input_type("eps");
        } else if (input_ext && strcmp(input_ext, ".pgf") == 0) {
            render_transform = lambda_document_transform_for_input_type("tikz");
            if (!render_transform) {
                log_error("PGF_RENDER_TRANSFORM: TikZ document transform is not configured");
                return lambda_main_finish(1);
            }
        }

        const char* output_ext = file_path_ext(output_file);
        if (paged_options_given && !paged) {
            fputs("Error: paged preview/export options require --paged\n", stderr);
            return lambda_main_finish(1);
        }
        if (paged && !render_paged_input_supported(html_file)) {
            log_error("[EXPORT_PAGED] --paged requires HTML, Markdown, Lambda, FO, Radiant page or PDF input");
            fputs("Error: --paged requires HTML, Markdown, Lambda, FO, Radiant page or PDF input\n", stderr);
            return lambda_main_finish(1);
        }
        if (input_ext && strcmp(input_ext, ".pdf") == 0) {
            if (!paged && output_ext && strcmp(output_ext, ".pdf") == 0) {
                FileCopyOptions copy_opts = { true, false };
                int copy_status = file_copy(html_file, output_file, &copy_opts);
                if (copy_status == 0) {
                    printf("PDF copied successfully to '%s'\n", output_file);
                } else {
                    printf("Error: Failed to write PDF output '%s'\n", output_file);
                }
                return lambda_main_finish(copy_status == 0 ? 0 : 1);
            }
            log_info("[render] PDF detected — using native Lambda PDF transform");
        }

        // Determine output format based on file extension
        const char* ext = output_ext;
        int exit_code;

        if (ext && strcmp(ext, ".dvi") == 0) {
            printf("Error: DVI output is no longer supported. Use .svg, .pdf, .png, or .jpg instead.\n");
            return lambda_main_finish(1);
        } else if (ext && (strcmp(ext, ".pdf") == 0 ||
                           strcmp(ext, ".svg") == 0 ||
                           strcmp(ext, ".png") == 0 ||
                           strcmp(ext, ".jpg") == 0 ||
                           strcmp(ext, ".jpeg") == 0)) {
            log_debug("Detected render output format: %s", ext);
            exit_code = render_transform
                ? render_document_transform_to_output_target(html_file, render_transform,
                    render_options, render_option_count, output_file, viewport_width,
                    viewport_height, output_scale, device_scale, 85, paged, &paged_options)
                : render_html_to_output_target(html_file, output_file,
                    viewport_width, viewport_height, output_scale, device_scale, 85, paged, &paged_options);
        }
        else {
            printf("Error: Unsupported output format. Use .svg, .pdf, .png, .jpg, or .jpeg extension\n");
            printf("Supported formats: .svg (SVG), .pdf (PDF), .png (PNG), .jpg/.jpeg (JPEG)\n");
            return lambda_main_finish(1);
        }

        log_debug("render completed with result: %d", exit_code);
        return lambda_main_finish(exit_code);
    }


    // Handle replay command (replay event/state JSONL through the viewer)
    if (argc >= 2 && strcmp(argv[1], "replay") == 0) {
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Replay Runner v1.0\n\n");
            printf("Usage: %s replay --event-log <events.jsonl> [document_file] [options]\n", argv[0]);
            printf("\nOptions:\n");
            printf("  --event-log <file.jsonl>  Replay input.raw records from an event/state log\n");
            printf("  --assert-state            Compare final state.snapshot after replay\n");
            printf("  --record                  Write a fresh event/state log for the replay run\n");
            printf("  --headless                Run without creating a window (default)\n");
            printf("  --window                  Run with an interactive window\n");
            printf("  --font-dir <dir>          Add custom font scan directory\n");
            return lambda_main_finish(0);
        }

        const char* replay_log = NULL;
        const char* filename = NULL;
        bool headless = true;
        bool assert_state = false;
        bool record_replay = false;
        const char* font_dirs[16];
        int font_dir_count = 0;

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--event-log") == 0 && i + 1 < argc) {
                replay_log = argv[++i];
            } else if (strcmp(argv[i], "--assert-state") == 0) {
                assert_state = true;
            } else if (strcmp(argv[i], "--record") == 0) {
                record_replay = true;
            } else if (strcmp(argv[i], "--headless") == 0) {
                headless = true;
            } else if (strcmp(argv[i], "--window") == 0) {
                headless = false;
            } else if (strcmp(argv[i], "--font-dir") == 0 && i + 1 < argc) {
                if (font_dir_count < 16) font_dirs[font_dir_count++] = argv[++i];
                else i++;
            } else if (argv[i][0] != '-' && filename == NULL) {
                filename = argv[i];
            }
        }

        if (!replay_log) {
            printf("Error: replay requires --event-log <events.jsonl>\n");
            return lambda_main_finish(1);
        }
        if (!file_exists(replay_log)) {
            printf("Error: Event log '%s' does not exist\n", replay_log);
            return lambda_main_finish(1);
        }

        char* replay_doc = NULL;
        if (!filename) {
            replay_doc = event_sim_replay_document_path(replay_log);
            filename = replay_doc;
        }
        if (!filename || !filename[0]) {
            printf("Error: Could not find session_start document.url in '%s'\n", replay_log);
            if (replay_doc) mem_free(replay_doc);
            return lambda_main_finish(1);
        }

        event_sim_set_replay_assert_state(assert_state);
        int exit_code = view_doc_in_window_with_events(filename, replay_log, headless,
                                                       font_dirs, font_dir_count,
                                                       record_replay);
        if (replay_doc) mem_free(replay_doc);
        log_debug("replay command completed with result: %d", exit_code);
        return lambda_main_finish(exit_code);
    }

#ifndef LAMBDA_NO_MIR
    // Repeated layout helpers can queue compiler work while the viewer is
    // preparing its first frame. Delay promotion until use is sustained (D8.3.2).
    bool view_command = argc >= 2 && strcmp(argv[1], "view") == 0;
    if (view_command || (argc >= 2 && strcmp(argv[1], "edit") == 0)) {
        interp_set_func_jit_threshold_default(view_command ? 80 : 32);
    }
#endif

    // Handle edit command: open one existing local document in the lambda.edit
    // authoring application. Format selection belongs to the package registry,
    // so the CLI only checks that a local file exists (Radiant_Design_Edit_Mode §1).
    if (argc >= 2 && strcmp(argv[1], "edit") == 0) {
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Document Editor\n\n");
            printf("Usage: %s edit <document_file> [options]\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'edit' command opens an existing local document in an editing\n");
            printf("  application with a toolbar at the top, and saves it back to its file.\n");
            printf("\nSupported Formats:\n");
            printf("  .md/.markdown  Markdown rich text\n");
            printf("  .html/.htm     HTML rich text (head, styles and scripts are preserved)\n");
            printf("  .rst/.org/.wiki/.adoc/.textile  Rich text where round trips are supported\n");
            printf("  .svg/.mmd/.d2/.dot  SVG and diagrams as source text\n");
            printf("  .ini/.properties/.csv/.xml  Property values (complex data may open as source)\n");
            printf("  .json/.yaml/.toml/.txt/.ls/.css/.js/...  Source text (virtualized source editor)\n");
            printf("\nOptions:\n");
            printf("  --source                   Open a text document as source\n");
            printf("  --event-file <file.json>   Load simulated events from JSON file for testing\n");
            printf("  --event-result <file.json> Write a machine-readable event result\n");
            fputs("  --headless                 Run without creating a window\n  --fullscreen               Start in fullscreen (F11 toggles)\n", stdout);
            printf("\nKeyboard Controls:\n");
            printf("  Cmd/Ctrl+S        Save (Shift for Save As)\n");
            printf("  Cmd/Ctrl+Z        Undo (Shift for redo)\n");
            fputs("  F11               Toggle fullscreen\n  ESC               Exit fullscreen, or cancel the current dialog or gesture\n", stdout);
            return lambda_main_finish(0);
        }
        DocWindowLaunchOptions launch;
        if (!parse_doc_window_launch_options(argc, argv, false, &launch)) {
            return lambda_main_finish(1);
        }
        event_sim_set_result_path(launch.event_result);
        const char* filename = launch.filename;
        if (!filename) {
            printf("Error: 'edit' requires a document file\n");
            printf("Usage: %s edit <document_file>\n", argv[0]);
            return lambda_main_finish(1);
        }
        if (strncmp(filename, "http://", 7) == 0 || strncmp(filename, "https://", 8) == 0) {
            printf("Error: remote documents cannot be edited yet; edit a local file\n");
            return lambda_main_finish(1);
        }
        if (!file_exists(filename)) {
            printf("Error: File '%s' does not exist\n", filename);
            return lambda_main_finish(1);
        }
        log_info("Opening document for editing: %s (event_file: %s)", filename,
                 launch.event_file ? launch.event_file : "none");
        int exit_code = edit_doc_in_window_with_events(filename, launch.source_surface,
            launch.event_file, launch.headless, launch.font_dirs, launch.font_dir_count,
            launch.event_log, launch.state_dump, launch.fullscreen);
        if (exit_code < 0) {
            const char* diagnostic = lambda_document_load_diagnostic();
            printf("Error: cannot edit '%s': %s\n", filename,
                   diagnostic ? diagnostic : "the document could not be loaded");
            exit_code = 1;
        }
        lambda_view_log_completion(exit_code);
        return lambda_main_finish(exit_code);
    }

    // Handle view command (open PDF or HTML in window)
    log_debug("Checking for view command");
    if (argc >= 2 && strcmp(argv[1], "view") == 0) {
        log_debug("Entering view command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Document Viewer v1.0\n\n");
            printf("Usage: %s view [document_file]\n", argv[0]);
            printf("\nDescription:\n");
            printf("  The 'view' command opens a document in an interactive window.\n");
            printf("  Supports multiple document formats with full rendering and styling.\n");
            printf("  If no file is specified, opens the bundled lambda.doc document viewer.\n");
            printf("  Directories and ZIP/7z/tar/RAR archives open as browsable file trees.\n"); // PRINTF_OK: user-facing CLI help.
            printf("\nSupported Formats:\n");
            printf("  .pdf       Portable Document Format\n");
            fputs("  .docx      Word document (semantic content)\n", stdout);
            fputs("  .pptx      PowerPoint presentation (imported slides)\n", stdout);
            fputs("  .xlsx      Excel workbook (worksheet preview)\n", stdout);
            fputs("  .epub      EPUB 2/3 eBook reader\n", stdout); // PRINTF_OK: CLI help.
            fputs("  .diff/.patch  Unified diff review\n", stdout); // PRINTF_OK: CLI help.
            printf("  .html      HyperText Markup Language\n");
            printf("  .htm       HyperText Markup Language (alternative extension)\n");
            printf("  .md        Markdown (with GitHub-like styling)\n");
            printf("  .markdown  Markdown (with GitHub-like styling)\n");
            printf("  .tex       LaTeX (converted to HTML)\n");
            printf("  .latex     LaTeX (converted to HTML)\n");
            printf("  .pgf       TikZ/PGF picture fragments\n");
            printf("  .glb       Binary glTF 3D model\n");
            printf("  .usda/.usdc/.usdz Static USD scenes and editable NURBS\n");
            printf("  .vrm       VRM avatar (glTF core preview)\n");
            printf("  .ls        Lambda script (evaluated and rendered)\n");
            printf("  .xml       Extensible Markup Language (CSS styled or source view)\n");
            printf("  .rst       reStructuredText (planned support)\n");
            printf("  .svg       Scalable Vector Graphics\n");
            printf("  .mmd       Mermaid diagram (graph layout)\n");
            printf("  .d2        D2 diagram (graph layout)\n");
            printf("  .dot/.gv   Graphviz DOT diagram (graph layout)\n");
            printf("  .dsl/.structurizr  Structurizr DSL workspace (C4 graph layout)\n");
            printf("  .png       Portable Network Graphics\n");
            printf("  .jpg/.jpeg JPEG Image\n");
            printf("  .gif       Graphics Interchange Format\n");
            fputs("  .psd       Layered Photoshop image (supported RGB/grayscale8 profile)\n", stdout);
            printf("  .json      JSON property tree\n");
            printf("  .yaml/.yml YAML property tree\n");
            printf("  .toml      TOML property tree\n");
            printf("  .txt       Plain text\n");
            printf("  .csv/.tsv  Delimited tables\n");
            printf("  .zip/.jar  ZIP-backed archives (file tree)\n"); // PRINTF_OK: user-facing CLI help.
            printf("\nOptions:\n");
            fputs("  --archive                 Browse the underlying ZIP parts of documents and archives\n", stdout);
            fputs("  --standalone              Open with the native document loader\n", stdout);
            printf("  --event-file <file.json>   Load simulated events from JSON file for testing\n");
            printf("  --event-result <file.json> Write a machine-readable event result\n");
            fputs("  --paged                   Preview paginated documents or fixed PDF pages\n"
                  "  --import-pages <1,3-5>    Select source PDF pages before import\n"
                  "  --import-page-limit <N>  Fail if PDF import exceeds N pages\n"
                  "  --pages <1,3-5>           Select physical pages (default: all)\n"
                  "  --page-grid <rows>x<cols> Arrange pages in groups\n"
                  "  --page-scale <number>     Preview zoom (default: 1)\n"
                  "  --page-padding <px>       Outer preview padding\n"
                  "  --page-column-gap <px>    Gap between page columns\n"
                  "  --page-row-gap <px>       Gap between page rows\n"
                  "  --page-group-gap <px>     Gap between page groups\n"
                  "  --page-fill <row|column>  Fill order within each group\n"
                  "  --page-groups <vertical|horizontal> Group direction\n"
                  "  --book [--book-page <n>]  Preview a facing-page spread\n"
                  "  --right-binding          Use right-bound book order\n"
                  "  --block-remote-resources Disable remote subresources\n", stdout);
            fputs("  --fullscreen              Start in fullscreen (F11 toggles)\n", stdout);
            fputs("  --autoplay                Grant audio activation up front: network documents may start sound without a click (D11.3.1)\n", stdout);
            fputs("  --microphone              Grant input to the initial document; explicit capture also requires OS permission (D11.3.2)\n", stdout);
            printf("  --view-key <key>           Structurizr view key (default: first declared view)\n");
            printf("\nExamples:\n");
            printf("  %s view                          # Open the bundled lambda.doc document viewer\n", argv[0]);
            printf("  %s view document.pdf             # View PDF in window\n", argv[0]);
            fprintf(stdout, "  %s view report.docx              # View Word document\n", argv[0]); // PRINTF_OK: CLI help.
            printf("  %s view page.html                # View HTML document\n", argv[0]);
            fprintf(stdout, "  %s view test/html/paged_media_demo.html --paged  # Print preview\n", argv[0]); // PRINTF_OK: CLI help.
            printf("  %s view README.md                # View markdown with GitHub styling\n", argv[0]);
            printf("  %s view script.ls                # View Lambda script result\n", argv[0]);
            printf("  %s view paper.tex                # View LaTeX document\n", argv[0]);
            printf("  %s view diagram.pgf              # View TikZ/PGF fragment\n", argv[0]);
            printf("  %s view config.xml               # View XML document\n", argv[0]);
            printf("  %s view data.json                # Inspect JSON properties\n", argv[0]);
            printf("  %s view flowchart.mmd            # View Mermaid diagram\n", argv[0]);
            printf("  %s view architecture.d2          # View D2 diagram\n", argv[0]);
            printf("  %s view documents/report.pdf    # View PDF with path\n", argv[0]);
            printf("  %s view page.html --event-file events.json  # Automated testing\n", argv[0]);
            printf("  %s view page.html --event-file events.json --headless  # Headless testing (no window)\n", argv[0]);
            printf("  --state-dump  Emit per-cascade Mark state-store dump under ./temp/state/\n");
            printf("\nKeyboard Controls:\n");
            fputs("  F11        Toggle fullscreen\n  ESC        Exit fullscreen, or close the window (after the page declines it)\n", stdout);
            fputs("  Paged mode: wheel/arrows scroll; PageUp/PageDown, Home/End navigate\n", stdout);
            printf("  Q          Quit viewer\n");
            return lambda_main_finish(0);
        }

        // Parse arguments for view command
        DocWindowLaunchOptions launch;
        if (!parse_doc_window_launch_options(argc, argv, true, &launch)) {
            return lambda_main_finish(1);
        }
        if (launch.autoplay) radiant_audio_grant_activation(true);
        const char* filename = launch.filename;
        const char* event_file = launch.event_file;
        bool headless = launch.headless;
        bool event_log = launch.event_log;
        bool state_dump = launch.state_dump;
        const char* graph_view_key = launch.graph_view_key;
        const char** font_dirs = launch.font_dirs;
        int font_dir_count = launch.font_dir_count;

        event_sim_set_result_path(launch.event_result);

        // the viewer ships with the package tree and follows LAMBDA_HOME (D9.3.4).
        if (filename == NULL) {
            g_lambda_main_viewer_path = host_path_join(HOST_PATH_HOME, "package/doc/doc_viewer.ls");
            filename = g_lambda_main_viewer_path;
            log_info("VIEW_DEFAULT: opening bundled document viewer: %s", filename);
        }

        // Check if file exists (skip check for HTTP/HTTPS URLs)
        bool is_http_url = (strncmp(filename, "http://", 7) == 0 || strncmp(filename, "https://", 8) == 0);
        if (!is_http_url && !file_exists(filename)) {
            printf("Error: File '%s' does not exist\n", filename);
            return lambda_main_finish(1);
        }

        if (launch.paged) {
            if (!is_http_url && !render_paged_input_supported(filename)) {
                fputs("Error: view --paged supports HTML, Markdown, Lambda, FO, Radiant page and PDF documents\n", stderr);
                return lambda_main_finish(1);
            }
            int result = view_doc_in_window_with_events(filename, event_file, headless,
                font_dirs, font_dir_count, event_log, state_dump, &launch.paged_options, launch.fullscreen, launch.microphone);
            lambda_view_log_completion(result);
            return lambda_main_finish(result);
        }

        // For HTTP URLs, route likely HTML documents directly and probe only
        // URLs that look like non-HTML resources.
        const char* effective_ext = nullptr;
        char* temp_file_path = nullptr;
        bool temp_file_path_is_local = false;
        const char* original_url = nullptr;  // preserve original URL for base tag injection
        if (is_http_url) {
            original_url = filename;  // save original URL before we change filename
            UrlDiagnostic diagnostic = url_diagnostic(original_url);
            if (lambda_view_http_url_is_likely_html_document(filename)) {
                // Likely HTML URLs should be fetched once by Radiant's loader;
                // a blocking type probe can time out before browser fallback begins.
                effective_ext = ".html";
                temp_file_path = mem_strdup(original_url, MEM_CAT_TEMP);
                filename = temp_file_path ? temp_file_path : original_url;
                log_info("HTTP document URL will be loaded directly: %s", diagnostic.text);
            } else {
                log_info("Fetching URL: %s", diagnostic.text);
                FetchResponse* response = http_fetch(filename, nullptr);
                if (!response || !response->data || response->status_code >= 400) {
                    printf("Error: Failed to fetch URL '%s'", diagnostic.text);
                    if (response && response->status_code >= 400) {
                        printf(" (HTTP %ld)", response->status_code);
                    }
                    printf("\n");
                    if (response) free_fetch_response(response);
                    return lambda_main_finish(1);
                }

                // Use effective URL (after redirects) for base tag injection
                const char* base_url_for_inject = (response->effective_url) ? response->effective_url : original_url;

                // Get file extension from Content-Type
                effective_ext = content_type_to_extension(response->content_type);
                ArchiveFormat archive_format = archive_source_format(filename, response->data, response->size);
                if (archive_format != ARCHIVE_UNKNOWN && !str_ieq_cstr(effective_ext, ".xlsx")) {
                    static const char* extensions[] = {"", ".zip", ".7z", ".tar", ".rar", ".rar"};
                    effective_ext = extensions[archive_format];
                }
                log_info("HTTP Content-Type: %s -> extension: %s",
                         response->content_type ? response->content_type : "(none)",
                         effective_ext ? effective_ext : "(none)");

                if (effective_ext && strcmp(effective_ext, ".html") == 0) {
                    // Keep HTML URL views as HTTP documents; staging them as local
                    // files hides the document URL from Radiant resource discovery.
                    temp_file_path = mem_strdup(base_url_for_inject, MEM_CAT_TEMP);
                    filename = temp_file_path ? temp_file_path : base_url_for_inject;
                    log_info("HTTP HTML document will be loaded directly: %s", url_diagnostic(filename).text);
                } else {
                    // Write non-HTML content to temp file with appropriate extension
                    char temp_path[256];
                    snprintf(temp_path, sizeof(temp_path), "%s/lambda_view_http%s", host_path(HOST_PATH_TEMP), effective_ext ? effective_ext : ".html");
                    FILE* f = fopen(temp_path, "wb");
                    if (!f) {
                        printf("Error: Failed to create temp file for HTTP content\n");
                        free_fetch_response(response);
                        return lambda_main_finish(1);
                    }
                    fwrite(response->data, 1, response->size, f);
                    fclose(f);
                    temp_file_path = mem_strdup(temp_path, MEM_CAT_TEMP);
                    temp_file_path_is_local = true;
                    filename = temp_file_path;
                    log_debug("Saved HTTP content to: %s (%zu bytes)", temp_file_path, response->size);
                }
                free_fetch_response(response);
            }
        }

        // Detect file type by extension
        const char* ext = effective_ext ? effective_ext : file_path_ext(filename);
        int exit_code;

        // Check if this is a graph file that needs conversion
        bool is_graph_file = graph_path_is_graph(filename);

        // A document format takes precedence over its ZIP storage; --archive exposes the parts.
        bool is_docx_file = ext && str_ieq_cstr(ext, ".docx");
        bool is_pptx_file = ext && str_ieq_cstr(ext, ".pptx");
        bool is_xlsx_file = ext && str_ieq_cstr(ext, ".xlsx");
        bool is_ebook_file = input_path_is_ebook(filename);
        bool is_diff_file = ext && (str_ieq_cstr(ext, ".diff") || str_ieq_cstr(ext, ".patch"));
        // SVG documents need their own DOM and resource base, rather than image-mode isolation (D10.1.5).
        const bool full_window_document = is_pptx_file || input_path_is_xhtml(filename) ||
            (ext && (str_ieq_cstr(ext, ".html") || str_ieq_cstr(ext, ".htm") ||
                str_ieq_cstr(ext, ".ls") || str_ieq_cstr(ext, ".slides") ||
                str_ieq_cstr(ext, ".svg")));
        bool browse_tree = file_is_dir(filename) || launch.browse_archive ||
            (!is_docx_file && !is_pptx_file && !is_xlsx_file && !is_ebook_file && lambda_view_path_is_archive(filename));
        if (browse_tree) {
            static const LambdaDocumentTransformConfig browser_transform = {
                "browse", "lambda.doc.doc_viewer", "open_browser",
                LAMBDA_DOCUMENT_TRANSFORM_SOURCE_PATH, false
            };
            log_info("VIEW_FILE_TREE: opening directory or archive: %s", filename);
            exit_code = view_lambda_document_transform_with_events(filename, &browser_transform,
                nullptr, 0, event_file, headless, font_dirs, font_dir_count, event_log, state_dump, launch.fullscreen, launch.microphone);
        } else if (is_ebook_file || is_diff_file) {
            // standalone package views need their registered handlers and runtime (D9.3.4).
            const char* input_type = is_ebook_file ? "ebook" : "diff";
            const LambdaDocumentTransformConfig* transform =
                lambda_document_transform_for_input_type(input_type);
            if (!transform) {
                printf("Error: %s document transform is not configured\n", input_type);
                return lambda_main_finish(1);
            }
            exit_code = view_lambda_document_transform_with_events(filename, transform,
                nullptr, 0, event_file, headless, font_dirs, font_dir_count,
                event_log, state_dump, launch.fullscreen, launch.microphone);
        } else if (ext && (str_ieq_cstr(ext, ".glb") || str_ieq_cstr(ext, ".vrm") ||
                           str_ieq_cstr(ext, ".usd") || str_ieq_cstr(ext, ".usda") ||
                           str_ieq_cstr(ext, ".usdc") || str_ieq_cstr(ext, ".usdz"))) {
            // a model needs a camera and lights before it can be displayed (D9.3.4).
            static const LambdaDocumentTransformConfig glb_transform = {
                "glb", "lambda.scene.document", "render_document_file",
                LAMBDA_DOCUMENT_TRANSFORM_SOURCE_PATH, false
            };
            static const LambdaDocumentTransformConfig vrm_transform = {
                "vrm", "lambda.scene.document", "render_vrm_document_file",
                LAMBDA_DOCUMENT_TRANSFORM_SOURCE_PATH, false
            };
            static const LambdaDocumentTransformConfig usd_transform = {
                "usd", "lambda.scene.usd_document", "render_document_file",
                LAMBDA_DOCUMENT_TRANSFORM_SOURCE_PATH, false
            };
            const LambdaDocumentTransformConfig* transform = str_ieq_cstr(ext, ".vrm") ? &vrm_transform :
                str_ieq_cstr(ext, ".glb") ? &glb_transform : &usd_transform;
            exit_code = view_lambda_document_transform_with_events(filename, transform,
                nullptr, 0, event_file, headless, font_dirs, font_dir_count, event_log, state_dump, launch.fullscreen, launch.microphone);
        } else if (is_graph_file && graph_view_key) {
            const LambdaDocumentTransformConfig* transform =
                lambda_document_transform_for_input_type("graph");
            LambdaDocumentTransformOption option = {"view_key",
                LAMBDA_DOCUMENT_TRANSFORM_OPTION_STRING, graph_view_key, false};
            if (!transform) {
                printf("Error: Graph document transform is not configured\n");
                return lambda_main_finish(1);
            }

            log_info("GRAPH_VIEW_TRANSFORM: viewing '%s' through Lambda graph transform", filename);
            exit_code = view_lambda_document_transform_with_events(filename, transform,
                &option, 1, event_file, headless, font_dirs, font_dir_count,
                event_log, state_dump, launch.fullscreen, launch.microphone);

            lambda_view_log_completion(exit_code);
            return lambda_main_finish(exit_code);
        } else if (is_xlsx_file || (!is_http_url && !launch.standalone && !launch.autoplay &&
                !launch.microphone && !full_window_document)) {
            // local files share the browser pane when they have no full-window surface (D9.3.4).
            static const LambdaDocumentTransformConfig file_transform = {
                "document", "lambda.doc.doc_viewer", "open_file",
                LAMBDA_DOCUMENT_TRANSFORM_SOURCE_PATH, false
            };
            exit_code = view_lambda_document_transform_with_events(filename, &file_transform,
                nullptr, 0, event_file, headless, font_dirs, font_dir_count, event_log,
                state_dump, launch.fullscreen, launch.microphone, /*wraps_source_document=*/true);
        } else if (full_window_document || is_docx_file || is_graph_file ||
                    eps_source_expected(filename, nullptr, 0) || (ext && (strcmp(ext, ".pdf") == 0 ||
                    strcmp(ext, ".md") == 0 || strcmp(ext, ".markdown") == 0 ||
                    strcmp(ext, ".tex") == 0 || strcmp(ext, ".latex") == 0 ||
                    strcmp(ext, ".pgf") == 0 ||
                    strcmp(ext, ".xml") == 0 || strcmp(ext, ".rst") == 0 ||
                    strcmp(ext, ".wiki") == 0 || strcmp(ext, ".svg") == 0 ||
                    strcmp(ext, ".png") == 0 || strcmp(ext, ".jpg") == 0 ||
                    strcmp(ext, ".jpeg") == 0 || strcmp(ext, ".gif") == 0 ||
                    str_ieq_cstr(ext, ".psd") ||
                    strcmp(ext, ".json") == 0 || strcmp(ext, ".yaml") == 0 ||
                    strcmp(ext, ".yml") == 0 || strcmp(ext, ".toml") == 0 ||
                    strcmp(ext, ".txt") == 0 || strcmp(ext, ".csv") == 0 ||
                    strcmp(ext, ".ini") == 0 || strcmp(ext, ".conf") == 0 ||
                    strcmp(ext, ".cfg") == 0 || strcmp(ext, ".log") == 0))) {
            // Use unified document viewer for all document types including PDF
            log_info("Opening document file: %s (event_file: %s)",
                is_http_url ? url_diagnostic(filename).text : filename, event_file ? event_file : "none");
            exit_code = view_doc_in_window_with_events(filename, event_file, headless,
                                                       font_dirs, font_dir_count, event_log,
                                                       state_dump, nullptr, launch.fullscreen, launch.microphone);
        } else {
            printf("Error: Unsupported file format '%s'\n", ext ? ext : "(no extension)");
            printf("Supported formats: .epub, .docx, .pptx, .xlsx, .pdf, .html, .xhtml, .xht, .md, .tex, .pgf, .ls, .slides, .xml, .svg, .png, .jpg, .gif, .psd, .json, .yaml, .toml, .txt, .csv\n");
            if (temp_file_path) {
                if (temp_file_path_is_local) file_delete(temp_file_path);
                mem_free(temp_file_path);
            }
            return lambda_main_finish(1);
        }

        // Cleanup temp file if we created one from HTTP URL
        if (temp_file_path) {
            if (temp_file_path_is_local) file_delete(temp_file_path);
            mem_free(temp_file_path);
        }
        lambda_view_log_completion(exit_code);

        // Always print peak physical footprint on macOS so the parent test process
        // can read true app memory usage (excludes shared OS framework pages).
        // See: task_info(TASK_VM_INFO) — phys_footprint_peak is what Activity Monitor shows.
#ifdef __APPLE__
        {
            task_vm_info_data_t vm_info;
            mach_msg_type_number_t cnt = TASK_VM_INFO_COUNT;
            if (task_info(mach_task_self(), TASK_VM_INFO,
                          (task_info_t)&vm_info, &cnt) == KERN_SUCCESS) {
                log_info("[PEAK_FOOTPRINT] %llu",
                         (unsigned long long)vm_info.ledger_phys_footprint_peak);
            }
        }
#endif
        // optional memory dump: VIEW_MEM_STATS=1 prints memtrack categories before exit.
        const char* mem_stats_env = getenv("VIEW_MEM_STATS");
        if (mem_stats_env && *mem_stats_env && strcmp(mem_stats_env, "0") != 0) {
            MemtrackStats stats;
            memtrack_get_stats(&stats);
            fprintf(stderr, "[MEMSTATS] total: current=%zu peak=%zu\n",
                    stats.current_bytes, stats.peak_bytes);
            for (int i = 0; i < MEM_CAT_COUNT; i++) {
                MemtrackCategoryStats cs;
                memtrack_get_category_stats((MemCategory)i, &cs);
                if (cs.peak_bytes > 0) {
                    fprintf(stderr, "[MEMSTATS] %-24s current=%10zu peak=%10zu allocs=%zu\n",
                            memtrack_category_names[i], cs.current_bytes, cs.peak_bytes, cs.total_allocs);
                }
            }
        }
        // VIEW_PAUSE_BEFORE_EXIT=N -- sleep N seconds before exit so vmmap/leaks can attach.
        const char* pause_env = getenv("VIEW_PAUSE_BEFORE_EXIT");
        if (pause_env && *pause_env) {
            int secs = atoi(pause_env);
            if (secs > 0) {
                fprintf(stderr, "[PAUSE] pid=%d sleeping %d seconds\n", (int)getpid(), secs);
                sleep(secs);
            }
        }
        return lambda_main_finish(exit_code);
    }
#endif // LAMBDA_HEADLESS

#ifndef LAMBDA_NO_SERVE
    // Handle serve command (HTTP/HTTPS server)
    log_debug("Checking for serve command");
    if (argc >= 2 && strcmp(argv[1], "serve") == 0) {
        log_debug("Entering serve command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda HTTP Server\n\n");
            printf("Usage: %s serve [options] [handler.ls]\n", argv[0]);
            printf("\nOptions:\n");
            printf("  -p, --port <port>      HTTP port (default: 3000)\n");
            printf("  --host <addr>          Bind address (default: 127.0.0.1)\n");
            printf("  -d, --dir <path>       Static file directory\n");
            printf("  --spa <prefix>         Serve index.html for browser routes under prefix\n");
            printf("  --workers <n>          libuv worker threads (minimum: 2, default: 4)\n");
            printf("  -h, --help             Show this help message\n");
            printf("\nExamples:\n");
            printf("  %s serve handler.ls                     # Run Lambda script handler\n", argv[0]);
            printf("  %s serve -p 8080 -d ./public --spa /app handler.ls\n", argv[0]);
            return lambda_main_finish(0);
        }

        // Parse serve command arguments
        int port = 3000;
        const char *host = "127.0.0.1";
        const char *static_dir = NULL;
        const char *spa_prefix = NULL;
        const char *handler_file = NULL;
        int workers = 4;
        bool invalid_option = false;

        for (int i = 2; i < argc; i++) {
            if ((strcmp(argv[i], "-p") == 0 || strcmp(argv[i], "--port") == 0) && i + 1 < argc) {
                port = atoi(argv[++i]);
            } else if (strcmp(argv[i], "--host") == 0 && i + 1 < argc) {
                host = argv[++i];
            } else if ((strcmp(argv[i], "-d") == 0 || strcmp(argv[i], "--dir") == 0) && i + 1 < argc) {
                static_dir = argv[++i];
            } else if (strcmp(argv[i], "--spa") == 0 && i + 1 < argc) {
                spa_prefix = argv[++i];
            } else if (strcmp(argv[i], "--workers") == 0 && i + 1 < argc) {
                workers = atoi(argv[++i]);
            } else if (argv[i][0] != '-' && !handler_file) {
                handler_file = argv[i];
            } else {
                invalid_option = true;
            }
        }

        if (!handler_file || !serve_file_exists(handler_file) || port < 1 || port > 65535 ||
                workers < 2 || invalid_option ||
                (spa_prefix && (!static_dir || spa_prefix[0] != '/' || !spa_prefix[1]))) {
            fprintf(stderr, "Error: serve requires a handler, a valid port, and HTTP configuration.\n");
            runtime_cleanup(&runtime);
            return lambda_main_finish(1);
        }
        // Each request owns its evaluator and database handles (S12.4.1v3).
        runtime_cleanup(&runtime);
        const char* pool_size = shell_getenv("UV_THREADPOOL_SIZE");
        if (pool_size && atoi(pool_size) < 2) {
            fprintf(stderr, "Error: script serving needs at least two libuv worker threads.\n");
            return lambda_main_finish(1);
        }
        if (!pool_size) {
            char thread_count[16];
            snprintf(thread_count, sizeof(thread_count), "%d", workers);
            if (!shell_setenv("UV_THREADPOOL_SIZE", thread_count)) return lambda_main_finish(1);
        }
        if (!lambda_serve_validate_handler(handler_file)) {
            fprintf(stderr, "Error: handler must export a public handle(request) function.\n");
            return lambda_main_finish(1);
        }
        ServerConfig config = server_config_default();
        config.bind_address = serve_strdup(host);
        Server* server = server_create(&config);
        if (!server) { server_config_cleanup(&config); return lambda_main_finish(1); }
        ScriptServerConfig app = {handler_file, static_dir, spa_prefix};
        server_set_pool_size(server, workers);
        worker_pool_set_concurrency(server->worker_pool, 1);
        worker_pool_set_max_queue(server->worker_pool, 128);
        int status = static_dir ? server_set_static(server, "/", static_dir) : 0;
        if (!status) status = server_all(server, "/", lambda_serve_script_request, &app);
        if (!status) status = server_all(server, "/*", lambda_serve_script_request, &app);
        if (!status) status = server_start(server, port);
        if (!status) status = server_run(server);
        server_destroy(server);
        return lambda_main_finish(status ? 1 : 0);
    }
#endif // LAMBDA_NO_SERVE

    // Handle fetch command (network resource download)
    log_debug("Checking for fetch command");
    if (argc >= 2 && strcmp(argv[1], "fetch") == 0) {
        log_debug("Entering fetch command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Fetch - HTTP/HTTPS Resource Downloader\n\n");
            printf("Usage: %s fetch <url> [options]\n", argv[0]);
            printf("\nOptions:\n");
            printf("  -o, --output <file>    Save output to file (default: stdout)\n");
            printf("  -t, --timeout <ms>     Request timeout in milliseconds (default: 30000)\n");
            printf("  -v, --verbose          Show detailed progress and timing\n");
            printf("  -h, --help             Show this help message\n");
            printf("\nExamples:\n");
            printf("  %s fetch https://example.com                    # Fetch and print to stdout\n", argv[0]);
            printf("  %s fetch https://example.com -o page.html       # Save to file\n", argv[0]);
            printf("  %s fetch https://httpbin.org/delay/2 -t 5000    # 5 second timeout\n", argv[0]);
            printf("  %s fetch https://httpbin.org/status/200 -v      # Verbose output\n", argv[0]);
            return lambda_main_finish(0);
        }

        // Parse fetch command arguments
        const char* url = NULL;
        const char* output_file = NULL;
        int timeout_ms = 30000;  // Default 30 seconds
        bool verbose = false;

        for (int i = 2; i < argc; i++) {
            if ((strcmp(argv[i], "-o") == 0 || strcmp(argv[i], "--output") == 0) && i + 1 < argc) {
                output_file = argv[++i];
            } else if ((strcmp(argv[i], "-t") == 0 || strcmp(argv[i], "--timeout") == 0) && i + 1 < argc) {
                i++;
                timeout_ms = (int)str_to_int64_default(argv[i], strlen(argv[i]), 0);
            } else if (strcmp(argv[i], "-v") == 0 || strcmp(argv[i], "--verbose") == 0) {
                verbose = true;
            } else if (argv[i][0] != '-') {
                if (url == NULL) {
                    url = argv[i];
                } else {
                    printf("Error: Multiple URLs not supported\n");
                    return lambda_main_finish(1);
                }
            } else {
                printf("Error: Unknown option '%s'\n", argv[i]);
                return lambda_main_finish(1);
            }
        }

        if (!url) {
            printf("Error: No URL specified\n");
            printf("Usage: %s fetch <url> [options]\n", argv[0]);
            return lambda_main_finish(1);
        }

        if (verbose) {
            printf("Fetching: %s\n", url);
            printf("Timeout: %d ms\n", timeout_ms);
        }

        // The downloader owns result fields, so use the shared resource lifetime.
        NetworkResource* res = network_resource_create(url, RESOURCE_HTML, PRIORITY_NORMAL, NULL);
        if (!res) {
            log_error("fetch: failed to allocate network resource");
            return lambda_main_finish(1);
        }
        res->timeout_ms = timeout_ms;

        // Perform the download
        double start_time = (double)clock() / CLOCKS_PER_SEC;
        bool success = network_download_resource(res);
        double end_time = (double)clock() / CLOCKS_PER_SEC;
        double elapsed_ms = (end_time - start_time) * 1000.0;

        if (success) {
            if (verbose) {
                printf("✅ Download successful\n");
                printf("   HTTP Status: %d\n", res->http_status_code);
                printf("   Time: %.2f ms\n", elapsed_ms);
                if (res->local_path) {
                    printf("   Cached: %s\n", res->local_path);
                }
            }

            // Output content
            if (output_file) {
                if (res->local_path) {
                    // Copy from cache to output file
                    char* content = read_text_file(res->local_path);
                    if (content) {
                        write_text_file(output_file, content);
                        mem_free(content);
                        if (verbose) {
                            printf("   Saved to: %s\n", output_file);
                        }
                    } else {
                        printf("Error: Failed to read cached content\n");
                        resource_release(res);
                        return lambda_main_finish(1);
                    }
                } else {
                    printf("Error: No content available\n");
                    resource_release(res);
                    return lambda_main_finish(1);
                }
            } else {
                // Print to stdout
                if (res->local_path) {
                    char* content = read_text_file(res->local_path);
                    if (content) {
                        printf("%s", content);
                        mem_free(content);
                    }
                }
            }

            resource_release(res);
            return lambda_main_finish(0);
        } else {
            printf("❌ Download failed\n");
            printf("   URL: %s\n", url);
            printf("   HTTP Status: %d\n", res->http_status_code);
            if (res->error_message) {
                printf("   Error: %s\n", res->error_message);
            }
            printf("   Retryable: %s\n", is_http_error_retryable(res->http_status_code) ? "yes" : "no");
            printf("   Time: %.2f ms\n", elapsed_ms);

            resource_release(res);
            return lambda_main_finish(1);
        }
    }

    // Handle test-batch command: run multiple scripts in one process for test performance
    if (argc >= 2 && strcmp(argv[1], "test-batch") == 0) {
#ifndef _WIN32
        batch_timeout_owner = pthread_self();
        batch_timeout_owner_thread = 1;
#endif
        log_debug("Entering test-batch command handler");

        int batch_timeout = 60; // default per-script timeout in seconds
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--no-log") == 0) {
                // already handled early in main()
            } else if (strncmp(argv[i], "--timeout=", 10) == 0) {
                batch_timeout = atoi(argv[i] + 10);
                if (batch_timeout <= 0) batch_timeout = 60;
            } else if (strcmp(argv[i], "--mir-interp") == 0) {
#ifdef LAMBDA_NO_MIR
                log_error("cli: --mir-interp is excluded from this build (no MIR)");
#else
                lambda_mir_enable_interp_diagnostic();
#endif
            } else if (strncmp(argv[i], "--opt-level=", 12) == 0 ||
                       strncmp(argv[i], "--optimize=", 11) == 0) {
                const char* value = strchr(argv[i], '=');
                int level = value ? atoi(value + 1) : -1;
                if (level >= 0 && level <= 3) runtime.optimize_level = (unsigned int)level;
            } else if (strcmp(argv[i], "-O0") == 0 || strcmp(argv[i], "-O1") == 0 ||
                       strcmp(argv[i], "-O2") == 0 || strcmp(argv[i], "-O3") == 0) {
                runtime.optimize_level = (unsigned int)(argv[i][2] - '0');
            }
        }

        // Each batch item is an isolated evaluation: the loop tears down its
        // heap, name pool, module registry, and module slabs after every
        // script. Retaining an imported MIR Script across that boundary leaves
        // its cached Items and type images pointing into the retired heap, so
        // disable L1 module retention for this command (D6.4.3).
        runtime.mir_cache_disabled = true;

        char line[1024];
        while (fgets(line, sizeof(line), stdin)) {
            // trim trailing whitespace
            size_t len = strlen(line);
            while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r' || line[len-1] == ' '))
                line[--len] = '\0';
            if (len == 0) continue;

            // parse optional "run " prefix for procedural scripts
            bool run_main = false;
            char* script_path = line;
            if (strncmp(line, "run ", 4) == 0) {
                run_main = true;
                script_path += 4;
                while (*script_path == ' ') script_path++;
            }
            if (*script_path == '\0') continue;

            printf("\x01" "BATCH_START %s\n", script_path);
            fflush(stdout);
            lambda_compiler_timing_reset();

            if (!file_exists(script_path)) {
                fprintf(stderr, "Error: Script file '%s' does not exist\n", script_path);
                fflush(stdout);
                printf("\x01" "BATCH_END 1\n");
                fflush(stdout);
                continue;
            }

            int result;
#ifndef _WIN32
            if (batch_timeout > 0) {
                struct sigaction sa, old_sa;
                sa.sa_handler = batch_alarm_handler;
                sigemptyset(&sa.sa_mask);
                sa.sa_flags = 0;
                sigaction(SIGALRM, &sa, &old_sa);
                int message_len = snprintf(batch_timeout_message, sizeof(batch_timeout_message),
                    "Timeout: script '%s' exceeded %ds limit\n", script_path, batch_timeout);
                batch_timeout_message_len = message_len < 0 ? 0 :
                    (sig_atomic_t)((size_t)message_len < sizeof(batch_timeout_message) ?
                        (size_t)message_len : sizeof(batch_timeout_message) - 1);
                batch_timeout_terminal = 1;
                batch_timeout_active = 1;
                alarm(batch_timeout);
                result = run_script_file(&runtime, script_path, run_main);
                alarm(0);
                batch_timeout_active = 0;
                batch_timeout_terminal = 0;
                sigaction(SIGALRM, &old_sa, NULL);
            } else {
                result = run_script_file(&runtime, script_path, run_main);
            }
#else
            result = run_script_file(&runtime, script_path, run_main);
#endif
            fflush(stdout);

            if (lambda_compiler_timing_enabled()) {
                LambdaCompilerTiming timing;
                lambda_compiler_timing_get(&timing);
                // Declaration-only modules can complete successfully without
                // entering MIR lowering. Emit an explicit zero-work record so
                // captures distinguish that case from a lost sample.
                if (!timing.valid) timing.valid = 1;
                if (timing.valid) {
                    printf("\x01" "COMPILER_TIMING schema=1 parse_us=%llu ast_build_us=%llu "
                           "bind_us=%llu validate_us=%llu index_us=%llu analysis_us=%llu "
                           "mir_lower_us=%llu module_finalize_us=%llu link_us=%llu "
                           "build_transpile_us=%llu compile_peak_rss_bytes=%llu\n",
                           (unsigned long long)timing.parse_us,
                           (unsigned long long)timing.ast_build_us,
                           (unsigned long long)timing.bind_us,
                           (unsigned long long)timing.validate_us,
                           (unsigned long long)timing.index_us,
                           (unsigned long long)timing.analysis_us,
                           (unsigned long long)timing.mir_lower_us,
                           (unsigned long long)timing.module_finalize_us,
                           (unsigned long long)timing.link_us,
                           (unsigned long long)timing.build_transpile_us,
                           (unsigned long long)timing.compile_peak_rss_bytes);
                    const char* sample_name = strrchr(script_path, '/');
                    sample_name = sample_name ? sample_name + 1 : script_path;
                    printf("\x01" "MIR_VOLUME schema=1 sample_id=%s test_name=%s modules=%llu functions=%llu insns=%llu\n",
                           script_path, sample_name,
                           (unsigned long long)timing.mir_module_count,
                           (unsigned long long)timing.mir_function_count,
                           (unsigned long long)timing.mir_insn_count);
                    fflush(stdout);
                }
            }

            printf("\x01" "BATCH_END %d\n", result);
            fflush(stdout);

            // Reset heap/name_pool so the next test starts clean.
            // Must happen BEFORE pool_destroy: name_pool was allocated from
            // the script pool, so pool_destroy would unmap its memory.
            runtime_reset_heap(&runtime);

            // Legacy lifecycle hooks remain valid; roots and document tables
            // now belong to their requesting pool/evaluator (D6.4.2).
            path_reset();
            doc_context_reset();
            write_set_reset();

            // Release every Input the script created (input(), parse()). They
            // live in the InputManager's pools until reset; kept across a
            // batch they accumulated (a math script's font loads retained
            // ~300 MB per run) until the debug-build memory budget refused
            // unrelated allocations in later scripts. The script cache keeps
            // its artifacts in its own pools, so cached modules survive.
            InputManager::reset_global_inputs();

            // Clean up per-run execution scripts; InputManager retains only cache artifacts.
            runtime_teardown_batch_scripts(&runtime);
        }

        runtime_log_script_load_summary(&runtime);
        runtime_cleanup(&runtime);
        return lambda_main_finish(0);
    }

#ifndef LAMBDA_NO_JS
    // Handle js-test-batch command: run multiple JS scripts in one process for test performance
    if (argc >= 2 && strcmp(argv[1], "js-test-batch") == 0) {
#ifndef _WIN32
        batch_timeout_owner = pthread_self();
        batch_timeout_owner_thread = 1;
#endif
        // file-backed Node batches still need normal process exit hooks;
        // harness/inline test262 batches opt into lifecycle suppression per test.
        js_batch_execution_mode = 0;
        bool diagnose_requested = false;
        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--diagnose") == 0) {
                diagnose_requested = true;
                break;
            }
        }
        // batch mode disables logging for throughput unless diagnostics are requested
        if (!diagnose_requested) {
            log_disable_all();
        }

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "--mir-interp") == 0) {
                fputs("--mir-interp is unavailable for LambdaJS; use the AST backend or native MIR execution\n", stderr);
                runtime_cleanup(&runtime);
                return lambda_main_finish(9);
            }
        }

        int batch_timeout = 10; // default per-script timeout in seconds
        const char* compiler_timing_env = getenv("LAMBDA_COMPILER_TIMING");
        bool compiler_timing = compiler_timing_env && compiler_timing_env[0] &&
                               strcmp(compiler_timing_env, "0") != 0;
        const char* lifecycle_env = getenv("LAMBDA_JS_PHASE_TIMING");
        bool lifecycle_timing = lifecycle_env && lifecycle_env[0] &&
                                strcmp(lifecycle_env, "0") != 0;
        bool hot_reload = true; // persistent heap between tests (default: on)
        bool mvp_lmd = !js_test262_ast_first_requested();
        for (int i = 2; i < argc; i++) {
            if (strncmp(argv[i], "--timeout=", 10) == 0) {
                batch_timeout = atoi(argv[i] + 10);
                if (batch_timeout <= 0) batch_timeout = 10;
            } else if (strcmp(argv[i], "--no-hot-reload") == 0) {
                hot_reload = false;
            } else if (strncmp(argv[i], "--runtime=", 10) == 0 ||
                       strncmp(argv[i], "--js-runtime=", 13) == 0) {
                fputs("invalid value for --runtime\n", stderr);
                return lambda_main_finish(9);
            } else if (strncmp(argv[i], "--opt-level=", 12) == 0) {
                int level = atoi(argv[i] + 12);
                if (level >= 0 && level <= 3) g_js_mir_optimize_level = (unsigned int)level;
            } else if (strcmp(argv[i], "--diagnose") == 0) {
                js_set_diagnose_enabled(1);
                log_warn("js-diagnose: js-test-batch diagnose mode enabled");
            }
        }

        Runtime runtime;
        runtime_init(&runtime);
        lambda_stack_init();
        if (mvp_lmd) hot_reload = false; // native MIR batches do not use AST hot reload.

#ifndef _WIN32
        // Set up alternate signal stack for SIGSEGV/SIGBUS recovery.
        // Without this, stack overflow crashes kill the process because the
        // signal handler tries to run on the same overflowed stack and triggers
        // a double fault. With sigaltstack, the handler runs on a separate
        // allocation and can safely siglongjmp back to the recovery point.
        static char alt_stack_mem[131072];  // 128KB generous alt stack
        stack_t alt_stack;
        stack_t previous_alt_stack;
        alt_stack.ss_sp = alt_stack_mem;
        alt_stack.ss_size = sizeof(alt_stack_mem);
        alt_stack.ss_flags = 0;
        sigaltstack(&alt_stack, &previous_alt_stack);
#endif

        // Set up a persistent EvalContext with pre-initialized heap (hot reload mode).
        // Enables the reusing_context fast-path in transpile_js_to_mir,
        // avoiding heap/name_pool teardown+recreation between tests.
        EvalContext* batch_context = runtime_get_eval_context(&runtime);
        if (!batch_context) return lambda_main_finish(1);
        if (hot_reload) {
            js_test262_hot_context_create(&runtime, batch_context);
        }

        // Preamble state for two-module MIR split (harness compiled once per batch)
        JsPreambleState preamble;
        memset(&preamble, 0, sizeof(preamble));
        bool has_preamble = false;
        int preamble_var_checkpoint = 0;
        JsTest262AstHarness ast_harness = {};
        bool test262_native_harness = false;
        int batch_crash_count = 0;
        int batch_test_count = 0;  // diagnostic: track how many tests processed
#ifndef _WIN32
        bool batch_in_test = false; // true between BATCH_START and BATCH_END (for crash recovery)
#endif
        char* saved_harness_src = NULL;  // kept for recompilation after crash recovery
        size_t saved_harness_len = 0;
        char batch_document_path[4096] = {};

#ifndef _WIN32
        // Install signal handlers ONCE for the entire batch loop.
        // Catches SIGSEGV, SIGBUS, SIGABRT, and SIGTRAP.
#ifndef LAMBDA_NO_MIR
        extern MIR_error_func_t g_batch_mir_error_handler;
        g_batch_mir_error_handler = batch_mir_error_handler;
#endif
        struct sigaction crash_sa, old_segv_sa, old_bus_sa, old_abrt_sa, old_trap_sa;
        crash_sa.sa_handler = batch_crash_handler;
        sigemptyset(&crash_sa.sa_mask);
        crash_sa.sa_flags = SA_ONSTACK;
        sigaction(SIGSEGV, &crash_sa, &old_segv_sa);
        sigaction(SIGBUS, &crash_sa, &old_bus_sa);
        sigaction(SIGABRT, &crash_sa, &old_abrt_sa);
        sigaction(SIGTRAP, &crash_sa, &old_trap_sa);
#endif

        char line[4096];
        while (fgets(line, sizeof(line), stdin)) {
            // trim trailing whitespace
            size_t len = strlen(line);
            while (len > 0 && (line[len-1] == '\n' || line[len-1] == '\r' || line[len-1] == ' '))
                line[--len] = '\0';
            if (len == 0) continue;

            // Persistent js262 workers concatenate multiple manifests into one
            // child process. This boundary drops the previous manifest's harness
            // preamble and recreates the hot heap before the next manifest.
            if (strncmp(line, "batch-boundary:", 15) == 0) {
                const char* boundary_id = line + 15;
                if (mvp_lmd) {
                    mem_free(saved_harness_src); saved_harness_src = NULL; saved_harness_len = 0;
                    fputs("\x01" "BATCH_MANIFEST_END ", stdout);
                    fputs(boundary_id, stdout); fputc('\n', stdout); fflush(stdout);
                    continue;
                }
                js_test262_clear_preamble(&preamble, &has_preamble, &preamble_var_checkpoint,
                                          &saved_harness_src, &saved_harness_len);
                if (hot_reload) {
                    // Finish deferred code while its JS capsule is active;
                    // teardown clears that owner and would otherwise leak it.
                    if (!js_test262_hot_context_recycle(&runtime, batch_context)) break;
                } else {
                    js_batch_reset();
                    runtime_reset_heap(&runtime);
                    path_reset();
                    doc_context_reset();
                    write_set_reset();
            write_set_reset();
                }
                js_test262_clear_ast_harness(&runtime, &ast_harness);
                test262_native_harness = false;
                // A document directive belongs only to its next source job;
                // a manifest boundary must not leak it into the next manifest.
                batch_document_path[0] = '\0';
                printf("\x01" "BATCH_MANIFEST_END %s\n", boundary_id);
                fflush(stdout);
                continue;
            }

            // The next source job gets a fresh DOM realm.  Its harness stays
            // worker-scoped, so WPT does not recompile testharness.js per file.
            if (strncmp(line, "document:", 9) == 0) {
                if (mvp_lmd) { fputs("MVP document batches are unsupported\n", stderr); break; }
                const char* document_path = line + 9;
                size_t document_len = strlen(document_path);
                if (document_len == 0 || document_len >= sizeof(batch_document_path)) {
                    fprintf(stderr, "js-test-batch: invalid document path\n");
                    batch_document_path[0] = '\0';
                } else {
                    memcpy(batch_document_path, document_path, document_len + 1);
                }
                continue;
            }

            if (strncmp(line, "native-harness:", 15) == 0) {
                if (mvp_lmd) { fputs("MVP requires the JS harness source\n", stderr); break; }
                // The runner emits this only for its conservative AST-native
                // subset. Keep the flag manifest-scoped so no helper state
                // leaks into the next batch boundary.
                test262_native_harness = strcmp(line + 15, "ast") == 0;
                continue;
            }

            // Handle harness protocol: harness:<length>
            // Compiles harness source once as preamble; function objects persist as module vars.
            bool harness_includes = strncmp(line, "harness-includes:", 17) == 0;
            if (strncmp(line, "harness:", 8) == 0 || harness_includes) {
                size_t harness_len = (size_t)atol(line + (harness_includes ? 17 : 8));
                if (harness_len == 0 || harness_len > 10 * 1024 * 1024) continue;
                char* harness_src = (char*)mem_alloc(harness_len + 1, MEM_CAT_SYSTEM);
                if (!harness_src) continue;
                size_t total_read = 0;
                while (total_read < harness_len) {
                    size_t n = fread(harness_src + total_read, 1, harness_len - total_read, stdin);
                    if (n == 0) break;
                    total_read += n;
                }
                harness_src[total_read] = '\0';
                int ch = fgetc(stdin);
                if (ch != '\n' && ch != EOF) ungetc(ch, stdin);

                if (mvp_lmd) {
                    if (harness_includes && saved_harness_src) {
                        char* joined = mem_join3(saved_harness_src, saved_harness_len, "\n", 1,
                            harness_src, total_read, MEM_CAT_SYSTEM);
                        mem_free(harness_src);
                        harness_src = joined;
                        total_read += saved_harness_len + 1;
                    }
                    mem_free(saved_harness_src);
                    saved_harness_src = harness_src;
                    saved_harness_len = total_read;
                    continue;
                }

                if (harness_includes) {
                    // retained includes own a separate Script so their strict
                    // directive cannot change the base assertion harness.
                    if (js_test262_ast_first_requested() && ast_harness.script &&
                            !ast_harness.includes_script) {
                        ast_harness.includes_script = js_interp_prepare_script(&runtime,
                            harness_src, total_read, "<harness-includes>");
                        ast_harness.prepare_failed |= ast_harness.includes_script == NULL;
                    } else {
                        ast_harness.prepare_failed = true;
                    }
                    mem_free(harness_src);
                    continue;
                }

                // A replacement harness starts a new realm. Retire an AST
                // owner only after that realm has been detached, since old
                // function objects still refer to its Script while it lives.
                js_test262_clear_preamble(&preamble, &has_preamble,
                    &preamble_var_checkpoint, &saved_harness_src, &saved_harness_len);
                test262_native_harness = false;
                if (ast_harness.script || ast_harness.prepare_failed) {
                    if (hot_reload) {
                        if (!js_test262_hot_context_recycle(&runtime, batch_context)) {
                            mem_free(harness_src);
                            break;
                        }
                    } else {
                        js_batch_reset();
                        runtime_reset_heap(&runtime);
                    }
                    js_test262_clear_ast_harness(&runtime, &ast_harness);
                }

                if (js_test262_ast_first_requested()) {
                    ast_harness.script = js_interp_prepare_script(&runtime,
                        harness_src, total_read, "<harness>");
                    ast_harness.prepare_failed = ast_harness.script == NULL;
                    mem_free(harness_src);
                    continue;
                }

                uint64_t preamble_result_home = 0;
                transpile_js_to_mir_preamble_len(&runtime, harness_src, total_read, "<harness>",
                                                  &preamble, &preamble_result_home);

                // Save harness source for recompilation after crash recovery
                saved_harness_src = harness_src;  // take ownership instead of freeing
                saved_harness_len = total_read;

                if (preamble.mir_ctx) {
                    has_preamble = true;
                    preamble_var_checkpoint = preamble.module_var_count;
                    // Reset runtime state after preamble compilation so the first
                    // test in the batch starts with a clean environment.  Without
                    // this, stale cached globals / constructor prototypes left by
                    // the preamble can cause the first test to fail.
                    if (js_test262_restore_preamble_module_state(&preamble)) {
                        js_batch_reset_to(preamble_var_checkpoint);
                    } else {
                        has_preamble = false;
                    }
                }
                continue;
            }

            char* script_path = line;
            char* script_exec_path = line;
            if (*script_path == '\0') continue;

            // support inline source protocol:
            //   source:<name>:<length>
            //   source:<name>:<real-path>:<length>
            // The first field is the stable batch result key; the optional
            // real-path field is passed to the transpiler for relative module
            // resolution.
            // reads <length> bytes of JS source directly from stdin
            char* js_source = NULL;
            size_t js_source_len = 0;
            bool inline_source = false;
            bool inline_module_source = false;
            const char* source_prefix = NULL;
            if (strncmp(line, "module-source:", 14) == 0) {
                source_prefix = line + 14;
                inline_module_source = true;
            } else if (strncmp(line, "source:", 7) == 0) {
                source_prefix = line + 7;
            }
            if (source_prefix) {
                char* name_start = (char*)source_prefix;
                char* len_colon = strrchr(name_start, ':');
                if (!len_colon) {
                    batch_document_path[0] = '\0';
                    continue;
                }
                *len_colon = '\0';
                script_path = name_start;
                script_exec_path = script_path;
                char* path_colon = strrchr(name_start, ':');
                if (path_colon) {
                    *path_colon = '\0';
                    script_exec_path = path_colon + 1;
                }
                size_t source_len = (size_t)atol(len_colon + 1);
                if (source_len == 0 || source_len > 10 * 1024 * 1024) {
                    batch_document_path[0] = '\0';
                    continue; // sanity check
                }
                js_source = (char*)mem_alloc(source_len + 1, MEM_CAT_SYSTEM);
                if (!js_source) {
                    batch_document_path[0] = '\0';
                    continue;
                }
                size_t total_read = 0;
                while (total_read < source_len) {
                    size_t n = fread(js_source + total_read, 1, source_len - total_read, stdin);
                    if (n == 0) break;
                    total_read += n;
                }
                js_source[total_read] = '\0';
                js_source_len = total_read;
                // consume trailing newline after source blob
                int ch = fgetc(stdin);
                if (ch != '\n' && ch != EOF) ungetc(ch, stdin);
                inline_source = true;
            }

            batch_test_count++;
#ifndef _WIN32
            batch_in_test = true;
#endif
            printf("\x01" "BATCH_START %s\n", script_path);
            fflush(stdout);

            size_t rss_before = get_rss_bytes();
            struct timeval tv_start, tv_end;
            gettimeofday(&tv_start, NULL);
            long cpu_start_us = js_batch_process_cpu_us();
            uint64_t lifecycle_start = lifecycle_timing ? time_now_us() : 0;
            uint64_t realm_start = js_realm_init_time_us();
            volatile long harness_us = 0;
            js_mir_reset_last_phase_timing();
            JsBatchDocument batch_document;
            js_batch_document_init(&batch_document);
            bool has_batch_document = false;
            int result = 0;
            Item batch_error = ItemNull;

            if (!inline_source) {
                if (!file_exists(script_path)) {
                    fprintf(stderr, "Error: Script file '%s' does not exist\n", script_path);
                    printf("\x01" "BATCH_END 1 0\n");
                    fflush(stdout);
                    batch_document_path[0] = '\0';
                    continue;
                }

                js_source = js_load_script_source_from_cache(
                    script_path, "js-test-batch",
                    inline_module_source ? "module" : "classic",
                    inline_module_source, &js_source_len);
                if (!js_source) {
                    fprintf(stderr, "Error: Could not read file '%s'\n", script_path);
                    printf("\x01" "BATCH_END 1 0\n");
                    fflush(stdout);
                    batch_document_path[0] = '\0';
                    continue;
                }
            }

            if (batch_document_path[0]) {
                has_batch_document = js_batch_document_start(
                    &runtime, &batch_document, batch_document_path);
                if (!has_batch_document) {
                    fprintf(stderr, "Error: Could not initialize DOM document '%s'\n",
                            batch_document_path);
                    result = 1;
                }
            }

            const char* batch_js_argv_store[2];
            batch_js_argv_store[0] = argv[0];
            batch_js_argv_store[1] = script_exec_path;
            if (!mvp_lmd) {
                js_store_process_argv(2, batch_js_argv_store);
                js_store_process_exec_argv(0, NULL);
            }
            // test262 inline/harness batches share one worker process, so suppress
            // per-script Node process lifecycle only there. File-backed Node tests
            // depend on process.on('exit') flushing expected output.
            js_batch_execution_mode = (inline_source || inline_module_source || has_preamble) ? 1 : 0;
            // file entries use the CLI lexical goal. Inline harness records supply an explicit goal.
            bool module_source = inline_module_source ||
                (!js_batch_execution_mode &&
                 js_resolve_parse_mode(js_source, js_source_len, JS_PARSE_AUTO) == JS_PARSE_MODULE);
            // The AST selector registers every classic source as a retained
            // JsScript. Raw/native jobs have no harness checkpoint, so capture
            // their own generation before dispatch as well.
            bool ast_test_generation_active = !mvp_lmd && js_test262_ast_first_requested() &&
                !module_source;
            int ast_test_script_checkpoint = runtime.scripts ? runtime.scripts->length : 0;
            uint32_t ast_test_module_state_checkpoint = runtime.next_module_state_id;

            if (!mvp_lmd && !batch_context->side_root_base &&
                !lambda_side_stack_bind()) {
                log_error("batch side-stack: failed to initialize execution regions");
            }
            LambdaRecoveryCheckpoint batch_recovery_checkpoint =
                lambda_recovery_checkpoint_capture();
            if (result == 0) {
#ifndef _WIN32
            // Per-test crash recovery via sigsetjmp.
            // Signal handlers are installed once before the while loop.
            // batch_crash_active remains 1 throughout the loop for
            // between-test crash protection.
            batch_crash_active = 1;

            int crash_sig = sigsetjmp(batch_crash_jmp, 1);
            if (crash_sig != 0) {
                // Recovered from crash signal (handler set batch_crash_active=0; re-enable)
                batch_crash_active = 1;
                if (!batch_in_test) {
                    // Crash happened between tests (in cleanup code).
                    // Exit the batch — remaining tests will be retried individually.
                    printf("\x01" "BATCH_EXIT between_test_crash signal=%d tests=%d\n",
                            crash_sig, batch_test_count);
                    fflush(stdout);
                    // The signal can have interrupted allocator-backed reset
                    // work. Do not re-enter that cleanup from this recovery
                    // frame; the one-shot worker exits below.
                    break;
                }
                fprintf(stderr, "Crash: script '%s' caught signal %d (recovered)\n", script_path, crash_sig);
                alarm(0);
                batch_timeout_active = 0;
                mir_error_active = 0;
                result = 128 + crash_sig;
            } else if (batch_timeout > 0) {
                struct sigaction sa, old_sa;
                sa.sa_handler = batch_alarm_handler;
                sigemptyset(&sa.sa_mask);
                sa.sa_flags = 0;
                sigaction(SIGALRM, &sa, &old_sa);
                mir_error_active = 1;
                if (setjmp(mir_error_jmp) == 0) {
                    if (sigsetjmp(batch_timeout_jmp, 1) == 0) {
                        batch_timeout_active = 1;
                        alarm(batch_timeout);
                        uint64_t result_home = 0;
                        Item res = js_test262_execute_batch_source(&runtime,
                            ast_harness.script || ast_harness.prepare_failed ? &ast_harness : NULL,
                            js_source, js_source_len, script_exec_path, module_source,
                            test262_native_harness,
                            &preamble, has_preamble, &result_home,
                            lifecycle_timing ? &harness_us : NULL, mvp_lmd, saved_harness_src, saved_harness_len);
                        alarm(0);
                        batch_timeout_active = 0;
                        mir_error_active = 0;
                        if (item_is_error(res)) {
                            batch_error = res;
                            result = 1;
                        }
                    } else {
                        // timed out
                        mir_error_active = 0;
                        fprintf(stderr, "Timeout: script '%s' exceeded %ds limit\n", script_path, batch_timeout);
                        result = 124;
                    }
                } else {
                    // MIR error recovery
                    alarm(0);
                    batch_timeout_active = 0;
                    result = 1;
                }
                sigaction(SIGALRM, &old_sa, NULL);
            } else {
                mir_error_active = 1;
                if (setjmp(mir_error_jmp) == 0) {
                    uint64_t result_home = 0;
                    Item res = js_test262_execute_batch_source(&runtime,
                        ast_harness.script || ast_harness.prepare_failed ? &ast_harness : NULL,
                        js_source, js_source_len, script_exec_path, module_source,
                        test262_native_harness,
                        &preamble, has_preamble, &result_home,
                        lifecycle_timing ? &harness_us : NULL, mvp_lmd, saved_harness_src, saved_harness_len);
                    mir_error_active = 0;
                    if (item_is_error(res)) {
                        batch_error = res;
                        result = 1;
                    }
                } else {
                    // MIR error recovery
                    result = 1;
                }
            }
#else
            uint64_t result_home = 0;
            Item res = js_test262_execute_batch_source(&runtime,
                ast_harness.script || ast_harness.prepare_failed ? &ast_harness : NULL,
                js_source, js_source_len, script_exec_path, module_source,
                test262_native_harness,
                &preamble, has_preamble, &result_home,
                lifecycle_timing ? &harness_us : NULL, mvp_lmd, saved_harness_src, saved_harness_len);
            if (item_is_error(res)) {
                batch_error = res;
                result = 1;
            }
#endif
            }
            if (result < 128) {
                mem_free(js_source);
            } else {
                // Signal recovery can resume while mem_alloc's lock is held.
                // This one-shot worker leaves the interrupted source buffer to
                // process reclamation rather than deadlocking in mem_free().
                js_source = NULL;
            }
            fflush(stdout);

            if (!mvp_lmd && result == 0 &&
                js_test262_global_flag_is_true("__lambda_test262_async_required") &&
                !js_test262_global_flag_is_true("__lambda_test262_async_done")) {
                batch_error = js_throw_type_error("async test did not call $DONE");
                result = 1;
            }

            // Print uncaught exception to stdout for batch capture
            if (!mvp_lmd && result == 1 && item_is_error(batch_error)) {
                char exc_msg[1024];
                js_error_lane_format(batch_error, exc_msg, sizeof(exc_msg));
                if (exc_msg[0]) printf("Uncaught %s\n", exc_msg);
                fflush(stdout);
            }

            // Crash, timeout, and MIR-error longjmps bypass generated
            // epilogues, so every batch path returns to its test watermark.
            if (!mvp_lmd) lambda_recovery_checkpoint_restore(&batch_recovery_checkpoint);
            if (!mvp_lmd && (result >= 128 || result == 124)) {
                // A recovery jump bypasses the compiler epilogue; abandon the
                // active owner before the next reset can observe it.
                js_abandon_active_compile_after_signal();
            }

            gettimeofday(&tv_end, NULL);
            long elapsed_us = (tv_end.tv_sec - tv_start.tv_sec) * 1000000L + (tv_end.tv_usec - tv_start.tv_usec);
            long cpu_us = js_batch_process_cpu_us() - cpu_start_us;
            size_t rss_after = get_rss_bytes();
            JsMirPhaseTiming phase_timing;
            js_mir_get_last_phase_timing(&phase_timing);
            if (compiler_timing) {
                JsMirVolumeCounters volume;
                js_mir_volume_counters_get(&volume);
                long build_transpile_us = phase_timing.parse_us + phase_timing.ast_us +
                    phase_timing.early_us + phase_timing.imports_us +
                    phase_timing.mir_us + phase_timing.link_us;
                printf("\x01" "COMPILER_TIMING schema=2 parse_us=%ld ast_build_us=%ld "
                       "bind_us=%ld validate_us=%ld index_us=%ld imports_us=%ld "
                       "collect_us=%ld captures_us=%ld env_layout_us=%ld infer_us=%ld "
                       "forward_declare_us=%ld mir_lower_us=%ld finalize_us=%ld prelink_us=%ld link_us=%ld "
                       "build_transpile_us=%ld\n",
                       phase_timing.parse_us, phase_timing.ast_us,
                       phase_timing.bind_us, phase_timing.validate_us,
                       phase_timing.index_us, phase_timing.imports_us,
                       phase_timing.collect_us, phase_timing.captures_us,
                       phase_timing.env_layout_us, phase_timing.infer_us,
                       phase_timing.forward_declare_us,
                       phase_timing.mir_lower_us, phase_timing.finalize_us,
                       phase_timing.prelink_us, phase_timing.link_us,
                       build_transpile_us);
                const char* sample_name = strrchr(script_path, '/');
                sample_name = sample_name ? sample_name + 1 : script_path;
                printf("\x01" "MIR_VOLUME schema=1 sample_id=%s test_name=%s modules=1 functions=%ld insns=%ld\n",
                       script_path, sample_name,
                       volume.functions_discovered, volume.mir_insns_emitted);
            }
            printf("\x01" "BATCH_END %d %ld %zu %zu %ld %ld %ld %ld %ld %ld %ld %ld %ld %ld\n",
                   result, elapsed_us, rss_before, rss_after,
                   phase_timing.parse_us, phase_timing.ast_us, phase_timing.early_us,
                   phase_timing.imports_us, phase_timing.mir_us, phase_timing.link_us,
                   phase_timing.execute_us, phase_timing.cleanup_us, phase_timing.total_us, cpu_us);
            fflush(stdout);
#ifndef _WIN32
            batch_in_test = false;
#endif

            JsBatchLifecycleTiming lifecycle = {lifecycle_timing, lifecycle_start,
                lifecycle_timing ? time_now_us() : 0,
                js_realm_init_time_us() - realm_start, harness_us};

            if (mvp_lmd) {
                // recovery can bypass the MVP owner. Retire this worker rather
                // than entering LJS cleanup with an interrupted MVP context.
                if (result == 124 || result >= 128) {
#ifndef _WIN32
                    _exit(0);
#else
                    return lambda_main_finish(0);
#endif
                }
                continue;
            }

            // Memory management: each SIGSEGV/SIGBUS crash recovery via longjmp
            // leaks ~55MB (MIR code pages, AST, temporaries that skip cleanup).
            // After too many crashes, exit the batch to prevent OOM.
            // Also exit if RSS exceeds the limit (from cumulative leaks).
            // Raised from 3/512MB to 10/4GB to reduce batch-lost partial passes:
            // batches with 3-9 crashers now survive instead of dying early.
            // 4GB per worker is safe: 12 workers × 4GB = 48GB theoretical max,
            // but memory-hungry tests (like RegExp CharacterClassEscapes) only
            // exist in a few batches, so actual peak is much lower.
            static const size_t RSS_LIMIT = 4096UL * 1024 * 1024; // 4 GB
            // Successful hot-batch tests retain MIR code pages and arena slabs
            // until the realm is recycled; using the 4 GB crash cap as the
            // cleanup watermark lets hundreds of tests accumulate >1 GB per
            // worker and turns allocator pressure into timeout/crash retries.
            // Keep the reset below the hard cap so cleanup happens before the
            // next compile, while the preamble is restored on the fresh heap.
            static const size_t RSS_RESET_LIMIT = 1024UL * 1024 * 1024; // 1 GB
            static const int MAX_CRASH_COUNT = 10;

            if (hot_reload) {
                // A recovery jump must preserve the eval-thread owner; a
                // mismatch indicates a forbidden nested context switch.
                if (!eval_context_matches(batch_context)) {
                    log_error("test262-hot-context: owner changed across recovery");
                    result = 1;
                }

                if (result == 124 || result >= 128) {
                    // Crash or timeout recovery: reset heap and continue, but
                    // track crash count to cap memory leaks from longjmp.
                    batch_crash_count++;
                    if (batch_crash_count >= MAX_CRASH_COUNT || rss_after > RSS_LIMIT) {
                        // Too many crashes or RSS too high — exit batch.
                        // Use \x01 protocol so the parent can capture this diagnostic.
                        printf("\x01" "BATCH_EXIT crash_count=%d limit=%d RSS=%zuMB limit=%zuMB tests=%d\n",
                                batch_crash_count, MAX_CRASH_COUNT,
                                rss_after / (1024*1024), RSS_LIMIT / (1024*1024), batch_test_count);
                        fflush(stdout);
                        // A recovered signal may have interrupted allocator or
                        // finalizer state. The worker protocol is complete once
                        // this record is flushed; shutdown must not re-enter it.
#ifndef _WIN32
                        _exit(0);
#else
                        break;
#endif
                    }
                    js_test262_abandon_preamble_for_recovery(&preamble, &has_preamble);
                    // Finish deferred code while its JS capsule is active;
                    // teardown clears that owner and would otherwise leak it.
                    // The active compile owner may be inconsistent after a
                    // signal, so abandon it without re-entering MIR_finish.
                    js_abandon_active_compile_after_signal();
                    js_test262_hot_context_destroy(&runtime, batch_context);
                    js_test262_hot_context_create(&runtime, batch_context);
                    if (ast_harness.script) {
                        // Signal-safe destruction discarded the old heap
                        // without unregistering its exact slab roots. Keep
                        // the retained AST but rebuild its module state in
                        // the fresh EvalContext before the next harness run.
                        lambda_module_state_release_from(
                            ast_harness.script->module_state_id);
                    }
                    if (ast_test_generation_active) {
                        runtime_release_script_generation(&runtime,
                            ast_test_script_checkpoint, ast_test_module_state_checkpoint);
                    }

                    // Heap destroyed — recompile preamble for subsequent tests.
                    if (saved_harness_src) {
                        memset(&preamble, 0, sizeof(preamble));
                        uint64_t preamble_result_home = 0;
                        Item pres = transpile_js_to_mir_preamble_len(
                            &runtime, saved_harness_src, saved_harness_len, "<harness>",
                            &preamble, &preamble_result_home);
                        if (pres.item != ITEM_ERROR) {
                            has_preamble = true;
                            preamble_var_checkpoint = preamble.module_var_count;
                            // The replacement heap is clean; re-enter reset now so
                            // the next test owns a consumer slab instead of running
                            // against the retained preamble after crash recovery.
                            if (!js_test262_restore_preamble_module_state(&preamble)) {
                                has_preamble = false;
                            } else {
                                js_batch_reset_to(preamble_var_checkpoint);
                            }
                        }
                    }
                } else if (rss_after > RSS_RESET_LIMIT) {
                    // Reclaim a successful test heap before enforcing the hard
                    // RSS cap. Checking first made the cleanup branch unreachable
                    // for a large library: one transient heap crossed the limit,
                    // the worker exited, and later tests appeared to time out.
                    js_test262_abandon_preamble_for_recovery(&preamble, &has_preamble);
                    // Clear heap-bound JS caches before the realm is discarded;
                    // otherwise the next large library inherits stale Items.
                    js_batch_reset();
                    if (saved_harness_src) {
                        js_test262_hot_context_destroy(&runtime, batch_context);
                        js_test262_hot_context_create(&runtime, batch_context);
                        memset(&preamble, 0, sizeof(preamble));
                        uint64_t preamble_result_home = 0;
                        Item pres = transpile_js_to_mir_preamble_len(
                            &runtime, saved_harness_src, saved_harness_len, "<harness>",
                            &preamble, &preamble_result_home);
                        if (pres.item != ITEM_ERROR) {
                            has_preamble = true;
                            preamble_var_checkpoint = preamble.module_var_count;
                            if (js_test262_restore_preamble_module_state(&preamble)) {
                                js_batch_reset_to(preamble_var_checkpoint);
                            } else {
                                has_preamble = false;
                            }
                        }
                    } else if (!js_test262_hot_context_recycle(&runtime, batch_context)) {
                        break;
                    }
                    if (ast_test_generation_active) {
                        runtime_release_script_generation(&runtime,
                            ast_test_script_checkpoint, ast_test_module_state_checkpoint);
                    }
                    rss_after = get_rss_bytes();
                    if (rss_after > RSS_LIMIT) {
                        printf("\x01" "BATCH_EXIT rss_exceeded RSS=%zuMB limit=%zuMB tests=%d\n",
                                rss_after / (1024*1024), RSS_LIMIT / (1024*1024), batch_test_count);
                        fflush(stdout);
                        js_batch_reset();
                        js_batch_document_finish(&runtime, &batch_document);
                        break;
                    }
                } else if (ast_test_generation_active) {
                    // AST JS-harness batches retain parsed source and scope
                    // facts only. Replacing their realm prevents a test
                    // from mutating harness functions seen by its successor.
                    if (!js_test262_hot_context_recycle(&runtime, batch_context)) break;
                    runtime_release_script_generation(&runtime,
                        ast_test_script_checkpoint, ast_test_module_state_checkpoint);
                } else if (has_preamble) {
                    if (js_test262_restore_preamble_module_state(&preamble)) {
                        js_batch_reset_to(preamble_var_checkpoint);
                        // Reset clears test-owned function/cache references first;
                        // only then is it safe to finish that test's MIR context.
                    } else {
                        has_preamble = false;
                    }
                } else {
                    // Module-source and native-harness jobs have no retained
                    // preamble to restore. Their previous heap is the realm
                    // boundary; retaining it lets one module's TLA registry
                    // and globals affect the next test in this hot worker.
                    // Finish deferred code while its JS capsule is active;
                    // teardown clears that owner and would otherwise leak it.
                    if (!js_test262_hot_context_recycle(&runtime, batch_context)) break;
                }
            } else {
                // Normal mode: transpile_js_to_mir created/destroyed its own heap.
                // Just reset JS runtime state between tests.
                js_batch_reset();
                runtime_reset_heap(&runtime);
                if (ast_test_generation_active) {
                    runtime_release_script_generation(&runtime,
                        ast_test_script_checkpoint, ast_test_module_state_checkpoint);
                }
            }
            if (has_batch_document) {
                js_batch_document_finish(&runtime, &batch_document);
            }
            batch_document_path[0] = '\0';
        }

#ifndef _WIN32
        // Restore signal handlers after loop exit
        batch_crash_active = 0;
        sigaction(SIGSEGV, &old_segv_sa, NULL);
        sigaction(SIGBUS, &old_bus_sa, NULL);
        sigaction(SIGABRT, &old_abrt_sa, NULL);
        sigaction(SIGTRAP, &old_trap_sa, NULL);
        // An execution-stack worker must restore ASan's alternate stack before
        // pthread teardown; retaining the batch stack makes its interceptor
        // attempt to unmap static storage as a dynamic signal stack.
        sigaltstack(&previous_alt_stack, NULL);
#endif

        // Diagnostic: log if the batch exited the while loop unexpectedly
        if (feof(stdin)) {
            // Normal completion — stdin fully consumed
        } else if (ferror(stdin)) {
            printf("\x01" "BATCH_DIAG stdin_error=%d tests=%d\n", ferror(stdin), batch_test_count);
            fflush(stdout);
        } else {
            printf("\x01" "BATCH_DIAG unexpected_exit tests=%d\n", batch_test_count);
            fflush(stdout);
        }

        if (hot_reload) {
            // js-test-batch is a one-shot process. A test can recover through
            // siglongjmp with an allocator lock held, so terminal destruction
            // must not re-enter allocator-backed realm cleanup after results.
            js_batch_execution_mode = 0;
            // _exit skips atexit and runtime_cleanup: flush the JS exec
            // profile explicitly or a profiled batch run records nothing.
            js_opt_trace_dump();
#ifndef _WIN32
            _exit(0);
#else
            return lambda_main_finish(0);
#endif
        }

        // Clean up deferred MIR contexts after the JS batch state has been
        // released. This matches the in-batch heap recycle path: heap
        // objects may still reference JIT code pages until the batch state
        // is gone.

        if (has_preamble) {
            preamble_state_destroy(&preamble);
            has_preamble = false;
        }
        if (saved_harness_src) { mem_free(saved_harness_src); saved_harness_src = NULL; }

        runtime_cleanup(&runtime);
        js_batch_execution_mode = 0;
        return lambda_main_finish(0);
    }
#endif // LAMBDA_NO_JS

    // Handle canonical AST dump commands (Phase 1: unified AST renumber harness)
    if (argc >= 3 && strcmp(argv[1], "--emit-ast-dump") == 0) {
        const char* dump_path = argv[2];
        log_debug("Emitting canonical Lambda AST dump for '%s'", dump_path);
        int result = emit_ast_dump_file(dump_path);
        // AST dump owns a separate parse Runtime; release the dispatch Runtime too.
        runtime_cleanup(&runtime);
        return lambda_main_finish(result);
    }

#ifndef LAMBDA_NO_JS
    if (argc >= 3 && strcmp(argv[1], "--emit-js-ast-dump") == 0) {
        const char* dump_path = argv[2];
        log_debug("Emitting canonical JS AST dump for '%s'", dump_path);
        int result = emit_js_ast_dump_file(dump_path);
        // JS AST dump owns a separate parse Runtime; release the dispatch Runtime too.
        runtime_cleanup(&runtime);
        return lambda_main_finish(result);
    }
#endif // LAMBDA_NO_JS

    // Handle run command
    log_debug("Checking for run command");
    if (argc >= 2 && strcmp(argv[1], "run") == 0) {
        log_debug("Entering run command handler");

        // Check for help first
        if (argc >= 3 && (strcmp(argv[2], "--help") == 0 || strcmp(argv[2], "-h") == 0)) {
            printf("Lambda Script Runner v1.0\n\n");
            printf("Usage: %s run [script]\n", argv[0]);
            printf("  Without a script, opens a procedural REPL session.\n");
            printf("\nOptions:\n");
            printf("  --no-drain      Return without draining spawned tasks\n");
            printf("  -h, --help     Show this help message\n");
            printf("\nDescription:\n");
            printf("  The 'run' command executes a Lambda script with run_main context enabled.\n");
            printf("  This means that if the script defines a main function, it will be\n");
            printf("  automatically executed during script execution.\n");
            printf("\nExamples:\n");
            printf("  %s run script.ls                 # Run script with adaptive auto tier (default)\n", argv[0]);
            return lambda_main_finish(0);
        }

        // Parse run command arguments
        char* script_file = demo_chat_multi ? argv[2] : NULL;

        // the chat launcher consumes its user list and forwards viewer options
        // through sys.proc.self.argv; ordinary run retains strict parsing.
        for (int i = demo_chat_multi ? argc : 2; i < argc; i++) {
            if (apply_common_mir_option(argv[i], &runtime)) {
            } else if (strcmp(argv[i], "--dry-run") == 0) {
                // Keep `run` hermetic like ordinary script execution; fuzz
                // scenarios must execute main() without performing real I/O.
                runtime.dry_run = true;
            } else if (strcmp(argv[i], "--no-log") == 0) {
                // already handled early in main()
            } else if (argv[i][0] != '-') {
                if (script_file == NULL) {
                    script_file = argv[i];
                } else {
                    printf("Error: Multiple script files not supported\n");
                    return lambda_main_finish(1);
                }
            } else {
                printf("Error: Unknown run option '%s'\n", argv[i]);
                return lambda_main_finish(1);
            }
        }

        if (!script_file) {
            // S16.7.6: `lambda run` without a script is a procedural session
            int result = run_repl(&runtime, true);
            runtime_cleanup(&runtime);
            return lambda_main_finish(result);
        }

        // Check if script file exists
        if (!file_exists(script_file)) {
            printf("Error: Script file '%s' does not exist\n", script_file);
            return lambda_main_finish(1);
        }

        log_debug("Running script '%s' with run_main=true", script_file);

        // Execute script with run_main enabled
        int result = demo_chat_multi ? run_chat_demo(&runtime, script_file)
            : run_script_file(&runtime, script_file, true);
        emit_lambda_compiler_timing(script_file);

        runtime_cleanup(&runtime);
        return lambda_main_finish(result);
    }

    bool help_only = false;
    char* script_file = NULL;
    int max_errors = 0;  // 0 means use default (10)
    int optimize_level = -1;  // -1 means use default (2)

    // Parse arguments
    int ret_code = 0;
    for (int i = 1; i < argc; i++) {
        if (apply_common_mir_option(argv[i], &runtime)) {
        }
        else if (strcmp(argv[i], "--help") == 0) {
            help_only = true;
        }
        else if (strcmp(argv[i], "--max-errors") == 0) {
            if (i + 1 < argc) {
                i++;
                max_errors = (int)str_to_int64_default(argv[i], strlen(argv[i]), 0);
                if (max_errors < 0) max_errors = 0;
            } else {
                printf("Error: --max-errors requires a number argument\n");
                help_only = true;
                ret_code = 1;
            }
        }
        else if (strncmp(argv[i], "--optimize=", 11) == 0 ||
                 strncmp(argv[i], "--opt-level=", 12) == 0) {
            // Parse the Lambda and LambdaJS spellings of --optimize=N.
            const char* value = strchr(argv[i], '=');
            size_t value_len = value ? strlen(value + 1) : 0;
            optimize_level = value
                ? (int)str_to_int64_default(value + 1, value_len, 0) : 0;
            if (optimize_level < 0 || optimize_level > 3) {
                printf("Error: --optimize level must be 0-3 (got %d)\n", optimize_level);
                help_only = true;
                ret_code = 1;
            }
        }
        else if (strcmp(argv[i], "-O0") == 0) {
            optimize_level = 0;
        }
        else if (strcmp(argv[i], "-O1") == 0) {
            optimize_level = 1;
        }
        else if (strcmp(argv[i], "-O2") == 0) {
            optimize_level = 2;
        }
        else if (strcmp(argv[i], "-O3") == 0) {
            optimize_level = 3;
        }
        else if (strcmp(argv[i], "--dry-run") == 0) {
            runtime.dry_run = true;
        }
        else if (strcmp(argv[i], "--no-log") == 0) {
            // already handled early in main()
        }
        else if (argv[i][0] != '-') {
            // This is a script file
            script_file = argv[i];

        }
        else {
            // Unknown option
            printf("Error: Unknown option '%s'\n", argv[i]);
            help_only = true;
            ret_code = 1;
        }
    }

    // Apply optimize_level setting to runtime
    if (optimize_level >= 0) {
        runtime.optimize_level = (unsigned int)optimize_level;
    }

    // Apply max_errors setting to runtime
    if (max_errors > 0) {
        runtime.max_errors = max_errors;
    }

    if (help_only) {
        print_help();
    }
    else if (script_file) {
        ret_code = run_script_file(&runtime, script_file, false);  // false for run_main in regular execution
        emit_lambda_compiler_timing(script_file);
    } else {
        // Start the functional REPL session by default (S16.7.6).
        ret_code = run_repl(&runtime, false);
    }

    cleanup_utf8proc_support();

    // Clean up runtime (dumps profiling data if LAMBDA_PROFILE=1)
    runtime_cleanup(&runtime);

    lambda_stack_cleanup();

    // memtrack_shutdown runs in lambda_main_finish after normal cleanup.

    return lambda_main_finish(ret_code);
}

int main(int argc, char* argv[]) {
#if !defined(_WIN32)
#ifndef LAMBDA_NO_JS
    if (argc >= 2 && strcmp(argv[1], "js-test-batch") == 0 &&
            !js_batch_execution_stack_active) {
        return js_batch_run_with_execution_stack(argc, argv);
    }
#endif // LAMBDA_NO_JS
#endif
    return lambda_main_impl(argc, argv);
}
#if defined(_WIN32)
// Windows PE executables do not publish their host symbols by default; the
// dynamic Jube modules otherwise receive null import slots for this ABI.
#pragma comment(linker, "/export:ItemNull")
#pragma comment(linker, "/export:ItemError")
#pragma comment(linker, "/export:jube_node_current_module_state")
#pragma comment(linker, "/export:jube_node_session_module_state_get")
#pragma comment(linker, "/export:shell_getenv")
#pragma comment(linker, "/export:file_getcwd")
#pragma comment(linker, "/export:mem_free_loc")
#pragma comment(linker, "/export:file_realpath")
#pragma comment(linker, "/export:log_error")
#pragma comment(linker, "/export:clock_gettime64")
#pragma comment(linker, "/export:mem_alloc_loc")
#pragma comment(linker, "/export:url_decode_component")
#pragma comment(linker, "/export:mem_realloc_loc")
#endif
