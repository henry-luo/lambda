// Call expressions, construction and templates.
#include "js_interp_internal.hpp"
#include "js_execution_internal.hpp"
#include "../jube/jube_registry.h"
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "js_builtin_catalog.hpp"
#include "lib/alloca.h"
#include "lib/log.h"

static bool js_interp_call_has_plain_arguments(JsCallNode* call, int* out_count) {
    if (!call || !out_count) return false;
    if (call->interp_call_shape_planned) {
        if (call->interp_has_spread_args) return false;
        *out_count = (int)call->interp_source_argc;
        return true;
    }
    // A malformed oversized list cannot fit the shared uint16_t fact. Retain
    // the established walker scan rather than silently narrowing its arity.
    int count = 0;
    for (JsAstNode* arg = (JsAstNode*)call->arguments; arg;
            arg = (JsAstNode*)arg->next) {
        if (arg->node_type == AST_NODE_SPREAD || count == INT_MAX) {
            return false;
        }
        count++;
    }
    *out_count = count;
    return true;
}

// dense argument Arrays own movable backing storage; callbacks receive stable
// exact roots with independent wide-number homes (D6.3.3-D6.3.4).
Item js_interp_copy_arguments(const Rooted<Item>& source, Item* values, int count) {
    for (int index = 0; index < count; index++) {
        values[index] = js_retain_scalar(source.get().array->items[index]);
        if (item_is_error(values[index])) return values[index];
    }
    return ItemNull;
}

static Item js_interp_host_call_array(Item callee, Item receiver, Item arguments,
        Item new_target) {
    RootFrame roots(4);
    if (!roots.valid()) return ItemError;
    Rooted<Item> function(roots, callee), self(roots, js_retain_scalar(receiver)),
        source(roots, arguments), target(roots, new_target);
    if (item_is_error(self.get())) return self.get();
    int64_t count = source.get().array->length;
    if (count > INT_MAX) return js_interp_host->fail(JS_INTERP_HOST_RANGE);
    ArgumentSpan values(NULL, (int)count);
    if (!values.valid()) return ItemError;
    Item copied = js_interp_copy_arguments(source, values.items(), (int)count);
    if (item_is_error(copied)) return copied;
    return js_interp_host->call(js_interp_host->state, function.get(), self.get(),
        values.items(), (int)count, target.get());
}

JsInterpMemberResult js_interp_eval_call_chain(JsInterpFrame* frame,
        JsCallNode* call, bool construct) {
    auto finish = [frame, call](JsInterpCompletion result) -> JsInterpMemberResult {
        if (result.kind == JS_INTERP_THROW) js_interp_trace_error_source(frame, (JsAstNode*)call, result.value);
        return {result, false};
    };
    if (!call) return finish(js_interp_throw(ItemError));
    int plain_arg_count = 0;
    bool has_plain_arguments = js_interp_call_has_plain_arguments(call, &plain_arg_count);
    RootFrame roots(6);
    Rooted<Item> callee_root(roots, ItemNull);
    Rooted<Item> this_root(roots, make_js_undefined());
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> arguments_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> super_base_root(roots, ItemNull);
    bool super_call = !construct && js_interp_identifier_is(
        (JsAstNode*)call->function, "super");
    bool intrinsic_require = !construct && call->function &&
        call->function->node_type == AST_NODE_IDENT &&
        js_interp_identifier_is((JsAstNode*)call->function, "require") &&
        ((JsIdentifierNode*)call->function)->entry == NULL &&
        !js_with_depth_active() &&
        // browser realms must resolve a missing loader as ReferenceError (D9.5.4).
        jube_global_profile_allows(JUBE_GLOBAL_NODE_ONLY) &&
        // A browser bundle can publish an AMD loader as window.require. Only
        // an unbound identifier is Lambda's implicit CommonJS require.
        !js_interp_global_exists(js_interp_name_key(
            ((JsIdentifierNode*)call->function)->name));
    bool intrinsic_dynamic_import = !construct && call->function &&
        call->function->node_type == AST_NODE_IDENT &&
        js_interp_identifier_is((JsAstNode*)call->function, "import") &&
        ((JsIdentifierNode*)call->function)->entry == NULL;
    // An optional call `eval?.(src)` is never a direct eval (§13.3.6.1).
    bool intrinsic_eval = !construct && !call->optional && call->function &&
        call->function->node_type == AST_NODE_IDENT &&
        js_interp_identifier_is((JsAstNode*)call->function, "eval");
    bool direct_arguments = has_plain_arguments && !super_call &&
        !intrinsic_require && !intrinsic_dynamic_import && !intrinsic_eval;
    if (!direct_arguments) {
        arguments_root.set(js_interp_array_new(0));
        if (item_is_error(arguments_root.get())) {
            return finish(js_interp_throw(arguments_root.get()));
        }
    }
    // Ordinary AST calls do not need a JavaScript arguments array. Keep the
    // evaluated values in one exact GC-root span and hand it to the call
    // kernel, avoiding the array allocation and apply-style copy round-trip.
    int count = direct_arguments ? plain_arg_count : 0;
    ScratchSpan scratch(count && call->interp_call_shape_planned ? frame->scratch() : ScratchWindow{},
        (uint32_t)count);
    ArgumentSpan arguments(scratch.words(), count);
    if (!arguments.valid()) return finish(js_interp_throw(ItemError));
    if (super_call) {
        // The generic dispatcher installed this constructor's home class,
        // deferred derived `this` binding, and active new.target. Resolve the
        // live parent through that shared state before evaluating arguments.
        this_root.set(js_interp_frame_this_binding(frame));
        callee_root.set(js_interp_super_base(frame, this_root.get(), true));
    } else if (call->function && (call->function->node_type == AST_NODE_MEMBER_EXPR ||
            call->function->node_type == AST_NODE_INDEX_EXPR)) {
        JsMemberNode* member = (JsMemberNode*)call->function;
        JsInterpMemberResult receiver = js_interp_eval_member_base(frame, member);
        if (receiver.completion.kind != JS_INTERP_NORMAL) return receiver;
        this_root.set(receiver.completion.value);
        if (receiver.optional_short_circuit) {
            if (js_ast_chain_continues(call, member))
                return {js_interp_normal(make_js_undefined()), true};
            // a grouped member completes before the outer call evaluates arguments.
            callee_root.set(make_js_undefined());
        } else {
            bool key_deferred = false;
            JsInterpCompletion key = js_interp_member_key_after_base(frame, member,
                this_root.get(), !js_interp_member_uses_super(member), false,
                key_root.home(), &key_deferred, js_interp_member_uses_super(member)
                    ? super_base_root.home() : NULL);
            if (key.kind != JS_INTERP_NORMAL) return finish(key);
            callee_root.set(js_interp_member_uses_super(member)
                ? js_interp_super_property(this_root.get(), super_base_root.get(),
                    key_root.get())
                : js_interp_property_read(this_root.get(), key_root.get()));
        }
    } else if (!intrinsic_require && !intrinsic_dynamic_import && call->function &&
            call->function->node_type == AST_NODE_IDENT && js_interp_resolves_by_name(frame,
                ((JsIdentifierNode*)call->function)->entry)) {
        JsInterpReference reference;
        JsInterpCompletion resolved = js_interp_eval_reference(frame, call->function,
            &reference, this_root.home(), key_root.home());
        if (resolved.kind != JS_INTERP_NORMAL) return finish(resolved);
        callee_root.set(js_interp_reference_read(frame, &reference));
        if (reference.lookup.kind == JS_INTERP_LOOKUP_OBJECT)
            this_root.set((Item){.item = reference.lookup.env->with_object});
    } else if (!intrinsic_require && !intrinsic_dynamic_import) {
        JsInterpMemberResult callee = js_interp_eval_chain_operand(frame, call,
            (JsAstNode*)call->function);
        if (callee.completion.kind != JS_INTERP_NORMAL) return callee;
        if (callee.optional_short_circuit) return callee;
        callee_root.set(callee.completion.value);
        if (call->function && call->function->node_type == AST_NODE_IDENT &&
                js_with_depth_active()) {
            this_root.set(js_get_last_with_binding_base_or_undefined(
                js_interp_name_key(((JsIdentifierNode*)call->function)->name)));
        }
    }
    if (call->optional && js_interp_is_nullish(callee_root.get())) {
        return {js_interp_normal(make_js_undefined()), true};
    }
    if (item_is_error(callee_root.get())) {
        return finish(js_interp_throw(callee_root.get()));
    }
    int argument_index = 0;
    for (JsAstNode* arg = (JsAstNode*)call->arguments; arg; arg = (JsAstNode*)arg->next) {
        if (arg->node_type == AST_NODE_SPREAD) {
            JsSpreadElementNode* spread = (JsSpreadElementNode*)arg;
            JsInterpCompletion source = js_interp_eval(frame,
                (JsAstNode*)spread->argument);
            if (source.kind != JS_INTERP_NORMAL) return finish(source);
            value_root.set(source.value);
            Item spread_result = js_interp_array_spread(arguments_root.get(), value_root.get());
            if (item_is_error(spread_result)) return finish(js_interp_throw(spread_result));
            continue;
        }
        JsInterpCompletion value = js_interp_eval(frame, arg);
        if (value.kind != JS_INTERP_NORMAL) return finish(value);
        value_root.set(value.value);
        if (direct_arguments) {
            arguments.items()[argument_index++] = value_root.get();
        } else {
            Item pushed = js_interp_array_append(arguments_root.get(), value_root.get());
            if (item_is_error(pushed)) return finish(js_interp_throw(pushed));
        }
    }
    if (intrinsic_eval) {
        Item intrinsic = js_interp_host->intrinsic_eval(js_interp_host->state);
        if (js_strict_equal(callee_root.get(), intrinsic).item == b2it(true)) {
            value_root.set(js_interp_array_at(arguments_root.get(), 0));
            if (item_is_error(value_root.get())) {
                return finish(js_interp_throw(value_root.get()));
            }
            Item result = js_interp_direct_eval(frame, value_root.get());
            return finish(js_interp_result(result));
        }
    }
    if (intrinsic_require &&
            js_array_length(arguments_root.get()) == 1) {
        // MIR resolves literal require targets against its compilation unit.
        // Preserve that exact rule for AST bodies before entering the shared
        // CJS resolver, whose cache and registry are the single authority.
        value_root.set(js_elements_get_int(arguments_root.get(), 0));
        if (item_is_error(value_root.get())) {
            return finish(js_interp_throw(value_root.get()));
        }
        if (get_type_id(value_root.get()) == LMD_TYPE_STRING && frame->script &&
                frame->script->reference) {
            String* requested = it2s(value_root.get());
            char resolved[512];
            jm_resolve_module_path(frame->script->reference, requested->chars,
                (int)requested->len, resolved, (int)sizeof(resolved));
            value_root.set(js_make_string(resolved));
        }
        Item result = js_require(value_root.get());
        return finish(js_interp_result(result));
    }
    if (intrinsic_dynamic_import && js_array_length(arguments_root.get()) >= 1) {
        value_root.set(js_elements_get_int(arguments_root.get(), 0));
        if (item_is_error(value_root.get())) {
            return finish(js_interp_throw(value_root.get()));
        }
        // Dynamic import performs ToString inside its Promise capability. In
        // particular, a coercion error rejects the returned promise instead
        // of escaping the import expression synchronously.
        value_root.set(js_interp_host->dynamic_import
            ? js_interp_host->dynamic_import(js_interp_host->state, value_root.get(),
                js_interp_script_origin(frame->script))
            : js_dynamic_import_at(value_root.get(), js_interp_script_origin(frame->script)));
        return finish(js_interp_result(value_root.get()));
    }
    if (super_call) {
        value_root.set(js_interp_host_call_array(callee_root.get(), this_root.get(),
            arguments_root.get(), js_interp_frame_new_target(frame)));
        if (item_is_error(value_root.get())) return finish(js_interp_throw(value_root.get()));
        // The parent runs before BindThisValue, including duplicate-super effects.
        if (js_interp_frame_this_binding(frame).item != ITEM_JS_TDZ)
            return finish(js_interp_throw(js_interp_host->fail(JS_INTERP_HOST_REFERENCE)));
        Item installed_this = js_interp_frame_store_this(frame, value_root.get());
        if (item_is_error(installed_this)) return finish(js_interp_throw(installed_this));
        Item initialized = js_interp_host->initialize_instance(js_interp_frame_constructor(frame), value_root.get(), 0);
        return finish(item_is_error(initialized) ? js_interp_throw(initialized)
            : js_interp_normal(value_root.get()));
    }
    Item result = ItemNull;
    {
        Item target = construct ? callee_root.get() : make_js_undefined();
        result = direct_arguments
            ? js_interp_host->call(js_interp_host->state, callee_root.get(), this_root.get(),
                arguments.items(), plain_arg_count, target)
            : js_interp_host_call_array(callee_root.get(), this_root.get(),
                arguments_root.get(), target);
    }
    // a wide result outlives this C frame; use the existing transient-number
    // ownership boundary before returning its completion (D6.3.4).
    result = js_scalar_storage_read(result, false);
    return finish(js_interp_result(result));
}

JsInterpCompletion js_interp_eval_call(JsInterpFrame* frame, JsCallNode* call,
        bool construct) {
    return js_interp_eval_call_chain(frame, call, construct).completion;
}

JsInterpCompletion js_interp_eval_template(JsInterpFrame* frame,
        JsTemplateLiteralNode* literal) {
    if (!literal) return js_interp_throw(ItemError);
    RootFrame roots(3);
    Rooted<Item> result_root(roots, js_make_string(""));
    Rooted<Item> chunk_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    if (item_is_error(result_root.get())) return js_interp_throw(result_root.get());
    JsAstNode* expression = literal->expressions;
    for (JsAstNode* quasi = literal->quasis; quasi;
            quasi = (JsAstNode*)quasi->next) {
        if (quasi->node_type != JS_AST_NODE_TEMPLATE_ELEMENT) {
            return js_interp_throw(js_throw_type_error("invalid template element"));
        }
        JsTemplateElementNode* element = (JsTemplateElementNode*)quasi;
        if (!element->cooked) {
            return js_interp_throw(js_throw_syntax_error(
                js_make_string("invalid escape in template literal")));
        }
        chunk_root.set(js_make_string_len(element->cooked->chars,
            (int)element->cooked->len));
        result_root.set(js_add(result_root.get(), chunk_root.get()));
        if (item_is_error(result_root.get())) return js_interp_throw(result_root.get());
        if (!element->tail) {
            if (!expression) {
                return js_interp_throw(js_throw_syntax_error(
                    js_make_string("missing template substitution")));
            }
            JsInterpCompletion substituted = js_interp_eval(frame, expression);
            if (substituted.kind != JS_INTERP_NORMAL) return substituted;
            // Template substitutions apply ToString directly. Routing this
            // through `+` would use the default coercion hint instead.
            value_root.set(js_interp_host->to_string(substituted.value));
            if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
            result_root.set(js_add(result_root.get(), value_root.get()));
            if (item_is_error(result_root.get())) return js_interp_throw(result_root.get());
            expression = (JsAstNode*)expression->next;
        }
    }
    return expression ? js_interp_throw(js_throw_syntax_error(
        js_make_string("extra template substitution"))) : js_interp_normal(result_root.get());
}

JsInterpCompletion js_interp_eval_tagged_template(JsInterpFrame* frame,
        JsTaggedTemplateNode* tagged) {
    if (!frame || !tagged || !tagged->quasi) return js_interp_throw(ItemError);
    int count = 0;
    for (JsAstNode* quasi = tagged->quasi->quasis; quasi;
            quasi = (JsAstNode*)quasi->next) count++;
    RootFrame roots(7);
    if (!roots.valid()) return js_interp_throw(ItemError);
    Rooted<Item> tag_root(roots, ItemNull);
    Rooted<Item> this_root(roots, make_js_undefined());
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> template_root(roots, ItemNull);
    Rooted<Item> arguments_root(roots, js_interp_array_new(0));
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> super_base_root(roots, ItemNull);
    RootSpan cooked_roots((size_t)count);
    RootSpan raw_roots((size_t)count);
    if (!cooked_roots.valid() || !raw_roots.valid()) return js_interp_throw(ItemError);
    Item* cooked = (Item*)(void*)cooked_roots.words();
    Item* raw = (Item*)(void*)raw_roots.words();
    if (item_is_error(arguments_root.get())) return js_interp_throw(arguments_root.get());

    if (tagged->tag->node_type == AST_NODE_MEMBER_EXPR ||
            tagged->tag->node_type == AST_NODE_INDEX_EXPR) {
        JsMemberNode* member = (JsMemberNode*)tagged->tag;
        bool super_property = js_interp_member_uses_super(member);
        if (super_property) {
            this_root.set(js_interp_super_this(frame));
            if (item_is_error(this_root.get())) return js_interp_throw(this_root.get());
        } else {
            JsInterpCompletion receiver = js_interp_eval(frame, (JsAstNode*)member->object);
            if (receiver.kind != JS_INTERP_NORMAL) return receiver;
            this_root.set(receiver.value);
        }
        bool deferred = false;
        JsInterpCompletion key = js_interp_member_key_after_base(frame, member, this_root.get(),
            !super_property, false, key_root.home(), &deferred,
            super_property ? super_base_root.home() : NULL);
        if (key.kind != JS_INTERP_NORMAL) return key;
        key_root.set(key.value);
        tag_root.set(super_property
            ? js_interp_super_property(this_root.get(), super_base_root.get(), key_root.get())
            : js_interp_property_read(this_root.get(), key_root.get()));
    } else if (tagged->tag->node_type == AST_NODE_IDENT && js_interp_resolves_by_name(frame,
            ((JsIdentifierNode*)tagged->tag)->entry)) {
        JsInterpReference reference;
        JsInterpCompletion resolved = js_interp_eval_reference(frame, tagged->tag,
            &reference, this_root.home(), key_root.home());
        if (resolved.kind != JS_INTERP_NORMAL) return resolved;
        tag_root.set(js_interp_reference_read(frame, &reference));
        if (reference.lookup.kind == JS_INTERP_LOOKUP_OBJECT)
            this_root.set((Item){.item = reference.lookup.env->with_object});
    } else {
        JsInterpCompletion tag = js_interp_eval(frame, tagged->tag);
        if (tag.kind != JS_INTERP_NORMAL) return tag;
        tag_root.set(tag.value);
        if (tagged->tag->node_type == AST_NODE_IDENT && js_with_depth_active()) {
            this_root.set(js_get_last_with_binding_base_or_undefined(
                js_interp_name_key(((JsIdentifierNode*)tagged->tag)->name)));
        }
    }
    if (item_is_error(tag_root.get())) return js_interp_throw(tag_root.get());

    int index = 0;
    for (JsAstNode* quasi = tagged->quasi->quasis; quasi;
            quasi = (JsAstNode*)quasi->next, index++) {
        if (quasi->node_type != JS_AST_NODE_TEMPLATE_ELEMENT) {
            return js_interp_throw(js_throw_syntax_error(
                js_make_string("invalid tagged template element")));
        }
        JsTemplateElementNode* element = (JsTemplateElementNode*)quasi;
        raw[index] = js_make_string_len(element->raw ? element->raw->chars : "",
            element->raw ? (int)element->raw->len : 0);
        cooked[index] = element->cooked
            ? js_make_string_len(element->cooked->chars, (int)element->cooked->len)
            : make_js_undefined();
        if (item_is_error(raw[index]) || item_is_error(cooked[index])) {
            return js_interp_throw(item_is_error(raw[index]) ? raw[index] : cooked[index]);
        }
    }
    template_root.set(js_interp_host->template_object(js_interp_host->state, frame->script, tagged->quasi, cooked, raw, count));
    if (item_is_error(template_root.get())) return js_interp_throw(template_root.get());
    Item pushed = js_interp_array_append(arguments_root.get(), template_root.get());
    if (item_is_error(pushed)) return js_interp_throw(pushed);
    for (JsAstNode* expression = tagged->quasi->expressions; expression;
            expression = (JsAstNode*)expression->next) {
        JsInterpCompletion value = js_interp_eval(frame, expression);
        if (value.kind != JS_INTERP_NORMAL) return value;
        value_root.set(value.value);
        pushed = js_interp_array_append(arguments_root.get(), value_root.get());
        if (item_is_error(pushed)) return js_interp_throw(pushed);
    }
    Item result = js_interp_host_call_array(tag_root.get(), this_root.get(),
        arguments_root.get(), make_js_undefined());
    return js_interp_result(result);
}
