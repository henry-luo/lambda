#pragma once

#include "js_transpiler.hpp"

// batch jobs that already selected the Script goal bypass automatic detection.
Item transpile_js_classic_len(Runtime* runtime, const char* source, size_t length,
        const char* filename, uint64_t* result_home, bool native_harness);

// Compile preprocessed TypeScript with the JS parser while retaining the TS
// language-profile intrinsics during MIR lowering.
Item transpile_js_typescript_to_mir_len(Runtime* runtime, const char* js_source,
                                        size_t js_source_len, const char* filename,
                                        uint64_t* result_home);

// Batch mode preamble support (two-module MIR split)
struct MvpLmdCode;

struct JsPreambleState {
    MvpLmdCode* mvp_code;       // immutable code image; realm metadata is never cached
    bool mvp_realm;             // declarations belong to the persistent public MVP realm
    void* mir_ctx;              // MIR_context_t kept alive for harness function objects
    void* entry_func;           // compiled js_main, reusable with a fresh EvalContext
    int module_var_count;       // number of harness module vars
    uint32_t module_state_id;   // live realm slab that retains those harness vars
    bool owns_compiled_state;   // clones share the immutable MIR context
};

// A synchronous ES module has no inherited declaration slab, but it still
// needs a sealed property-name image and module-const snapshot to enter a
// fresh realm. Its static dependency paths are immutable compiler metadata;
// every hit reloads those modules into the receiving realm before execution
// (D8.5.1).
struct JsModuleMirArtifact {
    JsPreambleState image;
    char** static_dependency_paths;
    int static_dependency_count;
};

// the returned InputManager scope pins a live module image until its Runtime
// has destroyed the realm that may hold pointers into that code (D8.5.1).
const JsModuleMirArtifact* js_module_mir_cache_lookup(const char* source,
    size_t source_len, const char* filename, struct InputCacheScope** out_scope);
InputScriptBuildClaim js_module_mir_cache_begin_build(const char* source,
    size_t source_len, const char* filename, InputScriptBuildScope* build);
const JsModuleMirArtifact* js_module_mir_cache_adopt_build(
    InputScriptBuildScope* build, JsModuleMirArtifact* compiled,
    struct InputCacheScope** out_scope);
void js_module_mir_cache_complete_build(InputScriptBuildScope* build,
    bool published, bool poison);
// Link exact module source generations so a changed static dependency retires
// every importer before its cached MIR can be reused (D8.5.1).
bool js_module_mir_cache_record_dependency(const char* importer_source,
    size_t importer_source_len, const char* importer_filename,
    const char* dependency_source, size_t dependency_source_len,
    const char* dependency_filename);
void js_module_mir_artifact_destroy(JsModuleMirArtifact* artifact);

Item compile_js_mir_preamble_len(Runtime* runtime, const char* js_source, size_t js_source_len,
                                 const char* filename, JsPreambleState* out_state);
Item compile_js_mir_with_preamble_len(Runtime* runtime, const char* js_source,
                                      size_t js_source_len, const char* filename,
                                      const JsPreambleState* preamble,
                                      JsPreambleState* out_state);
Item execute_compiled_js_in_current_realm(Runtime* runtime,
                                          const JsPreambleState* base_preamble,
                                          const JsPreambleState* compiled_state,
                                          bool retain_unit_state);
bool preamble_state_update_from_eval_snapshot(JsPreambleState* state);
bool preamble_state_update_from_compiled(JsPreambleState* state,
                                         const JsPreambleState* compiled_state);
bool clone_js_preamble_state(const JsPreambleState* source, JsPreambleState* out_state);
Item instantiate_js_preamble(Runtime* runtime, const JsPreambleState* cached,
                             JsPreambleState* out_state);
