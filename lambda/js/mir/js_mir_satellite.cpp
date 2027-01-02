// D8.2.4, D8.4.5. An admitted selection owns only its compiler scratch.
// The original index, module cells and callable identity stay with T0.
#include "js_mir_internal.h"

static int compare_binding_ids(const void* left, const void* right) {
    AstBindingId a = *(const AstBindingId*)left, b = *(const AstBindingId*)right;
    return (a > b) - (a < b);
}

StrBuf* mvp_lmd_select_satellite(MvpLmdSelection* selection) {
    JsScript* script = selection->script;
    AstIndex* index = &script->ast_index;
    AstFunctionId root = selection->function_id;
    if (root >= index->function_count || !index->function_reference_offsets) return NULL;
    auto* definition = (AstFuncNode*)index->functions[root].node;
    bool loop = selection->tail_start != 0;
    // Dense functions and references are published in structural preorder.
    // Include nested helpers even if they alone read an external binding.
    AstFunctionId end = root + 1;
    selection->functions = 1;
    while (end < index->function_count && index->functions[end].first_node < index->functions[root].end_node) {
        if (index->functions[end].node->source_span.start_byte >= selection->tail_start)
            selection->functions++;
        end++;
    }
    uint32_t first = index->function_reference_offsets[root];
    uint32_t limit = index->function_reference_offsets[end];
    selection->references = limit - first;
    AstBindingId local[32];
    AstBindingId* ids = selection->references <= 32 ? local :
        (AstBindingId*)mem_alloc(sizeof(AstBindingId) * selection->references, MEM_CAT_TEMP);
    if (!ids) return NULL;
    uint32_t count = 0;
    for (uint32_t i = first; i < limit; i++) {
        const AstFunctionReference& ref = index->function_references[i];
        if (loop && index->nodes[ref.node_id]->source_span.start_byte < selection->tail_start) continue;
        NameEntry* entry = index->bindings[ref.binding_id];
        if (entry->scope == script->global_scope) {
            if (!loop && definition->node_type == AST_NODE_FUNC && entry == definition->entry) continue;
        } else if (loop || !js_interp_p2_is_body_capture(script, root, entry)) continue;
        ids[count++] = ref.binding_id;
    }
    if (count > 1) qsort(ids, count, sizeof(AstBindingId), compare_binding_ids);
    StrBuf* source = strbuf_new();
    if (source) {
        if (script->strict_mode || definition->node_type == AST_NODE_METHOD ||
                (definition->vars && definition->vars->strict))
            strbuf_append_str(source, "'use strict';\n");
        for (uint32_t i = 0; i < count; i++) {
            if (i && ids[i] == ids[i - 1]) continue;
            NameEntry* entry = index->bindings[ids[i]];
            bool lexical = entry->scope != script->global_scope || entry->is_lexical;
            strbuf_append_str(source, lexical ? "let " : "var ");
            strbuf_append_str_n(source, entry->name->chars, entry->name->len);
            strbuf_append_str(source, ";\n");
        }
    }
    if (ids != local) mem_free(ids);
    return source;
}

Item mvp_lmd_compile_function_satellite(Runtime* runtime, JsScript* script, uint32_t function_id, bool numeric_recursion) {
    if (!runtime || !script || function_id >= script->ast_index.function_count ||
            !context || context->runtime != runtime) return ItemError;
    auto* definition = (AstFuncNode*)script->ast_index.functions[function_id].node;
    const char* text = NULL; uint32_t length = 0;
    if (!js_function_source_span(script->source, script->source_length, definition, &text, &length)) return ItemError;
    MvpLmdSelection selection = {script, function_id};
    StrBuf* source = mvp_lmd_select_satellite(&selection);
    if (!source) return ItemError;
    if (numeric_recursion) {
        // Keep the public boxed ABI. The private declaration has a closed
        // direct-call domain for the existing representation and range passes.
        int arity = ast_linked_node_count(definition->params);
        char prefix = definition->name->chars[0] == 'x' ? 'y' : 'x';
        selection.numeric_recursion = true;
        strbuf_append_str_n(source, text, length);
        strbuf_append_str(source, "\n(function(");
        for (int i = 0; i < arity; i++)
            strbuf_append_format(source, "%s%c%d", i ? "," : "", prefix, i);
        strbuf_append_str(source, "){return ");
        strbuf_append_str_n(source, definition->name->chars, definition->name->len);
        strbuf_append_char(source, '(');
        for (int i = 0; i < arity; i++)
            strbuf_append_format(source, "%s+%c%d", i ? "," : "", prefix, i);
        strbuf_append_str(source, ");});");
        selection.functions++;
        return mvp_lmd_compile_satellite(runtime, selection, source);
    }
    // anonymous default declarations need expression syntax in an isolated unit.
    bool method = definition->node_type == AST_NODE_METHOD;
    bool as_expression = method || definition->node_type == AST_NODE_FUNC_EXPR ||
        definition->node_type == AST_NODE_ARROW_FUNC || !definition->name;
    if (as_expression) strbuf_append_char(source, '(');
    if (method) {
        // D8.4.5 preserves checked defaults verbatim and the original method metadata.
        strbuf_append_str(source, definition->is_generator ? "function*(" : "function(");
        for (AstNode* parameter = definition->params; parameter; parameter = parameter->next) {
            SourceSpan span = parameter->source_span;
            if (!js_ast_parameter_binding_identifier(parameter) || span.end_byte <= span.start_byte ||
                    span.end_byte > script->source_length) { strbuf_free(source); return ItemError; }
            if (parameter != definition->params) strbuf_append_char(source, ',');
            strbuf_append_str_n(source, script->source + span.start_byte, span.end_byte - span.start_byte);
        }
        strbuf_append_char(source, ')');
        AstNode* body = definition->body;
        if (!body || body->node_type != AST_NODE_BLOCK ||
                body->source_span.end_byte <= body->source_span.start_byte ||
                body->source_span.end_byte > script->source_length) { strbuf_free(source); return ItemError; }
        strbuf_append_str_n(source, script->source + body->source_span.start_byte,
            body->source_span.end_byte - body->source_span.start_byte);
    } else strbuf_append_str_n(source, text, length);
    if (as_expression) strbuf_append_char(source, ')');
    strbuf_append_char(source, ';');
    return mvp_lmd_compile_satellite(runtime, selection, source);
}

Item mvp_lmd_compile_satellite(Runtime* runtime, const MvpLmdSelection& selection, StrBuf* source) {
    if (!runtime || !context || context->runtime != runtime) { strbuf_free(source); return ItemError; }
    JsScript* script = selection.script;
    AstFunctionId function_id = selection.function_id;
    auto* definition = (AstFuncNode*)script->ast_index.functions[function_id].node;
    size_t selected_bytes = source->length;
    MvpLmdExecution* execution = js_runtime_state.auto_mir_owner;
    // promoted bodies are units of the existing realm, not a second bootstrap
    // competing for the same dynamic-source and intrinsic capsule identities.
    if (!execution) execution = js_runtime_state.formal_mir_owner;
    bool existing = execution != NULL;
    if (!execution) {
        execution = (MvpLmdExecution*)mem_calloc(1, sizeof(MvpLmdExecution), MEM_CAT_EVAL);
        MvpLmdRetainedScript* retained = execution ? mvp_lmd_retain_execution(runtime) : NULL;
        if (!retained) { mem_free(execution); strbuf_free(source); return ItemError; }
        retained->execution = execution;
        execution->owner_context = context; execution->host_runtime = runtime;
        execution->shared_realm = true;
    }
    // all satellites in the native realm share intrinsic identities and capsule registrations.
    MvpLmdProgram* program = existing ? mvp_lmd_new_unit(execution, &execution->program) : &execution->program;
    if (!program) { strbuf_free(source); return ItemError; }
    program->execution_owner = execution;
    program->satellite_script = script;
    program->loop_inputs = selection.loop_inputs;
    program->numeric_recursion = selection.numeric_recursion;
    program->satellite_source = selection.tail_start ? NULL : script; program->satellite_function_id = function_id;
    program->module_realm = true;
    // satellite parameters arrive from other units; local literals cannot exclude types.
    program->bigints = program->symbols = true;
    program->receiver_abi = program->global_receiver = program->global_reflection = program->property_callbacks = true;
    program->host_enabled = true;
    bool faulted = false;
    struct Compile { MvpLmdProgram* program; StrBuf* source; const char* filename; } compile = {program, source, script->reference};
    void* compiled = activation_call_on_base([](void* opaque) -> void* {
        auto* state = (Compile*)opaque;
        return mvp_lmd_compile_unit(state->program, state->source->str, state->source->length, 1, state->filename) &&
            mvp_lmd_compile_unit(state->program, NULL, 0, 2) ? state->program : NULL;
    }, &compile, &faulted);
    strbuf_free(source);
    if (!compiled || faulted || (uint32_t)program->functions->length != selection.functions + 1) {
        log_error("js-p2-compile: %s functions=%d faulted=%d", program->diagnostic,
            program->functions ? program->functions->length : 0, faulted);
        return ItemError;
    }
    if (program->frontend->pass_timing.enabled) {
        // correlate isolated MIR timings with the original source, including anonymous arrows.
        log_notice("js-p2-source: file=%s name=%.*s start=%u end=%u tail=%u bytes=%zu selected=%zu functions=%u references=%u",
            script->reference ? script->reference : "<script>",
            definition->name ? (int)definition->name->len : 0,
            definition->name ? definition->name->chars : "",
            definition->source_span.start_byte, definition->source_span.end_byte,
            selection.tail_start, (size_t)script->source_length, selected_bytes, selection.functions, selection.references);
    }
    RuntimeModuleStateScope owner(context);
    if (!owner.activate(script->module_state_id)) {
        log_error("js-p2-compile: caller module state %u unavailable", script->module_state_id);
        return ItemError;
    }
    program->module_state = context->active_module_state; program->module_state_id = script->module_state_id;
    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> result(roots, js_get_global_this());
    if (item_is_error(result.get())) return result.get();
    MvpLmdLibraryState* previous = mvp_lmd_program_library();
    MvpLmdHost host = {0, NULL, stdout};
    Item initialized = mvp_lmd_instantiate_unit(execution, program, &host);
    if (mvp_lmd_library_slot) *mvp_lmd_library_slot = previous;
    mvp_lmd_foreign_library = previous && previous->default_realm ? previous : NULL;
    if (item_is_error(initialized)) {
        LambdaError* error = it2err(initialized);
        log_error("js-p2-instantiate: %s", error && error->message ? error->message : "unknown failure");
        return initialized;
    }
    js_runtime_state.auto_mir_owner = execution;
    MvpLmdRealmScope realm(program);
    result.set(mvp_lmd_function_new(selection.numeric_recursion ? 2 : 1, program));
    if (item_is_error(result.get())) log_error("js-p2-compile: callable allocation failed");
    return realm.complete(result.get());
}

Item mvp_lmd_call_function_satellite(Item compiled, Item source, Item receiver,
        Item* arguments, int count, uint64_t* result_home) {
    if (get_type_id(compiled) != LMD_TYPE_FUNC || !function_has_abi(compiled.function, FN_ENTRY_ABI_MVP_LMD)) return ItemError;
    auto* callable = (MvpLmdCallable*)compiled.function;
    if (callable->runtime_context != context) return ItemError;
    MvpLmdRealmScope realm(callable->program);
    // retain the original callable as `self`, including named-expression recursion and identity.
    Item result = callable->def && ((AstFuncNode*)callable->def)->is_generator
        ? mvp_lmd_generator_call_source(callable->program, compiled, source, receiver, arguments, count)
        : ((MvpLmdNativeEntry)callable->ptr)(context, callable->program, arguments, count,
            source, receiver, make_js_undefined());
    result = lambda_item_resolve_pending_slot(result);
    result = realm.complete(result);
    return result_home ? lambda_item_adopt_scalar_home(result, result_home) : result;
}
