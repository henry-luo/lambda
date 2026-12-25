// JavaScript call and construction entries share the activation and
// caller-owned result ABI with the Lambda interpreter and generated code.
#include "js_runtime_internal.hpp"
#include "js_interp.hpp"
#include "js_host_hooks.h"
#include "js_state_guards.h"
#include "js_exec_profile.h"
#include "mir/js_mir_runtime.h"
#include "mir/js_mir_dynamic.h"
#include "../runtime/runtime-state.h"
#include "../runtime/lambda-stack.h"
#include "../runtime/lambda-error.h"
#include "../runtime/lambda-root-frame.hpp"
#include "lib/ownership.hpp"

static Item js_call_constructor_body(Item function, Item this_value,
        Item* args, int argc, Item new_target, uint64_t* result_home,
        bool args_prerooted);
// v30: Helper to compute callback this value per ES spec OrdinaryCallBindThis.
// thisArg_item is the explicit thisArg (or ITEM_JS_UNDEFINED if not provided).
// For non-strict, non-arrow callbacks: undefined/null → globalThis.
static Item js_compute_callback_this(JsFunction* fn, Item thisArg_item) {
    // The uninitialized-this sentinel is not a value: sloppy-mode coercion would
    // turn it into globalThis or a wrapper object and silently hide the
    // pre-super() TDZ. It must reach the callee intact so a `this` read there
    // still throws (direct eval inside a derived constructor relies on this).
    if (thisArg_item.item == ITEM_JS_TDZ) return thisArg_item;
    const JsInterpHostOps* ops = js_fn_ast_script(fn) ? js_fn_ast_script(fn)->runtime_ops : NULL;
    if (ops) {
        // OrdinaryCallBindThis uses the defining realm's wrapper family on every call lane.
        MvpLmdRealmScope realm(mvp_lmd_interpreter_program(ops));
        return ops->bind_this(ops->state, thisArg_item, (fn->flags & JS_FUNC_FLAG_STRICT) != 0);
    }
    if (!(fn->flags & JS_FUNC_FLAG_STRICT) && !(fn->flags & JS_FUNC_FLAG_ARROW)) {
        if (thisArg_item.item == ITEM_JS_UNDEFINED || thisArg_item.item == ITEM_NULL || thisArg_item.item == 0) {
            return js_get_global_this();
        }
        if (!js_is_object_value(thisArg_item)) {
            return js_to_object(thisArg_item);
        }
    }
    return thisArg_item;
}

// GetThisEnvironment (ES2024 9.1.2.4). An arrow function has no this-binding of
// its own, so a `super()` written inside one belongs to the nearest enclosing
// activation that does have one. Reading the *current* activation instead made
// every arrow-hosted super() miss the derived constructor: the call either
// reported "may only be called once" (the arrow's activation is not a derived
// constructor) or left the constructor's `this` unbound, so its implicit return
// threw "Must call super constructor before accessing 'this'".






static void js_super_this_binding_push(Item initial_this) {
    JsCallActivation* activation = js_call_activation_current();
    activation->derived_constructor = true;
    activation->super_this_bound = false;
    js_super_this_value = initial_this;
}



static Item js_super_this_binding_finish(Item result) {
    JsCallActivation* activation = js_call_activation_current();
    if (!activation->derived_constructor) return result;
    bool initialized = activation->super_this_bound;
    Item bound_this = js_super_this_value;
    activation->derived_constructor = false;
    activation->super_this_bound = false;
    js_super_this_value = ItemNull;

    if (item_is_error(result)) return result;
    if (js_is_object_value(result)) return result;
    if (get_type_id(result) != LMD_TYPE_UNDEFINED && result.item != 0 && result.item != ITEM_JS_UNDEFINED) {
        return js_throw_type_error("Derived constructors may only return object or undefined");
    }
    if (!initialized) {
        // keep the interned view within the literal; an oversized manual length reads past it during hashing.
        Item msg = js_name_item("Must call super constructor before accessing 'this'",
                                                        sizeof("Must call super constructor before accessing 'this'") - 1);
        return js_throw_reference_error(msg);
    }
    return bound_this;
}











// V8's default --stack-size, in KB.
static const int64_t JS_V8_DEFAULT_STACK_SIZE_KB = 984;

extern "C" void js_set_stack_size_kb(int64_t kb) {
    // JC23: V8 counts KB of its own frames. Scale against V8's default so the
    // default flag keeps the default budget and N× the flag gives N× the depth.
    if (kb > 0) {
        if (kb < 16) kb = 16;
        if (kb > 1024 * 1024) kb = 1024 * 1024;
    }
    lambda_stack_set_budget(kb > 0 ? (size_t)(kb *
        (int64_t)LAMBDA_STACK_DEFAULT_BUDGET / JS_V8_DEFAULT_STACK_SIZE_KB) : 0);
    // a context already bound on this thread snapshotted the old budget
    if (context) context->stack_limit = lambda_stack_recoverable_limit();
}


Item js_construct_entry_ordinary(Item func_item, Item* args, int arg_count,
        Item new_target, uint64_t* result_home, bool args_prerooted) {
    ArgumentSpan arguments(args, arg_count, args_prerooted);
    if (!arguments.valid()) return ItemError;
    args = arguments.items();
    RootFrame roots(3);
    Rooted<Item> callee_root(roots, func_item);
    Rooted<Item> target_root(roots,
        new_target.item ? new_target : func_item);
    Rooted<Item> receiver_root(roots,
        js_constructor_create_object(callee_root.get(), target_root.get()));
    if (item_is_error(receiver_root.get())) return receiver_root.get();
    // The receiver is unpublished while the body runs, so a native local was
    // not sufficient under precise GC. Keep it rooted and forward the caller's
    // result home through the construct protocol (D6.2.1, D6.3.2).
    Item result = js_call_constructor_body(callee_root.get(), receiver_root.get(),
        args, arg_count, target_root.get(), result_home, true);
    if (item_is_error(result)) return result;
    return js_is_object_value(result) ? result : receiver_root.get();
}

Item js_construct_entry_native(Item func_item, Item* args, int arg_count,
        Item new_target, uint64_t* result_home, bool args_prerooted) {
    ArgumentSpan arguments(args, arg_count, args_prerooted);
    if (!arguments.valid()) return ItemError;
    args = arguments.items();
    JS_ROOTS(roots, callee_root, func_item, target_root, new_target.item ? new_target : func_item);
    JsFunction* fn = get_type_id(callee_root.get()) == LMD_TYPE_FUNC
        ? (JsFunction*)callee_root.get().function : NULL;
    if (!fn || !js_fn_native(fn)->construct) {
        return js_throw_type_error("is not a constructor");
    }
    return js_fn_native(fn)->construct(callee_root.get(), args, arg_count,
        target_root.get(), result_home);
}

Item js_native_construct_via_call_body(Item callee, Item* args, int argc,
        Item new_target, uint64_t* result_home) {
    RootFrame roots(3);
    Rooted<Item> callee_root(roots, callee);
    Rooted<Item> target_root(roots, new_target);
    Rooted<Item> receiver_root(roots,
        js_constructor_create_object(callee_root.get(), target_root.get()));
    if (item_is_error(receiver_root.get())) return receiver_root.get();
    Item result = js_call_constructor_body(callee_root.get(),
        receiver_root.get(), args, argc, target_root.get(), result_home, true);
    if (item_is_error(result)) return result;
    if (!js_is_object_value(result)) return receiver_root.get();
    JsFunction* fn = (JsFunction*)callee_root.get().function;
    // Native constructor factories return a fresh object instead of mutating
    // receiver_root. That explicit result still receives newTarget.prototype;
    // limiting the step to catalog intrinsics stranded host instances away
    // from their real methods after receiver/name dispatch was deleted.
    int default_class = fn && js_fn_intrinsic_class(fn) != JS_CLASS_NONE
        ? js_fn_intrinsic_class(fn) : JS_CLASS_OBJECT;
    return js_apply_constructed_default_prototype(result,
        target_root.get(), default_class);
}

// Only a real prefix needs a new buffer. The bound receiver never enters it.
class JsBoundArguments {
    int count_;
    RootSpan merged_;
public:
    JsBoundArguments(JsFunction* fn, Item* args, int count, int prefix)
        : count_(count >= 0 && prefix > 0 && prefix <= INT_MAX - count ? prefix + count : 0),
          merged_((size_t)count_) {
        Item* out = items();
        if (!out) return;
        const Item* bound = js_fn_bound(fn)->args;
        for (int i = 0; i < prefix; i++) out[i] = bound ? bound[i] : ItemNull;
        for (int i = 0; i < count; i++) out[prefix + i] = args ? args[i] : ItemNull;
    }
    Item* items() { return count_ ? merged_.items() : NULL; }
    int count() const { return count_; }
};

Item js_construct_entry_bound(Item func_item, Item* args, int arg_count,
        Item new_target, uint64_t* result_home, bool args_prerooted) {
    JsFunction* fn = get_type_id(func_item) == LMD_TYPE_FUNC
        ? (JsFunction*)func_item.function : NULL;
    if (!fn) return js_throw_type_error("is not a constructor");
    RootFrame roots(3);
    Rooted<Item> wrapper_root(roots, func_item);
    Rooted<Item> target_root(roots, js_bound_function_target(func_item));
    Rooted<Item> new_target_root(roots,
        new_target.item == func_item.item ? target_root.get() : new_target);
    if (target_root.get().item == wrapper_root.get().item) {
        return js_throw_type_error("bound target is not a constructor");
    }
    int bound_argc = js_fn_bound(fn)->argc;
    if (bound_argc == 0)
        return js_construct_value(target_root.get(), args, arg_count, new_target_root.get(), result_home, args_prerooted);
    JsBoundArguments merged(fn, args, arg_count, bound_argc);
    if (!merged.items()) return ItemError;
    // Bound [[Construct]] ignores [[BoundThis]], prepends the owned arguments,
    // and delegates through the target capability instead of redispatching by
    // observable wrapper name or metadata (D7.2.2).
    return js_construct_value(target_root.get(), merged.items(), merged.count(),
        new_target_root.get(), result_home, true);
}

Item js_call_entry_bound(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home, bool args_prerooted) {
    JsFunction* fn = get_type_id(func_item) == LMD_TYPE_FUNC
        ? (JsFunction*)func_item.function : NULL;
    if (!fn) return js_throw_type_error("is not a function");
    int bound_argc = js_fn_bound(fn)->argc;
    RootFrame roots(3);
    Rooted<Item> wrapper_root(roots, func_item);
    fn = (JsFunction*)wrapper_root.get().function;
    Rooted<Item> target_root(roots, js_bound_function_target(wrapper_root.get()));
    Rooted<Item> this_root(roots, js_function_get_bound_this(fn));
    if (!roots.valid()) return ItemError;
    if (target_root.get().item == ItemNull.item) {
        return js_throw_type_error("bound target is not callable");
    }
    if (bound_argc == 0) {
        // A receiver-only bind preserves the incoming argument list exactly;
        // avoid a second rooted span before the target's call entry (D6.3,
        // D7.2.2).
        js_opt_trace_record(JS_OPT_BOUND_CALL_FORWARD_ARGS, JS_OPT_REASON_NONE,
            JS_OPT_OUTCOME_TAKEN);
        return js_call(target_root.get(), this_root.get(), args, arg_count,
            result_home, args_prerooted);
    }
    JsBoundArguments merged(fn, args, arg_count, bound_argc);
    if (!merged.items()) return ItemError;
    // Bound [[Call]] owns only argument/this adaptation; target selection and
    // every semantic body remain in the target's stored capability (D7.2.2).
    return js_call(target_root.get(), this_root.get(), merged.items(), merged.count(),
        result_home, true);
}

extern "C" Item js_construct_value(Item callee, Item* args, int arg_count,
        Item new_target, uint64_t* result_home, bool args_prerooted) {
    if (arg_count < 0) return js_throw_type_error("invalid constructor argument count");
    ArgumentSpan arguments(args, arg_count, args_prerooted);
    if (!arguments.valid()) return ItemError;
    args = arguments.items();
    JS_ROOTS(roots, callee_root, callee, target_root, new_target.item ? new_target : callee);
    TypeId type = get_type_id(callee_root.get());
    if (type == LMD_TYPE_FUNC) {
        if (function_has_abi(callee_root.get().function, FN_ENTRY_ABI_MVP_LMD)) {
            // allocation, derived super() and new.target belong to MVP's own construct protocol.
            if (!mvp_lmd_is_constructor(callee_root.get()) || !mvp_lmd_is_constructor(target_root.get()))
                return js_throw_type_error("is not a constructor");
            Item result = lambda_item_resolve_pending_slot(mvp_lmd_class_invoke(
                callee_root.get(), make_js_undefined(), args, arg_count, target_root.get()));
            if (item_is_error(result)) {
                MvpLmdRealmScope realm(mvp_lmd_property_program(callee_root.get()));
                result = realm.complete(result, true);
            }
            return result_home ? lambda_item_adopt_scalar_home(result, result_home) : result;
        }
        JsFunction* fn = (JsFunction*)callee_root.get().function;
        if (!fn || !fn->construct) {
            return js_throw_type_error("is not a constructor");
        }
        return fn->construct(callee_root.get(), args, arg_count, target_root.get(),
            result_home, true);
    }
    if (js_is_proxy(callee_root.get())) {
        if (!js_has_construct_capability(callee_root.get())) {
            return js_throw_type_error("is not a constructor");
        }
        return js_proxy_trap_construct(callee_root.get(), args, arg_count,
            target_root.get());
    }
    return js_throw_type_error("is not a constructor");
}

static void js_prepare_new_target_for_call(bool install_new_target,
        Item construct_new_target) {
    if (install_new_target && construct_new_target.item != 0) {
        js_new_target = construct_new_target;
    } else if (install_new_target) {
        js_new_target = make_js_undefined();
    }
}

static RootFrameLifetime js_call_result_frame_lifetime(uint64_t* result_home) {
    // D6.3.3: an explicit caller home receives the result before the callee's
    // number temporaries retire; calls without one must keep those homes alive.
    return result_home ? RootFrameLifetime::ACTIVATION : RootFrameLifetime::NESTED;
}

// JC13/JC22: the one call kernel -- the sole semantic authority for [[Call]]
// and the body half of [[Construct]]. It is always inlined into its three
// entries, which differ only in constant operands: js_call_entry_generic (an
// ordinary callee's stored `invoke` capability *is* the kernel),
// js_call_constructor_body (explicit newTarget), and js_call_ast_direct.
// `ast_direct` may only remove a step whose precondition
// js_call_ast_direct_eligible proved; it never adds semantics (JC21).
static inline __attribute__((always_inline)) Item js_call_kernel(Item func_item,
        Item this_val, Item* args, int arg_count, uint64_t* result_home,
        bool args_prerooted, Item construct_new_target, bool ast_direct) {
    // JC23: the same native stack guard as the JIT's direct call sites, so
    // recursion alternating direct and dynamic calls meets one limit. The
    // budget still trips before discarded async recursion builds thousands of
    // unhandled rejected promises.
    if (lambda_stack_pointer() < context->stack_limit) {
        return js_throw_range_error(JS_CALL_STACK_EXCEEDED_MESSAGE);
    }
    // keep the exact argument span rooted through nested callbacks and their
    // collections; event listeners can re-enter the call kernel before return
    // (D7.2.2).
    ArgumentSpan arguments(args, arg_count, args_prerooted);
    if (!arguments.valid()) return ItemError;
    args = arguments.items();
    // JC17: one frame of distinct homes. The activation's callee home is also
    // the kernel's callee root, and an explicit newTarget is published into the
    // activation's own home before the first allocation below, so neither needs
    // a second slot. The super-`this` home stays for every activation: an arrow
    // that runs super() inside a derived constructor publishes through its own
    // activation as well as the native constructor's.
    JsOwnedCallActivation call_activation(func_item, this_val, args, arg_count,
        get_type_id(func_item) == LMD_TYPE_FUNC ? js_call_result_frame_lifetime(result_home)
            : RootFrameLifetime::NESTED);
    Item& receiver = call_activation.receiver();
    if (!ast_direct && get_type_id(func_item) != LMD_TYPE_FUNC) {
        // Proxy [[Call]] trap
        if (js_is_proxy(func_item) && js_proxy_has_callable_target(func_item)) {
            return js_proxy_trap_apply(func_item, this_val, args, arg_count);
        }
        // v18: throw TypeError for calling non-callable values
        static int error_count = 0;
        if (error_count < 20) {
            void* caller_addr = __builtin_return_address(0);
            FuncDebugInfo* caller_info = context && context->debug_info
                ? lookup_debug_info(context->debug_info, caller_addr)
                : nullptr;
            log_error("js_call_function: not a function (type=%d, argc=%d, this_type=%d) func_raw=0x%llx",
                get_type_id(func_item), arg_count, get_type_id(this_val),
                (unsigned long long)func_item.item);
            if (caller_info) {
                log_error("js_call_function caller: %s (%s:%u)",
                          caller_info->lambda_func_name ? caller_info->lambda_func_name : "?",
                          caller_info->source_file ? caller_info->source_file : "?",
                          caller_info->source_line);
            }
            error_count++;
        }
        // Log args for context
        for (int i = 0; i < arg_count && i < 5; i++) {
            log_error("  arg[%d]: type=%d raw=0x%llx", i, get_type_id(args[i]), (unsigned long long)args[i].item);
        }
        return js_throw_type_error("is not a function");
    }

    JsFunction* fn = (JsFunction*)func_item.function;

    if (!ast_direct && (!fn || (!js_fn_func_ptr(fn) && !js_fn_native(fn)->call &&
            js_fn_body_kind(fn) != JS_FUNCTION_BODY_AST))) {
        log_error("js_call_function: null function pointer");
        return ItemNull;
    }

    // A definition record is shared by closures. If a sibling predates its
    // P2 publication, refresh only this call boundary to the already-retained
    // satellite; no AST activation is resumed or transferred.
    if (construct_new_target.item == 0 && fn && fn->code &&
            fn->code->p2_promotion.state == FN_PROMOTION_COMPILED &&
            (fn->flags & JS_FUNC_FLAG_COMPILED_BODY) == 0 &&
            !js_function_promote_ast_body(fn,
                fn->code->p2_promotion.boxed_entry)) {
        log_error("js-p2: failed to refresh promoted definition");
        return ItemError;
    }

    // JSI18/D8.4.1: only an ordinary entry may replace the boxed AST body.
    // The kernel already roots the callee and actual span, so compilation may
    // allocate without exposing unrooted call operands to the collector.
    if (construct_new_target.item == 0 &&
            js_fn_body_kind(fn) == JS_FUNCTION_BODY_AST &&
            js_interp_promote_function_if_hot(fn)) {
        ast_direct = false;
    }

    bool analysis_known = (fn->flags & JS_FUNC_FLAG_ANALYSIS_KNOWN) != 0;
    bool derived_ctor_requested = (fn->flags & JS_FUNC_FLAG_DERIVED_CTOR) != 0;
    // `this` for an arrow comes exclusively from its closure environment; the
    // call receiver is intentionally ignored by ECMAScript.
    bool install_this = !(fn->flags & JS_FUNC_FLAG_ARROW);
    // A derived constructor implicitly observes new.target: SuperCall step 1 is
    // GetNewTarget() and forwards it to the parent's [[Construct]]. Without this
    // term a ctor whose body never names `new.target` leaves js_new_target at
    // the caller's stale value, so a builtin parent (class X extends Uint8Array)
    // fails GetPrototypeFromConstructor and hands back a base-prototype
    // instance — which then makes TypedArraySpeciesCreate resolve `constructor`
    // to the base and skip the subclass constructor entirely.
    // A construct protocol entry always scopes the explicit operand, even
    // when static body analysis found no source-level `new.target` read. A
    // nested ERROR/super call must restore the caller's active slot (D7.2.2).
    bool install_new_target = construct_new_target.item != 0 ||
        !analysis_known ||
        (fn->flags & JS_FUNC_FLAG_READS_NEW_TARGET) ||
        derived_ctor_requested;

    // Publish newTarget into the activation's rooted home before this-binding
    // coercion can allocate; no step between observes new.target.
    js_prepare_new_target_for_call(install_new_target, construct_new_target);
    // source functions own their lexical eval context; native forwarders
    // preserve it until they enter the actual source callee.
    if (!js_fn_native(fn)->call) {
        js_private_field_initializing = false;
        js_eval_initializer_context = js_fn_eval_initializer_context(fn);
    }
    // Bind 'this' for the duration of this call
    if (install_this) {
        // Native bodies implement their own [[Call]] semantics and must see the
        // exact receiver. Applying OrdinaryCallBindThis here turned null and
        // undefined into globalThis before built-in RequireObjectCoercible
        // checks could run (D7.2.2).
        if (!js_fn_native(fn)->call) {
            this_val = js_compute_callback_this(fn, this_val);
        }
        receiver = this_val;
        this_val = receiver;
        js_current_this = this_val;
    }
    // Switch to callee's module vars if it belongs to a different module
    RuntimeModuleStateScope module_state(context);
    if (!ast_direct && js_fn_module_state_id(fn) != UINT32_MAX &&
            !module_state.activate(js_fn_module_state_id(fn))) {
        return js_throw_type_error("function module state is unavailable");
    }
    Item prev_global = ItemNull;
    Item caller_global = ast_direct ? ItemNull : js_get_global_this();
    bool switched_global = !ast_direct && fn->home_global.item != 0 &&
        get_type_id(fn->home_global) == LMD_TYPE_MAP &&
        fn->home_global.item != caller_global.item;
    if (switched_global) prev_global = js_vm_swap_global_this(fn->home_global);
    // JSCU44: the callee resolves names against its own captured chain, on every
    // lane -- the fast lane skipping this is what let a caller's `with` leak
    // into a callee. Entering relinks one borrowed frame; the guard skips the
    // relink only when neither side has a with-scope at all.
    JsWithActivation with_activation;
    if (!ast_direct &&
            (js_runtime_state.with_head || (fn->flags & JS_FUNC_FLAG_USES_WITH) != 0)) {
        const JsWithData* callee_with = js_fn_with(fn);
        with_activation.enter((Item*)callee_with->env, callee_with->depth);
    }
    // For generator functions: set up callee proto so js_generator_create uses fn.prototype
    // If fn.prototype is not an object, js_generator_create falls back to depth-2.
    if (!ast_direct && (fn->flags & JS_FUNC_FLAG_GENERATOR) &&
            !(fn->code && fn->code->p2_promotion.state == FN_PROMOTION_COMPILED)) {
        js_generator_callee_proto = js_get_name_key(func_item, "prototype", 9);
    }
    bool derived_ctor_call = !ast_direct && derived_ctor_requested;
    if (derived_ctor_call) {
        js_super_this_binding_push(this_val);
        js_current_this = (Item){.item = ITEM_JS_TDZ};
    }
    Item method_home_class = js_fn_home_class(fn);
    if (method_home_class.item != ItemNull.item && method_home_class.item != 0 &&
        get_type_id(method_home_class) != LMD_TYPE_UNDEFINED) {
        js_current_private_home_class = method_home_class;
    }
    // Body entry (JC14). The prologue above already owns a rooted span for
    // `args`, so the body, native callbacks and `arguments` all borrow it.
    // `arguments` observes the original actual list even when every actual is
    // extra to the formal list (D7.2.2).
    js_pending_call_args = args;
    js_pending_call_argc = arg_count;
    Item result = ItemError;
    if (ast_direct) {
        // JC21: the guard proved an AST body, which never returns a pending
        // scalar, so the body-entry dispatch and pending resolve fold away.
        result = js_interp_call_function(fn, args, arg_count, result_home);
    } else {
#ifndef NDEBUG
    // The body entry is a finalization product; a metadata writer that skipped
    // re-finalization would otherwise run a stale body shape silently.
    if (fn->body != js_function_select_body_entry(fn)) {
        log_error("js-body-entry: stale body entry on fn=%p flags=0x%x name=%.*s",
            (void*)fn, fn->flags, fn->name ? (int)fn->name->len : 6,
            fn->name ? fn->name->chars : "(anon)");
    }
#endif
    if (!fn->body) {
        log_error("js-body-entry: function has no finalized body entry");
    } else if ((fn->flags & JS_FUNC_FLAG_COMPILED_BODY) &&
            fn->body == (JsBodyEntry)js_fn_func_ptr(fn) &&
            (js_fn_runtime_context(fn) != (Context*)context ||
             js_runtime_state_for((EvalContext*)context) != js_active_runtime_state) &&
            !js_runtime_owner_is_current(js_fn_runtime_context(fn), "js-invoke-fn")) {
        // O3: a compiled body runs on the Context that compiled it; a retained
        // owner must never route a call onto another evaluator. The two
        // thread-local compares are the whole check on the common path; the
        // out-of-line form only runs to confirm and log a mismatch.
    } else {
        // D6.2.1: a span entry forwards a pending wide scalar with its
        // payload in Context::mir_companion_slot; resolve it before native
        // code sees the Item.
        // O2: an async body owns its result promise, including rejection of a
        // throw before its first statement, so the kernel adds no async step.
        result = lambda_item_resolve_pending_slot(fn->body(func_item,
            js_current_this, args, arg_count, result_home));
    }
    }
    if (derived_ctor_call) {
        result = js_super_this_binding_finish(result);
    }
    if (switched_global) js_vm_swap_global_this(prev_global);
    if (result_home && lambda_item_uses_scalar_home(result)) {
        // D6.3: context-ABI MIR calls ignore the result-home argument; adopt
        // their transient scalar before the callee activation expires.
        result = lambda_item_adopt_scalar_home(result, result_home);
    }
    return result;
}

// [[Construct]] enters the same executable body as [[Call]], but the explicit
// newTarget operand is rooted and scoped by that body invocation. This entry
// is private to construct entries.
static Item js_call_constructor_body(Item function, Item this_value,
        Item* args, int argc, Item new_target, uint64_t* result_home,
        bool args_prerooted) {
    return js_call_kernel(function, this_value, args, argc, result_home,
        args_prerooted, new_target, false);
}

// The ordinary [[Call]] capability every non-bound function stores (JC13).
Item js_call_entry_generic(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home, bool args_prerooted) {
    return js_call_kernel(func_item, this_val, args, arg_count, result_home,
        args_prerooted, (Item){0}, false);
}



// The finalizer admits this entry only for code bodies that cannot observe an
// activation-local fact. Keep the callee and borrowed argument span rooted,
// but leave the caller activation installed: D7.2.2 requires exact roots,
// while D7.4.1 permits removing a protocol step after its guard proves it
// unobservable. `this_val` stays an ABI operand for the compiled body even
// though the admission contract has proven the body cannot read it.


// A strict compiled body that reads `this` still needs its receiver and method
// home, but does not need the generic call kernel's arguments/new.target/eval
// activation. The finalized flags and runtime state guard make that reduced
// activation explicit; every unsupported or stale shape resumes generically.


static bool js_call_compiled_light_is_active(Item func_item) {
    if (get_type_id(func_item) != LMD_TYPE_FUNC || !func_item.function ||
            !js_active_runtime_state) return false;
    JsFunction* fn = (JsFunction*)func_item.function;
    if (!js_fn_is_js_layout(fn) || fn->invoke != js_call_entry_compiled_light ||
            !fn->body || js_runtime_state.with_head ||
            js_fn_runtime_context(fn) != (Context*)context ||
            js_runtime_state_for((EvalContext*)context) != js_active_runtime_state) {
        return false;
    }
    uint32_t module_state_id = js_fn_module_state_id(fn);
    if (module_state_id != UINT32_MAX &&
            module_state_id != lambda_active_module_state_id()) return false;
    Item home_global = fn->home_global;
    return home_global.item == 0 || get_type_id(home_global) != LMD_TYPE_MAP ||
        home_global.item == js_get_global_this().item;
}

static bool js_call_compiled_this_is_active(Item func_item) {
    if (get_type_id(func_item) != LMD_TYPE_FUNC || !func_item.function ||
            !js_active_runtime_state) return false;
    JsFunction* fn = (JsFunction*)func_item.function;
    if (!js_fn_is_js_layout(fn) || fn->invoke != js_call_entry_compiled_this ||
            !fn->body || js_runtime_state.with_head ||
            js_fn_runtime_context(fn) != (Context*)context ||
            js_runtime_state_for((EvalContext*)context) != js_active_runtime_state) {
        return false;
    }
    uint32_t module_state_id = js_fn_module_state_id(fn);
    if (module_state_id != UINT32_MAX &&
            module_state_id != lambda_active_module_state_id()) return false;
    Item home_global = fn->home_global;
    return home_global.item == 0 || get_type_id(home_global) != LMD_TYPE_MAP ||
        home_global.item == js_get_global_this().item;
}

static Item js_call_compiled_light_direct(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home, bool args_prerooted) {
    if (lambda_stack_pointer() < context->stack_limit) {
        return js_throw_range_error(JS_CALL_STACK_EXCEEDED_MESSAGE);
    }
    RootFrame callee_roots(1, js_call_result_frame_lifetime(result_home));
    Rooted<Item> callee_root(callee_roots, func_item);
    ArgumentSpan arguments(args, arg_count, args_prerooted);
    if (!arguments.valid()) return ItemError;
    args = arguments.items();
    JsFunction* fn = (JsFunction*)callee_root.get().function;
    Item result = lambda_item_resolve_pending_slot(fn->body(callee_root.get(),
        this_val, args, arg_count, result_home));
    if (result_home && lambda_item_uses_scalar_home(result)) {
        result = lambda_item_adopt_scalar_home(result, result_home);
    }
    return result;
}

Item js_call_entry_compiled_light(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home, bool args_prerooted) {
    if (!js_call_compiled_light_is_active(func_item)) {
        return js_call_entry_generic(func_item, this_val, args, arg_count,
            result_home, args_prerooted);
    }
    js_opt_trace_record(JS_OPT_MIR_LIGHT_CALL, JS_OPT_REASON_NONE,
        JS_OPT_OUTCOME_TAKEN);
    js_opt_trace_record(JS_OPT_MIR_LIGHT_DIRECT_ACTIVATION,
        JS_OPT_REASON_NONE, JS_OPT_OUTCOME_TAKEN);
    return js_call_compiled_light_direct(func_item, this_val, args, arg_count,
        result_home, args_prerooted);
}

static Item js_call_compiled_this_direct(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home, bool args_prerooted) {
    if (lambda_stack_pointer() < context->stack_limit) {
        return js_throw_range_error(JS_CALL_STACK_EXCEEDED_MESSAGE);
    }
    RootFrame call_roots(3, js_call_result_frame_lifetime(result_home));
    Rooted<Item> callee_root(call_roots, func_item);
    Rooted<Item> previous_this_root(call_roots, js_current_this);
    Rooted<Item> previous_home_root(call_roots, js_current_private_home_class);
    ArgumentSpan arguments(args, arg_count, args_prerooted);
    if (!arguments.valid()) return ItemError;
    args = arguments.items();
    JsFunction* fn = (JsFunction*)callee_root.get().function;
    // The active call-activation slot is already an exact GC root. Install
    // the receiver there before invoking the compiled body (D6.3.2).
    js_current_this = this_val;
    Item method_home = js_fn_home_class(fn);
    if (method_home.item != ItemNull.item && method_home.item != 0 &&
            get_type_id(method_home) != LMD_TYPE_UNDEFINED) {
        js_current_private_home_class = method_home;
    }
    Item result = lambda_item_resolve_pending_slot(fn->body(callee_root.get(),
        js_current_this, args, arg_count, result_home));
    js_current_this = previous_this_root.get();
    js_current_private_home_class = previous_home_root.get();
    if (result_home && lambda_item_uses_scalar_home(result)) {
        result = lambda_item_adopt_scalar_home(result, result_home);
    }
    return result;
}

Item js_call_entry_compiled_this(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home, bool args_prerooted) {
    if (!js_call_compiled_this_is_active(func_item)) {
        return js_call_entry_generic(func_item, this_val, args, arg_count,
            result_home, args_prerooted);
    }
    js_opt_trace_record(JS_OPT_MIR_THIS_CALL, JS_OPT_REASON_NONE,
        JS_OPT_OUTCOME_TAKEN);
    js_opt_trace_record(JS_OPT_MIR_THIS_DIRECT_ACTIVATION, JS_OPT_REASON_NONE,
        JS_OPT_OUTCOME_TAKEN);
    return js_call_compiled_this_direct(func_item, this_val, args, arg_count,
        result_home, args_prerooted);
}


// JC21 guard: the facts that let an AST call site enter the kernel's direct
// instance. Every excluded shape keeps its full kernel step on the generic
// path, so a miss is observably identical to a hit (D7.4.1).
static inline bool js_call_ast_direct_eligible(Item callee) {
    if (get_type_id(callee) != LMD_TYPE_FUNC) return false;
    JsFunction* fn = (JsFunction*)callee.function;
    if (!fn || !js_fn_is_js_layout(fn) || fn->invoke != js_call_entry_generic ||
            js_fn_body_kind(fn) != JS_FUNCTION_BODY_AST) return false;
    if (fn->flags & (JS_FUNC_FLAG_GENERATOR | JS_FUNC_FLAG_ASYNC |
            JS_FUNC_FLAG_ASYNC_GEN | JS_FUNC_FLAG_DERIVED_CTOR |
            JS_FUNC_FLAG_USES_WITH | JS_FUNC_FLAG_HAS_BOUND_THIS |
            JS_FUNC_FLAG_TYPED_ARRAY_METHOD)) return false;
    if (js_fn_eval_initializer_context(fn) || js_runtime_state.with_head) return false;
    uint32_t module_state_id = js_fn_module_state_id(fn);
    if (module_state_id != UINT32_MAX &&
            module_state_id != lambda_active_module_state_id()) return false;
    return fn->home_global.item == 0 ||
        get_type_id(fn->home_global) != LMD_TYPE_MAP ||
        fn->home_global.item == js_get_global_this().item;
}

// JC21: the kernel instance for a guarded AST call site -- a pre-rooted
// [[Call]] whose module, realm, `with` chain and body kind are already proven.
static Item js_call_ast_direct(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home) {
    return js_call_kernel(func_item, this_val, args, arg_count, result_home,
        true, (Item){0}, true);
}

extern "C" Item js_call_from_ast(Item callee, Item this_val, Item* args,
        int arg_count, uint64_t* result_home) {
    if (js_call_ast_direct_eligible(callee)) {
        return js_call_ast_direct(callee, this_val, args, arg_count, result_home);
    }
    return js_call(callee, this_val, args, arg_count, result_home, true);
}

// JC13: the sole dynamic-call entry. It splits on the callee's layout, then
// tail-enters the callee's stored [[Call]] capability; for an ordinary
// function that capability is the kernel itself. Published Lambda functions
// retain their Core boxed ABI and cross through its own dynamic dispatcher.
// `result_home` and `args_prerooted` are the two ownership operands
// (D7.2.2); they qualify the call, they do not select a different kernel.
extern "C" Item js_call(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home, bool args_prerooted) {
    JS_RETURN_IF_ERROR(js_execution_interrupt_status());
    if (get_type_id(func_item) == LMD_TYPE_FUNC) {
        JsFunction* fn = (JsFunction*)func_item.function;
        // The shared module registry publishes Lambda exports as Core Function
        // values. Do not reinterpret their compact layout as JsFunction; their
        // boxed ABI performs the required signature and result-home handling.
        Function* lambda_fn = func_item.function;
        if (function_has_abi(lambda_fn, FN_ENTRY_ABI_MVP_LMD)) {
            // D7.2.2: host callbacks retain the MVP layout and caller-owned
            // arguments/result; never read the larger JsFunction invoke slot.
            RootFrame roots(2, js_call_result_frame_lifetime(result_home));
            if (!roots.valid()) return ItemError;
            Rooted<Item> callee(roots, func_item), receiver(roots, this_val);
            ArgumentSpan arguments(args, arg_count, args_prerooted);
            if (!arguments.valid()) return ItemError;
            args = arguments.items();
            Item result = lambda_item_resolve_pending_slot(mvp_lmd_class_invoke(
                callee.get(), receiver.get(), args, arg_count, make_js_undefined()));
            if (item_is_error(result)) {
                // native observers need the callee's Error object, including implicit builtin failures.
                MvpLmdRealmScope realm(mvp_lmd_property_program(callee.get()));
                result = realm.complete(result, true);
            }
            return result_home ? lambda_item_adopt_scalar_home(result, result_home) : result;
        }
        if (lambda_fn && (lambda_fn->entry_abi == FN_ENTRY_ABI_LAMBDA_BOXED_FUNCTION ||
                lambda_fn->entry_abi == FN_ENTRY_ABI_LAMBDA_BOXED_PROCEDURE ||
                lambda_fn->entry_abi == FN_ENTRY_ABI_HOST_ADAPTER ||
                lambda_fn->entry_abi == FN_ENTRY_ABI_LAMBDA_INTERPRETED)) {
            List lambda_args = {.items = args, .length = arg_count};
            return fn_call_into(lambda_fn, &lambda_args, result_home);
        }
        if (fn && fn->invoke) {
            return fn->invoke(func_item, this_val, args, arg_count, result_home,
                args_prerooted);
        }
        if (js_fn_is_js_layout(fn)) {
            log_error("js-call: published JavaScript function has no call entry");
            return ItemError;
        }
        return js_throw_type_error("value is not a callable JavaScript or Lambda function");
    }
    // A Proxy [[Call]] trap and the not-callable TypeError are kernel steps too.
    return js_call_entry_generic(func_item, this_val, args, arg_count,
        result_home, args_prerooted);
}

// Named ownership adapters kept for C callers and hosted modules; each only
// fixes the two ownership operands of js_call.
JS_FORWARD_ITEM(js_call_function, (Item func_item, Item this_val, Item* args, int arg_count), js_call, (func_item, this_val, args, arg_count, NULL, false))

extern "C" Item js_call_function_into(Item func_item, Item this_val, Item* args,
        int arg_count, uint64_t* result_home) {
    if (!result_home) {
        // `_into` is the explicit ownership boundary; accepting NULL would
        // silently fall back to an activation-local result home.
        log_error("js_call_function_into: missing caller result home");
        return ItemError;
    }
    return js_call(func_item, this_val, args, arg_count, result_home, false);
}



extern "C" Item js_call_export_into(Function* function, Item* args, int arg_count,
        uint64_t* result_home) {
    Context* runtime = (Context*)context;
    if (!runtime || !function || !result_home) return ItemError;
    if (!js_runtime_owner_is_current(runtime, "js-export-bridge")) return ItemError;
    Item callable = {.function = function};
    bool native_bigint = false;
    if (function_has_abi(function, FN_ENTRY_ABI_MVP_LMD))
        for (int i = 0; i < arg_count; i++) native_bigint |= js_is_native_bigint_egress(args[i]);
    RootFrame roots(1);
    if (!roots.valid()) return ItemError;
    Rooted<Item> callee(roots, callable);
    // Lambda scratch can be borrowed across the call. BigInt ingress rewrites
    // arguments, so it always receives an independent bounded span (S4.9.1).
    bool borrow = !native_bigint && lambda_side_root_contains_span(args, (size_t)arg_count);
    ArgumentSpan arguments(args, arg_count, borrow);
    if (!arguments.valid()) return ItemError;
    args = arguments.items();
    if (native_bigint) {
        for (int i = 0; i < arg_count; i++) {
            args[i] = js_native_bigint_to_bigint(args[i]);
            if (item_is_error(args[i])) return args[i];
        }
    }
    Item result = js_call(callee.get(), make_js_undefined(), args,
        arg_count, result_home, true);
    if (item_is_error(result)) {
        char message[256];
        js_error_lane_format(result, message, sizeof(message));
        log_error("js-export-bridge: %s", message);
    }
    return result;
}
JS_FORWARD_ITEM(js_call_export_0_into, (Function* function, uint64_t* result_home), js_call_export_into, (function, NULL, 0, result_home))

#define JS_EXPORT_CALL_PARAMS(...) __VA_ARGS__
#define DEFINE_JS_EXPORT_CALL_INTO(count, params, values) \
    extern "C" Item js_call_export_##count##_into(Function* function, \
            JS_EXPORT_CALL_PARAMS params, uint64_t* result_home) { \
        Item args[] = {JS_EXPORT_CALL_PARAMS values}; \
        return js_call_export_into(function, args, count, result_home); \
    }

DEFINE_JS_EXPORT_CALL_INTO(1, (Item a), (a))
DEFINE_JS_EXPORT_CALL_INTO(2, (Item a, Item b), (a, b))
DEFINE_JS_EXPORT_CALL_INTO(3, (Item a, Item b, Item c), (a, b, c))
DEFINE_JS_EXPORT_CALL_INTO(4, (Item a, Item b, Item c, Item d), (a, b, c, d))
DEFINE_JS_EXPORT_CALL_INTO(5, (Item a, Item b, Item c, Item d, Item e), (a, b, c, d, e))
DEFINE_JS_EXPORT_CALL_INTO(6, (Item a, Item b, Item c, Item d, Item e, Item f), (a, b, c, d, e, f))
DEFINE_JS_EXPORT_CALL_INTO(7, (Item a, Item b, Item c, Item d, Item e, Item f, Item g), (a, b, c, d, e, f, g))
DEFINE_JS_EXPORT_CALL_INTO(8, (Item a, Item b, Item c, Item d, Item e, Item f, Item g, Item h), (a, b, c, d, e, f, g, h))

#undef DEFINE_JS_EXPORT_CALL_INTO
#undef JS_EXPORT_CALL_PARAMS
