#pragma once

// D6.4.1, D8.4.1. The EvalContext owns the capsule. Callers transfer
// the binding without inspecting its realm, root vectors or agent state.
struct EvalContext;
struct Runtime;

bool js_context_present(EvalContext* owner);
bool js_context_has_input(EvalContext* owner);
bool js_runtime_state_init(EvalContext* context);
bool js_runtime_state_thread_matches(const EvalContext* context);
bool js_runtime_state_shutdown(EvalContext* context);
bool js_runtime_state_ensure_input(EvalContext* context);
bool js_runtime_context_enter_turn(Runtime* runtime, EvalContext* context);
void js_runtime_state_release_heap_resources(void);
void js_runtime_state_destroy_context(void);

static inline bool js_context_bind_if_present(EvalContext* owner) {
    return !js_context_present(owner) || js_runtime_state_init(owner);
}
