/**
 * CSS Animation Unit Tests
 *
 * Tests: property interpolation (float, color, transform),
 * @keyframes parsing, keyframe registry, animation creation/tick.
 */

#include <gtest/gtest.h>
#include <cmath>
#include <cstring>
#include <limits.h>
#include <stdlib.h>
#include <pthread.h>
#include "lib/strbuf.h"
#include "radiant/tagged.hpp"
#include "lib/uv_loop.h"
#include "lib/memtrack.h"

#include "radiant/view.hpp"
#include "radiant/layout.hpp"
#include "radiant/event.hpp"
#include "radiant/render.hpp"
#include "radiant/radiant.hpp"
#include "radiant/window_host.hpp"
#include "radiant/render_css3d.hpp"
#include "radiant/resource_loaders.h"
#include "radiant/network_integration.h"
#include "radiant_style_test_utils.hpp"
#include "lambda/input/input.hpp"
#include "lambda/io/mark_builder.hpp"
#include "lambda/input/css/css_engine.hpp"
#include "lambda/input/css/css_parser.hpp"
#include "lambda/input/css/dom_node.hpp"
#include "lambda/input/css/dom_element.hpp"
#include "lambda/input/css/dom_lifecycle.hpp"
#include "lambda/input/css/selector_matcher.hpp"

extern "C" {
#include "lib/mempool.h"
#include "lib/arena.h"
}

#include "../lambda/runtime/transpiler.hpp"
#include "../lambda/module/radiant/loader_runtime_adapter.hpp"
#include "../lambda/runtime/concurrency.h"
#include "../lambda/js/js_interp.hpp"
#include "../lambda/js/js_runtime.h"
#include "../lambda/js/js_runtime_state.hpp"
#include "../lambda/runtime/interp.hpp"
#include "../lambda/dom/dom.h"
#include "../lambda/dom/dom_events.h"
#include "../lambda/dom/dom_cssom.h"
#include "../lambda/dom/dom_core.h"
#include "../lambda/runtime/gc/gc_heap.h"
#include "../lambda/runtime/lambda-root-frame.hpp"
#include "../lambda/runtime/template_registry.h"
#include "lambda/network/network_thread_pool.h"
#include "lambda/network/enhanced_file_cache.h"

extern "C" bool radiant_document_ensure_evaluator(DomDocument* doc);
extern UiContext ui_context;
extern int view_doc_in_window_with_events(const char*, const char*, bool, const char**, int,
    bool, bool, const RenderPagedOptions*, bool, bool);

static struct {
    unsigned starts, ends, iterations, cancels;
    double elapsed;
} animation_events;

// exercise the production queued event path instead of replacing its dispatcher.
static Item record_animation_event(Item event) {
    Item type = js_get_name_key(event, "type");
    if (js_string_equals(type, "animationstart")) animation_events.starts++;
    if (js_string_equals(type, "animationend")) animation_events.ends++;
    if (js_string_equals(type, "animationiteration")) animation_events.iterations++;
    if (js_string_equals(type, "animationcancel")) animation_events.cancels++;
    animation_events.elapsed = js_get_name_key(event, "elapsedTime").get_double();
    return ItemNull;
}

struct CssomDocumentLifetimeProbe : DomDocumentResourceData {
    unsigned* destroyed;
};

static void cssom_document_lifetime_destroyed(DomDocumentResourceData* data) {
    CssomDocumentLifetimeProbe* probe = (CssomDocumentLifetimeProbe*)data;
    ++*probe->destroyed;
    mem_free(probe);
}

static bool cssom_observe_document_lifetime(DomDocument* document, unsigned* destroyed) {
    CssomDocumentLifetimeProbe* probe = (CssomDocumentLifetimeProbe*)mem_calloc(
        1, sizeof(*probe), MEM_CAT_LAYOUT);
    if (!probe) return false;
    probe->destroyed = destroyed;
    if (dom_document_add_resource(document, probe, cssom_document_lifetime_destroyed)) return true;
    mem_free(probe);
    return false;
}

static DomDocument* cssom_create_owned_document(unsigned* destroyed) {
    Pool* pool = pool_create();
    Input* input = pool ? Input::create(pool) : nullptr;
    DomDocument* document = input ? dom_document_create(input) : nullptr;
    if (!document) {
        if (pool) pool_destroy(pool);
        return nullptr;
    }
    dom_document_finalize_loader_pool(document, pool);
    document->root = lam::up(DomElement::create(document, "html", nullptr));
    if (!document->root || !cssom_observe_document_lifetime(document, destroyed)) {
        free_document(document);
        return nullptr;
    }
    return document;
}

TEST(DomDocumentOwnership, HeaplessSupportContextCanResetBeforeTeardown) {
    Runtime runtime = {};
    runtime_init(&runtime);
    EvalContext* owner = runtime_get_eval_context(&runtime);
    bool bound = owner && eval_context_init(owner) && js_runtime_state_init(owner);
    EXPECT_TRUE(bound);
    if (bound) {
        EXPECT_EQ(owner->heap, nullptr);
        // A DOM policy support capsule is valid before any JS heap values exist.
        js_batch_reset();
        EXPECT_EQ(owner->heap, nullptr);
        EXPECT_EQ(root_vector_count(&js_runtime_state.realm_slots.values), 0);
    }
    runtime_cleanup(&runtime);
}

TEST(DomDocumentOwnership, LoaderRuntimeSurvivesActiveCleanupAndRetries) {
    UiContext ui = {};
    struct Cleanup {
        UiContext* ui;
        ~Cleanup() { ui_context_release_loader_runtime(ui); }
    } cleanup = {&ui};
    Runtime* runtime = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
    ASSERT_NE(runtime, nullptr);
    runtime_init(runtime);
    ui.loader_runtime = lam::own(runtime);
    EvalContext* owner = runtime_get_eval_context(runtime);
    ASSERT_NE(owner, nullptr);
    ASSERT_TRUE(eval_context_transfer_thread(owner));
    ASSERT_FALSE(item_is_error(js_interp_execute_source(runtime, "null;", 5,
        "loader-runtime-owner.js", nullptr)));
    LambdaScheduler* scheduler = lambda_scheduler_create_hosted(3);
    ASSERT_NE(scheduler, nullptr);
    runtime_set_scheduler(runtime, scheduler);
    {
        RuntimeExecutionScope active(owner);
        ui.destroy();
        EXPECT_EQ(ui.loader_runtime.get(), runtime);
        EXPECT_FALSE(ui_context_release_loader_runtime(&ui));
        EXPECT_EQ(ui.loader_runtime.get(), runtime);
        EXPECT_EQ(runtime_scheduler(runtime), scheduler);
        EXPECT_FALSE(runtime->cleanup_incomplete);
    }
    EXPECT_TRUE(ui_context_release_loader_runtime(&ui));
    EXPECT_EQ(ui.loader_runtime.get(), nullptr);
}

TEST(DomDocumentOwnership, WindowRetainsRefusedDocumentAndLoaderUntilRetry) {
    ASSERT_EXIT({
        UiContext ui = {};
        Runtime* loader = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        Runtime other = {};
        if (!loader) _Exit(2);
        runtime_init(loader);
        runtime_init(&other);
        ui.loader_runtime = lam::own(loader);
        if (!runtime_get_eval_context(loader) || !runtime_get_eval_context(&other)) _Exit(3);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(4);
        document->js.runtime = loader;
        document->lambda_runtime = &other;
        ui.document = lam::up(document);
        ui.paged_scroll_x = 12.0f;
        ui.paged_scroll_y = 34.0f;
        // An owner mismatch must not detach the shell or its loader.
        ui.destroy();
        if (ui.document.get() != document || ui.loader_runtime.get() != loader || destroyed ||
            ui.paged_scroll_x != 12.0f || ui.paged_scroll_y != 34.0f) _Exit(5);
        document->js.runtime = nullptr;
        document->lambda_runtime = nullptr;
        document->destroying = true;
        ui.destroy_document();
        if (ui.document.get() != document || destroyed || ui.paged_scroll_x != 12.0f) _Exit(6);
        document->destroying = false;
        ui.destroy_document();
        if (ui.document || destroyed != 1 || ui.paged_scroll_x != 0.0f ||
            ui.paged_scroll_y != 0.0f || ui.loader_runtime.get() != loader) _Exit(7);
        if (!ui_context_release_loader_runtime(&ui)) _Exit(8);
        runtime_cleanup(&other);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, WindowRetainsDocumentWhileItsEvaluatorRuns) {
    ASSERT_EXIT({
        Runtime* runtime = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        if (!runtime) _Exit(2);
        runtime_init(runtime);
        EvalContext* owner = runtime_get_eval_context(runtime);
        if (!owner || !eval_context_transfer_thread(owner) ||
            item_is_error(js_interp_execute_source(runtime, "null;", 5,
                "active-window-document.js", nullptr))) _Exit(3);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(4);
        document->js.runtime = runtime;
        document->lambda_runtime = runtime;
        document->owns_script_runtime = true;
        UiContext ui = {};
        ui.document = lam::up(document);
        {
            RuntimeExecutionScope active(owner);
            if (document_runtime_cleanup_ready(document) || ui.destroy_document() ||
                ui.document.get() != document || destroyed || !runtime_heap(runtime)) _Exit(5);
        }
        if (!ui.destroy_document() || ui.document || destroyed != 1) _Exit(6);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, WindowRetainsDocumentWhileItsLoaderRuns) {
    ASSERT_EXIT({
        Runtime loader = {};
        runtime_init(&loader);
        EvalContext* owner = runtime_get_eval_context(&loader);
        if (!owner || !eval_context_transfer_thread(owner)) _Exit(2);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(3);
        document->loader_runtime = lam::up(&loader);
        UiContext ui = {};
        ui.document = lam::up(document);
        {
            RuntimeExecutionScope active(owner);
            if (document_runtime_cleanup_ready(document) || ui.destroy_document() ||
                ui.document.get() != document || destroyed) _Exit(4);
        }
        if (!ui.destroy_document() || ui.document || destroyed != 1) _Exit(5);
        runtime_cleanup(&loader);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, RetiringDocumentRejectsNewEvaluatorOwners) {
    ASSERT_EXIT({
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(2);
        LambdaDocumentLifetimeGuard* guard = lambda_document_lifetime_guard_begin(document);
        if (!guard || radiant_document_ensure_evaluator(document) ||
            layout_document_package_runtime(document, "lambda.dom") || document->lambda_runtime) _Exit(3);
        if (!lambda_document_lifetime_guard_end(guard)) _Exit(4);
        free_document(document);
        _Exit(destroyed == 1 ? 0 : 5);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, WindowRefusesDistinctRuntimesSharingOneEvaluator) {
    ASSERT_EXIT({
        Runtime* first = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        Runtime* second = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        if (!first || !second) _Exit(2);
        runtime_init(first);
        runtime_init(second);
        EvalContext* owner = runtime_get_eval_context(first);
        if (!owner || !eval_context_transfer_thread(owner)) _Exit(3);
        second->eval_context = owner;
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(4);
        document->js.runtime = first;
        document->lambda_runtime = second;
        UiContext ui = {};
        ui.document = lam::up(document);
        if (ui.destroy_document() || ui.document.get() != document || destroyed) _Exit(5);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

static Runtime* cssom_guarded_loader(LambdaScheduler** out_scheduler, void* other_document,
                                     bool with_heap = false) {
    Runtime* loader = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
    if (!loader) return nullptr;
    runtime_init(loader);
    EvalContext* owner = runtime_get_eval_context(loader);
    if (!owner || !eval_context_transfer_thread(owner)) return nullptr;
    if (with_heap && (item_is_error(js_interp_execute_source(loader, "null;", 5,
            "guarded-export-loader.js", nullptr)) || !runtime_heap(loader))) return nullptr;
    LambdaScheduler* scheduler = runtime_scheduler(loader);
    if (!scheduler) scheduler = lambda_scheduler_create_hosted(3);
    if (!scheduler) return nullptr;
    runtime_set_scheduler(loader, scheduler);
    if (!lambda_document_retirement_guard_begin(scheduler, other_document)) return nullptr;
    *out_scheduler = scheduler;
    return loader;
}

TEST(DomDocumentOwnership, WindowRetainsWebViewsWhenDocumentJoinRefuses) {
    ASSERT_EXIT({
        int other_document = 0;
        LambdaScheduler* scheduler = nullptr;
        Runtime* loader = cssom_guarded_loader(&scheduler, &other_document);
        if (!loader) _Exit(2);
        EvalContext* owner = runtime_get_eval_context(loader);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        UiContext ui = {};
        if (!document || ui_context_init(&ui, true, 1.0f) != 0) _Exit(6);
        // An empty manager needs only a non-null window identity; it creates no native handles.
        WebViewManager* manager = webview_manager_create((RadiantWindow*)&ui);
        if (!manager) _Exit(7);
        ui.webview_mgr = manager;
        ui.document = lam::up(document);
        ui.loader_runtime = lam::own(loader);
        document->loader_runtime = lam::up(loader);
        if (ui_context_cleanup(&ui) || ui.document.get() != document ||
            ui.webview_mgr != manager || destroyed) _Exit(8);
        if (!eval_context_transfer_thread(owner) ||
            !lambda_document_retirement_guard_end(scheduler, &other_document) ||
            !ui_context_cleanup(&ui) || ui.webview_mgr || destroyed != 1) _Exit(9);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

static void exercise_export_session_retention(bool loader_refusal) {
    Runtime first = {};
    Runtime second = {};
    runtime_init(&first);
    runtime_init(&second);
    if (!runtime_get_eval_context(&first) || !runtime_get_eval_context(&second)) _Exit(2);
    unsigned destroyed = 0;
    DomDocument* document = cssom_create_owned_document(&destroyed);
    UiContext* ui = (UiContext*)mem_calloc(1, sizeof(UiContext), MEM_CAT_LAYOUT);
    Url* url = url_parse("file:///export-session-test.html");
    if (!document || !ui || !url || ui_context_init(ui, true, 1.0f) != 0) _Exit(3);
    Runtime* loader = nullptr;
    LambdaScheduler* scheduler = nullptr;
    int other_document = 0;
    if (loader_refusal) {
        loader = cssom_guarded_loader(&scheduler, &other_document);
        if (!loader) _Exit(6);
        ui->loader_runtime = lam::own(loader);
    } else {
        document->js.runtime = &first;
        document->lambda_runtime = &second;
    }
    ui->document = lam::up(document);
    RenderExportSession session = {};
    session.ui_context = lam::up(ui);
    session.owned_ui_context = lam::own(ui);
    session.base_url = lam::own(url);
    session.document = lam::up(document);
    if (render_export_session_end(&session) || session.owned_ui_context.get() != ui ||
        session.ui_context.get() != ui || session.base_url.get() != url ||
        session.document.get() != (loader_refusal ? nullptr : document) ||
        destroyed != (loader_refusal ? 1u : 0u)) _Exit(4);
    if (loader_refusal) {
        if (!lambda_document_retirement_guard_end(scheduler, &other_document)) _Exit(10);
    } else {
        document->js.runtime = nullptr;
        document->lambda_runtime = nullptr;
    }
    if (!render_export_session_end(&session) || session.owned_ui_context || session.ui_context ||
        session.base_url || session.document || destroyed != 1) _Exit(5);
    runtime_cleanup(&first);
    runtime_cleanup(&second);
    _Exit(0);
}

TEST(DomDocumentOwnership, ExportSessionRetainsRefusedDocumentAndUrl) {
    ASSERT_EXIT(exercise_export_session_retention(false), ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, ExportSessionClearsDocumentAndRetainsUrlOnLoaderRefusal) {
    ASSERT_EXIT(exercise_export_session_retention(true), ::testing::ExitedWithCode(0), "");
}

struct CssomExportRetirementProbe : DomDocumentResourceData {
    bool* reentry_refused;
};

static void cssom_export_retirement_destroyed(DomDocumentResourceData* data) {
    CssomExportRetirementProbe* probe = (CssomExportRetirementProbe*)data;
    *probe->reentry_refused = !render_export_retire_pending();
    mem_free(probe);
}

static void cssom_export_retirement_uv_callback(uv_timer_t* timer) {
    bool* refused = (bool*)timer->data;
    *refused = !render_export_retire_pending();
    uv_close((uv_handle_t*)timer, nullptr);
}

struct CssomExportCloseProbe : DomDocumentResourceData {
    RenderExportSession* session;
    bool* refused;
};

static void cssom_export_close_reenter(DomDocumentResourceData* data) {
    CssomExportCloseProbe* probe = (CssomExportCloseProbe*)data;
    *probe->refused = !render_export_session_finish(probe->session);
    mem_free(probe);
}

struct CssomExportThreadProbe {
    RenderExportSession* session;
    bool end_refused;
    bool handoff_refused;
    size_t pending;
};

static void* cssom_export_wrong_thread(void* data) {
    CssomExportThreadProbe* probe = (CssomExportThreadProbe*)data;
    probe->end_refused = !render_export_session_end(probe->session);
    probe->handoff_refused = !render_export_session_finish(probe->session);
    probe->pending = render_export_pending_count();
    return nullptr;
}

static bool cssom_guarded_export(RenderExportSession* session, int* other_document,
        LambdaScheduler** scheduler, Runtime** loader, unsigned* destroyed, bool with_heap = false) {
    if (!render_export_session_begin_source(session, "<html><body>export</body></html>",
            80, 60, false)) return false;
    UiContext* ui = session->ui_context;
    DomDocument* document = session->document;
    if (!ui || !document || !session->base_url || ui->loader_runtime || document->loader_runtime ||
            !cssom_observe_document_lifetime(document, destroyed)) return false;
    *loader = cssom_guarded_loader(scheduler, other_document, with_heap);
    if (!*loader) return false;
    ui->loader_runtime = lam::own(*loader);
    document->loader_runtime = lam::up(*loader);
    return true;
}

struct CssomWindowHostFixture {
    NetworkThreadPool* pool;
    EnhancedFileCache* cache;
    BrowsingSession* browsing;
    Pool* load_pool;
    Url* cwd;
    DomDocument* document;
    unsigned destroyed;
};

static bool cssom_start_window_host(CssomWindowHostFixture* fixture) {
    char preview[] = "1-3";
    char exported[] = "2";
    char imported[] = "4-5";
    RenderPagedOptions options = render_paged_options_default();
    options.preview_pages = lam::up((const char*)preview);
    options.export_pages = lam::up((const char*)exported);
    options.import_pages = lam::up((const char*)imported);
    if (!radiant_window_host_begin(&options)) return false;
    const RenderPagedOptions* owned = radiant_window_host_options();
    if (!owned || owned->preview_pages.get() == preview || owned->export_pages.get() == exported ||
            owned->import_pages.get() == imported) return false;
    preview[0] = exported[0] = imported[0] = '9';
    if (strcmp(owned->preview_pages, "1-3") || strcmp(owned->export_pages, "2") ||
            strcmp(owned->import_pages, "4-5")) return false;
    if (ui_context_init(&ui_context, true, 1.0f) != 0) return false;
    ui_context.paged_options = lam::up(owned);
    fixture->document = cssom_create_owned_document(&fixture->destroyed);
    fixture->pool = thread_pool_create(1);
    fixture->cache = enhanced_cache_create("temp/accounting-window-host-test", 1024 * 1024, 16);
    fixture->browsing = session_create(fixture->pool, fixture->cache);
    fixture->load_pool = pool_create();
    fixture->cwd = get_current_dir();
    if (!fixture->document || !fixture->pool || !fixture->cache || !fixture->browsing ||
            !fixture->load_pool || !fixture->cwd) return false;
    ui_context.document = lam::up(fixture->document);
    ui_context.browsing_session = fixture->browsing;
    radiant_window_host_loop_started();
    return true;
}

static bool cssom_finish_window_host(CssomWindowHostFixture* fixture) {
    return radiant_window_host_finish(fixture->pool, fixture->cache, fixture->load_pool,
                                      fixture->cwd, false, true);
}

struct CssomWindowHostThreadProbe {
    bool retry_refused;
    bool begin_refused;
};

static void* cssom_window_host_wrong_thread(void* data) {
    CssomWindowHostThreadProbe* probe = (CssomWindowHostThreadProbe*)data;
    probe->retry_refused = !radiant_window_host_retry();
    probe->begin_refused = !radiant_window_host_begin(nullptr);
    return nullptr;
}

static void cssom_window_host_uv_callback(uv_timer_t* timer) {
    bool* refused = (bool*)timer->data;
    *refused = !radiant_window_host_retry();
    uv_close((uv_handle_t*)timer, nullptr);
}

struct CssomWindowHostReentry : DomDocumentResourceData {
    bool* refused;
};

static void cssom_window_host_resource_destroyed(DomDocumentResourceData* data) {
    CssomWindowHostReentry* probe = (CssomWindowHostReentry*)data;
    *probe->refused = !radiant_window_host_retry();
    mem_free(probe);
}

TEST(DomDocumentOwnership, WindowHostRetainsServicesAndOptionsUntilDocumentRetry) {
    ASSERT_EXIT({
        bool prior_deferred = dom_retire_set_deferred(false);
        CssomWindowHostFixture fixture = {};
        if (!cssom_start_window_host(&fixture) || radiant_window_host_process_shutdown_ready()) _Exit(2);
        int other_document = 0;
        LambdaScheduler* scheduler = nullptr;
        Runtime* loader = cssom_guarded_loader(&scheduler, &other_document);
        if (!loader) _Exit(3);
        ui_context.loader_runtime = lam::own(loader);
        fixture.document->loader_runtime = lam::up(loader);
        bool reentry_refused = false;
        CssomWindowHostReentry* probe = (CssomWindowHostReentry*)mem_calloc(
            1, sizeof(*probe), MEM_CAT_LAYOUT);
        if (!probe) _Exit(4);
        probe->refused = &reentry_refused;
        if (!dom_document_add_resource(fixture.document, probe, cssom_window_host_resource_destroyed)) _Exit(5);
        // The host must capture every owner even when retirement cannot allocate.
        memtrack_fault_inject(0);
        bool closed = cssom_finish_window_host(&fixture);
        memtrack_fault_clear();
        if (closed || !radiant_window_host_pending() || ui_context.document.get() != fixture.document ||
            ui_context.browsing_session != fixture.browsing || fixture.destroyed ||
            !lambda_uv_is_host_owned() || !lambda_uv_loop() || !pool_calloc(fixture.load_pool, 8) ||
            !url_get_href(fixture.cwd) || !enhanced_cache_get_directory(fixture.cache) ||
            thread_pool_get_active_count(fixture.pool) != 0 ||
            strcmp(ui_context.paged_options->preview_pages, "1-3") ||
            !dom_retire_set_deferred(true)) _Exit(6);
        if (radiant_window_host_process_shutdown_ready() || !radiant_window_host_pending()) _Exit(15);
        {
            RuntimeExecutionScope active(runtime_get_eval_context(loader));
            if (radiant_window_host_retry() || !radiant_window_host_pending() || fixture.destroyed) _Exit(14);
        }
        CssomWindowHostThreadProbe thread_probe = {};
        pthread_t thread;
        if (pthread_create(&thread, nullptr, cssom_window_host_wrong_thread, &thread_probe) != 0 ||
                pthread_join(thread, nullptr) != 0 || !thread_probe.retry_refused ||
                !thread_probe.begin_refused) _Exit(7);
        bool uv_refused = false;
        uv_timer_t timer = {};
        if (uv_timer_init(lambda_uv_loop(), &timer) != 0) _Exit(8);
        timer.data = &uv_refused;
        if (uv_timer_start(&timer, cssom_window_host_uv_callback, 0, 0) != 0) _Exit(9);
        lambda_uv_run_loop(lambda_uv_loop(), UV_RUN_NOWAIT);
        if (!uv_refused || radiant_window_host_begin(nullptr) || !radiant_window_host_pending() ||
                ui_context.document.get() != fixture.document || fixture.destroyed) _Exit(10);
        EvalContext* owner = runtime_get_eval_context(loader);
        const RenderPagedOptions* previous_options = ui_context.paged_options;
        if (!eval_context_transfer_thread(owner) ||
                !lambda_document_retirement_guard_end(scheduler, &other_document) ||
                !radiant_window_host_begin(previous_options) || radiant_window_host_pending() ||
                ui_context.document || ui_context.browsing_session || ui_context.paged_options ||
                fixture.destroyed != 1 || !reentry_refused || lambda_uv_loop() ||
                lambda_uv_is_host_owned()) _Exit(11);
        const RenderPagedOptions* copied_options = radiant_window_host_options();
        if (!copied_options || strcmp(copied_options->preview_pages, "1-3") ||
                strcmp(copied_options->export_pages, "2") || strcmp(copied_options->import_pages, "4-5") ||
                ui_context_init(&ui_context, true, 1.0f) != 0 ||
                !radiant_window_host_finish(nullptr, nullptr, nullptr, nullptr, false, false)) _Exit(12);
        if (dom_retire_set_deferred(prior_deferred)) _Exit(13);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, WindowHostRetainsServicesUntilExportRetry) {
    ASSERT_EXIT({
        int other_document = 0;
        LambdaScheduler* scheduler = nullptr;
        Runtime* loader = nullptr;
        unsigned export_destroyed = 0;
        {
            RenderExportSession session = {};
            if (!cssom_guarded_export(&session, &other_document, &scheduler, &loader,
                    &export_destroyed) || render_export_session_finish(&session)) _Exit(2);
        }
        CssomWindowHostFixture fixture = {};
        if (!cssom_start_window_host(&fixture) || cssom_finish_window_host(&fixture) ||
            !radiant_window_host_pending() || render_export_pending_count() != 1 ||
            ui_context.document.get() != fixture.document || fixture.destroyed || export_destroyed ||
            ui_context.browsing_session != fixture.browsing || !lambda_uv_loop() ||
            !enhanced_cache_get_directory(fixture.cache) || !url_get_href(fixture.cwd)) _Exit(3);
        if (radiant_window_host_process_shutdown_ready() || !radiant_window_host_pending()) _Exit(5);
        if (!eval_context_transfer_thread(runtime_get_eval_context(loader)) ||
            !lambda_document_retirement_guard_end(scheduler, &other_document) ||
            !radiant_window_host_process_shutdown_ready() || radiant_window_host_pending() ||
            render_export_pending_count() || fixture.destroyed != 1 || export_destroyed != 1 ||
            ui_context.browsing_session || lambda_uv_loop()) _Exit(4);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, WindowHostWaitsForAnActiveExportLease) {
    ASSERT_EXIT({
        RenderExportSession session = {};
        if (!render_export_session_begin_source(&session, "<html></html>", 80, 60, false)) _Exit(2);
        CssomWindowHostFixture fixture = {};
        if (!cssom_start_window_host(&fixture) || cssom_finish_window_host(&fixture) ||
            !radiant_window_host_pending() || ui_context.document.get() != fixture.document ||
            fixture.destroyed || !lambda_uv_has_host_leases()) _Exit(3);
        if (!render_export_session_finish(&session) || lambda_uv_has_host_leases() ||
            !radiant_window_host_retry() || radiant_window_host_pending() ||
            fixture.destroyed != 1 || ui_context.browsing_session || lambda_uv_loop()) _Exit(4);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

static int cssom_failed_view_with_borrowed_options() {
    char pages[] = "1-3";
    RenderPagedOptions options = render_paged_options_default();
    options.preview_pages = lam::up((const char*)pages);
    return view_doc_in_window_with_events("temp/accounting-host.unsupported", nullptr, true,
        nullptr, 0, false, false, &options, false, false);
}

TEST(DomDocumentOwnership, WindowHostRetainsFailedLoadUntilExportRetry) {
    ASSERT_EXIT({
        int other_document = 0;
        LambdaScheduler* scheduler = nullptr;
        Runtime* loader = nullptr;
        unsigned export_destroyed = 0;
        {
            RenderExportSession session = {};
            if (!cssom_guarded_export(&session, &other_document, &scheduler, &loader,
                    &export_destroyed) || render_export_session_finish(&session)) _Exit(2);
        }
        if (cssom_failed_view_with_borrowed_options() == 0 || !radiant_window_host_pending() ||
            !ui_context.browsing_session || !ui_context.browsing_session->file_cache ||
            !enhanced_cache_get_directory(ui_context.browsing_session->file_cache) ||
            !ui_context.paged_options || strcmp(ui_context.paged_options->preview_pages, "1-3") ||
            !lambda_uv_loop() || !lambda_uv_is_host_owned() || export_destroyed) _Exit(3);
        if (!eval_context_transfer_thread(runtime_get_eval_context(loader)) ||
            !lambda_document_retirement_guard_end(scheduler, &other_document) ||
            !radiant_window_host_retry() || radiant_window_host_pending() ||
            render_export_pending_count() || export_destroyed != 1 ||
            ui_context.browsing_session || ui_context.paged_options || lambda_uv_loop()) _Exit(4);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, WindowHostOptionAllocationFailureLeavesNoOwner) {
    ASSERT_EXIT({
        RenderPagedOptions options = render_paged_options_default();
        options.preview_pages = lam::up((const char*)"1-3");
        options.export_pages = lam::up((const char*)"2");
        options.import_pages = lam::up((const char*)"4-5");
        for (size_t allocations = 0; allocations < 3; allocations++) {
            memtrack_fault_inject(allocations);
            bool begun = radiant_window_host_begin(&options);
            memtrack_fault_clear();
            if (begun || radiant_window_host_pending() || radiant_window_host_options()) _Exit(2);
        }
        if (!radiant_window_host_begin(nullptr) || ui_context_init(&ui_context, true, 1.0f) != 0 ||
                !radiant_window_host_finish(nullptr, nullptr, nullptr, nullptr, false, false)) _Exit(3);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, ExportCloseCannotTransferDuringItsOwnResourceWalk) {
    ASSERT_EXIT({
        RenderExportSession session = {};
        if (!render_export_session_begin_source(&session, "<html></html>", 80, 60, false)) _Exit(2);
        bool refused = false;
        CssomExportCloseProbe* probe = (CssomExportCloseProbe*)mem_calloc(
            1, sizeof(*probe), MEM_CAT_LAYOUT);
        if (!probe) _Exit(3);
        probe->session = &session;
        probe->refused = &refused;
        if (!dom_document_add_resource(session.document, probe, cssom_export_close_reenter)) _Exit(4);
        if (!render_export_session_finish(&session) || !refused || session.owned_ui_context ||
            session.deferred_owner || render_export_pending_count()) _Exit(5);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, ExportCloseStaysOnItsOwnerThread) {
    ASSERT_EXIT({
        RenderExportSession session = {};
        if (!render_export_session_begin_source(&session, "<html></html>", 80, 60, false)) _Exit(2);
        UiContext* ui = session.ui_context;
        Url* base = session.base_url;
        DomDocument* document = session.document;
        CssomExportThreadProbe probe = {};
        probe.session = &session;
        pthread_t thread;
        if (pthread_create(&thread, nullptr, cssom_export_wrong_thread, &probe) != 0 ||
                pthread_join(thread, nullptr) != 0) _Exit(3);
        if (!probe.end_refused || !probe.handoff_refused || probe.pending ||
            session.ui_context.get() != ui || session.base_url.get() != base ||
            session.document.get() != document || render_export_pending_count()) _Exit(4);
        if (!render_export_session_finish(&session) || session.owned_ui_context ||
            session.base_url || render_export_pending_count()) _Exit(5);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, DeferredExportRetainsBorrowedCallerRuntime) {
    ASSERT_EXIT({
        Runtime* runtime = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        if (!runtime) _Exit(2);
        runtime_init(runtime);
        EvalContext* owner = runtime_get_eval_context(runtime);
        if (!owner || !eval_context_transfer_thread(owner) ||
            item_is_error(js_interp_execute_source(runtime, "null;", 5,
                "borrowed-export-caller.js", nullptr))) _Exit(3);
        Heap* heap = runtime_heap(runtime);
        {
            RuntimeExecutionScope active(owner);
            RenderExportSession session = {};
            if (!render_export_session_begin_source(&session, "<html></html>", 80, 60, false) ||
                    runtime->native_borrows != 1) _Exit(4);
            // Package layout may leave a document borrowing the caller's evaluator.
            session.document->loader_runtime = lam::up(runtime);
            if (render_export_session_finish(&session) || render_export_pending_count() != 1) _Exit(5);
        }
        runtime_reset_heap(runtime);
        if (runtime_heap(runtime) != heap || runtime->native_borrows != 1 ||
            runtime_try_cleanup(runtime) != RUNTIME_CLEANUP_RETRY || !render_export_retire_pending() ||
            render_export_pending_count() || runtime->native_borrows || runtime_heap(runtime) != heap) _Exit(6);
        if (runtime_try_cleanup(runtime) != RUNTIME_CLEANUP_COMPLETE) _Exit(7);
        mem_free(runtime);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, ExportHandoffSurvivesStackAndAllocationFailure) {
    ASSERT_EXIT({
        if (render_export_pending_count()) _Exit(2);
        int other_document = 0;
        LambdaScheduler* scheduler = nullptr;
        Runtime* loader = nullptr;
        DomDocument* document = nullptr;
        Url* base = nullptr;
        unsigned destroyed = 0;
        bool reentry_refused = false;
        {
            RenderExportSession session = {};
            if (!cssom_guarded_export(&session, &other_document, &scheduler, &loader, &destroyed)) _Exit(3);
            document = session.document;
            base = session.base_url;
            CssomExportRetirementProbe* probe = (CssomExportRetirementProbe*)mem_calloc(
                1, sizeof(*probe), MEM_CAT_LAYOUT);
            if (!probe) _Exit(5);
            probe->reentry_refused = &reentry_refused;
            if (!dom_document_add_resource(document, probe, cssom_export_retirement_destroyed)) _Exit(6);
            // The preallocated owner must accept the transfer even when close cannot allocate.
            memtrack_fault_inject(0);
            bool completed = render_export_session_finish(&session);
            memtrack_fault_clear();
            if (completed || session.owned_ui_context || session.base_url || session.document ||
                render_export_pending_count() != 1 || destroyed || !url_get_href(base)) _Exit(8);
        }
        EvalContext* owner = runtime_get_eval_context(loader);
        if (radiant_window_host_process_shutdown_ready() || render_export_pending_count() != 1) _Exit(16);
        {
            RuntimeExecutionScope active(owner);
            if (render_export_retire_pending() || render_export_pending_count() != 1 || destroyed) _Exit(9);
        }
        bool uv_refused = false;
        uv_timer_t timer = {};
        if (uv_timer_init(lambda_uv_loop(), &timer) != 0) _Exit(10);
        timer.data = &uv_refused;
        if (uv_timer_start(&timer, cssom_export_retirement_uv_callback, 0, 0) != 0) _Exit(11);
        lambda_uv_run_loop(lambda_uv_loop(), UV_RUN_NOWAIT);
        if (!uv_refused || render_export_retire_pending() || render_export_pending_count() != 1 ||
            destroyed || !url_get_href(base)) _Exit(12);
        if (!eval_context_transfer_thread(owner) ||
            !lambda_document_retirement_guard_end(scheduler, &other_document)) _Exit(13);
        UiContext host = {};
        host.input_dispatch_depth = 1;
        radiant_pump_js_event_loop(&host, -1);
        if (render_export_pending_count() != 1 || destroyed) _Exit(14);
        host.input_dispatch_depth = 0;
        radiant_pump_js_event_loop(&host, -1);
        if (render_export_pending_count() || destroyed != 1 || !reentry_refused) _Exit(15);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, ExportRetirementAdvancesOtherOwnersWhenOneIsBlocked) {
    ASSERT_EXIT({
        int documents[2] = {};
        LambdaScheduler* schedulers[2] = {};
        Runtime* loaders[2] = {};
        unsigned destroyed[2] = {};
        for (int i = 0; i < 2; i++) {
            RenderExportSession session = {};
            if (!cssom_guarded_export(&session, &documents[i], &schedulers[i], &loaders[i],
                    &destroyed[i]) || render_export_session_finish(&session)) _Exit(2);
        }
        if (render_export_pending_count() != 2 ||
            !eval_context_transfer_thread(runtime_get_eval_context(loaders[1])) ||
            !lambda_document_retirement_guard_end(schedulers[1], &documents[1]) ||
            render_export_retire_pending() || render_export_pending_count() != 1 ||
            destroyed[0] || destroyed[1] != 1) _Exit(3);
        if (!eval_context_transfer_thread(runtime_get_eval_context(loaders[0])) ||
            !lambda_document_retirement_guard_end(schedulers[0], &documents[0]) ||
            !render_export_retire_pending() || render_export_pending_count() ||
            destroyed[0] != 1) _Exit(4);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, ExportRetirementKeepsSharedLoopUntilAllOwnersFinish) {
    ASSERT_EXIT({
        int documents[2] = {};
        LambdaScheduler* schedulers[2] = {};
        Runtime* loaders[2] = {};
        unsigned destroyed[2] = {};
        for (int i = 0; i < 2; i++) {
            RenderExportSession session = {};
            if (!cssom_guarded_export(&session, &documents[i], &schedulers[i], &loaders[i],
                    &destroyed[i], true) || render_export_session_finish(&session)) _Exit(2);
        }
        if (!lambda_uv_loop() || render_export_pending_count() != 2) _Exit(30);
        if (!eval_context_transfer_thread(runtime_get_eval_context(loaders[1])) ||
            !lambda_document_retirement_guard_end(schedulers[1], &documents[1])) _Exit(31);
        if (render_export_retire_pending() || render_export_pending_count() != 1 ||
            destroyed[0] || destroyed[1] != 1) _Exit(32);
        if (!lambda_uv_loop()) _Exit(33);
        if (!eval_context_transfer_thread(runtime_get_eval_context(loaders[0])) ||
            !lambda_document_retirement_guard_end(schedulers[0], &documents[0]) ||
            !render_export_retire_pending() || render_export_pending_count() || destroyed[0] != 1) _Exit(4);
        if (lambda_uv_loop()) lambda_uv_cleanup();
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

static void cssom_export_during_loop_cleanup(uv_handle_t* handle) {
    bool* refused = (bool*)handle->data;
    RenderExportSession session = {};
    *refused = !render_export_session_begin_source(&session, "<html></html>", 80, 60, false) &&
        !session.deferred_owner && !session.owned_ui_context;
}

TEST(DomDocumentOwnership, ExportLeaseProtectsLoopAndRejectsTeardownReentry) {
    ASSERT_EXIT({
        RenderExportSession session = {};
        if (!render_export_session_begin_source(&session, "<html></html>", 80, 60, false) ||
            lambda_uv_init() != 0 || !lambda_uv_has_host_leases() || !lambda_uv_is_host_owned()) _Exit(2);
        uv_loop_t* loop = lambda_uv_loop();
        bool reentry_refused = false;
        uv_timer_t timer = {};
        if (!loop || uv_timer_init(loop, &timer) != 0) _Exit(3);
        timer.data = &reentry_refused;
        uv_close((uv_handle_t*)&timer, cssom_export_during_loop_cleanup);
        lambda_uv_cleanup();
        lambda_uv_abandon();
        if (lambda_uv_loop() != loop || !lambda_uv_has_host_leases() || reentry_refused ||
            radiant_window_host_process_shutdown_ready()) _Exit(4);
        if (!render_export_session_finish(&session) || lambda_uv_has_host_leases() ||
            !radiant_window_host_process_shutdown_ready() || lambda_uv_loop() != loop) _Exit(5);
        lambda_uv_cleanup();
        if (lambda_uv_loop() || !reentry_refused || lambda_uv_has_host_leases()) _Exit(6);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, ExportHandoffReservationFailsBeforeAcquisition) {
    ASSERT_EXIT({
        for (size_t allocations = 0; allocations < 2; allocations++) {
            RenderExportSession session = {};
            memtrack_fault_inject(allocations);
            bool begun = render_export_session_begin_source(&session, "<html></html>", 80, 60, false);
            memtrack_fault_clear();
            if (begun || session.owned_ui_context || session.base_url || session.deferred_owner ||
                render_export_pending_count()) _Exit(2);
        }
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, FailedExportSetupReleasesReservedOwner) {
    ASSERT_EXIT({
        RenderExportSession session = {};
        if (render_export_session_begin_source(&session, "", 80, 60, false) ||
            session.owned_ui_context || session.base_url || session.deferred_owner ||
            render_export_pending_count()) _Exit(2);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, RuntimeCleanupOwnsRecursiveDocumentRelease) {
    for (int owned = 0; owned < 3; ++owned) {
        Runtime* runtime = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        ASSERT_NE(runtime, nullptr);
        runtime_init(runtime);
        struct Cleanup {
            Runtime* runtime;
            ~Cleanup() { if (runtime) { runtime_cleanup(runtime); mem_free(runtime); } }
        } cleanup = {runtime};
        ASSERT_TRUE(eval_context_transfer_thread(runtime_get_eval_context(runtime)));
        ASSERT_FALSE(item_is_error(js_interp_execute_source(runtime, "null;", 5,
            "recursive-document-owner.js", nullptr)));
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        ASSERT_NE(document, nullptr);
        document->js.runtime = runtime;
        if (owned) {
            document->lambda_runtime = runtime;
            document->owns_script_runtime = owned == 1;
        }
        runtime->dom_doc = document;
        EXPECT_EQ(runtime_try_cleanup(runtime), RUNTIME_CLEANUP_COMPLETE) << owned;
        EXPECT_EQ(destroyed, 1u) << owned;
        EXPECT_EQ(runtime->eval_context, nullptr) << owned;
        mem_free(runtime);
        cleanup.runtime = nullptr;
    }
}

static const RuntimeResourceDescriptor runtime_cleanup_probe_descriptor = {
    RUNTIME_RESOURCE_TIMER, RUNTIME_RESOURCE_GROUP_NONE, "document-runtime-preflight"
};

static void runtime_cleanup_probe_closed(void* data) {
    ++*(unsigned*)data;
}

struct RuntimeCleanupExportProbe {
    Runtime* runtime;
    bool attempted;
    bool refused;
};

static void runtime_cleanup_start_export(void* data) {
    RuntimeCleanupExportProbe* probe = (RuntimeCleanupExportProbe*)data;
    RenderExportSession session = {};
    probe->attempted = true;
    bool begun = render_export_session_begin_source(&session, "<html></html>", 80, 60, false);
    probe->refused = !begun;
    if (begun) {
        session.document->loader_runtime = lam::up(probe->runtime);
        render_export_session_finish(&session);
    }
}

TEST(DomDocumentOwnership, WindowHostRejectsNewBorrowDuringDestructiveRuntimeCleanup) {
    ASSERT_EXIT({
        CssomWindowHostFixture fixture = {};
        if (!cssom_start_window_host(&fixture)) _Exit(2);
        Runtime* runtime = (Runtime*)mem_calloc(1, sizeof(Runtime), MEM_CAT_EVAL);
        if (!runtime) _Exit(3);
        runtime_init(runtime);
        EvalContext* owner = runtime_get_eval_context(runtime);
        if (!owner || !eval_context_transfer_thread(owner) ||
            item_is_error(js_interp_execute_source(runtime, "null;", 5,
                "window-host-destructive-export.js", nullptr))) _Exit(4);
        RuntimeCleanupExportProbe probe = {};
        probe.runtime = runtime;
        RuntimeResourceTable* table = runtime_resource_table_context_ensure(owner);
        if (!table || !runtime_resource_table_add_native_owned(table, nullptr,
                &runtime_cleanup_probe_descriptor, runtime_cleanup_start_export, &probe)) _Exit(5);
        ui_context.loader_runtime = lam::own(runtime);
        if (!cssom_finish_window_host(&fixture) || !probe.attempted || !probe.refused ||
            fixture.destroyed != 1 || radiant_window_host_pending() ||
            render_export_pending_count() || lambda_uv_has_host_leases()) _Exit(6);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, IncompatibleDocumentOwnersRefuseRuntimeCleanupBeforeTeardown) {
    ASSERT_EXIT({
        Runtime runtime = {};
        Runtime other = {};
        runtime_init(&runtime);
        runtime_init(&other);
        EvalContext* owner = runtime_get_eval_context(&runtime);
        EvalContext* other_owner = runtime_get_eval_context(&other);
        if (!owner || !other_owner || !eval_context_transfer_thread(owner) ||
            item_is_error(js_interp_execute_source(&runtime, "null;", 5,
                "refused-document-owner.js", nullptr))) _Exit(2);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(3);
        unsigned closed = 0;
        RuntimeResourceTable* table = runtime_resource_table_context_ensure(owner);
        if (!table || !runtime_resource_table_add_native_owned(table, nullptr,
            &runtime_cleanup_probe_descriptor, runtime_cleanup_probe_closed, &closed)) _Exit(6);
        document->js.runtime = &runtime;
        document->lambda_runtime = &other;
        runtime.dom_doc = document;
        runtime_reset_heap(&runtime);
        if (destroyed || closed || !runtime_heap(&runtime)) _Exit(7);
        if (runtime_try_cleanup(&runtime) != RUNTIME_CLEANUP_RETRY ||
            runtime.cleanup_incomplete || runtime.dom_doc != document || destroyed || closed ||
            !runtime_heap(&runtime)) _Exit(4);
        document->lambda_runtime = nullptr;
        if (runtime_try_cleanup(&runtime) != RUNTIME_CLEANUP_COMPLETE || destroyed != 1 || closed != 1) _Exit(5);
        runtime_cleanup(&other);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, MissingDocumentEvaluatorDoesNotBeginRuntimeTeardown) {
    ASSERT_EXIT({
        Runtime runtime = {};
        Runtime foreign = {};
        runtime_init(&runtime);
        runtime_init(&foreign);
        EvalContext* owner = runtime_get_eval_context(&runtime);
        if (!owner || !eval_context_transfer_thread(owner) ||
            item_is_error(js_interp_execute_source(&runtime, "null;", 5,
                "document-evaluator-oom.js", nullptr))) _Exit(2);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document || foreign.eval_context) _Exit(3);
        document->js.runtime = &foreign;
        runtime.dom_doc = document;
        memtrack_fault_inject(0);
        RuntimeCleanupResult result = runtime_try_cleanup(&runtime);
        memtrack_fault_clear();
        if (result != RUNTIME_CLEANUP_RETRY || runtime.cleanup_incomplete ||
            runtime.dom_doc != document || destroyed || !runtime_heap(&runtime)) _Exit(4);
        document->js.runtime = nullptr;
        if (runtime_try_cleanup(&runtime) != RUNTIME_CLEANUP_COMPLETE || destroyed != 1) _Exit(5);
        runtime_cleanup(&foreign);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

struct RuntimeCleanupOwnerChange {
    DomDocument* document;
    Runtime* other;
    unsigned calls;
};

static void runtime_cleanup_change_document_owner(void* data) {
    RuntimeCleanupOwnerChange* change = (RuntimeCleanupOwnerChange*)data;
    change->calls++;
    change->document->lambda_runtime = change->other;
}

TEST(DomDocumentOwnership, OwnerChangeAfterTeardownReportsIncompleteRuntime) {
    // An incomplete runtime cannot be retried; isolate its live resources.
    ASSERT_EXIT({
        Runtime runtime = {};
        Runtime other = {};
        runtime_init(&runtime);
        runtime_init(&other);
        EvalContext* owner = runtime_get_eval_context(&runtime);
        EvalContext* other_owner = runtime_get_eval_context(&other);
        if (!owner || !other_owner || !eval_context_transfer_thread(owner) ||
            item_is_error(js_interp_execute_source(&runtime, "null;", 5,
                "document-owner-change.js", nullptr))) _Exit(2);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(3);
        document->js.runtime = &runtime;
        runtime.dom_doc = document;
        RuntimeCleanupOwnerChange change = {};
        change.document = document;
        change.other = &other;
        RuntimeResourceTable* table = runtime_resource_table_context_ensure(owner);
        if (!table || !runtime_resource_table_add_native_owned(table, nullptr,
            &runtime_cleanup_probe_descriptor, runtime_cleanup_change_document_owner, &change)) _Exit(4);
        if (runtime_try_cleanup(&runtime) != RUNTIME_CLEANUP_INCOMPLETE ||
            !runtime.cleanup_incomplete || runtime.dom_doc != document || destroyed || change.calls != 1 ||
            runtime_try_cleanup(&runtime) != RUNTIME_CLEANUP_INCOMPLETE || change.calls != 1) _Exit(5);
        document->lambda_runtime = nullptr;
        if (free_document_profiled(document, nullptr) || destroyed) _Exit(6);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

struct RecursiveRuntimeCleanupProbe {
    Runtime* runtime;
    RuntimeCleanupResult result;
    unsigned calls;
    bool heap_survived_reset;
};

struct RecursiveRuntimeCleanupResource : DomDocumentResourceData {
    RecursiveRuntimeCleanupProbe* probe;
};

static void recursive_runtime_cleanup_resource(DomDocumentResourceData* data) {
    RecursiveRuntimeCleanupResource* resource = (RecursiveRuntimeCleanupResource*)data;
    resource->probe->calls++;
    runtime_reset_heap(resource->probe->runtime);
    resource->probe->heap_survived_reset = runtime_heap(resource->probe->runtime) != nullptr;
    resource->probe->result = runtime_try_cleanup(resource->probe->runtime);
    mem_free(resource);
}

TEST(DomDocumentOwnership, RuntimeCleanupWaitsForRecursiveDocumentDestruction) {
    ASSERT_EXIT({
        Runtime runtime = {};
        runtime_init(&runtime);
        EvalContext* owner = runtime_get_eval_context(&runtime);
        if (!owner || !eval_context_transfer_thread(owner) ||
            item_is_error(js_interp_execute_source(&runtime, "null;", 5,
                "recursive-document-close.js", nullptr))) _Exit(2);
        unsigned destroyed = 0;
        DomDocument* document = cssom_create_owned_document(&destroyed);
        if (!document) _Exit(3);
        RecursiveRuntimeCleanupProbe probe = {};
        probe.runtime = &runtime;
        probe.result = RUNTIME_CLEANUP_COMPLETE;
        RecursiveRuntimeCleanupResource* resource = (RecursiveRuntimeCleanupResource*)mem_calloc(
            1, sizeof(RecursiveRuntimeCleanupResource), MEM_CAT_LAYOUT);
        if (!resource) _Exit(4);
        resource->probe = &probe;
        if (!dom_document_add_resource(document, resource, recursive_runtime_cleanup_resource)) _Exit(5);
        runtime.dom_doc = document;
        free_document(document);
        if (probe.calls != 1 || !probe.heap_survived_reset || probe.result != RUNTIME_CLEANUP_RETRY ||
            destroyed != 1 || !runtime_heap(&runtime)) _Exit(6);
        runtime.dom_doc = nullptr;
        if (runtime_try_cleanup(&runtime) != RUNTIME_CLEANUP_COMPLETE) _Exit(7);
        _Exit(0);
    }, ::testing::ExitedWithCode(0), "");
}

TEST(DomDocumentOwnership, CrossRuntimeTimerKeepsItsOwningDocument) {
    struct Cleanup {
        Runtime runtimes[2] = {};
        DomDocument* documents[2] = {};
        unsigned destroyed = 0;
        ~Cleanup() {
            for (int i = 1; i >= 0; --i) {
                if (!runtimes[i].eval_context) continue;
                js_runtime_context_enter_turn(&runtimes[i], runtimes[i].eval_context);
                dom_set_document(nullptr);
                if (documents[i]) free_document(documents[i]);
                runtime_cleanup(&runtimes[i]);
            }
        }
    } cleanup;
    static unsigned fired;
    fired = 0;
    for (int i = 0; i < 2; ++i) {
        Runtime* runtime = &cleanup.runtimes[i];
        runtime_init(runtime);
        ASSERT_TRUE(eval_context_transfer_thread(runtime_get_eval_context(runtime)));
        ASSERT_FALSE(item_is_error(js_interp_execute_source(runtime, "null;", 5,
            "timer-document-owner.js", nullptr)));
        cleanup.documents[i] = cssom_create_owned_document(&cleanup.destroyed);
        ASSERT_NE(cleanup.documents[i], nullptr);
        dom_set_document(cleanup.documents[i]);
        if (i == 0) {
            RootFrame roots(1);
            Rooted<Item> callback(roots, js_new_native_function([]() -> Item {
                ++fired;
                return ItemNull;
            }));
            ASSERT_FALSE(item_is_error(js_setTimeout(callback.get(), {.item = i2it(0)})));
        }
    }
    // a retiring iframe's scheduler pumps timers while a different document is bound.
    uv_sleep(2);
    uv_run(lambda_uv_loop(), UV_RUN_NOWAIT);
    ASSERT_EQ(fired, 1u);
    EXPECT_EQ(context, cleanup.runtimes[0].eval_context);
    EXPECT_EQ(dom_get_document(), cleanup.documents[0]);
}

TEST(DomDocumentOwnership, LambdaOnlyEvaluatorClosesDocumentsAtResetAndTeardown) {
    unsigned destroyed = 0;
    Runtime runtime = {};
    runtime_init(&runtime);
    struct Cleanup {
        Runtime* runtime;
        Pool* pool;
        ~Cleanup() {
            if (runtime) runtime_cleanup(runtime);
            if (pool) pool_destroy(pool);
        }
    } cleanup = {&runtime, pool_create()};
    ASSERT_NE(cleanup.pool, nullptr);
    EvalContext* owner = runtime_get_eval_context(&runtime);
    ASSERT_NE(owner, nullptr);
    ASSERT_TRUE(eval_context_init(owner));
    heap_init();
    ASSERT_NE(owner->heap, nullptr);
    owner->pool = owner->heap->pool;
    owner->name_pool = name_pool_create_runtime(cleanup.pool);
    ASSERT_NE(owner->name_pool, nullptr);
    ASSERT_EQ(js_runtime_state_for(runtime.eval_context), nullptr);
    DomDocument* document = cssom_create_owned_document(&destroyed);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(dom_retain_owned_document(document));
    RuntimeResourceTable* table = runtime_resource_table_context(runtime.eval_context);
    ASSERT_NE(table, nullptr);
    EXPECT_EQ(runtime_resource_table_active_count(table), 1);
    EXPECT_TRUE(dom_retain_owned_document(document));
    EXPECT_EQ(runtime_resource_table_active_count(table), 1);
    static const char node_brand = 0;
    DomElement* native_root = document->root;
    Item node_wrapper = vmap_new();
    virtual_host_set(node_wrapper, &node_brand, native_root);
    heap_register_gc_root(&node_wrapper.item);
    ASSERT_TRUE(dom_cache_node_wrapper(native_root, document, node_wrapper));
    EXPECT_EQ(dom_cached_node_wrapper(native_root).item, node_wrapper.item);
    EXPECT_EQ(dom_cached_node_wrapper_document(node_wrapper), document);
    DomText* detached = DomText::create_detached_copy(document, "detached", 8);
    ASSERT_NE(detached, nullptr);
    EXPECT_EQ(dom_node_owner_document_bridge(detached), document);
    {
        unsigned destination_closed = 0;
        DomDocument* destination = cssom_create_owned_document(&destination_closed);
        ASSERT_NE(destination, nullptr);
        RootFrame roots(1);
        Rooted<Item> wrapper(roots, vmap_new());
        virtual_host_set(wrapper.get(), &node_brand, detached);
        ASSERT_TRUE(dom_cache_node_wrapper(detached, document, wrapper.get()));
        uint32_t id = dom_document_alloc_node_id(destination);
        ASSERT_TRUE(dom_node_registry_transfer(document, destination, detached, &id));
        detached->id = id;
        EXPECT_EQ(dom_cached_node_wrapper_document(wrapper.get()), destination);
        dom_node_schedule_detached(destination, detached);
        EXPECT_EQ(dom_retire_sweep(destination), 0u);
        EXPECT_TRUE(dom_retire_wrapper_collection_due(destination, sizeof(DomText)));
        free_document(destination);
        EXPECT_EQ(destination_closed, 1u);
        EXPECT_EQ(virtual_host_data(wrapper.get()), nullptr);
    }
    // weak script carriers cannot collect a document still owned by the evaluator.
    heap_gc_collect();
    EXPECT_EQ(destroyed, 0u);
    EXPECT_STREQ(document->root->tag_name(), "html");
    free_document(document);
    EXPECT_EQ(virtual_host_data(node_wrapper), nullptr);
    heap_unregister_gc_root(&node_wrapper.item);
    EXPECT_EQ(destroyed, 1u);
    EXPECT_EQ(runtime_resource_table_active_count(table), 0);

    document = cssom_create_owned_document(&destroyed);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(dom_retain_owned_document(document));
    runtime_reset_heap(&runtime);
    EXPECT_EQ(destroyed, 2u);
    EXPECT_EQ(runtime_resource_table_active_count(table), 0);
    heap_init();
    ASSERT_NE(owner->heap, nullptr);
    owner->pool = owner->heap->pool;
    owner->name_pool = name_pool_create_runtime(cleanup.pool);
    ASSERT_NE(owner->name_pool, nullptr);
    document = cssom_create_owned_document(&destroyed);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(dom_retain_owned_document(document));
    runtime_cleanup(&runtime);
    cleanup.runtime = nullptr;
    EXPECT_EQ(destroyed, 3u);
}

// A failed registration must not make a retry appear owned without a close row (D5.3.3).
TEST(DomDocumentOwnership, FailedRegistrationCanBeRetried) {
    unsigned destroyed = 0;
    unsigned failures = 0;
    for (size_t limit = 0; limit < 10; ++limit) {
        Runtime runtime = {};
        runtime_init(&runtime);
        Pool* pool = pool_create();
        ASSERT_NE(pool, nullptr);
        EvalContext* owner = runtime_get_eval_context(&runtime);
        ASSERT_NE(owner, nullptr);
        ASSERT_TRUE(eval_context_init(owner));
        heap_init();
        ASSERT_NE(owner->heap, nullptr);
        owner->pool = owner->heap->pool;
        owner->name_pool = name_pool_create_runtime(pool);
        ASSERT_NE(owner->name_pool, nullptr);
        RuntimeResourceTable* table = runtime_resource_table_context_ensure(owner);
        ASSERT_NE(table, nullptr);
        DomDocument* document = cssom_create_owned_document(&destroyed);
        ASSERT_NE(document, nullptr);
        memtrack_fault_inject(limit);
        bool registered = dom_retain_owned_document(document);
        memtrack_fault_clear();
        if (!registered) {
            failures++;
            EXPECT_EQ(runtime_resource_table_active_count(table), 0) << limit;
            ASSERT_TRUE(dom_retain_owned_document(document)) << limit;
        }
        EXPECT_EQ(runtime_resource_table_active_count(table), 1) << limit;
        EXPECT_TRUE(dom_retain_owned_document(document)) << limit;
        EXPECT_EQ(runtime_resource_table_active_count(table), 1) << limit;
        if (limit % 2) {
            free_document(document);
            EXPECT_EQ(runtime_resource_table_active_count(table), 0) << limit;
        } else {
            runtime_reset_heap(&runtime);
            EXPECT_EQ(runtime_resource_table_active_count(table), 0) << limit;
        }
        EXPECT_EQ(destroyed, limit + 1) << limit;
        runtime_cleanup(&runtime);
        pool_destroy(pool);
    }
    EXPECT_GE(failures, 3u);
}

struct CssomReentrantOwnerProbe : DomDocumentResourceData {
    DomDocument* document;
    bool* retained;
    bool* attached;
    bool* released;
};

struct CssomReentrantResourceProbe : DomDocumentResourceData { bool* released; };
static void cssom_reentrant_resource_destroyed(DomDocumentResourceData* data) {
    CssomReentrantResourceProbe* probe = (CssomReentrantResourceProbe*)data;
    *probe->released = true;
    mem_free(probe);
}

static void cssom_reentrant_owner_destroyed(DomDocumentResourceData* data) {
    CssomReentrantOwnerProbe* probe = (CssomReentrantOwnerProbe*)data;
    *probe->retained = dom_retain_owned_document(probe->document);
    CssomReentrantResourceProbe* resource = (CssomReentrantResourceProbe*)mem_calloc(
        1, sizeof(*resource), MEM_CAT_LAYOUT);
    if (resource) {
        resource->released = probe->released;
        *probe->attached = dom_document_add_resource(probe->document, resource,
            cssom_reentrant_resource_destroyed);
        if (!*probe->attached) mem_free(resource);
    }
    // A nested close shares the outer teardown and must not destroy twice.
    free_document(probe->document);
    mem_free(probe);
}

// Closing callbacks cannot establish ownership of a document being destroyed (D5.3.3).
TEST(DomDocumentOwnership, DestructionRejectsReentrantOwnership) {
    for (int runtime_close = 0; runtime_close < 2; ++runtime_close) {
        unsigned destroyed = 0;
        Runtime runtime = {};
        runtime_init(&runtime);
        Pool* pool = pool_create();
        ASSERT_NE(pool, nullptr);
        EvalContext* owner = runtime_get_eval_context(&runtime);
        ASSERT_TRUE(owner && eval_context_init(owner));
        heap_init();
        ASSERT_NE(owner->heap, nullptr);
        owner->pool = owner->heap->pool;
        owner->name_pool = name_pool_create_runtime(pool);
        ASSERT_NE(owner->name_pool, nullptr);
        DomDocument* document = cssom_create_owned_document(&destroyed);
        ASSERT_NE(document, nullptr);
        ASSERT_TRUE(dom_retain_owned_document(document));
        bool retained = true, attached = false, released = false;
        CssomReentrantOwnerProbe* probe = (CssomReentrantOwnerProbe*)mem_calloc(
            1, sizeof(*probe), MEM_CAT_LAYOUT);
        ASSERT_NE(probe, nullptr);
        probe->document = document;
        probe->retained = &retained;
        probe->attached = &attached;
        probe->released = &released;
        ASSERT_TRUE(dom_document_add_resource(document, probe, cssom_reentrant_owner_destroyed));
        if (runtime_close) runtime_reset_heap(&runtime);
        else free_document(document);
        EXPECT_FALSE(retained) << runtime_close;
        EXPECT_TRUE(attached) << runtime_close;
        EXPECT_TRUE(released) << runtime_close;
        EXPECT_EQ(destroyed, 1u) << runtime_close;
        runtime_cleanup(&runtime);
        pool_destroy(pool);
    }
}

TEST(CssomIdentity, NativeResizeWritesReplaceInlinePriorityWithoutAScriptRealm) {
    unsigned destroyed = 0;
    DomDocument* document = cssom_create_owned_document(&destroyed);
    ASSERT_NE(document, nullptr);
    ASSERT_TRUE(css_property_system_init(document->document_pool));
    DomElement* element = document->root;
    ASSERT_NE(element, nullptr);
    element->set_attribute("style", "width: 40px !important; height: 25px; --theme: red;");
    EXPECT_FALSE(dom_document_has_js_realm(document));
    ASSERT_TRUE(dom_cssom_set_inline_property(element, "width", "72px"));
    CssRule* authored = dom_element_inline_declaration_block(element);
    ASSERT_NE(authored, nullptr);
    EXPECT_EQ(authored->data.style_rule.declaration_count, 3u);
    CssDeclaration* width = style_tree_get_declaration(element->specified_style, CSS_PROPERTY_WIDTH);
    ASSERT_NE(width, nullptr);
    EXPECT_FALSE(width->important);
    EXPECT_DOUBLE_EQ(width->value->data.length.value, 72.0);
    EXPECT_NE(strstr(element->get_attribute("style"), "height: 25px"), nullptr);
    EXPECT_NE(strstr(element->get_attribute("style"), "--theme: red"), nullptr);
    EXPECT_FALSE(dom_cssom_set_inline_property(element, "width", "invalid"));
    EXPECT_FALSE(dom_document_has_js_realm(document));
    free_document(document);
    EXPECT_EQ(destroyed, 1u);
}

TEST(CssomIdentity, WeakWrappersKeepDeclarationParentsAcrossGcAndDetachSafely) {
    Runtime runtime = {};
    runtime_init(&runtime);
    struct Cleanup {
        Runtime* runtime;
        Pool* pool = nullptr;
        DomDocument* document = nullptr;
        ~Cleanup() {
            if (document) dom_cssom_invalidate_document(document);
            dom_set_document(nullptr);
            runtime_cleanup(runtime);
            if (document) dom_document_destroy(document);
            css_property_system_cleanup();
            if (pool) pool_destroy(pool);
        }
    } cleanup = {&runtime};
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "null;", 5,
        "cssom-identity.js", nullptr)));
    cleanup.pool = pool_create();
    ASSERT_NE(cleanup.pool, nullptr);
    Input* input = Input::create(cleanup.pool);
    ASSERT_NE(input, nullptr);
    cleanup.document = dom_document_create(input);
    ASSERT_NE(cleanup.document, nullptr);
    DomElement* root = DomElement::create(cleanup.document, "html", nullptr);
    ASSERT_NE(root, nullptr);
    cleanup.document->root = lam::up(root);
    dom_set_document(cleanup.document);
    CssEngine* engine = css_engine_create(cleanup.pool);
    ASSERT_NE(engine, nullptr);
    CssStylesheet* sheet = css_parse_stylesheet(engine,
        ".a { color: red; marker: url(#probe); & .b { color: blue; } color: green; }", nullptr);
    CssStylesheet* imported = css_parse_stylesheet(engine, ".child { width: 10px; }", "child.css");
    const char* import_text = "@import 'child.css';";
    CssRule* import_rule = css_parse_rule_text(import_text, strlen(import_text), cleanup.pool);
    css_engine_destroy(engine);
    ASSERT_NE(sheet, nullptr);
    ASSERT_NE(imported, nullptr);
    ASSERT_NE(import_rule, nullptr);
    sheet->owner_document = cleanup.document;
    css_rule_attach(import_rule, nullptr, sheet);
    imported->parent_stylesheet = sheet;
    imported->owner_rule = import_rule;
    import_rule->data.import_rule.stylesheet = imported;
    struct WorkerCall { EvalContext* eval; CssStylesheet* sheet; } call = {
        runtime.eval_context, sheet};
    // create the weak index on a worker, then destroy the document after the legal handoff.
    ASSERT_TRUE(js_runtime_state_shutdown(call.eval));
    Item wrapper = interp_run_on_large_stack(call.eval, [](void* opaque) -> Item {
        WorkerCall* call = (WorkerCall*)opaque;
        if (!js_runtime_state_init(call->eval)) return ItemError;
        Item result = dom_cssom_wrap_stylesheet(call->sheet);
        return js_runtime_state_shutdown(call->eval) ? result : ItemError;
    }, &call);
    RootFrame roots(14);
    Rooted<Item> read_root(roots, ItemNull);
    Rooted<Item> sheet_root(roots, wrapper);
    ASSERT_TRUE(js_runtime_state_init(call.eval));
    ASSERT_EQ(get_type_id(sheet_root.get()), LMD_TYPE_VMAP);
    Rooted<Item> document_root(roots, dom_cached_node_wrapper(cleanup.document->js.doc_node));
    ASSERT_EQ(get_type_id(document_root.get()), LMD_TYPE_VELMT);
    EXPECT_EQ(dom_cached_node_wrapper_document(document_root.get()), cleanup.document);
    Rooted<Item> element_root(roots, dom_wrap_element(root));
    Rooted<Item> style_key_root(roots, js_name_item("style"));
    Rooted<Item> inline_root(roots, dom_core_get_property(element_root.get(), style_key_root.get()));
    Rooted<Item> computed_root(roots, dom_get_computed_style(element_root.get(), ItemNull));
    ASSERT_TRUE(dom_is_inline_style_item(inline_root.get()));
    ASSERT_TRUE(dom_is_computed_style_item(computed_root.get()));
    Rooted<Item> rule_root(roots, dom_cssom_stylesheet_rule_at(
        sheet_root.get(), (Item){.item = i2it(0)}));
    Rooted<Item> declaration_root(roots, dom_cssom_rule_get_style(rule_root.get()));
    Rooted<Item> rules_root(roots, dom_cssom_stylesheet_get_css_rules(sheet_root.get()));
    Rooted<Item> nested_root(roots, dom_cssom_rule_get_css_rules(rule_root.get()));
    Rooted<Item> key_root(roots, js_name_item("parentRule"));
    ASSERT_GT(css_property_register_custom("--probe", cleanup.pool), 0);
    // legacy native property IDs must not collapse distinct CSSOM DOMString names.
    key_root.set(js_make_string_len("--probe\0a", 9));
    style_key_root.set(js_name_item("10px"));
    EXPECT_FALSE(item_is_error(dom_cssom_rule_decl_set_value(inline_root.get(),
        key_root.get(), style_key_root.get(), ItemNull)));
    key_root.set(js_name_item("--probe"));
    style_key_root.set(js_name_item("20px"));
    EXPECT_FALSE(item_is_error(dom_cssom_rule_decl_set_value(inline_root.get(),
        key_root.get(), style_key_root.get(), ItemNull)));
    key_root.set(js_make_string_len("--probe\0a", 9));
    EXPECT_STREQ(fn_to_cstr(dom_cssom_rule_decl_get_value(inline_root.get(), key_root.get())), "10px");
    key_root.set(js_name_item("marker-end"));
    read_root.set(dom_cssom_rule_decl_get_value(declaration_root.get(), key_root.get()));
    EXPECT_STREQ(fn_to_cstr(read_root.get()), "url(\"#probe\")");
    style_key_root.set(js_name_item("markerEnd"));
    read_root.set(dom_cssom_rule_decl_get_property(declaration_root.get(), style_key_root.get()));
    style_key_root.set(js_name_item("cssText"));
    read_root.set(dom_cssom_rule_decl_get_property(declaration_root.get(), style_key_root.get()));
    CssRule* block = (CssRule*)virtual_host_data(declaration_root.get());
    ASSERT_NE(block, nullptr); ASSERT_NE(block->pool, nullptr);
    size_t bytes_before = 0, count_before = 0;
    pool_get_stats(block->pool, &bytes_before, &count_before);
    for (int repeat = 0; repeat < 32; repeat++) {
        read_root.set(dom_cssom_rule_decl_get_value(declaration_root.get(), key_root.get()));
        EXPECT_STREQ(fn_to_cstr(read_root.get()), "url(\"#probe\")");
        read_root.set(dom_cssom_rule_decl_get_property(declaration_root.get(), style_key_root.get()));
        EXPECT_EQ(get_type_id(read_root.get()), LMD_TYPE_STRING);
    }
    size_t bytes_after = 0, count_after = 0;
    pool_get_stats(block->pool, &bytes_after, &count_after);
    // read projections must not accumulate allocations in a retained stylesheet (D5.5.1).
    EXPECT_EQ(bytes_after, bytes_before); EXPECT_EQ(count_after, count_before);
    key_root.set(js_name_item("parentRule"));
    style_key_root.set(js_name_item("style"));
    ASSERT_EQ(get_type_id(declaration_root.get()), LMD_TYPE_VMAP);
    EXPECT_EQ(sheet_root.get().item, dom_cssom_wrap_stylesheet(sheet).item);
    EXPECT_EQ(rule_root.get().item, dom_cssom_stylesheet_rule_at(
        sheet_root.get(), (Item){.item = i2it(0)}).item);
    EXPECT_EQ(declaration_root.get().item, dom_cssom_rule_get_style(rule_root.get()).item);
    EXPECT_EQ(inline_root.get().item,
        dom_core_get_property(element_root.get(), style_key_root.get()).item);
    EXPECT_EQ(rules_root.get().item, dom_cssom_stylesheet_get_css_rules(sheet_root.get()).item);
    EXPECT_EQ(nested_root.get().item, dom_cssom_rule_get_css_rules(rule_root.get()).item);
    EXPECT_FALSE(it2b(js_strict_equal(rule_root.get(), declaration_root.get())));
    Rooted<Item> imported_root(roots, dom_cssom_wrap_stylesheet(imported));
    Rooted<Item> import_root(roots, dom_cssom_stylesheet_get_owner_rule(imported_root.get()));
    EXPECT_EQ(dom_cssom_stylesheet_get_owner_node(imported_root.get()).item, ItemNull.item);
    EXPECT_EQ(dom_cssom_stylesheet_get_parent_style_sheet(imported_root.get()).item, sheet_root.get().item);
    EXPECT_EQ(dom_cssom_stylesheet_get_owner_rule(imported_root.get()).item, import_root.get().item);
    css_rule_attach(import_rule, nullptr, nullptr);
    EXPECT_EQ(dom_cssom_stylesheet_get_parent_style_sheet(imported_root.get()).item, ItemNull.item);
    EXPECT_EQ(dom_cssom_stylesheet_get_owner_rule(imported_root.get()).item, import_root.get().item);
    uint64_t parent_identity = rule_root.get().item;
    // the declaration's hidden traced edge must retain its parent without native-stack scanning.
    sheet_root.set(ItemNull);
    rule_root.set(ItemNull);
    rules_root.set(ItemNull);
    nested_root.set(ItemNull);
    heap_gc_collect();
    rule_root.set(dom_cssom_rule_decl_get_property(declaration_root.get(), key_root.get()));
    EXPECT_EQ(rule_root.get().item, parent_identity);
    EXPECT_EQ(declaration_root.get().item, dom_cssom_rule_get_style(rule_root.get()).item);
    rules_root.set(dom_cssom_rule_get_css_rules(rule_root.get()));
    nested_root.set(dom_cssom_get_document_stylesheets());
    // direct native destruction uses the document resource hook, not a UI-only path.
    dom_document_destroy(cleanup.document);
    cleanup.document = nullptr;
    dom_set_document(nullptr);
    EXPECT_EQ(virtual_host_data(document_root.get()), nullptr);
    // retained declarations must detach before their document-owned payload is freed.
    EXPECT_EQ(virtual_host_data(inline_root.get()), nullptr);
    EXPECT_EQ(virtual_host_data(computed_root.get()), nullptr);
    ASSERT_FALSE(dom_is_css_rule(rule_root.get()));
    ASSERT_FALSE(dom_is_rule_style_decl(declaration_root.get()));
    ASSERT_FALSE(dom_is_stylesheet(imported_root.get()));
    ASSERT_FALSE(dom_is_css_rule(import_root.get()));
    EXPECT_EQ(dom_cssom_rule_get_style(rule_root.get()).item, ItemNull.item);
    EXPECT_EQ(rules_root.get().varray->vtable->items.count(rules_root.get().varray->data), 0);
    EXPECT_EQ(nested_root.get().varray->vtable->items.count(nested_root.get().varray->data), 0);
    declaration_root.set(ItemNull);
    rule_root.set(ItemNull);
    heap_gc_collect();
}

TEST(CssCascade, SelectorListUsesStrongestMatchingBranch) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    Input* input = Input::create(pool);
    ASSERT_NE(input, nullptr);
    DomDocument* doc = dom_document_create(input);
    ASSERT_NE(doc, nullptr);
    DomElement* element = DomElement::create(doc, "div", nullptr);
    ASSERT_NE(element, nullptr);
    ASSERT_TRUE(element->set_attribute("id", "target"));
    ASSERT_TRUE(element->add_class("a"));

    CssEngine* engine = css_engine_create(pool);
    ASSERT_NE(engine, nullptr);
    CssStylesheet* sheet = css_parse_stylesheet(engine,
        "div.a, #target.a { color: red; } #target { color: blue; }", nullptr);
    ASSERT_NE(sheet, nullptr);
    ASSERT_EQ(sheet->rule_count, 2u);
    SelectorMatcher* matcher = selector_matcher_create(pool);
    ASSERT_NE(matcher, nullptr);
    for (size_t i = 0; i < sheet->rule_count; i++) {
        radiant_apply_css_rule_to_element(element, sheet->rules[i], matcher, pool, engine);
    }

    CssDeclaration* winner = dom_element_get_specified_value(element, CSS_PROPERTY_COLOR);
    ASSERT_NE(winner, nullptr);
    // the second branch has (1,1,0), above the later #target rule's (1,0,0).
    EXPECT_EQ(winner->specificity.ids, 1);
    EXPECT_EQ(winner->specificity.classes, 1);

    DomElement* inline_target = DomElement::create(doc, "div", nullptr);
    ASSERT_NE(inline_target, nullptr);
    ASSERT_TRUE(inline_target->set_attribute("id", "inline-target"));
    ASSERT_TRUE(inline_target->set_attribute("style", "color: blue !important"));
    CssStylesheet* important_sheet = css_parse_stylesheet(engine,
        "#inline-target { color: red !important; }", nullptr);
    ASSERT_NE(important_sheet, nullptr);
    ASSERT_EQ(important_sheet->rule_count, 1u);
    radiant_apply_css_rule_to_element(inline_target, important_sheet->rules[0],
                                      matcher, pool, engine);
    CssDeclaration* important_winner = dom_element_get_specified_value(
        inline_target, CSS_PROPERTY_COLOR);
    ASSERT_NE(important_winner, nullptr);
    // Both are author-important; the inline declaration wins on specificity.
    EXPECT_EQ(important_winner->origin, CSS_ORIGIN_AUTHOR);
    EXPECT_EQ(important_winner->specificity.inline_style, 1);
    selector_matcher_destroy(matcher);
    dom_document_destroy(doc);
    pool_destroy(pool);
}

TEST(CssPropTable, RowsAreUniqueAndSerializeSyntheticElement) {
    struct MetadataOwner {
        Pool* pool = pool_create();
        ~MetadataOwner() {css_property_system_cleanup(); pool_destroy(pool);}
    } metadata;
    ASSERT_NE(metadata.pool, nullptr);
    // synthetic documents still need the same initialized property metadata as a loaded document.
    ASSERT_TRUE(css_property_system_init(metadata.pool));
    size_t count = 0;
    const CssPropAccessor* rows = css_prop_accessors(&count);
    ASSERT_NE(rows, nullptr);
    ASSERT_GT(count, 0u);

    DomDocument doc = {};
    DomElement element = {};
    element.node_type = DOM_NODE_ELEMENT;
    element.set_synthetic(true);
    element.doc = lam::up(&doc);
    element.set_styles_resolved(true);
    doc.root = lam::up(&element);
    for (size_t i = 0; i < count; i++) {
        EXPECT_EQ(css_prop_accessor(rows[i].id), &rows[i]);
        EXPECT_GT(rows[i].id, CSS_PROPERTY_UNKNOWN);
        EXPECT_LT(rows[i].id, CSS_PROPERTY_COUNT);
        EXPECT_NE(rows[i].serialize, nullptr);
        for (size_t j = 0; j < i; j++) EXPECT_NE(rows[i].id, rows[j].id);

        char value[512];
        EXPECT_TRUE(css_prop_serialize_computed(
            &element, rows[i].id, 0, value, sizeof(value))) << rows[i].id;
    }
}

TEST(CssPropTable, DirtyMutationDoesNotConsumePendingLayout) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    Input* input = Input::create(pool);
    ASSERT_NE(input, nullptr);
    DomDocument* doc = dom_document_create(input);
    ASSERT_NE(doc, nullptr);
    DomElement* element = DomElement::create(doc, "div", nullptr);
    ASSERT_NE(element, nullptr);
    InlineProp in_line = INLINE_PROP_DEFAULT;
    in_line.opacity = 1.0f;
    element->in_line = lam::view_ref(&in_line);
    element->set_styles_resolved(true);
    doc->root = lam::up(element);
    ASSERT_TRUE(element->set_attribute("style", "opacity:.25"));
    doc->js.mutation_count = 1;
    char value[64];
    // a declaration read observes the write without committing pending geometry.
    EXPECT_TRUE(css_prop_serialize_computed(
        element, CSS_PROPERTY_OPACITY, 0, value, sizeof(value)));
    EXPECT_STREQ(value, "0.25");
    EXPECT_FLOAT_EQ(in_line.opacity, 1.0f);
    EXPECT_EQ(doc->js.mutation_count, 1);
    element->in_line = nullptr;
    dom_document_destroy(doc);
    pool_destroy(pool);
}

TEST(CssPropTable, UnanimatedDeclarationReadsDoNotRequestGeometry) {
    Pool* pool = pool_create();
    Input* input = Input::create(pool);
    DomDocument* doc = dom_document_create(input);
    ASSERT_NE(doc, nullptr);
    DomElement* element = DomElement::create(doc, "div", nullptr);
    ASSERT_NE(element, nullptr);
    doc->root = lam::up(element);
    ASSERT_TRUE(element->set_attribute("style",
        "display:contents;--fade:20%;opacity:calc(var(--fade) + 5%)"));
    doc->js.mutation_count = 1;
    static int sync_count = 0;
    sync_count = 0;
    radiant_set_cssom_used_value_sync([](DomDocument*) { sync_count++; return true; });
    char value[32];
    EXPECT_TRUE(css_prop_serialize_computed(element, CSS_PROPERTY_DISPLAY, 0, value, sizeof(value)));
    EXPECT_STREQ(value, "contents");
    EXPECT_TRUE(css_prop_serialize_computed(element, CSS_PROPERTY_OPACITY, 0, value, sizeof(value)));
    EXPECT_STREQ(value, "0.25");
    EXPECT_EQ(sync_count, 0);
    EXPECT_EQ(doc->js.mutation_count, 1);
    radiant_set_cssom_used_value_sync(nullptr);
    dom_document_destroy(doc);
    pool_destroy(pool);
}

TEST(CssPropTable, CommittedStylesIgnoreRangeDocumentWrapper) {
    DomDocument doc = {};
    DomElement element = {}, document_wrapper = {};
    element.node_type = document_wrapper.node_type = DOM_NODE_ELEMENT;
    element.set_synthetic(true);
    document_wrapper.set_synthetic(true);
    document_wrapper.tag_id = MARKUP_NAME_DOM_DOCUMENT;
    element.doc = lam::up(&doc);
    element.parent = lam::up(static_cast<DomNode*>(&document_wrapper));
    element.set_styles_resolved(true);
    InlineProp in_line = INLINE_PROP_DEFAULT;
    in_line.opacity = 0.3f;
    element.in_line = lam::view_ref(&in_line);
    doc.root = lam::up(&element);
    char value[64];
    EXPECT_TRUE(css_prop_serialize_computed(
        &element, CSS_PROPERTY_OPACITY, 0, value, sizeof(value)));
    EXPECT_STREQ(value, "0.3");
}

TEST(CssPropTable, UnlaidOutChildKeepsCommittedAncestorCascadeAndObservesMutations) {
    Pool* pool = pool_create();
    Input* input = Input::create(pool);
    DomDocument* doc = dom_document_create(input);
    ASSERT_NE(doc, nullptr);
    CssEngine* engine = css_engine_create(pool);
    ASSERT_NE(engine, nullptr);
    doc->services.cached_css_engine = engine;
    MarkBuilder builder(input);
    DomElement* parent = DomElement::create(doc, "div", builder.element("div").final().element);
    DomElement* child = DomElement::create(doc, "span", builder.element("span").final().element);
    ASSERT_NE(parent, nullptr); ASSERT_NE(child, nullptr);
    doc->root = lam::up(parent);
    parent->link_child(child);
    ASSERT_TRUE(parent->set_attribute("style", "color:red"));
    parent->set_styles_resolved(true);
    parent->set_needs_style_recompute(false);
    uint32_t committed_version = parent->style_version;
    char value[64];
    ASSERT_TRUE(css_prop_serialize_computed(child, CSS_PROPERTY_COLOR, 0, value, sizeof(value)));
    EXPECT_STREQ(value, "rgb(255, 0, 0)");
    EXPECT_EQ(parent->style_version, committed_version);
    EXPECT_TRUE(parent->styles_resolved());
    EXPECT_FALSE(parent->needs_style_recompute());

    ASSERT_TRUE(parent->set_attribute("style", "color:blue"));
    doc->js.mutation_count = 1;
    {
        CssomCascadeQueryScope cascade;
        ASSERT_TRUE(css_prop_serialize_computed(child, CSS_PROPERTY_COLOR, 0, value, sizeof(value)));
        EXPECT_STREQ(value, "rgb(0, 0, 255)");
        uint32_t refreshed_version = parent->style_version;
        ASSERT_TRUE(css_prop_serialize_computed(child, CSS_PROPERTY_COLOR, 0, value, sizeof(value)));
        EXPECT_EQ(parent->style_version, refreshed_version);
        ASSERT_TRUE(parent->set_attribute("style", "color:green"));
        doc->advance_mutation_epoch();
        ASSERT_TRUE(css_prop_serialize_computed(child, CSS_PROPERTY_COLOR, 0, value, sizeof(value)));
        EXPECT_STREQ(value, "rgb(0, 128, 0)");
    }
    dom_document_destroy(doc);
    css_engine_destroy(engine);
    pool_destroy(pool);
}

class MotionCascadeTest : public ::testing::Test {
protected:
    Pool* pool = nullptr;
    CssEngine* engine = nullptr;
    unsigned source_order = 0;
    DomDocument doc = {};
    DomElement element = {};
    void SetUp() override {
        pool = pool_create();
        ASSERT_NE(pool, nullptr);
        engine = css_engine_create(pool);
        ASSERT_NE(engine, nullptr);
        element.node_type = DOM_NODE_ELEMENT;
        element.set_synthetic(true);
        element.set_styles_resolved(true);
        element.doc = lam::up(&doc);
        doc.document_pool = lam::own(pool);
        doc.root = lam::up(&element);
        element.specified_style = lam::shared(style_tree_create(pool));
    }
    void TearDown() override {
        css_engine_destroy(engine);
        pool_destroy(pool);
    }
    void apply(const char* text, DomElement* target = nullptr, int pseudo_type = 0) {
        if (!target) target = &element;
        CssDeclaration* declaration = css_parse_declaration_text(text, strlen(text), pool);
        ASSERT_NE(declaration, nullptr);
        declaration->specificity.important = declaration->important;
        declaration->source_order = ++source_order;
        StyleTree* style = pseudo_type ? dom_element_get_pseudo_style(target, pseudo_type)
            : target->specified_style.get();
        ASSERT_NE(style_tree_apply_declaration(style, declaration), nullptr);
    }
    void expect_computed(CssPropertyCode property, const char* expected, int pseudo_type = 0) {
        char computed[160];
        ASSERT_TRUE(css_prop_serialize_computed(&element, property,
            pseudo_type, computed, sizeof(computed)));
        EXPECT_STREQ(computed, expected);
    }
};

TEST_F(MotionCascadeTest, StylesheetResourcePrefetchPreservesAuthoredUrls) {
    CssStylesheet* sheet = css_parse_stylesheet(engine,
        "* { --hero: url(hero.svg); --layers: url(first.svg), url(second.svg); }"
        "@media (min-width: 600px) { * { background-image: var(--hero), var(--layers),"
        " var(--logo, url(fallback.svg)), url(icon.svg); } }"
        "@media (min-width: 1000px) { * { background-image: url(inactive.svg); } }",
        "https://assets.example.test/styles/main.css");
    ASSERT_NE(sheet, nullptr);
    // the loader supplies declaration provenance; variable URLs use their consumer's stylesheet base.
    CssRule* consumer = sheet->rules[1]->data.conditional_rule.rules[0];
    consumer->data.style_rule.declarations[0]->source_file = sheet->origin_url;
    doc.url = lam::own(url_parse("https://page.example.test/doc/index.html"));
    ASSERT_NE(doc.url, nullptr);
    EnhancedFileCache* cache = enhanced_cache_create("temp/css_stylesheet_prefetch", 4096, 16);
    ASSERT_NE(cache, nullptr);
    struct NetworkScope {
        DomDocument* doc; EnhancedFileCache* cache;
        ~NetworkScope() {
            resource_manager_destroy(doc->resource_manager);
            doc->resource_manager = nullptr;
            enhanced_cache_destroy(cache);
        }
    } network = {&doc, cache};
    doc.resource_manager = lam::own(resource_manager_create(&doc, nullptr, cache));
    ASSERT_NE(doc.resource_manager, nullptr);
    doc.stylesheets = lam::own_arr((CssStylesheet**)pool_alloc(pool, sizeof(CssStylesheet*)));
    ASSERT_NE(doc.stylesheets, nullptr);
    doc.stylesheets[0] = sheet;
    doc.stylesheet_count = 1;
    const char* expected[] = {"hero.svg", "first.svg", "second.svg", "fallback.svg", "icon.svg", "inactive.svg"};
    const int url_count = sizeof(expected) / sizeof(*expected);
    HttpCacheHeaders headers = {};
    headers.content_type = "application/octet-stream";
    for (const char* relative : expected) {
        char absolute[160];
        str_fmt(absolute, sizeof(absolute), "https://assets.example.test/styles/%s", relative);
        char* stored = enhanced_cache_store(cache, absolute, "image", 5, &headers);
        ASSERT_NE(stored, nullptr);
        mem_free(stored);
    }
    // discovery reads the published cascade; raw declarations alone have no resource consumers.
    element.set_synthetic(false);
    css_engine_set_viewport(engine, 800, 600);
    SelectorMatcher matcher;
    selector_matcher_init(&matcher, pool);
    radiant_apply_css_stylesheet_to_tree(&element, sheet, &matcher, pool, engine);
    CssDeclaration* selected = dom_element_get_specified_value(&element, CSS_PROPERTY_BACKGROUND_IMAGE);
    ASSERT_NE(selected, nullptr);
    EXPECT_STREQ(selected->source_file, "https://assets.example.test/styles/main.css");
    radiant_prefetch_document_stylesheet_resources(&doc);
    for (int i = 0; i < url_count; i++) {
        SCOPED_TRACE(expected[i]);
        char absolute[160];
        str_fmt(absolute, sizeof(absolute), "https://assets.example.test/styles/%s", expected[i]);
        size_t length = 0;
        char* content = resource_manager_copy_ready_resource_content(doc.resource_manager, absolute, &length);
        bool active = i < url_count - 1;
        EXPECT_EQ(length, active ? 5u : 0u);
        EXPECT_STREQ(content, active ? "image" : nullptr);
        mem_free(content);
    }
    ArrayList* urls = arraylist_new(8);
    ASSERT_NE(urls, nullptr);
    radiant_for_each_stylesheet_resource_url(sheet, [](const CssValue* value, void* context) {
        arraylist_append((ArrayList*)context, (void*)value->data.url);
    }, urls);
    EXPECT_EQ(urls->length, url_count);
    for (int i = 0; i < urls->length && i < url_count; i++) {
        EXPECT_STREQ((const char*)urls->data[i], expected[i]);
    }
    arraylist_free(urls);
}

TEST_F(MotionCascadeTest, SinglePropertyQueriesTrackShorthandsAndStylesheetEdits) {
    CssStylesheet* sheet = css_parse_stylesheet(engine,
        "* { margin: 1px; opacity: .25; }", nullptr);
    ASSERT_NE(sheet, nullptr);
    ASSERT_EQ(sheet->rule_count, 1u);
    CssStylesheet* sheets[] = {sheet};
    SelectorMatcher* matcher = selector_matcher_create(pool);
    ASSERT_NE(matcher, nullptr);
    auto query = [&](const char* property, CssDeclaration* result) {
        return css_select_element_declaration(engine, matcher, &element,
            sheets, 1, nullptr, 0, property, result);
    };
    CssDeclaration selected = {};
    ASSERT_TRUE(query("margin-left", &selected));
    EXPECT_EQ(selected.property_code, CSS_PROPERTY_MARGIN);
    ASSERT_TRUE(query("opacity", &selected));
    EXPECT_EQ(selected.property_code, CSS_PROPERTY_OPACITY);
    EXPECT_FALSE(query("fill", &selected));

    CssRule* rule = sheet->rules[0];
    const char* fill = "fill: blue";
    rule->data.style_rule.declarations[1] = css_parse_declaration_text(fill, strlen(fill), pool);
    ASSERT_NE(rule->data.style_rule.declarations[1], nullptr);
    css_stylesheet_mark_changed(sheet);
    ASSERT_TRUE(query("fill", &selected));
    EXPECT_EQ(selected.property_code, CSS_PROPERTY_FILL);
    EXPECT_FALSE(query("opacity", &selected));

    css_rule_attach(rule, nullptr, nullptr);
    const char* color = "color: red";
    rule->data.style_rule.declarations[0] = css_parse_declaration_text(color, strlen(color), pool);
    ASSERT_NE(rule->data.style_rule.declarations[0], nullptr);
    css_rule_attach(rule, nullptr, sheet);
    ASSERT_TRUE(query("color", &selected));
    EXPECT_EQ(selected.property_code, CSS_PROPERTY_COLOR);

    const char* reference_box = "transform-box: fill-box";
    rule->data.style_rule.declarations[0] = css_parse_declaration_text(reference_box, strlen(reference_box), pool);
    ASSERT_NE(rule->data.style_rule.declarations[0], nullptr);
    css_stylesheet_mark_changed(sheet);
    ASSERT_TRUE(query("TRANSFORM-BOX", &selected));
    EXPECT_STREQ(selected.value_text, "fill-box");

    const char* reset = "all: initial";
    rule->data.style_rule.declarations[0] = css_parse_declaration_text(reset, strlen(reset), pool);
    ASSERT_NE(rule->data.style_rule.declarations[0], nullptr);
    css_stylesheet_mark_changed(sheet);
    ASSERT_TRUE(query("color", &selected));
    EXPECT_EQ(selected.property_code, CSS_PROPERTY_ALL);
    selector_matcher_destroy(matcher);
}

TEST_F(MotionCascadeTest, ConditionCacheReusesDistinctConditionsBelowCapacity) {
    auto evaluate = [&]() {
        for (unsigned index = 0; index < CSS_CONDITION_CACHE_CAPACITY / 2; index++) {
            char condition[96];
            str_fmt(condition, sizeof(condition), index % 2
                ? "(lambda-unknown-property: %upx)" : "(width: %upx)", index + 1);
            EXPECT_EQ(css_evaluate_supports_condition(engine, condition), index % 2 == 0);
        }
    };
    evaluate();
    uint64_t warmed_evaluations = engine->condition_evaluations;
    evaluate();
    EXPECT_EQ(engine->condition_evaluations, warmed_evaluations);
}

TEST_F(MotionCascadeTest, InputCapabilitiesKeepPrimaryAndAggregateQueriesDistinct) {
    const CssInputCapabilities environments[] = {
        {CSS_POINTER_NONE, CSS_POINTER_NONE, false, false, true},
        {CSS_POINTER_COARSE, CSS_POINTER_COARSE, false, false, true},
        {CSS_POINTER_FINE, CSS_POINTER_FINE, true, true, true},
        {CSS_POINTER_COARSE, CSS_POINTER_COARSE | CSS_POINTER_FINE, false, true, true},
    };
    const struct {const char* query; bool matches[4];} cases[] = {
        {"(pointer:none)", {true, false, false, false}},
        {"(pointer:coarse)", {false, true, false, true}},
        {"(pointer:fine)", {false, false, true, false}},
        {"(any-pointer:none)", {true, false, false, false}},
        {"(any-pointer:coarse)", {false, true, false, true}},
        {"(any-pointer:fine)", {false, false, true, true}},
        {"(hover:none)", {true, true, false, true}},
        {"(hover:hover)", {false, false, true, false}},
        {"(any-hover:none)", {true, true, false, false}},
        {"(any-hover:hover)", {false, false, true, true}},
        {"(pointer)", {false, true, true, true}},
        {"(any-pointer)", {false, true, true, true}},
        {"(hover)", {false, false, true, false}},
        {"(any-hover)", {false, false, true, true}},
        {"not (pointer:fine)", {true, true, false, true}},
        {"(pointer:coarse) and (any-hover:hover)", {false, false, false, true}},
        {"(pointer:stylus)", {false, false, false, false}},
    };
    // an unknown frontend is distinct from a frontend explicitly reporting no pointer.
    EXPECT_FALSE(css_evaluate_media_query(engine, "(pointer:none)"));
    for (size_t i = 0; i < sizeof(environments) / sizeof(*environments); i++) {
        ASSERT_TRUE(css_engine_set_input_capabilities(engine, &environments[i]));
        EXPECT_FALSE(css_engine_set_input_capabilities(engine, &environments[i]));
        // viewport changes never stand in for device capability publication.
        css_engine_set_viewport(engine, i % 2 ? 320 : 1440, 800);
        for (const auto& entry : cases)
            EXPECT_EQ(css_evaluate_media_query(engine, entry.query), entry.matches[i]) << i << ": " << entry.query;
    }
    CssInputCapabilities invalid = {CSS_POINTER_FINE, CSS_POINTER_COARSE, true, true, true};
    EXPECT_FALSE(css_engine_set_input_capabilities(engine, &invalid));
    EXPECT_TRUE(css_evaluate_media_query(engine, "(pointer:coarse) and (any-pointer:fine)"));
    CssEngine* copied = css_engine_create(pool);
    ASSERT_NE(copied, nullptr);
    copied->context = engine->context;
    EXPECT_TRUE(css_evaluate_media_query(copied, "(pointer:coarse) and (any-pointer:fine)"));
    css_engine_destroy(copied);
}

struct ContainerQueryProbe {
    CssContainerMetrics metrics;
    uint8_t axes;
    const char* name;
    bool available;
};

static bool provide_container_probe(void* data, DomElement*, const char* name,
    uint8_t axes, CssContainerMetrics* result) {
    ContainerQueryProbe* probe = (ContainerQueryProbe*)data;
    probe->axes = axes;
    probe->name = name;
    if (!probe->available || (name && strcmp(name, "card") != 0)) return false;
    *result = probe->metrics;
    return true;
}

TEST_F(MotionCascadeTest, ContainerConditionsSelectAllAxesAndInvalidateMeasurementCache) {
    ContainerQueryProbe probe = {{&element, 1, 300.0, 120.0, false, nullptr, nullptr}, 0, nullptr, true};
    engine->container_provider = provide_container_probe;
    engine->container_context = &probe;
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (width > 200px)"));
    EXPECT_EQ(probe.axes, CSS_CONTAINER_WIDTH);
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (200px < width <= 300px)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card ((min-width:300px) and (block-size:120px))"));
    EXPECT_EQ(probe.axes, CSS_CONTAINER_WIDTH | CSS_CONTAINER_BLOCK);
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (orientation:landscape)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (aspect-ratio:5/2)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (width > calc(100px + 2rem))"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (width > -10px)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card not\t(width:0px)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "other (width > 0px), card (width > 200px)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "card not (unknown-feature:1)"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "card ((unknown-feature:1) or (width > 0px))"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "card (width > 0px) and (height > 0px) or (width > 0px)"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "card (0px < width > 10px)"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "card not (orientation > 0px)"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "other not (width:0px)"));
    uint64_t hits = engine->condition_cache_hits;
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (width > 200px)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (width > 200px)"));
    EXPECT_GT(engine->condition_cache_hits, hits);
    probe.metrics.width = 150.0;
    ++probe.metrics.generation;
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "card (width > 200px)"));
    probe.metrics.vertical = true;
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (inline-size:120px)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "card (block-size:150px)"));
    probe.available = false;
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "not (width:0px)"));
}

struct ContainerValueProbe {
    unsigned calls;
    double em;
    double rem = 16.0;
    double viewport_width = 1000.0;
};

TEST(CssContainerIdentity, GeometryTracksOnlyEligibleAxesAcrossWritingModes) {
    DomElement owner = {}, other = {};
    CssContainerMetrics box = {&owner, 1, 300.0, 100.0, false, nullptr, nullptr};
    uint64_t horizontal = css_container_geometry_key(&box, CSS_CONTAINER_INLINE);
    uint64_t size = css_container_geometry_key(&box, CSS_CONTAINER_INLINE | CSS_CONTAINER_BLOCK);
    box.height = 200.0;
    EXPECT_EQ(css_container_geometry_key(&box, CSS_CONTAINER_INLINE), horizontal);
    EXPECT_NE(css_container_geometry_key(&box, CSS_CONTAINER_INLINE | CSS_CONTAINER_BLOCK), size);
    box.width = 400.0;
    EXPECT_NE(css_container_geometry_key(&box, CSS_CONTAINER_INLINE), horizontal);
    box.vertical = true;
    uint64_t vertical = css_container_geometry_key(&box, CSS_CONTAINER_INLINE);
    box.width = 500.0;
    EXPECT_EQ(css_container_geometry_key(&box, CSS_CONTAINER_INLINE), vertical);
    box.height = 300.0;
    EXPECT_NE(css_container_geometry_key(&box, CSS_CONTAINER_INLINE), vertical);
    uint64_t named = css_container_geometry_key(&box, 0);
    box.width = 600.0;
    box.height = 400.0;
    EXPECT_EQ(css_container_geometry_key(&box, 0), named);
    box.identity = &other;
    EXPECT_NE(css_container_geometry_key(&box, 0), named);
}

static bool resolve_container_probe_value(void* context, const CssValue* value, CssMathResult* result) {
    ContainerValueProbe* probe = (ContainerValueProbe*)context;
    ++probe->calls;
    CssMathEvaluationContext math = {[](void* context, const CssValue* leaf, double* pixels) {
        if (leaf->type != CSS_VALUE_TYPE_LENGTH) return false;
        ContainerValueProbe* probe = (ContainerValueProbe*)context;
        double scale;
        switch (leaf->data.length.unit) {
        case CSS_UNIT_EM: scale = probe->em; break;
        case CSS_UNIT_REM: scale = probe->rem; break;
        case CSS_UNIT_VW: scale = probe->viewport_width / 100.0; break;
        default: return css_absolute_length_to_px(leaf->data.length.unit, leaf->data.length.value, pixels);
        }
        *pixels = leaf->data.length.value * scale;
        return true;
    }, probe, 1.0, false};
    *result = css_math_evaluate(value, &math);
    return result->resolved;
}

TEST_F(MotionCascadeTest, ContainerConstantThresholdsAvoidFontResolutionAndRelativeValuesKeepTheirOwner) {
    ContainerValueProbe values = {0, 24.0};
    ContainerQueryProbe probe = {{&element, 1, 300.0, 120.0, false,
        resolve_container_probe_value, &values}, 0, nullptr, true};
    engine->container_provider = provide_container_probe;
    engine->container_context = &probe;
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > 200px)"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > calc(100px + 1in))"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(aspect-ratio:5/2)"));
    EXPECT_EQ(values.calls, 0u);
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > 2em)"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "(width > 20em)"));
    EXPECT_EQ(values.calls, 2u);
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > 2em)"));
    EXPECT_EQ(values.calls, 2u);
    probe.metrics.height = 240.0;
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > 2em)"));
    EXPECT_EQ(values.calls, 2u);
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "(aspect-ratio:5/2)"));
    values.em = 200.0;
    ++probe.metrics.generation;
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "(width > 2em)"));
    EXPECT_EQ(values.calls, 3u);
}

TEST_F(MotionCascadeTest, ContainerRelativeMathUsesOwnerMetricsAndInvalidatesItsCachedResult) {
    ContainerValueProbe values = {0, 20.0, 80.0, 2000.0};
    ContainerQueryProbe probe = {{&element, 1, 300.0, 120.0, false,
        resolve_container_probe_value, &values}, 0, nullptr, true};
    engine->container_provider = provide_container_probe;
    engine->container_context = &probe;
    css_engine_set_viewport(engine, 400.0, 300.0);
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > calc(1in + 20px))"));
    EXPECT_EQ(values.calls, 0u);
    // owner metrics deliberately differ from the engine's fallback root/viewport.
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "(width > calc(10px + 4rem))"));
    EXPECT_FALSE(css_evaluate_container_query(engine, &element, "(width > 20vw)"));
    EXPECT_EQ(values.calls, 2u);
    uint64_t evaluations = engine->condition_evaluations;
    for (unsigned pass = 0; pass < 16; ++pass) {
        probe.metrics.height += 10.0;
        EXPECT_FALSE(css_evaluate_container_query(engine, &element, "(width > calc(10px + 4rem))"));
    }
    EXPECT_EQ(values.calls, 2u);
    EXPECT_EQ(engine->condition_evaluations, evaluations);
    values.rem = 40.0;
    values.viewport_width = 1000.0;
    ++probe.metrics.generation;
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > calc(10px + 4rem))"));
    EXPECT_TRUE(css_evaluate_container_query(engine, &element, "(width > 20vw)"));
    EXPECT_EQ(values.calls, 4u);
}

TEST_F(MotionCascadeTest, ContainerUnitsUseEligibleAxesAndViewportFallback) {
    ContainerQueryProbe probe = {{&element, 1, 300.0, 120.0, true, nullptr, nullptr}, 0, nullptr, true};
    engine->container_provider = provide_container_probe;
    engine->container_context = &probe;
    double pixels = NAN;
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQW, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 150.0);
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQI, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 60.0);
    EXPECT_EQ(probe.axes, CSS_CONTAINER_INLINE);
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQB, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 150.0);
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQMIN, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 60.0);
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQMAX, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 150.0);
    probe.available = false;
    css_engine_set_viewport(engine, 800.0, 600.0);
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQW, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 400.0);
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQH, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 300.0);
    EXPECT_FALSE(css_container_length_to_px(engine, &element, CSS_UNIT_PX, 50.0, &pixels));
    engine->context.vertical_viewport = true;
    EXPECT_TRUE(css_container_length_to_px(engine, &element, CSS_UNIT_CQI, 50.0, &pixels));
    EXPECT_DOUBLE_EQ(pixels, 300.0);
}

TEST_F(MotionCascadeTest, ContainerShorthandPreservesNamesAndUsesCascadeWinners) {
    apply("container: FLEX Card / inline-size");
    String* names = css_prop_serialize_computed_value(pool, &element, CSS_PROPERTY_CONTAINER_NAME, 0);
    ASSERT_NE(names, nullptr);
    EXPECT_STREQ(names->chars, "FLEX Card");
    String* type = css_prop_serialize_computed_value(pool, &element, CSS_PROPERTY_CONTAINER_TYPE, 0);
    ASSERT_NE(type, nullptr);
    EXPECT_STREQ(type->chars, "inline-size");
    apply("container-type:size");
    type = css_prop_serialize_computed_value(pool, &element, CSS_PROPERTY_CONTAINER_TYPE, 0);
    ASSERT_NE(type, nullptr);
    EXPECT_STREQ(type->chars, "size");
    apply("container-name:GRID");
    names = css_prop_serialize_computed_value(pool, &element, CSS_PROPERTY_CONTAINER_NAME, 0);
    ASSERT_NE(names, nullptr);
    EXPECT_STREQ(names->chars, "GRID");
    const char* invalid[] = {"container: / size", "container:card /", "container:none card / size",
        "container:card / size inline-size", "container-name:and", "container-type:card"};
    for (const char* text : invalid)
        EXPECT_EQ(css_parse_declaration_text(text, strlen(text), pool), nullptr) << text;
    apply("container:card");
    type = css_prop_serialize_computed_value(pool, &element, CSS_PROPERTY_CONTAINER_TYPE, 0);
    ASSERT_NE(type, nullptr);
    EXPECT_STREQ(type->chars, "normal");
}

TEST_F(MotionCascadeTest, ContainerTypeKeywordsAreInsensitiveAndNamesRemainSensitive) {
    CssDeclaration* declaration = css_parse_declaration_text("container:Card / INLINE-SIZE", 28, pool);
    ASSERT_NE(declaration, nullptr);
    const CssValue* type = css_container_shorthand_longhand(declaration->value, CSS_PROPERTY_CONTAINER_TYPE, pool);
    const CssValue* names = css_container_shorthand_longhand(declaration->value, CSS_PROPERTY_CONTAINER_NAME, pool);
    ASSERT_NE(type, nullptr); ASSERT_NE(names, nullptr);
    uint8_t axes = css_container_type_axes(type);
    EXPECT_EQ(axes, CSS_CONTAINER_INLINE);
    EXPECT_TRUE(css_container_matches(names, axes, false, "Card", CSS_CONTAINER_WIDTH));
    EXPECT_FALSE(css_container_matches(names, axes, false, "card", CSS_CONTAINER_WIDTH));
    apply("container:Card / INLINE-SIZE");
    String* computed = css_prop_serialize_computed_value(pool, &element, CSS_PROPERTY_CONTAINER_TYPE, 0);
    ASSERT_NE(computed, nullptr);
    EXPECT_STREQ(computed->chars, "inline-size");
}

TEST_F(MotionCascadeTest, ContainmentRejectsMixedDuplicateAndInvalidTokens) {
    const char* valid[] = {"none", "strict", "content", "size", "inline-size layout",
        "paint style layout", "layout style paint size", "inherit", "initial", "unset"};
    for (const char* value : valid)
        EXPECT_NE(css_parse_property_declaration("contain", 7, value, strlen(value), pool), nullptr) << value;
    const char* invalid[] = {"none paint", "strict layout", "content size", "paint paint",
        "size inline-size", "paint bogus", "\"paint\"", "paint, layout", "calc(1px)"};
    for (const char* value : invalid)
        EXPECT_EQ(css_parse_property_declaration("contain", 7, value, strlen(value), pool), nullptr) << value;
}

TEST_F(MotionCascadeTest, ContainmentInheritsComputedModesWithoutImplicitContainerContainment) {
    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    parent.set_synthetic(true);
    parent.view_type = element.view_type = RDT_VIEW_BLOCK;
    parent.doc = lam::up(&doc);
    element.parent = lam::up(static_cast<DomNode*>(&parent));
    doc.root = lam::up(&parent);
    BlockProp parent_block = BLOCK_PROP_DEFAULT, child_block = BLOCK_PROP_DEFAULT;
    TestBlockContainment parent_containment(parent_block);
    parent.blk = lam::view_prop(&parent_block);
    element.blk = lam::view_prop(&child_block);
    LayoutContext context = {};
    context.pool = lam::up(pool);
    context.doc = lam::up(&doc);
    context.view = lam::up(static_cast<DomNode*>(&element));
    CssDeclaration* inherited = css_parse_declaration_text("contain:inherit", 15, pool);
    ASSERT_NE(inherited, nullptr);
    parent_containment.value.computed_containment = CSS_CONTAIN_LAYOUT | CSS_CONTAIN_STYLE | CSS_CONTAIN_PAINT;
    resolve_css_property(CSS_PROPERTY_CONTAIN, inherited, &context);
    EXPECT_EQ(child_block.containment().computed_containment, parent_block.containment().computed_containment);
    EXPECT_TRUE(child_block.containment().contain_positioning);
    EXPECT_TRUE(child_block.containment().contain_paint);
    EXPECT_FALSE(child_block.containment().contain_size);

    // query-container size containment is a used effect, not the parent's contain value.
    parent_containment.value.computed_containment = 0;
    parent_containment.value.container_axes = CSS_CONTAINER_INLINE | CSS_CONTAINER_BLOCK;
    parent_containment.value.contain_size = parent_containment.value.contain_inline_size = true;
    resolve_css_property(CSS_PROPERTY_CONTAIN, inherited, &context);
    EXPECT_EQ(child_block.containment().computed_containment, 0);
    EXPECT_FALSE(child_block.containment().contain_size);
    EXPECT_FALSE(child_block.containment().contain_inline_size);
    EXPECT_FALSE(child_block.containment().contain_positioning);
    EXPECT_FALSE(child_block.containment().contain_paint);

    const struct {const char* text; uint8_t flags;} modes[] = {
        {"strict", CSS_CONTAIN_SIZE | CSS_CONTAIN_LAYOUT | CSS_CONTAIN_STYLE | CSS_CONTAIN_PAINT},
        {"content", CSS_CONTAIN_LAYOUT | CSS_CONTAIN_STYLE | CSS_CONTAIN_PAINT},
        {"inline-size style", CSS_CONTAIN_INLINE_SIZE | CSS_CONTAIN_STYLE}, {"LaYoUt", CSS_CONTAIN_LAYOUT}
    };
    for (const auto& mode : modes) {
        CssDeclaration* declaration = css_parse_property_declaration("contain", 7,
            mode.text, strlen(mode.text), pool);
        ASSERT_NE(declaration, nullptr);
        EXPECT_EQ(css_value_containment_flags(declaration->value), mode.flags) << mode.text;
    }
    CssDeclaration* visibility = css_parse_declaration_text("content-visibility:inherit", 26, pool);
    ASSERT_NE(visibility, nullptr);
    // relevance belongs to each element's view; inherit the computed mode, never the parent's skipped bit.
    parent_containment.value.content_visibility = CSS_VALUE_AUTO;
    parent_containment.value.content_visibility_skipped = true;
    resolve_css_property(CSS_PROPERTY_CONTENT_VISIBILITY, visibility, &context);
    EXPECT_EQ(child_block.containment().content_visibility, CSS_VALUE_AUTO);
    EXPECT_FALSE(child_block.containment().content_visibility_skipped);
    parent_containment.value.content_visibility = CSS_VALUE_HIDDEN;
    resolve_css_property(CSS_PROPERTY_CONTENT_VISIBILITY, visibility, &context);
    EXPECT_EQ(child_block.containment().content_visibility, CSS_VALUE_HIDDEN);
    EXPECT_TRUE(child_block.containment().content_visibility_skipped);
    element.blk = nullptr;
    element.parent = nullptr;
}

TEST_F(MotionCascadeTest, IntrinsicSizeGrammarRejectsExtraAxesAndPreservesAutoNone) {
    const char* properties[] = {"contain-intrinsic-size", "contain-intrinsic-width",
        "contain-intrinsic-height", "contain-intrinsic-inline-size", "contain-intrinsic-block-size"};
    const char* valid[] = {"none", "auto none", "0", "auto 2em", "calc(1px + 2em)", "inherit", "var(--size)"};
    const char* invalid[] = {"auto", "auto auto", "none auto", "-1px", "5%", "1", "1s",
        "\"none\"", "auto none auto", "none, 2px", "calc(1px + 1s)"};
    for (const char* property : properties) {
        for (const char* value : valid)
            EXPECT_NE(css_parse_property_declaration(property, strlen(property), value, strlen(value), pool), nullptr)
                << property << ":" << value;
        for (const char* value : invalid)
            EXPECT_EQ(css_parse_property_declaration(property, strlen(property), value, strlen(value), pool), nullptr)
                << property << ":" << value;
    }
    const char* shorthand_text = "contain-intrinsic-size:auto none auto 3em";
    CssDeclaration* shorthand = css_parse_declaration_text(shorthand_text, strlen(shorthand_text), pool);
    ASSERT_NE(shorthand, nullptr);
    CssIntrinsicSizeAxis axes[2] = {};
    ASSERT_TRUE(css_intrinsic_size_components(shorthand->value, true, axes));
    EXPECT_TRUE(axes[0].automatic);
    EXPECT_TRUE(axes[1].automatic);
    EXPECT_TRUE(css_value_keyword_equals(axes[0].size, CSS_VALUE_NONE));
    const char* extra_axis = "contain-intrinsic-height:none 3em";
    EXPECT_EQ(css_parse_declaration_text(extra_axis, strlen(extra_axis), pool), nullptr);
}

TEST(CssContainment, VisibilityApplicabilityFollowsSizeContainmentBoxes) {
    const struct {CssEnum outer, inner; bool applies;} cases[] = {
        {CSS_VALUE_BLOCK, CSS_VALUE_FLOW, true}, {CSS_VALUE_INLINE, CSS_VALUE_FLOW, false},
        {CSS_VALUE_INLINE, CSS_VALUE_FLOW_ROOT, true}, {CSS_VALUE_INLINE, CSS_VALUE_FLEX, true},
        {CSS_VALUE_NONE, CSS_VALUE_FLOW, false}, {CSS_VALUE_CONTENTS, CSS_VALUE_FLOW, false},
        {CSS_VALUE_BLOCK, CSS_VALUE_TABLE, false}, {CSS_VALUE_INLINE, CSS_VALUE_TABLE, false},
        {CSS_VALUE_BLOCK, CSS_VALUE_TABLE_CELL, false}, {CSS_VALUE_BLOCK, CSS_VALUE_TABLE_ROW, false},
        {CSS_VALUE_BLOCK, CSS_VALUE_TABLE_CAPTION, true}, {CSS_VALUE_INLINE, CSS_VALUE_RUBY, false},
        {CSS_VALUE_BLOCK, CSS_VALUE_RUBY, true}, {CSS_VALUE_BLOCK, CSS_VALUE_RUBY_TEXT, false}
    };
    DomElement parent = {}, child = {};
    parent.node_type = child.node_type = DOM_NODE_ELEMENT;
    BlockProp block = BLOCK_PROP_DEFAULT;
    TestBlockContainment containment(block);
    containment.value.content_visibility = CSS_VALUE_HIDDEN;
    containment.value.content_visibility_skipped = true;
    parent.blk = lam::view_prop(&block);
    child.parent = lam::up(static_cast<DomNode*>(&parent));
    for (const auto& test_case : cases) {
        parent.display = {test_case.outer, test_case.inner};
        EXPECT_EQ(view_size_containment_applies(parent.display), test_case.applies);
        EXPECT_EQ(view_contents_are_skipped(&parent), test_case.applies);
        EXPECT_EQ(view_content_visibility_hides(&child, CONTENT_VISIBILITY_PAINT), test_case.applies);
        EXPECT_EQ(view_content_visibility_hides(&child, CONTENT_VISIBILITY_USER_AGENT), test_case.applies);
    }
}

TEST_F(MotionCascadeTest, IntrinsicSizeNoneClearsFallbackWithoutDiscardingAutomaticMemory) {
    element.view_type = RDT_VIEW_BLOCK;
    BlockProp block = BLOCK_PROP_DEFAULT;
    element.blk = lam::view_prop(&block);
    LayoutContext context = {};
    context.pool = lam::up(pool);
    context.doc = lam::up(&doc);
    context.view = lam::up(static_cast<View*>(&element));
    auto resolve = [&](const char* text) {
        CssDeclaration* declaration = css_parse_declaration_text(text, strlen(text), pool);
        ASSERT_NE(declaration, nullptr);
        resolve_css_property(declaration->property_code, declaration, &context);
    };
    resolve("contain-intrinsic-size:auto 20px 30px");
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_width, 20.0f);
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_height, 30.0f);
    resolve("contain-intrinsic-size:auto none");
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_width, -1.0f);
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_height, -1.0f);
    EXPECT_TRUE(block.containment().contain_intrinsic_width_auto);
    EXPECT_TRUE(block.containment().contain_intrinsic_height_auto);
    resolve("contain-intrinsic-size:none");
    EXPECT_FALSE(block.containment().contain_intrinsic_width_auto);
    EXPECT_FALSE(block.containment().contain_intrinsic_height_auto);
    resolve("contain-intrinsic-height:auto none");
    EXPECT_TRUE(block.containment().contain_intrinsic_height_auto);
    element.blk = nullptr;
}

TEST_F(MotionCascadeTest, IntrinsicSizeMathUsesComputedFontAndClampsNegativeResults) {
    element.view_type = RDT_VIEW_BLOCK;
    BlockProp block = BLOCK_PROP_DEFAULT;
    FontProp font = {};
    font.font_size = 10.0f;
    element.blk = lam::view_prop(&block);
    LayoutContext context = {};
    context.pool = lam::up(pool); context.doc = lam::up(&doc);
    context.view = lam::up(static_cast<View*>(&element));
    context.font.style = lam::up(&font);
    context.font.current_font_size = font.font_size;
    const char* text = "contain-intrinsic-size:calc(2px + 1em) calc(1em + 1em)";
    CssDeclaration* declaration = css_parse_declaration_text(text, strlen(text), pool);
    ASSERT_NE(declaration, nullptr);
    resolve_css_property(declaration->property_code, declaration, &context);
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_width, 12.0f);
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_height, 20.0f);
    font.font_size = context.font.current_font_size = 20.0f;
    resolve_css_property(declaration->property_code, declaration, &context);
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_width, 22.0f);
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_height, 40.0f);
    text = "contain-intrinsic-height:calc(1px - 2px)";
    declaration = css_parse_declaration_text(text, strlen(text), pool);
    ASSERT_NE(declaration, nullptr);
    resolve_css_property(declaration->property_code, declaration, &context);
    EXPECT_FLOAT_EQ(block.containment().contain_intrinsic_height, 0.0f);
    element.blk = nullptr;
}

TEST_F(MotionCascadeTest, IntrinsicComputedReadsPreserveModesOwnerMathAndCascade) {
    const CssPropertyCode properties[] = {CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE,
        CSS_PROPERTY_CONTAIN_INTRINSIC_WIDTH, CSS_PROPERTY_CONTAIN_INTRINSIC_HEIGHT,
        CSS_PROPERTY_CONTAIN_INTRINSIC_INLINE_SIZE, CSS_PROPERTY_CONTAIN_INTRINSIC_BLOCK_SIZE};
    auto expect = [&](CssPropertyCode property, const char* text) {
        String* computed = css_prop_serialize_computed_value(pool, &element, property, 0);
        ASSERT_NE(computed, nullptr);
        EXPECT_STREQ(computed->chars, text);
    };
    for (CssPropertyCode property : properties) expect(property, "none");
    apply("font-size:10px");
    apply("contain-intrinsic-size:auto 2em auto 2em");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, "auto 20px");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_WIDTH, "auto 20px");
    apply("contain-intrinsic-height:auto none");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, "auto 20px auto none");
    apply("contain-intrinsic-width:calc(1px - 2px)");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_WIDTH, "0px");
    apply("contain-intrinsic-width:80px!important");
    apply("contain-intrinsic-size:3em 4em");
    apply("contain-intrinsic-inline-size:60px");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, "80px 40px");
    apply("writing-mode:vertical-rl");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_INLINE_SIZE, "60px");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_BLOCK_SIZE, "80px");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, "80px 60px");
    apply("contain-intrinsic-size:var(--missing)!important");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, "none");
}

TEST_F(MotionCascadeTest, OverflowComputedAxesShareCascadeCouplingAndDirtyInheritance) {
    auto expect = [&](CssPropertyCode property, const char* expected, int pseudo = 0) {
        char value[128];
        ASSERT_TRUE(css_prop_serialize_computed(&element, property, pseudo, value, sizeof(value)));
        EXPECT_STREQ(value, expected);
    };
    expect(CSS_PROPERTY_OVERFLOW, "visible");
    apply("overflow:hidden visible");
    expect(CSS_PROPERTY_OVERFLOW, "hidden auto");
    expect(CSS_PROPERTY_OVERFLOW_INLINE, "hidden");
    apply("overflow:clip visible");
    apply("writing-mode:vertical-rl");
    apply("overflow-inline:clip");
    expect(CSS_PROPERTY_OVERFLOW, "clip");
    expect(CSS_PROPERTY_OVERFLOW_BLOCK, "clip");
    apply("overflow-block:visible!important");
    expect(CSS_PROPERTY_OVERFLOW, "visible clip");
    apply("overflow:var(--missing)");
    expect(CSS_PROPERTY_OVERFLOW, "visible");
    apply("overflow-inline:var(--missing)");
    expect(CSS_PROPERTY_OVERFLOW, "visible");
    apply("overscroll-behavior:none contain");
    expect(CSS_PROPERTY_OVERSCROLL_BEHAVIOR, "none contain");
    apply("overscroll-behavior-x:auto");
    expect(CSS_PROPERTY_OVERSCROLL_BEHAVIOR, "auto contain");
    expect(CSS_PROPERTY_OVERSCROLL_BEHAVIOR_Y, "contain");

    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    parent.set_synthetic(true); parent.set_styles_resolved(true);
    parent.doc = lam::up(&doc);
    parent.specified_style = lam::shared(style_tree_create(pool));
    element.parent = lam::up<DomNode>(&parent); doc.root = lam::up(&parent);
    apply("overflow:clip visible", &parent);
    apply("overflow:inherit!important");
    expect(CSS_PROPERTY_OVERFLOW, "clip visible");
    expect(CSS_PROPERTY_OVERFLOW_INLINE, "visible");
    apply("overflow:hidden clip", &parent);
    expect(CSS_PROPERTY_OVERFLOW, "hidden");
    apply("overscroll-behavior:contain none", &parent);
    apply("overscroll-behavior:inherit");
    expect(CSS_PROPERTY_OVERSCROLL_BEHAVIOR, "contain none");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("overflow:inherit", &element, 1);
    expect(CSS_PROPERTY_OVERFLOW, "hidden", 1);
    size_t bytes = 0, count = 0;
    pool_get_stats(pool, &bytes, &count);
    for (unsigned read = 0; read < 128; read++) expect(CSS_PROPERTY_OVERFLOW, "hidden", 1);
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(bytes, after_bytes); EXPECT_EQ(count, after_count);
    element.parent = nullptr; doc.root = lam::up(&element);
}

TEST_F(MotionCascadeTest, OverflowDirtyReadsRetainUaDefaultsAndExplicitInitialResetsThem) {
    ScrollProp control = SCROLL_PROP_DEFAULT;
    control.default_overflow_x = control.default_overflow_y = CSS_VALUE_AUTO;
    control.overflow_x = control.overflow_y = CSS_VALUE_HIDDEN;
    element.scroller = lam::view_prop(&control);
    auto expect = [&](const char* expected) {
        char value[128];
        ASSERT_TRUE(css_prop_serialize_computed(&element, CSS_PROPERTY_OVERFLOW, 0, value, sizeof(value)));
        EXPECT_STREQ(value, expected);
    };
    expect("auto");
    apply("overflow-y:clip");
    expect("auto hidden");
    apply("overflow:initial");
    expect("visible");
    apply("overflow:revert");
    expect("auto");
    element.scroller = nullptr;
}

TEST_F(MotionCascadeTest, IntrinsicComputedInheritanceAndPseudosKeepOwnerLengthsWithoutScratchGrowth) {
    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    parent.set_synthetic(true);
    parent.set_styles_resolved(true);
    parent.doc = lam::up(&doc);
    parent.specified_style = lam::shared(style_tree_create(pool));
    element.parent = lam::up<DomNode>(&parent);
    doc.root = lam::up(&parent);
    apply("font-size:10px", &parent);
    apply("contain-intrinsic-size:auto 3em auto 4em", &parent);
    apply("font-size:30px");
    apply("contain-intrinsic-size:inherit");
    auto expect = [&](CssPropertyCode property, int pseudo_type, const char* expected) {
        char computed[128];
        ASSERT_TRUE(css_prop_serialize_computed(&element, property, pseudo_type, computed, sizeof(computed)));
        EXPECT_STREQ(computed, expected);
    };
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, 0, "auto 30px auto 40px");
    apply("font-size:20px", &parent);
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, 0, "auto 60px auto 80px");
    apply("writing-mode:vertical-rl");
    apply("contain-intrinsic-inline-size:inherit");
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_HEIGHT, 0, "auto 60px");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:5px", &element, 1);
    apply("contain-intrinsic-size:2em 3em", &element, 1);
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, 1, "10px 15px");
    apply("contain-intrinsic-size:inherit", &element, 1);
    expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, 1, "auto 60px");
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, 0, "auto 60px");
        expect(CSS_PROPERTY_CONTAIN_INTRINSIC_SIZE, 1, "auto 60px");
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    element.parent = nullptr;
    doc.root = lam::up(&element);
}

TEST_F(MotionCascadeTest, ThemeColorMixReadsFollowVariablesAndInheritedCurrentColorBeforeLayout) {
    // these declaration-only mutations precede layout, so the committed byte color is stale.
    doc.js.mutation_count = 1;
    bool changed = false;
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--accent", "oklab(.6 .1 .05)", &changed));
    apply("color:var(--accent)");
    apply("border-top-color:var(--accent)");
    expect_computed(CSS_PROPERTY_COLOR, "oklab(0.6 0.1 0.05)");
    expect_computed(CSS_PROPERTY_BORDER_TOP_COLOR, "oklab(0.6 0.1 0.05)");
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--accent", "oklch(.6 .1 120)", &changed));
    expect_computed(CSS_PROPERTY_COLOR, "oklch(0.6 0.1 120)");
    expect_computed(CSS_PROPERTY_BORDER_TOP_COLOR, "oklch(0.6 0.1 120)");
    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT; parent.set_synthetic(true); parent.set_styles_resolved(true);
    parent.doc = lam::up(&doc); parent.specified_style = lam::shared(style_tree_create(pool));
    element.parent = lam::up<DomNode>(&parent); doc.root = lam::up(&parent);
    apply("color:red", &parent);
    apply("color:color-mix(in srgb,currentColor,blue)");
    apply("background-color:color-mix(in srgb,currentColor,white)");
    expect_computed(CSS_PROPERTY_COLOR, "color(srgb 0.5 0 0.5)");
    expect_computed(CSS_PROPERTY_BACKGROUND_COLOR, "color(srgb 0.75 0.5 0.75)");
    apply("color:rgb(0 255 0)", &parent);
    expect_computed(CSS_PROPERTY_COLOR, "color(srgb 0 0.5 0.5)");
    expect_computed(CSS_PROPERTY_BACKGROUND_COLOR, "color(srgb 0.5 0.75 0.75)");
    element.parent = nullptr; doc.root = lam::up(&element);
}

TEST_F(MotionCascadeTest, PseudoCurrentColorUsesTheReceivingPseudoAfterInheritance) {
    apply("color:red");
    apply("border-top-color:currentColor");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("color:blue", &element, 1);
    apply("background-color:currentColor", &element, 1);
    apply("border-top-color:currentColor", &element, 1);
    auto expect = [&](CssPropertyCode property, const char* expected) {
        char computed[128];
        ASSERT_TRUE(css_prop_serialize_computed(&element, property, 1, computed, sizeof(computed)));
        EXPECT_STREQ(computed, expected);
    };
    expect(CSS_PROPERTY_BACKGROUND_COLOR, "rgb(0, 0, 255)");
    expect(CSS_PROPERTY_BORDER_TOP_COLOR, "rgb(0, 0, 255)");
    expect(CSS_PROPERTY_BORDER_RIGHT_COLOR, "rgb(0, 0, 255)");
    apply("color:green", &element, 1);
    apply("border-top-color:inherit", &element, 1);
    expect(CSS_PROPERTY_BACKGROUND_COLOR, "rgb(0, 128, 0)");
    expect(CSS_PROPERTY_BORDER_TOP_COLOR, "rgb(0, 128, 0)");
    expect(CSS_PROPERTY_BORDER_RIGHT_COLOR, "rgb(0, 128, 0)");
    apply("border-top-color:red");
    expect(CSS_PROPERTY_BORDER_TOP_COLOR, "rgb(255, 0, 0)");
}

TEST_F(MotionCascadeTest, GridComputedPseudoLengthsUseTheirDeclarationFont) {
    apply("font-size:20px");
    apply("grid-auto-columns:3em");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:5px", &element, 1);
    apply("grid-auto-columns:2em", &element, 1);
    apply("grid-template-rows:[start] calc(2em + 3px) [end]", &element, 1);
    auto expect = [&](CssPropertyCode property, const char* expected) {
        char computed[160];
        ASSERT_TRUE(css_prop_serialize_computed(&element, property, 1, computed, sizeof(computed)));
        EXPECT_STREQ(computed, expected);
    };
    expect(CSS_PROPERTY_GRID_AUTO_COLUMNS, "10px");
    expect(CSS_PROPERTY_GRID_TEMPLATE_ROWS, "[start] 13px [end]");
    apply("font-size:7px", &element, 1);
    expect(CSS_PROPERTY_GRID_AUTO_COLUMNS, "14px");
    expect(CSS_PROPERTY_GRID_TEMPLATE_ROWS, "[start] 17px [end]");
    apply("grid-auto-columns:inherit", &element, 1);
    expect(CSS_PROPERTY_GRID_AUTO_COLUMNS, "60px");
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        expect(CSS_PROPERTY_GRID_AUTO_COLUMNS, "60px");
        expect(CSS_PROPERTY_GRID_TEMPLATE_ROWS, "[start] 17px [end]");
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, GridComputedPseudoShorthandsShareComputedMemberOwners) {
    apply("font-size:20px");
    apply("grid-template:[host-row] 1em / [host-column] 2em");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:5px", &element, 1);
    apply("grid-template:[r] 2em / [c] 3em", &element, 1);
    apply("grid-column:calc(1 + 1) / span calc(1 + 2)", &element, 1);
    apply("grid-row:4 / 6", &element, 1);
    auto expect = [&](CssPropertyCode property, const char* expected) {
        char computed[256];
        ASSERT_TRUE(css_prop_serialize_computed(&element, property, 1, computed, sizeof(computed)));
        EXPECT_STREQ(computed, expected);
    };
    expect(CSS_PROPERTY_GRID_TEMPLATE, "[r] 10px / [c] 15px");
    expect(CSS_PROPERTY_GRID_TEMPLATE_ROWS, "[r] 10px");
    expect(CSS_PROPERTY_GRID_TEMPLATE_COLUMNS, "[c] 15px");
    expect(CSS_PROPERTY_GRID, "[r] 10px / [c] 15px / none / row / auto / auto");
    expect(CSS_PROPERTY_GRID_COLUMN, "2 / span 3");
    expect(CSS_PROPERTY_GRID_ROW, "4 / 6");
    expect(CSS_PROPERTY_GRID_AREA, "4 / 2 / 6 / span 3");
    apply("font-size:7px", &element, 1);
    expect(CSS_PROPERTY_GRID_TEMPLATE, "[r] 14px / [c] 21px");
    apply("grid-template:inherit", &element, 1);
    expect(CSS_PROPERTY_GRID_TEMPLATE, "[host-row] 20px / [host-column] 40px");
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++)
        expect(CSS_PROPERTY_GRID_TEMPLATE, "[host-row] 20px / [host-column] 40px");
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, PseudoCalculatedCountsUseTheirDeclarationFonts) {
    apply("font-size:20px");
    apply("line-clamp:calc(4em / 1px)");
    apply("-webkit-line-clamp:calc(2em / 1px)");
    apply("hyphenate-limit-chars:calc(3em / 1px)");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:5px", &element, 1);
    apply("line-clamp:calc(2em / 1px)", &element, 1);
    apply("-webkit-line-clamp:calc(1em / 1px)", &element, 1);
    apply("hyphenate-limit-chars:calc(1em / 1px) calc(.5em / 1px) calc(.5em / 1px)", &element, 1);
    auto expect = [&](CssPropertyCode property, const char* expected) {
        char computed[160];
        ASSERT_TRUE(css_prop_serialize_computed(&element, property, 1, computed, sizeof(computed)));
        EXPECT_STREQ(computed, expected);
    };
    expect(CSS_PROPERTY_LINE_CLAMP, "5");
    expect(CSS_PROPERTY_WEBKIT_LINE_CLAMP, "5");
    expect(CSS_PROPERTY_HYPHENATE_LIMIT_CHARS, "5 3");
    apply("font-size:7px", &element, 1);
    expect(CSS_PROPERTY_LINE_CLAMP, "7");
    expect(CSS_PROPERTY_WEBKIT_LINE_CLAMP, "7");
    expect(CSS_PROPERTY_HYPHENATE_LIMIT_CHARS, "7 4");
    apply("line-clamp:inherit", &element, 1);
    apply("-webkit-line-clamp:inherit", &element, 1);
    apply("hyphenate-limit-chars:inherit", &element, 1);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        expect(CSS_PROPERTY_LINE_CLAMP, "40");
        expect(CSS_PROPERTY_WEBKIT_LINE_CLAMP, "40");
        expect(CSS_PROPERTY_HYPHENATE_LIMIT_CHARS, "60");
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, OpacityMathUsesDeclarationFontsAndSharedNumericRanges) {
    apply("font-size:20px");
    apply("opacity:calc(1em / 100px)");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:5px", &element, 1);
    apply("opacity:calc(1em / 10px)", &element, 1);
    doc.js.mutation_count = 1;
    expect_computed(CSS_PROPERTY_OPACITY, "0.2"); expect_computed(CSS_PROPERTY_OPACITY, "0.5", 1);
    apply("font-size:30px"); apply("font-size:7px", &element, 1);
    expect_computed(CSS_PROPERTY_OPACITY, "0.3"); expect_computed(CSS_PROPERTY_OPACITY, "0.7", 1);
    apply("opacity:inherit", &element, 1);
    expect_computed(CSS_PROPERTY_OPACITY, "0.3", 1);
    const struct { const char* specified; const char* computed; float number; } cases[] = {
        {"50%", "0.5", .5f}, {"calc(25% * 2)", "0.5", .5f},
        {"clamp(50%, 60%, 70%)", "0.6", .6f}, {"calc(1em / 10px)", "0.7", .7f},
        {"calc(-50% - 50%)", "0", 0.0f}, {"calc(100% + 100%)", "1", 1.0f},
        {"calc(-2)", "0", 0.0f}, {"-0", "0", 0.0f}, {"calc(-0)", "0", 0.0f},
        {"calc(2)", "1", 1.0f},
        {"calc(NaN)", "0", 0.0f}, {"calc(infinity)", "1", 1.0f},
        {"calc(-infinity)", "0", 0.0f}, {"initial", "1", 1.0f},
        {"unset", "1", 1.0f}
    };
    FontProp font = {};
    font.font_size = 7.0f;
    LayoutContext context = {};
    context.pool = lam::up(pool); context.css_value_scratch = lam::up(pool);
    context.view = lam::up(static_cast<View*>(&element)); context.elmt = lam::up(&element);
    context.doc = lam::up(&doc); context.font.style = lam::up(&font); context.font.current_font_size = 7.0f;
    for (const auto& value : cases) {
        SCOPED_TRACE(value.specified);
        char declaration[160];
        str_fmt(declaration, sizeof(declaration), "opacity:%s", value.specified);
        apply(declaration, &element, 1);
        expect_computed(CSS_PROPERTY_OPACITY, value.computed, 1);
        CssDeclaration* parsed = css_parse_declaration_text(declaration, strlen(declaration), pool);
        ASSERT_NE(parsed, nullptr);
        EXPECT_FLOAT_EQ(resolve_css_opacity_value(&context, parsed->value), value.number);
    }
    apply("opacity:calc(1em / 10px)", &element, 1);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) expect_computed(CSS_PROPERTY_OPACITY, "0.7", 1);
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    CssDeclaration* svg = css_parse_declaration_text("fill-opacity:calc(1em / 100px)",
        strlen("fill-opacity:calc(1em / 100px)"), pool);
    ASSERT_NE(svg, nullptr);
    String* svg_computed = css_prop_serialize_svg_value(pool, &element,
        CSS_PROPERTY_FILL_OPACITY, svg->value);
    ASSERT_NE(svg_computed, nullptr);
    EXPECT_STREQ(svg_computed->chars, "0.3");
}

TEST_F(MotionCascadeTest, ZIndexMathPreservesIntegerAndDeclarationOwnerSemantics) {
    apply("font-size:20px"); apply("z-index:calc(1em / 10px)");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:5px", &element, 1);
    apply("z-index:calc(1em / 1px)", &element, 1);
    doc.js.mutation_count = 1;
    expect_computed(CSS_PROPERTY_Z_INDEX, "2"); expect_computed(CSS_PROPERTY_Z_INDEX, "5", 1);
    apply("font-size:30px"); apply("font-size:7px", &element, 1);
    expect_computed(CSS_PROPERTY_Z_INDEX, "3"); expect_computed(CSS_PROPERTY_Z_INDEX, "7", 1);
    apply("z-index:inherit", &element, 1);
    expect_computed(CSS_PROPERTY_Z_INDEX, "3", 1);
    const struct { const char* specified; const char* computed; } cases[] = {
        {"auto", "auto"}, {"0", "0"}, {"-0", "0"}, {"calc(-0)", "0"}, {"-2", "-2"},
        {"calc(-1.5)", "-1"}, {"calc(1.5)", "2"},
        {"calc(NaN)", "0"}, {"calc(infinity)", "2147483647"},
        {"calc(-infinity)", "-2147483648"}, {"initial", "auto"}, {"unset", "auto"}
    };
    for (const auto& value : cases) {
        SCOPED_TRACE(value.specified);
        char declaration[160];
        str_fmt(declaration, sizeof(declaration), "z-index:%s", value.specified);
        apply(declaration, &element, 1); expect_computed(CSS_PROPERTY_Z_INDEX, value.computed, 1);
    }
    const char* invalid[] = {"z-index:1.5", "z-index:2px", "z-index:calc(1em)", "z-index:50%"};
    for (const char* declaration : invalid) {
        SCOPED_TRACE(declaration);
        EXPECT_EQ(css_parse_declaration_text(declaration, strlen(declaration), pool), nullptr);
    }
    apply("z-index:calc(1em / 1px)", &element, 1);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) expect_computed(CSS_PROPERTY_Z_INDEX, "7", 1);
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, ZIndexComputedLevelsRetainNumericStackingContextIdentity) {
    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    parent.set_synthetic(true);
    PositionProp parent_position = POSITION_PROP_DEFAULT;
    parent.position = lam::view_prop(&parent_position);
    element.parent = lam::up(static_cast<DomNode*>(&parent));
    PositionProp position = POSITION_PROP_DEFAULT;
    position.position = CSS_VALUE_RELATIVE;
    element.position = lam::view_prop(&position);
    FontProp font = {};
    font.font_size = 20.0f;
    LayoutContext context = {};
    context.pool = lam::up(pool); context.css_value_scratch = lam::up(pool);
    context.doc = lam::up(&doc); context.elmt = lam::up(&element);
    context.view = lam::up(static_cast<View*>(&element));
    context.font.style = lam::up(&font); context.font.current_font_size = font.font_size;
    auto resolve = [&](const char* text, int level, bool numeric) {
        CssDeclaration* declaration = css_parse_declaration_text(text, strlen(text), pool);
        ASSERT_NE(declaration, nullptr);
        resolve_css_property(CSS_PROPERTY_Z_INDEX, declaration, &context);
        EXPECT_EQ(position.z_index, level);
        EXPECT_EQ(position.has_z_index, numeric);
        EXPECT_EQ(radiant_stack_is_context(&element), numeric);
    };
    resolve("z-index:0", 0, true);
    resolve("z-index:auto", 0, false);
    resolve("z-index:calc(1em / 10px - 2)", 0, true);
    resolve("z-index:initial", 0, false);
    resolve("z-index:calc(-1.5)", -1, true);
    resolve("z-index:unset", 0, false);
    // inheritance must carry numeric-zero identity as well as the resolved stack level.
    parent_position.has_z_index = true;
    resolve("z-index:inherit", 0, true);
    parent_position.z_index = 4;
    resolve("z-index:inherit", 4, true);
    parent_position.z_index = 0;
    parent_position.has_z_index = false;
    resolve("z-index:inherit", 0, false);
    element.position = nullptr;
    element.parent = nullptr;
}

TEST_F(MotionCascadeTest, ItemOrderMathUsesLiveAndInheritedDeclarationFonts) {
    apply("font-size:20px"); apply("order:calc(1em / 10px)");
    doc.js.mutation_count = 1;
    expect_computed(CSS_PROPERTY_ORDER, "2");
    apply("font-size:40px");
    expect_computed(CSS_PROPERTY_ORDER, "4");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:7px", &element, 1);
    apply("order:calc(1em / 1px)", &element, 1);
    expect_computed(CSS_PROPERTY_ORDER, "7", 1);
    apply("order:inherit", &element, 1);
    expect_computed(CSS_PROPERTY_ORDER, "4", 1);
    const char* invalid[] = {"order:auto", "order:1.5", "order:2px", "order:calc(2px)"};
    for (const char* declaration : invalid) {
        SCOPED_TRACE(declaration);
        EXPECT_EQ(css_parse_declaration_text(declaration, strlen(declaration), pool), nullptr);
    }
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) expect_computed(CSS_PROPERTY_ORDER, "4", 1);
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, FlexFactorsComputeOwnerNumbersAndPreserveTheirDefaults) {
    const struct { CssPropertyCode id; const char* name; const char* initial; } properties[] = {
        {CSS_PROPERTY_FLEX_GROW, "flex-grow", "0"}, {CSS_PROPERTY_FLEX_SHRINK, "flex-shrink", "1"}
    };
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    doc.js.mutation_count = 1;
    for (const auto& property : properties) {
        SCOPED_TRACE(property.name);
        char declaration[160];
        apply("font-size:20px");
        str_fmt(declaration, sizeof(declaration), "%s:calc(1em / 10px)", property.name);
        apply(declaration); expect_computed(property.id, "2");
        apply("font-size:5px", &element, 1); apply(declaration, &element, 1);
        expect_computed(property.id, "0.5", 1);
        apply("font-size:7px", &element, 1);
        expect_computed(property.id, "0.7", 1);
        str_fmt(declaration, sizeof(declaration), "%s:inherit", property.name);
        apply(declaration, &element, 1);
        apply("font-size:30px"); expect_computed(property.id, "3", 1);
        const struct { const char* specified; const char* computed; } cases[] = {
            {"1.5", "1.5"}, {"calc(-2)", "0"}, {"calc(NaN)", "0"},
            {"calc(infinity)", "3.40282e+38"}, {"calc(-infinity)", "0"},
            {"1e999", "3.40282e+38"}
        };
        for (const auto& value : cases) {
            SCOPED_TRACE(value.specified);
            str_fmt(declaration, sizeof(declaration), "%s:%s", property.name, value.specified);
            apply(declaration, &element, 1); expect_computed(property.id, value.computed, 1);
        }
        str_fmt(declaration, sizeof(declaration), "%s:initial", property.name);
        apply(declaration, &element, 1); expect_computed(property.id, property.initial, 1);
        const char* invalid[] = {"-1", "2px", "25%", "calc(1em)", "auto"};
        for (const char* value : invalid) {
            SCOPED_TRACE(value);
            str_fmt(declaration, sizeof(declaration), "%s:%s", property.name, value);
            EXPECT_EQ(css_parse_declaration_text(declaration, strlen(declaration), pool), nullptr);
        }
        str_fmt(declaration, sizeof(declaration), "%s:calc(1em / 10px)", property.name);
        apply(declaration, &element, 1);
        size_t before_bytes = 0, before_count = 0;
        pool_get_stats(pool, &before_bytes, &before_count);
        for (unsigned read = 0; read < 128; read++) expect_computed(property.id, "0.7", 1);
        size_t after_bytes = 0, after_count = 0;
        pool_get_stats(pool, &after_bytes, &after_count);
        EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    }
}

TEST_F(MotionCascadeTest, FlexFactorComputedReadsDoNotRequireItemStorage) {
    apply("font-size:20px");
    apply("flex-grow:calc(1em / 10px)"); apply("flex-shrink:calc(1em / 5px)");
    expect_computed(CSS_PROPERTY_FLEX_GROW, "2");
    expect_computed(CSS_PROPERTY_FLEX_SHRINK, "4");
    apply("font-size:30px");
    expect_computed(CSS_PROPERTY_FLEX_GROW, "3");
    expect_computed(CSS_PROPERTY_FLEX_SHRINK, "6");
    apply("flex-grow:initial"); apply("flex-shrink:initial");
    expect_computed(CSS_PROPERTY_FLEX_GROW, "0");
    expect_computed(CSS_PROPERTY_FLEX_SHRINK, "1");
    float factor = -9.0f;
    ASSERT_TRUE(css_prop_compute_declared_flex_factor(&element, CSS_PROPERTY_FLEX_GROW, &factor));
    EXPECT_FLOAT_EQ(factor, 0.0f);
    ASSERT_TRUE(css_prop_compute_declared_flex_factor(&element, CSS_PROPERTY_FLEX_SHRINK, &factor));
    EXPECT_FLOAT_EQ(factor, 1.0f);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        ASSERT_TRUE(css_prop_compute_declared_flex_factor(&element, CSS_PROPERTY_FLEX_SHRINK, &factor));
        EXPECT_FLOAT_EQ(factor, 1.0f);
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    FlexItemProp cache = {};
    cache.flex_grow = .25f; cache.flex_shrink = .5f;
    element.set_parent_item_kind(DomElement::PARENT_ITEM_FLEX);
    element.fi = lam::view_prop(&cache);
    expect_computed(CSS_PROPERTY_FLEX_GROW, "0.25");
    expect_computed(CSS_PROPERTY_FLEX_SHRINK, "0.5");
    element.fi = nullptr;
    element.set_parent_item_kind(DomElement::PARENT_ITEM_NONE);
}

TEST_F(MotionCascadeTest, FlexShorthandMembersShareTypedComputationAndCascade) {
    const struct { const char* specified; const char* grow; const char* shrink; const char* basis; } cases[] = {
        {"2 1 0%", "2", "1", "0%"},
        {"calc(1em / 10px) calc(.5) 0%", "2", "0.5", "0%"},
        {"30px 2 1", "2", "1", "30px"},
        {"calc(1em + 10px) 2 1", "2", "1", "30px"},
        {"2", "2", "1", "0%"},
        {"2 1 0", "2", "1", "0px"},
        {"auto", "1", "1", "auto"}, {"none", "0", "0", "auto"},
        {"initial", "0", "1", "auto"},
        {"calc(-2) 1 0%", "0", "1", "0%"},
        {"var(--bad) 1 0%", "0", "1", "auto"}
    };
    for (const auto& item : cases) {
        SCOPED_TRACE(item.specified);
        element.specified_style = lam::shared(style_tree_create(pool));
        apply("font-size:20px"); apply("--bad:garbage");
        char declaration[160]; str_fmt(declaration, sizeof(declaration), "flex:%s", item.specified);
        apply(declaration);
        expect_computed(CSS_PROPERTY_FLEX_GROW, item.grow);
        expect_computed(CSS_PROPERTY_FLEX_SHRINK, item.shrink);
        expect_computed(CSS_PROPERTY_FLEX_BASIS, item.basis);
    }
    element.specified_style = lam::shared(style_tree_create(pool));
    apply("flex-grow:4!important"); apply("flex:2 1 0%");
    expect_computed(CSS_PROPERTY_FLEX_GROW, "4");
    apply("flex-shrink:3"); expect_computed(CSS_PROPERTY_FLEX_SHRINK, "3");
    apply("flex:5 2 10px"); expect_computed(CSS_PROPERTY_FLEX_SHRINK, "2");
    expect_computed(CSS_PROPERTY_FLEX_BASIS, "10px");
    const char* invalid[] = {"-1 1 0%", "2 0% 1", "2 1 3", "2 1 0%, 1", "none 2", "2 -1 0%"};
    for (const char* value : invalid) {
        SCOPED_TRACE(value);
        EXPECT_EQ(css_parse_property_value_declaration("flex", 4, value, strlen(value), pool), nullptr);
    }
    apply("flex:2");
    CssDeclaration* shorthand = style_tree_get_declaration(element.specified_style, CSS_PROPERTY_FLEX);
    ASSERT_NE(shorthand, nullptr);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        expect_computed(CSS_PROPERTY_FLEX_SHRINK, "1");
        // omitted basis follows interoperable browser percentages; explicit zero above stays a length.
        expect_computed(CSS_PROPERTY_FLEX_BASIS, "0%");
        const CssValue* basis = css_project_shorthand_longhand(pool, shorthand->value,
            CSS_PROPERTY_FLEX, CSS_PROPERTY_FLEX_BASIS);
        ASSERT_NE(basis, nullptr);
        EXPECT_EQ(basis->type, CSS_VALUE_TYPE_PERCENTAGE);
        EXPECT_EQ(css_project_shorthand_longhand(nullptr, shorthand->value,
            CSS_PROPERTY_FLEX, CSS_PROPERTY_FLEX_BASIS), basis);
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, MarkerImagesUseTheFinalReplacedBaseline) {
    ViewMarker marker = {};
    marker.node_type = DOM_NODE_ELEMENT; marker.view_type = RDT_VIEW_MARKER;
    marker.doc = lam::up(&doc);
    ImageSurface image = {};
    image.width = image.height = 2;
    MarkerProp prop = {};
    prop.loaded_image = lam::up(&image);
    marker.set_marker_prop(&prop);
    LayoutContext context = {};
    context.block.advance_y = 20.0f;
    context.block.line_height = 16.0f;
    context.block.strut_line_height = 16.0f;
    context.block.init_ascender = 12.0f; context.block.init_descender = 4.0f;
    context.line.max_ascender = 12.0f; context.line.max_descender = 4.0f;
    context.line.max_css_baseline_ascender = 14.0f;
    context.line.has_replaced_content = true;
    marker.height = 2.0f;
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned repeat = 0; repeat < 128; repeat++) {
        view_vertical_align(&context, &marker);
        EXPECT_FLOAT_EQ(marker.y, 32.0f);
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    context.line.max_ascender = 24.0f; marker.height = 24.0f;
    view_vertical_align(&context, &marker); EXPECT_FLOAT_EQ(marker.y, 20.0f);
    marker.y = 7.0f; prop.is_outside = true;
    view_vertical_align(&context, &marker); EXPECT_FLOAT_EQ(marker.y, 7.0f);
    prop.is_outside = false; prop.loaded_image = nullptr;
    view_vertical_align(&context, &marker); EXPECT_FLOAT_EQ(marker.y, 7.0f);
    prop.is_image_marker = true;
    view_vertical_align(&context, &marker); EXPECT_FLOAT_EQ(marker.y, 20.0f);
    marker.set_marker_prop(nullptr); marker.doc = nullptr;
}

TEST_F(MotionCascadeTest, PseudoNamesPreserveParserMatcherAndCascadeIdentity) {
    static_assert(PSEUDO_ELEMENT_MARKER == 6 && PSEUDO_ELEMENT_PLACEHOLDER == 7 &&
        PSEUDO_ELEMENT_BACKDROP == 8 && PSEUDO_ELEMENT_FILE_SELECTOR_BUTTON == 9,
        "published pseudo identities must remain stable");
    const struct { const char* selector; PseudoElementType expected; } cases[] = {
        {"li::MARKER", PSEUDO_ELEMENT_MARKER}, {"li:marker", PSEUDO_ELEMENT_NONE},
        {"li::before", PSEUDO_ELEMENT_BEFORE}, {"li:before", PSEUDO_ELEMENT_BEFORE},
        {"li::first-line", PSEUDO_ELEMENT_FIRST_LINE}, {"li:first-line", PSEUDO_ELEMENT_FIRST_LINE},
        {"input::-moz-placeholder", PSEUDO_ELEMENT_PLACEHOLDER},
        {"input:-moz-placeholder", PSEUDO_ELEMENT_PLACEHOLDER},
        {"input::-webkit-input-placeholder", PSEUDO_ELEMENT_PLACEHOLDER},
        {"input:-webkit-input-placeholder", PSEUDO_ELEMENT_NONE},
        {"dialog::backdrop", PSEUDO_ELEMENT_BACKDROP},
        {"input::file-selector-button", PSEUDO_ELEMENT_FILE_SELECTOR_BUTTON},
        {"p::footnote-call", PSEUDO_ELEMENT_FOOTNOTE_CALL},
        {"li::vendor-unknown", PSEUDO_ELEMENT_NONE}
    };
    for (const auto& item : cases) {
        SCOPED_TRACE(item.selector);
        size_t count = 0;
        CssToken* tokens = css_tokenize(item.selector, strlen(item.selector), pool, &count);
        ASSERT_NE(tokens, nullptr);
        ASSERT_LE(count, (size_t)INT_MAX);
        int position = 0;
        CssSelector* selector = css_parse_selector_with_combinators(tokens, &position, (int)count, pool);
        ASSERT_NE(selector, nullptr);
        EXPECT_EQ(selector_get_pseudo_element(selector), item.expected);
    }
}

TEST_F(MotionCascadeTest, MarkerComputedValuesUseTheirPseudoDeclarationsAndFonts) {
    apply("font-size:24px");
    element.set_pseudo_style(PSEUDO_STYLE_MARKER, style_tree_create(pool));
    apply("font-size:var(--marker-font,2em)", nullptr, PSEUDO_ELEMENT_MARKER);
    expect_computed(CSS_PROPERTY_FONT_SIZE, "48px", PSEUDO_ELEMENT_MARKER);
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--marker-font", "32px", nullptr));
    expect_computed(CSS_PROPERTY_FONT_SIZE, "32px", PSEUDO_ELEMENT_MARKER);
    apply("grid-template-columns:2em", nullptr, PSEUDO_ELEMENT_MARKER);
    expect_computed(CSS_PROPERTY_GRID_TEMPLATE_COLUMNS, "64px", PSEUDO_ELEMENT_MARKER);
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--marker-font", "48px", nullptr));
    expect_computed(CSS_PROPERTY_FONT_SIZE, "48px", PSEUDO_ELEMENT_MARKER);
    apply("font-size:initial", nullptr, PSEUDO_ELEMENT_MARKER);
    expect_computed(CSS_PROPERTY_FONT_SIZE, "16px", PSEUDO_ELEMENT_MARKER);
    apply("font-size:inherit", nullptr, PSEUDO_ELEMENT_MARKER);
    expect_computed(CSS_PROPERTY_FONT_SIZE, "24px", PSEUDO_ELEMENT_MARKER);
    apply("font-size:var(--marker-font,2em)", nullptr, PSEUDO_ELEMENT_MARKER);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        expect_computed(CSS_PROPERTY_FONT_SIZE, "48px", PSEUDO_ELEMENT_MARKER);
        expect_computed(CSS_PROPERTY_GRID_TEMPLATE_COLUMNS, "96px", PSEUDO_ELEMENT_MARKER);
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    EXPECT_TRUE(dom_element_clear_presentation_style(&element));
}

TEST_F(MotionCascadeTest, ImageRenderingComputedValuesShareCascadeAndDefaults) {
    expect_computed(CSS_PROPERTY_IMAGE_RENDERING, "auto");
    const char* keywords[] = {"auto", "smooth", "high-quality", "pixelated",
        "crisp-edges", "optimizespeed", "optimizequality"};
    for (const char* keyword : keywords) {
        SCOPED_TRACE(keyword);
        char text[96]; str_fmt(text, sizeof(text), "image-rendering:%s", keyword);
        apply(text);
        expect_computed(CSS_PROPERTY_IMAGE_RENDERING, keyword);
    }
    const char* invalid[] = {"garbage", "auto pixelated", "crisp-edges,auto", "1", "calc(1)"};
    for (const char* value : invalid) {
        SCOPED_TRACE(value);
        EXPECT_EQ(css_parse_property_value_declaration("image-rendering", 15,
            value, strlen(value), pool), nullptr);
    }
    // custom values need the DOM's variable index as well as the declaration tree.
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--sampling", "crisp-edges", nullptr));
    apply("image-rendering:var(--sampling)");
    expect_computed(CSS_PROPERTY_IMAGE_RENDERING, "crisp-edges");
    DomElement child = {};
    child.node_type = DOM_NODE_ELEMENT;
    child.set_synthetic(true); child.set_styles_resolved(true);
    child.parent = lam::up<DomNode>(&element); child.doc = lam::up(&doc);
    child.specified_style = lam::shared(style_tree_create(pool));
    auto expect_child = [&](const char* expected) {
        char value[96];
        ASSERT_TRUE(css_prop_serialize_computed(&child, CSS_PROPERTY_IMAGE_RENDERING,
            0, value, sizeof(value)));
        EXPECT_STREQ(value, expected);
    };
    apply("image-rendering:unset", &child); expect_child("crisp-edges");
    apply("image-rendering:initial", &child); expect_child("auto");
    apply("image-rendering:inherit", &child); expect_child("crisp-edges");
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--sampling", "pixelated", nullptr));
    expect_child("pixelated");
    ASSERT_TRUE(dom_element_set_presentation_style(&child, "--bad", "garbage", nullptr));
    apply("image-rendering:var(--bad)", &child);
    expect_child("pixelated");
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("image-rendering:inherit", &element, 1);
    expect_computed(CSS_PROPERTY_IMAGE_RENDERING, "pixelated", 1);
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--sampling", "crisp-edges", nullptr));
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        expect_child("crisp-edges");
        expect_computed(CSS_PROPERTY_IMAGE_RENDERING, "crisp-edges", 1);
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    EXPECT_TRUE(dom_element_clear_presentation_style(&child));
    EXPECT_TRUE(dom_element_clear_presentation_style(&element));
    child.parent = nullptr;
}

TEST_F(MotionCascadeTest, FlexBasisComputedSnapshotsPreserveDeclarationOwners) {
    apply("font-size:20px");
    const struct { const char* value; float computed; bool percent = false;
        bool content = false; bool stretch = false; float offset = 0.0f; } cases[] = {
        {"2em", 40.0f}, {"calc(25%)", 25.0f, true},
        {"auto", -1.0f}, {"content", -1.0f, false, true},
        {"stretch", -1.0f, false, false, true}, {"calc(-2px)", 0.0f},
        {"calc(-0px)", 0.0f}, {"initial", -1.0f},
        {"calc((100% - 176px)/5*4)", 80.0f, true, false, false, -140.8f},
        {"calc(120px - 10%)", -10.0f, true, false, false, 120.0f},
        {"calc(50% - 1em)", 50.0f, true, false, false, -20.0f}
    };
    CssFlexBasisValue basis = {};
    for (const auto& item : cases) {
        SCOPED_TRACE(item.value);
        char declaration[160]; str_fmt(declaration, sizeof(declaration), "flex-basis:%s", item.value);
        apply(declaration);
        ASSERT_TRUE(css_prop_compute_declared_flex_basis(&element, &basis));
        EXPECT_FLOAT_EQ(basis.value, item.computed);
        EXPECT_FLOAT_EQ(basis.offset, item.offset);
        EXPECT_EQ(basis.is_percent, item.percent);
        EXPECT_EQ(basis.is_content, item.content);
        EXPECT_EQ(basis.is_stretch, item.stretch);
        if (basis.value == 0.0f) EXPECT_FALSE(signbit(basis.value));
    }
    apply("--basis:garbage"); apply("flex-basis:var(--basis)");
    ASSERT_TRUE(css_prop_compute_declared_flex_basis(&element, &basis));
    EXPECT_FLOAT_EQ(basis.value, -1.0f);

    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    parent.set_synthetic(true); parent.set_styles_resolved(true);
    parent.doc = lam::up(&doc);
    parent.specified_style = lam::shared(style_tree_create(pool));
    GridItemProp grid = {};
    parent.set_parent_item_kind(DomElement::PARENT_ITEM_GRID);
    parent.gi = lam::view_prop(&grid);
    element.parent = lam::up<DomNode>(&parent); doc.root = lam::up(&parent);
    apply("font-size:30px", &parent); apply("flex:3 2 2em", &parent);
    apply("font-size:5px"); apply("flex:inherit");
    ASSERT_TRUE(css_prop_compute_declared_flex_basis(&element, &basis));
    EXPECT_FLOAT_EQ(basis.value, 60.0f); expect_computed(CSS_PROPERTY_FLEX_BASIS, "60px");
    apply("font-size:40px", &parent);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        ASSERT_TRUE(css_prop_compute_declared_flex_basis(&element, &basis));
        EXPECT_FLOAT_EQ(basis.value, 80.0f);
        expect_computed(CSS_PROPERTY_FLEX_BASIS, "80px");
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
    EXPECT_EQ(parent.parent_item_kind(), DomElement::PARENT_ITEM_GRID);
    EXPECT_EQ(parent.grid_item(), &grid); EXPECT_EQ(parent.flex_item(), nullptr);
    element.parent = nullptr; doc.root = lam::up(&element);
    parent.gi = nullptr; parent.set_parent_item_kind(DomElement::PARENT_ITEM_NONE);
}

TEST_F(MotionCascadeTest, OverflowClipMarginComputedValuesUseTheirDeclarationOwner) {
    apply("font-size:20px");
    auto expect = [&](const char* expected, DomElement* target = nullptr, int pseudo = 0) {
        char computed[160];
        ASSERT_TRUE(css_prop_serialize_computed(target ? target : &element,
            CSS_PROPERTY_OVERFLOW_CLIP_MARGIN, pseudo, computed, sizeof(computed)));
        EXPECT_STREQ(computed, expected);
    };
    expect("0px");
    const struct { const char* specified; const char* computed; } cases[] = {
        {"10px", "10px"}, {"content-box", "content-box"},
        {"content-box 0px", "content-box"}, {"10px content-box", "content-box 10px"},
        {"padding-box", "0px"}, {"padding-box 0px", "0px"}, {"-0px", "0px"},
        {"10px padding-box", "10px"}, {"border-box", "border-box"},
        {"border-box 0px", "border-box"}, {"10px border-box", "border-box 10px"},
        {"content-box calc(1em + 2px)", "content-box 22px"},
        {"padding-box -5px", "-5px"}
    };
    for (const auto& value : cases) {
        char declaration[192];
        str_fmt(declaration, sizeof(declaration), "overflow-clip-margin:%s", value.specified);
        apply(declaration); expect(value.computed);
    }
    apply("overflow-clip-margin:content-box 2em");
    DomElement child = {};
    child.node_type = DOM_NODE_ELEMENT;
    child.set_synthetic(true); child.set_styles_resolved(true);
    child.parent = lam::up(static_cast<DomNode*>(&element)); child.doc = lam::up(&doc);
    child.specified_style = lam::shared(style_tree_create(pool));
    apply("font-size:5px", &child);
    apply("overflow-clip-margin:inherit", &child);
    expect("content-box 40px", &child);
    element.set_pseudo_style(PSEUDO_STYLE_BEFORE, style_tree_create(pool));
    apply("font-size:7px", &element, 1);
    apply("overflow-clip-margin:border-box 2em", &element, 1);
    expect("border-box 14px", &element, 1);
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (unsigned read = 0; read < 128; read++) {
        expect("content-box 40px", &child);
        expect("border-box 14px", &element, 1);
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes); EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, IntrinsicMeasurementsSharePhysicalLogicalCascadeAndComputedInheritance) {
    element.view_type = RDT_VIEW_BLOCK;
    element.display = {CSS_VALUE_BLOCK, CSS_VALUE_FLOW};
    BlockProp block = BLOCK_PROP_DEFAULT;
    TestBlockContainment containment(block);
    containment.value.contain_size = true;
    element.blk = lam::view_prop(&block);
    LayoutContext context = {};
    context.pool = lam::up(pool); context.doc = lam::up(&doc);
    context.view = lam::up(static_cast<View*>(&element));
    unsigned order = 0;
    auto declare = [&](const char* text) {
        CssDeclaration* declaration = css_parse_declaration_text(text, strlen(text), pool);
        EXPECT_NE(declaration, nullptr);
        if (declaration) {
            declaration->specificity.important = declaration->important;
            declaration->source_order = ++order;
            EXPECT_NE(style_tree_apply_declaration(element.specified_style, declaration), nullptr);
        }
    };
    declare("contain-intrinsic-width:80px!important");
    declare("contain-intrinsic-size:30px 20px");
    declare("contain-intrinsic-inline-size:60px");
    float width = -1.0f, height = -1.0f;
    ASSERT_TRUE(layout_resolve_contain_intrinsic_size(&context, &element, &width, &height));
    EXPECT_FLOAT_EQ(width, 80.0f); EXPECT_FLOAT_EQ(height, 20.0f);
    declare("writing-mode:vertical-rl");
    ASSERT_TRUE(layout_resolve_contain_intrinsic_size(&context, &element, &width, &height));
    EXPECT_FLOAT_EQ(width, 80.0f); EXPECT_FLOAT_EQ(height, 60.0f);
    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    BlockProp inherited = BLOCK_PROP_DEFAULT;
    TestBlockContainment inherited_containment(inherited);
    inherited_containment.value.contain_intrinsic_width = 36.0f;
    inherited_containment.value.contain_intrinsic_height = 48.0f;
    parent.blk = lam::view_prop(&inherited);
    element.parent = lam::up(static_cast<DomNode*>(&parent));
    declare("contain-intrinsic-size:inherit!important");
    ASSERT_TRUE(layout_resolve_contain_intrinsic_size(&context, &element, &width, &height));
    EXPECT_FLOAT_EQ(width, 36.0f); EXPECT_FLOAT_EQ(height, 48.0f);
    declare("contain-intrinsic-size:initial!important");
    EXPECT_FALSE(layout_resolve_contain_intrinsic_size(&context, &element, &width, &height));
    EXPECT_FLOAT_EQ(width, -1.0f); EXPECT_FLOAT_EQ(height, -1.0f);
    element.blk = nullptr; element.parent = nullptr;
}

TEST_F(MotionCascadeTest, RememberedContainmentSizesBelongToCommittedSelectedViews) {
    ViewTree first = {}, second = {};
    first.prop_pool = second.prop_pool = lam::own(pool);
    struct Cleanup {
        ViewTree* first; ViewTree* second;
        ~Cleanup() {
            layout_content_visibility_destroy(first);
            layout_content_visibility_destroy(second);
        }
    } cleanup = {&first, &second};
    LayoutContext context = {};
    context.doc = lam::up(&doc);
    context.selected_view_tree = lam::up(&first);
    context.run_mode = radiant::RunMode::PerformLayout;
    element.view_type = RDT_VIEW_BLOCK;
    BlockProp properties = BLOCK_PROP_DEFAULT;
    TestBlockContainment containment(properties);
    containment.value.content_visibility = CSS_VALUE_AUTO;
    containment.value.contain_intrinsic_width_auto = containment.value.contain_intrinsic_height_auto = true;
    element.blk = lam::view_prop(&properties);
    element.width = 80.0f; element.height = 120.0f;
    ViewBlock* block = lam::view_require_block(&element);
    float size = 0.0f;
    layout_store_last_remembered_size(&context, block);
    EXPECT_FALSE(layout_get_last_remembered_size(&context, &element, true, &size));
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, false, &size));
    EXPECT_FLOAT_EQ(size, 120.0f);

    context.selected_view_tree = lam::up(&second);
    EXPECT_FALSE(layout_get_last_remembered_size(&context, &element, false, &size));
    element.width = 140.0f; element.height = 60.0f;
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, false, &size));
    EXPECT_FLOAT_EQ(size, 60.0f);
    context.selected_view_tree = lam::up(&first);
    containment.value.content_visibility_skipped = true;
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, false, &size));
    EXPECT_FLOAT_EQ(size, 120.0f);
    containment.value.content_visibility_skipped = false;
    DomElement ancestor = {};
    BlockProp ancestor_properties = BLOCK_PROP_DEFAULT;
    TestBlockContainment ancestor_containment(ancestor_properties);
    ancestor_containment.value.content_visibility_skipped = true;
    ancestor.blk = lam::view_prop(&ancestor_properties);
    ancestor.view_type = RDT_VIEW_BLOCK;
    ancestor.node_type = DOM_NODE_ELEMENT;
    DomNode* previous_parent = element.parent;
    element.parent = lam::up(static_cast<DomNode*>(&ancestor));
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, false, &size));
    EXPECT_FLOAT_EQ(size, 120.0f);
    element.parent = lam::up(previous_parent);
    context.css_query_probe = true;
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, true, &size));
    EXPECT_FLOAT_EQ(size, 80.0f);
    context.css_query_probe = false;
    containment.value.content_visibility = CSS_VALUE_VISIBLE;
    layout_store_last_remembered_size(&context, block);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, false, &size));
    EXPECT_FLOAT_EQ(size, 120.0f);
    containment.value.contain_size = true;
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, false, &size));
    EXPECT_FLOAT_EQ(size, 60.0f);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, true, &size));
    EXPECT_FLOAT_EQ(size, 140.0f);
    // CSSWG #7807 freezes this size only while skipped, even under explicit containment.
    containment.value.content_visibility_skipped = true;
    element.height = 75.0f;
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, false, &size));
    EXPECT_FLOAT_EQ(size, 60.0f);
    containment.value.content_visibility_skipped = false;
    containment.value.contain_size = false;
    containment.value.contain_intrinsic_height_auto = false;
    layout_store_last_remembered_size(&context, block, true);
    ASSERT_TRUE(layout_get_last_remembered_size(&context, &element, true, &size));
    EXPECT_FLOAT_EQ(size, 140.0f);
    // losing auto clears only that axis, including while the box is skipped.
    EXPECT_FALSE(layout_get_last_remembered_size(&context, &element, false, &size));
    containment.value.content_visibility_skipped = true;
    containment.value.contain_intrinsic_width_auto = false;
    layout_store_last_remembered_size(&context, block, true);
    EXPECT_FALSE(layout_get_last_remembered_size(&context, &element, true, &size));
    element.blk = nullptr;
}

TEST_F(MotionCascadeTest, ComputedValuesPreserveLongDeclarationsAndRejectShortBuffers) {
    StrBuf* names = strbuf_new();
    ASSERT_NE(names, nullptr);
    struct Cleanup {StrBuf* names; ~Cleanup() {strbuf_free(names);}} cleanup = {names};
    for (int index = 0; index < 120; index++) {
        if (index) strbuf_append_str(names, ", ");
        strbuf_append_format(names, "animation%d", index);
    }
    CssDeclaration* declaration = css_parse_property_declaration("animation-name", 14,
        names->str, names->length, pool);
    ASSERT_NE(declaration, nullptr);
    ASSERT_NE(style_tree_apply_declaration(element.specified_style, declaration), nullptr);
    Pool* result_pool = pool_create();
    ASSERT_NE(result_pool, nullptr);
    struct ResultOwner {Pool* pool; ~ResultOwner() {pool_destroy(pool);}} result_owner = {result_pool};
    String* value = css_prop_serialize_computed_value(result_pool, &element,
        CSS_PROPERTY_ANIMATION_NAME, 0);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(value->len, names->length);
    EXPECT_STREQ(value->chars, names->str);

    char short_buffer[32];
    // bounded native reads must report failure rather than return valid-looking truncated CSS.
    EXPECT_FALSE(css_prop_serialize_computed(&element, CSS_PROPERTY_ANIMATION_NAME,
        0, short_buffer, sizeof(short_buffer)));
    EXPECT_STREQ(short_buffer, "");

    FontProp font = FONT_PROP_DEFAULT;
    font.family = lam::up(names->str);
    element.font = lam::view_prop(&font);
    value = css_prop_serialize_computed_value(result_pool, &element, CSS_PROPERTY_FONT_FAMILY, 0);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(value->len, names->length);
    EXPECT_STREQ(value->chars, names->str);
    element.font = nullptr;

    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(pool, &before_bytes, &before_count);
    for (int read = 0; read < 100; read++) {
        char complete_buffer[4096];
        ASSERT_TRUE(css_prop_serialize_computed(&element, CSS_PROPERTY_ANIMATION_NAME,
            0, complete_buffer, sizeof(complete_buffer)));
        EXPECT_STREQ(complete_buffer, names->str);
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(pool, &after_bytes, &after_count);
    EXPECT_EQ(after_bytes, before_bytes);
    EXPECT_EQ(after_count, before_count);
}

TEST_F(MotionCascadeTest, ScrollKeepsSelectorCacheValidButHoverInvalidatesIt) {
    ASSERT_NE(state_store_create(&doc), nullptr);
    DocState* state = doc.state;
    ScrollPane pane = {};
    pane.v_max_scroll = 200.0f;
    uint64_t content = doc_state_content_version(state);
    uint64_t selectors = doc_state_selector_version(state);
    scroll_state_set_position_for_view(state, static_cast<View*>(&element), &pane, 0.0f, 50.0f, false);
    EXPECT_GT(doc_state_content_version(state), content);
    EXPECT_EQ(doc_state_selector_version(state), selectors);
    doc_state_request_repaint(state);
    EXPECT_EQ(doc_state_selector_version(state), selectors);
    doc_state_set_hover_target(state, static_cast<View*>(&element));
    EXPECT_GT(doc_state_selector_version(state), selectors);
    state_store_destroy(&doc);
}

TEST_F(MotionCascadeTest, PresentationCustomPropertiesReplaceRetainCascadeAndClear) {
    ASSERT_EQ(dom_element_apply_inline_style(&element, "--height:20px;--light:0.5"), 2);
    bool changed = false;
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--height", "40px", &changed));
    EXPECT_TRUE(changed);
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--height", "40px", &changed));
    EXPECT_FALSE(changed);
    DomElement child = {};
    child.node_type = DOM_NODE_ELEMENT;
    child.parent = lam::up(static_cast<DomNode*>(&element));
    DomElement* owner = nullptr;
    const CssValue* value = dom_element_lookup_custom_property(&child, "--height", &owner);
    ASSERT_NE(value, nullptr);
    EXPECT_EQ(owner, &element);
    EXPECT_FLOAT_EQ(value->data.length.value, 40.0f);
    for (unsigned i = 0; i < 200; i++) {
        ASSERT_TRUE(dom_element_set_presentation_style(&element, "--height", i % 2 ? "41px" : "40px", &changed));
    }
    unsigned count = 0;
    for (CssCustomProp* prop = element.css_variables(); prop; prop = prop->next) count++;
    EXPECT_EQ(count, 3u);
    dom_element_clear_cascaded_styles(&element);
    value = dom_element_lookup_custom_property(&child, "--height", &owner);
    ASSERT_NE(value, nullptr);
    EXPECT_FLOAT_EQ(value->data.length.value, 41.0f);
    ASSERT_EQ(dom_element_apply_inline_style(&element, "--height:80px!important"), 1);
    value = dom_element_lookup_custom_property(&child, "--height", &owner);
    ASSERT_NE(value, nullptr);
    EXPECT_FLOAT_EQ(value->data.length.value, 80.0f);
    EXPECT_FALSE(dom_element_set_presentation_style(&element, "--height", "]", &changed));
    EXPECT_TRUE(dom_element_clear_presentation_style(&element));
    value = dom_element_lookup_custom_property(&child, "--height", &owner);
    ASSERT_NE(value, nullptr);
    EXPECT_FLOAT_EQ(value->data.length.value, 80.0f);
    EXPECT_FALSE(dom_element_clear_presentation_style(&element));
}

TEST_F(MotionCascadeTest, AnimationShorthandProjectsWinningLonghands) {
    const char* declarations[] = {
        "animation-duration: 9s", "animation: fade 2s linear -1s 1.5 alternate both paused, grow 4s",
        "animation-duration: 3000ms, 5s"
    };
    for (const char* text : declarations) apply(text);
    const CssPropertyCode properties[] = {CSS_PROPERTY_ANIMATION_NAME, CSS_PROPERTY_ANIMATION_DURATION,
        CSS_PROPERTY_ANIMATION_DELAY, CSS_PROPERTY_ANIMATION_ITERATION_COUNT,
        CSS_PROPERTY_ANIMATION_DIRECTION, CSS_PROPERTY_ANIMATION_FILL_MODE, CSS_PROPERTY_ANIMATION_PLAY_STATE};
    const char* expected[] = {"fade, grow", "3s, 5s", "-1s, 0s", "1.5, 1", "alternate, normal", "both, none", "paused, running"};
    for (unsigned i = 0; i < sizeof(properties) / sizeof(*properties); i++) {
        char value[128];
        ASSERT_TRUE(css_prop_serialize_computed(&element, properties[i], 0, value, sizeof(value)));
        EXPECT_STREQ(value, expected[i]);
    }
    apply("animation: 1s linear Ease");
    char name[64];
    ASSERT_TRUE(css_prop_serialize_computed(&element, CSS_PROPERTY_ANIMATION_NAME, 0, name, sizeof(name)));
    EXPECT_STREQ(name, "Ease");
    apply("animation-name: EASE, Red, BLOCK");
    ASSERT_TRUE(css_prop_serialize_computed(&element, CSS_PROPERTY_ANIMATION_NAME, 0, name, sizeof(name)));
    EXPECT_STREQ(name, "EASE, Red, BLOCK");
}

TEST_F(MotionCascadeTest, CalculatedMotionTimesUseTypedSecondsAndPropertyRanges) {
    const CssPropertyCode properties[] = {CSS_PROPERTY_ANIMATION_DURATION,
        CSS_PROPERTY_TRANSITION_DURATION, CSS_PROPERTY_ANIMATION_DELAY,
        CSS_PROPERTY_TRANSITION_DELAY};
    const char* names[] = {"animation-duration", "transition-duration",
        "animation-delay", "transition-delay"};
    const char* values[] = {"250ms", "calc(1s + 500ms)", "calc(2 * 750ms)",
        "min(2s, 3000ms)", "calc(1s - 1500ms)"};
    for (unsigned p = 0; p < 4; p++) {
        for (unsigned v = 0; v < 5; v++) {
            StrBuf* declaration = strbuf_new();
            strbuf_append_format(declaration, "%s:%s", names[p], values[v]);
            apply(declaration->str);
            strbuf_free(declaration);
            const char* expected[] = {"0.25s", "1.5s", "1.5s", "2s", p < 2 ? "0s" : "-0.5s"};
            expect_computed(properties[p], expected[v]);
        }
        StrBuf* invalid = strbuf_new();
        strbuf_append_format(invalid, "%s:-1s", names[p]);
        CssDeclaration* parsed = css_parse_declaration_text(invalid->str, invalid->length, pool);
        EXPECT_EQ(parsed != nullptr, p >= 2);
        strbuf_reset(invalid);
        strbuf_append_format(invalid, "%s:calc(1px + 2px)", names[p]);
        EXPECT_EQ(css_parse_declaration_text(invalid->str, invalid->length, pool), nullptr);
        strbuf_free(invalid);
    }
    bool changed = false;
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--time", "750ms", &changed));
    apply("animation-duration:calc(var(--time) * 2)");
    apply("transition-delay:calc(var(--time) - 1s)");
    expect_computed(CSS_PROPERTY_ANIMATION_DURATION, "1.5s");
    expect_computed(CSS_PROPERTY_TRANSITION_DELAY, "-0.25s");
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--time", "2s", &changed));
    expect_computed(CSS_PROPERTY_ANIMATION_DURATION, "4s");
    expect_computed(CSS_PROPERTY_TRANSITION_DELAY, "1s");
    ASSERT_TRUE(dom_element_set_presentation_style(&element, "--time", "2px", &changed));
    expect_computed(CSS_PROPERTY_ANIMATION_DURATION, "0s");
    expect_computed(CSS_PROPERTY_TRANSITION_DELAY, "0s");
    apply("animation:fade calc(2s - 3s) linear calc(250ms - 1s)");
    expect_computed(CSS_PROPERTY_ANIMATION_DURATION, "0s");
    expect_computed(CSS_PROPERTY_ANIMATION_DELAY, "-0.75s");
    apply("transition:opacity calc(500ms * 3) linear calc(-1s / 2)");
    expect_computed(CSS_PROPERTY_TRANSITION_DURATION, "1.5s");
    expect_computed(CSS_PROPERTY_TRANSITION_DELAY, "-0.5s");
}

TEST(CssPropTable, BorderColorCssomReadsLiveDeclarationsWithoutCommittingGeometry) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    ASSERT_TRUE(css_property_system_init(pool));
    Input* input = Input::create(pool);
    DomDocument* doc = input ? dom_document_create(input) : nullptr;
    ASSERT_NE(doc, nullptr);
    DomElement* element = DomElement::create(doc, "div", nullptr);
    ASSERT_NE(element, nullptr);
    doc->root = lam::up(element);
    element->set_styles_resolved(true);
    doc->js.mutation_count = 1;
    const char* declarations[] = {"border-color:red", "border-color:red green",
        "border-color:red green blue", "border-color:red green blue white", "color:currentColor;border-color:currentColor"};
    const char* expected[] = {"rgb(255, 0, 0)", "rgb(255, 0, 0) rgb(0, 128, 0)",
        "rgb(255, 0, 0) rgb(0, 128, 0) rgb(0, 0, 255)",
        "rgb(255, 0, 0) rgb(0, 128, 0) rgb(0, 0, 255) rgb(255, 255, 255)", "rgb(0, 0, 0)"};
    for (unsigned i = 0; i < sizeof(declarations) / sizeof(*declarations); i++) {
        SCOPED_TRACE(declarations[i]);
        ASSERT_TRUE(element->set_attribute("style", declarations[i]));
        char value[256];
        ASSERT_TRUE(css_prop_serialize_computed(element, CSS_PROPERTY_BORDER_COLOR, 0,
            value, sizeof(value)));
        EXPECT_STREQ(value, expected[i]);
    }
    char small[4];
    EXPECT_FALSE(css_prop_serialize_computed(element, CSS_PROPERTY_BORDER_COLOR, 0,
        small, sizeof(small)));
    EXPECT_EQ(doc->js.mutation_count, 1);
    dom_document_destroy(doc);
    css_property_system_cleanup();
    pool_destroy(pool);
}

TEST_F(MotionCascadeTest, CornerCssomRetainsComputedValuesAfterPaintConstraints) {
    BoundaryProp boundary = {};
    BorderProp border = {};
    CornerExpressions original = {};
    element.bound = lam::view_prop(&boundary);
    boundary.border = lam::own(&border);
    for (unsigned corner = 0; corner < 4; corner++) {
        original.computed.horizontal[corner] = 80.0f;
        original.computed.vertical[corner] = 50.0f;
        original.computed.vertical_percent[corner] = true;
    }
    border.radius = original.computed;
    border.radius.expressions = lam::up(&original);
    const CssPropAccessor* shorthand = css_prop_accessor(CSS_PROPERTY_BORDER_RADIUS);
    ASSERT_NE(shorthand, nullptr);
    StringBuf* value = stringbuf_new(pool);
    ASSERT_NE(value, nullptr);
    for (unsigned paint = 0; paint < 3; paint++) {
        resolve_border_radius_percentages(&border.radius, 100.0f, 40.0f);
        constrain_corner_radii(&border.radius, 100.0f, 40.0f);
        EXPECT_FLOAT_EQ(border.radius.top_left, 50.0f);
        ASSERT_TRUE(shorthand->serialize(shorthand, &element, 0, value));
        EXPECT_STREQ(value->str->chars, "80px / 50%");
    }
    // the bounded public projection retains its failure contract after callbacks become growable.
    apply("border-radius:80px / 50%");
    char small[4] = {};
    EXPECT_FALSE(css_prop_serialize_computed(&element, CSS_PROPERTY_BORDER_RADIUS, 0, small, sizeof(small)));
    element.bound = nullptr;
}

TEST_F(MotionCascadeTest, CornerCssomCompressesBothAxesAndMapsLogicalCorners) {
    BoundaryProp boundary = {};
    BorderProp border = {};
    element.bound = lam::view_prop(&boundary);
    boundary.border = lam::own(&border);
    const float values[] = {10.0f,20.0f,30.0f,20.0f};
    for (unsigned corner = 0; corner < 4; corner++) {
        border.radius.horizontal[corner] = values[corner];
        border.radius.vertical[corner] = values[corner];
    }
    const CssPropertyCode properties[] = {CSS_PROPERTY_BORDER_RADIUS,
        CSS_PROPERTY_BORDER_TOP_RIGHT_RADIUS, CSS_PROPERTY_BORDER_START_START_RADIUS};
    const char* expected[] = {"10px 20px 30px","20px","20px"};
    apply("direction:rtl");
    for (unsigned i = 0; i < 3; i++) {
        const CssPropAccessor* accessor = css_prop_accessor(properties[i]);
        ASSERT_NE(accessor, nullptr);
        StringBuf* value = stringbuf_new(pool);
        ASSERT_NE(value, nullptr);
        ASSERT_TRUE(accessor->serialize(accessor, &element, 0, value));
        EXPECT_STREQ(value->str->chars, expected[i]);
    }
    element.bound = nullptr;
}

TEST_F(MotionCascadeTest, TransitionListsCycleAndLastPropertyEntryWinsBeyondEight) {
    apply("transition-duration: 9s");
    apply("transition: opacity 2s linear -1s, width 4s ease-in");
    apply("transition-property: first, second, third, fourth, fifth, sixth, seventh, eighth, opacity, width");
    apply("transition-duration: 3000ms, 5s");
    char serialized[128];
    ASSERT_TRUE(css_prop_serialize_computed(&element, CSS_PROPERTY_TRANSITION_DURATION, 0,
        serialized, sizeof(serialized)));
    EXPECT_STREQ(serialized, "3s, 5s");
    CssTransitionList list;
    CssTransitionProp config;
    css_transition_resolve_config(&element, pool, &list);
    ASSERT_TRUE(css_transition_select_config(&list, CSS_PROPERTY_OPACITY, &config));
    EXPECT_FLOAT_EQ(config.duration, 3.0f);
    EXPECT_FLOAT_EQ(config.delay, -1.0f);
    EXPECT_EQ(config.timing.type, TIMING_LINEAR);
    ASSERT_TRUE(css_transition_select_config(&list, CSS_PROPERTY_WIDTH, &config));
    EXPECT_FLOAT_EQ(config.duration, 5.0f);
    EXPECT_FLOAT_EQ(config.delay, 0.0f);
    apply("transition-property: all, opacity");
    css_transition_resolve_config(&element, pool, &list);
    ASSERT_TRUE(css_transition_select_config(&list, CSS_PROPERTY_OPACITY, &config));
    EXPECT_FLOAT_EQ(config.duration, 5.0f);
    apply("transition: none");
    css_transition_resolve_config(&element, pool, &list);
    EXPECT_FALSE(css_transition_select_config(&list, CSS_PROPERTY_OPACITY, &config));
}

TEST(CssPropTable, VisibilityUsesRenderEnumNames) {
    DomDocument doc = {};
    DomElement element = {};
    element.node_type = DOM_NODE_ELEMENT;
    element.set_synthetic(true);
    InlineProp in_line = INLINE_PROP_DEFAULT;
    element.doc = lam::up(&doc);
    element.in_line = lam::view_ref(&in_line);
    element.set_styles_resolved(true);
    doc.root = lam::up(&element);

    struct VisibilityCase {
        Visibility value;
        const char* expected;
    } cases[] = {
        {VIS_VISIBLE, "visible"},
        {VIS_HIDDEN, "hidden"},
        {VIS_COLLAPSE, "collapse"},
    };

    for (const VisibilityCase& test_case : cases) {
        in_line.visibility = test_case.value;
        char value[32];
        ASSERT_TRUE(css_prop_serialize_computed(
            &element, CSS_PROPERTY_VISIBILITY, 0, value, sizeof(value)));
        EXPECT_STREQ(value, test_case.expected);
    }
}

TEST(DomSelectorRows, RepeatedQueriesLeaveDocumentPoolUnchanged) {
    Runtime runtime = {};
    runtime_init(&runtime);
    struct Cleanup {
        Runtime* runtime;
        Pool* pool = nullptr;
        DomDocument* document = nullptr;
        ~Cleanup() {
            dom_set_document(nullptr);
            runtime_cleanup(runtime);
            if (document) dom_document_destroy(document);
            if (pool) pool_destroy(pool);
        }
    } cleanup = {&runtime};
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "null;", 5,
        "selector-rows.js", nullptr)));
    cleanup.pool = pool_create();
    ASSERT_NE(cleanup.pool, nullptr);
    Input* input = Input::create(cleanup.pool);
    ASSERT_NE(input, nullptr);
    cleanup.document = dom_document_create(input);
    ASSERT_NE(cleanup.document, nullptr);
    DomElement* root = DomElement::create(cleanup.document, "html", nullptr);
    ASSERT_NE(root, nullptr);
    cleanup.document->root = lam::up(root);
    dom_set_document(cleanup.document);
    auto* child = (DomElement*)dom_create_backed_element_bridge(cleanup.document, "div");
    ASSERT_NE(child, nullptr);
    ASSERT_TRUE(child->set_attribute("class", "probe"));
    ASSERT_TRUE(static_cast<DomNode*>(root)->append_child(child));

    RootFrame roots(4);
    Rooted<Item> root_item(roots, dom_wrap_element(root));
    Rooted<Item> child_item(roots, dom_wrap_element(child));
    Rooted<Item> list(roots, js_name_item("html > .probe, .missing"));
    Rooted<Item> found(roots, ItemNull);
    auto query_all_rows = [&]() {
        found.set(dom_core_query_selector(root_item.get(), list.get()));
        EXPECT_EQ(dom_unwrap_element(found.get()), (void*)child);
        found.set(dom_core_query_selector_all(root_item.get(), list.get()));
        EXPECT_NE(get_type_id(found.get()), LMD_TYPE_NULL);
        EXPECT_EQ(dom_core_matches(child_item.get(), list.get()).item, ITEM_TRUE);
        found.set(dom_core_closest(child_item.get(), list.get()));
        EXPECT_EQ(dom_unwrap_element(found.get()), (void*)child);
    };
    // selectors and matchers are per-call; repeated rows must not grow the document
    query_all_rows();
    PoolStats warm = {};
    pool_get_detailed_stats(cleanup.document->document_pool, &warm);
    for (int i = 0; i < 64; i++) query_all_rows();
    PoolStats repeated = {};
    pool_get_detailed_stats(cleanup.document->document_pool, &repeated);
    EXPECT_EQ(repeated.live_bytes, warm.live_bytes);
}

TEST(SelectorMatcherLifetime, DestroyReturnsTheMatcherBlockToItsPool) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    PoolStats before = {};
    pool_get_detailed_stats(pool, &before);
    for (int i = 0; i < 32; i++) selector_matcher_destroy(selector_matcher_create(pool));
    PoolStats after = {};
    pool_get_detailed_stats(pool, &after);
    EXPECT_EQ(after.live_bytes, before.live_bytes);
    pool_destroy(pool);
}

// Helper: set up a stylesheet with one @keyframes rule on a doc
static void setup_keyframes_sheet(DomDocument* doc, CssStylesheet* sheet,
                                   CssRule* rule, CssRule** rule_ptr,
                                   CssStylesheet** sheet_ptr,
                                   const char* content) {
    memset(sheet, 0, sizeof(*sheet));
    sheet->pool = doc->document_pool;
    sheet->disabled = false;

    memset(rule, 0, sizeof(*rule));
    rule->type = CSS_RULE_KEYFRAMES;
    rule->data.generic_rule.name = "keyframes";
    rule->data.generic_rule.content = content;

    *rule_ptr = rule;
    sheet->rules = rule_ptr;
    sheet->rule_count = 1;

    *sheet_ptr = sheet;
    doc->stylesheets = lam::own_arr(sheet_ptr);
    doc->stylesheet_count = 1;
}

TEST_F(MotionCascadeTest, ExtendingExpiredDurationResumesTheRetainedTimeline) {
    CssStylesheet sheet;
    CssRule rule;
    CssRule* rule_ptr;
    CssStylesheet* sheet_ptr;
    setup_keyframes_sheet(&doc, &sheet, &rule, &rule_ptr, &sheet_ptr,
        "fade { from { opacity: 0; } to { opacity: 1; } }");
    InlineProp in_line = INLINE_PROP_DEFAULT;
    element.in_line = lam::view_ref(&in_line);
    DocState state = {};
    state.animation_scheduler = animation_scheduler_create(pool);
    doc.state = lam::up(&state);
    UiContext ui = {};
    ui.document = lam::up(&doc);
    LayoutContext context = {};
    context.pool = lam::up(pool);
    context.ui_context = lam::up(&ui);
    apply("animation: fade 1s linear forwards");
    css_animation_resolve(&element, &context);
    AnimationInstance* instance = state.animation_scheduler->first;
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(state.animation_scheduler, 2.0, nullptr);
    ASSERT_EQ(instance->play_state, ANIM_PLAY_FINISHED);
    apply("animation-duration: 4s");
    css_animation_resolve(&element, &context);
    EXPECT_EQ(state.animation_scheduler->first, instance);
    EXPECT_EQ(instance->play_state, ANIM_PLAY_RUNNING);
    EXPECT_DOUBLE_EQ(instance->start_time, 0.0);
    EXPECT_TRUE(state.animation_scheduler->has_active_animations);
    EXPECT_FLOAT_EQ(in_line.opacity, 0.5f);
    animation_scheduler_tick(state.animation_scheduler, 3.0, nullptr);
    EXPECT_FLOAT_EQ(in_line.opacity, 0.75f);
    animation_scheduler_destroy(state.animation_scheduler);
    doc.state = nullptr;
}

TEST_F(MotionCascadeTest, RepeatedResolveDoesNotGrowRetainedLayoutPool) {
    CssStylesheet sheet;
    CssRule rule;
    CssRule* rule_ptr;
    CssStylesheet* sheet_ptr;
    setup_keyframes_sheet(&doc, &sheet, &rule, &rule_ptr, &sheet_ptr,
        "fade { from { opacity: 0; } to { opacity: 1; } }");
    InlineProp in_line = INLINE_PROP_DEFAULT;
    element.in_line = lam::view_ref(&in_line);
    DocState state = {};
    state.animation_scheduler = animation_scheduler_create(pool);
    doc.state = lam::up(&state);
    UiContext ui = {};
    ui.document = lam::up(&doc);
    // the layout pool is the view tree's retained prop pool in real passes
    Pool* view_pool = pool_create();
    ASSERT_NE(view_pool, nullptr);
    LayoutContext context = {};
    context.pool = lam::up(view_pool);
    context.ui_context = lam::up(&ui);

    // unanimated elements still compute animation-name, so both shapes resolve a list
    const char* styles[] = {"animation-name: none", "animation: fade 1s linear forwards"};
    for (const char* style : styles) {
        apply(style);
        css_animation_resolve(&element, &context);
        PoolStats warm = {};
        pool_get_detailed_stats(view_pool, &warm);
        for (int i = 0; i < 128; i++) css_animation_resolve(&element, &context);
        PoolStats repeated = {};
        pool_get_detailed_stats(view_pool, &repeated);
        EXPECT_EQ(repeated.live_bytes, warm.live_bytes) << style;
    }
    EXPECT_NE(state.animation_scheduler->first, nullptr);
    animation_scheduler_destroy(state.animation_scheduler);
    doc.state = nullptr;
    pool_destroy(view_pool);
}

// ============================================================================
// Float Interpolation Tests
// ============================================================================

TEST(CssInterpolation, FloatLerp) {
    EXPECT_FLOAT_EQ(css_interpolate_float(0.0f, 1.0f, 0.0f), 0.0f);
    EXPECT_FLOAT_EQ(css_interpolate_float(0.0f, 1.0f, 1.0f), 1.0f);
    EXPECT_FLOAT_EQ(css_interpolate_float(0.0f, 1.0f, 0.5f), 0.5f);
    EXPECT_FLOAT_EQ(css_interpolate_float(0.0f, 1.0f, 0.25f), 0.25f);
    EXPECT_FLOAT_EQ(css_interpolate_float(10.0f, 20.0f, 0.3f), 13.0f);
}

TEST(CssInterpolation, FloatNegative) {
    EXPECT_FLOAT_EQ(css_interpolate_float(-10.0f, 10.0f, 0.5f), 0.0f);
    EXPECT_FLOAT_EQ(css_interpolate_float(-10.0f, 10.0f, 0.0f), -10.0f);
    EXPECT_FLOAT_EQ(css_interpolate_float(-10.0f, 10.0f, 1.0f), 10.0f);
}

TEST(CssTransform, Translate3dPercentagesUseTransformReferenceBox) {
    TransformFunction translate = {};
    translate.type = TRANSFORM_TRANSLATE3D;
    translate.translate_x_percent = 25.0f;
    translate.translate_y_percent = 100.0f;
    translate.params.translate3d.z = 12.0f;

    RdtMatrix matrix = radiant::compute_transform_matrix(
        &translate, 400.0f, 83.6f, 0.0f, 0.0f);

    EXPECT_FLOAT_EQ(matrix.e13, 100.0f);
    EXPECT_FLOAT_EQ(matrix.e23, 83.6f);
}

TEST(CssTransform, GroupingEffectsFlattenUsedTransformStyle) {
    DomElement element = {};
    DomStyleRareExt extension = {};
    TransformProp transform = TRANSFORM_PROP_DEFAULT;
    ScrollProp scroll = SCROLL_PROP_DEFAULT;
    InlineProp inline_prop = INLINE_PROP_DEFAULT;
    BlockProp block = BLOCK_PROP_DEFAULT;
    TestBlockContainment containment(block);
    FilterProp filter = {};
    FilterFunction function = {};
    element.set_synthetic(true);
    element.rare_ext = lam::own(&extension);
    DomStyleExt slots = {};
    element.ext = lam::own(&slots);
    slots.transform = lam::view_prop(&transform);
    element.scroller = lam::view_prop(&scroll);
    element.in_line = lam::view_ref(&inline_prop);
    element.blk = lam::view_prop(&block);
    extension.filter = lam::view_prop(&filter);
    transform.transform_style = CSS_VALUE_PRESERVE_3D;
    EXPECT_TRUE(radiant::transform_preserves_3d(&element));
    scroll.overflow_x = CSS_VALUE_CLIP;
    EXPECT_TRUE(radiant::transform_preserves_3d(&element));
    scroll.overflow_y = CSS_VALUE_HIDDEN;
    EXPECT_FALSE(radiant::transform_preserves_3d(&element));
    scroll.overflow_y = CSS_VALUE_VISIBLE;
    inline_prop.opacity = 0.5f;
    EXPECT_FALSE(radiant::transform_preserves_3d(&element));
    inline_prop.opacity = 1.0f;
    inline_prop.mix_blend_mode = CSS_VALUE_MULTIPLY;
    EXPECT_FALSE(radiant::transform_preserves_3d(&element));
    inline_prop.mix_blend_mode = CSS_VALUE_NORMAL;
    filter.functions = lam::own(&function);
    EXPECT_FALSE(radiant::transform_preserves_3d(&element));
    filter.functions = nullptr;
    containment.value.contain_paint = true;
    EXPECT_FALSE(radiant::transform_preserves_3d(&element));
    containment.value.contain_paint = false;
    EXPECT_TRUE(radiant::transform_preserves_3d(&element));
    EXPECT_EQ(transform.transform_style, CSS_VALUE_PRESERVE_3D);
}

TEST(CssTransform, BackfaceNormalUsesInverseTranspose) {
    RdtMatrix4 matrix = rdt_matrix4_identity();
    EXPECT_FALSE(rdt_matrix4_backface_visible(&matrix));
    matrix.values[0] = -1.0f;
    EXPECT_FALSE(rdt_matrix4_backface_visible(&matrix));
    matrix = rdt_matrix4_identity();
    matrix.values[10] = -1.0f;
    EXPECT_TRUE(rdt_matrix4_backface_visible(&matrix));
    matrix = rdt_matrix4_identity();
    matrix.values[2] = matrix.values[8] = 2.0f;
    // m33 remains positive, but the transformed normal points away from the viewer.
    EXPECT_TRUE(rdt_matrix4_backface_visible(&matrix));
    matrix.values[0] = 4.0f;
    EXPECT_FALSE(rdt_matrix4_backface_visible(&matrix));
}

TEST(CssTransform, PaintProjectsNestedDepthOnceAndHonorsFlattening) {
    const bool cases[] = {false, true};
    for (bool preserve : cases) {
        ViewBlock camera = {}, scene = {}, plane = {};
        camera.set_synthetic(true); scene.set_synthetic(true); plane.set_synthetic(true);
        camera.width = camera.height = scene.width = scene.height = plane.width = plane.height = 100.0f;
        TransformProp camera_prop = TRANSFORM_PROP_DEFAULT;
        TransformProp scene_prop = TRANSFORM_PROP_DEFAULT;
        TransformProp plane_prop = TRANSFORM_PROP_DEFAULT;
        TransformFunction translation = {};
        translation.type = TRANSFORM_TRANSLATEZ;
        translation.params.translate3d.z = 100.0f;
        camera_prop.perspective = 500.0f;
        scene_prop.transform_style = preserve ? CSS_VALUE_PRESERVE_3D : CSS_VALUE_FLAT;
        scene_prop.functions = lam::shared(&translation);
        plane_prop.functions = lam::shared(&translation);
        DomStyleExt slots[3] = {};
        camera.ext = lam::own(&slots[0]);
        scene.ext = lam::own(&slots[1]);
        plane.ext = lam::own(&slots[2]);
        slots[0].transform = lam::view_prop(&camera_prop);
        slots[1].transform = lam::view_prop(&scene_prop);
        slots[2].transform = lam::view_prop(&plane_prop);
        RasterRenderContext context = {};
        context.raster_scale = 1.0f;
        BlockBlot parent = {};
        RenderTransformScope camera_scope = render_state_push_transform(&context, &camera, &parent);
        RenderTransformScope scene_scope = render_state_push_transform(&context, &scene, &parent);
        RenderTransformScope plane_scope = render_state_push_transform(&context, &plane, &parent);
        // Two 100px depths in a 500px camera: scale 500/300 when preserved,
        // or 500/400 when the middle box flattens its descendants.
        float expected_scale = preserve ? 500.0f / 300.0f : 500.0f / 400.0f;
        EXPECT_NEAR(context.transform.e11, expected_scale, 0.00001f);
        EXPECT_NEAR(context.transform.e22, expected_scale, 0.00001f);
        EXPECT_NEAR(context.transform.e13, 50.0f * (1.0f - expected_scale), 0.00001f);
        render_state_pop_transform(&plane_scope);
        EXPECT_NEAR(context.transform.e11, 1.25f, 0.00001f);
        render_state_pop_transform(&scene_scope);
        render_state_pop_transform(&camera_scope);
        EXPECT_FALSE(context.has_transform);
        EXPECT_FALSE(context.has_transform_3d);
    }
}

class Css3dCompositionTest : public ::testing::Test {
protected:
    Arena* arena = nullptr;
    ScratchArena scratch = {};
    void SetUp() override {
        arena = arena_create(16384, 65536);
        ASSERT_NE(arena, nullptr);
        scratch_init(&scratch, arena);
    }
    void TearDown() override {
        scratch_release(&scratch);
        arena_destroy(arena);
    }
};

TEST_F(Css3dCompositionTest, ParallelPlanesKeepDepthOrderAndCoplanarPaintTies) {
    const bool reverse_cases[] = {false, true};
    for (bool reverse : reverse_cases) {
        ScratchScope scope(&scratch);
        Css3dPolygon input[3];
        const float depths[] = {80.0f, -80.0f, 80.0f};
        for (size_t i = 0; i < 3; i++) {
            RdtMatrix4 matrix = rdt_matrix4_translate(0.0f, 0.0f, depths[i]);
            ASSERT_TRUE(css3d_project_quad(&matrix, {0.0f, 0.0f, 100.0f, 100.0f}, i,
                reverse ? 2 - i : i, &scope, &input[i]));
        }
        lam::ArrayList<Css3dPolygon> ordered(MEM_CAT_RENDER, 0);
        ASSERT_TRUE(css3d_order_planes(input, 3, &scope, &ordered));
        ASSERT_EQ(ordered.size(), 3u);
        EXPECT_EQ(ordered[0].fragment, 1u);
        EXPECT_EQ(ordered[1].fragment, reverse ? 2u : 0u);
        EXPECT_EQ(ordered[2].fragment, reverse ? 0u : 2u);
    }
}

TEST_F(Css3dCompositionTest, IntersectingPlanesSplitAndKeepProjectiveTextureCoordinates) {
    const bool reverse_cases[] = {false, true};
    for (bool reverse : reverse_cases) {
        ScratchScope scope(&scratch);
        Css3dPolygon input[2];
        for (size_t i = 0; i < 2; i++) {
            RdtMatrix4 matrix = rdt_matrix4_identity();
            matrix.values[8] = i == 0 ? 1.0f : -1.0f;
            matrix.values[12] = 0.2f;
            ASSERT_TRUE(css3d_project_quad(&matrix, {-1.0f, -1.0f, 2.0f, 2.0f}, i, i,
                &scope, &input[reverse ? 1 - i : i]));
        }
        lam::ArrayList<Css3dPolygon> ordered(MEM_CAT_RENDER, 0);
        ASSERT_TRUE(css3d_order_planes(input, 2, &scope, &ordered));
        ASSERT_EQ(ordered.size(), 3u);
        const float probes[] = {-0.5f, 0.5f};
        for (float probe : probes) {
            float previous_depth = -INFINITY;
            size_t covering = 0;
            for (const Css3dPolygon& polygon : ordered) {
                float left = INFINITY, right = -INFINITY;
                for (size_t i = 0; i < polygon.count; i++) {
                    const Css3dVertex& vertex = polygon.vertices[i];
                    left = fminf(left, vertex.x / vertex.w);
                    right = fmaxf(right, vertex.x / vertex.w);
                    EXPECT_NEAR(vertex.x, vertex.u, 0.00001f);
                    EXPECT_NEAR(vertex.y, vertex.v, 0.00001f);
                    EXPECT_NEAR(vertex.w, 1.0f + 0.2f * vertex.u, 0.00001f);
                }
                if (probe > left && probe < right) {
                    float depth = polygon.fragment == 0 ? probe : -probe;
                    EXPECT_GT(depth, previous_depth);
                    previous_depth = depth;
                    covering++;
                }
            }
            EXPECT_EQ(covering, 2u);
        }
    }
}

TEST_F(Css3dCompositionTest, ViewerPlaneCrossingIsClippedBeforeProjection) {
    ScratchScope scope(&scratch);
    RdtMatrix4 matrix = rdt_matrix4_identity();
    matrix.values[12] = -0.5f;
    Css3dPolygon crossing;
    ASSERT_TRUE(css3d_project_quad(&matrix, {0.0f, 0.0f, 4.0f, 1.0f}, 0, 0, &scope, &crossing));
    ASSERT_EQ(crossing.count, 4u);
    for (size_t i = 0; i < crossing.count; i++) {
        const Css3dVertex& vertex = crossing.vertices[i];
        EXPECT_GT(vertex.w, 0.0f);
        EXPECT_LT(vertex.u, 2.0f);
        EXPECT_NEAR(vertex.x, vertex.u, 0.00001f);
    }
    matrix.values[15] = -1.0f;
    Css3dPolygon hidden;
    ASSERT_TRUE(css3d_project_quad(&matrix, {0.0f, 0.0f, 4.0f, 1.0f}, 0, 0, &scope, &hidden));
    EXPECT_EQ(hidden.count, 0u);
}

TEST_F(Css3dCompositionTest, ViewerClippingAtPageOffsetKeepsFiniteBoundsAndTerminatesPartition) {
    ScratchScope scope(&scratch);
    RdtMatrix4 rotation = rdt_matrix4_identity();
    float angle = 75.0f * math_pi_f() / 180.0f;
    rotation.values[0] = rotation.values[10] = cosf(angle);
    rotation.values[2] = sinf(angle); rotation.values[8] = -sinf(angle);
    RdtMatrix4 origin = rdt_matrix4_translate(550.0f, 330.0f, 450.0f);
    RdtMatrix4 offset = rdt_matrix4_translate(-550.0f, -330.0f, 0.0f);
    RdtMatrix4 local = rdt_matrix4_multiply(&rotation, &offset);
    local = rdt_matrix4_multiply(&origin, &local);
    RdtMatrix4 perspective = radiant::compute_parent_perspective_matrix_3d(500.0f, 550.0f, 330.0f);
    RdtMatrix4 matrix = rdt_matrix4_multiply(&perspective, &local);
    RdtMatrix paint = radiant::matrix4_project_to_2d(&matrix);
    Css3dPolygon polygon;
    ASSERT_TRUE(css3d_project_quad(&matrix, {470.0f, 250.0f, 160.0f, 160.0f}, 0, 0, &scope, &polygon));
    ASSERT_TRUE(css3d_clip_to_viewport(&polygon, &paint, {440.0f, 220.0f, 220.0f, 220.0f}, &scope));
    ASSERT_GE(polygon.count, 3u);
    for (size_t i = 0; i < polygon.count; i++) {
        float x = polygon.vertices[i].x / polygon.vertices[i].w;
        float y = polygon.vertices[i].y / polygon.vertices[i].w;
        EXPECT_GE(x, 439.9f); EXPECT_LE(x, 660.1f);
        EXPECT_GE(y, 219.9f); EXPECT_LE(y, 440.1f);
    }
    lam::ArrayList<Css3dPolygon> ordered(MEM_CAT_RENDER, 0);
    ASSERT_TRUE(css3d_order_planes(&polygon, 1, &scope, &ordered));
    EXPECT_EQ(ordered.size(), 1u);
    float left, top, right, bottom;
    EXPECT_FALSE(rdt_matrix_project_rect_bounds(&paint, 470.0f, 250.0f, 630.0f, 410.0f,
        &left, &top, &right, &bottom));
}

// ============================================================================
// Color Interpolation Tests
// ============================================================================

TEST(CssInterpolation, ColorLerp) {
    Color a = {0}; a.r = 0; a.g = 0; a.b = 0; a.a = 255;
    Color b = {0}; b.r = 255; b.g = 255; b.b = 255; b.a = 255;

    Color mid = css_interpolate_color(a, b, 0.5f);
    EXPECT_EQ(mid.r, 128);
    EXPECT_EQ(mid.g, 128);
    EXPECT_EQ(mid.b, 128);
    EXPECT_EQ(mid.a, 255);
}

TEST(CssInterpolation, ColorAtBoundaries) {
    Color a = {0}; a.r = 100; a.g = 50; a.b = 200; a.a = 255;
    Color b = {0}; b.r = 200; b.g = 150; b.b = 100; b.a = 128;

    Color at0 = css_interpolate_color(a, b, 0.0f);
    EXPECT_EQ(at0.r, 100);
    EXPECT_EQ(at0.g, 50);
    EXPECT_EQ(at0.b, 200);
    EXPECT_EQ(at0.a, 255);

    Color at1 = css_interpolate_color(a, b, 1.0f);
    EXPECT_EQ(at1.r, 200);
    EXPECT_EQ(at1.g, 150);
    EXPECT_EQ(at1.b, 100);
    EXPECT_EQ(at1.a, 128);
}

TEST(CssInterpolation, ColorRedToBlue) {
    Color red = {0}; red.r = 255; red.g = 0; red.b = 0; red.a = 255;
    Color blue = {0}; blue.r = 0; blue.g = 0; blue.b = 255; blue.a = 255;

    Color quarter = css_interpolate_color(red, blue, 0.25f);
    EXPECT_NEAR(quarter.r, 191, 1);
    EXPECT_EQ(quarter.g, 0);
    EXPECT_NEAR(quarter.b, 64, 1);
}

TEST(CssInterpolation, TransparentEndpointsPreservePremultipliedColor) {
    Color transparent = {0};
    Color blue = {0xFFFF0000};
    Color half = css_interpolate_color(transparent, blue, .5f);
    EXPECT_EQ(half.r, 0);
    EXPECT_EQ(half.g, 0);
    EXPECT_EQ(half.b, 255);
    EXPECT_EQ(half.a, 128);
}

// ============================================================================
// Keyframe Parsing Tests
// ============================================================================

class KeyframeParsingTest : public ::testing::Test {
protected:
    Pool* pool;
    DomDocument doc;
    CssStylesheet sheet;
    CssRule rule;
    CssRule* rule_ptr;
    CssStylesheet* sheet_ptr;

    void SetUp() override {
        pool = pool_create();
        memset(&doc, 0, sizeof(doc));
        doc.document_pool = lam::own(pool);
        doc.node_arena = lam::own(arena_create_default());
    }
    void TearDown() override {
        if (doc.node_arena) arena_destroy(doc.node_arena);
        pool_destroy(pool);
    }
    void setupKeyframes(const char* content) {
        setup_keyframes_sheet(&doc, &sheet, &rule, &rule_ptr, &sheet_ptr, content);
    }
};

TEST_F(KeyframeParsingTest, SimpleOpacityFromTo) {
    setupKeyframes("fadeIn { from { opacity: 0; } to { opacity: 1; } }");

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    ASSERT_NE(registry, nullptr);
    EXPECT_EQ(registry->count, 1);

    CssKeyframes* kf = keyframe_registry_find(registry, "fadeIn");
    ASSERT_NE(kf, nullptr);
    EXPECT_STREQ(kf->name, "fadeIn");
    EXPECT_EQ(kf->stop_count, 2);

    EXPECT_FLOAT_EQ(kf->stops[0].offset, 0.0f);
    EXPECT_FLOAT_EQ(kf->stops[1].offset, 1.0f);

    EXPECT_EQ(kf->stops[0].property_count, 1);
    EXPECT_EQ(kf->stops[0].properties[0].property_code, CSS_PROPERTY_OPACITY);
    EXPECT_EQ(kf->stops[0].properties[0].value_type, ANIM_VAL_FLOAT);
    EXPECT_FLOAT_EQ(kf->stops[0].properties[0].value.f, 0.0f);

    EXPECT_EQ(kf->stops[1].property_count, 1);
    EXPECT_EQ(kf->stops[1].properties[0].property_code, CSS_PROPERTY_OPACITY);
    EXPECT_FLOAT_EQ(kf->stops[1].properties[0].value.f, 1.0f);
}

TEST_F(KeyframeParsingTest, QuotedNamesAndLaterDefinitionsUseSharedNameGrammar) {
    setupKeyframes("\"quoted { name\" { from { opacity: 0; } to { opacity: 1; } }");
    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    ASSERT_NE(registry, nullptr);
    ASSERT_EQ(registry->count, 1);
    CssKeyframes* keyframes = keyframe_registry_find(registry, "quoted { name");
    ASSERT_NE(keyframes, nullptr);
    CssKeyframes replacement = *keyframes;
    CssKeyframes* entries[] = {keyframes, &replacement};
    registry->entries = lam::own_arr(entries);
    registry->count = 2;
    EXPECT_EQ(keyframe_registry_find(registry, "quoted { name"), &replacement);
    setupKeyframes("Ease { from { opacity: 0; } to { opacity: 1; } }");
    registry = keyframe_registry_create(&doc, pool);
    ASSERT_NE(keyframe_registry_find(registry, "Ease"), nullptr);
    EXPECT_EQ(keyframe_registry_find(registry, "ease"), nullptr);
}

TEST_F(KeyframeParsingTest, PercentageStops) {
    setupKeyframes("pulse { 0% { opacity: 1; } 50% { opacity: 0.5; } 100% { opacity: 1; } }");

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    CssKeyframes* kf = keyframe_registry_find(registry, "pulse");
    ASSERT_NE(kf, nullptr);
    EXPECT_EQ(kf->stop_count, 3);

    EXPECT_FLOAT_EQ(kf->stops[0].offset, 0.0f);
    EXPECT_FLOAT_EQ(kf->stops[1].offset, 0.5f);
    EXPECT_FLOAT_EQ(kf->stops[2].offset, 1.0f);

    EXPECT_FLOAT_EQ(kf->stops[1].properties[0].value.f, 0.5f);
}

TEST_F(KeyframeParsingTest, TransformKeyframes) {
    setupKeyframes("slideIn { from { transform: translateX(-100px); } to { transform: translateX(0px); } }");

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    CssKeyframes* kf = keyframe_registry_find(registry, "slideIn");
    ASSERT_NE(kf, nullptr);
    EXPECT_EQ(kf->stop_count, 2);

    EXPECT_EQ(kf->stops[0].properties[0].property_code, CSS_PROPERTY_TRANSFORM);
    EXPECT_EQ(kf->stops[0].properties[0].value_type, ANIM_VAL_TRANSFORM);
    TransformFunction* tf = kf->stops[0].properties[0].value.transform;
    ASSERT_NE(tf, nullptr);
    EXPECT_EQ(tf->type, TRANSFORM_TRANSLATEX);
    EXPECT_FLOAT_EQ(tf->params.translate.x, -100.0f);
}

TEST_F(KeyframeParsingTest, TransformKeyframesResolveCssAngleAndPercentUnits) {
    setupKeyframes("tail { from { transform: translateY(7%) rotate(1deg); } }");

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    CssKeyframes* kf = keyframe_registry_find(registry, "tail");
    ASSERT_NE(kf, nullptr);
    ASSERT_EQ(kf->stop_count, 1);

    TransformFunction* translate = kf->stops[0].properties[0].value.transform;
    ASSERT_NE(translate, nullptr);
    EXPECT_EQ(translate->type, TRANSFORM_TRANSLATEY);
    EXPECT_FLOAT_EQ(translate->params.translate.y, 0.0f);
    EXPECT_FLOAT_EQ(translate->translate_y_percent, 7.0f);

    TransformFunction* rotate = translate->next;
    ASSERT_NE(rotate, nullptr);
    EXPECT_EQ(rotate->type, TRANSFORM_ROTATE);
    EXPECT_NEAR(rotate->params.angle, acosf(-1.0f) / 180.0f, 0.00001f);
}

TEST_F(KeyframeParsingTest, ColorKeyframes) {
    setupKeyframes("colorShift { from { background-color: #ff0000; } to { background-color: #0000ff; } }");

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    CssKeyframes* kf = keyframe_registry_find(registry, "colorShift");
    ASSERT_NE(kf, nullptr);
    EXPECT_EQ(kf->stop_count, 2);

    EXPECT_EQ(kf->stops[0].properties[0].property_code, CSS_PROPERTY_BACKGROUND_COLOR);
    EXPECT_EQ(kf->stops[0].properties[0].value_type, ANIM_VAL_COLOR);
    EXPECT_EQ(kf->stops[0].properties[0].value.color.r, 255);
    EXPECT_EQ(kf->stops[0].properties[0].value.color.g, 0);
    EXPECT_EQ(kf->stops[0].properties[0].value.color.b, 0);

    EXPECT_EQ(kf->stops[1].properties[0].value.color.r, 0);
    EXPECT_EQ(kf->stops[1].properties[0].value.color.g, 0);
    EXPECT_EQ(kf->stops[1].properties[0].value.color.b, 255);
}

TEST_F(KeyframeParsingTest, MultipleProperties) {
    setupKeyframes("fadeSlide { from { opacity: 0; transform: translateY(-20px); } to { opacity: 1; transform: translateY(0px); } }");

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    CssKeyframes* kf = keyframe_registry_find(registry, "fadeSlide");
    ASSERT_NE(kf, nullptr);
    EXPECT_EQ(kf->stop_count, 2);

    EXPECT_EQ(kf->stops[0].property_count, 2);
    EXPECT_EQ(kf->stops[1].property_count, 2);
}

TEST_F(KeyframeParsingTest, LengthValuesRejectInvalidUnitsAndExpressions) {
    const struct { CssPropertyCode property; const char* value; } invalid[] = {
        {CSS_PROPERTY_WIDTH, "100x"}, {CSS_PROPERTY_WIDTH, "2"},
        {CSS_PROPERTY_PADDING_TOP, "-1px"}, {CSS_PROPERTY_PADDING_LEFT, "unknown(2px)"},
        {CSS_PROPERTY_MARGIN_LEFT, "1furlong"}, {CSS_PROPERTY_LEFT, "calc(1px + wat)"},
        {CSS_PROPERTY_BORDER_TOP_WIDTH, "2%"}, {CSS_PROPERTY_BORDER_LEFT_WIDTH, "3furlong"}
    };
    for (const auto& sample : invalid) {
        CssAnimatedProp parsed = {};
        EXPECT_FALSE(css_animation_parse_property_value(sample.property, sample.value, &parsed, pool))
            << sample.property << ":" << sample.value;
    }
}

TEST_F(KeyframeParsingTest, RegistryFindMissing) {
    doc.stylesheets = NULL;
    doc.stylesheet_count = 0;

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    ASSERT_NE(registry, nullptr);
    EXPECT_EQ(registry->count, 0);

    CssKeyframes* kf = keyframe_registry_find(registry, "nonExistent");
    EXPECT_EQ(kf, nullptr);
}

TEST_F(KeyframeParsingTest, LastValidDeclarationWinsWithinEachStop) {
    setupKeyframes("grow { from { width:10px; width:20px; width:2junk; }"
        "to { width:30px; width:40px; width:unknown(2px); } }");
    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    ASSERT_NE(registry, nullptr);
    CssKeyframes* keyframes = keyframe_registry_find(registry, "grow");
    ASSERT_NE(keyframes, nullptr);
    ASSERT_EQ(keyframes->stop_count, 2);
    for (int index = 0; index < 2; index++) {
        ASSERT_EQ(keyframes->stops[index].property_count, 1);
        EXPECT_FLOAT_EQ(keyframes->stops[index].properties[0].value.length.value,
            index == 0 ? 20.0f : 40.0f);
    }
}

TEST_F(KeyframeParsingTest, ImportantEndpointsAreIgnoredAcrossValueTypes) {
    const struct { CssPropertyCode property; const char* value; } endpoints[] = {
        {CSS_PROPERTY_WIDTH, "20px !important"},
        {CSS_PROPERTY_OPACITY, ".5 !IMPORTANT"},
        {CSS_PROPERTY_COLOR, "red ! /*priority*/ ImPoRtAnT"},
        {CSS_PROPERTY_ASPECT_RATIO, "2 / 1 !important"},
        {CSS_PROPERTY_TRANSFORM, "translateX(20px) !important"},
        {CSS_PROPERTY_DISPLAY, "none !important"}
    };
    for (const auto& endpoint : endpoints) {
        CssAnimatedProp parsed = {};
        EXPECT_FALSE(css_animation_parse_property_value(endpoint.property,
            endpoint.value, &parsed, pool)) << endpoint.value;
    }
    setupKeyframes("priority { from { width:10px; width:20px !important; opacity:.2;"
        "opacity:.5 !IMPORTANT; animation-composition:add;"
        "animation-composition:replace!important; animation-composition:invalid; }"
        "to { width:30px !important; width:40px; animation-composition:accumulate;"
        "animation-composition:replace !IMPORTANT; } }");
    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    CssKeyframes* keyframes = keyframe_registry_find(registry, "priority");
    ASSERT_NE(keyframes, nullptr);
    ASSERT_EQ(keyframes->stop_count, 2);
    ASSERT_EQ(keyframes->stops[0].property_count, 2);
    EXPECT_FLOAT_EQ(keyframes->stops[0].properties[0].value.length.value, 10.0f);
    EXPECT_FLOAT_EQ(keyframes->stops[0].properties[1].value.f, .2f);
    EXPECT_EQ(keyframes->stops[0].properties[0].composite, CSS_ANIM_COMPOSITE_ADD);
    ASSERT_EQ(keyframes->stops[1].property_count, 1);
    EXPECT_FLOAT_EQ(keyframes->stops[1].properties[0].value.length.value, 40.0f);
    EXPECT_EQ(keyframes->stops[1].properties[0].composite, CSS_ANIM_COMPOSITE_ACCUMULATE);
}

TEST_F(KeyframeParsingTest, QuotedAndEscapedNamesUseDecodedIdentity) {
    setupKeyframes("\"a{b\" { from { opacity: 0; } to { opacity: 1; } }");
    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    ASSERT_NE(keyframe_registry_find(registry, "a{b"), nullptr);
    setupKeyframes("\\52 everse { from { opacity: 0; } to { opacity: 1; } }");
    registry = keyframe_registry_create(&doc, pool);
    ASSERT_NE(keyframe_registry_find(registry, "Reverse"), nullptr);
}

// ============================================================================
// Animation Tick Tests
// ============================================================================

class AnimationTickTest : public ::testing::Test {
protected:
    Pool* pool;
    AnimationScheduler* scheduler;
    DomDocument doc;
    DomDocument* event_document;
    DocState document_state;
    UiContext ui;
    LayoutContext layout;

    void SetUp() override {
        timing_init_presets();
        animation_events = {};
        event_document = nullptr;
        pool = pool_create();
        scheduler = animation_scheduler_create(pool);
        memset(&doc, 0, sizeof(doc));
        doc.document_pool = lam::own(pool);
        doc.node_arena = lam::own(arena_create_default());
        document_state = {};
        document_state.animation_scheduler = scheduler;
        doc.state = lam::up(&document_state);
        ui = {};
        ui.document = lam::up(&doc);
        layout = {};
        layout.pool = lam::up(pool);
        layout.ui_context = lam::up(&ui);
        layout.run_mode = radiant::RunMode::PerformLayout;
    }
    void TearDown() override {
        animation_scheduler_destroy(scheduler);
        if (event_document) dom_document_destroy(event_document);
        if (doc.node_arena) arena_destroy(doc.node_arena);
        pool_destroy(pool);
    }

    struct MockElement {
        DomElement element = {};
        InlineProp in_line = {};
        DomStyleExt props = {};
        AnimationScheduler* scheduler = nullptr;

        ~MockElement() {
            if (!scheduler) return;
            // retire effects before their stack-backed target and style storage expire.
            for (AnimationInstance* effect = scheduler->first; effect; effect = effect->next) {
                if (effect->target == &element) effect->suppress_cancel_event = true;
            }
            animation_scheduler_remove_by_target(scheduler, &element);
        }
    };

    DomElement* createMockElement(MockElement* mock) {
        mock->scheduler = scheduler;
        DomElement* element = &mock->element;
        element->node_type = DOM_NODE_ELEMENT;
        element->doc = lam::up(&doc);
        element->in_line = lam::view_ref(&mock->in_line);
        element->ext = lam::own(&mock->props);
        return element;
    }

    void setTransformContext(DomElement* element, TransformProp* transform, FontProp* font) {
        // transform bounds consume a laid-out block view, as the render fixtures do.
        element->view_type = RDT_VIEW_BLOCK;
        element->font = lam::view_prop(font);
        element->ext->transform = lam::view_prop(transform);
        element->width = 40.0f;
        element->height = 10.0f;
        layout.view = lam::up(static_cast<View*>(element));
        layout.elmt = lam::up(element);
        layout.font.style = lam::up(font);
        layout.font.current_font_size = font->font_size;
    }

    CssAnimProp defaultAnimProp(const char* name, float duration) {
        CssAnimProp ap;
        memset(&ap, 0, sizeof(ap));
        ap.name = lam::up(name);
        ap.duration = duration;
        ap.iteration_count = 1;
        ap.direction = ANIM_DIR_NORMAL;
        ap.fill_mode = ANIM_FILL_FORWARDS;
        ap.play_state = ANIM_PLAY_RUNNING;
        ap.timing.type = TIMING_LINEAR;
        return ap;
    }

    CssWebAnimationState* createWebAnimation(DomElement* element, CssKeyframes* keyframes,
            double duration, const TimingFunction* easing = nullptr) {
        // The web animation API now receives the complete effect timing as one value.
        CssWebAnimationTiming timing = {};
        timing.duration_ms = duration;
        timing.iterations = 1;
        timing.easing.type = TIMING_LINEAR;
        if (easing) timing.easing = *easing;
        return css_web_animation_create(element, keyframes, &timing, pool);
    }

    CssKeyframes* parsedKeyframes(const char* content, const char* name) {
        CssStylesheet sheet;
        CssRule rule;
        CssRule* rule_ptr;
        CssStylesheet* sheet_ptr;
        setup_keyframes_sheet(&doc, &sheet, &rule, &rule_ptr, &sheet_ptr,
            content);
        KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
        doc.services.keyframe_registry = registry;
        doc.stylesheets = nullptr;
        doc.stylesheet_count = 0;
        return keyframe_registry_find(registry, name);
    }

    CssKeyframes* opacityKeyframes() {
        return parsedKeyframes("schedulerFade { from { opacity: 0; } to { opacity: 1; } }",
            "schedulerFade");
    }

    void setAnimationStyle(DomElement* element, const char* source) {
        element->specified_style = lam::shared(style_tree_create(pool));
        size_t count = 0;
        CssDeclaration** declarations = css_parse_declaration_list_text(source, strlen(source), pool, &count);
        ASSERT_NE(declarations, nullptr);
        for (size_t i = 0; i < count; i++) {
            ASSERT_TRUE(dom_element_apply_declaration(element, declarations[i]));
        }
        // these fixtures supply a committed cascade without a stylesheet loader.
        element->set_styles_resolved(true);
        element->set_needs_style_recompute(false);
    }

    void registerProperty(const char* name, const char* syntax, const char* initial, bool inherits = true) {
        CssPropertyRegistration registration = {};
        registration.name = name;
        registration.inherits = inherits;
        ASSERT_TRUE(css_parse_property_syntax(syntax, pool, &registration));
        CssDeclaration* declaration = css_parse_property_declaration(name, strlen(name), initial, strlen(initial), pool);
        ASSERT_NE(declaration, nullptr);
        registration.initial_value = declaration->value;
        ASSERT_TRUE(css_register_document_property(&doc, &registration, strlen(name)));
    }

    double customNumber(DomElement* element, const char* name) {
        const CssValue* value = css_compute_element_custom_property(pool, element, name);
        EXPECT_NE(value, nullptr);
        EXPECT_EQ(value ? value->type : CSS_VALUE_TYPE_KEYWORD, CSS_VALUE_TYPE_NUMBER);
        return value && value->type == CSS_VALUE_TYPE_NUMBER ? value->data.number.value : NAN;
    }

    void setPhysicalSideTargets(BoundaryProp* boundary, BorderProp* border,
                                PositionProp* position, float margin,
                                float border_width, float padding_inset, Color color) {
        for (int side = CSS_BOX_SIDE_TOP; side <= CSS_BOX_SIDE_LEFT; side++) {
            border->width.values[side] = border_width;
            border->colors[side] = color;
            border->styles[side] = CSS_VALUE_SOLID;
            boundary->margin.values[side] = margin;
            boundary->margin.types[side] = CSS_VALUE__UNDEF;
            boundary->padding.values[side] = padding_inset;
            position->inset_values[side] = padding_inset;
            position->inset_present[side] = true;
            position->inset_percents[side] = NAN;
        }
        boundary->has_flow_margin = false;
        capture_flow_margin(boundary);
    }
};

TEST_F(AnimationTickTest, QueryMeasurementAndSkippedContentsDeferNewMotion) {
    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    parent.display.outer = CSS_VALUE_BLOCK;
    parent.display.inner = CSS_VALUE_FLOW;
    BlockProp block = BLOCK_PROP_DEFAULT;
    TestBlockContainment containment(block);
    parent.blk = lam::view_prop(&block);
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->parent = lam::up(static_cast<DomNode*>(&parent));
    opacityKeyframes();
    setAnimationStyle(element, "animation:schedulerFade 1s linear forwards;transition:opacity 1s linear");
    layout.css_query_probe = true;
    css_animation_resolve(element, &layout);
    css_transition_resolve(element, &layout);
    EXPECT_EQ(scheduler->count, 0);
    EXPECT_EQ(element->transition_state_prop(), nullptr);

    layout.css_query_probe = false;
    for (CssEnum mode : {CSS_VALUE_HIDDEN, CSS_VALUE_AUTO}) {
        containment.value.content_visibility = mode;
        containment.value.content_visibility_skipped = true;
        css_animation_resolve(element, &layout);
        EXPECT_EQ(scheduler->count, 0);
        EXPECT_TRUE(layout_content_visibility_suppresses_transition(&layout, element));
    }
    containment.value.content_visibility_skipped = false;
    css_animation_resolve(element, &layout);
    EXPECT_EQ(scheduler->count, 1);
}

TEST_F(AnimationTickTest, SkippedEffectsDeferLifecycleAndCatchUpOnActivation) {
    DomElement parent = {};
    parent.node_type = DOM_NODE_ELEMENT;
    parent.display.outer = CSS_VALUE_BLOCK;
    parent.display.inner = CSS_VALUE_FLOW;
    BlockProp block = BLOCK_PROP_DEFAULT;
    TestBlockContainment containment(block);
    parent.blk = lam::view_prop(&block);
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->parent = lam::up(static_cast<DomNode*>(&parent));
    parent.set_styles_resolved(true);
    setAnimationStyle(element, "opacity:0");
    CssAnimProp config = defaultAnimProp("schedulerFade", 1.0f);
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        opacityKeyframes(), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(scheduler, .25, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .25f);
    containment.value.content_visibility = CSS_VALUE_HIDDEN;
    containment.value.content_visibility_skipped = true;
    animation_scheduler_tick(scheduler, 2.0, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .25f);
    EXPECT_EQ(instance->play_state, ANIM_PLAY_RUNNING);
    EXPECT_FALSE(instance->finish_notified);
    EXPECT_TRUE(scheduler->has_active_animations);
    radiant_tick_document_animation_scheduler(&doc, 3.0, nullptr);
    EXPECT_DOUBLE_EQ(scheduler->current_time, 3.0);
    // a clean CSSOM read must sample skipped motion without completing its lifecycle.
    char computed[64] = {};
    ASSERT_TRUE(css_prop_serialize_computed(element, CSS_PROPERTY_OPACITY, 0,
        computed, sizeof(computed)));
    EXPECT_STREQ(computed, "1");
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 1.0f);
    EXPECT_EQ(instance->play_state, ANIM_PLAY_RUNNING);
    EXPECT_FALSE(instance->finish_notified);
    containment.value.content_visibility_skipped = false;
    animation_scheduler_tick(scheduler, 2.0, nullptr);
    EXPECT_EQ(instance->play_state, ANIM_PLAY_FINISHED);
    EXPECT_TRUE(instance->finish_notified);
    EXPECT_DOUBLE_EQ(instance->start_time, 0.0);
}

TEST_F(AnimationTickTest, PausedEffectSamplesAndResumesFromFrozenTime) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssAnimProp config = defaultAnimProp("schedulerFade", 1.0f);
    config.delay = -.5f;
    config.play_state = ANIM_PLAY_PAUSED;
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        opacityKeyframes(), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(scheduler, 0.0, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    mock.in_line.opacity = 0.0f;
    animation_scheduler_tick(scheduler, 5.0, nullptr, true);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    animation_instance_resume(instance, 5.0);
    animation_scheduler_tick(scheduler, 5.25, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .75f);
}

TEST_F(AnimationTickTest, BackgroundPositionStepsPauseAndMixedUnitsReachPaintOffsets) {
    BoundaryProp boundary = {};
    BackgroundProp background = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->bound = lam::view_prop(&boundary);
    boundary.background = lam::own(&background);
    ASSERT_NE(parsedKeyframes("sheet{from{background-position-x:0px;background-position-y:0%}"
        "to{background-position-x:var(--end);background-position-y:100px}}", "sheet"), nullptr);
    setAnimationStyle(element, "--end:-120px;animation:sheet 1s steps(4) -.375s both paused");
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, -120.0f), -30.0f);
    EXPECT_FLOAT_EQ(background_position_offset(&background, false, 80.0f), 25.0f);
    animation_scheduler_tick(scheduler, 20.0, nullptr, true);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, -120.0f), -30.0f);
    AnimationInstance* instance = scheduler->first;
    ASSERT_NE(instance, nullptr);
    animation_instance_resume(instance, 20.0);
    animation_scheduler_tick(scheduler, 20.25, nullptr);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, -120.0f), -60.0f);
    EXPECT_FALSE(instance->layout_changed);
    while (scheduler->first) animation_scheduler_cancel(scheduler, scheduler->first);

    ASSERT_NE(parsedKeyframes("mix{from{background-position-x:0%}to{background-position-x:40px}}", "mix"), nullptr);
    setAnimationStyle(element, "animation:mix 1s linear -.5s both paused");
    css_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, 200.0f), 20.0f);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, 400.0f, 2.0f), 40.0f);
}

TEST_F(AnimationTickTest, BackgroundPositionPercentageRemainsRelativeToImageFreeSpace) {
    BoundaryProp boundary = {};
    BackgroundProp background = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->bound = lam::view_prop(&boundary);
    boundary.background = lam::own(&background);
    ASSERT_NE(parsedKeyframes("position{from{background-position-x:100%}to{background-position-x:40px}}", "position"), nullptr);
    setAnimationStyle(element, "animation:position 1s linear -.5s both paused");
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, 200.0f), 120.0f);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, -200.0f), -80.0f);
    EXPECT_FLOAT_EQ(background_position_offset(&background, true, 400.0f, 2.0f), 240.0f);
}

TEST_F(AnimationTickTest, IndividualTransformsAnimateTogetherAndRetainIndependentSnapshots) {
    TransformProp transform = {};
    IndividualTransformProp individual = {};
    transform.individual = lam::own(&individual);
    FontProp font = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    font.font_size = 16.0f;
    setTransformContext(element, &transform, &font);
    individual.values[0].type = TRANSFORM_TRANSLATE;
    individual.values[0].params.translate.x = 6.0f;
    individual.values[0].translate_x_percent = NAN;
    individual.values[0].translate_y_percent = NAN;
    ASSERT_NE(parsedKeyframes("individual{from{translate:0px 0px;rotate:0deg;scale:1}"
        "to{translate:100% 20px;rotate:180deg;scale:3 5}}", "individual"), nullptr);
    setAnimationStyle(element, "animation:individual 1s linear -.5s both paused");
    css_animation_resolve(element, &layout);
    EXPECT_EQ(individual.values[0].type, TRANSFORM_TRANSLATE);
    EXPECT_FLOAT_EQ(transform_translate_component(individual.values[0].params.translate.x,
        individual.values[0].translate_x_percent, 40.0f), 20.0f);
    EXPECT_FLOAT_EQ(individual.values[0].params.translate.y, 10.0f);
    EXPECT_NEAR(individual.values[1].params.angle, M_PI / 2, 0.00001);
    EXPECT_FLOAT_EQ(individual.values[2].params.scale.x, 2.0f);
    EXPECT_FLOAT_EQ(individual.values[2].params.scale.y, 3.0f);
    ASSERT_NE(scheduler->first, nullptr);
    for (int i = 0; i < 200; i++) css_animation_tick(scheduler->first, 0.5f);
    EXPECT_FLOAT_EQ(individual.values[0].params.translate.y, 10.0f);
    animation_scheduler_cancel(scheduler, scheduler->first);
    EXPECT_FLOAT_EQ(individual.values[0].params.translate.x, 6.0f);
    EXPECT_EQ(individual.values[1].type, TRANSFORM_NONE);
    EXPECT_EQ(individual.values[2].type, TRANSFORM_NONE);
}

TEST_F(AnimationTickTest, WebCancellationRestoresAllTransformSlotsBeforeSameTimeSeek) {
    TransformProp transform = {};
    IndividualTransformProp individual = {};
    transform.individual = lam::own(&individual);
    FontProp font = {};
    TransformFunction underlying = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    font.font_size = 16.0f;
    setTransformContext(element, &transform, &font);
    underlying.type = TRANSFORM_TRANSLATE;
    underlying.params.translate.x = 7.0f;
    transform.functions = lam::shared(&underlying);
    individual.values[0].type = TRANSFORM_TRANSLATE;
    individual.values[0].params.translate.x = 6.0f;
    individual.values[0].translate_x_percent = NAN;
    individual.values[0].translate_y_percent = NAN;
    individual.values[1].type = TRANSFORM_ROTATE;
    individual.values[1].params.angle = .2f;
    individual.values[2].type = TRANSFORM_SCALE;
    individual.values[2].params.scale = {1.2f, 1.3f};
    CssWebAnimationState* effect = createWebAnimation(element,
        parsedKeyframes("webTransforms{from{transform:translateX(0px);translate:0px;rotate:0deg;scale:1}"
            "to{transform:translateX(100px);translate:40px;rotate:180deg;scale:3 5}}", "webTransforms"),
        1000.0);
    ASSERT_NE(effect, nullptr);
    // the second cycle seeks to the same time after cancel cleared the resolved-time flag.
    for (int cycle = 0; cycle < 2; cycle++) {
        SCOPED_TRACE(cycle);
        css_web_animation_set_current_time(effect, 500.0);
        css_web_animation_resolve(element, &layout);
        ASSERT_NE(transform.functions, nullptr);
        EXPECT_FLOAT_EQ(transform.functions->params.translate.x, 50.0f);
        EXPECT_FLOAT_EQ(individual.values[0].params.translate.x, 20.0f);
        EXPECT_NEAR(individual.values[1].params.angle, M_PI / 2, .00001);
        EXPECT_FLOAT_EQ(individual.values[2].params.scale.x, 2.0f);
        EXPECT_FLOAT_EQ(individual.values[2].params.scale.y, 3.0f);
        css_web_animation_cancel(effect);
        css_web_animation_cancel(effect);
        EXPECT_FALSE(effect->current_time_resolved);
        ASSERT_NE(transform.functions, nullptr);
        EXPECT_FLOAT_EQ(transform.functions->params.translate.x, 7.0f);
        EXPECT_FLOAT_EQ(individual.values[0].params.translate.x, 6.0f);
        EXPECT_FLOAT_EQ(individual.values[1].params.angle, .2f);
        EXPECT_FLOAT_EQ(individual.values[2].params.scale.x, 1.2f);
        EXPECT_FLOAT_EQ(individual.values[2].params.scale.y, 1.3f);
        for (int slot = 0; slot < 3; slot++) EXPECT_EQ(individual.samples[slot], nullptr);
    }
}

TEST_F(AnimationTickTest, DiscreteBackgroundImagesResolveStylesheetUrlsAndRestoreOnCancel) {
    BoundaryProp boundary = {};
    BackgroundProp background = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    background.image = pool_strdup(pool, "authored.png");
    element->bound = lam::view_prop(&boundary);
    boundary.background = lam::own(&background);
    CssKeyframes* keyframes = parsedKeyframes("images{0%{background-image:url(red.png)}"
        "50%{background-image:url(blue.png)}100%{background-image:none}}", "images");
    ASSERT_NE(keyframes, nullptr);
    keyframes->source_file = "file:///fixtures/skins/scene.css";
    setAnimationStyle(element, "animation:images 1s steps(1) -.25s both paused");
    layout.doc = lam::up(&doc);
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    ASSERT_NE(background.image, nullptr);
    EXPECT_NE(strstr(background.image, "/skins/red.png"), nullptr);
    AnimationInstance* instance = scheduler->first;
    ASSERT_NE(instance, nullptr);
    css_animation_tick(instance, .75f);
    ASSERT_NE(background.image, nullptr);
    EXPECT_NE(strstr(background.image, "/skins/blue.png"), nullptr);
    const char* sample = background.image;
    for (int i = 0; i < 200; i++) css_animation_tick(instance, .75f);
    EXPECT_EQ(background.image, sample);
    css_animation_tick(instance, 1.0f);
    EXPECT_EQ(background.image, nullptr);
    animation_scheduler_cancel(scheduler, instance);
    EXPECT_STREQ(background.image, "authored.png");
}

TEST_F(AnimationTickTest, FilterListsPadIdentityInterpolateMathAndRestoreOnCancel) {
    FilterProp filter = {};
    FilterFunction authored = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    authored.type = FILTER_BRIGHTNESS;
    authored.params.amount = .8f;
    filter.functions = lam::own(&authored);
    element->set_filter_prop(&filter);
    ASSERT_NE(parsedKeyframes("glow{from{filter:none}to{filter:brightness(calc(2 * 2)) blur(10px)}}", "glow"), nullptr);
    setAnimationStyle(element, "animation:glow 1s linear -.5s both paused");
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    ASSERT_NE(filter.functions, nullptr);
    EXPECT_EQ(filter.functions->type, FILTER_BRIGHTNESS);
    EXPECT_FLOAT_EQ(filter.functions->params.amount, 2.5f);
    ASSERT_NE(filter.functions->next, nullptr);
    EXPECT_FLOAT_EQ(filter.functions->next->params.blur_radius, 5.0f);
    ASSERT_NE(scheduler->first, nullptr);
    for (int i = 0; i < 200; i++) css_animation_tick(scheduler->first, .75f);
    EXPECT_FLOAT_EQ(filter.functions->params.amount, 3.25f);
    EXPECT_FLOAT_EQ(filter.functions->next->params.blur_radius, 7.5f);
    EXPECT_TRUE(filter.functions_borrowed);
    EXPECT_FALSE(scheduler->first->layout_changed);
    animation_scheduler_cancel(scheduler, scheduler->first);
    ASSERT_NE(filter.functions, nullptr);
    EXPECT_FLOAT_EQ(filter.functions->params.amount, .8f);
    EXPECT_EQ(filter.functions->next, nullptr);
    EXPECT_FALSE(filter.functions_borrowed);
}

TEST_F(AnimationTickTest, FilterListsUseDiscreteMismatchAndIdentityForShorterTail) {
    FilterProp filter = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->set_filter_prop(&filter);
    ASSERT_NE(parsedKeyframes("filters{0%{filter:brightness(.5)}50%{filter:brightness(1) saturate(3)}"
        "100%{filter:contrast(2)}}", "filters"), nullptr);
    setAnimationStyle(element, "animation:filters 1s linear -.25s both paused");
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    ASSERT_NE(filter.functions, nullptr);
    EXPECT_FLOAT_EQ(filter.functions->params.amount, .75f);
    ASSERT_NE(filter.functions->next, nullptr);
    EXPECT_EQ(filter.functions->next->type, FILTER_SATURATE);
    EXPECT_FLOAT_EQ(filter.functions->next->params.amount, 2.0f);
    css_animation_tick(scheduler->first, .7f);
    EXPECT_EQ(filter.functions->type, FILTER_BRIGHTNESS);
    css_animation_tick(scheduler->first, .8f);
    EXPECT_EQ(filter.functions->type, FILTER_CONTRAST);
    EXPECT_EQ(filter.functions->next, nullptr);
    animation_scheduler_cancel(scheduler, scheduler->first);
    EXPECT_EQ(filter.functions, nullptr);
}

TEST_F(AnimationTickTest, RegisteredCustomAnimationInheritsReachesFilterAndCancelsWithoutGrowth) {
    MockElement parent_mock, child_mock;
    DomElement* parent = createMockElement(&parent_mock);
    DomElement* child = createMockElement(&child_mock);
    child->parent = lam::up(static_cast<DomNode*>(parent));
    registerProperty("--light", "<number>", "1");
    ASSERT_NE(parsedKeyframes("light{from{--light:calc(.1 * 2)}to{--light:1}}", "light"), nullptr);
    setAnimationStyle(parent, "--light:.4;animation:light 1s linear -.5s both paused");
    layout.view = lam::up(static_cast<View*>(parent));
    layout.elmt = lam::up(parent);
    css_animation_resolve(parent, &layout);
    EXPECT_NEAR(customNumber(parent, "--light"), .6, .00001);
    EXPECT_NEAR(customNumber(child, "--light"), .6, .00001);
    CssDeclaration* declaration = css_parse_property_declaration("filter", 6, "brightness(var(--light))", 24, pool);
    ASSERT_NE(declaration, nullptr);
    layout.view = lam::up(static_cast<View*>(child));
    layout.elmt = lam::up(child);
    FilterFunction* filter = resolve_filter_value(&layout, CSS_PROPERTY_FILTER,
        resolve_var_function(&layout, declaration->value), pool);
    ASSERT_NE(filter, nullptr);
    EXPECT_NEAR(filter->params.amount, .6, .00001);
    AnimationInstance* instance = scheduler->first;
    ASSERT_NE(instance, nullptr);
    PoolStats before = {}, after = {};
    pool_get_detailed_stats(pool, &before);
    for (int i = 0; i < 200; i++) css_animation_tick(instance, i % 2 ? .25f : .75f);
    pool_get_detailed_stats(pool, &after);
    EXPECT_LE(after.live_bytes, before.live_bytes + 1024u);
    EXPECT_NEAR(customNumber(parent, "--light"), .4, .00001);
    EXPECT_TRUE(instance->layout_changed);
    animation_scheduler_cancel(scheduler, instance);
    EXPECT_NEAR(customNumber(parent, "--light"), .4, .00001);
}

TEST_F(AnimationTickTest, CustomAnimationKeepsNamesPriorityAndUnregisteredDiscreteValues) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    registerProperty("--Pulse", "<number>", "0");
    registerProperty("--pulse", "<number>", "0");
    ASSERT_NE(parsedKeyframes("custom{from{--Pulse:0;--pulse:10;--locked:0;--raw:10}"
        "to{--Pulse:4;--pulse:30;--locked:1;--raw:20}}", "custom"), nullptr);
    setAnimationStyle(element, "--locked:9!important;animation:custom 1s linear -.25s both paused");
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    EXPECT_DOUBLE_EQ(customNumber(element, "--Pulse"), 1);
    EXPECT_DOUBLE_EQ(customNumber(element, "--pulse"), 15);
    EXPECT_DOUBLE_EQ(customNumber(element, "--locked"), 9);
    EXPECT_DOUBLE_EQ(customNumber(element, "--raw"), 10);
    css_animation_tick(scheduler->first, .75f);
    EXPECT_DOUBLE_EQ(customNumber(element, "--Pulse"), 3);
    EXPECT_DOUBLE_EQ(customNumber(element, "--pulse"), 25);
    EXPECT_DOUBLE_EQ(customNumber(element, "--raw"), 20);
    EXPECT_DOUBLE_EQ(customNumber(element, "--locked"), 9);
    animation_scheduler_cancel(scheduler, scheduler->first);
    EXPECT_DOUBLE_EQ(customNumber(element, "--Pulse"), 0);
    EXPECT_EQ(css_compute_element_custom_property(pool, element, "--raw"), nullptr);
}

TEST_F(AnimationTickTest, RegisteredNeutralEndpointRecapturesAuthoredBaseAfterRestyle) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    registerProperty("--neutral", "<number>", "3");
    ASSERT_NE(parsedKeyframes("neutral{to{--neutral:11}}", "neutral"), nullptr);
    setAnimationStyle(element, "animation:neutral 1s linear -.5s both paused");
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    EXPECT_DOUBLE_EQ(customNumber(element, "--neutral"), 7);
    for (int i = 0; i < 5; i++) css_animation_resolve(element, &layout);
    EXPECT_DOUBLE_EQ(customNumber(element, "--neutral"), 7);
    animation_scheduler_cancel(scheduler, scheduler->first);
    EXPECT_DOUBLE_EQ(customNumber(element, "--neutral"), 3);
}

TEST_F(AnimationTickTest, CssRestylePreservesImplicitOpacityEndpoint) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    mock.in_line.opacity = 1.0f;
    ASSERT_NE(parsedKeyframes("fade{from{opacity:0}}", "fade"), nullptr);
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    const struct { const char* source; float opacity; } cases[] = {
        {"animation:fade 1s linear -.5s both paused", .5f},
        {"opacity:.6;animation:fade 1s linear -.5s both paused", .3f},
        {"--base:40%;opacity:var(--base);animation:fade 1s linear -.5s both paused", .2f},
        {"animation:fade 1s linear -.5s both paused", .5f}
    };
    for (const auto& test_case : cases) {
        SCOPED_TRACE(test_case.source);
        setAnimationStyle(element, test_case.source);
        for (unsigned repeat = 0; repeat < 4; repeat++) {
            css_animation_resolve(element, &layout);
            EXPECT_FLOAT_EQ(mock.in_line.opacity, test_case.opacity);
        }
    }
}

TEST_F(AnimationTickTest, CommaKeyframeSelectorsPreserveSourceOrderAndTiming) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssKeyframes* frames = parsedKeyframes("group{FROM,100%{opacity:.2}"
        "25%,75%{opacity:.8;animation-timing-function:steps(1)}"
        "75%{opacity:.6}50{opacity:0}101%,50%{opacity:0}}", "group");
    ASSERT_NE(frames, nullptr);
    ASSERT_EQ(frames->stop_count, 5);
    setAnimationStyle(element, "animation:group 1s linear -.5s both paused");
    layout.view = lam::up(static_cast<View*>(element));
    layout.elmt = lam::up(element);
    css_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);
    css_animation_tick(scheduler->first, .75f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .6f);
    css_animation_tick(scheduler->first, 1.0f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .2f);
}

TEST_F(AnimationTickTest, RegisteredDimensionsInterpolateCanonicalLengthsAndPercentages) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    registerProperty("--offset", "<length-percentage>", "0px");
    registerProperty("--count", "<integer>", "0");
    CssDeclaration* a = css_parse_property_declaration("--offset", 8, "20px", 4, pool);
    CssDeclaration* b = css_parse_property_declaration("--offset", 8, "50%", 3, pool);
    ASSERT_NE(a, nullptr);
    ASSERT_NE(b, nullptr);
    const CssValue* left = css_compute_custom_property_value(pool, element, "--offset", a->value);
    const CssValue* right = css_compute_custom_property_value(pool, element, "--offset", b->value);
    const CssValue* mixed = css_interpolate_custom_property_value(pool, element, "--offset", left, right, .5f);
    CssMathEvaluationContext evaluation = {};
    evaluation.preserve_percentages = true;
    CssMathResult result = css_math_evaluate(mixed, &evaluation);
    ASSERT_EQ(result.type, CSS_MATH_LENGTH_PERCENT);
    EXPECT_DOUBLE_EQ(result.value, 10);
    EXPECT_DOUBLE_EQ(result.percentage, 25);
    a = css_parse_property_declaration("--count", 7, "-2", 2, pool);
    b = css_parse_property_declaration("--count", 7, "3", 1, pool);
    left = css_compute_custom_property_value(pool, element, "--count", a->value);
    right = css_compute_custom_property_value(pool, element, "--count", b->value);
    mixed = css_interpolate_custom_property_value(pool, element, "--count", left, right, .5f);
    result = css_math_evaluate(mixed, &evaluation);
    EXPECT_DOUBLE_EQ(result.value, 1);
}

TEST_F(AnimationTickTest, FractionalIterationEndRestoresFilledEffectAfterRelayout) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssAnimProp config = defaultAnimProp("schedulerFade", 2.0f);
    config.iteration_count = .5;
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        opacityKeyframes(), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(scheduler, 1.0, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    EXPECT_EQ(instance->play_state, ANIM_PLAY_FINISHED);
    mock.in_line.opacity = 0.0f;
    animation_scheduler_tick(scheduler, 2.0, nullptr, true);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    EXPECT_EQ(scheduler->count, 1);
}

TEST_F(AnimationTickTest, BackwardsFillUsesDirectionAndZeroIterationsUseStart) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssAnimProp config = defaultAnimProp("schedulerFade", 1.0f);
    config.delay = 1.0f;
    config.direction = ANIM_DIR_REVERSE;
    config.fill_mode = ANIM_FILL_BOTH;
    config.iteration_count = 0.0;
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        opacityKeyframes(), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(scheduler, 0.0, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 1.0f);
    animation_scheduler_tick(scheduler, 1.0, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 1.0f);
    EXPECT_EQ(instance->play_state, ANIM_PLAY_FINISHED);
}

TEST_F(AnimationTickTest, RestyleUpdatesTimingPreservesStartAndCancelsRemovedNames) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    ASSERT_NE(opacityKeyframes(), nullptr);
    setAnimationStyle(element, "animation:schedulerFade 1s linear -.5s both paused");
    css_animation_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 1);
    AnimationInstance* instance = scheduler->first;
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    scheduler->current_time = 2.0;
    mock.in_line.opacity = 0.0f;
    setAnimationStyle(element, "animation:schedulerFade 2s linear -.5s both paused");
    css_animation_resolve(element, &layout);
    EXPECT_EQ(scheduler->first, instance);
    EXPECT_DOUBLE_EQ(instance->start_time, 0.0);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .25f);
    setAnimationStyle(element, "animation:none");
    css_animation_resolve(element, &layout);
    EXPECT_EQ(scheduler->count, 0);
    doc.state = nullptr;
}

TEST_F(AnimationTickTest, ComponentPriorityMapsLogicalAliasesAndBorderShorthands) {
    const struct { const char* style; CssPropertyCode component; CssPropertyCode winner; } cases[] = {
        {"margin-left:5px; margin-inline-start:2px!important", CSS_PROPERTY_MARGIN_LEFT,
            CSS_PROPERTY_MARGIN_INLINE_START},
        {"direction:rtl; margin-left:5px; margin-inline-start:2px!important",
            CSS_PROPERTY_MARGIN_LEFT, CSS_PROPERTY_MARGIN_LEFT},
        {"direction:rtl; margin-right:5px; margin-inline-start:2px!important",
            CSS_PROPERTY_MARGIN_RIGHT, CSS_PROPERTY_MARGIN_INLINE_START},
        {"writing-mode:vertical-rl; padding-right:5px; padding-block-start:2px!important",
            CSS_PROPERTY_PADDING_RIGHT, CSS_PROPERTY_PADDING_BLOCK_START},
        {"writing-mode:vertical-rl; direction:rtl; padding-bottom:5px; padding-inline-start:2px!important",
            CSS_PROPERTY_PADDING_BOTTOM, CSS_PROPERTY_PADDING_INLINE_START},
        {"writing-mode:vertical-rl; height:40px; inline-size:20px!important",
            CSS_PROPERTY_HEIGHT, CSS_PROPERTY_INLINE_SIZE},
        {"writing-mode:vertical-rl; min-height:40px; min-inline-size:20px!important",
            CSS_PROPERTY_MIN_HEIGHT, CSS_PROPERTY_MIN_INLINE_SIZE},
        {"writing-mode:vertical-rl; max-width:40px; max-block-size:20px!important",
            CSS_PROPERTY_MAX_WIDTH, CSS_PROPERTY_MAX_BLOCK_SIZE},
        {"left:5px; inset-inline:2px!important", CSS_PROPERTY_LEFT, CSS_PROPERTY_INSET_INLINE},
        {"border-left-width:5px; border-inline-start:2px solid red!important",
            CSS_PROPERTY_BORDER_LEFT_WIDTH, CSS_PROPERTY_BORDER_INLINE_START},
        {"border-left-color:blue; border-inline-color:red!important",
            CSS_PROPERTY_BORDER_LEFT_COLOR, CSS_PROPERTY_BORDER_INLINE_COLOR},
        {"border-left-width:5px; border-left-style:solid!important",
            CSS_PROPERTY_BORDER_LEFT_WIDTH, CSS_PROPERTY_BORDER_LEFT_WIDTH},
        {"background-color:red; background:green!important",
            CSS_PROPERTY_BACKGROUND_COLOR, CSS_PROPERTY_BACKGROUND},
        {"width:40px; all:initial!important", CSS_PROPERTY_WIDTH, CSS_PROPERTY_ALL}
    };
    for (const auto& sample : cases) {
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        setAnimationStyle(element, sample.style);
        CssDeclaration* winner = layout_cascaded_physical_declaration(element, sample.component);
        ASSERT_NE(winner, nullptr) << sample.style;
        EXPECT_EQ(winner->property_code, sample.winner) << sample.style;
    }
}

TEST_F(AnimationTickTest, ImportantPriorityRefreshesForCssAndWebEffects) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssKeyframes* keyframes = opacityKeyframes();
    ASSERT_NE(keyframes, nullptr);
    mock.in_line.opacity = .8f;
    setAnimationStyle(element, "opacity:.8!important;animation:schedulerFade 1s linear -.5s both paused");
    css_animation_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 1);
    AnimationInstance* instance = scheduler->first;
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);
    EXPECT_TRUE(((CssAnimState*)instance->state)->event_started);
    setAnimationStyle(element, "opacity:.8;animation:schedulerFade 1s linear -.5s both paused");
    css_animation_resolve(element, &layout);
    EXPECT_EQ(scheduler->first, instance);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    setAnimationStyle(element, "opacity:.8!important;animation:schedulerFade 1s linear -.5s both paused");
    mock.in_line.opacity = .8f;
    css_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);
    animation_scheduler_tick(scheduler, .75, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);

    CssWebAnimationState* web = createWebAnimation(element, keyframes, 1000.0);
    ASSERT_NE(web, nullptr);
    css_web_animation_set_current_time(web, 500.0);
    css_web_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);
    setAnimationStyle(element, "opacity:.8");
    css_web_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
}

TEST_F(AnimationTickTest, MeasurementSamplesExistingTransitionWithoutRetargeting) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    setAnimationStyle(element, "opacity:.2;transition:opacity 1s linear");
    mock.in_line.opacity = .2f;
    layout.run_mode = radiant::RunMode::ComputeSize;
    css_transition_resolve(element, &layout);
    EXPECT_EQ(element->transition_state_prop(), nullptr);

    layout.run_mode = radiant::RunMode::PerformLayout;
    css_transition_resolve(element, &layout);
    setAnimationStyle(element, "opacity:.8;transition:opacity 1s linear");
    mock.in_line.opacity = .8f;
    css_transition_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 1);
    AnimationInstance* original = scheduler->first;
    animation_scheduler_tick(scheduler, .5, nullptr);

    mock.in_line.opacity = .9f;
    layout.run_mode = radiant::RunMode::ComputeSize;
    css_transition_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 1);
    EXPECT_EQ(scheduler->first, original);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    auto* active = static_cast<CssTransitionState*>(original->state);
    EXPECT_FLOAT_EQ(active->to.value.f, .8f);
}

TEST_F(AnimationTickTest, TransitionsRetainPriorityAboveImportantDeclarations) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    setAnimationStyle(element, "opacity:.2!important;transition:opacity 1s linear");
    mock.in_line.opacity = .2f;
    css_transition_resolve(element, &layout);
    setAnimationStyle(element, "opacity:.8!important;transition:opacity 1s linear");
    mock.in_line.opacity = .8f;
    css_transition_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 1);
    EXPECT_EQ(scheduler->first->type, ANIM_CSS_TRANSITION);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    animation_scheduler_tick(scheduler, 1.0, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);
    EXPECT_EQ(scheduler->count, 0);
}

TEST(AnimationTiming, StepPositionsUseDefinedJumpBoundaries) {
    Pool* pool = pool_create();
    TimingFunction timing = {};
    timing.type = TIMING_STEPS;
    timing.steps.count = 4;
    timing.steps.position = STEP_JUMP_START;
    EXPECT_FLOAT_EQ(timing_function_eval(&timing, 0.0f), .25f);
    EXPECT_FLOAT_EQ(timing_function_eval(&timing, .25f), .5f);
    timing.steps.position = STEP_JUMP_BOTH;
    EXPECT_FLOAT_EQ(timing_function_eval(&timing, 0.0f), .2f);
    EXPECT_FLOAT_EQ(timing_function_eval(&timing, .25f), .4f);
    timing.steps.position = STEP_JUMP_NONE;
    EXPECT_FLOAT_EQ(timing_function_eval(&timing, .25f), 1.0f / 3.0f);
    EXPECT_FLOAT_EQ(timing_function_eval(&timing, .75f), 1.0f);
    EXPECT_TRUE(css_animation_parse_timing_function_text("steps(4,jump-none)", &timing, pool));
    EXPECT_EQ(timing.steps.position, STEP_JUMP_NONE);
    EXPECT_FALSE(css_animation_parse_timing_function_text("steps(1,jump-none)", &timing, pool));
    EXPECT_FALSE(css_animation_parse_timing_function_text("cubic-bezier(-1,0,1,1)", &timing, pool));
    EXPECT_FALSE(css_animation_parse_timing_function_text("linear trailing", &timing, pool));
    pool_destroy(pool);
}

TEST(AnimationTiming, PiecewiseLinearDistributesStopsPreservesJumpsAndOwnsCopies) {
    Pool* scratch = pool_create();
    Pool* retained = pool_create();
    const struct { const char* text; float t, expected; } cases[] = {
        {"linear(0,1)", 0, 0}, {"linear(0,1)", 1, 1},
        {"linear(0,.25,1)", .25f, .125f}, {"linear(0,.25,1)", .75f, .625f},
        {"linear(0,.25 25% 75%,1)", .125f, .125f},
        {"linear(0,.25 25% 75%,1)", .5f, .25f},
        {"linear(0,.25 25% 75%,1)", .875f, .625f},
        {"linear(0,0 50%,1 50%,1)", .5f, 1},
        {"linear(0,0 50%,1 50%,1)", .25f, 0},
        {"linear(0,0 50%,1 50%,1)", .75f, 1},
        {"linear(0 20%,.5 10%,1)", .2f, .5f},
        {"linear(0,150% 2,3)", 1.5f, 3},
        {"linear(0,25% 75% .5,1)", .5f, .5f},
        {"linear(0,1)", -.5f, -.5f}, {"linear(0,1)", 1.5f, 1.5f}
    };
    TimingFunction owned = {};
    for (const auto& c : cases) {
        SCOPED_TRACE(c.text);
        TimingFunction parsed = {};
        ASSERT_TRUE(css_animation_parse_timing_function_text(c.text, &parsed, scratch));
        ASSERT_EQ(parsed.type, TIMING_PIECEWISE_LINEAR);
        EXPECT_FLOAT_EQ(timing_function_eval(&parsed, c.t), c.expected);
        ASSERT_TRUE(timing_function_assign(retained, &owned, &parsed));
        EXPECT_NE(owned.piecewise.points, parsed.piecewise.points);
    }
    const char* invalid[] = {"linear()", "linear(1)", "linear(0,)", "linear(,1)",
        "linear(0,,1)", "linear(0 10% 20% 30%,1)", "linear(0 1,1)",
        "linear(10% 0 20%,1)", "linear(0px,1)", "linear(0;1)", "linear(0,red)"};
    for (const char* text : invalid) {
        SCOPED_TRACE(text);
        TimingFunction parsed = {};
        EXPECT_FALSE(css_animation_parse_timing_function_text(text, &parsed, scratch));
    }
    pool_destroy(scratch);
    EXPECT_FLOAT_EQ(timing_function_eval(&owned, .5f), .5f);
    timing_function_clear(retained, &owned);
    PoolStats stats = {};
    pool_get_detailed_stats(retained, &stats);
    EXPECT_EQ(stats.live_bytes, 0u);
    EXPECT_EQ(stats.allocation_count, stats.free_count);
    pool_destroy(retained);
}

TEST_F(MotionCascadeTest, PiecewiseLinearComputedListsExpandAndClampInputPositions) {
    apply("animation-timing-function:linear(0,.25 25% 75%,1),linear(0 20%,.5 10%,1)");
    expect_computed(CSS_PROPERTY_ANIMATION_TIMING_FUNCTION,
        "linear(0 0%, 0.25 25%, 0.25 75%, 1 100%), linear(0 20%, 0.5 20%, 1 100%)");
    apply("transition-timing-function:linear(0,.25,1)");
    expect_computed(CSS_PROPERTY_TRANSITION_TIMING_FUNCTION,
        "linear(0 0%, 0.25 50%, 1 100%)");
}

TEST_F(AnimationTickTest, TransitionListsUseLastMatchRepeatAndPreserveUnknownSlots) {
    const struct { const char* style; float opacity; } cases[] = {
        {"transition:opacity 1s linear -.5s;transition-duration:2s", .25f},
        {"transition:all 1s linear -.5s,opacity 2s linear -.5s", .25f},
        {"transition-property:width,unknown-target,opacity;transition-duration:1s,2s,4s;"
         "transition-delay:-.5s;transition-timing-function:linear", .125f},
        {"transition-property:width,height,min-width,max-width,min-height,max-height,"
         "color,background-color,aspect-ratio,opacity;transition-duration:1s,2s;"
         "transition-delay:-.5s;transition-timing-function:linear", .25f},
        {"transition:none;transition-duration:1s;transition-delay:-.5s", 1.0f},
        {"transition:opacity 2s linear -.5s;transition:opacity 1px", .25f},
        {"transition:opacity -.5s 2s linear", .25f},
        {"--motion:opacity 2s linear -.5s;transition:var(--motion)", .25f}
    };
    for (const auto& test_case : cases) {
        SCOPED_TRACE(test_case.style);
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        setAnimationStyle(element, test_case.style);
        css_transition_resolve(element, &layout);
        mock.in_line.opacity = 1.0f;
        css_transition_resolve(element, &layout);
        EXPECT_FLOAT_EQ(mock.in_line.opacity, test_case.opacity);
        while (scheduler->first) animation_scheduler_cancel(scheduler, scheduler->first);
    }
    doc.state = nullptr;
}

TEST_F(AnimationTickTest, TransitionRestyleRetargetsCancelsAndReleasesCompletedEffects) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    setAnimationStyle(element, "transition:opacity 1s linear");
    css_transition_resolve(element, &layout);
    mock.in_line.opacity = 1.0f;
    css_transition_resolve(element, &layout);
    animation_scheduler_tick(scheduler, .25, nullptr);
    ASSERT_FLOAT_EQ(mock.in_line.opacity, .25f);
    mock.in_line.opacity = .5f;
    // a CSS animation restyle must not overwrite the new transition target.
    css_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    css_transition_resolve(element, &layout);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .3125f);
    animation_scheduler_tick(scheduler, 1.25, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    EXPECT_EQ(scheduler->count, 0);
    mock.in_line.opacity = 0.0f;
    css_transition_resolve(element, &layout);
    animation_scheduler_tick(scheduler, 1.5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .375f);
    mock.in_line.opacity = 0.0f;
    setAnimationStyle(element, "transition:none");
    css_transition_resolve(element, &layout);
    EXPECT_EQ(scheduler->count, 0);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.0f);
}

TEST_F(AnimationTickTest, CalculatedTimeAndPiecewiseAnimationRetainClockAcrossCurveChanges) {
    TransformProp transform = {};
    FontProp font = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    font.font_size = 10.0f;
    setTransformContext(element, &transform, &font);
    ASSERT_NE(parsedKeyframes("motion{from{opacity:0;transform:translateX(0px)}"
        "to{opacity:1;transform:translateX(100px)}}", "motion"), nullptr);
    setAnimationStyle(element,
        "--time:500ms;animation:motion calc(var(--time) * 4) linear(0,.25,1) both");
    css_animation_resolve(element, &layout);
    AnimationInstance* instance = scheduler->first;
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .125f);
    EXPECT_FLOAT_EQ(radiant::compute_transform_matrix(transform.functions, 40, 10, 0, 0).e13, 12.5f);
    animation_scheduler_tick(scheduler, 1, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .25f);
    setAnimationStyle(element,
        "--time:1s;animation:motion calc(var(--time) * 4) linear(0,.5 25% 75%,1) both");
    css_animation_resolve(element, &layout);
    EXPECT_EQ(scheduler->first, instance);
    EXPECT_DOUBLE_EQ(instance->start_time, 0);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    animation_scheduler_tick(scheduler, 2, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    EXPECT_FLOAT_EQ(radiant::compute_transform_matrix(transform.functions, 40, 10, 0, 0).e13, 50);
    setAnimationStyle(element, "animation:none");
    css_animation_resolve(element, &layout);
    EXPECT_EQ(scheduler->count, 0);
}

TEST_F(AnimationTickTest, CalculatedPiecewiseTransitionRetargetsFromItsVisibleSample) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    setAnimationStyle(element, "transition:opacity calc(500ms * 4) linear(0,.25,1)");
    css_transition_resolve(element, &layout);
    mock.in_line.opacity = 1;
    css_transition_resolve(element, &layout);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .125f);
    mock.in_line.opacity = .5f;
    setAnimationStyle(element, "transition:opacity calc(250ms * 4) linear(0,.5 25% 75%,1)");
    css_transition_resolve(element, &layout);
    animation_scheduler_tick(scheduler, .75, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .3125f);
    animation_scheduler_tick(scheduler, 1.5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    EXPECT_EQ(scheduler->count, 0);
    mock.in_line.opacity = 0;
    css_transition_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 1);
    setAnimationStyle(element, "transition:none");
    mock.in_line.opacity = 0;
    css_transition_resolve(element, &layout);
    EXPECT_EQ(scheduler->count, 0);
}

TEST_F(AnimationTickTest, TransitionComputedListsKeepAuthoredLengthsAndShorthandCascade) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    setAnimationStyle(element,
        "--motion:opacity 1s linear -.5s,width 2s ease;transition:var(--motion);"
        "transition-duration:250ms,3s,5s;transition-property:width,unknown-target,opacity");
    const struct { CssPropertyCode property; const char* expected; } cases[] = {
        {CSS_PROPERTY_TRANSITION_DURATION, "0.25s, 3s, 5s"},
        {CSS_PROPERTY_TRANSITION_DELAY, "-0.5s, 0s"},
        {CSS_PROPERTY_TRANSITION_PROPERTY, "width, unknown-target, opacity"},
        {CSS_PROPERTY_TRANSITION_TIMING_FUNCTION, "linear, ease"}
    };
    for (const auto& test_case : cases) {
        char text[256];
        ASSERT_TRUE(css_prop_serialize_computed(element, test_case.property, 0, text, sizeof(text)));
        EXPECT_STREQ(text, test_case.expected);
    }
}

TEST_F(AnimationTickTest, TransitionDelayHoldsStartAndZeroDurationUsesCombinedTime) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    setAnimationStyle(element, "transition:opacity 0s linear .5s");
    css_transition_resolve(element, &layout);
    mock.in_line.opacity = 1.0f;
    css_transition_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 1);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.0f);
    animation_scheduler_tick(scheduler, .49, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.0f);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 1.0f);
    EXPECT_EQ(scheduler->count, 0);
    setAnimationStyle(element, "transition:opacity 1s linear -2s");
    mock.in_line.opacity = 0.0f;
    css_transition_resolve(element, &layout);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.0f);
    EXPECT_EQ(scheduler->count, 0);
}

TEST_F(AnimationTickTest, OpacityAnimation) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);

    CssAnimatedProp prop_from = {};
    prop_from.property_code = CSS_PROPERTY_OPACITY;
    prop_from.value_type = ANIM_VAL_FLOAT;
    prop_from.value.f = 0.0f;

    CssAnimatedProp prop_to = {};
    prop_to.property_code = CSS_PROPERTY_OPACITY;
    prop_to.value_type = ANIM_VAL_FLOAT;
    prop_to.value.f = 1.0f;

    CssKeyframeStop stops[2];
    stops[0] = {0.0f, lam::own_arr(&prop_from), 1, NULL};
    stops[1] = {1.0f, lam::own_arr(&prop_to), 1, NULL};

    CssKeyframes kf = {lam::up("testFade"), lam::own_arr(stops), 2};

    CssAnimProp ap = defaultAnimProp("testFade", 1.0f);
    AnimationInstance* inst = css_animation_create(scheduler, element, &ap, &kf, 0.0, pool);
    ASSERT_NE(inst, nullptr);
    EXPECT_EQ(inst->type, ANIM_CSS_ANIMATION);

    css_animation_tick(inst, 0.0f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.0f);

    css_animation_tick(inst, 0.5f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.5f);

    css_animation_tick(inst, 1.0f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 1.0f);

    Runtime runtime = {};
    runtime_init(&runtime);
    // roots unwind before runtime cleanup, including assertion failures (D6.3.3).
    struct EventRuntimeCleanup {
        Runtime* runtime;
        DomDocument** document;
        ~EventRuntimeCleanup() {
            dom_events_reset();
            dom_set_document(nullptr);
            if (*document) (*document)->js.runtime = nullptr;
            runtime_cleanup(runtime);
        }
    } cleanup = {&runtime, &event_document};
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "null;", 5,
        "css-animation-events.js", nullptr)));
    Input* input = Input::create(pool);
    ASSERT_NE(input, nullptr);
    // production event wrappers require the document's lifecycle and style owners.
    event_document = dom_document_create(input);
    ASSERT_NE(event_document, nullptr);
    // samples use the test clock; draining JS events must not advance it by wall time.
    document_state.animation_scheduler = nullptr;
    event_document->state = lam::up(&document_state);
    event_document->js.runtime = &runtime;
    ui.document = lam::up(event_document);
    element = DomElement::create(event_document, "div", nullptr);
    ASSERT_NE(element, nullptr);
    element->in_line = lam::view_ref(&mock.in_line);
    element->set_styles_resolved(true);
    event_document->root = lam::up(element);
    dom_set_document(event_document);
    RootFrame roots(2);
    Rooted<Item> target(roots, dom_wrap_element(element));
    Rooted<Item> callback(roots, js_new_native_function(record_animation_event));
    const char* types[] = {"animationstart", "animationend", "animationiteration", "animationcancel"};
    for (const char* type : types)
        ASSERT_FALSE(item_is_error(dom_add_event_listener(target.get(), js_name_item(type),
            callback.get(), ItemNull)));

    animation_events = {};
    ap.delay = 1.0f;
    ap.fill_mode = ANIM_FILL_BOTH;
    AnimationInstance* delayed = css_animation_create(scheduler, element, &ap, &kf, 0.0, pool);
    ASSERT_NE(delayed, nullptr);
    ((CssAnimState*)delayed->state)->ui_context = &ui;
    animation_instance_sample(delayed, 0.0);
    js_event_loop_drain();
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.0f);
    EXPECT_EQ(animation_events.starts, 0u);
    animation_instance_sample(delayed, 1.5);
    js_event_loop_drain();
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.5f);
    EXPECT_EQ(animation_events.starts, 1u);
    animation_instance_pause(delayed, 1.5);
    animation_scheduler_cancel(scheduler, delayed);
    js_event_loop_drain();
    EXPECT_EQ(animation_events.cancels, 1u);
    EXPECT_DOUBLE_EQ(animation_events.elapsed, 0.5);

    animation_events = {};
    ap.duration = 2.0f;
    ap.delay = -1.5f;
    AnimationInstance* negative = css_animation_create(scheduler, element, &ap, &kf, 0.0, pool);
    ASSERT_NE(negative, nullptr);
    ((CssAnimState*)negative->state)->ui_context = &ui;
    animation_instance_sample(negative, 0.0);
    js_event_loop_drain();
    EXPECT_EQ(animation_events.starts, 1u);
    EXPECT_DOUBLE_EQ(animation_events.elapsed, 1.5);
    animation_scheduler_cancel(scheduler, negative);
    js_event_loop_drain();

    animation_events = {};
    ap.duration = 0.0f;
    ap.delay = 0.0f;
    ap.fill_mode = ANIM_FILL_NONE;
    AnimationInstance* instant = css_animation_create(scheduler, element, &ap, &kf, 0.0, pool);
    ASSERT_NE(instant, nullptr);
    ((CssAnimState*)instant->state)->ui_context = &ui;
    animation_instance_sample(instant, 0.0);
    css_animation_finish(instant);
    js_event_loop_drain();
    EXPECT_EQ(animation_events.starts, 1u);
    EXPECT_EQ(animation_events.ends, 1u);
    EXPECT_EQ(animation_events.iterations, 0u);
    EXPECT_DOUBLE_EQ(animation_events.elapsed, 0.0);

    for (const char* type : types)
        dom_remove_event_listener(target.get(), js_name_item(type), callback.get(), ItemNull);
    event_document->js_has_dom_realm = false;
    // pointerup collides with animationstart; doom_blur with animationiteration.
    // A prefilter hit alone must not retain tasks for either unobserved event.
    TemplateHandlerEntry collision_handlers[2] = {};
    collision_handlers[0].event_name = "pointerup";
    collision_handlers[0].next = &collision_handlers[1];
    collision_handlers[1].event_name = "doom_blur";
    TemplateEntry collision_entry = {};
    collision_entry.handlers = collision_handlers;
    collision_entry.handler_event_mask = UINT64_MAX;
    TemplateRegistry collision_registry = {};
    collision_registry.first = &collision_entry;
    collision_registry.author_event_mask = UINT64_MAX;
    TemplateRegistry* saved_registry = g_template_registry;
    struct RestoreRegistry {
        TemplateRegistry* saved;
        ~RestoreRegistry() { g_template_registry = saved; }
    } restore_registry = {saved_registry};
    g_template_registry = &collision_registry;
    EXPECT_TRUE(template_registry_has_author_handler(g_template_registry, "pointerup"));
    EXPECT_FALSE(template_registry_has_author_handler(g_template_registry, "animationstart"));
    ap.duration = .25f;
    ap.iteration_count = -1;
    AnimationInstance* unobserved = css_animation_create(scheduler, element, &ap, &kf, 0.0, pool);
    ASSERT_NE(unobserved, nullptr);
    ((CssAnimState*)unobserved->state)->ui_context = &ui;
    animation_instance_sample(unobserved, 1.0);
    js_event_loop_drain();
    size_t before_bytes = 0, before_count = 0;
    pool_get_stats(context->pool, &before_bytes, &before_count);
    for (unsigned i = 1; i <= 2048; i++) {
        animation_instance_sample(unobserved, 1.0 + i * .25);
        js_event_loop_drain();
    }
    size_t after_bytes = 0, after_count = 0;
    pool_get_stats(context->pool, &after_bytes, &after_count);
    // D5.5.1: unobserved Lambda-document events retain no timer shapes.
    EXPECT_EQ(after_bytes, before_bytes);
    EXPECT_EQ(after_count, before_count);
}

TEST_F(AnimationTickTest, ColorAnimation) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);

    CssAnimatedProp prop_from = {};
    memset(&prop_from, 0, sizeof(prop_from));
    prop_from.property_code = CSS_PROPERTY_COLOR;
    prop_from.value_type = ANIM_VAL_COLOR;
    prop_from.value.color.r = 255; prop_from.value.color.a = 255;

    CssAnimatedProp prop_to = {};
    memset(&prop_to, 0, sizeof(prop_to));
    prop_to.property_code = CSS_PROPERTY_COLOR;
    prop_to.value_type = ANIM_VAL_COLOR;
    prop_to.value.color.b = 255; prop_to.value.color.a = 255;

    CssKeyframeStop stops[2];
    stops[0] = {0.0f, lam::own_arr(&prop_from), 1, NULL};
    stops[1] = {1.0f, lam::own_arr(&prop_to), 1, NULL};

    CssKeyframes kf = {lam::up("colorAnim"), lam::own_arr(stops), 2};

    CssAnimProp ap = defaultAnimProp("colorAnim", 1.0f);
    AnimationInstance* inst = css_animation_create(scheduler, element, &ap, &kf, 0.0, pool);
    ASSERT_NE(inst, nullptr);

    css_animation_tick(inst, 0.5f);
    EXPECT_EQ(mock.in_line.color.r, 128);
    EXPECT_EQ(mock.in_line.color.g, 0);
    EXPECT_EQ(mock.in_line.color.b, 128);
    EXPECT_EQ(mock.in_line.color.a, 255);
}

TEST_F(AnimationTickTest, NeutralOpacityAndColorEndpointsKeepUnderlyingValues) {
    const struct {
        const char* rule;
        float opacity;
        Color color;
        Color background;
    } cases[] = {
        {"neutral{to{opacity:1}}", .6f, {0xFF008000}, {0xFF008000}},
        {"neutral{from{opacity:0}}", .1f, {0xFF008000}, {0xFF008000}},
        {"neutral{50%{opacity:1}}", 1.0f, {0xFF008000}, {0xFF008000}},
        {"neutral{to{color:blue}}", .2f, {0xFF804000}, {0xFF008000}},
        {"neutral{from{color:red}}", .2f, {0xFF004080}, {0xFF008000}},
        {"neutral{to{background-color:blue}}", .2f, {0xFF008000}, {0xFF804000}},
        {"neutral{from{background-color:red}}", .2f, {0xFF008000}, {0xFF004080}},
        {"neutral{from{opacity:0}to{background-color:blue}}", .1f,
            {0xFF008000}, {0xFF804000}}
    };
    for (const auto& test_case : cases) {
        SCOPED_TRACE(test_case.rule);
        BoundaryProp boundary = {};
        BackgroundProp background = {};
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        mock.in_line.opacity = .2f;
        mock.in_line.color = Color{0xFF008000};
        mock.in_line.has_color = true;
        background.color = Color{0xFF008000};
        boundary.background = lam::own(&background);
        element->bound = lam::view_prop(&boundary);
        CssAnimProp config = defaultAnimProp("neutral", 1.0f);
        AnimationInstance* instance = css_animation_create(scheduler, element, &config,
            parsedKeyframes(test_case.rule, "neutral"), 0.0, pool);
        ASSERT_NE(instance, nullptr);
        for (int repeat = 0; repeat < 2; repeat++) {
            css_animation_tick(instance, .5f);
            EXPECT_FLOAT_EQ(mock.in_line.opacity, test_case.opacity);
            EXPECT_EQ(mock.in_line.color.c, test_case.color.c);
            EXPECT_EQ(background.color.c, test_case.background.c);
        }
        animation_scheduler_cancel(scheduler, instance);
    }
}

TEST_F(AnimationTickTest, GeometryProbeSamplesWithoutAdvancingTheRetainedTimeline) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssAnimProp config = defaultAnimProp("schedulerFade", 2.0f);
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        opacityKeyframes(), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    ((CssAnimState*)instance->state)->suppress_events = true;
    AnimationInstance before = *instance;
    animation_instance_sample(instance, 1.0, true);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
    animation_instance_sample(instance, 3.0, true);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 1.0f);
    EXPECT_EQ(instance->play_state, before.play_state);
    EXPECT_DOUBLE_EQ(instance->start_time, before.start_time);
    EXPECT_DOUBLE_EQ(instance->sample_time, before.sample_time);
    EXPECT_DOUBLE_EQ(instance->active_time, before.active_time);
    EXPECT_DOUBLE_EQ(instance->current_iteration, before.current_iteration);
    EXPECT_EQ(instance->sampled, before.sampled);
    EXPECT_EQ(instance->finish_notified, before.finish_notified);
    EXPECT_EQ(scheduler->count, 1);
    animation_instance_sample(instance, 1.0);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .5f);
}

TEST(CssContainerIdentity, FlatTreeParentUsesShadowHostsAndNamedSlotAssignments) {
    unsigned destroyed = 0;
    DomDocument* document = cssom_create_owned_document(&destroyed);
    ASSERT_NE(document, nullptr);
    struct Cleanup {DomDocument* document; ~Cleanup() {free_document(document);}} cleanup = {document};
    MarkBuilder builder(document->input);
    auto create = [&](const char* tag) {
        Item source = builder.element(tag).final();
        return DomElement::create(document, tag, source.element);
    };
    DomElement* host = create("div");
    DomElement* shadow = create("#document-fragment");
    DomElement* slot = create("slot");
    DomElement* fallback = create("span");
    DomElement* child = create("div");
    ASSERT_NE(host, nullptr); ASSERT_NE(shadow, nullptr); ASSERT_NE(slot, nullptr);
    ASSERT_NE(fallback, nullptr); ASSERT_NE(child, nullptr);
    ASSERT_TRUE(document->root->append_child(host));
    host->set_shadow_root_element(shadow);
    shadow->set_shadow_host_element(host);
    ASSERT_TRUE(shadow->append_child(slot));
    ASSERT_TRUE(slot->append_child(fallback));
    EXPECT_EQ(dom_flat_tree_parent(slot), host);
    EXPECT_EQ(dom_flat_tree_parent(fallback), slot);
    ASSERT_TRUE(host->append_child(child));
    EXPECT_EQ(dom_flat_tree_parent(child), slot);
    EXPECT_EQ(dom_flat_tree_parent(fallback), nullptr);
    ASSERT_TRUE(child->set_attribute("slot", "missing"));
    EXPECT_EQ(dom_flat_tree_parent(child), nullptr);
    EXPECT_EQ(dom_flat_tree_parent(fallback), slot);
    ASSERT_TRUE(slot->set_attribute("name", "missing"));
    EXPECT_EQ(dom_flat_tree_parent(child), slot);
    EXPECT_EQ(dom_flat_tree_parent(slot), host);
}

TEST_F(AnimationTickTest, MissingStopsUsePropertyIntervalsAndInteriorNeutralEndpoints) {
    BlockProp sizing = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    sizing.given_width = 80.0f;
    element->blk = lam::view_prop(&sizing);
    mock.in_line.opacity = .8f;
    CssAnimProp config = defaultAnimProp("sparse", 1.0f);
    setAnimationStyle(element, "animation:sparse 1s linear forwards");
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        parsedKeyframes("sparse{0%{opacity:0}25%{width:40px}75%{width:60px}100%{opacity:1}}",
            "sparse"), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    css_animation_resolve(element, &layout);
    const struct { float progress, opacity, width; } samples[] = {
        {.125f, .125f, 60.0f}, {.5f, .5f, 50.0f}, {.875f, .875f, 70.0f}
    };
    for (const auto& sample : samples) {
        css_animation_tick(instance, sample.progress);
        EXPECT_FLOAT_EQ(mock.in_line.opacity, sample.opacity);
        EXPECT_FLOAT_EQ(sizing.given_width, sample.width);
    }
}

TEST_F(AnimationTickTest, CssEasingAppliesWithinEachPropertyInterval) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssAnimProp config = defaultAnimProp("interval", 1.0f);
    config.timing = TIMING_EASE_IN;
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        parsedKeyframes("interval{from{opacity:0}50%{opacity:.8;animation-timing-function:ease-out}"
            "to{opacity:1}}", "interval"), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(scheduler, .25, nullptr);
    EXPECT_NEAR(mock.in_line.opacity, .8f * timing_function_eval(&TIMING_EASE_IN, .5f), .00001f);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);
    animation_scheduler_tick(scheduler, .75, nullptr);
    EXPECT_NEAR(mock.in_line.opacity, .8f + .2f * timing_function_eval(&TIMING_EASE_OUT, .5f), .00001f);
}

TEST_F(AnimationTickTest, LengthCompositionUsesAuthoredEndpointsBeforeInterpolation) {
    const struct { const char* rule; float expected; } cases[] = {
        {"compose{to{width:20px;animation-composition:add}}", 50.0f},
        {"compose{from{width:20px;animation-composition:add}}", 50.0f},
        {"compose{from{width:10px;animation-composition:add}to{width:20px}}", 35.0f}
    };
    for (const auto& sample : cases) {
        SCOPED_TRACE(sample.rule);
        BlockProp sizing = {};
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        sizing.given_width = 40.0f;
        element->blk = lam::view_prop(&sizing);
        CssAnimProp config = defaultAnimProp("compose", 1.0f);
        setAnimationStyle(element, "animation:compose 1s linear forwards");
        AnimationInstance* instance = css_animation_create(scheduler, element, &config,
            parsedKeyframes(sample.rule, "compose"), 0.0, pool);
        ASSERT_NE(instance, nullptr);
        css_animation_resolve(element, &layout);
        css_animation_tick(instance, .5f);
        EXPECT_FLOAT_EQ(sizing.given_width, sample.expected);
        animation_scheduler_cancel(scheduler, instance);
    }
}

TEST_F(AnimationTickTest, EqualOffsetsCascadePropertyAndTimingDescriptors) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssAnimProp config = defaultAnimProp("cascade", 1.0f);
    config.timing = TIMING_EASE_IN;
    AnimationInstance* instance = css_animation_create(scheduler, element, &config,
        parsedKeyframes("cascade{from{opacity:0}50%{opacity:.7}50%{opacity:.8}"
            "50%{animation-timing-function:ease-out;animation-timing-function:linear!important}"
            "to{opacity:1}}", "cascade"), 0.0, pool);
    ASSERT_NE(instance, nullptr);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .8f);
    animation_scheduler_tick(scheduler, .75, nullptr);
    EXPECT_NEAR(mock.in_line.opacity, .8f + .2f * timing_function_eval(&TIMING_EASE_OUT, .5f), .00001f);
}

TEST_F(AnimationTickTest, WebEasingPrecedesPropertyIntervalSampling) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    CssWebAnimationState* effect = createWebAnimation(element,
        parsedKeyframes("web{from{opacity:0}50%{opacity:.8}to{opacity:1}}", "web"),
        1000.0, &TIMING_EASE_IN);
    ASSERT_NE(effect, nullptr);
    css_web_animation_set_current_time(effect, 500.0);
    css_web_animation_resolve(element, &layout);
    EXPECT_NEAR(mock.in_line.opacity, 1.6f * timing_function_eval(&TIMING_EASE_IN, .5f), .00001f);
}

TEST_F(AnimationTickTest, PiecewiseWebEasingSurvivesParserPoolRetirement) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    Pool* source = pool_create();
    TimingFunction timing = {};
    ASSERT_TRUE(css_animation_parse_timing_function_text("linear(0,.25,1)", &timing, source));
    CssWebAnimationState* effect = createWebAnimation(element,
        opacityKeyframes(), 1000, &timing);
    ASSERT_NE(effect, nullptr);
    EXPECT_NE(effect->timing.easing.piecewise.points, timing.piecewise.points);
    pool_destroy(source);
    css_web_animation_set_current_time(effect, 500);
    css_web_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, .25f);
    css_web_animation_cancel(effect);
    EXPECT_FALSE(effect->current_time_resolved);
}

TEST_F(AnimationTickTest, NeutralTransformsCopyUnderlyingListsAndPadWithIdentity) {
    const struct { bool has_base, ends_none; } cases[] = {
        {false, false}, {true, false}, {false, true}, {true, true}
    };
    for (const auto& sample : cases) {
        TransformProp transform = {};
        TransformFunction source = {};
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        source.type = TRANSFORM_TRANSLATEX;
        source.params.translate.x = 10.0f;
        source.translate_x_percent = source.translate_y_percent = NAN;
        if (sample.has_base) transform.functions = lam::shared(&source);
        element->ext->transform = lam::view_prop(&transform);
        CssAnimProp config = defaultAnimProp("neutralTransform", 1.0f);
        AnimationInstance* instance = css_animation_create(scheduler, element, &config,
            parsedKeyframes(sample.ends_none
                ? "neutralTransform{from{transform:translateX(20px) scale(3)}to{transform:none}}"
                : "neutralTransform{to{transform:translateX(20px) scale(3)}}",
                "neutralTransform"), 0.0, pool);
        ASSERT_NE(instance, nullptr);
        // retained snapshots must survive mutation or replacement of view-owned functions.
        source.params.translate.x = 500.0f;
        css_animation_tick(instance, .5f);
        ASSERT_NE(transform.functions, nullptr);
        EXPECT_FLOAT_EQ(transform.functions->params.translate.x,
            sample.has_base && !sample.ends_none ? 15.0f : 10.0f);
        ASSERT_NE(transform.functions->next, nullptr);
        EXPECT_FLOAT_EQ(transform.functions->next->params.scale.x, 2.0f);
        EXPECT_FLOAT_EQ(transform.functions->next->params.scale.y, 2.0f);
        EXPECT_EQ(transform.functions_owner, TRANSFORM_FUNCTIONS_DOCUMENT_POOL);
        animation_scheduler_cancel(scheduler, instance);
    }
}

TEST_F(AnimationTickTest, TypedTransformEndpointsKeepUnitsAndPercentageComponents) {
    const struct { const char* rule; float x, scale; } cases[] = {
        {"from{transform:translateX(0%)}to{transform:translateX(100%)}", 20.0f, 1.0f},
        {"from{transform:translateX(0em)}to{transform:translateX(4em)}", 20.0f, 1.0f},
        {"from{transform:translateX(0px)}to{transform:translateX(var(--end))}", 20.0f, 1.0f},
        {"from{transform:scale(50%)}to{transform:scale(150%)}", 0.0f, 1.0f},
        {"from{transform:translateX(10px)}to{transform:translateX(100%)}", 25.0f, 1.0f},
        {"from{transform:translateX(1in)}to{transform:translateX(2in)}", 144.0f, 1.0f}
    };
    for (const auto& test_case : cases) {
        SCOPED_TRACE(test_case.rule);
        TransformProp transform = {};
        FontProp font = {};
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        font.font_size = 10.0f;
        setTransformContext(element, &transform, &font);
        StrBuf* content = strbuf_new();
        strbuf_append_format(content, "typedTransform{%s}", test_case.rule);
        ASSERT_NE(parsedKeyframes(content->str, "typedTransform"), nullptr);
        strbuf_free(content);
        setAnimationStyle(element, "--end:40px;animation:typedTransform 1s linear -.5s both paused");
        css_animation_resolve(element, &layout);
        ASSERT_NE(transform.functions, nullptr);
        RdtMatrix matrix = radiant::compute_transform_matrix(transform.functions,
            element->width, element->height, 0.0f, 0.0f);
        EXPECT_FLOAT_EQ(matrix.e13, test_case.x);
        EXPECT_FLOAT_EQ(matrix.e11, test_case.scale);
        while (scheduler->first) animation_scheduler_cancel(scheduler, scheduler->first);
    }
}

TEST_F(AnimationTickTest, TransformMathSpatialPrimitivesAndMatricesSampleComputedValues) {
    const struct {
        const char* from; const char* to;
        float x, y, xx, yy, zz, xy, yx, yz, zy;
    } cases[] = {
        {"scale(calc(0%))", "scale(calc(100%))", 0,0,.5f,.5f,1,0,0,0,0},
        {"rotate(calc(0deg))", "rotate(calc(.25turn))", 0,0,.7071068f,.7071068f,1,-.7071068f,.7071068f,0,0},
        {"translate3d(0px,0px,0px)", "translate3d(40px,20px,10px)", 20,10,1,1,1,0,0,0,0},
        {"scale3d(1,1,1)", "scale3d(3,3,3)", 0,0,2,2,2,0,0,0,0},
        {"rotateX(0deg)", "rotateX(90deg)", 0,0,1,.7071068f,.7071068f,0,0,-.7071068f,.7071068f},
        {"translateX(10px)", "translateY(20px)", 5,10,1,1,1,0,0,0,0},
        {"matrix(1,0,0,1,0,0)", "matrix(3,0,0,3,0,0)", 0,0,2,2,1,0,0,0,0},
        {"rotate(0deg)", "translateX(40px)", 20,0,1,1,1,0,0,0,0},
        {"translateX(calc(1em + 1in))", "translateX(calc(3em + 2in))", 164,0,1,1,1,0,0,0,0},
        {"scaleX(1)", "scaleY(3)", 0,0,1,2,1,0,0,0,0},
        {"rotate(0deg) translateX(0px)", "translateX(40px) scale(3)", 20,0,2,2,1,0,0,0,0}
    };
    for (const auto& sample : cases) {
        SCOPED_TRACE(sample.to);
        TransformProp transform = {};
        FontProp font = {};
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        font.font_size = 10.0f;
        setTransformContext(element, &transform, &font);
        StrBuf* content = strbuf_new();
        strbuf_append_format(content, "spatial{from{transform:%s}to{transform:%s}}", sample.from, sample.to);
        ASSERT_NE(parsedKeyframes(content->str, "spatial"), nullptr);
        strbuf_free(content);
        setAnimationStyle(element, "animation:spatial 1s linear -.5s both paused");
        css_animation_resolve(element, &layout);
        RdtMatrix4 matrix = radiant::compute_transform_matrix_3d(transform.functions, 40.0f, 10.0f, 0.0f, 0.0f);
        const int indices[] = {3,7,0,5,10,1,4,6,9};
        const float expected[] = {sample.x,sample.y,sample.xx,sample.yy,sample.zz,
            sample.xy,sample.yx,sample.yz,sample.zy};
        for (int index = 0; index < 9; index++)
            EXPECT_NEAR(matrix.values[indices[index]], expected[index], .00001f);
        if (strcmp(sample.to, "translate3d(40px,20px,10px)") == 0)
            EXPECT_FLOAT_EQ(matrix.values[11], 5.0f);
        EXPECT_NEAR(scheduler->last->bounds[0], sample.x + fminf(0.0f, sample.xx * 40.0f) +
            fminf(0.0f, sample.xy * 10.0f), .00001f);
        EXPECT_NEAR(scheduler->last->bounds[1], sample.y + fminf(0.0f, sample.yx * 40.0f) +
            fminf(0.0f, sample.yy * 10.0f), .00001f);
        EXPECT_NEAR(scheduler->last->bounds[2], fabsf(sample.xx) * 40.0f + fabsf(sample.xy) * 10.0f, .00001f);
        EXPECT_NEAR(scheduler->last->bounds[3], fabsf(sample.yx) * 40.0f + fabsf(sample.yy) * 10.0f, .00001f);
        while (scheduler->first) animation_scheduler_cancel(scheduler, scheduler->first);
    }
}

TEST_F(AnimationTickTest, SpatialRotationPerspectiveAndMatrixPairsInterpolateTheirOwnFunctions) {
    const struct { const char* from; const char* to; const char* expected; } cases[] = {
        {"rotate3d(1,1,0,0deg)", "rotate3d(1,1,0,90deg)", "rotate3d(1,1,0,45deg)"},
        {"rotateX(90deg)", "rotateY(90deg)", "matrix3d(.66666667,.33333333,-.66666667,0,.33333333,.66666667,.66666667,0,.66666667,-.66666667,.33333333,0,0,0,0,1)"},
        {"rotate3d(1,0,0,30deg)", "rotate3d(2,0,0,90deg)", "rotateX(60deg)"},
        {"rotate(0deg)", "rotate3d(0,0,1,360deg)", "rotate(180deg)"},
        {"none", "rotate3d(1,1,0,360deg)", "rotate3d(1,1,0,180deg)"},
        {"rotateX(0deg)", "rotate3d(2,0,0,360deg)", "rotateX(180deg)"},
        {"rotate3d(.00000001,.00000001,0,0deg)", "rotate3d(.00000001,.00000001,0,90deg)", "rotate3d(1,1,0,45deg)"},
        {"rotate3d(1e30,1e30,0,0deg)", "rotate3d(1e30,1e30,0,90deg)", "rotate3d(1,1,0,45deg)"},
        {"rotate3d(0,0,0,90deg)", "rotateX(90deg)", "rotateX(45deg)"},
        {"rotate3d(-1,0,0,30deg)", "rotate3d(-2,0,0,90deg)", "rotateX(-60deg)"},
        {"rotateX(30deg)", "rotate3d(-1,0,0,90deg)", "rotateX(-30deg)"},
        {"perspective(100px)", "perspective(200px)", "perspective(133.333333px)"},
        {"perspective(none)", "perspective(200px)", "perspective(400px)"},
        {"none", "perspective(200px)", "perspective(400px)"},
        {"perspective(0px)", "perspective(200px)", "perspective(1.99004975px)"},
        {"perspective(.5px)", "perspective(200px)", "perspective(1.99004975px)"},
        {"matrix3d(1,0,0,0,0,1,0,0,0,0,1,0,0,0,0,1)", "matrix3d(1,0,0,0,0,1,0,0,0,0,3,0,0,0,0,1)", "scale3d(1,1,2)"},
        {"rotateX(0deg)", "translateZ(40px)", "translateZ(20px)"},
        {"matrix(1,0,0,1,0,0) rotate(0deg)", "matrix(3,0,0,3,0,0) rotate(360deg)", "scale(2) rotate(180deg)"},
        {"perspective(100px) rotateX(0deg)", "perspective(200px) rotateX(360deg)", "perspective(133.333333px) rotateX(180deg)"},
        {"rotateX(90deg) rotate(0deg)", "rotateY(90deg) rotate(360deg)", "matrix3d(.66666667,.33333333,-.66666667,0,.33333333,.66666667,.66666667,0,.66666667,-.66666667,.33333333,0,0,0,0,1) rotate(180deg)"}
    };
    for (const auto& sample : cases) {
        SCOPED_TRACE(sample.to);
        TransformProp transform = {};
        FontProp font = {};
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        setTransformContext(element, &transform, &font);
        StrBuf* content = strbuf_new();
        strbuf_append_format(content, "spatialPair{from{transform:%s}to{transform:%s}}", sample.from, sample.to);
        ASSERT_NE(parsedKeyframes(content->str, "spatialPair"), nullptr);
        strbuf_free(content);
        setAnimationStyle(element, "animation:spatialPair 1s linear -.5s both paused");
        css_animation_resolve(element, &layout);
        ASSERT_NE(transform.functions, nullptr);
        CssDeclaration* expected_declaration = css_parse_property_declaration("transform", 9,
            sample.expected, strlen(sample.expected), pool);
        ASSERT_NE(expected_declaration, nullptr);
        TransformFunction* expected_functions = resolve_transform_value(&layout, expected_declaration->value, pool);
        ASSERT_NE(expected_functions, nullptr);
        RdtMatrix4 expected = radiant::compute_transform_matrix_3d(expected_functions, 40.0f, 10.0f, 0.0f, 0.0f);
        RdtMatrix4 actual = radiant::compute_transform_matrix_3d(transform.functions, 40.0f, 10.0f, 0.0f, 0.0f);
        for (int coefficient = 0; coefficient < 16; coefficient++)
            EXPECT_NEAR(actual.values[coefficient], expected.values[coefficient], .00001f) << coefficient;
        radiant::destroy_transform_list(pool, expected_functions);
        while (scheduler->first) animation_scheduler_cancel(scheduler, scheduler->first);
    }
}

TEST_F(AnimationTickTest, PercentageMathAndMatrixSuffixesFollowTheUsedReferenceBoxWithoutGrowingSamples) {
    const struct { const char* from; const char* to; float x, y, enlarged_x, enlarged_y; } cases[] = {
        {"translateX(calc(10px + 25%))", "translateX(calc(30px + 75%))", 40,0,60,0},
        {"translateX(min(100%,30px))", "translateX(max(50%,10px))", 25,0,35,0},
        {"translate3d(0px,0px,0px)", "translate3d(calc(50% + 1em),calc(50% + 1em),0px)", 15,7.5f,25,15},
        {"rotate(0deg)", "translateX(100%)", 20,0,40,0},
        {"translateX(calc(100% - 1em)) rotate(0deg)", "scale(2) translateX(50%)", 35,0,75,0},
        {"rotateX(0deg)", "translate3d(100%,50%,40px)", 20,2.5f,40,10}
    };
    for (const auto& sample : cases) {
        SCOPED_TRACE(sample.to);
        TransformProp transform = {};
        FontProp font = {};
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        font.font_size = 10.0f;
        setTransformContext(element, &transform, &font);
        // effects resolve before initial layout has assigned the element's dimensions.
        element->width = element->height = 0.0f;
        StrBuf* content = strbuf_new();
        strbuf_append_format(content, "referenceBox{from{transform:%s}to{transform:%s}}", sample.from, sample.to);
        ASSERT_NE(parsedKeyframes(content->str, "referenceBox"), nullptr);
        strbuf_free(content);
        setAnimationStyle(element, "animation:referenceBox 1s linear -.5s both paused");
        css_animation_resolve(element, &layout);
        ASSERT_NE(scheduler->last, nullptr);
        RdtMatrix4 matrix = radiant::compute_transform_matrix_3d(transform.functions, 40.0f, 10.0f, 0.0f, 0.0f);
        EXPECT_FLOAT_EQ(matrix.values[3], sample.x);
        EXPECT_FLOAT_EQ(matrix.values[7], sample.y);
        matrix = radiant::compute_transform_matrix_3d(transform.functions, 80.0f, 40.0f, 0.0f, 0.0f);
        EXPECT_FLOAT_EQ(matrix.values[3], sample.enlarged_x);
        EXPECT_FLOAT_EQ(matrix.values[7], sample.enlarged_y);
        Pool* snapshot_pool = pool_create();
        ASSERT_NE(snapshot_pool, nullptr);
        TransformFunction* snapshot = radiant::clone_transform_list(snapshot_pool, transform.functions);
        ASSERT_NE(snapshot, nullptr);
        PoolStats before, after;
        pool_get_detailed_stats(pool, &before);
        for (int tick = 0; tick < 200; tick++) css_animation_tick(scheduler->last, .5f);
        pool_get_detailed_stats(pool, &after);
        EXPECT_EQ(after.live_bytes, before.live_bytes);
        EXPECT_EQ(after.allocation_count - after.free_count, before.allocation_count - before.free_count);
        while (scheduler->first) animation_scheduler_cancel(scheduler, scheduler->first);
        matrix = radiant::compute_transform_matrix_3d(snapshot, 80.0f, 40.0f, 0.0f, 0.0f);
        EXPECT_FLOAT_EQ(matrix.values[3], sample.enlarged_x);
        EXPECT_FLOAT_EQ(matrix.values[7], sample.enlarged_y);
        radiant::destroy_transform_list(snapshot_pool, snapshot);
        pool_get_detailed_stats(snapshot_pool, &after);
        EXPECT_EQ(after.live_bytes, 0u);
        pool_destroy(snapshot_pool);
    }
}

TEST_F(AnimationTickTest, ComputedTransformMathSnapshotsSurviveTheirSourcePool) {
    TransformProp transform = {};
    FontProp font = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    font.font_size = 10.0f;
    setTransformContext(element, &transform, &font);
    Pool* source_pool = pool_create();
    ASSERT_NE(source_pool, nullptr);
    const char* value = "translateX(calc(1em + 50%))";
    CssDeclaration* declaration = css_parse_property_declaration("transform", 9, value, strlen(value), source_pool);
    ASSERT_NE(declaration, nullptr);
    TransformFunction* source = resolve_transform_value(&layout, declaration->value, source_pool);
    ASSERT_NE(source, nullptr);
    TransformFunction* snapshot = radiant::clone_transform_list(pool, source);
    ASSERT_NE(snapshot, nullptr);
    pool_destroy(source_pool);
    RdtMatrix4 matrix = radiant::compute_transform_matrix_3d(snapshot, 80.0f, 10.0f, 0.0f, 0.0f);
    EXPECT_FLOAT_EQ(matrix.values[3], 50.0f);
    radiant::destroy_transform_list(pool, snapshot);
}

TEST_F(AnimationTickTest, SingularMatrixSuffixSelectsTheEntireTransformDiscretely) {
    TransformProp transform = {};
    FontProp font = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    font.font_size = 10.0f;
    setTransformContext(element, &transform, &font);
    ASSERT_NE(parsedKeyframes("singular{from{transform:rotate(0deg) matrix(0,0,0,0,0,0)}"
        "to{transform:rotate(90deg) matrix(1,0,0,1,10,20)}}", "singular"), nullptr);
    setAnimationStyle(element, "animation:singular 1s linear -.5s both paused");
    css_animation_resolve(element, &layout);
    ASSERT_NE(scheduler->last, nullptr);
    const float progresses[] = {.25f, .5f, .75f};
    for (float progress : progresses) {
        SCOPED_TRACE(progress);
        css_animation_tick(scheduler->last, progress);
        RdtMatrix4 sampled = radiant::compute_transform_matrix_3d(transform.functions,
            40.0f, 10.0f, 0.0f, 0.0f);
        EXPECT_NEAR(sampled.values[0], 0.0f, .00001f);
        EXPECT_NEAR(sampled.values[5], 0.0f, .00001f);
        EXPECT_NEAR(sampled.values[1], progress < .5f ? 0.0f : -1.0f, .00001f);
        EXPECT_NEAR(sampled.values[4], progress < .5f ? 0.0f : 1.0f, .00001f);
        EXPECT_NEAR(sampled.values[3], progress < .5f ? 0.0f : -20.0f, .00001f);
        EXPECT_NEAR(sampled.values[7], progress < .5f ? 0.0f : 10.0f, .00001f);
    }
}

TEST_F(AnimationTickTest, TransformValueCachesRefreshPerElementAndOwnInheritedLists) {
    CssKeyframes* keyframes = parsedKeyframes(
        "transformContext{from{transform:translateX(1em)}to{transform:var(--motion)}}", "transformContext");
    ASSERT_NE(keyframes, nullptr);
    FontProp fonts[2] = {};
    TransformProp transforms[2] = {};
    MockElement parent_mock, child_mock;
    MockElement* mocks[] = {&child_mock, &parent_mock};
    DomElement* elements[2] = {};
    AnimationInstance* instances[2] = {};
    for (int index = 0; index < 2; index++) {
        elements[index] = createMockElement(mocks[index]);
        elements[index]->font = lam::view_prop(&fonts[index]);
        elements[index]->ext->transform = lam::view_prop(&transforms[index]);
        fonts[index].font_size = index == 0 ? 10.0f : 20.0f;
        layout.view = lam::up(static_cast<View*>(elements[index]));
        layout.elmt = lam::up(elements[index]);
        layout.font.style = lam::up(&fonts[index]);
        layout.font.current_font_size = fonts[index].font_size;
        setAnimationStyle(elements[index],
            "--motion:translateX(4em);animation:transformContext 1s linear -.5s both paused");
        css_animation_resolve(elements[index], &layout);
        instances[index] = scheduler->last;
        ASSERT_NE(transforms[index].functions, nullptr);
        EXPECT_FLOAT_EQ(transforms[index].functions->params.translate.x, index == 0 ? 25.0f : 50.0f);
    }
    CssAnimState* state = (CssAnimState*)instances[0]->state;
    CssAnimValueSample* retained = state->value_samples;
    ASSERT_EQ(state->value_sample_count, 2);
    fonts[0].font_size = 12.0f;
    layout.view = lam::up(static_cast<View*>(elements[0]));
    layout.elmt = lam::up(elements[0]);
    layout.font.style = lam::up(&fonts[0]);
    layout.font.current_font_size = fonts[0].font_size;
    setAnimationStyle(elements[0],
        "--motion:translateX(6em);animation:transformContext 1s linear -.5s both paused");
    css_animation_resolve(elements[0], &layout);
    EXPECT_EQ(state->value_samples.get(), retained);
    EXPECT_FLOAT_EQ(transforms[0].functions->params.translate.x, 42.0f);
    css_animation_tick(instances[1], .5f);
    EXPECT_FLOAT_EQ(transforms[1].functions->params.translate.x, 50.0f);
    // invalid computed syntax defaults to none, rather than exposing an earlier declaration.
    setAnimationStyle(elements[0],
        "--motion:translateX(1deg);animation:transformContext 1s linear -.5s both paused");
    css_animation_resolve(elements[0], &layout);
    EXPECT_FLOAT_EQ(transforms[0].functions->params.translate.x, 6.0f);
    elements[0]->parent = lam::up(static_cast<DomNode*>(elements[1]));
    ASSERT_NE(parsedKeyframes("transformInherited{from{transform:translateX(1em)}"
        "to{transform:inherit}}", "transformInherited"), nullptr);
    setAnimationStyle(elements[0], "animation:transformInherited 1s linear -.5s both paused");
    css_animation_resolve(elements[0], &layout);
    instances[0] = scheduler->last;
    state = (CssAnimState*)instances[0]->state;
    ASSERT_NE(state->value_samples[1].computed.value.transform, nullptr);
    EXPECT_NE(state->value_samples[1].computed.value.transform, transforms[1].functions);
    EXPECT_FLOAT_EQ(transforms[0].functions->params.translate.x, 31.0f);
    transforms[1].functions->params.translate.x = 500.0f;
    css_animation_tick(instances[0], .5f);
    EXPECT_FLOAT_EQ(transforms[0].functions->params.translate.x, 31.0f);
    EXPECT_NE(keyframes->stops[0].properties[0].expression, nullptr);
    EXPECT_NE(keyframes->stops[1].properties[0].expression, nullptr);
}

TEST_F(AnimationTickTest, PhysicalSidesApplyColorAndLengthSamplesToConsumerFields) {
    const CssPropertyCode families[][4] = {
        {CSS_PROPERTY_BORDER_TOP_COLOR, CSS_PROPERTY_BORDER_RIGHT_COLOR,
         CSS_PROPERTY_BORDER_BOTTOM_COLOR, CSS_PROPERTY_BORDER_LEFT_COLOR},
        {CSS_PROPERTY_BORDER_TOP_WIDTH, CSS_PROPERTY_BORDER_RIGHT_WIDTH,
         CSS_PROPERTY_BORDER_BOTTOM_WIDTH, CSS_PROPERTY_BORDER_LEFT_WIDTH},
        {CSS_PROPERTY_TOP, CSS_PROPERTY_RIGHT, CSS_PROPERTY_BOTTOM, CSS_PROPERTY_LEFT},
        {CSS_PROPERTY_MARGIN_TOP, CSS_PROPERTY_MARGIN_RIGHT,
         CSS_PROPERTY_MARGIN_BOTTOM, CSS_PROPERTY_MARGIN_LEFT},
        {CSS_PROPERTY_PADDING_TOP, CSS_PROPERTY_PADDING_RIGHT,
         CSS_PROPERTY_PADDING_BOTTOM, CSS_PROPERTY_PADDING_LEFT}
    };
    for (size_t family = 0; family < sizeof(families) / sizeof(families[0]); family++) {
        for (int side = CSS_BOX_SIDE_TOP; side <= CSS_BOX_SIDE_LEFT; side++) {
            BoundaryProp boundary = {};
            BorderProp border = {};
            PositionProp position = {};
            MockElement mock;
            DomElement* element = createMockElement(&mock);
            element->bound = lam::view_prop(&boundary);
            boundary.border = lam::own(&border);
            element->position = lam::view_prop(&position);
            CssAnimatedProp from = {};
            CssAnimatedProp to = {};
            from.property_code = to.property_code = families[family][side];
            from.value_type = to.value_type = family == 0 ? ANIM_VAL_COLOR : ANIM_VAL_LENGTH;
            if (family == 0) {
                from.value.color.r = to.value.color.b = 255;
                from.value.color.a = to.value.color.a = 255;
            } else {
                from.value.length.value = family == 1 ? 2.0f : family == 3 ? -10.0f : 0.0f;
                to.value.length.value = family == 1 ? 10.0f : family == 3 ? 30.0f : 20.0f;
            }
            CssKeyframeStop stops[] = {
                {0.0f, lam::own_arr(&from), 1, nullptr},
                {1.0f, lam::own_arr(&to), 1, nullptr}
            };
            CssKeyframes keyframes = {lam::up("physicalSide"), lam::own_arr(stops), 2};
            CssAnimProp config = defaultAnimProp("physicalSide", 1.0f);
            AnimationInstance* instance = css_animation_create(
                scheduler, element, &config, &keyframes, 0.0, pool);
            ASSERT_NE(instance, nullptr);
            css_animation_tick(instance, .5f);
            if (family == 0) {
                EXPECT_EQ(border.colors[side].r, 128) << from.property_code;
                EXPECT_EQ(border.colors[side].b, 128) << from.property_code;
                EXPECT_FALSE(instance->layout_changed);
            } else {
                float value = family == 1 ? border.width.values[side]
                    : family == 2 ? position.inset_values[side]
                    : family == 3 ? boundary.margin.values[side]
                    : boundary.padding.values[side];
                EXPECT_FLOAT_EQ(value, family == 1 ? 6.0f : 10.0f) << from.property_code;
                EXPECT_TRUE(instance->layout_changed) << from.property_code;
                if (family == 2) {
                    EXPECT_TRUE(position.inset_present[side]);
                    EXPECT_TRUE(isnan(position.inset_percents[side]));
                }
                css_animation_tick(instance, -1.0f);
                value = family == 1 ? border.width.values[side]
                    : family == 2 ? position.inset_values[side]
                    : family == 3 ? boundary.margin.values[side]
                    : boundary.padding.values[side];
                EXPECT_FLOAT_EQ(value, family == 2 ? -20.0f : family == 3 ? -50.0f : 0.0f)
                    << from.property_code;
            }
            animation_scheduler_remove(scheduler, instance);
        }
    }
}

TEST_F(AnimationTickTest, PhysicalSideTransitionsGrowTracksAndKeepRetargetSnapshots) {
    BoundaryProp boundary = {};
    BorderProp border = {};
    PositionProp position = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->bound = lam::view_prop(&boundary);
    boundary.border = lam::own(&border);
    element->position = lam::view_prop(&position);
    Color red = {};
    red.r = red.a = 255;
    Color blue = {};
    blue.b = blue.a = 255;
    setAnimationStyle(element, "transition:all 1s linear");
    setPhysicalSideTargets(&boundary, &border, &position, -10.0f, 2.0f, 0.0f, red);
    css_transition_resolve(element, &layout);
    CssTransitionElemState* tracks = element->transition_state_prop();
    ASSERT_NE(tracks, nullptr);
    EXPECT_GE(tracks->track_count, 20);
    EXPECT_GE(tracks->track_capacity, tracks->track_count);
    EXPECT_EQ(scheduler->count, 0);

    setPhysicalSideTargets(&boundary, &border, &position, 30.0f, 10.0f, 20.0f, blue);
    css_transition_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 20);
    animation_scheduler_tick(scheduler, .5, nullptr);
    EXPECT_TRUE(scheduler->needs_layout);
    for (int side = CSS_BOX_SIDE_TOP; side <= CSS_BOX_SIDE_LEFT; side++) {
        EXPECT_EQ(border.colors[side].r, 128);
        EXPECT_EQ(border.colors[side].b, 128);
        EXPECT_FLOAT_EQ(border.width.values[side], 6.0f);
        EXPECT_FLOAT_EQ(boundary.margin.values[side], 10.0f);
        EXPECT_FLOAT_EQ(boundary.flow_margin.values[side], 10.0f);
        EXPECT_FLOAT_EQ(boundary.padding.values[side], 10.0f);
        EXPECT_FLOAT_EQ(position.inset_values[side], 10.0f);
    }

    // a new style pass restores targets before resampling the retained effects.
    setPhysicalSideTargets(&boundary, &border, &position, 30.0f, 10.0f, 20.0f, blue);
    border.width.left = 18.0f;
    css_transition_resolve(element, &layout);
    ASSERT_EQ(scheduler->count, 20);
    animation_scheduler_tick(scheduler, .75, nullptr);
    EXPECT_FLOAT_EQ(border.width.left, 9.0f);
    EXPECT_FLOAT_EQ(border.width.right, 8.0f);
    animation_scheduler_tick(scheduler, 2.0, nullptr);
    EXPECT_EQ(scheduler->count, 0);
    EXPECT_FLOAT_EQ(border.width.left, 18.0f);
    EXPECT_FLOAT_EQ(border.width.right, 10.0f);
}

TEST_F(AnimationTickTest, TypedOpacityAndColorsResolveBeforeInterpolation) {
    const struct { const char* rule; const char* style; float opacity; Color color; } cases[] = {
        {"from{opacity:0%}to{opacity:100%}", "", .5f, {0xFF008000}},
        {"from{opacity:var(--low)}to{opacity:var(--high)}", "--low:.2;--high:.8", .5f, {0xFF008000}},
        {"from{opacity:calc(.2 + .1)}to{opacity:calc(.8 - .1)}", "", .5f, {0xFF008000}},
        {"from{opacity:calc(10% + 20%)}to{opacity:clamp(0%,90%,70%)}", "", .5f, {0xFF008000}},
        {"from{opacity:-1}to{opacity:1}", "", .5f, {0xFF008000}},
        {"from{opacity:0}to{opacity:2}", "", .5f, {0xFF008000}},
        {"from{color:var(--start)}to{color:var(--end)}", "--start:red;--end:blue", .2f, {0xFF800080}},
        {"from{color:currentColor}to{color:blue}", "", .2f, {0xFF800000}},
        {"from{color:rgb(255 0 0 / .5)}to{color:rgb(0 0 255 / .5)}", "", .2f, {0x80800080}}
    };
    for (const auto& test_case : cases) {
        SCOPED_TRACE(test_case.rule);
        MockElement mock;
        DomElement* element = createMockElement(&mock);
        mock.in_line.opacity = .2f;
        mock.in_line.color = Color{0xFF008000};
        mock.in_line.has_color = true;
        StrBuf* content = strbuf_new();
        strbuf_append_format(content, "typed{%s}", test_case.rule);
        ASSERT_NE(parsedKeyframes(content->str, "typed"), nullptr);
        strbuf_free(content);
        StrBuf* style = strbuf_new();
        strbuf_append_format(style, "%s;animation:typed 1s linear -.5s both paused", test_case.style);
        setAnimationStyle(element, style->str);
        strbuf_free(style);
        layout.view = lam::up(static_cast<View*>(element));
        layout.elmt = lam::up(element);
        css_animation_resolve(element, &layout);
        EXPECT_FLOAT_EQ(mock.in_line.opacity, test_case.opacity);
        EXPECT_EQ(mock.in_line.color.c, test_case.color.c);
        while (scheduler->first) animation_scheduler_cancel(scheduler, scheduler->first);
    }
}

TEST_F(AnimationTickTest, TypedValueCachesStayPerElementAndRefreshVariables) {
    CssKeyframes* keyframes = parsedKeyframes(
        "context{from{opacity:var(--low);color:var(--start)}"
        "to{opacity:var(--high);color:var(--end)}}", "context");
    ASSERT_NE(keyframes, nullptr);
    MockElement mocks[2];
    DomElement* elements[2] = {};
    AnimationInstance* instances[2] = {};
    const char* styles[] = {
        "--low:.2;--high:.8;--start:red;--end:blue;animation:context 1s linear -.5s both paused",
        "--low:10%;--high:30%;--start:green;--end:white;animation:context 1s linear -.5s both paused"
    };
    for (int index = 0; index < 2; index++) {
        elements[index] = createMockElement(&mocks[index]);
        setAnimationStyle(elements[index], styles[index]);
        layout.view = lam::up(static_cast<View*>(elements[index]));
        layout.elmt = lam::up(elements[index]);
        css_animation_resolve(elements[index], &layout);
        instances[index] = scheduler->last;
        ASSERT_NE(instances[index], nullptr);
    }
    EXPECT_FLOAT_EQ(mocks[0].in_line.opacity, .5f);
    EXPECT_FLOAT_EQ(mocks[1].in_line.opacity, .2f);
    EXPECT_EQ(mocks[0].in_line.color.c, 0xFF800080u);
    EXPECT_EQ(mocks[1].in_line.color.c, 0xFF80C080u);
    CssAnimState* state = (CssAnimState*)instances[0]->state;
    CssAnimValueSample* retained = state->value_samples;
    ASSERT_EQ(state->value_sample_count, 4);
    setAnimationStyle(elements[0],
        "--low:calc(10% + 10%);--high:.4;--start:black;--end:blue;"
        "animation:context 1s linear -.5s both paused");
    layout.view = lam::up(static_cast<View*>(elements[0]));
    layout.elmt = lam::up(elements[0]);
    css_animation_resolve(elements[0], &layout);
    EXPECT_EQ(state->value_samples.get(), retained);
    EXPECT_FLOAT_EQ(mocks[0].in_line.opacity, .3f);
    EXPECT_EQ(mocks[0].in_line.color.c, 0xFF800000u);
    css_animation_tick(instances[1], .5f);
    EXPECT_FLOAT_EQ(mocks[1].in_line.opacity, .2f);
    EXPECT_EQ(mocks[1].in_line.color.c, 0xFF80C080u);
    EXPECT_NE(keyframes->stops[0].properties[0].expression, nullptr);
    EXPECT_NE(keyframes->stops[0].properties[1].expression, nullptr);
}

TEST_F(AnimationTickTest, SkippedComputedReadsRefreshInheritedEndpointsAndPreserveEvents) {
    BlockProp block = BLOCK_PROP_DEFAULT;
    TestBlockContainment containment(block);
    MockElement parent_mock, child_mock;
    DomElement* parent = createMockElement(&parent_mock);
    DomElement* child = createMockElement(&child_mock);
    parent->display = {CSS_VALUE_BLOCK, CSS_VALUE_FLOW};
    child->parent = lam::up(static_cast<DomNode*>(parent));
    parent->blk = lam::view_prop(&block);
    ASSERT_NE(parsedKeyframes("hiddenRead{from{opacity:.2}to{opacity:var(--end)}}", "hiddenRead"), nullptr);
    setAnimationStyle(parent, "--end:.8");
    setAnimationStyle(child, "animation:hiddenRead 1s linear both");
    layout.view = lam::up(static_cast<View*>(child));
    layout.elmt = lam::up(child);
    css_animation_resolve(child, &layout);
    AnimationInstance* effect = scheduler->first;
    ASSERT_NE(effect, nullptr);
    animation_scheduler_tick(scheduler, .25, nullptr);
    EXPECT_NEAR(child_mock.in_line.opacity, .35f, .00001f);
    containment.value.content_visibility = CSS_VALUE_HIDDEN;
    containment.value.content_visibility_skipped = true;
    animation_scheduler_tick(scheduler, 2.0, nullptr);
    setAnimationStyle(parent, "--end:.6");
    char computed[64] = {};
    for (size_t read = 0; read < 3; read++) {
        ASSERT_TRUE(css_prop_serialize_computed(child, CSS_PROPERTY_OPACITY, 0, computed, sizeof(computed)));
        EXPECT_STREQ(computed, "0.6");
        EXPECT_EQ(effect->play_state, ANIM_PLAY_RUNNING);
        EXPECT_FALSE(effect->finish_notified);
        EXPECT_DOUBLE_EQ(effect->start_time, 0.0);
    }
    containment.value.content_visibility_skipped = false;
    animation_scheduler_tick(scheduler, 2.0, nullptr);
    EXPECT_TRUE(effect->finish_notified);
}

TEST_F(AnimationTickTest, TypedValuesDefaultAfterInvalidSubstitutionAndInheritParent) {
    MockElement parent_mock, child_mock;
    DomElement* parent = createMockElement(&parent_mock);
    DomElement* child = createMockElement(&child_mock);
    child->parent = lam::up(static_cast<DomNode*>(parent));
    parent_mock.in_line.opacity = .3f;
    parent_mock.in_line.color = Color{0xFF008000};
    parent_mock.in_line.has_color = true;
    CssKeyframes* keyframes = parsedKeyframes(
        "defaults{from{opacity:var(--invalid);color:var(--invalid)}"
        "to{opacity:inherit;color:blue}}", "defaults");
    ASSERT_NE(keyframes, nullptr);
    setAnimationStyle(child, "--invalid:1px;animation:defaults 1s linear -.5s both paused");
    layout.view = lam::up(static_cast<View*>(child));
    layout.elmt = lam::up(child);
    css_animation_resolve(child, &layout);
    EXPECT_FLOAT_EQ(child_mock.in_line.opacity, .65f);
    EXPECT_EQ(child_mock.in_line.color.c, 0xFF804000u);
}

TEST_F(AnimationTickTest, TypedLengthsResolvePerElementAndRefreshAfterRelayout) {
    CssStylesheet sheet;
    CssRule rule;
    CssRule* rule_ptr;
    CssStylesheet* sheet_ptr;
    setup_keyframes_sheet(&doc, &sheet, &rule, &rule_ptr, &sheet_ptr,
        "units { from { width:2em; padding-top:10%; top:10%; }"
        "to { width:calc(4em + 20%); padding-top:30%; top:30%; } }");
    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    doc.services.keyframe_registry = registry;
    doc.stylesheets = nullptr;
    doc.stylesheet_count = 0;
    CssKeyframes* keyframes = keyframe_registry_find(registry, "units");
    ASSERT_NE(keyframes, nullptr);

    BlockProp blocks[2] = {};
    FontProp fonts[2] = {};
    BoundaryProp boundaries[2] = {};
    PositionProp positions[2] = {};
    BlockContext parent = {};
    MockElement mocks[2];
    DomElement* elements[2] = {};
    AnimationInstance* instances[2] = {};
    parent.content_width = 200.0f;
    parent.content_height = parent.given_height = 100.0f;
    layout.block.parent = lam::up(&parent);
    layout.root_font_size = 12.0f;
    for (int index = 0; index < 2; index++) {
        elements[index] = createMockElement(&mocks[index]);
        elements[index]->blk = lam::view_prop(&blocks[index]);
        elements[index]->font = lam::view_prop(&fonts[index]);
        elements[index]->bound = lam::view_prop(&boundaries[index]);
        elements[index]->position = lam::view_prop(&positions[index]);
        blocks[index].given_width = 20.0f;
        fonts[index].font_size = (float)(index + 1) * 10.0f;
        layout.view = lam::up(static_cast<View*>(elements[index]));
        layout.elmt = lam::up(elements[index]);
        layout.font.style = lam::up(&fonts[index]);
        layout.font.current_font_size = fonts[index].font_size;
        setAnimationStyle(elements[index], "animation:units 1s linear -.5s both paused");
        css_animation_resolve(elements[index], &layout);
        instances[index] = scheduler->last;
        ASSERT_NE(instances[index], nullptr);
        EXPECT_FLOAT_EQ(blocks[index].given_width, index == 0 ? 50.0f : 80.0f);
        EXPECT_FLOAT_EQ(boundaries[index].padding.top, 40.0f);
        // the animation publishes inset terms for the positioned solver.
        const RadiantInsetSide top = radiant_inset_side(&positions[index], CSS_BOX_SIDE_TOP);
        EXPECT_TRUE(*top.has);
        EXPECT_FLOAT_EQ(*top.percent, 20.0f);
        EXPECT_FLOAT_EQ(top.resolve(parent.content_height), 20.0f);
    }
    css_animation_tick(instances[0], .5f);
    EXPECT_FLOAT_EQ(blocks[0].given_width, 50.0f);
    EXPECT_EQ(keyframes->stops[0].properties[0].expression->data.length.unit, CSS_UNIT_EM);
    CssAnimState* state = (CssAnimState*)instances[0]->state;
    CssAnimValueSample* retained_samples = state->value_samples;
    ASSERT_EQ(state->value_sample_count, 6);

    // refresh one effect without changing the shared keyframes or the other effect's cache.
    parent.content_width = 400.0f;
    fonts[0].font_size = 30.0f;
    layout.view = lam::up(static_cast<View*>(elements[0]));
    layout.elmt = lam::up(elements[0]);
    layout.font.style = lam::up(&fonts[0]);
    layout.font.current_font_size = 30.0f;
    css_animation_resolve(elements[0], &layout);
    EXPECT_FLOAT_EQ(blocks[0].given_width, 130.0f);
    EXPECT_FLOAT_EQ(boundaries[0].padding.top, 80.0f);
    EXPECT_EQ(state->value_samples.get(), retained_samples);
    css_animation_tick(instances[1], .5f);
    EXPECT_FLOAT_EQ(blocks[1].given_width, 80.0f);
}

TEST_F(AnimationTickTest, WebLengthEffectsInvalidateWithoutDomMutations) {
    BlockProp block = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->blk = lam::view_prop(&block);
    block.given_width = 40.0f;
    CssAnimatedProp properties[2] = {};
    ASSERT_TRUE(css_animation_parse_property_value(
        CSS_PROPERTY_WIDTH, "20px", &properties[0], pool));
    ASSERT_TRUE(css_animation_parse_property_value(
        CSS_PROPERTY_WIDTH, "100px", &properties[1], pool));
    CssKeyframeStop stops[] = {
        {0.0f, lam::own_arr(&properties[0]), 1, nullptr},
        {1.0f, lam::own_arr(&properties[1]), 1, nullptr}
    };
    CssKeyframes keyframes = {lam::up("web"), lam::own_arr(stops), 2};
    element->set_styles_resolved(true);
    CssWebAnimationState* state = createWebAnimation(element, &keyframes, 1000.0);
    ASSERT_NE(state, nullptr);
    // An idle effect requests sampling when its time first becomes resolved.
    EXPECT_FALSE(document_state.needs_reflow);
    EXPECT_TRUE(element->styles_resolved());
    css_web_animation_set_current_time(state, 500.0);
    EXPECT_TRUE(document_state.needs_reflow);
    EXPECT_FALSE(element->styles_resolved());
    css_web_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(block.given_width, 60.0f);

    doc_state_clear_reflow(&document_state);
    element->set_styles_resolved(true);
    css_web_animation_set_current_time(state, 750.0);
    EXPECT_TRUE(document_state.needs_reflow);
    EXPECT_FALSE(element->styles_resolved());
    css_web_animation_resolve(element, &layout);
    EXPECT_FLOAT_EQ(block.given_width, 80.0f);
    EXPECT_EQ(doc.js.mutation_count, 0);
    EXPECT_EQ(doc.js.mutation_sequence, 0u);
    doc_state_clear_reflow(&document_state);
    css_web_animation_set_current_time(state, 750.0);
    EXPECT_FALSE(document_state.needs_reflow);
}

TEST_F(AnimationTickTest, TransformAnimationMarksDocumentOwnedList) {
    TransformProp transform = {};
    MockElement mock;
    DomElement* element = createMockElement(&mock);
    element->ext->transform = lam::view_prop(&transform);

    TransformFunction keyframe_function = {};
    keyframe_function.type = TRANSFORM_TRANSLATEX;
    keyframe_function.params.translate.x = 24.0f;
    CssAnimatedProp property = {};
    property.property_code = CSS_PROPERTY_TRANSFORM;
    property.value_type = ANIM_VAL_TRANSFORM;
    property.value.transform = &keyframe_function;
    CssKeyframeStop stop = {0.0f, lam::own_arr(&property), 1, NULL};
    CssKeyframes keyframes = {lam::up("slide"), lam::own_arr(&stop), 1};

    CssAnimProp animation = defaultAnimProp("slide", 1.0f);
    AnimationInstance* instance = css_animation_create(
        scheduler, element, &animation, &keyframes, 0.0, pool);
    ASSERT_NE(instance, nullptr);

    css_animation_tick(instance, 0.0f);

    ASSERT_NE(transform.functions, nullptr);
    EXPECT_FLOAT_EQ(transform.functions->params.translate.x, 24.0f);
    EXPECT_EQ(transform.functions_owner, TRANSFORM_FUNCTIONS_DOCUMENT_POOL);
}

TEST_F(AnimationTickTest, ThreeStopInterpolation) {
    MockElement mock;
    DomElement* element = createMockElement(&mock);

    CssAnimatedProp props[3] = {};
    for (int i = 0; i < 3; i++) {
        props[i].property_code = CSS_PROPERTY_OPACITY;
        props[i].value_type = ANIM_VAL_FLOAT;
    }
    props[0].value.f = 1.0f;
    props[1].value.f = 0.5f;
    props[2].value.f = 1.0f;

    CssKeyframeStop stops[3];
    stops[0] = {0.0f, lam::own_arr(&props[0]), 1, NULL};
    stops[1] = {0.5f, lam::own_arr(&props[1]), 1, NULL};
    stops[2] = {1.0f, lam::own_arr(&props[2]), 1, NULL};

    CssKeyframes kf = {lam::up("pulse"), lam::own_arr(stops), 3};

    CssAnimProp ap = defaultAnimProp("pulse", 2.0f);
    AnimationInstance* inst = css_animation_create(scheduler, element, &ap, &kf, 0.0, pool);
    ASSERT_NE(inst, nullptr);

    // t=0.25 -> between stop 0 and 1, local_t=0.5
    css_animation_tick(inst, 0.25f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.75f);

    // t=0.75 -> between stop 1 and 2, local_t=0.5
    css_animation_tick(inst, 0.75f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.75f);
}

// ============================================================================
// Full Pipeline Test (parsing + tick)
// ============================================================================

TEST_F(AnimationTickTest, ParseAndTickOpacity) {
    CssStylesheet sheet;
    CssRule rule;
    CssRule* rule_ptr;
    CssStylesheet* sheet_ptr;
    setup_keyframes_sheet(&doc, &sheet, &rule, &rule_ptr, &sheet_ptr,
        "fadeIn { from { opacity: 0; } to { opacity: 1; } }");

    KeyframeRegistry* registry = keyframe_registry_create(&doc, pool);
    CssKeyframes* kf = keyframe_registry_find(registry, "fadeIn");
    ASSERT_NE(kf, nullptr);

    MockElement mock;
    DomElement* element = createMockElement(&mock);

    CssAnimProp ap = defaultAnimProp("fadeIn", 0.5f);
    AnimationInstance* inst = css_animation_create(scheduler, element, &ap, kf, 0.0, pool);
    ASSERT_NE(inst, nullptr);

    css_animation_tick(inst, 0.0f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 0.0f);

    css_animation_tick(inst, 0.33f);
    EXPECT_NEAR(mock.in_line.opacity, 0.33f, 0.01f);

    css_animation_tick(inst, 0.67f);
    EXPECT_NEAR(mock.in_line.opacity, 0.67f, 0.01f);

    css_animation_tick(inst, 1.0f);
    EXPECT_FLOAT_EQ(mock.in_line.opacity, 1.0f);
}

TEST(CssTransformInterpolation, AffineEndpointsRemainExactAndSingularProductsDoNotDecompose) {
    RdtMatrix4 from = rdt_matrix4_identity(), to = rdt_matrix4_identity();
    from.values[0] = -.75f; from.values[4] = .25f;
    from.values[1] = .3f; from.values[5] = 1.4f;
    from.values[3] = 10.0f; from.values[7] = 20.0f;
    to.values[0] = .8f; to.values[4] = .6f;
    to.values[1] = -.2f; to.values[5] = 1.1f;
    to.values[3] = 30.0f; to.values[7] = 40.0f;
    const float progresses[] = {0.0f, 1.0f};
    for (float progress : progresses) {
        RdtMatrix4 sampled;
        ASSERT_TRUE(radiant::interpolate_transform_matrix_2d(&from, &to, progress, &sampled));
        const RdtMatrix4* expected = progress == 0.0f ? &from : &to;
        for (int index = 0; index < 16; index++)
            EXPECT_NEAR(sampled.values[index], expected->values[index], .00001f);
    }
    RdtMatrix4 sampled;
    from.values[0] = from.values[4] = 0.0f;
    EXPECT_FALSE(radiant::interpolate_transform_matrix_2d(&from, &to, .5f, &sampled));
}

TEST(CssTransformInterpolation, SpatialEndpointsPreservePerspectiveShearAndReflections) {
    RdtMatrix4 from = {{-.75f,.3f,.2f,10, .25f,1.4f,-.4f,20, .2f,.5f,.9f,30, .001f,-.002f,-.003f,1}};
    RdtMatrix4 to = {{.8f,-.2f,.3f,30, .6f,1.1f,.2f,40, -.4f,.7f,1.5f,50, -.003f,.002f,-.001f,1}};
    const float progresses[] = {0.0f, 1.0f};
    for (float progress : progresses) {
        RdtMatrix4 sampled;
        ASSERT_TRUE(radiant::interpolate_transform_matrix(&from, &to, progress, &sampled));
        const RdtMatrix4* expected = progress == 0.0f ? &from : &to;
        for (int coefficient = 0; coefficient < 16; coefficient++)
            EXPECT_NEAR(sampled.values[coefficient], expected->values[coefficient], .00005f) << coefficient;
    }
    RdtMatrix4 half_turn = {{0,-1,0,0, -1,0,0,0, 0,0,-1,0, 0,0,0,1}};
    RdtMatrix4 identity = rdt_matrix4_identity(), sampled;
    ASSERT_TRUE(radiant::interpolate_transform_matrix(&identity, &half_turn, .5f, &sampled));
    EXPECT_NEAR(sampled.values[0], .5f, .00001f);
    EXPECT_NEAR(sampled.values[1], -.5f, .00001f);
    EXPECT_NEAR(sampled.values[2], .7071068f, .00001f);
    EXPECT_NEAR(sampled.values[8], -.7071068f, .00001f);
    from.values[15] = 0.0f;
    EXPECT_FALSE(radiant::interpolate_transform_matrix(&from, &to, .5f, &sampled));
    from = rdt_matrix4_identity();
    from.values[10] = 0.0f;
    EXPECT_FALSE(radiant::interpolate_transform_matrix(&from, &to, .5f, &sampled));
}
