#pragma once

#include <stdint.h>

// Optional per-execution counters for synchronous MIR generators.
struct JsGeneratorStats {
    uint64_t arity[6], simple, compact, conditional, bytes, resumes, delegates;
};
extern thread_local JsGeneratorStats* js_generator_stats;

#include "../js_realm.hpp"
#include "../parser/js_parser.h"

struct MvpLmdExecution;
struct MvpLmdCode;
struct Runtime;
struct JsPreambleState;
struct JsScript;
void mvp_lmd_code_retain(MvpLmdCode* code);
void mvp_lmd_code_release(MvpLmdCode* code);
size_t mvp_lmd_code_bytes(const MvpLmdCode* code);
Item mvp_lmd_compile_script_image(const char* source, size_t length,
    const char* filename, JsPreambleState* output);
Item mvp_lmd_execute_script_image(Runtime* runtime, const MvpLmdCode* code);
enum MvpLmdFailurePhase { MVP_LMD_SUCCESS, MVP_LMD_PARSE_FAILURE,
    MVP_LMD_ADMISSION_FAILURE, MVP_LMD_RESOLUTION_FAILURE, MVP_LMD_RUNTIME_FAILURE, MVP_LMD_INTERNAL_FAILURE };
struct MvpLmdHost {
    int argc;
    const char* const* argv;
    FILE* output;
    bool test262 = false;       // require the real $DONE completion flag for async jobs
    bool native_timers = false; // public hosts expose the shared Timeout objects
};

struct MvpLmdOptions {
    const char* filename;
    bool module;
    const char* preamble = NULL;
    size_t preamble_length = 0;
    bool namespace_result = false; // public module loaders consume the live export namespace
    const MvpLmdCode* cached_code = NULL;
    bool native_harness = false; // harnessless Test262 batches use the shared callable helpers
    bool typescript = false;    // parser profile and the existing TS type() intrinsic
    bool terminal_script = false; // host promises no later Script entry into this realm
    bool nested_classic_script = false; // caller owns the microtask checkpoint
};
MvpLmdExecution* mvp_lmd_execute_with_options(const char* source, size_t length,
    double* execution_ms, const MvpLmdHost* host, const MvpLmdOptions* options);
// formal MIR entry: the Runtime retains code and the result's original heap.
Item mvp_lmd_execute_in_runtime(Runtime* runtime, const char* source, size_t length,
    const char* filename, uint64_t* result_home, JsParseMode mode = JS_PARSE_AUTO,
    const MvpLmdCode* cached_code = NULL, bool namespace_result = false,
    bool native_harness = false);

// standalone callers receive an ordinary Runtime owner; destroy retires its
// heap before the execution's AST/MIR metadata (D6.3, D6.4.1).
// optional timing covers only the generated entry, excluding compile/setup and result publication.
MvpLmdExecution* mvp_lmd_execute(const char* source, size_t length, double* execution_ms = NULL,
    const MvpLmdHost* host = NULL);
Item mvp_lmd_result(const MvpLmdExecution* execution);
const char* mvp_lmd_diagnostic(const MvpLmdExecution* execution,
    MvpLmdFailurePhase* phase = NULL, const char** error_type = NULL);
void mvp_lmd_destroy(MvpLmdExecution* execution);
void mvp_lmd_dump(const MvpLmdExecution* execution, FILE* output);
