// S13.1.3v2 thread workers. Included only by concurrency.cpp. The parent
// schedules a local task handle. The native thread owns its own Runtime,
// scheduler, loop, activation and heap. Only detached messages cross heaps.
// A port belongs to one scheduler. Foreign senders touch only its locked
// queue and the async signal. They never dereference the owner or a GC root.
struct ThreadPort {
    uv_mutex_t lock;
    uv_async_t wake;
    LambdaTask* owner;
    Input** messages;
    int head, count, capacity, local_count;
    bool armed, closed, cancelled;
};

struct ThreadJob {
    uv_thread_t thread;
    uv_async_t parent_wake;
    ThreadPort* input;
    ThreadPort* addresses[LAMBDA_MAX_FUNCTION_ARGS];
    LambdaTask* proxy;       // parent thread only
    bool started;
    char* path;
    char* source;
    char* name;
    int argc;
    bool dry_run;
    InputResourcePolicy resource_policy;
    bool jit;
    bool has_io;
    SecurityIOClient io;
    char* directory;
    Input* arguments;
    Input* result;
    LambdaErrorCode error;
    char* failure;
    // A background cone compile (D8.3.1v3) has no proxy and runs nothing. Its
    // starting runtime lists it, cancels it and joins it before retiring.
    bool compile_only;
    atomic_int32 cancel;       // stop before the next module
    atomic_int32 compiled;     // 0 running, 1 published, 2 failed or cancelled
    ThreadJob* next_compile;
};

// Do not let an opaque handle or a nested error silently become null or
// smuggle a pointer into a foreign allocation domain. Bound cyclic graphs.
static bool thread_data(Item item, int depth = 0) {
    if (depth > 128) return false;
    switch (get_type_id(item)) {
        case LMD_TYPE_NULL: case LMD_TYPE_BOOL: case LMD_TYPE_INT:
        case LMD_TYPE_INT64: case LMD_TYPE_UINT64: case LMD_TYPE_FLOAT:
        case LMD_TYPE_STRING: case LMD_TYPE_SYMBOL: case LMD_TYPE_BINARY:
        case LMD_TYPE_DTIME: case LMD_TYPE_DECIMAL: case LMD_TYPE_ARRAY_NUM:
            return true;
        case LMD_TYPE_ARRAY: {
            ArrayReader reader(lam::gc_borrow(item.array));
            for (int64_t i = 0; i < item.array->length; ++i)
                if (!thread_data(reader.get(i).item(), depth + 1)) return false;
            return true;
        }
        case LMD_TYPE_MAP: {
            MapReader reader(lam::gc_borrow(item.map));
            auto iter = reader.entries();
            const char* key;
            ItemReader field;
            while (iter.next(&key, &field))
                if (!thread_data(field.item(), depth + 1)) return false;
            return true;
        }
        default: return false;
    }
}

static Input* thread_snapshot(Item value) {
    if (!thread_data(value)) return NULL;
    Pool* pool = mem_pool_create(NULL, MEM_ROLE_AST, "thread.message");
    if (!pool) return NULL;
    Input* input = Input::create(pool, nullptr);
    if (!input) { pool_destroy(pool); return NULL; }
    MarkBuilder builder(input);
    input->root = builder.deep_copy(value, true);
    return input;
}

static void thread_release(Input* input) {
    if (input) pool_destroy(input->pool);
}

static ThreadPort* thread_port_create(int capacity) {
    ThreadPort* port = (ThreadPort*)mem_calloc(1, sizeof(ThreadPort), MEM_CAT_EVAL);
    if (!port) return NULL;
    port->messages = (Input**)mem_calloc(capacity, sizeof(Input*), MEM_CAT_EVAL);
    if (!port->messages || uv_mutex_init(&port->lock) != 0) {
        mem_free(port->messages);
        mem_free(port);
        return NULL;
    }
    port->capacity = capacity;
    return port;
}

static void thread_port_free(ThreadPort* port) {
    for (int i = 0; i < port->count; ++i)
        thread_release(port->messages[(port->head + i) % port->capacity]);
    mem_free(port->messages);
    uv_mutex_destroy(&port->lock);
    mem_free(port);
}

static void thread_port_finish(ThreadPort* port) {
    uv_mutex_lock(&port->lock);
    port->closed = true;
    uv_mutex_unlock(&port->lock);
}

// Owner-loop teardown runs only after every child worker has joined.
static void thread_port_destroy(ThreadPort* port) {
    thread_port_finish(port);
    uv_close((uv_handle_t*)&port->wake, [](uv_handle_t* handle) {
        thread_port_free((ThreadPort*)handle->data);
    });
}

// The ordinary mailbox can still carry local handles and closures. Reserve
// its occupancy under the same lock so local and remote sends share one bound.
static bool thread_port_local(ThreadPort* port, int delta) {
    uv_mutex_lock(&port->lock);
    bool ok = port->count + port->local_count + delta <= port->capacity;
    if (ok) port->local_count += delta;
    uv_mutex_unlock(&port->lock);
    return ok;
}

static LambdaSendStatus thread_send(ThreadPort* port, Item message) {
    Input* snapshot = thread_snapshot(message);
    if (!snapshot) return LAMBDA_SEND_INVALID_HANDLE;
    uv_mutex_lock(&port->lock);
    LambdaSendStatus status = LAMBDA_SEND_OK;
    if (port->closed) status = LAMBDA_SEND_CLOSED;
    else if (port->count + port->local_count >= port->capacity) status = LAMBDA_SEND_FULL;
    else {
        port->messages[(port->head + port->count++) % port->capacity] = snapshot;
        if (port->armed) uv_async_send(&port->wake);
    }
    uv_mutex_unlock(&port->lock);
    if (status != LAMBDA_SEND_OK) thread_release(snapshot);
    return status;
}

static LambdaSendStatus thread_job_send(ThreadJob* job, Item message) {
    return thread_send(job->input, message);
}

static bool thread_receive(ThreadPort* port, Item* out) {
    Input* input = NULL;
    uv_mutex_lock(&port->lock);
    if (port->count) {
        input = port->messages[port->head];
        port->head = (port->head + 1) % port->capacity;
        port->count--;
    }
    uv_mutex_unlock(&port->lock);
    if (!input) return false;
    *out = copy_parsed_value(input->root);
    thread_release(input);
    return true;
}

static void thread_notify_receiver(uv_async_t* handle) {
    ThreadPort* port = (ThreadPort*)handle->data;
    uv_mutex_lock(&port->lock);
    bool cancel = port->cancelled;
    bool ready = port->count > 0;
    uv_mutex_unlock(&port->lock);
    LambdaTask* task = port->owner;
    if (cancel) lambda_task_cancel(task);
    else if (ready && task->state == LAMBDA_TASK_PARKED && task->park_kind == LAMBDA_PARK_RECEIVE) {
        // Dequeue on the owner's activation, with its context and roots bound.
        task->port_ready = true;
        lambda_task_resume(task);
    }
}

static bool thread_port_bind(ThreadPort* port, LambdaTask* owner) {
    if (uv_async_init(scheduler_loop(), &port->wake, thread_notify_receiver) != 0) return false;
    uv_unref((uv_handle_t*)&port->wake);
    port->wake.data = port;
    port->owner = owner;
    owner->inbox = port;
    uv_mutex_lock(&port->lock);
    port->local_count = owner->mailbox.count;
    port->armed = true;
    bool cancelled = port->cancelled;
    uv_mutex_unlock(&port->lock);
    if (cancelled) lambda_task_cancel(owner);
    return true;
}

static ThreadPort* thread_address(LambdaTask* task) {
    if (task->remote) return task->remote;
    if (task->worker) return NULL;
    if (task->inbox) return task->inbox;
    ThreadPort* port = thread_port_create(task->mailbox.capacity);
    if (!port) return NULL;
    if (!thread_port_bind(port, task)) { thread_port_free(port); return NULL; }
    if (task->state == LAMBDA_TASK_DONE) thread_port_finish(port);
    return port;
}

static void thread_job_cancel(ThreadJob* job) {
    ThreadPort* port = job->input;
    uv_mutex_lock(&port->lock);
    port->cancelled = true;
    if (port->armed) uv_async_send(&port->wake);
    uv_mutex_unlock(&port->lock);
}

static void thread_job_result(ThreadJob* job, Item result) {
    if (item_is_error(result)) {
        LambdaError* error = it2err(result);
        job->error = error ? error->code : ERR_INVALID_OPERATION;
        job->failure = mem_strdup(error && error->message ? error->message :
            "thread: procedure failed", MEM_CAT_EVAL);
    } else {
        job->result = thread_snapshot(result);
        if (!job->result) {
            job->error = ERR_INVALID_OPERATION;
            job->failure = mem_strdup("thread: result is not transferable", MEM_CAT_EVAL);
        }
    }
}

static void thread_run_procedure(ThreadJob* job, Runtime* runtime, Script* module) {
    EvalContext* eval = runtime_get_eval_context(runtime);
    RuntimeExecutionScope execution(eval);
    RuntimeModuleStateScope module_scope(eval);
    if (!module_scope.activate(module->module_state_id)) return;
    RootFrame roots(3);
    Rooted<Item> function(roots, interp_worker_procedure(runtime, module, job->name, job->argc));
    if (get_type_id(function.get()) != LMD_TYPE_FUNC) return;
    Rooted<Item> args(roots, copy_parsed_value(job->arguments->root));
    if (item_is_error(args.get())) return;
    void* list = ensure_typed_array(args.get(), LMD_TYPE_ANY);
    if (!list) return;
    args.set((Item){.array = (Array*)list});
    for (int i = 0; i < job->argc; ++i) {
        if (!job->addresses[i]) continue;
        // Materialize a send-only address in the worker's own heap. Reuse
        // the handle when the same address occurs twice in an argument list.
        int prev = 0;
        while (prev < i && job->addresses[prev] != job->addresses[i]) ++prev;
        if (prev < i) {
            args.get().array->items[i] = args.get().array->items[prev];
        } else {
            LambdaTask* remote = task_record_create(eval->scheduler, true);
            if (!remote) return;
            remote->remote = job->addresses[i];
            args.get().array->items[i] = remote->handle;
        }
    }
    Rooted<Item> target(roots, lambda_task_start_function(function.get(), (List*)args.get().array));
    LambdaTask* child = lambda_task_from_handle(target.get());
    if (!child) return;
    ThreadPort* port = job->input;
    if (!thread_port_bind(port, child)) return;
    uv_ref((uv_handle_t*)&port->wake);
    int status = lambda_scheduler_drain(eval->scheduler);
    uv_mutex_lock(&port->lock);
    port->closed = true;
    port->armed = false;
    uv_mutex_unlock(&port->lock);
    child->inbox = NULL;
    uv_close((uv_handle_t*)&port->wake, NULL);
    scheduler_loop_run(UV_RUN_NOWAIT);
    if (status >= 0 && child->state == LAMBDA_TASK_DONE)
        thread_job_result(job, lambda_task_result(child));
}

static void thread_worker_main(void* data) {
    ThreadJob* job = (ThreadJob*)data;
    if (lambda_uv_instance_create(&worker_loop) == 0) {
        Runtime runtime = {};
        runtime_init_worker(&runtime);
        runtime.dry_run = job->dry_run;
        runtime.resource_policy = job->resource_policy;
        interp_worker_jit(job->jit);
        if (job->compile_only) runtime.background_compile_cancel = &job->cancel;
        Input* output = NULL;
        EvalContext* eval = runtime_get_eval_context(&runtime);
        if (!job->has_io || (eval_context_bind_security_io(eval, &job->io) &&
                (!job->directory || eval_context_bind_security_directory(eval, job->directory)))) {
            Script* module = NULL;
            if (job->compile_only) {
                // Publish the compiled cone for later workers; run nothing.
                module = load_script(&runtime, job->path, job->source, false);
                bool published = module && module->jit_context && !atomic_load32(&job->cancel);
                atomic_store32(&job->compiled, published ? 1 : 2);
                log_debug("thread: background compile of %s %s", job->path,
                    published ? "published" : atomic_load32(&job->cancel) ? "cancelled" : "failed");
            } else {
                output = run_script_mir(&runtime, job->source, job->path, false, &module);
                if (output && module && !item_is_error(output->root))
                    thread_run_procedure(job, &runtime, module);
                else if (output) thread_job_result(job, output->root);
            }
        }
        if (runtime_try_cleanup(&runtime) != RUNTIME_CLEANUP_COMPLETE)
            log_error("thread: could not retire worker runtime");
#ifndef LAMBDA_NO_MIR
        release_thread_dynamic_imports();
#endif
        thread_release(output);
        scheduler_loop_run(UV_RUN_NOWAIT);
        if (lambda_uv_instance_destroy(worker_loop) != 0)
            log_error("thread: worker loop still has outstanding handles");
        worker_loop = NULL;
    }
    if (!job->compile_only) uv_async_send(&job->parent_wake);
    else if (!atomic_load32(&job->compiled)) atomic_store32(&job->compiled, 2);
}

static int thread_launch(ThreadJob* job) {
    uv_thread_options_t options = {};
    options.flags = UV_THREAD_HAS_STACK_SIZE;
    options.stack_size = 16 * 1024 * 1024;
    return uv_thread_create_ex(&job->thread, &options, thread_worker_main, job);
}

static void thread_notify_parent(uv_async_t* handle) {
    ThreadJob* job = (ThreadJob*)handle->data;
    if (job->proxy->state == LAMBDA_TASK_PARKED && job->proxy->park_kind == LAMBDA_PARK_THREAD)
        lambda_task_resume(job->proxy);
}

static void thread_job_free(ThreadJob* job) {
    thread_release(job->arguments);
    thread_release(job->result);
    if (job->input) thread_port_free(job->input);
    mem_free(job->path);
    mem_free(job->source);
    mem_free(job->name);
    mem_free(job->failure);
    mem_free(job->directory);
    mem_free(job);
}

static void thread_job_close(ThreadJob* job) {
    if (job->started) {
        thread_job_cancel(job);
        uv_thread_join(&job->thread);
    }
    job->proxy->worker = NULL;
    uv_close((uv_handle_t*)&job->parent_wake, [](uv_handle_t* handle) {
        thread_job_free((ThreadJob*)handle->data);
    });
}

// Resolve by definition identity, never by an ambiguous unqualified name.
static Script* thread_definition(Function* fn, const char** name) {
    if (fn->closure_field_count || !context->runtime) return NULL;
    ArrayList* scripts = context->runtime->scripts;
    for (int i = 0; scripts && i < scripts->length; ++i) {
        Script* module = (Script*)scripts->data[i];
        if (!module || !module->ast_root || (fn->def_module && fn->def_module != module)) continue;
        AstNode* node = ((AstScript*)module->ast_root)->child;
        while (node) {
            if (node->node_type == AST_NODE_CONTENT) {
                node = ((AstListNode*)node)->item;
                continue;
            }
            if (node->node_type == AST_NODE_PROC &&
                    (fn->def == node || (fn->fn_type && fn->fn_type == node->type))) {
                AstFuncNode* proc = (AstFuncNode*)node;
                if (!proc->name) return NULL;
                *name = proc->name->chars;
                return module;
            }
            node = node->next;
        }
    }
    return NULL;
}

// Whether the module cone holds at most `budget` bytes of Lambda source.
static bool thread_cone_within(Script* module, ArrayList* seen, size_t* bytes, size_t budget) {
    for (int i = 0; i < seen->length; ++i)
        if (seen->data[i] == module) return true;
    arraylist_append(seen, module);
    if (module->source) *bytes += strlen(module->source);
    if (*bytes > budget) return false;
    for (int i = 0; module->direct_imports && i < module->direct_imports->length; ++i)
        if (!thread_cone_within((Script*)module->direct_imports->data[i], seen, bytes, budget)) return false;
    return true;
}

static bool thread_same_text(const char* a, const char* b) {
    return a == b || (a && b && strcmp(a, b) == 0);
}

// Compile the worker's cone on a background thread of the starting runtime.
static void thread_compile_start(Runtime* runtime, const ThreadJob* worker) {
    ThreadJob* compile = (ThreadJob*)mem_calloc(1, sizeof(ThreadJob), MEM_CAT_EVAL);
    if (!compile) return;
    compile->compile_only = true;
    compile->jit = true;
    compile->path = mem_strdup(worker->path, MEM_CAT_EVAL);
    compile->source = worker->source ? mem_strdup(worker->source, MEM_CAT_EVAL) : NULL;
    compile->directory = worker->directory ? mem_strdup(worker->directory, MEM_CAT_EVAL) : NULL;
    compile->dry_run = worker->dry_run;
    compile->resource_policy = worker->resource_policy;
    compile->io = worker->io;
    compile->has_io = worker->has_io;
    if (!compile->path || (worker->source && !compile->source) ||
            (worker->directory && !compile->directory) || thread_launch(compile) != 0) {
        thread_job_free(compile);
        return;
    }
    compile->started = true;
    compile->next_compile = runtime->thread_compiles;
    runtime->thread_compiles = compile;
}

// Under AUTO a worker compiles a small module cone before its first call, so
// a short-lived worker runs its hot loops compiled. A larger cone would hold
// the first call while it compiles, so it starts from the host's cached T0
// templates and promotes its hot definitions. Its first start from a host
// runtime also compiles the cone in the background; once that is published to
// the MIR cache, later workers for the same module start compiled (D8.3.1v3).
// A worker that starts a large worker leaves it in T0, since that worker's
// runtime would retire before the compile helps. A compiled worker's own
// workers follow the same rules. The budget is LAMBDA_WORKER_JIT_THRESHOLD KiB
// of module source (256), tuning under D8.3.2.
static bool thread_worker_compiles(Script* module, const ThreadJob* job) {
    LambdaTier tier = lambda_tier_requested();
    if (tier != LAMBDA_TIER_AUTO) return tier == LAMBDA_TIER_JIT;
    const char* text = getenv("LAMBDA_WORKER_JIT_THRESHOLD");
    char* end = NULL;
    long kib = text && text[0] ? strtol(text, &end, 10) : -1;
    if (kib < 0 || !end || *end) kib = 256;
    ArrayList* seen = arraylist_new(16);
    size_t bytes = 0;
    bool small = seen && thread_cone_within(module, seen, &bytes, (size_t)kib * 1024);
    if (seen) arraylist_free(seen);
    if (small) return true;
    Runtime* runtime = context->runtime;
    for (ThreadJob* compile = runtime->thread_compiles; compile; compile = compile->next_compile) {
        if (thread_same_text(compile->path, job->path) && thread_same_text(compile->source, job->source)) {
            bool compiled = atomic_load32(&compile->compiled) == 1;
            log_debug("thread: %s starts %s", job->path, compiled ? "compiled" : "in T0 while it compiles");
            return compiled;
        }
    }
    if (runtime->thread_worker || runtime->mir_cache_disabled) return false;
    log_debug("thread: %s starts in T0 and compiles its cone in the background", job->path);
    thread_compile_start(runtime, job);
    return false;
}

bool lambda_thread_compiles_pending(Runtime* runtime) {
    for (ThreadJob* compile = runtime ? runtime->thread_compiles : NULL; compile; compile = compile->next_compile)
        if (!atomic_load32(&compile->compiled)) return true;
    return false;
}

void lambda_thread_compiles_retire(Runtime* runtime) {
    if (!runtime) return;
    for (ThreadJob* compile = runtime->thread_compiles; compile; compile = compile->next_compile)
        atomic_store32(&compile->cancel, 1);
    while (ThreadJob* compile = runtime->thread_compiles) {
        runtime->thread_compiles = compile->next_compile;
        uv_thread_join(&compile->thread);
        thread_job_free(compile);
    }
}

// Start immediately so a CPU-bound parent need not yield to launch work.
// Only completion runs as a scheduler poll, on the owning context.
static Item thread_job_start(LambdaTask* task, Item launch) {
    RootFrame roots(2);
    Rooted<Item> items(roots, launch);
    const char* name = NULL;
    Script* module = thread_definition(launch.array->items[0].function, &name);
    if (!module || !module->reference)
        return task_error(ERR_INVALID_OPERATION, "thread: expected a named module procedure without captures");
    int argc = (int)launch.array->length - 1;
    if (argc < 0 || argc > LAMBDA_MAX_FUNCTION_ARGS)
        return task_error(ERR_INVALID_OPERATION, "thread: too many arguments");
    Rooted<Item> args(roots, (Item){.array = array()});
    ThreadJob* job = (ThreadJob*)mem_calloc(1, sizeof(ThreadJob), MEM_CAT_EVAL);
    if (!job) return task_error(ERR_OUT_OF_MEMORY, "thread: launch allocation failed");
    for (int i = 0; i < argc; ++i) {
        Item arg = items.get().array->items[i + 1];
        LambdaTask* address = lambda_task_from_handle(arg);
        if (address) {
            job->addresses[i] = thread_address(address);
            if (!job->addresses[i]) {
                thread_job_free(job);
                return task_error(ERR_INVALID_STATE, "thread: could not bind reply address");
            }
            arg = ItemNull;
        }
        array_push_verbatim(args.get().array, arg);
    }
    job->arguments = thread_snapshot(args.get());
    if (!job->arguments) {
        thread_job_free(job);
        return task_error(ERR_INVALID_OPERATION, "thread: arguments are not transferable");
    }
    job->path = mem_strdup(module->reference, MEM_CAT_EVAL);
    job->source = module->source ? mem_strdup(module->source, MEM_CAT_EVAL) : NULL;
    job->name = mem_strdup(name, MEM_CAT_EVAL);
    job->argc = argc;
    job->dry_run = context->runtime->dry_run;
    job->resource_policy = context->runtime->resource_policy;
    const SecurityIOClient* io = eval_context_security_io(context);
    if (io) {
        job->io = *io;
        job->has_io = true;
        const char* directory = eval_context_security_directory(context);
        if (directory) {
            job->directory = mem_strdup(directory, MEM_CAT_EVAL);
            if (!job->directory) {
                thread_job_free(job);
                return task_error(ERR_OUT_OF_MEMORY, "thread: could not copy working directory");
            }
        }
    }
    job->proxy = task;
    job->input = thread_port_create(task->mailbox.capacity);
    if (job->path) job->jit = thread_worker_compiles(module, job);
    if (!job->path || !job->name || !job->input ||
            uv_async_init(scheduler_loop(), &job->parent_wake, thread_notify_parent) != 0) {
        thread_job_free(job);
        return task_error(ERR_INVALID_STATE, "thread: failed to initialize worker");
    }
    job->parent_wake.data = job;
    task->worker = job;
    int rc = thread_launch(job);
    if (rc != 0) {
        thread_job_close(job);
        return task_error(ERR_INVALID_STATE, uv_strerror(rc));
    }
    job->started = true;
    task->started = true;
    task->park_kind = LAMBDA_PARK_THREAD;
    lambda_task_park(task);
    return ItemNull;
}

static Item thread_job_join(LambdaTask* task) {
    ThreadJob* job = task->worker;
    uv_thread_join(&job->thread);
    RootFrame roots(1);
    job->started = false;
    Rooted<Item> result(roots, ItemNull);
    if (task->cancel_requested)
        result.set(task_error(ERR_CANCELLED, "thread: cancelled"));
    else if (job->result)
        result.set(copy_parsed_value(job->result->root));
    else if (job->failure)
        result.set(task_error(job->error, job->failure));
    else result.set(task_error(ERR_INVALID_STATE, "thread: could not initialize procedure"));
    thread_job_close(job);
    return result.get();
}
