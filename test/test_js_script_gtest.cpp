#include "js_execution_modes.hpp"
#include <gtest/gtest.h>

#include "lib/file.h"
#include "lib/windows_compat.h"
#include "lib/strbuf.h"
#include "../lambda/runtime/transpiler.hpp"
#include "../lambda/runtime/mir/mir.hpp"
#include "../lambda/runtime/module_registry.h"
#include "../lambda/runtime/lambda-root-frame.hpp"
#include "../lambda/runtime/suspended_activation.hpp"
#include "../lambda/runtime/interp.hpp"
#include "../lambda/js/js_execution.hpp"
#include "../lambda/js/js_ast_builder.hpp"
#include "../lambda/js/js_interp.hpp"
#include "../lambda/js/mir/js_mir.h"
#include "../lambda/js/mir/js_mir_dynamic.h"
#include "../lambda/js/mir/js_mir_runtime.h"
#include "../lambda/js/mir/js_mir_internal.h"
#include "../lambda/js/js_function.hpp"
#include "../lambda/js/js_property_attrs.h"
#include "../lambda/js/js_object_meta.h"
#include "lambda/input/input.hpp"
#include "lambda/io/mark_builder.hpp"
#include "lib/mem_factory.h"
#include "lib/mempool.h"
#include "../lambda/js/js_runtime.h"
#include "../lambda/js/js_runtime_internal.hpp"
#include "../lambda/js/js_runtime_state.hpp"
#include "../lambda/js/js_event_loop.h"
#include "../lambda/js/js_execution_internal.hpp"
#include "../lambda/runtime/sys_func_registry.h"
#include "lambda/input/input-script-cache.h"
#include "../lambda/dom/dom_events.h"
#include "../lambda/dom/dom.h"
#include "../lambda/module/radiant/radiant_runtime_init.hpp"
#include "../lambda/jube/jube_interface.h"
#include "lambda/input/css/dom_element.hpp"
#include "../lambda/runtime/gc/gc_heap.h"
#include "../lambda/mir/mir.h"
#include "lib/mem.h"
#include "lib/uv_loop.h"

#include <pthread.h>
#include <sched.h>

// Cache assertions target a specific execution tier; restore the caller's
// selection so the suite can also exercise the shipped AUTO default.
struct JsExecutionBackendScope {
    char saved[32] = {};
    bool had_saved = false;

    const char* key;
    explicit JsExecutionBackendScope(const char* selected, const char* key = "JS_EXEC_BACKEND")
        : key(key) {
        const char* current = getenv(key);
        if (current) {
            str_copy(saved, sizeof(saved), current, strlen(current));
            had_saved = true;
        }
        if (selected) setenv(key, selected, 1);
        else unsetenv(key);
    }

    ~JsExecutionBackendScope() {
        if (had_saved) setenv(key, saved, 1);
        else unsetenv(key);
    }
};

static int js_test_source_script_count(const Runtime& runtime) {
    int count = 0;
    for (int i = 0; runtime.scripts && i < runtime.scripts->length; i++)
        count += js_script_from_script((Script*)runtime.scripts->data[i]) != NULL;
    return count;
}

static void js_test_expect_no_generated_mir(const JsRuntimeState* state) {
    if (!state || !state->formal_mir_owner) return;
    MvpLmdExecution* owner = state->formal_mir_owner;
    EXPECT_EQ(owner->program.mir, nullptr);
    EXPECT_EQ(owner->program.code, nullptr);
    for (int i = 0; owner->units && i < owner->units->length; i++) {
        auto* unit = (MvpLmdProgram*)owner->units->data[i];
        EXPECT_EQ(unit->mir, nullptr);
        EXPECT_EQ(unit->code, nullptr);
    }
}

static Item js_apply_getter_collect(void) {
    heap_gc_collect();
    return make_js_undefined();
}

struct HtmlTimerNestingProbe {
    Rooted<Item>* callback;
    Rooted<Item>* handle;
    Rooted<Item>* scheduler;
    double times[8] = {};
    unsigned count = 0;
    bool browser = false;
    bool interval = false;
    bool switch_to_interval = false;
    bool microtask_boundary = false;
};
static thread_local HtmlTimerNestingProbe* html_timer_nesting_probe;

static Item html_timer_nesting_schedule(void) {
    auto* probe = html_timer_nesting_probe;
    probe->handle->set(js_schedule_timer(probe->callback->get(), Item{.item = i2it(0)},
        ItemNull, false, probe->interval, probe->browser));
    return make_js_undefined();
}

static Item html_timer_nesting_tick(void) {
    auto* probe = html_timer_nesting_probe;
    if (!probe) return make_js_undefined();
    if (probe->count >= 8) {
        ++probe->count;
        return make_js_undefined();
    }
    probe->times[probe->count++] = js_event_loop_virtual_clock_now_ms();
    if (probe->count == 8) {
        if (probe->interval) js_clearInterval(probe->handle->get());
    } else if (!probe->interval) {
        probe->interval = probe->switch_to_interval && probe->count == 6;
        if (probe->microtask_boundary && probe->count == 6)
            js_microtask_enqueue(probe->scheduler->get());
        else html_timer_nesting_schedule();
    }
    return make_js_undefined();
}

TEST(JsCompilerMetrics, EntryVolumeAndReset) {
    JsExecutionBackendScope backend("mir");
    JsExecutionBackendScope timing("1", "JS_TRANSPILE_TIMING");
    Runtime runtime = {};
    runtime_init(&runtime);
    Item result = transpile_js_to_mir(&runtime, "function plus(x){return x+1}plus(41)===42;",
        "compiler-metrics.js", NULL);
    EXPECT_EQ(result.item, ITEM_TRUE);
    JsMirVolumeCounters counters = {};
    js_mir_volume_counters_get(&counters);
    EXPECT_GE(counters.functions_discovered, 2);
    EXPECT_GT(counters.mir_insns_emitted, 0);
    js_mir_reset_last_phase_timing();
    js_mir_volume_counters_get(&counters);
    EXPECT_EQ(counters.functions_discovered, 0);
    EXPECT_EQ(counters.mir_insns_emitted, 0);
    runtime_cleanup(&runtime);
}

TEST(PromotionCell, SaturatingCountersAndOwnerPublication) {
    FnPromotionCell cell = {};
    EXPECT_FALSE(fn_promotion_hot(&cell, 2, true));
    EXPECT_FALSE(fn_promotion_hot(&cell, 2, false));
    EXPECT_TRUE(fn_promotion_hot(&cell, 2, true));
    EXPECT_EQ(fn_promotion_count(&cell.call_count, UINT64_MAX), UINT32_MAX);
    EXPECT_EQ(fn_promotion_count(&cell.call_count), UINT32_MAX);
    cell.state = FN_PROMOTION_QUEUED;
    EXPECT_FALSE(fn_promotion_hot(&cell, 0, true));
    EXPECT_FALSE(fn_promotion_publish(&cell, NULL));
    EXPECT_EQ(cell.state, FN_PROMOTION_QUEUED);
    EXPECT_TRUE(fn_promotion_publish(&cell, &cell));
    EXPECT_EQ(cell.boxed_entry, &cell);
    EXPECT_EQ(cell.state, FN_PROMOTION_COMPILED);
    EXPECT_FALSE(fn_promotion_hot(&cell, 1, true));
}

TEST(JsTimers, HtmlNestingClampsTimeoutsAndIntervalsWithoutChangingNodeTimers) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;", "timer-nesting-bootstrap.js", NULL)));
    js_event_loop_init();
    const struct { const char* name; bool browser; bool interval; bool mixed; bool microtask; } cases[] = {
        {"node timeout", false, false, false, false}, {"HTML timeout", true, false, false, false},
        {"HTML interval", true, true, false, false}, {"HTML mixed", true, false, true, false},
        {"HTML microtask boundary", true, false, false, true}
    };
    for (const auto& entry : cases) {
        SCOPED_TRACE(entry.name);
        js_event_loop_set_virtual_clock(true, 0.0);
        {
            RootFrame roots(3);
            Rooted<Item> callback(roots, js_new_native_function(html_timer_nesting_tick));
            Rooted<Item> handle(roots, ItemNull);
            Rooted<Item> scheduler(roots, js_new_native_function(html_timer_nesting_schedule));
            HtmlTimerNestingProbe probe = {&callback, &handle, &scheduler, {}, 0,
                entry.browser, entry.interval, entry.mixed, entry.microtask};
            html_timer_nesting_probe = &probe;
            handle.set(js_schedule_timer(callback.get(), Item{.item = i2it(0)},
                ItemNull, false, entry.interval, entry.browser));
            for (unsigned turn = 0; turn < 8; ++turn) js_event_loop_pump_nowait();
            bool clamped = entry.browser && !entry.microtask;
            EXPECT_EQ(probe.count, clamped ? 6u : 8u);
            for (unsigned index = 0; index < (clamped ? 6u : 8u); ++index)
                EXPECT_DOUBLE_EQ(probe.times[index], 0.0);
            if (clamped) {
                js_event_loop_advance_virtual_time(4.0, 0);
                EXPECT_EQ(probe.count, 7u);
                EXPECT_DOUBLE_EQ(probe.times[6], 4.0);
                js_event_loop_advance_virtual_time(4.0, 0);
                EXPECT_EQ(probe.count, 8u);
                EXPECT_DOUBLE_EQ(probe.times[7], 8.0);
            }
            js_event_loop_advance_virtual_time(4.0, 0);
            EXPECT_EQ(probe.count, 8u);
            html_timer_nesting_probe = nullptr;
        }
        js_event_loop_shutdown();
        js_event_loop_init();
    }
    runtime_cleanup(&runtime);
}

struct LoadClockTimerProbe {
    int order[4] = {};
    unsigned count = 0;
    unsigned intervals = 0;
};
static thread_local LoadClockTimerProbe* load_clock_timer_probe;

static Item load_clock_timer_tick(Item tag) {
    auto* probe = load_clock_timer_probe;
    if (!probe) return make_js_undefined();
    int id = it2i(tag);
    if (id == 3) ++probe->intervals;
    else if (probe->count < 4) probe->order[probe->count++] = id;
    return make_js_undefined();
}

TEST(JsTimers, FreezeLoadClockKeepsDeadlinesCancellationRefsAndIntervalCadence) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;", "load-clock-bootstrap.js", NULL)));
    js_event_loop_init();
    js_event_loop_set_virtual_clock(false, 0.0);
    {
        RootFrame roots(7);
        Rooted<Item> callback(roots, js_new_native_function(load_clock_timer_tick));
        Rooted<Item> handles[5] = {
            {roots, ItemNull}, {roots, ItemNull}, {roots, ItemNull}, {roots, ItemNull}, {roots, ItemNull}
        };
        Rooted<Item> args(roots, ItemNull);
        LoadClockTimerProbe probe;
        load_clock_timer_probe = &probe;
        const int delays[] = {40, 10, 10, 1, 5};
        for (int id = 0; id < 5; id++) {
            args.set(js_array_new(1));
            args.get().array->items[0] = Item{.item = i2it(id)};
            handles[id].set(js_schedule_timer(callback.get(), Item{.item = i2it(delays[id])},
                args.get(), true, id == 3, false));
        }
        js_clearTimeout(handles[4].get());
        js_call_function(js_get_key_cstr(handles[3].get(), "unref"), handles[3].get(), NULL, 0);
        double before = js_performance_now_ms();
        uv_sleep(60);
        js_event_loop_freeze_load_clock();
        EXPECT_TRUE(js_event_loop_virtual_clock_enabled());
        EXPECT_GE(js_performance_now_ms() - before, 50.0);
        EXPECT_EQ(js_call_function(js_get_key_cstr(handles[3].get(), "hasRef"),
            handles[3].get(), NULL, 0).item, ITEM_FALSE);
        EXPECT_EQ(js_call_function(js_get_key_cstr(handles[0].get(), "hasRef"),
            handles[0].get(), NULL, 0).item, ITEM_TRUE);
        js_event_loop_advance_virtual_time(0.0, 0);
        ASSERT_EQ(probe.count, 3u);
        EXPECT_EQ(probe.order[0], 1);
        EXPECT_EQ(probe.order[1], 2);
        EXPECT_EQ(probe.order[2], 0);
        EXPECT_EQ(probe.intervals, 1u); // an overdue wall interval coalesces missed ticks.
        js_event_loop_advance_virtual_time(0.0, 0);
        EXPECT_EQ(probe.intervals, 1u);
        js_event_loop_advance_virtual_time(10.0, 0);
        EXPECT_EQ(probe.intervals, 11u); // subsequent virtual ticks retain their original cadence.
        js_clearInterval(handles[3].get());
        load_clock_timer_probe = nullptr;
    }
    runtime_cleanup(&runtime);
}

TEST(JsTimers, FirstTimerKeepsItsAsyncResourceAcrossCollection) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;", "first-timer-bootstrap.js", NULL)));
    js_event_loop_init();
    // only the first stamp of a realm allocates the root resource beside the timer's own.
    JsAsyncHooksState* hooks = js_async_hooks_state_ensure(js_active_runtime_state);
    ASSERT_NE(hooks, nullptr);
    ASSERT_EQ(hooks->root_resource.item, 0u);
    {
        RootFrame roots(2);
        Rooted<Item> callback(roots, js_new_native_function(+[]() -> Item { return make_js_undefined(); }));
        Rooted<Item> timer(roots, ItemNull);
        gc_heap_t* gc = runtime.eval_context->heap->gc;
        gc_set_force_collect_interval(gc, 1);
        gc_set_poison_freed(gc, 1);
        timer.set(js_setTimeout(callback.get(), Item{.item = i2it(0)}));
        gc_set_force_collect_interval(gc, 0);
        gc_set_poison_freed(gc, 0);
        ASSERT_FALSE(item_is_error(timer.get()));

        RuntimeResourceTable* resources = js_runtime_resource_table();
        ASSERT_EQ(runtime_resource_table_slot_count(resources), 1);
        // the row roots owner, callback, arguments and then the async resource.
        Item resource = runtime_resource_table_root_value(resources,
            runtime_resource_table_entry_at(resources, 0), 3);
        ASSERT_EQ(get_type_id(resource), LMD_TYPE_MAP);
        // a collected resource gives its slot to the root resource, so both looked alive.
        EXPECT_NE(resource.item, hooks->root_resource.item);
        EXPECT_EQ(js_get_key_cstr(resource, "__lambda_async_id__").item, i2it(2));
        EXPECT_EQ(js_get_key_cstr(hooks->root_resource, "__lambda_async_id__").item, ITEM_JS_UNDEFINED);
        uv_run(lambda_uv_loop(), UV_RUN_ONCE);
        EXPECT_EQ(runtime_resource_table_active_count(resources), 0);
    }
    runtime_cleanup(&runtime);
}

class JsComputedStyleTest : public ::testing::Test {
protected:
    Runtime runtime = {};
    Pool* pool = nullptr;
    Input* input = nullptr;
    DomDocument* document = nullptr;

    void SetUp() override {
        runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;", "computed-style-bootstrap.js", NULL)));
        ASSERT_TRUE(radiant_register_dom_engine_providers());
        dom_engine_bind_host(jube_internal_host_api());
        pool = pool_create();
        ASSERT_NE(pool, nullptr);
        input = Input::create(pool, nullptr);
        ASSERT_NE(input, nullptr);
        document = dom_document_create(input);
        ASSERT_NE(document, nullptr);
        MarkBuilder builder(input);
        Item html = builder.element("html").attr("style", "--Sample: 23px; color: red").final();
        document->root = lam::up(build_dom_tree_from_element(html.element, document, nullptr));
        ASSERT_NE(document->root, nullptr);
    }

    void TearDown() override {
        runtime_cleanup(&runtime);
        if (document) dom_document_destroy(document);
        if (input) input_release_auxiliary_resources(input);
        if (pool) pool_destroy(pool);
    }
};

TEST_F(JsComputedStyleTest, RepeatedCustomReadsReleaseSerializationScratch) {
    RootFrame roots(4);
    Rooted<Item> element(roots, dom_wrap_element(document->root));
    Rooted<Item> style(roots, dom_get_computed_style(element.get(), ItemNull));
    Rooted<Item> name(roots, js_make_string("--Sample"));
    Rooted<Item> result(roots, dom_computed_style_get_property(style.get(), name.get()));
    ASSERT_EQ(get_type_id(result.get()), LMD_TYPE_STRING);
    ASSERT_STREQ(it2s(result.get())->chars, "23px");
    PoolStats before = {}, after = {};
    pool_get_detailed_stats(document->document_pool, &before);
    for (unsigned i = 0; i < 32; ++i) {
        result.set(dom_computed_style_get_property(style.get(), name.get()));
        ASSERT_EQ(get_type_id(result.get()), LMD_TYPE_STRING);
        EXPECT_STREQ(it2s(result.get())->chars, "23px");
    }
    pool_get_detailed_stats(document->document_pool, &after);
    EXPECT_EQ(after.live_bytes, before.live_bytes);
    EXPECT_EQ(after.allocation_count, before.allocation_count);
}

TEST_F(JsComputedStyleTest, CopiedValuesSurviveCollectionAndKeepLiteralNames) {
    RootFrame roots(4);
    Rooted<Item> element(roots, dom_wrap_element(document->root));
    Rooted<Item> style(roots, dom_get_computed_style(element.get(), ItemNull));
    Rooted<Item> name(roots, ItemNull);
    Rooted<Item> result(roots, ItemNull);
    const struct { const char* name; const char* value; } cases[] = {
        {"--Sample", "23px"}, {"--sample", ""},
        {"color", "rgb(255, 0, 0)"}, {"unknownProperty", ""}
    };
    gc_heap_t* gc = runtime.eval_context->heap->gc;
    gc_set_force_collect_interval(gc, 1);
    gc_set_poison_freed(gc, 1);
    for (const auto& entry : cases) {
        name.set(js_make_string(entry.name));
        result.set(dom_computed_style_get_property(style.get(), name.get()));
        heap_gc_collect();
        ASSERT_EQ(get_type_id(result.get()), LMD_TYPE_STRING);
        EXPECT_STREQ(it2s(result.get())->chars, entry.value);
    }
    name.set(js_make_string_len("--Sample\0trailing", 17));
    result.set(dom_computed_style_get_property(style.get(), name.get()));
    EXPECT_STREQ(it2s(result.get())->chars, "");
    name.set(js_make_string("getPropertyValue"));
    EXPECT_EQ(dom_computed_style_get_property(style.get(), name.get()).item, ITEM_NULL);
    gc_set_force_collect_interval(gc, 0);
    gc_set_poison_freed(gc, 0);
}

TEST(JsJson, ParsedContainersTraceLaterPropertyAndElementReplacements) {
    for(const char* backend:{"ast","mir"}) {
        SCOPED_TRACE(backend);JsExecutionBackendScope selected(backend);
        Runtime runtime={};runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime,"0;","json-mutable-bootstrap.js",NULL)));
        gc_heap_t* gc=runtime.eval_context->heap->gc;
        gc_set_force_collect_interval(gc,1);gc_set_poison_freed(gc,1);
        Item result=transpile_js_to_mir(&runtime,R"JS(
            globalThis.mutableJson=JSON.parse('{"links":[{"end":[1,0,1]}],"values":[{}]}');
            mutableJson.links[0].end=[5.5,0,2];
            mutableJson.links[0].payload={nested:[7,8]};
            mutableJson.values[0]={kept:[11,12]};
            true
        )JS","json-mutable-setup.js",NULL);
        EXPECT_EQ(result.item,b2it(true));
        heap_gc_collect();
        result=transpile_js_to_mir(&runtime,R"JS(
            mutableJson.links[0].end[0]===5.5 && mutableJson.links[0].end[2]===2 &&
            mutableJson.links[0].payload.nested[1]===8 && mutableJson.values[0].kept[1]===12 &&
            Object.getPrototypeOf(mutableJson)===Object.prototype &&
            Array.isArray(mutableJson.links) && Array.isArray(mutableJson.links[0].end)
        )JS","json-mutable-check.js",NULL);
        EXPECT_EQ(result.item,b2it(true));
        gc_set_force_collect_interval(gc,0);gc_set_poison_freed(gc,0);runtime_cleanup(&runtime);
    }
}

TEST(JsPropertyDescriptors, WritableOnlyUpdatesConvertAccessorsWithoutCallingGetters) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        const char setup[] = R"JS(
            let descriptorGetterCalls = 0;
            function descriptorGetter() { descriptorGetterCalls++; return 42; }
            const descriptorCases = [
                [{}, 'field'], [function(){}, 'field'],
                [function(){}, 'name'], [function(){}, 'length'],
                [[], '0'], [[], 'field'], [new Error('marker'), 'field'],
                [{}, Symbol('field')]
            ];
            for (const [object, key] of descriptorCases)
                Object.defineProperty(object, key, {
                    get: descriptorGetter, configurable: true, enumerable: true
                });
            true
        )JS";
        Item result = transpile_js_to_mir(&runtime, setup, "descriptor-setup.js", NULL);
        EXPECT_FALSE(item_is_error(result));
        if (!item_is_error(result)) {
            heap_gc_collect();
            const char update[] = R"JS(
                let descriptorValid = true;
                for (const [object, key] of descriptorCases) {
                    Object.defineProperty(object, key, {enumerable: false});
                    const preserved = Object.getOwnPropertyDescriptor(object, key);
                    descriptorValid = descriptorValid && preserved.get === descriptorGetter;
                    const accepted = Reflect.defineProperty(object, key, {
                        writable: false, configurable: false
                    });
                    const data = Object.getOwnPropertyDescriptor(object, key);
                    descriptorValid = descriptorValid && accepted && !('get' in data) &&
                        !('set' in data) && data.value === undefined &&
                        data.writable === false && data.configurable === false &&
                        data.enumerable === false &&
                        !Reflect.defineProperty(object, key, {writable: true});
                }
                const writable = {get field() { descriptorGetterCalls++; return 42; }};
                Object.defineProperty(writable, 'field', {writable: true});
                const writableData = Object.getOwnPropertyDescriptor(writable, 'field');
                const acceptedLegacy = Reflect.defineProperty(RegExp, '$1', {
                    writable: false, configurable: false
                });
                const legacy = Reflect.getOwnPropertyDescriptor(RegExp, '$1');
                descriptorValid && descriptorGetterCalls === 0 &&
                    writableData.value === undefined && writableData.writable === true &&
                    !('get' in writableData) && acceptedLegacy &&
                    legacy.writable === false && legacy.configurable === false &&
                    legacy.value === undefined && !('get' in legacy)
            )JS";
            result = transpile_js_to_mir(&runtime, update, "descriptor-update.js", NULL);
            EXPECT_FALSE(item_is_error(result));
            if (!item_is_error(result)) EXPECT_EQ(result.item, b2it(true));
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsArguments, ArrayLikeGettersRetainEarlierArgumentsAcrossCollection) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;",
            "apply-getter-setup.js", NULL)));
        gc_heap_t* gc = runtime.eval_context->heap->gc;
        gc_set_poison_freed(gc, 1);
        js_set_global_property(js_name_item("collectApplyArgs"),
            js_new_native_function(js_apply_getter_collect), 0);
        // index zero returns an unpublished object; only the argument-list
        // builder can retain it when index one's getter collects (D6.4.1).
        const char source[] =
            "function receive(a, b) { return a.value + b.value; } "
            "function Box(a, b) { this.value = receive(a, b); } "
            "function list() { return {length: 2, "
            "get 0() { return {value: 40}; }, "
            "get 1() { collectApplyArgs(); return {value: 2}; }}; } "
            "receive.apply(null, list()) + "
            "Reflect.apply(receive, null, list()) + "
            "Reflect.construct(Box, list()).value;";
        Item result = transpile_js_to_mir(&runtime, source,
            "apply-getter-roots.js", NULL);
        EXPECT_FALSE(item_is_error(result));
        if (!item_is_error(result)) {
            EXPECT_EQ(js_strict_equal(result, flt2it(126.0)).item, b2it(true));
        }
        gc_set_poison_freed(gc, 0);
        runtime_cleanup(&runtime);
    }
}

TEST(JsStructuredClone, RetainsRecursiveDestinationsAcrossEveryAllocation) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;",
            "clone-roots-setup.js", NULL)));
        gc_heap_t* gc = runtime.eval_context->heap->gc;
        gc_set_force_collect_interval(gc, 1);
        gc_set_poison_freed(gc, 1);
        const char source[] =
            "const source = {nested: {value: 40}, list: [{value: 2}]}; "
            "const cloned = structuredClone(source); "
            "cloned !== source && cloned.nested !== source.nested && "
            "cloned.list !== source.list && cloned.list[0] !== source.list[0] && "
            "cloned.nested.value + cloned.list[0].value === 42;";
        Item result = transpile_js_to_mir(&runtime, source,
            "clone-recursive-roots.js", NULL);
        EXPECT_FALSE(item_is_error(result));
        if (!item_is_error(result)) EXPECT_EQ(result.item, b2it(true));
        gc_set_force_collect_interval(gc, 0);
        gc_set_poison_freed(gc, 0);
        runtime_cleanup(&runtime);
    }
}

TEST(JsStructuredClone, SharedBuffersKeepDistinctCarriersAndReleaseSharedHandle) {
    for (const char* backend : {"ast", "mir"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        int64_t allocations = byte_storage_allocation_count();
        int64_t releases = byte_storage_release_count();
        Runtime runtime = {};
        runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;",
            "shared-clone-setup.js", NULL)));
        gc_heap_t* gc = runtime.eval_context->heap->gc;
        gc_set_force_collect_interval(gc, 1);
        gc_set_poison_freed(gc, 1);
        const char* source = R"JS(
            let source=new SharedArrayBuffer(8,{maxByteLength:32});
            let copy=structuredClone(source);
            let typed=structuredClone(new Int32Array(source,4));
            let data=structuredClone(new DataView(source,4));
            let fixed=structuredClone(new Uint8Array(source,2,3));
            let ok=source!==copy && copy instanceof SharedArrayBuffer &&
                typed instanceof Int32Array && data instanceof DataView;
            copy.grow(16);typed[0]=42;
            ok=ok && source.byteLength===16 && typed.length===3 &&
                data.byteLength===12 && data.getInt32(0,true)===42 && fixed.length===3;
            source=null;copy=null;gc();
            data.setInt32(0,7,true);gc();
            ok && typed[0]===7
        )JS";
        Item result = transpile_js_to_mir(&runtime, source, "shared-clone.js", NULL);
        EXPECT_FALSE(item_is_error(result));
        if (!item_is_error(result)) EXPECT_EQ(result.item, ITEM_TRUE);
        gc_set_force_collect_interval(gc, 0);
        gc_set_poison_freed(gc, 0);
        runtime_cleanup(&runtime);
        EXPECT_EQ(byte_storage_allocation_count()-allocations,
            byte_storage_release_count()-releases);
    }
}

TEST(JsAgentState, KeepsQueuesGlobalsAndTimerOwnershipSeparate) {
    JsExecutionBackendScope selected("mir");
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_FALSE(item_is_error(transpile_js_to_mir(&runtime, "0;", "agent-state-setup.js", NULL)));
    JsRuntimeState* parent = js_active_runtime_state;
    JsRuntimeState* agent = js_runtime_state_create_agent(context);
    ASSERT_NE(agent, nullptr);
    EXPECT_NE(agent->event_loop, parent->event_loop);
    EXPECT_NE(agent->global_environment, parent->global_environment);
    {
        RootFrame roots(4);
        Rooted<Item> parent_global(roots, js_get_global_this()), agent_global(roots, ItemNull),
            callback(roots, ItemNull), timer(roots, ItemNull);
        auto configure = [&]() {
            js_active_runtime_state = agent;
            ASSERT_TRUE(js_runtime_state_init(context));
            ASSERT_EQ(js_runtime_state_for(context), agent);
            ASSERT_TRUE(js_runtime_state_ensure_input(context));
            agent_global.set(js_get_global_this());
            callback.set(js_new_native_function(+[]() -> Item {
                js_set_global_property(js_name_item("agentTick"), Item{.item = ITEM_TRUE}, 0);
                return make_js_undefined();
            }));
            js_microtask_enqueue(callback.get());
            timer.set(js_setTimeout(callback.get(), Item{.item = i2it(0)}));
            ASSERT_FALSE(item_is_error(timer.get()));
        };
        configure();
        js_active_runtime_state = parent;
        EXPECT_EQ(js_runtime_state_for(context), parent);
        EXPECT_NE(parent_global.get().item, agent_global.get().item);
        EXPECT_EQ(runtime_job_queue_size(&agent->event_loop->microtask_queue), 1);
        EXPECT_EQ(runtime_job_queue_size(&parent->event_loop->microtask_queue), 0);
        EXPECT_FALSE(item_is_error(js_microtask_flush_result()));
        EXPECT_EQ(runtime_job_queue_size(&agent->event_loop->microtask_queue), 1);
        heap_gc_collect();
        uv_run(lambda_uv_loop(), UV_RUN_ONCE);
        EXPECT_EQ(js_active_runtime_state, parent);
        EXPECT_FALSE(agent->event_loop->callback_running);
        EXPECT_EQ(js_get_key_cstr(agent_global.get(), "agentTick").item, ITEM_TRUE);
        EXPECT_EQ(js_get_key_cstr(parent_global.get(), "agentTick").item, ITEM_JS_UNDEFINED);
        js_active_runtime_state = agent;
        EXPECT_FALSE(item_is_error(js_microtask_flush_result()));
        js_active_runtime_state = parent;
        EXPECT_EQ(runtime_job_queue_size(&agent->event_loop->microtask_queue), 0);
    }
    js_runtime_state_destroy_agent(agent);
    EXPECT_EQ(js_runtime_state_for(context), parent);
    EXPECT_EQ(context_capsule(context, CONTEXT_CAPSULE_JS_RUNTIME), parent);
    heap_gc_collect();
    runtime_cleanup(&runtime);
}

static void check_native_event_gc(const char* name, void (*check)()) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = "0;";
    Item warmup = js_interp_execute_source(&runtime, source, sizeof(source) - 1, name, NULL);
    EXPECT_FALSE(item_is_error(warmup));
    if (!item_is_error(warmup)) {
        gc_heap_t* gc = runtime.eval_context->heap->gc;
        gc_set_force_collect_interval(gc, 1);
        check();
        gc_set_force_collect_interval(gc, 0);
    }
    runtime_cleanup(&runtime);
}

TEST(JsDomEvents, NativeFocusConstructionRetainsUncachedRelatedTarget) {
    check_native_event_gc("native-focus-roots.js", +[]() {
        {
            RootFrame roots(2);
            Rooted<Item> event(roots, ItemNull);
            Item related = ItemNull;
            TypeId related_type = LMD_TYPE_NULL;
            {
                RootFrame setup_roots(1);
                Rooted<Item> target(setup_roots, js_new_object());
                js_set_key_default(target.get(), js_name_item("marker"), Item{.item = i2it(73)});
                related = target.get();
                related_type = get_type_id(related);
            }
            // only the factory can retain this argument during init allocation.
            event.set(js_create_native_focus_event("focusin", related));
            Rooted<Item> observed(roots, js_get_name_key(event.get(), "relatedTarget"));
            EXPECT_EQ(get_type_id(observed.get()), related_type);
            if (get_type_id(observed.get()) == related_type) {
                EXPECT_EQ(observed.get().item, related.item);
                EXPECT_EQ(js_get_name_key(observed.get(), "marker").item, i2it(73));
                heap_gc_collect();
                EXPECT_EQ(js_get_name_key(observed.get(), "marker").item, i2it(73));
            }
            EXPECT_EQ(js_get_name_key(event.get(), "isTrusted").item, b2it(true));
        }
    });
}

TEST(JsDomEvents, NativeMouseBoundariesRetainRelatedTargetAndEventFlags) {
    check_native_event_gc("native-mouse-roots.js", +[]() {
        const char* types[] = {"mouseenter", "mouseleave", "mouseover", "mouseout"};
        for (int i = 0; i < 4; i++) {
            SCOPED_TRACE(types[i]);
            RootFrame roots(2);
            Rooted<Item> event(roots, ItemNull);
            Item related = ItemNull;
            {
                RootFrame setup_roots(1);
                Rooted<Item> target(setup_roots, js_new_object());
                js_set_key_default(target.get(), js_name_item("marker"), Item{.item = i2it(73)});
                related = target.get();
            }
            // the native factory owns this weakly cached argument during allocation.
            event.set(js_create_native_mouse_event(types[i], 10, 20, 0, 0,
                false, false, false, false, 0, related));
            Rooted<Item> observed(roots, js_get_name_key(event.get(), "relatedTarget"));
            EXPECT_EQ(observed.get().item, related.item);
            EXPECT_EQ(js_get_name_key(observed.get(), "marker").item, i2it(73));
            heap_gc_collect();
            EXPECT_EQ(js_get_name_key(observed.get(), "marker").item, i2it(73));
            bool bubbles = i >= 2;
            EXPECT_EQ(js_get_name_key(event.get(), "bubbles").item, b2it(bubbles));
            EXPECT_EQ(js_get_name_key(event.get(), "cancelable").item, b2it(bubbles));
            EXPECT_EQ(js_get_name_key(event.get(), "composed").item, b2it(bubbles));
            EXPECT_EQ(js_get_name_key(event.get(), "isTrusted").item, b2it(true));
        }
    });
}

TEST(JsDomEvents, NativeKeyboardAndCompositionRetainTypeAndPayload) {
    check_native_event_gc("native-keyboard-composition-roots.js", +[]() {
        RootFrame roots(1);
        Rooted<Item> event(roots, js_create_native_keyboard_event("keydown", "b", "KeyB", 66,
            true, false, false, false, false));
        EXPECT_STREQ(fn_to_cstr(js_get_name_key(event.get(), "type")), "keydown");
        EXPECT_STREQ(fn_to_cstr(js_get_name_key(event.get(), "key")), "b");
        EXPECT_STREQ(fn_to_cstr(js_get_name_key(event.get(), "code")), "KeyB");
        EXPECT_EQ(js_get_name_key(event.get(), "ctrlKey").item, b2it(true));
        EXPECT_EQ(js_get_name_key(event.get(), "keyCode").item, i2it(66));
        event.set(js_create_native_composition_event("compositionupdate", "北京"));
        heap_gc_collect();
        EXPECT_STREQ(fn_to_cstr(js_get_name_key(event.get(), "type")), "compositionupdate");
        EXPECT_STREQ(fn_to_cstr(js_get_name_key(event.get(), "data")), "北京");
        EXPECT_EQ(js_get_name_key(event.get(), "isTrusted").item, b2it(true));
    });
}

TEST(JsObjectMetadata, LambdaInputShapesRemainNeutralAfterJsBootstrap) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "var parsed = JSON.parse('{\"empty\":{},\"point\":{\"x\":1,\"y\":2}}');"
        "Object.getPrototypeOf(parsed) === Object.prototype && "
        "Object.getPrototypeOf(parsed.empty) === Object.prototype && "
        "Object.getPrototypeOf(parsed.point) === Object.prototype;";
    Item warmup = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "separate-shape-roots.js", NULL);
    EXPECT_EQ(warmup.item, b2it(true));
    EXPECT_EQ(EmptyMap.js_meta, nullptr);
    if (!item_is_error(warmup)) {
        RootFrame roots(1);
        Rooted<Item> object(roots, js_new_object());
        EXPECT_TRUE(js_object_has_class(object.get(), JS_CLASS_OBJECT));
        Pool* pool = mem_pool_create(NULL, MEM_ROLE_INPUT, "test.js.neutral.input");
        Input* input = pool ? Input::create(pool) : nullptr;
        EXPECT_NE(input, nullptr);
        if (input) {
            MarkBuilder builder(input);
            Item empty = builder.map().final();
            Item point = builder.map().put("x", (int64_t)1)
                .put("y", (int64_t)2).final();
            EXPECT_EQ(((TypeMap*)empty.map->type)->js_meta, nullptr);
            TypeMap* parent = (TypeMap*)point.map->type;
            EXPECT_EQ(parent->js_meta, nullptr);
            // Loading Lambda data after JS bootstrap must still take the
            // bounded contract edge, rather than clone every call (D3.4.7).
            Input* tree = runtime_shape_tree();
            ShapeEntry* x = typemap_first_field(parent);
            TypeMap* number = type_tree_retype_contract(tree, parent, x, &TYPE_NUMBER);
            EXPECT_NE(number, nullptr);
            EXPECT_EQ(type_tree_retype_contract(tree, parent, x, &TYPE_NUMBER), number);
            if (number) EXPECT_EQ(number->js_meta, nullptr);
        }
        if (pool) mem_pool_destroy(pool);
    }
    runtime_cleanup(&runtime);
}

TEST(JsModuleResolution, ResolvesHttpModuleSpecifiersAsUrls) {
    char resolved[256];
    const char* base = "https://docs.example.test/vite/assets/main.js";

    jm_resolve_module_path(base, "./chunk.js", 10, resolved, sizeof(resolved));
    EXPECT_STREQ(resolved, "https://docs.example.test/vite/assets/chunk.js");

    jm_resolve_module_path(base, "../shared.js", 12, resolved, sizeof(resolved));
    EXPECT_STREQ(resolved, "https://docs.example.test/vite/shared.js");

    jm_resolve_module_path(base, "/vite/assets/root.js", 20, resolved, sizeof(resolved));
    EXPECT_STREQ(resolved, "https://docs.example.test/vite/assets/root.js");
}

TEST(JsModuleResolution, CanonicalRegistryLookupsPreserveAliasesAndRuntimeOwnership) {
    const char* path = "test/js/interp_esm/dep.mjs";
    char* canonical = file_realpath(path);
    ASSERT_NE(canonical, nullptr);
    Runtime first = {}, second = {};
    runtime_init(&first);
    runtime_init(&second);
    module_register_for_runtime(&first, path, "js", ItemNull, nullptr);
    module_register_for_runtime(&second, canonical, "js", ItemNull, nullptr);
    ModuleDescriptor* original = module_get_for_runtime(&first, path);
    ModuleDescriptor* independent = module_get_for_runtime(&second, canonical);
    EXPECT_NE(original, nullptr);
    EXPECT_NE(independent, nullptr);
    EXPECT_NE(original, independent);
    EXPECT_EQ(module_get_for_runtime(&first, canonical), original);
    EXPECT_EQ(module_get_for_runtime(&first, path), original);
    EXPECT_EQ(module_get_for_runtime(&first, "test/js/interp_esm/../interp_esm/dep.mjs"), original);
    EXPECT_EQ(module_get_for_runtime(&second, canonical), independent);
    // updating through an alias must remain visible through the linked canonical key.
    module_register_for_runtime(&first, path, "js", Item{.item = b2it(true)}, nullptr);
    EXPECT_EQ(original ? original->namespace_obj.item : 0, b2it(true));
    EXPECT_EQ(independent ? independent->namespace_obj.item : 0, ItemNull.item);
    EXPECT_EQ(module_get_for_runtime(&first, canonical), original);
    EXPECT_EQ(module_get_for_runtime(&first, "test/js/interp_esm/missing-registry-module.mjs"), nullptr);
    runtime_cleanup(&second);
    runtime_cleanup(&first);
    mem_free(canonical);
}

#ifdef _WIN32
TEST(JsModuleResolution, ResolvesImportsFromCanonicalWindowsPaths) {
    char resolved[256];
    const char* base = "C:\\Projects\\lambda\\test\\js\\main.mjs";

    jm_resolve_module_path(base, "./dependency.mjs", 16, resolved, sizeof(resolved));
    EXPECT_STREQ(resolved, "C:\\Projects\\lambda\\test\\js\\dependency.mjs");
}
#endif

TEST(JsModuleResolution, ClassifiesHttpModuleSourcesForUrlCacheEntries) {
    EXPECT_TRUE(js_path_is_http_url("https://docs.example.test/vite/main.js"));
    EXPECT_TRUE(js_path_is_http_url("http://docs.example.test/vite/main.js"));
    EXPECT_FALSE(js_path_is_http_url("/vite/main.js"));
    EXPECT_FALSE(js_path_is_http_url("main.js"));
}

TEST(JsModuleResolution, MissingModuleErrorKeepsItsFieldsAcrossCollection) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "0;", 2, "missing-module-setup.js", nullptr)));
    {
        RootFrame roots(3);
        Rooted<Item> specifier(roots, js_make_string("./temp/no-such-module"));
        Rooted<Item> error(roots, ItemNull);
        Rooted<Item> field(roots, ItemNull);
        gc_heap_t* gc = runtime.eval_context->heap->gc;
        gc_set_force_collect_interval(gc, 1);
        gc_set_poison_freed(gc, 1);
        error.set(js_require(specifier.get()));
        gc_set_force_collect_interval(gc, 0);
        gc_set_poison_freed(gc, 0);
        ASSERT_TRUE(item_is_error(error.get()));
        error.set(js_error_lane_payload(error.get()));
        const struct { const char* key; const char* value; } fields[] = {
            {"name", "Error"}, {"code", "MODULE_NOT_FOUND"},
            {"message", "Cannot find module './temp/no-such-module'"}
        };
        for (const auto& entry : fields) {
            SCOPED_TRACE(entry.key);
            field.set(js_get_key_cstr(error.get(), entry.key));
            EXPECT_TRUE(js_string_equals(field.get(), entry.value));
        }
    }
    runtime_cleanup(&runtime);
}

TEST(JsModuleResolution, AdmissionPrecedesWarmNamespacesInBothExecutionBackends) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        SCOPED_TRACE(backend); JsExecutionBackendScope selected(backend);
        Runtime runtime = {}; runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "0;", 2, "admission-setup.js", nullptr)));
        const char remote[] = "https://example.test/admission.mjs";
        const char module[] = "export const answer=42;";
        ASSERT_FALSE(item_is_error(transpile_js_module_to_mir(&runtime, module, remote)));
        runtime.resource_policy = INPUT_RESOURCE_LOCAL_ONLY;
        {
            RootFrame roots(1);
            Rooted<Item> promise(roots, js_dynamic_import(js_make_string(remote)));
            EXPECT_STREQ(js_promise_state_name(promise.get()), "rejected");
            EXPECT_TRUE(item_is_error(js_require(js_make_string(remote))));
        }
        const char importer[] = "import {answer} from 'https://example.test/admission.mjs'; export const observed=answer;";
        Item result = transpile_js_module_to_mir(&runtime, importer, "admission-local.mjs");
        EXPECT_TRUE(item_is_error(result));
        runtime_cleanup(&runtime);
    }
}

TEST(JsCallableDefinitions, SharesAstDefinitionWithoutSharingCaptures) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = "function classFactory(x) { return class { value = x; }; } "
        "var A = classFactory(3); var B = classFactory(4); "
        "var av = new A(); var bv = new B(); "
        "function make(x) { return function() { return x; }; } "
        "var first = make(1); var second = make(2); first;";
    Item first = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "definitions.js", NULL);
    ASSERT_EQ(get_type_id(first), LMD_TYPE_FUNC);
    const char read_second[] = "second;";
    Item second = js_interp_execute_source(&runtime, read_second, sizeof(read_second) - 1,
        "read-definition.js", NULL);
    ASSERT_EQ(get_type_id(second), LMD_TYPE_FUNC);
    JsFunction* a = (JsFunction*)first.function;
    JsFunction* b = (JsFunction*)second.function;
    EXPECT_NE(a, b);
    EXPECT_EQ((void*)a, (void*)static_cast<Function*>(a));
    EXPECT_TRUE(function_has_abi(static_cast<Function*>(a),
        FN_ENTRY_ABI_JS_FUNCTION));
    EXPECT_EQ(a->code, b->code);
    EXPECT_EQ(js_fn_ast_definition(a), js_fn_ast_definition(b));
    EXPECT_EQ(a->code->definition, js_fn_ast_definition(a)->definition);
    EXPECT_EQ(a->code->definition_module,
        js_fn_ast_definition(a)->definition_module);
    EXPECT_EQ(a->code->param_count, js_fn_param_count(a));
    EXPECT_NE(js_fn_ast(a)->env, js_fn_ast(b)->env);
    EXPECT_EQ(js_call_function(first, ItemNull, NULL, 0).item, flt2it(1.0).item);
    EXPECT_EQ(js_call_function(second, ItemNull, NULL, 0).item, flt2it(2.0).item);
    JsScript* script = (JsScript*)runtime.scripts->data[0];
    EXPECT_EQ(hashmap_count(script->field_initializers), 1u);
    const char fields[] = "av.value + bv.value;";
    EXPECT_EQ(js_interp_execute_source(&runtime, fields, sizeof(fields) - 1,
        "read-fields.js", NULL).item, flt2it(7.0).item);
    runtime_cleanup(&runtime);
}

TEST(JsCallableDefinitions, FieldMetadataKeepsCaptureAndInitializationOrder) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend_name : backends) {
        JsExecutionBackendScope backend(backend_name);
        Runtime runtime = {};
        runtime_init(&runtime);
        const char source[] =
            "var hits=[]; function make(seed) { return class { "
            "value=(hits.push('value'+seed),seed); "
            "static token=(hits.push('static'+seed),seed*2); "
            "static { hits.push('block'+seed); this.after=this.token+1; } "
            "}; } var A=make(3), B=make(7); var a=new A(), b=new B(); "
            "[hits.join(','),a.value,b.value,A.after,B.after];";
        {
            RootFrame roots(1);
            Rooted<Item> result(roots, transpile_js_to_mir(&runtime, source,
                "field-metadata-captures.js", NULL));
            ASSERT_FALSE(item_is_error(result.get())) << backend_name;
            EXPECT_EQ(js_strict_equal(js_elements_get_int(result.get(), 0),
                js_make_string("static3,block3,static7,block7,value3,value7")).item, b2it(true));
            const double expected[] = {3, 7, 7, 15};
            for (int i = 0; i < 4; i++) EXPECT_EQ(js_strict_equal(
                js_elements_get_int(result.get(), i + 1), flt2it(expected[i])).item, b2it(true));
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsCallableDefinitions, CachesParameterShapeAndFormalLength) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "function mapped(first, second) { first = 40; return arguments[0]; } "
        "function factory(default_value) { return function(first, second = default_value, ...rest) "
        "{ return first + second + rest.length; }; } "
        "var first = factory(40); var second = factory(41); "
        "class Box { constructor(first, second = 2, ...rest) {} } "
        "[mapped(1, 2), first.length, Box.length];";
    Item lengths = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "cached-parameter-shape.js", NULL);

    ASSERT_FALSE(item_is_error(lengths));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(lengths, 0), flt2it(40.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(lengths, 1), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(lengths, 2), flt2it(1.0)).item,
        b2it(true));

    const char read_first[] = "first;";
    Item first = js_interp_execute_source(&runtime, read_first, sizeof(read_first) - 1,
        "read-cached-first.js", NULL);
    const char read_second[] = "second;";
    Item second = js_interp_execute_source(&runtime, read_second, sizeof(read_second) - 1,
        "read-cached-second.js", NULL);
    const char read_mapped[] = "mapped;";
    Item mapped = js_interp_execute_source(&runtime, read_mapped, sizeof(read_mapped) - 1,
        "read-cached-mapped.js", NULL);

    ASSERT_EQ(get_type_id(first), LMD_TYPE_FUNC);
    ASSERT_EQ(get_type_id(second), LMD_TYPE_FUNC);
    ASSERT_EQ(get_type_id(mapped), LMD_TYPE_FUNC);
    JsFunction* first_function = (JsFunction*)first.function;
    JsFunction* second_function = (JsFunction*)second.function;
    JsFunction* mapped_function = (JsFunction*)mapped.function;
    ASSERT_EQ(first_function->code, second_function->code);
    EXPECT_EQ(first_function->code->param_count, 3);
    EXPECT_EQ(first_function->code->formal_length, 1);
    EXPECT_TRUE(first_function->code->has_non_simple_params);
    EXPECT_FALSE(js_fn_ast_has_simple_params(first_function));
    EXPECT_EQ(mapped_function->code->param_count, 2);
    EXPECT_EQ(mapped_function->code->formal_length, 2);
    EXPECT_FALSE(mapped_function->code->has_non_simple_params);
    EXPECT_TRUE(js_fn_ast_has_simple_params(mapped_function));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ElidesProvenEmptyFunctionEnvironment) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "function outer() { return function() { return 7; }; } "
        "function observesArguments() { return arguments.length; } "
        "function ownsLocal() { let value = 1; return value; } "
        "function captures(value) { function empty() { "
        "return function() { return value; }; } return empty(); } "
        "var captured = captures(8); "
        "outer;";
    Item outer_item = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "elided-function-environment.js", NULL);
    ASSERT_EQ(get_type_id(outer_item), LMD_TYPE_FUNC);

    const char arguments_source[] = "observesArguments;";
    Item arguments_item = js_interp_execute_source(&runtime, arguments_source,
        sizeof(arguments_source) - 1, "read-observes-arguments.js", NULL);
    const char local_source[] = "ownsLocal;";
    Item local_item = js_interp_execute_source(&runtime, local_source,
        sizeof(local_source) - 1, "read-owns-local.js", NULL);
    const char captured_source[] = "captured;";
    Item captured_item = js_interp_execute_source(&runtime, captured_source,
        sizeof(captured_source) - 1, "read-captured.js", NULL);
    ASSERT_EQ(get_type_id(arguments_item), LMD_TYPE_FUNC);
    ASSERT_EQ(get_type_id(local_item), LMD_TYPE_FUNC);
    ASSERT_EQ(get_type_id(captured_item), LMD_TYPE_FUNC);

    JsFunction* outer = (JsFunction*)outer_item.function;
    EXPECT_TRUE(js_fn_ast_elides_function_environment(outer));
    EXPECT_FALSE(js_fn_ast_elides_function_environment(
        (JsFunction*)arguments_item.function));
    EXPECT_FALSE(js_fn_ast_elides_function_environment(
        (JsFunction*)local_item.function));

    Item escaped = js_call_function(outer_item, make_js_undefined(), NULL, 0);
    ASSERT_EQ(get_type_id(escaped), LMD_TYPE_FUNC);
    // The escaped closure received the outer closure environment, not a
    // short-lived empty record from the call that created it.
    EXPECT_EQ(js_fn_ast((JsFunction*)escaped.function)->env, nullptr);
    EXPECT_EQ(js_call_function(escaped, make_js_undefined(), NULL, 0).item,
        flt2it(7.0).item);
    {
        PersistentRooted<Item> captured_root(captured_item);
        ASSERT_TRUE(captured_root.valid());
        heap_gc_collect();
        // `empty` has no own bindings, but its escaped child must keep the
        // surrounding `captures` environment rather than a popped call record.
        EXPECT_EQ(js_call_function(captured_root.get(), make_js_undefined(), NULL, 0).item,
            flt2it(8.0).item);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PlansImmutableCallArgumentShapeAtBuild) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = "callee(1, 2); callee(...values);";
    JsScript* script = js_interp_prepare_script(&runtime, source, sizeof(source) - 1,
        "planned-call-shape.js", false);

    ASSERT_NE(script, nullptr);
    JsProgramNode* program = (JsProgramNode*)script->ast_root;
    ASSERT_NE(program, nullptr);
    ASSERT_NE(program->body, nullptr);
    ASSERT_EQ(program->body->node_type, AST_NODE_EXPR_STMT);
    JsExpressionStatementNode* first_statement =
        (JsExpressionStatementNode*)program->body;
    ASSERT_EQ(first_statement->expression->node_type, AST_NODE_CALL_EXPR);
    JsCallNode* plain_call = (JsCallNode*)first_statement->expression;
    ASSERT_NE(program->body->next, nullptr);
    ASSERT_EQ(program->body->next->node_type, AST_NODE_EXPR_STMT);
    JsExpressionStatementNode* second_statement =
        (JsExpressionStatementNode*)program->body->next;
    ASSERT_EQ(second_statement->expression->node_type, AST_NODE_CALL_EXPR);
    JsCallNode* spread_call = (JsCallNode*)second_statement->expression;

    EXPECT_TRUE(plain_call->interp_call_shape_planned);
    EXPECT_EQ(plain_call->interp_source_argc, 2u);
    EXPECT_FALSE(plain_call->interp_has_spread_args);
    EXPECT_TRUE(spread_call->interp_call_shape_planned);
    EXPECT_EQ(spread_call->interp_source_argc, 1u);
    EXPECT_TRUE(spread_call->interp_has_spread_args);

    runtime_cleanup(&runtime);
}

static uint64_t js_test_callable_target(Context*, uint64_t value) { return value; }

TEST(JsRuntimeResources, SharesOneContextCapsuleAcrossHostOwners) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = "0;";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, source,
        sizeof(source) - 1, "resource-capsule.js", NULL)));

    EvalContext* owner = runtime.eval_context;
    ASSERT_NE(owner, nullptr);
    RuntimeResourceTable* resources = js_runtime_resource_table();
    ASSERT_NE(resources, nullptr);
    EXPECT_EQ(resources, context_capsule(owner,
        CONTEXT_CAPSULE_RUNTIME_RESOURCES));

    {
        RootFrame roots(1);
        Rooted<Item> resource_owner(roots, js_new_object());
        const RuntimeResourceDescriptor* descriptor =
            runtime_resource_descriptor_from_legacy_name("timer");
        ASSERT_NE(descriptor, nullptr);
        uint32_t id = runtime_resource_table_add(resources, resource_owner.get(),
            descriptor, NULL, NULL, true);
        ASSERT_NE(id, 0u);
        EXPECT_EQ(runtime_resource_table_active_count(resources), 1);
        EXPECT_EQ(runtime_resource_table_value(resources,
            runtime_resource_table_entry(resources, id)).item,
            resource_owner.get().item);
        runtime_resource_table_remove(resources, id);
        EXPECT_EQ(runtime_resource_table_active_count(resources), 0);
    }

    runtime_cleanup(&runtime);
}

TEST(JsScalarAnalysis, ResultFactsDoNotWeakenCallEffects) {
    JitImportMetadata metadata = {};
    ASSERT_TRUE(jit_import_get_metadata("js_add", &metadata));
    EXPECT_EQ(jit_import_scalar_return_class(&metadata), SCALAR_RETURN_F64);
    EXPECT_EQ(metadata.gc_effect, JIT_EFFECT_MAY_GC);
    EXPECT_EQ(metadata.reentry_effect, JIT_REENTRY_YES);
    EXPECT_EQ(metadata.exception_effect, JIT_EXCEPTION_MAY_SET);
    EXPECT_EQ(metadata.flags & JIT_IMPORT_NUMBER_STACK_PRESERVES, 0u);
    ASSERT_TRUE(jit_import_get_metadata("js_subtract", &metadata));
    EXPECT_NE(metadata.flags & JIT_IMPORT_RESULT_CALLER_OWNED, 0u);
    EXPECT_EQ(metadata.flags & JIT_IMPORT_NUMBER_STACK_PRESERVES, 0u);
    metadata = {};
    metadata.ret_class = JIT_VALUE_BOXED_ITEM;
    EXPECT_EQ(jit_import_scalar_return_class(&metadata), SCALAR_RETURN_DYNAMIC);
    EXPECT_EQ(jit_scalar_return_class_for_type(LMD_TYPE_ANY), SCALAR_RETURN_DYNAMIC);
    EXPECT_EQ(jit_scalar_return_class_for_type(LMD_TYPE_FLOAT), SCALAR_RETURN_F64);
    EXPECT_EQ(jit_scalar_return_class_for_type(LMD_TYPE_INT64), SCALAR_RETURN_I64);
    EXPECT_EQ(jit_scalar_return_class_for_type(LMD_TYPE_STRING), SCALAR_RETURN_NONE);
}

static Item js_test_async_close_returns_undefined() {
    return make_js_undefined();
}

TEST(JsIteratorClose, RawAsyncCloseDistinguishesAbsentReturnFromUndefined) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char bootstrap_source[] = "0;";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime,
        bootstrap_source, sizeof(bootstrap_source) - 1,
        "iterator-close-unit-bootstrap.js", NULL)));

    {
        RootFrame roots(4);
        Rooted<Item> absent_iterator(roots, js_new_object());
        Rooted<Item> callable_iterator(roots, js_new_object());
        Rooted<Item> return_fn(roots,
            js_new_native_function(js_test_async_close_returns_undefined));
        Rooted<Item> return_key(roots, js_name_item("return", 6));
        ASSERT_FALSE(item_is_error(js_set_key_default(callable_iterator.get(),
            return_key.get(), return_fn.get())));

        Item absent_result = js_async_iterator_close_result(absent_iterator.get());
        ASSERT_FALSE(item_is_error(absent_result));
        EXPECT_FALSE(js_async_iterator_close_needs_await(absent_result));

        Item undefined_result = js_async_iterator_close_result(callable_iterator.get());
        ASSERT_FALSE(item_is_error(undefined_result));
        EXPECT_TRUE(js_async_iterator_close_needs_await(undefined_result));
        EXPECT_EQ(undefined_result.item, make_js_undefined().item);
    }

    runtime_cleanup(&runtime);
}

TEST(JsIteratorClose, RecordAsyncClosePreservesAbsentAndUndefined) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char bootstrap[] = "0;";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, bootstrap,
        sizeof(bootstrap) - 1, "iterator-close-record-bootstrap.js", NULL)));

    {
        RootFrame roots(6);
        const char source[] =
            "[{ [Symbol.asyncIterator]() { return this; } },"
            " { [Symbol.asyncIterator]() { return this; } }];";
        Rooted<Item> iterators(roots, js_interp_execute_source(&runtime, source,
            sizeof(source) - 1, "iterator-close-record.js", NULL));
        ASSERT_FALSE(item_is_error(iterators.get()));
        ASSERT_EQ(get_type_id(iterators.get()), LMD_TYPE_ARRAY);
        ASSERT_EQ(iterators.get().array->length, 2);
        Rooted<Item> absent_record(roots, ItemNull);
        Rooted<Item> callable_record(roots, ItemNull);
        Rooted<Item> return_fn(roots,
            js_new_native_function(js_test_async_close_returns_undefined));
        Rooted<Item> return_key(roots, js_name_item("return", 6));
        Rooted<Item> raw_array(roots, js_array_new(0));
        ASSERT_FALSE(item_is_error(raw_array.get()));
        ASSERT_FALSE(item_is_error(js_set_key_default(iterators.get().array->items[1],
            return_key.get(), return_fn.get())));
        ASSERT_FALSE(item_is_error(js_set_key_default(raw_array.get(),
            return_key.get(), return_fn.get())));

        absent_record.set(js_get_async_iterator(iterators.get().array->items[0]));
        callable_record.set(js_get_async_iterator(iterators.get().array->items[1]));
        ASSERT_FALSE(item_is_error(absent_record.get()));
        ASSERT_FALSE(item_is_error(callable_record.get()));
        Item absent_result = js_async_iterator_record_close_result(absent_record.get());
        ASSERT_FALSE(item_is_error(absent_result));
        EXPECT_FALSE(js_async_iterator_close_needs_await(absent_result));
        Item undefined_result = js_async_iterator_record_close_result(callable_record.get());
        ASSERT_FALSE(item_is_error(undefined_result));
        EXPECT_TRUE(js_async_iterator_close_needs_await(undefined_result));
        EXPECT_EQ(undefined_result.item, make_js_undefined().item);

        // a guest array is still a raw iterator, never an implicit private record.
        Item raw_result = js_async_iterator_close_result(raw_array.get());
        ASSERT_FALSE(item_is_error(raw_result));
        EXPECT_TRUE(js_async_iterator_close_needs_await(raw_result));
        EXPECT_EQ(raw_result.item, make_js_undefined().item);

        JitImportMetadata metadata = {};
        ASSERT_TRUE(jit_import_get_metadata("js_async_iterator_record_close_result", &metadata));
        EXPECT_EQ(metadata.gc_effect, JIT_EFFECT_MAY_GC);
        EXPECT_EQ(metadata.reentry_effect, JIT_REENTRY_YES);
        EXPECT_EQ(metadata.ret_class, JIT_VALUE_BOXED_ITEM);
    }

    runtime_cleanup(&runtime);
}

TEST(JsAstStructure, ParserReductionsDoNotAccumulateInRetainedPool) {
    size_t live_bytes[2] = {};
    for (int grouped = 0; grouped < 2; grouped++) {
        StrBuf* source = strbuf_new();
        ASSERT_NE(source, nullptr);
        strbuf_append_str(source, "{");
        // Grow the pending stack. Parentheses produce extra reductions
        // around the same literal nodes and leave the retained allocation equal.
        for (int i = 0; i < 48; i++) {
            strbuf_append_str(source, grouped ? "((((1))));" : "1;");
        }
        strbuf_append_str(source, "}");
        JsTranspiler* builder = js_transpiler_create(NULL);
        ASSERT_NE(builder, nullptr);
        bool parsed = js_transpiler_parse_c(builder, source->str, source->length,
            JS_PARSE_SCRIPT);
        pool_get_mem_stats(builder->pool, NULL, &live_bytes[grouped], NULL);
        EXPECT_EQ(builder->reduction_values, nullptr);
        js_transpiler_destroy(builder);
        strbuf_free(source);
        ASSERT_TRUE(parsed);
    }
    EXPECT_GT(live_bytes[0], 0u);
    EXPECT_EQ(live_bytes[0], live_bytes[1]);
}

TEST(JsAstStructure, WideListsKeepEveryChildInSourceOrder) {
    const int width = 8192;
    for (bool array : {false, true}) {
        StrBuf* source = strbuf_new();
        ASSERT_NE(source, nullptr);
        if (array) strbuf_append_char(source, '[');
        for (int i = 0; i < width; i++) {
            if (i) strbuf_append_char(source, ',');
            strbuf_append_char(source, '1');
        }
        if (array) strbuf_append_char(source, ']');
        JsTranspiler* tp = js_transpiler_create(NULL);
        ASSERT_TRUE(js_transpiler_parse_c(tp, source->str, source->length, JS_PARSE_SCRIPT));
        ASSERT_FALSE(tp->has_errors);
        ASSERT_EQ(tp->reduction_values, nullptr);
        size_t retained = 0;
        pool_get_mem_stats(tp->pool, NULL, &retained, NULL);
        RecordProperty(array ? "array_pool_bytes" : "sequence_pool_bytes", (int)retained);
        RecordProperty(array ? "array_scratch_bytes" : "sequence_scratch_bytes",
            (int)tp->reduction_peak_bytes);
        if (!array) EXPECT_LT(tp->reduction_peak_bytes, (size_t)width);
        auto statement = (JsExpressionStatementNode*)((JsProgramNode*)tp->ast_root)->body;
        auto list = (AstArrayNode*)statement->expression;
        ASSERT_EQ(list->node_type, array ? AST_NODE_ARRAY : AST_NODE_SEQ);
        ASSERT_EQ(list->length, width);
        EXPECT_EQ(list->source_span.end_byte, source->length);
        AstNode* item = list->item;
        for (int i = 0; i < width; i++) {
            ASSERT_NE(item, nullptr);
            EXPECT_EQ(item->source_span.start_byte, (uint32_t)(2 * i + array));
            item = item->next;
        }
        EXPECT_EQ(item, nullptr);
        js_transpiler_destroy(tp);
        strbuf_free(source);
    }
}

TEST(JsAstStructure, DecoratorChainKeepsOneBindingAndOneParent) {
    const char source[] = "{ @a @b class C {} C; }";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1, JS_PARSE_TYPESCRIPT));
    ASSERT_FALSE(tp->has_errors);
    auto block = (JsBlockNode*)((JsProgramNode*)tp->ast_root)->body;
    ASSERT_EQ(block->node_type, AST_NODE_BLOCK);
    JsAstNode* statement = block->statements;
    ASSERT_NE(statement, nullptr);
    ASSERT_EQ(statement->node_type, AST_NODE_VAR_STAM);
    auto declaration = (JsVariableDeclarationNode*)statement;
    auto item = (JsVariableDeclaratorNode*)declaration->declarations;
    auto id = (JsIdentifierNode*)item->id;
    ASSERT_NE(id->entry, nullptr);
    AstIndex* index = &tp->ast_index;
    for (int i = 0; i < 3; i++, statement = statement->next) {
        ASSERT_NE(statement, nullptr);
        EXPECT_EQ(ast_index_parent(index, statement), block);
        EXPECT_EQ(statement->source_span.start_byte, 2u);
        EXPECT_EQ(statement->source_span.end_byte, sizeof("{ @a @b class C {}") - 1);
    }
    ASSERT_NE(statement, nullptr);
    EXPECT_EQ(ast_index_parent(index, statement), block);
    EXPECT_EQ(statement->next, nullptr);

    // declaration, three references per decoration and the trailing read.
    int occurrences = 0;
    for (uint32_t i = 0; i < index->count; i++) {
        JsAstNode* node = index->nodes[i];
        if (node->node_type != AST_NODE_IDENT) continue;
        auto ident = (JsIdentifierNode*)node;
        if (ident->name != id->name) continue;
        EXPECT_EQ(ident->entry, id->entry);
        EXPECT_EQ(ast_index_find(index, node), i);
        occurrences++;
    }
    EXPECT_EQ(occurrences, 8);
    js_transpiler_destroy(tp);
}

TEST(JsAstStructure, NestedSequencesHaveIndependentTails) {
    const char source[] = "(1,2),(3,4),5";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1, JS_PARSE_SCRIPT));
    auto statement = (JsExpressionStatementNode*)((JsProgramNode*)tp->ast_root)->body;
    auto outer = (JsSequenceNode*)statement->expression;
    ASSERT_EQ(outer->node_type, AST_NODE_SEQ);
    ASSERT_EQ(outer->length, 4);
    EXPECT_EQ(outer->source_span.start_byte, 0u);
    EXPECT_EQ(outer->source_span.end_byte, sizeof(source) - 1);
    auto inner = (JsSequenceNode*)outer->expressions->next->next;
    ASSERT_EQ(inner->node_type, AST_NODE_SEQ);
    EXPECT_EQ(inner->length, 2);
    EXPECT_EQ(inner->expressions->next->next, nullptr);
    ASSERT_NE(inner->next, nullptr);
    EXPECT_EQ(inner->next->source_span.start_byte, sizeof(source) - 2);
    EXPECT_EQ(inner->next->next, nullptr);
    js_transpiler_destroy(tp);
}

TEST(JsAstStructure, TypeAssertionsCanReturnTheSecondSequenceChild) {
    const char source[] = "const n = (<number>(1,2),3);";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1, JS_PARSE_TYPESCRIPT));
    ASSERT_FALSE(tp->has_errors);
    int sequences = 0;
    for (uint32_t i = 0; i < tp->ast_index.count; i++) {
        AstNode* node = tp->ast_index.nodes[i];
        if (node->node_type == AST_NODE_SEQ) {
            sequences++;
            EXPECT_EQ(((JsSequenceNode*)node)->length, 3);
        }
        EXPECT_NE(node->node_type, (JsAstNodeType)TS_AST_NODE_TYPE_FACT);
    }
    EXPECT_EQ(sequences, 1);
    js_transpiler_destroy(tp);
}

TEST(JsAstStructure, DirectivePrologueUsesExactRawTokens) {
    const struct { const char* source; bool strict; bool function; } cases[] = {
        {"'use\\x20strict'; with ({}) {}", false, false},
        {"#!/usr/bin/env js\n'lead'; /*ok*/ 'use strict';", true, false},
        {"('use strict');", false, false},
        {"function f(x=1){('use strict');}", false, true},
        {"function f(x=1){'lead';; 'use strict';}", false, true},
        {"function f(){'lead'; /*ok*/ 'use strict';}", true, true},
        {"function f(){'lead'\n'use strict';}", true, true},
        {"function f(){'use\\x20strict';}", false, true},
    };
    for (const auto& example : cases) {
        SCOPED_TRACE(example.source);
        JsTranspiler* tp = js_transpiler_create(NULL);
        ASSERT_TRUE(js_transpiler_parse_c(tp, example.source, strlen(example.source), JS_PARSE_SCRIPT));
        EXPECT_FALSE(tp->has_errors);
        auto program = (JsProgramNode*)tp->ast_root;
        bool strict = example.function ? ((JsFunctionNode*)program->body)->has_use_strict_directive
                                       : program->has_use_strict_directive;
        EXPECT_EQ(strict, example.strict);
        js_transpiler_destroy(tp);
    }
}

TEST(JsAstStructure, OperatorsAreCheckedByTokenAndForm) {
    const struct {
        JsReductionForm form;
        const char* tokens;
    } groups[] = {
        {JS_REDUCTION_BINARY, "+ - * / % ** & | ^ << >> >>> && || ?? == === != !== < <= > >= in instanceof"},
        {JS_REDUCTION_ASSIGNMENT, "= += -= *= /= %= **= &= |= ^= <<= >>= >>>= &&= ||= ?\?="},
        {JS_REDUCTION_PREFIX, "+ - ! ~ typeof void delete ++ --"},
        {JS_REDUCTION_POSTFIX, "++ --"},
    };
    for (const auto& group : groups) {
        JsLexer lexer;
        js_lexer_init(&lexer, group.tokens, strlen(group.tokens));
        bool expected[JS_TOK_NULLISH_EQUAL + 1] = {};
        for (;;) {
            js_lexer_set_goal(&lexer, JS_LEX_DIV);
            JsToken token = js_lexer_next(&lexer);
            if (token.kind == JS_TOK_EOF) break;
            ASSERT_NE(token.kind, JS_TOK_ERROR);
            expected[token.kind] = true;
        }
        for (int i = 0; i <= JS_TOK_NULLISH_EQUAL; i++) {
            JsOperator op;
            ASSERT_EQ(js_ast_operator(group.form, (JsTokenKind)i, &op), expected[i]) << i;
            if (i == JS_TOK_PLUS && expected[i])
                EXPECT_EQ(op, group.form == JS_REDUCTION_BINARY ? OPERATOR_ADD : OPERATOR_POS);
            if (i == JS_TOK_MINUS && expected[i])
                EXPECT_EQ(op, group.form == JS_REDUCTION_BINARY ? OPERATOR_SUB : OPERATOR_NEG);
        }
    }
}

TEST(JsAstStructure, BindingRestoresScopesAndCountsFinalTypesOnce) {
    const char source[] = "const n = x + 1; const v = p ? 1 : false; "
        "let f = function rec(a) { if (a) { return rec(false); } };";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1, JS_PARSE_SCRIPT));
    EXPECT_EQ(tp->current_scope, tp->global_scope);
    EXPECT_EQ(tp->direct_fixups.reads, nullptr);
    EXPECT_EQ(tp->direct_fixups.companions, nullptr);
    EXPECT_EQ(tp->any_census[ANY_JS_BINARY], 1);
    EXPECT_EQ(tp->any_census[ANY_JOIN], 1);
    js_transpiler_destroy(tp);
}

TEST(JsAstStructure, CoreAndGuestPredicatesStopAtFirstMatch) {
    JsAstNode children[4] = {};
    children[0].next = &children[1];
    children[1].next = &children[2];
    JsBlockNode block = {};
    block.node_type = AST_NODE_BLOCK;
    block.statements = children;
    block.next = &children[3];
    JsTemplateLiteralNode literal = {};
    literal.node_type = JS_AST_NODE_TEMPLATE_LITERAL;
    literal.quasis = children;
    literal.next = &children[3];
    JsAstNode* roots[] = {&block, &literal};
    for (JsAstNode* root : roots) {
        int calls = 0;
        EXPECT_TRUE(js_ast_any_child(root, [](JsAstNode*, void* ctx) {
            EXPECT_EQ(++*(int*)ctx, 1);
            return true;
        }, &calls));
        EXPECT_EQ(calls, 1);
        JsAstNode* next = children;
        js_ast_visit_children(root, [](JsAstNode* child, void* ctx) {
            auto cursor = (JsAstNode**)ctx;
            EXPECT_EQ(child, *cursor);
            (*cursor)++;
        }, &next);
        EXPECT_EQ(next, children + 3);
    }
    // a declaration's sibling is independent of its child, even if they alias.
    JsBinaryNode pair = {};
    pair.node_type = AST_NODE_BINARY;
    pair.left = pair.next = &children[0];
    pair.right = &children[3];
    int calls = 0;
    js_ast_visit_children(&pair, [](JsAstNode*, void* ctx) { ++*(int*)ctx; }, &calls);
    EXPECT_EQ(calls, 2);
}

TEST(JsAstStructure, AutomaticGoalUsesParserContext) {
    const struct { const char* source; bool module; } cases[] = {
        {"const half = 4 / 2; export {half};", true},
        {"const $import = 1, exports = 2, import0 = 3, _export = 4;", false},
        {"let exports = 1; export{exports};", true},
        {"const import_ = 1; import/* gap */'dep';", true},
        {"const v = 1\u2028export\u00a0{v};", true},
        {"const v = /export/.test('x');", false},
        {"if (ok) /export/.test(x); export {};", true},
        {"if (ok) {} /import/.test(x);", false},
        {"const x = {export: 1} / 2\nexport {x};", true},
        {"const x = `export ${6 / 2}`; import 'x';", true},
        {"const p = import('./export.mjs');", false},
        {"function f() { return import.meta.url; }", true},
        {"const m = `${import.meta.url}`;", true},
        {"const m = obj.import.meta; /* export */", false},
        {"const x = 'export'; // import 'm'\nx / 2;", false},
        {"function f(){ const x = {import:1}; }", false},
    };
    for (const auto& example : cases) {
        SCOPED_TRACE(example.source);
        size_t n = strlen(example.source);
        EXPECT_EQ(js_resolve_parse_mode(example.source, n, JS_PARSE_AUTO),
            example.module ? JS_PARSE_MODULE : JS_PARSE_SCRIPT);
        EXPECT_EQ(js_resolve_parse_mode(example.source, n, JS_PARSE_SCRIPT), JS_PARSE_SCRIPT);
        EXPECT_EQ(js_resolve_parse_mode(example.source, n, JS_PARSE_MODULE), JS_PARSE_MODULE);
    }
    const char source[] = "const x: number = 4 / 2; export {x};";
    EXPECT_EQ(js_resolve_parse_mode(source, sizeof(source) - 1,
        (JsParseMode)(JS_PARSE_AUTO | JS_PARSE_TYPESCRIPT)), JS_PARSE_MODULE | JS_PARSE_TYPESCRIPT);
}

TEST(JsAstStructure, DiscoveryCannotAdoptAnInvalidImporter) {
    const char source[] = "import './dependency.mjs'; function bad(a = 1) { 'use strict'; }";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_FALSE(js_transpiler_parse_c_module_requests(tp, source, sizeof(source) - 1));
    EXPECT_TRUE(tp->has_errors);
    EXPECT_NE(tp->ast_root, nullptr);
    EXPECT_EQ(tp->pass_manager.facts, (uint32_t)(COMPILER_FACT_AST | COMPILER_FACT_BOUND));
    EXPECT_NE(tp->error_buf, nullptr);
    EXPECT_EQ(js_script_adopt_transpiler(tp, NULL, "invalid.mjs"), nullptr);
    js_transpiler_destroy(tp);
}

TEST(JsAstStructure, DefinitionFactsRespectLexicalBoundaries) {
    const char source[] =
        "function outer(a = 0, b) { function hidden(){ eval('x'); } "
        "return () => arguments[0] || this; }";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1, JS_PARSE_SCRIPT));
    ASSERT_FALSE(tp->has_errors);
    ASSERT_EQ(tp->ast_index.function_count, 3u);
    for (uint32_t i = 0; i < tp->ast_index.function_count; i++) {
        auto fn = (JsFunctionNode*)tp->ast_index.functions[i].node;
        const auto& facts = fn->js_facts;
        EXPECT_TRUE(facts.complete);
        JsAstFunctionFacts scanned = js_ast_collect_function_facts(fn->params, fn->body);
        EXPECT_EQ(facts.observations, scanned.observations);
        EXPECT_EQ(facts.has_direct_eval, scanned.has_direct_eval);
        EXPECT_EQ(facts.observes_direct_eval, scanned.observes_direct_eval);
        if (i == 0) {
            EXPECT_EQ(facts.parameter_count, 2);
            EXPECT_EQ(facts.formal_length, 0);
            EXPECT_TRUE(facts.has_parameter_expressions);
            EXPECT_FALSE(facts.observes_direct_eval);
            EXPECT_EQ(facts.observations, JS_AST_OBSERVES_ARGUMENTS | JS_AST_OBSERVES_THIS);
        }
    }
    js_transpiler_destroy(tp);
}

TEST(JsAstStructure, ExtensionChildCatalogIsComplete) {
    EXPECT_TRUE(js_ast_child_catalog_complete());
}

TEST(JsAstStructure, PublishesOnlyCompletedFrontendPasses) {
    const uint32_t indexed = COMPILER_FACT_FRONTEND | COMPILER_FACT_INDEXED;
    const struct {
        const char* source;
        bool requests_only;
        uint32_t facts;
    } cases[] = {
        {"let o = {true: 42n, false: 'x', null: null}; o.true;", false, indexed},
        {"import {x} from './dep.js'; export {x};", true, COMPILER_FACT_FRONTEND},
        {"function f(x = 0) { 'use strict'; }", false, COMPILER_FACT_AST | COMPILER_FACT_BOUND},
        {"let x; let x;", false, COMPILER_FACT_AST},
        {"let x = 1;\nlet y = ;", false, COMPILER_FACT_NONE},
    };
    for (const auto& example : cases) {
        SCOPED_TRACE(example.source);
        JsTranspiler* tp = js_transpiler_create(NULL);
        ASSERT_NE(tp, nullptr);
        size_t length = strlen(example.source);
        bool parsed = example.requests_only
            ? js_transpiler_parse_c_module_requests(tp, example.source, length)
            : js_transpiler_parse_c(tp, example.source, length, JS_PARSE_SCRIPT);
        // binding publishes the root. A later validation error leaves it available for diagnostics.
        EXPECT_EQ(parsed, (example.facts & COMPILER_FACT_BOUND) != 0);
        EXPECT_EQ(tp->ast_root != nullptr, parsed);
        EXPECT_EQ(tp->has_errors, (example.facts & COMPILER_FACT_VALIDATED) == 0);
        EXPECT_EQ(tp->pass_manager.facts & indexed, example.facts);
        if (example.facts == COMPILER_FACT_NONE) {
            EXPECT_TRUE(tp->parse_error_valid);
            EXPECT_EQ(tp->parse_error_row, 2);
            EXPECT_EQ(tp->parse_error_col, 8);
        }
        js_transpiler_destroy(tp);
    }
}

TEST(JsDirectScope, IndexesLargeUnicodeBindingsWithStableSlots) {
    const int binding_count = 768;
    StrBuf* source = strbuf_new();
    ASSERT_NE(source, nullptr);
    for (int index = 0; index < binding_count; index++) {
        strbuf_append_str(source, "var ");
        uint32_t codepoint = 0x4E00u + (uint32_t)index;
        if ((index & 1) == 0) {
            ASSERT_TRUE(strbuf_append_utf8(source, codepoint));
        } else {
            strbuf_append_format(source, "\\u%04X", (unsigned int)codepoint);
        }
        strbuf_append_str(source, " = ");
        strbuf_append_int(source, index);
        strbuf_append_str(source, ";\n");
    }

    JsTranspiler* transpiler = js_transpiler_create(NULL);
    ASSERT_NE(transpiler, nullptr);
    ASSERT_TRUE(js_transpiler_parse_c(transpiler, source->str, source->length,
        JS_PARSE_AUTO));
    ASSERT_NE(transpiler->global_scope, nullptr);
    EXPECT_TRUE(transpiler->global_scope->binding_slots_planned);
    EXPECT_EQ(transpiler->global_scope->binding_slot_count,
        (uint32_t)binding_count);

    NameEntry* binding = transpiler->global_scope->first;
    for (int index = 0; index < binding_count; index++) {
        ASSERT_NE(binding, nullptr);
        EXPECT_EQ(binding->slot, index);
        if (index == 0 || index == binding_count / 2 ||
                index == binding_count - 1) {
            EXPECT_EQ(js_scope_lookup(transpiler, binding->name), binding);
        }
        binding = binding->next;
    }
    EXPECT_EQ(binding, nullptr);

    js_transpiler_destroy(transpiler);
    strbuf_free(source);
}

static bool js_test262_append_file(StrBuf* source, const char* path) {
    char* contents = read_text_file(path);
    if (!contents) return false;
    strbuf_append_str(source, contents);
    strbuf_append_char(source, '\n');
    free(contents);
    return true;
}

TEST(JsScriptOwnership, AdoptsCommonScriptPrefixIntoRuntimeCatalog) {
    const char source[] = "let retained = 41; retained + 1;";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_NE(tp, nullptr);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1,
        JS_PARSE_AUTO));

    JsAstNode* ast = tp->ast_root;
    ASSERT_NE(ast, nullptr);

    Pool* ast_pool = tp->pool;
    NamePool* static_names = tp->name_pool;
    AstNode* ast_root = tp->ast_root;
    ASSERT_NE(ast_pool, nullptr);
    ASSERT_NE(static_names, nullptr);
    ASSERT_NE(ast_root, nullptr);

    Runtime runtime = {};
    runtime.scripts = arraylist_new(2);
    ASSERT_NE(runtime.scripts, nullptr);

    JsScript* script = js_script_adopt_transpiler(tp, &runtime, "owner.js");
    ASSERT_NE(script, nullptr);
    EXPECT_EQ(script->profile, &js_profile);
    EXPECT_EQ(script->pool, ast_pool);
    EXPECT_EQ(script->name_pool, static_names);
    EXPECT_EQ(script->ast_root, ast_root);
    EXPECT_EQ(script->source_length, sizeof(source) - 1);
    EXPECT_NE(script->source, source);
    EXPECT_STREQ(script->source, source);
    EXPECT_STREQ(script->reference, "owner.js");
    EXPECT_EQ(script->index, 0);
    EXPECT_EQ(script->module_state_id, 0u);
    ASSERT_EQ(js_test_source_script_count(runtime), 1);
    EXPECT_EQ(runtime.scripts->data[0], (Script*)script);

    // Runtime teardown owns the adopted Script once it has been catalogued.
    runtime_free_all_scripts(&runtime);
}

TEST(JsScriptOwnership, IndexesFunctionParentsStructurallyInTopLevelAwaitModule) {
    StrBuf* source = strbuf_new();
    ASSERT_NE(source, nullptr);
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/assert.js"));
    uint32_t test_start = source->length;
    ASSERT_TRUE(js_test262_append_file(source,
        "ref/test262/test/language/expressions/class/"
        "cpn-class-expr-computed-property-name-from-await-expression.js"));

    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_NE(tp, nullptr);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source->str, source->length,
        JS_PARSE_MODULE));

    uint32_t target_function_count = 0;
    for (uint32_t i = 0; i < tp->ast_index.function_count; i++) {
        AstFunctionIndexEntry* function = &tp->ast_index.functions[i];
        if (function->node->source_span.start_byte < test_start) continue;
        EXPECT_EQ(function->parent, AST_FUNCTION_ID_INVALID);
        target_function_count++;
    }
    EXPECT_EQ(target_function_count, 2u);
    js_transpiler_destroy(tp);
    strbuf_free(source);
}

TEST(JsScriptOwnership, PublishesRangeAndReverseQueryFacts) {
    const char source[] =
        "function increment(value) { return ({ value: value }).value; } "
        "increment(1);";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_NE(tp, nullptr);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1,
        JS_PARSE_SCRIPT));

    AstIndex* index = &tp->ast_index;
    JsFunctionNode* function = NULL;
    for (uint32_t node_id = 0; node_id < index->count; node_id++) {
        AstNode* node = index->nodes[node_id];
        if (node && node->node_type == AST_NODE_FUNC) {
            function = (JsFunctionNode*)node;
        }
    }
    ASSERT_NE(function, nullptr);

    AstNodeId function_id = ast_index_find(index, (AstNode*)function);
    ASSERT_NE(function_id, AST_NODE_ID_INVALID);
    AstFunctionId owner = index->owner_functions[function_id];
    ASSERT_LT(owner, index->function_count);
    EXPECT_EQ(index->functions[owner].first_node, function_id);
    EXPECT_GT(index->functions[owner].end_node, function_id);

    AstBindingId binding = AST_BINDING_ID_INVALID;
    for (uint32_t node_id = 0; node_id < index->count; node_id++) {
        AstNode* node = index->nodes[node_id];
        if (!node || node->node_type != AST_NODE_IDENT ||
                ((JsIdentifierNode*)node)->entry != function->entry) continue;
        binding = ast_index_binding_id(index, node);
        if (binding != AST_BINDING_ID_INVALID) break;
    }
    ASSERT_NE(binding, AST_BINDING_ID_INVALID);
    uint32_t call_count = 0;
    const AstNodeId* calls = ast_index_callee_calls(index, binding, &call_count);
    ASSERT_NE(calls, nullptr);
    EXPECT_GE(call_count, 1u);

    uint32_t member_count = 0;
    const AstNodeId* members = NULL;
    for (uint32_t node_id = 0; node_id < index->count; node_id++) {
        AstNode* node = index->nodes[node_id];
        if (!node || node->node_type != AST_NODE_MAP) continue;
        members = ast_index_object_member_uses(index, node_id, &member_count);
        if (member_count > 0) break;
    }
    ASSERT_NE(members, nullptr);
    EXPECT_GE(member_count, 1u);

    uint32_t top_level_count = 0;
    const AstFunctionId* top_level = ast_index_function_children(index,
        AST_FUNCTION_ID_INVALID, &top_level_count);
    ASSERT_NE(top_level, nullptr);
    EXPECT_GE(top_level_count, 1u);
    js_transpiler_destroy(tp);
}

TEST(JsScriptOwnership, DeclarationIdsRemainLocalAcrossCloneAppendAndRebind) {
    StrBuf* source = strbuf_new();
    ASSERT_NE(source, nullptr);
    for (int i = 0; i < 600; i++) {
        strbuf_append_format(source,
            "function f%d(value) { let local = value; "
            "class Local { read() { return local; } } return local; } f%d(%d);\n",
            i, i, i);
    }
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_NE(tp, nullptr);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source->str, source->length, JS_PARSE_SCRIPT));
    AstIndex* index = &tp->ast_index;
    ASSERT_GE(index->binding_count, 1800u);
    ASSERT_GE(index->scope_count, 600u);
    ASSERT_EQ(index->class_count, 600u);

    AstIndex clone = {}, fragment = {};
    ASSERT_TRUE(ast_index_clone(&clone, index));
    // another index can assign different IDs to the same retained declarations.
    ASSERT_TRUE(ast_index_build_profile(&fragment, index->functions[0].node, &js_profile));
    for (uint32_t i = 0; i < index->binding_count; i++) {
        EXPECT_EQ(ast_index_find_binding_entry(index, index->bindings[i]), i);
        EXPECT_EQ(ast_index_find_binding_entry(&clone, index->bindings[i]), i);
    }
    for (uint32_t i = 0; i < clone.scope_count; i++) {
        ASSERT_TRUE(ast_index_publish_scope(&clone, clone.scopes[i]));
        EXPECT_EQ(clone.scopes[i]->scope_id, i);
    }
    uint32_t scopes = clone.scope_count;
    for (uint32_t i = 0; i < scopes; i++) ASSERT_TRUE(ast_index_publish_scope(&clone, clone.scopes[i]));
    EXPECT_EQ(clone.scope_count, scopes);

    JsTranspiler* extra = js_transpiler_create(NULL);
    ASSERT_NE(extra, nullptr);
    const char appended[] = "let appended = 1; appended;";
    ASSERT_TRUE(js_transpiler_parse_c(extra, appended, sizeof(appended) - 1, JS_PARSE_SCRIPT));
    ASSERT_TRUE(ast_index_append_profile(&clone, extra->ast_root, NULL, &js_profile));
    NameEntry* binding = extra->ast_index.bindings[0];
    EXPECT_EQ(ast_index_find_binding_entry(&clone, binding), index->binding_count);
    EXPECT_EQ(ast_index_find_binding_entry(index, binding), AST_BINDING_ID_INVALID);

    ASSERT_TRUE(ast_index_prepare_binding(&clone));
    AstNode* use = NULL;
    for (uint32_t i = 0; i < extra->ast_index.count; i++) {
        if (extra->ast_index.node_bindings[i] != AST_BINDING_ID_INVALID) {
            use = extra->ast_index.nodes[i];
            break;
        }
    }
    ASSERT_NE(use, nullptr);
    ASSERT_TRUE(ast_index_bind_node(&clone, use, NULL, AST_FUNCTION_ID_INVALID, NULL));
    EXPECT_EQ(ast_index_find_binding_entry(&clone, binding), 0u);
    EXPECT_EQ(ast_index_find_binding_entry(&clone, index->bindings[0]), AST_BINDING_ID_INVALID);
    ast_index_destroy(&clone);
    ast_index_destroy(&fragment);
    js_transpiler_destroy(extra);
    js_transpiler_destroy(tp);
    strbuf_free(source);
}

static AstIndexProfileSupport count_index_profile_nodes(const AstIndex* index,
        AstNodeId node_id, void* context) {
    (void)index;
    (void)node_id;
    int* count = (int*)context;
    (*count)++;
    return AST_INDEX_PROFILE_ACCEPT;
}

TEST(JsScriptOwnership, PublishesFreeReadWriteFactsAndCachesProfileSupport) {
    const char source[] =
        "function outer() { let value = 1; "
        "function inner() { value = 2; return value; } return inner; }";
    JsTranspiler* tp = js_transpiler_create(NULL);
    ASSERT_NE(tp, nullptr);
    ASSERT_TRUE(js_transpiler_parse_c(tp, source, sizeof(source) - 1,
        JS_PARSE_SCRIPT));

    AstIndex* index = &tp->ast_index;
    AstFunctionId inner = AST_FUNCTION_ID_INVALID;
    for (AstFunctionId function_id = 0; function_id < index->function_count;
            function_id++) {
        if (index->functions[function_id].parent != AST_FUNCTION_ID_INVALID) {
            inner = function_id;
            break;
        }
    }
    ASSERT_NE(inner, AST_FUNCTION_ID_INVALID);
    uint32_t reference_count = 0;
    const AstFunctionReference* references = ast_index_function_references(index,
        inner, &reference_count);
    ASSERT_NE(references, nullptr);
    bool found_free_read = false;
    bool found_free_write = false;
    for (uint32_t i = 0; i < reference_count; i++) {
        if (!(references[i].flags & AST_FUNCTION_REF_FREE)) continue;
        if (references[i].flags & AST_FUNCTION_REF_READ) found_free_read = true;
        if (references[i].flags & AST_FUNCTION_REF_WRITE) found_free_write = true;
    }
    EXPECT_TRUE(found_free_read);
    EXPECT_TRUE(found_free_write);

    int profile_visits = 0;
    EXPECT_TRUE(ast_index_scan_profile_support(index,
        count_index_profile_nodes, &profile_visits));
    EXPECT_EQ(profile_visits, (int)index->count);
    EXPECT_TRUE(ast_index_scan_profile_support(index,
        count_index_profile_nodes, &profile_visits));
    EXPECT_EQ(profile_visits, (int)index->count);
    ASSERT_NE(index->profile_support, nullptr);
    EXPECT_TRUE(index->profile_supported);
    js_transpiler_destroy(tp);

    const char no_function_source[] = "let answer = 42;";
    tp = js_transpiler_create(NULL);
    ASSERT_NE(tp, nullptr);
    ASSERT_TRUE(js_transpiler_parse_c(tp, no_function_source,
        sizeof(no_function_source) - 1, JS_PARSE_SCRIPT));
    EXPECT_EQ(tp->ast_index.function_count, 0u);
    ASSERT_NE(tp->ast_index.function_reference_offsets, nullptr);
    EXPECT_EQ(tp->ast_index.function_reference_offsets[0], 0u);
    js_transpiler_destroy(tp);
}

TEST(JsInterpreter, ExecutesThroughSharedRuntimeAndModuleState) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "let base = 40; var answer = base + 2; answer;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "interpreter.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, flt2it(42.0).item);
    ASSERT_EQ(js_test_source_script_count(runtime), 1);
    EXPECT_EQ(((Script*)runtime.scripts->data[0])->profile, &js_profile);
    EXPECT_EQ(runtime.eval_context->runtime, &runtime);
    EXPECT_EQ(runtime.eval_context->active_module_state->module_id,
        ((Script*)runtime.scripts->data[0])->module_state_id);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesMutableClosuresOnTheSharedHeap) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function makeCounter(start) { let value = start; "
        "return function(step) { value += step; return value; }; } "
        "var counter = makeCounter(40); counter(1); counter(1);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "closure.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, flt2it(42.0).item);

    JsScript* script = (JsScript*)runtime.scripts->data[0];
    NameEntry* counter_entry = nullptr;
    for (NameEntry* entry = script->global_scope->first; entry; entry = entry->next) {
        if (entry->name && entry->name->len == 7 &&
                memcmp(entry->name->chars, "counter", 7) == 0) {
            counter_entry = entry;
            break;
        }
    }
    ASSERT_NE(counter_entry, nullptr);
    Item counter = lambda_active_module_var_at((uint32_t)counter_entry->slot);
    heap_gc_collect();
    Item increment = flt2it(2.0);
    Item after_gc = js_call_function(counter, make_js_undefined(), &increment, 1);
    ASSERT_FALSE(item_is_error(after_gc));
    EXPECT_EQ(js_strict_equal(after_gc, flt2it(44.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, CapturedStringAppendUsesBoundedLargeAllocations) {
    JsExecutionBackendScope backend("ast");
    Runtime runtime = {};
    runtime_init(&runtime);
    const char warmup[] = "0;";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, warmup,
        sizeof(warmup) - 1, "append-warmup.js", NULL)));
    uint64_t before = gc_heap_get_tune_stats(runtime.eval_context->heap->gc).large_add_calls;
    const char source[] =
        "function render(){let output='';const piece='x'.repeat(64);"
        "function emit(piece){output+=piece;}"
        "for(let i=0;i<16000;i++)emit(piece);return output.length;}render();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "captured-string-append.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_TRUE(js_is_truthy(js_strict_equal(result, flt2it(1024000.0))));
    // copying every growing prefix formerly allocated about 16,000 large strings.
    uint64_t after = gc_heap_get_tune_stats(runtime.eval_context->heap->gc).large_add_calls;
    EXPECT_LT(after - before, 128u);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, NumericPredicateCallsDoNotAllocateLexicalEnvironments) {
    JsExecutionBackendScope backend("ast");
    Runtime runtime = {};
    runtime_init(&runtime);
    const char warmup[] = "0;";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, warmup,
        sizeof(warmup) - 1, "predicate-warmup.js", NULL)));
    size_t before = runtime.eval_context->heap->gc->object_count;
    const char source[] =
        "function count(){function digit(x){return x>=48&&x<=57;}"
        "var hits=0;var i=0;for(;i<16000;i++){if(digit(i&127))hits++;}return hits;}count();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "numeric-predicate.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_TRUE(js_is_truthy(js_strict_equal(result, flt2it(1250.0))));
    // a parameter-only expression needs no escaping lexical record per call.
    EXPECT_LT(runtime.eval_context->heap->gc->object_count - before, 256u);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SharedOperatorsPreserveScalarHomesAndCoercionOrder) {
    const char* sources[] = {
        R"JS((function(){
            function churn(){for(let j=0;j<256;j++){let n=5e-324*(j+1);}gc();return 5e-324;}
            let tiny=5e-324;
            return tiny+churn()===1e-323 && Object.is(-0*2,-0) &&
                Object.is(-4%2,-0) && 1/(-0)===-Infinity &&
                Number.isNaN(0/0) && Number.isNaN((-1)**Infinity) && NaN**0===1 &&
                (4294967295>>>0)===4294967295 && (2147483648>>0)===-2147483648 &&
                (1<<33)===2 && (7&3)===3 && (4|1)===5 && (7^3)===4 &&
                !(NaN===NaN) && NaN!==NaN && !(NaN<0) && !(NaN>=0) &&
                -0===0 && 2<=2 && 3>2;
        })())JS",
        R"JS((function(){
            let log='';
            let left={valueOf(){log+='L';return 7;}};
            function right(){log+='R';return {valueOf(){log+='V';gc();return 2;}};}
            let a=left-right();
            let b=1+{valueOf(){gc();return 'x';}};
            let mixed=false;try{1+1n;}catch(e){mixed=e instanceof TypeError;}
            let symbol=false;try{1-Symbol();}catch(e){symbol=e instanceof TypeError;}
            let n=3;n+=2;n*=4;n-=1;n/=2;n%=3;n**=2;n|=2;n^=1;n&=7;n<<=1;n>>=1;n>>>=0;
            return a===5 && log==='RLV' && b==='1x' && mixed && symbol && n===3 &&
                4n+5n===9n && '2'==2 && '2'!==2 && true==1;
        })())JS"
    };
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        for (const char* source : sources) {
            for (bool dynamic : {false, true}) {
                SCOPED_TRACE(source);
                SCOPED_TRACE(dynamic);
                Runtime runtime = {};
                runtime_init(&runtime);
                StrBuf* wrapped = strbuf_new();
                if (dynamic) strbuf_append_str(wrapped, "eval(String.raw`");
                strbuf_append_str(wrapped, source);
                if (dynamic) strbuf_append_str(wrapped, "`)");
                Item result = transpile_js_to_mir(&runtime, wrapped->str,
                    "shared-binary-operators.js", NULL);
                EXPECT_EQ(result.item, ITEM_TRUE);
                strbuf_free(wrapped);
                runtime_cleanup(&runtime);
            }
        }
    }
}

TEST(JsInterpreter, PlannedLoopEnvironmentsPreserveEscapingIterationBindings) {
    const char source[] = R"JS((function(){
        function run(){
            let plain=0;for(let i=0;i<4;i++)plain+=i;
            let functions=[];for(let i=0;i<3;i++)functions.push(()=>i);
            let evaluated=[];for(let i=0;i<3;i++)evaluated.push(eval('()=>i'));
            let values=[];for(const value of [3,4,5])values.push(()=>value);
            let keys=[];for(const key in {a:1,b:2})keys.push(()=>key);
            let classes=[];for(let i=0;i<3;i++)classes.push(class {get(){return i;}});
            let header;for(let i=0,read=()=>i;i<2;i++){header=read;}
            gc();
            return plain===6 && functions.map(f=>f()).join(',')==='0,1,2' &&
                evaluated.map(f=>f()).join(',')==='0,1,2' &&
                values.map(f=>f()).join(',')==='3,4,5' &&
                keys.map(f=>f()).join(',')==='a,b' &&
                classes.map(C=>new C().get()).join(',')==='0,1,2' && header()===0;
        }
        return run()&&run();
    })())JS";
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        Item result = transpile_js_to_mir(&runtime, source, "planned-loop-environments.js", NULL);
        EXPECT_EQ(result.item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, RetainsIntrinsicPrototypeCacheAcrossCollectionAndMutation) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char initialize[] =
        "Array.prototype.p1IntrinsicCacheProbe = 41; Array.prototype;";
    Item result = js_interp_execute_source(&runtime, initialize,
        sizeof(initialize) - 1, "intrinsic-cache.js", NULL);
    ASSERT_EQ(get_type_id(result), LMD_TYPE_ARRAY);

    {
        PersistentRooted<Item> cached_root(
            js_get_intrinsic_prototype_for_class(JS_CLASS_ARRAY));
        ASSERT_TRUE(cached_root.valid());
        ASSERT_EQ(get_type_id(cached_root.get()), LMD_TYPE_ARRAY);
        heap_gc_collect();
        EXPECT_EQ(cached_root.get().item,
            js_get_intrinsic_prototype_for_class(JS_CLASS_ARRAY).item);

        const char mutate[] = "Array.prototype.p1IntrinsicCacheProbe = 42;";
        ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, mutate,
            sizeof(mutate) - 1, "intrinsic-cache-mutation.js", NULL)));
        PersistentRooted<Item> refreshed_root(
            js_get_intrinsic_prototype_for_class(JS_CLASS_ARRAY));
        ASSERT_TRUE(refreshed_root.valid());
        EXPECT_EQ(refreshed_root.get().item, cached_root.get().item);
        EXPECT_EQ(js_get_key_default(refreshed_root.get(),
            js_name_item("p1IntrinsicCacheProbe", 21)).item, flt2it(42.0).item);
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExplicitAstSelectorUsesTheSharedScriptPath) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);

    const char source[] = "var answer = 6 * 7; answer;";
    Item result = transpile_js_to_mir(&runtime, source, "selector.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, flt2it(42.0).item);
    ASSERT_EQ(js_test_source_script_count(runtime), 1);
    EXPECT_EQ(((Script*)runtime.scripts->data[0])->profile, &js_profile);

    runtime_cleanup(&runtime);
}

TEST(JsScriptOwnership, PreservesClassFieldInitializerCaptureOverlay) {
    JsExecutionBackendScope backend("mir");
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "const captured = 40; class Answer { value = captured + 2; } "
        "globalThis.__lambdaFieldOverlayResult = (new Answer()).value;";
    Item result = transpile_js_to_mir(&runtime, source, "field-overlay.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    Item field_result = js_get_key_default(js_get_global_this(),
        js_make_string("__lambdaFieldOverlayResult"));
    EXPECT_EQ(js_strict_equal(field_result, flt2it(42.0)).item, b2it(true));
    runtime_cleanup(&runtime);

    Runtime index_runtime = {};
    runtime_init(&index_runtime);
    JsScript* script = js_interp_prepare_script(&index_runtime, source,
        sizeof(source) - 1, "field-overlay-index.js", false);
    ASSERT_NE(script, nullptr);
    JsProgramNode* program = (JsProgramNode*)script->ast_root;
    ASSERT_NE(program, nullptr);
    ASSERT_NE(program->body, nullptr);
    ASSERT_NE(program->body->next, nullptr);
    ASSERT_EQ(program->body->next->node_type, AST_NODE_CLASS);
    JsClassNode* answer = (JsClassNode*)program->body->next;
    ASSERT_NE(answer->body, nullptr);
    JsBlockNode* class_body = (JsBlockNode*)answer->body;
    ASSERT_NE(class_body->statements, nullptr);
    ASSERT_EQ(class_body->statements->node_type, AST_NODE_FIELD);
    ASSERT_NE(js_script_field_initializer_ensure(script,
        (JsFieldDefinitionNode*)class_body->statements), nullptr);

    bool found_overlay = false;
    for (AstFunctionId function_id = 0;
            function_id < script->ast_index.function_count; function_id++) {
        uint32_t overlay_count = 0;
        const AstNodeId* overlay = ast_index_function_overlay_nodes(
            &script->ast_index, function_id, &overlay_count);
        if (!overlay_count) continue;
        ASSERT_NE(overlay, nullptr);
        found_overlay = true;
    }
    EXPECT_TRUE(found_overlay);

    runtime_cleanup(&index_runtime);
}

TEST(JsInterpreter, UnsetBackendSelectsAutoForSupportedScript) {
    JsExecutionBackendScope backend(NULL);
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "function answer() { return 6 * 7; } answer();";
    Item result = transpile_js_to_mir(&runtime, source, "unset-auto.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_TRUE(runtime.js_ast_backend);
    EXPECT_TRUE(runtime.js_promotion_auto);
    js_test_expect_no_generated_mir(&js_runtime_state);
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoNumericRecursionChecksOperandsAndTheLiveBindingBeforeEntry) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);
    const char* source = R"JS(
        function sum(n){return n>1?n+sum(n-1):n}
        const saved=sum;
        if (sum(4)!==10 || sum(2.5)!==4.5 || !Object.is(sum(-0),-0) ||
            !Number.isNaN(sum(NaN)) || sum(0n)!==0n || sum()!==undefined) throw 1;
        let hits=0;
        const input={valueOf(){hits++;return 0}};
        if (sum(input)!==input || hits!==1) throw 2;
        let caught=false;
        try { sum({valueOf(){hits++;throw 42}}) } catch(e) { caught=e===42 }
        if (!caught || hits!==2) throw 3;
        sum=function(n){return n*10};
        if(saved(4)!==34) throw 4;
        sum=saved;
        gc();
        if(saved(5)!==15 || saved.name!=='sum' || saved.length!==1) throw 5;
        saved;
    )JS";
    Item value = transpile_js_to_mir(&runtime, source, "p2-numeric.js", NULL);
    unsetenv("JS_FUNC_JIT_THRESHOLD");
    unsetenv("JS_EXEC_BACKEND");
    EXPECT_EQ(get_type_id(value), LMD_TYPE_FUNC);
    if (get_type_id(value) == LMD_TYPE_FUNC) {
        auto* function = (JsFunction*)value.function;
        EXPECT_TRUE(function->code->numeric_recursion);
        EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPairIterationPreservesLiveEntriesAndIteratorClose) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    const char* source = R"JS(
        function work(m) {
            let sum=0;
            for(let [key,value] of m){
                sum+=key+value;
                if(key===1){m.delete(3);m.set(5,6)}
            }
            return sum;
        }
        let m=new Map([[1,2],[3,4]]);
        if(work(m)!==14)throw 1;
        const proto=Object.getPrototypeOf([][Symbol.iterator]());
        let closed=0;
        proto.return=function(){closed++;return {}};
        if(work(m)!==14 || closed!==2)throw 2;
        delete proto.return;
        const original=Array.prototype[Symbol.iterator];
        let calls=0;
        Array.prototype[Symbol.iterator]=function(){calls++;return original.call(this)};
        if(work(m)!==14 || calls!==2)throw 3;
        Array.prototype[Symbol.iterator]=original;
        true;
    )JS";
#ifndef NDEBUG
    js_pair_counts = {};
#endif
    Item value = transpile_js_to_mir(&runtime, source, "auto-pair.js", NULL);
    unsetenv("JS_EXEC_BACKEND");
#ifndef NDEBUG
    EXPECT_EQ(js_pair_counts.direct, 2u);
    EXPECT_EQ(js_pair_counts.materialized, 4u);
#endif
    EXPECT_EQ(value.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPairIterationUsesTheSameGuardsAfterLoopPromotion) {
    Runtime runtime = {};
    runtime_init(&runtime);
    JsExecutionBackendScope automatic("auto");
    ASSERT_EQ(setenv("JS_LOOP_JIT_THRESHOLD", "2", 1), 0);
    const char* source = R"JS(
        function work() {
            let map = new Map();
            for (let key=0; key<6; key++) map.set(key,key+1);
            let sum=0;
            for(let i=0; i<8; i++) {
                for(let [k,v] of map) sum+=k+v;
            }
            return sum;
        }
        if (work()!==288) throw 1;
        // Changing IteratorClose after promotion must invalidate the direct path.
        const proto=Object.getPrototypeOf([][Symbol.iterator]());
        let closed=0;
        proto.return=function(){closed++;return {}};
        if (work()!==288 || closed!==48) throw 2;
        delete proto.return;
        work;
    )JS";
#ifndef NDEBUG
    js_pair_counts = {};
#endif
    Item value = transpile_js_to_mir(&runtime, source, "promoted-pair.js", NULL);
    unsetenv("JS_LOOP_JIT_THRESHOLD");
    EXPECT_EQ(get_type_id(value), LMD_TYPE_FUNC);
    if (get_type_id(value) == LMD_TYPE_FUNC)
        EXPECT_TRUE(((JsFunction*)value.function)->code->p2_promotion.loop_entered);
#ifndef NDEBUG
    EXPECT_EQ(js_pair_counts.materialized, 48u);
    EXPECT_EQ(js_pair_counts.direct, 48u);
#endif
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoLoopSelectionDoesNotResolveGeneratedNamesInTheOriginalScript) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "100000", 1), 0);
    ASSERT_EQ(setenv("JS_LOOP_JIT_THRESHOLD", "2", 1), 0);
    const char* source = "function total(n){let s=0;while(n>0){s+=inc;n--}return s}"
        "const __lambda_loop_0_1=17;let inc=3;"
        "if(total(10)!==30)throw 1;inc=4;if(total(10)!==40)throw 2;total;";
    Item value = transpile_js_to_mir(&runtime, source, "p2-loop-selection.js", NULL);
    unsetenv("JS_LOOP_JIT_THRESHOLD");
    unsetenv("JS_FUNC_JIT_THRESHOLD");
    unsetenv("JS_EXEC_BACKEND");
    EXPECT_EQ(get_type_id(value), LMD_TYPE_FUNC);
    if (get_type_id(value) == LMD_TYPE_FUNC)
        EXPECT_TRUE(((JsFunction*)value.function)->code->p2_promotion.loop_entered);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPromotesClosedHotFunctionToMirSatellite) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);

    const char source[] =
        "function squareSum(limit) { "
        "  var total = 0; "
        "  for (var index = 0; index < limit; index = index + 1) { "
        "    total = total + index * index; "
        "  } "
        "  return total; "
        "} "
        "squareSum(3); squareSum(4); squareSum;";
    Item function_item = transpile_js_to_mir(&runtime, source,
        "p2-satellite.js", NULL);

    ASSERT_EQ(unsetenv("JS_FUNC_JIT_THRESHOLD"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC);
    JsFunction* function = (JsFunction*)function_item.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_CODE);
    ASSERT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);
    ASSERT_NE(js_function_get_ptr(function_item), nullptr);

    Item limit = flt2it(5.0);
    Item result = js_call_function(function_item, make_js_undefined(), &limit, 1);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(30.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleNumericPredicatesRespectBackendAndHotThreshold) {
    for (const char* backend : {"auto", "ast"}) {
        JsExecutionBackendScope selected(backend);
        for (uint32_t threshold : {1u, 3u}) {
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = strcmp(backend, "auto") == 0;
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 10000;
            const char source[] =
                "import {counter} from './dep.mjs';"
                "export let untouched = 17;"
                "export function digit(value) { return value >= 48 && value <= 57; }"
                "export const expression = function(value) { return value < 128; };"
                "export function identity(value) { return value; }"
                "export default function(value) { return value >= 0; }";
            Item namespace_obj = js_interp_execute_es_module_source(&runtime,
                source, sizeof(source) - 1,
                "test/js/interp_esm/numeric-predicates.mjs", NULL);
            ASSERT_FALSE(item_is_error(namespace_obj));
            for (const char* name : {"digit", "expression", "identity", "default"}) {
                Item function_item = js_get_key_default(namespace_obj, js_make_string(name));
                ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC) << name;
                auto* function = (JsFunction*)function_item.function;
                EXPECT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_AST);
                for (uint32_t call = 1; call <= threshold; call++) {
                    Item argument = flt2it(49.0);
                    Item result = js_call_function(function_item,
                        make_js_undefined(), &argument, 1);
                    ASSERT_FALSE(item_is_error(result)) << backend << ":" << name;
                    Item expected = strcmp(name, "identity") == 0
                        ? argument : (Item){.item = b2it(true)};
                    EXPECT_EQ(js_strict_equal(result, expected).item, b2it(true));
                    bool promoted = runtime.js_promotion_auto && call == threshold;
                    EXPECT_EQ(js_fn_body_kind(function), promoted
                        ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST) << name;
                    EXPECT_EQ(function->code->p2_promotion.call_count,
                        runtime.js_promotion_auto ? call : 0u);
                }
                EXPECT_EQ(js_strict_equal(function_item, js_get_key_default(
                    namespace_obj, js_make_string(name))).item, b2it(true));
                EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
                    js_make_string("untouched")), flt2it(17.0)).item, b2it(true));
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, ModulePredicateCallsPromoteThroughLiveDeclarationBindings) {
    for (const char* backend : {"auto", "ast"}) {
        JsExecutionBackendScope selected(backend);
        for (uint32_t threshold : {1u, 3u}) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(threshold);
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = strcmp(backend, "auto") == 0;
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 10000;
            const char source[] =
                "function digit(value){return value>=48&&value<=57}"
                "function chain(value){return digit(value)||value===95}"
                "export function test(value){return chain(value)}"
                "export function replace(value){digit=value}"
                "export function throwing(){throw marker}"
                "export const marker={};"
                "export function receiver(){return this===undefined}"
                "export function tiny(){gc();return 5e-324}";
            Item namespace_obj = js_interp_execute_es_module_source(&runtime,
                source, sizeof(source) - 1,
                "test/js/interp_esm/predicate-calls.mjs", NULL);
            ASSERT_FALSE(item_is_error(namespace_obj));
            {
                RootFrame roots(3);
                Rooted<Item> ns(roots, namespace_obj);
                Rooted<Item> predicate(roots, js_get_key_default(ns.get(), js_make_string("test")));
                Rooted<Item> replace(roots, js_get_key_default(ns.get(), js_make_string("replace")));
                ASSERT_EQ(get_type_id(predicate.get()), LMD_TYPE_FUNC);
                auto* function = (JsFunction*)predicate.get().function;
                Item argument = flt2it(49.0);
                for (uint32_t call = 1; call <= threshold; call++) {
                    EXPECT_EQ(js_call_function(predicate.get(), make_js_undefined(), &argument, 1).item,
                        ITEM_TRUE);
                    EXPECT_EQ(js_fn_body_kind(function), runtime.js_promotion_auto && call == threshold
                        ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST);
                    if (runtime.js_promotion_auto && call == threshold)
                        EXPECT_EQ(function->invoke, js_call_entry_compiled_light);
                }
                for (const char* source : {"49n", "({valueOf(){gc();return 49}})", "Symbol('value')"}) {
                    Item coerced = transpile_js_to_mir(&runtime, source,
                        "predicate-call-coercion.js", NULL);
                    ASSERT_FALSE(item_is_error(coerced));
                    Item result = js_call_function(predicate.get(), make_js_undefined(), &coerced, 1);
                    if (!strncmp(source, "Symbol", 6)) EXPECT_TRUE(item_is_error(result));
                    else EXPECT_EQ(result.item, ITEM_TRUE);
                }
                // a replacement can observe the receiver, allocate, or return a scalar;
                // none of those behaviors may be inferred from the declaration's body.
                for (const char* name : {"receiver", "tiny"}) {
                    Item replacement = js_get_key_default(ns.get(), js_make_string(name));
                    ASSERT_FALSE(item_is_error(js_call_function(replace.get(), make_js_undefined(), &replacement, 1)));
                    heap_gc_collect();
                    Item result = js_call_function(predicate.get(), make_js_undefined(), &argument, 1);
                    ASSERT_FALSE(item_is_error(result));
                    if (!strcmp(name, "receiver")) EXPECT_EQ(result.item, ITEM_TRUE);
                    else EXPECT_DOUBLE_EQ(result.get_double(), 5e-324);
                }
                Item replacement = js_get_key_default(ns.get(), js_make_string("throwing"));
                ASSERT_FALSE(item_is_error(js_call_function(replace.get(), make_js_undefined(), &replacement, 1)));
                Item thrown = js_call_function(predicate.get(), make_js_undefined(), &argument, 1);
                EXPECT_TRUE(item_is_error(thrown));
                EXPECT_EQ(js_error_lane_payload(thrown).item,
                    js_get_key_default(ns.get(), js_make_string("marker")).item);
                replacement = flt2it(1.0);
                ASSERT_FALSE(item_is_error(js_call_function(replace.get(), make_js_undefined(), &replacement, 1)));
                EXPECT_TRUE(item_is_error(js_call_function(predicate.get(), make_js_undefined(), &argument, 1)));
                EXPECT_EQ(js_get_key_default(ns.get(), js_make_string("test")).item, predicate.get().item);
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, ModulePromotionRetainsImportAndActivationBoundaries) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    runtime.js_promotion_backedge_threshold = 10000;
    const char source[] =
        "import {counter,bump} from './dep.mjs';"
        "let limit = 128;"
        "export function moduleRead(value) { return value < limit; }"
        "export function importRead(value) { return value < counter; }"
        "export function globalRead(value) { return value < Infinity; }"
        "export function call(value) { return Math.abs(value) < 128; }"
        "export function importCall(value) { return bump(value) || true; }"
        "const expression = value => true;"
        "export function expressionCall(value) { return expression(value); }"
        "export function evaluated(value) { return eval('value < 128'); }"
        "export function observed(value) { return arguments[0] < 128; }"
        "export function defaulted(value = 1) { return value < 128; }"
        "export const method = {test(value) { return value < 128; }}.test;"
        "export const nested = (() => function(value) { return value < 128; })();";
    Item namespace_obj = js_interp_execute_es_module_source(&runtime,
        source, sizeof(source) - 1,
        "test/js/interp_esm/numeric-boundaries.mjs", NULL);
    ASSERT_FALSE(item_is_error(namespace_obj));
    for (const char* name : {"moduleRead", "importRead", "globalRead", "call", "importCall", "expressionCall",
            "evaluated", "observed", "defaulted", "method", "nested"}) {
        Item function_item = js_get_key_default(namespace_obj, js_make_string(name));
        ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC) << name;
        Item argument = flt2it(1.0);
        Item result = js_call_function(function_item, make_js_undefined(), &argument, 1);
        ASSERT_FALSE(item_is_error(result)) << name;
        EXPECT_EQ(js_strict_equal(result, (Item){.item = b2it(true)}).item, b2it(true));
        auto* function = (JsFunction*)function_item.function;
        bool admitted = !strcmp(name, "moduleRead") || !strcmp(name, "globalRead") ||
            !strcmp(name, "call") || !strcmp(name, "expressionCall") ||
            !strcmp(name, "nested"); // D8.4.5: one checked module wrapper, no captures.
        EXPECT_EQ(js_fn_body_kind(function), admitted
            ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST) << name;
        EXPECT_EQ(function->code->p2_promotion.state, admitted
            ? FN_PROMOTION_COMPILED : FN_PROMOTION_PINNED_INTERP) << name;
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleHotEntriesPreserveLiveSlotsAndPropertyCallbacks) {
    for (const char* backend : {"auto", "ast"}) {
        JsExecutionBackendScope selected(backend);
        for (uint32_t threshold : {1u, 3u}) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(threshold);
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = !strcmp(backend, "auto");
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 1;
            const char source[] = R"JS(
                export let table = new Uint8Array([48, 49, 65, 57]);
                let offset = 0;
                function accept(value) { return value >= 48 && value <= 57; }
                export function scan(text) {
                    let sum = offset;
                    for (let i = 0; i < text.length; i++) {
                        let value = text.charCodeAt(i);
                        if (accept(value)) sum += value;
                    }
                    return sum + table[0];
                }
                export function replace(next, values, callback) {
                    offset = next; table = values; accept = callback;
                }
                export function property(receiver, key, value) {
                    receiver[key] = value;
                    return receiver[key](5e-324);
                }
                export function beforeInitialization() { return later; }
                let tdz = false;
                try { beforeInitialization(); } catch (error) { tdz = error instanceof ReferenceError; }
                let later = 17;
                if (!tdz || beforeInitialization() !== 17) throw 'module TDZ';
                const identity = scan;
                for (let i = 0; i < 3; i++)
                    if (scan('a1Z2') !== 147) throw 'initial scan';
                function letters(value) { return value > 64; }
                for (let i = 0; i < 3; i++) replace(10, new Uint8Array([7]), letters);
                gc();
                if (scan('a1Z2') !== 204 || scan !== identity) throw 'live module slot';
                let gets = 0, sets = 0, keys = 0;
                const target = {};
                const receiver = new Proxy(target, {
                    get(object, key) { gets++; gc(); return object[key]; },
                    set(object, key, value) { sets++; gc(); object[key] = value; return true; }
                });
                const key = { [Symbol.toPrimitive]() { keys++; gc(); return 'call'; } };
                function callback(value) { gc(); return this === receiver ? value : 0; }
                for (let i = 0; i < 3; i++)
                    if (property(receiver, key, callback) !== 5e-324) throw 'property call';
                if (gets !== 3 || sets !== 3 || keys !== 6) throw 'property order';
                const marker = {};
                const throwing = { get call() { gc(); throw marker; }, set call(value) {} };
                let thrown = false;
                try { property(throwing, 'call', callback); } catch (value) { thrown = value === marker; }
                if (!thrown) throw 'getter completion';
                function coercing(value) { return value >= 48; }
                replace(0, new Uint8Array([0]), coercing);
                let bigintError = false;
                try { scan({length:1, charCodeAt(){gc();return 49n}}); }
                catch (error) { bigintError = error instanceof TypeError; }
                let symbolError = false;
                try { scan({length:1, charCodeAt(){return Symbol()}}); }
                catch (error) { symbolError = error instanceof TypeError; }
                export const ok = bigintError && symbolError;
            )JS";
            Item ns = js_interp_execute_es_module_source(&runtime, source,
                sizeof(source) - 1, "test/js/interp_esm/hot-module-slots.mjs", NULL);
            ASSERT_FALSE(item_is_error(ns));
            EXPECT_EQ(js_get_key_default(ns, js_make_string("ok")).item, ITEM_TRUE);
            for (const char* name : {"scan", "replace", "property", "beforeInitialization"}) {
                auto* function = (JsFunction*)js_get_key_default(ns, js_make_string(name)).function;
                ASSERT_NE(function, nullptr);
                bool promoted = runtime.js_promotion_auto &&
                    (strcmp(name, "beforeInitialization") || threshold == 1);
                EXPECT_EQ(js_fn_body_kind(function), promoted
                    ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST) << name;
                if (promoted) EXPECT_EQ(function->invoke, js_call_entry_compiled_light) << name;
                bool handed_off = runtime.js_promotion_auto && threshold > 1 &&
                    !strcmp(name, "scan");
                EXPECT_EQ(function->code->p2_promotion.loop_state == FN_LOOP_HANDOFF_READY,
                    handed_off) << name;
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, ObjectMethodSourceStaysOutsideFunctionSatelliteAdmission) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    Item method = transpile_js_to_mir(&runtime, "({valueOf(){return 17}}).valueOf",
        "object-method-admission.js", NULL);
    ASSERT_EQ(get_type_id(method), LMD_TYPE_FUNC);
    EXPECT_EQ(js_call_function(method, make_js_undefined(), NULL, 0).get_double(), 17);
    EXPECT_EQ(js_fn_body_kind((JsFunction*)method.function), JS_FUNCTION_BODY_AST);
    EXPECT_EQ(js_runtime_state.auto_mir_owner, nullptr);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleClassMethodsPromoteWithoutReplacingCallableMetadata) {
    for (const char* backend : {"auto", "ast"}) {
        JsExecutionBackendScope selected(backend);
        for (uint32_t threshold : {1u, 3u}) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(threshold);
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = !strcmp(backend, "auto");
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 1;
            const char source[] = R"JS(
                let offset = 1;
                function adjust(value) { return value + offset; }
                export class Cursor {
                    constructor() { this.value = 0; }
                    advance(value) { this.value += adjust(value); return this.value; }
                    receiver() { return this; }
                    call(key, callback) { this[key] = callback; return this[key](5e-324); }
                }
                const cursor = new Cursor();
                export const advance = Cursor.prototype.advance;
                export const receiver = Cursor.prototype.receiver;
                export const call = Cursor.prototype.call;
                const source = advance.toString(), home = Object.getPrototypeOf(advance);
                for(let i=0;i<3;i++) if(cursor.advance(2)!==3*(i+1)) throw 'method receiver';
                offset=10; gc();
                if(advance.call(cursor,2)!==21 || advance!==Cursor.prototype.advance) throw 'live binding';
                const borrowed = {value:0, advance};
                if(borrowed.advance(2)!==12) throw 'borrowed method';
                for(let i=0;i<3;i++) if(receiver()!==undefined) throw 'strict this';
                const target={}; let gets=0,sets=0,keys=0;
                const proxy=new Proxy(target,{
                    get(object,key){gets++;gc();return object[key]},
                    set(object,key,value){sets++;gc();object[key]=value;return true}
                });
                const key={ [Symbol.toPrimitive](){keys++;gc();return 'run'} };
                function callback(value){gc();return this===proxy?value:0}
                for(let i=0;i<3;i++) if(call.call(proxy,key,callback)!==5e-324) throw 'callback home';
                if(gets!==3||sets!==3||keys!==6)throw 'property protocol';
                const marker={}; let thrown=false;
                try { call.call({set run(value){},get run(){gc();throw marker}},'run',callback); }
                catch(error){thrown=error===marker}
                if(!thrown)throw 'throw identity';
                let constructible=true;
                try{new advance(1)}catch(error){constructible=!(error instanceof TypeError)}
                export const ok=!constructible && !Object.hasOwn(advance,'prototype') &&
                    advance.name==='advance' && advance.length===1 && advance.toString()===source &&
                    Object.getPrototypeOf(advance)===home;
            )JS";
            Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source) - 1,
                "test/js/interp_esm/hot-module-methods.mjs", NULL);
            ASSERT_FALSE(item_is_error(ns));
            EXPECT_EQ(js_get_key_default(ns, js_make_string("ok")).item, ITEM_TRUE);
            for (const char* name : {"advance", "receiver", "call"}) {
                Item item = js_get_key_default(ns, js_make_string(name));
                ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
                auto* function = (JsFunction*)item.function;
                EXPECT_EQ(js_fn_body_kind(function), runtime.js_promotion_auto
                    ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST) << name;
                EXPECT_NE(function->flags & JS_FUNC_FLAG_METHOD, 0u);
                EXPECT_EQ(js_fn_home_class(function).item,
                    js_get_key_cstr(js_get_key_cstr(ns, "Cursor"), "prototype").item);
                EXPECT_NE(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_READY);
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, ModuleClassMethodPromotionChecksAdmissionBoundaries) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    const char source[] = R"JS(
        import {counter} from './dep.mjs';
        class Base { value(){return 1} }
        class Sample extends Base {
            constructor(){super()}
            get accessor(){return 1}
            ['computed'](){return 1}
            static staticMethod(){return 1}
            #privateMethod(){return 1}
            privateRead(){return this.#privateMethod()}
            parentRead(){return super.value()}
            importRead(){return counter}
            nested(){const inner=function(){return 1};return inner()}
            defaulted({value}={value:1}){return value}
            evaluated(){return eval('1')}
            observed(){return arguments.length}
            async suspended(){return 1}
            *generator(){yield 1}
            expose(){return this.#privateMethod}
        }
        const sample=new Sample();
        const captured=(()=>{let value=1;return class{read(){return value}}})();
        export const methods=[Sample, Object.getOwnPropertyDescriptor(Sample.prototype,'accessor').get,
            sample.computed, Sample.staticMethod, sample.expose(), sample.privateRead, sample.parentRead,
            sample.importRead, sample.nested, sample.defaulted, sample.evaluated, sample.observed,
            sample.suspended, sample.generator, new captured().read];
        for(let i=1;i<methods.length;i++)methods[i].call(sample);
        export const ok=true;
    )JS";
    Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source) - 1,
        "test/js/interp_esm/numeric-boundaries.mjs", NULL);
    ASSERT_FALSE(item_is_error(ns));
    Item methods = js_get_key_default(ns, js_make_string("methods"));
    ASSERT_EQ(get_type_id(methods), LMD_TYPE_ARRAY);
    for (int i = 1; i < 15; i++) {
        Item method = js_get_key_default(methods, (Item){.item = i2it(i)});
        ASSERT_EQ(get_type_id(method), LMD_TYPE_FUNC) << i;
        EXPECT_EQ(js_fn_body_kind((JsFunction*)method.function), i == 8 || i == 13
            ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST) << i;
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoGeneratorPromotionKeepsExistingInstancesAndCallableIdentity) {
    for (const char* backend : {"auto", "ast"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 2;
        runtime.js_promotion_backedge_threshold = 1;
        const char source[] = R"JS(
            var closed=0, defaults=0;
            function* sequence(limit=(defaults++,3)) {
                try {
                    for(var i=0;i<limit;i++) yield i;
                    return sequence;
                } finally { closed++; }
            }
            var alias=sequence, text=sequence.toString(), proto=sequence.prototype;
            var old=sequence();
            if(defaults!==1 || old.next().value!==0) throw 'old start';
            var fresh=sequence();
            if(defaults!==2 || sequence!==alias || sequence.toString()!==text ||
               sequence.prototype!==proto || Object.getPrototypeOf(fresh)!==proto) throw 'identity';
            if(fresh.next().value!==0 || old.next().value!==1 || old.next().value!==2 ||
               old.next().value!==sequence || closed!==1) throw 'old continuation';
            gc();
            if(fresh.return(9).value!==9 || closed!==2) throw 'compiled close';
            globalThis.__generatorOriginal=old;
            globalThis.__generatorPromoted=fresh;
            sequence;
        )JS";
        Item item = transpile_js_to_mir(&runtime, source, "auto-generator-identity.js", NULL);
        ASSERT_FALSE(item_is_error(item));
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
        auto* function = (JsFunction*)item.function;
        EXPECT_EQ(function->code->p2_promotion.state == FN_PROMOTION_COMPILED,
            runtime.js_promotion_auto);
        // a yielding loop cannot hand an existing interpreter activation to an ordinary continuation.
        EXPECT_EQ(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_NONE);
        Item old = js_get_key_cstr(js_get_global_this(), "__generatorOriginal");
        Item fresh = js_get_key_cstr(js_get_global_this(), "__generatorPromoted");
        ASSERT_NE(js_generator_get_ast_state(old), nullptr);
        ASSERT_NE(js_generator_get_ast_state(fresh), nullptr);
        EXPECT_NE(js_generator_get_ast_state(old)->ast_host, nullptr);
        EXPECT_EQ(js_generator_get_ast_state(fresh)->implementation.item != 0,
            runtime.js_promotion_auto);
        EXPECT_EQ(js_generator_get_ast_state(fresh)->ast_function.item, item.item);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, AutoPromotesClassicGeneratorMethodsAndPreservesDelegation) {
    for (const char* backend : {"auto", "ast"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 2;
        runtime.js_promotion_backedge_threshold = 10000;
        const char source[] = R"JS(
            var caught=0, closed=0;
            class Counter {
                constructor(){this.value=4}
                *values(limit=2) {
                    try {
                        yield this.value;
                        for(var value of [limit,limit+1]) yield value;
                        yield* [7,8];
                    } catch(error) { caught+=error; yield 12; }
                    finally { closed++; }
                }
            }
            var counter=new Counter(), method=counter.values;
            var old=counter.values(), fresh=counter.values();
            if(old.next().value!==4 || fresh.next().value!==4 || fresh.next().value!==2 ||
               fresh.next().value!==3 || fresh.next().value!==7 || fresh.next().value!==8 ||
               !fresh.next().done || closed!==1) throw 'iteration';
            var abrupt=counter.values();
            abrupt.next();
            if(abrupt.throw(5).value!==12 || caught!==5 || !abrupt.next().done || closed!==2)
                throw 'throw continuation';
            old.return();
            if(counter.values!==method || method.name!=='values' || method.length!==0 || closed!==3)
                throw 'metadata or finalization';
            method;
        )JS";
        Item item = transpile_js_to_mir(&runtime, source, "auto-generator-method.js", NULL);
        ASSERT_FALSE(item_is_error(item));
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
        EXPECT_EQ(((JsFunction*)item.function)->code->p2_promotion.state == FN_PROMOTION_COMPILED,
            runtime.js_promotion_auto);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, ClassicPublicMethodsPromoteWithOwnedNestedClosures) {
    for (const char* backend : {"auto", "ast"}) for (uint32_t threshold : {1u, 3u}) {
        SCOPED_TRACE(backend);
        SCOPED_TRACE(threshold);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {}; runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = threshold;
        const char source[] = R"JS(
            let offset=1;
            class Cursor {
                constructor(){this.value=4}
                advance(value=2){this.value+=value+offset;return this.value}
                make(value){const seed=this.value;return function nested(input){
                    if(input<0)return nested(-input);return seed+value+input+offset}}
                receiver(){return this}
            }
            const cursor=new Cursor(), method=cursor.advance, make=cursor.make, receiver=cursor.receiver;
            const source=method.toString(), home=Object.getPrototypeOf(method);
            let callbacks=[];
            for(let i=0;i<3;i++){
                if(cursor.advance()!==7+3*i||receiver()!==undefined)throw 'method semantics';
                callbacks.push(make.call(cursor,i));
            }
            offset=10;gc();
            if(callbacks[0](-2)!==19||callbacks[2](2)!==27)throw 'compiled closure ownership';
            if(method.call({value:1},2)!==13)throw 'borrowed receiver';
            cursor.advance=()=>99;if(cursor.advance()!==99||method!==Cursor.prototype.advance)throw 'shadow';
            let constructible=true;try{new method()}catch(error){constructible=!(error instanceof TypeError)}
            if(constructible||Object.hasOwn(method,'prototype')||method.name!=='advance'||method.length!==0||
                method.toString()!==source||Object.getPrototypeOf(method)!==home)throw 'metadata';
            [method,make,receiver];
        )JS";
        Item values = transpile_js_to_mir(&runtime, source, "classic-public-methods.js", NULL);
        ASSERT_EQ(get_type_id(values), LMD_TYPE_ARRAY);
        for (int i=0;i<3;i++) {
            Item item = js_get_key_default(values, (Item){.item=i2it(i)});
            ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
            auto* function = (JsFunction*)item.function;
            EXPECT_EQ(js_fn_body_kind(function), runtime.js_promotion_auto
                ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST);
            EXPECT_NE(function->flags & JS_FUNC_FLAG_METHOD, 0u);
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, ClassicArrowsPromoteWithoutCapturingWrapperActivations) {
    for (const char* backend : {"auto", "ast"}) for (uint32_t threshold : {1u, 3u}) {
        SCOPED_TRACE(backend);
        SCOPED_TRACE(threshold);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {}; runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = threshold;
        const char source[] = R"JS(
            let offset=0;
            const compare=(a,b)=>a.key-b.key+offset;
            function* factory(){yield (a,b)=>a.key-b.key+offset}
            function strictFactory(){'use strict';return ()=>{
                const o={};Object.defineProperty(o,'x',{value:1});
                try{o.x=2}catch(error){return error instanceof TypeError}return false;
            }}
            const generated=factory().next().value, strict=strictFactory();
            const source=compare.toString(), home=Object.getPrototypeOf(compare);
            for(let i=0;i<3;i++){
                const values=[{key:3},{key:1},{key:2}];values.sort(compare);
                if(values[0].key!==1||generated({key:2},{key:1})!==1||!strict())throw 'arrow body';
            }
            gc();offset=7;
            if(compare.call({key:100},{key:2},{key:1})!==8||generated({key:2},{key:1})!==8)throw 'live cells';
            let constructible=true;try{new compare()}catch(error){constructible=!(error instanceof TypeError)}
            if(constructible||Object.hasOwn(compare,'prototype')||compare.name!=='compare'||compare.length!==2||
                compare.toString()!==source||Object.getPrototypeOf(compare)!==home)throw 'arrow metadata';
            [compare,generated,strict];
        )JS";
        Item values = transpile_js_to_mir(&runtime, source, "classic-arrows.js", NULL);
        ASSERT_EQ(get_type_id(values), LMD_TYPE_ARRAY);
        for (int i=0;i<3;i++) {
            Item item = js_get_key_default(values, (Item){.item=i2it(i)});
            ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
            EXPECT_EQ(js_fn_body_kind((JsFunction*)item.function), runtime.js_promotion_auto
                ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST);
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, ClassicPublicMethodsRejectDynamicEnclosingScopes) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {}; runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    const char source[] = R"JS(
        var offset=3;let withMethod;
        with({offset:11}){class Site{read(){return offset}}withMethod=new Site().read}
        const evalMethod=(function(){eval('var hidden=13');class Site{read(){return hidden}}
            return new Site().read})();
        if(withMethod()!==11||evalMethod()!==13)throw 'dynamic method scope';
        [withMethod,evalMethod];
    )JS";
    Item values = transpile_js_to_mir(&runtime, source, "classic-method-scope-boundaries.js", NULL);
    ASSERT_EQ(get_type_id(values), LMD_TYPE_ARRAY);
    for (int i=0;i<2;i++) {
        Item item = js_get_key_default(values, (Item){.item=i2it(i)});
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
        EXPECT_EQ(((JsFunction*)item.function)->code->p2_promotion.state, FN_PROMOTION_PINNED_INTERP);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ClassicArrowAdmissionRetainsCaptureAndDynamicScopeBoundaries) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {}; runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    const char source[] = R"JS(
        let global=3;
        const captured=(value=>()=>value)(7), receiver=(()=>this),
            observed=(function(){return ()=>arguments.length})(1),
            target=(function(){return ()=>new.target})(),
            evaluated=(function(){eval('var hidden=9');return ()=>hidden})(),
            dynamic=(function(){with({global:11}){return ()=>global}})(),
            deep=(()=>()=>()=>global)()();
        class Site{read(){if(arguments.length)return null;return ()=>global}field=()=>global}
        const site=new Site(), method=site.read(), field=site.field;
        const functions=[captured,receiver,observed,target,evaluated,dynamic,deep,method,field];
        for(const fn of functions)fn();
        if(captured()!==7||observed()!==1||evaluated()!==9||dynamic()!==11)throw 'capture semantics';
        functions;
    )JS";
    Item values = transpile_js_to_mir(&runtime, source, "classic-arrow-boundaries.js", NULL);
    ASSERT_EQ(get_type_id(values), LMD_TYPE_ARRAY);
    for (int i=0;i<9;i++) {
        Item item = js_get_key_default(values, (Item){.item=i2it(i)});
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
        EXPECT_EQ(((JsFunction*)item.function)->code->p2_promotion.state, FN_PROMOTION_PINNED_INTERP) << i;
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPromotesOrdinaryIterationThroughSharedIteratorKernels) {
    for (const char* backend : {"auto", "ast"}) for (uint32_t threshold : {1u, 3u}) {
        SCOPED_TRACE(backend);
        SCOPED_TRACE(threshold);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {}; runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = threshold;
        const char source[] = R"JS(
            let closed=0;
            function first(values){for(const value of values)return value;return 0}
            function total(values){let sum=0;for(let value of values)sum+=value;return sum}
            function fields(object){let sum=0;for(const key in object)sum+=object[key];return sum}
            const values={ [Symbol.iterator](){return {
                next(){gc();return {value:5e-324,done:false}},
                return(){closed++;gc();return {done:true}}
            }}};
            const object=Object.create({inherited:2},{own:{value:3,enumerable:true}});
            for(let i=0;i<3;i++){
                if(first(values)!==5e-324||total([1,2,3])!==6||fields(object)!==5)throw 'iteration';
            }
            if(closed!==3)throw 'iterator close';
            [first,total,fields];
        )JS";
        Item values = transpile_js_to_mir(&runtime, source, "auto-ordinary-iteration.js", NULL);
        ASSERT_EQ(get_type_id(values), LMD_TYPE_ARRAY);
        for (int i=0;i<3;i++) {
            Item item = js_get_key_default(values, (Item){.item=i2it(i)});
            ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
            EXPECT_EQ(js_fn_body_kind((JsFunction*)item.function), runtime.js_promotion_auto
                ? JS_FUNCTION_BODY_CODE : JS_FUNCTION_BODY_AST);
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, WrappedModuleMethodsKeepDistinctHomesAndRejectOuterCaptures) {
    for (const char* backend : {"auto", "ast"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 2;
        runtime.js_promotion_backedge_threshold = 4;
        const char source[] = R"JS(
            export let offset=1;
            const factory=()=>class {
                read(value){return this.value+value+offset}
                receiver(){return this}
                loop(n){let sum=0;for(let i=0;i<n;i++)sum++;return sum}
            };
            export const A=factory(), B=factory();
            const a=new A(),b=new B();a.value=10;b.value=20;
            export const first=A.prototype.read, second=B.prototype.read;
            export const receiver=A.prototype.receiver, loop=A.prototype.loop;
            const source=first.toString();
            if(a.read(2)!==13 || a.read(2)!==13 || b.read(2)!==23) throw 'method publication';
            offset=7;gc();
            if(first.call({value:1},2)!==10 || second.call(b,2)!==29) throw 'live cells';
            if(receiver()!==undefined || receiver()!==undefined || a.loop(8)!==8) throw 'receiver or loop';
            if(first===second || first.toString()!==source || first.name!=='read' ||
               first.length!==1 || Object.hasOwn(first,'prototype')) throw 'method metadata';
            const Local=(()=>{let outside=3;return class{read(){return outside}}})();
            const Self=(()=>class Inner{read(){return Inner}})();
            const Deep=(()=>()=>class{read(){return offset}})()();
            export const local=new Local().read, self=new Self().read, deep=new Deep().read;
            if(local()!==3 || local()!==3 || self()!==Self || self()!==Self ||
               deep()!==7 || deep()!==7) throw 'excluded method';
            export const ok=true;
        )JS";
        Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
            "test/js/interp_esm/wrapped-module-methods.mjs", NULL);
        ASSERT_FALSE(item_is_error(ns));
        EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
        for (const char* name : {"first", "second", "receiver", "local", "self", "deep", "loop"}) {
            Item item = js_get_key_cstr(ns, name);
            ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC) << name;
            auto* function = (JsFunction*)item.function;
            bool eligible = !strcmp(name, "first") || !strcmp(name, "second") || !strcmp(name, "receiver");
            EXPECT_EQ(function->code->p2_promotion.state == FN_PROMOTION_COMPILED,
                runtime.js_promotion_auto && eligible) << name;
            EXPECT_FALSE(function->code->p2_promotion.loop_entered) << name;
            EXPECT_NE(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_READY) << name;
            if (!strcmp(name, "first") || !strcmp(name, "second"))
                EXPECT_EQ(js_fn_home_class(function).item,
                    js_get_key_cstr(js_get_key_cstr(ns, !strcmp(name, "first") ? "A" : "B"), "prototype").item);
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, ModuleClassMethodDefaultsKeepParameterAndClosureEnvironments) {
    for (const char* backend : {"auto", "ast"}) {
        for (uint32_t threshold : {1u, 3u}) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(threshold);
            JsExecutionBackendScope selected(backend);
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = !strcmp(backend, "auto");
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 4;
            const char source[] = R"JS(
                export let offset=1, effects='';
                const marker={};
                function failDefault(){gc();throw marker}
                const factory=()=>class {
                    make(seed=(effects+='s',2), read=()=>seed, receiver=()=>this) {
                        let state=seed;
                        function text(){switch(state){case 2:return `two`;default:return ``}}
                        const bump=(n=1)=>{state+=n;gc();return state+offset};
                        return {read:read,receiver:receiver,bump:bump,text:text};
                    }
                    split(a=1,read=()=>a){var a=9;return read}
                    later(read=()=>b,b=2){return read}
                    tdz(a=(effects+='t',b),b=1){return a}
                    callback(run=()=>this){return run()}
                    ordered(a=(effects+='a',1),b=(effects+='b',a+1)){return a+b}
                    failing(value=(effects+='f',failDefault()),skipped=(effects+='x',1)){return value}
                };
                export const A=factory(), B=factory();
                const a=new A(),b=new B();
                export const make=A.prototype.make, split=A.prototype.split,
                    later=A.prototype.later, tdz=A.prototype.tdz, callback=A.prototype.callback,
                    ordered=A.prototype.ordered, failing=A.prototype.failing;
                const source=make.toString(),home=Object.getPrototypeOf(make);
                const old=a.make();a.make(10);let fresh=a.make(undefined);
                if(effects!=='ss'||old.read()!==2||fresh.read()!==2||fresh.text()!=='two')throw 'default order';
                if(old.receiver()!==a||fresh.receiver()!==a)throw 'lexical receiver';
                offset=7;gc();
                if(old.bump()!==10||fresh.bump(2)!==11||old.read()!==2)throw 'closure cells';
                const escaped=fresh.bump;fresh=null;gc();
                if(escaped(3)!==14||old.bump()!==11)throw 'escaped lifetime';
                for(let i=0;i<3;i++){
                    if(a.split()()!==1||a.later()()!==2||a.later(undefined,4)()!==4)throw 'parameter scope';
                    let caught=false;try{a.tdz()}catch(error){caught=error instanceof ReferenceError}
                    if(!caught)throw 'parameter tdz';
                    if(a.callback()!==a)throw 'default receiver';
                }
                if(effects!=='ssttt')throw 'default count';
                effects='';
                for(let i=0;i<3;i++){
                    if(a.ordered()!==3||a.ordered(10)!==21||a.ordered(10,20)!==30)throw 'ordered defaults';
                    let failed=false;try{a.failing()}catch(error){failed=error===marker}
                    if(!failed)throw 'default throw';
                }
                if(effects!=='abbfabbfabbf')throw 'ordered effects';
                let caught=false;
                try{a.callback(()=>{gc();throw marker})}catch(error){caught=error===marker}
                if(!caught)throw 'callback throw';
                let constructible=true;try{new make()}catch(error){constructible=!(error instanceof TypeError)}
                export const ok=!constructible&&make===A.prototype.make&&make!==B.prototype.make&&
                    make.name==='make'&&make.length===0&&make.toString()===source&&
                    Object.getPrototypeOf(make)===home&&!Object.hasOwn(make,'prototype');
            )JS";
            Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
                "test/js/interp_esm/method-default-closures.mjs", NULL);
            ASSERT_FALSE(item_is_error(ns));
            EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
            for (const char* name : {"make", "split", "later", "tdz", "callback", "ordered", "failing"}) {
                auto* function = (JsFunction*)js_get_key_cstr(ns, name).function;
                ASSERT_NE(function, nullptr);
                EXPECT_EQ(function->code->p2_promotion.state == FN_PROMOTION_COMPILED,
                    runtime.js_promotion_auto) << name;
                EXPECT_EQ(js_fn_home_class(function).item, js_get_key_cstr(js_get_key_cstr(ns, "A"), "prototype").item);
                EXPECT_FALSE(function->code->p2_promotion.loop_entered);
                EXPECT_NE(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_READY);
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, ModuleClassMethodDefaultsRejectHiddenCapturesAndExcludedCallables) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    const char source[] = R"JS(
        import {counter} from './dep.mjs';
        const Local=(()=>{let outside=3;return class Inner {
            imported(value=counter){return value}
            importArrow(){return ()=>counter}
            captured(value=outside){return value}
            captureArrow(){return ()=>outside}
            self(value=()=>Inner){return value}
            rest(...values){return values.length}
            destructured({value}={value:1}){return value}
            arrowRest(){return (...values)=>values.length}
            arrowArguments(){return ()=>arguments.length}
            arrowTarget(){return ()=>new.target}
            arrowEval(){return ()=>eval('1')}
            arrowAsync(){return async()=>1}
            expression(){return function(){return 1}}
            nestedClass(){return class{}}
            interpolated(value=1){return `x${value}`}
        }})();
        const local=new Local();
        export const methods=[local.imported,local.importArrow,local.captured,local.captureArrow,
            local.self,local.rest,local.destructured,local.arrowRest,local.arrowArguments,
            local.arrowTarget,local.arrowEval,local.arrowAsync,local.expression,local.nestedClass,
            local.interpolated];
        for(let i=0;i<methods.length;i++)methods[i].call(local);
        export function ordinary(value=1){return value}
        export function ordinaryArrow(){return ()=>1}
        ordinary();ordinaryArrow();
        export const ok=true;
    )JS";
    Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
        "test/js/interp_esm/method-default-exclusions.mjs", NULL);
    ASSERT_FALSE(item_is_error(ns));
    EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
    Item methods = js_get_key_cstr(ns, "methods");
    for (int i=0;i<15;i++) {
        Item item = js_get_key_default(methods, (Item){.item=i2it(i)});
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC) << i;
        EXPECT_EQ(((JsFunction*)item.function)->code->p2_promotion.state,
            i == 12 ? FN_PROMOTION_COMPILED : FN_PROMOTION_PINNED_INTERP) << i;
    }
    for (const char* name : {"ordinary", "ordinaryArrow"}) {
        auto* function = (JsFunction*)js_get_key_cstr(ns, name).function;
        ASSERT_NE(function, nullptr);
        EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_PINNED_INTERP) << name;
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleArrowsPromoteWithOriginalMetadataAndLiveBindings) {
    for (const char* backend : {"auto", "ast"}) {
        for (uint32_t threshold : {1u, 3u}) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(threshold);
            JsExecutionBackendScope selected(backend);
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = !strcmp(backend, "auto");
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 4;
            const char source[] = R"JS(
                export let offset=1, operation=value=>value+offset;
                export const encode=(e,t)=>(e===9&&(e=t),typeof e===`string`&&
                    (e=Math.min(e.charCodeAt(0),128)<<6),e<<1);
                export const apply=value=>operation(value), read=()=>offset, update=value=>offset=value;
                export const call=(object,key,value)=>object[key](value);
                export const block=n=>{let sum=0;for(let i=0;i<n;i++)sum+=i;return sum};
                export function literal(){return `a\n\u0042\`\\`}
                const identity=encode,source=encode.toString(),home=Object.getPrototypeOf(encode);
                for(let i=0;i<3;i++){
                    if(encode(10,7)!==20||encode('A')!==8320||encode(9,5)!==10)throw 'encoding';
                    if(apply(2)!==3||read()!==1||update(1)!==1)throw 'live entry';
                    if(block(8)!==28||literal()!=='a\nB`\\')throw 'body lowering';
                }
                offset=7;operation=value=>value*offset;gc();
                if(apply(3)!==21||read()!==7)throw 'live callee';
                if(update('x')!=='x'||read()!=='x'||update(7)!==7)throw 'live type change';
                let conversions=0;
                const number={valueOf(){conversions++;gc();return 4}};
                if(encode(number)!==8||conversions!==1||encode(null)!==0||encode(undefined)!==0)throw 'coercion';
                for(const value of [Symbol(),1n]){
                    let caught=false;try{encode(value)}catch(error){caught=error instanceof TypeError}
                    if(!caught)throw 'numeric abrupt completion';
                }
                let gets=0,keys=0;
                const target={run:function(value){gc();return this===proxy?value:0}};
                const proxy=new Proxy(target,{get(object,key){gets++;gc();return object[key]}});
                const key={ [Symbol.toPrimitive](){keys++;gc();return 'run'} };
                for(let i=0;i<3;i++)if(call(proxy,key,5e-324)!==5e-324)throw 'property receiver';
                if(gets!==3||keys!==3)throw 'property order';
                const marker={};let caught=false;
                try{call({get run(){gc();throw marker}},'run',0)}catch(error){caught=error===marker}
                if(!caught)throw 'getter throw';
                let constructible=true;try{new encode(1)}catch(error){constructible=!(error instanceof TypeError)}
                if(encode.call({value:1},10)!==20||encode.bind({value:2})(10)!==20)throw 'borrowed arrow';
                export const ok=!constructible&&encode===identity&&encode.name==='encode'&&encode.length===2&&
                    encode.toString()===source&&Object.getPrototypeOf(encode)===home&&!Object.hasOwn(encode,'prototype');
            )JS";
            Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
                "test/js/interp_esm/module-arrow-promotion.mjs", NULL);
            ASSERT_FALSE(item_is_error(ns));
            EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
            for (const char* name : {"encode", "apply", "read", "update", "call", "block", "literal"}) {
                auto* function = (JsFunction*)js_get_key_cstr(ns, name).function;
                ASSERT_NE(function, nullptr);
                EXPECT_EQ(function->code->p2_promotion.state == FN_PROMOTION_COMPILED,
                    runtime.js_promotion_auto && strcmp(name, "literal") != 0) << name;
                EXPECT_FALSE(function->code->p2_promotion.loop_entered) << name;
                EXPECT_NE(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_READY) << name;
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, ModuleArrowsRejectActivationCapturesAndOtherUnapprovedShapes) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    runtime.js_promotion_backedge_threshold = 4;
    const char source[] = R"JS(
        import {counter} from './dep.mjs';
        export const receiver=()=>this, imported=()=>counter, defaulted=(value=1)=>value,
            rest=(...values)=>values.length, destructured=({value})=>value,
            nested=()=>{const child=()=>1;return child()},
            declaration=()=>{function child(){return 1}return child()},
            expression=()=>{const child=function(){return 1};return child()},
            switched=value=>{switch(value){case 0:return 1;default:return 2}},
            suspended=async()=>1, evaluated=()=>eval('1'),
            interpolation=value=>`x${value}`, tagged=()=>String.raw`x`;
        export function ordinaryNested(){function child(){return 1}return child()}
        export function ordinarySwitch(value){switch(value){case 0:return 1;default:return 2}}
        export const captured=(()=>{let outside=3;return ()=>outside})();
        export const argumentsUse=(function(){return ()=>arguments.length})(1);
        export const targetUse=(function(){return ()=>new.target})();
        class Site { field=()=>1;static { this.arrow=()=>2 } }
        const site=new Site();export const field=site.field,staticBlock=Site.arrow;
        receiver();imported();defaulted();rest();destructured({value:1});nested();declaration();expression();
        switched(0);suspended();evaluated();interpolation(1);tagged();ordinaryNested();ordinarySwitch(0);
        captured();argumentsUse();targetUse();field();staticBlock();
        export const ok=true;
    )JS";
    Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
        "test/js/interp_esm/module-arrow-exclusions.mjs", NULL);
    ASSERT_FALSE(item_is_error(ns));
    EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
    for (const char* name : {"receiver", "imported", "defaulted", "rest", "destructured",
            "nested", "declaration", "expression", "switched", "suspended", "evaluated",
            "interpolation", "tagged", "ordinaryNested", "ordinarySwitch", "captured",
            "argumentsUse", "targetUse", "field", "staticBlock"}) {
        auto* function = (JsFunction*)js_get_key_cstr(ns, name).function;
        ASSERT_NE(function, nullptr);
        EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_PINNED_INTERP) << name;
        EXPECT_FALSE(function->code->p2_promotion.loop_entered) << name;
    }
    const char classic[] = "const arrow=value=>value+1;function text(){return `x`}arrow(1);text();[arrow,text];";
    Item values = js_interp_execute_source(&runtime, classic, sizeof(classic)-1, "classic-arrow.js", NULL);
    ASSERT_EQ(get_type_id(values), LMD_TYPE_ARRAY);
    for (int i=0;i<2;i++) {
        Item item = js_get_key_default(values, (Item){.item=i2it(i)});
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
        EXPECT_EQ(((JsFunction*)item.function)->code->p2_promotion.state,
            i == 0 ? FN_PROMOTION_COMPILED : FN_PROMOTION_PINNED_INTERP);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, WrappedModuleArrowsKeepIdentityAndLiveModuleBindings) {
    for (const char* backend : {"auto", "ast"}) {
        for (uint32_t threshold : {1u, 3u}) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(threshold);
            JsExecutionBackendScope selected(backend);
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = !strcmp(backend, "auto");
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 4;
            const char source[] = R"JS(
                import {counter as e} from './dep.mjs';
                export let offset=1, operation=value=>value+offset;
                function factory(){return value=>operation(value)}
                const expression=function(){return value=>offset=value};
                const arrow=()=> (e,t)=>(e===9&&(e=t),typeof e===`string`&&
                    (e=Math.min(e.charCodeAt(0),128)<<6),e<<1);
                export const first=factory(), older=factory(), update=expression(), encode=arrow();
                const identity=first, source=first.toString(), home=Object.getPrototypeOf(first);
                for(let i=0;i<3;i++){
                    if(first(2)!==3||encode(9,5)!==10||encode('A')!==8320)throw 'warm entry';
                    if(update(1)!==1)throw 'module write';
                }
                gc();operation=value=>value*offset;
                if(update(7)!==7||first(3)!==21||older(3)!==21)throw 'older callable';
                gc();
                for(let i=0;i<3;i++)if(older(4)!==28)throw 'sibling entry';
                if(update('x')!=='x'||!Number.isNaN(first(3)))throw 'live type';
                update(7);
                const marker={};let caught=false;
                try{encode({valueOf(){gc();throw marker}})}catch(error){caught=error===marker}
                if(!caught||encode.call({x:1},10)!==20||encode.bind({x:2})(10)!==20)throw 'arrow call';
                let constructible=true;try{new first(1)}catch(error){constructible=!(error instanceof TypeError)}
                export const ok=first!==older&&first===identity&&first.toString()===source&&
                    first.name===''&&first.length===1&&Object.getPrototypeOf(first)===home&&
                    !Object.hasOwn(first,'prototype')&&!constructible;
            )JS";
            Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
                "test/js/interp_esm/wrapped-module-arrows.mjs", NULL);
            ASSERT_FALSE(item_is_error(ns));
            EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
            for (const char* name : {"first", "older", "update", "encode"}) {
                Item item = js_get_key_cstr(ns, name);
                ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC) << name;
                auto* function = (JsFunction*)item.function;
                EXPECT_EQ(function->code->p2_promotion.state == FN_PROMOTION_COMPILED,
                    runtime.js_promotion_auto) << name;
                EXPECT_FALSE(function->code->p2_promotion.loop_entered) << name;
                EXPECT_NE(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_READY) << name;
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, WrappedModuleArrowsRejectCapturedAndSuspendedOrDeeperSites) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    runtime.js_promotion_backedge_threshold = 4;
    const char source[] = R"JS(
        import {counter as e} from './dep.mjs';
        export let offset=3, asyncArrow, generatorArrow, asyncWrapperArrow;
        export const local=(()=>{let offset=7;return ()=>offset})();
        export const parameter=((offset)=>()=>offset)(9);
        export const imported=(function(){return ()=>e})();
        export const self=(function named(){return ()=>named})();
        export const deep=(()=>()=>()=>offset)()();
        export const receiver=(function(){return ()=>this}).call({x:1});
        export const argumentsUse=(function(){return ()=>arguments.length})(1);
        export const targetUse=(function(){return ()=>new.target})();
        export const defaulted=(()=> (value=1)=>value)();
        export const rest=(()=> (...values)=>values.length)();
        export const destructured=(()=> ({value})=>value)();
        export const nested=(()=> ()=>{const child=()=>1;return child()})();
        export const evaluated=(()=> ()=>eval('1'))();
        async function suspended(){asyncArrow=()=>offset}suspended();
        (async()=>{asyncWrapperArrow=()=>offset})();
        function* generator(){generatorArrow=()=>offset}generator().next();
        class Site {
            method(){if(arguments.length)return null;return ()=>offset}
            field=()=>offset;
            static {this.arrow=()=>offset}
        }
        const site=new Site();
        export const method=site.method(),field=site.field,staticBlock=Site.arrow;
        for(const fn of [local,parameter,imported,self,deep,receiver,argumentsUse,targetUse,
            defaulted,rest,nested,evaluated,asyncArrow,asyncWrapperArrow,generatorArrow,method,field,staticBlock])fn();
        destructured({value:1});
        export const ok=local()===7&&parameter()===9&&deep()===3;
    )JS";
    Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
        "test/js/interp_esm/wrapped-module-arrow-exclusions.mjs", NULL);
    ASSERT_FALSE(item_is_error(ns));
    EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
    for (const char* name : {"local", "parameter", "imported", "self", "deep", "receiver",
            "argumentsUse", "targetUse", "defaulted", "rest", "destructured", "nested", "evaluated",
            "asyncArrow", "asyncWrapperArrow", "generatorArrow", "method", "field", "staticBlock"}) {
        Item item = js_get_key_cstr(ns, name);
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC) << name;
        auto* function = (JsFunction*)item.function;
        EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_PINNED_INTERP) << name;
        EXPECT_FALSE(function->code->p2_promotion.loop_entered) << name;
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, WrappedModuleFunctionsReadLiveInstanceCaptures) {
    for (const char* backend : {"auto", "ast"}) {
        for (uint32_t threshold : {1u, 3u}) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(threshold);
            JsExecutionBackendScope selected(backend);
            Runtime runtime = {};
            runtime_init(&runtime);
            runtime.js_promotion_policy_resolved = true;
            runtime.js_promotion_auto = !strcmp(backend, "auto");
            runtime.js_promotion_call_threshold = threshold;
            runtime.js_promotion_backedge_threshold = 4;
            const char source[] = R"JS(
                export let t='module shadow', offset=1;
                function factory(seed){
                    let t=new Set([seed]);
                    return {read:function(value){return t.has(value)},
                        set:value=>t=value};
                }
                const older=factory(2),current=factory(3);
                export const first=current.read,sibling=older.read;
                export const expression=(function(seed){var local=seed;return function(){return local}})(8);
                export const arrow=(()=>{const local=9;return function(){return local}})();
                const identity=first,source=first.toString(),home=Object.getPrototypeOf(first),proto=first.prototype;
                for(let i=0;i<3;i++)if(!first(3)||first(2)||expression()!==8||arrow()!==9)throw 'initial set';
                gc();
                for(let i=0;i<3;i++)if(!sibling(2)||sibling(3))throw 'sibling set';
                current.set(new Set([7]));gc();
                if(!first(7)||first(3)||!sibling(2))throw 'live replacement';
                const order=[],marker={};
                current.set({get has(){gc();order.push('get');return function(value){
                    order.push(value);older.set(new Set([9]));gc();throw marker
                }}});
                let caught=false;try{first(5)}catch(error){caught=error===marker}
                if(!caught||order.join(',')!=='get,5'||!sibling(9))throw 'reentry';
                current.set(new Set([11]));
                const constructed=new first(11);
                export const ok=first===identity&&first!==sibling&&first.toString()===source&&
                    first.length===1&&first.name==='read'&&Object.getPrototypeOf(first)===home&&
                    first.prototype===proto&&Object.getPrototypeOf(constructed)===proto&&
                    first.call({x:1},11)&&first.bind({x:2})(11)&&t==='module shadow';
            )JS";
            Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
                "test/js/interp_esm/wrapped-function-captures.mjs", NULL);
            ASSERT_FALSE(item_is_error(ns));
            EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
            for (const char* name : {"first", "sibling", "expression", "arrow"}) {
                Item item = js_get_key_cstr(ns, name);
                ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
                auto* function = (JsFunction*)item.function;
                EXPECT_EQ(function->code->p2_promotion.state == FN_PROMOTION_COMPILED,
                    runtime.js_promotion_auto) << name;
                EXPECT_FALSE(function->code->p2_promotion.loop_entered);
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsInterpreter, WrappedModuleFunctionCapturesPreserveTdzAndScalarOwners) {
    for (const char* backend : {"auto", "ast"}) {
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 1;
        const char source[] = R"JS(
            export let early,readConst,readVar,readBlock;
            function factory(){
                early=function(){return value};
                for(let i=0;i<3;i++){
                    let caught=false;try{early()}catch(error){caught=error instanceof ReferenceError}
                    if(!caught)throw 'tdz';
                }
                let value=1.23456789012345;
                const fixed={x:7};var wide=9007199254740991;
                readConst=function(){gc();return fixed};
                readVar=function(){gc();return wide};
                {let local=4;readBlock=function(){return local}}
                return next=>value=next;
            }
            const set=factory();gc();
            if(early()!==1.23456789012345||readVar()!==9007199254740991||
                readConst().x!==7||readBlock()!==4)throw 'initial owners';
            set(-0);gc();if(!Object.is(early(),-0))throw 'signed zero';
            set(9007199254740991);gc();if(early()!==9007199254740991)throw 'wide int';
            set({x:8});gc();if(early().x!==8)throw 'object owner';
            export const ok=readConst()===readConst();
        )JS";
        Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
            "test/js/interp_esm/wrapped-function-capture-owners.mjs", NULL);
        ASSERT_FALSE(item_is_error(ns));
        EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
        for (const char* name : {"early", "readConst", "readVar", "readBlock"}) {
            Item item = js_get_key_cstr(ns, name);
            ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC);
            auto* function = (JsFunction*)item.function;
            EXPECT_EQ(function->code->p2_promotion.state == FN_PROMOTION_COMPILED,
                runtime.js_promotion_auto) << name;
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, WrappedModuleFunctionsRejectUnapprovedCapturesAndWrites) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    const char source[] = R"JS(
        import {counter as imported} from './dep.mjs';
        export const parameter=(function(value){return function(){return value}})(2);
        export const write=(function(){let value=1;return function(){return value=2}})();
        export const increment=(function(){let value=1;return function(){return value++}})();
        export const compound=(function(){let value=1;return function(){return value+=2}})();
        export const constant=(function(){const value=1;return function(){value=2}})();
        export const dependency=(function(){return function(){return imported}})();
        export const self=(function named(){return function(){return named}})();
        export const deep=(function(){return function(){let value=1;return function(){return value}}})()();
        export const receiver=(function(){let value=1;return function(){return this}})();
        export const nested=(function(){let value=1;return function(){const child=()=>value;return child()}})();
        export const defaults=(function(value=1){let local=value;return function(){return local}})();
        export const targetDefault=(function(){let local=1;return function(value=1){return local+value}})();
        export const evalWrapper=(function(){let local=1;eval('local=2');return function(){return local}})();
        export const evalArrow=(function(){let local=1;(()=>eval('local=2'))();return function(){return local}})();
        export const arrow=(function(){let local=1;return ()=>local})();
        export const catchBinding=(function(){try{throw 1}catch(value){return function(){return value}}})();
        export const objectMethod=({factory(){let local=1;return function(){return local}}}).factory();
        // keep the owner in AST so this case still tests an existing AST capture.
        class Site{method(){if(arguments.length)return null;let local=1;return function(){return local}}}
        export const method=new Site().method();
        for(const fn of [parameter,write,increment,compound,dependency,self,deep,receiver,nested,
            defaults,targetDefault,evalWrapper,evalArrow,arrow,catchBinding,objectMethod,method])fn();
        let caught=false;try{constant()}catch(error){caught=error instanceof TypeError}
        export const ok=caught&&parameter()===2&&write()===2&&evalWrapper()===2;
    )JS";
    Item ns = js_interp_execute_es_module_source(&runtime, source, sizeof(source)-1,
        "test/js/interp_esm/wrapped-function-capture-exclusions.mjs", NULL);
    ASSERT_FALSE(item_is_error(ns));
    EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
    for (const char* name : {"parameter", "write", "increment", "compound", "constant", "dependency",
            "self", "deep", "receiver", "nested", "defaults", "targetDefault", "evalWrapper", "evalArrow", "arrow", "catchBinding", "objectMethod", "method"}) {
        Item item = js_get_key_cstr(ns, name);
        ASSERT_EQ(get_type_id(item), LMD_TYPE_FUNC) << name;
        auto* function = (JsFunction*)item.function;
        EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_PINNED_INTERP) << name;
        EXPECT_FALSE(function->code->p2_promotion.loop_entered);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleHotEntriesKeepShadowedIntrinsicBindingsPrivate) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    const char source[] =
        "const undefined=17, NaN=23, Infinity=42;"
        "export function read(){return undefined+NaN+Infinity}"
        "export function refused(){undefined=1}"
        "if(read()!==82)throw 'private globals';"
        "let caught=false;try{refused()}catch(e){caught=e instanceof TypeError}"
        "export const ok=caught&&read()===82&&globalThis.undefined===void 0;";
    Item ns = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/shadowed-intrinsics.mjs", NULL);
    ASSERT_FALSE(item_is_error(ns));
    EXPECT_EQ(js_get_key_default(ns, js_make_string("ok")).item, ITEM_TRUE);
    for (const char* name : {"read", "refused"}) {
        Item function = js_get_key_default(ns, js_make_string(name));
        ASSERT_EQ(get_type_id(function), LMD_TYPE_FUNC);
        EXPECT_EQ(js_fn_body_kind((JsFunction*)function.function), JS_FUNCTION_BODY_CODE);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleLocalReadsRetainParameterEvalAndTdzSemantics) {
    for (const char* backend : {"auto", "ast"}) {
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 1;
        const char source[] = R"JS(
            function separated(value=1, read=()=>value) {
                var value=2;
                eval('var value=3');
                let local=4;
                eval('local=5');
                return read()===1 && value===2 && local===5 && arguments[0]===undefined;
            }
            function unmapped(value) { eval('value=7'); return arguments[0]+value; }
            function localTdz() {
                let refused=false;
                try { later; } catch(error) { refused=error instanceof ReferenceError; }
                let later=17;
                return refused && later===17;
            }
            function captured(value) {
                const read=()=>value;
                eval('value=5e-324');
                gc();
                return read;
            }
            const read=captured(0);
            gc();
            export const ok=separated() && unmapped(3)===10 && localTdz() && read()===5e-324;
        )JS";
        Item ns = js_interp_execute_es_module_source(&runtime, source,
            sizeof(source)-1, "test/js/interp_esm/local-bindings.mjs", NULL);
        EXPECT_FALSE(item_is_error(ns));
        if (!item_is_error(ns)) EXPECT_EQ(js_get_key_default(ns, js_make_string("ok")).item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, AutoPromotesHotThisPropertyMethodToMirSatellite) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);

    const char source[] =
        "function advance(delta) { \"use strict\"; "
        "this.count = this.count + delta; return this.count; } "
        "var receiver = { count: 1, advance: advance }; "
        "receiver.advance(2); receiver.advance(3); advance;";
    Item function_item = transpile_js_to_mir(&runtime, source,
        "p2-this-property.js", NULL);

    ASSERT_EQ(unsetenv("JS_FUNC_JIT_THRESHOLD"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC);
    JsFunction* function = (JsFunction*)function_item.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_CODE);
    EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);

    Item receiver = js_get_key_default(js_get_global_this(),
        js_make_string("receiver"));
    ASSERT_EQ(get_type_id(receiver), LMD_TYPE_MAP);
    EXPECT_EQ(js_get_key_default(receiver, js_make_string("count")).item,
        flt2it(6.0).item);

    Item delta = flt2it(4.0);
    Item result = js_call_function(function_item, receiver, &delta, 1);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(10.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPromotesTopLevelFunctionExpressionToMirSatellite) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);

    const char source[] =
        "var multiply = function(value) { "
        "var result = value * 3; return result; }; "
        "multiply(2); multiply(3); multiply;";
    Item function_item = transpile_js_to_mir(&runtime, source,
        "p2-function-expression.js", NULL);

    ASSERT_EQ(unsetenv("JS_FUNC_JIT_THRESHOLD"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC);
    JsFunction* function = (JsFunction*)function_item.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_CODE);
    EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);

    Item value = flt2it(7.0);
    Item result = js_call_function(function_item, make_js_undefined(), &value, 1);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(21.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPromotesHotLocalObjectPropertyChainToMirSatellite) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);

    const char source[] =
        "function grow(seed, delta) { "
        "var state = { nested: { count: seed } }; "
        "state.nested.count = state.nested.count + delta; "
        "return state.nested.count; } "
        "grow(1, 2); grow(3, 4); grow;";
    Item function_item = transpile_js_to_mir(&runtime, source,
        "p2-local-object-property-chain.js", NULL);

    ASSERT_EQ(unsetenv("JS_FUNC_JIT_THRESHOLD"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC);
    JsFunction* function = (JsFunction*)function_item.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_CODE);
    EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);

    Item args[] = {flt2it(8.0), flt2it(6.0)};
    Item result = js_call_function(function_item, make_js_undefined(), args, 2);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(14.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPromotesHotArrayLiteralFunctionToMirSatellite) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);

    const char source[] =
        "function pair(left, right) { return [left, right]; } "
        "pair(1, 2); pair(3, 4); pair;";
    Item function_item = transpile_js_to_mir(&runtime, source,
        "p2-array-literal.js", NULL);

    ASSERT_EQ(unsetenv("JS_FUNC_JIT_THRESHOLD"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC);
    JsFunction* function = (JsFunction*)function_item.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_CODE);
    EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);

    Item args[] = {flt2it(8.0), flt2it(6.0)};
    Item result = js_call_function(function_item, make_js_undefined(), args, 2);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, flt2it(8.0).item);
    EXPECT_EQ(js_elements_get_int(result, 1).item, flt2it(6.0).item);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPromotesHotComputedPropertyFunctionToMirSatellite) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);

    const char source[] =
        "function read(object, key) { return object[key]; } "
        "var values = { count: 9 }; "
        "read(values, 'count'); read(values, 'count'); read;";
    Item function_item = transpile_js_to_mir(&runtime, source,
        "p2-computed-property-pinned.js", NULL);

    ASSERT_EQ(unsetenv("JS_FUNC_JIT_THRESHOLD"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC);
    JsFunction* function = (JsFunction*)function_item.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_CODE);
    EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);

    Item values = js_get_key_default(js_get_global_this(),
        js_make_string("values"));
    Item args[] = {values, js_make_string("count")};
    Item result = js_call_function(function_item, make_js_undefined(), args, 2);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(9.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoPromotesHotComputedObjectLiteralFunctionToMirSatellite) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);

    const char source[] =
        "function materialize(key, value) { "
        "return { [key = key + value]: value = value + 1 }; } "
        "materialize('count', 1); materialize('count', 2); materialize;";
    Item function_item = transpile_js_to_mir(&runtime, source,
        "p2-computed-object-literal.js", NULL);

    ASSERT_EQ(unsetenv("JS_FUNC_JIT_THRESHOLD"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_EQ(get_type_id(function_item), LMD_TYPE_FUNC);
    JsFunction* function = (JsFunction*)function_item.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_CODE);
    EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);

    Item args[] = {js_make_string("count"), flt2it(5.0)};
    {
        RootFrame roots(1);
        ASSERT_TRUE(roots.valid());
        // the lookup key allocation can collect this managed result before the property call.
        Rooted<Item> result(roots, js_call_function(function_item, make_js_undefined(), args, 2));
        ASSERT_FALSE(item_is_error(result.get()));
        EXPECT_EQ(js_get_key_default(result.get(), js_make_string("count5")).item,
            flt2it(6.0).item);
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, NativeAndMirJsonNumbersAndCssNamespaceUseSharedContracts) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        ASSERT_EQ(setenv("JS_EXEC_BACKEND", backend, 1), 0);
        Item value = transpile_js_to_mir(&runtime,
            "typeof JSON.parse('9007199254740993')==='number'&&"
            "JSON.parse('9007199254740993')===9007199254740992&&1/JSON.parse('-0')===-Infinity&&"
            "Object.getPrototypeOf(CSS)===Object.prototype&&String(CSS)==='[object CSS]'&&"
            "CSS+''==='[object CSS]'&&CSS.toString===Object.prototype.toString;",
            "shared-json-css-contract.js", NULL);
        unsetenv("JS_EXEC_BACKEND");
        EXPECT_FALSE(item_is_error(value)); EXPECT_EQ(value.item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

static void js_test_true_across_tiers(const char* source, const char* path, bool await_result = false) {
    SCOPED_TRACE(source);
    for (const char* backend : js_test_execution_modes()) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        Item result = transpile_js_to_mir(&runtime, source, path, NULL);
        if (await_result && !item_is_error(result)) result = js_await_sync(result);
        EXPECT_EQ(result.item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

TEST(JsMir, GeneratorPrototypesShareShapeButKeepIndependentSlots) {
    JsExecutionBackendScope selected("mir");
    Runtime runtime = {};
    runtime_init(&runtime);
    Item result = transpile_js_to_mir(&runtime, R"JS(
        function* values(x) { yield x; }
        // Both instances need an explicit prototype slot. The default can be implicit.
        let base = values.prototype;
        let original = Object.create(base), custom = Object.create(base);
        values.prototype = original;
        let first = values(1);
        values.prototype = custom;
        let second = values(2);
        [first, second, Object.getPrototypeOf(first) === original &&
            Object.getPrototypeOf(second) === custom &&
            first.next().value === 1 && second.next().value === 2]
    )JS", "generator-prototype-shape.js", NULL);
    ASSERT_EQ(get_type_id(result), LMD_TYPE_ARRAY);
    ASSERT_EQ(result.array->length, 3);
    EXPECT_EQ(result.array->items[2].item, ITEM_TRUE);
    for (int i = 0; i < 2; i++) {
        ASSERT_EQ(get_type_id(result.array->items[i]), LMD_TYPE_MAP);
        ASSERT_EQ(result.array->items[i].map->map_kind, MAP_KIND_GENERATOR);
    }
    Map* first = result.array->items[0].map;
    Map* second = result.array->items[1].map;
    EXPECT_EQ(first->type, second->type);
    EXPECT_NE(first->data, second->data);
    runtime_cleanup(&runtime);
}

TEST(JsCompilerMetrics, LargeLoopReadsCoerceEachComputedKeyOnce) {
    JsExecutionBackendScope selected("mir");
    JsExecutionBackendScope timing("1", "JS_TRANSPILE_TIMING");
    JsMirVolumeCounters volume[2] = {};
    for (int sample = 0; sample < 2; sample++) {
        Runtime runtime = {};
        runtime_init(&runtime);
        StrBuf* source = strbuf_new();
        ASSERT_NE(source, nullptr);
        strbuf_append_str(source, R"JS(
            let reads = 0;
            let key = { [Symbol.toPrimitive]() { reads++; return 0; } };
            function read(owner, index) {
                let total = 0;
                for (let i = 0; i < 2; i++) {
        )JS");
        const int sites = sample ? 64 : 16;
        for (int i = 0; i < sites; i++) strbuf_append_str(source, "total += owner[index];\n");
        strbuf_append_format(source, R"JS(
                }
                return total;
            }
            read(Function("return [1]")(), key) === %d && read({0: 2}, key) === %d && reads === %d
        )JS", 2 * sites, 4 * sites, 4 * sites);
        Item result = transpile_js_to_mir(&runtime, source->str, "large-loop-read.js", NULL);
        EXPECT_EQ(result.item, ITEM_TRUE);
        js_mir_volume_counters_get(&volume[sample]);
        js_mir_reset_last_phase_timing();
        strbuf_free(source);
        runtime_cleanup(&runtime);
    }
    // quadrupling the read sites used to clone all receiver arms nearly four times.
    EXPECT_GT(volume[1].mir_insns_emitted, volume[0].mir_insns_emitted);
    EXPECT_LT(volume[1].mir_insns_emitted, 3 * volume[0].mir_insns_emitted);
}

TEST(JsInterpreter, GeneratorSnapshotsAndTerminalDelegatesKeepObservableResults) {
    JsExecutionBackendScope threshold("1", "JS_FUNC_JIT_THRESHOLD");
    js_test_true_across_tiers(R"JS(
        function* leaf(x) { yield x; return 19; }
        function* branch(flag, x, y, z) {
            if (flag) { yield* leaf(x); } else { yield y + z; }
        }
        function* chain(it) { yield* it; }
        function* nested(it) { const final = yield* it; return final + 1; }
        function* wide(a,b,c,d,e) { yield e; }
        let left = branch(true, {v: 7}, 1, 2), right = branch(false, null, 1/7, 2);
        let large = wide(0,0,0,0,{v: 11});
        gc();
        let a = left.next(), b = right.next();
        gc();
        let sent = branch(true, 3);
        sent.next();
        let closed = sent.return(42);
        let reads = 0;
        let custom = { get done() { reads++; return false; }, get value() { throw 'unexpected read'; } };
        let it = { [Symbol.iterator]() { return this; }, next() { return custom; } };
        let n = nested(leaf(8));
        a.value.v === 7 && !a.done && b.value === 1/7 + 2 && large.next().value.v === 11 &&
            left.next().done && right.next().done && closed.done && closed.value === 42 &&
            chain(chain(it)).next() === custom && reads === 2 &&
            n.next().value === 8 && n.next().value === 20
    )JS", "generator-snapshot.js");
}

TEST(JsInterpreter, GuardedMathUsesTheOriginalCalleeAndLiveDescriptors) {
    JsExecutionBackendScope threshold("1", "JS_FUNC_JIT_THRESHOLD");
    js_test_true_across_tiers(R"JS(
        let calls = 0, gets = 0;
        const original = Math.max;
        function change(x) { calls++; Math.max = function(a,b) { return this === Math ? a-b : 99; }; return x; }
        function hot(a,b) { return Math.max(a,b); }
        function mutate() { return Math.max(change(3), 5); }
        function shadow(Math) { return Math.max(5,2); }
        let ok = Object.is(hot(-0,0),0) && Number.isNaN(hot(1,NaN)) &&
            mutate() === 5 && calls === 1 && hot(8,3) === 5;
        Object.defineProperty(Math,'max',{configurable:true, get() { gets++; gc(); return original; }});
        ok = ok && hot(3,7) === 7 && gets === 1 && shadow({max(a,b){return a+b;}}) === 7;
        const proxy = new Proxy({max(a,b){return this === proxy ? a+b : 0;}}, {
            get(t,k) { calls++; return t[k]; }
        });
        Object.defineProperty(globalThis,'Math',{configurable:true,get(){gets++;return proxy;}});
        ok && hot(3,7) === 10 && gets === 2 && calls === 2
    )JS", "guarded-math.js");
}

TEST(JsInterpreter, HotViewAccessChecksIndicesAndLiveStorage) {
    JsExecutionBackendScope threshold("2", "JS_LOOP_JIT_THRESHOLD");
    js_test_true_across_tiers(R"JS(
        function visit(view, keys) {
            let sum = 0;
            for (let i=0; i<keys.length; i++) {
                const key = keys[i];
                view[key] = i+1;
                if (view[key] !== undefined) sum += view[key];
            }
            return sum;
        }
        const view = new Uint8Array(4);
        let keys = [0,1,2,3,-0,"-0",4,"01",-1,0.5];
        let ok = visit(view, keys) === 23 && view[0] === 5 && view["01"] === 8;
        const obj = {};
        const symbol = Symbol();
        let effects = 0;
        const key = { [Symbol.toPrimitive](){ effects++; return "1"; } };
        ok && visit(obj, keys) === 55 && obj["-0"] === 6 &&
            visit(view, [0,1,symbol,key]) === 10 && effects === 3 && view[symbol] === 3
    )JS", "hot-view.js");
}

TEST(JsInterpreter, LoopInputsRecheckCarriersAndKeepMutableElements) {
    JsExecutionBackendScope threshold("2", "JS_LOOP_JIT_THRESHOLD");
    JsExecutionBackendScope functions("100", "JS_FUNC_JIT_THRESHOLD");
    js_test_true_across_tiers(R"JS(
        function copy(dst, src, replacement) {
            let total = 0;
            for (let i = 0; i < 5; i++) {
                if (i === 3 && replacement) dst = replacement;
                dst[i] = src[i];
                total += dst[i];
            }
            return total;
        }
        const values = [1,2,259,4,5];
        let reads = 0;
        Object.defineProperty(values, 3, {get(){ reads++; return 4; }});
        const a = new Uint8Array(5), b = {};
        let ok = copy(a, values, b) === 15 && b[3] === 4 && a[3] === 0;
        gc();
        ok && copy(new Uint16Array(5), values, null) === 271 &&
            copy({}, new Uint8Array([1,2,3,4,5]), null) === 15 &&
            copy(a, values, null) === 15 && reads === 3
    )JS", "loop-carriers.js");
}

TEST(JsInterpreter, PromotedStoreRechecksResizedViewsAfterCoercion) {
    JsExecutionBackendScope threshold("1", "JS_FUNC_JIT_THRESHOLD");
    js_test_true_across_tiers(R"JS(
        function update(view, key, value) {
            for (let i=0; i<1; i++) view[key] = value;
            return view[key];
        }
        const buffer = new ArrayBuffer(16,{maxByteLength:32});
        const view = new Int32Array(buffer);
        const result = update(view,3,{valueOf(){buffer.resize(4);return 17;}});
        buffer.resize(32);
        result === undefined && view[3] === 0 && update(view,6,45) === 45
    )JS", "view-store-resize.js");
}

TEST(JsInterpreter, ClassMethodHandoffDoesNotReplayOrLoseStrictness) {
    JsExecutionBackendScope backend("auto");
    JsExecutionBackendScope threshold("2", "JS_LOOP_JIT_THRESHOLD");
    const char* source = R"JS(
        let starts = 0;
        class Loop {
            sum(n, target) {
                starts++;
                let count = 0;
                for (let i=0; i<n; i++) {
                    if (i===4) continue;
                    count += i;
                }
                target.value = count;
                return count;
            }
        }
        let loop = new Loop();
        const target = {};
        if (loop.sum(10,target)!==41 || starts!==1 || target.value!==41) throw 'unexpected replay';
        let strict = false;
        try { loop.sum(8,Object.freeze({})); } catch(e) { strict = e instanceof TypeError; }
        if (!strict || starts!==2) throw 'method lost strictness';
        loop.sum
    )JS";
    Runtime runtime = {};
    runtime_init(&runtime);
    Item method = transpile_js_to_mir(&runtime, source, "method-loop.js", NULL);
    EXPECT_EQ(get_type_id(method), LMD_TYPE_FUNC);
    if (get_type_id(method) == LMD_TYPE_FUNC)
        EXPECT_TRUE(((JsFunction*)method.function)->code->p2_promotion.loop_entered);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ClosedSwitchCallbacksKeepDistinctCapturedBindings) {
    JsExecutionBackendScope threshold("1", "JS_FUNC_JIT_THRESHOLD");
    js_test_true_across_tiers(R"JS(
        function sum(...xs) { return xs.reduce((s,x)=>s+x,0); }
        function make(x=3) {
            switch (x) {
                case 3: x++;
                case 4: { let v=x; return y => v += y; }
                default: return y => x+y;
            }
        }
        let a=make(), b=make(4), c=make(6);
        gc();
        sum(1,2,3) === 6 && a(2) === 6 && a(1) === 7 && b(1) === 5 && c(2) === 8
    )JS", "closed-switch.js");
}

TEST(JsInterpreter, LocalUpdatesRetainReferencesAndScalarHomes) {
    const char* sources[] = {
        R"JS(function work(n) {
            "use strict";
            let old = n++, before = n;
            n += (n = 99, gc(), 2.5);
            let minus = -0, zero = minus++;
            return old === 1/7 && n === before + 2.5 && Object.is(zero, -0) && minus === 1;
        } work(1/7))JS",
        R"JS(function work() {
            let n = 4, calls = 0;
            let value = n += {valueOf(){ calls++; n = 10; gc(); return "5"; }};
            let big = 4n, old = big++;
            return calls === 1 && value === "45" && n === value && old === 4n && big === 5n;
        } work())JS",
        R"JS(function work(v) {
            let box = {v:7}; with (box) { v++; }
            arguments[0] = 5;
            let old = v++;
            return box.v === 8 && old === 5 && arguments[0] === 6;
        } work(3))JS",
        R"JS(function work() {
            let n = 3;
            function inner() { n += eval("var n = 20; 2"); return n; }
            return inner() === 20 && n === 5;
        } work())JS",
        R"JS(function work() {
            let hits = 0, log = "";
            const fixed = 1;
            try { fixed += ++hits; } catch (e) { if (e instanceof TypeError) log += "c"; }
            try { value++; let value = 1; } catch (e) { if (e instanceof ReferenceError) log += "t"; }
            let object = {get x(){log += "g"; throw 17}, set x(v){log += "s"}};
            try { object.x++; } catch (e) { if (e === 17) log += "e"; }
            let v = {valueOf(){log += "n"; throw 19}};
            try { ++v; } catch (e) { if (e === 19) log += "v"; }
            return hits === 1 && log === "ctgenv";
        } work())JS",
    };
    for (const char* source : sources) js_test_true_across_tiers(source, "local-updates.js");
}

TEST(JsInterpreter, NestedCallScratchAndLiveRecursiveBinding) {
    js_test_true_across_tiers(R"JS(
        function sum(a,b,c) { gc(); return a.x + b.x + c; }
        function box(x) { gc(); return {x}; }
        function work(n) {
            "use strict";
            // Keep a local so the single-expression parameter plan cannot bypass the window.
            let input = n;
            return sum(box(input), box(2), sum(box(3), box(4), 5));
        }
        function rec(n) { return n < 2 ? n : rec(n - 1) + rec(n - 2); }
        let saved = rec, first = rec(6), calls = 0;
        rec = n => { calls++; return n + 1; };
        work(1) === 15 && first === 8 && saved(3) === 5 && calls === 2;
    )JS", "call-scratch.js");
}

TEST(JsInterpreter, LoopLabelsFinallyAndIteratorClose) {
    js_test_true_across_tiers(R"JS(
        let log = "", saved = [], read;
        function* items(n) { try { yield n; yield n+1; } finally { log += "c"; } }
        outer: for (let i=0, keep=()=>i; i<3; i++) {
            read = keep;
            for (let v of items(i)) {
                try { saved.push(()=>i+v); if (i<2) continue outer; break outer; }
                finally { log += "f"; }
            }
        }
        let count = 0;
        do { if (++count < 3) continue; } while (count < 3);
        gc();
        count === 3 && log === "fcfcfc" && read() === 0 && saved.map(f=>f()).join() === "0,2,4";
    )JS", "loop-close.js");
}

TEST(JsInterpreter, SuspendedDeclarationsRetainParametersAndCatchCells) {
    js_test_true_across_tiers(R"JS(
        let events = "";
        function* values(a = (events += "d", 2), read = ()=>a) {
            function total() { return read() + b; }
            let b = 3;
            try { yield total(); } catch (e) {
                let saved = ()=>e;
                e += 1;
                yield saved;
                gc();
                return total()+saved();
            } finally { events += "f"; }
        }
        async function run(a = 1, read = ()=>a) {
            let g = values();
            if (events !== "d") return false;
            gc();
            let first = g.next().value, saved = g.throw(6).value;
            await Promise.resolve(0);
            gc();
            let result = g.next();
            return first === 5 && saved() === 7 && result.done && result.value === 12 &&
                read() === 1 && events === "df";
        }
        run();
    )JS", "suspended-cells.js", true);
}

TEST(JsInterpreter, SharedPrimitiveAndDescriptorSemantics) {
    const char* sources[] = {
        R"JS(let p=Proxy.revocable([],{});p.revoke();
             let failed=false;try{JSON.stringify(p.proxy)}catch(e){failed=e instanceof TypeError}
             failed && Array.isArray(Array.prototype) && JSON.stringify(Array.prototype)==='[]' &&
             JSON.stringify(new Proxy([1],{}))==='[1]';)JS",
        "let space=' '.repeat(300); parseFloat(space+'+1.25e-')===1.25 && "
        "parseInt(space+'-0xff',0)===-255 && 1/parseInt('-0',10)===-Infinity;",
        R"JS(Number('\uFEFF0x20000000000003\u2003')===9007199254740996 &&
             Number.isNaN(Number('3\u00004')) && Number.isNaN(Number('-0x4')) &&
             Number('+Infinity')===Infinity && Number('  ')===0 && parseFloat('-.4x')===-0.4;)JS",
        "!undefined && !null && !false && !NaN && !0 && !-0 && !0n && !'' && !!'0' && !!1n;",
        "let log='';let caught=false;try{parseInt({toString(){log+='s';return ''}},"
        "{valueOf(){log+='r';throw 7}})}catch(e){caught=e===7}caught && log==='sr';",
        "eval(\"parseInt(' '.repeat(260)+'42')===42 && 1/parseFloat('-0')===-Infinity\");",
        "let seen=0;let d={get value(){return ++seen}};let o={};"
        "Object.defineProperty(o,'x',d);let a=new Uint8Array(1);Object.defineProperty(a,'0',d);"
        "let p=new Proxy({},{defineProperty(t,k,v){return v.value===3}});"
        "Reflect.defineProperty(p,'k',d)&&seen===3&&o.x===1&&a[0]===2;",
        R"JS(let log='';let o={get [Symbol.search](){log+='g';return function(x){log+=x;return 7}}};
             's'.search(o)===7 && log==='gs' && 'a😀'.match(/(?:)/gu).length===3;)JS",
        R"JS(let order='';let s='x\ud800y'.replace(/./g,(s,i)=>{order+=i;return s});
             order==='012' && s.length===3 && s.charCodeAt(1)===55296 && '😀z'.search(/z/)===2;)JS",
        "let a=new Uint8Array(1);a['1e-7']=5;a['-0']=4;a['01']=3;"
        "a[0]===0&&a['1e-7']===undefined&&a['01']===3;",
    };
    for (const char* source : sources) js_test_true_across_tiers(source, "shared-primitives.js");
}

TEST(JsInterpreter, EvalContextUsesBoundFactsAcrossBackends) {
    const char* sources[] = {
        "class C { value=eval('({arguments:42}).arguments'); } new C().value===42;",
        "class C { value=eval('(function(){return arguments[0]})(42)'); } new C().value===42;",
        "class C { value=eval('/arguments/.source'); } new C().value==='arguments';",
        "class C { value=(0,eval)('({arguments:42}).arguments'); } new C().value===42;",
        "class C { value=eval('argum\\\\u0065nts'); }"
        "let caught=false;try{new C()}catch(e){caught=e instanceof SyntaxError}caught;",
        "class C { value=eval('`${arguments}`'); }"
        "let caught=false;try{new C()}catch(e){caught=e instanceof SyntaxError}caught;",
        "let touched=false,caught=false;try{eval('touched=true;new.target')}"
        "catch(e){caught=e instanceof SyntaxError}caught&&!touched;",
        "function C(){this.value=eval('new.target')}new C().value===C;",
        "class B { constructor(){this.value=42} }"
        "class C extends B { constructor(){eval('super()')} }new C().value===42;"
    };
    for (const char* source : sources) js_test_true_across_tiers(source, "eval-context-facts.js");
}

TEST(JsInterpreter, DirectEvalRetainsLiveCellsWithoutProjectionJournals) {
    const char source[] =
        "let value=100;function make(value){const fixed=7;"
        "eval('var added=2');let read=eval('()=>value+added');"
        "eval('value+=3;added+=4');"
        "let rejected=false;try{eval('fixed++')}catch(e){rejected=e instanceof TypeError}"
        "if(!rejected||eval('fixed')!==7)throw 1;return read}"
        "let read=make(33);gc();read()===42&&value===100&&typeof added==='undefined';";
    js_test_true_across_tiers(source, "eval-live-cells.js");
}

TEST(JsInterpreter, EscapedNumericReceiversOwnTheirScalarHomes) {
    const char source[] =
        "let make=Function('\"use strict\";return ()=>this');let saved=[];"
        "for(let i=0;i<32;i++)saved.push(make.call(i/7));"
        "let zero=make.call(-0),tiny=make.call(5e-324);"
        "function capture(x){return()=>x}let captured=capture(1e-323);"
        "gc();let ok=Object.is(zero(),-0)&&tiny()===5e-324&&captured()===1e-323;"
        "for(let i=0;i<32;i++)ok=ok&&saved[i]()===i/7;"
        "function strict(){'use strict';return eval('()=>this')}"
        "let a=strict.call(1/3),b=strict.call(2/3);gc();ok&&a()===1/3&&b()===2/3;";
    for (const char* backend : js_test_execution_modes()) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        Item result = transpile_js_to_mir(&runtime, source, "escaped-numeric-this.js", NULL);
        EXPECT_EQ(result.item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, CallerResultHomeRetiresCalleeNumberTemporaries) {
    for (const char* backend : js_test_execution_modes()) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        {
            RootFrame roots(1);
            Rooted<Item> function(roots, transpile_js_to_mir(&runtime,
                "function churn(n){let value=5e-324;"
                "for(let i=0;i<n;i++)value=value+5e-324;return value}churn;",
                "callee-number-temporaries.js", NULL));
            ASSERT_EQ(get_type_id(function.get()), LMD_TYPE_FUNC);
            Item argument = flt2it(32.0);
            for (int call = 0; call < 4; call++) {
                uint64_t result_home = 0;
                LambdaSideStackSnapshot before = lambda_side_stack_snapshot();
                Item result = js_call_function_into(function.get(),
                    make_js_undefined(), &argument, 1, &result_home);
                EXPECT_FALSE(item_is_error(result));
                EXPECT_DOUBLE_EQ(result.get_double(), 33 * 5e-324);
                EXPECT_EQ(lambda_side_stack_snapshot().number_top, before.number_top);
                heap_gc_collect();
                EXPECT_DOUBLE_EQ(result.get_double(), 33 * 5e-324);
            }
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, AutoMvpPromotionsPreserveRealmBindingsAndCallableIdentity) {
    const char* sources[] = {
        "var counter=1;function f(n){counter+=n;return counter}"
        "if(f(1)!==2||f(2)!==4||globalThis.counter!==4)throw 1;"
        "globalThis.counter=8;if(f(1)!==9||counter!==9)throw 2;f;",
        "function f(x){return x.foo.bar}let errors=0;"
        "for(let i=0;i<3;i++){try{f(null)}catch(e){"
        "if(!(e instanceof TypeError)||e.name!=='TypeError'||e.constructor!==TypeError)throw 1;errors++;}}"
        "if(errors!==3)throw 2;f;",
        // promoted getters may collect between scalar reads or throw an existing object.
        "let marker={tag:1};let fail=false;"
        "function f(o){let tiny=o.tiny;let value=o.value;return tiny+value}"
        "let o={get tiny(){return 5e-324},get value(){gc();if(fail)throw marker;return 1e-323}};"
        "if(f(o)!==1.5e-323||f(o)!==1.5e-323)throw 1;"
        "fail=true;let caught;try{f(o)}catch(e){caught=e}if(caught!==marker)throw 2;f;",
        "function f(){return [Math.max,{method:Math.max}]}let a=f(),b=f();"
        "if(a[0]!==b[0]||b[0]!==Math.max||b[1].method!==Math.max||b.indexOf(Math.max)!==0)throw 1;f;",
        "function f(){return Math.max}let a=f(),b=f();if(a!==b||b!==Math.max)throw 1;f;",
        "function f(n){return {value:n}}let a=f(1),b=f(2);"
        "Object.freeze(b);let descriptor=Object.getOwnPropertyDescriptor(b,'value');"
        "if(descriptor.value!==2||descriptor.writable||Object.keys(b).join(',')!=='value'||!Object.isFrozen(b))throw 1;"
        "b.value=9;if(b.value!==2)throw 2;gc();f;",
        "var f=function named(n){return n?named:named(1)};"
        "if(f(1)!==f||f(0)!==f)throw 1;gc();if(f(1)!==f)throw 2;f;",
        "let ap=Array.prototype;let op=Object.prototype;let seen=0;"
        "function f(n){seen+=n;return [seen,{n:n}]}"
        "let a=f(1),b=f(2);gc();let c=f(3);"
        "if(seen!==6||c[0]!==6||Object.getPrototypeOf(b)!==ap||"
        "Object.getPrototypeOf(b[1])!==op||!(b instanceof Array))throw 1;"
        "Array.prototype.extra=19;if(c.extra!==19)throw 2;f;",
        "let original=globalThis;let numberPrototype=Number.prototype;"
        "Number.prototype.extra=function(){return 23};"
        "function f(n){return n.extra()}"
        "if(f(1)!==23||f(2)!==23||globalThis!==original||Number.prototype!==numberPrototype)throw 1;"
        "gc();if(f(3)!==23)throw 2;f;",
        "function f(v){this.value=v}let prototype=f.prototype;f.call({},0);f.call({},1);"
        "new f(1);let b=new f(2);gc();let c=new f(3);"
        "if(b.value!==2||c.value!==3||Object.getPrototypeOf(b)!==prototype||!(c instanceof f))throw 1;f;"
    };
    for (const char* source : sources) {
        SCOPED_TRACE(source);
        Runtime runtime = {};
        runtime_init(&runtime);
        ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
        ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);
        Item value = transpile_js_to_mir(&runtime, source, "p2-mvp-realm.js", NULL);
        unsetenv("JS_FUNC_JIT_THRESHOLD"); unsetenv("JS_EXEC_BACKEND");
        EXPECT_FALSE(item_is_error(value));
        EXPECT_EQ(get_type_id(value), LMD_TYPE_FUNC);
        if (get_type_id(value) == LMD_TYPE_FUNC) {
            auto* function = (JsFunction*)value.function;
            EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);
            Item compiled = function->code->compiled_body;
            EXPECT_EQ(get_type_id(compiled), LMD_TYPE_FUNC);
            if (get_type_id(compiled) == LMD_TYPE_FUNC)
                EXPECT_TRUE(function_has_abi(compiled.function, FN_ENTRY_ABI_MVP_LMD));
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, AutoMvpDenseLoopsObserveNativeArrayDescriptors) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 2;
    runtime.js_promotion_backedge_threshold = 10000;
    // native descriptor storage must stay authoritative after the loop promotes.
    const char source[] = R"JS(
        let hits = 0, shouldThrow = false;
        const marker = new Error('getter marker');
        let array = [1, 2];
        Object.defineProperty(array, '1', {
            get() { hits++; if (shouldThrow) throw marker; return 3; },
            configurable: true
        });
        function compare(a, b, start, end) {
            let total = 0;
            for (let index = start; index < end; index++) {
                total++;
                if (a[index] === b[index]) total += 10;
            }
            return total;
        }
        for (let call = 0; call < 8; call++)
            if (compare(array, [1, 3], 0, 2) !== 22) throw 'dense getter';
        if (hits !== 8) throw 'getter count';
        gc();
        shouldThrow = true;
        let caught = false;
        try { compare(array, [1, 3], 0, 2); }
        catch (error) { caught = error === marker; }
        if (!caught || hits !== 9) throw 'getter completion';
        Object.defineProperty(array, '1', {value: 4, writable: true});
        if (compare(array, [1, 4], 0, 2) !== 22 || hits !== 9)
            throw 'converted data';
        Object.defineProperty(array, '1', {get: undefined});
        if (compare(array, [1, undefined], 0, 2) !== 22 || hits !== 9)
            throw 'undefined getter';
        let sparse = [];
        sparse[20000] = 7;
        Object.defineProperty(sparse, '20000', {
            get() { hits++; return 9; }, configurable: true
        });
        let peer = [];
        peer[20000] = 9;
        if (compare(sparse, peer, 20000, 20001) !== 11 || hits !== 10)
            throw 'sparse getter';
        compare;
    )JS";
    Item value = transpile_js_to_mir(&runtime, source, "p2-native-array-descriptor.js", NULL);
    EXPECT_FALSE(item_is_error(value));
    EXPECT_EQ(get_type_id(value), LMD_TYPE_FUNC);
    if (get_type_id(value) == LMD_TYPE_FUNC) {
        auto* function = (JsFunction*)value.function;
        EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_COMPILED);
        Item compiled = function->code->compiled_body;
        EXPECT_EQ(get_type_id(compiled), LMD_TYPE_FUNC);
        if (get_type_id(compiled) == LMD_TYPE_FUNC)
            EXPECT_TRUE(function_has_abi(compiled.function, FN_ENTRY_ABI_MVP_LMD));
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoMvpPromotedDefinitionsShareOneNativeRealm) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "2", 1), 0);
    // first promotion occurs inside an async activation; the next turn must find its realm.
    Item value = transpile_js_to_mir(&runtime,
        "function f(){return Math.max}function g(){return Math.min}"
        "var completed=[];"
        "async function warm(){f();g();f();g();gc();await 0;}"
        "warm().then(async function(){"
        "if(f()!==Math.max||g()!==Math.min)throw 1;completed.push(true);});"
        "[f,g,completed];",
        "p2-mvp-shared-realm.js", NULL);
    unsetenv("JS_FUNC_JIT_THRESHOLD"); unsetenv("JS_EXEC_BACKEND");
    ASSERT_EQ(get_type_id(value), LMD_TYPE_ARRAY);
    ASSERT_EQ(value.array->length, 3);
    Item completed = value.array->items[2];
    ASSERT_EQ(get_type_id(completed), LMD_TYPE_ARRAY);
    ASSERT_EQ(completed.array->length, 1);
    EXPECT_EQ(completed.array->items[0].item, ITEM_TRUE);
    for (int i = 0; i < 2; i++) {
        Item function = value.array->items[i];
        ASSERT_EQ(get_type_id(function), LMD_TYPE_FUNC);
        auto* code = ((JsFunction*)function.function)->code;
        EXPECT_EQ(code->p2_promotion.state, FN_PROMOTION_COMPILED);
        EXPECT_EQ(get_type_id(code->compiled_body), LMD_TYPE_FUNC);
        if (get_type_id(code->compiled_body) == LMD_TYPE_FUNC)
            EXPECT_TRUE(function_has_abi(code->compiled_body.function, FN_ENTRY_ABI_MVP_LMD));
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoMvpLoopHandoffKeepsLiveBindingsAndReceiver) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("JS_FUNC_JIT_THRESHOLD", "100000", 1), 0);
    ASSERT_EQ(setenv("JS_LOOP_JIT_THRESHOLD", "2", 1), 0);
    const char* source = "function f(n){let total=this.seed;for(let i=0;i<n;i++){total+=i}return total}"
        "let o={seed:7,f:f};if(o.f(10)!==52)throw 1;gc();if(o.f(4)!==13)throw 2;f;";
    Item value = transpile_js_to_mir(&runtime, source, "p2-mvp-loop.js", NULL);
    unsetenv("JS_LOOP_JIT_THRESHOLD"); unsetenv("JS_FUNC_JIT_THRESHOLD"); unsetenv("JS_EXEC_BACKEND");
    EXPECT_FALSE(item_is_error(value));
    EXPECT_EQ(get_type_id(value), LMD_TYPE_FUNC);
    if (get_type_id(value) == LMD_TYPE_FUNC) {
        auto* function = (JsFunction*)value.function;
        EXPECT_EQ(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_READY);
        EXPECT_TRUE(function->code->p2_promotion.loop_entered);
        Item compiled = function->code->compiled_loop_body;
        EXPECT_EQ(get_type_id(compiled), LMD_TYPE_FUNC);
        if (get_type_id(compiled) == LMD_TYPE_FUNC)
            EXPECT_TRUE(function_has_abi(compiled.function, FN_ENTRY_ABI_MVP_LMD));
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleLoopHandoffKeepsShadowedHeadAndLiveModuleBindings) {
    for (const char* backend : {"auto", "ast"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 100000;
        runtime.js_promotion_backedge_threshold = 10000;
        const char source[] = R"JS(
            export let offset = 1;
            function update() { offset = 2; gc(); }
            export function work(index, buffer, callback) {
                let sum = this.seed;
                for (let index = 0; index < 20020; index++) {
                    if (index === 10001) callback();
                    sum += index + offset;
                    buffer[index & 3] = sum;
                }
                return sum + index;
            }
            export const result = work.call({seed: 0.25}, 7,
                new Float64Array(4), update);
        )JS";
        Item ns = js_interp_execute_es_module_source(&runtime, source,
            sizeof(source) - 1, "test/js/interp_esm/loop-live-module.mjs", NULL);
        ASSERT_FALSE(item_is_error(ns));
        EXPECT_DOUBLE_EQ(js_get_key_cstr(ns, "result").get_double(), 200420236.25);
        EXPECT_DOUBLE_EQ(js_get_key_cstr(ns, "offset").get_double(), 2);
        Item work = js_get_key_cstr(ns, "work");
        ASSERT_EQ(get_type_id(work), LMD_TYPE_FUNC);
        auto* function = (JsFunction*)work.function;
        EXPECT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_AST);
        EXPECT_EQ(function->code->p2_promotion.loop_entered, !strcmp(backend, "auto"));
        EXPECT_EQ(function->code->p2_promotion.loop_state == FN_LOOP_HANDOFF_READY,
            !strcmp(backend, "auto"));
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, ModuleLoopHandoffGuardsPrimitiveFactsBeforeAnyCoercion) {
    for (const char* backend : {"auto", "ast"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 100000;
        runtime.js_promotion_backedge_threshold = 4;
        const char source[] = R"JS(
            export function append(value,n) {
                for(let i=0;i<n;i++) value+=1;
                return value;
            }
            if(append(10,8)!==18) throw 'numeric continuation';
            const object={valueOf(){throw 'unexpected coercion'}};
            if(append(object,0)!==object) throw 'zero-loop identity';
            if(append('x',2)!=='x11') throw 'changed input kind';
            if(append(1n,0)!==1n) throw 'bigint identity';
            const marker=Symbol();
            if(append(marker,0)!==marker) throw 'symbol identity';
            export const ok=true;
        )JS";
        Item ns = js_interp_execute_es_module_source(&runtime, source,
            sizeof(source)-1, "test/js/interp_esm/loop-kind-guards.mjs", NULL);
        ASSERT_FALSE(item_is_error(ns));
        EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
        auto* function = (JsFunction*)js_get_key_cstr(ns, "append").function;
        ASSERT_NE(function, nullptr);
        EXPECT_EQ(function->code->p2_promotion.loop_entered, !strcmp(backend, "auto"));
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, ModuleLoopHandoffTypedStoresKeepCoercionAndProxyKeys) {
    for (const char* backend : {"auto", "ast"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_promotion_policy_resolved = true;
        runtime.js_promotion_auto = !strcmp(backend, "auto");
        runtime.js_promotion_call_threshold = 100000;
        runtime.js_promotion_backedge_threshold = 4;
        const char source[] = R"JS(
            export function store(owner,key,value) {
                for(let i=0;i<6;i++) owner[key]=value;
                return owner[key];
            }
            let conversions=0;
            const value={valueOf(){conversions++;gc();return 4294967297}};
            const typed=new Uint32Array(2);
            if(store(typed,-0,value)!==1) throw 'compiled indexed read';
            if(typed[0]!==1 || conversions!==6) throw 'negative zero or coercion';
            for(const key of [NaN,Infinity,-1,0.5]) store(typed,key,value);
            if(conversions!==30 || typed[0]!==1 || typed[1]!==0) throw 'invalid index coercion';
            const buffer=new ArrayBuffer(8), detached=new Uint32Array(buffer);
            const detach={valueOf(){buffer.transfer();gc();return 9}};
            let threw=false;
            try { store(detached,0,detach); } catch(error) { threw=error instanceof TypeError; }
            if(!threw || detached.length!==0) throw 'detachment after coercion';
            let traps=0;
            const proxy=new Proxy({}, {set(target,key,input,receiver){
                if(key!=='0' || input!==value || receiver!==proxy) throw 'proxy arguments';
                traps++;return true;
            }});
            store(proxy,-0,value);
            if(traps!==6 || conversions!==30) throw 'proxy conversion';
            const frozen=Object.freeze({0:1});
            threw=false;
            try { store(frozen,0,2); } catch(error) { threw=error instanceof TypeError; }
            if(!threw || frozen[0]!==1) throw 'strict store completion';
            export const ok=true;
        )JS";
        Item ns = js_interp_execute_es_module_source(&runtime, source,
            sizeof(source)-1, "test/js/interp_esm/loop-typed-stores.mjs", NULL);
        ASSERT_FALSE(item_is_error(ns));
        EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
        auto* function = (JsFunction*)js_get_key_cstr(ns, "store").function;
        ASSERT_NE(function, nullptr);
        EXPECT_EQ(function->code->p2_promotion.loop_entered, !strcmp(backend, "auto"));
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, ModuleLoopHandoffRejectsCapturesImportsMethodsAndConstWrites) {
    JsExecutionBackendScope selected("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 100000;
    runtime.js_promotion_backedge_threshold = 4;
    const char source[] = R"JS(
        import {counter} from './dep.mjs';
        export function imported(n) {
            for (let i=0; i<n; i++) if (counter < 0) throw 1;
            return n;
        }
        export function nested(n) {
            function step() { return 1; }
            let sum=0; for (let i=0; i<n; i++) sum+=step(); return sum;
        }
        export function switched(n) {
            let sum=0;
            for(let i=0;i<n;i++) switch(i&1) {case 0:sum++;break;default:sum+=2;}
            return sum;
        }
        export const captured = (() => {
            let value=1;
            return function(n) { let sum=0; for(let i=0;i<n;i++)sum+=value; return sum; };
        })();
        class Box { run(n) { let sum=0; for(let i=0;i<n;i++)sum++; return sum; } }
        export const method=Box.prototype.run;
        export function constant(n) {
            const saved=1;
            for(let i=0;i<n;i++) if(i===6)saved++;
            return saved;
        }
        let failed=false;
        try { constant(8); } catch(error) { failed=error instanceof TypeError; }
        export const ok=failed && imported(8)===8 && nested(8)===8 &&
            captured(8)===8 && method(8)===8 && switched(8)===12;
    )JS";
    Item ns = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/loop-exclusions.mjs", NULL);
    ASSERT_FALSE(item_is_error(ns));
    EXPECT_EQ(js_get_key_cstr(ns, "ok").item, ITEM_TRUE);
    for (const char* name : {"imported", "nested", "switched", "captured", "method", "constant"}) {
        Item value = js_get_key_cstr(ns, name);
        ASSERT_EQ(get_type_id(value), LMD_TYPE_FUNC);
        auto* function = (JsFunction*)value.function;
        EXPECT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_AST) << name;
        EXPECT_FALSE(function->code->p2_promotion.loop_entered) << name;
        EXPECT_NE(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_READY) << name;
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AutoDynamicClassicScriptRetainsLexicalsWithoutPromotion) {
    JsExecutionBackendScope backend("auto");
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_promotion_policy_resolved = true;
    runtime.js_promotion_auto = true;
    runtime.js_promotion_call_threshold = 1;
    runtime.js_promotion_backedge_threshold = 1;
    const char source[] = "let dynamicLexical=41;function dynamicFunction(){let sum=0;"
        "for(let i=0;i<8;i++)sum+=i;return sum;}"
        "dynamicFunction();dynamicFunction();dynamicFunction;";
    Item value = js_interp_execute_source(&runtime, source, sizeof(source)-1, "<dynamic-classic>", NULL, true);
    ASSERT_EQ(get_type_id(value), LMD_TYPE_FUNC);
    auto* function = (JsFunction*)value.function;
    ASSERT_EQ(js_fn_body_kind(function), JS_FUNCTION_BODY_AST);
    ASSERT_TRUE(js_fn_ast_script(function)->dynamic_source);
    EXPECT_EQ(function->code->p2_promotion.state, FN_PROMOTION_PINNED_INTERP);
    EXPECT_EQ(function->code->p2_promotion.loop_state, FN_LOOP_HANDOFF_PINNED);
    const char followup[] = "dynamicLexical+dynamicFunction();";
    Item result = js_interp_execute_source(&runtime, followup, sizeof(followup)-1, "dynamic-followup.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_DOUBLE_EQ(it2d(result), 69);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ReusesCommonAstCacheAcrossFreshRuntimes) {
    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);

    const char source[] = "var answer = 21 * 2; answer;";
    Runtime first_runtime = {};
    runtime_init(&first_runtime);
    Item first = transpile_js_to_mir(&first_runtime, source,
        "<common-ast-cache>", NULL);
    ASSERT_FALSE(item_is_error(first));
    EXPECT_EQ(first.item, flt2it(42.0).item);
    ASSERT_NE(first_runtime.scripts, nullptr);
    JsScript* first_template = (JsScript*)first_runtime.scripts->data[0];
    ASSERT_TRUE(first_template->cache_owned_template);
    ASSERT_NE(first_template->cache_compilation_unit_id, 0u);
    runtime_cleanup(&first_runtime);

    Runtime second_runtime = {};
    runtime_init(&second_runtime);
    Item second = transpile_js_to_mir(&second_runtime, source,
        "<common-ast-cache>", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(second));
    EXPECT_EQ(second.item, flt2it(42.0).item);
    ASSERT_NE(second_runtime.scripts, nullptr);
    JsScript* second_instance = (JsScript*)second_runtime.scripts->data[0];
    EXPECT_EQ(second_instance->cache_template, (Script*)first_template);
    EXPECT_EQ(second_instance->cache_compilation_unit_id,
        first_template->cache_compilation_unit_id);
    uint32_t dense_module_id = UINT32_MAX;
    EXPECT_TRUE(runtime_module_state_id_for_unit(&second_runtime,
        second_instance->cache_compilation_unit_id, &dense_module_id));
    EXPECT_EQ(dense_module_id, second_instance->module_state_id);
    runtime_cleanup(&second_runtime);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    EXPECT_EQ(after.ast_builds, before.ast_builds + 1);
    EXPECT_EQ(after.ast_hits, before.ast_hits + 1);
    EXPECT_EQ(after.module_hits, before.module_hits + 1);
}

TEST(JsInterpreter, AutoPrebuildsStaticImportClosureAsAst) {
    ASSERT_EQ(file_ensure_dir("temp"), 0);
    static int prebuild_generation = 0;
    int generation = ++prebuild_generation;
    char root_path[128];
    char left_path[128];
    char right_path[128];
    char root_source[512];
    snprintf(root_path, sizeof(root_path),
        "temp/js-ast-prebuild-root-%d.mjs", generation);
    snprintf(left_path, sizeof(left_path),
        "temp/js-ast-prebuild-left-%d.mjs", generation);
    snprintf(right_path, sizeof(right_path),
        "temp/js-ast-prebuild-right-%d.mjs", generation);
    snprintf(root_source, sizeof(root_source),
        "import { left } from \"./js-ast-prebuild-left-%d.mjs\";\n"
        "import { right } from \"./js-ast-prebuild-right-%d.mjs\";\n"
        "export const answer = left + right;\n", generation, generation);
    const char left_source[] = "export const left = 19;\n";
    const char right_source[] = "export const right = 23;\n";
    ASSERT_EQ(write_binary_file(root_path, root_source, strlen(root_source)), 0);
    ASSERT_EQ(write_binary_file(left_path, left_source, sizeof(left_source) - 1), 0);
    ASSERT_EQ(write_binary_file(right_path, right_source, sizeof(right_source) - 1), 0);

    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "auto", 1), 0);
    ASSERT_EQ(setenv("LAMBDA_MODULE_AST_THREADS", "2", 1), 0);

    Runtime runtime = {};
    runtime_init(&runtime);
    Item namespace_obj = load_js_module(&runtime, root_path);

    ASSERT_EQ(unsetenv("LAMBDA_MODULE_AST_THREADS"), 0);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_get_key_default(namespace_obj, js_make_string("answer")).item,
        flt2it(42.0).item);
    runtime_cleanup(&runtime);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    EXPECT_GE(after.ast_builds, before.ast_builds + 2);
    EXPECT_GE(after.ast_hits, before.ast_hits + 2);
    EXPECT_EQ(after.mir_builds, before.mir_builds);
}

TEST(RuntimePrebuild, CleansWorkerModuleRegistry) {
    Runtime worker = {};
    runtime_init(&worker);
    module_register_for_runtime(&worker, "temp/prebuild-worker-cleanup.ls",
        "lambda", ItemNull, NULL);
    ASSERT_NE(module_registry_first_for_runtime(&worker), nullptr);

    runtime_cleanup_ast_prebuild_worker(&worker);

    EXPECT_EQ(module_registry_first_for_runtime(&worker), nullptr);
    EXPECT_EQ(worker.scripts, nullptr);
    EXPECT_EQ(worker.loaded_script_index, nullptr);
}

TEST(JsJubeRuntime, DropsPrototypeRootsAcrossFreshRuntimes) {
    const char source[] = "hostobjDemo.create(40).bump(2);";

    Runtime first_runtime = {};
    runtime_init(&first_runtime);
    Item first = js_interp_execute_source(&first_runtime, source, sizeof(source) - 1,
        "jube-prototype-first.js", NULL);
    ASSERT_FALSE(item_is_error(first));
    runtime_cleanup(&first_runtime);

    Runtime second_runtime = {};
    runtime_init(&second_runtime);
    Item second = js_interp_execute_source(&second_runtime, source, sizeof(source) - 1,
        "jube-prototype-second.js", NULL);
    ASSERT_FALSE(item_is_error(second));
    runtime_cleanup(&second_runtime);
}

struct JsCommonAstBuildWaiter {
    const char* source;
    size_t source_length;
    const char* reference;
    InputScriptBuildScope build;
};

static void* js_common_ast_build_waiter_main(void* opaque) {
    JsCommonAstBuildWaiter* waiter = (JsCommonAstBuildWaiter*)opaque;
    (void)js_common_ast_cache_begin_build(&waiter->build, waiter->source,
        waiter->source_length, waiter->reference, false, false, false);
    return NULL;
}

TEST(JsInterpreter, SingleFlightsCommonAstTemplateBuild) {
    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);

    static int cache_generation = 0;
    char reference[64];
    snprintf(reference, sizeof(reference), "<js-common-ast-claim-%d>",
        ++cache_generation);
    const char source[] = "var answer = 21 * 2; answer;";

    InputScriptBuildScope owner = {};
    ASSERT_EQ(js_common_ast_cache_begin_build(&owner, source,
        sizeof(source) - 1, reference, false, false, false), INPUT_SCRIPT_BUILD_OWNER);
    EXPECT_EQ(owner.kind, INPUT_SCRIPT_BUILD_AST);

    JsCommonAstBuildWaiter waiter = {source, sizeof(source) - 1, reference, {}};
    pthread_t worker = {};
    ASSERT_EQ(pthread_create(&worker, NULL, js_common_ast_build_waiter_main,
        &waiter), 0);

    bool wait_observed = false;
    for (int attempt = 0; attempt < 100000; attempt++) {
        InputScriptCacheStats current = {};
        input_script_cache_get_stats(cache, &current);
        if (current.single_flight_waits > before.single_flight_waits) {
            wait_observed = true;
            break;
        }
        sched_yield();
    }

    Runtime runtime = {};
    runtime_init(&runtime);
    bool published = false;
    JsTranspiler* transpiler = js_transpiler_create(&runtime);
    if (!transpiler || !js_transpiler_parse_c(transpiler, source,
            sizeof(source) - 1, JS_PARSE_AUTO) || !transpiler->ast_root ||
            transpiler->has_errors) {
        ADD_FAILURE() << "failed to build common JS AST template";
        js_transpiler_destroy(transpiler);
    } else {
        JsScript* script = js_script_adopt_transpiler(transpiler, &runtime,
            reference);
        published = script && js_common_ast_cache_admit(&runtime, script, source,
            sizeof(source) - 1, reference, false, false, false);
        if (!published && script) {
            runtime_free_script(&runtime, (Script*)script, true);
        }
    }
    js_common_ast_cache_complete_build(&owner, published, false);
    ASSERT_EQ(pthread_join(worker, NULL), 0);
    EXPECT_TRUE(wait_observed);
    EXPECT_TRUE(published);
    EXPECT_EQ(waiter.build.state, INPUT_SCRIPT_BUILD_READY);
    EXPECT_EQ(waiter.build.kind, INPUT_SCRIPT_BUILD_AST);
    js_common_ast_cache_complete_build(&waiter.build, false, false);
    runtime_cleanup(&runtime);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    EXPECT_EQ(after.ast_builds, before.ast_builds + 1);
    EXPECT_GE(after.single_flight_waits, before.single_flight_waits + 1);
}

struct JsModuleMirBuildWaiter {
    const char* source;
    size_t source_length;
    const char* reference;
    InputScriptBuildScope build;
};

static void* js_module_mir_build_waiter_main(void* opaque) {
    JsModuleMirBuildWaiter* waiter = (JsModuleMirBuildWaiter*)opaque;
    (void)js_module_mir_cache_begin_build(waiter->source,
        waiter->source_length, waiter->reference, &waiter->build);
    return NULL;
}

TEST(JsInterpreter, SingleFlightsClosedModuleMirBuild) {
    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);

    static int cache_generation = 0;
    char reference[64];
    snprintf(reference, sizeof(reference), "<js-module-mir-claim-%d>",
        ++cache_generation);
    const char source[] = "export const answer = 42;";

    InputScriptBuildScope owner = {};
    ASSERT_EQ(js_module_mir_cache_begin_build(source, sizeof(source) - 1,
        reference, &owner), INPUT_SCRIPT_BUILD_OWNER);
    EXPECT_EQ(owner.kind, INPUT_SCRIPT_BUILD_MIR);

    JsModuleMirBuildWaiter waiter = {source,
        sizeof(source) - 1, reference, {}};
    pthread_t worker = {};
    int create_result = pthread_create(&worker, NULL,
        js_module_mir_build_waiter_main, &waiter);
    if (create_result != 0) {
        js_module_mir_cache_complete_build(&owner, false, false);
        ADD_FAILURE() << "failed to create module MIR claim waiter";
        return;
    }

    bool wait_observed = false;
    for (int attempt = 0; attempt < 100000; attempt++) {
        InputScriptCacheStats current = {};
        input_script_cache_get_stats(cache, &current);
        if (current.single_flight_waits > before.single_flight_waits) {
            wait_observed = true;
            break;
        }
        sched_yield();
    }

    // The cache adapter is opaque: exercise its claim/ownership handoff with
    // a real empty MIR context while the execution semantics stay covered by
    // ReusesClosedModuleMirArtifactAcrossFreshRuntimes.
    JsModuleMirArtifact* compiled = (JsModuleMirArtifact*)mem_calloc(1,
        sizeof(JsModuleMirArtifact), MEM_CAT_JS_RUNTIME);
    if (!compiled) {
        js_module_mir_cache_complete_build(&owner, false, false);
        ASSERT_EQ(pthread_join(worker, NULL), 0);
        js_module_mir_cache_complete_build(&waiter.build, false, false);
        ADD_FAILURE() << "failed to allocate module MIR artifact";
        return;
    }
    compiled->image.mir_ctx = MIR_init();
    compiled->image.entry_func = (void*)js_test_callable_target;
    compiled->image.owns_compiled_state = true;
    if (!compiled->image.mir_ctx) {
        js_module_mir_artifact_destroy(compiled);
        js_module_mir_cache_complete_build(&owner, false, false);
        ASSERT_EQ(pthread_join(worker, NULL), 0);
        js_module_mir_cache_complete_build(&waiter.build, false, false);
        ADD_FAILURE() << "failed to initialize module MIR context";
        return;
    }

    InputCacheScope* scope = NULL;
    bool published = js_module_mir_cache_adopt_build(&owner, compiled, &scope) != NULL;
    if (!published) js_module_mir_artifact_destroy(compiled);
    js_module_mir_cache_complete_build(&owner, published, false);
    if (scope) input_script_cache_close_scope(scope);
    ASSERT_EQ(pthread_join(worker, NULL), 0);
    EXPECT_TRUE(wait_observed);
    EXPECT_TRUE(published);
    EXPECT_EQ(waiter.build.state, INPUT_SCRIPT_BUILD_READY);
    js_module_mir_cache_complete_build(&waiter.build, false, false);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    EXPECT_EQ(after.mir_builds, before.mir_builds + 1);
    EXPECT_GE(after.single_flight_waits, before.single_flight_waits + 1);
}

TEST(JsInterpreter, ReusesClosedModuleMirArtifactAcrossFreshRuntimes) {
    JsExecutionBackendScope backend("mir");
    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);

    const char filename[] = "test/js/script_cache/closed_module.mjs";
    Runtime first = {};
    runtime_init(&first);
    Item first_namespace = load_js_module(&first, filename);
    ASSERT_FALSE(item_is_error(first_namespace));
    EXPECT_EQ(js_strict_equal(js_get_key_default(first_namespace, js_make_string("answer")), flt2it(42.0)).item, ITEM_TRUE);
    runtime_cleanup(&first);

    Runtime second = {};
    runtime_init(&second);
    Item second_namespace = load_js_module(&second, filename);
    ASSERT_FALSE(item_is_error(second_namespace));
    EXPECT_EQ(js_strict_equal(js_get_key_default(second_namespace, js_make_string("answer")), flt2it(42.0)).item, ITEM_TRUE);
    runtime_cleanup(&second);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    EXPECT_GE(after.mir_builds, before.mir_builds + 1);
    EXPECT_GE(after.mir_hits, before.mir_hits + 1);
    EXPECT_GE(after.module_hits, before.module_hits + 1);
}

TEST(JsInterpreter, ReusesSynchronousStaticImportModuleMirAcrossFreshRuntimes) {
    JsExecutionBackendScope backend("mir");
    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);

    const char filename[] = "test/js/script_cache/static_import_module.mjs";
    Runtime first = {};
    runtime_init(&first);
    Item first_namespace = load_js_module(&first, filename);
    ASSERT_FALSE(item_is_error(first_namespace));
    EXPECT_EQ(js_strict_equal(js_get_key_default(first_namespace, js_make_string("answer")), flt2it(42.0)).item, ITEM_TRUE);
    runtime_cleanup(&first);

    Runtime second = {};
    runtime_init(&second);
    Item second_namespace = load_js_module(&second, filename);
    ASSERT_FALSE(item_is_error(second_namespace));
    EXPECT_EQ(js_strict_equal(js_get_key_default(second_namespace, js_make_string("answer")), flt2it(42.0)).item, ITEM_TRUE);
    runtime_cleanup(&second);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    // The child and parent compile once, then both enter fresh second-runtime
    // namespaces through their retained immutable images (D8.5.1).
    EXPECT_GE(after.mir_builds, before.mir_builds + 2);
    EXPECT_GE(after.mir_hits, before.mir_hits + 2);
    EXPECT_GE(after.module_hits, before.module_hits + 2);
}

TEST(JsInterpreter, RetiresStaticImportModuleMirConeWhenDependencyChanges) {
    JsExecutionBackendScope backend("mir");
    ASSERT_EQ(file_ensure_dir("temp"), 0);
    static int cache_generation = 0;
    char root_path[128];
    char dependency_path[128];
    char root_source[256];
    int generation = ++cache_generation;
    snprintf(root_path, sizeof(root_path),
        "temp/js-static-cache-root-%d.mjs", generation);
    snprintf(dependency_path, sizeof(dependency_path),
        "temp/js-static-cache-dependency-%d.mjs", generation);
    snprintf(root_source, sizeof(root_source),
        "import { base } from \"./js-static-cache-dependency-%d.mjs\";\n"
        "export const answer = base + 1;\n", generation);
    const char first_dependency[] = "export const base = 41;\n";
    const char second_dependency[] = "export const base = 52;\n";
    ASSERT_EQ(write_binary_file(root_path, root_source, strlen(root_source)), 0);
    ASSERT_EQ(write_binary_file(dependency_path, first_dependency,
        sizeof(first_dependency) - 1), 0);

    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);

    Runtime first = {};
    runtime_init(&first);
    Item first_namespace = load_js_module(&first, root_path);
    ASSERT_FALSE(item_is_error(first_namespace));
    EXPECT_EQ(js_strict_equal(js_get_key_default(first_namespace, js_make_string("answer")), flt2it(42.0)).item, ITEM_TRUE);
    runtime_cleanup(&first);

    // A different source generation must retire the cached importer before
    // the next realm can observe the child namespace (D8.5.1).
    ASSERT_EQ(write_binary_file(dependency_path, second_dependency,
        sizeof(second_dependency) - 1), 0);

    Runtime second = {};
    runtime_init(&second);
    Item second_namespace = load_js_module(&second, root_path);
    ASSERT_FALSE(item_is_error(second_namespace));
    EXPECT_EQ(js_strict_equal(js_get_key_default(second_namespace, js_make_string("answer")), flt2it(53.0)).item, ITEM_TRUE);
    runtime_cleanup(&second);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    EXPECT_GE(after.dependency_invalidations,
        before.dependency_invalidations + 1);
}

TEST(JsInterpreter, ReusesAstTemplatesForClassModuleEvalAndTypeScript) {
    InputScriptCache* cache = input_manager_global_script_cache();
    ASSERT_NE(cache, nullptr);
    InputScriptCacheStats before = {};
    input_script_cache_get_stats(cache, &before);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);

    const char class_source[] =
        "class Box { constructor(value) { this.value = value; } "
        "read() { return this.value; } } "
        "function make() { return new Box(42).read(); } make();";
    Runtime class_first = {};
    runtime_init(&class_first);
    Item class_first_result = transpile_js_to_mir(&class_first, class_source,
        "<ast-overlay-class>", NULL);
    ASSERT_FALSE(item_is_error(class_first_result));
    EXPECT_EQ(class_first_result.item, flt2it(42.0).item);
    runtime_cleanup(&class_first);

    Runtime class_second = {};
    runtime_init(&class_second);
    Item class_second_result = transpile_js_to_mir(&class_second, class_source,
        "<ast-overlay-class>", NULL);
    ASSERT_FALSE(item_is_error(class_second_result));
    EXPECT_EQ(class_second_result.item, flt2it(42.0).item);
    runtime_cleanup(&class_second);

    const char module_source[] = "export const answer = 42;";
    Runtime module_first = {};
    runtime_init(&module_first);
    Item module_first_result = js_interp_execute_es_module_source(&module_first,
        module_source, sizeof(module_source) - 1, "<ast-overlay-module.mjs>", NULL);
    ASSERT_FALSE(item_is_error(module_first_result));
    EXPECT_EQ(js_get_key_default(module_first_result, js_make_string("answer")).item,
        flt2it(42.0).item);
    runtime_cleanup(&module_first);

    Runtime module_second = {};
    runtime_init(&module_second);
    Item module_second_result = js_interp_execute_es_module_source(&module_second,
        module_source, sizeof(module_source) - 1, "<ast-overlay-module.mjs>", NULL);
    ASSERT_FALSE(item_is_error(module_second_result));
    EXPECT_EQ(js_get_key_default(module_second_result, js_make_string("answer")).item,
        flt2it(42.0).item);
    runtime_cleanup(&module_second);

    const char eval_source[] = "var answer = 42; answer;";
    Runtime eval_first = {};
    runtime_init(&eval_first);
    Item eval_first_result = js_interp_execute_indirect_eval_source(&eval_first,
        eval_source, sizeof(eval_source) - 1, "<ast-overlay-eval>", NULL);
    ASSERT_FALSE(item_is_error(eval_first_result));
    EXPECT_EQ(eval_first_result.item, flt2it(42.0).item);
    runtime_cleanup(&eval_first);

    Runtime eval_second = {};
    runtime_init(&eval_second);
    Item eval_second_result = js_interp_execute_indirect_eval_source(&eval_second,
        eval_source, sizeof(eval_source) - 1, "<ast-overlay-eval>", NULL);
    ASSERT_FALSE(item_is_error(eval_second_result));
    EXPECT_EQ(eval_second_result.item, flt2it(42.0).item);
    runtime_cleanup(&eval_second);

    const char typescript_source[] = "const answer: number = 42; answer;";
    Runtime typescript_first = {};
    runtime_init(&typescript_first);
    Item typescript_first_result = transpile_js_typescript_to_mir_len(
        &typescript_first, typescript_source, sizeof(typescript_source) - 1,
        "<ast-overlay.ts>", NULL);
    ASSERT_FALSE(item_is_error(typescript_first_result));
    EXPECT_EQ(typescript_first_result.item, flt2it(42.0).item);
    runtime_cleanup(&typescript_first);

    Runtime typescript_second = {};
    runtime_init(&typescript_second);
    Item typescript_second_result = transpile_js_typescript_to_mir_len(
        &typescript_second, typescript_source, sizeof(typescript_source) - 1,
        "<ast-overlay.ts>", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(typescript_second_result));
    EXPECT_EQ(typescript_second_result.item, flt2it(42.0).item);
    runtime_cleanup(&typescript_second);

    InputScriptCacheStats after = {};
    input_script_cache_get_stats(cache, &after);
    EXPECT_GE(after.ast_builds, before.ast_builds + 4);
    EXPECT_GE(after.ast_hits, before.ast_hits + 4);
    EXPECT_GE(after.module_hits, before.module_hits + 4);
}

TEST(JsMir, CapturesTopLevelForOfBindingsAfterSiblingFunctionDeclaration) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    const char source[] =
        "function invoke(callback) { return callback(); } "
        "let sum = 0; "
        "for (let value of [3, 4]) { "
        "sum += invoke(function() { return value; }); } "
        "globalThis.__lambdaForOfClosureResult = sum;";
    Item result = transpile_js_to_mir(&runtime, source, "for-of-closure.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(result));
    Item sum = js_get_key_default(js_get_global_this(),
        js_make_string("__lambdaForOfClosureResult"));
    EXPECT_EQ(js_strict_equal(sum, flt2it(7.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsMir, KeepsShadowedTailCallAsOrdinaryCall) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    const char source[] =
        "function descend(n) { if (n === 0) return 0; "
        "{ const descend = function(x) { return x + 40; }; return descend(n); } } "
        "globalThis.__lambdaShadowedTailCall = descend(2);";
    Item result = transpile_js_to_mir(&runtime, source, "shadowed-tail-call.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(result));
    Item value = js_get_key_default(js_get_global_this(),
        js_make_string("__lambdaShadowedTailCall"));
    EXPECT_EQ(js_strict_equal(value, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SeparateClassicScriptsReadHarnessGlobalLexicalBindings) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char harness_source[] = "const harnessValue = 42;";
    JsScript* harness = js_interp_prepare_script(&runtime, harness_source,
        sizeof(harness_source) - 1, "harness.js");
    ASSERT_NE(harness, nullptr);
    ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, harness, NULL)));

    const char test_source[] = "harnessValue;";
    Item result = js_interp_execute_source(&runtime, test_source,
        sizeof(test_source) - 1, "test.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, flt2it(42.0).item);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainedHarnessRebuildsAfterRealmReplacement) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char harness_source[] =
        "function assertHarness(value) { if (!value) throw new Error('failed'); }";
    JsScript* harness = js_interp_prepare_script(&runtime, harness_source,
        sizeof(harness_source) - 1, "harness.js");
    ASSERT_NE(harness, nullptr);

    ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, harness, NULL)));
    const char first_test[] = "assertHarness(true);";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, first_test,
        sizeof(first_test) - 1, "first.js", NULL)));

    // The harness AST survives; its function objects must be recreated with
    // the new realm instead of surviving the old heap generation.
    runtime_reset_heap(&runtime);
    ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, harness, NULL)));
    const char second_test[] = "assertHarness(true);";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, second_test,
        sizeof(second_test) - 1, "second.js", NULL)));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ReusesFunctionAstTemplateAcrossHeapReplacement) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function cachedHarness() { return 'cached realm literal'; } cachedHarness();";
    JsScript* first = js_interp_prepare_script(&runtime, source, sizeof(source) - 1,
        "cached-harness.js");
    ASSERT_NE(first, nullptr);
    ASSERT_EQ(js_test_source_script_count(runtime), 1);
    ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, first, NULL)));

    runtime_reset_heap(&runtime);
    JsScript* second = js_interp_prepare_script(&runtime, source, sizeof(source) - 1,
        "cached-harness.js");
    // The parsed function is shared, while the replacement realm receives an
    // execution overlay with its own lazy callable metadata (D8.5.1).
    EXPECT_NE(second, first);
    EXPECT_EQ(second->cache_template, (Script*)first);
    EXPECT_EQ(js_test_source_script_count(runtime), 2);
    ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, second, NULL)));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainsAstStringAndBigIntLiteralsInRealmCache) {
    Runtime runtime = {};
    runtime_init(&runtime);
    struct LiteralCase {
        const char* source;
        size_t length;
        const char* filename;
        TypeId type_id;
    } cases[] = {
        {"'cached literal';", sizeof("'cached literal';") - 1,
            "cached-string-literal.js", LMD_TYPE_STRING},
        {"1234567890123456789012345678901234567890n;",
            sizeof("1234567890123456789012345678901234567890n;") - 1,
            "cached-bigint-literal.js", LMD_TYPE_DECIMAL},
    };

    for (const LiteralCase& test : cases) {
        JsScript* script = js_interp_prepare_script(&runtime, test.source,
            test.length, test.filename, false);
        ASSERT_NE(script, nullptr);
        ASSERT_EQ(script->runtime_literal_count, 1u);

        {
            RootFrame roots(3);
            Rooted<Item> first(roots, js_interp_execute_script(&runtime, script, NULL));
            ASSERT_FALSE(item_is_error(first.get()));
            ASSERT_EQ(get_type_id(first.get()), test.type_id);
            Rooted<Item> second(roots, js_interp_execute_script(&runtime, script, NULL));
            ASSERT_FALSE(item_is_error(second.get()));
            EXPECT_EQ(first.get().item, second.get().item);

            JsRuntimeState* state = js_runtime_state_for(runtime.eval_context);
            ASSERT_NE(state, nullptr);
            JsAstLiteralCacheEntry* entry = state->ast_literal_cache.entries;
            const void* image = script->cache_template ? (const void*)script->cache_template
                : (const void*)script;
            while (entry && entry->ast_image != image) {
                entry = entry->next;
            }
            ASSERT_NE(entry, nullptr);
            EXPECT_TRUE(entry->materialized[0]);
            Item* cached = root_vector_at(&state->ast_literal_cache.values,
                entry->first_root_slot);
            ASSERT_NE(cached, nullptr);
            EXPECT_EQ(cached->item, first.get().item);

            heap_gc_collect();
            Rooted<Item> after_gc(roots, js_interp_execute_script(&runtime, script, NULL));
            ASSERT_FALSE(item_is_error(after_gc.get()));
            EXPECT_EQ(js_strict_equal(first.get(), after_gc.get()).item, b2it(true));
        }

        // Cached ASTs can outlive this heap; the replacement realm must make
        // a fresh, precisely rooted literal cache instead of using old slots.
        runtime_reset_heap(&runtime);
        JsScript* replacement = js_interp_prepare_script(&runtime, test.source,
            test.length, test.filename, false);
        ASSERT_NE(replacement, nullptr);
        RootFrame replacement_roots(1);
        Rooted<Item> replacement_value(replacement_roots,
            js_interp_execute_script(&runtime, replacement, NULL));
        ASSERT_FALSE(item_is_error(replacement_value.get()));
        ASSERT_EQ(get_type_id(replacement_value.get()), test.type_id);

        JsRuntimeState* replacement_state = js_runtime_state_for(runtime.eval_context);
        ASSERT_NE(replacement_state, nullptr);
        JsAstLiteralCacheEntry* replacement_entry = replacement_state->ast_literal_cache.entries;
        const void* replacement_image = replacement->cache_template
            ? (const void*)replacement->cache_template : (const void*)replacement;
        while (replacement_entry && replacement_entry->ast_image != replacement_image) {
            replacement_entry = replacement_entry->next;
        }
        ASSERT_NE(replacement_entry, nullptr);
        EXPECT_TRUE(replacement_entry->materialized[0]);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, KeepsSynthesizedTypeScriptEnumLiteralsOutOfAstLiteralCache) {
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = "enum Hue { Red = 7 } Hue[7];";
    {
        RootFrame roots(2);
        Rooted<Item> result(roots, transpile_js_typescript_to_mir_len(&runtime,
            source, sizeof(source) - 1, "<synthetic-literal-cache.ts>", NULL));
        ASSERT_FALSE(item_is_error(result.get()));
        Rooted<Item> expected(roots, js_make_string("Red"));
        EXPECT_EQ(js_strict_equal(result.get(), expected.get()).item, b2it(true));
    }
    runtime_cleanup(&runtime);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
}

TEST(JsInterpreter, LazyGlobalsPreserveOwnDescriptorsAndReplacements) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "var before = 'Uint16Array' in globalThis; "
        "var descriptor = Object.getOwnPropertyDescriptor(globalThis, 'Uint16Array'); "
        "var identity = descriptor.value === Uint16Array && Uint16Array === globalThis.Uint16Array; "
        "globalThis.Float64Array = 17; delete globalThis.BigUint64Array; "
        "Object.defineProperty(globalThis, 'Int16Array', {value: 23}); "
        "var math = Object.getOwnPropertyDescriptor(globalThis, 'Math'); "
        "var callable = Object.getOwnPropertyDescriptor(globalThis, 'isFinite'); "
        "globalThis.parseFloat=17;delete globalThis.decodeURI;"
        "before && identity && descriptor.writable && descriptor.configurable && "
        "!descriptor.enumerable && Float64Array === 17 && Int16Array === 23 && "
        "!('BigUint64Array' in globalThis) && math.value === Math && "
        "callable.value===isFinite&&callable.writable&&!callable.enumerable&&"
        "callable.configurable&&isFinite(42)&&parseFloat===17&&!('decodeURI' in globalThis)&&"
        "Object.getPrototypeOf(Uint16Array.prototype) === Object.getPrototypeOf(Uint8Array.prototype);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "lazy-globals.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, LazyHostFamiliesPreserveDescriptorsAndGuestChanges) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "var present='TextEncoder' in globalThis;"
        "var hits=0;Object.defineProperty(Object.prototype,'TextEncoder',{set(v){hits++},configurable:true});"
        "Object.defineProperty(Object.prototype,'encode',{set(v){hits++},configurable:true});"
        "Object.defineProperty(globalThis,'TextDecoder',{value:23,writable:false,configurable:false});"
        "delete globalThis.sessionStorage;Object.preventExtensions(globalThis);"
        "var descriptor=Object.getOwnPropertyDescriptor(globalThis,'TextEncoder');"
        "var storage=Object.getOwnPropertyDescriptor(globalThis,'localStorage');"
        "var blob=new Blob(['hello']);delete Object.prototype.TextEncoder;delete Object.prototype.encode;"
        "present&&hits===0&&descriptor.value===TextEncoder&&descriptor.writable&&!descriptor.enumerable&&"
        "descriptor.configurable&&TextDecoder===23&& !('sessionStorage' in globalThis)&&"
        "typeof storage.get==='function'&&localStorage instanceof Storage&&"
        "new TextEncoder().encode('ok').length===2&&blob.size===5&&Blob.prototype.constructor===Blob";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "lazy-host-families.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PublishesWebStreamConstructorsToGlobalThis) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "var readable = new ReadableStream({}); "
        "var writable = new WritableStream({}); "
        "var transform = new TransformStream({}); "
        "var encoder = new TextEncoderStream(); "
        "var decoder = new TextDecoderStream(); "
        "var piped = readable.pipeThrough(new TextEncoderStream()); "
        "typeof ReadableStream === 'function' && "
        "typeof WritableStream === 'function' && "
        "typeof TransformStream === 'function' && "
        "typeof TextEncoderStream === 'function' && "
        "typeof TextDecoderStream === 'function' && "
        "typeof readable.getReader === 'function' && "
        "typeof readable.pipeTo === 'function' && "
        "typeof readable.pipeThrough === 'function' && "
        "typeof piped.getReader === 'function' && "
        "typeof writable.getWriter === 'function' && "
        "typeof transform.readable.getReader === 'function' && "
        "typeof transform.writable.getWriter === 'function' && "
        "typeof encoder.writable.getWriter === 'function' && "
        "typeof decoder.readable.getReader === 'function';";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "web-stream-globals.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainsExternalClassicCallbackArgumentsAcrossUnits) {
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_ast_backend = true;

    const char preamble_source[] = "var window = globalThis;";
    JsPreambleState preamble = {};
    uint64_t result_home = 0;
    ASSERT_FALSE(item_is_error(transpile_js_to_mir_preamble_len(&runtime,
        preamble_source, sizeof(preamble_source) - 1,
        "classic-preamble.js", &preamble, &result_home)));
    uint32_t preamble_state_id = preamble.module_state_id;
    ASSERT_TRUE(lambda_module_state_reserve_and_activate(
        (uint32_t)preamble.module_var_count));
    ASSERT_TRUE(lambda_module_state_copy_var_prefix(preamble_state_id,
        lambda_active_module_state_id(), (uint32_t)preamble.module_var_count));

    const char loader_source[] =
        "var modules = { gitbook: 41 }; "
        "window.require = function(items, callback) { "
        "items = items.map(function(name) { "
        "name = name.toLowerCase(); "
        "if (!modules[name]) { throw new Error('unknown module'); } "
        "return modules[name]; "
        "}); "
        "callback.apply(null, items); "
        "};";
    ASSERT_FALSE(item_is_error(transpile_js_to_mir_with_preamble_len(&runtime,
        loader_source, sizeof(loader_source) - 1,
        "classic-loader.js", &preamble, &result_home)));

    const char sync_source[] =
        "if (typeof window !== 'undefined') { "
        "var globalSyncTick = 1; "
        "}";
    ASSERT_FALSE(item_is_error(transpile_js_to_mir_with_preamble_len(&runtime,
        sync_source, sizeof(sync_source) - 1,
        "classic-global-sync.js", &preamble, &result_home)));

    const char consumer_source[] =
        "require(['gitbook'], function(value) { "
        "globalThis.__cachedClassicResult = value + 1; "
        "}); "
        "if (globalThis.__cachedClassicResult !== 42) { "
        "throw new Error('cached classic callback lost its argument'); "
        "}";
    EXPECT_FALSE(item_is_error(transpile_js_to_mir_with_preamble_len(&runtime,
        consumer_source, sizeof(consumer_source) - 1,
        "classic-consumer.js", &preamble, &result_home)));

    preamble_state_destroy(&preamble);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainedTypedArrayAndPropertyHelpersKeepStrictnessAndIsolation) {
    Runtime runtime = {};
    runtime_init(&runtime);
    StrBuf* source = strbuf_new();
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/sta.js"));
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/assert.js"));
    JsScript* base = js_interp_prepare_script(&runtime, source->str, source->length, "base.js");
    ASSERT_NE(base, nullptr);
    strbuf_reset(source);
    strbuf_append_str(source, "\"use strict\";\nfunction helperStrict() { return this; }\n");
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/propertyHelper.js"));
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/testTypedArray.js"));
    JsScript* helpers = js_interp_prepare_script(&runtime, source->str, source->length, "includes.js");
    strbuf_free(source);
    ASSERT_NE(helpers, nullptr);
    const int checkpoint = runtime.scripts->length;
    const uint32_t module_checkpoint = runtime.next_module_state_id;
    const char test[] =
        "assert.sameValue(helperStrict(), undefined); "
        "testWithTypedArrayConstructors(function(C) { assert.sameValue(new C(2).length, 2); }); "
        "verifyProperty({x: 1}, 'x', {value: 1, writable: true}); "
        "assert.sameValue(typeof verifyProperty, 'function'); "
        "verifyProperty = 0; typedArrayConstructors.length = 0; true;";
    for (int i = 0; i < 2; i++) {
        ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, base, NULL)));
        ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, helpers, NULL)));
        heap_gc_collect();
        Item result = js_interp_execute_source(&runtime, test, sizeof(test) - 1, "test.js", NULL);
        char diagnostic[512];
        js_error_lane_format(result, diagnostic, sizeof(diagnostic));
        ASSERT_FALSE(item_is_error(result)) << "iteration " << i << ": " << diagnostic;
        EXPECT_EQ(result.item, ITEM_TRUE);
        runtime_reset_heap(&runtime);
        runtime_release_script_generation(&runtime, checkpoint, module_checkpoint);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, NativeHarnessSourceEntryInstallsTest262Helpers) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "assert.sameValue(typeof assert, 'function'); "
        "assert.sameValue(typeof verifyProperty, 'function'); true;";
    Item result = js_interp_execute_test262_source(&runtime, source,
        sizeof(source) - 1, "native-harness.js", true, NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, CanonicalAndConcatenatedStringsShareUtf16Equality) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "var p='\\uD834'+'\\uDF06';var iterator=('a'+p+'b')[Symbol.iterator]();"
        "iterator.next();var q=iterator.next().value;"
        "q===p && q==p && Object.is(q,p) && q.length===2 && p.length===2 && "
        "(p+'𝌆')===('𝌆'+p) && p!=='\\uD834' && p!=='\\uFFFD' && "
        "new Map([[p,7]]).get(q)===7 && new Set([q]).has(p);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "canonical-string-equality.js", NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, NativeHarnessMatchesCanonicalPropertyAndThrowChecks) {
    struct Probe { const char* source; const char* expected; };
    const Probe probes[] = {
        {"verifyProperty({x: 1}, 'x', {value: 1, writable: true, enumerable: true, configurable: true});", "ok"},
        {"var o = {x: 1}; verifyProperty(o, 'x', {configurable: true}); if ('x' in o) throw new Error();", "ok"},
        {"var o = {x: 1}; verifyProperty(o, 'x', {writable: true, configurable: true}, {restore: true}); if (o.x !== 1) throw new Error();", "ok"},
        {"verifyProperty({}, 'x', undefined);", "ok"},
        {"verifyProperty({}, 'x');", "Test262Error"},
        {"verifyProperty({x: 1}, 'x', {writable: undefined});", "ok"},
        {"verifyProperty({x: 1}, 'x', {writable: 1});", "Test262Error"},
        {"verifyProperty({x: 1}, 'x', {invalid: true});", "Test262Error"},
        {"var s = Symbol(); var o = {}; o[s] = 1; verifyProperty(o, s, {enumerable: true, writable: true});", "ok"},
        {"var p = new Proxy({x: 1}, {set: function() { return true; }}); verifyProperty(p, 'x', {writable: true});", "Test262Error"},
        {"var p = new Proxy({x: 1}, {deleteProperty: function() { return true; }}); verifyProperty(p, 'x', {configurable: true});", "Test262Error"},
        {"var p = new Proxy({x: 1}, {ownKeys: function() { return []; }}); verifyProperty(p, 'x', {enumerable: true});", "Test262Error"},
        {"var p = new Proxy({x: 1}, {set: function() { throw new TypeError(); }}); verifyProperty(p, 'x', {writable: true});", "Test262Error"},
        {"var p = new Proxy({x: 1}, {set: function() { throw new RangeError(); }}); verifyProperty(p, 'x', {writable: true});", "Test262Error"},
        {"var d = {get writable() { throw new RangeError(); }}; verifyProperty({x: 1}, 'x', d);", "RangeError"},
        {"assert.throws(TypeError, function() { throw new TypeError(); });", "ok"},
        {"assert.throws(Error, function() { throw new TypeError(); });", "Test262Error"},
        {"assert.throws(TypeError, function() { throw {constructor: TypeError}; });", "ok"},
        {"assert.throws(Array, function() { throw []; });", "ok"},
        {"assert.throws(undefined, function() { throw new TypeError(); });", "TypeError"},
        {"assert.throws(Function, function() { throw function() {}; });", "Test262Error"},
        {"assert.throws(TypeError, function() { throw {get constructor() { throw new RangeError(); }}; });", "RangeError"},
    };
    for (const Probe& probe : probes) {
        SCOPED_TRACE(probe.source);
        for (int native = 0; native < 2; native++) {
            SCOPED_TRACE(native);
            Runtime runtime = {};
            runtime_init(&runtime);
            StrBuf* source = strbuf_new();
            if (!native) {
                ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/sta.js"));
                ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/assert.js"));
                ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/propertyHelper.js"));
            }
            strbuf_append_str(source, "var outcome = 'ok'; try { ");
            strbuf_append_str(source, probe.source);
            strbuf_append_str(source,
                " } catch (error) { outcome = error.name || error.constructor.name; } outcome;");
            JsScript* script = js_interp_prepare_script(&runtime, source->str, source->length, "parity.js");
            strbuf_free(source);
            ASSERT_NE(script, nullptr);
            script->test262_native_harness = native != 0;
            Item result = js_interp_execute_script(&runtime, script, NULL);
            ASSERT_FALSE(item_is_error(result));
            ASSERT_EQ(get_type_id(result), LMD_TYPE_STRING);
            EXPECT_STREQ(it2s(result)->chars, probe.expected);
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsScriptOwnership, ReleasesBatchScriptGenerationAfterHeapReset) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char harness_source[] = "function harnessFn() { return 42; }";
    JsScript* harness = js_interp_prepare_script(&runtime, harness_source,
        sizeof(harness_source) - 1, "harness.js");
    ASSERT_NE(harness, nullptr);
    const int test_script_checkpoint = runtime.scripts->length;
    const int test_source_checkpoint = js_test_source_script_count(runtime);
    const uint32_t test_module_state_checkpoint = runtime.next_module_state_id;

    ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, harness, NULL)));
    const char test_source[] = "harnessFn();";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, test_source,
        sizeof(test_source) - 1, "test.js", NULL)));
    ASSERT_EQ(js_test_source_script_count(runtime), test_source_checkpoint + 1);

    runtime_reset_heap(&runtime);
    runtime_release_script_generation(&runtime, test_script_checkpoint,
        test_module_state_checkpoint);
    EXPECT_EQ(runtime.scripts->length, test_script_checkpoint);
    EXPECT_EQ(runtime.next_module_state_id, test_module_state_checkpoint);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, UsesSharedCommonJsResolverAndModuleRegistry) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);

    const char source[] =
        "var first = require('./main.cjs'); "
        "var second = require('./main.cjs'); "
        "[first.answer, second.answer, globalThis.__interp_cjs_main_loads, "
        "globalThis.__interp_cjs_dep_loads, first === second, typeof module];";
    Item result = transpile_js_to_mir(&runtime, source,
        "test/js/interp_cjs/entry.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, flt2it(42.0).item);
    EXPECT_EQ(js_elements_get_int(result, 1).item, flt2it(42.0).item);
    EXPECT_EQ(js_elements_get_int(result, 2).item, flt2it(1.0).item);
    EXPECT_EQ(js_elements_get_int(result, 3).item, flt2it(1.0).item);
    EXPECT_EQ(js_elements_get_int(result, 4).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 5),
        js_make_string("undefined")).item, b2it(true));
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_cjs/main.cjs"),
        nullptr);
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_cjs/dep.cjs"),
        nullptr);
    EXPECT_EQ(runtime.eval_context->active_module_state->module_id,
        ((Script*)runtime.scripts->data[0])->module_state_id);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, LargeModuleExportsKeepBoundedStorageAcrossKindChanges) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char warmup[] = "export const warmup = true;";
    ASSERT_FALSE(item_is_error(js_interp_execute_es_module_source(&runtime,
        warmup, sizeof(warmup) - 1, "temp/exports-warmup.mjs", NULL)));
    size_t before = 0, after = 0;
    pool_get_stats(runtime.eval_context->pool, &before, NULL);
    StrBuf* source = strbuf_new();
    ASSERT_NE(source, nullptr);
    for (unsigned i = 0; i < 1024; i++)
        strbuf_append_format(source, "export function f%u(){return %u;}\n", i, i);
    strbuf_append_str(source, "export let current; export {current as alias}; "
        "export function update(value){current=value;} "
        "export let sawTdz=false; try{readLate();}catch(e){sawTdz=e instanceof ReferenceError;} "
        "export function readLate(){return late;} export let late=1;");
    Item result = js_interp_execute_es_module_source(&runtime, source->str,
        source->length, "temp/exports-large.mjs", NULL);
    strbuf_free(source);
    ASSERT_FALSE(item_is_error(result));
    pool_get_stats(runtime.eval_context->pool, &after, NULL);
    // 1,024 packed undefined→function retags formerly copied over a million shape entries.
    EXPECT_LT(after - before, (size_t)32 * 1024 * 1024);
    {
        RootFrame roots(4);
        Rooted<Item> namespace_obj(roots, result);
        Rooted<Item> update(roots, js_get_key_cstr(namespace_obj.get(), "update"));
        Rooted<Item> value(roots, ItemNull), observed(roots, ItemNull);
        EXPECT_EQ(js_get_key_cstr(namespace_obj.get(), "sawTdz").item, b2it(true));
        observed.set(js_get_key_cstr(namespace_obj.get(), "f1023"));
        ASSERT_EQ(get_type_id(observed.get()), LMD_TYPE_FUNC);
        observed.set(js_call_function(observed.get(), make_js_undefined(), NULL, 0));
        EXPECT_TRUE(js_is_truthy(js_strict_equal(observed.get(), flt2it(1023.0))));
        for (unsigned kind = 0; kind < 6; kind++) {
            value.set(kind == 0 ? make_js_undefined() : kind == 1 ? (Item){.item = b2it(false)} :
                kind == 2 ? flt2it(42.5) : kind == 3 ? js_make_string("changed") :
                kind == 4 ? js_new_object() : update.get());
            Item argument = value.get();
            ASSERT_FALSE(item_is_error(js_call_function(update.get(), make_js_undefined(), &argument, 1)));
            heap_gc_collect();
            const char* names[] = {"current", "alias"};
            for (const char* name : names) {
                observed.set(js_get_key_cstr(namespace_obj.get(), name));
                EXPECT_TRUE(js_is_truthy(js_strict_equal(observed.get(), value.get())));
            }
        }
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, LinksEsModulesWithLiveRegistryBindings) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char direct_source[] =
        "export let counter = 40; export function bump() { counter += 1; }";
    Item direct_namespace = js_interp_execute_es_module_source(&runtime,
        direct_source, sizeof(direct_source) - 1,
        "test/js/interp_esm/direct.mjs", NULL);
    ASSERT_FALSE(item_is_error(direct_namespace));
    Item direct_bump = js_get_key_default(direct_namespace, js_make_string("bump"));
    ASSERT_EQ(get_type_id(direct_bump), LMD_TYPE_FUNC);
    ASSERT_FALSE(item_is_error(js_call_function(direct_bump, make_js_undefined(),
        NULL, 0)));
    EXPECT_EQ(js_strict_equal(js_get_key_default(direct_namespace,
        js_make_string("counter")), flt2it(41.0)).item, b2it(true));

    const char source[] =
        "import { bump, counter } from './dep.mjs'; "
        "import * as namespace from './dep.mjs'; "
        "function shadow(counter) { counter += 1; return counter; } "
        "function local() { let value = 0; for (let i = 0; i < 32; i++) value += 1; return value; } "
        "bump(); export const answer = counter + 1; "
        "export const identities = shadow(2) === 3 && local() === 32 && namespace.counter === counter;";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    Item answer = js_get_key_default(namespace_obj, js_make_string("answer"));
    ASSERT_FALSE(item_is_error(answer));
    EXPECT_EQ(js_strict_equal(answer, flt2it(42.0)).item, b2it(true));
    EXPECT_EQ(js_get_key_cstr(namespace_obj, "identities").item, b2it(true));
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/main.mjs"),
        nullptr);
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/dep.mjs"),
        nullptr);

    const char global_probe[] = "typeof answer;";
    Item global_result = js_interp_execute_source(&runtime, global_probe,
        sizeof(global_probe) - 1, "esm-global-probe.js", NULL);
    ASSERT_FALSE(item_is_error(global_result));
    EXPECT_EQ(js_strict_equal(global_result, js_make_string("undefined")).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesShadowedFactoryParametersOverNamespaceImports) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "import { result } from './rspack-entry.mjs'; export { result };";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/rspack-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    Item result = js_get_key_default(namespace_obj, js_make_string("result"));
    ASSERT_FALSE(item_is_error(result));
    Item then = js_get_name_key(result, "then", 4);
    EXPECT_TRUE(js_is_callable(then));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, KeepsAliasedExportsSeparateFromLoopShadowBindings) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "import { helper } from './alias-export-helper.mjs'; "
        "helper({}, [['render', 0]]); "
        "export const result = helper({}, [['render', 42]]).render;";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/alias-export-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    Item result = js_get_key_default(namespace_obj, js_make_string("result"));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, BrowserRequireDoesNotEnterImplicitNodeLoader) {
    for (const char* backend : {"ast", "mir"}) {
        SCOPED_TRACE(backend);
        JsExecutionBackendScope selected(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        runtime.js_document_base_url = "test/js/interp_esm/document.html";
        const char source[] = R"JS(
            globalThis.__browser_require = typeof require === 'undefined';
            var evaluated = false;
            try { require((evaluated = true, 'fs')); globalThis.__browser_require = false; }
            catch (error) { globalThis.__browser_require &&= error instanceof ReferenceError && !evaluated; }
            globalThis.require = function (name) { return 'browser:' + name; };
            globalThis.__browser_require &&= require('module') === 'browser:module';
            delete globalThis.require;
            try { require('fs'); globalThis.__browser_require = false; }
            catch (error) { globalThis.__browser_require &&= error instanceof ReferenceError; }
        )JS";
        Item result = transpile_js_to_mir(&runtime, source, "<inline-script-0>", NULL);
        ASSERT_FALSE(item_is_error(result));
        EXPECT_EQ(js_get_key_cstr(js_get_global_this(), "__browser_require").item, b2it(true));
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, SupportsModuleMetadataAndInlineDynamicImports) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char metadata_source[] = "export default import.meta.url;";
    Item metadata = js_interp_execute_es_module_source(&runtime,
        metadata_source, sizeof(metadata_source) - 1,
        "test/js/interp_esm/metadata.mjs", NULL);
    ASSERT_FALSE(item_is_error(metadata));
    EXPECT_EQ(js_strict_equal(js_get_key_default(metadata, js_make_string("default")),
        js_make_string("test/js/interp_esm/metadata.mjs")).item, b2it(true));

    const char source[] =
        "globalThis.__interp_dynamic_counter = 0; "
        "import('./dep.mjs').then(function(ns) { "
        "globalThis.__interp_dynamic_counter = ns.counter; });";
    runtime.js_document_base_url = "test/js/interp_esm/document.html";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item result = transpile_js_to_mir(&runtime, source,
        "<inline-script-0>", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(result));
    Item dynamic_value = js_get_key_default(js_get_global_this(),
        js_make_string("__interp_dynamic_counter"));
    EXPECT_EQ(js_strict_equal(dynamic_value, flt2it(40.0)).item, b2it(true));
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/dep.mjs"),
        nullptr);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, OrdersDynamicImportsThroughTopLevelAwaitDependencies) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "import { gate, aStarted, bStarted } from './tla-order-setup.mjs'; "
        "globalThis.__interp_tla_order = ''; "
        "const imports = Promise.all(["
        "bStarted.promise.then(() => import('./tla-order-a.mjs').finally(() => "
        "globalThis.__interp_tla_order += 'A')).catch(() => {}), "
        "import('./tla-order-b.mjs').finally(() => "
        "globalThis.__interp_tla_order += 'B').catch(() => {})]); "
        "Promise.all([aStarted.promise, bStarted.promise]).then(gate.resolve); "
        "imports.then(() => globalThis.__interp_tla_order += '!');";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item result = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/tla-order-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(result));
    Item order = js_get_key_default(js_get_global_this(),
        js_make_string("__interp_tla_order"));
    EXPECT_EQ(js_strict_equal(order, js_make_string("BA!")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, OrdersDynamicImportRejectionsThroughTopLevelAwaitDependencies) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "import { gate, aStarted, bStarted } from './tla-order-setup.mjs'; "
        "globalThis.__interp_tla_rejection_order = ''; "
        "const imports = Promise.all(["
        "bStarted.promise.then(() => import('./tla-order-a.mjs').finally(() => "
        "globalThis.__interp_tla_rejection_order += 'A')).catch(() => {}), "
        "import('./tla-order-b.mjs').finally(() => "
        "globalThis.__interp_tla_rejection_order += 'B').catch(() => {})]); "
        "Promise.all([aStarted.promise, bStarted.promise]).then(() => "
        "gate.reject('expected rejection')); "
        "imports.then(() => globalThis.__interp_tla_rejection_order += '!');";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item result = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/tla-rejection-order-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(result));
    Item order = js_get_key_default(js_get_global_this(),
        js_make_string("__interp_tla_rejection_order"));
    EXPECT_EQ(js_strict_equal(order, js_make_string("BA!")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SupportsTopLevelAwaitInModules) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "await 1;";
    Item namespace_obj = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/top-level-await.mjs", NULL);

    ASSERT_FALSE(item_is_error(namespace_obj));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PublishesDestructuredModuleExports) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "export const { check } = { check: false };";
    Item namespace_obj = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/destructured-export.mjs", NULL);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("check")), (Item){.item = b2it(false)}).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PublishesAnonymousDefaultClassesAfterTopLevelAwait) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "function base() { return class {}; } "
        "export default class extends base(await 1) {};";
    Item namespace_obj = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/default-class-await.mjs", NULL);

    char diagnostic[256] = {};
    js_error_lane_format(namespace_obj, diagnostic, sizeof(diagnostic));
    ASSERT_FALSE(item_is_error(namespace_obj)) << diagnostic;
    EXPECT_EQ(get_type_id(js_get_key_default(namespace_obj,
        js_make_string("default"))), LMD_TYPE_FUNC);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PublishesDefaultExpressionAfterTopLevelAwait) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "export default await 42;";
    Item namespace_obj = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/default-expression-await.mjs", NULL);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("default")), flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResumesMultipleTopLevelAwaitsBeforePublishingExports) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "export const first = await 1; "
        "export default await Promise.resolve(42); "
        "export const third = await 'done';";
    Item namespace_obj = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/multiple-awaits.mjs", NULL);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj, js_make_string("first")),
        flt2it(1.0)).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj, js_make_string("default")),
        flt2it(42.0)).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj, js_make_string("third")),
        js_make_string("done")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AwaitsDynamicImportOfSuspendedModule) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "const dependency = await import('./dynamic-tla-dependency.mjs'); "
        "export default [dependency.first, dependency.default, dependency.third];";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/dynamic-tla-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    Item values = js_get_key_default(namespace_obj, js_make_string("default"));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(values, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(values, 1), flt2it(42.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(values, 2), js_make_string("done")).item,
        b2it(true));
    Item dependency = js_module_get(js_make_string(
        "test/js/interp_esm/dynamic-tla-dependency.mjs"));
    EXPECT_EQ(js_strict_equal(js_get_key_default(dependency, js_make_string("default")),
        flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainedAstModuleAwaitsDynamicImportOfSuspendedModule) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "const dependency = await import('./dynamic-tla-dependency.mjs'); "
        "export default [dependency.first, dependency.default, dependency.third];";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/dynamic-tla-retained-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    Item values = js_get_key_default(namespace_obj, js_make_string("default"));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(values, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(values, 1), flt2it(42.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(values, 2), js_make_string("done")).item,
        b2it(true));
    Item dependency = js_module_get(js_make_string(
        "test/js/interp_esm/dynamic-tla-dependency.mjs"));
    EXPECT_EQ(js_strict_equal(js_get_key_default(dependency, js_make_string("default")),
        flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RejectsDynamicImportCoercionWithTheThrownValue) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "0;", 2,
        "dynamic-import-bootstrap.js", NULL)));

    Item rejected = js_dynamic_import(js_get_import_meta());
    Item completion = js_await_sync(rejected);

    ASSERT_TRUE(item_is_error(completion));
    Item name = js_get_key_default(js_error_lane_payload(completion),
        js_make_string("name"));
    EXPECT_EQ(js_strict_equal(name, js_make_string("TypeError")).item, b2it(true));

    const char module_source[] =
        "import(import.meta).catch(function(error) { "
        "globalThis.__interp_dynamic_error_name = error.name; });";
    Item namespace_obj = js_interp_execute_es_module_source(&runtime, module_source,
        sizeof(module_source) - 1, "dynamic-import-import-meta.mjs", NULL);
    ASSERT_FALSE(item_is_error(namespace_obj));
    Item observed_name = js_get_key_default(js_get_global_this(),
        js_make_string("__interp_dynamic_error_name"));
    EXPECT_EQ(js_strict_equal(observed_name, js_make_string("TypeError")).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ModuleDynamicImportsResolveFromDocumentReference) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "0;", 2,
        "module-dynamic-import-setup.js", NULL)));

    const char source[] =
        "import('./dep.mjs').then(function(ns) { "
        "globalThis.__module_dynamic_counter = ns.counter; });";
    Item namespace_obj = transpile_js_module_to_mir(&runtime, source,
        "test/js/interp_esm/document.html");

    ASSERT_FALSE(item_is_error(namespace_obj));
    Item dynamic_value = js_get_key_default(js_get_global_this(),
        js_make_string("__module_dynamic_counter"));
    EXPECT_EQ(js_strict_equal(dynamic_value, flt2it(40.0)).item, b2it(true));
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/dep.mjs"),
        nullptr);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, MirDynamicImportsResolveFromInlineDocumentReference) {
    Runtime runtime = {};
    runtime_init(&runtime);
    runtime.js_document_base_url = "test/js/interp_esm/document.html";

    const char source[] =
        "import('./dynamic-tla-dependency.mjs').then(function(ns) { "
        "globalThis.__inline_dynamic_first = ns.first; });";
    Item result = transpile_js_to_mir(&runtime, source, "<inline-script-0>", NULL);

    ASSERT_FALSE(item_is_error(result));
    Item first = js_get_key_default(js_get_global_this(),
        js_make_string("__inline_dynamic_first"));
    EXPECT_EQ(js_strict_equal(first, flt2it(1.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, StaticModuleHonorsRequestedAstBackend) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "export const answer = 42;";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "0;", 2,
        "ast-module-backend-setup.js", NULL)));
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_module_to_mir(&runtime, source,
        "ast-module-backend.mjs");
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("answer")), flt2it(42.0)).item, b2it(true));
    JsRuntimeState* state = js_runtime_state_for(runtime.eval_context);
    ASSERT_NE(state, nullptr);
    js_test_expect_no_generated_mir(state);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesLiveBindingsThroughNamedReexports) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "import { bump, liveCounter } from './reexport.mjs'; "
        "bump(); export default liveCounter;";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/reexport-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("default")), flt2it(41.0)).item, b2it(true));
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/reexport.mjs"),
        nullptr);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, OptionalCallsPropagateShortCircuitThroughLaterMethodCalls) {
    const char* path = "test/js/optional_chain_calls.js";
    char* source = read_text_file(path);
    ASSERT_NE(source, nullptr);
    Runtime runtime = {};
    runtime_init(&runtime);
    Item result = js_interp_execute_source(&runtime, source, strlen(source), path, NULL);
    EXPECT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
    mem_free(source);
}

TEST(JsInterpreter, WideScopeIndexPreservesIdentityAndCrossScriptSpelling) {
    Pool* pool = pool_create();
    ASSERT_NE(pool, nullptr);
    NamePool* first = name_pool_create(pool, nullptr);
    NamePool* second = name_pool_create(pool, nullptr);
    NamePool* query = name_pool_create(pool, nullptr);
    ASSERT_NE(first, nullptr);
    ASSERT_NE(second, nullptr);
    ASSERT_NE(query, nullptr);
    const char* spelling = "__cross_script_scope_identity_7391";
    String* original = name_pool_create_name(first, spelling);
    String* distinct = name_pool_create_name(second, spelling);
    String* foreign = name_pool_create_name(query, spelling);
    ASSERT_NE(original, distinct);
    ASSERT_NE(original, foreign);
    NameScope scope = {};
    NameEntry entries[64] = {};
    for (unsigned i = 0; i < 64; i++) {
        char name[64];
        snprintf(name, sizeof(name), "__wide_scope_binding_%u", i);
        entries[i].name = i == 0 ? original : i == 1 ? distinct
            : name_pool_create_name(first, name);
        ASSERT_TRUE(name_scope_append(pool, &scope, &entries[i]));
    }
    ASSERT_NE(scope.declarations->name_index, nullptr);
    EXPECT_EQ(name_scope_lookup_name(&scope, original), &entries[0]);
    EXPECT_EQ(name_scope_lookup_name(&scope, distinct), &entries[1]);
    EXPECT_EQ(name_scope_lookup_name(&scope, foreign), nullptr);
    EXPECT_EQ(name_scope_lookup_name_bytes(&scope, distinct), &entries[0]);
    EXPECT_EQ(name_scope_lookup_name_bytes(&scope, foreign), &entries[0]);
    EXPECT_EQ(name_scope_lookup_name_bytes(&scope,
        name_pool_create_name(query, "__wide_scope_binding_63")), &entries[63]);
    EXPECT_EQ(name_scope_lookup_name_bytes(&scope,
        name_pool_create_name(query, "__wide_scope_absent")), nullptr);
    name_pool_release(query);
    name_pool_release(second);
    name_pool_release(first);
    pool_destroy(pool);
}

TEST(JsInterpreter, PreservesLiveBindingsThroughStarReexports) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "import { bump, counter } from './star.mjs'; "
        "bump(); export default counter;";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/star-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("default")), flt2it(41.0)).item, b2it(true));
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/star.mjs"),
        nullptr);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExportsNamespaceObjectsAndAnonymousDefaultFunctions) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char namespace_source[] =
        "import { dependency } from './namespace.mjs'; "
        "dependency.bump(); export default dependency.counter;";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, namespace_source,
        "test/js/interp_esm/namespace-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("default")), flt2it(41.0)).item, b2it(true));

    const char anonymous_source[] = "export default function() { return 42; }";
    Item anonymous = js_interp_execute_es_module_source(&runtime, anonymous_source,
        sizeof(anonymous_source) - 1, "test/js/interp_esm/anonymous-default.mjs", NULL);
    ASSERT_FALSE(item_is_error(anonymous));
    Item default_function = js_get_key_default(anonymous, js_make_string("default"));
    ASSERT_FALSE(item_is_error(default_function));
    Item called = js_call_function(default_function, make_js_undefined(), NULL, 0);
    ASSERT_FALSE(item_is_error(called));
    EXPECT_EQ(js_strict_equal(called, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InstantiatesHoistedExportsBeforeCircularDependencies) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "import answer from './circular-a.mjs'; export default answer;";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/circular-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("default")), flt2it(42.0)).item, b2it(true));
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/circular-a.mjs"),
        nullptr);
    ASSERT_NE(module_get_for_runtime(&runtime, "test/js/interp_esm/circular-b.mjs"),
        nullptr);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RejectsAmbiguousStarExportsBeforeModuleBodyExecution) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "export * from './duplicate-first.mjs'; "
        "export * from './duplicate-second.mjs'; "
        "globalThis.__interp_ambiguous_star_body = true;";
    Item result = js_interp_execute_es_module_source(&runtime, source,
        sizeof(source) - 1, "test/js/interp_esm/ambiguous-star.mjs", NULL);

    EXPECT_TRUE(item_is_error(result));
    EXPECT_EQ(js_has_own_property(js_get_global_this(),
        js_make_string("__interp_ambiguous_star_body")).item, b2it(false));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ImportsLambdaModulesThroughTheSharedRegistry) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "import { increment } from './lambda_dep.ls'; "
        "export default increment(41);";
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "ast", 1), 0);
    Item namespace_obj = transpile_js_to_mir(&runtime, source,
        "test/js/interp_esm/lambda-main.mjs", NULL);
    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);

    ASSERT_FALSE(item_is_error(namespace_obj));
    EXPECT_EQ(js_strict_equal(js_get_key_default(namespace_obj,
        js_make_string("default")), flt2it(42.0)).item, b2it(true));
    ModuleDescriptor* lambda_module = module_get_for_runtime(&runtime,
        "test/js/interp_esm/lambda_dep.ls");
    ASSERT_NE(lambda_module, nullptr);
    EXPECT_STREQ(lambda_module->source_lang, "lambda");

    runtime_cleanup(&runtime);
}
static void check_resident_lambda_exports(bool satellite) {
    Runtime runtime={};runtime_init(&runtime);LambdaTier saved=lambda_tier_selected();lambda_tier_set(LAMBDA_TIER_INTERP);
    char path[]="test/js/interp_esm/resident-lambda-main.ls";
    Input* initial=run_script_mir(&runtime,"import dep: .mod_resident_lambda\ndep.increment(40)\n",path,false);
    lambda_tier_set(saved);ASSERT_NE(initial,nullptr);ASSERT_EQ(get_type_id(initial->root),LMD_TYPE_INT);EXPECT_EQ(it2i(initial->root),41);
    Script* module=load_script(&runtime,"test/js/interp_esm/mod_resident_lambda.ls",nullptr,true);ASSERT_NE(module,nullptr);
    ASSERT_TRUE(module->interp_supported);ASSERT_TRUE(module->module_initialized);ASSERT_EQ(module->jit_context,nullptr);
    auto module_id=module->module_state_id;auto slots=module->interp_slab_count;
    {
    RootFrame roots(1);Rooted<Item> retained(roots,ItemNull);
    void* anchor=nullptr;
    if(satellite) {
        AstFuncNode* definition=nullptr;auto* ast=(AstScript*)module->ast_root;
        for(NameEntry* binding=ast->global_vars->first;binding;binding=binding->next)
            if(binding->name&&!strcmp(binding->name->chars,"increment")){definition=(AstFuncNode*)binding->node;break;}
        ASSERT_NE(definition,nullptr);void* entry=nullptr;ASSERT_TRUE(lambda_mvp_compile_function(&runtime,module,definition,&entry));
        anchor=module->jit_context;ASSERT_NE(anchor,nullptr);ASSERT_NE(entry,nullptr);
        retained.set(Item{.function=to_fn_named(nullptr,1,"retained_increment")});retained.get().function->def_module=module;
        lambda_function_set_type(retained.get().function,(TypeFunc*)definition->type);lambda_function_publish_boxed_entry(retained.get().function,definition,entry);
    }
    const char* source=satellite?"import {offset} from './mod_resident_lambda.ls'; export default offset(20.5);":
        "import {increment} from './mod_resident_lambda.ls'; export default increment(41);";
    JsExecutionBackendScope backend("ast");Item ns=transpile_js_to_mir(&runtime,source,"test/js/interp_esm/resident-main.mjs",nullptr);
    ASSERT_FALSE(item_is_error(ns));EXPECT_EQ(js_strict_equal(js_get_key_default(ns,js_make_string("default")),flt2it(42)).item,b2it(true));
    EXPECT_TRUE(module->interp_supported);EXPECT_NE(module->jit_context,nullptr);EXPECT_EQ(module->module_state_id,module_id);EXPECT_EQ(module->interp_slab_count,slots);
    auto exports_context=module->jit_context;
    EXPECT_EQ(load_script_mir_direct(&runtime,"test/js/interp_esm/mod_resident_lambda.ls",nullptr,true),module);
    EXPECT_EQ(module->jit_context,exports_context);
    if(satellite){EXPECT_NE(module->jit_context,anchor);Item called=fn_call1(retained.get().function,Item{.item=i2it(43)});EXPECT_EQ(get_type_id(called),LMD_TYPE_INT);EXPECT_EQ(it2i(called),44);}
    Item arguments[]={{.item=i2it(43)}};Item called=interp_call_module_export(&runtime,module,"increment",arguments,1);
    EXPECT_EQ(get_type_id(called),LMD_TYPE_INT);EXPECT_EQ(it2i(called),44);
    }
    runtime_cleanup(&runtime);
}
TEST(JsInterpreter, ResidentLambdaAstExportsPreserveTheirInitializedSlabAndCallbacks) {check_resident_lambda_exports(false);}
TEST(JsInterpreter, ResidentLambdaAstExportsRetainPublishedSatelliteCode) {check_resident_lambda_exports(true);}

TEST(JsInterpreter, ExecutesControlFlowAndPropertyReferences) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let total = 0; for (let i = 0; i < 6; i++) { "
        "if (i === 3) continue; total += i; } "
        "let state = { total: total }; state.answer = state.total + 2; state.answer;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "control-flow.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(14.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EvaluatesLegacyForInInitializerBeforeRightHandSide) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var first = (function() { var effects = 0; "
        "for (var value = ++effects in {}); return effects; })(); "
        "var second = (function() { var stored; "
        "for (var value = 0 in stored = value, {}); return stored; })(); "
        "var third = (function() { for (var value = 0 in {}); return value; })(); "
        "var fourth = (function() { var effects = 0, iterations = 0, stored; "
        "for (var value = (++effects, -1) in stored = value, {a: 0, b: 1, c: 2}) "
        "{ ++iterations; } return (stored === -1 ? 1 : 0) + "
        "(effects === 1 ? 2 : 0) + (iterations === 3 ? 4 : 0); })(); "
        "[first, second, third, fourth];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "legacy-for-in.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, flt2it(1.0).item);
    EXPECT_EQ(js_elements_get_int(result, 1).item, flt2it(0.0).item);
    EXPECT_EQ(js_elements_get_int(result, 2).item, flt2it(0.0).item);
    EXPECT_EQ(js_elements_get_int(result, 3).item, flt2it(7.0).item);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExecutesThrowCatchAndFinallyCompletions) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let caught = 0; try { throw 40; } catch (value) { caught = value + 2; } "
        "finally { caught += 1; } caught;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "completion.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(43.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesArrowLexicalThisAcrossTheSharedCallKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let object = { value: 40, make: function() { return () => this.value + 2; } }; "
        "var callback = object.make(); callback();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "arrow-this.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EvaluatesObjectMethodsWithTheSharedThisCallPath) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let point = { value: 40, add(extra) { return this.value + extra; } }; "
        "point.add(2);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "object-method.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DefinesObjectAccessorsThroughTheSharedPropertyKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let point = { raw: 40, get answer() { return this.raw + 2; }, "
        "set answer(value) { this.raw = value - 2; } }; point.answer = 44; point.answer;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "object-accessor.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(44.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, KeepsAccessorCellsVirtualAndAliveAcrossCollection) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let point = { get answer() { return 42; } }; point;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "virtual-accessor-cell.js", NULL);

    ASSERT_EQ(get_type_id(result), LMD_TYPE_MAP);
    PersistentRooted<Item> point_root(result);
    ASSERT_TRUE(point_root.valid());
    ShapeEntry* entry = js_find_shape_entry(point_root.get(), "answer", 6);
    ASSERT_NE(entry, nullptr);
    ASSERT_TRUE(jspd_is_accessor(entry));
    EXPECT_EQ(entry->byte_offset, -1);
    ASSERT_NE(entry->accessor, nullptr);

    heap_gc_collect();
    Item answer = js_get_key_default(point_root.get(), js_name_item("answer", 6));
    ASSERT_FALSE(item_is_error(answer));
    EXPECT_EQ(js_strict_equal(answer, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

// Parked scopes are carrier edges, never process-wide roots (D6.1.1).
TEST(JsInterpreter, AbandonedParkedScopesDoNotRegisterGlobalRoots) {
    const char* bodies[] = {
        "(function(){ function* g(){ {let big = new Array(128).fill(7); yield big[0];} } "
        "for(let i=0;i<8;i++){let it=g();it.next();it=null;} })(); true;",
        "(function(){ async function g(){ {let big = new Array(128).fill(7); "
        "await new Promise(function(){}); return big[0];} } "
        "for(let i=0;i<8;i++) g(); })(); true;"
    };
    for (const char* source : bodies) {
        JsExecutionBackendScope backend("ast");
        Runtime runtime = {};
        runtime_init(&runtime);
        ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, "0;", 2,
            "parked-roots-bootstrap.js", NULL)));
        gc_heap_t* gc = runtime_heap(&runtime)->gc;
        int before = gc->object_root_count;
        Item result = js_interp_execute_source(&runtime, source, strlen(source),
            "parked-roots.js", NULL);
        EXPECT_FALSE(item_is_error(result));
        EXPECT_EQ(gc->object_root_count, before);
        for (int pass = 0; pass < 3; pass++) heap_gc_collect();
        EXPECT_EQ(gc->object_root_count, before);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, KeepsImmortalArrayPropertiesRootedAcrossCollection) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char bootstrap[] = "0;";
    ASSERT_FALSE(item_is_error(js_interp_execute_source(&runtime, bootstrap,
        sizeof(bootstrap) - 1, "immortal-array-bootstrap.js", NULL)));

    Pool* pool = runtime_heap(&runtime)->pool;
    ASSERT_NE(pool, nullptr);
    Array* array = array_pooled(pool);
    ASSERT_NE(array, nullptr);
    Item array_item = {.array = array};
    Item key = js_name_item("payload", 7);
    {
        RootFrame roots(1);
        Rooted<Item> payload_root(roots, js_new_object());
        ASSERT_EQ(get_type_id(payload_root.get()), LMD_TYPE_MAP);
        ASSERT_FALSE(item_is_error(js_set_key_default(array_item, key,
            payload_root.get())));
    }

    // The companion map is reachable only through the immortal array handle.
    for (int pass = 0; pass < 4; pass++) heap_gc_collect();
    Item payload = js_get_key_default(array_item, key);
    EXPECT_EQ(get_type_id(payload), LMD_TYPE_MAP);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ConvertsAccessorDescriptorsBetweenVirtualAndDataStorage) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char install_source[] =
        "let point = { answer: 1 }; "
        "Object.defineProperty(point, 'answer', { "
        "get() { return 42; }, configurable: true }); point;";
    Item point = js_interp_execute_source(&runtime, install_source,
        sizeof(install_source) - 1, "virtual-accessor-convert.js", NULL);

    ASSERT_EQ(get_type_id(point), LMD_TYPE_MAP);
    PersistentRooted<Item> point_root(point);
    ASSERT_TRUE(point_root.valid());
    ShapeEntry* entry = js_find_shape_entry(point_root.get(), "answer", 6);
    ASSERT_NE(entry, nullptr);
    EXPECT_TRUE(jspd_is_accessor(entry));
    EXPECT_EQ(entry->byte_offset, -1);
    ASSERT_NE(entry->accessor, nullptr);
    EXPECT_EQ(js_strict_equal(js_get_key_default(point_root.get(),
        js_name_item("answer", 6)), flt2it(42.0)).item, b2it(true));

    const char materialize_source[] =
        "Object.defineProperty(point, 'answer', { value: 9, writable: true, "
        "enumerable: true, configurable: true }); point;";
    point_root.set(js_interp_execute_source(&runtime, materialize_source,
        sizeof(materialize_source) - 1, "virtual-accessor-materialize.js", NULL));

    ASSERT_EQ(get_type_id(point_root.get()), LMD_TYPE_MAP);
    entry = js_find_shape_entry(point_root.get(), "answer", 6);
    ASSERT_NE(entry, nullptr);
    EXPECT_FALSE(jspd_is_accessor(entry));
    EXPECT_GE(entry->byte_offset, 0);
    EXPECT_EQ(entry->accessor, nullptr);
    EXPECT_EQ(js_strict_equal(js_get_key_default(point_root.get(),
        js_name_item("answer", 6)), flt2it(9.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ConstructsOrdinaryFunctionsThroughTheCommonCallKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function Point(value) { this.value = value; } "
        "let point = new Point(40); point.value + 2;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "construct.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InvokesInterpretedCallbacksFromNativeBuiltins) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let values = [20, 21]; "
        "values.map(value => value + 1).reduce((sum, value) => sum + value, 0);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "native-callback.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(43.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesStrictPrimitiveReceiverAcrossIntrinsicCallbacks) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "\"use strict\"; "
        "Boolean.prototype.toString = function() { return typeof this; }; "
        "var direct = [true, false].toLocaleString(); "
        "Object.defineProperty(Boolean.prototype, 'toString', { get: function() { "
        "var receiver_type = typeof this; return function() { return receiver_type; }; } }); "
        "var getter = [true, false].toLocaleString(); "
        "[direct, getter];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "strict-primitive-receiver.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0),
        js_make_string("boolean,boolean")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1),
        js_make_string("boolean,boolean")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ObservesInheritedBigIntWrapperCoercionAccessors) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "const BigIntToString = BigInt.prototype.toString; "
        "let gets = 0; let calls = 0; "
        "const stringify = function() { ++calls; return `${BigIntToString.call(this)}foo`; }; "
        "Object.defineProperty(BigInt.prototype, 'toString', { get: function() { "
        "++gets; return stringify; } }); "
        "const boxed = Object(1n); "
        "const default_value = '' + boxed; "
        "const string_value = `${boxed}`; "
        "[default_value === '1', string_value === '1foo', gets === 1, calls === 1];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "bigint-wrapper-coercion.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    for (int index = 0; index < 4; index++) {
        EXPECT_EQ(js_elements_get_int(result, index).item, b2it(true))
            << "BigInt wrapper coercion result index " << index;
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DelegatesAstGeneratorYieldsThroughTheSharedAsyncProtocol) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function* inner() { yield 40; yield 2; } "
        "function* outer() { yield* inner(); } "
        "var sync = outer(); var first = sync.next(); var second = sync.next(); "
        "var complete = sync.next(); "
        "async function* asyncOuter() { yield* inner(); } "
        "var asyncNext = asyncOuter().next(); "
        "[first.value === 40, !first.done, second.value === 2, !second.done, "
        "complete.done, asyncNext instanceof Promise];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "generator-delegation.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    for (int index = 0; index < 6; index++) {
        EXPECT_EQ(js_elements_get_int(result, index).item, b2it(true))
            << "generator delegation result index " << index;
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ForwardsAstGeneratorReturnThroughDelegatedIterator) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var returnGets = 0; var iterable = { next: function() { return { value: 1, done: false }; }, "
        "get return() { returnGets += 1; return null; } }; "
        "iterable[Symbol.iterator] = function() { return iterable; }; "
        "function* outer() { yield* iterable; } "
        "var iterator = outer(); iterator.next(); var result = iterator.return(2); "
        "[result.value, result.done, returnGets];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "generator-delegation-return.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(2.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 1).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2), flt2it(1.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ClosesAstGeneratorsFromForOfWithoutReplayingPriorStatements) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var started = 0; var finalized = 0; "
        "function* values() { started += 1; try { yield; } finally { finalized += 1; } } "
        "var iterator = values(); for (var value of iterator) { break; } [started, finalized];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "generator-for-of-close.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(1.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ReplaysNestedGeneratorYieldsBeforeAdvancingTheStatementList) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function* nested() { yield yield 1; } "
        "var iter = nested(); var first = iter.next(); var second = iter.next(3); "
        "var third = iter.next(); "
        "[first.value, first.done, second.value, second.done, third.value, third.done];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "nested-generator-yield.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 1).item, b2it(false));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2), flt2it(3.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 3).item, b2it(false));
    EXPECT_EQ(get_type_id(js_elements_get_int(result, 4)), LMD_TYPE_UNDEFINED);
    EXPECT_EQ(js_elements_get_int(result, 5).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ReplaysPriorNestedGeneratorInputsThroughSpreadExpressions) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var calls = 0; var nested = function*() { calls += 1; yield [...yield yield]; }; "
        "var iter = nested(); var first = iter.next(); "
        "var second = iter.next(['a', 'b', 'c']); var third = iter.next(second.value); "
        "[first.value, first.done, second.value, second.done, third.value, third.done, calls];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "nested-generator-yield-spread.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(get_type_id(js_elements_get_int(result, 0)), LMD_TYPE_UNDEFINED);
    EXPECT_EQ(js_elements_get_int(result, 1).item, b2it(false));
    EXPECT_EQ(js_array_length(js_elements_get_int(result, 2)), 3);
    EXPECT_EQ(js_elements_get_int(result, 3).item, b2it(false));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(js_elements_get_int(result, 4), 0),
        js_make_string("a")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(js_elements_get_int(result, 4), 2),
        js_make_string("c")).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 5).item, b2it(false));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 6), flt2it(1.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AppliesArrayHoleSemanticsThroughNativeCallbacks) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var copy = [0, 1, , , 1]; copy.copyWithin(0, 1, 4); "
        "var copied_holes = copy[0] === 1 && copy[4] === 1 && "
        "!copy.hasOwnProperty(1) && !copy.hasOwnProperty(2) && !copy.hasOwnProperty(3); "
        "var deleted_before_hole = false; "
        "var deleted_array = [0, , 2]; "
        "Object.defineProperty(deleted_array, '0', { get: function() { "
        "delete Array.prototype[1]; return 0; }, configurable: true }); "
        "Array.prototype[1] = 1; "
        "var deleted_result = deleted_array.every(function(value, index) { "
        "deleted_before_hole = true; return index !== 1; }); "
        "delete Array.prototype[1]; "
        "var added_array = [0, , 2]; "
        "Object.defineProperty(added_array, '0', { get: function() { "
        "Object.defineProperty(Array.prototype, '1', { get: function() { return 6.99; }, "
        "configurable: true }); return 0; }, configurable: true }); "
        "var added_result = added_array.every(function(value, index) { "
        "return index !== 1 || value !== 6.99; }); "
        "delete Array.prototype[1]; "
        "Object.defineProperty(Array.prototype, '0', { get: function() { return 11; }, "
        "configurable: true }); "
        "var inherited_accessor_result = [,,,].every(function(value, index) { "
        "return index !== 0 || value !== 11; }); "
        "delete Array.prototype[0]; "
        "Array.prototype[1] = 13; "
        "var inherited_data_result = [,,,].every(function(value, index) { "
        "return index !== 1 || value !== 13; }); "
        "delete Array.prototype[1]; "
        "[copied_holes, deleted_result, deleted_before_hole, !added_result, "
        "!inherited_accessor_result, !inherited_data_result];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "array-holes.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    for (int index = 0; index < 6; index++) {
        EXPECT_EQ(js_elements_get_int(result, index).item, b2it(true))
            << "array-hole result index " << index;
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, KeepsDeclarationAndShadowedClosureBindingIdentity) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let declaration = identity; function identity() { return 1; } "
        "let first; let second; let third; "
        "for (let i = 0; i < 3; i++) { "
        "if (i === 0) first = () => i; "
        "if (i === 1) second = () => i; "
        "if (i === 2) third = () => i; } "
        "function make(value) { var outer = () => value; { let value = 7; "
        "var inner = () => value; return [outer, inner]; } } var pair = make(3); "
        "[(declaration === identity ? 0 : 1000) + first() * 100 + second() * 10 + third(), "
        "pair[0]() * 10 + pair[1]()];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "iteration-closure.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(12.0)).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(37.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, BindsUnbracedAnnexBFunctionSelfReferencesLexically) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "if (false) function _f() {} else function f() { initial = f; f = 123; }";
    JsScript* script = js_interp_prepare_script(&runtime, source, sizeof(source) - 1,
        "annexb-branch.js");
    ASSERT_NE(script, nullptr);

    JsIfNode* conditional = (JsIfNode*)((JsProgramNode*)script->ast_root)->body;
    ASSERT_NE(conditional, nullptr);
    ASSERT_NE(conditional->alternate_vars, nullptr);
    ASSERT_NE(conditional->alternate, nullptr);
    JsFunctionNode* function = (JsFunctionNode*)conditional->alternate;
    ASSERT_NE(function->name, nullptr);
    EXPECT_EQ(function->name->len, 1u);
    EXPECT_EQ(function->name->chars[0], 'f');
    EXPECT_EQ(function->vars->parent, conditional->alternate_vars);
    ASSERT_NE(function->body, nullptr);
    JsBlockNode* body = (JsBlockNode*)function->body;
    ASSERT_NE(body->statements, nullptr);
    ASSERT_NE(body->statements->next, nullptr);

    NameEntry* branch_f = nullptr;
    for (NameEntry* entry = conditional->alternate_vars->first; entry; entry = entry->next) {
        if (entry->name && entry->name->len == 1 && entry->name->chars[0] == 'f') {
            branch_f = entry;
            break;
        }
    }
    ASSERT_NE(conditional->alternate_vars->first, nullptr);
    ASSERT_NE(branch_f, nullptr);
    JsAssignmentNode* first = (JsAssignmentNode*)((JsExpressionStatementNode*)
        body->statements)->expression;
    JsAssignmentNode* second = (JsAssignmentNode*)((JsExpressionStatementNode*)
        body->statements->next)->expression;
    ASSERT_NE(first->right, nullptr);
    ASSERT_NE(second->left, nullptr);
    EXPECT_EQ(((JsIdentifierNode*)first->right)->entry, branch_f);
    EXPECT_EQ(((JsIdentifierNode*)second->left)->entry, branch_f);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AppliesAnnexBVarCompanionOnlyWhenNoLexicalConflictExists) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char loop_source[] =
        "(0,eval)('for (let f in { key: 0 }) {{ function f() {} }}'); typeof f;";
    Item loop_result = js_interp_execute_source(&runtime, loop_source,
        sizeof(loop_source) - 1, "annexb-loop-conflict.js", NULL);
    ASSERT_FALSE(item_is_error(loop_result));
    EXPECT_EQ(js_strict_equal(loop_result, js_make_string("undefined")).item, b2it(true));

    const char catch_source[] =
        "(0,eval)('try { throw 0; } catch (f) {{ function f() {} }}'); typeof f;";
    Item catch_result = js_interp_execute_source(&runtime, catch_source,
        sizeof(catch_source) - 1, "annexb-catch-exception.js", NULL);
    ASSERT_FALSE(item_is_error(catch_result));
    EXPECT_EQ(js_strict_equal(catch_result, js_make_string("function")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EvaluatesSloppyCallAssignmentTargetsBeforeReferenceError) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var fCalled = 0; var gCalled = 0; "
        "function f() { fCalled++; return {}; } function g() { gCalled++; return 1; } "
        "var compound = false; try { f() += g(); } catch (error) { compound = error instanceof ReferenceError; } "
        "var update = false; try { f()++; } catch (error) { update = error instanceof ReferenceError; } "
        "var forIn = false; try { for (f() in [1]) {} } catch (error) { forIn = error instanceof ReferenceError; } "
        "var forOf = false; try { for (f() of [1]) {} } catch (error) { forOf = error instanceof ReferenceError; } "
        "compound && update && forIn && forOf && fCalled === 4 && gCalled === 0;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "annexb-call-assignment-target.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, CreatesDynamicFunctionWithHtmlCloseCommentParameter) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var created = Function('\\n-->', ''); typeof created === 'function' && created.length === 0;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "dynamic-html-close-comment.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RejectsDynamicFunctionHtmlCloseCommentWithoutLineTerminator) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var caught; try { Function('-->', ''); } catch (error) { caught = error; } "
        "caught instanceof SyntaxError && caught.constructor === SyntaxError;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "dynamic-html-close-comment-invalid.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ThrowsCatchableSyntaxErrorsForInvalidDynamicFunctionBodies) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var duplicate = false; var restricted = false; "
        "try { Function('a', 'a', '\"use strict\";'); } "
        "catch (error) { duplicate = error instanceof SyntaxError; } "
        "try { Function('eval', '\"use strict\";'); } "
        "catch (error) { restricted = error instanceof SyntaxError; } "
        "duplicate && restricted;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "dynamic-function-early-error.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EnforcesConstAssignmentsThroughSharedEnvironmentCells) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let outcome = 0; { const value = 1; "
        "try { value = 2; } catch (error) { outcome = 42; } } outcome;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "const-binding.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResolvesLaterLexicalBindingsToTheirTdzCells) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let value = 99; function test() { try { var observed = value; } "
        "catch (error) { return 42; } let value = 1; return observed; } test();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "tdz-binding.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesTypeofAndTdzAbruptCompletionOrder) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let side = 0; let type = typeof missing; { try { local += (side = 42); } "
        "catch (error) {} let local = 1; } (type === 'undefined' ? 10 : 0) + side;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "typeof-tdz.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(10.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExecutesSwitchInItsSharedLexicalEnvironment) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let selected = 0; switch (2) { case 1: selected = 100; break; "
        "case 2: let base = 40; selected = base; default: selected += 2; break; } selected;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "switch.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RoutesLabeledLoopCompletionsThroughTheAstStack) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let count = 0; outer: for (let row = 0; row < 3; row++) { "
        "for (let column = 0; column < 2; column++) { count++; "
        "if (row === 1) continue outer; if (row === 2) break outer; } } count;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "labels.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(4.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, UsesSharedObjectEnvironmentRecordsForWith) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let value = 0; let scope = { value: 40 }; with (scope) { value += 2; } "
        "value + scope.value;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "with.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainsWithObjectEnvironmentForEscapedAstClosures) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let callback; let scope = { value: 40 }; "
        "with (scope) { callback = () => value + 2; } callback();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "with-closure.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExecutesSynchronousIteratorLoopsWithLexicalCells) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let captured; for (let value of [40]) { captured = () => value; } captured() + 2;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "iterator-loops.js", NULL);

    ASSERT_EQ(js_test_source_script_count(runtime), 1);
    EXPECT_TRUE(js_interp_script_is_supported((JsScript*)runtime.scripts->data[0]));
    EXPECT_FALSE(item_is_error(result));
    if (!item_is_error(result)) {
        EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExecutesForInThroughSharedPropertyRuntime) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let entries = { first: 40, second: 2 }; let count = 0; "
        "for (let key in entries) { count += entries[key]; } count;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "for-in.js", NULL);

    EXPECT_FALSE(item_is_error(result));
    if (!item_is_error(result)) {
        EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EvaluatesTemplateSubstitutionsWithJavaScriptCoercion) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "let value = 40; `value=${value + 2}`;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "template.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, js_make_string("value=42")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, CallsTaggedTemplatesThroughTheSharedFunctionRuntime) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function tag(parts, value) { return parts[0] + value + parts.raw[1]; } "
        "tag`answer=${40 + 2}!`;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "tagged-template.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, js_make_string("answer=42!")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExpandsArrayObjectAndCallSpreadThroughRuntimeHelpers) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function sum(a, b, c) { return a + b + c; } let values = [40]; "
        "let array = [...values, 2]; let base = { answer: 2 }; "
        "let copy = { ...base }; sum(...[20, 21], 1) + array[0] + copy.answer;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "spread.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(84.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, BindsDestructuringDefaultsAndRestInSharedCells) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let [first = 20, second = 21, ...tail] = [20, 21, 1]; "
        "let { answer, bonus = 2, ...remaining } = { answer: 40, extra: 1 }; "
        "first + second + tail[0] + answer + bonus + remaining.extra;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "destructuring.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(85.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InfersNamesForAnonymousDestructuringDefaults) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let [arrow = () => {}, ordinary = function() {}, generator = function*() {}, "
        "classValue = class {}, namedClass = class Explicit {}, "
        "staticName = class { static name() {} }] = []; "
        "let { property: objectArrow = () => {} } = {}; "
        "let staticMethodClass = [class { static name() {} }][0]; "
        "let parameterNames = (([parameterClass = class {}, "
        "parameterNamed = class ExplicitParameter {}, "
        "parameterStatic = class { static name() {} }]) => "
        "[parameterClass.name, parameterNamed.name, "
        "parameterStatic.name !== 'parameterStatic'])([]); "
        "var assignedParameterFunction; "
        "assignedParameterFunction = ([assignedClass = class {}, "
        "assignedNamed = class ExplicitAssigned {}, "
        "assignedStatic = class { static name() {} }]) => "
        "[assignedClass.name, assignedNamed.name, "
        "assignedStatic.name !== 'assignedStatic']; "
        "let assignedParameterNames = assignedParameterFunction([]); "
        "[arrow.name, ordinary.name, generator.name, classValue.name, objectArrow.name, "
        "namedClass.name, staticName.name !== 'staticName', "
        "typeof staticMethodClass.name === 'function', parameterNames[0], "
        "parameterNames[1], parameterNames[2], assignedParameterNames[0], "
        "assignedParameterNames[1], assignedParameterNames[2]];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "destructuring-default-names.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), js_make_string("arrow")).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), js_make_string("ordinary")).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2), js_make_string("generator")).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 3), js_make_string("classValue")).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 4), js_make_string("objectArrow")).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 5), js_make_string("Explicit")).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 6).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 7).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 8),
        js_make_string("parameterClass")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 9),
        js_make_string("ExplicitParameter")).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 10).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 11),
        js_make_string("assignedClass")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 12),
        js_make_string("ExplicitAssigned")).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 13).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InfersCallableNamesAtEvaluationBoundaries) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let declared = function() {}; let assigned; assigned = function*() {}; "
        "let object = { value: () => {}, method() {}, get reader() { return 1; }, "
        "set writer(value) {} }; class Named { method() {} get reader() { return 1; } "
        "set writer(value) {} static method() {} static value = function() {} } "
        "let objectReader = Object.getOwnPropertyDescriptor(object, 'reader').get; "
        "let objectWriter = Object.getOwnPropertyDescriptor(object, 'writer').set; "
        "let classReader = Object.getOwnPropertyDescriptor(Named.prototype, 'reader').get; "
        "let classWriter = Object.getOwnPropertyDescriptor(Named.prototype, 'writer').set; "
        "[declared.name, assigned.name, object.value.name, object.method.name, "
        "objectReader.name, objectWriter.name, Named.prototype.method.name, "
        "classReader.name, classWriter.name, Named.method.name, Named.value.name];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "callable-names.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    const char* expected[] = {"declared", "assigned", "value", "method", "get reader",
        "set writer", "method", "get reader", "set writer", "method", "value"};
    for (int index = 0; index < (int)(sizeof(expected) / sizeof(expected[0])); index++) {
        EXPECT_EQ(js_strict_equal(js_elements_get_int(result, index),
            js_make_string(expected[index])).item, b2it(true));
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AssignsClassMethodNamesFromEvaluatedKeys) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let named = Symbol('method'); let anonymous = Symbol(); class C { "
        "[named]() {} [anonymous]() {} static [named]() {} static [anonymous]() {} } "
        "[C.prototype[named].name, C.prototype[anonymous].name, C[named].name, "
        "C[anonymous].name];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "class-computed-method-names.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    const char* expected[] = {"[method]", "", "[method]", ""};
    for (int index = 0; index < (int)(sizeof(expected) / sizeof(expected[0])); index++) {
        EXPECT_EQ(js_strict_equal(js_elements_get_int(result, index),
            js_make_string(expected[index])).item, b2it(true));
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesWithVarInitializerReference) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var object = { value: 'initial' }; "
        "var erase = function() { delete object.value; return 'replacement'; }; "
        "with (object) { var value = erase(); } "
        "[typeof value, object.value];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "with-var-initializer-reference.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0),
        js_make_string("undefined")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1),
        js_make_string("replacement")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResolvesClosureLocalsBeforeCapturedWithBindings) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var object = { value: 'outer' }; with (object) { "
        "var closure = function() { var value = 'inner'; return [value, object.value]; }; } "
        "closure();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "with-closure-local-binding.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0),
        js_make_string("inner")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1),
        js_make_string("outer")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesNamedFunctionExpressionSelfBindings) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let sloppy = function Self() { Self = 1; return Self; }; "
        "let evaluated = function EvalName() { eval('EvalName = 1'); return EvalName; }; "
        "let generated = function* GeneratorName() { GeneratorName = 1; return GeneratorName; }; "
        "let strictThrown = false; let strict = function StrictName() { 'use strict'; "
        "StrictName = 1; }; try { strict(); } catch (error) { strictThrown = error instanceof TypeError; } "
        "let strictGeneratorThrown = false; let strictGenerated = function* StrictGeneratorName() { "
        "'use strict'; StrictGeneratorName = 1; }; try { strictGenerated().next(); } "
        "catch (error) { strictGeneratorThrown = error instanceof TypeError; } "
        "[sloppy() === sloppy, evaluated() === evaluated, generated().next().value === generated, "
        "strictThrown, strictGeneratorThrown];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "named-function-expression-bindings.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    for (int index = 0; index < 5; index++) {
        EXPECT_EQ(js_elements_get_int(result, index).item, b2it(true));
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RequiresObjectCoercibleForEmptyObjectPatterns) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let nullThrown = false; let undefinedThrown = false; "
        "try { (({}) => {})(null); } catch (error) { nullThrown = error instanceof TypeError; } "
        "try { (({}) => {})(undefined); } catch (error) { "
        "undefinedThrown = error instanceof TypeError; } [nullThrown, undefinedThrown];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "object-pattern-coercible.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 1).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InitializesGeneratorParametersBeforeFirstResume) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let nullThrown = false; let undefinedThrown = false; "
        "function* values({}) {} "
        "try { values(null); } catch (error) { nullThrown = error instanceof TypeError; } "
        "try { values(undefined); } catch (error) { "
        "undefinedThrown = error instanceof TypeError; } [nullThrown, undefinedThrown];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "generator-parameter-instantiation.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 1).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, BindsClassMethodRestParameters) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Container { array([...values]) { return values; } "
        "object({...properties}) { return properties; } } "
        "let instance = new Container(); let array = instance.array([1, 2, 3]); "
        "let object = instance.object({value: 4}); "
        "[Array.isArray(array), array.length, array[0], array[2], object.value];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "class-method-rest-parameter.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(3.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 3), flt2it(3.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 4), flt2it(4.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AssignsDestructuringPatternsToPropertyReferences) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var target = {}; var array = [4]; var object = {value: 5}; "
        "var arrayResult = [target.element] = array; "
        "var objectResult = ({...target.rest} = object); "
        "for ([target.loopElement] of [[6]]) {} "
        "[target.element, target.rest.value, arrayResult === array, "
        "objectResult === object, target.loopElement];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "destructuring-property-assignment.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(4.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(5.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 2).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 3).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 4), flt2it(6.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, TreatsSloppyYieldAsIdentifierOutsideGenerators) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var yield = 9; var value; [value = yield] = []; value;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "sloppy-yield-identifier.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(9.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, KeepsSelfReferentialDefaultParametersInTdz) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var outer = 0; var calls = 0; var caught = false; "
        "var f = function(value = value) { calls += 1; }; "
        "try { f(); } catch (error) { caught = error instanceof ReferenceError; } "
        "[caught, calls];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "self-referential-default-parameter.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(0.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SealsLexicalSlotsBeforeActivation) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function outer(first) { let local = first; return local + 1; } outer(4);";
    JsScript* script = js_interp_prepare_script(&runtime, source, sizeof(source) - 1,
        "sealed-lexical-slots.js", false);

    ASSERT_NE(script, nullptr);
    ASSERT_NE(script->global_scope, nullptr);
    EXPECT_TRUE(script->global_scope->binding_slots_planned);
    EXPECT_EQ(script->global_scope->binding_slot_count, 1u);
    JsProgramNode* program = (JsProgramNode*)script->ast_root;
    ASSERT_NE(program, nullptr);
    ASSERT_NE(program->body, nullptr);
    ASSERT_EQ(program->body->node_type, AST_NODE_FUNC);
    JsFunctionNode* outer = (JsFunctionNode*)program->body;
    ASSERT_NE(outer->vars, nullptr);
    EXPECT_TRUE(outer->vars->binding_slots_planned);
    EXPECT_EQ(outer->vars->binding_slot_count, 1u);
    JsBlockNode* body = (JsBlockNode*)outer->body;
    ASSERT_NE(body, nullptr);
    ASSERT_NE(body->vars, nullptr);
    EXPECT_TRUE(body->vars->binding_slots_planned);
    EXPECT_EQ(body->vars->binding_slot_count, 1u);

    Item result = js_interp_execute_script(&runtime, script, NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(5.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SealsSyntheticFieldInitializerSlotsBeforeActivation) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "class Box { value = 3; } new Box().value;";
    JsScript* script = js_interp_prepare_script(&runtime, source, sizeof(source) - 1,
        "sealed-field-initializer-slots.js", false);

    ASSERT_NE(script, nullptr);
    JsProgramNode* program = (JsProgramNode*)script->ast_root;
    ASSERT_NE(program, nullptr);
    ASSERT_NE(program->body, nullptr);
    ASSERT_EQ(program->body->node_type, AST_NODE_CLASS);
    JsClassNode* box = (JsClassNode*)program->body;
    ASSERT_NE(box->body, nullptr);
    JsBlockNode* class_body = (JsBlockNode*)box->body;
    ASSERT_NE(class_body->statements, nullptr);
    ASSERT_EQ(class_body->statements->node_type, AST_NODE_FIELD);
    JsFunctionNode* initializer = js_script_field_initializer_ensure(script,
        (JsFieldDefinitionNode*)class_body->statements);
    ASSERT_NE(initializer, nullptr);
    ASSERT_NE(initializer->vars, nullptr);
    EXPECT_TRUE(initializer->vars->binding_slots_planned);
    EXPECT_EQ(initializer->vars->binding_slot_count, 0u);

    Item result = js_interp_execute_script(&runtime, script, NULL);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(3.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ReusesParameterRootWindowAcrossOrdinaryAndGeneratorCalls) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function ordinary(first = { value: 1 }, second = { value: 2 }, ...rest) { "
        "return first.value + second.value + rest.length; } "
        "function* suspended(first = { value: 3 }, second = { value: 4 }, ...rest) { "
        "yield first.value + second.value + rest.length; } "
        "var ordinary_result = ordinary(undefined, undefined, 7, 8); "
        "var iterator = suspended(undefined, undefined, 9, 10, 11); "
        "[ordinary_result, iterator.next().value];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "parameter-root-window.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(5.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(10.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResumesGeneratorDestructuringWithoutAdvancingIteratorsTwice) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var nextCount = 0; var returnCount = 0; var reached = 0; "
        "var iterator = { next: function() { nextCount += 1; return {done:false, "
        "value:undefined}; }, return: function() { returnCount += 1; return {}; } }; "
        "var iterable = {}; iterable[Symbol.iterator] = function() { return iterator; }; "
        "function* valueTarget() { [{} = yield] = iterable; reached += 1; } "
        "var first = valueTarget(); first.next(); var firstResult = first.return(7); "
        "var keyReturnCount = 0; var keyIterator = { return: function() { "
        "keyReturnCount += 1; return {}; } }; var keyIterable = {}; "
        "keyIterable[Symbol.iterator] = function() { return keyIterator; }; "
        "function* keyTarget() { [...{}[yield]] = keyIterable; reached += 1; } "
        "var second = keyTarget(); second.next(); var secondResult = second.return(8); "
        "[nextCount, returnCount, reached, firstResult.value, firstResult.done, "
        "keyReturnCount, secondResult.value, secondResult.done];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "generator-destructure-resume.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2), flt2it(0.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 3), flt2it(7.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 4).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 5), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 6), flt2it(8.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 7).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InjectsGeneratorThrowsThroughEnclosingTryCompletions) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function* values() { yield 1; try { yield 2; } catch (error) { yield error; } "
        "yield 3; } var iterator = values(); var first = iterator.next(); "
        "var second = iterator.next(); var marker = {}; var third = iterator.throw(marker); "
        "var fourth = iterator.next(); [first.value, second.value, third.value === marker, "
        "fourth.value, fourth.done];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "generator-throw-try-catch.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(2.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 2).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 3), flt2it(3.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 4).item, b2it(false));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PropagatesComputedObjectPatternKeyErrors) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var key, target; var caught = false; "
        "try { 0, ({ [key.value]: target } = {}); } "
        "catch (error) { caught = error instanceof TypeError; } caught;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "object-pattern-computed-key-error.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RejectsEvalVarRedeclarationInDefaultParameters) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var calls = 0; var caught = false; "
        "var f = function(value = eval('var value = 42')) { calls += 1; }; "
        "try { f(); } catch (error) { caught = error instanceof SyntaxError; } "
        "[caught, calls];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "eval-default-parameter-var.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(0.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DestructuringConsumesAndClosesIteratorsLazily) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var first = 0; var second = 0; function* values() { first += 1; "
        "yield; second += 1; } var [[,] = values()] = []; [first, second];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "lazy-destructuring.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(0.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesAbruptCompletionWhenClosingCustomIterators) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var nextCount = 0; var returnCount = 0; var caughtStep = false; "
        "var stepIterator = { next: function() { nextCount += 1; throw new Error(); }, "
        "return: function() { returnCount += 1; return {}; } }; var stepIterable = {}; "
        "stepIterable[Symbol.iterator] = function() { return stepIterator; }; "
        "try { 0, [value] = stepIterable; } catch (error) { caughtStep = true; } "
        "var bodyCount = 0; var caughtBody = false; var bodyError = new Error(); "
        "var bodyIterable = {}; "
        "bodyIterable[Symbol.iterator] = function() { return { next: function() { "
        "return { done: false, value: 0 }; }, return: 'not callable' }; }; "
        "try { for (var entry of bodyIterable) { bodyCount += 1; throw bodyError; } } "
        "catch (error) { caughtBody = error === bodyError; } "
        "[caughtStep, nextCount, returnCount, caughtBody, bodyCount];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "iterator-close-abrupt.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2), flt2it(0.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 3).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 4), flt2it(1.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PropagatesIteratorStepErrorsFromForOfDestructuring) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var nextCount = 0; var returnCount = 0; var caught = false; var iterable = {}; "
        "var iterator = { next: function() { nextCount += 1; throw new Error(); }, "
        "return: function() { returnCount += 1; return {}; } }; "
        "iterable[Symbol.iterator] = function() { return iterator; }; "
        "try { for ([value] of [iterable]) {} } catch (error) { caught = true; } "
        "[caught, nextCount, returnCount];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "for-of-destructuring-step-error.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2), flt2it(0.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EvaluatesDestructuringReferenceBeforeIteratorStep) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var log = []; function source() { log.push('source'); var iterator = { "
        "next: function() { log.push('iterator-step'); return { get done() { "
        "log.push('iterator-done'); return true; }, get value() { log.push('iterator-value'); } }; } }; "
        "var value = {}; value[Symbol.iterator] = function() { log.push('iterator'); "
        "return iterator; }; return value; } function target() { log.push('target'); "
        "return target = { set q(value) { log.push('set'); } }; } function targetKey() { "
        "log.push('target-key'); return { toString: function() { log.push('target-key-tostring'); "
        "return 'q'; } }; } ([target()[targetKey()]] = source()); log;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "destructuring-reference-order.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    const char* expected[] = {"source", "iterator", "target", "target-key",
        "iterator-step", "iterator-done", "target-key-tostring", "set"};
    ASSERT_EQ(js_array_length(result), (int64_t)(sizeof(expected) / sizeof(expected[0])));
    for (int64_t index = 0; index < js_array_length(result); index++) {
        SCOPED_TRACE(index);
        EXPECT_EQ(js_strict_equal(js_elements_get_int(result, index),
            js_make_string(expected[index])).item, b2it(true));
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AppliesLogicalAssignmentNamingAndReferenceOrder) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var andValue = 1; andValue &&= function() {}; var orValue = 0; "
        "orValue ||= (() => {}); var nullishValue; nullishValue ?" "?= class {}; "
        "var coerced = false; var caught = false; var key = { toString: function() { "
        "coerced = true; return 'key'; } }; try { null[key] &&= 1; } "
        "catch (error) { caught = error instanceof TypeError; } "
        "[andValue.name, orValue.name, nullishValue.name, caught, coerced];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "logical-assignment.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0),
        js_make_string("andValue")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1),
        js_make_string("orValue")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 2),
        js_make_string("nullishValue")).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 3).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 4).item, b2it(false));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesCompoundAssignmentReferenceAcrossDirectEval) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function test() { var x = 3; var inner = (function() { "
        "x *= (eval('var x = 2;'), 4); return x; })(); "
        "return [inner, x]; } test();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "compound-assignment-direct-eval.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(2.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(12.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, BindsPatternParametersThroughTheCommonCallKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function read([first, second = 2, ...tail], { extra = 3 }) { "
        "return first + second + tail[0] + extra; } read([20, 21, 1], { extra: 0 });";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "pattern-parameters.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesLaterParameterTdzDuringDefaultInitialization) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let calls = 0; let fn = (first = later, later) => { calls++; }; "
        "try { fn(); } catch (error) { [error instanceof ReferenceError, calls]; }";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "parameter-tdz.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_elements_get_int(result, 0).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(0.0)).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesDestructuringAssignmentValueAndCatchPatterns) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let source = [40]; let target = 0; let assigned = ([target] = source); "
        "let caught = 0; try { throw { value: 2 }; } catch ({ value }) { caught = value; } "
        "(assigned === source ? 0 : 100) + target + caught;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "pattern-assignment.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ShortCircuitsOptionalChainsAndLogicalAssignments) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let calls = 0; let missing = null; let member = missing?.method(calls = 1); "
        "let fn; let direct = fn?.(calls = 2); let value = 0; value ||= 40; "
        "value &&= value + 2; let fallback = null; fallback ?" "?= value; "
        "(member === undefined ? 1 : 0) + (direct === undefined ? 1 : 0) + calls + value + fallback;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "optional-logical.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(86.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DeletesPropertyReferencesThroughTheSharedObjectRuntime) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let value = { answer: 40 }; let deleted = delete value.answer; "
        "deleted && value.answer === undefined ? 42 : 0;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "delete.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ConstructsRegexLiteralsThroughTheSharedRuntime) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "/^ab+$/i.test('ABb');";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "regex.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ConstructsClassesThroughTheSharedFunctionAndObjectRuntime) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Point { constructor(value) { this.value = value; } "
        "add(extra) { return this.value + extra; } "
        "static forty() { return 40; } } "
        "let point = new Point(40); Point.forty() + point.add(2);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "class.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(82.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EvaluatesClassStaticsAndImplicitDerivedConstruction) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Base { constructor(value) { this.value = value; } "
        "static answer = 40; static { this.offset = 1; } } "
        "class Child extends Base { twice() { return this.value * 2; } } "
        "Base.answer + Base.offset + new Child(21).twice();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "class-inheritance.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(83.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InitializesInstanceFieldsAtSharedConstructionTime) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Point { value = 40; answer = this.value + 2; } new Point().answer;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "class-fields.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsEventLoop, BrowserFrameDrainWaitsForLoadBoundary) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = "globalThis.frameDrainProbe = 0; "
        "() => { globalThis.frameDrainProbe++; };";
    Item callback = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "frame-drain-load-boundary.js", nullptr);
    ASSERT_EQ(get_type_id(callback), LMD_TYPE_FUNC);
    {
        RootFrame roots(1);
        Rooted<Item> callback_root(roots, callback);
        js_event_loop_set_auto_close_mode(true);
        js_event_loop_set_auto_close_after_load(false);
        js_requestAnimationFrame(callback_root.get());
        js_event_loop_drain_script_turn(true, false);
        EXPECT_TRUE(js_animation_frame_has_pending());
        EXPECT_EQ(js_strict_equal(js_get_key_cstr(js_get_global_this(), "frameDrainProbe"),
            flt2it(0.0)).item, b2it(true));
        js_event_loop_set_auto_close_after_load(true);
        js_event_loop_drain_script_turn(true, false);
        EXPECT_FALSE(js_animation_frame_has_pending());
        EXPECT_EQ(js_strict_equal(js_get_key_cstr(js_get_global_this(), "frameDrainProbe"),
            flt2it(1.0)).item, b2it(true));
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, InitializesComputedSymbolClassFields) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let x = Symbol(); let y = Symbol(); class C { [x]; [y] = 42; } "
        "let instance = new C(); "
        "let xDescriptor = Object.getOwnPropertyDescriptor(instance, x); "
        "let yDescriptor = Object.getOwnPropertyDescriptor(instance, y); "
        "[Object.prototype.hasOwnProperty.call(instance, x), "
        "Object.prototype.hasOwnProperty.call(instance, y), instance[x] === undefined, "
        "instance[y] === 42, xDescriptor.enumerable, xDescriptor.writable, "
        "xDescriptor.configurable, yDescriptor.enumerable, yDescriptor.writable, "
        "yDescriptor.configurable];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "computed-symbol-class-fields.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    for (int index = 0; index < 10; index++) {
        EXPECT_EQ(js_elements_get_int(result, index).item, b2it(true));
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesLongSymbolKeysAndDescriptions) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var prefix = 'x'.repeat(127); var first_key = prefix + 'a'; "
        "var second_key = prefix + 'b'; var first = Symbol.for(first_key); "
        "var second = Symbol.for(second_key); var described = Symbol(prefix + 'c'); "
        "var empty = Symbol(''); var absent = Symbol(); var undefined_desc = Symbol(undefined); "
        "[first !== second, Symbol.keyFor(first) === first_key, "
        "Symbol.keyFor(second) === second_key, described.description === prefix + 'c', "
        "described.toString() === 'Symbol(' + prefix + 'c)', empty.description === '', "
        "absent.description === undefined, undefined_desc.description === undefined];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "long-symbol-records.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    for (int index = 0; index < 8; index++) {
        EXPECT_EQ(js_elements_get_int(result, index).item, b2it(true))
            << "long symbol record result index " << index;
    }

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, UsesCoreSymbolsForJsValueIdentity) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var absent = Symbol(); var empty = Symbol(''); "
        "var registered = Symbol.for('registry'); var local = Symbol('registry'); "
        "var o = {}; o[absent] = 1; o[empty] = 2; "
        "var seen = null; var has_seen = null; var proxy = new Proxy({}, { "
        "get: function(target, key) { seen = key; return 0; }, "
        "has: function(target, key) { has_seen = key; return true; } }); "
        "proxy[absent]; "
        "if (registered !== Symbol.for('registry') || local === registered || "
        "Symbol.iterator !== Symbol.iterator || seen !== absent || "
        "!(absent in Object.create(proxy)) || has_seen !== absent || "
        "o[absent] !== 1 || o[empty] !== 2 || !(absent in o) || "
        "Object.getOwnPropertySymbols(o).length !== 2) throw new Error(); "
        "[absent, empty, registered, local, Symbol.iterator];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "core-symbol-identity.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    Item absent_item = js_elements_get_int(result, 0);
    Item empty_item = js_elements_get_int(result, 1);
    Item registered_item = js_elements_get_int(result, 2);
    Item local_item = js_elements_get_int(result, 3);
    Item iterator_item = js_elements_get_int(result, 4);
    ASSERT_EQ(get_type_id(absent_item), LMD_TYPE_SYMBOL);
    ASSERT_EQ(get_type_id(empty_item), LMD_TYPE_SYMBOL);
    ASSERT_EQ(get_type_id(registered_item), LMD_TYPE_SYMBOL);
    ASSERT_EQ(get_type_id(local_item), LMD_TYPE_SYMBOL);
    ASSERT_EQ(get_type_id(iterator_item), LMD_TYPE_SYMBOL);

    Symbol* absent = absent_item.get_safe_symbol();
    Symbol* empty = empty_item.get_safe_symbol();
    Symbol* registered = registered_item.get_safe_symbol();
    Symbol* local = local_item.get_safe_symbol();
    Symbol* iterator = iterator_item.get_safe_symbol();
    ASSERT_NE(absent, nullptr);
    ASSERT_NE(empty, nullptr);
    ASSERT_NE(registered, nullptr);
    ASSERT_NE(local, nullptr);
    ASSERT_NE(iterator, nullptr);
    Item cached_iterator = js_well_known_symbol_key(1);
    ASSERT_EQ(get_type_id(cached_iterator), LMD_TYPE_SYMBOL);
    EXPECT_EQ(cached_iterator.item, iterator_item.item);
    EXPECT_NE(absent, empty);
    EXPECT_NE(registered, local);
    EXPECT_EQ(absent->kind, SYMBOL_JS_UNIQUE_UNDESCRIBED);
    EXPECT_EQ(empty->kind, SYMBOL_JS_UNIQUE);
    EXPECT_EQ(registered->kind, SYMBOL_JS_REGISTERED);
    EXPECT_EQ(local->kind, SYMBOL_JS_UNIQUE);
    EXPECT_EQ(iterator->kind, SYMBOL_JS_WELL_KNOWN);
    EXPECT_EQ(absent->len, 0u);
    EXPECT_EQ(empty->len, 0u);
    EXPECT_STREQ(registered->chars, "registry");
    EXPECT_STREQ(local->chars, "registry");
    EXPECT_STREQ(iterator->chars, "Symbol.iterator");
    EXPECT_NE(absent->name_id, NAME_ID_NONE);
    EXPECT_NE(iterator->name_id, NAME_ID_NONE);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DefinesClassAccessorsThroughTheSharedPropertyKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Point { constructor(value) { this.raw = value; } "
        "get answer() { return this.raw + 2; } "
        "set answer(value) { this.raw = value - 2; } } "
        "let point = new Point(40); point.answer = 44; point.answer;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "class-accessor.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(44.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExecutesSupportedAsyncGeneratorForm) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] = "let sideEffect = 0; async function* work() { yield sideEffect; } sideEffect;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "async-generator.js", NULL);

    EXPECT_FALSE(item_is_error(result));
    ASSERT_NE(runtime.scripts, nullptr);
    EXPECT_EQ(js_test_source_script_count(runtime), 1);
    EXPECT_NE(runtime.eval_context, nullptr);
    EXPECT_EQ(js_global_binding_exists(js_make_string("sideEffect")), 1);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SuspendsAsyncGeneratorAwaitsBeforeYielding) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let order = []; async function* values() { order.push('start'); "
        "let value = await Promise.resolve(1); order.push('after'); yield value; } "
        "async function run() { let iterator = values(); let pending = iterator.next(); "
        "order.push('sync'); let result = await pending; order.push('done'); "
        "return [result.value, order.join(',')]; } run();";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "async-generator-await-order.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1),
        js_make_string("start,sync,after,done")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RejectsAsyncGeneratorYieldedPromises) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "async function* values() { yield Promise.reject('rejected value'); } "
        "async function run() { try { await values().next(); return 'resolved'; } "
        "catch (value) { return value; } } run();";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "async-generator-yield-rejection.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, js_make_string("rejected value")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, IteratesAsyncGeneratorsWithForAwait) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "async function* values() { yield 40; yield 2; } "
        "async function sum() { let total = 0; "
        "for await (let value of values()) { "
        "total += await Promise.resolve(value); } return total; } "
        "sum();";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "for-await-async-generator.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResumesAsyncGeneratorForAwaitHeadYield) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let target = {}; let count = 0; "
        "async function* values() { "
        "for await ([target[yield]] of [[33]]) { count += 1; } } "
        "values();";
    Item generator = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "async-generator-for-await-head-yield.js", NULL);

    ASSERT_FALSE(item_is_error(generator));
    Item first = js_await_sync(js_generator_next(generator,
        make_js_undefined()));
    ASSERT_FALSE(item_is_error(first));
    EXPECT_EQ(js_iterator_result_value(first).item, ITEM_JS_UNDEFINED);
    EXPECT_EQ(js_iterator_result_done(first).item, b2it(false));
    JsGeneratorStateRecord* state = js_generator_get_ast_state(generator);
    ASSERT_NE(state, nullptr);
    // the body is parked in place on its own activation (RA1)
    EXPECT_NE(state->activation, nullptr);
    Item second = js_await_sync(js_generator_next(generator,
        js_make_string("key")));
    ASSERT_FALSE(item_is_error(second));
    EXPECT_EQ(js_iterator_result_value(second).item, ITEM_JS_UNDEFINED);
    EXPECT_EQ(js_iterator_result_done(second).item, b2it(true));
    // a finished body releases its activation at once
    EXPECT_EQ(state->activation, nullptr);

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResumesSuspendedExpressionsWithoutRepeatingEffects) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let generatorCount = 0; function* generator() { return ++generatorCount + (yield 10); } "
        "let iterator = generator(); let first = iterator.next(); let second = iterator.next(5); "
        "let asyncCount = 0; async function asyncValue() { "
        "return (++asyncCount === 1) ? await Promise.resolve(5) : 99; } "
        "[first.value, second.value, second.done, generatorCount, asyncValue(), asyncCount];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "suspended-expression-replay.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), flt2it(10.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), flt2it(6.0)).item,
        b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 2).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 3), flt2it(1.0)).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 5), flt2it(1.0)).item,
        b2it(true));

    Item awaited = js_await_sync(js_elements_get_int(result, 4));
    ASSERT_FALSE(item_is_error(awaited));
    EXPECT_EQ(js_strict_equal(awaited, flt2it(5.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DoesNotReplayCommaSequenceBeforeAwait) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Editor { constructor(config) { this.starts = 0; this.afterStart = 0; let resolve; this.isReady = "
        "new Promise((ready) => { resolve = ready; }); Promise.resolve().then(async () => { "
        "this.config = config, this.init(), await this.start(), this.afterStart += 1, "
        "await this.render(), resolve(this.starts + this.afterStart + this.config.value); }); } "
        "init() { this.starts += 1; } "
        "async start() { await [1, 2, 3].reduce((chain) => chain.then(async () => { "
        "await Promise.resolve(); }), Promise.resolve()); } "
        "render() { return Promise.resolve(); } } "
        "let editor = new Editor({ value: 10 }); editor.isReady;";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "async-promise-callback-replay.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(12.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResumesNestedAwaitAtItsInnerOperand) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let effects = 0; async function run() { return await (await Promise.resolve(++effects)); } run();";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "nested-await-replay.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(1.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ClosesForAwaitIteratorAfterBodyAwaitRejection) {
    Runtime runtime = {};
    runtime_init(&runtime);

    // async iterator values are passed through; an explicit body await supplies the abrupt completion.
    const char source[] =
        "async function run() { let closed = false; let iterator = { "
        "next: function() { return Promise.resolve({ value: Promise.reject('x'), done: false }); }, "
        "return: function() { closed = true; return Promise.resolve({ done: true }); } }; "
        "iterator[Symbol.asyncIterator] = function() { return iterator; }; "
        "try { for await (let value of iterator) { await value; } } catch (error) {} return closed; } run();";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "for-await-value-rejection.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, AwaitsForAwaitIteratorCloseBeforeReturning) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "async function run() { let closed = false; let iterator = { "
        "next: function() { return Promise.resolve({ value: 1, done: false }); }, "
        "return: function() { return Promise.resolve().then(function() { closed = true; return {}; }); } }; "
        "iterator[Symbol.asyncIterator] = function() { return iterator; }; "
        "for await (let value of iterator) { break; } return closed; } run();";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "for-await-close.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesForAwaitCloseCompletionPrecedence) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function iterator(close) { let value = { next: function() { return Promise.resolve({ value: 1, done: false }); }, "
        "return: function() { return close(); } }; "
        "value[Symbol.asyncIterator] = function() { return value; }; return value; } "
        "async function returnCompletion() { try { for await (let value of iterator(function() { return Promise.reject('close'); })) { return 'source'; } } "
        "catch (error) { return error; } } "
        "async function throwCompletion() { try { for await (let value of iterator(function() { return Promise.reject('close'); })) { throw 'source'; } } "
        "catch (error) { return error; } } "
        "async function primitiveCompletion() { try { for await (let value of iterator(function() { return Promise.resolve(1); })) { break; } } "
        "catch (error) { return error instanceof TypeError; } return false; } "
        "async function undefinedCompletion() { try { for await (let value of iterator(function() { return undefined; })) { break; } } "
        "catch (error) { return error instanceof TypeError; } return false; } "
        "async function check() { let returned = await returnCompletion(); "
        "let thrown = await throwCompletion(); let primitive = await primitiveCompletion(); "
        "let undefinedClose = await undefinedCompletion(); "
        "return returned === 'close' && thrown === 'source' && primitive && undefinedClose; } check();";
    Item promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "for-await-close-precedence.js", NULL);

    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsMir, AwaitsForAwaitIteratorCloseBeforeReturning) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    const char source[] =
        "async function run() { let closed = false; let iterator = { "
        "next: function() { return Promise.resolve({ value: 1, done: false }); }, "
        "return: function() { return Promise.resolve().then(function() { closed = true; return {}; }); } }; "
        "iterator[Symbol.asyncIterator] = function() { return iterator; }; "
        "for await (let value of iterator) { break; } return closed; } run();";
    Item promise = transpile_js_to_mir(&runtime, source, "for-await-mir-close.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsMir, AwaitsAsyncGeneratorCloseBeforeReturning) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    const char source[] =
        "async function* values() { try { yield 1; } finally { "
        "await Promise.resolve().then(function() { globalThis.generatorClosed = true; }); } } "
        "async function run() { globalThis.generatorClosed = false; "
        "for await (let value of values()) { break; } return globalThis.generatorClosed; } run();";
    Item promise = transpile_js_to_mir(&runtime, source,
        "for-await-mir-async-generator-close.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsMir, ClosesForAwaitIteratorAfterBodyAwaitRejection) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    // async iterator values are passed through; an explicit body await supplies the abrupt completion.
    const char source[] =
        "async function run() { let closed = false; let iterator = { "
        "next: function() { return Promise.resolve({ value: Promise.reject('x'), done: false }); }, "
        "return: function() { closed = true; return Promise.resolve({ done: true }); } }; "
        "iterator[Symbol.asyncIterator] = function() { return iterator; }; "
        "try { for await (let value of iterator) { await value; } } catch (error) {} return closed; } run();";
    Item promise = transpile_js_to_mir(&runtime, source,
        "for-await-mir-value-rejection.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsMir, AwaitsNestedForAwaitCloseBeforeReturning) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    const char source[] =
        "function iterator(mark) { let sent = false; let value = { "
        "next: function() { if (sent) return Promise.resolve({ done: true }); sent = true; return Promise.resolve({ value: 1, done: false }); }, "
        "return: function() { return Promise.resolve().then(function() { globalThis[mark] = true; return {}; }); } }; "
        "value[Symbol.asyncIterator] = function() { return value; }; return value; } "
        "async function run() { globalThis.outerClosed = false; globalThis.innerClosed = false; "
        "let outer = iterator('outerClosed'); let inner = iterator('innerClosed'); "
        "for await (let outerValue of outer) { for await (let innerValue of inner) { return 'done'; } } } "
        "async function check() { await run(); return globalThis.outerClosed && globalThis.innerClosed; } check();";
    Item promise = transpile_js_to_mir(&runtime, source,
        "for-await-mir-nested-close.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsMir, AwaitsForAwaitCloseOnLabeledAbruptJumps) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    const char source[] =
        "function iterator(mark) { let sent = false; let value = { "
        "next: function() { if (sent) return Promise.resolve({ done: true }); sent = true; return Promise.resolve({ value: 1, done: false }); }, "
        "return: function() { return Promise.resolve().then(function() { globalThis[mark] = true; return {}; }); } }; "
        "value[Symbol.asyncIterator] = function() { return value; }; return value; } "
        "async function labeledBreak() { globalThis.breakOuter = false; globalThis.breakInner = false; "
        "let outer = iterator('breakOuter'); let inner = iterator('breakInner'); "
        "outer: for await (let outerValue of outer) { for await (let innerValue of inner) { break outer; } } "
        "return globalThis.breakOuter && globalThis.breakInner; } "
        "async function labeledContinue() { globalThis.continueOuter = false; globalThis.continueInner = false; "
        "let outer = iterator('continueOuter'); let inner = iterator('continueInner'); "
        "outer: for await (let outerValue of outer) { for await (let innerValue of inner) { continue outer; } } "
        "return !globalThis.continueOuter && globalThis.continueInner; } "
        "async function check() { return await labeledBreak() && await labeledContinue(); } check();";
    Item promise = transpile_js_to_mir(&runtime, source,
        "for-await-mir-labeled-close.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsMir, PreservesForAwaitCloseCompletionPrecedence) {
    Runtime runtime = {};
    runtime_init(&runtime);
    ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);

    const char source[] =
        "function iterator(close) { let value = { next: function() { return Promise.resolve({ value: 1, done: false }); }, "
        "return: function() { return close(); } }; "
        "value[Symbol.asyncIterator] = function() { return value; }; return value; } "
        "async function returnCompletion() { try { for await (let value of iterator(function() { return Promise.reject('close'); })) { return 'source'; } } "
        "catch (error) { return error; } } "
        "async function throwCompletion() { try { for await (let value of iterator(function() { return Promise.reject('close'); })) { throw 'source'; } } "
        "catch (error) { return error; } } "
        "async function primitiveCompletion() { try { for await (let value of iterator(function() { return Promise.resolve(1); })) { break; } } "
        "catch (error) { return error instanceof TypeError; } return false; } "
        "async function undefinedCompletion() { try { for await (let value of iterator(function() { return undefined; })) { break; } } "
        "catch (error) { return error instanceof TypeError; } return false; } "
        "async function check() { let returned = await returnCompletion(); "
        "let thrown = await throwCompletion(); let primitive = await primitiveCompletion(); "
        "let undefinedClose = await undefinedCompletion(); "
        "return [returned, thrown, primitive, undefinedClose]; } check();";
    Item promise = transpile_js_to_mir(&runtime, source,
        "for-await-mir-close-precedence.js", NULL);

    ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
    ASSERT_FALSE(item_is_error(promise));
    Item result = js_await_sync(promise);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0),
        js_make_string("close")).item, b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1),
        js_make_string("source")).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 2).item, b2it(true));
    EXPECT_EQ(js_elements_get_int(result, 3).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DirectEvalSharesInterpretedFunctionEnvironment) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function mutate() { let value = 40; eval('value += 2'); return value; } mutate();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "direct-eval.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    const char introduced_source[] =
        "function introduce() { eval('var value = 20'); value += 2; return value; } introduce();";
    Item introduced = js_interp_execute_source(&runtime, introduced_source,
        sizeof(introduced_source) - 1, "direct-eval-var.js", NULL);

    ASSERT_FALSE(item_is_error(introduced));
    EXPECT_EQ(js_strict_equal(introduced, flt2it(22.0)).item, b2it(true));

    const char global_source[] = "let value = 40; eval('value += 2'); value;";
    Item global = js_interp_execute_source(&runtime, global_source,
        sizeof(global_source) - 1, "direct-eval-global.js", NULL);

    ASSERT_FALSE(item_is_error(global));
    EXPECT_EQ(js_strict_equal(global, flt2it(42.0)).item, b2it(true));

    const char eval_harness_source[] =
        "var __globalObject = Function('return this;')(); "
        "function fnGlobalObject() { return __globalObject; }";
    Item eval_harness = js_interp_execute_source(&runtime, eval_harness_source,
        sizeof(eval_harness_source) - 1, "direct-eval-harness.js", NULL);

    ASSERT_FALSE(item_is_error(eval_harness));

    const char annexb_global_source[] =
        "Object.defineProperty(fnGlobalObject(), 'f', { value: 'x', enumerable: true, "
        "writable: true, configurable: false }); "
        "eval('var global = fnGlobalObject(); if (global !== fnGlobalObject()) throw new Error(); "
        "if (f !== \\\"x\\\") throw new Error(); if (true) function f() {} else function _f() {}'); "
        "global === fnGlobalObject() && typeof globalThis.f === 'function' && "
        "!Object.getOwnPropertyDescriptor(fnGlobalObject(), 'f').configurable;";
    Item annexb_global = js_interp_execute_source(&runtime, annexb_global_source,
        sizeof(annexb_global_source) - 1, "direct-eval-annexb.js", NULL);

    ASSERT_FALSE(item_is_error(annexb_global));
    EXPECT_EQ(annexb_global.item, b2it(true));

    const char annexb_else_source[] =
        "Object.defineProperty(fnGlobalObject(), 'f', { value: 'x', enumerable: true, "
        "writable: true, configurable: false }); "
        "eval('var global = fnGlobalObject(); if (global !== fnGlobalObject()) throw new Error(); "
        "if (f !== \\\"x\\\") throw new Error(); if (false) function _f() {} else function f() {}'); "
        "global === fnGlobalObject() && typeof globalThis.f === 'function' && "
        "!Object.getOwnPropertyDescriptor(fnGlobalObject(), 'f').configurable;";
    Item annexb_else = js_interp_execute_source(&runtime, annexb_else_source,
        sizeof(annexb_else_source) - 1, "direct-eval-annexb-else.js", NULL);

    ASSERT_FALSE(item_is_error(annexb_else));
    EXPECT_EQ(annexb_else.item, b2it(true));

    const char indirect_source[] =
        "function indirect() { let local = 40; let saved = eval; return saved('typeof local'); } "
        "indirect();";
    Item indirect = js_interp_execute_source(&runtime, indirect_source,
        sizeof(indirect_source) - 1, "indirect-eval.js", NULL);

    ASSERT_FALSE(item_is_error(indirect));
    ASSERT_EQ(get_type_id(indirect), LMD_TYPE_STRING);
    EXPECT_STREQ(it2s(indirect)->chars, "undefined");

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DirectEvalAnnexBUsesRetainedTest262Assertions) {
    Runtime runtime = {};
    runtime_init(&runtime);

    StrBuf* harness = strbuf_new();
    ASSERT_NE(harness, nullptr);
    ASSERT_TRUE(js_test262_append_file(harness, "ref/test262/harness/sta.js"));
    ASSERT_TRUE(js_test262_append_file(harness, "ref/test262/harness/assert.js"));
    ASSERT_TRUE(js_test262_append_file(harness,
        "ref/test262/harness/nativeFunctionMatcher.js"));
    Item harness_result = js_interp_execute_source(&runtime, harness->str,
        harness->length, "test262-harness.js", NULL);
    strbuf_free(harness);
    ASSERT_FALSE(item_is_error(harness_result));

    StrBuf* source = strbuf_create("globalThis.__lambda_can_block = true;\n");
    ASSERT_NE(source, nullptr);
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/fnGlobalObject.js"));
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/propertyHelper.js"));
    ASSERT_TRUE(js_test262_append_file(source,
        "ref/test262/test/annexB/language/eval-code/direct/"
        "global-if-decl-else-decl-b-eval-global-existing-global-init.js"));
    Item result = js_interp_execute_source(&runtime, source->str, source->length,
        "test262-annexb-direct-eval.js", NULL);
    strbuf_free(source);

    EXPECT_FALSE(item_is_error(result));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ReadsNewTargetThroughTheSharedConstructCallKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function Base() { let lexical = () => new.target; "
        "this.answer = (new.target === Base ? 40 : 0) + "
        "(lexical() === Base ? 2 : 0); } new Base().answer;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "new-target.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ExecutesSuperThroughTheSharedClassCallKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Parent { constructor(value) { this.value = value; } "
        "get doubled() { return this.value * 2; } "
        "set doubled(value) { this.value = value / 2; } "
        "add(value) { return this.value + value; } "
        "static increment(value) { return value + 1; } } "
        "class Child extends Parent { field = this.value + 1; "
        "constructor(value) { super(value); this.doubled = 84; } "
        "add(value) { return super.add(value) + 1; } "
        "read() { return super.doubled; } "
        "fromArrow() { let parent = () => super.add(0); return parent(); } "
        "static increment(value) { return super.increment(value) + 1; } } "
        "let child = new Child(40); child.add(0) + child.read() + child.fromArrow() + child.field + "
        "Child.increment(0);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "super.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(212.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ConstructsPromiseSubclassesThroughAstSuperCalls) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let calls = 0; class Child extends Promise { constructor(executor) { "
        "return super(executor); } } new Child(function(resolve) { calls++; resolve(); }); calls;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "promise-super.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(1.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesObjectMethodSuperHomeAcrossTheSharedCallKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let parent = { value: 40, add(value) { return this.value + value; } }; "
        "let child = { value: 40, add(value) { return super.add(value) + 2; } }; "
        "Object.setPrototypeOf(child, parent); child.add(0);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "object-super.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainsArgumentsAcrossNestedCallsAndEscapedArrows) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function collect(first) { let read = () => arguments[0] + arguments.length; "
        "first = 40; arguments[0] = 41; return (arguments.callee === collect ? 0 : 100) + "
        "read() + first; } "
        "function defaults(value = arguments.length + 2) { return value; } "
        "function strictValue(value) { 'use strict'; value = 40; return arguments[0]; } "
        "collect(20) + defaults() + strictValue(20);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "arguments.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(105.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, EnumeratesOnlySuppliedMappedArguments) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function keys(a, b, c) { a = 40; b = 50; c = 60; "
        "return Object.keys(arguments).join(',') + ':' + arguments.length; } "
        "[keys(), keys(1, 2), keys(1, 2, 3), keys(1, 2, 3, 4)].join('|');";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "arguments-enumeration.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_TRUE(js_strict_equal(result, js_make_string(
        ":0|0,1:2|0,1,2:3|0,1,2,3:4")).item == b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, CapturedParametersUseTheirOwnersMappedArguments) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "function outer(value) { const aliased = arguments; return function inner(other) { "
        "if (arguments[0] !== other) return false; aliased[0] = 17; "
        "if (value !== 17) return false; value = 23; return aliased[0] === 23; }; } "
        "outer(3)(7);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "mapped-arguments-owner.js", NULL);
    EXPECT_EQ(result.item, b2it(true));
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, BorrowsParametersOnlyForUnobservableExpressionBindings) {
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] =
        "let text = 'abc'; function load(index) { 'use strict'; "
        "return index < text.length ? text.charCodeAt(index) : 0; } "
        "function bump(value) { 'use strict'; return ++value; } "
        "class Box { read(index) { return this.text.charCodeAt(index); } } "
        "let box = new Box(); box.text = text; box.read(1); load(1); bump(2);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "parameter-expression.js", NULL);
    EXPECT_EQ(js_strict_equal(result, flt2it(3.0)).item, b2it(true));
    const char admitted[] = "load;";
    Item load = js_interp_execute_source(&runtime, admitted, sizeof(admitted) - 1,
        "read-parameter-expression.js", NULL);
    ASSERT_EQ(get_type_id(load), LMD_TYPE_FUNC);
    EXPECT_EQ(((JsFunction*)load.function)->code->parameter_leaf_state, JS_PARAMETERS_STRICT);
    const char refused[] = "bump;";
    Item bump = js_interp_execute_source(&runtime, refused, sizeof(refused) - 1,
        "read-parameter-update.js", NULL);
    ASSERT_EQ(get_type_id(bump), LMD_TYPE_FUNC);
    EXPECT_EQ(((JsFunction*)bump.function)->code->parameter_leaf_state, JS_PARAMETERS_OWNED);
    const char method[] = "Box.prototype.read;";
    Item read = js_interp_execute_source(&runtime, method, sizeof(method) - 1,
        "read-method-expression.js", NULL);
    ASSERT_EQ(get_type_id(read), LMD_TYPE_FUNC);
    EXPECT_EQ(((JsFunction*)read.function)->code->parameter_leaf_state, JS_PARAMETERS_STRICT);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SharesPrivateClassElementsWithTheRuntimeKernel) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Vault { #value = 2; #increment() { this.#value++; return this.#value; } "
        "get value() { return this.#increment(); } static #counter = 3; "
        "static #read() { return this.#counter; } static run() { let later = () => this.#read(); "
        "return later(); } probe(other) { return #value in other; } "
        "nested() { function read(instance) { return instance.#value; } return read(this); } "
        "evalRead() { return eval('this.#value'); } } "
        "class PrivateAccess { #slot = 4; get #value() { return this.#slot; } "
        "set #value(next) { this.#slot = next; } write() { this.#value = 8; return this.#value; } } "
        "let vault = new Vault(); let access = new PrivateAccess(); vault.value + Vault.run() + "
        "(vault.probe(vault) ? 10 : 0) + vault.nested() + vault.evalRead() + access.write();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "private-class.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(30.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, ResolvesPrivateNamesThroughNestedClassEnvironments) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class Outer { #value = 7; #twice() { return this.#value * 2; } "
        "Inner = class { read(outer) { return outer.#value + outer.#twice(); } } } "
        "let outer = new Outer(); new outer.Inner().read(outer);";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "nested-private-class.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(21.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, DistinguishesInheritedPrivateFieldNames) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "class A { #x = 'A'; read() { return this.#x; } } "
        "class B extends A { #x = 'B'; read() { return this.#x; } } "
        "new B().read();";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "inherited-private-fields.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, js_make_string("B")).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, NamesAnonymousClassesBeforeStaticInitializers) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var observed; var C = class { static field = (observed = this.name); }; "
        "[observed, C.name];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "anonymous-class-static-name.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 0), js_make_string("C")).item,
        b2it(true));
    EXPECT_EQ(js_strict_equal(js_elements_get_int(result, 1), js_make_string("C")).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesThisForStaticFieldDirectEval) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var C = class { static f = 'test'; static g = this.f + '262'; "
        "static h = eval('this.g') + 'test'; }; C.h;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "static-field-direct-eval-this.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, js_make_string("test262test")).item,
        b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, SharesOrdinaryScriptRuntimeWithMir) {
    Runtime runtime = {};
    runtime_init(&runtime);
    {
        RootFrame roots(1);
        Rooted<Item> values(roots, ItemNull);
        {
            JsExecutionBackendScope selected("ast");
            const char source[] =
                "var sharedGlobal=11;let sharedState={n:3};const sharedArray=Array;"
                "function bump(){return ++sharedState.n};[sharedState,bump,Array]";
            values.set(transpile_js_to_mir(&runtime, source, "shared-ast-runtime.js", NULL));
        }
        ASSERT_EQ(get_type_id(values.get()), LMD_TYPE_ARRAY);
        ASSERT_EQ(values.get().array->length, 3);
        EXPECT_TRUE(mvp_lmd_owns_properties(values.get()));
        EXPECT_NE(mvp_lmd_property_program(values.get().array->items[0]), nullptr);
        JsFunction* bump = (JsFunction*)values.get().array->items[1].function;
        ASSERT_TRUE(function_has_abi((Function*)bump, FN_ENTRY_ABI_JS_FUNCTION));
        ASSERT_NE(js_fn_ast_script(bump)->runtime_ops, nullptr);
        EXPECT_TRUE(js_fn_ast_script(bump)->runtime_ops->ordinary_execution);
#ifndef LAMBDA_NO_MIR
        {
            JsExecutionBackendScope selected("mir");
            EXPECT_EQ(transpile_js_to_mir(&runtime,
                "sharedGlobal=12;globalThis.sharedGlobal+=1;"
                "bump()===4 && sharedState.n===4 && Array===sharedArray",
                "shared-mir-runtime.js", NULL).item, ITEM_TRUE);
        }
        {
            JsExecutionBackendScope selected("ast");
            EXPECT_EQ(transpile_js_to_mir(&runtime,
                "gc();sharedGlobal===13 && bump()===5 && sharedState.n===5 && Array===sharedArray",
                "shared-ast-runtime-again.js", NULL).item, ITEM_TRUE);
        }
#endif
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesSharedNativeCallbackAndReflectionBoundaries) {
    JsExecutionBackendScope selected("ast");
    Runtime runtime = {};
    runtime_init(&runtime);
    Item result = transpile_js_to_mir(&runtime, R"JS(
        function Component() {}
        const key=Symbol('component'); Component[key]=3;
        const names=Object.getOwnPropertySymbols(Component);
        const callback=[1].every(function(){return this.valueOf()===false},false);
        const cls=class {static name(){}};
        const empty=class {static name=''};
        const ordinary=class {};
        gc();
        names.length===1 && names[0]===key && Reflect.ownKeys(Component).includes(key) &&
            callback && typeof cls.name==='function' && empty.name==='' &&
            ordinary.name==='ordinary' && Symbol(null).description==='null' &&
            delete 'abc'[9] && !(delete 'abc'[0]) && !(delete 'abc'.length)
    )JS", "shared-native-boundaries.js", NULL);
    EXPECT_EQ(result.item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, NativePresenceQueriesDoNotAllocateGuestDescriptors) {
    JsExecutionBackendScope selected("ast");
    Runtime runtime = {};
    runtime_init(&runtime);
    {
        RootFrame roots(2);
        Rooted<Item> global(roots, transpile_js_to_mir(&runtime,
            "Object.defineProperty(globalThis,'presenceProbe',{configurable:true,"
            "get(){throw new Error('presence invoked a getter')}});globalThis",
            "native-presence.js", NULL));
        ASSERT_EQ(get_type_id(global.get()), LMD_TYPE_MAP);
        Rooted<Item> key(roots, js_name_item("presenceProbe"));
        EXPECT_EQ(mvp_lmd_property_with_receiver(global.get(), key.get(), ItemNull,
            LMD_PROP_HAS, global.get()).item, ITEM_TRUE);
        heap_gc_collect();
        auto* gc = runtime.eval_context->heap->gc;
        auto* before = gc->all_objects;
        // canonical-key presence is passive; exposing descriptors is a separate operation.
        for (int i = 0; i < 128; i++) {
            EXPECT_EQ(mvp_lmd_property_with_receiver(global.get(), key.get(), ItemNull,
                LMD_PROP_HAS, global.get()).item, ITEM_TRUE);
            EXPECT_EQ(mvp_lmd_property_with_receiver(global.get(), key.get(), ItemNull,
                LMD_PROP_OWN, global.get()).item, ITEM_TRUE);
        }
        EXPECT_EQ(gc->all_objects, before);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, IntrinsicValueStepsPreserveObservableIteratorProtocol) {
    const char source[] = R"JS(
        (function() {
            function check(ok) { if (!ok) throw new Error('iterator protocol'); }
            const proto = Object.getPrototypeOf([].values()), next = proto.next;
            let reads = 0, nextGets = 0;
            const array = [0.25, -0], iterator = array.values(), values = [];
            Object.defineProperty(iterator, 'next', {get() {nextGets++; return next;}});
            Object.defineProperty(array, '0', {get() {
                gc(); reads++;
                proto.next = function() {throw new Error('next was not cached');};
                return 0.25;
            }});
            try {
                for (const value of {[Symbol.iterator]() {return iterator;}}) values.push(value);
            } finally {proto.next = next;}
            check(reads === 1 && nextGets === 1 && values[0] === 0.25 && Object.is(values[1], -0));

            let doneReads = 0, valueReads = 0, closes = 0;
            const custom = {next() {return {
                get done() {gc(); doneReads++; return false;},
                get value() {valueReads++; throw new Error('elision read value');}
            };}, return() {closes++; return {};}};
            const [,] = {[Symbol.iterator]() {return custom;}};
            check(doneReads === 1 && valueReads === 0 && closes === 1);
            let sourceReads = 0;
            const elided = [0];
            Object.defineProperty(elided, '0', {get() {gc(); sourceReads++; return 7;}});
            const [,] = elided;
            check(sourceReads === 1);

            let calls = 0, total = 0;
            const wrapped = [7].values();
            wrapped.next = new Proxy(next, {apply(fn, receiver, args) {
                gc(); calls++; return Reflect.apply(fn, receiver, args);
            }});
            for (const value of wrapped) total += value;
            check(calls === 2 && total === 7);

            const publicIterator = [8].values(), first = publicIterator.next(), last = publicIterator.next();
            check(first !== last && first.value === 8 && !first.done && last.done);
            check(Object.getPrototypeOf(first) === Object.prototype && Object.keys(first).join() === 'value,done');
            const wrongFamily = [1].values();
            wrongFamily.next = Object.getPrototypeOf('a'[Symbol.iterator]()).next;
            let rejected = false;
            try {for (const value of wrongFamily) {}} catch (error) {rejected = error instanceof TypeError;}
            check(rejected);

            const entries = [];
            for (const [key, value] of new Map([['a', 1], ['b', 2]])) {gc(); entries.push(key + value);}
            check(entries.join() === 'a1,b2');
            const set = new Set([1, 2]), seen = [];
            for (const value of set) {seen.push(value); if (value === 1) {set.delete(2); set.add(3);}}
            check(seen.join() === '1,3');
            let typedTotal = 0;
            for (const value of new Uint16Array([2, 3])) typedTotal += value;
            const letters = [];
            for (const letter of 'A𝄞') letters.push(letter);
            check(typedTotal === 5 && letters.join('|') === 'A|𝄞');
            return true;
        })();
    )JS";
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        EXPECT_EQ(transpile_js_to_mir(&runtime, source, "iterator-value-protocol.js", NULL).item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, IntrinsicIteratorValueStepsAvoidResultObjects) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        Item prepared = transpile_js_to_mir(&runtime, "[globalThis,[0.25,-0]];",
            "iterator-value-step.js", NULL);
        ASSERT_EQ(get_type_id(prepared), LMD_TYPE_ARRAY);
        {
            RootFrame roots(4);
            Rooted<Item> values(roots, prepared), source(roots, values.get().array->items[1]);
            MvpLmdRealmScope realm(mvp_lmd_property_program(values.get().array->items[0]));
            Rooted<Item> record(roots, mvp_lmd_iterator_get(NULL, source.get())), result(roots, ItemNull);
            ASSERT_FALSE(item_is_error(record.get()));
            gc_heap_t* gc = runtime.eval_context->heap->gc;
            // the consumer requests a value, so an intrinsic result object cannot escape.
            auto* before = gc->all_objects;
            result.set(mvp_lmd_iterator_step_value(record.get()));
            ASSERT_FALSE(item_is_error(result.get()));
            EXPECT_DOUBLE_EQ(it2d(result.get()), 0.25);
            EXPECT_EQ(gc->all_objects, before);
            result.set(mvp_lmd_iterator_step_value(record.get()));
            ASSERT_FALSE(item_is_error(result.get()));
            EXPECT_DOUBLE_EQ(it2d(result.get()), 0.0);
            EXPECT_TRUE(signbit(it2d(result.get())));
            EXPECT_EQ(gc->all_objects, before);
            result.set(mvp_lmd_iterator_step_value(record.get()));
            EXPECT_EQ(result.get().item, JS_ITER_DONE_SENTINEL);
            EXPECT_EQ(gc->all_objects, before);
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, SharedReduceOwnsInitialValueBeforeObservableLength) {
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        // establish the JS context before opening native roots for its heap.
        Item prepared = transpile_js_to_mir(&runtime,
            "[{get length(){gc();return 1},get 0(){gc();return 7}},"
            "function(a,v,i,o){gc();return a.tag+':'+v+':'+i+':'+(o.length===1)}]",
            "reduce-owned-actuals.js", NULL);
        ASSERT_EQ(get_type_id(prepared), LMD_TYPE_ARRAY);
        {
            RootFrame roots(7);
            Rooted<Item> values(roots, prepared);
            ASSERT_TRUE(lambda_side_root_contains_span(values.home(), 1));
            Rooted<Item> owner(roots, values.get().array->items[0]);
            Rooted<Item> callback(roots, values.get().array->items[1]);
            Rooted<Item> initial(roots, ItemNull), key(roots, js_name_item("tag"));
            Rooted<Item> value(roots, js_make_string("init")), result(roots, ItemNull);
            MvpLmdRealmScope realm(mvp_lmd_property_program(owner.get()));
            const int methods[] = {LMD_METHOD_REDUCE, LMD_METHOD_REDUCE_RIGHT};
            for (int method : methods) {
                initial.set(mvp_lmd_object_new(&mvp_lmd_program_library()->object.shape, 0));
                ASSERT_FALSE(item_is_error(initial.get()));
                ASSERT_FALSE(item_is_error(mvp_lmd_property_with_receiver(initial.get(), key.get(),
                    value.get(), LMD_PROP_CREATE_DATA, initial.get())));
                Item actuals[2] = {callback.get(), initial.get()};
                // native ingress transfers this ephemeral value before either getter can collect.
                initial.set(ItemNull);
                result.set(mvp_lmd_array_visit(owner.get(), actuals, 2, method));
                char diagnostic[512];
                js_error_lane_format(result.get(), diagnostic, sizeof(diagnostic));
                ASSERT_FALSE(item_is_error(result.get())) << diagnostic;
                EXPECT_EQ(js_strict_equal(result.get(), js_make_string("init:7:0:true")).item,
                    ITEM_TRUE) << "method " << method << " actual " <<
                    (get_type_id(result.get()) == LMD_TYPE_STRING ? it2s(result.get())->chars : "<non-string>");
            }
        }
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, NestedDelegationUsesTheDelegatingActivation) {
    const char source[] =
        "function* chain(n){if(n)return yield* chain(n-1);yield 0.25;return -0}"
        "function* runner(){let it=chain(2048),a=it.next(),b=it.next();"
        "if(a.value!==0.25||a.done||!b.done||!Object.is(b.value,-0))throw 'delegation';yield true}"
        "if(!runner().next().value)throw 'runner';"
        "let gets=0,returns=0,throws=0,finished=0;"
        "const first={value:1,done:false},returned={value:2,done:false};"
        "const iterator={[Symbol.iterator](){return this},get next(){gets++;return ()=>first},"
        "return(v){returns++;if(v!==2)throw 'return argument';return returned},"
        "throw(v){throws++;return {value:v,done:true}}};"
        "function* protocol(){try{return yield* iterator}finally{finished++}}"
        "const it=protocol();if(it.next()!==first||it.return(2)!==returned)throw 'identity';"
        "const done=it.throw(3);done.done&&done.value===3&&gets===1&&returns===1&&throws===1&&finished===1;";
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        // the nested caller's native stack must not hold every delegated callback.
        Item result = transpile_js_to_mir(&runtime, source, "nested-delegation.js", NULL);
        EXPECT_EQ(result.item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, DelegatedCallsRetireArgumentHomes) {
    const char source[] =
        "function* values(n){for(let i=0;i<n;i++)yield i+0.25;return -0}"
        "function* delegated(n){return yield* values(n)}"
        "function* zipped(n){let a=delegated(n),b=delegated(n);while(true){"
        "let x=a.next(),y=b.next();if(x.done||y.done){"
        "if(!Object.is(x.value,-0)||!Object.is(y.value,-0))throw 'return value';return}"
        "yield x.value+y.value}}"
        "let total=0;for(let v of zipped(40000))total+=v;total===1599980000;";
    const char* backends[] = {"ast", "mir"};
    for (const char* backend : backends) {
        JsExecutionBackendScope selected(backend);
        SCOPED_TRACE(backend);
        Runtime runtime = {};
        runtime_init(&runtime);
        // repeated delegated next() calls must stay within a parked activation's storage budget.
        Item result = transpile_js_to_mir(&runtime, source, "delegated-call-homes.js", NULL);
        EXPECT_EQ(result.item, ITEM_TRUE);
        runtime_cleanup(&runtime);
    }
}

TEST(JsInterpreter, PlansUnobservableLocalsAndOwnsTemporaryRoots) {
    JsExecutionBackendScope selected("ast");
    Runtime runtime = {};
    runtime_init(&runtime);
    {
        RootFrame roots(1);
        Rooted<Item> functions(roots, transpile_js_to_mir(&runtime, R"JS(
            function numeric(n) {let s=0;for(let i=0;i<n;i++)s+=i;return s}
            function coerce() {gc();return 13}
            function add(a,b,c) {gc();return a+b+c}
            function recursive(n) {return n<1?1:recursive(n-1)+1}
            function planned(n) {
                'use strict';
                let x=1e300;x+=(x=3e300);
                let value=({valueOf:coerce})+(gc(),n);
                for(let i=0;i<3;i++){let local=i;value+=local}
                let nested=add(n,add(1,2,3),4);
                return x===4e300 && value===n+16 && nested===n+10;
            }
            function captured(n) {let local=n;return ()=>++local}
            function evaluated(n) {return eval('n+1')}
            function tdz() {'use strict';{return later;let later=3}}
            function constant() {'use strict';const fixed=3;fixed=4}
            let lexical=false,immutable=false;
            try {tdz()}catch(e){lexical=e instanceof ReferenceError}
            try {constant()}catch(e){immutable=e instanceof TypeError}
            const next=captured(3);gc();
            if(!planned(4)||numeric(5)!==10||recursive(4)!==5||
                numeric({valueOf(){gc();return 4}})!==6||
                next()!==4||evaluated(3)!==4||!lexical||!immutable)
                throw new Error('activation planning changed observable behavior');
            [numeric,planned,captured,evaluated,recursive]
        )JS", "planned-locals.js", NULL));
        ASSERT_EQ(get_type_id(functions.get()), LMD_TYPE_ARRAY);
        ASSERT_EQ(functions.get().array->length, 5);
        for (int i = 0; i < 4; i++) {
            auto* fn = (JsFunction*)functions.get().array->items[i].function;
            ASSERT_NE(js_fn_ast_function(fn), nullptr);
            EXPECT_EQ(js_fn_ast_function(fn)->vars->js_activation_slots != 0, i < 2);
            // The outer call retains all three slots while its second argument is evaluated.
            if (i == 1) EXPECT_GE(js_fn_ast_function(fn)->vars->js_activation_scratch, 6u);
        }
        auto* recursive = (JsFunction*)functions.get().array->items[4].function;
        EXPECT_EQ(recursive->code->parameter_leaf_state, JS_PARAMETERS_RECURSIVE);
    }
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, CreatesIndependentRealmsWithSharedMvpRuntime) {
    JsExecutionBackendScope selected("ast");
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = R"JS(
        let parentArray=Array, parentGlobal=globalThis;
        let child=$262.createRealm(), sibling=$262.createRealm(), g=child.global;
        child.evalScript('let count=3;function next(){return ++count}');
        let next=child.evalScript('next');
        let C=child.evalScript('(class {#value=7;read(){return this.#value}})');
        let values=child.evalScript('[new Map([[1,2]]).get(1),Math.max(3,4),/x/.test("x")]');
        g.callback=()=>{throw new TypeError('parent')};
        let parentError=false,childError=false;
        try { child.evalScript('callback()') } catch(e) { parentError=e instanceof TypeError }
        try { child.evalScript('null.x') } catch(e) { childError=e instanceof g.TypeError && !(e instanceof TypeError) }
        gc();
        next()===4 && new C().read()===7 && values.join(',')==='2,4,true' &&
            Object.getPrototypeOf(values)===g.Array.prototype && parentError && childError &&
            g.Array!==Array && sibling.global.Array!==g.Array && g.Object!==Object &&
            Array===parentArray && globalThis===parentGlobal && g.globalThis===g;
    )JS";
    EXPECT_EQ(js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "interpreter-realms.js", NULL).item, ITEM_TRUE);
    const char retained[] = "gc();next()===5 && child.evalScript('count')===5 && typeof count==='undefined'";
    EXPECT_EQ(js_interp_execute_source(&runtime, retained, sizeof(retained) - 1,
        "interpreter-realms-retained.js", NULL).item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesNativeErrorPropertiesAfterCreatingMvpRealm) {
    JsExecutionBackendScope selected("ast");
    Runtime runtime = {};
    runtime_init(&runtime);
    const char source[] = R"JS(
        let child=$262.createRealm(), view=new child.global.Int8Array([0]);
        let descriptor=Object.getOwnPropertyDescriptor(view,'0');
        $262.detachArrayBuffer(view.buffer);
        let caught=false;
        try { Object.defineProperty(view,'0',descriptor) }
        catch(error) {
            caught=error.constructor===TypeError && error.name==='TypeError' &&
                typeof error.message==='string';
        }
        child.global.callback=()=>Object.defineProperty(view,'0',descriptor);
        let callbackError=false;
        try { child.evalScript('callback()') }
        catch(error) { callbackError=error instanceof TypeError && !(error instanceof child.global.TypeError) }
        caught && callbackError && view.length===0;
    )JS";
    EXPECT_EQ(js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "interpreter-realm-errors.js", NULL).item, ITEM_TRUE);
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, UsesCreateDataPropertyForJsonCallbackHolders) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "Object.defineProperty(Object.prototype, '', { set: function() { "
        "throw new Error('setter called'); }, configurable: true }); "
        "let parsedHolder; JSON.parse('2', function() { parsedHolder = this; }); "
        "let stringifiedHolder; let value = {}; JSON.stringify(value, function() { "
        "stringifiedHolder = this; }); "
        "let parsed = Object.getOwnPropertyDescriptor(parsedHolder, ''); "
        "let stringified = Object.getOwnPropertyDescriptor(stringifiedHolder, ''); "
        "let parsedDeleted = delete parsedHolder['']; "
        "let stringifiedDeleted = delete stringifiedHolder['']; "
        "(Object.getPrototypeOf(parsedHolder) === Object.prototype && parsed.value === 2 && "
        "parsed.writable && parsed.enumerable && parsed.configurable && "
        "Object.getPrototypeOf(stringifiedHolder) === Object.prototype && "
        "stringified.value === value && stringified.writable && stringified.enumerable && "
        "stringified.configurable && parsedDeleted && stringifiedDeleted && "
        "!Object.prototype.hasOwnProperty.call(parsedHolder, '') && "
        "!Object.prototype.hasOwnProperty.call(stringifiedHolder, '')) ? 42 : 0;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "json-callback-holder.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(42.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RunsJsonReviverWrapperThroughRetainedTest262Harness) {
    Runtime runtime = {};
    runtime_init(&runtime);

    StrBuf* harness = strbuf_new();
    ASSERT_NE(harness, nullptr);
    ASSERT_TRUE(js_test262_append_file(harness, "ref/test262/harness/sta.js"));
    ASSERT_TRUE(js_test262_append_file(harness, "ref/test262/harness/assert.js"));
    JsScript* retained = js_interp_prepare_script(&runtime, harness->str,
        harness->length, "test262-harness.js");
    strbuf_free(harness);
    ASSERT_NE(retained, nullptr);
    ASSERT_FALSE(item_is_error(js_interp_execute_script(&runtime, retained, NULL)));

    StrBuf* source = strbuf_new();
    ASSERT_NE(source, nullptr);
    strbuf_append_str(source, "let testResult = 'ok'; try {\n");
    ASSERT_TRUE(js_test262_append_file(source, "ref/test262/harness/propertyHelper.js"));
    ASSERT_TRUE(js_test262_append_file(source,
        "ref/test262/test/built-ins/JSON/parse/reviver-wrapper.js"));
    strbuf_append_str(source,
        "\n} catch (error) { testResult = error.name + ': ' + error.message; } testResult;");
    Item result = js_interp_execute_source(&runtime, source->str, source->length,
        "json-reviver-wrapper.js", NULL);
    strbuf_free(source);

    ASSERT_FALSE(item_is_error(result));
    ASSERT_EQ(get_type_id(result), LMD_TYPE_STRING);
    EXPECT_STREQ(it2s(result)->chars, "ok");
    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PreservesExactMethodSourceText) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "let computed = { /* before */[ /* a */ \"f\" /* b */ ] /* c */ "
        "( /* d */ ) /* e */ { /* f */ }/* after */ }.f; "
        "class C { /* before */#instance /* a */ ( /* b */ ) /* c */ "
        "{ /* d */ }/* after */ getInstance() { return this.#instance; } "
        "/* before */static #statik /* a */ ( /* b */ ) /* c */ "
        "{ /* d */ }/* after */ static getStatic() { return this.#statik; } } "
        "let instance = new C(); [computed.toString(), instance.getInstance().toString(), "
        "C.getStatic().toString()];";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "method-source.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_STREQ(it2s(js_elements_get_int(result, 0))->chars,
        "[ /* a */ \"f\" /* b */ ] /* c */ ( /* d */ ) /* e */ { /* f */ }");
    EXPECT_STREQ(it2s(js_elements_get_int(result, 1))->chars,
        "#instance /* a */ ( /* b */ ) /* c */ { /* d */ }");
    EXPECT_STREQ(it2s(js_elements_get_int(result, 2))->chars,
        "#statik /* a */ ( /* b */ ) /* c */ { /* d */ }");

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RetainsPrivateClassIdentityForEscapedClosuresAcrossGc) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "function makeReader() { class Box { #value = 7; reader() { return () => this.#value; } } "
        "return new Box().reader(); } var reader = makeReader(); reader;";
    Item executed = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "private-closure.js", NULL);

    ASSERT_FALSE(item_is_error(executed));
    JsScript* script = (JsScript*)runtime.scripts->data[0];
    NameEntry* reader_entry = nullptr;
    for (NameEntry* entry = script->global_scope->first; entry; entry = entry->next) {
        if (entry->name && entry->name->len == 6 &&
                memcmp(entry->name->chars, "reader", 6) == 0) {
            reader_entry = entry;
            break;
        }
    }
    ASSERT_NE(reader_entry, nullptr);
    Item reader = lambda_active_module_var_at((uint32_t)reader_entry->slot);
    heap_gc_collect();
    Item result = js_call_function(reader, make_js_undefined(), NULL, 0);
    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(js_strict_equal(result, flt2it(7.0)).item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, PublishesNavigatorServiceWorkerRegistrations) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var worker = navigator.serviceWorker; "
        "typeof worker.getRegistrations === 'function' && "
        "worker.getRegistrations() instanceof Promise;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "navigator-service-worker.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsInterpreter, RegistersNavigatorServiceWorkerWithoutPersistence) {
    Runtime runtime = {};
    runtime_init(&runtime);

    const char source[] =
        "var worker = navigator.serviceWorker; "
        "typeof worker.register === 'function' && "
        "worker.register('/service-worker.js') instanceof Promise;";
    Item result = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
        "navigator-service-worker-register.js", NULL);

    ASSERT_FALSE(item_is_error(result));
    EXPECT_EQ(result.item, b2it(true));

    runtime_cleanup(&runtime);
}

TEST(JsRegExp, MatchIndicesNamedPairUsesPropertyStorage) {
    const char* backends[] = {"ast", "mir"};
    const bool collect_modes[] = {false, true};
    for (const char* backend : backends) {
        for (bool collect : collect_modes) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(collect);
            JsExecutionBackendScope selected(backend);
            Runtime runtime = {};
            runtime_init(&runtime);
            Item setup = transpile_js_to_mir(&runtime, "0;", "indices-storage-setup.js", NULL);
            EXPECT_FALSE(item_is_error(setup));
            if (!item_is_error(setup)) {
                gc_heap_t* gc = runtime.eval_context->heap->gc;
                gc_set_force_collect_interval(gc, collect ? 1 : 0);
                gc_set_poison_freed(gc, collect ? 1 : 0);
                const char source[] = "let a=/(?<a>a)(?<b>b)?/du.exec('za'),u=/(?<π>a)/du.exec('za');let pair=a.indices.groups.a,unicodePair=u.indices.groups['π'];let garbage=[];for(let i=0;i<32;i++)garbage.push({i});pair===a.indices[1]&&pair[0]===1&&pair[1]===2&&a.indices.groups.b===undefined&&Object.getPrototypeOf(a.indices.groups)===null&&unicodePair===u.indices[1]&&unicodePair[0]===1&&unicodePair[1]===2";
                Item result = transpile_js_to_mir(&runtime, source, "indices-storage.js", NULL);
                EXPECT_FALSE(item_is_error(result));
                if (!item_is_error(result)) EXPECT_EQ(result.item, b2it(true));
                gc_set_force_collect_interval(gc, 0);
                gc_set_poison_freed(gc, 0);
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsRegExp, EscapedNamesReuseDecoderAndRejectOverflow) {
    const char* backends[] = {"ast", "mir"};
    const bool collect_modes[] = {false, true};
    for (const char* backend : backends) {
        for (bool collect : collect_modes) {
            SCOPED_TRACE(backend);
            SCOPED_TRACE(collect);
            JsExecutionBackendScope selected(backend);
            Runtime runtime = {};
            runtime_init(&runtime);
            Item setup = transpile_js_to_mir(&runtime, "0;", "escaped-names-setup.js", NULL);
            EXPECT_FALSE(item_is_error(setup));
            if (!item_is_error(setup)) {
                gc_heap_t* gc = runtime.eval_context->heap->gc;
                gc_set_force_collect_interval(gc, collect ? 1 : 0);
                gc_set_poison_freed(gc, collect ? 1 : 0);
                const char source[] = "let caught=false;try{new RegExp('(?<\\\\u{100000061}>a)','u')}catch(e){caught=e instanceof SyntaxError}let p='(?<\\\\u{00000000061}>a)',r=new RegExp(p,'du'),m=r.exec('za');let extra=[];for(let i=0;i<16;i++)extra.push({i});caught&&r.source===p&&m.groups.a==='a'&&m.indices.groups.a===m.indices[1]&&m.indices[1][0]===1&&m.indices[1][1]===2";
                Item result = transpile_js_to_mir(&runtime, source, "escaped-names.js", NULL);
                EXPECT_FALSE(item_is_error(result));
                if (!item_is_error(result)) EXPECT_EQ(result.item, b2it(true));
                gc_set_force_collect_interval(gc, 0);
                gc_set_poison_freed(gc, 0);
            }
            runtime_cleanup(&runtime);
        }
    }
}

TEST(JsForAwait, PreservesAsyncIteratorValuesWithoutUnwrapping) {
    const char source[] = R"JS(
async function run() {
  let closed=0,next=0,reads=0,seen=0,promise=Promise.reject('x');
  promise.catch(function(){});
  let thenable={};
  Object.defineProperty(thenable,'then',{get:function(){reads++;throw 'unexpected unwrap';}});
  let iterator={next:function(){next++;return Promise.resolve(next===1?{value:promise,done:false}:next===2?{value:thenable,done:false}:{done:true});},return:function(){closed++;return Promise.resolve({done:true});}};
  iterator[Symbol.asyncIterator]=function(){return iterator;};
  for await(let value of iterator){if(value!==(seen===0?promise:thenable))throw 'value identity';seen++;}
  return seen===2&&next===3&&closed===0&&reads===0;
}
run();
)JS";
    for (int mir = 0; mir < 2; mir++) {
        SCOPED_TRACE(mir ? "MIR" : "AST");
        Runtime runtime = {};
        runtime_init(&runtime);
        Item promise;
        if (mir) {
            ASSERT_EQ(setenv("JS_EXEC_BACKEND", "mir", 1), 0);
            promise = transpile_js_to_mir(&runtime, source, "async-iterator-value-identity.js", NULL);
            ASSERT_EQ(unsetenv("JS_EXEC_BACKEND"), 0);
        } else {
            promise = js_interp_execute_source(&runtime, source, sizeof(source) - 1,
                "async-iterator-value-identity.js", NULL);
        }
        ASSERT_FALSE(item_is_error(promise));
        Item result = js_await_sync(promise);
        ASSERT_FALSE(item_is_error(result));
        EXPECT_EQ(result.item, b2it(true));
        runtime_cleanup(&runtime);
    }
}

TEST(JsRegExp, SplitSkipsUnobservableMissesAndKeepsProtocolEffects) {
    const char* cases[] = {
        R"JS(let input='x'.repeat(32000),out=input.split(/\r\n?|\n|\f/);out.length===1&&out[0]===input)JS",
        R"JS(JSON.stringify('a\r\nb\nc\fd'.split(/\r\n?|\n|\f/))==='["a","b","c","d"]')JS",
        R"JS(JSON.stringify('é😀one\r\ntwo漢\nlast'.split(/\r\n?|\n|\f/))==='["é😀one","two漢","last"]')JS",
        R"JS(''.split(/(?:)/).length===0&&'ab'.split(/(?:)/).join('|')==='a|b'&&'ab'.split(/$/).join('|')==='ab'&&'baaac'.split(/a*/).join('|')==='b|c')JS",
        R"JS(let out='😀a'.split(/(?:)/);out.length===3&&out[0].charCodeAt(0)===0xd83d&&out[1].charCodeAt(0)===0xde00&&out[2]==='a'&&'😀a'.split(/(?:)/u).join('|')==='😀|a')JS",
        R"JS(let seat=/x/y,r=/x/;r.constructor={[Symbol.species]:function(){return seat}};let out='axb'.split(r,1),end=seat.lastIndex;out.length===1&&out[0]==='a'&&end===2&&'abc'.split(r)[0]==='abc'&&seat.lastIndex===0)JS",
        R"JS(let seat=/$/y,r=/$/;r.constructor={[Symbol.species]:function(){return seat}};let out='abc'.split(r);out.length===1&&out[0]==='abc'&&seat.lastIndex===0)JS",
        R"JS(let saved=RegExp.prototype.exec,seats=[],out;try{RegExp.prototype.exec=function(s){seats.push(this.lastIndex);return saved.call(this,s)};out='abcx'.split(/x/)}finally{RegExp.prototype.exec=saved}out.join('|')==='abc|'&&seats.join(',')==='0,1,2,3')JS",
        R"JS(let descriptor=Object.getOwnPropertyDescriptor(RegExp.prototype,'exec'),reads=0,out;try{Object.defineProperty(RegExp.prototype,'exec',{configurable:true,get(){reads++;return descriptor.value}});out='abcx'.split(/x/)}finally{Object.defineProperty(RegExp.prototype,'exec',descriptor)}out.join('|')==='abc|'&&reads===4)JS",
        R"JS(let seat=/x/y,r=/x/,calls=0;seat.exec=function(s){calls++;return null};r.constructor={[Symbol.species]:function(){return seat}};let out='abc'.split(r);out[0]==='abc'&&calls===3&&seat.lastIndex===2)JS",
        R"JS(let seat=/x/y,r=/x/,caught=false;r.constructor={[Symbol.species]:function(){return seat}};Object.defineProperty(seat,'lastIndex',{writable:false});try{'abc'.split(r)}catch(e){caught=e instanceof TypeError}caught)JS",
        R"JS(let seat=/x/y,r=/x/,calls=0;r.constructor={[Symbol.species]:function(){return seat}};let limit={valueOf(){seat.exec=function(){calls++;return null};gc();return 99}};let out='abc'.split(r,limit);out[0]==='abc'&&calls===3)JS",
        R"JS(JSON.stringify('a1b2'.split(/(\d)/))==='["a","1","b","2",""]')JS",
        R"JS(/(old)/.exec('old');let input='a\nb\nc',out=input.split(/\n/);out.join('|')==='a|b|c'&&RegExp.lastMatch==='\n'&&RegExp.leftContext==='a\nb'&&RegExp.rightContext==='c'&&RegExp.$1==='')JS",
    };
    for (const char* backend : js_test_execution_modes()) {
        JsExecutionBackendScope selected(backend);
        for (bool collect : {false, true}) {
            for (const char* source : cases) {
                SCOPED_TRACE(backend);
                SCOPED_TRACE(collect);
                SCOPED_TRACE(source);
                Runtime runtime = {};
                runtime_init(&runtime);
                Item setup = transpile_js_to_mir(&runtime, "0;", "regexp-split-setup.js", NULL);
                ASSERT_FALSE(item_is_error(setup));
                gc_heap_t* gc = runtime.eval_context->heap->gc;
                gc_set_force_collect_interval(gc, collect ? 1 : 0);
                gc_set_poison_freed(gc, collect ? 1 : 0);
                Item result = transpile_js_to_mir(&runtime, source, "regexp-split-scan.js", NULL);
                EXPECT_FALSE(item_is_error(result));
                if (!item_is_error(result)) EXPECT_EQ(result.item, b2it(true));
                gc_set_force_collect_interval(gc, 0);
                gc_set_poison_freed(gc, 0);
                runtime_cleanup(&runtime);
            }
        }
    }
}

TEST(JsRegExp, BuiltinQuantifiedClassReplaceUsesWideSubjectSpans) {
    const char* cases[] = {
        // class families.
        R"JS(let cases=[['\\d+','é12漢34😀','é#漢#😀'],['\\D+','é12漢34😀','#12#34#'],['\\w+','éAb_漢09😀','é#漢#😀'],['\\W+','éAb_漢09😀','#Ab_#09#'],['\\s+','é\t \u00a0漢\u3000😀','é#漢#😀'],['\\S+','é\t \u00a0漢\u3000😀','#\t \u00a0#\u3000#']];let ok=true;for(let row of cases){let r=new RegExp(row[0],'g');r.lastIndex=99;ok=ok&&row[1].replace(r,'#')===row[2]&&r.lastIndex===0}ok)JS",
        // nul surrogates.
        R"JS(let s='\0\ud800A \udc00😀\0';s.replace(new RegExp('\\S+','g'),'#')==='# #'&&s.replace(new RegExp('\\W+','g'),'#')==='#A#'&&'\u180e\uFEFF'.replace(new RegExp('\\S+','g'),'#')==='#\uFEFF')JS",
        // substitution templates.
        R"JS('é 12 漢'.replace(new RegExp('\\d+','g'),"[$$][$&][$`][$'][$1][$<x>]")==='é [$][12][é ][ 漢][$1][$<x>] 漢'&&'😀12😃'.replace(new RegExp('\\d+','g'),"$`|$&|$'")==='😀😀|12|😃😃')JS",
        // sticky legacy state.
        R"JS(new RegExp('(x)').exec('x');let r=new RegExp('\\S+','gy');r.lastIndex=99;let out='é 漢'.replace(r,'#');out==='# 漢'&&r.lastIndex===0&&RegExp.input==='é 漢'&&RegExp.lastMatch==='é'&&RegExp.leftContext===''&&RegExp.rightContext===' 漢'&&RegExp.$1==='')JS",
        // no match state.
        R"JS(new RegExp('a').exec('za');let before=RegExp.lastMatch,r=new RegExp('\\S+','g');r.lastIndex=99;let s='\u00a0\u3000';s.replace(r,'#')===s&&r.lastIndex===0&&RegExp.lastMatch===before)JS",
        // flags and anchors.
        R"JS('é12漢34'.replace(new RegExp('\\d+','gi'),'#')==='é#漢#'&&'é\u00a0漢'.replace(new RegExp('\\s+','gi'),'#')==='é#漢'&&'é 漢'.replace(new RegExp('^\\S+','g'),'#')==='# 漢'&&'é 漢'.replace(new RegExp('\\S+$','g'),'#')==='é #')JS",
        // own exec fallback.
        R"JS(let r=new RegExp('\\S+','g'),calls=0;r.exec=function(s){calls++;if(calls>1)return null;let value=['z'];value.index=0;value.input=s;return value};let out='é'.replace(r,'[$&]');out==='[z]'&&calls===2)JS",
        // prototype exec fallback.
        R"JS(let r=new RegExp('\\S+','g'),saved=RegExp.prototype.exec,calls=0,out;try{RegExp.prototype.exec=function(s){calls++;return saved.call(this,s)};out='é'.replace(r,'#')}finally{RegExp.prototype.exec=saved}out==='#'&&calls===2)JS",
        // lastindex writable fallback.
        R"JS(let r=new RegExp('\\S+','g'),caught=false,coercions=0;Object.defineProperty(r,'lastIndex',{writable:false});try{'é'.replace(r,{toString(){coercions++;return '#'}})}catch(e){caught=e instanceof TypeError}caught&&coercions===1)JS",
        // coercion rechecks exec.
        R"JS(let r=new RegExp('\\S+','g'),calls=0,converted=0;let replacement={toString(){converted++;r.exec=function(){calls++;return null};let garbage=[];for(let i=0;i<12;i++)garbage.push({i});return '#'}};'é'.replace(r,replacement)==='é'&&converted===1&&calls===1)JS",
        // callback utf16 indices.
        R"JS(let seen=[],input='😀12😃34',out=input.replace(new RegExp('\\d+','g'),function(match,index,original){seen.push(index);return original===input?'#':'bad'});out==='😀#😃#'&&seen.length===2&&seen[0]===2&&seen[1]===6)JS",
        // retained results.
        R"JS(let out=('é'+String.fromCharCode(0)+'😀 漢').replace(new RegExp('\\S+','g'),'['+'好'+']');let legacy=RegExp.lastMatch,garbage=[];for(let i=0;i<32;i++)garbage.push({i,text:'discard'+i});out==='[好] [好]'&&legacy==='漢'&&RegExp.input==='é\0😀 漢')JS",
        // fallback modes.
        R"JS('😀12漢'.replace(new RegExp('\\D+','gu'),'#')==='#12#'&&'é12漢'.replace(new RegExp('\\d+','gd'),'#')==='é#漢'&&'éAb_漢09'.replace(new RegExp('\\w+','gi'),'#')==='é#漢#'&&'é\n12\n漢\n34'.replace(new RegExp('^\\d+','gm'),'#')==='é\n#\n漢\n#')JS",
        // coercion recompile.
        R"JS(let first=new RegExp('\\S+','g'),second=new RegExp('\\S+','g'),calls=0;let subject={toString(){calls++;first.compile('\\d+','g');return 'é12漢'}};let replacement={toString(){calls++;second.compile('\\d+','g');return '#'}};let a=first[Symbol.replace](subject,'#'),b='é12漢'.replace(second,replacement);a==='é#漢'&&b==='é#漢'&&calls===2&&first.lastIndex===0&&second.lastIndex===0)JS",
        // multiple context templates.
        R"JS('é1 漢2'.replace(new RegExp('\\d+','g'),"[$`|$&|$']")==='é[é|1| 漢2] 漢[é1 漢|2|]')JS",
        // terminal empty matches.
        R"JS(let r=new RegExp('(?:)','g');let out='ab'.replace(r,'-'),last=RegExp.lastMatch,left=RegExp.leftContext,right=RegExp.rightContext;out==='-a-b-'&&r.lastIndex===0&&last===''&&left==='ab'&&right===''&&''.replace(new RegExp('(?:)','g'),'-')==='-'&&'b'.replace(new RegExp('a*','g'),'-')==='-b-')JS",
        // more than million runs.
        R"JS(let count=1000003,ok=true;for(let text of ['é','a']){let input=(text+' ').repeat(count),r=new RegExp('\\S+','g'),out=input.replace(r,'#');let last=RegExp.lastMatch,left=RegExp.leftContext,right=RegExp.rightContext,original=RegExp.input;ok=ok&&out==='# '.repeat(count)&&r.lastIndex===0&&last===text&&left===input.slice(0,-2)&&right===' '&&original===input}ok)JS",
    };
    const char* backends[] = {"ast", "mir"};
    const bool collect_modes[] = {false, true};
    for (const char* backend : backends) {
        for (bool collect : collect_modes) {
            for (const char* source : cases) {
                SCOPED_TRACE(backend);
                SCOPED_TRACE(collect);
                SCOPED_TRACE(source);
                JsExecutionBackendScope selected(backend);
                Runtime runtime = {};
                runtime_init(&runtime);
                Item setup = transpile_js_to_mir(&runtime, "0;", "regexp-wide-setup.js", NULL);
                EXPECT_FALSE(item_is_error(setup));
                if (!item_is_error(setup)) {
                    gc_heap_t* gc = runtime.eval_context->heap->gc;
                    gc_set_force_collect_interval(gc, collect ? 1 : 0);
                    gc_set_poison_freed(gc, collect ? 1 : 0);
                    Item result = transpile_js_to_mir(&runtime, source, "regexp-wide-replace.js", NULL);
                    EXPECT_FALSE(item_is_error(result));
                    if (!item_is_error(result)) EXPECT_EQ(result.item, b2it(true));
                    gc_set_force_collect_interval(gc, 0);
                    gc_set_poison_freed(gc, 0);
                }
                runtime_cleanup(&runtime);
            }
        }
    }
}
