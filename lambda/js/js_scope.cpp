#include "js_transpiler.hpp"
#include "lib/log.h"
#include "lib/mempool.h"
#include <cstring>

// Scope management functions

static ScopeKind js_scope_type_to_scope_kind(JsScopeType scope_type) {
    switch (scope_type) {
    case JS_SCOPE_GLOBAL: return SCOPE_KIND_GLOBAL;
    case JS_SCOPE_MODULE: return SCOPE_KIND_MODULE;
    case JS_SCOPE_FUNCTION: return SCOPE_KIND_FUNCTION;
    case JS_SCOPE_BLOCK:
    default:
        return SCOPE_KIND_BLOCK;
    }
}

JsScope* js_scope_create(JsTranspiler* tp, JsScopeType scope_type, JsScope* parent) {
    JsScope* scope = (JsScope*)pool_alloc(tp->pool, sizeof(JsScope));
    memset(scope, 0, sizeof(JsScope));

    scope->kind = js_scope_type_to_scope_kind(scope_type);
    scope->parent = parent;
    scope->strict = parent ? parent->strict : tp->strict_mode;

    return scope;
}

static bool js_scope_entry_matches_node(const NameEntry* entry,
        const JsAstNode* node) {
    if (!entry || !entry->node || !node) return false;
    if (entry->node->source_span.start_byte == node->source_span.start_byte &&
            entry->node->source_span.end_byte == node->source_span.end_byte) {
        return true;
    }
    // A predeclared destructuring name is represented by one placeholder for
    // its declarator; the real binding identifier lives inside that span.
    return entry->node->node_type == AST_NODE_IDENT &&
        entry->node->source_span.start_byte <= node->source_span.start_byte &&
        entry->node->source_span.end_byte >= node->source_span.end_byte;
}

NameEntry* js_scope_lookup(JsTranspiler* tp, String* name) {
    // share one hash across indexed ancestors during binding. Lowering uses binding IDs.
    return name_scope_lookup_chain(tp ? tp->current_scope : NULL, name);
}

NameEntry* js_scope_define_in_scope(JsTranspiler* tp, JsScope* target_scope,
        String* name, JsAstNode* node, JsVarKind kind) {
    if (!target_scope) {
        target_scope = tp->global_scope;
    }

    NameEntry* existing = name_scope_lookup_name(target_scope, name);

    // Function-scoped var declarations are one hoisted binding even when the
    // source contains several declarations or a declaration is pre-scanned.
    if (existing && kind == JS_VAR_VAR && !existing->is_lexical) {
        if (js_scope_entry_matches_node(existing, node)) {
            existing->node = (AstNode*)node;
        }
        // an ordinary declaration makes an Annex-B companion a real var; the
        // companion path re-marks only a binding it newly created.
        existing->is_annex_b_companion = false;
        return existing;
    }

    // Check for redeclaration in strict mode or with let/const
    if (target_scope->strict || kind != JS_VAR_VAR || (existing && existing->is_lexical)) {
        if (existing) {
            bool annex_b_duplicate_block_function = !target_scope->strict &&
                target_scope->kind == SCOPE_KIND_BLOCK &&
                !target_scope->is_function_body && kind == JS_VAR_LET &&
                existing->is_lexical &&
                existing->node->node_type == AST_NODE_FUNC &&
                node->node_type == AST_NODE_FUNC &&
                !((JsFunctionNode*)existing->node)->is_async && !((JsFunctionNode*)existing->node)->is_generator &&
                !((JsFunctionNode*)node)->is_async && !((JsFunctionNode*)node)->is_generator;
            if (annex_b_duplicate_block_function) {
                // Annex B.3.3.4 permits sloppy block-only function duplicates.
                existing->node = (AstNode*)node;
                return existing;
            }
            if (js_scope_entry_matches_node(existing, node)) {
                existing->node = (AstNode*)node;
                return existing;
            }
            char message[320];
            snprintf(message, sizeof(message),
                "Identifier '%.*s' has already been declared in this scope",
                (int)name->len, name->chars);
            js_syntax_error(tp, node->source_span, message);
            tp->binding_error_count++;
            return existing;
        }
    }

    if (target_scope->binding_slots_planned) {
        log_error("js-scope: attempted to define a binding after slot planning");
        if (tp) tp->has_errors = true;
        return NULL;
    }

    // Create new name entry
    NameEntry* entry = (NameEntry*)pool_alloc(tp->pool, sizeof(NameEntry));
    memset(entry, 0, sizeof(NameEntry));
    entry->name = name;
    entry->node = (AstNode*)node;
    entry->scope = target_scope;
    entry->is_mutable = (kind != JS_VAR_CONST);
    entry->is_const = (kind == JS_VAR_CONST);
    entry->is_lexical = (kind != JS_VAR_VAR);
    entry->tdz_active = entry->is_lexical;

    if (!name_scope_append(tp->pool, target_scope, entry)) {
        log_error("js-scope: failed to index lexical binding");
        if (tp) tp->has_errors = true;
        return NULL;
    }
    log_debug("Defined JavaScript variable '%.*s' in scope type %d",
             (int)name->len, name->chars, target_scope->kind);
    return entry;
}

NameEntry* js_scope_define(JsTranspiler* tp, String* name, JsAstNode* node, JsVarKind kind) {
    JsScope* target_scope = tp->current_scope;

    // var declarations are function-scoped, let/const are block-scoped
    if (kind == JS_VAR_VAR) {
        // Annex B.3.5 keeps a var whose name matches a simple catch parameter
        // in the handler environment. Walk only the current var-declaration
        // region, so a nested function still starts a new var scope.
        for (JsScope* scope = target_scope; scope; scope = scope->parent) {
            NameEntry* entry = name_scope_lookup_name(scope, name);
            if (scope->allows_legacy_var_redeclaration) {
                if (entry && entry->is_lexical) return entry;
            }
            // hoisting a var cannot cross a lexical declaration in its enclosing block.
            if (entry && entry->is_lexical && scope->kind == SCOPE_KIND_BLOCK)
                return js_scope_define_in_scope(tp, scope, name, node, kind);
            if (scope->kind != SCOPE_KIND_BLOCK) break;
        }

        // Find the nearest function scope or global scope
        while (target_scope && target_scope->kind == SCOPE_KIND_BLOCK) {
            target_scope = target_scope->parent;
        }
    }
    return js_scope_define_in_scope(tp, target_scope, name, node, kind);
}

void js_record_interp_import(JsTranspiler* tp, String* local,
        String* source, String* export_name, bool namespace_import) {
    if (!tp || !local || !source || (!namespace_import && !export_name)) return;
    JsInterpModuleBinding* binding = (JsInterpModuleBinding*)pool_calloc(tp->pool,
        sizeof(JsInterpModuleBinding));
    if (!binding) return;
    binding->local_name = local;
    binding->source = source;
    binding->export_name = export_name;
    binding->kind = JS_INTERP_MODULE_BINDING_IMPORT;
    binding->namespace_binding = namespace_import;
    binding->next = tp->interp_imports;
    tp->interp_imports = binding;
}

void js_record_interp_export(JsTranspiler* tp, String* local,
        String* export_name, String* source, bool namespace_export,
        bool star_export) {
    if (!tp || !local || !export_name) return;
    JsInterpModuleBinding* binding = (JsInterpModuleBinding*)pool_calloc(tp->pool,
        sizeof(JsInterpModuleBinding));
    if (!binding) return;
    binding->local_name = local;
    binding->export_name = export_name;
    binding->source = source;
    binding->kind = JS_INTERP_MODULE_BINDING_EXPORT;
    binding->namespace_binding = namespace_export;
    binding->star_export = star_export;
    binding->next = tp->interp_exports;
    tp->interp_exports = binding;
}
