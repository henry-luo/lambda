// Class definitions and private elements.
#include "js_interp_internal.hpp"
#include "js_realm.hpp"
#include "js_state_guards.h"
#include "lib/alloca.h"

static Item js_interp_class_private_declare(JsInterpFrame* frame, JsClassNode* cls, Item owner) {
    RootFrame roots(3);
    if (!roots.valid()) return ItemError;
    Rooted<Item> held(roots, owner), source(roots, ItemNull), key(roots, ItemNull);
    for (AstNode* member = cls->body ? ((JsBlockNode*)cls->body)->statements : NULL;
            member; member = member->next) {
        bool computed = false, statics = false;
        AstNode* name = js_ast_class_element_key(member, &computed, &statics);
        if (computed || !name || name->node_type != AST_NODE_IDENT) continue;
        source.set(js_interp_name_key(((JsIdentifierNode*)name)->name));
        if (!js_interp_private_source_name(source.get())) continue;
        key.set(js_interp_env_get_private_binding(frame->env, source.get()));
        if (item_is_error(key.get())) return key.get();
        if (get_type_id(key.get()) != LMD_TYPE_UNDEFINED) continue;
        key.set(js_interp_host->private_element(held.get(), source.get(),
            make_js_undefined(), JS_INTERP_PRIVATE_NAME));
        if (item_is_error(key.get())) return key.get();
        Item stored = js_interp_register_private_binding(frame, source.get(), key.get());
        if (item_is_error(stored)) return stored;
    }
    return held.get();
}

static JsInterpCompletion js_interp_class_key(JsInterpFrame* frame,
        JsAstNode* key, bool computed, Item class_item) {
    if (!key) return js_interp_throw(js_throw_type_error("class member has no name"));
    Item result = ItemNull;
    if (!computed && key->node_type == AST_NODE_IDENT) {
        result = js_interp_name_key(((JsIdentifierNode*)key)->name);
    } else {
        JsInterpCompletion value = js_interp_eval(frame, key);
        if (value.kind != JS_INTERP_NORMAL) return value;
        result = js_interp_property_key_value(value.value);
    }
    if (item_is_error(result)) return js_interp_throw(result);
    if (!computed && js_interp_private_source_name(result)) {
        result = js_interp_private_key_for_frame(frame, result);
        if (item_is_error(result)) return js_interp_throw(result);
    }
    return js_interp_normal(result);
}

JsInterpCompletion js_interp_eval_class(JsInterpFrame* frame,
        JsClassNode* cls, bool declaration, Item inferred_name) {
    if (!frame || !cls) return js_interp_throw(ItemError);
    RootFrame roots(6);
    Rooted<Item> class_root(roots, ItemNull);
    Rooted<Item> prototype_root(roots, ItemNull);
    Rooted<Item> super_root(roots, ItemNull);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> value_root(roots, ItemNull);
    Rooted<Item> method_root(roots, ItemNull);

    // The class's private name binding exists through heritage evaluation and
    // all computed keys; initialize it only after element definitions succeed.
    JsInterpEnv* class_env = js_interp_env_create(cls->expression_scope, frame->env);
    JsInterpEnvRoot class_env_root(class_env);
    if (!class_env || !class_env_root.registered) return js_interp_throw(ItemError);
    class_env->private_home_class = class_root.get().item;
    JsInterpFrame class_frame = *frame;
    class_frame.env = class_env;
    class_frame.strict = true;
    // Class elements are function code; they never update a script completion.
    class_frame.completion_home = NULL;
    if (cls->expression_scope && cls->name) {
        JsInterpCompletion initialized = js_interp_initialize_scope(&class_frame,
            cls->expression_scope);
        if (initialized.kind != JS_INTERP_NORMAL) return initialized;
    }

    if (cls->superclass) {
        // Class definition evaluation is strict, including a function
        // expression created by its heritage expression.  Preserve this frame
        // fact so the function receives a strict arguments object.
        JsInterpFrame heritage_frame = class_frame;
        heritage_frame.strict = true;
        JsInterpCompletion heritage = js_interp_eval(&heritage_frame,
            (JsAstNode*)cls->superclass);
        if (heritage.kind != JS_INTERP_NORMAL) return heritage;
        super_root.set(heritage.value);
    }
    {
        // The interpreter retains the constructor body and environment; the
        // host supplies the compatible Lambda nominal constructor/prototype.
        for (AstNode* member = cls->body ? ((JsBlockNode*)cls->body)->statements : NULL;
                member; member = member->next) {
            if (member->node_type != AST_NODE_METHOD ||
                    ((JsMethodDefinitionNode*)member)->kind != JsMethodDefinitionNode::JS_METHOD_CONSTRUCTOR) continue;
            method_root.set(js_interp_make_function(&class_frame, (JsFunctionNode*)member, JS_FUNC_FLAG_METHOD));
            if (item_is_error(method_root.get())) return js_interp_throw(method_root.get());
            if (cls->superclass) js_mark_derived_constructor_func(
                (Item){.function = (Function*)js_interp_function_record(method_root.get())});
            break;
        }
        class_root.set(js_interp_host->class_create(js_interp_host->state, cls,
            frame->script, super_root.get(), method_root.get()));
        if (item_is_error(class_root.get())) return js_interp_throw(class_root.get());
        class_env->private_home_class = class_root.get().item;
        key_root.set(js_make_string("prototype"));
        prototype_root.set(js_interp_property_read(class_root.get(), key_root.get()));
        if (item_is_error(prototype_root.get())) return js_interp_throw(prototype_root.get());
        if (method_root.get().item != ItemNull.item) js_set_function_home_class(
            (Item){.function = (Function*)js_interp_function_record(method_root.get())}, prototype_root.get());
    }
    if (!cls->name && inferred_name.item != ItemNull.item) {
        value_root.set(inferred_name);
        Item named = js_interp_named_function(class_root.get(), value_root.get());
        if (item_is_error(named)) return js_interp_throw(named);
    }
    Item private_names = js_interp_class_private_declare(&class_frame, cls, class_root.get());
    if (item_is_error(private_names)) return js_interp_throw(private_names);

    int deferred_static_count = 0;
    for (JsAstNode* member = cls->body ? (JsAstNode*)((JsBlockNode*)cls->body)->statements
            : NULL; member; member = (JsAstNode*)member->next) {
        if ((member->node_type == AST_NODE_FIELD &&
                ((JsFieldDefinitionNode*)member)->is_static) ||
                member->node_type == JS_AST_NODE_STATIC_BLOCK) deferred_static_count++;
    }
    // ClassElementEvaluation records all field keys before DefineField runs
    // static initializers. Keep the values rooted while later keys execute.
    RootSpan deferred_static_key_roots((size_t)deferred_static_count);
    if (deferred_static_count && !deferred_static_key_roots.valid()) return js_interp_throw(ItemError);
    Item* deferred_static_keys = deferred_static_count > 0
        ? (Item*)(void*)deferred_static_key_roots.words() : NULL;
    JsAstNode** deferred_static_members = deferred_static_count > 0
        ? (JsAstNode**)(void*)LAMBDA_ALLOCA(deferred_static_count, uint64_t) : NULL;
    for (int index = 0; index < deferred_static_count; index++) {
        deferred_static_keys[index] = ItemNull;
    }
    int deferred_static_index = 0;
    uint32_t field_index = 0, initializer_index = 0;
    for (JsAstNode* member = cls->body ? (JsAstNode*)((JsBlockNode*)cls->body)->statements
            : NULL; member; member = (JsAstNode*)member->next) {
        if (member->node_type == AST_NODE_METHOD) {
            JsMethodDefinitionNode* method = (JsMethodDefinitionNode*)member;
            JsInterpCompletion key = js_interp_class_key(&class_frame,
                (JsAstNode*)method->key, method->computed, class_root.get());
            if (key.kind != JS_INTERP_NORMAL) return key;
            key_root.set(key.value);
            if (method->kind == JsMethodDefinitionNode::JS_METHOD_CONSTRUCTOR) continue;
            method_root.set(js_interp_make_function(&class_frame, (JsFunctionNode*)method, JS_FUNC_FLAG_METHOD));
            if (item_is_error(method_root.get())) return js_interp_throw(method_root.get());
            js_set_function_home_class((Item){.function = (Function*)js_interp_function_record(method_root.get())},
                !method->static_method
                    ? prototype_root.get() : class_root.get());
            {
                Item installed = js_interp_host->class_method(js_interp_host->state, class_root.get(),
                    method, key_root.get(), method_root.get());
                if (item_is_error(installed)) return js_interp_throw(installed);
                continue;
            }
        }
        if (member->node_type == AST_NODE_FIELD) {
            JsFieldDefinitionNode* field = (JsFieldDefinitionNode*)member;
            JsInterpCompletion key = js_interp_class_key(&class_frame,
                (JsAstNode*)field->key, field->computed, class_root.get());
            if (key.kind != JS_INTERP_NORMAL) return key;
            key_root.set(key.value);
            {
                method_root.set(make_js_undefined());
                if (!field->is_static && field->value) {
                    method_root.set(js_interp_make_field_initializer(&class_frame, field));
                    if (item_is_error(method_root.get())) return js_interp_throw(method_root.get());
                    js_set_function_home_class((Item){.function = (Function*)js_interp_function_record(method_root.get())},
                        prototype_root.get());
                }
                Item stored = js_interp_host->class_field(js_interp_host->state, class_root.get(), field,
                    key_root.get(), method_root.get(), field_index++, initializer_index, false);
                if (item_is_error(stored)) return js_interp_throw(stored);
                if (!field->is_static) { initializer_index++; continue; }
            }
            deferred_static_members[deferred_static_index] = member;
            deferred_static_keys[deferred_static_index++] = key_root.get();
            continue;
        }
        if (member->node_type == JS_AST_NODE_STATIC_BLOCK) {
            deferred_static_members[deferred_static_index] = member;
            deferred_static_keys[deferred_static_index++] = ItemNull;
            continue;
        }
        return js_interp_throw(js_throw_type_error("unsupported interpreted class member"));
    }
    // Computed names observe the uninitialized inner binding; static effects
    // observe that inner class while the outer declaration remains in its TDZ.
    if (cls->expression_scope && cls->name) {
        Item stored = js_interp_write_binding(&class_frame, cls->expression_scope->first,
            cls->name, class_root.get(), true);
        if (item_is_error(stored)) return js_interp_throw(stored);
    }
    {
        Item stamped = js_interp_host->initialize_instance(class_root.get(), class_root.get(), 1);
        if (item_is_error(stamped)) return js_interp_throw(stamped);
    }
    for (int index = 0; index < deferred_static_index; index++) {
        JsAstNode* member = deferred_static_members[index];
        {
            JsFieldDefinitionNode* field = member->node_type == AST_NODE_FIELD ? (JsFieldDefinitionNode*)member : NULL;
            key_root.set(deferred_static_keys[index]);
            value_root.set(make_js_undefined());
            if (!field || field->value) {
                method_root.set(js_interp_make_field_initializer(&class_frame, field,
                    field ? NULL : (JsStaticBlockNode*)member));
                if (item_is_error(method_root.get())) return js_interp_throw(method_root.get());
                js_set_function_home_class((Item){.function = (Function*)js_interp_function_record(method_root.get())}, class_root.get());
                Item argument = key_root.get();
                value_root.set(js_interp_host->call(js_interp_host->state, method_root.get(), class_root.get(),
                    &argument, 1, make_js_undefined()));
                if (item_is_error(value_root.get())) return js_interp_throw(value_root.get());
            }
            if (field) {
                // The recorded field index is irrelevant to initialization; keys stay rooted.
                Item installed = js_interp_host->class_field(js_interp_host->state, class_root.get(), field,
                    key_root.get(), value_root.get(), 0, 0, true);
                if (item_is_error(installed)) return js_interp_throw(installed);
            }
            continue;
        }
    }
    if (declaration && cls->name) {
        Item stored = js_interp_write_binding(frame, js_interp_find_binding(frame, cls->name),
            cls->name, class_root.get(), true);
        if (item_is_error(stored)) return js_interp_throw(stored);
    }
    return js_interp_normal(class_root.get());
}
