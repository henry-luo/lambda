#include "js_transpiler.hpp"
#include "js_interp.hpp"
#include "lib/log.h"
#include "lib/mem.h"
#include "lib/mem_factory.h"
#include "lib/mempool.h"
#include <cstring>

static InputScriptRequest js_common_ast_cache_request(const char* source,
        size_t source_length, const char* reference, bool strict,
        bool typescript_profile, bool module_parse) {
    const char* identity = reference ? reference : "<inline-js>";
    InputScriptRequest request = {};
    request.identity = identity;
    request.source = source;
    request.source_length = source_length;
    request.source_kind = identity[0] == '<'
        ? INPUT_SCRIPT_SOURCE_INLINE : INPUT_SCRIPT_SOURCE_FILE;
    request.language = "javascript";
    request.profile = typescript_profile ? "typescript-ast" : "javascript-ast";
    request.parser_abi = "js-direct-parser-v1";
    request.parse_flags = strict ? "strict" : "sloppy";
    request.resolution_base = identity;
    request.backend = "ast";
    request.execution_mode = "ast-template";
    request.ast_abi = 6; // packed immutable function and parameter facts
    // A module grammar creates a different global scope graph even when the
    // source text contains no import or export declaration.
    request.module_mode = module_parse;
    return request;
}

static bool js_common_ast_cache_eligible(const JsScript* script,
        bool typescript_profile) {
    (void)typescript_profile;
    // Cache only templates that can begin execution at T0. AUTO falls back to
    // MIR for the remaining shapes, so retaining them here would make a cache
    // hit change that execution policy.
    return script && script->ast_index.graph_published &&
        js_interp_script_is_supported((JsScript*)script);
}

static void js_common_ast_cache_destroy(void* value) {
    runtime_destroy_cached_script_template((Script*)value);
}

static size_t js_common_ast_cache_artifact_bytes(const void* value) {
    return value ? sizeof(JsScript) : 0;
}

static JsScript* js_common_ast_cache_clone(Runtime* runtime,
        const JsScript* cached, InputCacheScope* scope) {
    if (!runtime || !cached || !scope) return NULL;
    JsScript* instance = (JsScript*)mem_calloc(1, sizeof(JsScript), MEM_CAT_SYSTEM);
    if (!instance) return NULL;
    memcpy(instance, cached, sizeof(JsScript));
    instance->runtime_ops = NULL;
    instance->reference = cached->reference
        ? mem_strdup(cached->reference, MEM_CAT_SYSTEM) : NULL;
    instance->directory = cached->directory
        ? mem_strdup(cached->directory, MEM_CAT_SYSTEM) : NULL;
    if ((cached->reference && !instance->reference) ||
            (cached->directory && !instance->directory)) {
        mem_free((void*)instance->reference);
        mem_free((void*)instance->directory);
        mem_free(instance);
        return NULL;
    }
    AstIndex cached_index = cached->ast_index;
    memset(&instance->ast_index, 0, sizeof(instance->ast_index));
    instance->ast_overlay_pool = mem_pool_create(NULL, MEM_ROLE_AST,
        "js.ast.overlay");
    if (!instance->ast_overlay_pool || !ast_index_clone(&instance->ast_index,
            &cached_index)) {
        if (instance->ast_overlay_pool) pool_destroy(instance->ast_overlay_pool);
        mem_free((void*)instance->reference);
        mem_free((void*)instance->directory);
        mem_free(instance);
        return NULL;
    }
    instance->cache_template = (const Script*)cached;
    instance->cache_scope = scope;
    instance->cache_owned_template = false;
    // The parser image names one process-wide logical unit; runtime_register
    // below maps it to this Runtime's dense module slab (D8.5.1).
    instance->cache_compilation_unit_id = cached->cache_compilation_unit_id;
    instance->is_loading = false;
    instance->is_retired = false;
    instance->ast_overlay_name_pool = NULL;
    instance->ast_index_overlay = true;
    instance->type_registry = NULL;
    // Module declaration instantiation belongs to this fresh execution even
    // though the parse-time module shape itself is shared.
    instance->es_module_scope_initialized = false;
    instance->ast_callables = NULL;
    instance->field_initializers = NULL;
    // a cache image never lends one execution's dynamic-import origin to another.
    instance->dynamic_import_origin = NULL;
    runtime_register_script(runtime, (Script*)instance);
    return instance;
}

JsScript* js_common_ast_cache_lookup(Runtime* runtime, const char* source,
        size_t source_length, const char* reference, bool strict,
        bool typescript_profile, bool module_parse) {
    InputScriptCache* cache = input_manager_global_script_cache();
    if (!runtime || !source || !input_script_cache_ast_enabled(cache)) return NULL;
    InputCacheScope* scope = input_script_cache_open_scope(cache);
    InputScriptRequest request = js_common_ast_cache_request(source, source_length,
        reference, strict, typescript_profile, module_parse);
    InputScriptLease* lease = input_script_cache_acquire(scope, &request);
    void* value = NULL;
    if (!lease || !input_script_cache_get_ast(lease, &value)) {
        input_script_cache_close_scope(scope);
        return NULL;
    }
    JsScript* cached = (JsScript*)value;
    JsScript* instance = js_common_ast_cache_eligible(cached, typescript_profile)
        ? js_common_ast_cache_clone(runtime, cached, scope) : NULL;
    if (!instance) {
        input_script_cache_close_scope(scope);
        return NULL;
    }
    input_script_cache_mark_module_hit(cache);
    log_info("js common ast cache: hit script=%s", reference ? reference : "<inline-js>");
    return instance;
}

InputScriptBuildClaim js_common_ast_cache_begin_build(InputScriptBuildScope* build,
        const char* source, size_t source_length, const char* reference,
        bool strict, bool typescript_profile, bool module_parse) {
    InputScriptCache* cache = input_manager_global_script_cache();
    if (!source || !input_script_cache_ast_enabled(cache)) {
        input_script_build_scope_reset(build);
        return build ? build->state : INPUT_SCRIPT_BUILD_BYPASS;
    }
    InputScriptRequest request = js_common_ast_cache_request(source,
        source_length, reference, strict, typescript_profile, module_parse);
    return input_script_build_scope_begin(build, cache, &request,
        INPUT_SCRIPT_BUILD_AST);
}

void js_common_ast_cache_complete_build(InputScriptBuildScope* build,
        bool published, bool poison) {
    input_script_build_scope_complete(build, published, poison);
}

bool js_common_ast_cache_admit(Runtime* runtime, JsScript* script, const char* source,
        size_t source_length, const char* reference, bool strict,
        bool typescript_profile, bool module_parse) {
    InputScriptCache* cache = input_manager_global_script_cache();
    if (!runtime || !source || !input_script_cache_ast_enabled(cache) ||
            !js_common_ast_cache_eligible(script, typescript_profile)) return false;
    InputCacheScope* scope = input_script_cache_open_scope(cache);
    InputScriptRequest request = js_common_ast_cache_request(source, source_length,
        reference, strict, typescript_profile, module_parse);
    InputScriptLease* lease = input_script_cache_acquire(scope, &request);
    void* existing = NULL;
    if (!lease || input_script_cache_get_ast(lease, &existing)) {
        input_script_cache_close_scope(scope);
        return false;
    }
    uint32_t unit_id = input_script_compilation_unit_id(
        input_script_lease_input(lease));
    if (!unit_id || !runtime_module_state_bind_unit(runtime, unit_id,
            script->module_state_id)) {
        input_script_cache_mark_rejected(cache);
        input_script_cache_close_scope(scope);
        return false;
    }
    InputScriptArtifactOps ops = {js_common_ast_cache_destroy,
        js_common_ast_cache_artifact_bytes};
    if (!input_script_cache_publish_ast(lease, script, &ops)) {
        runtime_module_state_unbind_unit(runtime, unit_id, script->module_state_id);
        input_script_cache_close_scope(scope);
        return false;
    }
    // The artifact is immutable, while every clone gets a fresh dense slab.
    // The temporary runtime binding above is removed at template teardown.
    script->cache_compilation_unit_id = unit_id;
    script->cache_owned_template = true;
    script->cache_scope = scope;
    log_info("js common ast cache: admitted script=%s", reference ? reference : "<inline-js>");
    return true;
}
