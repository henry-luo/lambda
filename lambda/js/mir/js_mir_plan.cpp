// Closed-domain admission, binding, representation and shape analysis.
#include "js_mir_plan.hpp"

namespace js_mir_plan {
LmdBinding* binding(MvpLmdProgram* p, NameEntry* entry) {
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (b->entry == entry) return b;
    }
    return NULL;
}
LmdBinding* identifier_binding(MvpLmdProgram* p, AstIdentNode* id) {
    if (p->with_bindings) {
        AstNodeId index = ast_index_find(&p->frontend->ast_index, id);
        if (index < p->frontend->ast_index.count && p->with_bindings[index]) return p->with_bindings[index];
    }
    if (id->entry) return binding(p, id->entry);
    AstNodeId index = ast_index_find(&p->frontend->ast_index, id);
    return index < p->frontend->ast_index.count ? p->intrinsic_uses[index] : NULL;
}
LmdRegionRead* numeric_region_read(MvpLmdProgram* p, LmdNumericRegion* region, AstNode* site) {
    if (!region || !site) return NULL;
    AstNodeId id = ast_index_find(&p->frontend->ast_index, site);
    for (int i = 0; i < region->sites; i++)
        if (region->site_ids[i] == id) return &region->reads[region->site_reads[i]];
    return NULL;
}
LmdFunction* function(MvpLmdProgram* p, AstNode* ast) {
    for (int i = 1; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        if ((AstNode*)f->ast == ast) return f;
    }
    return NULL;
}
bool named(String* s, const char* name) {
    return s && s->len == strlen(name) && !memcmp(s->chars, name, s->len);
}
String* property_spelling(AstNode* key, bool computed) {
    if (!computed && key->node_type == AST_NODE_IDENT) return ((AstIdentNode*)key)->name;
    return key->node_type == AST_NODE_LITERAL && ((AstLiteralNode*)key)->literal_type == AST_LITERAL_STRING
        ? ((AstLiteralNode*)key)->value.string_value : NULL;
}
String* member_spelling(AstFieldNode* member) {
    return property_spelling(member->property, member->computed);
}
int math_operation(MvpLmdProgram* p, AstCallNode* call) {
    if (p->math_observed) return -1;
    if (call->callee->node_type != AST_NODE_MEMBER_EXPR && call->callee->node_type != AST_NODE_INDEX_EXPR)
        return -1;
    AstFieldNode* member = (AstFieldNode*)call->callee;
    LmdBinding* owner = member->object->node_type == AST_NODE_IDENT
        ? identifier_binding(p, (AstIdentNode*)member->object) : NULL;
    if (!owner || owner->intrinsic != I_MATH) return -1;
    return math_operation_id(member_spelling(member));
}
int math_operation_id(String* key) {
    for (int i = 0; i < (int)(sizeof(math_operations) / sizeof(math_operations[0])); i++)
        if (named(key, math_operations[i].name)) return i;
    return -1;
}
MvpLmdClass* class_plan(MvpLmdProgram* p, AstClassNode* ast, LmdBinding* name) {
    if (name) {
        if (!name->class_name || name->assigned || !name->entry->node ||
                name->entry->node->node_type != AST_NODE_CLASS) return NULL;
        ast = (AstClassNode*)name->entry->node;
    }
    if (!ast) return NULL;
    for (int i = 0; i < p->classes->length; i++) {
        MvpLmdClass* cls = (MvpLmdClass*)p->classes->data[i];
        if (cls->ast == ast) return cls;
    }
    MvpLmdClass* cls = (MvpLmdClass*)pool_calloc(p->frontend->pool, sizeof(MvpLmdClass));
    if (!cls) return NULL;
    cls->ast = ast; cls->program = p; cls->constructor_id = -1;
    AstNode* parent = ast_index_parent(&p->frontend->ast_index, (AstNode*)ast);
    cls->dynamic = ast->node_type == AST_NODE_CLASS_EXPR || !parent || parent->node_type != AST_SCRIPT;
    cls->slot = p->slot_count; p->slot_count += 3;
    cls->initializer_slot = p->slot_count;
    if (!mvp_lmd_class_plan_elements(cls)) {
        mvp_lmd_program_diagnostic(p, (AstNode*)ast, "class environment exceeds closure layout");
        return NULL;
    }
    p->slot_count += cls->initializer_count;
    mvp_lmd_nominal_initialize(cls, ast->name ? ast->name : name_pool_create_len(p->frontend->name_pool, "", 0), p);
    arraylist_append(p->classes, cls);
    return cls;
}
static NameEntry* satellite_capture(MvpLmdProgram* p, String* name) {
    if (!p->satellite_source) return NULL;
    AstIndex* index = &p->satellite_source->ast_index;
    uint32_t count = 0;
    const AstFunctionReference* references = ast_index_function_references(index, p->satellite_function_id, &count);
    for (uint32_t i = 0; i < count; i++) {
        NameEntry* entry = index->bindings[references[i].binding_id];
        if (entry->name->len == name->len && !memcmp(entry->name->chars, name->chars, name->len) &&
                js_interp_p2_is_body_capture(p->satellite_source, p->satellite_function_id, entry)) return entry;
    }
    return NULL;
}

static void collect_scope(MvpLmdProgram* p, LmdFunction* owner, NameScope* scope) {
    // a module satellite retains private bindings, including shadowed globals.
    bool script_globals = !p->numeric_recursion && !p->source_module &&
        !(p->satellite_script && p->satellite_script->is_module) && !owner->id &&
        scope == ((AstScript*)p->frontend->ast_root)->global_vars;
    for (NameEntry* e = scope ? scope->first : NULL; e; e = e->next) {
        if (binding(p, e)) continue;
        LmdBinding* b = (LmdBinding*)mem_calloc(1, sizeof(LmdBinding), MEM_CAT_TEMP);
        b->entry = e;
        b->owner = owner;
        if (script_globals) {
            for (int i = 0; i < 3; i++) if (named(e->name, intrinsic_names[i])) {
                if (e->is_lexical || (e->node && e->node->node_type == AST_NODE_FUNC))
                    mvp_lmd_program_diagnostic(p, e->node, "SyntaxError: restricted global declaration");
                b->intrinsic = (uint8_t)i + 1;
                b->kinds = i ? K_NUMBER : K_UNDEFINED;
            }
        }
        if (script_globals && !e->is_lexical)
            for (int i = I_MAP - 1; i < I_COUNT - 1; i++) if (named(e->name, intrinsic_names[i]))
                p->global_receiver = p->global_reflection = p->receiver_abi = true;
        b->module_cell = p->source_module && !owner->id && scope == ((AstScript*)p->frontend->ast_root)->global_vars;
        if (!owner->id && !b->intrinsic) b->slot = b->module_cell ? p->module_slot_count++ : p->slot_count++;
        if (b->module_cell) {
            b->external = b->assigned = b->observed = b->array_observed = true;
            b->kinds = K_ANY;
        }
        if (p->satellite_script && !p->numeric_recursion && !owner->id && scope == ((AstScript*)p->frontend->ast_root)->global_vars) {
            b->satellite_entry = satellite_capture(p, e->name);
            b->ast_capture = b->satellite_entry != NULL;
            if (b->ast_capture) {
                b->external = b->assigned = b->observed = b->array_observed = true;
                b->kinds = K_ANY;
                e->is_const = b->satellite_entry->is_const;
            }
            NameEntry* original = b->ast_capture ? NULL :
                name_scope_lookup_name_bytes(p->satellite_script->global_scope, e->name);
            if (original) {
                // the AST caller's module slab remains the live binding owner after promotion.
                b->module_cell = true; b->slot = original->slot;
                b->satellite_entry = original;
                b->external = b->assigned = b->observed = b->array_observed = true;
                b->kinds = K_ANY; e->is_const = original->is_const;
                b->target = NULL;
            }
        }
        if (e->is_parameter) b->kinds = K_ANY;
        arraylist_append(p->bindings, b);
    }
}
struct LmdWalk { MvpLmdProgram* p; LmdFunction* owner; AstNode* parent; bool facts; };
static void capture_binding(MvpLmdProgram* p, LmdFunction* f, LmdBinding* b, AstNode* site) {
    b->captured = true; b->external = true; b->observed = true;
    b->owner->owns_captures = true;
    // each intermediate closure retains the same cell, including otherwise unused captures.
    for (; f && f != b->owner; f = f->parent) {
        if (!f->captures) f->captures = arraylist_new(4);
        bool present = false;
        for (int i = 0; i < f->captures->length; i++) present |= f->captures->data[i] == b;
        if (!present) arraylist_append(f->captures, b);
        if (f->captures->length >= UINT8_MAX) mvp_lmd_program_diagnostic(p, site, "closure capture limit");
    }
}
LmdBinding* private_binding(MvpLmdProgram* p, AstNode* site, String* name,
        LmdFunction* declaring_function) {
    if (!name || name->len < 2 || name->chars[0] != '#') return NULL;
    AstNode* child = NULL;
    for (AstNode* node = site; node; child = node, node = ast_index_parent(&p->frontend->ast_index, node)) {
        if (node->node_type != AST_NODE_CLASS && node->node_type != AST_NODE_CLASS_EXPR) continue;
        if (child && child == ((AstClassNode*)node)->superclass) continue;
        // one frontend name pool interns spellings; retain the declaring class in the identity.
        LmdPrivateBindingKey key = {node, name, NULL};
        if (const auto* found = LmdPrivateBindings::get(p->private_bindings, key)) return found->binding;
        if (!declaring_function) continue;
        if (!p->private_bindings) p->private_bindings = LmdPrivateBindings::create(8);
        if (!p->private_bindings) { mvp_lmd_program_diagnostic(p, site, "private binding index allocation"); return NULL; }
        NameEntry* entry = (NameEntry*)pool_calloc(p->frontend->pool, sizeof(NameEntry));
        LmdBinding* binding = (LmdBinding*)mem_calloc(1, sizeof(LmdBinding), MEM_CAT_TEMP);
        if (!entry || !binding) { mem_free(binding); mvp_lmd_program_diagnostic(p, site, "private binding allocation"); return NULL; }
        entry->name = name; entry->node = node; entry->is_lexical = entry->is_const = true;
        binding->entry = entry; binding->owner = declaring_function; binding->kinds = K_STRING;
        binding->private_name = binding->observed = true;
        if (!declaring_function->id) binding->slot = p->slot_count++;
        if (!arraylist_append(p->bindings, binding)) {
            mem_free(binding); mvp_lmd_program_diagnostic(p, site, "private binding list allocation"); return NULL;
        }
        key.binding = binding;
        LmdPrivateBindings::set(p->private_bindings, key);
        if (hashmap_oom(p->private_bindings)) { mvp_lmd_program_diagnostic(p, site, "private binding index insertion"); return NULL; }
        return binding;
    }
    return NULL;
}
static void walk(AstNode* n, LmdWalk* state);
static void child(AstNode* n, void* context) { walk(n, (LmdWalk*)context); }
bool program_has_existing_global(MvpLmdProgram* p) {
    if (!p->execution_owner) return true;
    JsRuntimeState* state = js_runtime_state_for(p->execution_owner->owner_context);
    Item* global = state && state->global_environment
        ? root_vector_at(&state->global_environment->roots, JS_GLOBAL_ENV_GLOBAL_THIS) : NULL;
    return global && get_type_id(*global) == LMD_TYPE_MAP;
}
String* global_self_alias_store(MvpLmdProgram* p, AstNode* node) {
    if (!node || node->node_type != AST_NODE_ASSIGN) return NULL;
    auto* assignment = (AstAssignNode*)node;
    if (assignment->op != OPERATOR_ASSIGN || assignment->right->node_type != AST_NODE_IDENT ||
            (assignment->left->node_type != AST_NODE_MEMBER_EXPR &&
             assignment->left->node_type != AST_NODE_INDEX_EXPR)) return NULL;
    auto* value = (AstIdentNode*)assignment->right;
    auto* target = (AstFieldNode*)assignment->left;
    String* name = member_spelling(target);
    if (!name || named(name, "__proto__") || value->entry || !named(value->name, "globalThis") ||
            target->object->node_type != AST_NODE_IDENT) return NULL;
    auto* receiver = (AstIdentNode*)target->object;
    if (receiver->entry || !named(receiver->name, "globalThis")) return NULL;
    AstNode* statement = ast_index_parent(&p->frontend->ast_index, node);
    AstNode* owner = statement ? ast_index_parent(&p->frontend->ast_index, statement) : NULL;
    return statement && statement->node_type == AST_NODE_EXPR_STMT &&
        owner && owner->node_type == AST_SCRIPT ? name : NULL;
}
static void observe_global_receiver(MvpLmdProgram* p, AstNode* node, AstNode* parent) {
    String* key = parent && (parent->node_type == AST_NODE_MEMBER_EXPR ||
        parent->node_type == AST_NODE_INDEX_EXPR) && ((AstFieldNode*)parent)->object == node
        ? member_spelling((AstFieldNode*)parent) : NULL;
    if (!key && parent && parent->node_type == AST_NODE_ASSIGN &&
            ((AstAssignNode*)parent)->right == node && global_self_alias_store(p, parent)) {
        // defer this closed-store candidate until binding and key domains are solved.
        p->global_alias_store = true;
        return;
    }
    // an escaped global or unknown key can expose eval or a source loader.
    if (!key || named(key, "eval") || named(key, "Function") || named(key, "require"))
        mvp_lmd_admit_shared_realm(p, node);
}
static void observe_coercion_member(MvpLmdProgram* p, AstNode* node, String* name) {
    if (!named(name, "toString") && !named(name, "valueOf") && !named(name, "toJSON")) return;
    mvp_lmd_activate_library(p, node);
    p->coercion_callbacks = true;
    if (named(name, "toJSON")) p->property_callbacks = true;
}
bool pattern_iterators_are_intrinsic(MvpLmdProgram* p) {
    // iterator prototypes can be reached through values()/reflection without spelling Symbol.
    return !p->symbols && !p->property_callbacks && !p->global_reflection && !p->array_method_overrides;
}
static void collect_pattern_binding(AstNode* node, void* opaque) {
    MvpLmdProgram* p = (MvpLmdProgram*)opaque;
    if (node->node_type == AST_NODE_IDENT) {
        LmdBinding* b = identifier_binding(p, (AstIdentNode*)node);
        if (b) { b->kinds = K_ANY; b->assigned = b->implicit_write = true; b->dominated = false; }
        else p->global_receiver = p->receiver_abi = true;
    } else if (node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR) {
        // pattern/iteration targets perform the same observable Set as explicit assignments.
        mvp_lmd_activate_library(p, node); p->property_callbacks = p->array_holes = p->array_named_properties = true;
    } else js_ast_visit_binding_pattern_children(node, collect_pattern_binding, p);
}
static void walk(AstNode* n, LmdWalk* state) {
    if (!n) return;
    MvpLmdProgram* p = state->p;
    LmdWalk inner = *state;
    inner.parent = n;
    // type annotation tags share the AST's numeric domain, but use a separate enum.
    switch ((int)n->node_type) {
    case AST_SCRIPT:
        collect_scope(p, state->owner, ((AstScript*)n)->global_vars); break;
    case AST_NODE_IMPORT: case AST_NODE_IMPORT_SPECIFIER: case AST_NODE_EXPORT_SPECIFIER:
        if (!p->source_module) mvp_lmd_program_diagnostic(p, n, "module declaration outside module goal");
        return;
    case AST_NODE_EXPORT:
        if (!p->source_module) { mvp_lmd_program_diagnostic(p, n, "module declaration outside module goal"); return; }
        walk(((AstExportDeclNode*)n)->declaration, &inner); return;
    case AST_NODE_BLOCK:
        collect_scope(p, state->owner, ((AstBlockNode*)n)->vars); break;
    case JS_AST_NODE_WITH_STATEMENT: {
        mvp_lmd_activate_library(p, n);
        p->global_receiver = p->global_reflection = p->receiver_abi = true;
        p->property_callbacks = p->primitives = true; p->immutable_objects = false;
        if (!state->facts) {
            if (!p->with_objects) p->with_objects = (LmdBinding**)pool_calloc(p->frontend->pool,
                p->frontend->ast_index.count * sizeof(LmdBinding*));
            NameEntry* entry = (NameEntry*)pool_calloc(p->frontend->pool, sizeof(NameEntry));
            LmdBinding* object = (LmdBinding*)mem_calloc(1, sizeof(LmdBinding), MEM_CAT_TEMP);
            if (!p->with_objects || !entry || !object) {
                mem_free(object); mvp_lmd_program_diagnostic(p, n, "object environment allocation"); return;
            }
            entry->name = name_pool_create_len(p->frontend->name_pool, "<with>", 6);
            entry->node = n; entry->is_lexical = true;
            object->entry = entry; object->owner = state->owner; object->kinds = K_OBJECT;
            arraylist_append(p->bindings, object);
            p->with_objects[ast_index_find(&p->frontend->ast_index, n)] = object;
            capture_binding(p, state->owner, object, n);
        }
        break;
    }
    case AST_NODE_TRY_STAM: mvp_lmd_activate_library(p, n); p->errors = true; break;
    case AST_NODE_CATCH_CLAUSE: {
        JsCatchNode* handler = (JsCatchNode*)n;
        collect_scope(p, state->owner, handler->vars);
        if (handler->param) collect_pattern_binding(handler->param, p);
        break;
    }
    case AST_NODE_LOOP:
        // host errors need intrinsic storage without enabling observable object coercion.
        mvp_lmd_require_library(p, n); p->errors = true;
        collect_scope(p, state->owner, ((AstLoopControlNode*)n)->vars); break;
    case AST_NODE_FOR_IN_STAM: case AST_NODE_FOR_OF_STAM: {
        mvp_lmd_require_library(p, n); p->errors = true;
        JsForOfNode* loop = (JsForOfNode*)n;
        collect_scope(p, state->owner, loop->vars);
        if (loop->init && n->node_type != AST_NODE_FOR_IN_STAM) mvp_lmd_program_diagnostic(p, n, "for-of initializer");
        if (loop->is_await) {
            if ((!state->owner->ast && !p->source_module) ||
                    (state->owner->ast && !state->owner->ast->is_async))
                mvp_lmd_program_diagnostic(p, n, "for-await outside async function or module");
            mvp_lmd_activate_library(p, n);
            p->promises = p->iterators = p->symbols = p->errors = p->property_callbacks = p->receiver_abi = true;
        }
        AstNode* head = loop->left;
        if (head->node_type == AST_NODE_ARRAY_PATTERN || head->node_type == AST_NODE_MAP_PATTERN) {
            if (head->node_type == AST_NODE_ARRAY_PATTERN && !js_ast_simple_array_pattern(head, 2)) {
                mvp_lmd_activate_library(p, head); p->iterators = true;
            }
        } else if (head->node_type != AST_NODE_IDENT && (loop->declares_binding ||
                (head->node_type != AST_NODE_MEMBER_EXPR && head->node_type != AST_NODE_INDEX_EXPR &&
                 head->node_type != AST_NODE_CALL_EXPR)))
            mvp_lmd_program_diagnostic(p, head, "for-of binding");
        LmdBinding* key = loop->node_type == AST_NODE_FOR_IN_STAM && head->node_type == AST_NODE_IDENT
            ? identifier_binding(p, (AstIdentNode*)head) : NULL;
        unsigned previous = key ? key->kinds : 0;
        collect_pattern_binding(head, p);
        // enumeration adds only strings; preserve other incoming or assigned values in the same binding.
        if (key) key->kinds = previous | K_STRING;
        break;
    }
    case AST_NODE_ARRAY_PATTERN: {
        AstNode* parent = state->parent;
        bool pair = parent && parent->node_type == AST_NODE_FOR_OF_STAM &&
            js_ast_simple_array_pattern(n, 2);
        if (pair && state->facts) {
            // only an unmodified intrinsic Map guarantees fresh entry pairs without an inner iterator.
            AstNode* source = ((JsForOfNode*)parent)->right;
            if (source->node_type == AST_NODE_IDENT) {
                LmdBinding* origin = identifier_binding(p, (AstIdentNode*)source);
                if (origin && !origin->assigned && !origin->external && origin->initializer) source = origin->initializer;
            }
            AstNode* callee = source->node_type == AST_NODE_NEW_EXPR ? ((AstCallNode*)source)->callee : NULL;
            pair = pattern_iterators_are_intrinsic(p) && callee && callee->node_type == AST_NODE_IDENT && !((AstIdentNode*)callee)->entry &&
                named(((AstIdentNode*)callee)->name, "Map");
        }
        bool literal = pattern_iterators_are_intrinsic(p) && parent && parent->node_type == AST_NODE_ASSIGN && js_ast_simple_array_pattern(n) &&
            ((AstAssignNode*)parent)->right->node_type == AST_NODE_ARRAY;
        if (literal) for (AstNode* e = ((AstArrayNode*)((AstAssignNode*)parent)->right)->item; e; e = e->next)
            if (e->node_type == AST_NODE_SPREAD || e->node_type == AST_NODE_NULL) literal = false;
        if (!pair && !literal) {
            mvp_lmd_activate_library(p, n); p->iterators = p->primitives = true; collect_pattern_binding(n, p);
        }
        break;
    }
    case AST_NODE_MAP_PATTERN:
        mvp_lmd_activate_library(p, n); collect_pattern_binding(n, p); break;
    case AST_NODE_CLASS: case AST_NODE_CLASS_EXPR: {
        AstClassNode* cls = (AstClassNode*)n;
        p->receiver_abi = true; p->immutable_objects = false;
        MvpLmdClass* class_type = class_plan(p, cls);
        if (!class_type) { mvp_lmd_program_diagnostic(p, n, "class allocation"); return; }
        if (!state->facts) for (AstNode* member = ((AstBlockNode*)cls->body)->statements; member; member = member->next) {
            bool computed, statics;
            AstNode* key = js_ast_class_element_key(member, &computed, &statics);
            if (!computed && key && key->node_type == AST_NODE_IDENT &&
                    private_binding(p, n, ((AstIdentNode*)key)->name, state->owner)) {
                class_type->dynamic = class_type->has_private_names = true;
                p->property_callbacks = true;
                if (member->node_type == AST_NODE_METHOD) {
                    class_type->private_method_mask |= statics ? 2 : 1;
                    class_type->has_instance_elements |= !statics;
                }
            }
        }
        if (class_type->dynamic) mvp_lmd_activate_library(p, n);
        if (cls->superclass && cls->superclass->node_type != AST_NODE_IDENT) p->property_callbacks = true;
        collect_scope(p, state->owner, cls->entry ? cls->entry->scope : NULL);
        collect_scope(p, state->owner, ((JsClassNode*)cls)->expression_scope);
        NameEntry* names[] = {cls->entry, cls->outer_entry};
        for (NameEntry* entry : names) {
            LmdBinding* b = binding(p, entry);
            if (b) { b->kinds = K_FUNCTION; b->class_name = n->node_type == AST_NODE_CLASS && state->parent && state->parent->node_type == AST_SCRIPT; }
        }
        walk(cls->superclass, &inner); walk(cls->body, &inner); return;
    }
    case AST_NODE_FIELD: {
        AstClassFieldNode* field = (AstClassFieldNode*)n;
        if (!field->key) { mvp_lmd_program_diagnostic(p, n, "missing field key"); return; }
        String* name = !field->computed && field->key->node_type == AST_NODE_IDENT ? ((AstIdentNode*)field->key)->name : NULL;
        observe_coercion_member(p, n, name);
        if (field->computed) { p->property_callbacks = true; walk(field->key, &inner); }
        if (field->value) walk((AstNode*)js_script_field_initializer_ensure(p->frontend, field), &inner);
        return;
    }
    case JS_AST_NODE_STATIC_BLOCK:
        walk((AstNode*)js_script_field_initializer_ensure(p->frontend, NULL, (JsStaticBlockNode*)n), &inner); return;
    case AST_NODE_MAP: case AST_NODE_OBJECT_LITERAL:
        for (AstNode* e = ((AstMapNode*)n)->properties; e; e = e->next)
            if (e->node_type == AST_NODE_SPREAD) { mvp_lmd_activate_library(p, e); p->immutable_objects = false; }
            else if (e->node_type != AST_NODE_PROPERTY) mvp_lmd_program_diagnostic(p, e, "object literal member");
        break;
    case AST_NODE_PROPERTY: {
        AstPropertyNode* prop = (AstPropertyNode*)n;
        String* property_name = property_spelling(prop->key, prop->computed);
        if (state->parent && state->parent->node_type == AST_NODE_MAP_PATTERN &&
                (!property_name || named(property_name, "constructor")))
            p->suspended_constructor_observed = true;
        if (state->parent && state->parent->node_type == AST_NODE_MAP_PATTERN && named(property_name, "prototype")) {
            // Destructuring exposes the same mutable prototype as a member read.
            mvp_lmd_activate_library(p, n); p->property_callbacks = true;
        }
        observe_coercion_member(p, n, property_name);
        if (prop->computed && prop->method) { mvp_lmd_activate_library(p, n); p->property_callbacks = true; }
        if (prop->computed || prop->key->node_type != AST_NODE_IDENT) p->immutable_objects = false;
        if (prop->is_getter || prop->is_setter) {
            mvp_lmd_activate_library(p, n); p->property_callbacks = true; p->immutable_objects = false;
        }
        if (prop->method) p->receiver_abi = true;
        if (prop->computed) walk(prop->key, &inner);
        else if ((prop->key->node_type == AST_NODE_IDENT && named(((AstIdentNode*)prop->key)->name, "__proto__")) ||
                (prop->key->node_type == AST_NODE_LITERAL && ((AstLiteralNode*)prop->key)->literal_type == AST_LITERAL_STRING &&
                 named(((AstLiteralNode*)prop->key)->value.string_value, "__proto__"))) {
            mvp_lmd_activate_library(p, n); p->property_callbacks = true; p->immutable_objects = false;
        }
        walk(prop->value, &inner); return;
    }
    case AST_NODE_NEW_EXPR: {
        AstCallNode* call = (AstCallNode*)n;
        if (!call->interp_call_shape_planned) ast_plan_call_shape(call);
        if (call->interp_has_spread_args) { mvp_lmd_activate_library(p, n); p->iterators = true; }
        AstNode* target = call->callee;
        AstIdentNode* id = target->node_type == AST_NODE_IDENT ? (AstIdentNode*)target : NULL;
        if (state->facts && id) {
            LmdBinding* ctor = identifier_binding(p, id);
            // native-only units need no function-instance guards in every open read.
            if (ctor && ctor->target && !ctor->target->home) p->function_construction = true;
        }
        if (id && named(id->name, "Array")) p->array_holes = true;
        if (id && named(id->name, "Map") && ((AstCallNode*)n)->arguments) {
            mvp_lmd_activate_library(p, n); p->iterators = true;
        }
        if (!id || id->entry || (!named(id->name, "Array") && !named(id->name, "Map") &&
                !named(id->name, "Object") && !named(id->name, "Error") &&
                !named(id->name, "Int32Array") && !named(id->name, "Uint8Array") && !named(id->name, "Float64Array")))
            p->receiver_abi = true;
        break;
    }
    case AST_NODE_IF_EXPR:
        collect_scope(p, state->owner, ((JsIfNode*)n)->consequent_vars);
        collect_scope(p, state->owner, ((JsIfNode*)n)->alternate_vars); break;
    case AST_NODE_MATCH_EXPR:
        collect_scope(p, state->owner, ((JsSwitchNode*)n)->vars); break;
    case AST_NODE_METHOD:
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_ARROW_FUNC: {
        AstFuncNode* ast = (AstFuncNode*)n;
        LmdFunction* f = function(p, n);
        if (!f) {
            f = (LmdFunction*)mem_calloc(1, sizeof(LmdFunction), MEM_CAT_TEMP);
            f->ast = ast;
            f->id = (uint32_t)p->functions->length;
            f->parent = state->owner;
            snprintf(f->name, sizeof(f->name), "mvp_lmd_f%u", f->id);
            arraylist_append(p->functions, f);
        }
        if (n->node_type == AST_NODE_METHOD) {
            AstMethodNode* method = (AstMethodNode*)n;
            AstNode* parent = ast_index_parent(&p->frontend->ast_index, state->parent);
            if (!parent || (parent->node_type != AST_NODE_CLASS && parent->node_type != AST_NODE_CLASS_EXPR)) {
                mvp_lmd_program_diagnostic(p, n, "class member outside basic method scope"); return;
            }
            if (method->kind == AstMethodNode::JS_METHOD_GET || method->kind == AstMethodNode::JS_METHOD_SET) {
                mvp_lmd_activate_library(p, n); p->property_callbacks = true;
            }
            String* method_name = !method->computed && method->key->node_type == AST_NODE_IDENT ? ((AstIdentNode*)method->key)->name : NULL;
            observe_coercion_member(p, n, method_name);
            f->home = class_plan(p, (AstClassNode*)parent);
            if (method->kind == AstMethodNode::JS_METHOD_CONSTRUCTOR) f->home->constructor_id = f->id;
            if (method->computed) { p->property_callbacks = true; walk(method->key, &inner); }
        } else if (state->parent && (state->parent->node_type == AST_NODE_FIELD || state->parent->node_type == JS_AST_NODE_STATIC_BLOCK)) {
            f->object_home = true;
        }
        JsAstFunctionFacts facts = js_ast_definition_facts(ast);
        f->complex_params = facts.has_non_simple_params;
        f->parameter_expressions = facts.has_parameter_expressions;
        f->duplicate_params = facts.has_duplicate_param_names;
        f->formal_length = (uint8_t)(facts.formal_length < 0 ? facts.parameter_count : facts.formal_length);
        bool arrow = n->node_type == AST_NODE_ARROW_FUNC;
        if (arrow && (facts.observations & (JS_AST_OBSERVES_THIS | JS_AST_OBSERVES_NEW_TARGET))) {
            LmdFunction* parent = f->parent;
            while (parent && parent->ast && parent->ast->node_type == AST_NODE_ARROW_FUNC) parent = parent->parent;
            if ((!parent || !parent->ast) && !p->source_module) p->global_receiver = p->receiver_abi = true;
            else if (parent && parent->ast) {
                parent->receiver_captured = parent->observes_receiver = true;
                p->receiver_abi = true;
                if (!parent->home && !parent->ast->has_use_strict_directive &&
                        !(parent->ast->vars && parent->ast->vars->strict)) p->global_receiver = true;
                for (LmdFunction* current = f; current != parent; current = current->parent)
                    current->lexical_receiver = true;
            }
        }
        if (!arrow && (facts.observations & (JS_AST_OBSERVES_THIS | JS_AST_OBSERVES_NEW_TARGET))) {
            f->observes_receiver = true; p->receiver_abi = true;
            if (!f->home && !ast->has_use_strict_directive && !(ast->vars && ast->vars->strict))
                p->global_receiver = true;
        }
        if (ast->is_generator) { mvp_lmd_activate_library(p, n); p->iterators = true;
            if (!ast->is_async) p->generator_functions = true; }
        if (ast->is_async) {
            mvp_lmd_activate_library(p, n);
            p->promises = p->property_callbacks = p->iterators = p->errors = p->receiver_abi = true;
            if (ast->is_generator) p->async_generators = true;
            else p->async_functions = true;
        }
        if (facts.has_direct_eval) f->direct_eval = true;
        inner.owner = f;
        collect_scope(p, f, ast->vars);
        if (f->id == 1 && (p->loop_inputs.arrays || p->loop_inputs.views)) {
            // the private continuation receives checked arguments. A JS view is
            // a map-backed object, never the raw ArrayNum storage of K_TYPED_ARRAY.
            uint32_t bit = 1;
            for (AstNode* param = ast->params; param && bit; param = param->next, bit <<= 1) {
                auto* id = js_ast_parameter_binding_identifier(param);
                LmdBinding* input = id ? binding(p, id->entry) : NULL;
                if (!input) continue;
                if (p->loop_inputs.arrays & bit) input->kinds = K_ARRAY;
                if (p->loop_inputs.views & bit) input->kinds = K_OBJECT;
            }
        }
        if (!state->facts && !arrow && ((facts.observations & JS_AST_OBSERVES_ARGUMENTS) || facts.observes_direct_eval)) {
            String* name = name_pool_create_len(p->frontend->name_pool, "arguments", 9);
            NameEntry* entry = name_scope_lookup_name(ast->vars, name);
            bool shadowed = entry && (entry->is_parameter || (!f->complex_params &&
                (entry->is_lexical || (entry->node && entry->node->node_type == AST_NODE_FUNC))));
            if (!shadowed) {
                mvp_lmd_activate_library(p, n); p->property_callbacks = true; p->iterators = true;
                if (entry && f->complex_params && !entry->is_lexical &&
                        (!entry->node || entry->node->node_type != AST_NODE_FUNC)) {
                    f->body_arguments_binding = binding(p, entry);
                    f->body_arguments_binding->kinds |= K_OBJECT;
                    f->body_arguments_binding->external = true;
                }
                if (!entry || f->complex_params) {
                    // defaults close over the parameter binding, before body var/function declarations exist.
                    entry = (NameEntry*)pool_calloc(p->frontend->pool, sizeof(NameEntry));
                    if (!entry) { mvp_lmd_program_diagnostic(p, n, "arguments binding allocation"); return; }
                    entry->name = name; entry->scope = ast->vars; entry->is_mutable = true;
                    LmdBinding* local = (LmdBinding*)mem_calloc(1, sizeof(LmdBinding), MEM_CAT_TEMP);
                    if (!local) { mvp_lmd_program_diagnostic(p, n, "arguments binding allocation"); return; }
                    local->entry = entry; local->owner = f; arraylist_append(p->bindings, local);
                }
                f->arguments_binding = binding(p, entry);
                f->arguments_binding->kinds = K_OBJECT;
                f->arguments_binding->external = true;
                f->mapped_arguments = !f->complex_params && !ast->has_use_strict_directive && !(ast->vars && ast->vars->strict);
                if (f->mapped_arguments) for (AstNode* parameter = ast->params; parameter; parameter = parameter->next) {
                    LmdBinding* local = binding(p, js_ast_parameter_binding_identifier(parameter)->entry);
                    // indexed writes and escaped aliases use the same precise closure cell.
                    local->captured = local->external = local->implicit_write = true;
                    local->kinds = K_ANY; f->owns_captures = true;
                }
            }
        }
        for (AstNode* param = ast->params; param; param = param->next)
            if (!js_ast_parameter_binding_identifier(param)) {
                mvp_lmd_activate_library(p, param); collect_pattern_binding(param, p);
            }
        if (ast->vars && ast->vars->parent && ast->vars->parent->is_function_name_scope)
            collect_scope(p, f, ast->vars->parent);
        if (ast->entry) {
            LmdBinding* b = binding(p, ast->entry);
            if (b) {
                if (b->target && b->target != f) b->assigned = true;
                b->target = f;
                b->kinds |= K_FUNCTION;
                if (f->arguments_binding) b->observed = true;
                // the Annex B publication exposes this identity even without a local read.
                if (b->entry->annex_b_outer_binding) b->observed = true;
            }
        }
        if (f->home) {
            for (AstNode* a = ast->params; a; a = a->next) walk(a, &inner);
            walk(ast->body, &inner); return;
        }
        break;
    }
    case JS_AST_NODE_REGEX: mvp_lmd_activate_library(p, n); break;
    case AST_NODE_LITERAL:
        if (((AstLiteralNode*)n)->is_bigint) p->bigints = true; break;
    case AST_NODE_VAR_STAM:
        if (((AstVarDeclNode*)n)->is_using) mvp_lmd_program_diagnostic(p, n, "using declaration"); break;
    case AST_NODE_VARIABLE_DECLARATOR: {
        AstDeclaratorNode* d = (AstDeclaratorNode*)n;
        if (d->id && (d->id->node_type == AST_NODE_MAP_PATTERN || d->id->node_type == AST_NODE_ARRAY_PATTERN)) {
            mvp_lmd_activate_library(p, n); collect_pattern_binding(d->id, p);
        } else if (!d->id || d->id->node_type != AST_NODE_IDENT) mvp_lmd_program_diagnostic(p, n, "binding pattern");
        else {
            LmdBinding* b = binding(p, ((AstIdentNode*)d->id)->entry);
            if (b && d->init) {
                if (!state->facts) b->writes++;
                if (b->initializer && b->initializer != d->init) b->assigned = true;
                else if (!b->initializer) {
                    b->initializer = d->init;
                    AstNode* parent = state->parent;
                    AstNode* grand = ast_index_parent(&p->frontend->ast_index, parent);
                    // switch cases can enter after an initializer; lexical scope alone is no proof.
                    b->dominated = (grand && (grand->node_type == AST_SCRIPT ||
                            (grand->node_type == AST_NODE_BLOCK &&
                             (b->entry->is_lexical || (((AstBlockNode*)grand)->vars &&
                              ((AstBlockNode*)grand)->vars->is_function_body))))) ||
                        (grand && grand->node_type == AST_NODE_LOOP &&
                         ((AstLoopControlNode*)grand)->init == parent);
                }
            }
        }
        break;
    }
    case AST_NODE_IDENT: {
        AstIdentNode* id = (AstIdentNode*)n;
        if (LmdBinding* private_name = private_binding(p, n, id->name)) {
            id->entry = private_name->entry;
            capture_binding(p, state->owner, private_name, n);
            return;
        }
        if (!id->entry && named(id->name, "import.meta")) {
            if (!p->source_module) mvp_lmd_program_diagnostic(p, n, "import.meta outside module goal");
            return;
        }
        if (named(id->name, "arguments")) {
            LmdBinding* existing = binding(p, id->entry);
            for (LmdFunction* owner = state->owner; owner; owner = owner->parent) {
                if (existing && existing->owner == owner) {
                    if (!owner->arguments_binding) break;
                    bool in_body = false;
                    for (AstNode* parent = n; parent && parent != (AstNode*)owner->ast;
                            parent = ast_index_parent(&p->frontend->ast_index, parent))
                        if (parent == owner->ast->body) { in_body = true; break; }
                    if (!existing->entry->is_function_name_binding &&
                            (!owner->complex_params || in_body)) break;
                }
                // the implicit local shadows an outer explicit binding; arrows retain nearer locals.
                if (owner->arguments_binding) { id->entry = owner->arguments_binding->entry; break; }
                if (owner->ast && owner->ast->node_type != AST_NODE_ARROW_FUNC) break;
            }
        }
        if (named(id->name, "eval") && state->parent &&
                state->parent->node_type == AST_NODE_CALL_EXPR &&
                ((AstCallNode*)state->parent)->callee == n && !((AstCallNode*)state->parent)->optional) {
            state->owner->direct_eval = true;
            mvp_lmd_activate_library(p, n);
            p->dynamic_source = p->property_callbacks = p->global_receiver = p->global_reflection = p->receiver_abi = true;
        }
        if (named(id->name, "this") && !state->owner->ast) {
            p->global_receiver = p->global_reflection = true; p->receiver_abi = true;
            observe_global_receiver(p, n, state->parent);
        }
        if (!id->entry && (named(id->name, "parseFloat") || named(id->name, "isFinite") ||
                (p->host_enabled && (named(id->name, "print") || named(id->name, "gc")))))
            p->global_receiver = p->global_reflection = p->receiver_abi = true;
        if (named(id->name, "super")) {
            LmdFunction* method = state->owner;
            while (method && method->ast && method->ast->node_type == AST_NODE_ARROW_FUNC) method = method->parent;
            AstNode* property = method && method->ast ? ast_index_parent(&p->frontend->ast_index, (AstNode*)method->ast) : NULL;
            bool literal = property && property->node_type == AST_NODE_PROPERTY &&
                (((AstPropertyNode*)property)->method || ((AstPropertyNode*)property)->is_getter || ((AstPropertyNode*)property)->is_setter);
            if (!method || (!method->home && !literal && !method->object_home)) mvp_lmd_program_diagnostic(p, n, "super requires a home method");
            else {
                method->object_home |= literal;
                method->observes_receiver = true; p->receiver_abi = true;
                if (literal) { mvp_lmd_activate_library(p, n); p->property_callbacks = true; }
                if (method != state->owner) {
                    method->receiver_captured = true;
                    for (LmdFunction* current = state->owner; current != method; current = current->parent)
                        current->lexical_super = current->lexical_receiver = true;
                }
            }
        }
        if (!state->facts && !id->entry) {
            for (int i = 0; i < I_COUNT - 1; i++) if (named(id->name, intrinsic_names[i])) {
                AstNode* parent = state->parent;
                bool member_owner = parent && (parent->node_type == AST_NODE_MEMBER_EXPR || parent->node_type == AST_NODE_INDEX_EXPR) &&
                    ((AstFieldNode*)parent)->object == n;
                bool constructor = parent && (parent->node_type == AST_NODE_CALL_EXPR || parent->node_type == AST_NODE_NEW_EXPR) &&
                    ((AstCallNode*)parent)->callee == n;
                if (i + 1 == I_OBJECT || i + 1 == I_ARRAY || i + 1 == I_SYMBOL) {
                    // escaped constructors can expose reflective writers or mutable static methods.
                    if (!member_owner && !constructor) {
                        mvp_lmd_activate_library(p, n); p->property_callbacks = true;
                        p->array_method_overrides = p->map_method_overrides = p->primitive_method_overrides = true;
                    }
                    if (i + 1 == I_OBJECT && ((!member_owner && !constructor) ||
                            (constructor && ((AstCallNode*)parent)->arguments))) {
                        mvp_lmd_activate_library(p, n); p->primitives = true;
                    }
                }
                if (i + 1 == I_ERROR || (i + 1 >= I_EVAL_ERROR && i + 1 <= I_AGGREGATE_ERROR)) {
                    mvp_lmd_activate_library(p, n); p->errors = true;
                    if (i + 1 == I_AGGREGATE_ERROR) p->iterators = true;
                } else if (i + 1 == I_STRING || i + 1 == I_NUMBER || i + 1 == I_BOOLEAN || i + 1 == I_BIGINT) {
                    bool direct = state->parent && state->parent->node_type == AST_NODE_CALL_EXPR &&
                        ((AstCallNode*)state->parent)->callee == n;
                    if (!direct || i + 1 == I_BOOLEAN || i + 1 == I_BIGINT) {
                        mvp_lmd_activate_library(p, n); p->primitives = true;
                    }
                    // ordinary static calls do not expose the mutable instance prototype.
                    String* member = member_owner ? member_spelling((AstFieldNode*)parent) : NULL;
                    if (!direct && (!member_owner || !member || named(member, "prototype")))
                        p->primitive_method_overrides = true;
                    if (i + 1 == I_BIGINT) p->bigints = true;
                } else if (typed_intrinsic(i + 1) >= 0) {
                    p->typed_explicit = true;
                    bool simple = constructor && parent->node_type == AST_NODE_NEW_EXPR &&
                        i + 1 >= I_INT32_ARRAY && i + 1 <= I_FLOAT64_ARRAY;
                    AstNode* argument = simple ? ((AstCallNode*)parent)->arguments : NULL;
                    if (!simple || (argument && (argument->next || argument->node_type == AST_NODE_ARRAY ||
                            argument->node_type == AST_NODE_OBJECT_LITERAL || argument->node_type == AST_NODE_NEW_EXPR)))
                        p->typed_storage = true;
                } else if (i + 1 == I_TEST262) {
                    if (!p->test262_host) continue;
                    mvp_lmd_activate_library(p, n); p->buffers = p->primitives = p->property_callbacks = true;
                    p->dynamic_source = p->global_receiver = p->global_reflection = p->receiver_abi = true;
                } else if (i + 1 == I_ARRAYBUFFER || i + 1 == I_DATAVIEW || i + 1 == I_SHARED_ARRAYBUFFER) {
                    mvp_lmd_activate_library(p, n); p->buffers = p->primitives = p->property_callbacks = true;
                    if (i + 1 == I_SHARED_ARRAYBUFFER) p->shared_buffer = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                } else if (i + 1 == I_FUNCTION) {
                    mvp_lmd_activate_library(p, n); p->property_callbacks = true;
                    p->dynamic_source = p->global_receiver = p->global_reflection = p->receiver_abi = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                    p->intrinsics[i].slot = p->library_slot + LMD_LIBRARY_FUNCTION;
                } else if (i + 1 == I_EVAL) {
                    mvp_lmd_activate_library(p, n); p->property_callbacks = true;
                    p->dynamic_source = p->global_receiver = p->global_reflection = p->receiver_abi = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                } else if (i + 1 >= I_SET_TIMEOUT && i + 1 <= I_QUEUE_MICROTASK) {
                    if (!p->host_enabled) continue;
                    mvp_lmd_activate_library(p, n);
                    p->timers = p->promises = p->errors = p->property_callbacks = true;
                    p->global_receiver = p->global_reflection = p->receiver_abi = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                } else if (i + 1 >= I_DECODE_URI && i + 1 <= I_ENCODE_COMPONENT) {
                    mvp_lmd_activate_library(p, n); p->errors = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                    p->intrinsics[i].slot = p->library_slot + LMD_LIBRARY_DECODE_URI + i + 1 - I_DECODE_URI;
                } else if (i + 1 == I_ESCAPE || i + 1 == I_UNESCAPE) {
                    mvp_lmd_activate_library(p, n); p->errors = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                    p->intrinsics[i].slot = p->library_slot + LMD_LIBRARY_ESCAPE + i + 1 - I_ESCAPE;
                } else if (i + 1 == I_WEAK_MAP || i + 1 == I_WEAK_SET || i + 1 == I_WEAK_REF || i + 1 == I_FINALIZATION_REGISTRY) {
                    mvp_lmd_activate_library(p, n);
                    p->weak_collections = p->property_callbacks = p->iterators = p->errors = true;
                    if (i + 1 == I_WEAK_REF || i + 1 == I_FINALIZATION_REGISTRY) p->weak_lifetimes = p->promises = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                } else if (i + 1 == I_ATOMICS) {
                    mvp_lmd_activate_library(p, n);
                    p->atomics = p->buffers = p->errors = p->property_callbacks = p->promises = true;
                    p->intrinsics[i].kinds = K_OBJECT;
                } else if (i + 1 == I_PROMISE) {
                    mvp_lmd_activate_library(p, n);
                    p->promises = p->property_callbacks = p->iterators = p->errors = true;
                    p->intrinsics[i].kinds = K_FUNCTION;
                } else if (i + 1 == I_IS_NAN) mvp_lmd_activate_library(p, n);
                else if (i + 1 == I_MATH && (!state->parent ||
                        state->parent->node_type != AST_NODE_MEMBER_EXPR)) {
                    p->math_observed = true; mvp_lmd_activate_library(p, n);
                }
                else if (i + 1 == I_GLOBAL_THIS) {
                    p->global_receiver = p->receiver_abi = p->global_reflection = true;
                    p->immutable_objects = false;
                    observe_global_receiver(p, n, state->parent);
                } else if (i + 1 >= I_JSON) {
                    mvp_lmd_activate_library(p, n);
                    if (i + 1 == I_DATE) p->date_observed = true;
                    if (i + 1 == I_SYMBOL) p->symbols = p->iterators = true;
                    if (i + 1 == I_SET) p->iterators = true;
                    if (i + 1 == I_REFLECT || i + 1 == I_PROXY) p->property_callbacks = true;
                    if (i + 1 == I_PROXY) p->symbols = p->iterators = true;
                    int index = i + 1 == I_JSON ? LMD_LIBRARY_JSON : i + 1 == I_DATE ? LMD_LIBRARY_DATE :
                        i + 1 == I_SYMBOL ? LMD_LIBRARY_SYMBOL : i + 1 == I_SET ? LMD_LIBRARY_SET :
                        i + 1 == I_REFLECT ? LMD_LIBRARY_REFLECT : i + 1 == I_PROXY ? LMD_LIBRARY_PROXY : LMD_LIBRARY_REGEXP;
                    p->intrinsics[i].slot = p->library_slot + index;
                } else if (i + 1 >= I_PERFORMANCE) {
                    if (!p->host_enabled) continue;
                    if (i + 1 == I_PROCESS || i + 1 == I_REQUIRE) {
                        mvp_lmd_activate_library(p, n);
                        p->native_host_values = true;
                    }
                    if (i + 1 == I_PERFORMANCE) {
                        AstNode* consumer = member_owner ? ast_index_parent(&p->frontend->ast_index, parent) : NULL;
                        // host properties are mutable; only unexposed direct timer calls retain their return contract.
                        if (!member_owner || !named(member_spelling((AstFieldNode*)parent), "now") ||
                                !consumer || consumer->node_type != AST_NODE_CALL_EXPR ||
                                ((AstCallNode*)consumer)->callee != parent)
                            p->performance_observed = true;
                    }
                    if (!p->host_active) {
                        p->host_active = true; p->receiver_abi = true;
                        p->immutable_objects = false;
                        p->host_slot = p->slot_count; p->slot_count += LMD_HOST_COUNT;
                    }
                    p->intrinsics[i].slot = p->host_slot + i + 1 - I_PERFORMANCE;
                }
                bool assigned = state->parent && state->parent->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)state->parent)->left == n;
                bool called = state->parent && state->parent->node_type == AST_NODE_CALL_EXPR && ((AstCallNode*)state->parent)->callee == n;
                if (assigned || ((i + 1 == I_PARSE_INT || i + 1 == I_IS_NAN) && !called))
                    p->global_receiver = p->global_reflection = p->receiver_abi = true;
                p->intrinsic_uses[ast_index_find(&p->frontend->ast_index, n)] = &p->intrinsics[i];
            }
        }
        LmdBinding* b = identifier_binding(p, id);
        if (!state->facts && p->host_enabled && !b &&
                !named(id->name, "this") && !named(id->name, "super") &&
                !named(id->name, "new.target") && !named(id->name, "arguments") &&
                js_host_namespace_has_name(id->name->chars, id->name->len)) {
            // native host dependencies use the installation catalog; implicit
            // globals retain the compiler's existing closed write inventory.
            mvp_lmd_admit_shared_realm(p, n);
        }
        if (!state->facts && b && b->intrinsic == I_REQUIRE) {
            AstNode* argument = state->parent && state->parent->node_type == AST_NODE_CALL_EXPR &&
                ((AstCallNode*)state->parent)->callee == n ? ((AstCallNode*)state->parent)->arguments : NULL;
            AstLiteralNode* literal = argument && argument->node_type == AST_NODE_LITERAL
                ? (AstLiteralNode*)argument : NULL;
            if (!literal || literal->literal_type != AST_LITERAL_STRING ||
                    !jube_specifier_source_closed(literal->value.string_value->chars))
                mvp_lmd_admit_shared_realm(p, n);
        }
        if (!b && state->parent && state->parent->node_type == AST_NODE_ASSIGN &&
                ((AstAssignNode*)state->parent)->left == n) {
            p->global_receiver = true; p->receiver_abi = true;
        }
        bool declaration_target = state->parent &&
            ((state->parent->node_type == AST_NODE_VARIABLE_DECLARATOR &&
              ((AstDeclaratorNode*)state->parent)->id == n) ||
             ((state->parent->node_type == AST_NODE_FUNC || state->parent->node_type == AST_NODE_FUNC_EXPR ||
               state->parent->node_type == AST_NODE_ARROW_FUNC || state->parent->node_type == AST_NODE_METHOD) &&
              ((AstFuncNode*)state->parent)->body != n));
        if (state->facts && b && !declaration_target) {
            AstNode* parent = state->parent;
            AstNode* grand = parent ? ast_index_parent(&p->frontend->ast_index, parent) : NULL;
            bool member = parent && (parent->node_type == AST_NODE_MEMBER_EXPR ||
                parent->node_type == AST_NODE_INDEX_EXPR) && ((AstFieldNode*)parent)->object == n;
            bool write = grand && ((grand->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)grand)->left == parent) ||
                (grand->node_type == AST_NODE_UNARY && (((AstUnaryNode*)grand)->op == OPERATOR_JS_DELETE ||
                 ((AstUnaryNode*)grand)->op == OPERATOR_JS_INCREMENT || ((AstUnaryNode*)grand)->op == OPERATOR_JS_DECREMENT)) ||
                (grand->node_type == AST_NODE_CALL_EXPR && ((AstCallNode*)grand)->callee == parent));
            if (!member || write) b->array_observed = true;
            if (!b->class_name && b->owner != state->owner && (b->owner->id ||
                    (b->entry && b->entry->scope != ((AstScript*)p->frontend->ast_root)->global_vars)))
                capture_binding(p, state->owner, b, n);
            if (b->owner != state->owner) {
                // a function may run before a textually earlier program initializer.
                b->external = true; b->dominated = false;
            }
            if (!state->parent || state->parent->node_type != AST_NODE_CALL_EXPR ||
                    ((AstCallNode*)state->parent)->callee != n) b->observed = true;
            if (b->initializer && n->source_span.start_byte < b->initializer->source_span.end_byte)
                b->dominated = false;
        }
        break;
    }
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        AstFieldNode* field = (AstFieldNode*)n;
        String* spelling = member_spelling(field);
        if (!spelling || named(spelling, "constructor") || named(spelling, "getPrototypeOf") ||
                named(spelling, "getOwnPropertyDescriptor") || named(spelling, "getOwnPropertyDescriptors"))
            p->suspended_constructor_observed = true;
        int collection_method = spelling ? mvp_lmd_builtin_method(spelling) : 0;
        // typed callbacks share Array spellings, not the Map collection table.
        int indexed_method = spelling ? mvp_lmd_builtin_method(spelling, LMD_TYPE_ARRAY) : 0;
        bool method_call = state->parent && state->parent->node_type == AST_NODE_CALL_EXPR &&
            ((AstCallNode*)state->parent)->callee == n;
        if (!method_call && indexed_method >= LMD_METHOD_COPY_WITHIN && indexed_method <= LMD_METHOD_WITH)
            mvp_lmd_activate_library(p, n);
        if (named(spelling, "groupBy") || named(spelling, "fromEntries")) { mvp_lmd_activate_library(p, n); p->iterators = true; }
        if (named(spelling, "matchAll")) {
            mvp_lmd_activate_library(p, n); p->iterators = true;
            if (!method_call) p->primitives = true;
        }
        if (named(spelling, "toLocaleString") || named(spelling, "toPrecision") ||
                named(spelling, "toExponential") || named(spelling, "replaceAll")) {
            mvp_lmd_activate_library(p, n); p->primitives = true; p->property_callbacks = true;
        }
        AstNode* consumer = method_call ? ast_index_parent(&p->frontend->ast_index, state->parent) : NULL;
        AstIdentNode* receiver = field->object->node_type == AST_NODE_IDENT ? (AstIdentNode*)field->object : NULL;
        if (receiver && !receiver->entry && ((named(receiver->name, "Object") && named(spelling, "is")) ||
                (named(receiver->name, "Array") && named(spelling, "of"))))
            mvp_lmd_activate_library(p, n);
        // borrowed methods and Object reflection can box receivers without spelling a primitive constructor.
        if (named(spelling, "call") || named(spelling, "apply") || named(spelling, "bind") ||
                (receiver && !receiver->entry && named(receiver->name, "Object") &&
                 (!spelling || named(spelling, "defineProperties") || named(spelling, "create") ||
                  named(spelling, "getOwnPropertyDescriptor") || named(spelling, "getOwnPropertyDescriptors") ||
                  named(spelling, "getOwnPropertyNames") || named(spelling, "getOwnPropertySymbols") ||
                  named(spelling, "assign")))) {
            mvp_lmd_activate_library(p, n); p->primitives = true;
        }
        if (receiver && !receiver->entry &&
                ((named(spelling, "prototype") && (named(receiver->name, "Object") || named(receiver->name, "Symbol"))) ||
                 (named(spelling, "getPrototypeOf") && named(receiver->name, "Object")))) {
            mvp_lmd_activate_library(p, n); p->primitives = true;
        }
        if (named(spelling, "create") || named(spelling, "getPrototypeOf") || named(spelling, "defineProperties") || named(spelling, "getOwnPropertyDescriptor") || named(spelling, "getOwnPropertyDescriptors") ||
                named(spelling, "propertyIsEnumerable") || named(spelling, "isPrototypeOf") ||
                named(spelling, "getOwnPropertyNames") || named(spelling, "getOwnPropertySymbols") || named(spelling, "preventExtensions") || named(spelling, "seal") ||
                named(spelling, "freeze") || named(spelling, "isExtensible") || named(spelling, "isSealed") || named(spelling, "isFrozen") ||
                named(spelling, "defineProperty") || named(spelling, "setPrototypeOf") || named(spelling, "__proto__") ||
                named(spelling, "__defineGetter__") || named(spelling, "__defineSetter__") ||
                named(spelling, "__lookupGetter__") || named(spelling, "__lookupSetter__")) {
            mvp_lmd_activate_library(p, n); p->property_callbacks = true; p->immutable_objects = false;
            p->array_method_overrides = p->map_method_overrides = p->primitive_method_overrides = true;
        }
        if (named(spelling, "defineProperty") || named(spelling, "assign") ||
                (receiver && !receiver->entry && named(receiver->name, "Object") && !spelling)) {
            p->array_method_overrides = p->map_method_overrides = p->primitive_method_overrides = true;
            if (named(spelling, "assign")) p->array_holes = p->array_named_properties = true;
            if (!spelling) { mvp_lmd_activate_library(p, n); p->property_callbacks = true; }
        }
        if (collection_method && !(receiver && !receiver->entry && named(receiver->name, "Object")) &&
                (!method_call || (collection_method >= 6 && (!consumer || consumer->node_type != AST_NODE_FOR_OF_STAM)))) {
            mvp_lmd_activate_library(p, n); p->iterators = true;
        }
        // a borrowed map method can create holes from an array-like receiver without sparse syntax.
        if (named(spelling, "map") && (!state->parent || state->parent->node_type != AST_NODE_CALL_EXPR ||
                ((AstCallNode*)state->parent)->callee != n)) p->array_holes = true;
        if (named(spelling, "prototype")) { mvp_lmd_activate_library(p, n); p->immutable_objects = false; }
        if (named(spelling, "call") || named(spelling, "apply") || named(spelling, "bind") || named(spelling, "hasOwnProperty") ||
                named(spelling, "toString") || named(spelling, "valueOf") || named(spelling, "constructor") ||
                named(spelling, "defineProperty") || named(spelling, "getPrototypeOf") || named(spelling, "create") || named(spelling, "assign") ||
                ((named(spelling, "push") || named(spelling, "concat") || named(spelling, "splice") || named(spelling, "unshift") || named(spelling, "shift") || named(spelling, "toReversed") || named(spelling, "at")) &&
                 (!state->parent || state->parent->node_type != AST_NODE_CALL_EXPR || ((AstCallNode*)state->parent)->callee != n)))
            mvp_lmd_activate_library(p, n);
        AstNode* parent = state->parent;
        bool write = parent && ((parent->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)parent)->left == n) ||
                (parent->node_type == AST_NODE_UNARY && (((AstUnaryNode*)parent)->op == OPERATOR_JS_DELETE ||
                 ((AstUnaryNode*)parent)->op == OPERATOR_JS_INCREMENT || ((AstUnaryNode*)parent)->op == OPERATOR_JS_DECREMENT)));
        if (receiver && !receiver->entry && (named(receiver->name, "Object") || named(receiver->name, "Array")) && write) {
            mvp_lmd_activate_library(p, n); p->property_callbacks = true;
        }
        if (receiver && !receiver->entry && named(receiver->name, "Symbol") && !named(spelling, "iterator")) {
            mvp_lmd_activate_library(p, n); p->property_callbacks = true;
        }
        // implicit array conversion invokes these hooks through the native receiver-aware call ABI.
        if (write && (named(spelling, "toString") || named(spelling, "valueOf") || named(spelling, "toJSON") || named(spelling, "join"))) {
            mvp_lmd_activate_library(p, n); p->property_callbacks = true;
        }
        if (receiver && !receiver->entry && named(receiver->name, "Math") &&
                (write || (!method_call && !named(spelling, "PI")) || !spelling ||
                 (method_call && ((AstCallNode*)state->parent)->interp_has_spread_args))) {
            // an escaped namespace may be mutated through aliases before a later direct call.
            p->math_observed = true; mvp_lmd_activate_library(p, n);
        }
        if (receiver && !receiver->entry && named(receiver->name, "Math") && method_call) {
            bool direct = false;
            for (const auto& operation : math_operations) if (named(spelling, operation.name)) { direct = true; break; }
            // gathering has not visited the receiver yet; use the direct lane table, not its binding.
            if (!direct) mvp_lmd_activate_library(p, n);
        }
        if (write) p->immutable_objects = false;
        if (field->optional) mvp_lmd_activate_library(p, n);
        walk(field->object, &inner);
        if (field->computed || (spelling && spelling->len && spelling->chars[0] == '#')) walk(field->property, &inner);
        else if (!field->property || field->property->node_type != AST_NODE_IDENT)
            mvp_lmd_program_diagnostic(p, n, "invalid named property");
        return;
    }
    case AST_NODE_CALL_EXPR: {
        AstCallNode* call = (AstCallNode*)n;
        if (call->callee->node_type == AST_NODE_IDENT &&
                !((AstIdentNode*)call->callee)->entry && named(((AstIdentNode*)call->callee)->name, "import")) {
            mvp_lmd_activate_library(p, n);
            p->dynamic_source = p->global_receiver = p->global_reflection = p->receiver_abi = p->property_callbacks = true;
            if (!call->arguments || call->arguments->next || call->arguments->node_type == AST_NODE_SPREAD)
                mvp_lmd_program_diagnostic(p, n, "dynamic import attributes require a supported module request policy");
            walk(call->arguments, &inner);
            return;
        }
        if (js_ast_has_optional_chain(call->callee) && !js_ast_chain_continues(n, call->callee)) {
            mvp_lmd_activate_library(p, n); p->primitives = true;
        }
        if (!call->interp_call_shape_planned) ast_plan_call_shape(call);
        if (call->interp_has_spread_args) {
            mvp_lmd_activate_library(p, n); p->iterators = true;
            LmdBinding* target = call->callee->node_type == AST_NODE_IDENT ? identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
            if (target) target->observed = true;
        }
        if (call->callee->node_type == AST_NODE_IDENT && named(((AstIdentNode*)call->callee)->name, "Array"))
            p->array_holes = true;
        if (call->optional) mvp_lmd_activate_library(p, n);
        if (call->callee->node_type == AST_NODE_MEMBER_EXPR || call->callee->node_type == AST_NODE_INDEX_EXPR) {
            String* method = member_spelling((AstFieldNode*)call->callee);
            if (named(method, "match") || named(method, "search") || named(method, "replace")) mvp_lmd_activate_library(p, n);
            if (named(method, "from") || named(method, "matchAll")) { mvp_lmd_activate_library(p, n); p->iterators = true; }
            if (named(method, "map")) p->array_holes = true;
            if (named(method, "sort") || named(method, "toSorted")) p->receiver_abi = true;
            if (method && mvp_lmd_builtin_method(method, LMD_TYPE_ARRAY) >= LMD_METHOD_EVERY)
                mvp_lmd_activate_library(p, n);
            // method mutation invalidates the same closed-unit literal facts as indexed writes.
            if (!method || named(method, "push") || named(method, "pop") || named(method, "fill") ||
                    named(method, "reverse") || named(method, "sort") || named(method, "splice") || named(method, "unshift") || named(method, "shift") || named(method, "copyWithin"))
                p->immutable_objects = false;
        }
        break;
    }
    case AST_NODE_ASSIGN:
        if (((AstAssignNode*)n)->left && (((AstAssignNode*)n)->left->node_type == AST_NODE_ARRAY ||
                ((AstAssignNode*)n)->left->node_type == AST_NODE_ARRAY_PATTERN)) {
            AstAssignNode* assignment = (AstAssignNode*)n;
            if (assignment->op != OPERATOR_ASSIGN) mvp_lmd_program_diagnostic(p, n, "compound destructuring");
            for (AstNode* e = ((AstArrayNode*)assignment->left)->item; e; e = e->next) {
                if (e->node_type != AST_NODE_IDENT) { collect_pattern_binding(e, p); continue; }
                LmdBinding* b = binding(p, ((AstIdentNode*)e)->entry);
                if (b) {
                    b->assigned = true;
                    // literal RHS elements have independent facts; an arbitrary array may contain anything.
                    if (assignment->right->node_type != AST_NODE_ARRAY) {
                        b->kinds = K_ANY; b->implicit_write = true; b->dominated = false;
                        b->array = {LMD_ARRAY_UNKNOWN, {0, 0, 2}};
                    }
                    if (!state->facts) b->writes++;
                } else collect_pattern_binding(e, p);
            }
        } else if (((AstAssignNode*)n)->left && ((AstAssignNode*)n)->left->node_type == AST_NODE_IDENT) {
            LmdBinding* b = binding(p, ((AstIdentNode*)((AstAssignNode*)n)->left)->entry);
            if (b) {
                b->assigned = true;
                if (!state->facts) { b->writes++; b->update = n; }
            }
        }
        break;
    case AST_NODE_UNARY:
        if (((AstUnaryNode*)n)->op == OPERATOR_JS_DELETE)
            p->array_holes = p->deletes_properties = true;
        if (!state->facts && (((AstUnaryNode*)n)->op == OPERATOR_JS_INCREMENT ||
                ((AstUnaryNode*)n)->op == OPERATOR_JS_DECREMENT) &&
                ((AstUnaryNode*)n)->operand->node_type == AST_NODE_IDENT) {
            LmdBinding* b = identifier_binding(p, (AstIdentNode*)((AstUnaryNode*)n)->operand);
            if (b) { b->writes++; b->update = n; }
        }
        if (((AstUnaryNode*)n)->op == OPERATOR_JS_DELETE && ((AstUnaryNode*)n)->operand->node_type == AST_NODE_IDENT)
            p->global_receiver = p->global_reflection = p->receiver_abi = true;
        break;
    case AST_NODE_SPREAD:
        if ((!state->parent || (state->parent->node_type != AST_NODE_ARRAY && state->parent->node_type != AST_NODE_CALL_EXPR &&
                state->parent->node_type != AST_NODE_NEW_EXPR &&
                state->parent->node_type != AST_NODE_MAP && state->parent->node_type != AST_NODE_OBJECT_LITERAL)) &&
                !(state->owner->complex_params && state->parent == (AstNode*)state->owner->ast))
            mvp_lmd_program_diagnostic(p, n, "spread requires an array literal");
        break;
    case AST_NODE_ASSIGN_PATTERN: case TS_AST_NODE_PARAMETER: {
        // type annotations retain a wrapper around the same executable parameter shape.
        AstNode* target = js_ast_parameter_pattern(n);
        AstNode* default_value = js_ast_parameter_default_value(n);
        if (target->node_type == AST_NODE_ASSIGN_PATTERN) target = ((AstAssignNode*)target)->left;
        // inferred function names need intrinsic metadata even when no property read activates it.
        if (target->node_type == AST_NODE_IDENT && default_value &&
                (default_value->node_type == AST_NODE_FUNC_EXPR || default_value->node_type == AST_NODE_ARROW_FUNC) &&
                !((AstFuncNode*)default_value)->name) mvp_lmd_activate_library(p, n);
        break;
    }
    case AST_NODE_REST_ELEMENT: case AST_NODE_REST_PROPERTY: break;
    case AST_NODE_BINARY:
        if (((AstBinaryNode*)n)->op == OPERATOR_JS_INSTANCEOF) {
            p->receiver_abi = true;
            AstNode* target = ((AstBinaryNode*)n)->right;
            if (target->node_type == AST_NODE_IDENT && !((AstIdentNode*)target)->entry &&
                    (named(((AstIdentNode*)target)->name, "Array") || named(((AstIdentNode*)target)->name, "Object")))
                mvp_lmd_activate_library(p, n);
        }
        break;
    case AST_NODE_YIELD:
        if (!state->owner->ast || !state->owner->ast->is_generator) mvp_lmd_program_diagnostic(p, n, "yield outside generator");
        break;
    case AST_NODE_AWAIT:
        if ((!state->owner->ast && !p->source_module) ||
                (state->owner->ast && !state->owner->ast->is_async))
            mvp_lmd_program_diagnostic(p, n, "await outside async function or module");
        break;
    case AST_NODE_ARRAY:
        for (AstNode* element = ((AstArrayNode*)n)->item; element; element = element->next)
            if (element->node_type == AST_NODE_NULL) p->array_holes = true;
        break;
    case JS_AST_NODE_TAGGED_TEMPLATE: {
        mvp_lmd_activate_library(p, n); p->property_callbacks = true;
        if (js_ast_has_optional_chain(((JsTaggedTemplateNode*)n)->tag)) p->primitives = true;
        if (!state->facts) {
            if (!p->template_slots) p->template_slots = (uint32_t*)pool_calloc(p->frontend->pool,
                p->frontend->ast_index.count * sizeof(uint32_t));
            if (!p->template_slots) { mvp_lmd_program_diagnostic(p, n, "template cache allocation"); return; }
            p->template_slots[ast_index_find(&p->frontend->ast_index, n)] = ++p->slot_count;
        }
        break;
    }
    case AST_NODE_NULL: case AST_NODE_EXPR_STMT: case AST_NODE_RETURN_STAM: case AST_NODE_RAISE_STAM:
    case AST_NODE_BREAK_STAM: case AST_NODE_CONTINUE_STAM: case AST_NODE_SEQ:
    case AST_NODE_CONDITIONAL_EXPR:
    case JS_AST_NODE_TEMPLATE_LITERAL: case JS_AST_NODE_TEMPLATE_ELEMENT:
    case AST_NODE_MATCH_ARM:
        break;
    default:
        if (n->node_type != JS_AST_NODE_LABELED_STATEMENT)
            mvp_lmd_program_diagnostic(p, n, "syntax outside MVP scope");
    }
    js_ast_visit_children(n, child, &inner);
}

static bool with_scope_boundary(AstNode* node, AstNode* child, NameScope* scope) {
    if (!scope) return false;
    switch (node->node_type) {
    case AST_SCRIPT: return ((AstScript*)node)->global_vars == scope;
    case AST_NODE_BLOCK: return ((AstBlockNode*)node)->vars == scope;
    case AST_NODE_LOOP: return ((AstLoopControlNode*)node)->vars == scope;
    case AST_NODE_FOR_IN_STAM: case AST_NODE_FOR_OF_STAM: return ((JsForOfNode*)node)->vars == scope;
    case AST_NODE_CATCH_CLAUSE: return ((JsCatchNode*)node)->vars == scope;
    case AST_NODE_MATCH_EXPR: return ((JsSwitchNode*)node)->vars == scope;
    case AST_NODE_CLASS: case AST_NODE_CLASS_EXPR: return ((JsClassNode*)node)->expression_scope == scope;
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_ARROW_FUNC: case AST_NODE_METHOD: {
        NameScope* vars = ((AstFuncNode*)node)->vars;
        return vars == scope || (vars && vars->parent == scope && scope->is_function_name_scope);
    }
    case AST_NODE_IF_EXPR: {
        JsIfNode* branch = (JsIfNode*)node;
        return (child == branch->then && branch->consequent_vars == scope) ||
            (child == branch->otherwise && branch->alternate_vars == scope);
    }
    default: return false;
    }
}
bool eval_reference_site(MvpLmdProgram* p, AstNode* node) {
    AstNodeId id = p->eval_references ? ast_index_find(&p->frontend->ast_index, node) : AST_NODE_ID_INVALID;
    return id < p->frontend->ast_index.count && p->eval_references[id];
}
static void plan_eval_environments(MvpLmdProgram* p) {
    bool any = false;
    for (int i = 0; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        if (!f->direct_eval) continue;
        any = true; f->eval_lookup = true;
        for (LmdFunction* outer = f; outer; outer = outer->parent) outer->eval_environment = true;
    }
    if (!any) return;
    if (p->source_module) p->module_eval_slot = p->slot_count++;
    p->bigints = p->symbols = true;
    p->eval_references = (uint8_t*)pool_calloc(p->frontend->pool, p->frontend->ast_index.count);
    if (!p->eval_references) { mvp_lmd_program_diagnostic(p, NULL, "eval reference plan allocation"); return; }
    for (int i = 1; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        // A closure made before eval must later resolve vars introduced in its enclosing call.
        for (LmdFunction* outer = f->parent; outer && outer->id; outer = outer->parent)
            if (outer->direct_eval) f->eval_lookup = f->eval_environment = true;
        if (!f->eval_environment) continue;
        // suspended MIR bodies retain these same live cells in their precise activation roots.
        // eval can observe lexical super even when the source body does not spell it.
        LmdFunction* home = f;
        while (home->ast && home->ast->node_type == AST_NODE_ARROW_FUNC) home = home->parent;
        AstNode* site = home && home->ast ? ast_index_parent(&p->frontend->ast_index, (AstNode*)home->ast) : NULL;
        if (site && site->node_type == AST_NODE_PROPERTY &&
                (((AstPropertyNode*)site)->method || ((AstPropertyNode*)site)->is_getter || ((AstPropertyNode*)site)->is_setter))
            home->object_home = true;
        if (home && (home->home || home->object_home))
            for (LmdFunction* arrow = f; arrow != home; arrow = arrow->parent) arrow->lexical_super = true;
        for (AstNode* outer = (AstNode*)f->ast; outer;
                outer = ast_index_parent(&p->frontend->ast_index, outer)) {
            if (outer->node_type == AST_NODE_CLASS || outer->node_type == AST_NODE_CLASS_EXPR) {
                MvpLmdClass* cls = class_plan(p, (AstClassNode*)outer);
                cls->dynamic = cls->eval_environment = true;
            }
        }
        f->eval_capture = f->parent && f->parent->eval_environment;
        f->owns_captures = true;
        if (f->ast->node_type == AST_NODE_ARROW_FUNC) {
            LmdFunction* owner = f->parent;
            while (owner && owner->ast && owner->ast->node_type == AST_NODE_ARROW_FUNC) owner = owner->parent;
            if (owner) {
                owner->receiver_captured = true;
                if (owner->ast) owner->observes_receiver = true;
                for (LmdFunction* arrow = f; arrow != owner; arrow = arrow->parent) arrow->lexical_receiver = true;
            }
        } else f->receiver_captured = f->observes_receiver = true;
    }
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (!b->owner->eval_environment || b->intrinsic || b->with_lookup || b->module_cell || !b->entry->scope) continue;
        bool global_var = !b->owner->id && !b->entry->is_lexical &&
            b->entry->scope == ((AstScript*)p->frontend->ast_root)->global_vars;
        if (!global_var) capture_binding(p, b->owner, b, b->entry->node);
        b->external = b->assigned = b->observed = b->implicit_write = b->array_observed = true;
        b->kinds = K_ANY; b->dominated = false;
    }
    for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        AstFunctionId owner = p->frontend->ast_index.owner_functions[i];
        LmdFunction* f = owner == AST_FUNCTION_ID_INVALID ? NULL :
            function(p, p->frontend->ast_index.functions[owner].node);
        if (!f) f = (LmdFunction*)p->functions->data[0];
        if (node->node_type == AST_NODE_CALL_EXPR && !((AstCallNode*)node)->optional &&
                ((AstCallNode*)node)->callee->node_type == AST_NODE_IDENT &&
                named(((AstIdentNode*)((AstCallNode*)node)->callee)->name, "eval")) {
            for (AstNode* parent = ast_index_parent(&p->frontend->ast_index, node); parent && parent != (AstNode*)f->ast;
                    parent = ast_index_parent(&p->frontend->ast_index, parent)) {
                if (parent->node_type == AST_NODE_CLASS || parent->node_type == AST_NODE_CLASS_EXPR) {
                    MvpLmdClass* cls = class_plan(p, (AstClassNode*)parent);
                    cls->dynamic = cls->eval_environment = true;
                }
            }
        }
        if (node->node_type == AST_NODE_IDENT) {
            LmdBinding* b = identifier_binding(p, (AstIdentNode*)node);
            if (b && b->class_name && b->captured && b->owner != f &&
                    b->entry->scope != ((AstScript*)p->frontend->ast_root)->global_vars) {
                // static class-name reads become cell captures when eval exposes their record.
                capture_binding(p, f, b, node);
                for (LmdFunction* owner = f; owner && owner != b->owner; owner = owner->parent)
                    if (owner->home) owner->home->dynamic = true;
            }
        }
        if (node->node_type == AST_NODE_IDENT && f->eval_lookup) {
            String* name = ((AstIdentNode*)node)->name;
            p->eval_references[i] = !(name->len && name->chars[0] == '#') &&
                !named(name, "this") && !named(name, "new.target") &&
                !named(name, "super") && !named(name, "import.meta");
        }
    }
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (b->private_name && class_plan(p, (AstClassNode*)b->entry->node)->eval_environment)
            capture_binding(p, b->owner, b, b->entry->node);
    }
}

static void plan_with_bindings(MvpLmdProgram* p) {
    if (!p->with_objects) return;
    AstIndex* index = &p->frontend->ast_index;
    p->with_bindings = (LmdBinding**)pool_calloc(p->frontend->pool, index->count * sizeof(LmdBinding*));
    if (!p->with_bindings) { mvp_lmd_program_diagnostic(p, NULL, "object environment references"); return; }
    for (AstNodeId i = 0; i < index->count; i++) {
        AstNode* node = index->nodes[i];
        if (node->node_type != AST_NODE_IDENT || js_ast_fact_walk_skips_child(ast_index_parent_at(index, i), node)) continue;
        AstIdentNode* id = (AstIdentNode*)node;
        if (named(id->name, "this") || named(id->name, "super") || named(id->name, "new.target")) continue;
        LmdBinding* original = identifier_binding(p, id);
        // private names use their lexical class environment, never an object environment.
        if (original && original->private_name) continue;
        LmdFunction* owner = NULL;
        AstFunctionId function_id = index->owner_functions[i];
        if (function_id < index->function_count) owner = function(p, index->functions[function_id].node);
        if (!owner) owner = (LmdFunction*)p->functions->data[0];
        LmdWithLookup* first = NULL;
        LmdWithLookup** tail = &first;
        AstNode* child = node;
        for (AstNodeId parent_id = index->parent_ids[i]; parent_id != AST_NODE_ID_INVALID;
                parent_id = index->parent_ids[parent_id]) {
            AstNode* parent = index->nodes[parent_id];
            AstNode* descendant = child;
            child = parent;
            if (with_scope_boundary(parent, descendant, id->entry ? id->entry->scope : NULL)) break;
            if (parent->node_type != JS_AST_NODE_WITH_STATEMENT || ((JsWithStatementNode*)parent)->body != descendant) continue;
            LmdWithLookup* lookup = (LmdWithLookup*)pool_calloc(p->frontend->pool, sizeof(LmdWithLookup));
            if (!lookup) { mvp_lmd_program_diagnostic(p, node, "object environment lookup"); return; }
            lookup->object = p->with_objects[parent_id];
            *tail = lookup; tail = &lookup->outer;
            capture_binding(p, owner, lookup->object, node);
        }
        if (!first) continue;
        LmdBinding* view = (LmdBinding*)pool_calloc(p->frontend->pool, sizeof(LmdBinding));
        if (!view) { mvp_lmd_program_diagnostic(p, node, "object environment binding"); return; }
        view->entry = id->entry;
        if (!view->entry) {
            view->entry = (NameEntry*)pool_calloc(p->frontend->pool, sizeof(NameEntry));
            if (!view->entry) { mvp_lmd_program_diagnostic(p, node, "object environment name"); return; }
            view->entry->name = id->name; view->entry->node = node;
        }
        view->owner = owner; view->fallback = original; view->with_lookup = first;
        view->kinds = K_ANY; view->external = view->observed = true;
        view->array = {LMD_ARRAY_UNKNOWN, {0, 0, 2}};
        p->with_bindings[i] = view;
        // a dynamic reference needs the real function value even if every source use is a call.
        if (original) {
            original->observed = true;
            // writes through a view can reach the lexical fallback after arbitrary property effects.
            if (!original->intrinsic) {
                original->external = true; original->kinds = K_ANY;
                original->array = {LMD_ARRAY_UNKNOWN, {0, 0, 2}};
            }
        }
    }
}

LmdFunction* direct_target(MvpLmdProgram* p, AstCallNode* call) {
    if (call->interp_has_spread_args || eval_reference_site(p, call->callee)) return NULL;
    LmdBinding* b = call->callee->node_type == AST_NODE_IDENT
        ? identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
    return b && b->target && !b->target->ast->is_generator && !b->target->ast->is_async && !b->assigned && !b->target->captures && !b->target->lexical_receiver
        ? b->target : NULL;
}
static MvpLmdClass* property_receiver_class(MvpLmdProgram* p, AstNode* node, int depth = 0);

int predicted_method_classes(MvpLmdProgram* p, AstNode* receiver,
        String* name, MvpLmdClass** classes, ShapeEntry** fields) {
    int count = 0;
    auto include = [&](MvpLmdClass* cls) {
        if (!cls || cls->dynamic || count == 4) return;
        for (int i = 0; i < count; i++) if (classes[i] == cls) return;
        ShapeEntry* field = typemap_hash_lookup(&cls->prototype_shape, name->chars, name->len);
        if (!field || field->type->type_id != LMD_TYPE_FUNC || (field->flags & JSPD_IS_ACCESSOR)) return;
        classes[count] = cls; fields[count++] = field;
    };
    include(property_receiver_class(p, receiver));
    LmdBinding* incoming = receiver && receiver->node_type == AST_NODE_IDENT
        ? identifier_binding(p, (AstIdentNode*)receiver) : NULL;
    if (!incoming || !incoming->entry->is_parameter || !incoming->owner || incoming->owner->complex_params)
        return count;
    int parameter = 0;
    AstNode* formal = incoming->owner->ast->params;
    for (; formal; formal = formal->next, parameter++) {
        AstNode* name = js_ast_parameter_binding_identifier(formal);
        if (name && identifier_binding(p, (AstIdentNode*)name) == incoming) break;
    }
    if (!formal) return count;
    // caller provenance predicts guards only; unknown or escaping calls retain the generic miss.
    const AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; count < 4 && i < tree->count; i++) {
        if (tree->nodes[i]->node_type != AST_NODE_CALL_EXPR) continue;
        AstCallNode* call = (AstCallNode*)tree->nodes[i];
        if (direct_target(p, call) != incoming->owner) continue;
        AstNode* argument = call->arguments;
        for (int j = 0; argument && j < parameter; j++) argument = argument->next;
        include(property_receiver_class(p, argument));
    }
    return count;
}
unsigned binary_kind(Operator op, unsigned left, unsigned right, bool bigints) {
    if (op == OPERATOR_AND || op == OPERATOR_OR || op == OPERATOR_JS_NULLISH_COALESCE)
        return left | right;
    // observable conversion of an object can select either primitive arithmetic domain.
    unsigned* operands[] = {&left, &right};
    for (unsigned* operand : operands)
        if (*operand & (K_OBJECT | K_ARRAY | K_MAP | K_TYPED_ARRAY | K_FUNCTION))
            *operand |= K_NUMBER | K_STRING | (bigints ? K_BIGINT : 0);
    if (op == OPERATOR_ADD) return ((left | right) & K_STRING ? K_STRING : 0) |
        ((left & ~(K_STRING | K_BIGINT)) && (right & ~(K_STRING | K_BIGINT)) ? K_NUMBER : 0) |
        (left & right & K_BIGINT);
    if (op == OPERATOR_JS_STRICT_EQ || op == OPERATOR_JS_STRICT_NE || op == OPERATOR_IN || op == OPERATOR_JS_INSTANCEOF) return K_BOOL;
    MirNumericOpPlan plan;
    return em_numeric_op_plan(op, &plan) && plan.is_comparison ? K_BOOL :
        (left == K_BIGINT || right == K_BIGINT) ? K_BIGINT : K_NUMBER | (left & right & K_BIGINT);
}
bool numeric_operands(Operator op, unsigned left, unsigned right, bool inert) {
    constexpr unsigned objects = K_OBJECT | K_ARRAY | K_MAP | K_TYPED_ARRAY | K_FUNCTION;
    if ((left | right) & K_BIGINT) return false;
    if (((left | right) & objects) && !inert) return false;
    // an ordinary object's primitive may be a string even in a callback-free unit.
    if (left & objects) left |= K_STRING;
    if (right & objects) right |= K_STRING;
    if (op == OPERATOR_EQ || op == OPERATOR_NE || op == OPERATOR_JS_STRICT_EQ ||
            op == OPERATOR_JS_STRICT_NE || op == OPERATOR_JS_INSTANCEOF) return false;
    if (op == OPERATOR_ADD) return !((left | right) & K_STRING);
    MirNumericOpPlan plan = {};
    if (em_numeric_op_plan(op, &plan)) return !plan.is_comparison || !((left & right) & K_STRING);
    return op == OPERATOR_JS_EXP || (op >= OPERATOR_JS_BIT_AND && op <= OPERATOR_JS_URSHIFT);
}
static LmdScalarField* scalar_field(MvpLmdProgram* p, AstNode* node);
static AstNode* scalar_field_initializer(MvpLmdProgram* p, AstNode* node);
static unsigned immutable_member_kind(MvpLmdProgram* p, String* name) {
    if (!p->immutable_objects || !name) return K_ANY;
    unsigned result = 0;
    const AstIndex* index = &p->frontend->ast_index;
    for (uint32_t id = 0; id < index->count; id++) {
        AstNode* object = index->nodes[id];
        if (object->node_type != AST_NODE_MAP && object->node_type != AST_NODE_OBJECT_LITERAL) continue;
        unsigned field = K_UNDEFINED;
        for (AstNode* e = ((AstMapNode*)object)->properties; e; e = e->next) {
            AstPropertyNode* prop = (AstPropertyNode*)e;
            String* key = ((AstIdentNode*)prop->key)->name;
            if (key->len == name->len && !memcmp(key->chars, name->chars, name->len))
                field = p->literal_kinds[ast_index_find(index, e)];
        }
        result |= field;
    }
    return result;
}
unsigned kind(MvpLmdProgram* p, AstNode* n, LmdInlineFrame* facts) {
    if (!n) return K_UNDEFINED;
    auto infer = [&]() -> unsigned {
    switch (n->node_type) {
    case JS_AST_NODE_REGEX: return K_OBJECT;
    case AST_NODE_LITERAL: {
        static const unsigned kinds[] = {K_NUMBER, K_STRING, K_BOOL, K_NULL, K_UNDEFINED};
        return ((AstLiteralNode*)n)->is_bigint ? K_BIGINT : kinds[((AstLiteralNode*)n)->literal_type];
    }
    case AST_NODE_IDENT: {
        AstIdentNode* id = (AstIdentNode*)n;
        if (named(id->name, "this") || named(id->name, "super") || named(id->name, "new.target") ||
                eval_reference_site(p, n)) return K_ANY;
        LmdBinding* b = identifier_binding(p, id);
        for (int i = 0; facts && i < facts->count; i++)
            if (facts->bindings[i] == b) return facts->slots[i].kinds;
        if (b && b->reflected_global && !b->fixed_global) return K_ANY;
        if (b && b->intrinsic) return b->kinds;
        if (b) return b->kinds | (!b->dominated && !b->entry->is_lexical &&
            !b->entry->is_parameter && !b->target ? K_UNDEFINED : 0);
        // unresolved names still read live host/global properties; a local
        // alias must not replace their callable or object value with undefined.
        return K_ANY;
    }
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        LmdRegionRead* read = numeric_region_read(p, facts ? facts->region : NULL, n);
        if (read && facts && facts->region == read->region) return read->kind;
        AstFieldNode* member = (AstFieldNode*)n;
        unsigned owner = kind(p, member->object, facts);
        if (!owner) return 0;
        String* spelling = member_spelling(member);
        if ((owner == K_TYPED_ARRAY || owner == K_ARRAY || owner == K_STRING) && named(spelling, "length"))
            return K_NUMBER;
        // element facts do not describe named methods or inherited values at holes.
        unsigned key_kind = member->computed && !spelling ? kind(p, member->property, facts) : 0;
        if ((owner == K_TYPED_ARRAY || owner == K_ARRAY) && member->computed && !spelling && !key_kind) return 0;
        // optional typed keys join named writes; their values need not fit a numeric lane.
        // a closed dense array cannot acquire an "undefined" attribute; match the emitted optional-index path.
        bool optional_index = owner == K_TYPED_ARRAY ||
            (owner == K_ARRAY && !p->property_callbacks && !p->array_named_properties);
        bool indexed = spelling ? mvp_lmd_string_key(spelling) >= 0 :
            member->computed && (key_kind == K_NUMBER || (optional_index &&
                !(key_kind & ~(K_NUMBER | K_UNDEFINED))));
        if (indexed && (owner == K_TYPED_ARRAY ||
                (owner == K_ARRAY && array_facts(p, member->object).lanes == LMD_ARRAY_ITEMS))) {
            LmdArrayFacts array = array_facts(p, member->object);
            LmdRange index = member->computed ? range(p, member->property, true) : LmdRange{};
            bool present = (owner != K_TYPED_ARRAY || spelling || key_kind == K_NUMBER) &&
                index.state == 1 && array.length.state == 1 && index.lower >= 0 && index.upper < array.length.lower;
            if (present) return K_NUMBER;
            if (owner == K_TYPED_ARRAY || !p->property_callbacks) return K_NUMBER | K_UNDEFINED |
                (owner == K_TYPED_ARRAY && key_kind != K_NUMBER && !spelling ? p->typed_named_kinds : 0);
        }
        LmdBinding* b = !member->computed && member->object->node_type == AST_NODE_IDENT
            ? identifier_binding(p, (AstIdentNode*)member->object) : NULL;
        if (b && b->intrinsic == I_MATH && named(spelling, "PI")) return K_NUMBER;
        for (int i = 0; b && facts && i < facts->count; i++) {
            if (facts->bindings[i] != b || !facts->guarded[i]) continue;
            String* name = ((AstIdentNode*)member->property)->name;
            ShapeEntry* field = typemap_hash_lookup(facts->plans[i]->blueprint, name->chars, name->len);
            if (!field) break;
            TypeId tid = field->type->type_id;
            return tid == LMD_TYPE_INT || tid == LMD_TYPE_FLOAT ? K_NUMBER :
                tid == LMD_TYPE_BOOL ? K_BOOL : tid == LMD_TYPE_STRING ? K_STRING :
                tid == LMD_TYPE_NULL ? K_NULL : tid == LMD_TYPE_UNDEFINED ? K_UNDEFINED : K_ANY;
        }
        LmdScalarField* field = scalar_field(p, n);
        if (field) return field->kinds;
        // every successful plain-object read comes from a literal in this closed MVP unit.
        return (owner & K_OBJECT) && !(owner & ~(K_OBJECT | K_NULL | K_UNDEFINED))
            ? immutable_member_kind(p, spelling) : K_ANY;
    }
    case JS_AST_NODE_TEMPLATE_LITERAL: return K_STRING;
    case AST_NODE_ARRAY: return K_ARRAY;
    case AST_NODE_MAP: case AST_NODE_OBJECT_LITERAL: return K_OBJECT;
    case AST_NODE_NEW_EXPR: {
        AstCallNode* call = (AstCallNode*)n;
        LmdBinding* ctor = call->callee->node_type == AST_NODE_IDENT
            ? identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
        return ctor && ctor->intrinsic == I_ARRAY ? K_ARRAY :
            ctor && typed_intrinsic(ctor->intrinsic) >= 0 ? (p->typed_storage ? K_OBJECT : K_TYPED_ARRAY) :
            ctor && ctor->intrinsic == I_MAP ? K_MAP : K_OBJECT | K_ARRAY | K_TYPED_ARRAY | K_FUNCTION;
    }
    case AST_NODE_CALL_EXPR: {
        LmdRegionRead* read = numeric_region_read(p, facts ? facts->region : NULL, n);
        if (read && read->target && facts && facts->region == read->region) return read->target->returns;
        if (math_operation(p, (AstCallNode*)n) >= 0) return K_NUMBER;
        AstNode* callee = ((AstCallNode*)n)->callee;
        LmdBinding* builtin = callee->node_type == AST_NODE_IDENT ? identifier_binding(p, (AstIdentNode*)callee) : NULL;
        if (builtin && builtin->intrinsic == I_ARRAY) return K_ARRAY;
        if (builtin && builtin->intrinsic == I_STRING) return K_STRING;
        if (builtin && builtin->intrinsic == I_SYMBOL) return K_SYMBOL;
        if (builtin && builtin->intrinsic == I_IS_NAN) return K_BOOL;
        if (builtin && (builtin->intrinsic == I_NUMBER || builtin->intrinsic == I_PARSE_INT)) return K_NUMBER;
        if (callee->node_type == AST_NODE_MEMBER_EXPR || callee->node_type == AST_NODE_INDEX_EXPR) {
            AstFieldNode* member = (AstFieldNode*)callee;
            unsigned receiver = kind(p, member->object, facts);
            String* spelling = member_spelling(member);
            if (receiver == K_ARRAY && p->array_method_overrides) return K_ANY;
            if ((receiver == K_STRING || receiver == K_NUMBER || receiver == K_BIGINT) &&
                    p->primitive_method_overrides) return K_ANY;
            if (named(spelling, "fill") && (!receiver || receiver == K_TYPED_ARRAY || receiver == K_ARRAY)) return receiver;
            if (receiver == K_ARRAY && named(spelling, "push")) return K_NUMBER;
            if (receiver == K_ARRAY && (named(spelling, "join") || named(spelling, "toString"))) return K_STRING;
            if (receiver == K_ARRAY && (named(spelling, "map") || named(spelling, "flat"))) return K_ARRAY;
            if (receiver == K_ARRAY && (named(spelling, "some") || named(spelling, "includes"))) return K_BOOL;
            if (receiver == K_STRING && named(spelling, "split")) return K_ARRAY;
            if (receiver == K_STRING && named(spelling, "indexOf")) return K_NUMBER;
            if (receiver == K_STRING && named(spelling, "startsWith")) return K_BOOL;
            if (receiver == K_NUMBER && named(spelling, "toFixed")) return K_STRING;
            if (receiver == K_BIGINT && named(spelling, "toString")) return K_STRING;
            if (receiver == K_STRING && (named(spelling, "substring") || named(spelling, "slice") ||
                    named(spelling, "toUpperCase"))) return K_STRING;
            if (receiver == K_STRING && named(spelling, "charCodeAt")) return K_NUMBER;
            if (receiver == K_STRING && (named(spelling, "charAt") || named(spelling, "repeat"))) return K_STRING;
            LmdBinding* object = member->object->node_type == AST_NODE_IDENT ? identifier_binding(p, (AstIdentNode*)member->object) : NULL;
            if (object && object->intrinsic == I_PERFORMANCE && named(spelling, "now") &&
                    !p->performance_observed && !p->property_callbacks && !p->global_reflection) return K_NUMBER;
            if (object && object->intrinsic == I_STRING && named(spelling, "fromCharCode")) return K_STRING;
            // bottom is not an unknown receiver: closed-call arguments may arrive on the next iteration.
            if (!receiver) return 0;
        }
        LmdFunction* f = direct_target(p, (AstCallNode*)n);
        return f ? f->returns : K_ANY;
    }
    case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_ARROW_FUNC: case AST_NODE_CLASS: case AST_NODE_CLASS_EXPR: return K_FUNCTION;
    case AST_NODE_UNARY: {
        Operator op = ((AstUnaryNode*)n)->op;
        unsigned operand = kind(p, ((AstUnaryNode*)n)->operand, facts);
        if (p->bigints && (operand & (K_OBJECT | K_ARRAY | K_MAP | K_TYPED_ARRAY | K_FUNCTION)))
            operand |= K_BIGINT;
        return op == OPERATOR_NOT || op == OPERATOR_JS_DELETE ? K_BOOL : op == OPERATOR_JS_TYPEOF ? K_STRING :
            op == OPERATOR_JS_VOID ? K_UNDEFINED : op == OPERATOR_POS ? K_NUMBER :
            operand == K_BIGINT ? K_BIGINT : K_NUMBER | (operand & K_BIGINT);
    }
    case AST_NODE_BINARY: {
        AstBinaryNode* b = (AstBinaryNode*)n;
        return binary_kind(b->op, kind(p, b->left, facts), kind(p, b->right, facts), p->bigints);
    }
    case AST_NODE_ASSIGN: {
        AstAssignNode* a = (AstAssignNode*)n;
        unsigned right = kind(p, a->right, facts);
        if (a->op == OPERATOR_ASSIGN) return right;
        if (a->op == OPERATOR_JS_AND_ASSIGN || a->op == OPERATOR_JS_OR_ASSIGN ||
                a->op == OPERATOR_JS_NULLISH_ASSIGN) return kind(p, a->left, facts) | right;
        return binary_kind(compound_operator(a->op), kind(p, a->left, facts), right, p->bigints);
    }
    case AST_NODE_IF_EXPR: case AST_NODE_CONDITIONAL_EXPR:
        return kind(p, ((AstIfNode*)n)->then, facts) | kind(p, ((AstIfNode*)n)->otherwise, facts);
    case AST_NODE_SEQ: {
        AstNode* item = ((AstArrayNode*)n)->item;
        while (item && item->next) item = item->next;
        return kind(p, item, facts);
    }
    default: return K_ANY;
    }
    };
    // unrelated units retain their original scalar kind facts and generated dispatch.
    return (infer() | (js_ast_has_optional_chain(n) ? K_UNDEFINED : 0)) &
        (p->bigints ? K_ANY : K_ANY & ~K_BIGINT) & (p->symbols ? K_ANY : K_ANY & ~K_SYMBOL);
}
LmdArrayFacts array_facts(MvpLmdProgram* p, AstNode* n) {
    if (!n) return {LMD_ARRAY_UNKNOWN, {0, 0, 2}};
    switch (n->node_type) {
    case AST_NODE_IDENT: {
        LmdBinding* b = identifier_binding(p, (AstIdentNode*)n);
        if (!b || b->intrinsic) break;
        if ((!b->array_observed || p->immutable_objects) && b->writes == 1 && b->initializer &&
                b->initializer->node_type == AST_NODE_ARRAY) return array_facts(p, b->initializer);
        LmdArrayFacts result = b->array;
        // aliases are safe only when the entire closed unit excludes property mutation.
        if ((result.lanes & LMD_ARRAY_UNKNOWN) ||
                ((result.lanes & LMD_ARRAY_ITEMS) && !p->immutable_objects)) result = {LMD_ARRAY_UNKNOWN, {0, 0, 2}};
        return result;
    }
    case AST_NODE_ARRAY: {
        AstArrayNode* a = (AstArrayNode*)n;
        LmdRange elements = {};
        for (AstNode* e = a->item; e; e = e->next) {
            AstNode* literal = e->node_type == AST_NODE_UNARY && ((AstUnaryNode*)e)->op == OPERATOR_NEG
                ? ((AstUnaryNode*)e)->operand : e;
            if (literal->node_type != AST_NODE_LITERAL ||
                    ((AstLiteralNode*)literal)->literal_type != AST_LITERAL_NUMBER ||
                    ((AstLiteralNode*)literal)->is_bigint) return {LMD_ARRAY_UNKNOWN, {0, 0, 2}};
            LmdRange r = range(p, e);
            if (r.state != 1 || elements.state == 2) elements = {0, 0, 2};
            else elements = elements.state ? finite_range(fmin(elements.lower, r.lower), fmax(elements.upper, r.upper)) : r;
        }
        return {LMD_ARRAY_ITEMS, finite_range(a->length, a->length), elements};
    }
    case AST_NODE_NEW_EXPR: {
        AstCallNode* call = (AstCallNode*)n;
        LmdBinding* ctor = call->callee->node_type == AST_NODE_IDENT
            ? identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
        if (p->typed_storage || !ctor || ctor->intrinsic < I_INT32_ARRAY || ctor->intrinsic > I_FLOAT64_ARRAY) break;
        LmdRange length = call->arguments ? range(p, call->arguments) : finite_range(0, 0);
        if (length.state == 2) length = finite_range(0, INT53_MAX);
        if (length.state == 1) length = finite_range(fmax(0, length.lower), fmax(0, length.upper));
        return {1u << (ctor->intrinsic - I_INT32_ARRAY), length};
    }
    case AST_NODE_CALL_EXPR: {
        AstCallNode* call = (AstCallNode*)n;
        if (call->callee->node_type == AST_NODE_MEMBER_EXPR) {
            AstFieldNode* member = (AstFieldNode*)call->callee;
            if (!member->computed && named(((AstIdentNode*)member->property)->name, "fill")) {
                LmdArrayFacts result = array_facts(p, member->object);
                if (!(result.lanes & (LMD_ARRAY_ITEMS | LMD_ARRAY_UNKNOWN))) return result;
            }
        }
        LmdFunction* f = direct_target(p, call);
        return f && !(f->array.lanes & LMD_ARRAY_UNKNOWN) ? f->array : LmdArrayFacts{LMD_ARRAY_UNKNOWN, {0, 0, 2}};
    }
    case AST_NODE_ASSIGN:
        if (((AstAssignNode*)n)->op == OPERATOR_ASSIGN) return array_facts(p, ((AstAssignNode*)n)->right);
        break;
    case AST_NODE_CONDITIONAL_EXPR: {
        LmdArrayFacts a = array_facts(p, ((AstIfNode*)n)->then), b = array_facts(p, ((AstIfNode*)n)->otherwise);
        if (!a.lanes) return b;
        if (!b.lanes) return a;
        LmdRange length = !a.length.state || !b.length.state ? LmdRange{} :
            a.length.state == 1 && b.length.state == 1
                ? finite_range(fmin(a.length.lower, b.length.lower), fmax(a.length.upper, b.length.upper)) : LmdRange{0, 0, 2};
        return {a.lanes | b.lanes, length};
    }
    default: break;
    }
    return {LMD_ARRAY_UNKNOWN, {0, 0, 2}};
}
// only proven abrupt paths exclude the implicit undefined return.
bool falls_through(AstNode* n) {
    if (!n) return true;
    if (n->node_type == AST_NODE_RETURN_STAM) return false;
    if (n->node_type == AST_NODE_BLOCK) {
        for (AstNode* s = ((AstBlockNode*)n)->statements; s; s = s->next)
            if (!falls_through(s)) return false;
    } else if (n->node_type == AST_NODE_IF_EXPR) {
        JsIfNode* branch = (JsIfNode*)n;
        return falls_through(branch->then) || falls_through(branch->otherwise);
    }
    return true;
}
static void visit_destructured_assignments(AstNode* node, void (*visit)(AstNode*, void*), void* state) {
    if (node->node_type != AST_NODE_ASSIGN) return;
    AstAssignNode* assignment = (AstAssignNode*)node;
    if (!js_ast_simple_array_pattern(assignment->left) ||
            assignment->right->node_type != AST_NODE_ARRAY) return;
    AstNode* value = ((AstArrayNode*)assignment->right)->item;
    for (AstNode* target = ((AstArrayNode*)assignment->left)->item; target; target = target->next) {
        // reuse ordinary assignment transfer without changing the indexed source AST.
        AstAssignNode element = *assignment;
        element.left = target; element.right = value;
        visit((AstNode*)&element, state);
        if (value) value = value->next;
    }
}
static void union_kinds(LmdTypes* t, unsigned* target, unsigned incoming) {
    if ((*target | incoming) != *target) { *target |= incoming; t->changed = true; }
}
void type_walk(AstNode* n, void* arg) {
    if (!n) return;
    LmdTypes* t = (LmdTypes*)arg;
    visit_destructured_assignments(n, type_walk, arg);
    if (n->node_type == AST_NODE_PROPERTY && t->p->immutable_objects && !t->facts)
        union_kinds(t, &t->p->literal_kinds[ast_index_find(&t->p->frontend->ast_index, n)],
            kind(t->p, ((AstPropertyNode*)n)->value, t->facts));
    if (n->node_type == AST_NODE_FUNC || n->node_type == AST_NODE_FUNC_EXPR ||
            n->node_type == AST_NODE_ARROW_FUNC || n->node_type == AST_NODE_METHOD) {
        LmdFunction* f = function(t->p, n);
        LmdTypes inner = {t->p, false, f};
        union_kinds(&inner, &f->returns, f->ast->body->node_type == AST_NODE_BLOCK
            ? (falls_through(f->ast->body) ? K_UNDEFINED : 0) : kind(t->p, f->ast->body, t->facts));
        union_kinds(&inner, &f->array.lanes, f->ast->body->node_type == AST_NODE_BLOCK
            ? (falls_through(f->ast->body) ? LMD_ARRAY_UNKNOWN : 0) : array_facts(t->p, f->ast->body).lanes);
        js_ast_visit_children(n, type_walk, &inner);
        t->changed |= inner.changed;
        return;
    }
    if (n->node_type == AST_NODE_RETURN_STAM && t->owner) {
        union_kinds(t, &t->owner->returns, kind(t->p, ((AstReturnNode*)n)->value, t->facts));
        union_kinds(t, &t->owner->array.lanes, array_facts(t->p, ((AstReturnNode*)n)->value).lanes);
    }
    if (n->node_type == AST_NODE_CALL_EXPR && !t->facts) {
        AstCallNode* call = (AstCallNode*)n;
        LmdFunction* f = direct_target(t->p, call);
        if (f && f->closed_calls) {
            AstNode* actual = call->arguments;
            for (AstNode* formal = f->ast->params; formal; formal = formal->next) {
                LmdBinding* b = binding(t->p, js_ast_parameter_binding_identifier(formal)->entry);
                unsigned incoming = actual ? kind(t->p, actual, t->facts) : K_UNDEFINED;
                union_kinds(t, &b->kinds, incoming);
                union_kinds(t, &b->array.lanes, array_facts(t->p, actual).lanes);
                if (actual) actual = actual->next;
            }
        }
    }
    AstNode* target = NULL;
    unsigned mask = 0;
    if (n->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        AstDeclaratorNode* d = (AstDeclaratorNode*)n;
        target = d->id;
        if (d->init) mask = kind(t->p, d->init, t->facts);
    } else if (n->node_type == AST_NODE_ASSIGN) {
        AstAssignNode* a = (AstAssignNode*)n;
        target = a->left;
        mask = kind(t->p, n, t->facts);
    } else if (n->node_type == AST_NODE_UNARY &&
            (((AstUnaryNode*)n)->op == OPERATOR_JS_INCREMENT ||
             ((AstUnaryNode*)n)->op == OPERATOR_JS_DECREMENT)) {
        target = ((AstUnaryNode*)n)->operand;
        mask = K_NUMBER;
    }
    if (target && target->node_type == AST_NODE_IDENT) {
        LmdBinding* b = identifier_binding(t->p, (AstIdentNode*)target);
        // bare lexical declarations initialize to undefined, including on every block re-entry.
        // intrinsic constants have no lexical declaration record, even when used as write targets.
        if (b && !b->intrinsic && n->node_type == AST_NODE_VARIABLE_DECLARATOR && b->entry->is_lexical &&
                !((AstDeclaratorNode*)n)->init) mask |= K_UNDEFINED;
        unsigned* destination = b && !t->facts ? &b->kinds : NULL;
        for (int i = 0; t->facts && i < t->facts->count; i++)
            if (t->facts->bindings[i] == b) destination = &t->facts->slots[i].kinds;
        if (destination && b && !b->intrinsic) union_kinds(t, destination, mask);
        if (!t->facts && b && !b->intrinsic) union_kinds(t, &b->array.lanes, array_facts(t->p,
            n->node_type == AST_NODE_VARIABLE_DECLARATOR ? ((AstDeclaratorNode*)n)->init : n).lanes);
    }
    if (target && (target->node_type == AST_NODE_MEMBER_EXPR || target->node_type == AST_NODE_INDEX_EXPR)) {
        LmdScalarField* field = scalar_field(t->p, target);
        if (field) union_kinds(t, &field->kinds, mask);
        if (!t->facts && !t->p->typed_storage) {
            AstFieldNode* member = (AstFieldNode*)target;
            String* spelling = member_spelling(member);
            unsigned key = spelling ? K_STRING : kind(t->p, member->property);
            // bottom keys wait for their solved domain; numeric stores coerce into the existing lane.
            bool named_key = spelling ? mvp_lmd_string_key(spelling, true) == -2 : key && key != K_NUMBER;
            if (named_key && (kind(t->p, member->object) & K_TYPED_ARRAY))
                union_kinds(t, &t->p->typed_named_kinds,
                    n->node_type == AST_NODE_UNARY ? kind(t->p, n, t->facts) : mask);
        }
    }
    if (!t->facts && (n->node_type == AST_NODE_MEMBER_EXPR || n->node_type == AST_NODE_INDEX_EXPR)) {
        AstFieldNode* member = (AstFieldNode*)n;
        AstNode* parent = ast_index_parent(&t->p->frontend->ast_index, n);
        bool direct_call = parent && parent->node_type == AST_NODE_CALL_EXPR && ((AstCallNode*)parent)->callee == n;
        if (!direct_call) {
            // conservatively include observed methods and destructuring targets in the shared write proof.
            unsigned receiver = kind(t->p, member->object);
            String* spelling = member_spelling(member);
            struct { unsigned kind; TypeId type; bool* changed; } owners[] = {
                {K_ARRAY, LMD_TYPE_ARRAY, &t->p->array_method_overrides},
                {K_MAP, LMD_TYPE_MAP, &t->p->map_method_overrides}};
            // primitive values cannot retain own-method writes; prototype reachability is checked by admission.
            for (const auto& owner : owners) if (!*owner.changed && (receiver & owner.kind)) {
                bool overrides = spelling ? mvp_lmd_builtin_method(spelling, owner.type) != 0 :
                    (kind(t->p, member->property) & ~(K_NUMBER | K_BOOL | K_NULL | K_UNDEFINED)) != 0;
                if (overrides) {
                    log_debug("js mvp method proof: type %u invalidated at byte %u", owner.type, n->source_span.start_byte);
                    *owner.changed = t->changed = true;
                }
            }
        }
    }
    js_ast_visit_children(n, type_walk, t);
}

// ranges describe finite JS integer values only; unknown includes fractional and signed-zero values.
LmdRange finite_range(double lower, double upper) {
    return isfinite(lower) && isfinite(upper) && lower >= INT53_MIN && upper <= INT53_MAX
        ? LmdRange{lower, upper, 1} : LmdRange{0, 0, 2};
}
LmdRange range_binary(Operator operation, LmdRange left, LmdRange right) {
    if (!left.state || !right.state) return {};
    if (left.state != 1 || right.state != 1) return {0, 0, 2};
    if (operation == OPERATOR_ADD) return finite_range(left.lower + right.lower, left.upper + right.upper);
    if (operation == OPERATOR_SUB) return finite_range(left.lower - right.upper, left.upper - right.lower);
    if (operation == OPERATOR_MUL) {
        if ((left.lower <= 0 && left.upper >= 0 && right.lower < 0) ||
                (right.lower <= 0 && right.upper >= 0 && left.lower < 0)) return {0, 0, 2};
        double products[] = {left.lower * right.lower, left.lower * right.upper,
            left.upper * right.lower, left.upper * right.upper};
        double lo = products[0], hi = lo;
        for (double product : products) { lo = fmin(lo, product); hi = fmax(hi, product); }
        return finite_range(lo, hi);
    }
    if (operation == OPERATOR_MOD && left.lower >= 0 && right.lower > 0)
        return finite_range(0, fmin(left.upper, right.upper - 1));
    return {0, 0, 2};
}
static LmdBinding* linear_index(MvpLmdProgram* p, AstNode* node, double* offset) {
    *offset = 0;
    if (node && node->node_type == AST_NODE_BINARY) {
        AstBinaryNode* shifted = (AstBinaryNode*)node;
        if ((shifted->op != OPERATOR_ADD && shifted->op != OPERATOR_SUB) ||
                shifted->right->node_type != AST_NODE_LITERAL ||
                ((AstLiteralNode*)shifted->right)->literal_type != AST_LITERAL_NUMBER) return NULL;
        *offset = ((AstLiteralNode*)shifted->right)->value.number_value;
        if (!finite_integer(*offset)) return NULL;
        if (shifted->op == OPERATOR_SUB) *offset = -*offset;
        node = shifted->left;
    }
    return node && node->node_type == AST_NODE_IDENT ? identifier_binding(p, (AstIdentNode*)node) : NULL;
}
LmdRange range(MvpLmdProgram* p, AstNode* n, bool scoped, bool present_only) {
    if (!n) return {0, 0, 2};
    // absence contributes no payload; ordinary arithmetic must still see its unknown/NaN range.
    if (present_only && kind(p, n) == K_UNDEFINED) return {};
    switch (n->node_type) {
    case AST_NODE_MEMBER_EXPR: case AST_NODE_INDEX_EXPR: {
        AstFieldNode* member = (AstFieldNode*)n;
        unsigned owner = kind(p, member->object);
        String* spelling = member_spelling(member);
        if ((owner == K_ARRAY || owner == K_TYPED_ARRAY || owner == K_STRING) && named(spelling, "length")) {
            LmdArrayFacts facts = array_facts(p, member->object);
            return facts.length.state == 1 ? facts.length : finite_range(0, owner == K_TYPED_ARRAY ? INT53_MAX : UINT32_MAX);
        }
        LmdArrayFacts facts = array_facts(p, member->object);
        if (member->computed && facts.lanes && !(facts.lanes & LMD_ARRAY_UNKNOWN)) {
            // kind admission uses this site's bounds; retain the same proof for its integer payload.
            LmdRange index = range(p, member->property, true);
            if (!index.state || !facts.length.state) return {};
            unsigned key = kind(p, member->property);
            if (present_only && owner == K_TYPED_ARRAY && key == (K_NUMBER | K_UNDEFINED) &&
                    !(p->typed_named_kinds & ~(K_NUMBER | K_UNDEFINED)) && !(facts.lanes & ~3u)) {
                // an absent key observes ordinary attributes; join their payload range with indexed storage.
                LmdRange named = p->typed_named_range;
                if (named.state == 2) return named;
                double low = facts.lanes & 1 ? INT32_MIN : 0;
                double high = facts.lanes & 1 ? INT32_MAX : UINT8_MAX;
                return named.state ? finite_range(fmin(low, named.lower), fmax(high, named.upper)) : finite_range(low, high);
            }
            bool numeric_key = owner == K_TYPED_ARRAY ? key == K_NUMBER : !(key & ~(K_NUMBER | K_UNDEFINED));
            if ((present_only && numeric_key) || ((owner != K_TYPED_ARRAY || numeric_key) &&
                    index.state == 1 && facts.length.state == 1 && index.lower >= 0 && index.upper < facts.length.lower)) {
                // a numeric-array parameter may have no integer-content proof; that is unknown, not bottom.
                if (facts.lanes == LMD_ARRAY_ITEMS) return facts.elements.state ? facts.elements : LmdRange{0, 0, 2};
                if (!(facts.lanes & ~3u)) return finite_range(facts.lanes & 1 ? INT32_MIN : 0,
                    facts.lanes & 1 ? INT32_MAX : UINT8_MAX);
            }
        }
        AstNode* value = scalar_field_initializer(p, n);
        return value ? range(p, value) : LmdRange{0, 0, 2};
    }
    case AST_NODE_LITERAL: {
        AstLiteralNode* literal = (AstLiteralNode*)n;
        if (literal->literal_type != AST_LITERAL_NUMBER || literal->is_bigint) break;
        double value = literal->value.number_value;
        if (value != trunc(value) || (value == 0 && signbit(value))) break;
        return finite_range(value, value);
    }
    case AST_NODE_IDENT: {
        LmdBinding* b = identifier_binding(p, (AstIdentNode*)n);
        // a successful const read has passed TDZ even when a closed function reads a module constant.
        bool immutable = b && b->entry && b->entry->is_const && b->writes == 1;
        if (!b || b->intrinsic || ((!immutable && b->external) ||
                !(immutable || b->dominated || b->entry->is_parameter))) return {0, 0, 2};
        LmdRange result = present_only && b->kinds == (K_NUMBER | K_UNDEFINED) ? b->present_range : b->range;
        if (!scoped || result.state != 1 || b->writes != 2) return result;
        AstNode* child = n;
        for (AstNode* parent = ast_index_parent(&p->frontend->ast_index, child); parent;
                child = parent, parent = ast_index_parent(&p->frontend->ast_index, parent)) {
            AstNode* condition = NULL;
            bool negate = false;
            if (parent->node_type == AST_NODE_LOOP) {
                AstLoopControlNode* loop = (AstLoopControlNode*)parent;
                if (loop->form == LOOP_FORM_DO_WHILE || loop->body != child) continue;
                // a nested loop can revisit the read after writing, before this condition is retested.
                if (loop->update != b->update && (!b->update ||
                        enclosing_loop(p, b->update, b->owner, true) != parent ||
                        ast_index_find(&p->frontend->ast_index, n) >=
                        ast_index_find(&p->frontend->ast_index, b->update))) continue;
                condition = loop->cond;
            } else if (parent->node_type == AST_NODE_IF_EXPR) {
                AstIfNode* branch = (AstIfNode*)parent;
                if (child != branch->then && child != branch->otherwise) continue;
                AstIndex* index = &p->frontend->ast_index;
                AstNodeId guard = ast_index_find(index, parent);
                // the counted binding's only two writes must both lie outside this guard.
                if (!b->initializer || !b->update ||
                        ast_index_node_descends(index, ast_index_find(index, b->initializer), guard) ||
                        ast_index_node_descends(index, ast_index_find(index, b->update), guard)) continue;
                condition = branch->cond;
                negate = child == branch->otherwise;
            } else continue;
            if (!condition || condition->node_type != AST_NODE_BINARY) continue;
            AstBinaryNode* cond = (AstBinaryNode*)condition;
            Operator comparison = cond->op;
            if (negate) {
                if (comparison == OPERATOR_LT) comparison = OPERATOR_GE;
                else if (comparison == OPERATOR_LE) comparison = OPERATOR_GT;
                else if (comparison == OPERATOR_GT) comparison = OPERATOR_LE;
                else if (comparison == OPERATOR_GE) comparison = OPERATOR_LT;
                else continue;
            }
            double offset;
            if (linear_index(p, cond->left, &offset) != b ||
                    finite_range(result.lower + offset, result.upper + offset).state != 1) continue;
            LmdRange limit = range(p, cond->right);
            if (limit.state != 1) continue;
            limit = finite_range(limit.lower - offset, limit.upper - offset);
            if (limit.state != 1) continue;
            double lo = result.lower, hi = result.upper;
            if (comparison == OPERATOR_LT || comparison == OPERATOR_LE)
                hi = fmin(hi, limit.upper - (comparison == OPERATOR_LT ? 1 : 0));
            if (comparison == OPERATOR_GT || comparison == OPERATOR_GE)
                lo = fmax(lo, limit.lower + (comparison == OPERATOR_GT ? 1 : 0));
            if (lo <= hi) result = finite_range(lo, hi);
        }
        return result;
    }
    case AST_NODE_CALL_EXPR: {
        AstCallNode* call = (AstCallNode*)n;
        int operation = math_operation(p, call);
        if (operation >= 0 && !strcmp(math_operations[operation].name, "floor") &&
                call->arguments && !call->arguments->next && !call->interp_has_spread_args) {
            AstNode* argument = call->arguments;
            LmdRange value = range(p, argument, scoped);
            if (value.state == 1) return value;
            if (argument->node_type == AST_NODE_BINARY && ((AstBinaryNode*)argument)->op == OPERATOR_DIV) {
                AstBinaryNode* quotient = (AstBinaryNode*)argument;
                LmdRange left = range(p, quotient->left, scoped), right = range(p, quotient->right, scoped);
                // positive division is monotone and cannot produce negative zero.
                if (left.state == 1 && right.state == 1 && left.lower >= 0 && right.lower > 0)
                    return finite_range(floor(left.lower / right.upper), floor(left.upper / right.lower));
            }
        }
        LmdFunction* f = direct_target(p, (AstCallNode*)n);
        // explicit numeric returns do not exclude an implicit undefined return.
        return f && f->returns == K_NUMBER ? f->range : LmdRange{0, 0, 2};
    }
    case AST_NODE_ASSIGN: {
        AstAssignNode* a = (AstAssignNode*)n;
        return a->op == OPERATOR_ASSIGN ? range(p, a->right, scoped, present_only) :
            range_binary(compound_operator(a->op), range(p, a->left, scoped), range(p, a->right, scoped));
    }
    case AST_NODE_BINARY: {
        AstBinaryNode* b = (AstBinaryNode*)n;
        if (b->op >= OPERATOR_JS_BIT_AND && b->op <= OPERATOR_JS_URSHIFT)
            return finite_range(b->op == OPERATOR_JS_URSHIFT ? 0 : INT32_MIN,
                b->op == OPERATOR_JS_URSHIFT ? UINT32_MAX : INT32_MAX);
        return range_binary(b->op, range(p, b->left, scoped), range(p, b->right, scoped));
    }
    case AST_NODE_UNARY: {
        AstUnaryNode* u = (AstUnaryNode*)n;
        LmdRange r = range(p, u->operand, scoped);
        if (u->op == OPERATOR_POS) return r;
        if (u->op == OPERATOR_JS_BIT_NOT) return finite_range(INT32_MIN, INT32_MAX);
        if (u->op == OPERATOR_NEG && r.state == 1 && (r.upper < 0 || r.lower > 0))
            return finite_range(-r.upper, -r.lower);
        if (u->op == OPERATOR_JS_INCREMENT || u->op == OPERATOR_JS_DECREMENT) {
            LmdRange after = range_binary(u->op == OPERATOR_JS_INCREMENT ? OPERATOR_ADD : OPERATOR_SUB, r, {1, 1, 1});
            // postfix consumers see the snapshot; include the write for the binding fixed point too.
            if (!u->prefix && r.state == 1 && after.state == 1)
                return finite_range(fmin(r.lower, after.lower), fmax(r.upper, after.upper));
            return after;
        }
        break;
    }
    default: break;
    }
    return {0, 0, 2};
}
static bool same_binding(MvpLmdProgram* p, AstNode* n, LmdBinding* b) {
    return n && n->node_type == AST_NODE_IDENT && identifier_binding(p, (AstIdentNode*)n) == b;
}
static LmdRange update_delta(MvpLmdProgram* p, LmdBinding* b) {
    AstNode* n = b->update;
    if (!n) return {0, 0, 2};
    if (n->node_type == AST_NODE_UNARY) {
        double step = ((AstUnaryNode*)n)->op == OPERATOR_JS_INCREMENT ? 1 : -1;
        return {step, step, 1};
    }
    AstAssignNode* a = (AstAssignNode*)n;
    Operator operation = a->op == OPERATOR_ASSIGN ? OPERATOR_ASSIGN : compound_operator(a->op);
    AstNode* rhs = a->right;
    if (operation == OPERATOR_ASSIGN && rhs->node_type == AST_NODE_BINARY) {
        AstBinaryNode* binary = (AstBinaryNode*)rhs;
        if (!same_binding(p, binary->left, b)) return {0, 0, 2};
        operation = binary->op; rhs = binary->right;
    }
    LmdRange delta = range(p, rhs);
    if (operation == OPERATOR_SUB && delta.state == 1) return {-delta.upper, -delta.lower, 1};
    return operation == OPERATOR_ADD ? delta : LmdRange{0, 0, 2};
}
static bool loop_linear(MvpLmdProgram* p, AstNode* n) {
    if (!n) return true;
    if (n->node_type == AST_NODE_LOOP || n->node_type == AST_NODE_BREAK_STAM ||
            n->node_type == AST_NODE_CONTINUE_STAM || n->node_type == AST_NODE_FUNC ||
            n->node_type == AST_NODE_FUNC_EXPR || n->node_type == AST_NODE_ARROW_FUNC) return false;
    struct Check { MvpLmdProgram* p; bool ok; } check = {p, true};
    js_ast_visit_children(n, [](AstNode* child, void* opaque) {
        Check* c = (Check*)opaque; c->ok &= loop_linear(c->p, child);
    }, &check);
    return check.ok;
}
AstNode* enclosing_loop(MvpLmdProgram* p, AstNode* node, LmdFunction* owner, bool include_for_of) {
    for (AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
            parent && parent != (AstNode*)owner->ast;
            parent = ast_index_parent(&p->frontend->ast_index, parent))
        if (parent->node_type == AST_NODE_LOOP ||
                (include_for_of && parent->node_type == AST_NODE_FOR_OF_STAM)) return parent;
    return NULL;
}
static bool loop_reset_before(MvpLmdProgram* p, LmdBinding* binding, AstLoopControlNode* loop) {
    if (!binding->initializer) return false;
    AstIndex* index = &p->frontend->ast_index;
    AstNode* declaration = ast_index_parent(index, binding->initializer);
    if (!declaration || declaration->node_type != AST_NODE_VARIABLE_DECLARATOR) return false;
    AstNode* statement = ast_index_parent(index, declaration);
    if (statement == loop->init) return true;
    AstNode* block = ast_index_parent(index, (AstNode*)loop);
    // a direct preceding declaration executes on every entry to the containing block.
    return block && block->node_type == AST_NODE_BLOCK && statement &&
        ast_index_parent(index, statement) == block &&
        ast_index_find(index, statement) < ast_index_find(index, (AstNode*)loop);
}
// a unique additive write in a counted loop has a finite activation-wide bound.
static LmdRange counted_range(MvpLmdProgram* p, LmdBinding* b) {
    if (b->writes != 2 || !b->initializer || !b->update || b->external) return {0, 0, 2};
    AstNode* ancestor = enclosing_loop(p, b->update, b->owner);
    if (!ancestor) return {0, 0, 2};
    AstLoopControlNode* loop = (AstLoopControlNode*)ancestor;
    if (loop->form == LOOP_FORM_DO_WHILE) return {0, 0, 2};
    // condition writes also execute on the final failed test, outside the body trip count.
    AstNode* location = b->update;
    while (location && location != loop->body && location != ancestor)
        location = ast_index_parent(&p->frontend->ast_index, location);
    if (location != loop->body && loop->update != b->update) return {0, 0, 2};
    if (!loop->cond || loop->cond->node_type != AST_NODE_BINARY) return {0, 0, 2};
    AstBinaryNode* cond = (AstBinaryNode*)loop->cond;
    AstNode* index_node = cond->left;
    bool square = index_node && index_node->node_type == AST_NODE_BINARY &&
        ((AstBinaryNode*)index_node)->op == OPERATOR_MUL;
    if (square) {
        AstBinaryNode* product = (AstBinaryNode*)index_node;
        if (product->left->node_type != AST_NODE_IDENT || product->right->node_type != AST_NODE_IDENT ||
                ((AstIdentNode*)product->left)->entry != ((AstIdentNode*)product->right)->entry)
            return {0, 0, 2};
        index_node = product->left;
    }
    double offset;
    LmdBinding* index = linear_index(p, index_node, &offset);
    if (!index || index->writes != 2 || !index->initializer || !index->update || index->external) return {0, 0, 2};
    bool reset = loop_reset_before(p, index, loop) && (b == index || loop_reset_before(p, b, loop));
    if ((!reset && enclosing_loop(p, ancestor, b->owner)) ||
            ((!reset || b != index) && !loop_linear(p, loop->body))) return {0, 0, 2};
    AstNode* write = ast_index_parent(&p->frontend->ast_index, index->update);
    if (loop->update != index->update && (!write || write->node_type != AST_NODE_EXPR_STMT ||
            ast_index_parent(&p->frontend->ast_index, write) != loop->body)) return {0, 0, 2};
    LmdRange initial = range(p, index->initializer), limit = range(p, cond->right);
    LmdRange step = update_delta(p, index), start = range(p, b->initializer), delta = update_delta(p, b);
    if (!square && cond->right->node_type == AST_NODE_IDENT) {
        LmdBinding* bound = identifier_binding(p, (AstIdentNode*)cond->right);
        if (bound && bound != index && !bound->external && bound->writes == 2 && bound->update &&
                loop_reset_before(p, bound, loop) && enclosing_loop(p, bound->update, bound->owner) == ancestor) {
            LmdRange change = update_delta(p, bound);
            // an inward-moving opposite cursor cannot extend the induction variable's trip count.
            if (change.state == 1 &&
                    (((cond->op == OPERATOR_LT || cond->op == OPERATOR_LE) && change.upper <= 0) ||
                     ((cond->op == OPERATOR_GT || cond->op == OPERATOR_GE) && change.lower >= 0)))
                limit = range(p, bound->initializer);
        }
    }
    if (!initial.state || !limit.state || !step.state || !start.state || !delta.state) return {};
    if (initial.state != 1 || limit.state != 1 || step.state != 1 || start.state != 1 || delta.state != 1)
        return {0, 0, 2};
    if (offset) {
        // normalize affine tests only while both the shifted bound and arithmetic remain exact.
        limit = finite_range(limit.lower - offset, limit.upper - offset);
        if (limit.state != 1) return {0, 0, 2};
    }
    if (square) {
        if (step.lower <= 0 || limit.upper < 0 ||
                (cond->op != OPERATOR_LT && cond->op != OPERATOR_LE)) return {0, 0, 2};
        // a loose square-root bound includes JS multiplication rounding and the final update.
        limit = finite_range(0, floor(sqrt(limit.upper)) + 1);
    }
    int64_t distance, stride;
    if (step.lower > 0 && (cond->op == OPERATOR_LT || cond->op == OPERATOR_LE))
        { distance = (int64_t)limit.upper - (int64_t)initial.lower; stride = (int64_t)step.lower; }
    else if (step.upper < 0 && (cond->op == OPERATOR_GT || cond->op == OPERATOR_GE))
        { distance = (int64_t)initial.upper - (int64_t)limit.lower; stride = -(int64_t)step.upper; }
    else return {0, 0, 2};
    // differences fit i64; divide before multiplying so even int53 endpoint proofs stay exact.
    int64_t count = distance < 0 ? 0 : distance / stride + 1;
    int64_t lo = (int64_t)start.lower, hi = (int64_t)start.upper;
    int64_t down = delta.lower < 0 ? -(int64_t)delta.lower : 0;
    int64_t up = delta.upper > 0 ? (int64_t)delta.upper : 0;
    if ((down && count > (lo - INT53_MIN) / down) ||
            (up && count > (INT53_MAX - hi) / up)) return {0, 0, 2};
    LmdRange result = finite_range((double)(lo - count * down), (double)(hi + count * up));
    if (offset) {
        double index_lo = initial.lower + (step.lower < 0 ? count * step.lower : 0);
        double index_hi = initial.upper + (step.upper > 0 ? count * step.upper : 0);
        if (finite_range(index_lo + offset, index_hi + offset).state != 1) return {0, 0, 2};
    }
    return result;
}
// integral inputs and additive steps cannot create a finite fractional value.
bool integer_binding_writes(MvpLmdProgram* p, LmdBinding* binding, bool positive_only, double* lower) {
    // unrelated dynamic source cannot write an unexposed local; direct eval
    // and captured cells retain their complete environment handling.
    if (!binding || binding->owner->eval_environment || !binding->native || binding->external || binding->captured ||
            binding->with_lookup || !binding->owner->id || !binding->initializer || binding->entry->is_parameter ||
            !binding->dominated || (binding->kinds & ~(K_NUMBER | K_UNDEFINED))) return false;
    *lower = INFINITY;
    unsigned writes = 0;
    const AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        AstNode* target = node->node_type == AST_NODE_VARIABLE_DECLARATOR ? ((AstDeclaratorNode*)node)->id :
            node->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)node)->left :
            node->node_type == AST_NODE_UNARY && (((AstUnaryNode*)node)->op == OPERATOR_JS_INCREMENT ||
                ((AstUnaryNode*)node)->op == OPERATOR_JS_DECREMENT) ? ((AstUnaryNode*)node)->operand : NULL;
        if (!target || target->node_type != AST_NODE_IDENT ||
                identifier_binding(p, (AstIdentNode*)target) != binding) continue;
        AstNode* value = node->node_type == AST_NODE_VARIABLE_DECLARATOR ? ((AstDeclaratorNode*)node)->init :
            node->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)node)->right : NULL;
        if (node->node_type == AST_NODE_VARIABLE_DECLARATOR && !value) continue;
        writes++;
        if (node->node_type == AST_NODE_UNARY) {
            if (positive_only && ((AstUnaryNode*)node)->op != OPERATOR_JS_INCREMENT) return false;
            continue;
        }
        LmdRange incoming = range(p, value, false, true);
        if (incoming.state != 1) return false;
        if (node->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)node)->op != OPERATOR_ASSIGN) {
            Operator operation = compound_operator(((AstAssignNode*)node)->op);
            if (positive_only ? operation != OPERATOR_ADD || incoming.lower < 0 :
                    operation != OPERATOR_ADD && operation != OPERATOR_SUB) return false;
        } else *lower = fmin(*lower, incoming.lower);
    }
    // require the complete write inventory, including any forms this proof does not understand.
    return writes == binding->writes && isfinite(*lower);
}
LmdRange ordered_integer_range(MvpLmdProgram* p, LmdBinding* binding, AstBinaryNode* condition) {
    if (condition->left->node_type != AST_NODE_IDENT ||
            identifier_binding(p, (AstIdentNode*)condition->left) != binding ||
            (condition->op != OPERATOR_LT && condition->op != OPERATOR_LE)) return {0, 0, 2};
    LmdRange limit = range(p, condition->right, false, true);
    double lower;
    if (limit.state != 1 || !integer_binding_writes(p, binding, true, &lower)) return {0, 0, 2};
    // the guard excludes undefined/NaN and positive overflow; positive steps preserve the seed's lower bound.
    double upper = limit.upper - (condition->op == OPERATOR_LT ? 1 : 0);
    if (lower > upper) return {0, 0, 2};
    return finite_range(lower, upper);
}
struct LmdRanges { MvpLmdProgram* p; LmdFunction* owner; bool changed; };
static void join_range(LmdRanges* t, LmdRange* into, unsigned* changes, LmdRange incoming) {
    if (!incoming.state || into->state == 2) return;
    if (into->state == 1 && incoming.state == 1)
        incoming = {fmin(into->lower, incoming.lower), fmax(into->upper, incoming.upper), 1};
    if (into->state == incoming.state && into->lower == incoming.lower && into->upper == incoming.upper) return;
    // cyclic growth without a counted-loop proof widens, rather than assuming a benchmark bound.
    if (++*changes > 16) incoming = {0, 0, 2};
    *into = incoming; t->changed = true;
}
static void range_walk(AstNode* n, void* opaque) {
    if (!n) return;
    LmdRanges* t = (LmdRanges*)opaque;
    MvpLmdProgram* p = t->p;
    visit_destructured_assignments(n, range_walk, opaque);
    if (n->node_type == AST_NODE_FUNC || n->node_type == AST_NODE_FUNC_EXPR || n->node_type == AST_NODE_ARROW_FUNC || n->node_type == AST_NODE_METHOD) {
        LmdFunction* f = function(p, n); LmdRanges inner = {p, f, false};
        if (f->ast->body->node_type != AST_NODE_BLOCK)
            join_range(&inner, &f->range, &f->range_changes, range(p, f->ast->body));
        if (f->ast->body->node_type != AST_NODE_BLOCK)
            join_range(&inner, &f->array.length, &f->array_changes, array_facts(p, f->ast->body).length);
        js_ast_visit_children(n, range_walk, &inner); t->changed |= inner.changed; return;
    }
    if (n->node_type == AST_NODE_RETURN_STAM && t->owner) {
        join_range(t, &t->owner->range, &t->owner->range_changes, range(p, ((AstReturnNode*)n)->value));
        join_range(t, &t->owner->array.length, &t->owner->array_changes, array_facts(p, ((AstReturnNode*)n)->value).length);
    }
    if (n->node_type == AST_NODE_CALL_EXPR) {
        AstCallNode* call = (AstCallNode*)n; LmdFunction* f = direct_target(p, call);
        if (f && f->closed_calls) {
            AstNode* actual = call->arguments;
            for (AstNode* formal = f->ast->params; formal; formal = formal->next) {
                LmdBinding* b = binding(p, js_ast_parameter_binding_identifier(formal)->entry);
                join_range(t, &b->range, &b->range_changes, range(p, actual));
                join_range(t, &b->array.length, &b->array_changes, array_facts(p, actual).length);
                if (actual) actual = actual->next;
            }
        }
    }
    AstNode* target = n->node_type == AST_NODE_VARIABLE_DECLARATOR ? ((AstDeclaratorNode*)n)->id :
        n->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)n)->left :
        n->node_type == AST_NODE_UNARY && (((AstUnaryNode*)n)->op == OPERATOR_JS_INCREMENT ||
            ((AstUnaryNode*)n)->op == OPERATOR_JS_DECREMENT) ? ((AstUnaryNode*)n)->operand : NULL;
    if (target && !p->typed_storage && (target->node_type == AST_NODE_MEMBER_EXPR || target->node_type == AST_NODE_INDEX_EXPR)) {
        AstFieldNode* member = (AstFieldNode*)target;
        String* spelling = member_spelling(member);
        unsigned key = spelling ? K_STRING : kind(p, member->property);
        bool named_key = spelling ? mvp_lmd_string_key(spelling, true) == -2 : key && key != K_NUMBER;
        if (named_key && (kind(p, member->object) & K_TYPED_ARRAY)) {
            AstNode* value = n->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)n)->op == OPERATOR_ASSIGN
                ? ((AstAssignNode*)n)->right : n;
            join_range(t, &p->typed_named_range, &p->typed_named_range_changes, range(p, value, false, true));
        }
    }
    if (target && target->node_type == AST_NODE_IDENT) {
        LmdBinding* b = identifier_binding(p, (AstIdentNode*)target);
        if (b && !b->intrinsic) {
            AstNode* value = n->node_type == AST_NODE_VARIABLE_DECLARATOR ? ((AstDeclaratorNode*)n)->init : n;
            LmdRange incoming = b->update == n ? counted_range(p, b) : range(p, value);
            if (b->update == n && incoming.state == 2) incoming = range(p, value);
            join_range(t, &b->range, &b->range_changes, incoming);
            if (b->kinds == (K_NUMBER | K_UNDEFINED))
                join_range(t, &b->present_range, &b->present_range_changes, range(p, value, false, true));
            join_range(t, &b->array.length, &b->array_changes, array_facts(p, value).length);
        }
    }
    js_ast_visit_children(n, range_walk, t);
}


void plan_library_shapes(MvpLmdProgram* p, bool metadata_only) {
    if (metadata_only) {
        mvp_lmd_plan_library_shapes(p, true, false, false); return;
    }
    bool collection_iterator_observed = !pattern_iterators_are_intrinsic(p);
    for (AstNodeId i = 0; !collection_iterator_observed && i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
        AstFieldNode* member = (AstFieldNode*)node;
        String* name = member_spelling(member);
        if (name && !named(name, "next")) continue;
        unsigned key_kind = name ? 0 : kind(p, member->property);
        // zero means facts are not established yet; only a nonempty proven key domain excludes "next".
        if (!name && key_kind && !(key_kind & ~(K_NUMBER | K_BOOL | K_NULL | K_UNDEFINED))) continue;
        AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
        // extraction exposes the next function's family brand; direct next() cannot change its receiver.
        collection_iterator_observed = !parent || parent->node_type != AST_NODE_CALL_EXPR ||
            ((AstCallNode*)parent)->callee != node;
    }
    bool regexp_iterator_observed = p->symbols || p->property_callbacks || p->global_reflection || p->dynamic_source;
    for (AstNodeId i = 0; !regexp_iterator_observed && i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
        AstFieldNode* member = (AstFieldNode*)node;
        String* name = member_spelling(member);
        unsigned key_kind = name ? 0 : kind(p, member->property);
        // only a nonempty proven primitive key domain excludes a computed "matchAll" lookup.
        regexp_iterator_observed = name ? named(name, "matchAll") :
            !key_kind || (key_kind & ~(K_NUMBER | K_BOOL | K_NULL | K_UNDEFINED));
    }
    mvp_lmd_plan_library_shapes(p, false, collection_iterator_observed, regexp_iterator_observed);
}
static void plan_global_bindings(MvpLmdProgram* p) {
    NameScope* scope = ((AstScript*)p->frontend->ast_root)->global_vars;
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (p->dynamic_source && !b->owner->id && b->entry->scope == scope && !b->intrinsic) {
            // interpreted global code can observe/write a lexical cell between any two MIR calls.
            b->external = b->assigned = b->observed = b->array_observed = true;
            b->kinds = K_ANY; b->dominated = false;
        }
        if (!p->source_module && !b->module_cell && !b->owner->id && !b->entry->is_lexical && !b->intrinsic && b->entry->scope == scope) {
            b->source_assigned = b->assigned; b->source_observed = b->observed; b->source_kinds = b->kinds;
            b->reflected_global = b->external = b->assigned = b->observed = b->array_observed = true;
            b->kinds = K_ANY; b->dominated = false;
        }
    }
    LmdBinding* reflected[I_COUNT] = {};
    for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        LmdBinding* original = p->intrinsic_uses[i];
        if (!original || original->intrinsic <= I_INFINITY ||
                (!p->typed_storage && typed_intrinsic(original->intrinsic) >= 0)) continue;
        int intrinsic = original->intrinsic;
        if ((intrinsic >= I_PERFORMANCE && intrinsic <= I_REQUIRE) && !p->host_enabled) continue;
        if ((intrinsic >= I_SET_TIMEOUT && intrinsic <= I_QUEUE_MICROTASK) &&
                !p->host_enabled && !p->dynamic_source) continue;
        if (!reflected[intrinsic]) {
            // only observable global names lose intrinsic specialization; lexical declarations remain separate.
            LmdBinding* b = (LmdBinding*)mem_calloc(1, sizeof(LmdBinding), MEM_CAT_TEMP);
            NameEntry* entry = (NameEntry*)pool_calloc(p->frontend->pool, sizeof(NameEntry));
            if (!b || !entry) { mem_free(b); mvp_lmd_program_diagnostic(p, NULL, "global binding allocation"); return; }
            entry->name = name_pool_create_len(p->frontend->name_pool, intrinsic_names[intrinsic - 1], strlen(intrinsic_names[intrinsic - 1]));
            entry->is_mutable = true;
            b->entry = entry; b->owner = original->owner; b->kinds = K_ANY;
            b->reflected_intrinsic = intrinsic;
            b->reflected_global = b->external = b->assigned = b->observed = b->array_observed = true;
            arraylist_append(p->bindings, b); reflected[intrinsic] = b;
        }
        p->intrinsic_uses[i] = reflected[intrinsic];
    }
}

int admission_pass(void* opaque) {
    MvpLmdProgram* p = (MvpLmdProgram*)opaque;
    // append shared synthetic definitions before sizing node-indexed MVP analysis tables.
    AstNodeId original_count = p->frontend->ast_index.count;
    for (AstNodeId i = 0; i < original_count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        if (node->node_type == JS_AST_NODE_STATIC_BLOCK) {
            if (!js_script_field_initializer_ensure(p->frontend, NULL, (JsStaticBlockNode*)node)) {
                mvp_lmd_program_diagnostic(p, node, "static initializer allocation"); return false;
            }
            continue;
        }
        if (node->node_type != AST_NODE_FIELD) continue;
        AstClassFieldNode* field = (AstClassFieldNode*)node;
        if (field->value && !js_script_field_initializer_ensure(p->frontend, field)) {
            mvp_lmd_program_diagnostic(p, node, "field initializer allocation"); return false;
        }
    }
    p->immutable_objects = true;
    p->literal_kinds = (unsigned*)pool_calloc(p->frontend->pool,
        p->frontend->ast_index.count * sizeof(unsigned));
    if (!p->literal_kinds) { mvp_lmd_program_diagnostic(p, NULL, "literal kind allocation"); return false; }
    p->functions = arraylist_new(8); p->bindings = arraylist_new(16); p->classes = arraylist_new(4);
    if (!p->functions || !p->bindings || !p->classes) {
        mvp_lmd_program_diagnostic(p, NULL, "admission allocation"); return false;
    }
    LmdFunction* main = (LmdFunction*)mem_calloc(1, sizeof(LmdFunction), MEM_CAT_TEMP);
    str_copy(main->name, sizeof(main->name), "mvp_lmd_program", 15);
    arraylist_append(p->functions, main);
    p->intrinsic_uses = (LmdBinding**)mem_calloc(p->frontend->ast_index.count,
        sizeof(LmdBinding*), MEM_CAT_TEMP);
    for (int i = 0; i < I_COUNT - 1; i++) {
        p->intrinsics[i].owner = main; p->intrinsics[i].intrinsic = (uint8_t)i + 1;
        p->intrinsics[i].kinds = i >= 3 ? K_OBJECT : i ? K_NUMBER : K_UNDEFINED;
        if (i + 1 == I_REQUIRE || i + 1 == I_DATE || i + 1 == I_REGEXP || i + 1 == I_SYMBOL || i + 1 == I_PROXY) p->intrinsics[i].kinds = K_FUNCTION;
    }
    if (!mvp_lmd_plan_roots(p)) return false;
    if (p->module_realm || p->realm_program) {
        // module graphs share one complete supported realm; later imports cannot replace intrinsic identities.
        mvp_lmd_admit_shared_realm(p, p->frontend->ast_root);
    }
    LmdWalk gather = {p, main, NULL, false}; walk(p->frontend->ast_root, &gather);
    gather.facts = true; walk(p->frontend->ast_root, &gather);
    if (p->execution_owner && p->execution_owner->host_runtime &&
            p->promises && !p->global_reflection) {
        // native promise continuations obtain their constructors from the shared realm.
        mvp_lmd_admit_shared_realm(p, p->frontend->ast_root);
    }
    if (p->source_module) {
        for (int index = 0; index < p->source_module->exports->length; index++) {
            auto* exported = (JsSourceModuleExport*)p->source_module->exports->data[index];
            if (exported->local != &p->source_module->default_entry) continue;
            LmdBinding* cell = (LmdBinding*)mem_calloc(1, sizeof(LmdBinding), MEM_CAT_TEMP);
            if (!cell) { mvp_lmd_program_diagnostic(p, NULL, "default export cell allocation"); return false; }
            cell->entry = exported->local; cell->owner = main; cell->slot = p->module_slot_count++;
            cell->module_cell = cell->external = cell->assigned = cell->observed = true;
            cell->kinds = K_ANY;
            arraylist_append(p->bindings, cell); break;
        }
    }
    plan_eval_environments(p);
    if (p->suspended_constructor_observed && (p->async_generators || p->async_functions || p->generator_functions)) {
        p->dynamic_source = p->global_receiver = p->global_reflection = p->receiver_abi = p->property_callbacks = true;
    }
    mvp_lmd_plan_dynamic_features(p);
    plan_with_bindings(p);
    if (p->property_callbacks) p->array_method_overrides = p->map_method_overrides = p->primitive_method_overrides = true;
    if (p->global_receiver && !p->global_reflection) for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        if (node->node_type != AST_NODE_CALL_EXPR) continue;
        AstCallNode* call = (AstCallNode*)node;
        LmdFunction* target = direct_target(p, call);
        if (!target && (call->callee->node_type == AST_NODE_FUNC_EXPR || call->callee->node_type == AST_NODE_ARROW_FUNC))
            target = function(p, call->callee);
        if (target && target->observes_receiver && !target->home && !target->ast->has_use_strict_directive &&
                !(target->ast->vars && target->ast->vars->strict)) p->global_reflection = true;
        if (call->callee->node_type == AST_NODE_MEMBER_EXPR) {
            String* name = member_spelling((AstFieldNode*)call->callee);
            // forwarding can bind an existing sloppy receiver to the global object through aliases.
            if (named(name, "call") || named(name, "apply") || named(name, "bind")) p->global_reflection = true;
        }
    }
    mvp_lmd_plan_runtime_slots(p);
    if (p->library_runtime) plan_library_shapes(p);
    // The private recursive declaration lives only in this compiler unit.
    if (p->global_reflection && !p->numeric_recursion) plan_global_bindings(p);
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i]; b->seed_kinds = b->kinds;
    }
    return !p->diagnostic[0];
}
void reset_representation_facts(MvpLmdProgram* p) {
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        b->kinds = b->seed_kinds; b->range = {}; b->range_changes = 0;
        b->present_range = {}; b->present_range_changes = 0;
    }
    for (int i = 0; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        f->returns = 0; f->range = {}; f->range_changes = 0;
    }
}
static bool block_initializer_dominates(MvpLmdProgram* p, LmdBinding* b) {
    if (!b->initializer || b->external || b->captured || b->implicit_write ||
            b->entry->is_parameter || b->entry->is_lexical || !b->owner->ast ||
            b->owner->eval_environment || b->owner->ast->is_generator || b->owner->ast->is_async)
        return false;
    AstIndex* index = &p->frontend->ast_index;
    AstNode* declarator = ast_index_parent(index, b->initializer);
    AstNode* declaration = ast_index_parent(index, declarator);
    AstNode* block = ast_index_parent(index, declaration);
    if (!declarator || declarator->node_type != AST_NODE_VARIABLE_DECLARATOR ||
            !declaration || declaration->node_type != AST_NODE_VAR_STAM ||
            !block || block->node_type != AST_NODE_BLOCK) return false;
    AstNodeId block_id = ast_index_find(index, block);
    AstNodeId declaration_id = ast_index_find(index, declaration);
    AstNodeId after = ast_index_subtree_end(index, declaration_id);
    uint32_t count = 0;
    const AstNodeId* uses = ast_index_binding_uses(index,
        ast_index_find_binding_entry(index, b->entry), &count);
    if (!count) return false;
    // D8.2.4: reuse the shared binding-use index. Every observation must follow
    // this complete statement in the same block activation, including loop reentry.
    for (uint32_t i = 0; i < count; i++) {
        AstNodeId id = uses[i];
        if (index->nodes[id] == declarator || index->nodes[id] == ((AstDeclaratorNode*)declarator)->id) continue;
        if (id < after || !ast_index_node_descends(index, id, block_id) ||
                index->owner_functions[id] != index->owner_functions[declaration_id]) return false;
    }
    return true;
}
int representation_pass(void* opaque) {
    MvpLmdProgram* p = (MvpLmdProgram*)opaque;
    p->typed_named_kinds = K_UNDEFINED;
    p->typed_named_range = {}; p->typed_named_range_changes = 0;
    for (int i = 0; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        f->array = {}; f->array_changes = 0;
    }
    // only stable declarations used exclusively as direct callees have a closed incoming domain.
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        bool initialized_function = !b->external && b->dominated && b->writes == 1 && b->initializer &&
            (b->initializer->node_type == AST_NODE_FUNC_EXPR || b->initializer->node_type == AST_NODE_ARROW_FUNC);
        if (initialized_function) {
            AstFuncNode* initialized = (AstFuncNode*)b->initializer;
            // named expressions require the boxed entry's self identity for their name scope.
            if (initialized->vars && initialized->vars->parent && initialized->vars->parent->is_function_name_scope)
                initialized_function = false;
        }
        if (initialized_function) b->target = function(p, b->initializer);
        if (b->target && !b->target->eval_environment && !b->target->arguments_binding && !b->target->ast->is_generator && !b->target->ast->is_async && !b->target->complex_params && !b->target->observes_receiver && !b->target->captures && !b->target->lexical_receiver &&
                !b->target->owns_captures && !b->assigned && (!b->observed || b->closed_global) && b->entry->node &&
                (b->entry->node->node_type == AST_NODE_FUNC || initialized_function) && !b->entry->is_annex_b_companion)
            b->target->closed_calls = true;
    }
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        // Closed calls constrain incoming arguments, not later iterator/pattern writes.
        if (b->entry->is_parameter && b->owner->closed_calls && !b->implicit_write) b->kinds = 0;
        b->array = {};
        b->array_changes = 0;
        if (b->implicit_write) { b->range.state = 2; b->array.length.state = 2; }
        if (b->implicit_write || (b->entry->is_parameter && !b->owner->closed_calls)) b->array.lanes = LMD_ARRAY_UNKNOWN;
    }
    // refine kinds once with solved extents; unknown bounds keep number-or-undefined.
    for (int pass = 0; pass < 2; pass++) {
        if (pass) {
            p->typed_named_kinds = K_UNDEFINED;
            memset(p->literal_kinds, 0, p->frontend->ast_index.count * sizeof(unsigned));
            for (int i = 0; i < p->bindings->length; i++) {
                LmdBinding* b = (LmdBinding*)p->bindings->data[i];
                b->kinds = b->entry->is_parameter && b->owner->closed_calls && !b->implicit_write ? 0 : b->seed_kinds;
            }
            for (int i = 0; i < p->functions->length; i++)
                ((LmdFunction*)p->functions->data[i])->returns = 0;
        }
        LmdTypes types = {p, true};
        while (types.changed) { types.changed = false; type_walk(p->frontend->ast_root, &types); }
        // unresolved recursive domains remain generic; propagate that widening before selecting ABIs.
        for (int i = 0; i < p->functions->length; i++) {
            LmdFunction* f = (LmdFunction*)p->functions->data[i];
            if (!f->returns) { f->returns = K_ANY; types.changed = true; }
            if (!f->array.lanes) { f->array.lanes = LMD_ARRAY_UNKNOWN; types.changed = true; }
        }
        for (int i = 0; i < p->bindings->length; i++) {
            LmdBinding* b = (LmdBinding*)p->bindings->data[i];
            if (!b->kinds) { b->kinds = K_ANY; types.changed = true; }
            if (!b->array.lanes) { b->array.lanes = LMD_ARRAY_UNKNOWN; types.changed = true; }
        }
        while (types.changed) { types.changed = false; type_walk(p->frontend->ast_root, &types); }
        if (pass) break;
        LmdRanges ranges = {p, NULL, true};
        while (ranges.changed) { ranges.changed = false; range_walk(p->frontend->ast_root, &ranges); }
        // unresolved cycles cannot establish integer admission; propagate widening before choosing carriers.
        for (int i = 0; i < p->bindings->length; i++) {
            LmdBinding* b = (LmdBinding*)p->bindings->data[i];
            if (!b->range.state) { b->range.state = 2; ranges.changed = true; }
            if (b->kinds == (K_NUMBER | K_UNDEFINED) && !b->present_range.state)
                { b->present_range.state = 2; ranges.changed = true; }
            if (!b->array.length.state) { b->array.length.state = 2; ranges.changed = true; }
        }
        for (int i = 0; i < p->functions->length; i++) {
            LmdFunction* f = (LmdFunction*)p->functions->data[i];
            if (!f->range.state) { f->range.state = 2; ranges.changed = true; }
            if (!f->array.length.state) { f->array.length.state = 2; ranges.changed = true; }
        }
        while (ranges.changed) { ranges.changed = false; range_walk(p->frontend->ast_root, &ranges); }
    }
    bool typed_aggregates = false;
    if (p->typed_explicit && !p->typed_storage) for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        AstNode* value = NULL;
        if (node->node_type == AST_NODE_PROPERTY) value = ((AstPropertyNode*)node)->value;
        else if (node->node_type == AST_NODE_FIELD) value = ((AstClassFieldNode*)node)->value;
        else if (node->node_type == AST_NODE_ASSIGN) {
            AstNode* target = ((AstAssignNode*)node)->left;
            if ((target->node_type == AST_NODE_MEMBER_EXPR || target->node_type == AST_NODE_INDEX_EXPR) &&
                    kind(p, ((AstFieldNode*)target)->object) != K_TYPED_ARRAY)
                value = ((AstAssignNode*)node)->right;
        } else if (node->node_type == AST_NODE_ARRAY) {
            for (AstNode* item = ((AstArrayNode*)node)->item; item; item = item->next)
                if (kind(p, item) & K_TYPED_ARRAY) { typed_aggregates = true; break; }
        }
        if (value && (kind(p, value) & K_TYPED_ARRAY)) typed_aggregates = true;
    }
    auto observes_typed = [&](AstNode* value) {
        unsigned possible = kind(p, value);
        if (!(possible & (K_TYPED_ARRAY | (typed_aggregates ? K_ARRAY | K_OBJECT | K_MAP | K_FUNCTION : 0)))) return false;
        AstNode* path[48];
        // string-unit results are primitive too; only actual index admission needs the numeric-only proof.
        return !primitive_property_key(p, value, path);
    };
    if (p->typed_explicit && !p->typed_storage) for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
        AstNode* node = p->frontend->ast_index.nodes[i];
        if (node->node_type == AST_NODE_IDENT) {
            LmdBinding* binding = identifier_binding(p, (AstIdentNode*)node);
            if (!binding || binding->intrinsic != I_JSON) continue;
            AstNode* use = ast_index_parent(&p->frontend->ast_index, node);
            // stringify recursively observes stored views; an escaped namespace can expose it later.
            if (use && (use->node_type == AST_NODE_MEMBER_EXPR || use->node_type == AST_NODE_INDEX_EXPR) &&
                    ((AstFieldNode*)use)->object == node && named(member_spelling((AstFieldNode*)use), "parse")) continue;
        } else if (node->node_type == AST_NODE_NEW_EXPR || node->node_type == AST_NODE_CALL_EXPR) {
            AstCallNode* call = (AstCallNode*)node;
            LmdBinding* ctor = call->callee->node_type == AST_NODE_IDENT
                ? identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
            if (node->node_type == AST_NODE_NEW_EXPR && ctor && typed_intrinsic(ctor->intrinsic) >= 0) {
                if (!p->property_callbacks && !p->array_method_overrides &&
                        (!call->arguments || kind(p, call->arguments) == K_NUMBER)) continue;
            } else {
                // source callees share the solver; native and escaped calls can observe the physical view.
                if (direct_target(p, call)) continue;
                bool typed_argument = false;
                for (AstNode* argument = call->arguments; argument; argument = argument->next)
                    typed_argument |= observes_typed(argument);
                if (typed_aggregates && (call->callee->node_type == AST_NODE_MEMBER_EXPR ||
                        call->callee->node_type == AST_NODE_INDEX_EXPR)) {
                    AstFieldNode* method = (AstFieldNode*)call->callee;
                    String* spelling = member_spelling(method);
                    bool native_sequence = spelling && (mvp_lmd_builtin_method(spelling, LMD_TYPE_ARRAY) ||
                        mvp_lmd_builtin_method(spelling, LMD_TYPE_STRING) || named(spelling, "toLocaleString"));
                    // the fill member check below validates the raw numeric lane separately.
                    bool raw_fill = kind(p, method->object) == K_TYPED_ARRAY && named(spelling, "fill");
                    if (native_sequence && !raw_fill) typed_argument |= observes_typed(method->object);
                }
                if (!typed_argument) continue;
            }
        } else if (node->node_type == AST_NODE_BINARY || node->node_type == AST_NODE_UNARY ||
                (node->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)node)->op != OPERATOR_ASSIGN)) {
            AstNode* left = NULL; AstNode* right = NULL;
            Operator op;
            if (node->node_type == AST_NODE_BINARY) {
                AstBinaryNode* binary = (AstBinaryNode*)node;
                op = binary->op; left = binary->left; right = binary->right;
            } else if (node->node_type == AST_NODE_UNARY) {
                AstUnaryNode* unary = (AstUnaryNode*)node;
                op = unary->op; left = unary->operand;
                if (op == OPERATOR_NOT || op == OPERATOR_JS_TYPEOF || op == OPERATOR_JS_VOID || op == OPERATOR_JS_DELETE) continue;
            } else {
                AstAssignNode* assignment = (AstAssignNode*)node;
                if (assignment->op == OPERATOR_JS_AND_ASSIGN || assignment->op == OPERATOR_JS_OR_ASSIGN ||
                        assignment->op == OPERATOR_JS_NULLISH_ASSIGN) continue;
                op = compound_operator(assignment->op); left = assignment->left; right = assignment->right;
            }
            if (op == OPERATOR_JS_STRICT_EQ || op == OPERATOR_JS_STRICT_NE || op == OPERATOR_AND ||
                    op == OPERATOR_OR || op == OPERATOR_JS_NULLISH_COALESCE) continue;
            // coercion and reflective operators require the complete typed prototype and integer-index protocol.
            if (!observes_typed(left) && !observes_typed(right)) continue;
        } else if (node->node_type == JS_AST_NODE_TEMPLATE_LITERAL) {
            // interpolation performs ToString too; tagged substitutions can escape to native callees.
            bool typed_value = false;
            for (AstNode* value = ((JsTemplateLiteralNode*)node)->expressions; value; value = value->next)
                typed_value |= observes_typed(value);
            if (!typed_value) continue;
        } else if (node->node_type == AST_NODE_FOR_IN_STAM || node->node_type == AST_NODE_FOR_OF_STAM) {
            if (!(kind(p, ((JsForOfNode*)node)->right) & K_TYPED_ARRAY)) continue;
        } else if (node->node_type == AST_NODE_SPREAD) {
            if (!(kind(p, ((AstSpreadNode*)node)->argument) & K_TYPED_ARRAY)) continue;
        } else if (node->node_type == JS_AST_NODE_TEMPLATE_LITERAL) {
            bool observed = false;
            for (AstNode* value = ((JsTemplateLiteralNode*)node)->expressions; value; value = value->next)
                observed |= observes_typed(value);
            if (!observed) continue;
        } else if (node->node_type == AST_NODE_VARIABLE_DECLARATOR || node->node_type == AST_NODE_ASSIGN) {
            AstNode* pattern = node->node_type == AST_NODE_VARIABLE_DECLARATOR ?
                ((AstDeclaratorNode*)node)->id : ((AstAssignNode*)node)->left;
            AstNode* source = node->node_type == AST_NODE_VARIABLE_DECLARATOR ?
                ((AstDeclaratorNode*)node)->init : ((AstAssignNode*)node)->right;
            bool numeric_store = pattern && (pattern->node_type == AST_NODE_MEMBER_EXPR || pattern->node_type == AST_NODE_INDEX_EXPR) &&
                (kind(p, ((AstFieldNode*)pattern)->object) & K_TYPED_ARRAY) && observes_typed(source);
            if (!numeric_store && (!pattern || (pattern->node_type != AST_NODE_MAP_PATTERN &&
                    pattern->node_type != AST_NODE_ARRAY_PATTERN && pattern->node_type != AST_NODE_ARRAY) ||
                    !(kind(p, source) & K_TYPED_ARRAY))) continue;
        } else if (node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR) {
            AstFieldNode* field = (AstFieldNode*)node;
            unsigned owner = kind(p, field->object);
            String* spelling = member_spelling(field);
            AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
            bool method_call = parent && parent->node_type == AST_NODE_CALL_EXPR &&
                ((AstCallNode*)parent)->callee == node;
            LmdBinding* receiver = field->object->node_type == AST_NODE_IDENT
                ? identifier_binding(p, (AstIdentNode*)field->object) : NULL;
            bool reflection = receiver && receiver->intrinsic == I_OBJECT &&
                (named(spelling, "keys") || named(spelling, "values") || named(spelling, "entries") || named(spelling, "hasOwn"));
            if (reflection) {
                // an escaped projection can later receive any typed view; direct calls use solved argument kinds.
                if (method_call && !(kind(p, ((AstCallNode*)parent)->arguments) & K_TYPED_ARRAY)) continue;
            } else if (owner && !(owner & K_TYPED_ARRAY)) {
                continue; // a proven ordinary Array/String member does not expose a typed view.
            } else if (parent && parent->node_type == AST_NODE_UNARY &&
                    ((AstUnaryNode*)parent)->op == OPERATOR_JS_DELETE) {
                // raw attribute fallback does not implement integer-indexed Delete.
            } else if (!spelling) {
                unsigned key = kind(p, field->property);
                if (field->computed && !method_call && key && !(key & ~(K_NUMBER | K_UNDEFINED))) continue;
                AstNode* path[48];
                if (field->computed && !method_call && !p->property_callbacks && !p->array_method_overrides &&
                        primitive_property_key(p, field->property, path, 0, K_NUMBER | K_UNDEFINED)) continue;
            } else if (named(spelling, "fill")) {
                AstCallNode* call = method_call ? (AstCallNode*)parent : NULL;
                bool raw_fill = owner == K_TYPED_ARRAY && call && !call->interp_has_spread_args;
                for (AstNode* argument = call ? call->arguments : NULL; raw_fill && argument; argument = argument->next) {
                    unsigned value = kind(p, argument);
                    raw_fill = value && !(value & ~(K_NUMBER | K_UNDEFINED));
                }
                // the existing fill lane preserves conversion order for primitive numeric arguments.
                if (raw_fill) continue;
            } else {
                // all other names may expose inherited methods or readonly intrinsic properties.
                int64_t key = mvp_lmd_string_key(spelling, true);
                if (key >= -1 || key == -3) continue;
                if (owner != K_TYPED_ARRAY && !named(spelling, "BYTES_PER_ELEMENT") && !named(spelling, "constructor") &&
                        !js_builtin_catalog_find(JS_BUILTIN_OWNER_TYPED_ARRAY_PROTOTYPE_METHOD, spelling->chars, spelling->len) &&
                        !js_builtin_catalog_find(JS_BUILTIN_OWNER_TYPED_ARRAY_STUB_METHOD, spelling->chars, spelling->len) &&
                        !js_builtin_catalog_find(JS_BUILTIN_OWNER_TYPED_ARRAY_ACCESSOR, spelling->chars, spelling->len) &&
                        !js_builtin_catalog_find(JS_BUILTIN_OWNER_OBJECT_PROTOTYPE_METHOD, spelling->chars, spelling->len))
                    continue; // unrelated host and user names use the raw carrier's ordinary attribute face.
            }
        } else continue;
        // observable views and unresolved domains retain full storage; numeric loops retain raw lanes.
        // promotion is monotone, so replay the existing solver once before choosing ABIs.
        p->typed_storage = true;
        mvp_lmd_plan_typed_storage(p);
        plan_library_shapes(p);
        if (p->diagnostic[0]) return false;
        reset_representation_facts(p);
        return representation_pass(p);
    }
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (!b->kinds) b->kinds = K_ANY;
        if (!b->dominated && (b->kinds == K_NUMBER || b->kinds == K_BOOL ||
                b->kinds == (K_NUMBER | K_UNDEFINED)))
            b->dominated = block_initializer_dominates(p, b);
        b->native = !b->external && (b->kinds == K_NUMBER || b->kinds == K_BOOL ||
            (!b->entry->is_parameter && b->kinds == (K_NUMBER | K_UNDEFINED))) &&
            (b->entry->is_parameter ? b->owner->closed_calls : b->initializer && b->dominated);
        b->integer = b->native && (b->kinds == K_NUMBER ? b->range.state == 1 :
            b->kinds == (K_NUMBER | K_UNDEFINED) && b->present_range.state == 1);
    }
    for (int i = 1; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        f->direct_args = f->closed_calls && !f->reflected_entry && ast_linked_node_count(f->ast->params) + 2 <= LAMBDA_MAX_FUNCTION_ARGS;
        f->native = f->direct_args && (f->returns == K_NUMBER || f->returns == K_BOOL);
        f->integer = f->native && f->returns == K_NUMBER && f->range.state == 1;
    }
    // keep closed native numeric regions coherent instead of converting invariant operands in a float loop.
    for (int i = 1; i < p->functions->length; i++) {
        LmdFunction* f = (LmdFunction*)p->functions->data[i];
        if (!f->native) continue;
        bool integral = f->returns != K_NUMBER || f->integer;
        bool array_region = false;
        for (int j = 0; j < p->bindings->length; j++) {
            LmdBinding* b = (LmdBinding*)p->bindings->data[j];
            if (b->owner == f && b->native && b->kinds == K_NUMBER) integral &= b->integer;
            if (b->owner == f && (b->kinds == K_ARRAY || b->kinds == K_TYPED_ARRAY)) array_region = true;
        }
        // array indices retain their proven integer carrier beside floating accumulators.
        f->integer_region = integral || array_region;
        if (!f->integer_region) for (int j = 0; j < p->bindings->length; j++) {
            LmdBinding* b = (LmdBinding*)p->bindings->data[j];
            if (b->owner == f) b->integer = false;
        }
    }
    return true;
}
void plan_objects(AstNode* node, void* opaque) {
    MvpLmdProgram* p = (MvpLmdProgram*)opaque;
    // only ordinary function nodes can provide a constructor template.
    LmdFunction* constructor = p->function_construction &&
        (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR) ? function(p, node) : NULL;
    if (constructor && !constructor->home && !constructor->object_home &&
            !constructor->complex_params && !constructor->owns_captures && !constructor->eval_environment &&
            !constructor->ast->is_generator && !constructor->ast->is_async &&
            constructor->ast->body->node_type == AST_NODE_BLOCK &&
            constructor_layout_reusable(p, constructor->ast->body)) {
        AstNode* first = ((AstBlockNode*)constructor->ast->body)->statements;
        int count = ast_linked_node_count(first);
        bool exact = count > 0 && count <= 4 &&
            !js_ast_definition_facts(constructor->ast).has_duplicate_param_names;
        for (AstNode* n = first; exact && n; n = n->next) {
            AstAssignNode* assign = (AstAssignNode*)((AstExprStmtNode*)n)->expression;
            AstNode* seed = assign->right;
            LmdBinding* parameter = seed->node_type == AST_NODE_IDENT
                ? identifier_binding(p, (AstIdentNode*)seed) : NULL;
            exact = !named(member_spelling((AstFieldNode*)assign->left), "__proto__") &&
                ((seed->node_type == AST_NODE_LITERAL && (kind(p, seed) &
                    (K_NULL | K_UNDEFINED | K_BOOL | K_NUMBER | K_STRING))) ||
                    (parameter && parameter->owner == constructor && parameter->entry->is_parameter));
        }
        if (exact) {
            Pool* pool = p->frontend->pool;
            TypeMap* shape = (TypeMap*)alloc_type(pool, LMD_TYPE_MAP, sizeof(TypeMap));
            LmdObjectPlan* plan = (LmdObjectPlan*)pool_calloc(pool, sizeof(LmdObjectPlan));
            if (!shape || !plan) { mvp_lmd_program_diagnostic(p, node, "source constructor layout allocation"); return; }
            *plan = {node, shape, shape}; shape->type_index = -1;
            shape->is_nominal = true; shape->is_shared_constructor_shape = true;
            int index = 0;
            for (AstNode* n = first; exact && n; n = n->next) {
                AstAssignNode* assign = (AstAssignNode*)((AstExprStmtNode*)n)->expression;
                String* key = member_spelling((AstFieldNode*)assign->left);
                exact = key && !typemap_shape_lookup_last(shape, key->chars, key->len) &&
                    mvp_lmd_plan_shape_field(p, shape, key, LMD_TYPE_ANY, 0);
                plan->initializers[index++] = assign->right;
            }
            if (exact) {
                typemap_hash_build(shape, pool);
                plan->constructor = constructor;
                if (!arraylist_append(p->objects, plan))
                    mvp_lmd_program_diagnostic(p, node, "source constructor plan allocation");
            }
        }
    }
    if (node->node_type == AST_NODE_MAP || node->node_type == AST_NODE_OBJECT_LITERAL) {
        Pool* pool = p->frontend->pool;
        TypeMap* shape = (TypeMap*)alloc_type(pool, LMD_TYPE_MAP, sizeof(TypeMap));
        if (!shape) { mvp_lmd_program_diagnostic(p, node, "literal shape allocation"); return; }
        shape->nominal = &p->families[0]; shape->is_nominal = true; shape->type_index = -1;
        bool exact = true;
        for (AstNode* n = ((AstMapNode*)node)->properties; n; n = n->next) {
            if (n->node_type != AST_NODE_PROPERTY) { exact = false; break; }
            AstPropertyNode* prop = (AstPropertyNode*)n;
            if (prop->computed || prop->is_getter || prop->is_setter || prop->key->node_type != AST_NODE_IDENT) { exact = false; break; }
            String* key = name_pool_create_string(p->frontend->name_pool, ((AstIdentNode*)prop->key)->name);
            if (named(key, "__proto__")) { exact = false; break; }
            if (!key || typemap_shape_lookup_last(shape, key->chars, key->len)) { exact = false; break; }
            unsigned k = kind(p, prop->value);
            TypeId tid = k == K_UNDEFINED ? LMD_TYPE_UNDEFINED : k == K_NULL ? LMD_TYPE_NULL :
                k == K_BOOL ? LMD_TYPE_BOOL : k == K_STRING ? LMD_TYPE_STRING : k == K_ARRAY ? LMD_TYPE_ARRAY :
                k == K_OBJECT || k == K_MAP || ((k & K_OBJECT) && !(k & ~(K_OBJECT | K_NULL | K_UNDEFINED)))
                    ? LMD_TYPE_MAP : k == K_FUNCTION ? LMD_TYPE_FUNC : LMD_TYPE_ANY;
            if (k == K_NUMBER) tid = range(p, prop->value).state == 1 ? LMD_TYPE_INT : LMD_TYPE_FLOAT;
            if (tid == LMD_TYPE_ANY) { exact = false; break; }
            if (!mvp_lmd_plan_shape_field(p, shape, key, tid, 0)) { exact = false; break; }
        }
        if (exact) {
            typemap_hash_build(shape, pool);
            LmdObjectPlan* plan = (LmdObjectPlan*)pool_calloc(pool, sizeof(LmdObjectPlan));
            if (!plan) mvp_lmd_program_diagnostic(p, node, "literal plan allocation");
            else {
                *plan = {node, shape, shape}; arraylist_append(p->objects, plan);
                AstNode* parent = ast_index_parent(&p->frontend->ast_index, node);
                AstNode* target = parent && parent->node_type == AST_NODE_ASSIGN &&
                    ((AstAssignNode*)parent)->op == OPERATOR_ASSIGN && ((AstAssignNode*)parent)->right == node
                    ? ((AstAssignNode*)parent)->left : NULL;
                if (target && target->node_type == AST_NODE_MEMBER_EXPR &&
                        named(member_spelling((AstFieldNode*)target), "prototype")) {
                    AstNode* owner = ((AstFieldNode*)target)->object;
                    LmdBinding* binding = owner->node_type == AST_NODE_IDENT
                        ? identifier_binding(p, (AstIdentNode*)owner) : NULL;
                    if (binding && binding->target && !binding->target->home) {
                        plan->prototype_owner = binding->target;
                    }
                }
            }
        }
    }
    js_ast_visit_children(node, plan_objects, opaque);
}
static void shape_hint(LmdShapes* state, LmdShapeSet* target, LmdObjectPlan** first, AstNode* value) {
    state->changed |= shape_union(target, object_shapes(state->program, value));
    *first = target->plans[0];
}
void shape_walk(AstNode* node, void* opaque) {
    LmdShapes* state = (LmdShapes*)opaque;
    MvpLmdProgram* p = state->program;
    LmdFunction* f = function(p, node);
    if (f) {
        LmdShapes inner = {p, f, false};
        if (f->ast->body->node_type != AST_NODE_BLOCK) shape_hint(&inner, &f->shapes, &f->shape_hint, f->ast->body);
        js_ast_visit_children(node, shape_walk, &inner);
        state->changed |= inner.changed; return;
    }
    if (node->node_type == AST_NODE_RETURN_STAM && state->owner)
        shape_hint(state, &state->owner->shapes, &state->owner->shape_hint, ((AstReturnNode*)node)->value);
    if (node->node_type == AST_NODE_CALL_EXPR) {
        AstCallNode* call = (AstCallNode*)node;
        f = direct_target(p, call);
        AstNode* actual = call->arguments;
        for (AstNode* formal = f && f->closed_calls ? f->ast->params : NULL;
                formal && actual; formal = formal->next, actual = actual->next) {
            LmdBinding* b = binding(p, js_ast_parameter_binding_identifier(formal)->entry);
            shape_hint(state, &b->shapes, &b->shape_hint, actual);
        }
    }
    if (node->node_type == AST_NODE_ASSIGN) {
        AstAssignNode* assignment = (AstAssignNode*)node;
        if (assignment->op == OPERATOR_ASSIGN && assignment->left->node_type == AST_NODE_IDENT) {
            LmdBinding* b = identifier_binding(p, (AstIdentNode*)assignment->left);
            if (b) shape_hint(state, &b->shapes, &b->shape_hint, assignment->right);
        }
    }
    if (node->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        AstDeclaratorNode* d = (AstDeclaratorNode*)node;
        if (d->id->node_type == AST_NODE_IDENT) {
            LmdBinding* b = identifier_binding(p, (AstIdentNode*)d->id);
            shape_hint(state, &b->shapes, &b->shape_hint, d->init);
        }
    }
    js_ast_visit_children(node, shape_walk, state);
}
void plan_deleted_shapes(MvpLmdProgram* p) {
    if (!p->deletes_properties) return;
    Pool* pool = p->frontend->pool;
    for (AstNodeId id = 0; id < p->frontend->ast_index.count; id++) {
        AstNode* node = p->frontend->ast_index.nodes[id];
        if (node->node_type != AST_NODE_UNARY || ((AstUnaryNode*)node)->op != OPERATOR_JS_DELETE) continue;
        AstNode* operand = ((AstUnaryNode*)node)->operand;
        // identifier/value deletion has no receiver shape to predict.
        if (operand->node_type != AST_NODE_MEMBER_EXPR && operand->node_type != AST_NODE_INDEX_EXPR) continue;
        AstFieldNode* member = (AstFieldNode*)operand;
        String* key = member_spelling(member);
        if (!key) continue;
        LmdShapeSet sources = object_shapes(p, member->object);
        for (int i = 0; i < sources.count; i++) {
            LmdObjectPlan* source = sources.plans[i];
            if (source->constructor || source->literal->node_type == AST_NODE_UNARY) continue;
            ShapeEntry* removed = typemap_hash_lookup(source->blueprint, key->chars, key->len);
            if (!removed || source->blueprint->length <= 1) continue;
            int variants = 0;
            bool planned = false;
            for (int j = 0; j < p->objects->length; j++) {
                LmdObjectPlan* other = (LmdObjectPlan*)p->objects->data[j];
                if (other->literal->node_type != AST_NODE_UNARY) continue;
                LmdDeletedShapePlan* prior = (LmdDeletedShapePlan*)other;
                if (prior->source != source) continue;
                variants++; planned |= prior->removed == removed;
            }
            if (planned) continue;
            // predict removal and reinsertion with the original lane, within the existing four-shape budget.
            for (int reinsert = 0; reinsert < 2 && variants < 3; reinsert++) {
                if (reinsert && removed == source->blueprint->last) continue;
                TypeMap* shape = (TypeMap*)alloc_type(pool, LMD_TYPE_MAP, sizeof(TypeMap));
                LmdDeletedShapePlan* plan = (LmdDeletedShapePlan*)pool_calloc(pool, sizeof(LmdDeletedShapePlan));
                if (!shape || !plan) { mvp_lmd_program_diagnostic(p, node, "deleted shape allocation"); return; }
                shape->nominal = source->blueprint->nominal; shape->is_nominal = true; shape->type_index = -1;
                FOR_EACH_MAP_FIELD(source->blueprint, field) {
                    if (field == removed) continue;
                    String* name = name_pool_create_len(p->frontend->name_pool, field->name->str, field->name->length);
                    if (!mvp_lmd_plan_shape_field(p, shape, name, field->type->type_id, field->flags)) {
                        mvp_lmd_program_diagnostic(p, node, "deleted field allocation"); return;
                    }
                }
                if (reinsert && !mvp_lmd_plan_shape_field(p, shape, key, removed->type->type_id, removed->flags)) {
                    mvp_lmd_program_diagnostic(p, node, "reinserted field allocation"); return;
                }
                typemap_hash_build(shape, pool);
                plan->object = {node, shape, shape}; plan->source = source; plan->removed = removed;
                arraylist_append(p->objects, plan); variants++;
            }
        }
    }
}
// only a fixed, receiver-unobserving constructor can initialize existing scalar-field slots.
LmdObjectPlan* scalar_constructor_plan(MvpLmdProgram* p, AstNode* node,
        const LmdValue* native_values) {
    if (!node) return NULL;
    AstNode* original = node;
    LmdFunction* factory = NULL;
    if (node->node_type == AST_NODE_CALL_EXPR) {
        if (native_values) return NULL;
        factory = direct_target(p, (AstCallNode*)node);
        if (!factory || !factory->closed_calls || factory->owns_captures ||
                ast_linked_node_count(factory->ast->params) > 32 ||
                js_ast_definition_facts(factory->ast).has_duplicate_param_names) return NULL;
        node = factory->ast->body;
        if (node->node_type == AST_NODE_BLOCK) {
            node = ((AstBlockNode*)node)->statements;
            if (!node || node->next || node->node_type != AST_NODE_RETURN_STAM) return NULL;
            node = ((AstReturnNode*)node)->value;
        }
        if (!node || node->node_type != AST_NODE_NEW_EXPR) return NULL;
        // the initial cross-return proof admits forwarding and literals, without extra effects.
        for (AstNode* arg = ((AstCallNode*)node)->arguments; arg; arg = arg->next) {
            LmdBinding* parameter = arg->node_type == AST_NODE_IDENT
                ? identifier_binding(p, (AstIdentNode*)arg) : NULL;
            if (arg->node_type != AST_NODE_LITERAL && (!parameter || parameter->owner != factory ||
                    !parameter->entry->is_parameter)) return NULL;
        }
    }
    if (node->node_type != AST_NODE_NEW_EXPR) return NULL;
    AstCallNode* call = (AstCallNode*)node;
    if (call->callee->node_type != AST_NODE_IDENT) return NULL;
    LmdBinding* name = identifier_binding(p, (AstIdentNode*)call->callee);
    MvpLmdClass* cls = class_plan(p, NULL, name);
    if (!cls || !cls->reusable_layout) return NULL;
    LmdFunction* constructor = (LmdFunction*)p->functions->data[cls->constructor_id];
    if (constructor->captures || constructor->owns_captures ||
            ast_linked_node_count(constructor->ast->params) > 32) return NULL;
    AstNode* statements = ((AstBlockNode*)constructor->ast->body)->statements;
    int count = ast_linked_node_count(statements);
    if (!count || count > 4) return NULL;
    Pool* pool = p->frontend->pool;
    LmdObjectPlan* plan = (LmdObjectPlan*)pool_calloc(pool,
        factory ? sizeof(LmdScalarFactoryPlan) : sizeof(LmdObjectPlan));
    TypeMap* shape = (TypeMap*)alloc_type(pool, LMD_TYPE_MAP, sizeof(TypeMap));
    if (!plan || !shape) { mvp_lmd_program_diagnostic(p, node, "scalar constructor plan allocation"); return NULL; }
    *plan = {original, shape, shape}; plan->constructor = constructor;
    if (native_values) {
        shape->nominal = &cls->nominal; shape->is_nominal = true;
        shape->is_shared_constructor_shape = true;
    }
    if (LmdScalarFactoryPlan* extra = scalar_factory_plan(plan)) {
        extra->function = factory; extra->value = node;
    }
    int index = 0;
    for (AstNode* statement = statements; statement; statement = statement->next, index++) {
        AstAssignNode* assign = (AstAssignNode*)(statement->node_type == AST_NODE_EXPR_STMT
            ? ((AstExprStmtNode*)statement)->expression : statement);
        String* key = member_spelling((AstFieldNode*)assign->left);
        if (!key || typemap_shape_lookup_last(shape, key->chars, key->len)) return NULL;
        AstNode* value = assign->right;
        const LmdValue* native_value = NULL;
        // only an actual expression or literal may seed caller-side inference; formal ASTs cannot.
        if (value->node_type == AST_NODE_LITERAL) plan->initializers[index] = value;
        else if (value->node_type == AST_NODE_IDENT) {
            LmdBinding* parameter = identifier_binding(p, (AstIdentNode*)value);
            AstNode* actual = call->arguments;
            int ai = 0;
            for (AstNode* formal = constructor->ast->params; formal; formal = formal->next) {
                if (parameter && parameter->entry == js_ast_parameter_binding_identifier(formal)->entry) {
                    plan->initializers[index] = actual;
                    if (native_values && actual) native_value = &native_values[ai];
                }
                if (actual) { actual = actual->next; ai++; }
            }
        }
        TypeId type = LMD_TYPE_ANY;
        if (native_values) {
            // only concrete scalar lanes are admitted; unknown values keep ordinary construction.
            if (native_value && !is_boxed(*native_value) && !native_value->number_present) {
                unsigned k = semantic(*native_value);
                type = k == K_NUMBER ? (native_value->integer ? LMD_TYPE_INT : LMD_TYPE_FLOAT) :
                    k == K_BOOL ? LMD_TYPE_BOOL : LMD_TYPE_ANY;
            } else if (value->node_type == AST_NODE_LITERAL) {
                unsigned k = kind(p, value);
                type = k == K_NUMBER ? (range(p, value).state == 1 ? LMD_TYPE_INT : LMD_TYPE_FLOAT) :
                    k == K_BOOL ? LMD_TYPE_BOOL : LMD_TYPE_ANY;
            }
            if (type == LMD_TYPE_ANY) return NULL;
        }
        if (!mvp_lmd_plan_shape_field(p, shape, key, type, 0)) return NULL;
        AstNode* seed = plan->initializers[index];
        if (factory && seed && seed->node_type == AST_NODE_IDENT) {
            AstNode* actual = ((AstCallNode*)original)->arguments;
            plan->initializers[index] = NULL;
            for (AstNode* formal = factory->ast->params; formal; formal = formal->next) {
                if (((AstIdentNode*)seed)->entry == js_ast_parameter_binding_identifier(formal)->entry)
                    plan->initializers[index] = actual;
                if (actual) actual = actual->next;
            }
        }
    }
    typemap_hash_build(shape, pool);
    return plan;
}
void plan_scalar_objects(MvpLmdProgram* p) {
    const AstIndex* index = &p->frontend->ast_index;
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        LmdObjectPlan* plan = b->shape_hint;
        if (!plan && !b->external && b->dominated && b->writes == 1)
            plan = scalar_constructor_plan(p, b->initializer);
        if (!plan || plan->literal != b->initializer || b->external || !b->dominated ||
                b->writes != 1 || !plan->blueprint->length || plan->blueprint->length > 4) continue;
        bool local = true;
        for (uint32_t id = 0; local && id < index->count; id++) {
            AstNode* use = index->nodes[id];
            if (use->node_type != AST_NODE_IDENT || ((AstIdentNode*)use)->entry != b->entry) continue;
            AstNode* parent = ast_index_parent(index, use);
            if (parent && parent->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                    ((AstDeclaratorNode*)parent)->id == use) continue;
            // identity, aliases and callee receivers require a real object.
            if (!parent || parent->node_type != AST_NODE_MEMBER_EXPR ||
                    ((AstFieldNode*)parent)->object != use || ((AstFieldNode*)parent)->computed ||
                    use->source_span.start_byte < b->initializer->source_span.end_byte) { local = false; break; }
            AstFieldNode* member = (AstFieldNode*)parent;
            String* key = ((AstIdentNode*)member->property)->name;
            AstNode* consumer = ast_index_parent(index, parent);
            if (!typemap_hash_lookup(plan->blueprint, key->chars, key->len) ||
                    (consumer && ((consumer->node_type == AST_NODE_UNARY &&
                        ((AstUnaryNode*)consumer)->op == OPERATOR_JS_DELETE) ||
                    (consumer->node_type == AST_NODE_CALL_EXPR && ((AstCallNode*)consumer)->callee == parent) ||
                    (consumer->node_type == JS_AST_NODE_TAGGED_TEMPLATE && ((JsTaggedTemplateNode*)consumer)->tag == parent)))) local = false;
        }
        if (local) {
            if (plan->constructor) {
                arraylist_append(p->objects, plan);
                b->shape_hint = plan; b->shapes = {1, {plan}};
                if (LmdScalarFactoryPlan* factory = scalar_factory_plan(plan)) factory->function->scalar_factory = true;
            }
            plan->scalar_binding = b;
            plan->scalar_fields = (LmdScalarField*)pool_calloc(p->frontend->pool, plan->blueprint->length * sizeof(LmdScalarField));
            if (!plan->scalar_fields) mvp_lmd_program_diagnostic(p, plan->literal, "scalar field allocation");
            else {
                int field_index = 0;
                if (plan->constructor) for (; field_index < plan->blueprint->length; field_index++) {
                    AstNode* value = plan->initializers[field_index];
                    plan->scalar_fields[field_index].initializer = value;
                    plan->scalar_fields[field_index].kinds = value ? kind(p, value) : K_ANY;
                }
                else for (AstNode* e = ((AstMapNode*)plan->literal)->properties; e; e = e->next) {
                    AstNode* value = ((AstPropertyNode*)e)->value;
                    plan->scalar_fields[field_index].initializer = value;
                    plan->scalar_fields[field_index++].kinds = kind(p, value);
                }
                for (uint32_t id = 0; id < index->count; id++) {
                    AstNode* use = index->nodes[id];
                    if (use->node_type != AST_NODE_MEMBER_EXPR) continue;
                    LmdScalarField* field = scalar_field(p, use);
                    if (!field) continue;
                    AstNode* consumer = ast_index_parent(index, use);
                    if (consumer && ((consumer->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)consumer)->left == use) ||
                            (consumer->node_type == AST_NODE_UNARY &&
                                (((AstUnaryNode*)consumer)->op == OPERATOR_JS_INCREMENT ||
                                 ((AstUnaryNode*)consumer)->op == OPERATOR_JS_DECREMENT)))) field->written = true;
                }
            }
        }
    }
}
bool dense_append_loop(MvpLmdProgram* p, AstFieldNode* field, AstNode* write) {
    if (write->node_type != AST_NODE_ASSIGN || ((AstAssignNode*)write)->op != OPERATOR_ASSIGN ||
            field->object->node_type != AST_NODE_IDENT || field->property->node_type != AST_NODE_IDENT) return false;
    LmdBinding* owner = identifier_binding(p, (AstIdentNode*)field->object);
    LmdBinding* index = identifier_binding(p, (AstIdentNode*)field->property);
    if (!owner || !index || owner->external || index->external || owner->writes != 1 ||
            index->writes != 2 || owner->owner != index->owner || !owner->initializer ||
            owner->initializer->node_type != AST_NODE_ARRAY) return false;
    LmdRange start = range(p, index->initializer), step = update_delta(p, index);
    if (start.state != 1 || start.lower != 0 || start.upper != 0 ||
            step.state != 1 || step.lower != 1 || step.upper != 1) return false;
    AstNode* parent = enclosing_loop(p, write, owner->owner, true);
    if (!parent || parent->node_type != AST_NODE_LOOP) return false;
    AstLoopControlNode* loop = (AstLoopControlNode*)parent;
    if (loop->update != index->update || !loop_reset_before(p, index, loop) ||
            !index->initializer || ast_index_parent(&p->frontend->ast_index,
                ast_index_parent(&p->frontend->ast_index, index->initializer)) != loop->init) return false;
    AstNode* body = loop->body;
    if (body->node_type == AST_NODE_BLOCK) body = ((AstBlockNode*)body)->statements;
    if (!body || body->next) return false;
    if (body->node_type == AST_NODE_EXPR_STMT) body = ((AstExprStmtNode*)body)->expression;
    if (body != write) return false;
    // the only body statement fills the next slot; reject escaping aliases that could shrink it.
    AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* use = tree->nodes[i];
        if (!same_binding(p, use, owner)) continue;
        AstNode* consumer = ast_index_parent(tree, use);
        if (consumer && consumer->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                ((AstDeclaratorNode*)consumer)->id == use) continue;
        if (!consumer || (consumer->node_type != AST_NODE_MEMBER_EXPR && consumer->node_type != AST_NODE_INDEX_EXPR) ||
                ((AstFieldNode*)consumer)->object != use) return false;
        AstNode* call = ast_index_parent(tree, consumer);
        if (call && call->node_type == AST_NODE_CALL_EXPR && ((AstCallNode*)call)->callee == consumer) return false;
    }
    return true;
}
static LmdRange guarded_array_index_extent(MvpLmdProgram* p, AstNode* node) {
    double offset;
    LmdBinding* binding = linear_index(p, node, &offset);
    if (!binding || !binding->owner || !binding->owner->id || binding->external || binding->captured ||
            binding->reflected_global || binding->kinds != K_NUMBER) return {0, 0, 2};
    AstIndex* tree = &p->frontend->ast_index;
    AstNode* child = node;
    for (AstNode* parent = ast_index_parent(tree, child); parent;
            child = parent, parent = ast_index_parent(tree, parent)) {
        if (parent->node_type != AST_NODE_LOOP) continue;
        AstLoopControlNode* loop = (AstLoopControlNode*)parent;
        if (loop->form == LOOP_FORM_DO_WHILE || loop->body != child || !loop->cond ||
                loop->cond->node_type != AST_NODE_BINARY) continue;
        AstBinaryNode* condition = (AstBinaryNode*)loop->cond;
        if ((condition->op != OPERATOR_LT && condition->op != OPERATOR_LE) ||
                !same_binding(p, condition->left, binding)) continue;
        LmdRange limit = range(p, condition->right);
        if (limit.state != 1) continue;
        AstNodeId body = ast_index_find(tree, loop->body), cond = ast_index_find(tree, loop->cond);
        bool stable = true;
        for (AstNodeId i = 0; i < tree->count && stable; i++) {
            AstNode* use = tree->nodes[i];
            if (!same_binding(p, use, binding) ||
                    (!ast_index_node_descends(tree, i, body) && !ast_index_node_descends(tree, i, cond))) continue;
            AstNode* consumer = ast_index_parent(tree, use);
            if (!consumer) continue;
            bool write = (consumer->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)consumer)->left == use) ||
                (consumer->node_type == AST_NODE_VARIABLE_DECLARATOR && ((AstDeclaratorNode*)consumer)->id == use) ||
                (consumer->node_type == AST_NODE_UNARY &&
                    (((AstUnaryNode*)consumer)->op == OPERATOR_JS_INCREMENT || ((AstUnaryNode*)consumer)->op == OPERATOR_JS_DECREMENT)) ||
                ((consumer->node_type == AST_NODE_FOR_IN_STAM || consumer->node_type == AST_NODE_FOR_OF_STAM) &&
                    ((JsForOfNode*)consumer)->left == use);
            // a later write in this same iteration is followed by the loop condition before another read.
            stable = !write || (i > ast_index_find(tree, node) &&
                enclosing_loop(p, consumer, binding->owner, true) == parent &&
                enclosing_loop(p, node, binding->owner, true) == parent);
        }
        // only nonnegative integer keys index arrays; other Numbers cannot create sparse elements.
        if (stable) return finite_range(0, fmax(0, limit.upper + offset - (condition->op == OPERATOR_LT ? 1 : 0)));
    }
    return {0, 0, 2};
}
bool unit_excludes_sparse_arrays(MvpLmdProgram* p, LmdBinding* local) {
    auto reject = [&](AstNode* node, const char* reason) {
        log_debug("js mvp sparse proof: %s at byte %u", reason, node ? node->source_span.start_byte : 0);
        return false;
    };
    if (p->property_callbacks || p->global_reflection || p->iterators || p->symbols) return reject(NULL, "observable unit");
    Array empty = {}; empty.type_id = LMD_TYPE_ARRAY;
    auto bounded = [&](LmdRange extent, bool length) {
        if (extent.state != 1 || !finite_integer(extent.upper) || extent.upper < 0 || extent.upper > UINT32_MAX) return false;
        // an empty array is the worst density/capacity case; reuse the runtime thresholds.
        return length ? !js_array_should_keep_length_sparse(&empty, (int64_t)extent.upper) :
            !js_array_should_store_sparse_for_index(&empty, (int64_t)extent.upper);
    };
    if (local) {
        if (!local->owner || !local->owner->id || local->writes != 1 || local->assigned ||
                local->captured || local->external || local->reflected_global ||
                !local->dominated || !local->initializer || local->kinds != K_ARRAY) return false;
        AstNode* source = local->initializer;
        if (source->node_type == AST_NODE_ARRAY) {
            for (AstNode* value = ((AstArrayNode*)source)->item; value; value = value->next)
                if (value->node_type == AST_NODE_SPREAD) return false;
            if (!bounded(finite_range(0, ((AstArrayNode*)source)->length), true)) return false;
        } else if (source->node_type == AST_NODE_CALL_EXPR || source->node_type == AST_NODE_NEW_EXPR) {
            AstCallNode* call = (AstCallNode*)source;
            LmdBinding* ctor = call->callee->node_type == AST_NODE_IDENT ?
                identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
            if (!ctor || ctor->intrinsic != I_ARRAY || call->interp_has_spread_args) return false;
            if (call->arguments && !call->arguments->next && (kind(p, call->arguments) & K_NUMBER) &&
                    !bounded(range(p, call->arguments, true), true)) return false;
        } else return false;
    }
    AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        AstNode* parent = ast_index_parent(tree, node);
        if (!local && (node->node_type == AST_NODE_MAP_PATTERN || node->node_type == AST_NODE_ARRAY_PATTERN)) return reject(node, "pattern writes");
        if (node->node_type == AST_NODE_IDENT) {
            LmdBinding* value = identifier_binding(p, (AstIdentNode*)node);
            if (local && value == local) {
                if (parent && parent->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                        ((AstDeclaratorNode*)parent)->id == node) continue;
                // aliases escape the inventory; these native methods preserve dense physical storage.
                if (!parent || (parent->node_type != AST_NODE_MEMBER_EXPR && parent->node_type != AST_NODE_INDEX_EXPR) ||
                        ((AstFieldNode*)parent)->object != node) return false;
                AstNode* consumer = ast_index_parent(tree, parent);
                if (consumer && consumer->node_type == AST_NODE_CALL_EXPR && ((AstCallNode*)consumer)->callee == parent) {
                    String* method = member_spelling((AstFieldNode*)parent);
                    if (p->array_method_overrides || (!named(method, "push") && !named(method, "pop") && !named(method, "join"))) return false;
                }
                if (consumer && (consumer->node_type == AST_NODE_ARRAY_PATTERN || consumer->node_type == AST_NODE_MAP_PATTERN ||
                        consumer->node_type == AST_NODE_PROPERTY || consumer->node_type == AST_NODE_FOR_OF_STAM ||
                        consumer->node_type == AST_NODE_FOR_IN_STAM)) return false;
            }
            if (!local && value && value->intrinsic == I_ARRAY) {
                if (!parent || (parent->node_type != AST_NODE_CALL_EXPR && parent->node_type != AST_NODE_NEW_EXPR) ||
                        ((AstCallNode*)parent)->callee != node) return reject(node, "Array exposure");
                AstCallNode* call = (AstCallNode*)parent;
                if (call->interp_has_spread_args) return reject(node, "constructor spread");
                if (call->arguments && !call->arguments->next && (kind(p, call->arguments) & K_NUMBER) &&
                        !bounded(range(p, call->arguments, true), true)) return reject(parent, "allocation extent");
            }
        }
        if (!local && (node->node_type == AST_NODE_FOR_OF_STAM || node->node_type == AST_NODE_FOR_IN_STAM)) {
            // member/pattern targets can create indexed writes without an assignment node.
            if (((JsForOfNode*)node)->left->node_type != AST_NODE_IDENT) return reject(node, "iteration target");
        }
        if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
        AstFieldNode* field = (AstFieldNode*)node;
        if (local && !same_binding(p, field->object, local)) continue;
        String* name = member_spelling(field);
        // these exposed operations can allocate a length-sized sparse result or escape Array.
        if (named(name, "map") || (!local && named(name, "join")) || named(name, "slice") || named(name, "concat") ||
                named(name, "splice") || named(name, "unshift") || named(name, "assign") ||
                named(name, "constructor") || named(name, "argv")) return reject(node, "bulk operation");
        if (!(kind(p, field->object) & K_ARRAY)) continue;
        bool assignment = parent && parent->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)parent)->left == node;
        bool update = parent && parent->node_type == AST_NODE_UNARY &&
            (((AstUnaryNode*)parent)->op == OPERATOR_JS_INCREMENT || ((AstUnaryNode*)parent)->op == OPERATOR_JS_DECREMENT);
        if (!assignment && !update) continue;
        if (name) {
            if (!named(name, "length")) {
                int64_t index = mvp_lmd_string_key(name);
                if (index >= 0 && !bounded(finite_range(index, index), false)) return reject(node, "named index");
                continue;
            }
            if (!assignment || ((AstAssignNode*)parent)->op != OPERATOR_ASSIGN ||
                    !bounded(range(p, ((AstAssignNode*)parent)->right, true), true)) return reject(node, "length write");
        } else if (kind(p, field->property) != K_NUMBER ||
                (!bounded(range(p, field->property, true), false) &&
                 !bounded(guarded_array_index_extent(p, field->property), false))) return reject(node, "index write");
    }
    return true;
}
bool constructor_layout_reusable(MvpLmdProgram* p, AstNode* node, bool value, bool construction, int depth) {
    if (!node || depth >= 16) return false;
    if (value) {
        if (node->node_type == AST_NODE_LITERAL) return true;
        if (node->node_type == AST_NODE_IDENT) {
            String* name = ((AstIdentNode*)node)->name;
            return !named(name, "this") && !named(name, "super") && !named(name, "new.target");
        }
        if (node->node_type == AST_NODE_BINARY) {
            AstBinaryNode* binary = (AstBinaryNode*)node;
            return constructor_layout_reusable(p, binary->left, true, construction, depth) &&
                constructor_layout_reusable(p, binary->right, true, construction, depth);
        }
        if (node->node_type == AST_NODE_UNARY) {
            AstUnaryNode* unary = (AstUnaryNode*)node;
            return (unary->op == OPERATOR_POS || unary->op == OPERATOR_NEG || unary->op == OPERATOR_NOT ||
                unary->op == OPERATOR_JS_BIT_NOT) && constructor_layout_reusable(p, unary->operand, true, construction, depth);
        }
        if (construction && node->node_type == AST_NODE_CONDITIONAL_EXPR) {
            AstIfNode* branch = (AstIfNode*)node;
            return constructor_layout_reusable(p, branch->test, true, construction, depth) &&
                constructor_layout_reusable(p, branch->then, true, construction, depth) &&
                constructor_layout_reusable(p, branch->otherwise, true, construction, depth);
        }
        if (construction && node->node_type == AST_NODE_NEW_EXPR) {
            AstCallNode* call = (AstCallNode*)node;
            if (call->callee->node_type != AST_NODE_IDENT || call->interp_has_spread_args) return false;
            LmdBinding* callee = identifier_binding(p, (AstIdentNode*)call->callee);
            for (AstNode* argument = call->arguments; argument; argument = argument->next)
                if (!constructor_layout_reusable(p, argument, true, construction, depth)) return false;
            if (callee && callee->intrinsic == I_ARRAY) return true;
            MvpLmdClass* cls = class_plan(p, NULL, callee);
            if (!cls || cls->constructor_id < 0 || cls->initializer_count || cls->ast->superclass) return false;
            LmdFunction* constructor = (LmdFunction*)p->functions->data[cls->constructor_id];
            // nested construction cannot expose this receiver; recursively exclude arbitrary calls and escapes.
            return !constructor->complex_params &&
                constructor_layout_reusable(p, constructor->ast->body, false, construction, depth + 1);
        }
        return false;
    }
    if (node->node_type == AST_NODE_BLOCK) {
        for (AstNode* child = ((AstBlockNode*)node)->statements; child; child = child->next)
            if (!constructor_layout_reusable(p, child, false, construction, depth)) return false;
        return true;
    }
    if (node->node_type != AST_NODE_EXPR_STMT) return false;
    AstNode* expression = ((AstExprStmtNode*)node)->expression;
    if (!expression || expression->node_type != AST_NODE_ASSIGN) return false;
    AstAssignNode* assignment = (AstAssignNode*)expression;
    if (assignment->op != OPERATOR_ASSIGN || assignment->left->node_type != AST_NODE_MEMBER_EXPR) return false;
    AstFieldNode* field = (AstFieldNode*)assignment->left;
    // receiver reads, escapes and unproven calls could reveal the preallocated field set.
    return !field->computed && field->object->node_type == AST_NODE_IDENT &&
        named(((AstIdentNode*)field->object)->name, "this") && constructor_layout_reusable(p, assignment->right, true, construction, depth);
}
// Admission proofs share the runtime shape inventory, including native result records.
template <typename Matches>
static bool native_property_matches(MvpLmdProgram* p, Matches matches) {
    if (!p->library) return true;
    MvpLmdClass* classes[] = {&p->library->date, &p->library->regexp, &p->library->object,
        &p->library->array, &p->library->generator, &p->library->symbol,
        &p->library->iterator, &p->library->map, &p->library->set};
    for (MvpLmdClass* cls : classes) {
        TypeMap* shapes[] = {&cls->shape, &cls->prototype_shape, &cls->static_shape};
        for (TypeMap* shape : shapes) FOR_EACH_MAP_FIELD(shape, field)
            if (field->name && matches(field->name->str, field->name->length)) return true;
    }
    TypeMap* shapes[] = {&p->library->json_shape, &p->library->proxy_shape};
    for (TypeMap* shape : shapes) FOR_EACH_MAP_FIELD(shape, field)
        if (field->name && matches(field->name->str, field->name->length)) return true;
    for (int i = 0; i < JS_INTRINSIC_BINDING_COUNT; i++) {
        const JsBuiltinMethodSpec* method = js_builtin_method_at(i);
        if (method->owner == JS_BUILTIN_OWNER_MATH_METHOD && matches(method->name, method->len)) return true;
    }
    for (int i = 0; i < js_math_constant_count; i++)
        if (matches(js_math_constants[i].name, strlen(js_math_constants[i].name))) return true;
    const char* names[] = {"message", "value", "done", "input", "index", "groups", "description",
        "stdout", "argv", "platform", "now", "log", "write", "readFileSync", "writeFileSync", "arguments", "caller", "callee",
        "__proto__", "toJSON", "call", "apply", "bind", "get", "set", "has", "deleteProperty", "ownKeys", "construct"};
    for (const char* name : names) if (matches(name, strlen(name))) return true;
    return false;
}
bool global_bindings_are_exposed(MvpLmdProgram* p) {
    if (p->dynamic_source) return true;
    if (!p->global_reflection) return false;
    const AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        if (node->node_type != AST_NODE_IDENT) continue;
        AstNode* parent = ast_index_parent(tree, node);
        if (js_ast_fact_walk_skips_child(parent, node)) continue;
        String* name = ((AstIdentNode*)node)->name;
        if (named(name, "globalThis")) return true;
        if (!named(name, "this")) {
            // implicit global names are absent from the declared binding inventory.
            if (!identifier_binding(p, (AstIdentNode*)node)) return true;
            continue;
        }
        if (!parent || (parent->node_type != AST_NODE_MEMBER_EXPR && parent->node_type != AST_NODE_INDEX_EXPR) ||
                ((AstFieldNode*)parent)->object != node) return true;
        String* key = member_spelling((AstFieldNode*)parent);
        if (!key || native_property_matches(p, [&](const char* bytes, size_t length) {
                return key->len == length && !memcmp(key->chars, bytes, length);
            })) return true;
        for (const char* intrinsic : intrinsic_names) if (named(key, intrinsic)) return true;
        for (int j = 0; j < p->bindings->length; j++) {
            LmdBinding* binding = (LmdBinding*)p->bindings->data[j];
            if (binding->reflected_global && named(key, binding->entry->name->chars)) return true;
        }
    }
    // distinct named fields cannot alias global bindings; returned, computed and native receivers can.
    return false;
}
// Constructor provenance narrows same-spelled method calls without changing their runtime ABI.
static MvpLmdClass* property_receiver_class(MvpLmdProgram* p, AstNode* node, int depth) {
    if (!node || depth == 16) return NULL;
    if (node->node_type == AST_NODE_ARRAY) return p->library ? &p->library->array : NULL;
    if (node->node_type == AST_NODE_NEW_EXPR)
        return property_receiver_class(p, ((AstCallNode*)node)->callee, depth + 1);
    if (node->node_type == AST_NODE_CALL_EXPR) {
        AstCallNode* call = (AstCallNode*)node;
        LmdBinding* callee = call->callee->node_type == AST_NODE_IDENT
            ? identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
        LmdFunction* target = callee && !callee->assigned ? callee->target : NULL;
        String* method = NULL;
        if (call->callee->node_type == AST_NODE_MEMBER_EXPR) {
            AstFieldNode* member = (AstFieldNode*)call->callee;
            LmdBinding* owner = member->object->node_type == AST_NODE_IDENT
                ? identifier_binding(p, (AstIdentNode*)member->object) : NULL;
            MvpLmdClass* cls = class_plan(p, NULL, owner);
            method = member_spelling(member);
            for (int i = 1; cls && method && i < p->functions->length; i++) {
                LmdFunction* function = (LmdFunction*)p->functions->data[i];
                if (function->home == cls && function->ast->node_type == AST_NODE_METHOD &&
                        ((AstMethodNode*)function->ast)->static_method &&
                        named(property_spelling(((AstMethodNode*)function->ast)->key, ((AstMethodNode*)function->ast)->computed), method->chars)) target = function;
            }
        }
        bool instance_returns = !target && method;
        if ((!target && !instance_returns) || (target && (target->ast->is_generator || target->ast->is_async))) return NULL;
        if (instance_returns && (p->global_reflection || mvp_lmd_builtin_method(method) ||
                native_property_matches(p, [&](const char* name, size_t length) {
                    return method->len == length && !memcmp(method->chars, name, length);
                }))) return NULL;
        const AstIndex* tree = &p->frontend->ast_index;
        MvpLmdClass* result = NULL;
        for (AstNodeId i = 0; i < tree->count; i++) {
            AstNode* use = tree->nodes[i];
            if (method && use->node_type == AST_NODE_PROPERTY && named(property_spelling(
                    ((AstPropertyNode*)use)->key, ((AstPropertyNode*)use)->computed), method->chars)) return NULL;
            if (method && use->node_type == AST_NODE_FIELD && named(property_spelling(
                    ((AstClassFieldNode*)use)->key, ((AstClassFieldNode*)use)->computed), method->chars)) return NULL;
            if (instance_returns && use->node_type == AST_NODE_MAP_PATTERN) return NULL;
            if (instance_returns && (use->node_type == AST_NODE_MEMBER_EXPR || use->node_type == AST_NODE_INDEX_EXPR) &&
                    named(member_spelling((AstFieldNode*)use), method->chars)) {
                AstNode* consumer = ast_index_parent(tree, use);
                if (!consumer || consumer->node_type != AST_NODE_CALL_EXPR || ((AstCallNode*)consumer)->callee != use) return NULL;
            }
            if (method && use->node_type == AST_NODE_CALL_EXPR) {
                AstNode* invoked = ((AstCallNode*)use)->callee;
                if ((invoked->node_type == AST_NODE_MEMBER_EXPR || invoked->node_type == AST_NODE_INDEX_EXPR) &&
                        named(member_spelling((AstFieldNode*)invoked), "assign")) return NULL;
            }
            AstNode* written = use->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)use)->left :
                use->node_type == AST_NODE_UNARY ? ((AstUnaryNode*)use)->operand : NULL;
            if (method && written && (written->node_type == AST_NODE_MEMBER_EXPR || written->node_type == AST_NODE_INDEX_EXPR) &&
                    named(member_spelling((AstFieldNode*)written), method->chars)) return NULL;
            if (use->node_type != AST_NODE_RETURN_STAM) continue;
            AstNode* owner = ast_index_parent(tree, use);
            while (owner && !function(p, owner)) owner = ast_index_parent(tree, owner);
            LmdFunction* candidate = owner ? function(p, owner) : NULL;
            if (instance_returns ? !candidate || !candidate->home || candidate->ast->node_type != AST_NODE_METHOD ||
                    !named(property_spelling(((AstMethodNode*)candidate->ast)->key, ((AstMethodNode*)candidate->ast)->computed), method->chars) :
                    owner != (AstNode*)target->ast) continue;
            if (candidate->ast->is_generator || candidate->ast->is_async) return NULL;
            AstNode* returned = ((AstReturnNode*)use)->value;
            // A method returning its receiver preserves the nominal family only
            // when all uses are direct calls and the method cannot be replaced.
            MvpLmdClass* next = instance_returns && !((AstMethodNode*)candidate->ast)->static_method &&
                returned && returned->node_type == AST_NODE_IDENT && named(((AstIdentNode*)returned)->name, "this") ?
                candidate->home : property_receiver_class(p, returned, depth + 1);
            if (!next || (result && result != next)) return NULL;
            result = next;
        }
        return result;
    }
    if (node->node_type == AST_NODE_IDENT) {
        LmdBinding* value = identifier_binding(p, (AstIdentNode*)node);
        if (named(((AstIdentNode*)node)->name, "this")) {
            AstNode* owner = ast_index_parent(&p->frontend->ast_index, node);
            while (owner && !function(p, owner)) owner = ast_index_parent(&p->frontend->ast_index, owner);
            LmdFunction* constructor = owner ? function(p, owner) : NULL;
            if (constructor && constructor->home && constructor->id == constructor->home->constructor_id &&
                    !constructor->home->ast->superclass) return constructor->home;
        }
        if (value && value->intrinsic == I_ARRAY) return p->library ? &p->library->array : NULL;
        if (value && value->class_name && !value->assigned) {
            MvpLmdClass* cls = class_plan(p, NULL, value);
            if (cls && cls->constructor_id >= 0) {
                LmdFunction* constructor = (LmdFunction*)p->functions->data[cls->constructor_id];
                const AstIndex* tree = &p->frontend->ast_index;
                for (AstNodeId i = 0; i < tree->count; i++) {
                    AstNode* ret = tree->nodes[i];
                    if (ret->node_type != AST_NODE_RETURN_STAM) continue;
                    AstNode* owner = ast_index_parent(tree, ret);
                    while (owner && !function(p, owner)) owner = ast_index_parent(tree, owner);
                    if (owner == (AstNode*)constructor->ast) return NULL;
                }
            }
            // an inherited constructor can also return a different object family.
            if (cls && cls->ast->superclass && !property_receiver_class(p, cls->ast->superclass, depth + 1)) return NULL;
            return cls;
        }
        if (value && value->writes == 1 && value->initializer)
            return property_receiver_class(p, value->initializer, depth + 1);
        return NULL;
    }
    if (node->node_type == AST_NODE_CONDITIONAL_EXPR) {
        MvpLmdClass* left = property_receiver_class(p, ((AstIfNode*)node)->then, depth + 1);
        return left == property_receiver_class(p, ((AstIfNode*)node)->otherwise, depth + 1) ? left : NULL;
    }
    if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) return NULL;
    AstFieldNode* member = (AstFieldNode*)node;
    String* name = member_spelling(member);
    if (!name || member->object->node_type != AST_NODE_IDENT) return NULL;
    AstIdentNode* owner = (AstIdentNode*)member->object;
    LmdBinding* binding = identifier_binding(p, owner);
    MvpLmdClass* result = NULL;
    MvpLmdClass* static_owner = class_plan(p, NULL, binding);
    if (static_owner) {
        for (AstNodeId i = 0; i < p->frontend->ast_index.count; i++) {
            AstNode* field = p->frontend->ast_index.nodes[i];
            if (field->node_type != AST_NODE_FIELD || !((AstClassFieldNode*)field)->is_static ||
                    !named(property_spelling(((AstClassFieldNode*)field)->key, ((AstClassFieldNode*)field)->computed), name->chars)) continue;
            AstNode* parent = ast_index_parent(&p->frontend->ast_index, field);
            while (parent && parent->node_type != AST_NODE_CLASS) parent = ast_index_parent(&p->frontend->ast_index, parent);
            if (parent == (AstNode*)static_owner->ast)
                result = property_receiver_class(p, ((AstClassFieldNode*)field)->value, depth + 1);
        }
    } else if (binding && binding->writes == 1 && binding->initializer &&
            (binding->initializer->node_type == AST_NODE_MAP || binding->initializer->node_type == AST_NODE_OBJECT_LITERAL)) {
        for (AstNode* n = ((AstMapNode*)binding->initializer)->properties; n; n = n->next) {
            if (n->node_type != AST_NODE_PROPERTY) return NULL;
            AstPropertyNode* property = (AstPropertyNode*)n;
            if (named(property_spelling(property->key, property->computed), name->chars))
                result = property_receiver_class(p, property->value, depth + 1);
        }
    } else if (!named(owner->name, "this")) return NULL;
    const AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* n = tree->nodes[i];
        if (n->node_type == AST_NODE_CALL_EXPR) {
            AstNode* invoked = ((AstCallNode*)n)->callee;
            if ((invoked->node_type == AST_NODE_MEMBER_EXPR || invoked->node_type == AST_NODE_INDEX_EXPR) &&
                    named(member_spelling((AstFieldNode*)invoked), "assign")) return NULL;
        }
        if (!binding && n->node_type == AST_NODE_PROPERTY && named(property_spelling(
                ((AstPropertyNode*)n)->key, ((AstPropertyNode*)n)->computed), name->chars)) return NULL;
        if (!binding && n->node_type == AST_NODE_FIELD && named(property_spelling(
                ((AstClassFieldNode*)n)->key, ((AstClassFieldNode*)n)->computed), name->chars)) return NULL;
        AstNode* written = n->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)n)->left :
            n->node_type == AST_NODE_UNARY ? ((AstUnaryNode*)n)->operand : NULL;
        if (!written || (written->node_type != AST_NODE_MEMBER_EXPR && written->node_type != AST_NODE_INDEX_EXPR)) continue;
        if (!named(member_spelling((AstFieldNode*)written), name->chars)) continue;
        if (binding) {
            // a known unrelated instance cannot write this constructor's static property.
            MvpLmdClass* actual = static_owner ? property_receiver_class(p, ((AstFieldNode*)written)->object, depth + 1) : NULL;
            if (actual && actual != static_owner) continue;
            return NULL;
        }
        if (n->node_type != AST_NODE_ASSIGN) return NULL;
        AstAssignNode* assign = (AstAssignNode*)n;
        if (assign->op != OPERATOR_ASSIGN) return NULL;
        if (kind(p, assign->right) == K_NULL || kind(p, assign->right) == K_UNDEFINED) continue;
        MvpLmdClass* next = property_receiver_class(p, assign->right, depth + 1);
        if (!next || (result && result != next)) return NULL;
        result = next;
    }
    return result;
}
// This closed-unit proof is only for hook admission, never for a native value ABI.
// All computed accesses must pass this or the observation proof; named stores
// seed inductive field domains, and escaped methods retain unknown inputs.
static bool property_key_may_name(String* affix, bool prefix, const char* name, size_t length) {
    if (length <= affix->len) return false;
    size_t digits = length - affix->len;
    if (memcmp(name + (prefix ? 0 : digits), affix->chars, affix->len)) return false;
    const char* number = name + (prefix ? affix->len : 0);
    size_t i = number[0] == '-' ? 1 : 0;
    if (i == digits) return false;
    for (; i < digits; i++) if (number[i] < '0' || number[i] > '9') return false;
    return true;
}
static bool primitive_property_key_body(MvpLmdProgram* p, AstNode* node, AstNode** path,
        int depth, unsigned primitive, uint8_t* visited);
bool primitive_property_key(MvpLmdProgram* p, AstNode* node, AstNode** path,
        int depth, unsigned primitive, uint8_t* visited) {
    if (!node) return true;
    if (!visited) {
        auto* states = (uint8_t*)mem_calloc(p->frontend->ast_index.count, sizeof(uint8_t), MEM_CAT_TEMP);
        if (!states) return false;
        bool result = primitive_property_key(p, node, path, depth, primitive, states);
        mem_free(states); return result;
    }
    AstNodeId id = ast_index_find(&p->frontend->ast_index, node);
    if (id == AST_NODE_ID_INVALID) return false;
    // all recursive obligations are conjunctive: a failed descendant rejects the
    // whole query. Reuse completed/active nodes only within this one induction,
    // never across roots whose assumptions or representation facts may differ.
    if (visited[id]) return visited[id] != 3;
    visited[id] = 1;
    bool result = primitive_property_key_body(p, node, path, depth, primitive, visited);
    visited[id] = result ? 2 : 3;
    return result;
}
static bool primitive_property_key_body(MvpLmdProgram* p, AstNode* node, AstNode** path,
        int depth, unsigned primitive, uint8_t* visited) {
    if (!node) return true;
    unsigned known = kind(p, node);
    if (known && !(known & ~primitive)) return true;
    bool numeric_only = primitive == (K_NUMBER | K_UNDEFINED);
    if (numeric_only && known && !(known & primitive)) return false;
    // canonical numeric strings have the same hook-admission proof as numeric keys.
    if (!numeric_only && node->node_type == AST_NODE_LITERAL && ((AstLiteralNode*)node)->literal_type == AST_LITERAL_STRING &&
            mvp_lmd_string_key(((AstLiteralNode*)node)->value.string_value) >= 0) return true;
    if (!numeric_only && (node->node_type == AST_NODE_INDEX_EXPR || node->node_type == AST_NODE_MEMBER_EXPR)) {
        AstFieldNode* member = (AstFieldNode*)node;
        unsigned key = kind(p, member->property);
        if (member->computed && kind(p, member->object) == K_STRING && key && !(key & ~primitive)) {
            // A numeric string lookup yields one UTF-16 unit or undefined, never
            // a prototype/hook name. Reflected one-unit globals still need a join.
            for (int i = 0; p->global_reflection && i < p->bindings->length; i++) {
                LmdBinding* binding = (LmdBinding*)p->bindings->data[i];
                String* name = binding->entry->name;
                if (binding->reflected_global && name->len <= 3) return false;
            }
            return true;
        }
    }
    if (depth == 48) return false;
    for (int i = 0; i < depth; i++) if (path[i] == node) return true;
    path[depth++] = node;
    auto safe = [&](AstNode* value) { return primitive_property_key(p, value, path, depth, primitive, visited); };
    if (node->node_type == AST_NODE_BINARY) {
        AstBinaryNode* binary = (AstBinaryNode*)node;
        AstNode* literal = binary->left;
        AstNode* numeric = binary->right;
        bool prefix = true;
        if (literal->node_type != AST_NODE_LITERAL || ((AstLiteralNode*)literal)->literal_type != AST_LITERAL_STRING) {
            literal = binary->right; numeric = binary->left; prefix = false;
        }
        if (!numeric_only && binary->op == OPERATOR_ADD && p->library && literal->node_type == AST_NODE_LITERAL &&
                ((AstLiteralNode*)literal)->literal_type == AST_LITERAL_STRING && kind(p, numeric) == K_NUMBER &&
                range(p, numeric, true).state == 1) {
            String* affix = ((AstLiteralNode*)literal)->value.string_value;
            // finite int53 stringification is decimal; inspect the same native shape inventory as runtime lookup.
            auto matches = [&](const char* name, size_t length) { return property_key_may_name(affix, prefix, name, length); };
            if (native_property_matches(p, matches)) return false;
            for (int i = 0; i < p->bindings->length; i++) {
                LmdBinding* binding = (LmdBinding*)p->bindings->data[i];
                String* name = binding->entry->name;
                if (binding->reflected_global && matches(name->chars, name->len)) return false;
            }
            const AstIndex* tree = &p->frontend->ast_index;
            for (AstNodeId i = 0; i < tree->count; i++) {
                AstNode* use = tree->nodes[i];
                String* name = use->node_type == AST_NODE_METHOD ? property_spelling(((AstMethodNode*)use)->key, ((AstMethodNode*)use)->computed) :
                    use->node_type == AST_NODE_PROPERTY ? property_spelling(((AstPropertyNode*)use)->key, ((AstPropertyNode*)use)->computed) :
                    use->node_type == AST_NODE_FIELD ? property_spelling(((AstClassFieldNode*)use)->key, ((AstClassFieldNode*)use)->computed) :
                    use->node_type == AST_NODE_MEMBER_EXPR || use->node_type == AST_NODE_INDEX_EXPR ? member_spelling((AstFieldNode*)use) : NULL;
                if (name && matches(name->chars, name->len)) return false;
            }
            return true;
        }
        return safe(binary->left) && safe(binary->right);
    }
    if (node->node_type == AST_NODE_ASSIGN) {
        AstAssignNode* assign = (AstAssignNode*)node;
        return safe(assign->right) && (assign->op == OPERATOR_ASSIGN || safe(assign->left));
    }
    if (node->node_type == AST_NODE_CONDITIONAL_EXPR)
        return safe(((AstIfNode*)node)->then) && safe(((AstIfNode*)node)->otherwise);
    AstNode* backing = node;
    bool popped_array = false;
    if (node->node_type == AST_NODE_CALL_EXPR) {
        AstCallNode* call = (AstCallNode*)node;
        if (call->callee->node_type == AST_NODE_MEMBER_EXPR && !call->interp_has_spread_args &&
                named(member_spelling((AstFieldNode*)call->callee), "pop")) {
            backing = ((AstFieldNode*)call->callee)->object;
            popped_array = true;
        }
    }
    LmdBinding* local = backing->node_type == AST_NODE_IDENT ? identifier_binding(p, (AstIdentNode*)backing) : NULL;
    String* field = backing->node_type == AST_NODE_MEMBER_EXPR || backing->node_type == AST_NODE_INDEX_EXPR
        ? member_spelling((AstFieldNode*)backing) : NULL;
    AstFieldNode* indexed_field = NULL;
    bool indexed_local = popped_array && local;
    int indexed_depth = popped_array ? 1 : 0;
    if (popped_array && field) indexed_field = (AstFieldNode*)backing;
    if (!field && (node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR)) {
        AstNode* element = node;
        while (element->node_type == AST_NODE_MEMBER_EXPR || element->node_type == AST_NODE_INDEX_EXPR) {
            AstFieldNode* member = (AstFieldNode*)element;
            field = member_spelling(member);
            if (field) { indexed_field = member; break; }
            if (!member->computed || indexed_depth == 16 || !safe(member->property)) return false;
            indexed_depth++;
            element = member->object;
        }
        if (!field && element->node_type == AST_NODE_IDENT) {
            local = identifier_binding(p, (AstIdentNode*)element);
            indexed_local = local && !local->entry->is_parameter;
            if (!indexed_local) return false;
        }
    }
    String* implicit_name = !local && !field && backing == node && node->node_type == AST_NODE_IDENT
        ? ((AstIdentNode*)node)->name : NULL;
    if (implicit_name && (p->global_bindings_exposed || p->module_realm || p->property_callbacks ||
            named(implicit_name, "this") || named(implicit_name, "super") ||
            js_builtin_global_find(implicit_name->chars, implicit_name->len))) return false;
    auto matches_local = [&](AstNode* target) {
        if (!target || target->node_type != AST_NODE_IDENT) return false;
        LmdBinding* binding = identifier_binding(p, (AstIdentNode*)target);
        return local ? binding == local : implicit_name && !binding &&
            named(((AstIdentNode*)target)->name, implicit_name->chars);
    };
    LmdFunction* incoming = local && local->entry->is_parameter ? local->owner : NULL;
    // Global reflection cannot reach unaliased local arrays; calls and field inventories
    // still require a closed global binding environment.
    bool global_scalar = local && local->reflected_global && !indexed_local && local->initializer &&
        kind(p, local->initializer) && !(kind(p, local->initializer) & ~primitive);
    if (p->global_bindings_exposed && (!local || incoming || (local->reflected_global && !global_scalar))) return false;
    const AstIndex* tree = &p->frontend->ast_index;
    LmdFunction* receiver_method = incoming;
    if (field && !named(field, "length")) {
        AstNode* receiver = (indexed_field ? indexed_field : (AstFieldNode*)node)->object;
        if (receiver->node_type == AST_NODE_IDENT && named(((AstIdentNode*)receiver)->name, "this")) {
            AstNode* owner = ast_index_parent(tree, node);
            while (owner && !function(p, owner)) owner = ast_index_parent(tree, owner);
            receiver_method = owner ? function(p, owner) : NULL;
            if (!receiver_method || (receiver_method->home && ((AstMethodNode*)receiver_method->ast)->static_method)) return false;
            // Ordinary constructors and installed functions have no class home.
            // Only user fields can use their whole-unit write domain; native
            // records may supply the same spelling without a source assignment.
            if (!receiver_method->home && (mvp_lmd_builtin_method(field) ||
                    native_property_matches(p, [&](const char* name, size_t length) {
                        return field->len == length && !memcmp(field->chars, name, length);
                    }))) return false;
        } else {
            // Native records have writes outside the source inventory. Reject their
            // public fields before considering the closed set of user field stores.
            if (mvp_lmd_builtin_method(field) || native_property_matches(p, [&](const char* name, size_t length) {
                    return field->len == length && !memcmp(field->chars, name, length);
                })) return false;
        }
    }
    String* method = receiver_method && receiver_method->home && receiver_method->ast->node_type == AST_NODE_METHOD &&
        ((AstMethodNode*)receiver_method->ast)->kind != AstMethodNode::JS_METHOD_CONSTRUCTOR
        ? property_spelling(((AstMethodNode*)receiver_method->ast)->key, ((AstMethodNode*)receiver_method->ast)->computed) : NULL;
    bool instance_function = false;
    if (incoming && !method && !incoming->home) {
        AstNode* assignment = ast_index_parent(tree, (AstNode*)incoming->ast);
        AstNode* statement = assignment ? ast_index_parent(tree, assignment) : NULL;
        if (assignment && assignment->node_type == AST_NODE_ASSIGN && statement &&
                statement->node_type == AST_NODE_EXPR_STMT &&
                ((AstAssignNode*)assignment)->op == OPERATOR_ASSIGN &&
                ((AstAssignNode*)assignment)->right == (AstNode*)incoming->ast) {
            AstNode* target = ((AstAssignNode*)assignment)->left;
            if (target->node_type == AST_NODE_MEMBER_EXPR) {
                method = member_spelling((AstFieldNode*)target);
                instance_function = method != NULL;
            }
        }
    }
    bool class_constructor = incoming && incoming->home && incoming->id == incoming->home->constructor_id;
    LmdBinding* direct_binding = NULL;
    if (incoming && !method && !incoming->closed_calls) {
        for (int i = 0; i < p->bindings->length; i++) {
            LmdBinding* candidate = (LmdBinding*)p->bindings->data[i];
            if (!candidate->assigned && (candidate->target == incoming ||
                    (class_constructor && class_plan(p, NULL, candidate) == incoming->home))) direct_binding = candidate;
        }
        if (!direct_binding) return false;
        for (AstNodeId i = 0; i < tree->count; i++) {
            AstNode* use = tree->nodes[i];
            if (use->node_type != AST_NODE_IDENT) continue;
            LmdBinding* use_binding = identifier_binding(p, (AstIdentNode*)use);
            if (class_constructor ? class_plan(p, NULL, use_binding) != incoming->home : use_binding != direct_binding) continue;
            AstNode* parent = ast_index_parent(tree, use);
            if (!parent || (parent->node_type != AST_NODE_CALL_EXPR && parent->node_type != AST_NODE_NEW_EXPR) ||
                    ((AstCallNode*)parent)->callee != use) return false;
        }
    }
    if (incoming && incoming->complex_params) return false;
    if (local && (local->intrinsic || (local->reflected_global && !global_scalar) ||
            (!incoming && !global_scalar && local->seed_kinds == K_ANY))) return false;
    if (method) for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* other = tree->nodes[i];
        if (other->node_type == AST_NODE_MAP_PATTERN) return false;

        if (instance_function && (other->node_type == AST_NODE_MEMBER_EXPR || other->node_type == AST_NODE_INDEX_EXPR) &&
                (named(member_spelling((AstFieldNode*)other), "values") || named(member_spelling((AstFieldNode*)other), "entries")))
            return false; // enumerable instance functions can escape through value projections.
        if ((other->node_type == AST_NODE_MEMBER_EXPR || other->node_type == AST_NODE_INDEX_EXPR) &&
                named(member_spelling((AstFieldNode*)other), method->chars)) {
            AstNode* use = ast_index_parent(tree, other);
            if (instance_function && use && use->node_type == AST_NODE_ASSIGN &&
                    ((AstAssignNode*)use)->left == other) continue;
            if (!use || use->node_type != AST_NODE_CALL_EXPR || ((AstCallNode*)use)->callee != other) return false;
        }
    }
    if (node->node_type == AST_NODE_CALL_EXPR && !popped_array) {
        AstCallNode* call = (AstCallNode*)node;
        String* name = call->callee->node_type == AST_NODE_MEMBER_EXPR || call->callee->node_type == AST_NODE_INDEX_EXPR
            ? member_spelling((AstFieldNode*)call->callee) : NULL;
        LmdFunction* direct = direct_target(p, call);
        MvpLmdClass* receiver = name ? property_receiver_class(p, ((AstFieldNode*)call->callee)->object) : NULL;
        if (name && ((mvp_lmd_builtin_method(name) && (!receiver || !receiver->ast)) || named(name, "call") || named(name, "apply") ||
                named(name, "bind") || named(name, "readFileSync"))) return false;
        if (name && p->library) {
            // Native functions sharing a spelling are outside the source method inventory.
            TypeMap* shapes[] = {&p->library->json_shape, &p->library->object.static_shape,
                &p->library->object.prototype_shape, &p->library->array.static_shape,
                &p->library->date.static_shape, &p->library->date.prototype_shape,
                &p->library->regexp.prototype_shape};
            for (TypeMap* shape : shapes)
                if (typemap_shape_lookup_last(shape, name->chars, name->len)) return false;
        }
        bool found = false;
        for (int fi = 1; fi < p->functions->length; fi++) {
            LmdFunction* candidate = (LmdFunction*)p->functions->data[fi];
            if (candidate != direct && (!name || !candidate->home || candidate->ast->node_type != AST_NODE_METHOD ||
                    !named(property_spelling(((AstMethodNode*)candidate->ast)->key, ((AstMethodNode*)candidate->ast)->computed), name->chars))) continue;
            if (candidate != direct && receiver && receiver->ast && !receiver->ast->superclass && candidate->home != receiver) continue;
            if (candidate->ast->is_generator || candidate->ast->is_async) return false;
            found = true;
            if (candidate->ast->body->node_type != AST_NODE_BLOCK) {
                if (!safe(candidate->ast->body)) return false;
                continue;
            }
            for (AstNodeId i = 0; i < tree->count; i++) {
                AstNode* ret = tree->nodes[i];
                if (ret->node_type != AST_NODE_RETURN_STAM) continue;
                AstNode* owner = ast_index_parent(tree, ret);
                while (owner && !function(p, owner)) owner = ast_index_parent(tree, owner);
                if (owner == (AstNode*)candidate->ast && !safe(((AstReturnNode*)ret)->value)) return false;
            }
        }
        if (!found) return false;
        // A same-spelled user store can replace the callable without changing its receiver type.
        if (name) for (AstNodeId i = 0; i < tree->count; i++) {
            AstNode* other = tree->nodes[i];
            if (other->node_type == AST_NODE_PROPERTY && named(property_spelling(
                    ((AstPropertyNode*)other)->key, ((AstPropertyNode*)other)->computed), name->chars)) return false;
            if (other->node_type == AST_NODE_FIELD && named(property_spelling(
                    ((AstClassFieldNode*)other)->key, ((AstClassFieldNode*)other)->computed), name->chars)) return false;
            AstNode* target = other->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)other)->left : NULL;
            if (target && (target->node_type == AST_NODE_MEMBER_EXPR || target->node_type == AST_NODE_INDEX_EXPR) &&
                    named(member_spelling((AstFieldNode*)target), name->chars)) return false;
        }
        return true;
    }
    if (!local && !field && !implicit_name) return false;
    auto array_seed = [&](auto&& seed, AstNode* value, int levels) -> bool {
        if (!levels) return safe(value);
        if (!value) return false;
        if (value->node_type == AST_NODE_CALL_EXPR) {
            AstCallNode* call = (AstCallNode*)value;
            if (call->callee->node_type != AST_NODE_MEMBER_EXPR ||
                    !named(member_spelling((AstFieldNode*)call->callee), "fill") ||
                    call->interp_has_spread_args || !seed(seed, call->arguments, levels - 1)) return false;
            value = ((AstFieldNode*)call->callee)->object;
        }
        if (value->node_type == AST_NODE_ARRAY) {
            for (AstNode* item = ((AstArrayNode*)value)->item; item; item = item->next)
                if (item->node_type != AST_NODE_NULL && !seed(seed, item, levels - 1)) return false;
            return true;
        }
        if (value->node_type != AST_NODE_NEW_EXPR) return false;
        if (p->global_reflection) return false;
        AstCallNode* allocation = (AstCallNode*)value;
        if (allocation->callee->node_type != AST_NODE_IDENT || allocation->interp_has_spread_args) return false;
        LmdBinding* ctor = identifier_binding(p, (AstIdentNode*)allocation->callee);
        if (!ctor || ctor->intrinsic != I_ARRAY) return false;
        for (AstNode* item = allocation->arguments; item; item = item->next)
            if (allocation->arguments->next ? !seed(seed, item, levels - 1) : !safe(item)) return false;
        return true;
    };
    bool seeded = local != NULL || named(field, "length");
    int parameter = 0;
    if (incoming) for (AstNode* formal = incoming->ast->params; formal; formal = formal->next, parameter++)
        if (js_ast_parameter_binding_identifier(formal)->entry == local->entry) break;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* other = tree->nodes[i];
        if (other->node_type == AST_NODE_MAP_PATTERN) return false;
        if (implicit_name && (other->node_type == AST_NODE_ARRAY_PATTERN ||
                (other->node_type == AST_NODE_ASSIGN &&
                 ((AstAssignNode*)other)->left->node_type == AST_NODE_ARRAY))) return false;
        if (local || implicit_name) {
            AstNode* implicit = other->node_type == AST_NODE_FOR_OF_STAM || other->node_type == AST_NODE_FOR_IN_STAM ?
                ((JsForOfNode*)other)->left : NULL;
            if (other->node_type == AST_NODE_ASSIGN) {
                AstNode* left = ((AstAssignNode*)other)->left;
                if (left->node_type == AST_NODE_ARRAY || left->node_type == AST_NODE_ARRAY_PATTERN) implicit = left;
            }
            if (implicit && (implicit->node_type == AST_NODE_ARRAY || implicit->node_type == AST_NODE_ARRAY_PATTERN))
                implicit = ((AstArrayNode*)implicit)->item;
            // Iterator and destructuring writes are not ordinary assignment nodes.
            for (AstNode* item = implicit; item; item = item->next)
                if (matches_local(item)) return false;
        }
        if (global_scalar) {
            // Reflective reads can expose the global through aliases or bulk
            // projections. Named writes to this binding must join its domain.
            if (other->node_type == AST_NODE_FOR_IN_STAM) return false;
            String* name = other->node_type == AST_NODE_PROPERTY ? property_spelling(
                ((AstPropertyNode*)other)->key, ((AstPropertyNode*)other)->computed) :
                other->node_type == AST_NODE_MEMBER_EXPR || other->node_type == AST_NODE_INDEX_EXPR ?
                    member_spelling((AstFieldNode*)other) : NULL;
            if (name && (named(name, local->entry->name->chars) || named(name, "assign") ||
                    named(name, "values") || named(name, "entries") || named(name, "getOwnPropertyDescriptors"))) return false;
        }
        // Named regexp groups, like JSON records, can introduce arbitrary field names.
        if (field && (other->node_type == JS_AST_NODE_REGEX || (other->node_type == AST_NODE_IDENT &&
                identifier_binding(p, (AstIdentNode*)other) == &p->intrinsics[I_REGEXP - 1]))) return false;
        if (field && other->node_type == AST_NODE_IDENT &&
                identifier_binding(p, (AstIdentNode*)other) == &p->intrinsics[I_JSON - 1]) {
            AstNode* use = ast_index_parent(tree, other);
            // stringify cannot introduce foreign fields; parse or an escaped namespace can.
            if (!use || use->node_type != AST_NODE_MEMBER_EXPR ||
                    ((AstFieldNode*)use)->object != other || !named(member_spelling((AstFieldNode*)use), "stringify")) return false;
        }
        if ((indexed_field && (other->node_type == AST_NODE_MEMBER_EXPR || other->node_type == AST_NODE_INDEX_EXPR) &&
                named(member_spelling((AstFieldNode*)other), field->chars)) ||
                (indexed_local && other->node_type == AST_NODE_IDENT && identifier_binding(p, (AstIdentNode*)other) == local)) {
            AstNode* declaration = ast_index_parent(tree, other);
            if (indexed_local && declaration && declaration->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                    ((AstDeclaratorNode*)declaration)->id == other) continue;
            // The backing array must never escape through an alias or callback.
            AstNode* current = other;
            // Every intermediate array stays on the indexed path; aliases can mutate unseen leaves.
            for (int level = 0; level <= indexed_depth; level++) {
                AstNode* use = ast_index_parent(tree, current);
                if (use && use->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)use)->left == current) {
                    if (level == indexed_depth ? !safe(use) : ((AstAssignNode*)use)->op != OPERATOR_ASSIGN ||
                            !array_seed(array_seed, ((AstAssignNode*)use)->right, indexed_depth - level)) return false;
                    if (!level) seeded = true;
                    break;
                }
                if (level == indexed_depth) break;
                if (use && use->node_type == AST_NODE_MEMBER_EXPR && ((AstFieldNode*)use)->object == current &&
                        (named(member_spelling((AstFieldNode*)use), "push") ||
                        (level + 1 == indexed_depth && named(member_spelling((AstFieldNode*)use), "pop")))) {
                    AstNode* consumer = ast_index_parent(tree, use);
                    if (!consumer || consumer->node_type != AST_NODE_CALL_EXPR || ((AstCallNode*)consumer)->callee != use ||
                            ((AstCallNode*)consumer)->interp_has_spread_args) return false;
                    if (named(member_spelling((AstFieldNode*)use), "push"))
                        for (AstNode* argument = ((AstCallNode*)consumer)->arguments; argument; argument = argument->next)
                            if (!array_seed(array_seed, argument, indexed_depth - level - 1)) return false;
                    break;
                }
                if (use && (use->node_type == AST_NODE_MEMBER_EXPR || use->node_type == AST_NODE_INDEX_EXPR) &&
                        ((AstFieldNode*)use)->object == current && named(member_spelling((AstFieldNode*)use), "length")) {
                    AstNode* consumer = ast_index_parent(tree, use);
                    if (consumer && ((consumer->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)consumer)->left == use) ||
                            (consumer->node_type == AST_NODE_UNARY &&
                                (((AstUnaryNode*)consumer)->op == OPERATOR_JS_DELETE ||
                                 ((AstUnaryNode*)consumer)->op == OPERATOR_JS_INCREMENT ||
                                 ((AstUnaryNode*)consumer)->op == OPERATOR_JS_DECREMENT)))) return false;
                    break; // reading length exposes no array alias.
                }
                if (!use || (use->node_type != AST_NODE_MEMBER_EXPR && use->node_type != AST_NODE_INDEX_EXPR) ||
                        ((AstFieldNode*)use)->object != current || !((AstFieldNode*)use)->computed ||
                        !safe(((AstFieldNode*)use)->property)) return false;
                current = use;
            }
        }
        AstNode* target = NULL; AstNode* value = NULL;
        if (other->node_type == AST_NODE_ASSIGN) {
            target = ((AstAssignNode*)other)->left; value = other;
        } else if (other->node_type == AST_NODE_VARIABLE_DECLARATOR) {
            target = ((AstDeclaratorNode*)other)->id; value = ((AstDeclaratorNode*)other)->init;
        } else if (other->node_type == AST_NODE_UNARY &&
                (((AstUnaryNode*)other)->op == OPERATOR_JS_INCREMENT || ((AstUnaryNode*)other)->op == OPERATOR_JS_DECREMENT)) {
            target = ((AstUnaryNode*)other)->operand; value = other;
        }
        // implicit globals have no NameEntry; their closed write inventory still proves key kinds.
        bool matching = local || implicit_name ? matches_local(target) :
            target && (target->node_type == AST_NODE_MEMBER_EXPR || target->node_type == AST_NODE_INDEX_EXPR) &&
                named(member_spelling((AstFieldNode*)target), field->chars);
        if (matching && !indexed_field) {
            seeded = true;
            if (indexed_local ? other->node_type == AST_NODE_VARIABLE_DECLARATOR &&
                    !array_seed(array_seed, value, indexed_depth) : !safe(value)) return false;
        }
        if (field && other->node_type == AST_NODE_PROPERTY) {
            AstPropertyNode* property = (AstPropertyNode*)other;
            String* name = property_spelling(property->key, property->computed);
            if (name && named(name, field->chars)) {
                seeded = true;
                if (indexed_field ? !array_seed(array_seed, property->value, indexed_depth) : !safe(property->value)) return false;
            }
        }
        if (field && other->node_type == AST_NODE_METHOD &&
                named(property_spelling(((AstMethodNode*)other)->key, ((AstMethodNode*)other)->computed), field->chars)) return false;
        if (field && other->node_type == AST_NODE_FIELD) {
            AstClassFieldNode* member = (AstClassFieldNode*)other;
            if (!member->computed && member->key->node_type == AST_NODE_IDENT &&
                    named(((AstIdentNode*)member->key)->name, field->chars)) {
                seeded = true;
                if (indexed_field ? !array_seed(array_seed, member->value, indexed_depth) : !safe(member->value)) return false;
            }
        }
        if (!incoming) continue;
        if (other->node_type != AST_NODE_CALL_EXPR && other->node_type != AST_NODE_NEW_EXPR) continue;
        AstCallNode* call = (AstCallNode*)other;
        bool match = method ? (call->callee->node_type == AST_NODE_MEMBER_EXPR || call->callee->node_type == AST_NODE_INDEX_EXPR) &&
            named(member_spelling((AstFieldNode*)call->callee), method->chars) : class_constructor ?
            call->callee->node_type == AST_NODE_IDENT && class_plan(p, NULL,
                identifier_binding(p, (AstIdentNode*)call->callee)) == incoming->home : direct_target(p, call) == incoming;
        if (!match) continue;
        if (method && incoming->home) {
            MvpLmdClass* actual = property_receiver_class(p, ((AstFieldNode*)call->callee)->object);
            // A known unrelated nominal family cannot invoke this method through the same spelling.
            bool related = !actual;
            for (int level = 0; actual && level < 16; level++) {
                if (actual == incoming->home) { related = true; break; }
                if (!actual->ast || !actual->ast->superclass) break;
                MvpLmdClass* base = property_receiver_class(p, actual->ast->superclass);
                if (!base) { related = true; break; }
                actual = base;
            }
            if (!related) continue;
        }
        if (call->interp_has_spread_args) return false;
        AstNode* argument = call->arguments;
        for (int j = 0; argument && j < parameter; j++) argument = argument->next;
        if (!safe(argument)) return false;
    }
    return seeded;
}
// An Array prototype cannot supply a user-only class method unless a visible
// named store installed it. The consumer either calls an element's method or
// throws; it cannot retain a builtin prototype/constructor for a later mutation.
bool computed_read_is_observation(MvpLmdProgram* p, AstFieldNode* member) {
    const AstIndex* tree = &p->frontend->ast_index;
    AstNode* declaration = ast_index_parent(tree, (AstNode*)member);
    if (declaration && declaration->node_type == AST_NODE_BINARY &&
            (((AstBinaryNode*)declaration)->op == OPERATOR_JS_STRICT_EQ ||
             ((AstBinaryNode*)declaration)->op == OPERATOR_JS_STRICT_NE)) return true;
    if (declaration && declaration->node_type == AST_NODE_UNARY &&
            (((AstUnaryNode*)declaration)->op == OPERATOR_JS_TYPEOF ||
             ((AstUnaryNode*)declaration)->op == OPERATOR_NOT || ((AstUnaryNode*)declaration)->op == OPERATOR_JS_VOID)) return true;
    if (kind(p, member->object) != K_ARRAY && (!p->library ||
            property_receiver_class(p, member->object) != &p->library->array)) return false;
    LmdBinding* value = NULL;
    if (declaration && declaration->node_type == AST_NODE_VARIABLE_DECLARATOR) {
        if (((AstDeclaratorNode*)declaration)->init != (AstNode*)member ||
                ((AstDeclaratorNode*)declaration)->id->node_type != AST_NODE_IDENT) return false;
        value = identifier_binding(p, (AstIdentNode*)((AstDeclaratorNode*)declaration)->id);
        if (!value || value->writes != 1 || value->captured || value->reflected_global) return false;
    }
    bool used = false;
    for (AstNodeId i = 0; i < (value ? tree->count : 1); i++) {
        AstNode* use = value ? tree->nodes[i] : (AstNode*)member;
        if (value && (use->node_type != AST_NODE_IDENT || identifier_binding(p, (AstIdentNode*)use) != value ||
                use == ((AstDeclaratorNode*)declaration)->id)) continue;
        AstNode* parent = ast_index_parent(tree, use);
        if (!parent || (parent->node_type != AST_NODE_MEMBER_EXPR && parent->node_type != AST_NODE_INDEX_EXPR) ||
                ((AstFieldNode*)parent)->object != use) return false;
        String* name = member_spelling((AstFieldNode*)parent);
        AstNode* call = ast_index_parent(tree, parent);
        if (!name || named(name, "constructor") || mvp_lmd_builtin_method(name) ||
                !call || call->node_type != AST_NODE_CALL_EXPR || ((AstCallNode*)call)->callee != parent) return false;
        bool declared = false;
        for (int fi = 1; fi < p->functions->length; fi++) {
            LmdFunction* method = (LmdFunction*)p->functions->data[fi];
            if (method->home && method->ast->node_type == AST_NODE_METHOD &&
                    named(property_spelling(((AstMethodNode*)method->ast)->key, false), name->chars)) declared = true;
        }
        if (!declared) return false;
        for (AstNodeId j = 0; j < tree->count; j++) {
            AstNode* n = tree->nodes[j];
            if (n->node_type != AST_NODE_ASSIGN) continue;
            AstNode* target = ((AstAssignNode*)n)->left;
            if ((target->node_type == AST_NODE_MEMBER_EXPR || target->node_type == AST_NODE_INDEX_EXPR) &&
                    named(member_spelling((AstFieldNode*)target), name->chars)) return false;
        }
        used = true;
    }
    return used;
}
// fixed prototype proofs require a passive, nonescaping setup.
bool fixed_prototype_setup(MvpLmdProgram* p) {
    const AstIndex* tree = &p->frontend->ast_index;
    auto same = [&](auto&& equal, AstNode* a, AstNode* b, int depth) -> bool {
        if (!a || !b || depth == 16) return false;
        if (a->node_type == AST_NODE_IDENT && b->node_type == AST_NODE_IDENT)
            return identifier_binding(p, (AstIdentNode*)a) &&
                identifier_binding(p, (AstIdentNode*)a) == identifier_binding(p, (AstIdentNode*)b);
        if ((a->node_type != AST_NODE_MEMBER_EXPR && a->node_type != AST_NODE_INDEX_EXPR) ||
                (b->node_type != AST_NODE_MEMBER_EXPR && b->node_type != AST_NODE_INDEX_EXPR)) return false;
        String* x = member_spelling((AstFieldNode*)a), *y = member_spelling((AstFieldNode*)b);
        return x && y && x->len == y->len && !memcmp(x->chars, y->chars, x->len) &&
            equal(equal, ((AstFieldNode*)a)->object, ((AstFieldNode*)b)->object, depth + 1);
    };
    auto constructor = [&](auto&& fixed, AstNode* owner, int depth) -> bool {
        if (!owner || depth == 16) return false;
        if (owner->node_type == AST_NODE_IDENT) {
            LmdBinding* binding = identifier_binding(p, (AstIdentNode*)owner);
            return binding && !binding->assigned && (!binding->reflected_global || binding->fixed_global) && binding->target &&
                !binding->target->home && !binding->target->ast->is_generator && !binding->target->ast->is_async;
        }
        if (owner->node_type != AST_NODE_MEMBER_EXPR || !member_spelling((AstFieldNode*)owner) ||
                !fixed(fixed, ((AstFieldNode*)owner)->object, depth + 1)) return false;
        int definitions = 0;
        for (AstNodeId i = 0; i < tree->count; i++) {
            AstNode* node = tree->nodes[i];
            AstNode* target = node->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)node)->left :
                node->node_type == AST_NODE_UNARY ? ((AstUnaryNode*)node)->operand : NULL;
            if (!same(same, owner, target, 0)) continue;
            if (node->node_type != AST_NODE_ASSIGN || ((AstAssignNode*)node)->op != OPERATOR_ASSIGN ||
                    ((AstAssignNode*)node)->right->node_type != AST_NODE_FUNC_EXPR) return false;
            AstNode* statement = ast_index_parent(tree, node);
            if (!statement || statement->node_type != AST_NODE_EXPR_STMT ||
                    ast_index_parent(tree, statement) != p->frontend->ast_root ||
                    statement->source_span.start_byte >= owner->source_span.start_byte) return false;
            definitions++;
        }
        return definitions == 1;
    };
    uint32_t last = 0;
    bool any = false;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        if ((node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) ||
                !named(member_spelling((AstFieldNode*)node), "prototype")) continue;
        if (p->global_reflection && !p->global_mutations_closed) return false;
        AstNode* member = ast_index_parent(tree, node);
        if (!member || member->node_type != AST_NODE_MEMBER_EXPR || ((AstFieldNode*)member)->object != node ||
                !member_spelling((AstFieldNode*)member) || named(member_spelling((AstFieldNode*)member), "constructor")) return false;
        AstNode* owner = ((AstFieldNode*)node)->object;
        LmdBinding* builtin = owner->node_type == AST_NODE_IDENT ? identifier_binding(p, (AstIdentNode*)owner) : NULL;
        TypeMap* native = p->library && builtin ?
            builtin->intrinsic == I_OBJECT ? &p->library->object.prototype_shape :
            builtin->intrinsic == I_REGEXP ? &p->library->regexp.prototype_shape : NULL : NULL;
        if (native) {
            String* name = member_spelling((AstFieldNode*)member);
            ShapeEntry* field = typemap_hash_lookup(native, name->chars, name->len);
            AstNode* forwarding = ast_index_parent(tree, member);
            if (!field || field->type->type_id != LMD_TYPE_FUNC || (field->flags & JSPD_IS_ACCESSOR) ||
                    !forwarding || forwarding->node_type != AST_NODE_MEMBER_EXPR ||
                    ((AstFieldNode*)forwarding)->object != member) return false;
            String* operation = member_spelling((AstFieldNode*)forwarding);
            AstNode* call = ast_index_parent(tree, forwarding);
            // borrowing a native method does not expose its owning prototype;
            // every other prototype use and computed escape still needs its own proof.
            if ((!named(operation, "call") && !named(operation, "apply") && !named(operation, "bind")) ||
                    !call || call->node_type != AST_NODE_CALL_EXPR || ((AstCallNode*)call)->callee != forwarding) return false;
            continue;
        }
        any = true;
        if (!constructor(constructor, owner, 0)) return false;
        AstNode* assignment = ast_index_parent(tree, member);
        if (!assignment || assignment->node_type != AST_NODE_ASSIGN || ((AstAssignNode*)assignment)->left != member ||
                ((AstAssignNode*)assignment)->op != OPERATOR_ASSIGN) return false;
        AstNode* statement = ast_index_parent(tree, assignment);
        if (!statement || statement->node_type != AST_NODE_EXPR_STMT ||
                ast_index_parent(tree, statement) != p->frontend->ast_root) return false;
        if (statement->source_span.start_byte > last) last = statement->source_span.start_byte;
    }
    if (!any) return true;
    auto passive = [&](auto&& safe, AstNode* node, int depth) -> bool {
        if (!node) return true;
        if (depth == 32) return false;
        auto visit = [&](AstNode* value) { return safe(safe, value, depth + 1); };
        switch (node->node_type) {
        case AST_NODE_LITERAL: case AST_NODE_IDENT: case AST_NODE_NULL:
        case AST_NODE_FUNC: case AST_NODE_FUNC_EXPR: case AST_NODE_ARROW_FUNC: return true;
        case AST_NODE_EXPR_STMT: return visit(((AstExprStmtNode*)node)->expression);
        case AST_NODE_VARIABLE_DECLARATOR: return visit(((AstDeclaratorNode*)node)->init);
        case AST_NODE_RETURN_STAM: return visit(((AstReturnNode*)node)->value);
        case AST_NODE_VAR_STAM: case AST_NODE_BLOCK: case AST_NODE_ARRAY: {
            AstNode* first = node->node_type == AST_NODE_VAR_STAM ? ((AstVarDeclNode*)node)->declarations :
                node->node_type == AST_NODE_BLOCK ? ((AstBlockNode*)node)->statements : ((AstArrayNode*)node)->item;
            for (AstNode* child = first; child; child = child->next) if (!visit(child)) return false;
            return true;
        }
        case AST_NODE_MAP: case AST_NODE_OBJECT_LITERAL:
            for (AstNode* property = ((AstMapNode*)node)->properties; property; property = property->next) {
                if (property->node_type != AST_NODE_PROPERTY) return false;
                AstPropertyNode* field = (AstPropertyNode*)property;
                if (field->is_getter || field->is_setter || (field->computed && !visit(field->key)) || !visit(field->value)) return false;
            }
            return true;
        case AST_NODE_CALL_EXPR: {
            AstCallNode* call = (AstCallNode*)node;
            if (call->arguments || call->interp_has_spread_args || call->callee->node_type != AST_NODE_FUNC_EXPR) return false;
            AstFuncNode* function = (AstFuncNode*)call->callee;
            return !function->params && !function->is_generator && !function->is_async && visit(function->body);
        }
        case AST_NODE_NEW_EXPR: {
            AstCallNode* call = (AstCallNode*)node;
            LmdBinding* target = call->callee->node_type == AST_NODE_IDENT ?
                identifier_binding(p, (AstIdentNode*)call->callee) : NULL;
            // Reuse construction analysis for the intrinsic Array allocator;
            // user constructors can observe inherited members during setup.
            return target && target->intrinsic == I_ARRAY &&
                constructor_layout_reusable(p, node, true, true);
        }
        case AST_NODE_ASSIGN: {
            AstAssignNode* assignment = (AstAssignNode*)node;
            if (assignment->op != OPERATOR_ASSIGN || !visit(assignment->right)) return false;
            AstNode* target = assignment->left;
            if (target->node_type == AST_NODE_IDENT) return true;
            if (target->node_type != AST_NODE_MEMBER_EXPR) return false;
            AstNode* owner = ((AstFieldNode*)target)->object;
            if (owner->node_type == AST_NODE_MEMBER_EXPR && named(member_spelling((AstFieldNode*)owner), "prototype"))
                owner = ((AstFieldNode*)owner)->object;
            return constructor(constructor, owner, 0);
        }
        default: return false;
        }
    };
    for (AstNode* statement = ((AstScript*)p->frontend->ast_root)->body; statement &&
            statement->source_span.start_byte <= last; statement = statement->next)
        if (!passive(passive, statement, 0)) {
            log_debug("js mvp prototype setup: observable statement at byte %u", statement->source_span.start_byte);
            return false;
        }
    return true;
}
// Reflection publishes a binding; only writes or reflective escapes invalidate its function identity.
void plan_fixed_global_bindings(MvpLmdProgram* p) {
    if (!p->global_reflection || p->dynamic_source || p->property_callbacks || p->global_mutations_closed) return;
    const AstIndex* tree = &p->frontend->ast_index;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        if (node->node_type == AST_NODE_MAP_PATTERN || node->node_type == AST_NODE_ARRAY_PATTERN ||
                node->node_type == AST_NODE_SPREAD) return;
        // iteration can write a global alias or an intrinsic method without an assignment node.
        if ((node->node_type == AST_NODE_FOR_IN_STAM || node->node_type == AST_NODE_FOR_OF_STAM) &&
                ((JsForOfNode*)node)->left->node_type != AST_NODE_IDENT) return;
        if (node->node_type == AST_NODE_IDENT) {
            AstNode* parent = ast_index_parent(tree, node);
            if (!js_ast_fact_walk_skips_child(parent, node) &&
                    named(((AstIdentNode*)node)->name, "require")) return;
            bool write = parent && ((parent->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)parent)->left == node) ||
                parent->node_type == AST_NODE_UNARY || parent->node_type == AST_NODE_FOR_IN_STAM ||
                parent->node_type == AST_NODE_FOR_OF_STAM);
            LmdBinding* b = identifier_binding(p, (AstIdentNode*)node);
            if (write && b && b->reflected_intrinsic) return;
        }
        if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
        AstFieldNode* member = (AstFieldNode*)node;
        String* key = member_spelling(member);
        // These operations can write arbitrary names or recover a dynamic-code constructor through aliases.
        if (named(key, "assign") || named(key, "constructor") || named(key, "__defineGetter__") ||
                named(key, "__defineSetter__")) return;
        // A global alias must not recover a builtin that bypassed the ordinary intrinsic escape inventory.
        for (const char* intrinsic : intrinsic_names) if (named(key, intrinsic)) return;
        AstNode* parent = ast_index_parent(tree, node);
        bool write = parent && ((parent->node_type == AST_NODE_ASSIGN && ((AstAssignNode*)parent)->left == node) ||
            parent->node_type == AST_NODE_UNARY);
        if (write && key) {
            const JsBuiltinOwner owners[] = {JS_BUILTIN_OWNER_MATH_METHOD, JS_BUILTIN_OWNER_STRING_STATIC_METHOD,
                JS_BUILTIN_OWNER_NUMBER_STATIC_METHOD, JS_BUILTIN_OWNER_OBJECT_STATIC_METHOD, JS_BUILTIN_OWNER_ARRAY_STATIC_METHOD};
            for (JsBuiltinOwner owner : owners)
                if (js_builtin_catalog_find(owner, key->chars, key->len)) return;
        }
    }
    LmdBinding* reflected[I_COUNT] = {};
    for (AstNodeId i = 0; i < tree->count; i++) {
        LmdBinding* b = p->intrinsic_uses[i];
        if (b && b->reflected_intrinsic) {
            reflected[b->reflected_intrinsic] = b;
            p->intrinsic_uses[i] = &p->intrinsics[b->reflected_intrinsic - 1];
        }
    }
    bool math_observed = p->math_observed, primitive_overrides = p->primitive_method_overrides;
    p->math_observed = p->global_math_observed;
    p->primitive_method_overrides = p->global_primitive_method_overrides;
    // Prove the restored domains inductively: every possible computed lookup must exclude
    // builtin/global names. A failed proof restores all original bindings and facts.
    reset_representation_facts(p); representation_pass(p);
    bool safe = !p->diagnostic[0];
    for (AstNodeId i = 0; safe && i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
        AstFieldNode* member = (AstFieldNode*)node;
        String* key = member_spelling(member);
        if (!key) {
            AstNode* path[48];
            safe = primitive_property_key(p, member->property, path);
        }
    }
    if (!safe) {
        for (AstNodeId i = 0; i < tree->count; i++) {
            LmdBinding* b = p->intrinsic_uses[i];
            if (b && b->intrinsic && reflected[b->intrinsic]) p->intrinsic_uses[i] = reflected[b->intrinsic];
        }
        p->math_observed = math_observed; p->primitive_method_overrides = primitive_overrides;
        reset_representation_facts(p); representation_pass(p);
        return;
    }
    p->global_mutations_closed = true;
    bool changed = false;
    bool projects_values = false;
    for (AstNodeId i = 0; i < tree->count; i++) {
        AstNode* node = tree->nodes[i];
        if (node->node_type != AST_NODE_MEMBER_EXPR && node->node_type != AST_NODE_INDEX_EXPR) continue;
        String* key = member_spelling((AstFieldNode*)node);
        projects_values |= named(key, "values") || named(key, "entries");
    }
    for (int i = 0; i < p->bindings->length; i++) {
        LmdBinding* b = (LmdBinding*)p->bindings->data[i];
        if (!b->reflected_global || !b->entry->scope || b->implicit_write || b->entry->is_annex_b_companion) continue;
        String* name = b->entry->name;
        bool intrinsic = false;
        for (const char* builtin : intrinsic_names) intrinsic |= named(name, builtin);
        if (intrinsic) continue; // var declarations can initially observe the existing builtin value.
        // Native array-like operations may write their own field names without an explicit source store.
        if (native_property_matches(p, [&](const char* bytes, size_t length) {
                return name->len == length && !memcmp(name->chars, bytes, length);
            })) continue;
        bool written = false, observed = b->source_observed || projects_values;
        for (AstNodeId j = 0; j < tree->count; j++) {
            AstNode* node = tree->nodes[j];
            if ((node->node_type == AST_NODE_MEMBER_EXPR || node->node_type == AST_NODE_INDEX_EXPR) &&
                    named(member_spelling((AstFieldNode*)node), name->chars)) observed = true;
            AstNode* target = node->node_type == AST_NODE_ASSIGN ? ((AstAssignNode*)node)->left :
                node->node_type == AST_NODE_UNARY ? ((AstUnaryNode*)node)->operand : NULL;
            if (target && (target->node_type == AST_NODE_MEMBER_EXPR || target->node_type == AST_NODE_INDEX_EXPR) &&
                    named(member_spelling((AstFieldNode*)target), name->chars)) { written = true; break; }
        }
        if (!written) {
            b->fixed_global = true; b->assigned = b->source_assigned;
            // A reflected var exists before its initializer, even when a function reads it early.
            b->seed_kinds = b->source_kinds | (b->target ? 0 : K_UNDEFINED);
            b->closed_global = b->target && !observed && !b->assigned;
            if (b->closed_global) b->target->reflected_entry = true;
            changed = true;
        }
    }
    if (changed) { reset_representation_facts(p); representation_pass(p); }
}
bool shape_union(LmdShapeSet* target, LmdShapeSet incoming) {
    bool changed = false;
    for (int i = 0; i < incoming.count; i++) {
        bool present = false;
        for (int j = 0; j < target->count; j++) present |= target->plans[j] == incoming.plans[i];
        if (!present && target->count < 4) {
            target->plans[target->count++] = incoming.plans[i]; changed = true;
        }
    }
    return changed;
}
LmdShapeSet object_shapes(MvpLmdProgram* p, AstNode* node, int depth) {
    if (!node || depth >= 16) return {};
    // a constructor template describes its instances, never the function value itself.
    if (node->node_type == AST_NODE_FUNC || node->node_type == AST_NODE_FUNC_EXPR) return {};
    if (node->node_type == AST_NODE_IDENT) {
        LmdBinding* b = identifier_binding(p, (AstIdentNode*)node);
        return b && !b->reflected_global ? b->shapes : LmdShapeSet{};
    }
    if (node->node_type == AST_NODE_CALL_EXPR) {
        LmdFunction* f = direct_target(p, (AstCallNode*)node);
        return f ? f->shapes : LmdShapeSet{};
    }
    if (node->node_type == AST_NODE_MEMBER_EXPR) {
        AstFieldNode* field = (AstFieldNode*)node;
        if (field->computed) return {};
        String* key = ((AstIdentNode*)field->property)->name;
        LmdShapeSet owners = object_shapes(p, field->object, depth + 1), result = {};
        for (int i = 0; i < owners.count; i++) {
            if (owners.plans[i]->constructor) continue;
            for (AstNode* e = ((AstMapNode*)owners.plans[i]->literal)->properties; e; e = e->next) {
                AstPropertyNode* prop = (AstPropertyNode*)e;
                String* name = ((AstIdentNode*)prop->key)->name;
                if (key->len == name->len && !memcmp(key->chars, name->chars, key->len))
                    shape_union(&result, object_shapes(p, prop->value, depth + 1));
            }
        }
        return result;
    }
    if (node->node_type == AST_NODE_CONDITIONAL_EXPR) {
        LmdShapeSet result = object_shapes(p, ((AstIfNode*)node)->then, depth + 1);
        shape_union(&result, object_shapes(p, ((AstIfNode*)node)->otherwise, depth + 1));
        return result;
    }
    for (int i = 0; p->objects && i < p->objects->length; i++) {
        LmdObjectPlan* plan = (LmdObjectPlan*)p->objects->data[i];
        if (plan->literal == node) return {1, {plan}};
    }
    return {};
}
LmdObjectPlan* object_plan(MvpLmdProgram* p, AstNode* node, bool constructor) {
    if (constructor) {
        for (int i = 0; p->objects && i < p->objects->length; i++) {
            LmdObjectPlan* plan = (LmdObjectPlan*)p->objects->data[i];
            if (plan->literal == node) return plan;
        }
        return NULL;
    }
    if (node && node->node_type == AST_NODE_CALL_EXPR) {
        LmdFunction* f = direct_target(p, (AstCallNode*)node);
        if (f && f->scalar_factory) for (int i = 0; i < p->objects->length; i++) {
            LmdObjectPlan* plan = (LmdObjectPlan*)p->objects->data[i];
            if (plan->literal == node) return plan;
        }
    }
    return object_shapes(p, node).plans[0];
}
LmdScalarFactoryPlan* scalar_factory_plan(LmdObjectPlan* plan) {
    // only call-based constructor plans allocate this extension; ordinary object plans stay compact.
    return plan && plan->constructor && plan->literal->node_type == AST_NODE_CALL_EXPR
        ? (LmdScalarFactoryPlan*)plan : NULL;
}
static LmdScalarField* scalar_field(MvpLmdProgram* p, AstNode* node) {
    AstFieldNode* member = (AstFieldNode*)node;
    if (member->computed || member->object->node_type != AST_NODE_IDENT) return NULL;
    LmdBinding* b = identifier_binding(p, (AstIdentNode*)member->object);
    LmdObjectPlan* plan = b && !b->reflected_global ? b->shape_hint : NULL;
    if (!plan || plan->scalar_binding != b) return NULL;
    String* key = ((AstIdentNode*)member->property)->name;
    ShapeEntry* field = typemap_hash_lookup(plan->blueprint, key->chars, key->len);
    int i = 0;
    FOR_EACH_MAP_FIELD(plan->blueprint, entry) {
        if (entry == field) return &plan->scalar_fields[i];
        i++;
    }
    return NULL;
}
static AstNode* scalar_field_initializer(MvpLmdProgram* p, AstNode* node) {
    LmdScalarField* field = scalar_field(p, node);
    return field && !field->written ? field->initializer : NULL;
}
Operator compound_operator(Operator op) {
    static const Operator operations[] = {OPERATOR_ADD, OPERATOR_SUB, OPERATOR_MUL,
        OPERATOR_DIV, OPERATOR_MOD, OPERATOR_JS_EXP, OPERATOR_JS_BIT_AND,
        OPERATOR_JS_BIT_OR, OPERATOR_JS_BIT_XOR, OPERATOR_JS_LSHIFT,
        OPERATOR_JS_RSHIFT, OPERATOR_JS_URSHIFT};
    // logical assignments have no eager arithmetic operation in the range planner.
    return op >= OPERATOR_JS_ADD_ASSIGN && op <= OPERATOR_JS_URSHIFT_ASSIGN
        ? operations[op - OPERATOR_JS_ADD_ASSIGN] : op;
}
} // namespace js_mir_plan
