// Expressions, references and value conversion.
#include "js_interp_internal.hpp"
#include "js_execution_internal.hpp"
#include "lambda/core/lambda-decimal.hpp"
#include <limits.h>
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "js_builtin_catalog.hpp"
#include "js_exec_profile.h"
#include "js_typed_array.h"
#include "../runtime/gc/gc_heap.h"
#include "../runtime/heap_api.h"
#include "../runtime/module_registry.h"
#include "lib/alloca.h"
#include "lib/log.h"
#include "radiant/tagged.hpp"

// a planned activation lends exact-root cells; general frames retain the common side-root API.
class JsInterpBinaryRoots {
    ScratchSpan scratch_;
    RootSpan fallback_;
    Item* values_;
    uint64_t homes_[2];
public:
    explicit JsInterpBinaryRoots(JsInterpFrame* frame)
        : scratch_(frame->scratch(), 2), fallback_(scratch_.valid() ? 0 : 2),
          values_(scratch_.valid() ? (Item*)(void*)scratch_.words() : fallback_.items()) {}
    bool valid() const { return values_ != NULL; }
    void set(int index, Item value) { values_[index] = lambda_item_adopt_scalar_home(value, homes_ + index); }
    Item get(int index) const { return values_[index]; }
};

void js_interp_trace_error_source(JsInterpFrame* frame, const JsAstNode* node, Item error) {
    // retained AST spans identify generic host errors without inspecting guest values.
    static __thread unsigned trace_count = 0;
    const char* setting = getenv("LAMBDA_JS_ERROR_SOURCE_TRACE");
    if (!setting || !*setting || !strcmp(setting, "0") || !item_is_error(error) || !frame || !frame->script || !node) return;
    unsigned limit = (unsigned)strtoul(setting, nullptr, 10);
    if (limit < 2) limit = 256;
    if (limit > 4096) limit = 4096;
    if (trace_count >= limit) return;
    char message[128];
    js_error_lane_format(error, message, sizeof(message));
    if (!strstr(message, "at byte ")) return; // detailed errors need no generic-source fallback.
    JsScript* script = frame->script;
    uint32_t start = node->source_span.start_byte, end = node->source_span.end_byte;
    if (!script->source || start > end || end > script->source_length) return;
    uint32_t length = end - start;
    if (length > 220) length = 220;
    log_error("js-error-source: event=%u error=%s file=%s span=%u:%u source=%.*s", ++trace_count,
        message, script->reference ? script->reference : "", start, end, (int)length, script->source + start);
}

static JsInterpCompletion js_interp_resume_completion(Item input);

// A parked body's resume input as the completion of the expression that
// parked it: an error input is a rejection, or a yield* that could not start.
static JsInterpCompletion js_interp_resumed(Item input) {
    if (item_is_error(input)) return js_interp_throw(input);
    return js_interp_resume_completion(input);
}

// await parks an async body until the awaited promise settles; elsewhere
// (a script-level await outside any async body) it drains synchronously.
// Implicit awaits (for-await steps) take the same path.
JsInterpCompletion js_interp_await_value(JsInterpFrame* frame, Item value) {
    RootFrame roots(1);
    Rooted<Item> target_root(roots, value);
    if (frame && frame->can_await) {
        // The same park as compiled code: an error input is the rejection.
        return js_interp_resumed(frame->generator_state
            ? js_gen_park(target_root.get(), JS_GEN_PARK_AWAIT)
            : js_await_park(target_root.get()));
    }
    Item result = js_await_sync(target_root.get());
    return js_interp_result(result);
}

// A resume input is an ordinary value; the private throw/return markers are
// what make the resumed program point abrupt.
static JsInterpCompletion js_interp_resume_completion(Item input) {
    if (js_gen_is_throw_signal(input)) {
        Item thrown = js_gen_throw_signal_value(input);
        return js_interp_throw(js_interp_host->raise(thrown));
    }
    if (js_gen_is_return_signal(input)) {
        return {JS_INTERP_RETURN, js_gen_return_signal_value(input), NULL, 0};
    }
    return js_interp_normal(input);
}

Item js_interp_super_this(JsInterpFrame* frame) {
    Item value = js_interp_frame_this(frame);
    if (value.item != ITEM_JS_TDZ) return value;
    return js_throw_reference_error(js_make_string(
        "Must call super constructor before accessing 'this'"));
}

Item js_interp_super_base(JsInterpFrame* frame, Item receiver, bool constructor) {
    return js_interp_host->prototype(constructor
        ? js_interp_frame_constructor(frame) : js_interp_frame_home_class(frame));
}

Item js_interp_super_property(Item receiver, Item base, Item key,
        Item value, bool write, bool strict) {
    if (item_is_error(base)) return base;
    return js_interp_host->property(js_interp_host->state, base, key, value,
        write ? JS_INTERP_HOST_SET : JS_INTERP_HOST_GET, strict, receiver);
}

static Item js_interp_reference_object(const JsInterpReference* reference) {
    return reference && reference->object_home
        ? (Item){.item = *reference->object_home} : ItemNull;
}

static Item js_interp_reference_key(const JsInterpReference* reference) {
    return reference && reference->key_home
        ? (Item){.item = *reference->key_home} : ItemNull;
}

static JsInterpMemberResult js_interp_eval_member_chain(JsInterpFrame* frame,
        JsMemberNode* member);

JsInterpMemberResult js_interp_eval_chain_operand(JsInterpFrame* frame,
        JsAstNode* site, JsAstNode* node) {
    // the parser preserves grouping in source extents rather than wrapper nodes.
    if (!js_ast_chain_continues(site, node)) return {js_interp_eval(frame, node), false};
    if (node && (node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR))
        return js_interp_eval_member_chain(frame, (JsMemberNode*)node);
    if (node && node->node_type == AST_NODE_CALL_EXPR)
        return js_interp_eval_call_chain(frame, (JsCallNode*)node, false);
    // a non-chain expression ends short-circuit propagation.
    return {js_interp_eval(frame, node), false};
}

JsInterpCompletion js_interp_eval_initializer_with_binding_name(
        JsInterpFrame* frame, JsAstNode* initializer, String* binding_name, Item property_name) {
    Item name = binding_name ? js_interp_name_key(binding_name) : property_name;
    if (name.item != ItemNull.item && initializer && initializer->node_type == AST_NODE_CLASS_EXPR) {
        JsClassNode* cls = (JsClassNode*)initializer;
        if (!cls->name) return js_interp_eval_class(frame, cls, false, name);
    }
    JsInterpCompletion result = js_interp_eval(frame, initializer);
    if (property_name.item == ItemNull.item || result.kind != JS_INTERP_NORMAL ||
            !initializer || (initializer->node_type != AST_NODE_FUNC_EXPR &&
                initializer->node_type != AST_NODE_ARROW_FUNC)) return result;
    RootFrame roots(2);
    Rooted<Item> key(roots, name), value(roots, result.value);
    Item named = js_interp_named_function(value.get(), key.get());
    return item_is_error(named) ? js_interp_throw(named) : js_interp_normal(value.get());
}

// The realm-owned row of literal values for this frame's immutable parser image.
static JsAstLiteralCacheEntry* js_interp_frame_literal_cache(JsInterpFrame* frame) {
    if (!frame->literal_cache) {
        const void* ast_image = frame->script->cache_template
            ? (const void*)frame->script->cache_template : (const void*)frame->script;
        frame->literal_cache = js_ast_literal_cache_acquire(ast_image,
            frame->script->runtime_literal_count);
    }
    return frame->literal_cache;
}

static JsInterpCompletion js_interp_property_key(JsInterpFrame* frame,
        JsMemberNode* member) {
    if (!member) return js_interp_throw(ItemError);
    if (!js_interp_hosted_bindings() && !member->computed && member->property &&
            member->property->node_type == AST_NODE_IDENT &&
            member->js_property_key_slot) {
        // A static name's canonical key is computed once per realm; the
        // property kernels then skip their by-bytes name-pool lookup.
        JsIdentifierNode* name = (JsIdentifierNode*)member->property;
        uint32_t slot = member->js_property_key_slot - 1;
        JsAstLiteralCacheEntry* cache = js_interp_frame_literal_cache(frame);
        Item key = ItemNull;
        if (js_ast_literal_cache_read(cache, slot, &key)) return js_interp_normal(key);
        if (!js_canonicalize_property_string(js_interp_name_key(name->name), &key)) {
            return js_interp_throw(ItemError);
        }
        if (cache) js_ast_literal_cache_write(cache, slot, key);
        return js_interp_normal(key);
    }
    if (!member->computed && member->property &&
            member->property->node_type == AST_NODE_IDENT) {
        Item result = js_interp_private_key_for_frame(frame,
            js_interp_name_key(((JsIdentifierNode*)member->property)->name));
        return js_interp_result(result);
    }
    RootFrame roots(1);
    Rooted<Item> key_root(roots, ItemNull);
    JsInterpCompletion key = js_interp_eval(frame, (JsAstNode*)member->property);
    if (key.kind != JS_INTERP_NORMAL) return key;
    key_root.set(key.value);
    Item result = js_interp_property_key_value(key_root.get());
    return js_interp_result(result);
}

// numeric element reads reuse the element kernels without allocating a property-name string.
JsInterpCompletion js_interp_member_key_after_base(JsInterpFrame* frame,
        JsMemberNode* member, Item base, bool require_object,
        bool defer_property_reference, uint64_t* key_home,
        bool* key_deferred, uint64_t* super_base_home,
        bool* dense_read) {
    if (!member || !key_home) return js_interp_throw(ItemError);
    if (key_deferred) *key_deferred = false;
    if (dense_read) *dense_read = false;
    if (!member->computed) {
        if (super_base_home) {
            Item super_base = js_interp_super_base(frame, base);
            if (item_is_error(super_base)) return js_interp_throw(super_base);
            *super_base_home = super_base.item;
        }
        if (require_object && !defer_property_reference) {
            Item checked = js_interp_coercible(base);
            if (item_is_error(checked)) {
                js_interp_trace_error_source(frame, member, checked);
                return js_interp_throw(checked);
            }
        }
        JsInterpCompletion key = js_interp_property_key(frame, member);
        if (key.kind == JS_INTERP_NORMAL) *key_home = key.value.item;
        return key;
    }
    JsInterpCompletion raw_key = js_interp_eval(frame, (JsAstNode*)member->property);
    if (raw_key.kind != JS_INTERP_NORMAL) return raw_key;
    if (dense_read) {
        TypeId key_type = get_type_id(raw_key.value);
        uint32_t index = 0;
        Item element = ItemNull;
        if ((key_type == LMD_TYPE_INT || key_type == LMD_TYPE_INT64 || key_type == LMD_TYPE_FLOAT) &&
                js_property_key_to_array_index(raw_key.value, &index)) {
            if (get_type_id(base) == LMD_TYPE_ARRAY &&
                    js_array_try_get_existing_own_dense_no_gc(base, index, &element)) {
                *dense_read = true;
                return js_interp_normal(element);
            }
            if (js_interp_host && get_type_id(base) == LMD_TYPE_ARRAY) {
                *dense_read = true;
                element = mvp_lmd_array_index_property(base, index, ItemNull, LMD_PROP_GET);
                return js_interp_result(element);
            }
            if (js_is_typed_array(base)) {
                *dense_read = true;
                element = js_elements_get_int(base, index);
                return js_interp_result(element);
            }
        }
    }
    RootFrame roots(1);
    Rooted<Item> raw_key_root(roots, raw_key.value);
    if (super_base_home) {
        Item super_base = js_interp_super_base(frame, base);
        if (item_is_error(super_base)) return js_interp_throw(super_base);
        *super_base_home = super_base.item;
    }
    if (require_object && !defer_property_reference) {
        Item checked = js_interp_coercible(base);
        if (item_is_error(checked)) {
            js_interp_trace_error_source(frame, member, checked);
            return js_interp_throw(checked);
        }
    }
    if (defer_property_reference) {
        *key_home = raw_key_root.get().item;
        if (key_deferred) *key_deferred = true;
        return js_interp_normal(raw_key_root.get());
    }
    Item canonical_key = js_interp_property_key_value(raw_key_root.get());
    if (item_is_error(canonical_key)) return js_interp_throw(canonical_key);
    *key_home = canonical_key.item;
    return js_interp_normal(canonical_key);
}

JsInterpMemberResult js_interp_eval_member_base(JsInterpFrame* frame,
        JsMemberNode* member, bool follow_chain) {
    if (js_interp_member_uses_super(member)) {
        Item receiver = js_interp_super_this(frame);
        return {js_interp_result(receiver), false};
    }
    JsInterpMemberResult object = follow_chain
        ? js_interp_eval_chain_operand(frame, member, (JsAstNode*)member->object)
        : JsInterpMemberResult{js_interp_eval(frame, (JsAstNode*)member->object), false};
    if (object.completion.kind != JS_INTERP_NORMAL || object.optional_short_circuit)
        return object;
    if (follow_chain && member->optional && js_interp_is_nullish(object.completion.value))
        return {js_interp_normal(make_js_undefined()), true};
    return object;
}

JsInterpCompletion js_interp_eval_reference(JsInterpFrame* frame,
        JsAstNode* node, JsInterpReference* out_reference,
        uint64_t* object_home, uint64_t* key_home,
        bool defer_property_reference, uint64_t* super_base_home,
        bool* optional_short_circuit) {
    if (!out_reference) return js_interp_throw(ItemError);
    if (optional_short_circuit) *optional_short_circuit = false;
    memset(out_reference, 0, sizeof(*out_reference));
    out_reference->object_home = object_home;
    out_reference->key_home = key_home;
    out_reference->super_base_home = super_base_home;
    if (node && node->node_type == AST_NODE_IDENT) {
        JsIdentifierNode* identifier = (JsIdentifierNode*)node;
        Item key = js_interp_name_key(identifier->name);
        if (key_home) *key_home = key.item;
        if (js_interp_activation_slot(frame, identifier->entry) >= 0) {
            out_reference->entry = identifier->entry;
            return js_interp_normal(ItemNull);
        }
        bool special_binding = js_interp_name_equals(identifier->name, "this") ||
            js_interp_name_equals(identifier->name, "new.target") ||
            js_interp_name_equals(identifier->name, "import.meta");
        // D8.4.3: linked eval code resolves the name through its
        // caller's live environments once, before the RHS runs.
        out_reference->by_name = !special_binding &&
            js_interp_resolves_by_name(frame, identifier->entry);
        if (out_reference->by_name) {
            out_reference->entry = identifier->entry;
            Item failure = ItemNull;
            out_reference->lookup = js_interp_lookup_name(frame, identifier->entry,
                identifier->name, &failure);
            if (item_is_error(failure)) return js_interp_throw(failure);
        } else {
            out_reference->entry = identifier->entry ? identifier->entry
                : js_interp_find_binding(frame, identifier->name);
            Item eval_value = ItemNull;
            out_reference->binding_uses_eval = js_interp_find_eval_binding_env(
                frame, out_reference->entry, key, &eval_value) != NULL;
        }
        if (js_with_depth_active()) {
            Item captured = js_capture_with_binding_from(key, out_reference->by_name
                ? js_interp_lookup_with_minimum_depth(frame, &out_reference->lookup)
                : js_interp_with_minimum_depth(frame, out_reference->entry));
            if (item_is_error(captured)) return js_interp_throw(captured);
            out_reference->with_lookup_completed = true;
            out_reference->with_binding = js_is_truthy(captured);
            if (out_reference->with_binding && object_home) {
                // A Reference keeps its resolved Object Environment base even
                // when the initializer mutates the with object before PutValue.
                *object_home = js_get_last_with_binding_base_or_undefined(key).item;
            }
        }
        if (out_reference->by_name) {
            out_reference->unresolvable_binding = !out_reference->with_binding &&
                out_reference->lookup.kind == JS_INTERP_LOOKUP_OUTER &&
                !js_interp_outer_name_exists(out_reference->lookup.outer_script,
                    identifier->name, out_reference->with_lookup_completed);
            return js_interp_normal(ItemNull);
        }
        if (!out_reference->with_binding && js_interp_name_equals(identifier->name,
                "arguments")) {
            out_reference->arguments_env = js_interp_arguments_env_for_binding(frame,
                out_reference->entry);
        }
        out_reference->unresolvable_binding = !out_reference->entry &&
            !out_reference->with_binding && !out_reference->arguments_env &&
            !out_reference->binding_uses_eval &&
            !special_binding &&
            !js_interp_import_binding(frame->script, out_reference->entry,
                identifier->name) &&
            !js_interp_global_exists(key, true);
        return js_interp_normal(ItemNull);
    }
    if (node && (node->node_type == AST_NODE_MEMBER_EXPR ||
            node->node_type == AST_NODE_INDEX_EXPR)) {
        JsMemberNode* member = (JsMemberNode*)node;
        RootFrame roots(2);
        Rooted<Item> object_root(roots, ItemNull);
        Rooted<Item> key_root(roots, ItemNull);
        bool super_property = js_interp_member_uses_super(member);
        JsInterpMemberResult object = js_interp_eval_member_base(frame, member,
            optional_short_circuit != NULL);
        if (object.completion.kind != JS_INTERP_NORMAL) return object.completion;
        if (object.optional_short_circuit) {
            *optional_short_circuit = true;
            return object.completion;
        }
        object_root.set(object.completion.value);
        bool defer_key = false;
        JsInterpCompletion key = js_interp_member_key_after_base(frame, member,
            object_root.get(), !super_property, defer_property_reference,
            key_root.home(), &defer_key, super_property ? super_base_home : NULL);
        if (key.kind != JS_INTERP_NORMAL) return key;
        if (object_home) *object_home = object_root.get().item;
        if (key_home) *key_home = key_root.get().item;
        out_reference->property = true;
        out_reference->super_property = super_property;
        out_reference->property_key_deferred = defer_key;
        return js_interp_normal(ItemNull);
    }
    if (node && node->node_type == AST_NODE_CALL_EXPR) {
        // Annex B accepts a call expression in sloppy assignment positions.
        // Evaluate the call for its side effects, then reject its non-reference
        // result without reading it, coercing it, or evaluating a RHS.
        JsInterpCompletion evaluated = js_interp_eval(frame, node);
        if (evaluated.kind != JS_INTERP_NORMAL) return evaluated;
        return js_interp_throw(js_throw_reference_error(js_make_string(
            "Invalid left-hand side in assignment")));
    }
    return js_interp_throw(js_throw_type_error("invalid assignment target"));
}

Item js_interp_reference_read(JsInterpFrame* frame,
        const JsInterpReference* reference) {
    if (!reference) return ItemError;
    if (reference->with_binding) {
        Item base = reference->object_home
            ? (Item){.item = *reference->object_home} : make_js_undefined();
        if (!js_interp_is_undefined(base)) {
            return js_with_get_binding_value(base, js_interp_reference_key(reference), frame->strict);
        }
        return js_get_with_binding_or_fallback(js_interp_reference_key(reference),
            make_js_undefined());
    }
    if (reference->by_name) {
        return js_interp_read_lookup(frame, &reference->lookup,
            it2s(js_interp_reference_key(reference)), reference->with_lookup_completed);
    }
    if (reference->arguments_env) {
        return js_interp_arguments_read(reference->arguments_env);
    }
    if (!reference->property) {
        return js_interp_read_binding(frame, reference->entry,
            reference->entry ? reference->entry->name
                : it2s(js_interp_reference_key(reference)));
    }
    if (reference->super_property) {
        Item base = reference->super_base_home
            ? (Item){.item = *reference->super_base_home} : js_interp_super_base(frame,
                js_interp_reference_object(reference));
        return js_interp_super_property(js_interp_reference_object(reference), base,
            js_interp_reference_key(reference));
    }
    return js_interp_host_property(js_interp_reference_object(reference),
        js_interp_reference_key(reference), ItemNull, JS_INTERP_HOST_GET);
}

Item js_interp_reference_write(JsInterpFrame* frame,
        const JsInterpReference* reference, Item value, bool initialize) {
    if (!reference) return ItemError;
    RootFrame roots(3);
    Rooted<Item> object_root(roots, js_interp_reference_object(reference));
    Rooted<Item> key_root(roots, js_interp_reference_key(reference));
    Rooted<Item> value_root(roots, value);
    if (reference->property && reference->property_key_deferred &&
            !reference->super_property) {
        TypeId key_type = get_type_id(key_root.get());
        uint32_t index = 0;
        if ((key_type == LMD_TYPE_INT || key_type == LMD_TYPE_INT64 || key_type == LMD_TYPE_FLOAT) &&
                js_property_key_to_array_index(key_root.get(), &index)) {
            if (get_type_id(object_root.get()) == LMD_TYPE_ARRAY &&
                    js_array_try_set_existing_own_dense_no_gc(object_root.get(), index, value_root.get()))
                return value_root.get();
            if (get_type_id(object_root.get()) == LMD_TYPE_ARRAY &&
                    !js_array_has_host_properties(object_root.get().array))
                return mvp_lmd_array_index_property(object_root.get(), index, value_root.get(),
                    LMD_PROP_SET | (frame->strict ? LMD_PROP_STRICT : 0));
            // primitive Number keys have no observable conversion; the shared setter rechecks after coercion.
            if (js_is_typed_array(object_root.get()))
                return mvp_lmd_typed_array_store(object_root.get(), (double)index,
                    value_root.get());
        }
    }
    if (reference->property && reference->property_key_deferred) {
        key_root.set(js_interp_property_key_value(key_root.get()));
        if (item_is_error(key_root.get())) return key_root.get();
    }
    if (reference->with_binding) {
        Item base = reference->object_home
            ? (Item){.item = *reference->object_home} : make_js_undefined();
        if (!js_interp_is_undefined(base)) {
            Item written = js_set_with_binding_base(base,
                key_root.get(), value_root.get(), frame->strict ? 1 : 0);
            if (item_is_error(written)) return written;
            if (js_is_truthy(written)) return value_root.get();
        }
        Item written = js_set_last_with_binding_if_valid(
            key_root.get(), value_root.get(), frame->strict ? 1 : 0);
        if (item_is_error(written)) return written;
        if (js_is_truthy(written)) return value_root.get();
    }
    if (reference->by_name) {
        if (reference->unresolvable_binding && frame->strict && !initialize) {
            return js_throw_reference_error(key_root.get());
        }
        return js_interp_write_lookup(frame, &reference->lookup, it2s(key_root.get()),
            value_root.get(), initialize, reference->with_lookup_completed);
    }
    if (reference->arguments_env) {
        return js_interp_arguments_write(reference->arguments_env, value_root.get());
    }
    if (!reference->property) {
        if (reference->unresolvable_binding && frame->strict && !initialize) {
            return js_throw_reference_error(key_root.get());
        }
        return js_interp_write_binding(frame, reference->entry,
            reference->entry ? NULL : it2s(key_root.get()), value_root.get(), initialize,
            reference->binding_uses_eval, reference->with_lookup_completed);
    }
    if (!reference->super_property) return js_interp_host_property(object_root.get(), key_root.get(),
        value_root.get(), JS_INTERP_HOST_SET, frame->strict);
    Item base = reference->super_base_home
        ? (Item){.item = *reference->super_base_home}
        : js_interp_super_base(frame, object_root.get());
    return js_interp_super_property(object_root.get(), base,
        key_root.get(), value_root.get(), true, frame->strict);
}

bool js_interp_is_numeric_comparison(Operator op) {
    switch (op) {
    case OPERATOR_EQ: case OPERATOR_NE: case OPERATOR_JS_STRICT_EQ: case OPERATOR_JS_STRICT_NE:
    case OPERATOR_LT: case OPERATOR_LE: case OPERATOR_GT: case OPERATOR_GE: return true;
    default: return false;
    }
}

static Item js_interp_binary(Operator op, Item left, Item right) {
    return js_interp_host->binary((int)op, left, right);
}

static bool js_interp_numeric_operand(JsInterpFrame* frame, JsAstNode* node,
        Item* value, uint64_t* scalar_home) {
    if (!node) return false;
    Item operand = ItemNull;
    if (node->node_type == AST_NODE_IDENT) {
        NameEntry* entry = ((JsIdentifierNode*)node)->entry;
        if (!entry || !entry->is_parameter || entry->scope != frame->parameter_scope)
            return false;
        operand = frame->parameter_values[entry->slot];
    } else if (node->node_type == AST_NODE_LITERAL) {
        JsLiteralNode* literal = (JsLiteralNode*)node;
        if (literal->literal_type == AST_LITERAL_NUMBER && !literal->bigint_str)
            operand = js_make_number(literal->value.number_value);
        else if (literal->literal_type == AST_LITERAL_BOOLEAN)
            operand = (Item){.item = b2it(literal->value.boolean_value)};
        else return false;
    } else return false;
    if (item_is_error(operand)) return false;
    // a second literal can reuse transient number homes; own both operands
    // locally until the callback-free comparison finishes (D6.3.3).
    *value = lambda_item_adopt_scalar_home(operand, scalar_home);
    return true;
}

static Operator js_interp_compound_operator(Operator op) {
    switch (op) {
    case OPERATOR_JS_ADD_ASSIGN: return OPERATOR_ADD;
    case OPERATOR_JS_SUB_ASSIGN: return OPERATOR_SUB;
    case OPERATOR_JS_MUL_ASSIGN: return OPERATOR_MUL;
    case OPERATOR_JS_DIV_ASSIGN: return OPERATOR_DIV;
    case OPERATOR_JS_MOD_ASSIGN: return OPERATOR_MOD;
    case OPERATOR_JS_EXP_ASSIGN: return OPERATOR_POW;
    case OPERATOR_JS_BIT_AND_ASSIGN: return OPERATOR_JS_BIT_AND;
    case OPERATOR_JS_BIT_OR_ASSIGN: return OPERATOR_JS_BIT_OR;
    case OPERATOR_JS_BIT_XOR_ASSIGN: return OPERATOR_JS_BIT_XOR;
    case OPERATOR_JS_LSHIFT_ASSIGN: return OPERATOR_JS_LSHIFT;
    case OPERATOR_JS_RSHIFT_ASSIGN: return OPERATOR_JS_RSHIFT;
    case OPERATOR_JS_URSHIFT_ASSIGN: return OPERATOR_JS_URSHIFT;
    default: return op;
    }
}

static Item js_interp_assignment_value(Operator op, Item old_value, Item value) {
    if (op == OPERATOR_ASSIGN) return value;
    Operator binary = js_interp_compound_operator(op);
    return binary == op ? js_interp_host->fail(JS_INTERP_HOST_CAPABILITY)
        : js_interp_binary(binary, old_value, value);
}

// old_root owns the non-moving string while RHS calls may append to the same binding.
class JsInterpStringAppendBorrow {
    uint64_t* home_;
public:
    explicit JsInterpStringAppendBorrow(uint64_t* home, bool enabled)
        : home_(enabled && get_type_id((Item){.item = *home}) == LMD_TYPE_STRING &&
              it2s((Item){.item = *home})->is_buffer ? home : NULL) {
        if (!home_) return;
        String* string = it2s((Item){.item = *home_});
        // parked async/generator appends can resume out of order; saturation freezes ownership.
        if (string->buffer_borrows == 31) {
            fn_string_freeze(string);
            home_ = NULL;
        } else string->buffer_borrows++;
    }
    void release() {
        if (home_) it2s((Item){.item = *home_})->buffer_borrows--;
        home_ = NULL;
    }
    ~JsInterpStringAppendBorrow() { release(); }
};

static bool js_interp_string_append_value(JsInterpFrame* frame,
        const JsInterpReference* reference, JsAssignmentNode* assignment, Item* value) {
    NameEntry* entry = reference->entry;
    if (js_interp_hosted_bindings() || frame->discarded_expression != (JsAstNode*)assignment ||
            assignment->op != OPERATOR_JS_ADD_ASSIGN || reference->property ||
            reference->by_name || reference->with_binding || reference->arguments_env ||
            reference->binding_uses_eval || !entry || entry->is_const ||
            entry->is_parameter || entry->is_function_name_binding ||
            entry->scope == frame->script->global_scope || js_interp_entry_in_slab(frame, entry))
        return false;
    int local = js_interp_activation_slot(frame, entry);
    if (local >= 0) { *value = js_retain_scalar(frame->activation->values[local]); return true; }
    JsInterpEnv* env = js_interp_find_binding_env(frame->env, entry);
    bool eligible = env && !env->host_cells && !env->source_module && entry->slot >= 0 &&
        (uint32_t)entry->slot < env->slot_count &&
        (env->binding_role == JS_INTERP_ENV_ORDINARY || env->binding_role == JS_INTERP_ENV_BODY_VARS);
    if (eligible) *value = js_interp_binding_slot_read(env, entry, false);
    return eligible;
}

static bool js_interp_is_logical_assignment(Operator op) {
    return op == OPERATOR_JS_AND_ASSIGN || op == OPERATOR_JS_OR_ASSIGN ||
        op == OPERATOR_JS_NULLISH_ASSIGN;
}

static bool js_interp_logical_assignment_keeps_old(Operator op, Item old_value) {
    if (op == OPERATOR_JS_AND_ASSIGN) return !js_is_truthy(old_value);
    if (op == OPERATOR_JS_OR_ASSIGN) return js_is_truthy(old_value);
    return op == OPERATOR_JS_NULLISH_ASSIGN && !js_interp_is_nullish(old_value);
}

Item js_interp_binding_raw_value(JsInterpFrame* frame, NameEntry* entry) {
    if (!frame || !entry) return ItemError;
    int local = js_interp_activation_slot(frame, entry);
    if (local >= 0) return js_retain_scalar(frame->activation->values[local]);
    if (js_interp_entry_in_slab(frame, entry)) {
        return lambda_active_module_var_at((uint32_t)entry->slot);
    }
    JsInterpEnv* env = js_interp_find_binding_env(frame->env, entry);
    if (!env || entry->slot < 0 || (uint32_t)entry->slot >= env->slot_count) {
        return ItemError;
    }
    return js_interp_binding_slot_read(env, entry);
}

static JsInterpMemberResult js_interp_eval_member_chain(JsInterpFrame* frame,
        JsMemberNode* member) {
    if (!member) return {js_interp_throw(ItemError), false};
    RootFrame roots(3);
    Rooted<Item> object_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> super_base_root(roots, ItemNull);
    bool super_property = js_interp_member_uses_super(member);
    JsInterpMemberResult object = js_interp_eval_member_base(frame, member);
    if (object.completion.kind != JS_INTERP_NORMAL || object.optional_short_circuit)
        return object;
    object_root.set(object.completion.value);
    bool key_deferred = false;
    bool dense_read = false;
    JsInterpCompletion key = js_interp_member_key_after_base(frame, member,
        object_root.get(), !super_property, false, key_root.home(), &key_deferred,
        super_property ? super_base_root.home() : NULL,
        super_property ? NULL : &dense_read);
    if (key.kind != JS_INTERP_NORMAL || dense_read) return {key, false};
    Item result = super_property
        ? js_interp_super_property(object_root.get(), super_base_root.get(),
            key_root.get())
        : js_interp_property_read(object_root.get(), key_root.get());
    return {js_interp_result(result), false};
}

// No coercion, TDZ check or PutValue refusal can be skipped on a miss.
static bool js_interp_mutable_number(JsInterpFrame* frame, JsAstNode* target,
        JsInterpLocal* local, Item* value) {
    if (!target || target->node_type != AST_NODE_IDENT) return false;
    NameEntry* entry = ((JsIdentifierNode*)target)->entry;
    if (!entry || entry->is_const || entry->is_function_name_binding ||
            !js_interp_local(frame, entry, local)) return false;
    *value = local->borrow(frame);
    return js_interp_is_number(*value);
}

// A Number carries no GC reference, but an RHS call can overwrite both its
// original slot and the transient number pool. Preserve it once (D6.3.3).
static JsInterpCompletion js_interp_number_left(JsInterpFrame* frame, Operator op,
        Item left, JsAstNode* rhs) {
    uint64_t home;
    Item held = lambda_item_adopt_scalar_home(left, &home);
    JsInterpCompletion right = js_interp_eval(frame, rhs);
    if (right.kind != JS_INTERP_NORMAL) return right;
    Item result = ItemNull;
    if (js_binary_number_pair((int)op, held, right.value, &result)) return js_interp_result(result);
    // The RHS can still require observable ToPrimitive. Never evaluate it twice.
    RootFrame roots(2);
    Rooted<Item> lhs_root(roots, held), rhs_root(roots, right.value);
    return js_interp_result(js_interp_binary(op, lhs_root.get(), rhs_root.get()));
}

static JsInterpCompletion js_interp_eval_literal(JsInterpFrame* frame, JsLiteralNode* literal) {
    switch (literal->literal_type) {
    case AST_LITERAL_NUMBER:
    case AST_LITERAL_STRING: {
        if (literal->runtime_literal_slot == UINT32_MAX) {
            if (literal->literal_type == AST_LITERAL_NUMBER && literal->bigint_str)
                return js_interp_normal(bigint_from_string(literal->bigint_str->chars, literal->bigint_str->len));
            return js_interp_normal(literal->literal_type == AST_LITERAL_NUMBER
                ? js_make_number(literal->value.number_value)
                : js_make_string_len(literal->value.string_value->chars,
                    literal->value.string_value->len));
        }
        js_interp_frame_literal_cache(frame);
        Item cached = ItemNull;
        if (js_ast_literal_cache_read(frame->literal_cache,
                literal->runtime_literal_slot, &cached)) {
            return js_interp_normal(cached);
        }
        Item value = literal->literal_type == AST_LITERAL_NUMBER
            ? bigint_from_string(literal->bigint_str->chars, literal->bigint_str->len)
            : js_make_string_len(literal->value.string_value->chars,
                literal->value.string_value->len);
        if (item_is_error(value) || !js_ast_literal_cache_write(frame->literal_cache,
                literal->runtime_literal_slot, value)) {
            return js_interp_throw(item_is_error(value) ? value : ItemError);
        }
        return js_interp_normal(value);
    }
    case AST_LITERAL_BOOLEAN:
        return js_interp_normal((Item){.item = b2it(literal->value.boolean_value)});
    case AST_LITERAL_NULL: return js_interp_normal(ItemNull);
    case AST_LITERAL_UNDEFINED: return js_interp_normal(make_js_undefined());
    default: return js_interp_throw(ItemError);
    }
}

static JsInterpCompletion js_interp_eval_unary(JsInterpFrame* frame, JsUnaryNode* unary) {
    if (unary->op == OPERATOR_JS_TYPEOF && unary->operand &&
            unary->operand->node_type == AST_NODE_IDENT) {
        JsIdentifierNode* identifier = (JsIdentifierNode*)unary->operand;
        Item key = js_interp_name_key(identifier->name);
        // The AST retains `this`, `new.target`, and `import.meta` as
        // identifier-shaped nodes, but they are activation/module bindings
        // rather than unresolvable references. Let the normal evaluator
        // resolve them instead of folding `typeof this` to "undefined".
        bool has_special_binding = js_interp_name_equals(identifier->name, "this") ||
            js_interp_name_equals(identifier->name, "new.target") ||
            js_interp_name_equals(identifier->name, "import.meta");
        // ECMAScript's `typeof` is the one identifier consumer that does
        // not throw for an unresolvable reference. A lexical TDZ still
        // has an entry and therefore follows the regular error path.
        bool unresolvable = false;
        if (!has_special_binding && js_interp_resolves_by_name(frame, identifier->entry)) {
            RootFrame roots(2);
            Rooted<Item> object(roots, ItemNull), reference_key(roots, ItemNull);
            JsInterpReference reference;
            JsInterpCompletion resolved = js_interp_eval_reference(frame, unary->operand,
                &reference, object.home(), reference_key.home());
            if (resolved.kind != JS_INTERP_NORMAL) return resolved;
            if (reference.unresolvable_binding) return js_interp_normal(js_make_string("undefined"));
            object.set(js_interp_reference_read(frame, &reference));
            return item_is_error(object.get()) ? js_interp_throw(object.get())
                : js_interp_normal(js_typeof(object.get()));
        }
        if (!has_special_binding && !identifier->entry) {
            NameEntry* entry = js_interp_find_binding(frame, identifier->name);
            bool arguments = js_interp_name_equals(identifier->name, "arguments") &&
                js_interp_arguments_env_for_binding(frame, entry);
            unresolvable = !arguments && !entry && !js_interp_global_exists(key) &&
                !js_interp_import_binding(frame->script, entry, identifier->name) &&
                !js_interp_find_eval_binding_env(frame, entry, key, NULL);
        }
        if (unresolvable) return js_interp_normal(js_make_string("undefined"));
    }
    if (unary->op == OPERATOR_JS_INCREMENT || unary->op == OPERATOR_JS_DECREMENT) {
        JsInterpLocal local;
        Item current;
        if (js_interp_mutable_number(frame, unary->operand, &local, &current)) {
            // Postfix publishes the old Number before its slot is overwritten.
            Item previous = unary->prefix ? ItemNull : js_retain_scalar(current);
            if (item_is_error(previous)) return js_interp_throw(previous);
            Item next = unary->op == OPERATOR_JS_INCREMENT
                ? js_increment_numeric(current) : js_decrement_numeric(current);
            if (item_is_error(next)) return js_interp_throw(next);
            local.store(frame, next);
            return js_interp_normal(unary->prefix ? next : previous);
        }
        RootFrame roots(6);
        Rooted<Item> reference_object_root(roots, ItemNull);
        Rooted<Item> reference_key_root(roots, ItemNull);
        Rooted<Item> super_base_root(roots, ItemNull);
        JsInterpReference reference;
        JsInterpCompletion ref = js_interp_eval_reference(frame,
            (JsAstNode*)unary->operand, &reference,
            reference_object_root.home(), reference_key_root.home(), false,
            super_base_root.home());
        if (ref.kind != JS_INTERP_NORMAL) return ref;
        Rooted<Item> old_root(roots, js_interp_reference_read(frame, &reference));
        if (item_is_error(old_root.get())) return js_interp_throw(old_root.get());
        Rooted<Item> numeric_root(roots, js_interp_host->unary(-1, old_root.get()));
        if (item_is_error(numeric_root.get())) return js_interp_throw(numeric_root.get());
        Rooted<Item> next_root(roots, js_interp_host->unary((int)unary->op, numeric_root.get()));
        if (item_is_error(next_root.get())) return js_interp_throw(next_root.get());
        Item set = js_interp_reference_write(frame, &reference, next_root.get(), false);
        if (item_is_error(set)) return js_interp_throw(set);
        // Postfix operators return the already-coerced numeric value, not
        // the original object or primitive read from the reference.
        return js_interp_normal(unary->prefix ? next_root.get() : numeric_root.get());
    }
    if (unary->op == OPERATOR_JS_DELETE) {
        if (unary->operand && (unary->operand->node_type == AST_NODE_MEMBER_EXPR ||
                unary->operand->node_type == AST_NODE_INDEX_EXPR)) {
            RootFrame roots(3);
            Rooted<Item> object_root(roots, ItemNull);
            Rooted<Item> key_root(roots, ItemNull);
            Rooted<Item> super_base_root(roots, ItemNull);
            JsInterpReference reference;
            JsMemberNode* member = (JsMemberNode*)unary->operand;
            bool super_property = js_interp_member_uses_super(member);
            bool optional_short_circuit = false;
            JsInterpCompletion resolved = js_interp_eval_reference(frame,
                (JsAstNode*)unary->operand, &reference, object_root.home(), key_root.home(),
                super_property, super_base_root.home(), &optional_short_circuit);
            if (resolved.kind != JS_INTERP_NORMAL) return resolved;
            // a short-circuited optional chain is a value, so delete succeeds
            // without evaluating a property key or invoking a delete trap.
            if (optional_short_circuit) return js_interp_normal((Item){.item = b2it(true)});
            // Evaluate the super reference before rejecting it: a null
            // super base must not preempt delete's mandated ReferenceError.
            if (reference.super_property) {
                return js_interp_throw(js_throw_reference_error(js_make_string(
                    "Cannot delete a super property")));
            }
            Item deleted = js_interp_host_property(js_interp_reference_object(&reference),
                    js_interp_reference_key(&reference), ItemNull, JS_INTERP_HOST_DELETE, frame->strict);
            return js_interp_result(deleted);
        }
        if (unary->operand && unary->operand->node_type == AST_NODE_IDENT) {
            Item result = js_interp_delete_identifier(frame,
                (JsIdentifierNode*)unary->operand);
            return js_interp_result(result);
        }
        JsInterpCompletion value = js_interp_eval(frame, (JsAstNode*)unary->operand);
        return value.kind == JS_INTERP_NORMAL ? js_interp_normal((Item){.item = b2it(true)})
            : value;
    }
    RootFrame roots(1);
    Rooted<Item> operand_root(roots, ItemNull);
    JsInterpCompletion operand = js_interp_eval(frame, (JsAstNode*)unary->operand);
    if (operand.kind != JS_INTERP_NORMAL) return operand;
    operand_root.set(operand.value);
    return js_interp_result(js_interp_host->unary((int)unary->op, operand_root.get()));
}

static JsInterpCompletion js_interp_eval_binary(JsInterpFrame* frame, JsBinaryNode* binary) {
    if (!js_interp_hosted_bindings() && frame->parameter_scope && frame->active_function &&
            frame->active_function->code->parameter_leaf_state == JS_PARAMETERS_NUMERIC &&
            js_interp_is_numeric_comparison(binary->op)) {
        AutoAssertNoGC no_gc;
        Item left = ItemNull, right = ItemNull;
        uint64_t left_scalar = 0, right_scalar = 0;
        if (js_interp_numeric_operand(frame, (JsAstNode*)binary->left, &left, &left_scalar) &&
                js_interp_numeric_operand(frame, (JsAstNode*)binary->right, &right, &right_scalar)) {
            js_opt_trace_record(JS_OPT_AST_PRIMITIVE_COMPARE, JS_OPT_REASON_NONE,
                JS_OPT_OUTCOME_TAKEN);
            Item result = js_interp_binary(binary->op, left, right);
            return js_interp_result(result);
        }
    }
    if (binary->op == OPERATOR_IN && binary->left &&
            binary->left->node_type == AST_NODE_IDENT) {
        Item source_key = js_interp_name_key(
            ((JsIdentifierNode*)binary->left)->name);
        if (js_interp_private_source_name(source_key)) {
            RootFrame roots(2);
            Rooted<Item> key_root(roots,
                js_interp_private_key_for_frame(frame, source_key));
            if (item_is_error(key_root.get())) return js_interp_throw(key_root.get());
            JsInterpCompletion right = js_interp_eval(frame,
                (JsAstNode*)binary->right);
            if (right.kind != JS_INTERP_NORMAL) return right;
            Rooted<Item> object_root(roots, right.value);
            Item result = js_interp_host->private_element(object_root.get(), key_root.get(),
                ItemNull, JS_INTERP_PRIVATE_HAS);
            return js_interp_result(result);
        }
    }
    JsInterpCompletion left = js_interp_eval(frame, (JsAstNode*)binary->left);
    if (left.kind != JS_INTERP_NORMAL) return left;
    if (binary->op == OPERATOR_AND && !js_is_truthy(left.value)) return left;
    if (binary->op == OPERATOR_OR && js_is_truthy(left.value)) return left;
    if (binary->op == OPERATOR_JS_NULLISH_COALESCE &&
            get_type_id(left.value) != LMD_TYPE_NULL &&
            get_type_id(left.value) != LMD_TYPE_UNDEFINED) return left;
    // logical operators no longer need the discarded left value while
    // the right operand allocates, calls getters, or throws (D6.3.3).
    if (binary->op == OPERATOR_AND || binary->op == OPERATOR_OR ||
            binary->op == OPERATOR_JS_NULLISH_COALESCE)
        return js_interp_eval(frame, (JsAstNode*)binary->right);
    if (js_interp_is_number(left.value))
        return js_interp_number_left(frame, binary->op, left.value, (JsAstNode*)binary->right);
    JsInterpBinaryRoots roots(frame);
    if (!roots.valid()) return js_interp_throw(ItemError);
    roots.set(0, left.value);
    JsInterpCompletion right = js_interp_eval(frame, (JsAstNode*)binary->right);
    if (right.kind != JS_INTERP_NORMAL) return right;
    roots.set(1, right.value);
    Item result = js_interp_binary(binary->op, roots.get(0), roots.get(1));
    return js_interp_result(result);
}

static JsInterpCompletion js_interp_eval_assignment(JsInterpFrame* frame, JsAssignmentNode* assignment) {
    Operator op = js_interp_compound_operator(assignment->op);
    JsInterpLocal local;
    Item current;
    if (op != assignment->op && js_interp_mutable_number(frame, assignment->left, &local, &current) &&
            !js_interp_is_anonymous_function_definition(assignment->right)) {
        JsInterpCompletion result = js_interp_number_left(frame, op, current, assignment->right);
        if (result.kind == JS_INTERP_NORMAL) local.store(frame, result.value);
        return result;
    }
    if (assignment->left && (assignment->left->node_type == AST_NODE_ARRAY_PATTERN ||
            assignment->left->node_type == AST_NODE_MAP_PATTERN ||
            assignment->left->node_type == AST_NODE_ASSIGN_PATTERN)) {
        RootFrame roots(1);
        Rooted<Item> value_root(roots, ItemNull);
        JsInterpCompletion right = js_interp_eval(frame,
            (JsAstNode*)assignment->right);
        if (right.kind != JS_INTERP_NORMAL) return right;
        value_root.set(right.value);
        JsInterpCompletion bound = js_interp_bind_pattern(frame,
            (JsAstNode*)assignment->left, value_root.get(), false);
        // Destructuring assignment evaluates to its RHS, rather than the
        // last target written while recursively binding the pattern.
        return bound.kind == JS_INTERP_NORMAL ? js_interp_normal(value_root.get()) : bound;
    }
    RootFrame roots(6);
    Rooted<Item> reference_object_root(roots, ItemNull);
    Rooted<Item> reference_key_root(roots, ItemNull);
    Rooted<Item> super_base_root(roots, ItemNull);
    JsInterpReference reference;
    JsInterpCompletion ref = js_interp_eval_reference(frame, (JsAstNode*)assignment->left,
        &reference, reference_object_root.home(), reference_key_root.home(),
        assignment->op == OPERATOR_ASSIGN,
        super_base_root.home());
    if (ref.kind != JS_INTERP_NORMAL) return ref;
    Item borrowed = ItemNull;
    bool append_binding = js_interp_string_append_value(frame, &reference, assignment, &borrowed);
    Rooted<Item> old_root(roots, ItemNull);
    if (assignment->op != OPERATOR_ASSIGN) {
        // only a discarded private-binding append borrows; ordinary reads freeze aliases.
        old_root.set(append_binding
            ? borrowed
            : js_interp_reference_read(frame, &reference));
        if (append_binding && old_root.get().item == ITEM_JS_TDZ)
            return js_interp_throw(js_interp_tdz_error(reference.entry->name));
        if (item_is_error(old_root.get())) return js_interp_throw(old_root.get());
        if (js_interp_is_logical_assignment(assignment->op) &&
                js_interp_logical_assignment_keeps_old(assignment->op, old_root.get())) {
            return js_interp_normal(old_root.get());
        }
    }
    JsInterpStringAppendBorrow append_borrow(old_root.home(), append_binding);
    Rooted<Item> right_root(roots, ItemNull);
    String* inferred_name = !assignment->lhs_is_parenthesized && assignment->left &&
            assignment->left->node_type == AST_NODE_IDENT
        ? ((JsIdentifierNode*)assignment->left)->name : NULL;
    JsInterpCompletion right = js_interp_eval_initializer_with_binding_name(frame,
        (JsAstNode*)assignment->right, inferred_name);
    if (right.kind != JS_INTERP_NORMAL) return right;
    right_root.set(right.value);
    append_borrow.release();
    Rooted<Item> result_root(roots, ItemNull);
    if (append_binding && get_type_id(old_root.get()) == LMD_TYPE_STRING &&
            get_type_id(right_root.get()) == LMD_TYPE_STRING) {
        String* joined = fn_strcat(it2s(old_root.get()), it2s(right_root.get()));
        if (!joined) return js_interp_throw(ItemError);
        if (joined == &STR_ERROR)
            return js_interp_throw(js_throw_range_error("Invalid string length"));
        result_root.set((Item){.item = s2it(joined)});
    } else {
        // coercion can reenter this binding after GetValue captured its old string.
        if (append_binding && get_type_id(old_root.get()) == LMD_TYPE_STRING)
            fn_string_freeze(it2s(old_root.get()));
        result_root.set(js_interp_is_logical_assignment(assignment->op)
            ? right_root.get() : js_interp_assignment_value(assignment->op,
                old_root.get(), right_root.get()));
    }
    if (item_is_error(result_root.get())) return js_interp_throw(result_root.get());
    if (!assignment->lhs_is_parenthesized && (assignment->op == OPERATOR_ASSIGN ||
            js_interp_is_logical_assignment(assignment->op))) {
        js_interp_infer_binding_name((JsAstNode*)assignment->left,
            (JsAstNode*)assignment->right, result_root.get());
    }
    Item set = js_interp_reference_write(frame, &reference, result_root.get(), false);
    return item_is_error(set) ? js_interp_throw(set) : js_interp_normal(result_root.get());
}

static JsInterpCompletion js_interp_eval_array(JsInterpFrame* frame, JsArrayNode* array) {
    RootFrame roots(2);
    Rooted<Item> result_root(roots, js_interp_array_new(0));
    Rooted<Item> value_root(roots, ItemNull);
    if (item_is_error(result_root.get())) return js_interp_throw(result_root.get());
    for (JsAstNode* element = (JsAstNode*)array->elements; element;
            element = (JsAstNode*)element->next) {
        if (element->node_type == AST_NODE_NULL) {
            // An elision is an absent property, not an own undefined value.
            Item pushed = js_interp_array_append(result_root.get(), ItemNull, true);
            if (item_is_error(pushed)) return js_interp_throw(pushed);
            continue;
        }
        if (element->node_type == AST_NODE_SPREAD) {
            JsSpreadElementNode* spread = (JsSpreadElementNode*)element;
            JsInterpCompletion source = js_interp_eval(frame,
                (JsAstNode*)spread->argument);
            if (source.kind != JS_INTERP_NORMAL) return source;
            value_root.set(source.value);
            Item spread_result = js_interp_array_spread(result_root.get(), value_root.get());
            if (item_is_error(spread_result)) return js_interp_throw(spread_result);
            continue;
        }
        JsInterpCompletion value = js_interp_eval(frame, element);
        if (value.kind != JS_INTERP_NORMAL) return value;
        value_root.set(value.value);
        Item pushed = js_interp_array_append(result_root.get(), value_root.get());
        if (item_is_error(pushed)) return js_interp_throw(pushed);
    }
    return js_interp_normal(result_root.get());
}

static JsInterpCompletion js_interp_eval_object(JsInterpFrame* frame, JsObjectNode* object) {
    RootFrame roots(4);
    Rooted<Item> result_root(roots, js_interp_host->object(js_interp_host->state));
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> raw_key_root(roots, ItemNull);
    if (item_is_error(result_root.get())) return js_interp_throw(result_root.get());
    for (JsAstNode* property = (JsAstNode*)object->properties; property;
            property = (JsAstNode*)property->next) {
        if (property->node_type == AST_NODE_SPREAD) {
            JsInterpCompletion source = js_interp_eval(frame,
                (JsAstNode*)((JsSpreadElementNode*)property)->argument);
            if (source.kind != JS_INTERP_NORMAL) return source;
            value_root.set(source.value);
            Item spread = js_interp_host->object_copy(js_interp_host->state,
                    result_root.get(), value_root.get(), NULL, 0);
            if (item_is_error(spread)) return js_interp_throw(spread);
            continue;
        }
        if (property->node_type != AST_NODE_PROPERTY) {
            return js_interp_throw(js_throw_type_error("unsupported object property"));
        }
        JsPropertyNode* pair = (JsPropertyNode*)property;
        if (!pair->computed && pair->key && pair->key->node_type == AST_NODE_IDENT) {
            key_root.set(js_interp_name_key(((JsIdentifierNode*)pair->key)->name));
        } else {
            JsInterpCompletion key = js_interp_eval(frame, (JsAstNode*)pair->key);
            if (key.kind != JS_INTERP_NORMAL) return key;
            raw_key_root.set(key.value);
            key_root.set(js_interp_property_key_value(raw_key_root.get()));
        }
        if (item_is_error(key_root.get())) return js_interp_throw(key_root.get());
        if (pair->method || pair->is_getter || pair->is_setter) {
            value_root.set(js_interp_make_function(frame, (JsFunctionNode*)pair->value, JS_FUNC_FLAG_METHOD));
            if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
        } else {
            JsInterpCompletion value = js_interp_eval(frame, (JsAstNode*)pair->value);
            if (value.kind != JS_INTERP_NORMAL) return value;
            value_root.set(value.value);
        }
        bool is_proto_literal = js_ast_property_is_proto_setter(pair);
        if (is_proto_literal || pair->method || pair->is_getter || pair->is_setter) {
            if (!is_proto_literal) {
                // the retained AST callable owns the home; the MVP wrapper
                // keeps that exact function reachable through its closure.
                js_set_function_home_class((Item){.function = (Function*)
                    js_interp_function_record(value_root.get())}, result_root.get());
            }
            Item installed = js_interp_host->object_property(js_interp_host->state,
                result_root.get(), pair, key_root.get(), value_root.get());
            if (item_is_error(installed)) return js_interp_throw(installed);
            continue;
        }
        if (js_interp_is_anonymous_function_definition((JsAstNode*)pair->value))
            js_interp_host->name_function(value_root.get(), key_root.get());
        Item set = js_interp_host_property(result_root.get(), key_root.get(),
            value_root.get(), JS_INTERP_HOST_DECLARE);
        if (item_is_error(set)) return js_interp_throw(set);
    }
    return js_interp_normal(result_root.get());
}

JsInterpCompletion js_interp_eval(JsInterpFrame* frame, JsAstNode* node) {
    assert(js_interp_host);
    if (!node) return js_interp_normal(make_js_undefined());
    switch (node->node_type) {
    case AST_NODE_LITERAL:
        return js_interp_eval_literal(frame, (JsLiteralNode*)node);
    case AST_NODE_IDENT: {
        JsIdentifierNode* identifier = (JsIdentifierNode*)node;
        Item value = js_interp_read_binding(frame, identifier->entry, identifier->name);
        return js_interp_result(value);
    }
    case AST_NODE_NULL:
        // Array elisions are preserved as null AST nodes. Array construction
        // keeps them as holes, while expression-list consumers observe their
        // specified undefined value.
        return js_interp_normal(make_js_undefined());
    case AST_NODE_CLASS_EXPR:
        return js_interp_eval_class(frame, (JsClassNode*)node, false);
    case AST_NODE_EXPR_STMT:
        // Loop headers can retain an expression-statement wrapper from the
        // shared statement builder; its completion is the wrapped expression.
        return js_interp_eval(frame,
            (JsAstNode*)((JsExpressionStatementNode*)node)->expression);
    case AST_NODE_UNARY:
        return js_interp_eval_unary(frame, (JsUnaryNode*)node);
    case AST_NODE_BINARY:
        return js_interp_eval_binary(frame, (JsBinaryNode*)node);
    case AST_NODE_ASSIGN:
        return js_interp_eval_assignment(frame, (JsAssignmentNode*)node);
    case AST_NODE_MEMBER_EXPR:
    case AST_NODE_INDEX_EXPR:
        // The public evaluator consumes the chain marker; only a containing
        // member access needs to observe that optional chaining short-circuited.
        return js_interp_eval_member_chain(frame, (JsMemberNode*)node).completion;
    case AST_NODE_CALL_EXPR:
        return js_interp_eval_call(frame, (JsCallNode*)node, false);
    case AST_NODE_NEW_EXPR:
        return js_interp_eval_call(frame, (JsCallNode*)node, true);
    case JS_AST_NODE_TEMPLATE_LITERAL:
        return js_interp_eval_template(frame, (JsTemplateLiteralNode*)node);
    case JS_AST_NODE_TAGGED_TEMPLATE:
        return js_interp_eval_tagged_template(frame, (JsTaggedTemplateNode*)node);
    case JS_AST_NODE_REGEX: {
        JsRegexNode* regex = (JsRegexNode*)node;
        RootFrame roots(2);
        Rooted<Item> pattern_root(roots, js_make_string_len(
            regex->pattern ? regex->pattern : "", regex->pattern ? regex->pattern_len : 0));
        Rooted<Item> flags_root(roots, js_make_string_len(
            regex->flags ? regex->flags : "", regex->flags ? regex->flags_len : 0));
        // interpreted dynamic source creates exotics in the owning host's value model.
        Item result = js_interp_host->regexp_literal(js_interp_host->state, pattern_root.get(), flags_root.get());
        return js_interp_result(result);
    }
    case AST_NODE_AWAIT: {
        JsAwaitNode* awaited = (JsAwaitNode*)node;
        RootFrame roots(1);
        Rooted<Item> target_root(roots, make_js_undefined());
        if (awaited->argument) {
            JsInterpCompletion target = js_interp_eval(frame,
                (JsAstNode*)awaited->argument);
            if (target.kind != JS_INTERP_NORMAL) return target;
            target_root.set(target.value);
        }
        return js_interp_await_value(frame, target_root.get());
    }
    case AST_NODE_YIELD: {
        JsYieldNode* yielded = (JsYieldNode*)node;
        if (!frame || !frame->generator_state) {
            return js_interp_throw(js_throw_syntax_error(
                js_make_string("yield outside interpreted generator")));
        }
        RootFrame roots(1);
        Rooted<Item> argument_root(roots, make_js_undefined());
        if (yielded->argument) {
            JsInterpCompletion argument = js_interp_eval(frame,
                (JsAstNode*)yielded->argument);
            if (argument.kind != JS_INTERP_NORMAL) return argument;
            argument_root.set(argument.value);
        }
        // The shared generator runtime owns the delegated next/throw/return
        // protocol; it resumes a yield* with the delegate's completion.
        return js_interp_resumed(js_gen_park(argument_root.get(),
            yielded->delegate ? JS_GEN_PARK_DELEGATE : JS_GEN_PARK_YIELD));
    }
    case AST_NODE_ARRAY:
        return js_interp_eval_array(frame, (JsArrayNode*)node);
    case AST_NODE_MAP:
        return js_interp_eval_object(frame, (JsObjectNode*)node);
    case AST_NODE_FUNC:
    case AST_NODE_FUNC_EXPR:
    case AST_NODE_ARROW_FUNC: {
        Item function = js_interp_make_function(frame, (JsFunctionNode*)node);
        return js_interp_result(function);
    }
    case AST_NODE_CONDITIONAL_EXPR: {
        JsConditionalNode* conditional = (JsConditionalNode*)node;
        JsInterpCompletion test = js_interp_eval(frame, (JsAstNode*)conditional->test);
        if (test.kind != JS_INTERP_NORMAL) return test;
        return js_interp_eval(frame, (JsAstNode*)(js_is_truthy(test.value)
            ? conditional->consequent : conditional->alternate));
    }
    case AST_NODE_SEQ: {
        JsInterpCompletion result = js_interp_normal(make_js_undefined());
        for (JsAstNode* expression = (JsAstNode*)((JsSequenceNode*)node)->elements;
                expression; expression = (JsAstNode*)expression->next) {
            result = js_interp_eval(frame, expression);
            if (result.kind != JS_INTERP_NORMAL) return result;
        }
        return result;
    }
    default:
        return js_interp_throw(js_throw_type_error("unsupported interpreted expression"));
    }
}
