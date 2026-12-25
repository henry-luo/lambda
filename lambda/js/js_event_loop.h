/**
 * JavaScript Event Loop for Lambda v15
 *
 * libuv-backed event loop with:
 * - nextTick queue for Node-compatible process.nextTick ordering
 * - Microtask queue (FIFO) for Promise callbacks
 * - Animation frame queue for requestAnimationFrame
 * - Timers via uv_timer_t for setTimeout/setInterval
 * - Main drain via uv_run() for post-script execution
 */
#pragma once
#include "lambda/core/api.h"

#ifdef __cplusplus
extern "C" {
#endif

#include "lambda/lambda.h"

struct JsEventLoopState;

// =============================================================================
// Event Loop Lifecycle
// =============================================================================

void js_event_loop_init(void);
bool js_event_loop_in_callback(void);
// Only an outer source entry may install or drain this turn's queues.
bool js_event_loop_begin_script_turn(bool outermost);
Item js_microtask_checkpoint_result(void);
// Attach Lambda's scheduler after a JS import activates the shared membrane
// without resetting queues or timers belonging to the current JS turn.
void js_event_loop_attach_lambda_scheduler(void);
int  js_event_loop_drain(void);
// retain the first thrown task completion while the existing native loop drains.
Item js_event_loop_drain_result(bool keep_intervals);
// Complete one headless script turn, including the render checkpoint and rAFs.
// Host-driven documents retain ownership of this cadence and only flush microtasks.
Item js_event_loop_drain_script_turn(bool has_dom_document, bool drain_timers);
bool js_event_loop_has_refed_handles(void);
// Bounded non-blocking pump (fires ready timers + microtasks, no watchdog wait).
void js_event_loop_pump_nowait(void);
// Coalesced rendering opportunities while an elapsed-clock snapshot is loading.
bool js_event_loop_pump_loading(void);
// Wait for one JS/libuv event, capped by max_wait_ms. Returns true when work
// other than the cap timer woke the loop, allowing condition waits to retry.
bool js_event_loop_pump_wait(int max_wait_ms);
// Await an explicit host readiness condition before snapshot cleanup retires timers.
int js_event_loop_wait_until(int (*predicate)(void*), void* user, int watchdog_ms);
// Deterministic clock used by headless browser fixtures. Advancing it fires
// due timers and a bounded number of animation frames without sleeping.
void js_event_loop_set_virtual_clock(bool enabled, double monotonic_ms);
// preserve elapsed load time and pending timers before selecting a fixed export frame.
void js_event_loop_freeze_load_clock(void);
bool js_event_loop_virtual_clock_enabled(void);
double js_event_loop_virtual_clock_now_ms(void);
int js_event_loop_advance_virtual_time(double delta_ms, int frame_steps);
void js_event_loop_shutdown(void);
void js_event_loop_set_auto_close_mode(bool enabled);
void js_event_loop_set_auto_close_after_load(bool enabled);
void js_event_loop_set_auto_close_settle_ms(double settle_ms);

// =============================================================================
// Microtask Queue
// =============================================================================

void js_microtask_enqueue(Item callback);
LAMBDA_RT_API void js_next_tick_enqueue(Item callback);
void js_microtask_flush(void);
Item js_microtask_flush_result(void);
// Run one nextTick or microtask callback, preserving FIFO page-turn order.
Item js_microtask_step(void);
int  js_microtask_pending_count(void);
bool js_microtask_is_running(void);
// Js57 P2c: bounded loop drain — runs uv_run(UV_RUN_NOWAIT) + microtask flush in
// tight turns until predicate(user) is non-zero or one of three bounds expires
// (watchdog_ms, max_no_progress turns, max_turns). See impl for details.
int  js_await_bounded_drain(int (*predicate)(void*), void* user,
                            int watchdog_ms, int max_no_progress, int max_turns);

// =============================================================================
// Animation Frame Queue
// =============================================================================

Item js_requestAnimationFrame(Item callback);
void js_cancelAnimationFrame(Item request_id);
int  js_animation_frame_has_pending(void);
int  js_animation_frame_flush(double timestamp_ms);
int  js_animation_frame_drain(int max_frames);

// =============================================================================
// Timers
// =============================================================================

// numeric handles share the existing timer/resource owner without foreign nominal objects.
// hosts can retain their source evaluator and coercion policy for HTML string handlers.
Item js_timer_normalize_handler(Item handler, Item (*to_string)(Item),
    Item (*source_task)(Item, void*), void* source_owner);
Item js_schedule_timer(Item callback, Item delay, Item args_array,
    bool has_args, bool is_interval, bool numeric_handle);
Item js_setTimeout(Item callback, Item delay);
Item js_setInterval(Item callback, Item delay);
void js_clearTimeout(Item timer_id);
void js_clearInterval(Item timer_id);
void js_event_loop_cancel_document_timers(void* dom_doc);
void js_event_loop_abandon_document_timers(void* dom_doc);
void js_event_loop_abandon_all_timers(void);

// Dynamic native callers keep every actual in one Array argument pack.
Item js_pack_args_span(Item* values, int count);

#ifdef __cplusplus
}
#endif
