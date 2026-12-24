#pragma once

#include "lambda/lambda.h"
#include "activation.h"
#include "lib/document_lifetime_guard.h"
#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LAMBDA_MAILBOX_DEFAULT_CAPACITY 1024

typedef struct LambdaScheduler LambdaScheduler;
typedef struct LambdaTask LambdaTask;
typedef struct LambdaTaskScope LambdaTaskScope;
struct uv_loop_s;
typedef void (*LambdaTaskCompletionFn)(LambdaTask* task, Item result, void* data);
typedef void (*LambdaTaskObserverDestroyFn)(void* data);
typedef void (*LambdaTaskAttachmentReleaseFn)(void* data);
typedef bool (*LambdaPromiseIsFn)(Item value);
typedef Item (*LambdaPromiseWaitFn)(Item promise, LambdaTask* waiter);
typedef Item (*LambdaHandleToPromiseFn)(Item handle);

typedef enum LambdaTaskState {
    LAMBDA_TASK_RUNNABLE = 0,
    LAMBDA_TASK_PARKED,
    LAMBDA_TASK_DONE,
} LambdaTaskState;

typedef enum LambdaSendStatus {
    LAMBDA_SEND_OK = 0,
    LAMBDA_SEND_FULL,
    LAMBDA_SEND_CLOSED,
    LAMBDA_SEND_INVALID_HANDLE,
} LambdaSendStatus;

LambdaScheduler* lambda_scheduler_create(int mailbox_capacity);
// JS and document hosts explicitly lend the reactor they already pump.
LambdaScheduler* lambda_scheduler_create_hosted(int mailbox_capacity);
void lambda_scheduler_destroy(LambdaScheduler* scheduler);
int lambda_scheduler_run_one(LambdaScheduler* scheduler);
int lambda_scheduler_run_ready(LambdaScheduler* scheduler);
// Owner-thread generation of completed scheduler turns, for quiescent host shutdown.
uint64_t lambda_scheduler_progress_generation(void);
int lambda_scheduler_drain(LambdaScheduler* scheduler);
int lambda_scheduler_live_count(const LambdaScheduler* scheduler);
// Owner-thread runtime shutdown: cancel and join document tasks before state
// teardown. Refuses reentry, active document guards or an undrivable owner.
bool lambda_scheduler_join_document_tasks(LambdaScheduler* scheduler);
// JSCU25: a parked JS async activation registers weakly with the attached
// scheduler. It counts as live while it waits and leaves when it settles or
// its carrier is collected; it keeps a drain going only while the loop could
// still settle it. Enter returns a token (0 without a scheduler); leave
// ignores a token whose scheduler is gone.
uint64_t lambda_scheduler_weak_enter(void);
void lambda_scheduler_weak_leave(uint64_t token);

// A task runs `entry(arg)` on its own activation; it is runnable at once.
LambdaTask* lambda_task_create(LambdaScheduler* scheduler, ActivationEntry entry,
    Item arg);
Item lambda_task_handle(LambdaTask* task);
#ifdef LAMBDA_NO_TASKS
// no task capability objects can be constructed in a synchronous profile.
static inline bool lambda_task_handle_is(Item item) { (void)item; return false; }
#else
bool lambda_task_handle_is(Item item);
#endif
LambdaTask* lambda_task_from_handle(Item item);
LambdaTaskState lambda_task_state(const LambdaTask* task);
// native handles tied to a task must use its scheduler's reactor.
struct uv_loop_s* lambda_task_uv_loop(const LambdaTask* task);
Item lambda_task_result(const LambdaTask* task);
bool lambda_task_cancel_requested(const LambdaTask* task);
bool lambda_task_set_cleanup_masked(LambdaTask* task, bool masked);

LambdaSendStatus lambda_task_send(LambdaTask* sender, LambdaTask* target, Item message);
bool lambda_task_mailbox_receive(LambdaTask* task, Item* out);
int lambda_task_mailbox_capacity(const LambdaTask* task);
uint64_t lambda_task_last_send_sequence(const LambdaTask* task);
uint64_t lambda_task_completion_sequence(const LambdaTask* task);

void lambda_task_park(LambdaTask* task);
void lambda_task_resume(LambdaTask* task);
void lambda_task_resume_external(LambdaTask* task, Item result);
void lambda_task_complete(LambdaTask* task, Item result);
bool lambda_task_cancel(LambdaTask* task);
// The one park point: park the running task (its wakeup is already
// registered) and return the value it is resumed with.
Item lambda_task_suspend(LambdaTask* task);
bool lambda_task_on_complete(LambdaTask* task, LambdaTaskCompletionFn callback,
    void* data, LambdaTaskObserverDestroyFn destroy_data);
// Task-owned native state; called only by its scheduler thread. `take` removes
// the entry without releasing it. Teardown releases remaining entries after
// any offload worker has joined (S12.4.2–S12.4.3).
bool lambda_task_attachment_install(LambdaTask* task, const void* key, void* data,
    LambdaTaskAttachmentReleaseFn release);
void* lambda_task_attachment_find(LambdaTask* task, const void* key);
void* lambda_task_attachment_take(LambdaTask* task, const void* key);
void lambda_concurrency_set_promise_bridge(LambdaPromiseIsFn is_promise,
    LambdaPromiseWaitFn wait_promise, LambdaHandleToPromiseFn handle_to_promise);

Item lambda_task_start_function(Item function, List* args);
Item lambda_task_start_thread(Item function, List* args, int64_t flags);
Item lambda_task_start_function_scoped(Item function, List* args, bool escapes);
// S13.3.1v2 `start(..., {owner: 'document'})`: the UI layer installs the probe
// naming the running document, and releases a document's tasks when it is
// discarded (cancel, then join; stalled and reentrant cleanup can remain incomplete)
Item lambda_task_start_document(Item function, List* args);
void lambda_set_document_probe(void* (*probe)(void));
// Owner-thread admission spans every scheduler used by this document. The
// host retains the guard until native destruction, including across retries.
typedef enum LambdaDocumentJoinProgress {
    LAMBDA_DOCUMENT_JOIN_ERROR = -1,
    LAMBDA_DOCUMENT_JOIN_DONE = 0,
    LAMBDA_DOCUMENT_JOIN_WAITING = 1,
    LAMBDA_DOCUMENT_JOIN_ADVANCED = 2,
} LambdaDocumentJoinProgress;
// Drive one scheduler without polling the shared loop; the host interleaves
// owners while keeping the document-wide admission guard alive.
LambdaDocumentJoinProgress lambda_document_tasks_progress(LambdaScheduler* scheduler,
    void* document, LambdaDocumentLifetimeGuard* guard);
bool lambda_document_tasks_have_pending_native_work(LambdaScheduler* scheduler, void* document);
struct Runtime;
// Cancel and join the background worker compiles this runtime started (D8.3.1v3).
void lambda_thread_compiles_retire(struct Runtime* runtime);
// Whether a background worker compile this runtime started is still running.
bool lambda_thread_compiles_pending(struct Runtime* runtime);
// Close scheduler-wide document admission and advance ready cleanup without polling libuv.
LambdaDocumentJoinProgress lambda_scheduler_document_tasks_progress(LambdaScheduler* scheduler);
// Owner-thread phases for deferred document destruction. The guard rejects new
// external starts even with no tasks and remains until explicitly ended after
// detach and native destruction; begin is idempotent for one document owner.
// The guard does not own the document or scheduler.
// Cancellation returns the live count (or -1 for an invalid owner); detach
// succeeds only after all descendants finish. The host retains the document and
// scheduler throughout; existing tasks can create masked-cleanup descendants.
bool lambda_document_retirement_guard_begin(LambdaScheduler* scheduler, void* document);
bool lambda_document_retirement_guard_end(LambdaScheduler* scheduler, void* document);
bool lambda_scheduler_has_document_retirement_guards(const LambdaScheduler* scheduler);
int lambda_document_tasks_cancel(LambdaScheduler* scheduler, void* document);
bool lambda_document_tasks_detach_joined(LambdaScheduler* scheduler, void* document);
// Requires an existing retirement guard. Cancels and joins at a quiescent
// boundary; false retains both task ownership and the guard for a later retry.
// Success detaches finished tasks, but the host must still end the guard.
bool lambda_document_tasks_join_guarded(LambdaScheduler* scheduler, void* document);
// Returns -1 without detaching when the document's tasks cannot yet join.
int lambda_document_tasks_release(void* document);
LambdaTaskScope* lambda_task_scope_enter(void);
LambdaTaskScope* lambda_task_scope_current(void);
Item lambda_task_scope_leave(LambdaTaskScope* scope, bool error_exit);
Item lambda_task_scope_unwind(LambdaTaskScope* base, bool error_exit);

// A blocking job run on the libuv thread pool while the calling task parks
// (io.exec, io.fetch; AR-E3v2). `run` sees only `data` and the job, on the
// worker thread. `progress` runs on the task's own stack after a
// lambda_offload_notify, and once more with final=true after run returns; it
// returns ItemNull to continue or an error, which aborts the job and is raised.
// `release` frees `data` for a job orphaned by scheduler teardown (a caller
// that returns frees its own data).
typedef struct LambdaOffload LambdaOffload;
typedef struct LambdaOffloadOps {
    void (*run)(LambdaOffload* job, void* data);
    Item (*progress)(void* data, bool final);
    void (*release)(void* data);
    // Optional blocking interrupt on a dedicated thread; run and cancel are
    // both joined before release. It must be safe concurrent with run.
    void (*cancel)(void* data);
} LambdaOffloadOps;
// ItemNull once run returned; the cancellation error, or the progress hook's.
Item lambda_task_offload(const LambdaOffloadOps* ops, void* data, int64_t progress_ms);
// Worker thread: ask for a progress call, at most once per progress_ms.
void lambda_offload_notify(LambdaOffload* job);
// Atomic; nonzero once the task was cancelled or the progress hook aborted.
const int* lambda_offload_cancel_flag(const LambdaOffload* job);

// Parks the running task until a socket is ready, on the loop rather than a
// pool thread (lambda.io.mail). A waiter serves one socket with one concurrent reader and writer;
// close it before the socket. wait returns 1 when ready, 0 when timeout_ms
// passed (0: no timeout), and -1 with *error set (cancellation or failure).
// Closing a waiter a task is parked on wakes that task with an error.
typedef struct LambdaSocketWaiter LambdaSocketWaiter;
LambdaSocketWaiter* lambda_socket_waiter_new(uint64_t socket);
struct uv_loop_s* lambda_socket_waiter_uv_loop(const LambdaSocketWaiter* waiter);
int lambda_socket_waiter_wait(LambdaSocketWaiter* waiter, bool writable, int64_t timeout_ms, Item* error);
void lambda_socket_waiter_close(LambdaSocketWaiter* waiter);
// The task running now: the root task on the base stack, NULL elsewhere
// outside a task (a generator body).
LambdaTask* lambda_task_running(void);
// Query the running task without allocating a root task for ordinary CLI results.
LambdaTask* lambda_task_running_if_present(void);
// Native argv copy, owned by the caller. Rejects values containing a NUL.
char* lambda_process_argument(Item value);
bool lambda_read_milliseconds(Item value, int64_t* out);

Item pn_send(Item handle, Item message);
Item pn_receive(void);
Item pn_wait1(Item handle);
Item pn_wait2(Item handle, Item timeout_ms);
Item pn_select(Item handles, Item timeout_ms);
Item pn_sleep(Item duration_ms);
Item pn_io_read(Item target);
Item pn_self(void);
Item pn_cancel(Item handle);
Item fn_to_promise(Item handle);


#ifdef __cplusplus
}
#endif
