#pragma once

// Private contract of the LambdaJS AST walker (D8.4.1, D8.4.3).
// Runtime clients enter through js_interp.hpp.
#include "js_interp.hpp"
#include "js_interp_env.h"
#include "../runtime/interp_scratch.hpp"
#include "js_runtime_state.hpp"
#include "js_property_attrs.h"
#include "js_props.h"

enum JsInterpCompletionKind : uint8_t {
    JS_INTERP_NORMAL,
    JS_INTERP_RETURN,
    JS_INTERP_THROW,
    JS_INTERP_BREAK,
    JS_INTERP_CONTINUE,
};

struct JsInterpCompletion {
    JsInterpCompletionKind kind;
    Item value;
    const char* label;
    int label_len;
};

struct JsInterpActivation {
    NameScope* owner;
    Item* values;
    uint64_t* homes;
    uint32_t temporary_used;
};

struct JsInterpFrame {
    JsScript* script;
    JsInterpEnv* env;
    // `this` survives arbitrary nested evaluation; keep its canonical Item in
    // the side-root window rather than a native-stack copy.
    uint64_t* this_home;
    uint64_t* new_target_home;
    // The shared call kernel publishes the lexical [[HomeObject]] while the
    // body runs. Keep it alongside `this` so arrows and post-super fields use
    // the same runtime class capability rather than a walker-local stack.
    uint64_t* home_class_home;
    bool strict;
    const char* active_label;
    int active_label_len;
    JsFunction* active_function;
    // Parameter initializers have a distinct variable environment when the
    // formal list is non-simple; direct eval must not redeclare a parameter.
    bool in_parameter_initializer;
    // A generator body runs on its own activation; yield parks it in place.
    JsGeneratorStateRecord* generator_state;
    // An async body runs on its own activation, so await parks it in place
    // instead of draining the loop synchronously (RA1).
    bool can_await;
    // The cache itself is realm-owned; frames only retain the native row for
    // their immutable parser image.
    JsAstLiteralCacheEntry* literal_cache;
    // Script and eval code keep their statement completion value in this root
    // slot: expression statements store it, declarations leave it untouched,
    // and if/loop/switch/try/with reset it to undefined (UpdateEmpty).
    // Function frames leave it null.
    uint64_t* completion_home = NULL;
    const JsAstNode* discarded_expression = NULL;
    // D8.4.5: the back-edge counter of the handoff loop this activation is
    // inside; nested loops count toward it. Null outside a handoff loop.
    uint32_t* handoff_backedges = NULL;
    JsInterpEnv* this_cell_env = NULL;
    uint64_t* class_constructor_home = NULL;
    const Item* parameter_values = NULL;
    NameScope* parameter_scope = NULL;
    uint32_t host_context = 0;
    JsInterpActivation* activation = NULL;
    NameScope* ordinary_scope = NULL; // sealed function record after parameter setup

    ScratchWindow scratch() const {
        if (!activation) return {};
        NameScope* owner = activation->owner;
        return {(uint64_t*)(void*)(activation->values + owner->js_activation_slots),
            &activation->temporary_used, owner->js_activation_scratch};
    }
    void clear_label() { active_label = NULL; active_label_len = 0; }
};

static inline int js_interp_activation_slot(const JsInterpFrame* frame, const NameEntry* entry) {
    if (!frame || !frame->activation || !entry || !entry->scope ||
            entry->scope->js_activation_owner != frame->activation->owner ||
            entry->slot < 0 || (uint32_t)entry->slot >= entry->scope->binding_slot_count) return -1;
    return entry->scope->js_activation_base + entry->slot;
}

static inline bool js_interp_activation_scope(const JsInterpFrame* frame, const NameScope* scope) {
    return frame && frame->activation && scope && scope->js_activation_owner == frame->activation->owner;
}

// An ordinary local belongs either to the activation's exact slots or to
// an environment in its live chain. Keep an owner and index across the RHS,
// never a borrowed scalar payload or an address inside movable storage.
struct JsInterpLocal {
    JsInterpEnv* env;
    uint32_t slot;

    Item borrow(const JsInterpFrame* frame) const {
        return env ? js_interp_env_slot_borrow(env, slot, true) : frame->activation->values[slot];
    }
    void store(JsInterpFrame* frame, Item value) const {
        if (env) js_interp_env_slot_store(env, slot, value);
        else frame->activation->values[slot] =
            lambda_item_adopt_scalar_home(value, frame->activation->homes + slot);
    }
};

JsInterpEnv* js_interp_plain_environment(const JsInterpFrame* frame, const NameEntry* entry);

static inline bool js_interp_local(const JsInterpFrame* frame, const NameEntry* entry, JsInterpLocal* out) {
    int index = js_interp_activation_slot(frame, entry);
    if (index >= 0) {
        *out = {NULL, (uint32_t)index};
        return true;
    }
    // an inner block, with or eval can interpose a different record. Only
    // borrow the current ordinary slot when its exact scope still matches.
    JsInterpEnv* env = frame->env;
    if (!frame->ordinary_scope || !entry || !entry->js_plain_name ||
            entry->scope != frame->ordinary_scope || !env || env->scope != entry->scope ||
            env->eval_bindings || env->host_cells || (uint32_t)entry->slot >= env->slot_count)
        env = js_interp_plain_environment(frame, entry);
    if (!env) return false;
    *out = {env, (uint32_t)entry->slot};
    return true;
}

// D8.4.5 loop-head handoff (Lambda_Impl_JS_Interp_Tune.md E3): a loop that
// is a direct statement of a function body counts its back-edges, nested loops
// included, in the definition's promotion cell.
struct JsInterpLoopHandoff {
    JsFunction* function;
    FnPromotionCell* cell;
    uint32_t* backedges;
    uint32_t threshold;
    uint8_t ordinal;
};

struct JsInterpReference {
    NameEntry* entry;
    JsInterpEnv* arguments_env;
    // Assignment/update callers provide these exact root slots. A property
    // reference must keep both operands live while evaluating its RHS.
    uint64_t* object_home;
    uint64_t* key_home;
    // A computed super reference snapshots [[GetSuperBase]] before converting
    // its property expression, which may mutate the receiver's prototype.
    uint64_t* super_base_home;
    bool property;
    bool super_property;
    bool with_binding;
    bool with_lookup_completed;
    // PutValue uses the Reference resolved before its RHS ran. In strict code,
    // a later RHS-created global cannot make an unresolvable reference valid.
    bool unresolvable_binding;
    // A reference can resolve before direct eval introduces an inner `var`.
    // Its later PutValue must retain that original binding resolution.
    bool binding_uses_eval;
    // Linked eval code resolved this name through its caller's environments;
    // GetValue and PutValue use the binding `lookup` found (D8.4.3).
    bool by_name;
    JsInterpLookup lookup;
    // Destructuring evaluates computed target expressions before IteratorStep,
    // but defers their ToPropertyKey conversion until it performs PutValue.
    bool property_key_deferred;
};

// A parked environment belongs to its carrier's exact root segment. Global
// registration kept abandoned generator/async cycles alive (D6.1.1).
struct JsInterpEnvRoot {
    RootFrame roots;
    Rooted<JsInterpEnv*> rooted;
    JsInterpEnv* env;
    bool registered;

    JsInterpEnvRoot() : JsInterpEnvRoot(NULL) {}
    explicit JsInterpEnvRoot(JsInterpEnv* value)
        : roots(1), rooted(roots, value), env(value),
          registered(value && roots.valid()) {}
    bool advance_iteration();
    JsInterpEnvRoot(const JsInterpEnvRoot&) = delete;
    JsInterpEnvRoot& operator=(const JsInterpEnvRoot&) = delete;
};

static inline JsInterpCompletion js_interp_normal(Item value) {
    return {JS_INTERP_NORMAL, value, NULL, 0};
}

static inline JsInterpCompletion js_interp_throw(Item value) {
    return {JS_INTERP_THROW, value, NULL, 0};
}

static inline JsInterpCompletion js_interp_result(Item value) {
    return item_is_error(value) ? js_interp_throw(value) : js_interp_normal(value);
}

// JSI35: where an eval script's top-level var-scoped declarations live.
// Lexical declarations of eval code always stay in the eval script's own record.
enum JsInterpEvalVars : uint8_t {
    JS_INTERP_EVAL_VARS_SCRIPT,   // not eval code, or a $262.evalScript Script
    JS_INTERP_EVAL_VARS_GLOBAL,   // sloppy global eval code
    JS_INTERP_EVAL_VARS_LINKED,   // direct eval over live AST or MVP lexical cells
    JS_INTERP_EVAL_VARS_PRIVATE,  // strict eval code
};

struct JsInterpMemberResult {
    JsInterpCompletion completion;
    bool optional_short_circuit;
};

static inline bool js_interp_hosted_bindings() {
    return js_interp_host && !js_interp_host->ordinary_execution;
}

static inline Item js_interp_host_global(Item key, Item value, int operation, bool strict = false) {
    return js_interp_host->global(js_interp_host->state, key, value, operation, strict);
}
static inline bool js_interp_global_exists(Item key, bool after_with = false) {
    if (!after_with && js_with_depth_active()) {
        Item visible = js_probe_with_binding(key);
        if (item_is_error(visible) || js_is_truthy(visible)) return true;
    }
    Item exists = js_interp_host_global(key, ItemNull, JS_INTERP_HOST_HAS);
    return !item_is_error(exists) && js_is_truthy(exists);
}
static inline Item js_interp_global_read(Item key) {
    return js_interp_host_global(key, ItemNull, JS_INTERP_HOST_GET);
}
static inline Item js_interp_global_write(Item key, Item value, bool strict) {
    return js_interp_host_global(key, value, JS_INTERP_HOST_SET, strict);
}

static inline Item js_interp_coercible(Item value) {
    return get_type_id(value) == LMD_TYPE_NULL ||
        get_type_id(value) == LMD_TYPE_UNDEFINED ? js_interp_host->fail(JS_INTERP_HOST_TYPE) : value;
}
static inline Item js_interp_host_property(Item owner, Item key, Item value, int operation, bool strict = false) {
    if (get_type_id(key) == LMD_TYPE_STRING && property_key_kind(key.get_string()) == NAME_KEY_PRIVATE) {
        int mode = operation == JS_INTERP_HOST_GET ? JS_INTERP_PRIVATE_GET :
            operation == JS_INTERP_HOST_SET ? JS_INTERP_PRIVATE_SET : JS_INTERP_PRIVATE_HAS;
        return js_interp_host->private_element(owner, key, value, mode);
    }
    return js_interp_host->property(js_interp_host->state, owner, key, value, operation, strict, owner);
}
static inline Item js_interp_property_read(Item owner, Item key) {
    return js_interp_host_property(owner, key, ItemNull, JS_INTERP_HOST_GET);
}
static inline Item js_interp_named_function(Item function, Item key) {
    return js_interp_host->name_function(function, key);
}
static inline Item js_interp_array_new(int64_t length) {
    return js_interp_host->array_new(length);
}
static inline Item js_interp_array_append(Item array, Item value, bool hole = false) {
    return js_interp_host->array_append(array, value, hole);
}
// private binding and enumeration snapshots have dense own slots, never observable getters.
static inline Item js_interp_array_at(Item array, int64_t index) {
    return index >= 0 && index < array.array->length
        ? js_retain_scalar(array.array->items[index]) : make_js_undefined();
}
static inline Item js_interp_array_store(Item array, int64_t index, Item value) {
    // the shared index token is numeric; hosted property dispatch requires its canonical key.
    Item key = js_interp_host->property_key(js_property_index_key(index));
    return item_is_error(key) ? key : js_interp_host_property(array, key, value, JS_INTERP_HOST_DECLARE);
}
static inline Item js_interp_array_spread(Item target, Item source) {
    return js_interp_host->array_spread(js_interp_host->state, target, source);
}
static inline Item js_interp_get_iterator(Item source) {
    return js_interp_host->iterator_get(js_interp_host->state, source);
}
static inline Item js_interp_iterator_step(Item iterator, bool read_value = true) {
    return js_interp_host->iterator_step(iterator, read_value);
}
static inline Item js_interp_iterator_close(Item iterator, Item completion) {
    return js_interp_host->iterator_close(iterator, completion);
}
static inline Item js_interp_iterator_collect_rest(Item iterator) {
    return js_interp_host->iterator_collect_rest(js_interp_host->state, iterator);
}
static inline JsFunction* js_interp_function_record(Item function) {
    return js_interp_host->unwrap_function(function);
}

static inline bool js_interp_name_equals(const String* name, const char* chars) {
    return name && str_eq_const(name->chars, name->len, chars);
}

static inline bool js_interp_member_uses_super(const JsMemberNode* member) {
    return member && member->object && member->object->node_type == AST_NODE_IDENT &&
        js_interp_name_equals(((JsIdentifierNode*)member->object)->name, "super");
}

static inline Item js_interp_name_key(const String* name) {
    return name ? (Item){.item = s2it((String*)name)} : ItemNull;
}

static inline Item js_interp_property_key_value(Item value) {
    // Proxy traps observe a Symbol itself, not its internal NameRecord key.
    return js_interp_host->property_key(value);
}

static inline bool js_interp_name_matches(const String* left, const String* right) {
    return left && right && str_eq(left->chars, left->len, right->chars, right->len);
}

static inline bool js_interp_scope_needs_environment(NameScope* scope) {
    return scope && scope->first;
}

static inline bool js_interp_is_nullish(Item value) {
    return get_type_id(value) == LMD_TYPE_NULL ||
        get_type_id(value) == LMD_TYPE_UNDEFINED;
}

static inline bool js_interp_is_undefined(Item value) {
    return value.item == ITEM_JS_UNDEFINED || get_type_id(value) == LMD_TYPE_UNDEFINED;
}

// Native int64 values enter JS as BigInt, never Number.
static inline bool js_interp_is_number(Item value) {
    TypeId type = get_type_id(value);
    return type == LMD_TYPE_INT || type == LMD_TYPE_FLOAT;
}

static inline bool js_interp_numeric_arguments(Item* args, int count) {
    for (int i = 0; i < count; i++) {
        if (!js_interp_is_number(args[i])) return false;
    }
    return true;
}

// Script entry, module linking and export publication
JsInterpModuleBinding* js_interp_import_binding(JsScript* script,
        NameEntry* entry, String* local_name);
Item js_interp_read_import_binding(JsScript* script,
        JsInterpModuleBinding* binding);
JsInterpCompletion js_interp_exec_export(JsInterpFrame* frame,
        JsExportNode* exported);
JsScript* js_interp_prepare_host_script(const JsInterpHostOps* ops,
        const char* source, size_t length, const char* filename, bool strict,
        Item* failure, bool allow_new_target = false, bool allow_super_property = false,
        bool allow_super_call = false, bool initializer = false);

// Lexical environments, arguments, binding resolution and declaration instantiation
NameEntry* js_interp_find_binding(JsInterpFrame* frame, String* name);
bool js_interp_private_source_name(Item key);
int js_interp_scope_slot_count(const NameScope* scope);
JsInterpEnv* js_interp_find_binding_env(JsInterpEnv* env, const NameEntry* entry);
JsInterpEnv* js_interp_find_env(JsInterpEnv* env, NameScope* scope);
JsInterpEnv* js_interp_function_lexical_this_env(JsFunction* function);
Item js_interp_function_lexical_this(JsFunction* function);
Item js_interp_arguments_read(JsInterpEnv* env);
Item js_interp_arguments_write(JsInterpEnv* env, Item value);
bool js_interp_env_get_eval_binding(JsInterpEnv* env, Item key,
        Item* out_value);
Item js_interp_env_set_eval_binding(JsInterpEnv* env, Item key,
        Item value);
JsInterpEnv* js_interp_find_eval_binding_env(JsInterpFrame* frame,
        NameEntry* entry, Item key, Item* out_value);
Item js_interp_env_get_private_binding(JsInterpEnv* env, Item source_key);
Item js_interp_private_key_for_frame(JsInterpFrame* frame, Item source_key);
Item js_interp_register_private_binding(JsInterpFrame* frame,
        Item source_key, Item private_key);
bool js_interp_entry_replaces_arguments(const NameEntry* entry);
JsInterpEnv* js_interp_arguments_env_for_binding(JsInterpFrame* frame,
        NameEntry* entry);
Item js_interp_tdz_error(String* name);
int js_interp_with_minimum_depth(const JsInterpFrame* frame,
        NameEntry* entry);
int js_interp_lookup_with_minimum_depth(const JsInterpFrame* frame,
        const JsInterpLookup* lookup);
JsInterpEvalVars js_interp_eval_vars(const JsScript* script);
NameEntry* js_interp_scope_find_name(NameScope* scope, const String* name);
NameEntry* js_interp_env_find_name(JsInterpEnv* env, const String* name);
NameEntry* js_interp_boundary_binding(const JsInterpEnv* boundary,
        const String* name);
JsInterpLookup js_interp_lookup_name_from(JsInterpEnv* env, JsScript* script,
        const String* name, Item* failure, JsInterpEnv* boundary = NULL);
bool js_interp_resolves_by_name(const JsInterpFrame* frame,
        const NameEntry* entry);
JsInterpLookup js_interp_lookup_name(const JsInterpFrame* frame,
        const NameEntry* entry, const String* name, Item* failure);
Item js_interp_binding_slot_read(JsInterpEnv* env, NameEntry* entry,
        bool publish = true);
Item js_interp_binding_slot_store(JsInterpEnv* env, NameEntry* entry, Item value);
Item js_interp_env_binding_write(JsInterpFrame* frame, JsInterpEnv* env,
        NameEntry* entry, Item value, bool initialize);
Item js_interp_read_lookup(JsInterpFrame* frame, const JsInterpLookup* lookup,
        String* name, bool with_lookup_completed);
Item js_interp_write_lookup(JsInterpFrame* frame, const JsInterpLookup* lookup,
        String* name, Item value, bool initialize, bool with_lookup_completed);
bool js_interp_outer_name_exists(JsScript* script, String* name,
        bool with_lookup_completed);
Item js_interp_env_delete_eval_binding(JsInterpEnv* env, Item key);
Item js_interp_delete_identifier(JsInterpFrame* frame,
        JsIdentifierNode* identifier);
Item js_interp_read_binding(JsInterpFrame* frame, NameEntry* entry,
        String* unresolved_name);
bool js_interp_entry_in_slab(const JsInterpFrame* frame, const NameEntry* entry);
bool js_interp_host_global_binding(const JsInterpFrame* frame, const NameEntry* entry);
Item js_interp_write_binding(JsInterpFrame* frame, NameEntry* entry,
        String* unresolved_name, Item value, bool initialize,
        bool allow_eval_bindings = true, bool with_lookup_completed = false);
JsInterpCompletion js_interp_initialize_scope(JsInterpFrame* frame,
        NameScope* scope, bool initialize_functions = true);
JsInterpCompletion js_interp_initialize_function_declarations(
        JsInterpFrame* frame, NameScope* scope);
JsInterpCompletion js_interp_bind_named_function_expression_self(
        JsInterpFrame* frame, JsFunction* function, Item callable);

// Direct eval and live bindings across execution tiers
const char* js_interp_script_origin(const JsScript* script);
void js_interp_set_script_role(JsScript* script, bool is_module,
        bool is_eval_script, bool is_direct_eval, bool strict,
        bool test262_native_harness, JsScript* eval_caller_script);
JsFunctionNode* js_interp_declared_function(NameEntry* entry, NameScope* scope);
Item js_interp_host_check_global_declarations(NameScope* scope, bool script = false);
bool js_interp_annex_b_publish_skipped(JsInterpFrame* frame, NameEntry* outer);
bool js_interp_capture_origin(JsScript* script, const char* origin);
bool js_interp_eval_context_valid(JsScript* script, bool allow_new_target,
        bool allow_super_property, bool allow_super_call, bool initializer);
Item js_interp_direct_eval(JsInterpFrame* frame, Item code);

// Closures, function activations and suspended bodies
Item js_interp_frame_this_binding(const JsInterpFrame* frame);
Item js_interp_frame_store_this(JsInterpFrame* frame, Item value);
Item js_interp_frame_this(const JsInterpFrame* frame);
Item js_interp_frame_new_target(const JsInterpFrame* frame);
Item js_interp_frame_home_class(const JsInterpFrame* frame);
Item js_interp_frame_constructor(const JsInterpFrame* frame);
bool js_interp_frame_initializer(const JsInterpFrame* frame);
Item js_interp_make_function(JsInterpFrame* frame, JsFunctionNode* function, uint32_t flags = 0);
Item js_interp_make_field_initializer(JsInterpFrame* frame,
        JsFieldDefinitionNode* field, JsStaticBlockNode* block = NULL);
Item js_interp_async_rejection(Item thrown);

// Call expressions, construction and templates
Item js_interp_copy_arguments(const Rooted<Item>& source, Item* values, int count);
JsInterpMemberResult js_interp_eval_call_chain(JsInterpFrame* frame,
        JsCallNode* call, bool construct);
JsInterpCompletion js_interp_eval_call(JsInterpFrame* frame, JsCallNode* call,
        bool construct);
JsInterpCompletion js_interp_eval_template(JsInterpFrame* frame,
        JsTemplateLiteralNode* literal);
JsInterpCompletion js_interp_eval_tagged_template(JsInterpFrame* frame,
        JsTaggedTemplateNode* tagged);

// Class definitions and private elements
JsInterpCompletion js_interp_eval_class(JsInterpFrame* frame,
        JsClassNode* cls, bool declaration, Item inferred_name = ItemNull);

// Expressions, references and value conversion
void js_interp_trace_error_source(JsInterpFrame* frame, const JsAstNode* node, Item error);
JsInterpCompletion js_interp_await_value(JsInterpFrame* frame, Item value);
Item js_interp_super_this(JsInterpFrame* frame);
Item js_interp_super_base(JsInterpFrame* frame, Item receiver, bool constructor = false);
Item js_interp_super_property(Item receiver, Item base, Item key,
        Item value = ItemNull, bool write = false, bool strict = false);
JsInterpMemberResult js_interp_eval_chain_operand(JsInterpFrame* frame,
        JsAstNode* site, JsAstNode* node);
JsInterpCompletion js_interp_eval_initializer_with_binding_name(
        JsInterpFrame* frame, JsAstNode* initializer, String* binding_name, Item property_name = ItemNull);
JsInterpCompletion js_interp_member_key_after_base(JsInterpFrame* frame,
        JsMemberNode* member, Item base, bool require_object,
        bool defer_property_reference, uint64_t* key_home,
        bool* key_deferred, uint64_t* super_base_home = NULL,
        bool* dense_read = NULL);
JsInterpMemberResult js_interp_eval_member_base(JsInterpFrame* frame,
        JsMemberNode* member, bool follow_chain = true);
JsInterpCompletion js_interp_eval_reference(JsInterpFrame* frame,
        JsAstNode* node, JsInterpReference* out_reference,
        uint64_t* object_home, uint64_t* key_home,
        bool defer_property_reference = false, uint64_t* super_base_home = NULL,
        bool* optional_short_circuit = NULL);
Item js_interp_reference_read(JsInterpFrame* frame,
        const JsInterpReference* reference);
Item js_interp_reference_write(JsInterpFrame* frame,
        const JsInterpReference* reference, Item value, bool initialize);
bool js_interp_is_numeric_comparison(Operator op);
Item js_interp_binding_raw_value(JsInterpFrame* frame, NameEntry* entry);
JsInterpCompletion js_interp_eval(JsInterpFrame* frame, JsAstNode* node);

// Patterns, statement completions and control flow
void js_interp_prepare_parameter_tdz(JsInterpFrame* frame,
        JsFunctionNode* function);
bool js_interp_is_anonymous_function_definition(JsAstNode* initializer);
void js_interp_infer_binding_name(JsAstNode* target,
        JsAstNode* initializer, Item value);
JsInterpCompletion js_interp_bind_pattern(JsInterpFrame* frame,
        JsAstNode* pattern, Item input, bool initialize,
        const JsInterpReference* pre_reference = NULL);
JsInterpCompletion js_interp_exec_list(JsInterpFrame* frame, JsAstNode* node);
JsInterpCompletion js_interp_exec(JsInterpFrame* frame, JsAstNode* node);

// AST admission, parameter proofs and promotion to MVP
bool js_interp_identifier_is(JsAstNode* node, const char* name);
bool js_interp_node_is_supported(JsAstNode* node);
bool js_interp_recursive_entry(JsFunction* function, Item* args, int count);
JsAstNode* js_interp_parameter_leaf_expression(JsFunction* function);
bool js_interp_loop_handoff_begin(JsInterpFrame* frame,
        AstLoopControlNode* loop, JsInterpLoopHandoff* out);
bool js_interp_loop_handoff_try(JsInterpFrame* frame,
        AstLoopControlNode* loop, JsInterpLoopHandoff* handoff,
        JsInterpCompletion* out);
