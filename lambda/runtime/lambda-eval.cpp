#include "lib/utf.h"
#include "lib/host_paths.h"
#include "lambda/io/mark_output_builder.hpp"
#include "lambda/format/format.h"
#include "lambda/format/format-utils.hpp"
#include "transpiler.hpp"
#include "lambda-number-types.hpp"
#include "lambda-number-runtime.hpp"
#include "vmap-runtime.hpp"
#include "heap_api.h"
#include "lambda/runtime/gc/gc_heap.h"
#include "lambda/core/lambda-decimal.hpp"
#include "lambda-error.h"
#include "recovery_frame.h"
#include "type_contract.hpp"
#include "usd_layer.hpp"
#include "binary_schema.hpp"
#include "concurrency.h"
#include "hosted-call-dispatch.hpp"
#include "interp.hpp"
#include "side_stack.h"
#include "output_demand.hpp"
#include "doc_context.hpp"
#include "context_capsule.h"
#include "security_context.h"
#include "image_raster.hpp"
#include <limits.h>
#include "lib/log.h"
#include "lib/hashmap_helpers.h"
#include "lambda/core/print.h"
#include "lib/mem_factory.h"
#include "lib/memtrack.h"
#include "lib/url.h"
#include "lib/math_checked.hpp"
#include "lib/file.h"
#include "lib/str.h"
#include "lib/string.h"
#include "lambda/core/utf_string.h"
#include "lambda/input/input-context.hpp"
#include "lambda/core/mark_reader.hpp"
#include "re2_wrapper.hpp"
#include "grammar/grammar.hpp"
#include "native_collection.hpp"
#include "sys_func_registry.h"
#include "lambda/input/markup/markup_highlight.hpp"
#include <utf8proc.h>
#include <mpdecimal.h>  // needed for inline decimal operations

#include <stdarg.h>
#include <time.h>
#include <errno.h>  // for errno checking
#include <math.h>
#if !defined(_WIN32)
#include <dlfcn.h>
#endif
#if _WIN32
#include <windows.h>
#include <process.h>
#include <sys/timeb.h>  // for struct timespec
#include <pthread_time.h>  // for clock_gettime
// Windows doesn't have these macros, provide simple equivalents
#define WIFEXITED(status) (1)
#define WEXITSTATUS(status) (status)
#else
#include <sys/wait.h>  // for WIFEXITED, WEXITSTATUS
#endif
#include "../validator/validator.hpp"
#include "lambda/input/input.hpp"
#include "lambda/io/script_format.hpp"
#include "lambda/io/fs_node.hpp"
#include "io_file_search.hpp"
#include "lambda/input/html5/html5_parser.h"
#include "lambda/io/target.h"
#include "../jube/jube_interface.h"

extern __thread EvalContext* context;
extern "C" void cow_profile_note_mutable_value(void);
extern "C" void cow_profile_note_map_admit_bytes(uint64_t bytes);

static LambdaFaultRecord* recovery_fault_storage(Context* owner) {
    if (context && context == owner) return &context->published_fault;
    // the low-level recovery API also accepts a bare Context with no bound evaluator.
    static __thread LambdaFaultRecord unbound_fault;
    return &unbound_fault;
}

extern "C" uint64_t lambda_recovery_frame_static_fault_item(LambdaRecoveryFrame* frame) {
    if (!frame || !frame->fault.active) return ITEM_ERROR;
    LambdaFaultRecord* record = recovery_fault_storage(frame->context);
    *record = frame->fault;
    return err2it(&record->error).item;
}

static Item publish_recovery_fault_item(Context* owner, Item fault) {
    LambdaError* error = it2err(fault);
    if (!owner || !error) return ItemError;
    if (context == owner) eval_context_set_last_error(context, error);
    return fault;
}

extern "C" Item lambda_recovery_frame_fault_item(
        Context* runtime_context, LambdaRecoveryFrame* frame) {
    if (!frame || frame->context != runtime_context) return ItemError;
    return publish_recovery_fault_item(runtime_context,
        Item{.item = lambda_recovery_frame_static_fault_item(frame)});
}

extern "C" Item lambda_recovery_publish_fault_item(
        Context* runtime_context, LambdaFaultReason reason,
        LambdaErrorCode prior_error_code) {
    LambdaFaultRecord* record = recovery_fault_storage(runtime_context);
    lambda_fault_record_prepare(record, reason, prior_error_code);
    return publish_recovery_fault_item(runtime_context, err2it(&record->error));
}

extern "C" void lambda_recovery_publish_fault(
        Context* runtime_context, LambdaFaultReason reason,
        LambdaErrorCode prior_error_code) {
    (void)lambda_recovery_publish_fault_item(runtime_context, reason,
        prior_error_code);
}

extern "C" Item vmap_set(Item vmap_item, Item key, Item value);

// create_match_map helper for find() (implemented in re2_wrapper.cpp)
extern "C" Map* create_match_map_ext(const char* match_str, size_t match_len, int64_t index);

// forward declaration of static error string (defined later in this file)

// External path resolution function (implemented in path.c)
extern "C" Item path_resolve_for_iteration(Path* path);

extern Item _map_read_field(ShapeEntry* field, void* map_data);

// External path functions for path ++ operation
extern "C" Pool* eval_context_get_pool(void);
extern "C" Path* path_extend(Pool* pool, Path* base, const char* segment);
extern "C" Path* path_concat(Pool* pool, Path* base, Path* suffix);
extern "C" Path* path_append_op(Pool* pool, Path* base, Path* op);
extern "C" bool path_has_wildcards(Path* path);
extern "C" bool path_is_directory(Path* path);
extern "C" Path* path_query(Pool* pool, Path* base, uint64_t type_item, bool self);
extern "C" Path* path_qualify_default(Pool* pool, Path* path);
extern "C" PathScheme path_get_scheme(Path* path);
extern "C" bool path_is_absolute(Path* path);
extern "C" TypeMap* js_typemap_clone_for_mutation_pub(Item obj);
extern "C" TypeMap* js_typemap_transition_for_type(Item obj, ShapeEntry* entry,
    NameId operation_name_id, TypeId value_type);
extern bool js_realm_runtime_has_input(void);

// External typeset function

#define stack_alloc(size) alloca(size);

#define Malloc malloc
#define Realloc realloc


Item _map_get(TypeMap* map_type, void* map_data, const char *key, bool *is_found);

// =============================================================================
// Runtime Error Helper
// =============================================================================

static LambdaError* create_runtime_error(LambdaErrorCode code, const char* message, size_t length) {
    if (!context) return NULL;
    SourceLocation loc = {0};
    if (context->current_file) loc.file = context->current_file;
    LambdaError* error = err_create_n(code, message, length, &loc);
    if (!error) {
        if (lambda_recovery_frame_raise_fault(LAMBDA_FAULT_OUT_OF_MEMORY, code)) return NULL;
        (void)lambda_recovery_publish_fault_item((Context*)context,
            LAMBDA_FAULT_OUT_OF_MEMORY, code);
    }
    return error;
}

static LambdaError* create_runtime_errorf(LambdaErrorCode code,
        const char* format, va_list args) {
    if (!context) return NULL;
    SourceLocation loc = {0};
    if (context->current_file) loc.file = context->current_file;
    LambdaError* error = err_createfv(code, &loc, format, args);
    if (!error) {
        if (lambda_recovery_frame_raise_fault(LAMBDA_FAULT_OUT_OF_MEMORY, code)) return NULL;
        (void)lambda_recovery_publish_fault_item((Context*)context,
            LAMBDA_FAULT_OUT_OF_MEMORY, code);
    }
    return error;
}

/**
 * Set a runtime error in the current evaluation context.
 * Captures a stack trace using native frame pointer walking.
 */
static void publish_runtime_diagnostic(LambdaError* error) {
    // capture native stack trace via FP walking
    error->raw_stack_trace = err_capture_raw_stack_trace(context->debug_info,
        LAMBDA_ERROR_STACK_TRACE_DEFAULT_MAX_FRAMES);

    eval_context_set_last_error(context, error);

    // S7.4.4: an ordinary value can still be handled. The entry boundary
    // reports an escaping error. Keep legacy diagnostic-only failures visible.
    if (error->is_heap) log_debug("runtime error value [%d]: %s", error->code, error->message);
    else log_error("runtime error [%d]: %s", error->code, error->message);
}

void set_runtime_error(LambdaErrorCode code, const char* format, ...) {
    if (!context) return;
    va_list args;
    va_start(args, format);
    LambdaError* error = create_runtime_errorf(code, format, args);
    va_end(args);
    if (error) publish_runtime_diagnostic(error);
}

static Item runtime_error_itemf(LambdaErrorCode code, const char* format, ...)
    __attribute__((format(printf, 2, 3)));

static Item input_parse_error_item(const char* function_name, Input* input,
                                  String* type) {
    if (input && input->parse_error_message) {
        return runtime_error_itemf(ERR_PARSE_ERROR, "%s: %s", function_name,
            input->parse_error_message);
    } else if (type) {
        return runtime_error_itemf(ERR_PARSE_ERROR,
            "%s: parser failed for format '%s'", function_name, type->chars);
    } else {
        return runtime_error_itemf(ERR_PARSE_ERROR,
            "%s: parser failed during format auto-detection", function_name);
    }
}

#ifndef LAMBDA_IME_RESOURCE_IO
static Item parsed_input_result(Item borrowed_from, Item result);
#endif

static Item parse_tex_script(Item source, Item options, const char* format, const char* base, bool captured_member = false);

static const char* const tex_math_digest_package = "lambda.doc.latex.tex_engine.math_digest";

static const char* tex_script_parser_package(const char* format) {
    if (!strcmp(format, "math-ascii")) return tex_math_digest_package;
    if (!strcmp(format, "math")) return "lambda.doc.latex.tex_engine.math_host";
    return "lambda.doc.latex.tex_engine.facade";
}

static Item tex_read_math_reply(Item result, const char* format) {
    if (get_type_id(result) != LMD_TYPE_MAP)
        return runtime_error_itemf(ERR_PARSE_ERROR, "parse: Script %s engine failed", format);
    MapReader reply(result.map);
    Item issue = reply.get("issue").item();
    if (get_type_id(issue) == LMD_TYPE_NULL) return reply.get("ast").item();
    Item detail = reply.get("unsupported").item();
    return runtime_error_itemf(ERR_PARSE_ERROR, "parse: Script %s engine: %s%s%s", format,
        is_text_type_id(get_type_id(issue)) ? issue.get_chars() : "unsupported input",
        is_text_type_id(get_type_id(detail)) ? ": " : "",
        is_text_type_id(get_type_id(detail)) ? detail.get_chars() : "");
}

// Script results must be GC-owned until they are adopted into the destination Input.
struct ScriptInputAllocationScope {
    InputAllocationContext* saved;
    ScriptInputAllocationScope() : saved(input_allocation_context) { input_allocation_context = nullptr; }
    void restore() { input_allocation_context = saved; }
    ~ScriptInputAllocationScope() { restore(); }
};

static bool read_script_input(void* owner, Input* input, const char* type,
        const char* flavor, const char* source, size_t length, Item* output) {
    bool fragment = !strcmp(type, "structurizr-fragment");
    bool tikz = !strcmp(type, "tikz");
    const char* math_format = input_math_script_format(type, flavor);
    bool ascii_math = math_format && !strcmp(math_format, "math-ascii");
    if (!fragment && !tikz && !ascii_math && (strcmp(type, "graph") || !flavor)) return false;
    if (ascii_math && !length) { *output = ItemNull; return true; }
    const char* package = "lambda.graph.parser.dot";
    if (ascii_math) package = tex_script_parser_package(math_format);
    else if (tikz) package = "lambda.doc.tikz.parser";
    else if (fragment || !strcmp(flavor, "structurizr") || !strcmp(flavor, "c4"))
        package = "lambda.graph.parser.structurizr";
    else if (!strcmp(flavor, "d2")) package = "lambda.graph.parser.d2";
    else if (!strcmp(flavor, "mermaid")) package = "lambda.graph.parser.mermaid";

    // The package builds GC-owned data. Adopt it into the Input only after the call.
    ScriptInputAllocationScope allocation_scope;
    Runtime* runtime = (Runtime*)owner;
    EvalContext* eval = runtime_get_eval_context(runtime);
    if (!eval_context_matches(eval)) {
        // Native callers create the evaluator only if the selected format needs one.
        Input* initialized = run_lambda_package_module(runtime, package);
        bool ready = initialized && !item_is_error(initialized->root) && eval_context_matches(eval);
        if (initialized) pool_destroy(initialized->pool);
        if (!ready) {
            input->parse_failed = true;
            input->parse_error_message = pool_strdup(input->pool, "Could not initialize the script input parser");
            if (ascii_math) *output = ItemError;
            return true;
        }
    }

    RuntimeExecutionScope execution_scope(eval);
    RootFrame roots(3);
    Rooted<Item> bytes(roots, ItemNull);
    Rooted<Item> reply(roots, ItemNull);
    Rooted<Item> parent(roots, ItemNull);
    {
        if (ascii_math) {
            String* text = heap_strcpy(source, length);
            bytes.set(text ? (Item){.item = s2it(text)} : ItemError);
        } else bytes.set(heap_binary_value_from_bytes(source, length));
        if (fragment) {
            String* parent_name = heap_strcpy(flavor, strlen(flavor));
            parent.set(parent_name ? (Item){.item = s2it(parent_name)} : ItemError);
        }
        Item args[] = {bytes.get(), parent.get()};
        if (item_is_error(args[0]) || item_is_error(args[1])) reply.set(ItemError);
        else reply.set(interp_call_package_export(runtime, package,
            fragment ? "fragment" : ascii_math ? "ascii_math" : "read", args, fragment ? 2 : 1));
    }
    allocation_scope.restore();

    if (reply.get().type_id() != LMD_TYPE_MAP) {
        LambdaError* error = reply.get().type_id() == LMD_TYPE_ERROR ? it2err(reply.get()) : nullptr;
        input->parse_failed = true;
        input->parse_error_message = pool_strdup(input->pool, error && error->message
            ? error->message : "Script input parser failed");
        if (ascii_math) *output = ItemError;
        return true;
    }
    MapReader result(reply.get().map);
    if (ascii_math) {
        Item issue = result.get("issue").item();
        if (get_type_id(issue) != LMD_TYPE_NULL) {
            input->parse_failed = true;
            input->parse_error_message = pool_strdup(input->pool,
                is_text_type_id(get_type_id(issue)) ? issue.get_chars() : "Script AsciiMath parser failed");
            *output = ItemError;
        } else {
            MarkBuilder builder(input);
            *output = builder.deep_copy(result.get("ast").item());
            if (item_is_error(*output)) input->parse_failed = true;
        }
        return true;
    }
    ArrayReader errors = result.get("errors").asArray();
    if (errors.length()) {
        lambda::InputContext diagnostic(input, source, length);
        for (int64_t i = 0; i < errors.length() && !diagnostic.shouldStopParsing(); i++) {
            MapReader entry = errors.get(i).asMap();
            const char* message = entry.get("message").cstring();
            size_t offset = (size_t)entry.get("offset").asInt();
            diagnostic.tracker.seek(offset);
            diagnostic.addErrorCode(diagnostic.location(), nullptr, "%s", message ? message : "Invalid input");
        }
        diagnostic.logErrors();
    } else {
        MarkBuilder builder(input);
        *output = builder.deep_copy(result.get("root").item());
        if (item_is_error(*output)) input->parse_failed = true;
    }
    return true;
}

#ifndef LAMBDA_IME_RESOURCE_IO
static bool captured_script_parser(InputScriptParser* parser) {
    if (!context || !context->runtime) return false;
    *parser = lambda_input_script_parser(context->runtime);
    return true;
}

static bool read_captured_tex(Input* owner, Item captured, const char* type, Item* result) {
    if (!context || !context->runtime) return false;
    if (get_type_id(captured) != LMD_TYPE_STRING) { *result = ItemError; return true; }
    ScriptInputAllocationScope allocation_scope;
    RootFrame roots(2);
    Rooted<Item> source(roots, ItemNull);
    Rooted<Item> parsed(roots, ItemNull);
    String* copy = heap_strcpy(captured.get_chars(), captured.get_len());
    if (copy) {
        source.set((Item){.item = s2it(copy)});
        parsed.set(parse_tex_script(source.get(), ItemNull, type, nullptr, true));
    } else parsed.set(ItemError);
    allocation_scope.restore();
    if (item_is_error(parsed.get())) *result = ItemError;
    else {
        MarkBuilder builder(owner);
        *result = builder.deep_copy(parsed.get());
    }
    return true;
}
#endif

InputScriptParser lambda_input_script_parser(Runtime* runtime) {
#ifndef LAMBDA_IME_RESOURCE_IO
    if (runtime) {
        fs_script_parser_provider = captured_script_parser;
        fs_captured_tex_parser = read_captured_tex;
    }
#endif
    return {runtime, read_script_input};
}

// Acquire either USD encoding once through the regular security-aware loader.
// Only the runtime can dispatch the byte schemas in lambda.scene.usdc (D9.1.1v4).
static const char* usd_layer_format(String* format, const Target* target, const String* url = nullptr) {
    const char* name = format ? format->chars : "auto";
    if (!strcmp(name, "usdc")) return "usdc";
    if (!strcmp(name, "usd")) return "usd";
    if ((!target && !url) || strcmp(name, "auto")) return nullptr;
    const char* path = url ? url->chars : target->original;
    size_t length = path ? strlen(path) : 0;
    if (target && target->type == TARGET_TYPE_PATH && target->path) {
        path = target->path->name;
        length = target->path->name_length;
    } else if (target && target->type == TARGET_TYPE_URL && target->url && target->url->pathname) {
        path = target->url->pathname->chars;
        length = target->url->pathname->len;
    }
    if (path && str_iends_with_const(path, length, ".usdc")) return "usdc";
    if (path && str_iends_with_const(path, length, ".usd")) return "usd";
    return nullptr;
}

static bool is_usdc_binary(Binary* binary) {
    return binary && binary_length(binary) >= 8 && !memcmp(binary_data(binary), "PXR-USDC", 8);
}

static Item parse_usd_bytes(Item bytes, const char* format) {
    if (item_is_error(bytes)) return bytes;
    RootFrame roots(1);
    Rooted<Item> source(roots, bytes);
    String* type = heap_strcpy(format, strlen(format));
    return type ? fn_parse2(source.get(), {.item = s2it(type)}) : ItemError;
}

static bool initialize_io_package(Runtime* runtime, const char* package, EvalContext* eval) {
    Input* initialized = run_lambda_package_module(runtime, package);
    bool ready = initialized && !item_is_error(initialized->root) && eval_context_matches(eval);
    if (initialized) pool_destroy(initialized->pool);
    return ready;
}

// The CLI owns the input layer and the output buffer beyond the evaluation.
bool format_runtime_usdc(Item root, StrBuf* out) {
    Runtime runtime;
    runtime_init(&runtime);
    EvalContext* eval = runtime_get_eval_context(&runtime);
    bool ok = false;
    if (initialize_io_package(&runtime, "lambda.scene.usdc", eval)) {
        RuntimeExecutionScope execution_scope(eval);
        RootFrame roots(1);
        Rooted<Item> encoded(roots, interp_call_package_export(&runtime, "lambda.scene.usdc", "encode", &root, 1));
        if (get_type_id(encoded.get()) == LMD_TYPE_BINARY) {
            Binary* bytes = encoded.get().get_binary();
            size_t end = out->length + binary_length(bytes);
            strbuf_append_str_n(out, (const char*)binary_data(bytes), binary_length(bytes));
            ok = out->length == end;
        } else if (item_is_error(encoded.get())) {
            LambdaError* failure = it2err(encoded.get());
            if (failure && failure->message) log_error("USDC export: %s", failure->message);
        }
    }
    runtime_cleanup(&runtime);
    return ok;
}

Input* lambda_input_from_url(String* url, String* type, String* flavor, Url* cwd) {
    Runtime runtime;
    runtime_init(&runtime);
    const InputScriptParser parser = lambda_input_script_parser(&runtime);
    InputParseOptions options = {};
    options.script_parser = &parser;
    const char* deferred = nullptr;
    const char* layer = usd_layer_format(type, nullptr, url);
    Pool* scratch = layer ? pool_create() : nullptr;
    String* acquisition = layer ? create_string(scratch, "binary") : type;
    Input* result = input_from_url_with_options_deferred(url, acquisition, flavor, cwd, &options, &deferred);
    if (scratch) pool_destroy(scratch);
    if (result && (deferred || layer) && !result->parse_failed) {
        EvalContext* eval = runtime_get_eval_context(&runtime);
        // Native callers need the same runtime-owned parser as input() and parse().
        const char* package = layer ? "lambda.scene.usdc" : tex_script_parser_package(deferred);
        if (!initialize_io_package(&runtime, package, eval)) {
            result->parse_failed = true;
            result->parse_error_message = pool_strdup(result->pool, "Could not initialize the Script document parser");
        } else {
            RuntimeExecutionScope execution_scope(eval);
            RootFrame roots(2);
            Rooted<Item> source(roots, ItemNull);
            Rooted<Item> parsed(roots, ItemNull);
            Item raw = result->root;
            String* copy = get_type_id(raw) == LMD_TYPE_STRING ? heap_strcpy(raw.get_chars(), raw.get_len()) : nullptr;
            // Build directly into the caller's Input. No runtime snapshot or
            // secondary scalar conversion is needed for a native Crate load.
            bool crate = layer && get_type_id(raw) == LMD_TYPE_BINARY && is_usdc_binary(raw.get_binary());
            if (crate) {
                source.set(interp_call_package_export(&runtime, package, "tables", &raw, 1));
                parsed.set(decode_usdc_layer(result, source.get()));
                result->root = parsed.get();
            } else if (layer) {
                source.set(raw);
                parsed.set(parse_usd_bytes(source.get(), layer));
            } else if (copy) {
                source.set((Item){.item = s2it(copy)});
                Url* resolved = (Url*)result->url;
                char* local = resolved && resolved->scheme == URL_SCHEME_FILE
                    ? url_to_local_path(resolved) : nullptr;
                const char* base = local ? local : resolved && resolved->href
                    ? resolved->href->chars : url->chars;
                parsed.set(parse_tex_script(source.get(), ItemNull, deferred, base));
                mem_free(local);
            }
            if (!crate && (layer || copy) && !item_is_error(parsed.get())) {
                MarkBuilder builder(result);
                result->root = builder.deep_copy(parsed.get());
            }
            if ((!layer && !copy) || item_is_error(parsed.get()) || item_is_error(result->root)) {
                result->parse_failed = true;
                LambdaError* failure = item_is_error(parsed.get()) ? it2err(parsed.get()) : nullptr;
                result->parse_error_message = pool_strdup(result->pool, failure && failure->message
                    ? failure->message : layer ? "USD layer parser failed" : "Script TeX parser failed");
                result->root = ItemError;
            }
        }
    }
    runtime_cleanup(&runtime);
    return result;
}

static bool format_option_has_nul(const String* value) {
    return value && memchr(value->chars, 0, value->len);
}

/**
 * Public API to set a runtime error from external modules (e.g., lambda-stack.cpp)
 * Does NOT capture stack trace since it may be called in low-stack situations.
 */
extern "C" void set_runtime_error_no_trace(LambdaErrorCode code, const char* message) {
    if (!context) return;

    LambdaError* error = create_runtime_error(code, message, message ? strlen(message) : 0);
    if (!error) return;
    // Skip stack trace capture - may be called in low-stack conditions
    eval_context_set_last_error(context, error);

    log_error("runtime error [%d]: %s", code, message);
}

/**
 * The diagnostic stabilizes message bytes across GC. Once allocated, the
 * payload is itself the rooted context mirror and owns the sole raw trace.
 */
static Item runtime_error_payload(LambdaError* diagnostic, LambdaError* cause) {
    if (!diagnostic) return ItemError;
    LambdaError* payload = NULL;
    if (context && context->heap && context->heap->gc) {
        // Copy from this producer's stable record before publishing can retire
        // the ambient mirror. The Item owns its diagnostic from here onward.
        payload = err_create_heap_n(diagnostic->code, diagnostic->message, diagnostic->message_length,
            &diagnostic->location);
        if (payload) {
            err_set_cause(payload, cause);
            err_free(diagnostic);
            diagnostic = payload;
        }
    }
    publish_runtime_diagnostic(diagnostic);
    return payload ? err2it(payload) : ItemError;
}

Item runtime_error_item(LambdaErrorCode code, const char* message,
        LambdaError* cause) {
    return runtime_error_payload(
        create_runtime_error(code, message, message ? strlen(message) : 0), cause);
}

Item lambda_non_callable_error(void) {
    return runtime_error_item(ERR_INVALID_CALL, "cannot call non-function value", NULL);
}

static Item runtime_error_itemf(LambdaErrorCode code, const char* format, ...) {
    va_list args;
    va_start(args, format);
    LambdaError* diagnostic = create_runtime_errorf(code, format, args);
    va_end(args);
    return runtime_error_payload(diagnostic, NULL);
}

// error(msg) and error({code, message, source}) read their fields here; a
// field that is absent or not of its documented type keeps its default.
static Item error_from_fields(Item message, Item source) {
    // the message's chars are copied only after err_create_heap allocates, and
    // the operand may be a fresh heap string no frame roots (`raise "x" ++ n`)
    RootFrame roots(2);
    Rooted<Item> rooted_message(roots, message);
    Rooted<Item> rooted_source(roots, source);
    String* text = nullptr;
    LambdaErrorCode code = ERR_USER_ERROR;
    if (get_type_id(message) == LMD_TYPE_STRING) {
        text = it2s(message);
    } else if (get_type_id(message) == LMD_TYPE_MAP) {
        // S7.4.4's parameter-map constructor, error({code, message}): it had no
        // branch, so every map built code 318 "Error" (LR10-7).
        Item code_item = item_attr(message, "code");
        if (get_type_id(code_item) == LMD_TYPE_INT) {
            double value = lambda_int_unbox_double(code_item.item);
            if (value >= INT32_MIN && value <= INT32_MAX) code = (LambdaErrorCode)(int32_t)value;
        }
        Item message_item = item_attr(message, "message");
        if (get_type_id(message_item) == LMD_TYPE_STRING) text = it2s(message_item);
        if (get_type_id(source) != LMD_TYPE_ERROR) source = item_attr(message, "source");
    }
    // the payload-less sentinel has no record to chain, so it wraps as no cause
    return runtime_error_payload(
        create_runtime_error(code, text ? text->chars : "Error", text ? text->len : 5),
        it2err(source));
}

/**
 * fn_error(message) - construct a user error with stack trace
 * This is the Lambda sys func that builds an error value.
 */
Item fn_error(Item message) {
    return error_from_fields(message, ItemNull);
}

// S7.4.4's wrapping constructor: `source` is the inner error `.source` reads
// back; a non-error source wraps nothing (LR10-10).
Item fn_error2(Item message, Item source) {
    return error_from_fields(message, source);
}

// S7.4.6: `raise v` of a non-error value is `raise error(v)`, so the error
// constructor decides its code and message; an error is raised as it is. Both
// tiers call this with the operand's site.
Item lambda_raise_operand(Item value, const char* file, int64_t line, int64_t column) {
    if (get_type_id(value) == LMD_TYPE_ERROR) return value;
    return lambda_error_stamp_site(fn_error(value), file, line, column);
}

// Each tier stamps an error() call's site right after the constructor runs,
// since the registry ABI carries no location. Only a fresh heap payload with no
// line yet is stamped: a sentinel has no record, and a static one is shared.
Item lambda_error_stamp_site(Item error, const char* file, int64_t line,
        int64_t column) {
    LambdaError* err = it2err(error);
    if (err && err->is_heap && err->location.line == 0 && line > 0) {
        if (file) err->location.file = file;
        err->location.line = (uint32_t)line;
        err->location.column = (uint32_t)column;
    }
    return error;
}

Bool is_truthy(Item item) {
    TypeId type_id = get_type_id(item);
    switch (type_id) {
    case LMD_TYPE_NULL:
        return BOOL_FALSE;
    case LMD_TYPE_ERROR:
        return BOOL_ERROR;  // S3.1v2: errors have no truth value
    case LMD_TYPE_BOOL:
        return item.bool_val ? BOOL_TRUE : BOOL_FALSE;
    case LMD_TYPE_FLOAT: {
        // Lambda truthiness treats every number as truthy; inline floats must not
        // inherit JS-style zero/NaN falsiness from their raw double payload.
        return BOOL_TRUE;
    }
    case LMD_TYPE_STRING: {
        String* str = item.get_safe_string();
        // Empty string is a real value, but it is in the language's falsy set.
        return (str && str->len > 0) ? BOOL_TRUE : BOOL_FALSE;
    }
    default: // all other value considered truthy
        return item.item ? BOOL_TRUE : BOOL_FALSE;  // should null be considered ERROR?
    }
}




static bool string_is_owned_buffer(String* str, gc_header_t** out_header) {
    if (out_header) *out_header = NULL;
    if (!str || !str->is_buffer || str->buffer_borrows) return false;
    // is_buffer is set only by string_buffer_join after the constructor
    // audit has cleared every non-GC String's flags. Avoiding a heap-wide
    // ownership lookup keeps the append fast path proportional to the copy.
    gc_header_t* header = gc_get_header(str);
    if (!header || header->type_tag != LMD_TYPE_STRING ||
            header->alloc_size < sizeof(String) + 1) return false;
    if (out_header) *out_header = header;
    return true;
}

enum StringBuilderCounter {
    STRING_APPEND_CALLS, STRING_APPEND_PIECES, STRING_INPLACE_APPENDS,
    STRING_GROWTH_COPIES, STRING_COPIED_BYTES, STRING_FREEZES,
    STRING_GENERIC_JOINS, STRING_BUILDER_COUNTER_COUNT
};
static void string_profile_note(StringBuilderCounter counter, uint64_t count = 1);
static void string_profile_append(int count, size_t copied, bool inplace);

static inline size_t string_builder_copy_part(char* destination, const String* part) {
    // The stored byte length proves this copy needs one store, including NUL;
    // multi-byte UTF-8 fragments retain the general length-based copy.
    size_t length = part->len;
    if (length == 1) *destination = part->chars[0];
    else memcpy(destination, part->chars, length);
    return length;
}

static String* string_buffer_copy_join(String* const* parts, int count,
        size_t capacity, size_t required, bool ascii, bool owned) {
    size_t bytes = sizeof(String) + capacity + 1;
    if (bytes > (size_t)INT_MAX) return NULL;
    // Every source can move during allocation, including converted temporaries.
    RootSpan roots(count);
    uint64_t* homes = roots.words();
    for (int i = 0; i < count; i++) {
        if (homes) homes[i] = (uint64_t)(uintptr_t)parts[i];
    }
    String* result = (String*)heap_alloc((int)bytes, LMD_TYPE_STRING);
    if (!result) return NULL;
    result->len = (uint32_t)required;
    result->flags = 0;
    result->is_ascii = ascii;
    result->is_buffer = owned;
    size_t offset = 0;
    for (int i = 0; i < count; i++) {
        String* part = homes ? (String*)(uintptr_t)homes[i] : parts[i];
        offset += string_builder_copy_part(result->chars + offset, part);
    }
    result->chars[offset] = 0;
    string_profile_append(count, required, false);
    return result;
}

// Specialize the binary API's fixed count without duplicating reserve/copy code.
// Otherwise the release compiler keeps a variable-count loop and stack array
// wrapper even for every single-piece append.
template<int fixed_count>
static String* string_buffer_join(String* const* parts, int variable_count, bool owned) {
    const int count = fixed_count ? fixed_count : variable_count;
    size_t required = 0;
    bool ascii = true;
    bool overlaps = false;
    for (int i = 0; i < count; i++) {
        if (!parts[i] || parts[i]->len > UINT32_MAX - required) return &STR_ERROR;
        required += parts[i]->len;
        ascii = ascii && parts[i]->is_ascii;
        if (i && parts[i] == parts[0]) overlaps = true;
    }
    gc_header_t* header = NULL;
    size_t capacity = required;
    bool reuse = owned && !overlaps && string_is_owned_buffer(parts[0], &header);
    if (reuse) {
        capacity = (size_t)header->alloc_size - sizeof(String) - 1;
        if (capacity < required) {
            if (capacity < 64) capacity = 64;
            while (capacity < required) {
                capacity = capacity > UINT32_MAX / 2 ? required : capacity * 2;
            }
        } else {
            String* result = parts[0];
            size_t offset = result->len;
            for (int i = 1; i < count; i++) {
                offset += string_builder_copy_part(result->chars + offset, parts[i]);
            }
            result->chars[offset] = 0;
            string_profile_append(count, required - result->len, true);
            result->len = (uint32_t)offset;
            result->is_ascii = ascii;
            return result;
        }
    }
    return string_buffer_copy_join(parts, count, capacity, required, ascii, owned);
}

String *fn_strcat(String *left, String *right) {
    String* parts[] = {left, right};
    return string_buffer_join<2>(parts, 2, true);
}

Item fn_strcat_chr(Item prefix, Item code) {
    String* left = get_type_id(prefix) == LMD_TYPE_STRING ? prefix.get_string() : NULL;
    gc_header_t* header = NULL;
    uint64_t point = code.item - ITEM_INT;
    // Only the consuming assignment may append. A byte, including NUL,
    // preserves the existing ASCII flag and needs no temporary String.
    if (left && point < 128) {
        if (string_is_owned_buffer(left, &header) &&
                left->len < header->alloc_size - sizeof(String) - 1) {
            left->chars[left->len++] = (char)point;
            left->chars[left->len] = 0;
            string_profile_append(2, 1, true);
            return prefix;
        }
        if (String* byte = get_ascii_char_string((unsigned char)point)) {
            String* parts[] = {left, byte};
            // Reserve one short run on the first append. Later growth
            // follows the same geometric policy as ordinary concatenation.
            size_t size = (size_t)left->len + 1;
            // s2it tests its argument before tagging it. Append exactly once.
            String* joined = size <= 16
                ? string_buffer_copy_join(parts, 2, 16, size, left->is_ascii, true)
                : fn_strcat(left, byte);
            return {.item = s2it(joined)};
        }
    }
    RootFrame roots(1);
    Rooted<Item> saved(roots, prefix);
    Item suffix = fn_chr(code);
    if (get_type_id(saved.get()) != LMD_TYPE_STRING || item_is_error(suffix)) return fn_join(saved.get(), suffix);
    String* joined = fn_strcat(saved.get().get_string(), suffix.get_string());
    return {.item = s2it(joined)};
}

// The MIR owner path knows its exact arity. These entries retain the shared
// builder implementation while avoiding the variadic ABI and dynamic-count
// join loop for common multi-piece appends.
#define LAMBDA_STRING_FIXED_APPEND(name, count, parameters, ...) \
    String *name parameters { \
        String* joined[] = {__VA_ARGS__}; \
        return string_buffer_join<count>(joined, count, true); \
    }

LAMBDA_STRING_FIXED_APPEND(fn_strcat3, 3,
    (String *part0, String *part1, String *part2), part0, part1, part2)
LAMBDA_STRING_FIXED_APPEND(fn_strcat4, 4,
    (String *part0, String *part1, String *part2, String *part3),
    part0, part1, part2, part3)
LAMBDA_STRING_FIXED_APPEND(fn_strcat5, 5,
    (String *part0, String *part1, String *part2, String *part3, String *part4),
    part0, part1, part2, part3, part4)
LAMBDA_STRING_FIXED_APPEND(fn_strcat6, 6,
    (String *part0, String *part1, String *part2, String *part3, String *part4,
        String *part5), part0, part1, part2, part3, part4, part5)

#undef LAMBDA_STRING_FIXED_APPEND

String *fn_strcat_many(int64_t owned, int64_t count, ...) {
    if (count < 2 || count > LAMBDA_STRING_CONCAT_MAX_PARTS) return &STR_ERROR;
    String* parts[LAMBDA_STRING_CONCAT_MAX_PARTS];
    va_list args;
    va_start(args, count);
    for (int i = 0; i < count; i++) parts[i] = va_arg(args, String*);
    va_end(args);
    return string_buffer_join<0>(parts, (int)count, owned != 0);
}

String *fn_strcat_values(int64_t owned, int64_t count, ...) {
    if (count < 2 || count > LAMBDA_STRING_CONCAT_MAX_PARTS) return &STR_ERROR;
    Item incoming[LAMBDA_STRING_CONCAT_MAX_PARTS];
    bool converts = false;
    va_list args;
    va_start(args, count);
    for (int i = 0; i < count; i++) {
        incoming[i].item = va_arg(args, uint64_t);
        TypeId type = get_type_id(incoming[i]);
        converts |= type != LMD_TYPE_STRING && type != LMD_TYPE_INT;
    }
    va_end(args);
    // finite integer rendering cannot collect. The join roots its sources if
    // it allocates; only generic conversions need an additional construction frame.
    RootSpan roots(converts ? (size_t)count : 0);
    if (converts && !roots.valid()) return &STR_ERROR;
    Item* values = converts ? roots.items() : incoming;
    if (converts) memcpy(values, incoming, (size_t)count * sizeof(Item));
    struct IntegerText { alignas(String) char bytes[sizeof(String) + PRINT_INT_VALUE_CHARS_CAP]; };
    IntegerText text[LAMBDA_STRING_CONCAT_MAX_PARTS];
    String* parts[LAMBDA_STRING_CONCAT_MAX_PARTS];
    for (int i = 0; i < count; i++) {
        TypeId type = get_type_id(values[i]);
        if (type == LMD_TYPE_STRING) { parts[i] = values[i].get_safe_string(); continue; }
        if (type == LMD_TYPE_INT) {
            String* part = (String*)text[i].bytes;
            part->len = (uint32_t)print_int_value_chars(part->chars, lambda_int_item_value(values[i]));
            part->flags = 0; part->is_ascii = 1;
            if (part->len) { parts[i] = part; continue; }
        }
        // formatting uses the canonical spelling (S4.1.2); original and converted
        // heap strings stay precisely rooted across later conversions and the join.
        parts[i] = fn_string(values[i]);
        values[i].item = s2it(parts[i]);
    }
    return string_buffer_join<0>(parts, (int)count, owned != 0);
}

String *fn_string_freeze(String *str) {
    if (str && str->is_buffer) {
        // The MIR owner is about to publish this value through an ordinary
        // read, so later concatenation must allocate rather than alter an alias.
        str->is_buffer = 0;
        string_profile_note(STRING_FREEZES);
    }
    return str;
}

static String* fn_concat_string_items(Item left, Item right) {
    string_profile_note(STRING_GENERIC_JOINS);
    // The second conversion can collect the first conversion result before
    // fn_strcat receives it, so conversion temporaries need native homes too.
    RootFrame roots(2);
    Rooted<String*> left_str(roots, fn_string(left));
    Rooted<String*> right_str(roots, (String*)NULL);
    right_str.set(fn_string(right));
    // Generic fn_join has no ownership proof; even an owned buffer may have
    // escaped through an earlier container or function result.
    String* parts[] = {left_str.get(), right_str.get()};
    return string_buffer_join<2>(parts, 2, false);
}

bool lambda_value_rep_proves_contract(Item value, Type* contract);
static bool array_rebuild_native_lane(Item source, const LaneStorageDesc* desc,
    Item* rebuilt);
static bool array_native_lane_supported(const LaneStorageDesc* desc);

// callers already proved every result element; restore only its physical
// carrier, then confirm rank/counts before publishing the certificate.
Item lambda_array_restore_rep_cert(Item result, ArrayRepCert* cert) {
    if (!cert || !(cert->flags & ARRAY_REP_CERT_EXACT) || !cert->immediate_element) return result;
    RootFrame roots(1);
    Rooted<Item> rooted_result(roots, result);
    LaneStorageDesc lane = {};
    if (get_type_id(rooted_result.get()) == LMD_TYPE_ARRAY &&
            lambda_type_array_lane_storage_desc(cert->immediate_element, &lane) &&
            array_native_lane_supported(&lane) &&
            !array_native_lane_matches_desc(rooted_result.get().array, &lane)) {
        Item rebuilt = ItemNull;
        if (!array_rebuild_native_lane(rooted_result.get(), &lane, &rebuilt)) {
            return rooted_result.get();
        }
        rooted_result.set(rebuilt);
    }
    lambda_array_install_rep_cert(rooted_result.get(), cert);
    if (!lambda_array_rep_proves_cert(rooted_result.get(), cert, true)) {
        lambda_array_clear_rep_cert(rooted_result.get());
    }
    return rooted_result.get();
}

// `acc ++ [x]` under a typed accumulator: when one operand carries an exact
// representation certificate and every element of the other operand proves
// that certificate's element contract (or carries the same certificate), the
// concatenation is the same T[] -- publish the certificate on the result,
// laid out in the certificate's native lane when it has one (a record lane
// for `Node[]`). Without it every `acc: T[]` crossing re-admitted and rebuilt
// the whole accumulator, quadratic per list (prettier_ast2 join_docs_at /
// print_nodes_at). lambda_array_rep_proves_cert re-checks the final layout.
static Item array_concat_inherit_cert(Item result, Item left, Item right) {
    ArrayRepCert* left_cert = left.array ? left.array->rep_cert : NULL;
    ArrayRepCert* right_cert = right.array ? right.array->rep_cert : NULL;
    ArrayRepCert* cert = left_cert ? left_cert : right_cert;
    if (!cert || !cert->immediate_element || cert->rank != 1) return result;
    // item_at may box a wide element and the lane rebuild allocates: the
    // fresh result and the operand being proven stay rooted across both
    RootFrame roots(2);
    Rooted<Item> rooted_result(roots, result);
    Rooted<Item> rooted_other(roots, cert == left_cert ? right : left);
    ArrayRepCert* other_cert = cert == left_cert ? right_cert : left_cert;
    if (other_cert != cert) {
        int64_t count = rooted_other.get().array->length;
        for (int64_t i = 0; i < count; i++) {
            if (!lambda_value_rep_proves_contract(item_at(rooted_other.get(), i),
                    cert->immediate_element)) {
                return rooted_result.get();
            }
        }
    }
    return lambda_array_restore_rep_cert(rooted_result.get(), cert);
}

// A certified native Array already stores its elements in the destination
// layout. Build the joined lane directly instead of boxing its prefix into a
// generic Array and re-admitting that whole prefix at the next typed boundary.
static bool array_concat_native_lane(Item left, Item right, Item* joined) {
    Array* la = left.array;
    Array* ra = right.array;
    ArrayRepCert* cert = la ? la->rep_cert : NULL;
    if (!joined || !la || !ra || !cert || !cert->immediate_element ||
            cert->rank != 1 || !array_has_native_lane(la) ||
            la->is_view || la->is_ndim || ra->is_view || ra->is_ndim ||
            la->length < 0 || ra->length < 0 ||
            la->length > INT64_MAX - ra->length ||
            !lambda_array_rep_proves_cert(left, cert, true)) return false;
    LaneStorageDesc lane = {};
    if (!lambda_type_array_lane_storage_desc(cert->immediate_element, &lane) ||
            !array_native_lane_supported(&lane) ||
            lane.kind != LANE_STORAGE_POINTER ||
            !array_native_lane_matches_desc(la, &lane)) return false;

    RootFrame roots(4);
    Rooted<Item> rooted_left(roots, left);
    Rooted<Item> rooted_right(roots, right);
    Rooted<Array*> rooted_result(roots, array_plain());
    Rooted<Item> rooted_element(roots, ItemNull);
    if (!rooted_result.get()) {
        *joined = ItemError;
        return true;
    }
    array_native_lane_configure(rooted_result.get(), &lane);
    la = rooted_left.get().array;
    ra = rooted_right.get().array;
    int64_t total = la->length + ra->length;
    if (!array_reserve_append_slots(rooted_result.get(), total)) {
        *joined = ItemError;
        return true;
    }
    la = rooted_left.get().array;
    ra = rooted_right.get().array;
    Array* result = rooted_result.get();
    size_t slot_size = array_native_lane_slot_size(result);
    if (la->length) {
        memcpy(result->items, la->items, (size_t)la->length * slot_size);
    }
    result->length = la->length;
    bool right_lane = ra->rep_cert == cert &&
        lambda_array_rep_proves_cert(rooted_right.get(), cert, true) &&
        array_native_lane_matches_desc(ra, &lane);
    if (right_lane) {
        if (ra->length) {
            memcpy(array_native_lane_slot(result, result->length), ra->items,
                (size_t)ra->length * slot_size);
        }
        result->length = total;
    } else {
        for (int64_t i = 0; i < rooted_right.get().array->length; i++) {
            rooted_element.set(item_at(rooted_right.get(), i));
            if (!lambda_value_rep_proves_contract(rooted_element.get(),
                    cert->immediate_element) ||
                    !array_native_lane_store(rooted_result.get(),
                        rooted_result.get()->length,
                        rooted_element.get())) {
                return false;
            }
            result = rooted_result.get();
            result->length++;
        }
    }
    result = rooted_result.get();
    // S9.3.1 (LR12-47): the joined lane shares every operand item.
    array_capture_items(result, 0, result->length);
    lambda_array_install_rep_cert({.array = result}, cert);
    if (!lambda_array_rep_proves_cert({.array = result}, cert, true)) {
        lambda_array_clear_rep_cert({.array = result});
    }
    *joined = {.array = result};
    return true;
}

// The two-sequence arm of `++` (S10.6.1): concatenate the items, keeping a
// packed lane when both sides share it. The caller decides the result's kind.
static Item fn_join_sequences(Item left, Item right, TypeId left_type, TypeId right_type) {
    if (left_type == LMD_TYPE_ARRAY && right_type == LMD_TYPE_ARRAY &&
            !item_is_list(left) && !item_is_list(right)) {
        Item native_result = ItemNull;
        if (array_concat_native_lane(left, right, &native_result)) return native_result;
    }
    // An N-D array's items are its leading-axis rows (S11.1.1v3), so it joins
    // row by row; its flat leaves are storage, not items (S10.6.1).
    bool rows = (left_type == LMD_TYPE_ARRAY_NUM && array_num_rank(left.array_num) > 1) ||
        (right_type == LMD_TYPE_ARRAY_NUM && array_num_rank(right.array_num) > 1);
    // same-type optimization: direct memcpy of native items (not for Range)
    bool same_lane = !rows && (left_type != LMD_TYPE_ARRAY_NUM || right_type != LMD_TYPE_ARRAY_NUM ||
        left.array_num->get_elem_type() == right.array_num->get_elem_type());
    // A native-lane operand (an admitted `T?[]`) holds lane words, not Items,
    // so it takes the element-wise path below, which decodes every slot.
    bool native_lane = left_type == LMD_TYPE_ARRAY && right_type == LMD_TYPE_ARRAY &&
        (array_has_native_lane(left.array) || array_has_native_lane(right.array));
    if (left_type == right_type && left_type != LMD_TYPE_RANGE && same_lane && !native_lane) {
        if (left_type == LMD_TYPE_ARRAY_NUM) {
            ArrayNum *la = left.array_num, *ra = right.array_num;
            int64_t total = la->length + ra->length;
            ArrayNum *result = (ArrayNum *)heap_calloc(sizeof(ArrayNum), LMD_TYPE_ARRAY_NUM);
            result->type_id = LMD_TYPE_ARRAY_NUM;
            result->set_elem_type(la->get_elem_type());
            result->length = total;  result->capacity = total;
            RootFrame roots(1);
            Rooted<ArrayNum*> rooted_result(roots, result);
            size_t elem_size = ELEM_TYPE_SIZE[la->get_elem_type() >> 4];
            result->data = heap_data_alloc(total * elem_size);
            result = rooted_result.get();
            // copy positions, not bytes: a strided view (a row of a transposed
            // matrix) is not the next `length` elements of its base
            if (!array_num_copy_same_type_bytes(result, 0, la, 0, la->length) ||
                    !array_num_copy_same_type_bytes(result, la->length, ra, 0, ra->length)) {
                return ItemError;
            }
            return array_concat_inherit_cert({.array_num = result}, left, right);
        }
        // a view or N-D array stores a descriptor in extra, not a scalar tail
        // count. Reserve one tail word per item so copied wide scalars fit.
        Array *la = left.array, *ra = right.array;
        int64_t total_len = la->length + ra->length;
        int64_t total_extra = (la->is_view || la->is_ndim ? la->length : la->extra) +
                              (ra->is_view || ra->is_ndim ? ra->length : ra->extra);
        // destination allocation may collect, so retain both sources and result.
        RootFrame roots(3);
        Rooted<Item> rooted_left(roots, left);
        Rooted<Item> rooted_right(roots, right);
        Array *result = (Array *)heap_calloc(sizeof(Array) + sizeof(Item)*(total_len + total_extra), left_type);
        if (!result) return ItemError;
        Rooted<Array*> rooted_result(roots, result);
        la = rooted_left.get().array;
        ra = rooted_right.get().array;
        result->type_id = left_type;
        result->length = total_len;
        result->capacity = total_len + total_extra;
        result->extra = 0;
        result->items = (Item*)(result + 1);
        // Source tail pointers cannot survive after either operand dies.
        array_copy_owned_items(result, 0, la->items, la->length);
        array_copy_owned_items(result, la->length, ra->items, ra->length);
        // S9.3.1 (LR12-47): the result shares every operand item.
        array_capture_items(result, 0, total_len);
        return array_concat_inherit_cert({.array = rooted_result.get()},
                                         rooted_left.get(), rooted_right.get());
    }
    // different types: produce generic Array, convert typed elements to Items
    int64_t left_len = fn_seq_count(left), right_len = fn_seq_count(right);
    int64_t total_len = left_len + right_len;
    // item_at allocates (a boxed wide scalar, an N-D row view): keep the
    // operands and the destination rooted across every read
    RootFrame roots(3);
    Rooted<Item> rooted_left(roots, left);
    Rooted<Item> rooted_right(roots, right);
    // A typed source can expose one external scalar payload per element;
    // reserve the exact worst-case tail before copy-in discovers the mix.
    Array *result = (Array *)heap_calloc(sizeof(Array) + sizeof(Item)*(total_len * 2), LMD_TYPE_ARRAY);
    if (!result) return ItemError;
    Rooted<Array*> rooted_result(roots, result);
    result->type_id = LMD_TYPE_ARRAY;
    result->length = total_len;
    result->capacity = total_len * 2;
    result->extra = 0;
    result->items = (Item*)(result + 1);
    for (int64_t i = 0; i < left_len; i++)
        array_set(rooted_result.get(), i, item_at(rooted_left.get(), i));
    for (int64_t i = 0; i < right_len; i++)
        array_set(rooted_result.get(), left_len + i, item_at(rooted_right.get(), i));
    // S9.3.1 (LR12-47): the result shares every operand item.
    array_capture_items(rooted_result.get(), 0, total_len);
    return {.array = rooted_result.get()};
}

// S10.6.1: `++` concatenates sequences and places every other value as one
// item. A sequence is a list, an array (packed or generic) or a range -- text
// is a scalar here, the one place where S2.5.8's "placed as one value" rule
// differs from the sequence walk.
static bool join_operand_is_sequence(TypeId type_id) {
    return type_id == LMD_TYPE_ARRAY || type_id == LMD_TYPE_ARRAY_NUM ||
        type_id == LMD_TYPE_RANGE;
}

// maps merge with maps; maps and elements are not scalar sequence operands
// (S10.6.1v2).
static bool join_operand_is_scalar(TypeId type_id) {
    return type_id <= LMD_TYPE_BINARY || type_id == LMD_TYPE_PATH;
}

// One operand's contribution: a sequence gives its items, anything else gives
// itself. The destination stays rooted across the reads, which may box a wide
// scalar out of a packed lane.
static void join_push_operand(Array* out, Item value, bool is_sequence) {
    // S9.3.1 (LR12-47): the result shares the operand or its items.
    if (!is_sequence) { array_push_verbatim_capture(out, value); return; }
    RootFrame roots(2);
    Rooted<Array*> rooted_out(roots, out);
    Rooted<Item> rooted_value(roots, value);
    int64_t count = fn_seq_count(rooted_value.get());
    for (int64_t i = 0; i < count; i++) {
        array_push_verbatim_capture(rooted_out.get(), item_at(rooted_value.get(), i));
    }
}

// A local `x = x ++ rhs` can consume its old open Array after the assignment
// has evaluated rhs. Detach shared snapshots first; a reserve failure falls
// back before changing the visible length (S9.1.2, S10.6.1).
Item fn_join_consume_open_array(Item left, Item right) {
    if (get_type_id(left) != LMD_TYPE_ARRAY ||
            get_type_id(right) != LMD_TYPE_ARRAY) return fn_join(left, right);
    Array* left_array = left.array;
    Array* right_array = right.array;
    if (!left_array || !right_array || item_is_list(left) ||
            left_array->type || left_array->data ||
            left_array->is_view || left_array->is_ndim ||
            right_array->is_view || right_array->is_ndim ||
            array_has_native_lane(left_array) || array_has_native_lane(right_array) ||
            left_array->rep_cert || right_array->rep_cert ||
            right_array->length < 0 || right_array->extra < 0 ||
            right_array->length > INT64_MAX - right_array->extra) {
        return fn_join(left, right);
    }
    RootFrame roots(2);
    Rooted<Item> rooted_left(roots, left);
    Rooted<Item> rooted_right(roots, right);
    // The RHS may be the old LHS itself or share its buffer through a view.
    // Force a snapshot before any append can overwrite its source positions.
    if (left_array == right_array || left_array->items == right_array->items) {
        cow_mark_shared(rooted_left.get());
    }
    rooted_left.set(cow_prepare_write(rooted_left.get()));
    if (get_type_id(rooted_left.get()) == LMD_TYPE_ERROR) return ItemError;
    left_array = rooted_left.get().array;
    right_array = rooted_right.get().array;
    int64_t right_length = right_array->length;
    if (!array_reserve_append_slots(left_array,
            right_length + right_array->extra)) {
        return fn_join(rooted_left.get(), rooted_right.get());
    }
    left_array = rooted_left.get().array;
    right_array = rooted_right.get().array;
    array_copy_owned_items(left_array, left_array->length,
        right_array->items, right_length);
    // S9.3.1 (LR12-47): the right operand still holds the appended items.
    // The consumed left operand has no other observer, so only these are marked.
    array_capture_items(left_array, left_array->length, left_array->length + right_length);
    left_array->length += right_length;
    return rooted_left.get();
}

// A direct small-literal append constructs its literal only on a failed proof.
// Sequence append keeps the original RHS unchanged on that same fallback.
static Item join_consume_cert_array_fallback(Item left, Item right,
        Item second, int literal_count) {
    if (!literal_count) return fn_join(left, right);
    RootFrame roots(5);
    Rooted<Item> rooted_left(roots, left);
    Rooted<Item> rooted_right(roots, right);
    Rooted<Item> rooted_second(roots, second);
    Rooted<Array*> literal(roots, array_plain());
    if (!literal.get()) return ItemError;
    array_push(literal.get(), rooted_right.get());
    if (literal_count == 2) array_push(literal.get(), rooted_second.get());
    Rooted<Item> finished(roots, array_end(literal.get()));
    return fn_join(rooted_left.get(), finished.get());
}

// `left ++ [item]` still returns a fresh Array. Its literal is disposable
// when the left carrier is plain and one item cannot splice or promote an N-D
// numeric RHS; copy into the final owner directly (S9.1.2, S10.6.1).
Item fn_join_fresh_array_item(Item left, Item element) {
    TypeId element_type = get_type_id(element);
    if (get_type_id(left) == LMD_TYPE_ARRAY_NUM && !left.array_num->rep_cert &&
            array_num_rank(left.array_num) == 1 && left.array_num->length < INT64_MAX) {
        ArrayNumElemType lane;
        Type* contract = lambda_canonical_type_for_id(element_type);
        if (lambda_array_num_elem_type_for_contract(contract, &lane) &&
                lane == left.array_num->get_elem_type()) {
            // a same-lane singleton has the literal's packed representation;
            // retain source owners while allocating the final array (D6.3).
            RootFrame roots(3);
            Rooted<ArrayNum*> source(roots, left.array_num);
            Rooted<Item> member(roots, element);
            int64_t length = source.get()->length;
            Rooted<ArrayNum*> result(roots, array_num_new(lane, length + 1));
            if (!result.get()) return ItemError;
            if (!array_num_copy_same_type_bytes(result.get(), 0, source.get(), 0, length) ||
                    !array_num_store_admitted(result.get(), length, member.get())) return ItemError;
            return {.array_num = result.get()};
        }
    }
    if (get_type_id(left) != LMD_TYPE_ARRAY || item_is_list(left) ||
            element.item == ITEM_NULL_SPREADABLE || item_is_list(element) ||
            element_type == LMD_TYPE_ARRAY_NUM || element_type == LMD_TYPE_ERROR) {
        return join_consume_cert_array_fallback(left, element, ItemNull, 1);
    }
    Array* la = left.array;
    if (!la || la->type || la->data || la->is_view || la->is_ndim ||
            array_has_native_lane(la) || la->rep_cert ||
            la->length < 0 || la->extra < 0 ||
            la->length > INT64_MAX - la->extra - 3 ||
            (la->length && !la->items)) {
        return join_consume_cert_array_fallback(left, element, ItemNull, 1);
    }
    RootFrame roots(3);
    Rooted<Item> rooted_left(roots, left);
    Rooted<Item> rooted_element(roots, element);
    Rooted<Array*> result(roots, array_plain());
    if (!result.get()) return ItemError;
    la = rooted_left.get().array;
    // Reserve scalar tail homes before copying so array_set cannot relocate
    // the source buffer midway through its owned-item walk.
    if (!array_reserve_append_slots(result.get(), la->length + la->extra + 2)) {
        return join_consume_cert_array_fallback(rooted_left.get(),
            rooted_element.get(), ItemNull, 1);
    }
    la = rooted_left.get().array;
    array_copy_owned_items(result.get(), 0, la->items, la->length);
    result.get()->length = la->length;
    // S9.3.1 (LR12-47): the left operand still holds its items. The literal's
    // item was captured where the literal was compiled.
    array_capture_items(result.get(), 0, la->length);
    array_push(result.get(), rooted_element.get());
    return {.array = result.get()};
}





Item fn_join(Item left, Item right) {
    GUARD_ERROR2(left, right);
    // S10.6.1v2: maps merge, sequences concatenate, scalars form text and
    // null is the identity; a path on the left keeps S2.4.2v4.
    TypeId left_type = get_type_id(left), right_type = get_type_id(right);

    if (right_type == LMD_TYPE_PATH && left_type != LMD_TYPE_PATH)
        return runtime_error_itemf(ERR_TYPE_MISMATCH, "'++' requires a path before a relative path");

    // Handle path concatenation first (path must be on the left)
    if (left_type == LMD_TYPE_PATH) {
        Path* left_path = left.path;
        Pool* pool = eval_context_get_pool();

        if (right_type == LMD_TYPE_STRING) {
            // path ++ string: add string as new segment
            String* right_str = right.get_safe_string();
            Path* result = path_extend_len(pool, left_path, right_str->chars, right_str->len);
            return {.path = result};
        }
        else if (right_type == LMD_TYPE_SYMBOL) {
            // path ++ symbol: add symbol name as new segment
            Symbol* right_sym = right.get_safe_symbol();
            Path* result = path_extend_len(pool, left_path, right_sym->chars, right_sym->len);
            return {.path = result};
        }
        else if (right_type == LMD_TYPE_PATH) {
            // path ++ path: concat if right is relative, error if absolute
            Path* right_path = right.path;
            if (path_is_absolute(right_path)) {
                return runtime_error_itemf(ERR_TYPE_MISMATCH, "fn_join: cannot concatenate path with absolute path");
            }
            // Concatenate relative/parent path to base path
            Path* result = path_concat(pool, left_path, right_path);
            return {.path = result};
        }
        else {
            return runtime_error_itemf(ERR_TYPE_MISMATCH, "fn_join: path can only be concatenated with string, symbol, or relative path, got %s",
                type_info[right_type].name);
        }
    }

    bool left_map = left_type == LMD_TYPE_MAP || left_type == LMD_TYPE_VMAP;
    bool right_map = right_type == LMD_TYPE_MAP || right_type == LMD_TYPE_VMAP;
    if ((left_map && right_type == LMD_TYPE_NULL) ||
            (right_map && left_type == LMD_TYPE_NULL)) {
        return cow_capture_value(left_map ? left : right);
    }
    if (left_map && right_map) {
        // reuse spread's key order, override rules and snapshot captures;
        // both source maps must survive allocation of the fresh destination.
        RootFrame roots(3);
        Rooted<Item> rooted_left(roots, left);
        Rooted<Item> rooted_right(roots, right);
        Rooted<Item> merged(roots, map_literal_begin());
        if (get_type_id(merged.get()) == LMD_TYPE_ERROR) return merged.get();
        merged.set(map_literal_spread(merged.get(), rooted_left.get()));
        if (get_type_id(merged.get()) == LMD_TYPE_ERROR) return merged.get();
        return map_literal_spread(merged.get(), rooted_right.get());
    }

    // S10.6.1: a sequence operand decides the shape of the result before any
    // text arm is consulted -- `[1] ++ "ab"` is `[1, "ab"]`, not `"[1]ab"`.
    bool left_seq = join_operand_is_sequence(left_type);
    bool right_seq = join_operand_is_sequence(right_type);
    if (left_seq || right_seq) {
        // null is the identity; the result is the other operand itself, a
        // second observer of it (S9.3.1, LR12-47)
        if (left_type == LMD_TYPE_NULL) return cow_capture_value(right);
        if (right_type == LMD_TYPE_NULL) return cow_capture_value(left);
        if (!(left_seq || join_operand_is_scalar(left_type)) ||
                !(right_seq || join_operand_is_scalar(right_type))) {
            return runtime_error_itemf(ERR_TYPE_MISMATCH, "fn_join: unsupported operand types: %s and %s",
                type_info[left_type].name, type_info[right_type].name);
        }
        // S2.5.7: a list only when no operand is of array kind; a scalar
        // leaves the kind to the sequence it is appended to.
        bool as_list = left_seq && right_seq ? seq_operands_are_lists(left, right)
            : item_is_list(left_seq ? left : right);
        if (left_seq && right_seq) return seq_finish_kind(
            fn_join_sequences(left, right, left_type, right_type), as_list);
        RootFrame roots(3);
        Rooted<Item> rooted_left(roots, left);
        Rooted<Item> rooted_right(roots, right);
        Rooted<Array*> rooted_out(roots, array());
        join_push_operand(rooted_out.get(), rooted_left.get(), left_seq);
        join_push_operand(rooted_out.get(), rooted_right.get(), right_seq);
        return seq_finish_kind({ .array = rooted_out.get() }, as_list);
    }

    if (left_type == LMD_TYPE_BINARY && right_type == LMD_TYPE_BINARY) {
        Binary* result = heap_binary_concat(left.get_safe_binary(), right.get_safe_binary());
        if (!result) {
            return runtime_error_itemf(ERR_OUT_OF_MEMORY, "fn_join: failed to concatenate binary operands");
        }
        return {.item = x2it(result)};
    }

    if (left_type == LMD_TYPE_STRING || right_type == LMD_TYPE_STRING) {
        // null ++ string → string, string ++ null → string
        if (left_type == LMD_TYPE_NULL) return right;
        if (right_type == LMD_TYPE_NULL) return left;
        String *result = fn_concat_string_items(left, right);
        return {.item = s2it(result)};
    }
    else if (left_type == LMD_TYPE_SYMBOL || right_type == LMD_TYPE_SYMBOL) {
        // null ++ symbol → symbol, symbol ++ null → symbol
        if (left_type == LMD_TYPE_NULL) return right;
        if (right_type == LMD_TYPE_NULL) return left;
        String *result = fn_concat_string_items(left, right);
        // Symbol allocation is another safepoint before it copies the inline
        // characters from the intermediate String.
        RootFrame roots(1);
        Rooted<String*> rooted_result(roots, result);
        // Create a proper Symbol from the concatenated string
        result = rooted_result.get();
        Symbol* sym = heap_create_symbol(result->chars, result->len);
        return {.item = y2it(sym)};
    }
    if (left_type <= LMD_TYPE_BINARY && right_type <= LMD_TYPE_BINARY) {
        // scalar ++ scalar: convert both to string and concatenate
        if (left_type == LMD_TYPE_NULL) return right;
        if (right_type == LMD_TYPE_NULL) return left;
        String *result = fn_concat_string_items(left, right);
        return {.item = s2it(result)};
    }
    else {
        return runtime_error_itemf(ERR_TYPE_MISMATCH, "fn_join: unsupported operand types: %s and %s",
            type_info[left_type].name, type_info[right_type].name);   // type mismatch
    }
}

// ---------------------------------------------------------------------------
// S10.1.1v2: `|`, `&` and `!` are the type operators, and only that. In a value
// expression they build a type from their operands -- a type operand is itself,
// a scalar reads as its literal type -- and never collapse: `1 | 2` is the type
// admitting 1 or 2, `1 | 1` is a type too, `int | null` is `int?`. The set
// algebra on containers these symbols once did is `unique`, `intersect` and
// `except` (lambda-vector.cpp). Type context never reaches here: the type
// parser builds those types.

// the payload behind a type value: a TypeType wrapper's type, else the type itself
static Type* type_op_payload(Type* type) {
    if (type && type->type_id == LMD_TYPE_TYPE && type->kind == TYPE_KIND_SIMPLE) {
        return ((TypeType*)type)->type;
    }
    return type;
}

// a String copied into the runtime pool, which a type value may hold
static String* type_op_pool_string(const char* chars, uint32_t len) {
    String* copy = (String*)pool_alloc(context->pool, sizeof(String) + len + 1);
    copy->len = len;
    copy->flags = 0;
    copy->is_ascii = str_is_ascii(chars, len);
    memcpy(copy->chars, chars, len);
    copy->chars[len] = 0;
    return copy;
}

// A scalar's literal type -- the type admitting exactly that value, as the
// builder makes for a literal in type position -- allocated in the runtime pool,
// since a type value is not GC-managed and must outlive the value it came from.
static Type* type_op_literal_type(Item value) {
    Pool* pool = context->pool;
    TypeId type_id = get_type_id(value);
    switch (type_id) {
    case LMD_TYPE_NULL:
        return &TYPE_NULL;
    case LMD_TYPE_BOOL:
        // the two bool literal types are static singletons (LR03-31)
        return value.bool_val ? (Type*)&LIT_BOOL_TRUE : (Type*)&LIT_BOOL_FALSE;
    case LMD_TYPE_DTIME: {
        // a DateTime is a value, so the literal type holds its own copy
        TypeDateTime* t = (TypeDateTime*)alloc_type(pool, LMD_TYPE_DTIME, sizeof(TypeDateTime));
        t->datetime = value.get_datetime();
        t->const_index = -1;
        t->is_literal = 1;
        return (Type*)t;
    }
    case LMD_TYPE_BINARY: {
        // the bytes are copied into the pool, as a binary literal's are
        Binary* source = value.get_binary();
        if (!source) return NULL;
        TypeBinaryConst* t = (TypeBinaryConst*)alloc_type(pool, LMD_TYPE_BINARY,
            sizeof(TypeBinaryConst));
        t->binary = pool_binary_from_bytes(pool, binary_data(source), binary_length(source));
        if (!t->binary) return NULL;
        t->const_index = -1;
        t->is_literal = 1;
        return (Type*)t;
    }
    case LMD_TYPE_INT: case LMD_TYPE_INT64: {
        int64_t v = 0;
        if (!lambda_item_to_int64_exact(value, &v)) return NULL;
        TypeInt64* t = (TypeInt64*)alloc_type(pool, type_id, sizeof(TypeInt64));
        t->int64_val = v;
        t->is_literal = 1;
        return (Type*)t;
    }
    case LMD_TYPE_FLOAT: {
        TypeFloat* t = (TypeFloat*)alloc_type(pool, LMD_TYPE_FLOAT, sizeof(TypeFloat));
        t->double_val = it2d(value);
        t->is_literal = 1;
        return (Type*)t;
    }
    case LMD_TYPE_STRING: case LMD_TYPE_SYMBOL: {
        const char* chars = value.get_chars();
        uint32_t len = value.get_len();
        if (!chars) return NULL;
        TypeString* t = (TypeString*)alloc_type(pool, type_id, sizeof(TypeString));
        if (type_id == LMD_TYPE_STRING) {
            t->string = type_op_pool_string(chars, len);
        } else {
            Symbol* copy = (Symbol*)pool_alloc(pool, sizeof(Symbol) + len + 1);
            memset(copy, 0, sizeof(Symbol));
            copy->len = len;
            copy->kind = SYMBOL_LAMBDA_NAME;
            memcpy(copy->chars, chars, len);
            copy->chars[len] = 0;
            t->string = (String*)copy;
        }
        t->is_literal = 1;
        return (Type*)t;
    }
    default:
        return NULL;
    }
}

// wraps a payload type as a type value, the way the builder does for type syntax
static Item type_op_value(Type* payload) {
    TypeType* wrapper = (TypeType*)alloc_type(context->pool, LMD_TYPE_TYPE, sizeof(TypeType));
    wrapper->type = payload;
    return (Item){.item = (uint64_t)(uintptr_t)wrapper};
}

// S10.1.1v2: a container operand reads as its literal type too -- the pattern
// its own literal spells in type position, so `let t = [1, 2] | 3` is the type
// `type T = [1, 2] | 3` names. It is built in the runtime pool: a scalar slot
// or field holds its literal value's pool copy, a nested container its own
// type, a type value itself, so the type keeps nothing of the GC heap.
static Type* type_op_operand_type(Item operand, int depth);

// one slot of a sequence pattern, filled as fill_sequence_pattern_slots does
// for type syntax: a scalar by value, anything else by type
static bool type_op_slot(Item element, int depth, Item* pattern, uint8_t* is_type) {
    TypeId type_id = get_type_id(element);
    if (type_id == LMD_TYPE_NULL) {
        *pattern = ItemNull;
        *is_type = 0;
        return true;
    }
    Type* slot = type_id == LMD_TYPE_TYPE ? element.type
        : type_op_operand_type(element, depth + 1);
    if (!slot) return false;
    Item literal;
    if (type_id != LMD_TYPE_TYPE && lambda_literal_contract_value(slot, &literal)) {
        *pattern = literal;
        *is_type = 0;
        return true;
    }
    pattern->type = type_id == LMD_TYPE_TYPE ? slot : type_op_value(slot).type;
    *is_type = 1;
    return true;
}

static TypeList* type_op_sequence_pattern(int64_t count) {
    Pool* pool = context->pool;
    TypeList* type = (TypeList*)alloc_type(pool, LMD_TYPE_ARRAY, sizeof(TypeList));
    type->type_index = -1;
    type->length = count;
    if (count > 0) {
        type->item_patterns = (Item*)pool_calloc(pool, sizeof(Item) * (size_t)count);
        type->item_is_type_pattern = (uint8_t*)pool_calloc(pool, (size_t)count);
    }
    return type;
}

// an array or list is the bracket pattern of its items, rows for an N-D array
static Type* type_op_sequence_type(Item value, int depth) {
    RootFrame roots(1);
    Rooted<Item> source(roots, vector_is_ndim(value) ? vector_unstack_rows(value) : value);
    int64_t count = vector_length(source.get());
    if (count < 0) return NULL;
    TypeList* type = type_op_sequence_pattern(count);
    for (int64_t i = 0; i < count; i++) {
        if (!type_op_slot(vector_get(source.get(), i), depth, &type->item_patterns[i],
                &type->item_is_type_pattern[i])) return NULL;
    }
    return (Type*)type;
}

// a map's fields, or an element's attributes, as a shape of per-field types;
// the names are copied, since a key list's symbols are GC values
static bool type_op_fill_fields(TypeMap* type, Item source, int depth) {
    SymbolKeyList* keys = item_keys(source);
    int64_t count = keys ? symbol_key_list_len(keys) : 0;
    bool ok = true;
    for (int64_t i = 0; i < count && ok; i++) {
        Symbol* key = symbol_key_list_at(keys, i);
        Item field = item_attr(source, key->chars);
        Type* field_type = get_type_id(field) == LMD_TYPE_NULL ? &TYPE_NULL
            : get_type_id(field) == LMD_TYPE_TYPE ? type_op_payload(field.type)
            : type_op_operand_type(field, depth + 1);
        if (!field_type) { ok = false; break; }
        String* name_chars = type_op_pool_string(key->chars, key->len);
        StrView* name = (StrView*)pool_calloc(context->pool, sizeof(StrView));
        ShapeEntry* entry = (ShapeEntry*)pool_calloc(context->pool, sizeof(ShapeEntry));
        name->str = name_chars->chars;
        name->length = key->len;
        entry->name = name;
        shape_entry_set_type(entry, field_type);
        if (type->last) type->last->chain_next = entry;
        else type->shape = entry;
        type->last = entry;
        type->length++;
    }
    if (keys) symbol_key_list_free(keys);
    return ok;
}

static Type* type_op_map_type(Item value, int depth) {
    RootFrame roots(1);
    Rooted<Item> source(roots, value);
    TypeMap* type = (TypeMap*)alloc_type(context->pool, LMD_TYPE_MAP, sizeof(TypeMap));
    type->type_index = -1;
    return type_op_fill_fields(type, source.get(), depth) ? (Type*)type : NULL;
}

// an element is its tag, its attributes and, as a content section, its
// children (S11.1.6v3); with no children the content stays open, as `<br>` in
// type position leaves it
static Type* type_op_element_type(Item value, int depth) {
    RootFrame roots(1);
    Rooted<Item> source(roots, value);
    Element* element = value.element;
    TypeElmt* source_type = (TypeElmt*)element->type;
    TypeElmt* type = (TypeElmt*)alloc_type(context->pool, LMD_TYPE_ELEMENT, sizeof(TypeElmt));
    type->type_index = -1;
    if (source_type && source_type->name.length) {
        String* tag = type_op_pool_string(source_type->name.str, (uint32_t)source_type->name.length);
        type->name.str = tag->chars;
        type->name.length = source_type->name.length;
        type->name_id = source_type->name_id;
        type->ns = source_type->ns;
    }
    if (!type_op_fill_fields(type, source.get(), depth)) return NULL;
    int64_t count = ((List*)source.get().element)->length;
    if (count > 0) {
        TypeList* content = type_op_sequence_pattern(count);
        for (int64_t i = 0; i < count; i++) {
            if (!type_op_slot(list_get((List*)source.get().element, i), depth,
                    &content->item_patterns[i], &content->item_is_type_pattern[i])) return NULL;
        }
        type->content_list = content;
    }
    return (Type*)type;
}

// a range value is the range type of its bounds, as `is` already reads one (S11.1.3)
static Type* type_op_range_type(Item value) {
    Range* range = value.range;
    TypeRange* type = (TypeRange*)alloc_type_kind(context->pool, TYPE_KIND_RANGE,
        sizeof(TypeRange));
    type->is_char = range->is_char;
    if (!range->is_char) {
        type->start = (Item){.item = i2it(range->start)};
        type->end = (Item){.item = i2it(range->end)};
        return (Type*)type;
    }
    char first[8], last[8];
    size_t first_len = str_utf8_encode((uint32_t)range->start, first, sizeof(first));
    size_t last_len = str_utf8_encode((uint32_t)range->end, last, sizeof(last));
    type->start = (Item){.item = s2it(type_op_pool_string(first, (uint32_t)first_len))};
    type->end = (Item){.item = s2it(type_op_pool_string(last, (uint32_t)last_len))};
    return (Type*)type;
}

static Type* type_op_operand_type(Item operand, int depth) {
    if (depth > 64) return NULL;
    TypeId type_id = get_type_id(operand);
    // a nominal object's identity is not a literal pattern: unruled, so refused
    if ((type_id == LMD_TYPE_MAP || type_id == LMD_TYPE_ELEMENT) &&
            lambda_value_nominal(type_id, (const void*)(uintptr_t)operand.item)) {
        return NULL;
    }
    switch (type_id) {
    case LMD_TYPE_ARRAY: case LMD_TYPE_ARRAY_NUM:
        return type_op_sequence_type(operand, depth);
    case LMD_TYPE_MAP:
        return type_op_map_type(operand, depth);
    case LMD_TYPE_ELEMENT:
        return type_op_element_type(operand, depth);
    case LMD_TYPE_RANGE:
        return type_op_range_type(operand);
    default:
        return type_op_literal_type(operand);
    }
}

// the type an operand stands for: a type's payload, any other value's literal type
static Type* type_op_arm(Item operand) {
    if (get_type_id(operand) == LMD_TYPE_TYPE) return type_op_payload(operand.type);
    Type* literal = type_op_operand_type(operand, 0);
    if (!literal) {
        log_error("type operation: no literal type for a %s operand",
            get_type_name(get_type_id(operand)));
    }
    return literal;
}

static Item type_op_binary_type(Item left_item, Item right_item, Operator op) {
    // reading a container operand's literal type can allocate (its keys and
    // values), so both operands stay rooted until the result is built
    RootFrame roots(2);
    Rooted<Item> left_root(roots, left_item);
    Rooted<Item> right_root(roots, right_item);
    Item left = left_root.get();
    Item right = right_root.get();
    Type* left_arm = type_op_arm(left);
    Type* right_arm = type_op_arm(right);
    if (!left_arm || !right_arm) return ItemError;
    // S11.1.7: an operation that reduces is `none`, or the operand that `none`
    // leaves -- a type operand is itself, a scalar reads as its literal type
    if (Type* reduced = lambda_type_operation_reduced(left_arm, right_arm, op)) {
        if (reduced == &TYPE_NONE) return (Item){.item = (uint64_t)(uintptr_t)&LIT_TYPE_NONE};
        Item operand = reduced == left_arm ? left : right;
        return get_type_id(operand) == LMD_TYPE_TYPE ? operand : type_op_value(reduced);
    }
    TypeBinary* binary = (TypeBinary*)alloc_type_kind(context->pool, TYPE_KIND_BINARY,
        sizeof(TypeBinary));
    binary->left = left_arm;
    binary->right = right_arm;
    binary->op = op;
    return type_op_value((Type*)binary);
}

Item fn_union(Item left, Item right) {
    GUARD_ERROR2(left, right);
    return type_op_binary_type(left, right, OPERATOR_UNION);
}

Item fn_intersect(Item left, Item right) {
    GUARD_ERROR2(left, right);
    return type_op_binary_type(left, right, OPERATOR_INTERSECT);
}

Item fn_exclude(Item left, Item right) {
    GUARD_ERROR2(left, right);
    return type_op_binary_type(left, right, OPERATOR_EXCLUDE);
}


String *str_repeat(String *str, int64_t times) {
    if (times <= 0 || !str->len) {
        // Return empty string
        String *result = (String *)heap_alloc(sizeof(String) + 1, LMD_TYPE_STRING);
        if (!result) return NULL;
        result->len = 0;
        result->flags = 0;
        result->is_ascii = 1;
        result->chars[0] = '\0';
        return result;
    }

    size_t str_len = str->len;
    size_t total_len;
    // guard str_len * times and the allocation size against overflow / heap_alloc's int param.
    if (!lam::checked_mul(str_len, (size_t)times, &total_len) ||
        total_len + sizeof(String) + 1 > (size_t)INT_MAX) {
        return NULL;
    }
    // the source must survive result allocation even for callers holding only a raw pointer.
    RootFrame roots(1);
    if (!roots.valid()) return NULL;
    Rooted<String*> source(roots, str);
    String *result = (String *)heap_alloc((int)(sizeof(String) + total_len + 1), LMD_TYPE_STRING);
    if (!result) return NULL;
    str = source.get();
    result->len = total_len;
    result->flags = 0;
    result->is_ascii = str->is_ascii;

    for (long i = 0; i < times; i++) {
        memcpy(result->chars + (i * str_len), str->chars, str_len);
    }
    result->chars[total_len] = '\0';

    return result;
}

// Unicode string normalization function
Item fn_normalize(Item str_item, Item type_item) {
    // an error mode must not be mistaken for an omitted mode and silently default to NFC
    GUARD_ERROR2(str_item, type_item);
    // normalize(string, 'nfc'|'nfd'|'nfkc'|'nfkd') - Unicode normalization
    if (str_item._type_id != LMD_TYPE_STRING) {
        log_debug("normalize: first argument must be a string, got type: %s", get_type_name(str_item._type_id));
        return ItemError;
    }

    String* str = str_item.get_safe_string();
    if (!str || str->len == 0) {
        return str_item;  // Return empty string as-is
    }

    // Default to NFC if no type specified or invalid type
    int options = UTF8PROC_STABLE | UTF8PROC_COMPOSE;

    if (type_item._type_id == LMD_TYPE_STRING) {
        String* type_str = type_item.get_safe_string();
        if (type_str && type_str->len > 0) {
            if (strncmp(type_str->chars, "nfd", 3) == 0) {
                options = UTF8PROC_STABLE | UTF8PROC_DECOMPOSE;
            } else if (strncmp(type_str->chars, "nfkc", 4) == 0) {
                options = UTF8PROC_STABLE | UTF8PROC_COMPOSE | UTF8PROC_COMPAT;
            } else if (strncmp(type_str->chars, "nfkd", 4) == 0) {
                options = UTF8PROC_STABLE | UTF8PROC_DECOMPOSE | UTF8PROC_COMPAT;
            }
            // Default case (nfc) already set above
        }
    }

    // Use utf8proc for Unicode normalization
    utf8proc_uint8_t* normalized = NULL;
    utf8proc_ssize_t normalized_len = utf8proc_map(
        (const utf8proc_uint8_t*)str->chars, str->len, &normalized, (utf8proc_option_t)options);

    if (normalized_len < 0) {
        log_debug("normalize: utf8proc_map failed with error: %zd", normalized_len);
        return ItemError;
    }

    // Create new string with normalized content
    String* result = heap_strcpy((const char*)normalized, normalized_len);

    // utf8proc_map allocates outside Lambda memtrack; keep the allocator pair matched.
    free_utf8proc_result((char*)normalized);
    return (Item){.item = s2it(result)};
}

static bool item_single_string_codepoint(Item item, uint32_t* codepoint) {
    if (!codepoint || get_type_id(item) != LMD_TYPE_STRING) return false;
    const char* chars = item.get_chars();
    uint32_t length = item.get_len();
    if (!chars || length == 0) return false;
    uint32_t value = 0;
    int decoded = str_utf8_decode(chars, length, &value);
    if (decoded <= 0 || (uint32_t)decoded != length) return false;
    *codepoint = value;
    return true;
}

static bool range_contains_item(Range* range, Item item) {
    if (!range) return false;
    if (range->is_char) {
        uint32_t codepoint = 0;
        return item_single_string_codepoint(item, &codepoint) &&
            range->start <= (int64_t)codepoint && (int64_t)codepoint <= range->end;
    }
    int64_t value = 0;
    return lambda_item_to_int64_exact(item, &value) &&
        range->start <= value && value <= range->end;
}

bool lambda_range_type_bounds(const Type* range_type, int64_t* start, int64_t* end) {
    if (!lambda_type_is_range(range_type) || !start || !end) return false;
    const TypeRange* range = (const TypeRange*)range_type;
    if (range->is_char) {
        uint32_t first = 0;
        uint32_t last = 0;
        if (!item_single_string_codepoint(range->start, &first) ||
                !item_single_string_codepoint(range->end, &last)) return false;
        *start = first;
        *end = last;
        return true;
    }
    return lambda_item_to_int64_exact(range->start, start) &&
        lambda_item_to_int64_exact(range->end, end);
}

bool lambda_range_type_position(const Type* range_type, Item item, int64_t* position) {
    if (!lambda_type_is_range(range_type) || !position) return false;
    if (((const TypeRange*)range_type)->is_char) {
        uint32_t codepoint = 0;
        if (!item_single_string_codepoint(item, &codepoint)) return false;
        *position = codepoint;
        return true;
    }
    return lambda_item_to_int64_exact(item, position);
}

// The one membership test for a range type: `is`, boundary admission and the
// schema validator all answer through it (S11.1.3).
bool lambda_range_type_contains(const Type* range_type, Item item) {
    int64_t start = 0;
    int64_t end = 0;
    int64_t value = 0;
    return lambda_range_type_bounds(range_type, &start, &end) &&
        lambda_range_type_position(range_type, item, &value) &&
        start <= value && value <= end;
}

// One owner for the bad-range-bound diagnosis. The JIT's counted-range lowering
// (T19-3) re-checks the int53 band itself, because its bounds arrive in the
// TOTAL int lane where a saturated or null value is an ordinary i64 sentinel;
// its cold arm reports through here so the message never forks from fn_to's.
Item fn_range_bound_error(Item item_a, Item item_b) {
    log_error("fn_to: range bounds must be exact integers or single-codepoint strings, got %s, %s",
        get_type_name(get_type_id(item_a)), get_type_name(get_type_id(item_b)));
    return ItemError;
}

Item fn_to(Item item_a, Item item_b) {
    GUARD_ERROR2(item_a, item_b);
    int64_t start = 0;
    int64_t end = 0;
    if (lambda_item_to_int64_exact(item_a, &start) &&
            lambda_item_to_int64_exact(item_b, &end)) {
        // Formal semantics 4.8: an `int` range requires its bounds within
        // +/-(2^53 - 1). A range is a sequence of CONSECUTIVE integers, so it
        // needs a well-defined successor -- x + 1 must differ from x -- which
        // in binary64 holds precisely to 2^53. Above it the spacing exceeds 1,
        // consecutive integers no longer all exist, and the request stops
        // denoting a sequence: at 2^70 the spacing is 2^18, so `big to big + 2`
        // silently yielded a one-element range. Refuse rather than guess; a
        // larger sequence is written `1n to N` over `integer`, which is exact
        // at every magnitude. This is also what keeps start/end/length proven
        // i64 (plan item G3), so `Range` needs no widening.
        if (start < INT53_MIN || start > INT53_MAX ||
                end < INT53_MIN || end > INT53_MAX) {
            return runtime_error_itemf(ERR_INDEX_OUT_OF_BOUNDS,
                "int range bound outside +/-(2^53 - 1); use an `integer` range "
                "(`1n to N`) for larger sequences");
        }
        if (start > end) {
            // return empty range instead of NULL
            log_debug("Error: start of range is greater than end: %ld > %ld", start, end);
            Range *range = (Range *)heap_alloc(sizeof(Range), LMD_TYPE_RANGE);
            range->type_id = LMD_TYPE_RANGE;
            range->start = 0;  range->end = -1;  // Empty range
            range->length = 0;
            range->is_char = false;
            return {.range = range};
        }
        Range *range = (Range *)heap_alloc(sizeof(Range), LMD_TYPE_RANGE);
        range->type_id = LMD_TYPE_RANGE;
        range->start = start;  range->end = end;
        range->length = end - start + 1;
        range->is_char = false;
        return {.range = range};
    }

    uint32_t char_start = 0;
    uint32_t char_end = 0;
    if (item_single_string_codepoint(item_a, &char_start) &&
            item_single_string_codepoint(item_b, &char_end)) {
        Range* range = (Range*)heap_alloc(sizeof(Range), LMD_TYPE_RANGE);
        range->type_id = LMD_TYPE_RANGE;
        range->is_char = true;
        if (char_start > char_end) {
            range->start = 0;
            range->end = -1;
            range->length = 0;
        } else {
            range->start = (int64_t)char_start;
            range->end = (int64_t)char_end;
            range->length = (int64_t)char_end - (int64_t)char_start + 1;
        }
        return {.range = range};
    }
    else {
        return fn_range_bound_error(item_a, item_b);
    }
}


// Create function with arity info
Function* to_fn_n(fn_ptr ptr, int arity) {
    Function *fn = (Function*)heap_calloc(sizeof(Function), LMD_TYPE_FUNC);
    function_init_abi(fn, LMD_TYPE_FUNC, FN_ENTRY_ABI_UNKNOWN);
    fn->arity = (uint8_t)arity;
    fn->ptr = ptr;
    fn->closure_env = NULL;
    fn->name = NULL;
    return fn;
}

// Create function with arity and name for stack traces
Function* to_fn_named(fn_ptr ptr, int arity, const char* name) {
    Function *fn = (Function*)heap_calloc(sizeof(Function), LMD_TYPE_FUNC);
    function_init_abi(fn, LMD_TYPE_FUNC, FN_ENTRY_ABI_UNKNOWN);
    fn->arity = (uint8_t)arity;
    fn->ptr = ptr;
    fn->closure_env = NULL;
    fn->name = name;  // should be interned string, no need to copy
    return fn;
}

// The registry descriptor is non-GC metadata; the Function prefix retains
// the usual callable tracing and native definition identity.
struct SystemFunctionValue : Function {
    const SysFuncInfo* info;
};

Function* lambda_system_function_ref(const SysFuncInfo* info, Type* signature) {
    SystemFunctionValue* fn = (SystemFunctionValue*)heap_calloc(sizeof(SystemFunctionValue), LMD_TYPE_FUNC);
    if (!fn) return NULL;
    function_init_abi(fn, LMD_TYPE_FUNC, FN_ENTRY_ABI_FOREIGN);
    fn->is_system_function_ref = 1;
    fn->arity = info->arg_count < 0 ? 0 : (uint8_t)info->arg_count;
    fn->ptr = info->func_ptr;
    fn->name = info->name;
    fn->info = info;
    lambda_function_set_type(fn, signature);
    return fn;
}

void lambda_function_mark_mir_context_abi(Function* fn) {
    if (!fn) return;
    Context* runtime = (Context*)context;
    if (!runtime) {
        log_error("mir-context-abi: missing TLS owner while publishing function");
        return;
    }
    // A generated Function may outlive its creating activation. Capture the
    // TLS owner here so later native dispatch can forward it only to MIR code.
    fn->requires_runtime_context = 1;
    fn->runtime_context = runtime;
}

void lambda_function_mark_lambda_boxed_function(Function* fn) {
    if (!fn) return;
    fn->entry_abi = FN_ENTRY_ABI_LAMBDA_BOXED_FUNCTION;
}

void lambda_function_mark_lambda_boxed_procedure(Function* fn) {
    if (!fn) return;
    fn->entry_abi = FN_ENTRY_ABI_LAMBDA_BOXED_PROCEDURE;
}

void lambda_function_mark_mir_public_return_shape(Function* fn, uint32_t shape) {
    if (!fn) return;
    // Unknown remains fail-closed: a missed publication site must resolve the
    // slot rather than let a pending Item cross a dynamic call boundary.
    if (shape > LAMBDA_MIR_PUBLIC_RETURN_ITEM_COMPANION) {
        shape = LAMBDA_MIR_PUBLIC_RETURN_UNKNOWN;
    }
    fn->mir_public_return_shape = shape;
}

void lambda_function_set_type(Function* fn, void* fn_type) {
    if (!fn) return;
    // First-class calls need the semantic signature for optional and variadic
    // arity checks. The source TypeFunc outlives the compiled module, so this
    // records metadata only; it never changes the function's physical ABI.
    fn->fn_type = fn_type;
}

// S12.1.1/S11.1.5: a function value's colour is its signature's effect bit.
// Hosted entries reuse this storage under their own layout, so only a Lambda
// signature is read; a value without one is not a Lambda `pn`.
static LambdaEffectMask lambda_function_effects(const Function* fn,
        bool check_resources = false, int depth = 0) {
    if (!fn) return 0;
    if (fn->entry_abi >= FN_ENTRY_ABI_HOSTED_FIRST)
        return check_resources ? LAMBDA_EFFECT_UNRESTRICTED : 0;
    if (depth >= LAMBDA_MAX_FUNCTION_ARGS * 4) return LAMBDA_EFFECT_UNRESTRICTED;
    const TypeFunc* signature = (const TypeFunc*)fn->fn_type;
    if (!signature || signature->type_id != LMD_TYPE_FUNC) return 0;
    if (check_resources && signature->may_acquire_resources) return LAMBDA_EFFECT_UNRESTRICTED;
    if (signature->is_proc && !signature->declared_effects) return LAMBDA_EFFECT_UNRESTRICTED;
    LambdaEffectMask effects = lambda_signature_procedure_bound(signature);
    if (signature->effect_captures) {
        if (!fn->closure_env) return LAMBDA_EFFECT_UNRESTRICTED;
        const Item* captures = (const Item*)fn->closure_env;
        for (const uint8_t* slot = signature->effect_captures; *slot; ++slot) {
            if (*slot > fn->closure_field_count) return LAMBDA_EFFECT_UNRESTRICTED;
            Item captured = captures[*slot - 1];
            if (get_type_id(captured) == LMD_TYPE_FUNC)
                effects |= lambda_function_effects(captured.function, check_resources, depth + 1);
        }
    }
    return effects;
}

uint32_t lambda_function_effect_mask(const Function* fn) {
    return lambda_function_effects(fn);
}

// S11.1.5: `function` admits both colours; every other function type admits
// only its own, so a `pn` never crosses an `fn` contract (S12.1.1). Shared by
// `is` and boundary admission so the two cannot disagree.
static bool lambda_function_admitted(Item item, TypeId actual_id, Type* expected) {
    if (actual_id != LMD_TYPE_FUNC) return false;
    if (expected == &TYPE_FUNC) return true;
    TypeFunc* target = lambda_type_func_signature(expected);
    LambdaEffectMask effects = lambda_function_effects(item.function);
    bool is_proc = effects != 0;
    if (is_proc != (target && target->is_proc)) return false;
    return !is_proc || !target->declared_effects ||
        lambda_procedure_effects_fit(effects, target->declared_effects);
}

static bool lambda_procedure_exceeds(Function* fn, uint32_t guard) {
    // The existing input family keeps its functional ABI. A restricted
    // caller still needs a proof that the target performs no acquisition.
    return (lambda_function_effects(fn, guard & LAMBDA_EFFECT_GUARD_RESOURCES) &
        ~lambda_effect_guard_allowed(guard)) != 0;
}

// one wording for both tiers: the JIT checks a direct call's argument without
// the callee in hand, so the argument case never names it
#define LAMBDA_COLOUR_ARG_DETAIL "a pn argument makes this call a pn call"

static Item lambda_fn_colour_error(const char* detail) {
    return runtime_error_itemf(ERR_PROC_IN_FN,
        "cannot call a procedure (pn) from a function (fn): %s", detail);
}

// S12.1.4v2(3): an `fn`-context call whose colour was not resolved statically.
// A `pn` callee is refused when asked (a dynamic callee); a `function` callee
// is refused when a masked argument lands in one of its polymorphic slots as a
// `pn`, since that would make the call itself a `pn` call.
extern "C" Item lambda_fn_colour_guard(Function* fn, const Item* args, int argc,
        uint32_t guard) {
    if (!fn || !guard) return ItemNull;
    LambdaEffectMask allowed = lambda_effect_guard_allowed(guard);
    if ((guard & LAMBDA_COLOUR_GUARD_CALLEE) && lambda_procedure_exceeds(fn, guard)) {
        return lambda_fn_colour_error(fn->name ? fn->name : "anonymous procedure");
    }
    if (fn->entry_abi >= FN_ENTRY_ABI_HOSTED_FIRST) return ItemNull;
    const TypeFunc* signature = (const TypeFunc*)fn->fn_type;
    if (!signature || signature->type_id != LMD_TYPE_FUNC ||
            !signature->is_colour_poly) return ItemNull;
    int index = 0;
    for (const TypeParam* param = signature->param; param && index < 16;
            param = param->next, index++) {
        if (!lambda_type_param_is_colour_poly(param)) continue;
        if (!args || index >= argc || args[index].item == ITEM_MISSING_ARGUMENT) {
            if ((guard & LAMBDA_EFFECT_GUARD_DEFAULTS) &&
                    (param->default_callback_effects & ~allowed))
                return lambda_fn_colour_error("a default callback exceeds the caller's effect bound");
        } else if ((guard & (1u << index)) && get_type_id(args[index]) == LMD_TYPE_FUNC &&
                lambda_procedure_exceeds(args[index].function, guard)) {
            return lambda_fn_colour_error(LAMBDA_COLOUR_ARG_DETAIL);
        }
    }
    return ItemNull;
}

// The JIT's dynamic-call form, emitted only at a colour-guarded call site so
// the general dispatch path carries no colour work at all.
extern "C" Item lambda_fn_colour_guard_list(Item callee, List* args, uint32_t guard) {
    if (get_type_id(callee) != LMD_TYPE_FUNC) return ItemNull;  // dispatch reports it
    return lambda_fn_colour_guard(callee.function, args ? args->items : NULL,
        args ? (int)args->length : 0, guard);
}


// The direct-call form: the caller already resolved the callee, so each
// guarded argument is known to fill a polymorphic slot (S12.1.4v2(3)).
extern "C" Item lambda_fn_colour_arg_check(Item argument, uint32_t guard) {
    return get_type_id(argument) == LMD_TYPE_FUNC &&
            lambda_procedure_exceeds(argument.function, guard)
        ? lambda_fn_colour_error(LAMBDA_COLOUR_ARG_DETAIL) : argument;
}

// Create a closure with captured environment
Function* to_closure(fn_ptr ptr, int arity, void* env) {
    Function* fn = (Function*)heap_calloc(sizeof(Function), LMD_TYPE_FUNC);
    function_init_abi(fn, LMD_TYPE_FUNC, FN_ENTRY_ABI_UNKNOWN);
    fn->fn_type = NULL;
    fn->arity = (uint8_t)arity;
    fn->closure_field_count = 0;  // caller sets after creation if env has Item fields
    fn->ptr = ptr;
    fn->closure_env = env;
    fn->name = NULL;
    return fn;
}

// Create a closure with captured environment and name for stack traces
Function* to_closure_named(fn_ptr ptr, int arity, void* env, const char* name) {
    Function* fn = (Function*)heap_calloc(sizeof(Function), LMD_TYPE_FUNC);
    function_init_abi(fn, LMD_TYPE_FUNC, FN_ENTRY_ABI_UNKNOWN);
    fn->fn_type = NULL;
    fn->arity = (uint8_t)arity;
    fn->closure_field_count = 0;  // caller sets after creation if env has Item fields
    fn->ptr = ptr;
    fn->closure_env = env;
    fn->name = name;  // should be interned string, no need to copy
    return fn;
}

// Helper to validate that an Item is actually a function
// When Items are passed to fn_call*, they get cast to Function*
// We need to check if this is a valid pointer to a Function struct
static inline bool is_valid_function(Function* fn) {
    if (!fn) return false;

    // Check if this looks like a tagged Item value rather than a real pointer
    // Tagged Items have the type_id in the high byte (bits 56-63)
    // Valid heap pointers have the high byte as 0 on most platforms
    uint64_t val = (uint64_t)fn;
    uint8_t high_byte = (val >> 56) & 0xFF;
    if (high_byte != 0) {
        // This is a tagged value (like ItemError), not a valid pointer
        return false;
    }

    // Reject small values that can't be valid heap pointers
    // Typical heap addresses are well above 4KB (first page is reserved)
    // On most systems, valid heap addresses are > 0x10000
    if (val < 0x10000) {
        return false;
    }

    // Now safe to dereference - check that type_id matches Function
    TypeId type_id = *(TypeId*)fn;
    return type_id == LMD_TYPE_FUNC;
}


typedef enum LambdaDynamicCallMode {
    LAMBDA_DYNAMIC_CALL_FUNCTION,
    LAMBDA_DYNAMIC_CALL_PROCEDURE,
    // T21-3b (CW33, D8.3.3): a function-mode call whose caller has already
    // published the borrowed `var` homes in Context::mir_var_homes, so a
    // signature with untyped `var` parameters is dispatchable -- the callee
    // (generated prologue or interp_call) consumes the cells and writes the
    // final parameter values back through them.
    LAMBDA_DYNAMIC_CALL_BORROWED,
} LambdaDynamicCallMode;

static Item lambda_dynamic_call_error(LambdaErrorCode code, const char* caller,
        const char* detail) {
    char message[256];
    snprintf(message, sizeof(message), "%s: %s", caller, detail);
    return runtime_error_item(code, message, NULL);
}

static Item lambda_dynamic_argument_limit_error(const char* caller, int64_t count,
        const char* kind) {
    char detail[192];
    snprintf(detail, sizeof(detail), "%s count %lld exceeds Core Lambda limit %d",
        kind, (long long)count, LAMBDA_MAX_FUNCTION_ARGS);
    return lambda_dynamic_call_error(ERR_FUNCTION_ARGUMENT_LIMIT, caller, detail);
}

static bool lambda_dynamic_abi_is_core(FunctionEntryAbi abi) {
    // The interpreted entry is a Core Lambda callable too: it carries the same
    // TypeFunc signature and needs the same optional/rest adaptation. Only its
    // final invocation differs (AI7).
    return abi == FN_ENTRY_ABI_LAMBDA_BOXED_FUNCTION ||
        abi == FN_ENTRY_ABI_LAMBDA_BOXED_PROCEDURE ||
        abi == FN_ENTRY_ABI_LAMBDA_INTERPRETED;
}

void lambda_print_argument_separator(void) {
    pn_print((Item){.item = s2it(heap_strcpy(" ", 1))});
}

// The registry's physical return kind also selects MIR's call prototype.
Item lambda_invoke_system_function(const SysFuncInfo* info, const Item* args,
        int argc, Type* array_destination) {
    if (!info || !info->func_ptr) {
        log_error("sysfunc-dispatch: system function '%s' has no entry point",
            info && info->name ? info->name : "<null>");
        return ItemError;
    }
    if (info->fn == SYSPROC_PRINT) {
        // The source is variadic, but pn_print takes one Item per call.
        for (int i = 0; i < argc; i++) {
            if (i) lambda_print_argument_separator();
            pn_print(args[i]);
        }
        return ItemNull;
    }
    void* fp = (void*)info->func_ptr;

    if (sysfunc_params_reject_error(info)) {
        for (int i = 0; i < argc; i++) {
            // a `var` position carries a home address, not a value (D7.6.3)
            if (sysfunc_arg_is_var(info, i)) continue;
            // S11.4.3 (LR12-25, LR12-36): the call's value is the rejected
            // error; it never returns from this activation (S7.7.3)
            if (item_is_error(args[i])) return args[i];
        }
    }
    if (info->fn == SYSFUNC_FILL && argc == 2 && array_destination) {
        Item exact = ItemNull;
        if (lambda_try_fill_for_contract(args[0], args[1], array_destination, &exact)) return exact;
    }

#define SYS_DISPATCH(RetT) \
    (argc == 0 ? ((RetT(*)())fp)() : \
     argc == 1 ? ((RetT(*)(Item))fp)(args[0]) : \
     argc == 2 ? ((RetT(*)(Item, Item))fp)(args[0], args[1]) : \
     argc == 3 ? ((RetT(*)(Item, Item, Item))fp)(args[0], args[1], args[2]) : \
     argc == 4 ? ((RetT(*)(Item, Item, Item, Item))fp)(args[0], args[1], args[2], args[3]) : \
                 ((RetT(*)(Item, Item, Item, Item, Item))fp)(args[0], args[1], args[2], args[3], args[4]))

    if (argc > 5) {
        log_error("sysfunc-dispatch: system function '%s' arity %d exceeds the dispatch table",
            info->name ? info->name : "<null>", argc);
        return ItemError;
    }
    switch (info->c_ret_type) {
    case C_RET_INT64:  return (Item){.item = i2it(SYS_DISPATCH(int64_t))};
    case C_RET_BOOL:   return (Item){.item = b2it(SYS_DISPATCH(Bool))};
    case C_RET_DOUBLE: return push_d(SYS_DISPATCH(double));
    case C_RET_STRING: {
        String* str = SYS_DISPATCH(String*);
        // Pointer-returning conversion APIs cannot carry ItemError in their C
        // signature. A null result is therefore the error carrier here; the
        // successful `string(null)` case returns the non-null STR_NULL object.
        return str ? (Item){.item = s2it(str)} : ItemError;
    }
    case C_RET_SYMBOL: {
        Symbol* sym = SYS_DISPATCH(Symbol*);
        // `name(null)` has a legitimate null result, while an error operand
        // must remain an error. The input check distinguishes those cases for
        // both name() and symbol(), whose C ABI uses a nullable pointer.
        if (sym) return (Item){.item = y2it(sym)};
        for (int i = 0; i < argc; i++) {
            if (get_type_id(args[i]) == LMD_TYPE_ERROR) return ItemError;
        }
        return ItemNull;
    }
    case C_RET_TYPE_PTR: {
        Type* type = SYS_DISPATCH(Type*);
        return type ? (Item){.item = (uint64_t)(uintptr_t)type} : ItemNull;
    }
    case C_RET_DTIME:    return push_k(SYS_DISPATCH(DateTime));
    default:              return SYS_DISPATCH(Item);
    }
#undef SYS_DISPATCH
}

static bool lambda_dynamic_is_system(const Function* fn) {
    return fn->entry_abi == FN_ENTRY_ABI_FOREIGN && fn->is_system_function_ref;
}

static Item lambda_dynamic_check_signature(Function* fn, int actual,
        LambdaDynamicCallMode mode, const char* caller, int* physical_count,
        bool* needs_adapter) {
    if (actual > LAMBDA_MAX_FUNCTION_ARGS) {
        return lambda_dynamic_argument_limit_error(caller, actual, "argument");
    }
    if (fn->arity > LAMBDA_MAX_FUNCTION_ARGS) {
        return lambda_dynamic_argument_limit_error(caller, fn->arity, "function arity");
    }
    TypeFunc* signature = (TypeFunc*)fn->fn_type;
    if ((mode == LAMBDA_DYNAMIC_CALL_FUNCTION || mode == LAMBDA_DYNAMIC_CALL_BORROWED) &&
            !lambda_dynamic_abi_is_core(fn->entry_abi) &&
            fn->entry_abi != FN_ENTRY_ABI_HOST_ADAPTER && !lambda_dynamic_is_system(fn)) {
        // Procedure methods are boxed entries too; ordinary object.method()
        // reaches this function-mode dispatcher even when the method is `pn`.
        return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
            "dynamic expression call requires a boxed Lambda callable entry");
    }
    if (mode == LAMBDA_DYNAMIC_CALL_PROCEDURE &&
            fn->entry_abi != FN_ENTRY_ABI_LAMBDA_BOXED_PROCEDURE &&
            !(fn->entry_abi == FN_ENTRY_ABI_LAMBDA_INTERPRETED &&
              signature && signature->is_proc)) {
        // T0 procedures retain their source entry until the scheduler invokes
        // it; rejecting them here leaves `start` and `run pn main` tier-only.
        return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
            "task launch requires a Lambda procedure entry");
    }
    if (!fn->ptr && fn->entry_abi != FN_ENTRY_ABI_LAMBDA_INTERPRETED) {
        return lambda_dynamic_call_error(ERR_INVALID_CALL, caller,
            "function has no native entry");
    }
    const SysFuncInfo* system = lambda_dynamic_is_system(fn)
        ? ((SystemFunctionValue*)fn)->info : NULL;
    if (system && (system->var_mask || (system->arg_count < 0 && system->fn != SYSPROC_PRINT) ||
            (system->c_arg_descs &&
            !sysfunc_args_require_rep(system, VALUE_REP_ITEM)))) {
        return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
            "dynamic builtin call cannot supply the native argument carriers");
    }

    if (lambda_dynamic_abi_is_core(fn->entry_abi) &&
            (!signature || signature->type_id != LMD_TYPE_FUNC) &&
            mode != LAMBDA_DYNAMIC_CALL_PROCEDURE) {
        // A Core boxed pointer without its semantic signature cannot safely
        // materialize optional/rest slots or reject mutable parameters.
        return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
            "boxed Lambda entry is missing its function signature");
    }

    int required = fn->arity;
    int fixed = fn->arity;
    bool variadic = false;
    if (signature && signature->type_id == LMD_TYPE_FUNC) {
        if (mode != LAMBDA_DYNAMIC_CALL_BORROWED &&
                ast_type_func_has_var_parameter(signature)) {
            return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
                "dynamic dispatch of a function with `var` parameters is deferred");
        }
        required = signature->required_param_count;
        fixed = signature->param_count;
        variadic = signature->is_variadic;
    } else if (lambda_dynamic_abi_is_core(fn->entry_abi)) {
        // Async task root lowering has a generated procedure wrapper but no
        // source TypeFunc in its scheduler frame. It has no optional/rest
        // adapter; retain the exact fixed arity supplied by the launcher.
        fixed = fn->arity;
    }
    int physical = fixed + (variadic ? 1 : 0);
    if (physical > LAMBDA_MAX_FUNCTION_ARGS) {
        return lambda_dynamic_argument_limit_error(caller, physical, "formal slot");
    }
    if (fn->entry_abi == FN_ENTRY_ABI_HOST_ADAPTER && fn->closure_env &&
            physical >= LAMBDA_MAX_FUNCTION_ARGS) {
        return lambda_dynamic_argument_limit_error(caller, physical + 1,
            "hosted native argument");
    }
    if (actual < required || (!variadic && actual > fixed)) {
        char detail[192];
        snprintf(detail, sizeof(detail), "function '%s' expects %d%s argument%s, got %d",
            fn->name ? fn->name : "<anonymous>", required,
            variadic ? " or more" : "", required == 1 && !variadic ? "" : "s", actual);
        return lambda_dynamic_call_error(ERR_ARGUMENT_COUNT_MISMATCH, caller, detail);
    }
    if (fn->entry_abi == FN_ENTRY_ABI_HOST_ADAPTER &&
            (variadic || actual != fixed)) {
        return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
            "host adapter does not expose optional or rest argument adaptation");
    }
    *physical_count = physical;
    *needs_adapter = variadic || actual < fixed;
    return ItemNull;
}

static Item lambda_dynamic_invoke_host_adapter(Function* fn, const Item* args,
        int count, const char* caller) {
    // hosted callbacks use the shared Item-only ABI.  A legacy closure
    // environment is normalized as the first explicit Item so Core and JS do
    // not cast the same callback through different hidden-prefix prototypes.
    int native_count = count + (fn->closure_env ? 1 : 0);
    if (native_count > LAMBDA_MAX_FUNCTION_ARGS) {
        return lambda_dynamic_argument_limit_error(caller, native_count,
            "hosted native argument");
    }
    Item env_item = (Item){.item = (uint64_t)(uintptr_t)fn->closure_env};
    return lambda_hosted_item_invoke_by_count((void*)fn->ptr,
        args, count, fn->closure_env != NULL, env_item);
}

template <typename IndexSequence>
struct LambdaDynamicNativeInvoker;

template <int... indices>
struct LambdaDynamicNativeInvoker<LambdaHostedItemIndexSequence<indices...>> {
    static Item resolve_public_result(Function* fn, Item value) {
        if (fn && fn->mir_public_return_shape ==
                LAMBDA_MIR_PUBLIC_RETURN_ITEM) {
            return value;
        }
        return lambda_item_resolve_pending_slot(value);
    }

    static Item invoke(Function* fn, const Item* args, uint64_t* result_home,
            const char* caller) {
        // A published Core entry must retain its hidden context operand. This
        // blocks raw/native bodies from being reinterpreted as boxed calls —
        // and return convention v3 (RVO3) leans on it, because the casts below
        // are single-result C prototypes and must never be applied to a
        // pair-returning body.
        //
        // The compiled wrapper hands lane 2 back through
        // `Context::mir_companion_slot` (RV12), so its result is resolved
        // after the call rather than receiving caller-owned storage first.
        if (!fn->requires_runtime_context) {
            return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
                "boxed Lambda entry is missing its context ABI metadata");
        }
        (void)result_home;
        Context* runtime = fn->runtime_context;
        if (!runtime) {
            return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
                "boxed Lambda entry has no owning runtime context");
        }
        if (eval_context_tls_runtime() != runtime) {
            return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
                "boxed Lambda entry belongs to a different runtime context");
        }
        // RV12: no trailing home operand; resolve lane 2 from the context slot
        // immediately, before anything else can clobber it (RV4.2).
        if (fn->closure_env) {
            return resolve_public_result(fn,
                ((Item (*)(Context*, void*, LambdaHostedItem<indices>...))fn->ptr)(
                    runtime, fn->closure_env, args[indices]...));
        }
        return resolve_public_result(fn,
            ((Item (*)(Context*, LambdaHostedItem<indices>...))fn->ptr)(
                runtime, args[indices]...));
    }
};

template <int count>
static Item lambda_dynamic_invoke_native(Function* fn, const Item* args,
        uint64_t* result_home, const char* caller) {
    typedef typename LambdaHostedMakeIndexSequence<count>::Type Indices;
    return LambdaDynamicNativeInvoker<Indices>::invoke(fn, args, result_home, caller);
}

static Item lambda_dynamic_invoke_by_count(Function* fn, const Item* args,
        int count, uint64_t* result_home, const char* caller,
        LambdaDynamicCallMode mode) {
    if (fn->entry_abi == FN_ENTRY_ABI_HOST_ADAPTER) {
        return lambda_dynamic_invoke_host_adapter(fn, args, count, caller);
    }
    if (fn->entry_abi == FN_ENTRY_ABI_LAMBDA_INTERPRETED) {
        // T0 values retain the source entry until this one dispatch boundary.
        // Upgrade before selecting a C prototype: a published satellite uses
        // the ordinary generated boxed ABI, while a cold/pinned definition
        // must keep the exact interpreter call path (D8.3.1 §5.3).
        if (!interp_promote_function_if_hot(fn)) {
            // the borrowed mode's homes are consumed by the interpreted
            // prologue the way the generated prologue consumes them
            return mode == LAMBDA_DYNAMIC_CALL_BORROWED
                ? interp_call_borrowed(fn, args, count)
                : interp_call(fn, args, count);
        }
    }
    // This is the Core boxed ABI dispatch; hosted native callbacks use the
    // shared Item-only switch in hosted-call-dispatch.hpp above.
    switch (count) {
    case 0: return lambda_dynamic_invoke_native<0>(fn, args, result_home, caller);
    case 1: return lambda_dynamic_invoke_native<1>(fn, args, result_home, caller);
    case 2: return lambda_dynamic_invoke_native<2>(fn, args, result_home, caller);
    case 3: return lambda_dynamic_invoke_native<3>(fn, args, result_home, caller);
    case 4: return lambda_dynamic_invoke_native<4>(fn, args, result_home, caller);
    case 5: return lambda_dynamic_invoke_native<5>(fn, args, result_home, caller);
    case 6: return lambda_dynamic_invoke_native<6>(fn, args, result_home, caller);
    case 7: return lambda_dynamic_invoke_native<7>(fn, args, result_home, caller);
    case 8: return lambda_dynamic_invoke_native<8>(fn, args, result_home, caller);
    case 9: return lambda_dynamic_invoke_native<9>(fn, args, result_home, caller);
    case 10: return lambda_dynamic_invoke_native<10>(fn, args, result_home, caller);
    case 11: return lambda_dynamic_invoke_native<11>(fn, args, result_home, caller);
    case 12: return lambda_dynamic_invoke_native<12>(fn, args, result_home, caller);
    case 13: return lambda_dynamic_invoke_native<13>(fn, args, result_home, caller);
    case 14: return lambda_dynamic_invoke_native<14>(fn, args, result_home, caller);
    case 15: return lambda_dynamic_invoke_native<15>(fn, args, result_home, caller);
    case 16: return lambda_dynamic_invoke_native<16>(fn, args, result_home, caller);
    default: return lambda_dynamic_argument_limit_error(caller, count, "physical argument");
    }
}

// a rooted Item can still point into relocatable scalar storage (D6.2.3).
static bool lambda_needs_scalar_homes(const Item* items, int count) {
    for (int i = 0; i < count; i++)
        if (lambda_item_uses_scalar_home(items[i])) return true;
    return false;
}

static Item lambda_dynamic_call(Function* fn, List* args, uint64_t* result_home,
        LambdaDynamicCallMode mode, const char* caller, bool caller_rooted = false) {
    int64_t source_actual = args ? args->length : 0;
    if (source_actual < 0 || source_actual > LAMBDA_MAX_FUNCTION_ARGS) {
        return lambda_dynamic_argument_limit_error(caller, source_actual,
            "argument");
    }
    int actual = (int)source_actual;
    if (!is_valid_function(fn)) {
        return lambda_non_callable_error();
    }
    // A LambdaJS function begins with the common type id but has a distinct
    // layout. Validate this byte before reading Core Function metadata.
    bool core = lambda_dynamic_abi_is_core(fn->entry_abi);
    if (!core && fn->entry_abi != FN_ENTRY_ABI_HOST_ADAPTER && !lambda_dynamic_is_system(fn)) {
        return lambda_dynamic_call_error(ERR_UNSUPPORTED_DYNAMIC_ABI, caller,
            "function does not publish a Core boxed dynamic-call entry");
    }

    int physical = 0;
    bool needs_adapter = false;
    // Keep the public *_into diagnostic stable while convenience wrappers
    // retain their historical names for non-function values.
    const char* signature_caller = strncmp(caller, "fn_call", 7) == 0
        ? "fn_call_into" : caller;
    Item checked = lambda_dynamic_check_signature(fn, actual, mode,
        signature_caller,
        &physical, &needs_adapter);
    if (checked.item != ITEM_NULL) return checked;

    // a direct MIR call already roots its module slot and positional span.
    if (caller_rooted && core && !needs_adapter && !lambda_needs_scalar_homes(args->items, actual)) {
        return lambda_dynamic_invoke_by_count(fn, args->items, actual, result_home, caller, mode);
    }

    // Root the function plus every source Item before `list()` can allocate.
    // This exact span is the native equivalent of LambdaJS's adapter span.
    RootSpan source_roots((size_t)actual + 1);
    if (!source_roots.valid()) {
        return lambda_dynamic_call_error(ERR_INVALID_CALL, caller,
            "dynamic boxed dispatch requires an active Lambda runtime");
    }
    uint64_t* source_words = source_roots.words();
    source_words[0] = (uint64_t)(uintptr_t)fn;
    for (int i = 0; i < actual; i++) {
        Item value = args->items[i];
        // list-owned numeric tails may move during the callback; scalar Items
        // must borrow a stable home in the caller's number extent (D6.2.3).
        if (lambda_item_uses_scalar_home(value)) {
            uint64_t* home = lambda_side_number_alloc();
            if (!home) {
                lambda_stack_overflow_error("number-side-stack");
                return ItemError;
            }
            value = lambda_item_adopt_scalar_home(value, home);
        }
        source_words[i + 1] = value.item;
    }
    Item* source_items = (Item*)(void*)(source_words + 1);

    fn = (Function*)(uintptr_t)source_words[0];
    if (lambda_dynamic_is_system(fn)) {
        // Registered builtins consume the source argument span. Only Lambda
        // definitions expect their rest arguments packed into a formal slot.
        return lambda_invoke_system_function(((SystemFunctionValue*)fn)->info,
            source_items, actual, NULL);
    }

    if (!needs_adapter) {
        Function* rooted_fn = (Function*)(uintptr_t)source_words[0];
        return lambda_dynamic_invoke_by_count(rooted_fn, source_items, actual,
            result_home, caller, mode);
    }

    RootSpan adapter_roots((size_t)physical);
    if (!adapter_roots.valid()) {
        return lambda_dynamic_call_error(ERR_INVALID_CALL, caller,
            "could not reserve dynamic-call adapter roots");
    }
    uint64_t* adapter_words = adapter_roots.words();
    TypeFunc* signature = (TypeFunc*)fn->fn_type;
    int fixed = signature->param_count;
    for (int i = 0; i < fixed; i++) {
        adapter_words[i] = i < actual ? source_words[i + 1] : ITEM_MISSING_ARGUMENT;
    }
    if (signature->is_variadic) {
        adapter_words[fixed] = ITEM_NULL;
        if (actual > fixed) {
            List* rest = list();
            if (!rest) {
                return lambda_dynamic_call_error(ERR_OUT_OF_MEMORY, caller,
                    "could not allocate rest argument list");
            }
            adapter_words[fixed] = (uint64_t)(uintptr_t)rest;
            for (int i = fixed; i < actual; i++) {
                // Reload both rooted values after each append: growth may collect.
                rest = (List*)(uintptr_t)adapter_words[fixed];
                // Arguments are not content: append verbatim so `null` and
                // adjacent strings survive (see emit_variadic_args).
                array_push_verbatim((Array*)rest, (Item){.item = source_words[i + 1]});
            }
        }
    }
    Function* rooted_fn = (Function*)(uintptr_t)source_words[0];
    return lambda_dynamic_invoke_by_count(rooted_fn,
        (Item*)(void*)adapter_words, physical, result_home, caller, mode);
}

Item fn_call_into(Function* fn, List* args, uint64_t* result_home) {
    return lambda_dynamic_call(fn, args, result_home, LAMBDA_DYNAMIC_CALL_FUNCTION,
        "fn_call_into");
}

Item lambda_call_rooted_into(Function* fn, List* args, const AstFuncNode* definition,
        uint64_t* result_home) {
    int argc = args ? (int)args->length : 0;
    const TypeFunc* signature = (const TypeFunc*)fn->fn_type;
    if (fn->entry_abi != FN_ENTRY_ABI_LAMBDA_INTERPRETED || fn->def != definition ||
            !signature || signature != definition->type || signature->type_id != LMD_TYPE_FUNC ||
            signature->is_variadic || signature->param_count != argc) {
        return fn_call_into(fn, args, result_home);
    }
    // A rooted Item may still point into relocatable scalar storage (D6.2.3).
    // Keep the owning adapter for those inputs, even on a direct edge.
    const Item* items = args ? args->items : NULL;
    if (lambda_needs_scalar_homes(items, argc)) return fn_call_into(fn, args, result_home);
    return lambda_dynamic_invoke_by_count(fn, items, argc, result_home,
        "fn_call_into", LAMBDA_DYNAMIC_CALL_FUNCTION);
}

Item fn_call_emit(Function* fn, List* args, List* destination) {
    RootFrame roots(2);
    Rooted<Function*> callable(roots, fn);
    Rooted<List*> output(roots, destination);
    Item refused = lambda_fn_colour_guard(callable.get(), args ? args->items : nullptr,
        args ? (int)args->length : 0, LAMBDA_COLOUR_GUARD_CALLEE);
    if (get_type_id(refused) == LMD_TYPE_ERROR) return refused;
    if (callable.get() && callable.get()->entry_abi == FN_ENTRY_ABI_LAMBDA_INTERPRETED &&
            ast_output_function((const AstFuncNode*)callable.get()->def)) {
        int physical = 0;
        bool adapter = false;
        Item checked = lambda_dynamic_check_signature(callable.get(), args ? (int)args->length : 0,
            LAMBDA_DYNAMIC_CALL_FUNCTION, "fn_call_emit", &physical, &adapter);
        if (get_type_id(checked) == LMD_TYPE_ERROR) return checked;
        if (!adapter) return interp_call_emit(callable.get(), args ? args->items : nullptr,
            args ? (int)args->length : 0, output.get());
    }
    LAMBDA_SCALAR_HOME(result_home);
    Item value = fn_call_into(callable.get(), args, &result_home);
    return output_content_append(output.get(), value);
}

// S12.3.4 `call(f, args)` — dynamic application. Shared body for both colours;
// `caller_is_proc` is fixed by the ENCLOSING context at lowering time, which is
// what selects the error convention (S12.3.4: fn returns, pn raises). The
// TARGET's colour is read from its TypeFunc and checked here whenever the
// static side could not (S12.1.4).
static Item lambda_dynamic_apply(Item callee, Item args_item, uint32_t guard,
        const char* caller) {
    Function* fn = get_type_id(callee) == LMD_TYPE_FUNC
        ? (Function*)(uintptr_t)callee.item : NULL;
    if (!is_valid_function(fn)) {
        return runtime_error_itemf(ERR_INVALID_OPERATION,
            "%s: first argument must be a function", caller);
    }
    // S12.1.4: a pn target reached from fn context. Static analysis catches
    // this when the callee is statically known; a dynamic callee can only be
    // caught here.
    if ((guard & LAMBDA_COLOUR_GUARD_CALLEE) &&
            lambda_procedure_exceeds(fn, guard)) {
        return runtime_error_itemf(ERR_PROC_IN_FN,
            "%s: cannot call a procedure (pn) from a function (fn)", caller);
    }
    // S12.3.4: `args` is an array, never coerced from a bare value — a
    // one-element promotion would silently call a 1-arity function. Both the
    // generic and the packed-numeric array faces are accepted; an `array[num]`
    // is what an all-numeric literal like `[1, 2]` actually builds.
    TypeId args_type = get_type_id(args_item);
    List* args;
    if (args_type == LMD_TYPE_ARRAY) {  // lists are ARRAY at runtime
        args = it2list(args_item);
    } else if (args_type == LMD_TYPE_ARRAY_NUM) {
        // Packed numerics carry no Item[] to hand the dynamic ABI, so widen
        // through the boundary accessor that already boxes each element.
        ArrayNum* packed = (ArrayNum*)(uintptr_t)args_item.item;
        args = list();
        for (int64_t i = 0; i < packed->length; i++) {
            // Widening must be length-preserving, and this is an argument
            // list: append verbatim (LR09-R3).
            array_push_verbatim((Array*)args, array_num_get(packed, i));
        }
    } else {
        return runtime_error_itemf(ERR_INVALID_OPERATION,
            "%s: second argument must be an array of arguments, got %s",
            caller, get_type_name(args_type));
    }
    Item refused = lambda_fn_colour_guard(fn, args->items, (int)args->length,
        guard & ~LAMBDA_COLOUR_GUARD_CALLEE);
    if (item_is_error(refused)) return refused;
    return fn_call_into(fn, args, NULL);
}

extern "C" Item fn_apply_args(Item callee, Item args_item) {
    return lambda_dynamic_apply(callee, args_item,
        LAMBDA_COLOUR_GUARD_CALLEE | LAMBDA_COLOUR_GUARD_ARGS | LAMBDA_EFFECT_GUARD_DEFAULTS,
        "call");
}

extern "C" Item pn_apply_args(Item callee, Item args_item) {
    return lambda_dynamic_apply(callee, args_item, 0, "call");
}

extern "C" Item lambda_apply_args_guarded(Item callee, Item args, uint32_t guard) {
    return lambda_dynamic_apply(callee, args, guard, "call");
}

static Item lambda_dynamic_public_non_function_error(Function* fn) {
    if (is_valid_function(fn)) return ItemNull;
    // The result-home helper is invisible to Lambda code; retain the public
    // arity wrapper in a non-function diagnostic.
    return lambda_non_callable_error();
}


Item fn_call1_into(Function* fn, Item a, uint64_t* result_home) {
    Item invalid = lambda_dynamic_public_non_function_error(fn);
    if (invalid.item != ITEM_NULL) return invalid;
    List args = {.length = 1, .items = &a};
    return lambda_dynamic_call(fn, &args, result_home,
        LAMBDA_DYNAMIC_CALL_FUNCTION, "fn_call1");
}

Item fn_call2_into(Function* fn, Item a, Item b, uint64_t* result_home) {
    Item invalid = lambda_dynamic_public_non_function_error(fn);
    if (invalid.item != ITEM_NULL) return invalid;
    Item values[] = {a, b};
    List args = {.length = 2, .items = values};
    return lambda_dynamic_call(fn, &args, result_home,
        LAMBDA_DYNAMIC_CALL_FUNCTION, "fn_call2");
}

// T21-3b: the borrowed-call entry -- the caller has published the `var`
// homes (CW33 cells) before calling; see LAMBDA_DYNAMIC_CALL_BORROWED.
Item fn_call_borrowed_into(Function* fn, List* args, uint64_t* result_home) {
    Item invalid = lambda_dynamic_public_non_function_error(fn);
    if (invalid.item != ITEM_NULL) return invalid;
    return lambda_dynamic_call(fn, args, result_home, LAMBDA_DYNAMIC_CALL_BORROWED,
        "fn_call_borrowed_into");
}

extern "C" Item fn_call_borrowed_span_into(Function* fn, Item* items, int64_t count, uint64_t* result_home) {
    List args = {.length = count, .items = items};
    return lambda_dynamic_call(fn, &args, result_home, LAMBDA_DYNAMIC_CALL_BORROWED,
        "fn_call_borrowed_into", true);
}

Item fn_call3_into(Function* fn, Item a, Item b, Item c, uint64_t* result_home) {
    Item invalid = lambda_dynamic_public_non_function_error(fn);
    if (invalid.item != ITEM_NULL) return invalid;
    Item values[] = {a, b, c};
    List args = {.length = 3, .items = values};
    return lambda_dynamic_call(fn, &args, result_home,
        LAMBDA_DYNAMIC_CALL_FUNCTION, "fn_call3");
}

Item fn_call(Function* fn, List* args) {
    return lambda_dynamic_call(fn, args, NULL, LAMBDA_DYNAMIC_CALL_FUNCTION, "fn_call");
}


Item fn_call1(Function* fn, Item a) {
    List args = {.length = 1, .items = &a};
    return fn_call(fn, &args);
}

Item fn_call2(Function* fn, Item a, Item b) {
    Item values[] = {a, b};
    List args = {.length = 2, .items = values};
    return fn_call(fn, &args);
}

Item fn_call3(Function* fn, Item a, Item b, Item c) {
    Item values[] = {a, b, c};
    List args = {.length = 3, .items = values};
    return fn_call(fn, &args);
}

// Concurrency intentionally selects the procedure entry kind; an ordinary
// function cannot be launched as a task merely because its pointer is boxed.
extern "C" Item lambda_concurrency_fn_call_procedure_into(Function* fn, List* args,
        uint64_t* result_home) {
    return lambda_dynamic_call(fn, args, result_home,
        LAMBDA_DYNAMIC_CALL_PROCEDURE, "lambda task launch");
}


// imported `that` predicates use a unary boxed entry with the current Context.
extern "C" Item fn_call_boxed_1_into(void* fp, Item argument, uint64_t* result_home) {
    Context* runtime = (Context*)context;
    if (!runtime) return ItemError;
    (void)result_home;
    return lambda_item_resolve_pending_slot(
        ((Item(*)(Context*, Item))fp)(runtime, argument));
}


static bool numeric_type_subsumes(Type* actual, Type* target) {
    if (!actual || !target) return false;
    if (target == &TYPE_NUMBER) return IS_NUMERIC_ID(actual->type_id);
    if (actual == &TYPE_NUMBER) return target == &TYPE_NUMBER;
    LambdaNumericKind actual_kind = lambda_numeric_kind_from_type(actual);
    LambdaNumericKind target_kind = lambda_numeric_kind_from_type(target);
    if (actual_kind != LAMBDA_NUM_INVALID && target_kind != LAMBDA_NUM_INVALID) {
        return lambda_numeric_kind_exactly_embeds(actual_kind, target_kind);
    }
    return actual->type_id == target->type_id;
}

static Type* item_static_type_for_is(Item item, Type* scratch) {
    TypeId type_id = get_type_id(item);
    // C16 surface rule, same as fn_type(): the shared poison reports as `int`,
    // so `nan is int` holds. `nan is float` still holds too, via int <= float
    // in numeric_type_subsumes().
    if (lambda_item_is_merged_poison(item.item)) type_id = LMD_TYPE_INT;
    if (type_id == LMD_TYPE_TYPE) {
        TypeType* tt = (TypeType*)item.type;
        return tt ? tt->type : NULL;
    }
    if (type_id == LMD_TYPE_DECIMAL) {
        Decimal* decimal = item.get_decimal();
        return decimal && decimal->storage_kind == DECIMAL_BIGINT ?
            &TYPE_INTEGER_VALUE : &TYPE_DECIMAL;
    }
    type_id = item_semantic_type_id(type_id);
    scratch->type_id = type_id;
    scratch->kind = 0;
    if (type_id == LMD_TYPE_NUM_SIZED) {
        scratch->kind = item.get_num_type();
    }
    return scratch;
}

static bool item_type_is_integer_subtype(Item item, TypeId type_id) {
    if (type_id == LMD_TYPE_DECIMAL) {
        Decimal* dec = item.get_decimal();
        return dec && dec->storage_kind == DECIMAL_BIGINT;
    }
    Type actual = {.type_id = type_id};
    if (type_id == LMD_TYPE_NUM_SIZED) actual.kind = item.get_num_type();
    return numeric_type_subsumes(&actual, &TYPE_INTEGER);
}

struct RuntimeTypeEnv {
    Type** slots;
    Type** references;
    Type** captured;
    int64_t count;
};

static Type* runtime_bound_reference(TypeBoundRef* reference, RuntimeTypeEnv* env) {
    // captured references are selected by lexical identity; local slot zero
    // may belong to a different binder in this invocation (D4.1.4).
    if (env) {
        for (int64_t i = 0; i < env->count; i++)
            if (env->references[i] == (Type*)reference) return env->captured[i];
        if (env->slots && env->slots[reference->slot]) return env->slots[reference->slot];
    }
    return reference->bound;
}

static Type* runtime_boundary_unwrap_type(Type* type, RuntimeTypeEnv* env = NULL) {
    while (type && type->type_id == LMD_TYPE_TYPE &&
            !type_is_global_meta_type(type) && type->kind == TYPE_KIND_SIMPLE) {
        // Global meta-types have only the compact prefix; no TypeType payload
        // exists to unwrap until that invariant has been established.
        Type* inner = ((TypeType*)type)->type;
        if (!inner) break;
        type = inner;
    }
    if (type && type->type_id == LMD_TYPE_TYPE &&
            type->kind == TYPE_KIND_CONSTRAINED) {
        Type* base = ((TypeConstrained*)type)->base;
        if (base) return runtime_boundary_unwrap_type(base, env);
    }
    if (type && type->type_id == LMD_TYPE_TYPE &&
            type->kind == TYPE_KIND_BINDER) {
        Type* bound = ((TypeBinder*)type)->bound;
        if (bound) return runtime_boundary_unwrap_type(bound, env);
    }
    if (type && type->type_id == LMD_TYPE_TYPE &&
            type->kind == TYPE_KIND_BOUND_REF) {
        TypeBoundRef* ref = (TypeBoundRef*)type;
        Type* bound = runtime_bound_reference(ref, env);
        if (bound) return runtime_boundary_unwrap_type(bound, env);
    }
    return type;
}

// The named map contract carried by a boundary type, looking through the
// nullable spellings `N?` and `N | null`. Returns NULL when the contract is not
// a named map (an open `map` implies no layout, so it is excluded too).
//
// Both wrappers report LMD_TYPE_TYPE as their own type_id, so a plain
// `expected->type_id == LMD_TYPE_MAP` test silently drops every optional record
// contract -- which is every self-referential one.
static Type* runtime_boundary_nonnull_map_arm(Type* expected) {
    return lambda_type_nonnull_map_contract(expected);
}

static bool runtime_validate_value_against_type(Item item, Type* expected,
        ValidationResult** validation) {
    if (!context || !context->validator) return false;
    // A caller that wants no diagnostic wants a predicate: run the
    // allocation-free fast mode. A caller that passed `validation` is building
    // an error message, so it needs the reporting walk.
    bool want_report = (validation != NULL);
    bool previous_fast_mode = context->validator->is_fast_mode();
    context->validator->set_fast_mode(!want_report);
    ValidationResult* result = schema_validator_validate_type(context->validator,
        item.to_const(), expected);
    context->validator->set_fast_mode(previous_fast_mode);
    if (validation) *validation = result;
    return result && result->valid;
}

static Bool runtime_type_membership(Item value, Type* expected) {
    uint64_t failure_version = virtual_failure_version;
    // `is` needs only a verdict; reporting builds discarded error trees and suggestions.
    bool matches = runtime_validate_value_against_type(value, expected, NULL);
    // a failed virtual read is an error, rather than a negative type match.
    if (virtual_failure_version != failure_version) return BOOL_ERROR;
    return matches ? BOOL_TRUE : BOOL_FALSE;
}

static bool runtime_type_admit_value_env(Item value, Type* expected, RuntimeTypeEnv* env,
    Item* converted);
static bool runtime_type_admit_array_env(Item value, Type* expected, RuntimeTypeEnv* env,
    Item* converted);
static bool runtime_type_admit_array(Item value, Type* expected, Item* converted) {
    return runtime_type_admit_array_env(value, expected, NULL, converted);
}
bool lambda_value_rep_proves_contract(Item value, Type* contract);

// A binder below a container boundary must force the checked walk: a cached
// array/map certificate proves the written bound but cannot publish this
// invocation's Type* slot (S4.2.2, D4.3.3).
static bool runtime_contract_uses_binder(Type* type) {
    return lambda_type_contract_has_binder(type, true);
}

static bool literal_type_matches_item(Type* expected, Item item) {
    if (!expected || !expected->is_literal) return false;
    Item literal;
    if (!lambda_literal_contract_value(expected, &literal)) return false;
    if (IS_NUMERIC_ID(expected->type_id)) {
        // S11.2.1: a numeric literal type is the singleton of its value, matched
        // by `==` as a literal match arm is; the TypeId alone admitted 3 into
        // `1 | 2` on every tier (LR03-11)
        return IS_NUMERIC_ID(get_type_id(item)) && fn_eq(item, literal) == BOOL_TRUE;
    }
    if (expected->type_id != LMD_TYPE_STRING && expected->type_id != LMD_TYPE_SYMBOL) {
        // any other literal -- a bool (LR03-31) -- admits its own value
        return get_type_id(item) == get_type_id(literal) && fn_eq(item, literal) == BOOL_TRUE;
    }
    // a text literal admits its own domain and spelling. A symbol literal's
    // payload is a Symbol, whose chars sit at another offset than a String's
    // (parse_type_pattern.cpp), so it is read through the Item: cast to String,
    // `type Y = 'sym'` compared padding and admitted nothing
    if (get_type_id(item) != expected->type_id) return false;
    const char* literal_chars = literal.get_chars();
    const char* actual_chars = item.get_chars();
    uint32_t len = literal.get_len();
    return literal_chars && actual_chars && item.get_len() == len &&
        memcmp(literal_chars, actual_chars, len) == 0;
}

bool lambda_type_matches(Item item, Type* expected) {
    expected = runtime_boundary_unwrap_type(expected);
    if (!expected) return false;
    // S11.1.7: the empty type admits no value -- not null, not an error
    if (expected == &TYPE_NONE) return false;
    TypeId actual_id = get_type_id(item);
    if (actual_id == LMD_TYPE_ERROR) return lambda_type_accepts_error(expected);
    // These contract tops share the compact TYPE_TYPE tag with first-class
    // type values, but their pointer identity defines admission (D4.3.3).
    if (type_is_any_without_error(expected) && type_is_any_without_null(expected)) {
        return actual_id != LMD_TYPE_NULL;
    }
    if (type_is_any_without_error(expected)) return true;
    if (type_is_any_without_null(expected)) return actual_id != LMD_TYPE_NULL;
    if (expected->type_id == LMD_TYPE_ANY) return true;
    // Literal aliases used to enter the pattern builder; compare their content directly now that literal-only forms are ordinary type values.
    Item literal_value;
    if (expected->is_literal &&
            (expected->type_id == LMD_TYPE_STRING || expected->type_id == LMD_TYPE_SYMBOL ||
             lambda_literal_contract_value(expected, &literal_value))) {
        return literal_type_matches_item(expected, item);
    }
    // S11.3.1v2: a nominal expectation is answered by the record chain, ahead of
    // the structural switch — since the flip, a nominal type wears a map or
    // element tag and would otherwise be treated as a plain shape.
    if (TypeNominal* wanted = type_nominal_record(expected)) {
        const void* container = (const void*)(uintptr_t)item.item;
        TypeNominal* actual = lambda_value_nominal(actual_id, container);
        if (!actual || !lambda_nominal_derives_from(actual, wanted)) return false;
        return !wanted->constraint_fn || wanted->constraint_fn(item.item);
    }
    if (expected == &TYPE_OBJECT) {
        // `is object` asks only whether the value carries a nominal record.
        return lambda_value_nominal(actual_id,
            (const void*)(uintptr_t)item.item) != NULL;
    }
    if (expected == &TYPE_MAP && actual_id == LMD_TYPE_VMAP) {
        // Host-backed VMaps implement Lambda's map interface but retain a distinct
        // physical tag; the global map contract must not reject them at a native call.
        return true;
    }
    if ((expected == (Type*)&TYPE_ARRAY && actual_id == LMD_TYPE_VARRAY) ||
            (expected == &TYPE_ELMT && actual_id == LMD_TYPE_VELMT)) {
        return true;
    }

    if (expected->type_id == LMD_TYPE_TYPE && expected->kind == TYPE_KIND_PATTERN) {
        TypePattern* pattern = (TypePattern*)expected;
        if (pattern->is_symbol) {
            if (actual_id != LMD_TYPE_SYMBOL) return false;
        } else if (actual_id != LMD_TYPE_STRING) {
            return false;
        }
        return pattern_full_match_chars(pattern, item.get_chars(), item.get_len());
    }
    if (lambda_type_is_range(expected)) {
        return lambda_range_type_contains(expected, item);
    }
    if ((expected->type_id == LMD_TYPE_TYPE &&
            (expected->kind == TYPE_KIND_BINARY || expected->kind == TYPE_KIND_UNARY)) ||
            ((expected->type_id == LMD_TYPE_MAP || expected->type_id == LMD_TYPE_ELEMENT) &&
             expected != &TYPE_MAP && expected != &TYPE_ELMT)) {
        // TYPE_MAP and TYPE_ELMT are compact global Type prefixes, not shaped
        // TypeMap/TypeElmt payloads. Their tag match below is complete; casting
        // either singleton into the validator would read past its allocation.
        return runtime_validate_value_against_type(item, expected, NULL);
    }

    Type actual_scratch = {.type_id = LMD_TYPE_NULL};
    Type* actual_type = item_static_type_for_is(item, &actual_scratch);
    switch (expected->type_id) {
    case LMD_TYPE_TYPE:
        if (expected == &TYPE_NUMBER) return numeric_type_subsumes(actual_type, expected);
        if (expected == &TYPE_INTEGER) return item_type_is_integer_subtype(item, actual_id);
        return actual_id == LMD_TYPE_TYPE;
    case LMD_TYPE_INT:
    case LMD_TYPE_INT64:
    case LMD_TYPE_FLOAT:
    case LMD_TYPE_DECIMAL:
    case LMD_TYPE_NUM_SIZED:
    case LMD_TYPE_UINT64:
        return numeric_type_subsumes(actual_type, expected);
    case LMD_TYPE_DTIME:
        if (actual_id != LMD_TYPE_DTIME) return false;
        if (expected == &TYPE_DATE) {
            DateTime dt = item.get_datetime();
            return dt.precision == DATETIME_PRECISION_DATE_ONLY ||
                dt.precision == DATETIME_PRECISION_YEAR_ONLY;
        }
        if (expected == &TYPE_TIME) {
            return item.get_datetime().precision == DATETIME_PRECISION_TIME_ONLY;
        }
        return true;
    case LMD_TYPE_ARRAY:
        return actual_id == LMD_TYPE_RANGE || actual_id == LMD_TYPE_ARRAY ||
            actual_id == LMD_TYPE_ARRAY_NUM;
    case LMD_TYPE_FUNC:
        return lambda_function_admitted(item, actual_id, expected);
    default:
        return actual_id == expected->type_id;
    }
}

static void runtime_value_summary(Item item, char* buffer, size_t capacity) {
    TypeId type_id = get_type_id(item);
    if (type_id == LMD_TYPE_STRING || type_id == LMD_TYPE_SYMBOL) {
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        int shown = len > 80 ? 80 : (int)len;
        snprintf(buffer, capacity, "%s '%.*s%s'", get_type_name(type_id), shown,
            chars ? chars : "", len > 80 ? "…" : "");
        return;
    }
    if (type_id == LMD_TYPE_INT) {
        snprintf(buffer, capacity, "int %lld", (long long)lambda_int_item_to_i64(item));
        return;
    }
    if (type_id == LMD_TYPE_FLOAT) {
        snprintf(buffer, capacity, "float %.17g", item.get_double());
        return;
    }
    if (type_id == LMD_TYPE_BOOL) {
        snprintf(buffer, capacity, "bool %s", item.bool_val ? "true" : "false");
        return;
    }
    if (type_id == LMD_TYPE_FUNC) {
        // A procedure may be refused by its bound even when its colour fits.
        const char* name = item.function ? item.function->name : NULL;
        LambdaEffectMask effects = lambda_function_effects(item.function);
        char suffix[40] = {};
        if (effects != LAMBDA_EFFECT_UNRESTRICTED)
            lambda_format_effect_suffix(effects, suffix, sizeof(suffix));
        snprintf(buffer, capacity, "%s%s%s%s", effects ? "pn" : "fn",
            name && *name ? " " : "", name ? name : "", suffix);
        return;
    }
    snprintf(buffer, capacity, "%s", get_type_name(type_id));
}

static void runtime_validation_detail(ValidationResult* result, char* buffer,
        size_t capacity) {
    if (!result || !result->errors || !buffer || capacity == 0) return;
    ValidationError* error = result->errors;
    const char* message = error->message ? error->message->chars : "validation failed";
    if (error->path && context && context->pool) {
        String* path = format_validation_path(error->path, context->pool);
        snprintf(buffer, capacity, "; validator at %s: %s",
            path ? path->chars : "<value>", message);
        return;
    }
    snprintf(buffer, capacity, "; validator: %s", message);
}

static Item lambda_type_error_lazy(Item actual, Type* expected,
        const LambdaBoundary* boundary, ValidationResult* validation) {
    char label[192];
    char expected_name[128];
    char actual_summary[192];
    char message[512];
    char validation_detail[320] = {};
    const char* where = boundary ? boundary->text : NULL;
    if (boundary && boundary->format) {
        // the only point at which a deferred label is ever materialized
        label[0] = '\0';
        boundary->format(boundary, label, sizeof(label));
        where = label;
    }
    lambda_type_format_contract_name(expected, expected_name, sizeof(expected_name));
    runtime_value_summary(actual, actual_summary, sizeof(actual_summary));
    runtime_validation_detail(validation, validation_detail, sizeof(validation_detail));
    snprintf(message, sizeof(message),
        "type check at %s failed: expected %s, got %s%s",
        where ? where : "typed boundary", expected_name, actual_summary,
        validation_detail);
    Item error = runtime_error_item(ERR_TYPE_MISMATCH, message, NULL);
    if (boundary && boundary->source) {
        LambdaSourcePoint point = lambda_source_point_at(boundary->source,
            boundary->source_offset);
        error = lambda_error_stamp_site(error, boundary->file,
            point.row + 1, point.column + 1);
    }
    return error;
}

static Item lambda_type_error_with_validation(Item actual, Type* expected,
        const char* boundary, ValidationResult* validation) {
    LambdaBoundary label = {boundary, NULL, NULL, NULL, 0};
    return lambda_type_error_lazy(actual, expected, &label, validation);
}

Item lambda_type_error(Item actual, Type* expected, const char* boundary) {
    return lambda_type_error_with_validation(actual, expected, boundary, NULL);
}

Type* lambda_binder_value_type(Item value) {
    Type scratch = {};
    Type* narrowest = item_static_type_for_is(value, &scratch);
    if (!narrowest) return &TYPE_ANY;
    LambdaNumericKind numeric = lambda_numeric_kind_from_type(narrowest);
    if (numeric != LAMBDA_NUM_INVALID) return lambda_numeric_type_from_kind(numeric);
    TypeId actual = get_type_id(value);
    if (actual == LMD_TYPE_MAP && value.map && value.map->type) {
        return (Type*)value.map->type;
    }
    if ((actual == LMD_TYPE_ARRAY || actual == LMD_TYPE_ARRAY_NUM) &&
            value.array && value.array->rep_cert) {
        return value.array->rep_cert->array_contract;
    }
    if (narrowest != &scratch) return narrowest;
    // item_static_type_for_is uses caller scratch for ordinary scalars. A
    // binder environment outlives this helper, so retain the canonical static
    // contract instead of publishing that transient address (S4.2.2).
    Type* canonical = type_info[narrowest->type_id].type;
    return canonical ? canonical : &TYPE_ANY;
}

static Type* binder_join(Type* left, Type* right) {
    if (!left || !right) return NULL;
    if (left == right) return left;
    LambdaNumericKind left_kind = lambda_numeric_kind_from_type(left);
    LambdaNumericKind right_kind = lambda_numeric_kind_from_type(right);
    if (left_kind != LAMBDA_NUM_INVALID && right_kind != LAMBDA_NUM_INVALID) {
        LambdaNumericKind joined = lambda_numeric_semantic_join(
            lambda_numeric_enter_semantic_domain(left_kind),
            lambda_numeric_enter_semantic_domain(right_kind));
        return joined == LAMBDA_NUM_INVALID ? NULL : lambda_numeric_type_from_kind(joined);
    }
    // A nominal subtype pair joins at the already-written wider contract. The
    // full nearest-base walk remains the record implementation's authority.
    if (lambda_type_contract_semantically_compatible(right, left)) return left;
    if (lambda_type_contract_semantically_compatible(left, right)) return right;
    return NULL;
}

static bool runtime_type_admit_binder(Item value, TypeBinder* binder,
        RuntimeTypeEnv* env, Item* converted) {
    if (!binder || !converted || !runtime_type_admit_value_env(value,
            binder->bound, env, converted)) return false;
    if (!env || !env->slots) return true;
    Type* narrowest = lambda_binder_value_type(*converted);
    Type* prior = env->slots[binder->slot];
    // NULL is the per-invocation unbound marker. A reference resolves to its
    // declared bound until the first binder site writes the concrete type,
    // avoiding the bound==first-value ambiguity during numeric joins (S4.2.2).
    Type* joined = prior ? binder_join(prior, narrowest) : narrowest;
    if (!joined) return false;
    env->slots[binder->slot] = joined;
    return true;
}

static Item type_check_with_status(Item value, Type* expected, RuntimeTypeEnv* env,
    const LambdaBoundary* boundary, Bool* admitted);

Item lambda_type_check_env_status(Item value, Type* expected, Type** env,
        const char* boundary, Bool* admitted) {
    LambdaBoundary label = {boundary, NULL, NULL, NULL, 0};
    RuntimeTypeEnv view = {env, NULL, NULL, 0};
    return type_check_with_status(value, expected, env ? &view : NULL, &label, admitted);
}

Item lambda_type_check_captured_env_status(Item value, Type* expected, Type** local,
        Type** references, Type** captured, int64_t count, const char* boundary, Bool* admitted) {
    LambdaBoundary label = {boundary, NULL, NULL, NULL, 0};
    RuntimeTypeEnv view = {local, references, captured, count};
    return type_check_with_status(value, expected, &view, &label, admitted);
}

Item lambda_type_check_env(Item value, Type* expected, Type** env,
        const char* boundary) {
    return lambda_type_check_env_status(value, expected, env, boundary, NULL);
}

Item lambda_report_boundary_failure(Item failure, const char* binding,
        int64_t tail_count, int64_t store) {
    // S7.7.6v2: report retained/partial state without replacing the store error.
    StrBuf* message = strbuf_new();
    if (message) strbuf_append_format(message, "boundary-skip: %s '%s'; %lld following statement(s) skipped; %s",
        store ? "failed container store through" : "failed reassignment to",
        binding ? binding : "<binding>", (long long)tail_count,
        store ? "container may retain partial state" : "binding kept its previous value");
    LambdaError report = {};
    report.code = ERR_TYPE_MISMATCH;
    char fallback[] = "boundary-skip: checked boundary failed";
    report.message = message ? message->str : fallback;
    report.message_length = message ? message->length : sizeof(fallback) - 1;
    // This is a language diagnostic, so --no-log must not suppress the report.
    err_print(&report);
    strbuf_free(message);
    return failure;
}

Item lambda_type_check_lazy(Item value, Type* expected, Type** env,
        const LambdaBoundary* boundary) {
    RuntimeTypeEnv view = {env, NULL, NULL, 0};
    return type_check_with_status(value, expected, env ? &view : NULL, boundary, NULL);
}

static Item type_check_with_status(Item value, Type* expected, RuntimeTypeEnv* env,
        const LambdaBoundary* boundary, Bool* admitted) {
    if (admitted) *admitted = BOOL_FALSE;
    // the unchanged Error can be admitted data or a preserved rejection.
    // binder sites must still publish their selected type (S11.4.8v2).
    Type* resolved = env ? runtime_boundary_unwrap_type(expected, env) : expected;
    if (get_type_id(value) == LMD_TYPE_ERROR && lambda_boundary_preserves_error(resolved)) {
        bool accepts_error = lambda_type_accepts_error(resolved);
        if (!accepts_error || !lambda_type_contract_has_binder(expected, true)) {
            if (admitted) *admitted = accepts_error ? BOOL_TRUE : BOOL_FALSE;
            return value;
        }
    }

    Item converted = ItemError;
    if (runtime_type_admit_value_env(value, expected, env, &converted)) {
        if (admitted) *admitted = BOOL_TRUE;
        return converted;
    }

    // Shape/union/occurrence matching is delegated to the validator. Reuse its
    // first concrete failure here so a rejected dynamic binding identifies the
    // offending member/index instead of merely saying "got map".
    Type* contract = runtime_boundary_unwrap_type(expected, env);
    ValidationResult* validation = NULL;
    if (contract && ((contract->type_id == LMD_TYPE_TYPE &&
            (contract->kind == TYPE_KIND_BINARY || contract->kind == TYPE_KIND_UNARY)) ||
            contract->type_id == LMD_TYPE_MAP ||
            contract->type_id == LMD_TYPE_ELEMENT)) {
        (void)runtime_validate_value_against_type(value, contract, &validation);
    }
    return lambda_type_error_lazy(value, contract, boundary, validation);
}

Item lambda_type_check(Item value, Type* expected, const char* boundary) {
    return lambda_type_check_env(value, expected, NULL, boundary);
}


Bool lambda_value_type_is_exact(Item value, Type* expected) {
    expected = runtime_boundary_unwrap_type(expected);
    if (!expected) return BOOL_FALSE;

    TypeId actual_id = get_type_id(value);
    if (expected->type_id == LMD_TYPE_MAP && expected != &TYPE_MAP) {
        // Named and nominal map values preserve their descriptor through
        // type(value), so identity of the authoritative instance shape is the
        // exact semantic key (S2.1.1v3, D7.3.1).
        return actual_id == LMD_TYPE_MAP &&
            lambda_attr_shape(actual_id, value.map) == (TypeMap*)expected
            ? BOOL_TRUE : BOOL_FALSE;
    }
    if (expected->type_id == LMD_TYPE_ELEMENT && expected != &TYPE_ELMT) {
        // Every element type is shape-bearing; a generic element does not
        // denote one exact binder result and is therefore never specialized.
        return actual_id == LMD_TYPE_ELEMENT &&
            lambda_attr_shape(actual_id, value.element) == (TypeMap*)expected
            ? BOOL_TRUE : BOOL_FALSE;
    }

    actual_id = item_semantic_type_id(actual_id);
    if (expected == &TYPE_ARRAY) {
        return (actual_id == LMD_TYPE_ARRAY || actual_id == LMD_TYPE_ARRAY_NUM)
            ? BOOL_TRUE : BOOL_FALSE;
    }
    return actual_id == expected->type_id ? BOOL_TRUE : BOOL_FALSE;
}

// The operand `x is T` receives for a type the graph keeps unwrapped, such as a
// constrained base: an extended kind is its own value; a base-type word is its
// published singleton (`list`, `date` and the sized numerics are not their
// TypeId's type); a structural type the builder made rides in `scratch`.
static Type* is_operand_type_value(Type* type, TypeType* scratch) {
    if (!type) return NULL;
    if (type->type_id == LMD_TYPE_TYPE && !type_is_global_meta_type(type)) {
        return type;
    }
    *(Type*)scratch = LIT_TYPE;
    scratch->type = type;
    TypeId tid = LMD_TYPE_ANY;
    TypeType* singleton = lambda_type_node_singleton((Type*)scratch, &tid);
    if (singleton) return (Type*)singleton;
    if (tid > 0 && tid < LMD_TYPE_COUNT && type_info[tid].type == type) {
        return base_type(tid);
    }
    return (Type*)scratch;
}

Bool fn_is(Item a, Item b) {
    TypeId b_type_id = get_type_id(b);
    if (b_type_id == LMD_TYPE_RANGE) {
        // A runtime range in `is` is the value-space set denoted by its bounds;
        // comparing the container identity would discard the range predicate.
        return range_contains_item(b.range, a) ? BOOL_TRUE : BOOL_FALSE;
    }
    if (b_type_id != LMD_TYPE_TYPE) return fn_eq(a, b);
    {
        // D3.1.1 phase 2: `object` is a TYPE with no tag of its own — it wears
        // a container tag purely to route through the switches below, so it MUST
        // be matched by pointer identity here, ahead of anything that compares
        // tags. Otherwise `{x: 1} is object` would answer true simply because
        // both sides read as MAP.
        // `b.type` may arrive as the LIT_TYPE_OBJECT wrapper or already
        // unwrapped to the bare singleton, so normalise before comparing —
        // casting a bare Type to TypeType would read past its end.
        if (runtime_boundary_unwrap_type(b.type) == &TYPE_OBJECT) {
            return lambda_value_nominal(get_type_id(a),
                (const void*)(uintptr_t)a.item) ? BOOL_TRUE : BOOL_FALSE;
        }
    }

    Type* b_type = b.type;
    if (const BinarySchema* schema = binary_schema_from_type(b_type)) {
        if (get_type_id(virtual_content_error(a)) == LMD_TYPE_ERROR) return BOOL_ERROR;
        return binary_schema_matches(a, schema) ? BOOL_TRUE : BOOL_FALSE;
    }
    if (b_type->kind == TYPE_KIND_PATTERN) {
        TypeId a_type_id = get_type_id(a);
        TypePattern* pattern = (TypePattern*)b_type;
        // S11.1.2v2: matching checks the value domain before content, so a
        // value outside it -- another text kind, or no text at all -- is no
        // member. A non-text value had raised an error from `is`.
        if ((pattern->is_symbol && a_type_id != LMD_TYPE_SYMBOL) ||
                (!pattern->is_symbol && a_type_id != LMD_TYPE_STRING)) {
            return BOOL_FALSE;
        }
        return pattern_full_match_chars(pattern, a.get_chars(), a.get_len()) ? BOOL_TRUE : BOOL_FALSE;
    }

    // GM5.3: a string is in a grammar (or rule) when the rule parses all of it
    if (b_type->kind == TYPE_KIND_GRAMMAR || b_type->kind == TYPE_KIND_GRAMMAR_RULE) {
        TypeGrammar* grammar = lambda_type_grammar(b_type);
        TypeGrammarRule* rule = lambda_type_grammar_rule(b_type);
        if (rule) grammar = rule->grammar;
        if (!grammar || get_type_id(a) != LMD_TYPE_STRING) return BOOL_FALSE;
        return grammar_accepts(grammar, rule ? rule->index : grammar->entry_rule,
            a.get_chars(), a.get_len()) ? BOOL_TRUE : BOOL_FALSE;
    }

    // S11.4.6: a first-class constrained type value carries no predicate in
    // reach, so this generic path admits the base only; `is` and a match arm
    // that name the type run its predicates too (ast_constrained_type). The
    // base must admit exactly as `x is <base>` would: the tag test this
    // replaced skipped every union, occurrence and array base outright.
    if (b_type->kind == TYPE_KIND_CONSTRAINED) {
        TypeType scratch;
        Type* base = is_operand_type_value(lambda_constrained_type_base(b_type),
            &scratch);
        return base ? fn_is(a, (Item){.item = (uint64_t)(uintptr_t)base})
            : BOOL_FALSE;
    }

    if (b_type->kind == TYPE_KIND_UNARY || b_type->kind == TYPE_KIND_BINARY) {
        return runtime_type_membership(a, b_type);
    }

    // a range type may arrive bare (type lists register it raw) or wrapped
    TypeType* type_b = (TypeType*)b_type;
    Type* range_type = lambda_type_is_range(b_type) ? b_type : type_b->type;
    if (lambda_type_is_range(range_type)) {
        return lambda_range_type_contains(range_type, a) ? BOOL_TRUE : BOOL_FALSE;
    }
    // a literal type is the singleton of its value, numeric ones included: the
    // tag switch below would admit every int into the literal `1`, which S11.1.7
    // exposes as `2 is (none | 1)` -- the same test lambda_type_matches makes
    Item literal_value;
    if (type_b->type->is_literal &&
            (type_b->type->type_id == LMD_TYPE_STRING || type_b->type->type_id == LMD_TYPE_SYMBOL ||
             lambda_literal_contract_value(type_b->type, &literal_value))) {
        return literal_type_matches_item(type_b->type, a) ? BOOL_TRUE : BOOL_FALSE;
    }
    TypeId a_type_id = get_type_id(a);
    Type actual_type_scratch = {.type_id = LMD_TYPE_NULL};
    Type* actual_type = item_static_type_for_is(a, &actual_type_scratch);
    if (type_b->type->type_id != LMD_TYPE_NUM_SIZED &&
            (type_b->type->kind == TYPE_KIND_UNARY || type_b->type->kind == TYPE_KIND_BINARY)) {
        return runtime_type_membership(a, type_b->type);
    }

    switch (type_b->type->type_id) {
    case LMD_TYPE_ANY:
        // `is any` uses the validator form of top: errors remain inspectable
        // values, but are not ordinary validated data.
        return a_type_id == LMD_TYPE_ERROR ? BOOL_FALSE : BOOL_TRUE;
    case LMD_TYPE_TYPE:
        if (type_b->type == &TYPE_NONE) return BOOL_FALSE;  // S11.1.7: admits nothing
        if (type_b->type == &TYPE_NUMBER) {
            return numeric_type_subsumes(actual_type, type_b->type) ? BOOL_TRUE : BOOL_FALSE;
        }
        if (type_b->type == &TYPE_INTEGER) {
            if (a_type_id == LMD_TYPE_TYPE) {
                return numeric_type_subsumes(actual_type, type_b->type) ? BOOL_TRUE : BOOL_FALSE;
            }
            return item_type_is_integer_subtype(a, a_type_id) ? BOOL_TRUE : BOOL_FALSE;
        }
        return a_type_id == LMD_TYPE_TYPE ? BOOL_TRUE : BOOL_FALSE;
    case LMD_TYPE_INT:
    case LMD_TYPE_INT64:
    case LMD_TYPE_FLOAT:
    case LMD_TYPE_DECIMAL:
    case LMD_TYPE_NUM_SIZED:
    case LMD_TYPE_UINT64:
        return numeric_type_subsumes(actual_type, type_b->type) ? BOOL_TRUE : BOOL_FALSE;
    case LMD_TYPE_DTIME:
        if (a_type_id != LMD_TYPE_DTIME) return BOOL_FALSE;
        if (type_b->type == &TYPE_DATE) {
            DateTime dt = a.get_datetime();
            return (dt.precision == DATETIME_PRECISION_DATE_ONLY || dt.precision == DATETIME_PRECISION_YEAR_ONLY)
                ? BOOL_TRUE : BOOL_FALSE;
        }
        if (type_b->type == &TYPE_TIME) {
            DateTime dt = a.get_datetime();
            return dt.precision == DATETIME_PRECISION_TIME_ONLY ? BOOL_TRUE : BOOL_FALSE;
        }
        return BOOL_TRUE;
    case LMD_TYPE_ARRAY:
    case LMD_TYPE_MAP:
    case LMD_TYPE_ELEMENT:
        // the kinds are known by their payload, which `type(x)` wraps afresh:
        // by the static wrapper alone, `[1] is type((1, 2))` sent the bare
        // `list` Type to the validator, which read it as a TypeArray
        if (type_b->type == (Type*)&TYPE_ARRAY) {
            return a_type_id == LMD_TYPE_RANGE || a_type_id == LMD_TYPE_ARRAY ||
                a_type_id == LMD_TYPE_ARRAY_NUM || a_type_id == LMD_TYPE_VARRAY
                ? BOOL_TRUE : BOOL_FALSE;
        }
        // S2.5.1v2: `is list` tests the kind bit; `is array` holds for lists too
        if (type_b->type == &TYPE_LIST) {
            return item_is_list(a) ? BOOL_TRUE : BOOL_FALSE;
        }
        if (type_nominal_record(type_b->type)) {
            TypeNominal* actual = lambda_value_nominal(a_type_id,
                (const void*)(uintptr_t)a.item);
            TypeNominal* expected = type_nominal_record(type_b->type);
            if (!actual || !expected ||
                    !lambda_nominal_derives_from(actual, expected)) return BOOL_FALSE;
            return (!expected->constraint_fn || expected->constraint_fn(a.item)) ? BOOL_TRUE : BOOL_FALSE;
        }
        if (type_b->type == &TYPE_OBJECT) {
            // `is object` asks only whether the value carries a nominal record.
            return lambda_value_nominal(a_type_id,
                (const void*)(uintptr_t)a.item) ? BOOL_TRUE : BOOL_FALSE;
        }
        // compact container kinds have no shape to validate or report (D4.2.1).
        if (type_b->type == &TYPE_MAP || type_b->type == &TYPE_ELMT) {
            return lambda_type_matches(a, type_b->type) ? BOOL_TRUE : BOOL_FALSE;
        }
        {
            return runtime_type_membership(a, type_b->type);
        }
    case LMD_TYPE_FUNC:
        return lambda_function_admitted(a, a_type_id, type_b->type)
            ? BOOL_TRUE : BOOL_FALSE;
    default:
        return a_type_id == type_b->type->type_id ? BOOL_TRUE : BOOL_FALSE;
    }
}

Bool fn_subtype(Item a, Item b) {
    if (get_type_id(a) != LMD_TYPE_TYPE || get_type_id(b) != LMD_TYPE_TYPE) {
        return BOOL_ERROR;
    }
    Type* candidate = runtime_boundary_unwrap_type(a.type);
    Type* expected = runtime_boundary_unwrap_type(b.type);
    if (!candidate || !expected || candidate->type_id == LMD_TYPE_FUNC ||
            expected->type_id == LMD_TYPE_FUNC) {
        // TGO14(b): function-type variance is not yet ruled, so neither tier
        // may silently invent a variance relation for function values.
        return BOOL_ERROR;
    }
    return lambda_type_contract_is_subtype(candidate, expected)
        ? BOOL_TRUE : BOOL_FALSE;
}

// IEEE NaN check: expr is nan
Bool fn_is_nan(Item a) {
    TypeId tid = get_type_id(a);
    if (is_float_type_id(tid)) {
        double val = a.get_double();
        return __builtin_isnan(val) ? BOOL_TRUE : BOOL_FALSE;
    }
    // `int` and `float` share one nan (formal semantics 4), and a shared value
    // types as its narrowest -- so a nan reports `int` and would miss the float
    // arm above. Its native form is the same double either way.
    if (tid == LMD_TYPE_INT) {
        return __builtin_isnan(lambda_int_item_value(a)) ? BOOL_TRUE : BOOL_FALSE;
    }
    if (tid == LMD_TYPE_DECIMAL) return decimal_item_is_nan(a) ? BOOL_TRUE : BOOL_FALSE;
    return BOOL_FALSE;  // non-float values are never NaN
}

// maximum recursion depth for structural equality comparison
#define EQ_MAX_DEPTH 256

typedef enum EqualityMode {
    EQUALITY_VALUE = 0,
    EQUALITY_STRICT,
} EqualityMode;

// carry the visited error through recursive Bool kernels without erasing its payload
struct EqualityContext {
    EqualityMode mode;
    Item error;
};

// forward declaration for recursive structural equality
static Bool fn_eq_depth(Item a_item, Item b_item, int depth, EqualityContext* equality);

static Bool equality_depth_failure(EqualityContext* equality) {
    if (equality->mode == EQUALITY_STRICT) return BOOL_FALSE;
    // depth failures return their owned payload through the completion lane (D1.4).
    equality->error = runtime_error_itemf(ERR_RUNTIME_ERROR,
        "structural equality recursion too deep (> %d)", EQ_MAX_DEPTH);
    return BOOL_ERROR;
}

static Bool numeric_items_equal_exact(Item a_item, Item b_item) {
    LambdaNumericComparison comparison = lambda_numeric_compare(a_item, b_item);
    return comparison.valid && !comparison.unordered && comparison.order == 0 ?
        BOOL_TRUE : BOOL_FALSE;
}

// forward declaration: get field value from a map's packed data by shape entry
static Item _map_field_value(TypeMap* map_type, void* data, ShapeEntry* field);

// helper: structural equality for list/array items (element-wise comparison)
static Bool list_eq(List* a, List* b, int depth, EqualityContext* equality) {
    if (a->length != b->length) return BOOL_FALSE;
    for (int64_t i = 0; i < a->length; i++) {
        Bool r = fn_eq_depth(array_item_read(a, i), array_item_read(b, i),
            depth + 1, equality);
        if (r == BOOL_ERROR) return BOOL_ERROR;
        if (r == BOOL_FALSE) return BOOL_FALSE;
    }
    return BOOL_TRUE;
}

static bool array_num_shape_eq(ArrayNum* a, ArrayNum* b) {
    int a_ndim = 1, b_ndim = 1;
    int64_t a_dims_stack[LAMBDA_ARRAY_NUM_MAX_NDIM], b_dims_stack[LAMBDA_ARRAY_NUM_MAX_NDIM];
    a_dims_stack[0] = a ? a->length : 0;
    b_dims_stack[0] = b ? b->length : 0;

    if (a && a->is_ndim && a->extra) {
        ArrayNumShape* s = (ArrayNumShape*)(uintptr_t)a->extra;
        if (s && s->ndim >= 1 && s->ndim <= LAMBDA_ARRAY_NUM_MAX_NDIM) {
            a_ndim = s->ndim;
            int64_t* dims = array_num_shape_dims(s);
            for (int i = 0; i < a_ndim; i++) a_dims_stack[i] = dims[i];
        }
    }
    if (b && b->is_ndim && b->extra) {
        ArrayNumShape* s = (ArrayNumShape*)(uintptr_t)b->extra;
        if (s && s->ndim >= 1 && s->ndim <= LAMBDA_ARRAY_NUM_MAX_NDIM) {
            b_ndim = s->ndim;
            int64_t* dims = array_num_shape_dims(s);
            for (int i = 0; i < b_ndim; i++) b_dims_stack[i] = dims[i];
        }
    }

    if (a_ndim != b_ndim) return false;
    for (int i = 0; i < a_ndim; i++) {
        if (a_dims_stack[i] != b_dims_stack[i]) return false;
    }
    return true;
}

static inline bool array_num_elem_type_is_float(ArrayNumElemType et) {
    return et == ELEM_FLOAT16 || et == ELEM_FLOAT32 || et == ELEM_FLOAT64;
}

// helper: structural equality for typed numeric arrays
static Bool array_num_eq(ArrayNum* a, ArrayNum* b, int depth, EqualityContext* equality) {
    if (a->length != b->length) return BOOL_FALSE;
    if (!array_num_shape_eq(a, b)) {
        // n-D arrays expose their shape as structure; equal flat storage alone is insufficient.
        return BOOL_FALSE;
    }
    if (a->get_elem_type() != b->get_elem_type() && equality->mode == EQUALITY_STRICT) {
        return BOOL_FALSE;
    }
    // packing hides physical containers, never logical nesting (S1.6/S5.3.1).
    // an empty axis stops traversal before any deeper container or scalar.
    int scalar_depth = depth + (a->length ? 1 : 0);
    if (a->is_ndim && a->extra) {
        ArrayNumShape* shape = (ArrayNumShape*)(uintptr_t)a->extra;
        int64_t* dims = array_num_shape_dims(shape);
        scalar_depth = depth;
        for (int axis = 0; axis < shape->ndim && dims[axis]; axis++) scalar_depth++;
    }
    if (scalar_depth > EQ_MAX_DEPTH) return equality_depth_failure(equality);
    if (a->get_elem_type() != b->get_elem_type() ||
            !array_num_is_dense(a) || !array_num_is_dense(b)) {
        // different elem types compare as values; double promotion loses high
        // int64/u64 bits. A strided view (a transposed matrix or its row) is
        // compared position by position, never by its base's storage order.
        for (int64_t i = 0; i < a->length; i++) {
            Item val_a = array_num_read_item(a, array_num_element_offset(a, i));
            Item val_b = array_num_read_item(b, array_num_element_offset(b, i));
            Bool r = fn_eq_depth(val_a, val_b, scalar_depth, equality);
            if (r != BOOL_TRUE) return r;
        }
        return BOOL_TRUE;
    }
    if (a->get_elem_type() == ELEM_FLOAT64) {
        // element-wise comparison to respect NaN != NaN
        for (int64_t i = 0; i < a->length; i++) {
            if (a->float_items[i] != b->float_items[i]) return BOOL_FALSE;
        }
        return BOOL_TRUE;
    }
    if (array_num_elem_type_is_float(a->get_elem_type())) {
        for (int64_t i = 0; i < a->length; i++) {
            Item val_a = array_num_read_item(a, i);
            Item val_b = array_num_read_item(b, i);
            Bool r = fn_eq_depth(val_a, val_b, scalar_depth, equality);
            if (r != BOOL_TRUE) return r;
        }
        return BOOL_TRUE;
    }
    uint8_t elem_size = ELEM_TYPE_SIZE[a->get_elem_type() >> 4];
    return (elem_size && memcmp(a->data, b->data, (size_t)a->length * elem_size) == 0) ? BOOL_TRUE : BOOL_FALSE;
}

ShapeEntry* lambda_find_matching_shape_field(TypeMap* map_type, ShapeEntry* needle) {
    if (!map_type || !needle || !needle->name) return NULL;
    ShapeEntry* hit = typemap_hash_lookup(map_type, needle->name->str, (int)needle->name->length);
    if (hit && target_equal(needle->ns, hit->ns)) return hit;

    // hash lookup is name-only; namespace collisions must fall back to the full shape chain.
    FOR_EACH_MAP_FIELD(map_type, field) {
        if (shape_field_name_equals(field, needle->name->str, needle->name->length) &&
            target_equal(needle->ns, field->ns)) {
            return field;
        }
    }
    return NULL;
}

// helper: structural equality for map-shaped data (order-independent key-value comparison)
static Bool map_data_eq(TypeMap* type_a, void* data_a, TypeMap* type_b, void* data_b,
        int depth, EqualityContext* equality) {
    if (!type_a || !type_b) return BOOL_FALSE;
    if (type_a->length != type_b->length) return BOOL_FALSE;

    // same-shape fast path: keys are identical in same order, compare values by slot
    if (type_a == type_b) {
        FOR_EACH_MAP_FIELD(type_a, field) {
            Item val_a = _map_field_value(type_a, data_a, field);
            Item val_b = _map_field_value(type_b, data_b, field);
            Bool r = fn_eq_depth(val_a, val_b, depth + 1, equality);
            if (r == BOOL_ERROR) return BOOL_ERROR;
            if (r == BOOL_FALSE) return BOOL_FALSE;
        }
        return BOOL_TRUE;
    }

    // different shapes: for each key in A, look up in B by name+namespace
    FOR_EACH_MAP_FIELD(type_a, field_a) {
        ShapeEntry* field_b = lambda_find_matching_shape_field(type_b, field_a);
        if (!field_b) return BOOL_FALSE;

        Item val_a = _map_field_value(type_a, data_a, field_a);
        Item val_b = _map_field_value(type_b, data_b, field_b);
        Bool r = fn_eq_depth(val_a, val_b, depth + 1, equality);
        if (r == BOOL_ERROR) return BOOL_ERROR;
        if (r == BOOL_FALSE) return BOOL_FALSE;
    }
    // key-count check already done above — no extra keys in B
    return BOOL_TRUE;
}

// helper: structural equality for maps (order-independent key-value comparison)
static Bool map_eq(Map* a, Map* b, int depth, EqualityContext* equality) {
    return map_data_eq((TypeMap*)a->type, a->data, (TypeMap*)b->type, b->data, depth, equality);
}

// helper: structural equality for elements (tag + attrs + children)
static Bool element_eq(Element* a, Element* b, int depth, EqualityContext* equality) {

    // compare tag names
    TypeElmt* type_a = (TypeElmt*)a->type;
    TypeElmt* type_b = (TypeElmt*)b->type;
    if (type_a->name.length != type_b->name.length) return BOOL_FALSE;
    if (type_a->name.length > 0 &&
        strncmp(type_a->name.str, type_b->name.str, type_a->name.length) != 0) return BOOL_FALSE;
    // compare namespaces
    if (!target_equal(type_a->ns, type_b->ns)) return BOOL_FALSE;

    // Element stores list fields before attr type/data, so attrs must compare by explicit attr storage.
    Bool attr_r = map_data_eq((TypeMap*)type_a, a->data, (TypeMap*)type_b, b->data,
        depth, equality);
    if (attr_r != BOOL_TRUE) return attr_r;

    // compare children (list part)
    if (a->length != b->length) return BOOL_FALSE;
    for (int64_t i = 0; i < a->length; i++) {
        Bool r = fn_eq_depth(a->items[i], b->items[i], depth + 1, equality);
        if (r == BOOL_ERROR) return BOOL_ERROR;
        if (r == BOOL_FALSE) return BOOL_FALSE;
    }
    return BOOL_TRUE;
}

static bool element_text_equal(Item a, Item b) {
    if (!is_text_type_id(get_type_id(a)) || !is_text_type_id(get_type_id(b))) {
        return false;
    }
    uint32_t a_len = a.get_len();
    uint32_t b_len = b.get_len();
    return a_len == b_len && (!a_len || memcmp(a.get_chars(), b.get_chars(), a_len) == 0);
}

static ShapeEntry* materialized_element_attr_at(Element* element, int64_t index) {
    if (!element || !element->type || index < 0) return NULL;
    int64_t current = 0;
    FOR_EACH_MAP_FIELD((TypeMap*)element->type, field) {
        if (!field->name) continue;
        if (current++ == index) return field;
    }
    return NULL;
}

static int64_t element_attr_count_for(Item item) {
    if (get_type_id(item) == LMD_TYPE_VELMT) return velmt_attr_count(item.velmt);
    Element* element = item.element;
    if (!element || !element->type) return 0;
    int64_t count = 0;
    FOR_EACH_MAP_FIELD((TypeMap*)element->type, field) {
        if (field->name) count++;
    }
    return count;
}

static VirtualOpStatus element_attr_key_at_for(Item item, int64_t index, Item* out) {
    if (out) *out = ItemNull;
    if (get_type_id(item) == LMD_TYPE_VELMT) {
        return velmt_attr_key_at(item.velmt, index, out);
    }
    ShapeEntry* field = materialized_element_attr_at(item.element, index);
    if (!field || !field->name || !out) return field ? VIRTUAL_OP_ERROR : VIRTUAL_OP_MISSING;
    Symbol* key = name_key_symbol_ns(field->name->str, field->name->length, field->ns);
    if (!key) return VIRTUAL_OP_ERROR;
    *out = {.item = y2it(key)};
    return VIRTUAL_OP_OK;
}

static VirtualOpStatus element_attr_value_at_for(Item item, int64_t index, Item* out) {
    if (out) *out = ItemNull;
    if (get_type_id(item) == LMD_TYPE_VELMT) {
        return velmt_attr_value_at(item.velmt, index, out);
    }
    ShapeEntry* field = materialized_element_attr_at(item.element, index);
    if (!field || !out) return field ? VIRTUAL_OP_ERROR : VIRTUAL_OP_MISSING;
    *out = _map_field_value((TypeMap*)item.element->type, item.element->data, field);
    return VIRTUAL_OP_OK;
}

static VirtualOpStatus materialized_map_field_get(Map* owner, Item key,
        Item* out) {
    if (out) *out = ItemNull;
    if (!owner || !owner->type || !out || !is_text_type_id(get_type_id(key))) {
        return VIRTUAL_OP_MISSING;
    }
    const char* chars = key.get_chars();
    uint32_t length = key.get_len();
    Symbol* symbol = get_type_id(key) == LMD_TYPE_SYMBOL ? key.get_safe_symbol() : NULL;
    if (symbol && !symbol_is_lambda_name(symbol)) return VIRTUAL_OP_MISSING;
    Target* ns = symbol_lambda_namespace(symbol);
    FOR_EACH_MAP_FIELD((TypeMap*)owner->type, field) {
        if (!field->name || field->name->length != length ||
                !target_equal(field->ns, ns)) continue;
        if (!length || memcmp(field->name->str, chars, length) == 0) {
            *out = _map_field_value((TypeMap*)owner->type, owner->data, field);
            return VIRTUAL_OP_OK;
        }
    }
    return VIRTUAL_OP_MISSING;
}

static VirtualOpStatus element_attr_get_for(Item item, Item key, Item* out) {
    if (get_type_id(item) == LMD_TYPE_VELMT) {
        if (out) *out = ItemNull;
        if (!item.velmt || !item.velmt->vtable ||
                !item.velmt->vtable->element.attrs.get) return VIRTUAL_OP_MISSING;
        return item.velmt->vtable->element.attrs.get(item.velmt->data, key, out);
    }
    return materialized_map_field_get(item.map, key, out);
}

static VirtualOpStatus element_tag_for(Item item, Item* out) {
    if (out) *out = ItemNull;
    if (get_type_id(item) == LMD_TYPE_VELMT) return velmt_tag(item.velmt, out);
    TypeElmt* type = item.element ? (TypeElmt*)item.element->type : NULL;
    if (!type || !out) return VIRTUAL_OP_MISSING;
    Symbol* tag = name_key_symbol_ns(type->name.str ? type->name.str : "", type->name.length, type->ns);
    if (!tag) return VIRTUAL_OP_ERROR;
    *out = {.item = y2it(tag)};
    return VIRTUAL_OP_OK;
}

static int element_namespace_cmp(Item a_item, Item b_item, bool* failed) {
    RootFrame roots(4);
    Rooted<Item> a_root(roots, a_item);
    Rooted<Item> b_root(roots, b_item);
    Rooted<Item> a_ns(roots, ItemNull);
    Rooted<Item> b_ns(roots, ItemNull);
    StrBuf* a_buf = strbuf_new();
    StrBuf* b_buf = strbuf_new();
    const char* a_chars = "";
    const char* b_chars = "";
    size_t a_len = 0;
    size_t b_len = 0;

    if (get_type_id(a_root.get()) == LMD_TYPE_VELMT) {
        Item namespace_item = ItemNull;
        VirtualOpStatus status = velmt_namespace_uri(a_root.get().velmt, &namespace_item);
        a_ns.set(namespace_item);
        if (status == VIRTUAL_OP_ERROR ||
                (status == VIRTUAL_OP_OK && get_type_id(a_ns.get()) != LMD_TYPE_NULL &&
                    !is_text_type_id(get_type_id(a_ns.get())))) {
            *failed = true;
        } else if (status == VIRTUAL_OP_OK && is_text_type_id(get_type_id(a_ns.get()))) {
            a_chars = a_ns.get().get_chars();
            a_len = a_ns.get().get_len();
        }
    } else {
        TypeElmt* type = a_root.get().element ? (TypeElmt*)a_root.get().element->type : NULL;
        if (type && type->ns && target_to_url_string(type->ns, a_buf)) {
            a_chars = a_buf->str;
            a_len = a_buf->length;
        }
    }

    if (get_type_id(b_root.get()) == LMD_TYPE_VELMT) {
        Item namespace_item = ItemNull;
        VirtualOpStatus status = velmt_namespace_uri(b_root.get().velmt, &namespace_item);
        b_ns.set(namespace_item);
        if (status == VIRTUAL_OP_ERROR ||
                (status == VIRTUAL_OP_OK && get_type_id(b_ns.get()) != LMD_TYPE_NULL &&
                    !is_text_type_id(get_type_id(b_ns.get())))) {
            *failed = true;
        } else if (status == VIRTUAL_OP_OK && is_text_type_id(get_type_id(b_ns.get()))) {
            b_chars = b_ns.get().get_chars();
            b_len = b_ns.get().get_len();
        }
    } else {
        TypeElmt* type = b_root.get().element ? (TypeElmt*)b_root.get().element->type : NULL;
        if (type && type->ns && target_to_url_string(type->ns, b_buf)) {
            b_chars = b_buf->str;
            b_len = b_buf->length;
        }
    }

    size_t min_len = a_len < b_len ? a_len : b_len;
    int cmp = min_len ? memcmp(a_chars, b_chars, min_len) : 0;
    if (!cmp) cmp = (a_len > b_len) - (a_len < b_len);
    strbuf_free(a_buf);
    strbuf_free(b_buf);
    return cmp < 0 ? -1 : cmp > 0 ? 1 : 0;
}

// S5.4.3: virtual and materialized elements share one structural relation.
static Bool element_semantic_eq(Item a_item, Item b_item, int depth,
        EqualityContext* equality) {
    RootFrame roots(5);
    Rooted<Item> a_root(roots, a_item);
    Rooted<Item> b_root(roots, b_item);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> value_a_root(roots, ItemNull);
    Rooted<Item> value_b_root(roots, ItemNull);

    Item tag_a = ItemNull;
    VirtualOpStatus tag_a_status = element_tag_for(a_root.get(), &tag_a);
    key_root.set(tag_a);
    Item tag_b = ItemNull;
    VirtualOpStatus tag_b_status = element_tag_for(b_root.get(), &tag_b);
    value_a_root.set(tag_b);
    if (tag_a_status == VIRTUAL_OP_ERROR || tag_b_status == VIRTUAL_OP_ERROR) return BOOL_ERROR;
    if (tag_a_status != VIRTUAL_OP_OK || tag_b_status != VIRTUAL_OP_OK ||
            !element_text_equal(key_root.get(), value_a_root.get())) return BOOL_FALSE;

    bool namespace_failed = false;
    int namespace_cmp = element_namespace_cmp(a_root.get(), b_root.get(), &namespace_failed);
    if (namespace_failed) return BOOL_ERROR;
    if (namespace_cmp != 0) return BOOL_FALSE;

    int64_t attr_count_a = element_attr_count_for(a_root.get());
    int64_t attr_count_b = element_attr_count_for(b_root.get());
    if (attr_count_a != attr_count_b) return BOOL_FALSE;
    for (int64_t i = 0; i < attr_count_a; i++) {
        Item key = ItemNull;
        VirtualOpStatus key_status = element_attr_key_at_for(a_root.get(), i, &key);
        key_root.set(key);
        if (key_status == VIRTUAL_OP_ERROR) return BOOL_ERROR;
        if (key_status != VIRTUAL_OP_OK) return BOOL_FALSE;

        // S5.4.3: native u8 samples have the same structural relation without allocating projections.
        bool samples_equal;
        if (lambda_raster_compare_samples(a_root.get(),b_root.get(),key_root.get(),&samples_equal)) {
            if (!samples_equal) return BOOL_FALSE;
            continue;
        }

        Item value_a = ItemNull;
        VirtualOpStatus value_a_status = element_attr_value_at_for(a_root.get(), i, &value_a);
        value_a_root.set(value_a);
        Item value_b = ItemNull;
        VirtualOpStatus value_b_status = element_attr_get_for(
            b_root.get(), key_root.get(), &value_b);
        value_b_root.set(value_b);
        if (value_a_status == VIRTUAL_OP_ERROR || value_b_status == VIRTUAL_OP_ERROR) {
            return BOOL_ERROR;
        }
        if (value_a_status != VIRTUAL_OP_OK || value_b_status != VIRTUAL_OP_OK) {
            return BOOL_FALSE;
        }
        Bool attr_equal = fn_eq_depth(value_a_root.get(), value_b_root.get(),
            depth + 1, equality);
        if (attr_equal != BOOL_TRUE) return attr_equal;
    }

    int64_t child_count_a = get_type_id(a_root.get()) == LMD_TYPE_VELMT
        ? velmt_child_count(a_root.get().velmt) : a_root.get().element->length;
    int64_t child_count_b = get_type_id(b_root.get()) == LMD_TYPE_VELMT
        ? velmt_child_count(b_root.get().velmt) : b_root.get().element->length;
    if (child_count_a != child_count_b) return BOOL_FALSE;
    for (int64_t i = 0; i < child_count_a; i++) {
        Item child_a = get_type_id(a_root.get()) == LMD_TYPE_VELMT
            ? velmt_child_get(a_root.get().velmt, i) : a_root.get().element->items[i];
        value_a_root.set(child_a);
        Item child_b = get_type_id(b_root.get()) == LMD_TYPE_VELMT
            ? velmt_child_get(b_root.get().velmt, i) : b_root.get().element->items[i];
        value_b_root.set(child_b);
        Bool child_equal = fn_eq_depth(value_a_root.get(), value_b_root.get(),
            depth + 1, equality);
        if (child_equal != BOOL_TRUE) return child_equal;
    }
    return BOOL_TRUE;
}

// Compare virtual maps with either map carrier through one presence-aware field walk.
static Bool virtual_map_eq(Item a_item, Item b_item, int depth, EqualityContext* equality) {
    RootFrame roots(5);
    Rooted<Item> a_root(roots, a_item);
    Rooted<Item> b_root(roots, b_item);
    Rooted<Item> key_root(roots, ItemNull);
    Rooted<Item> val_a(roots, ItemNull);
    Rooted<Item> val_b(roots, ItemNull);
    bool native_b = get_type_id(b_item) == LMD_TYPE_MAP;
    if (native_b && lambda_value_nominal(LMD_TYPE_MAP,
            (const void*)(uintptr_t)b_item.item)) return BOOL_FALSE;
    // Handle equality is capability identity; two empty handle carriers must
    // never collapse to structural VMap equality.
    if (lambda_task_handle_is(a_item) || lambda_task_handle_is(b_item)) {
        // S13.1.3v2: the same capability remains equal across mailbox/map copies.
        return a_item.item == b_item.item ? BOOL_TRUE : BOOL_FALSE;
    }
    int64_t count_a = a_root.get().vmap->vtable->count(a_root.get().vmap->data);
    int64_t count_b = native_b ? ((TypeMap*)b_root.get().map->type)->length
        : b_root.get().vmap->vtable->count(b_root.get().vmap->data);
    if (count_a != count_b) return BOOL_FALSE;

    // iterate A's keys and look up each in B
    for (int64_t i = 0; i < count_a; i++) {
        key_root.set(a_root.get().vmap->vtable->key_at(a_root.get().vmap->data, i));
        // S5.4.1: a missing key is distinct from a present null-valued key.
        if (native_b) {
            Item value = ItemNull;
            VirtualOpStatus status = materialized_map_field_get(b_root.get().map, key_root.get(), &value);
            val_b.set(value);
            if (status == VIRTUAL_OP_ERROR) return BOOL_ERROR;
            if (status != VIRTUAL_OP_OK) return BOOL_FALSE;
        } else {
            if (!vmap_backing_has(b_root.get().vmap, key_root.get())) return BOOL_FALSE;
            val_b.set(b_root.get().vmap->vtable->get(b_root.get().vmap->data, key_root.get()));
        }
        val_a.set(a_root.get().vmap->vtable->value_at(a_root.get().vmap->data, i));
        Bool r = fn_eq_depth(val_a.get(), val_b.get(), depth + 1, equality);
        if (r == BOOL_ERROR) return BOOL_ERROR;
        if (r == BOOL_FALSE) return BOOL_FALSE;
    }
    return BOOL_TRUE;
}

// helper: get element at index from any sequence type (list, array, range)
static inline Item seq_get_element(Item item, TypeId tid, int64_t i) {
    switch (tid) {
    case LMD_TYPE_ARRAY:        return array_get(item.array, i);
    case LMD_TYPE_ARRAY_NUM:   return array_num_get(item.array_num, i);
    case LMD_TYPE_VARRAY:       return varray_get(item.varray, i);
    case LMD_TYPE_RANGE:
        return item.range->is_char
            ? fn_chr((Item){.item = i2it(item.range->start + i)})
            : (Item){.item = i2it(item.range->start + i)};
    default:                   return ItemNull;
    }
}

// helper: get length from any sequence type
// For N-D ArrayNum, returns shape[0] (leading-axis count, NumPy-compatible).
// 1-D ArrayNum returns total length.
static inline int64_t seq_get_length(Item item, TypeId tid) {
    switch (tid) {
    case LMD_TYPE_ARRAY:        return item.array->length;
    case LMD_TYPE_ARRAY_NUM:   return array_num_iter_count(item.array_num);
    case LMD_TYPE_VARRAY:       return varray_count(item.varray);
    case LMD_TYPE_RANGE:       return item.range->length;
    default:                   return -1;
    }
}

// helper: cross-type sequence equality (range vs list, list vs array, etc.)
// element-wise comparison with numeric promotion
static Bool cross_seq_eq(Item a_item, TypeId a_tid, Item b_item, TypeId b_tid,
        int depth, EqualityContext* equality) {
    int64_t len_a = seq_get_length(a_item, a_tid);
    int64_t len_b = seq_get_length(b_item, b_tid);
    if (len_a != len_b) return BOOL_FALSE;

    for (int64_t i = 0; i < len_a; i++) {
        Item elem_a = seq_get_element(a_item, a_tid, i);
        Item elem_b = seq_get_element(b_item, b_tid, i);
        Bool r = fn_eq_depth(elem_a, elem_b, depth + 1, equality);
        if (r == BOOL_ERROR) return BOOL_ERROR;
        if (r == BOOL_FALSE) return BOOL_FALSE;
    }
    return BOOL_TRUE;
}

static Bool function_eq(Function* a, Function* b, int depth, EqualityContext* equality) {
    if (!a || !b) return BOOL_FALSE;
    if (a->method || b->method) {
        if (!a->method || !b->method || a->method->ast_def != b->method->ast_def)
            return BOOL_FALSE;
        // S12.3.3v2 compares the definition and receiver; a lexical method's
        // second slot is implementation ownership, not another equality key.
        Item left = a->closure_field_count ? ((Item*)a->closure_env)[0]
            : Item{.item = (uint64_t)(uintptr_t)a->closure_env};
        Item right = b->closure_field_count ? ((Item*)b->closure_env)[0]
            : Item{.item = (uint64_t)(uintptr_t)b->closure_env};
        return fn_eq_depth(left, right, depth + 1, equality);
    }
    // S5.5.1v2: separate native adapters can represent the same definition.
    bool same_definition = a->def && b->def
        ? a->def == b->def && a->def_module == b->def_module : a->ptr == b->ptr;
    if (!same_definition || a->arity != b->arity || a->entry_abi != b->entry_abi ||
            a->has_kwargs != b->has_kwargs ||
            a->is_generator != b->is_generator ||
            a->is_coroutine != b->is_coroutine ||
            a->is_system_function_ref != b->is_system_function_ref ||
            a->requires_scalar_result_home != b->requires_scalar_result_home ||
            a->requires_runtime_context != b->requires_runtime_context) return BOOL_FALSE;
    if (a->closure_field_count != b->closure_field_count) return BOOL_FALSE;
    if (a->closure_field_count > 0) {
        if (!a->closure_env || !b->closure_env) return BOOL_FALSE;
        Item* a_fields = (Item*)a->closure_env;
        Item* b_fields = (Item*)b->closure_env;
        for (uint8_t i = 0; i < a->closure_field_count; i++) {
            Bool r = fn_eq_depth(a_fields[i], b_fields[i], depth + 1, equality);
            if (r != BOOL_TRUE) return r;
        }
        return BOOL_TRUE;
    }
    if (a->closure_env || b->closure_env) {
        // bound methods store the receiver as closure_env without a field count.
        return (a->closure_env == b->closure_env) ? BOOL_TRUE : BOOL_FALSE;
    }
    return BOOL_TRUE;
}

// 3-states comparison with depth tracking for structural equality
static Bool fn_eq_depth(Item a_item, Item b_item, int depth, EqualityContext* equality) {
    if (depth > EQ_MAX_DEPTH) return equality_depth_failure(equality);

    TypeId a_type_id = get_type_id(a_item);
    TypeId b_type_id = get_type_id(b_item);
    // S5.1.1v2/S5.1.5: errors dominate only the comparisons actually visited.
    if (a_type_id == LMD_TYPE_ERROR || b_type_id == LMD_TYPE_ERROR) {
        if (equality->mode == EQUALITY_STRICT) return BOOL_FALSE;
        equality->error = a_type_id == LMD_TYPE_ERROR ? a_item : b_item;
        return BOOL_ERROR;
    }
    if (equality->mode == EQUALITY_STRICT && a_type_id != b_type_id) return BOOL_FALSE;
    if (a_type_id == LMD_TYPE_COMPLEX || b_type_id == LMD_TYPE_COMPLEX) {
        if (a_type_id == LMD_TYPE_COMPLEX && b_type_id == LMD_TYPE_COMPLEX) {
            Complex* a = a_item.get_complex();
            Complex* b = b_item.get_complex();
            if (!a || !b || isnan(a->real) || isnan(a->imag) ||
                    isnan(b->real) || isnan(b->imag)) return BOOL_FALSE;
            return (a->real == b->real && a->imag == b->imag) ? BOOL_TRUE : BOOL_FALSE;
        }
        Item complex_item = a_type_id == LMD_TYPE_COMPLEX ? a_item : b_item;
        Item real_item = a_type_id == LMD_TYPE_COMPLEX ? b_item : a_item;
        Complex* value = complex_item.get_complex();
        if (!value || value->imag != 0.0 || isnan(value->real) ||
                isnan(value->imag) || !is_numeric_type_id(get_type_id(real_item))) {
            return BOOL_FALSE;
        }
        // Native evaluator helpers use the TLS-only RootFrame ABI.
        RootFrame roots(2);
        Rooted<Item> rooted_complex(roots, complex_item);
        Rooted<Item> rooted_real(roots, real_item);
        value = rooted_complex.get().get_complex();
        // push_d() may collect before comparing an exact decimal or wide-integer peer.
        return value ? numeric_items_equal_exact(push_d(value->real), rooted_real.get()) : BOOL_FALSE;
    }
    if (IS_NUMERIC_ID(a_type_id) && IS_NUMERIC_ID(b_type_id)) {
        if (equality->mode == EQUALITY_STRICT &&
                (a_type_id != b_type_id ||
                 (a_type_id == LMD_TYPE_NUM_SIZED &&
                  a_item.get_num_type() != b_item.get_num_type()))) {
            return BOOL_FALSE;
        }
        return numeric_items_equal_exact(a_item, b_item);
    }
    if (a_type_id != b_type_id) {
        // S5.4.1 / D9.5.5: a virtual carrier does not change the map value family.
        if ((a_type_id == LMD_TYPE_MAP && b_type_id == LMD_TYPE_VMAP) ||
                (a_type_id == LMD_TYPE_VMAP && b_type_id == LMD_TYPE_MAP)) {
            return virtual_map_eq(a_type_id == LMD_TYPE_VMAP ? a_item : b_item,
                a_type_id == LMD_TYPE_MAP ? a_item : b_item, depth, equality);
        }
        // null retains the special case type(null) == null; errors returned above
        if (a_type_id == LMD_TYPE_NULL || b_type_id == LMD_TYPE_NULL) {
            // check if either side is a type value (container pointer with type_id == LMD_TYPE_TYPE)
            Item type_item, value_item;
            if (a_type_id == LMD_TYPE_TYPE) {
                type_item = a_item; value_item = b_item;
            } else if (b_type_id == LMD_TYPE_TYPE) {
                type_item = b_item; value_item = a_item;
            } else {
                // neither side is a type value
                return BOOL_FALSE;
            }
            // compare type's inner type_id against the value's type_id
            TypeType* tt = (TypeType*)type_item.type;
            return (tt->type->type_id == get_type_id(value_item)) ? BOOL_TRUE : BOOL_FALSE;
        }
        if (is_element_family_type_id(a_type_id) &&
                is_element_family_type_id(b_type_id)) {
            TypeNominal* nominal_a = lambda_value_nominal(a_type_id,
                (const void*)(uintptr_t)a_item.item);
            TypeNominal* nominal_b = lambda_value_nominal(b_type_id,
                (const void*)(uintptr_t)b_item.item);
            if (nominal_a != nominal_b) return BOOL_FALSE;
            return element_semantic_eq(a_item, b_item, depth, equality);
        }
        // cross-type sequence comparison: range, list, and array types
        // all represent ordered sequences and can be compared element-wise
        TypeId a_tid = a_type_id;
        TypeId b_tid = b_type_id;
        bool a_is_seq = (a_tid == LMD_TYPE_ARRAY ||
                         a_tid == LMD_TYPE_ARRAY_NUM || a_tid == LMD_TYPE_VARRAY ||
                         a_tid == LMD_TYPE_RANGE);
        bool b_is_seq = (b_tid == LMD_TYPE_ARRAY ||
                         b_tid == LMD_TYPE_ARRAY_NUM || b_tid == LMD_TYPE_VARRAY ||
                         b_tid == LMD_TYPE_RANGE);
        if (a_is_seq && b_is_seq) {
            return cross_seq_eq(a_item, a_tid, b_item, b_tid, depth, equality);
        }

        // equality is total across families; incompatible concrete families are unequal.
        return BOOL_FALSE;
    }

    if (a_type_id == LMD_TYPE_NULL) {
        return BOOL_TRUE; // null == null
    }
    else if (a_type_id == LMD_TYPE_BOOL) {
        return (a_item.bool_val == b_item.bool_val) ? BOOL_TRUE : BOOL_FALSE;
    }
    else if (a_item._type_id == LMD_TYPE_DTIME) {
        DateTime dt_a = a_item.get_datetime();  DateTime dt_b = b_item.get_datetime();
        return (datetime_compare(&dt_a, &dt_b) == 0) ? BOOL_TRUE : BOOL_FALSE;
    }
    else if (a_item._type_id == LMD_TYPE_STRING || a_item._type_id == LMD_TYPE_BINARY) {
        // pointer identity fast-path (interned strings, same allocation)
        if (a_item.string_ptr == b_item.string_ptr) return BOOL_TRUE;
        const char* chars_a = a_item.get_chars();  const char* chars_b = b_item.get_chars();
        uint32_t len_a = a_item.get_len();  uint32_t len_b = b_item.get_len();
        bool result = (len_a == len_b && memcmp(chars_a, chars_b, len_a) == 0);
        return result ? BOOL_TRUE : BOOL_FALSE;
    }
    else if (a_item._type_id == LMD_TYPE_SYMBOL) {
        Symbol* sym_a = (Symbol*)a_item.symbol_ptr;
        Symbol* sym_b = (Symbol*)b_item.symbol_ptr;
        if (sym_a == sym_b) return BOOL_TRUE;
        if (!sym_a || !sym_b || symbol_has_js_identity(sym_a) ||
                symbol_has_js_identity(sym_b)) return BOOL_FALSE;
        if (sym_a->len != sym_b->len) return BOOL_FALSE;
        if (strncmp(sym_a->chars, sym_b->chars, sym_a->len) != 0) return BOOL_FALSE;
        return target_equal(symbol_lambda_namespace(sym_a),
            symbol_lambda_namespace(sym_b)) ? BOOL_TRUE : BOOL_FALSE;
    }
    else if (a_item._type_id == LMD_TYPE_RAW_POINTER) {
        // both are container/pointer types - resolve actual type_id
        TypeId a_tid = get_type_id(a_item);
        TypeId b_tid = get_type_id(b_item);

        // Internal strict state comparisons may use identity; language equality may not.
        if (equality->mode == EQUALITY_STRICT && a_item.item == b_item.item) return BOOL_TRUE;

        // S5.1.5: shared containers still compare their content recursively.

        if (a_tid == LMD_TYPE_PATH && b_tid == LMD_TYPE_PATH) {
            return path_equal(a_item.path, b_item.path) ? BOOL_TRUE : BOOL_FALSE;
        }

        // type values
        if (a_tid == LMD_TYPE_TYPE && b_tid == LMD_TYPE_TYPE) {
            // S5.5.2: normalized forms compare. The payload's tag alone made
            // every union, intersection, exclusion, occurrence and literal
            // type equal to every other (LR03-29).
            return lambda_type_repr_equal(a_item.type, b_item.type) ? BOOL_TRUE : BOOL_FALSE;
        }

        // structural equality for container types requires same resolved type
        if (a_tid != b_tid) {
            // cross-type sequence comparison (array[int] vs array[float], list vs range, etc.)
            bool a_is_seq = (a_tid == LMD_TYPE_ARRAY ||
                             a_tid == LMD_TYPE_ARRAY_NUM || a_tid == LMD_TYPE_VARRAY ||
                             a_tid == LMD_TYPE_RANGE);
            bool b_is_seq = (b_tid == LMD_TYPE_ARRAY ||
                             b_tid == LMD_TYPE_ARRAY_NUM || b_tid == LMD_TYPE_VARRAY ||
                             b_tid == LMD_TYPE_RANGE);
            if (a_is_seq && b_is_seq) {
                return cross_seq_eq(a_item, a_tid, b_item, b_tid, depth, equality);
            }
            return BOOL_FALSE;
        }

        // S5.4.2v3: nominal sameness gates structural comparison. A value
        // equals another only if BOTH carry the same nominal record, so a plain
        // map never equals a nominal one with identical fields, and two
        // different nominal types never equal each other.
        {
            TypeNominal* na = lambda_value_nominal(a_tid,
                (const void*)(uintptr_t)a_item.item);
            TypeNominal* nb = lambda_value_nominal(b_tid,
                (const void*)(uintptr_t)b_item.item);
            if (na != nb) return BOOL_FALSE;
        }
        // list structural equality
        if (a_tid == LMD_TYPE_ARRAY) {
            return list_eq(a_item.array, b_item.array, depth, equality);
        }
        if (a_tid == LMD_TYPE_VARRAY) {
            return cross_seq_eq(a_item, a_tid, b_item, b_tid, depth, equality);
        }
        // generic array (array of Items) structural equality
        if (a_tid == LMD_TYPE_ARRAY) {
            return list_eq((List*)a_item.array, (List*)b_item.array, depth, equality);
        }
        // typed array equality
        if (a_tid == LMD_TYPE_ARRAY_NUM) {
            return array_num_eq(a_item.array_num, b_item.array_num, depth, equality);
        }
        // map structural equality (order-independent)
        if (a_tid == LMD_TYPE_MAP) {
            return map_eq(a_item.map, b_item.map, depth, equality);
        }
        // element structural equality (tag + attrs + children)
        if (a_tid == LMD_TYPE_ELEMENT) {
            return element_eq(a_item.element, b_item.element, depth, equality);
        }
        if (a_tid == LMD_TYPE_VELMT) {
            return element_semantic_eq(a_item, b_item, depth, equality);
        }
        // vmap structural equality
        if (a_tid == LMD_TYPE_VMAP) {
            return virtual_map_eq(a_item, b_item, depth, equality);
        }
        // range equality (start, end, length)
        if (a_tid == LMD_TYPE_RANGE) {
            Range* ra = a_item.range;
            Range* rb = b_item.range;
            return (ra->is_char == rb->is_char && ra->start == rb->start &&
                    ra->end == rb->end && ra->length == rb->length)
                ? BOOL_TRUE : BOOL_FALSE;
        }
        // function reference equality
        if (a_tid == LMD_TYPE_FUNC) {
            return function_eq(a_item.function, b_item.function, depth, equality);
        }
        log_error("eq unsupported container type: %s", get_type_name(a_tid));
        return BOOL_ERROR;
    }
    log_error("unknown comparing type: %s", get_type_name(a_item._type_id));
    return BOOL_ERROR;
}

// Raw-pointer string equality for MIR inline fast path.
// Called when pointer identity check fails — compare content directly.
// Avoids boxing overhead and type dispatch of fn_eq.
Bool fn_str_eq_ptr(String* a, String* b) {
    if (a == b) return BOOL_TRUE;
    if (!a || !b) return BOOL_FALSE;
    if (a->len != b->len) return BOOL_FALSE;
    if (a->len == 0) return BOOL_TRUE;
    return memcmp(a->chars, b->chars, a->len) == 0 ? BOOL_TRUE : BOOL_FALSE;
}

// Raw-pointer symbol equality for MIR inline fast path.
Bool fn_sym_eq_ptr(Symbol* a, Symbol* b) {
    if (a == b) return BOOL_TRUE;
    if (!a || !b) return BOOL_FALSE;
    if (symbol_has_js_identity(a) || symbol_has_js_identity(b)) return BOOL_FALSE;
    if (a->len != b->len) return BOOL_FALSE;
    if (a->len > 0 && strncmp(a->chars, b->chars, a->len) != 0) return BOOL_FALSE;
    return target_equal(symbol_lambda_namespace(a),
        symbol_lambda_namespace(b)) ? BOOL_TRUE : BOOL_FALSE;
}

// S5.1.1v2: the language ABI is an Item, so a recursive error keeps its diagnostics.
Item fn_eq_value(Item a_item, Item b_item) {
    RootFrame roots(2);
    Rooted<Item> a(roots, a_item);
    Rooted<Item> b(roots, b_item);
    EqualityContext equality = {EQUALITY_VALUE, ItemError};
    uint64_t failure_version = virtual_failure_version;
    Bool result = fn_eq_depth(a.get(), b.get(), 0, &equality);
    if (result == BOOL_ERROR) return equality.error;
    if (virtual_failure_version != failure_version) return ItemError;
    return (Item){.item = b2it(result)};
}

// Native classification clients do not consume diagnostic payloads.
Bool fn_eq(Item a_item, Item b_item) {
    Item result = fn_eq_value(a_item, b_item);
    return get_type_id(result) == LMD_TYPE_ERROR ? BOOL_ERROR : result.bool_val;
}

Bool fn_eq_strict(Item a_item, Item b_item) {
    EqualityContext equality = {EQUALITY_STRICT, ItemError};
    Bool result = fn_eq_depth(a_item, b_item, 0, &equality);
    return result == BOOL_TRUE ? BOOL_TRUE : BOOL_FALSE;
}

bool item_deep_equal(Item a_item, Item b_item) {
    return fn_eq_strict(a_item, b_item) == BOOL_TRUE;
}

Item fn_ne_value(Item a_item, Item b_item) {
    Item result = fn_eq_value(a_item, b_item);
    return get_type_id(result) == LMD_TYPE_ERROR ? result
        : (Item){.item = b2it(!result.bool_val)};
}

Bool fn_ne(Item a_item, Item b_item) {
    Item result = fn_ne_value(a_item, b_item);
    return get_type_id(result) == LMD_TYPE_ERROR ? BOOL_ERROR : result.bool_val;
}

// S6.2.1v2 order bands, in ascending order. They were open-coded as integer
// literals at the `rank_a == N` sites below, which made inserting a band (PTH30
// put `path` between `symbol` and `string`) a renumbering exercise across two
// functions. Naming them makes an insertion local.
enum TotalOrderBand {
    ORDER_BAND_NULL = 0,
    ORDER_BAND_FALSE,
    ORDER_BAND_TRUE,
    ORDER_BAND_NUMBER,
    ORDER_BAND_DTIME,
    ORDER_BAND_SYMBOL,
    // PTH30: `path` is its own band between `symbol` and `string`, ordered
    // bytewise within the band by canonical spelling (S2.4.2v4).
    ORDER_BAND_PATH,
    ORDER_BAND_STRING,
    ORDER_BAND_BINARY,
    ORDER_BAND_SEQUENCE,
    ORDER_BAND_MAP,
    ORDER_BAND_OBJECT,
    ORDER_BAND_ELEMENT,
    ORDER_BAND_TYPE,
    ORDER_BAND_FUNC,
    ORDER_BAND_NAN,
    ORDER_BAND_ERROR,
    ORDER_BAND_OTHER,
};

static int total_type_rank(Item item) {
    TypeId tid = get_type_id(item);
    if (is_float_type_id(tid) && isnan(item.get_double())) return ORDER_BAND_NAN;
    if (tid == LMD_TYPE_DECIMAL && decimal_item_is_nan(item)) return ORDER_BAND_NAN;
    switch (tid) {
    case LMD_TYPE_NULL: return ORDER_BAND_NULL;
    case LMD_TYPE_BOOL: return item.bool_val ? ORDER_BAND_TRUE : ORDER_BAND_FALSE;
    case LMD_TYPE_INT: case LMD_TYPE_INT64: case LMD_TYPE_FLOAT:
    case LMD_TYPE_DECIMAL: case LMD_TYPE_NUM_SIZED: case LMD_TYPE_UINT64:
    case LMD_TYPE_COMPLEX:
        return ORDER_BAND_NUMBER;
    case LMD_TYPE_DTIME: return ORDER_BAND_DTIME;
    case LMD_TYPE_SYMBOL: return ORDER_BAND_SYMBOL;
    case LMD_TYPE_PATH: return ORDER_BAND_PATH;
    case LMD_TYPE_STRING: return ORDER_BAND_STRING;
    case LMD_TYPE_BINARY: return ORDER_BAND_BINARY;
    case LMD_TYPE_RANGE: case LMD_TYPE_ARRAY: case LMD_TYPE_ARRAY_NUM:
    case LMD_TYPE_VARRAY:
        return ORDER_BAND_SEQUENCE;
    case LMD_TYPE_MAP: case LMD_TYPE_VMAP:
        // S6.2.1: `object` is its own ORDER BAND between map and element. Since
        // the flip a nominal value wears a map or element tag, so the band is
        // selected by the record rather than by the tag.
        return lambda_value_nominal(tid, (const void*)(uintptr_t)item.item)
            ? ORDER_BAND_OBJECT : ORDER_BAND_MAP;
    case LMD_TYPE_ELEMENT: case LMD_TYPE_VELMT:
        return lambda_value_nominal(tid, (const void*)(uintptr_t)item.item)
            ? ORDER_BAND_OBJECT : ORDER_BAND_ELEMENT;
    case LMD_TYPE_TYPE:
        return ORDER_BAND_TYPE;
    case LMD_TYPE_FUNC:
        return ORDER_BAND_FUNC;
    case LMD_TYPE_ERROR:
        return ORDER_BAND_ERROR;
    default:
        return ORDER_BAND_OTHER;
    }
}

static int total_complex_component_cmp(double left, double right) {
    if (isnan(left) || isnan(right)) {
        if (isnan(left) && isnan(right)) {
            uint64_t left_bits, right_bits;
            __builtin_memcpy(&left_bits, &left, sizeof(left_bits));
            __builtin_memcpy(&right_bits, &right, sizeof(right_bits));
            return (left_bits > right_bits) - (left_bits < right_bits);
        }
        return isnan(left) ? 1 : -1;
    }
    return left < right ? -1 : left > right ? 1 : 0;
}

static int total_complex_cmp(Item a_item, Item b_item) {
    TypeId a_tid = get_type_id(a_item);
    TypeId b_tid = get_type_id(b_item);
    bool a_complex = a_tid == LMD_TYPE_COMPLEX;
    bool b_complex = b_tid == LMD_TYPE_COMPLEX;
    Complex* a = a_complex ? a_item.get_complex() : NULL;
    Complex* b = b_complex ? b_item.get_complex() : NULL;
    bool a_real = !a_complex || (a && a->imag == 0.0);
    bool b_real = !b_complex || (b && b->imag == 0.0);
    if (a_real && b_real) {
        RootFrame roots(2);
        Rooted<Item> rooted_a(roots, a_item);
        Rooted<Item> rooted_b(roots, b_item);
        a = a_complex ? rooted_a.get().get_complex() : NULL;
        b = b_complex ? rooted_b.get().get_complex() : NULL;
        Item ar = a_complex ? push_d(a->real) : rooted_a.get();
        Item br = b_complex ? push_d(b->real) : rooted_b.get();
        LambdaNumericComparison comparison = lambda_numeric_compare(ar, br);
        return comparison.valid && !comparison.unordered ? comparison.order : 0;
    }
    if (a_real != b_real) return a_real ? -1 : 1;
    int real_cmp = total_complex_component_cmp(a->real, b->real);
    return real_cmp ? real_cmp : total_complex_component_cmp(a->imag, b->imag);
}

static int total_byte_cmp(Item a_item, Item b_item) {
    const char* chars_a = a_item.get_chars();
    const char* chars_b = b_item.get_chars();
    uint32_t len_a = a_item.get_len();
    uint32_t len_b = b_item.get_len();
    uint32_t min_len = len_a < len_b ? len_a : len_b;
    int cmp = min_len ? memcmp(chars_a, chars_b, min_len) : 0;
    if (cmp != 0) return cmp < 0 ? -1 : 1;
    return (len_a > len_b) - (len_a < len_b);
}

static int shape_entry_name_cmp(ShapeEntry* a, ShapeEntry* b) {
    if (!a && !b) return 0;
    if (!a) return -1;
    if (!b) return 1;
    int ns_cmp = (a->ns > b->ns) - (a->ns < b->ns);
    if (ns_cmp != 0) return ns_cmp;
    const char* a_chars = a->name ? a->name->str : "";
    const char* b_chars = b->name ? b->name->str : "";
    int a_len = a->name ? (int)a->name->length : 0;
    int b_len = b->name ? (int)b->name->length : 0;
    int min_len = a_len < b_len ? a_len : b_len;
    int cmp = min_len ? memcmp(a_chars, b_chars, (size_t)min_len) : 0;
    if (cmp != 0) return cmp < 0 ? -1 : 1;
    return (a_len > b_len) - (a_len < b_len);
}

static int strview_total_cmp(StrView a, StrView b) {
    size_t min_len = a.length < b.length ? a.length : b.length;
    int cmp = min_len ? memcmp(a.str, b.str, min_len) : 0;
    if (cmp != 0) return cmp < 0 ? -1 : 1;
    return (a.length > b.length) - (a.length < b.length);
}

static ShapeEntry* map_next_sorted_field(TypeMap* type, ShapeEntry* previous) {
    ShapeEntry* best = NULL;
    FOR_EACH_MAP_FIELD(type, field) {
        if (previous && shape_entry_name_cmp(field, previous) <= 0) continue;
        if (!best || shape_entry_name_cmp(field, best) < 0) best = field;
    }
    return best;
}

static int map_data_total_cmp(TypeMap* type_a, void* data_a, TypeMap* type_b, void* data_b) {
    int64_t len_a = type_a ? type_a->length : 0;
    int64_t len_b = type_b ? type_b->length : 0;
    int len_cmp = (len_a > len_b) - (len_a < len_b);
    if (len_cmp != 0) return len_cmp;

    ShapeEntry* prev_a = NULL;
    ShapeEntry* prev_b = NULL;
    for (int64_t i = 0; i < len_a; i++) {
        ShapeEntry* field_a = map_next_sorted_field(type_a, prev_a);
        ShapeEntry* field_b = map_next_sorted_field(type_b, prev_b);
        int key_cmp = shape_entry_name_cmp(field_a, field_b);
        if (key_cmp != 0) return key_cmp;
        int val_cmp = total_cmp(_map_field_value(type_a, data_a, field_a),
                                _map_field_value(type_b, data_b, field_b));
        if (val_cmp != 0) return val_cmp;
        prev_a = field_a;
        prev_b = field_b;
    }
    return 0;
}

static int target_total_cmp(Target* a, Target* b) {
    if (target_equal(a, b)) return 0;
    if (!a) return -1;
    if (!b) return 1;
    StrBuf* a_buf = strbuf_new();
    StrBuf* b_buf = strbuf_new();
    target_to_url_string(a, a_buf);
    target_to_url_string(b, b_buf);
    size_t min_len = a_buf->length < b_buf->length ? a_buf->length : b_buf->length;
    int cmp = min_len ? memcmp(a_buf->str, b_buf->str, min_len) : 0;
    if (!cmp) cmp = (a_buf->length > b_buf->length) -
        (a_buf->length < b_buf->length);
    strbuf_free(a_buf);
    strbuf_free(b_buf);
    return cmp < 0 ? -1 : cmp > 0 ? 1 : 0;
}

static int element_attr_key_cmp(Item a, Item b) {
    Symbol* a_symbol = get_type_id(a) == LMD_TYPE_SYMBOL ? a.get_safe_symbol() : NULL;
    Symbol* b_symbol = get_type_id(b) == LMD_TYPE_SYMBOL ? b.get_safe_symbol() : NULL;
    if (symbol_has_js_identity(a_symbol) || symbol_has_js_identity(b_symbol)) {
        return a_symbol == b_symbol ? 0 : (a_symbol > b_symbol ? 1 : -1);
    }
    Target* a_ns = symbol_lambda_namespace(a_symbol);
    Target* b_ns = symbol_lambda_namespace(b_symbol);
    int ns_cmp = target_total_cmp(a_ns, b_ns);
    if (ns_cmp) return ns_cmp;
    if (!is_text_type_id(get_type_id(a)) || !is_text_type_id(get_type_id(b))) {
        return total_cmp(a, b);
    }
    uint32_t a_len = a.get_len();
    uint32_t b_len = b.get_len();
    uint32_t min_len = a_len < b_len ? a_len : b_len;
    int cmp = min_len ? memcmp(a.get_chars(), b.get_chars(), min_len) : 0;
    if (cmp) return cmp < 0 ? -1 : 1;
    return (a_len > b_len) - (a_len < b_len);
}

static bool element_attr_key_cmp_at(Item element_a, int64_t index_a,
        Item element_b, int64_t index_b, int* out_cmp) {
    RootFrame roots(4);
    Rooted<Item> a_root(roots, element_a);
    Rooted<Item> b_root(roots, element_b);
    Rooted<Item> key_a_root(roots, ItemNull);
    Rooted<Item> key_b_root(roots, ItemNull);
    Item key_a = ItemNull;
    VirtualOpStatus status_a = element_attr_key_at_for(a_root.get(), index_a, &key_a);
    key_a_root.set(key_a);
    Item key_b = ItemNull;
    VirtualOpStatus status_b = element_attr_key_at_for(b_root.get(), index_b, &key_b);
    key_b_root.set(key_b);
    if (status_a != VIRTUAL_OP_OK || status_b != VIRTUAL_OP_OK) return false;
    *out_cmp = element_attr_key_cmp(key_a_root.get(), key_b_root.get());
    return true;
}

static int64_t element_next_sorted_attr(Item element, int64_t previous) {
    int64_t count = element_attr_count_for(element);
    int64_t best = -1;
    for (int64_t candidate = 0; candidate < count; candidate++) {
        int cmp = 0;
        if (previous >= 0 &&
                (!element_attr_key_cmp_at(element, candidate, element, previous, &cmp) ||
                 cmp <= 0)) continue;
        if (best < 0 ||
                (element_attr_key_cmp_at(element, candidate, element, best, &cmp) && cmp < 0)) {
            best = candidate;
        }
    }
    return best;
}

static int element_attr_total_cmp(Item a_item, Item b_item) {
    RootFrame roots(4);
    Rooted<Item> a_root(roots, a_item);
    Rooted<Item> b_root(roots, b_item);
    Rooted<Item> value_a_root(roots, ItemNull);
    Rooted<Item> value_b_root(roots, ItemNull);
    int64_t count_a = element_attr_count_for(a_root.get());
    int64_t count_b = element_attr_count_for(b_root.get());
    if (count_a != count_b) return (count_a > count_b) - (count_a < count_b);
    int64_t previous_a = -1;
    int64_t previous_b = -1;
    for (int64_t i = 0; i < count_a; i++) {
        int64_t index_a = element_next_sorted_attr(a_root.get(), previous_a);
        int64_t index_b = element_next_sorted_attr(b_root.get(), previous_b);
        if (index_a < 0 || index_b < 0) return (index_a > index_b) - (index_a < index_b);
        int key_cmp = 0;
        if (!element_attr_key_cmp_at(a_root.get(), index_a,
                b_root.get(), index_b, &key_cmp)) {
            return (index_a > index_b) - (index_a < index_b);
        }
        if (key_cmp) return key_cmp;
        Item value_a = ItemNull;
        Item value_b = ItemNull;
        VirtualOpStatus status_a = element_attr_value_at_for(a_root.get(), index_a, &value_a);
        value_a_root.set(value_a);
        VirtualOpStatus status_b = element_attr_value_at_for(b_root.get(), index_b, &value_b);
        value_b_root.set(value_b);
        if (status_a != VIRTUAL_OP_OK || status_b != VIRTUAL_OP_OK) {
            return (status_a > status_b) - (status_a < status_b);
        }
        int value_cmp = total_cmp(value_a_root.get(), value_b_root.get());
        if (value_cmp) return value_cmp;
        previous_a = index_a;
        previous_b = index_b;
    }
    return 0;
}

static int element_semantic_total_cmp(Item a_item, Item b_item) {
    RootFrame roots(4);
    Rooted<Item> a_root(roots, a_item);
    Rooted<Item> b_root(roots, b_item);
    Rooted<Item> value_a_root(roots, ItemNull);
    Rooted<Item> value_b_root(roots, ItemNull);
    Item tag_a = ItemNull;
    VirtualOpStatus tag_status_a = element_tag_for(a_root.get(), &tag_a);
    value_a_root.set(tag_a);
    Item tag_b = ItemNull;
    VirtualOpStatus tag_status_b = element_tag_for(b_root.get(), &tag_b);
    value_b_root.set(tag_b);
    if (tag_status_a != tag_status_b) return (tag_status_a > tag_status_b) -
        (tag_status_a < tag_status_b);
    int tag_cmp = element_attr_key_cmp(value_a_root.get(), value_b_root.get());
    if (tag_cmp) return tag_cmp;
    bool namespace_failed = false;
    int namespace_cmp = element_namespace_cmp(a_root.get(), b_root.get(), &namespace_failed);
    if (namespace_cmp) return namespace_cmp;
    int attr_cmp = element_attr_total_cmp(a_root.get(), b_root.get());
    if (attr_cmp) return attr_cmp;
    int64_t count_a = get_type_id(a_root.get()) == LMD_TYPE_VELMT
        ? velmt_child_count(a_root.get().velmt) : a_root.get().element->length;
    int64_t count_b = get_type_id(b_root.get()) == LMD_TYPE_VELMT
        ? velmt_child_count(b_root.get().velmt) : b_root.get().element->length;
    int64_t min_count = count_a < count_b ? count_a : count_b;
    for (int64_t i = 0; i < min_count; i++) {
        Item child_a = get_type_id(a_root.get()) == LMD_TYPE_VELMT
            ? velmt_child_get(a_root.get().velmt, i) : a_root.get().element->items[i];
        value_a_root.set(child_a);
        Item child_b = get_type_id(b_root.get()) == LMD_TYPE_VELMT
            ? velmt_child_get(b_root.get().velmt, i) : b_root.get().element->items[i];
        value_b_root.set(child_b);
        int child_cmp = total_cmp(value_a_root.get(), value_b_root.get());
        if (child_cmp) return child_cmp;
    }
    return (count_a > count_b) - (count_a < count_b);
}

int total_cmp(Item a_item, Item b_item) {
    TypeId total_a_tid = get_type_id(a_item);
    TypeId total_b_tid = get_type_id(b_item);
    if ((total_a_tid == LMD_TYPE_COMPLEX || total_b_tid == LMD_TYPE_COMPLEX) &&
            is_numeric_type_id(total_a_tid) && is_numeric_type_id(total_b_tid)) {
        return total_complex_cmp(a_item, b_item);
    }
    int rank_a = total_type_rank(a_item);
    int rank_b = total_type_rank(b_item);
    if (rank_a != rank_b) return (rank_a > rank_b) - (rank_a < rank_b);

    TypeId a_tid = get_type_id(a_item);
    TypeId b_tid = get_type_id(b_item);
    if (rank_a == ORDER_BAND_NUMBER) {
        LambdaNumericComparison comparison = lambda_numeric_compare(a_item, b_item);
        if (comparison.valid && !comparison.unordered) return comparison.order;
        // A nan is unordered against every number, so the ORDER has to place it
        // by fiat or it is not an order at all: answering 0 made the relation
        // intransitive (1 == nan and nan == 3, yet 1 != 3), and a sort over an
        // array containing one then returned whatever its traversal happened to
        // produce. Nans sort after all numbers, as IEEE's own totalOrder does,
        // and are equivalent among themselves. Section 6's order is total; this
        // is where that is made true for poison.
        bool a_nan = fn_is_nan(a_item) == BOOL_TRUE;
        bool b_nan = fn_is_nan(b_item) == BOOL_TRUE;
        if (a_nan != b_nan) return a_nan ? 1 : -1;
        return 0;
    }
    if (a_tid == LMD_TYPE_DTIME) {
        DateTime dt_a = a_item.get_datetime();
        DateTime dt_b = b_item.get_datetime();
        return datetime_compare(&dt_a, &dt_b);
    }
    if (a_tid == LMD_TYPE_SYMBOL) {
        Symbol* sym_a = a_item.get_symbol();
        Symbol* sym_b = b_item.get_symbol();
        bool a_js_identity = symbol_has_js_identity(sym_a);
        bool b_js_identity = symbol_has_js_identity(sym_b);
        if (a_js_identity || b_js_identity) {
            if (a_js_identity != b_js_identity) return a_js_identity ? 1 : -1;
            return (sym_a > sym_b) - (sym_a < sym_b);
        }
        Target* a_ns = symbol_lambda_namespace(sym_a);
        Target* b_ns = symbol_lambda_namespace(sym_b);
        int ns_cmp = (a_ns > b_ns) - (a_ns < b_ns);
        if (ns_cmp != 0) return ns_cmp;
        return total_byte_cmp(a_item, b_item);
    }
    if (a_tid == LMD_TYPE_STRING || a_tid == LMD_TYPE_BINARY) {
        return total_byte_cmp(a_item, b_item);
    }
    if (a_tid == LMD_TYPE_PATH) {
        // PTH30: within the `path` band the order is bytewise over the
        // CANONICAL spelling (S2.4.2v4), not over the segment list, so two
        // paths that print alike order alike whatever their segment structure.
        StrBuf* sb_a = strbuf_new();
        StrBuf* sb_b = strbuf_new();
        if (a_item.path) path_to_string(a_item.path, sb_a);
        if (b_item.path) path_to_string(b_item.path, sb_b);
        uint32_t len_a = sb_a->length, len_b = sb_b->length;
        uint32_t min_len = len_a < len_b ? len_a : len_b;
        int cmp = min_len ? memcmp(sb_a->str, sb_b->str, min_len) : 0;
        strbuf_free(sb_a);  strbuf_free(sb_b);
        if (cmp != 0) return cmp < 0 ? -1 : 1;
        return (len_a > len_b) - (len_a < len_b);
    }
    if (rank_a == ORDER_BAND_SEQUENCE) {
        int64_t len_a = seq_get_length(a_item, a_tid);
        int64_t len_b = seq_get_length(b_item, b_tid);
        int64_t min_len = len_a < len_b ? len_a : len_b;
        for (int64_t i = 0; i < min_len; i++) {
            int cmp = total_cmp(seq_get_element(a_item, a_tid, i), seq_get_element(b_item, b_tid, i));
            if (cmp != 0) return cmp;
        }
        return (len_a > len_b) - (len_a < len_b);
    }
    if (rank_a == ORDER_BAND_MAP) {
        bool a_handle = a_tid == LMD_TYPE_VMAP && lambda_task_handle_is(a_item);
        bool b_handle = b_tid == LMD_TYPE_VMAP && lambda_task_handle_is(b_item);
        if (a_handle || b_handle) {
            if (a_handle != b_handle) return a_handle ? 1 : -1;
            uintptr_t a_ptr = (uintptr_t)a_item.vmap;
            uintptr_t b_ptr = (uintptr_t)b_item.vmap;
            return (a_ptr > b_ptr) - (a_ptr < b_ptr);
        }
        if (a_tid == LMD_TYPE_VMAP || b_tid == LMD_TYPE_VMAP) {
            // D3.1.1: the operand may be a map OR an element-shaped value, so
            // the attribute shape must be reached by kind, never through `.map`.
            int64_t len_a = a_tid == LMD_TYPE_VMAP ? a_item.vmap->vtable->count(a_item.vmap->data)
                                                   : lambda_attr_shape(a_tid, a_item.map)->length;
            int64_t len_b = b_tid == LMD_TYPE_VMAP ? b_item.vmap->vtable->count(b_item.vmap->data)
                                                   : lambda_attr_shape(b_tid, b_item.map)->length;
            return (len_a > len_b) - (len_a < len_b);
        }
        return map_data_total_cmp(lambda_attr_shape(a_tid, a_item.map),
                                  lambda_attr_data(a_tid, a_item.map),
                                  lambda_attr_shape(b_tid, b_item.map),
                                  lambda_attr_data(b_tid, b_item.map));
    }
    // S6.2.2v3: a nominal value is compared by its RECORD, whatever structural
    // tag it wears, so this must be keyed on the record and must come before
    // the structural arms that would otherwise claim it.
    if (lambda_value_nominal(a_tid, (const void*)(uintptr_t)a_item.item)) {
        // S6.2.2v3: nominal values order by type name, then attributes, then
        // content — the name is read from the record, which is the one place it
        // lives once nominal-ness is a descriptor property.
        TypeMap* type_a = (TypeMap*)a_item.object->type;
        TypeMap* type_b = (TypeMap*)b_item.object->type;
        StrView name_a = type_a && type_a->nominal ? type_a->nominal->type_name : StrView{};
        StrView name_b = type_b && type_b->nominal ? type_b->nominal->type_name : StrView{};
        int name_cmp = strview_total_cmp(name_a, name_b);
        if (name_cmp != 0) return name_cmp;
        int attr_cmp = map_data_total_cmp(type_a, a_item.object->data,
                                          type_b, b_item.object->data);
        if (attr_cmp != 0) return attr_cmp;
        int64_t len_a = a_item.object->length;
        int64_t len_b = b_item.object->length;
        int64_t min_len = len_a < len_b ? len_a : len_b;
        for (int64_t i = 0; i < min_len; i++) {
            int child_cmp = total_cmp(a_item.object->items[i], b_item.object->items[i]);
            if (child_cmp != 0) return child_cmp;
        }
        return (len_a > len_b) - (len_a < len_b);
    }
    if (is_element_family_type_id(a_tid) && is_element_family_type_id(b_tid)) {
        return element_semantic_total_cmp(a_item, b_item);
    }
    if (a_tid == LMD_TYPE_TYPE) {
        TypeType* at = (TypeType*)a_item.type;
        TypeType* bt = (TypeType*)b_item.type;
        TypeId aid = at && at->type ? at->type->type_id : LMD_TYPE_NULL;
        TypeId bid = bt && bt->type ? bt->type->type_id : LMD_TYPE_NULL;
        return (aid > bid) - (aid < bid);
    }
    return (a_item.item > b_item.item) - (a_item.item < b_item.item);
}

// 3-state value/ordered comparison
// Scalar 3-state ordered comparison (BOOL_TRUE/BOOL_FALSE/BOOL_ERROR).  The
// public fn_lt/fn_gt/fn_le/fn_ge wrappers keep symbolic comparisons scalar-only;
// explicit keyword operators route vector masks through vec_cmp.
static bool datetime_magnitude_comparable(DateTime* a, DateTime* b) {
    bool a_time = a->precision == DATETIME_PRECISION_TIME_ONLY;
    bool b_time = b->precision == DATETIME_PRECISION_TIME_ONLY;
    return a_time == b_time;
}

// Ordering outcome for a scalar pair. `UNORDERED` is kept distinct from `LT`
// so that `<=`/`>=` cannot be derived by negating `>`/`<`: with a NaN operand
// no ordered relation holds, and `!(a > b)` would wrongly report `a <= b`
// (Lambda_Formal_Semantics.md 6.1 — poison stays incomparable, IEEE).
typedef enum ScalarOrder {
    SCALAR_ORDER_LT,
    SCALAR_ORDER_EQ,
    SCALAR_ORDER_GT,
    SCALAR_ORDER_UNORDERED,
    SCALAR_ORDER_INVALID,
} ScalarOrder;

static ScalarOrder scalar_order(Item a_item, Item b_item) {
    TypeId a_type_id = get_type_id(a_item);
    TypeId b_type_id = get_type_id(b_item);
    if (IS_NUMERIC_ID(a_type_id) && IS_NUMERIC_ID(b_type_id)) {
        LambdaNumericComparison comparison = lambda_numeric_compare(a_item, b_item);
        if (!comparison.valid) return SCALAR_ORDER_INVALID;
        if (comparison.unordered) return SCALAR_ORDER_UNORDERED;
        return comparison.order < 0 ? SCALAR_ORDER_LT :
            comparison.order > 0 ? SCALAR_ORDER_GT : SCALAR_ORDER_EQ;
    }
    if (a_type_id != b_type_id) {
        // Type mismatch error for ordered comparisons
        return SCALAR_ORDER_INVALID;
    }

    if (a_type_id == LMD_TYPE_NULL) {
        return SCALAR_ORDER_INVALID;  // public wrappers absorb null before scalar comparison
    }
    else if (a_type_id == LMD_TYPE_BOOL) {
        return SCALAR_ORDER_INVALID;  // bool does not support <, >, <=, >=
    }
    else if (a_type_id == LMD_TYPE_DTIME) {
        DateTime dt_a = a_item.get_datetime();  DateTime dt_b = b_item.get_datetime();
        if (!datetime_magnitude_comparable(&dt_a, &dt_b)) return SCALAR_ORDER_INVALID;
        int cmp = datetime_compare(&dt_a, &dt_b);
        return cmp < 0 ? SCALAR_ORDER_LT : cmp > 0 ? SCALAR_ORDER_GT : SCALAR_ORDER_EQ;
    }
    else if (a_type_id == LMD_TYPE_STRING) {
        const char* chars_a = a_item.get_chars();  const char* chars_b = b_item.get_chars();
        uint32_t len_a = a_item.get_len();  uint32_t len_b = b_item.get_len();
        uint32_t min_len = len_a < len_b ? len_a : len_b;
        int cmp = min_len ? memcmp(chars_a, chars_b, min_len) : 0;
        // strings/binaries are length-prefixed; embedded NUL bytes participate in ordering.
        if (cmp != 0) return cmp < 0 ? SCALAR_ORDER_LT : SCALAR_ORDER_GT;
        return len_a < len_b ? SCALAR_ORDER_LT :
            len_a > len_b ? SCALAR_ORDER_GT : SCALAR_ORDER_EQ;
    }
    log_error("unknown comparing type: %s", get_type_name(a_type_id));
    return SCALAR_ORDER_INVALID;
}

// The four ordered relations all read the same ordering; an unordered pair
// satisfies none of them, and an invalid pair errors.
static inline Bool scalar_order_holds(ScalarOrder order, bool lt, bool eq, bool gt) {
    switch (order) {
    case SCALAR_ORDER_LT: return lt ? BOOL_TRUE : BOOL_FALSE;
    case SCALAR_ORDER_EQ: return eq ? BOOL_TRUE : BOOL_FALSE;
    case SCALAR_ORDER_GT: return gt ? BOOL_TRUE : BOOL_FALSE;
    case SCALAR_ORDER_UNORDERED: return BOOL_FALSE;
    default: return BOOL_ERROR;
    }
}

Bool fn_lt_scalar(Item a_item, Item b_item) {
    return scalar_order_holds(scalar_order(a_item, b_item), true, false, false);
}

Bool fn_gt_scalar(Item a_item, Item b_item) {
    return scalar_order_holds(scalar_order(a_item, b_item), false, false, true);
}

Bool fn_le_scalar(Item a_item, Item b_item) {
    return scalar_order_holds(scalar_order(a_item, b_item), true, true, false);
}

Bool fn_ge_scalar(Item a_item, Item b_item) {
    return scalar_order_holds(scalar_order(a_item, b_item), false, true, true);
}

Item fn_lt(Item a_item, Item b_item) {
    GUARD_ERROR2(a_item, b_item);
    if (get_type_id(a_item) == LMD_TYPE_NULL || get_type_id(b_item) == LMD_TYPE_NULL)
        return ItemNull;
    Bool r = fn_lt_scalar(a_item, b_item);
    return (r == BOOL_ERROR) ? ItemError : (Item){ .item = b2it(r) };
}

Item fn_gt(Item a_item, Item b_item) {
    GUARD_ERROR2(a_item, b_item);
    if (get_type_id(a_item) == LMD_TYPE_NULL || get_type_id(b_item) == LMD_TYPE_NULL)
        return ItemNull;
    Bool r = fn_gt_scalar(a_item, b_item);
    return (r == BOOL_ERROR) ? ItemError : (Item){ .item = b2it(r) };
}

Item fn_le(Item a_item, Item b_item) {
    GUARD_ERROR2(a_item, b_item);
    if (get_type_id(a_item) == LMD_TYPE_NULL || get_type_id(b_item) == LMD_TYPE_NULL)
        return ItemNull;
    Bool r = fn_le_scalar(a_item, b_item);
    return (r == BOOL_ERROR) ? ItemError : (Item){ .item = b2it(r) };
}

Item fn_ge(Item a_item, Item b_item) {
    GUARD_ERROR2(a_item, b_item);
    if (get_type_id(a_item) == LMD_TYPE_NULL || get_type_id(b_item) == LMD_TYPE_NULL)
        return ItemNull;
    Bool r = fn_ge_scalar(a_item, b_item);
    return (r == BOOL_ERROR) ? ItemError : (Item){ .item = b2it(r) };
}

Item fn_not_value(Item item) {
    GUARD_ERROR1(item);
    return (Item){.item = b2it(is_truthy(item) == BOOL_FALSE)};
}


// S3.4: callers own lazy evaluation; a selected operand is returned unchanged.
Item fn_and(Item a_item, Item b_item) {
    GUARD_ERROR1(a_item);
    return is_truthy(a_item) == BOOL_FALSE ? a_item : b_item;
}

Item fn_or(Item a_item, Item b_item) {
    GUARD_ERROR1(a_item);
    return is_truthy(a_item) == BOOL_TRUE ? a_item : b_item;
}

// helper: get field value from a map/element's packed data by shape entry
static Item _map_field_value(TypeMap* map_type, void* data, ShapeEntry* field) {
    (void)map_type;
    if (!data || !field || !field->type) return ItemNull;
    if (!field->name) {
        // Spread attributes occupy unnamed slots containing a raw Map pointer;
        // reading that slot as its inferred ANY type corrupts equality and ordering.
        Map* nested_map = map_shape_field_to_map(data, field);
        return nested_map ? (Item){.map = nested_map} : ItemNull;
    }
    // packed map slots must use the canonical reader so query/equality handle
    // every scalar field type the same way as MapReader and serializers.
    return map_shape_field_to_item(data, field);
}

// S8.2.4v3: a null value never matches, even under `T | null`, so a query's
// absence is always the run of none rather than a run holding null.
// A zero type_val is the wildcard key of `.*`/`.**` (S8.2.5): every value is
// an item, so no type test runs.
static void query_push_match(Array* result, Item val, Item type_val) {
    if (val.item && get_type_id(val) != LMD_TYPE_NULL &&
            (!type_val.item || fn_is(val, type_val) == BOOL_TRUE)) {
        array_push_verbatim(result, val);
    }
}

static void query_collect(Item data, Item type_val, bool self_inclusive, Array* result, int depth);

// D9.5.5: a host-backed carrier (VArray, Velmt, VMap) keeps its content behind
// a vtable, out of reach of the layout arms below. `for (x in e)` walks it
// through the iteration helpers -- attribute values then children, a map's
// values, an array's items -- and a type query walks what `for` walks
// (S8.2.4v3): one level for `e[T]`, every level for `e?T`.
static bool query_walks_virtual(TypeId type_id) {
    return type_id == LMD_TYPE_VARRAY || type_id == LMD_TYPE_VELMT ||
        type_id == LMD_TYPE_VMAP;
}

static void query_walk_virtual(Item data, Item type_val, bool recursive,
        Array* result, int depth) {
    // a host value read through the vtable may be materialized fresh, so it is
    // rooted while the walk below it allocates
    RootFrame roots(2);
    Rooted<Item> source(roots, data);
    Rooted<Item> current(roots, ItemNull);
    SymbolKeyList* keys = get_type_id(data) == LMD_TYPE_VARRAY ? NULL : item_keys(data);
    int64_t count = iter_len(source.get(), keys, 0);
    for (int64_t i = 0; i < count; i++) {
        current.set(iter_val_at(source.get(), keys, i, 0));
        if (recursive) query_collect(current.get(), type_val, true, result, depth + 1);
        else query_push_match(result, current.get(), type_val);
    }
    if (keys) symbol_key_list_free(keys);
}

// recursive helper: collect all items matching type_val into result array
static void query_collect(Item data, Item type_val, bool self_inclusive, Array* result, int depth) {
    if (depth > 1000) return;  // prevent infinite recursion
    if (!data.item) return;

    TypeId type_id = get_type_id(data);
    // S8.2.4v3: a list is a sequence, not a node. The query steps through it
    // set-at-a-time, applying itself to each item as it would to the list, so
    // `(d1, d2)?T` searches each item's descendants and `.?T` also tests the
    // items -- XPath's `$seq//T`. Items nested in one another are not
    // deduplicated: values have no identity to deduplicate by (SI13).
    if (type_id == LMD_TYPE_ARRAY && data.array->is_spreadable) {
        Array* list = data.array;
        for (int64_t i = 0; i < list->length; i++) {
            query_collect(array_item_read(list, i), type_val, self_inclusive, result, depth + 1);
        }
        return;
    }

    // check if this item matches the type (only at root level when self-inclusive)
    if (self_inclusive) query_push_match(result, data, type_val);

    // recurse into attributes and children (both ? and .? do this)
    if (type_id == LMD_TYPE_ELEMENT) {
        Element* elmt = data.element;
        // recurse into attributes
        TypeElmt* elmt_type = (TypeElmt*)elmt->type;
        FOR_EACH_MAP_FIELD(elmt_type, field) {
            if (field->name) {
                Item val = _map_field_value((TypeMap*)elmt_type, elmt->data, field);
                // always recurse with self_inclusive=true so descendants are fully searched
                if (val.item) query_collect(val, type_val, true, result, depth + 1);
            }
        }
        // recurse into content items
        for (int64_t i = 0; i < elmt->length; i++) {
            query_collect(elmt->items[i], type_val, true, result, depth + 1);
        }
    } else if (type_id == LMD_TYPE_MAP) {
        Map* map = data.map;
        TypeMap* map_type = (TypeMap*)map->type;
        FOR_EACH_MAP_FIELD(map_type, field) {
            if (field->name) {
                Item val = _map_field_value(map_type, map->data, field);
                if (val.item) query_collect(val, type_val, true, result, depth + 1);
            }
        }
    } else if (type_id == LMD_TYPE_ARRAY) {
        // a list was stepped through above; an array is a container of its items
        Array* arr = (Array*)data.array;
        for (int64_t i = 0; i < arr->length; i++) {
            query_collect(array_item_read(arr, i), type_val, true, result, depth + 1);
        }
    } else if (type_id == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* arr = data.array_num;
        for (int64_t i = 0; i < arr->length; i++) {
            Item val = array_num_get(arr, i);
            query_collect(val, type_val, true, result, depth + 1);
        }
    } else if (type_id == LMD_TYPE_RANGE) {
        // S8.2.4v3: `e?T` is `e[T]` applied recursively, and `e[T]` walks a
        // range's values, so `(1 to 3)?int` finds them too (it found none)
        for (int64_t i = 0; i < data.range->length; i++) {
            query_push_match(result, item_at(data, i), type_val);
        }
    } else if (query_walks_virtual(type_id)) {
        query_walk_virtual(data, type_val, true, result, depth);
    }
}

// S8.2.4v3: a type key answers as XPath does -- `e?T` extends `e[1]` the way
// a name extends a position -- so its result is the run `T*` a subscript
// yields: `null` for no match, the match itself for one, and a list for more
// (S2.5.5v2). It is a value, never an item-position producer, so `[e?T, 9]`
// with no match is `[null, 9]`, exactly like `[e[-1], 9]`.
// A query step on a path keeps its type for as long as the path's pool lives.
// A type value is pool-owned except the simple wrappers the runtime builds on
// the GC heap (`type(x)`, contract values); those are copied into the pool, and
// `type(x)` keeps its payload inline in the same block, so that is copied too.
static uint64_t pin_query_type(Item type_val) {
    Type* type = type_val.type;
    if (!type || type->kind != TYPE_KIND_SIMPLE) return type_val.item;
    TypeType* source = (TypeType*)type;
    TypeType* pinned = (TypeType*)alloc_type(context->pool, LMD_TYPE_TYPE, sizeof(TypeType));
    if (!pinned) return 0;
    memcpy(pinned, source, sizeof(TypeType));
    Type* inline_payload = (Type*)((uint8_t*)source + sizeof(TypeType));
    if (source->type == inline_payload) {
        Type* copy = (Type*)alloc_type(context->pool, inline_payload->type_id, sizeof(Type));
        if (!copy) return 0;
        memcpy(copy, inline_payload, sizeof(Type));
        pinned->type = copy;
    }
    return (uint64_t)(uintptr_t)pinned;
}

// Printer for a path's query step (registered with the path layer): the type's
// canonical spelling, which path equality and hashing compare.
extern "C" void lambda_path_type_printer(uint64_t type_item, void* strbuf) {
    Item value = {.item = type_item};
    Type* contract = runtime_boundary_unwrap_type(value.type);
    if (contract && contract != &TYPE_ELMT && contract->type_id == LMD_TYPE_ELEMENT) {
        const TypeElmt* tag = (const TypeElmt*)contract;
        // Tag-only queries have the tag in their path identity, including file.
        if (tag->name.length && !tag->ns && !tag->shape && !tag->content_list) {
            StrBuf* out = (StrBuf*)strbuf;
            strbuf_append_char(out, '<');
            strbuf_append_str_n(out, tag->name.str, tag->name.length);
            strbuf_append_char(out, '>');
            return;
        }
    }
    print_item((StrBuf*)strbuf, value);
}

struct ProviderNode {
    Path* path;
    Path* children;
    bool directory;
    bool loaded;
    Item document;
};
extern const VelmtVtable provider_node_vtable;
static ProviderNode* provider_node_data(Item item) {
    return get_type_id(item) == LMD_TYPE_VELMT && item.velmt->vtable == &provider_node_vtable
        ? (ProviderNode*)item.velmt->data : nullptr;
}
static Item provider_step(ProviderNode* node, Item type, bool inclusive, LPathSegmentType step);

Item fn_query(Item data, Item type_val, int direct) {
    TypeId type_tid = get_type_id(type_val);
    if (type_tid != LMD_TYPE_TYPE) {
        log_error("query: 2nd argument must be a type, got: %s", get_type_name(type_tid));
        return ItemNull;
    }
    // S2.4.7: on a path the query is a path step, a reference until `#`
    if (get_type_id(data) == LMD_TYPE_PATH) {
        uint64_t pinned = pin_query_type(type_val);
        Path* step = pinned ? path_query(context->pool, data.path, pinned, direct != 0) : NULL;
        return step ? (Item){.item = (uint64_t)(uintptr_t)step} : ItemError;
    }
    if (ProviderNode* node = provider_node_data(data)) {
        RootFrame roots(2);
        Rooted<Item> source(roots, data);
        Rooted<Item> type(roots, type_val);
        return provider_step(node, type.get(), direct != 0, LPATH_SEG_QUERY);
    }
    // use array (not list) to avoid automatic string merging. The walk can
    // allocate -- a virtual carrier's keys and values, a boxed field -- so the
    // accumulator and both operands are rooted (rule 15: precise roots only)
    RootFrame roots(3);
    Rooted<Item> source(roots, data);
    Rooted<Item> type_root(roots, type_val);
    Rooted<Array*> result(roots, array_plain());
    // direct=1 means .? (self-inclusive), direct=0 means ? (not self-inclusive)
    uint64_t failure_version = virtual_failure_version;
    query_collect(source.get(), type_root.get(), direct != 0, result.get(), 0);
    if (virtual_failure_version != failure_version) return err2it_or_error(context ? context->last_error : nullptr);
    return list_collapse_value({.array = result.get()});
}

// child-level query: collect direct attributes + children matching type_val (one level only)
static void child_query_collect(Item data, Item type_val, Array* result) {
    if (!data.item) return;

    TypeId type_id = get_type_id(data);
    if (type_id == LMD_TYPE_ELEMENT) {
        Element* elmt = data.element;
        // check attribute values
        TypeElmt* elmt_type = (TypeElmt*)elmt->type;
        FOR_EACH_MAP_FIELD(elmt_type, field) {
            if (field->name) {
                query_push_match(result,
                    _map_field_value((TypeMap*)elmt_type, elmt->data, field), type_val);
            }
        }
        // check direct children
        for (int64_t i = 0; i < elmt->length; i++) {
            query_push_match(result, elmt->items[i], type_val);
        }
    } else if (type_id == LMD_TYPE_MAP) {
        Map* map = data.map;
        TypeMap* map_type = (TypeMap*)map->type;
        FOR_EACH_MAP_FIELD(map_type, field) {
            if (field->name) {
                query_push_match(result, _map_field_value(map_type, map->data, field), type_val);
            }
        }
    } else if (type_id == LMD_TYPE_ARRAY) {
        // runtime lists and arrays share LMD_TYPE_ARRAY. S8.2.4v3: a list is
        // stepped set-at-a-time, as an XPath sequence is -- each item takes the
        // child step, so `(b1, b2)[div]` is the divs of both bodies and a scalar
        // item, which has no content, contributes nothing: `(1, "a", 2)[int]`
        // is null while the array `[1, "a", 2][int]` is (1, 2).
        Array* arr = (Array*)data.array;
        for (int64_t i = 0; i < arr->length; i++) {
            Item child = array_item_read(arr, i);
            if (arr->is_spreadable) child_query_collect(child, type_val, result);
            else query_push_match(result, child, type_val);
        }
    } else if (type_id == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* arr = data.array_num;
        for (int64_t i = 0; i < arr->length; i++) {
            query_push_match(result, array_num_get(arr, i), type_val);
        }
    } else if (type_id == LMD_TYPE_RANGE) {
        // a range is the sequence of its values, so `(1 to 3)[int]` filters them
        for (int64_t i = 0; i < data.range->length; i++) {
            query_push_match(result, item_at(data, i), type_val);
        }
    } else if (query_walks_virtual(type_id)) {
        query_walk_virtual(data, type_val, false, result, 0);
    }
}

// child-level query: expr[T] where T is a type
Item fn_child_query(Item data, Item type_val) {
    // rooted as in fn_query: the walk can allocate before the last push
    RootFrame roots(3);
    Rooted<Item> source(roots, data);
    Rooted<Item> type_root(roots, type_val);
    Rooted<Array*> result(roots, array_plain());
    uint64_t failure_version = virtual_failure_version;
    child_query_collect(source.get(), type_root.get(), result.get());
    if (virtual_failure_version != failure_version) return err2it_or_error(context ? context->last_error : nullptr);
    return list_collapse_value({.array = result.get()});   // the run a subscript yields (S8.2.4v3)
}

// S8.2.5: `e.*` is the run of e's items in walk order -- `e[any]` -- and
// `e.**` its closure, zero or more `.*` steps in document order -- `e.?any`.
// Both reuse the type-key walks with the wildcard key, so a list is stepped
// set-at-a-time and text, a scalar to the walk, has no items.
extern "C" Item fn_step_items(Item data) {
    // S2.4.2v5: on a path the wildcard is a path operation, a reference until `#`
    if (get_type_id(data) == LMD_TYPE_PATH) {
        Path* step = path_wildcard(context->pool, data.path);
        return step ? (Item){.item = (uint64_t)(uintptr_t)step} : ItemError;
    }
    if (ProviderNode* node = provider_node_data(data)) {
        RootFrame roots(1);
        Rooted<Item> source(roots, data);
        return provider_step(node, ItemNull, false, LPATH_SEG_WILDCARD);
    }
    RootFrame roots(2);
    Rooted<Item> source(roots, data);
    Rooted<Array*> result(roots, array_plain());
    uint64_t failure_version = virtual_failure_version;
    child_query_collect(source.get(), (Item){.item = 0}, result.get());
    if (virtual_failure_version != failure_version) return err2it_or_error(context ? context->last_error : nullptr);
    return list_collapse_value({.array = result.get()});
}

extern "C" Item fn_step_closure(Item data) {
    if (get_type_id(data) == LMD_TYPE_PATH) {
        Path* step = path_wildcard_recursive(context->pool, data.path);
        return step ? (Item){.item = (uint64_t)(uintptr_t)step} : ItemError;
    }
    if (ProviderNode* node = provider_node_data(data)) {
        RootFrame roots(1);
        Rooted<Item> source(roots, data);
        return provider_step(node, ItemNull, false, LPATH_SEG_WILDCARD_REC);
    }
    RootFrame roots(2);
    Rooted<Item> source(roots, data);
    Rooted<Array*> result(roots, array_plain());
    uint64_t failure_version = virtual_failure_version;
    query_collect(source.get(), (Item){.item = 0}, true, result.get(), 0);
    if (virtual_failure_version != failure_version) return err2it_or_error(context ? context->last_error : nullptr);
    return list_collapse_value({.array = result.get()});
}

// S10.4.1/S10.5.2 without a traversal context: a path selects its parent or
// root, any other value is its own root and has no parent, and a run is
// stepped set-at-a-time (S8.2.6). The `~` occurrence relation is lowered by
// each tier before this fallback.
extern "C" Item fn_navigate_value(Item object, int root) {
    TypeId type_id = get_type_id(object);
    if (type_id == LMD_TYPE_PATH) {
        Path* path = (Path*)(uintptr_t)object.item;
        Path* result = root ? path_select_root(context->pool, path)
                            : path_select_parent(context->pool, path);
        return result ? (Item){.item = (uint64_t)(uintptr_t)result} : ItemNull;
    }
    if (ProviderNode* node = provider_node_data(object)) {
        Path* location = root ? path_select_root(context->pool, node->path)
            : path_select_parent(context->pool, node->path);
        return location ? fn_force({.path = location}) : ItemNull;
    }
    if (!item_is_list(object)) return root ? object : ItemNull;
    RootFrame roots(3);
    Rooted<Item> source(roots, object);
    Rooted<Item> stepped(roots, ItemNull);
    Rooted<Array*> result(roots, array_plain());
    int64_t count = fn_len(source.get());
    for (int64_t i = 0; i < count; i++) {
        stepped.set(fn_navigate_value(item_at(source.get(), i), root));
        if (get_type_id(stepped.get()) != LMD_TYPE_NULL) {
            array_push_verbatim(result.get(), stepped.get());
        }
    }
    return list_collapse_value({.array = result.get()});
}

// S8.2.6: a run is stepped set-at-a-time by a name key. Each item takes the
// step as if it stood alone; results splice, null results drop, and the run
// collapses (S2.5.5v2). Steps never deduplicate (SI13).
static Item run_step_member(Item run, Item key) {
    RootFrame roots(4);
    Rooted<Item> source(roots, run);
    Rooted<Item> name(roots, key);
    Rooted<Item> stepped(roots, ItemNull);
    Rooted<Array*> result(roots, array_plain());
    int64_t count = fn_len(source.get());
    for (int64_t i = 0; i < count; i++) {
        stepped.set(fn_member(item_at(source.get(), i), name.get()));
        if (get_type_id(stepped.get()) == LMD_TYPE_NULL) continue;
        if (item_is_list(stepped.get())) {
            int64_t n = fn_len(stepped.get());
            for (int64_t j = 0; j < n; j++) {
                array_push_verbatim(result.get(), item_at(stepped.get(), j));
            }
        } else {
            array_push_verbatim(result.get(), stepped.get());
        }
    }
    return list_collapse_value({.array = result.get()});
}

static int64_t array_num_find_equal(ArrayNum* array, Item needle, bool reverse) {
    if (!array) return -1;
    RootFrame roots(2);
    Rooted<ArrayNum*> rooted_array(roots, array);
    Rooted<Item> rooted_needle(roots, needle);
    int64_t index = reverse ? array->length - 1 : 0;
    int64_t limit = reverse ? -1 : array->length;
    int64_t step = reverse ? -1 : 1;
    for (; index != limit; index += step) {
        // Compact arrays can contain sized and ordinary numeric lanes. Compare
        // boxed lane values through the language equality relation so an
        // arithmetic-derived `integer` is never truncated through binary64.
        Item value = array_num_get(rooted_array.get(), index);
        if (fn_eq(value, rooted_needle.get()) == BOOL_TRUE) return index;
    }
    return -1;
}

Bool fn_in(Item a_item, Item b_item) {
    // Formal semantics 7.6: the membership operators are value computations, so
    // an error operand propagates. `in` searches ONE level, so an error nested
    // deeper is invisible to it -- answering `false` would read as "this data is
    // error-free" when it may not be, which is worse than no answer. (An error
    // cannot be found by search anyway: `in` matches by equality and
    // `error == error` is false by 5.1, so the participating reading would have
    // answered a confident false in every case.) Asking whether data contains an
    // error anywhere needs a deep check, not this operator.
    if (get_type_id(a_item) == LMD_TYPE_ERROR ||
            get_type_id(b_item) == LMD_TYPE_ERROR) {
        return BOOL_ERROR;
    }
    if (get_type_id(b_item) == LMD_TYPE_MAP && get_type_id(a_item) == LMD_TYPE_STRING) {
        String* name = a_item.get_string();
        if (!utf8_key_is_canonical(name->chars, name->len)) {
            name = heap_create_name(name->chars, name->len);
            if (!name) return BOOL_ERROR;
            a_item.item = s2it(name);
        }
    }
    if (b_item._type_id) { // b is scalar
        if (is_text_type_id((TypeId)b_item._type_id)) {
            // S2.5.8/S8.1.1: `in` tests what `for … in` walks, so a string or
            // symbol is tested by code point -- `"a" in "cat"` is true and
            // `"at" in "cat"` is false. The substring test is `contains`.
            // Only a one-code-point text can equal one of those items.
            if (!is_text_type_id(get_type_id(a_item)) || fn_len(a_item) != 1) return BOOL_FALSE;
            RootFrame roots(2);
            Rooted<Item> rooted_needle(roots, a_item);
            Rooted<Item> rooted_text(roots, b_item);
            int64_t count = fn_len(rooted_text.get());
            for (int64_t i = 0; i < count; i++) {
                if (fn_eq(rooted_needle.get(), item_at(rooted_text.get(), i)) == BOOL_TRUE) {
                    return BOOL_TRUE;
                }
            }
            return BOOL_FALSE;
        }
        if (b_item._type_id == LMD_TYPE_BINARY) {
            Binary* bin = b_item.get_safe_binary();
            if (!bin) return BOOL_FALSE;
            const uint8_t* bytes = binary_data(bin);
            // Membership follows Lambda numeric equality so 173, 173u8, and
            // 173.0 all match the same byte without silently narrowing 256.
            for (uint32_t i = 0; i < binary_length(bin); i++) {
                Item byte = {.item = u8_to_item(bytes[i])};
                if (fn_eq(a_item, byte) == BOOL_TRUE) return BOOL_TRUE;
            }
            return BOOL_FALSE;
        }
    }
    else { // b is container
        TypeId b_type = b_item.container->type_id;
        if (b_type == LMD_TYPE_ARRAY) {
            List *list = b_item.array;
            for (int i = 0; i < list->length; i++) {
                if (fn_eq(array_item_read(list, i), a_item) == BOOL_TRUE) {
                    return true;
                }
            }
            return false;
        }
        else if (b_type == LMD_TYPE_RANGE) {
            return range_contains_item(b_item.range, a_item);
        }
        else if (b_type == LMD_TYPE_ARRAY) {
            Array *arr = b_item.array;
            for (int i = 0; i < arr->length; i++) {
                if (fn_eq(arr->items[i], a_item) == BOOL_TRUE) {
                    return true;
                }
            }
            return false;
        }
        else if (b_type == LMD_TYPE_ARRAY_NUM) {
            return array_num_find_equal(b_item.array_num, a_item, false) >= 0;
        }
        else if (b_type == LMD_TYPE_MAP) {
            // value membership: check if a matches any field value.
            // D3.1.1: an object keeps its shape and buffer at Element's
            // offsets, so both must be reached by kind, never through `.map`.
            TypeMap* map_type = lambda_attr_shape(b_type, b_item.map);
            void* map_data = lambda_attr_data(b_type, b_item.map);
            if (map_type) {
                FOR_EACH_MAP_FIELD(map_type, field) {
                    Item val = _map_field_value(map_type, map_data, field);
                    if (fn_eq(val, a_item) == BOOL_TRUE) {
                        return true;
                    }
                }
            }
            // S8.1.1/S8.1.2v2: whatever `for…in` walks, `in` tests. An object
            // walks attribute values THEN content, so membership must reach the
            // content too — checking fields alone made `"click" in btn` false
            // for a child the loop plainly yields.
            List* content = lambda_content_list(b_type, b_item.object);
            if (content) {
                for (int64_t i = 0; i < content->length; i++) {
                    if (fn_eq(content->items[i], a_item) == BOOL_TRUE) return true;
                }
            }
            return false;
        }
        else if (b_type == LMD_TYPE_VMAP) {
            // value membership: iterate all values and compare
            VMap* vm = b_item.vmap;
            int64_t count = vm->vtable->count(vm->data);
            for (int64_t i = 0; i < count; i++) {
                Item val = vm->vtable->value_at(vm->data, i);
                if (fn_eq(val, a_item) == BOOL_TRUE) {
                    return true;
                }
            }
            return false;
        }
        else if (b_type == LMD_TYPE_ELEMENT) {
            Element* elmt = b_item.element;
            TypeElmt* elmt_type = (TypeElmt*)elmt->type;
            // check attribute values
            if (elmt_type) {
                FOR_EACH_MAP_FIELD(elmt_type, field) {
                    Item val = _map_field_value((TypeMap*)elmt_type, elmt->data, field);
                    if (fn_eq(val, a_item) == BOOL_TRUE) {
                        return true;
                    }
                }
            }
            // check children (value membership)
            for (int64_t i = 0; i < elmt->length; i++) {
                if (fn_eq(elmt->items[i], a_item) == BOOL_TRUE) {
                    return true;
                }
            }
            return false;
        }
        else {
            log_debug("invalid type %d", b_type);
        }
    }
    return false;
}

static bool shape_has_named_key(TypeMap* map_type, Item key_item) {
    TypeId key_type = get_type_id(key_item);
    if (!is_text_type_id(key_type)) return false;
    const char* key = key_item.get_chars();
    uint32_t key_len = key_item.get_len();
    if (!key) return false;

    Target* ns = key_type == LMD_TYPE_SYMBOL ? symbol_lambda_namespace(key_item.get_safe_symbol()) : NULL;
    ShapeEntry* hit = typemap_hash_lookup(map_type, key, (int)key_len);
    if (hit && target_equal(hit->ns, ns) && hit->name && hit->name->length == key_len &&
        memcmp(hit->name->str, key, key_len) == 0) {
        return true;
    }

    FOR_EACH_MAP_FIELD(map_type, field) {
        if (target_equal(field->ns, ns) && field->name && field->name->length == key_len &&
            memcmp(field->name->str, key, key_len) == 0) {
            return true;
        }
    }
    return false;
}

Bool fn_at(Item a_item, Item b_item) {
    // Formal semantics 7.6: the membership operators are value computations, so
    // an error operand propagates. `in` searches ONE level, so an error nested
    // deeper is invisible to it -- answering `false` would read as "this data is
    // error-free" when it may not be, which is worse than no answer. (An error
    // cannot be found by search anyway: `in` matches by equality and
    // `error == error` is false by 5.1, so the participating reading would have
    // answered a confident false in every case.) Asking whether data contains an
    // error anywhere needs a deep check, not this operator.
    if (get_type_id(a_item) == LMD_TYPE_ERROR ||
            get_type_id(b_item) == LMD_TYPE_ERROR) {
        return BOOL_ERROR;
    }
    TypeId b_type = get_type_id(b_item);
    if (b_type == LMD_TYPE_ARRAY || b_type == LMD_TYPE_ARRAY_NUM ||
        b_type == LMD_TYPE_RANGE) {
        // Formal semantics 8.0.1: `at` tests NAME presence, and a name is a
        // symbol key only -- an integer key is a key but not a name. Arrays key
        // their items by index, so they have no names and `1 at xs` is false.
        // This is what makes `at` worth having: it is the only way to range
        // over just the *named* members, which is meaningful on an element,
        // where `for (k at e)` gives the attributes without the children.
        // Admitting indices here would delete that capability. Iteration always
        // agreed (`for (k at xs)` yields nothing); membership was the outlier.
        // Positions are the `of` axis: an index bound is `i of xs` (S8.1.1v2).
        return BOOL_FALSE;
    }
    if (b_type == LMD_TYPE_MAP) {
        // D3.1.1: an object keeps its shape at Element's offset, not Map's.
        return shape_has_named_key(lambda_attr_shape(b_type, b_item.map), a_item)
            ? BOOL_TRUE : BOOL_FALSE;
    }
    if (b_type == LMD_TYPE_ELEMENT) {
        return shape_has_named_key((TypeMap*)b_item.element->type, a_item) ? BOOL_TRUE : BOOL_FALSE;
    }
    if (b_type == LMD_TYPE_VMAP) {
        // S8.2.2v6: `at` ranges over names only, so a VMap's IntKey entries are
        // the `of` axis (fn_of) -- this arm used to admit any key by equality.
        // A name is matched by contents whether spelled as a string or a symbol.
        if (!is_text_type_id(get_type_id(a_item))) return BOOL_FALSE;
        VMap* vm = b_item.vmap;
        if (!vm || !vm->vtable) return BOOL_FALSE;
        int64_t count = vm->vtable->count(vm->data);
        for (int64_t i = 0; i < count; i++) {
            Item key = vm->vtable->key_at(vm->data, i);
            if (is_text_type_id(get_type_id(key)) && key.get_len() == a_item.get_len() &&
                    memcmp(key.get_chars(), a_item.get_chars(), key.get_len()) == 0) {
                return BOOL_TRUE;
            }
        }
    }
    return BOOL_FALSE;
}

// S8.1.1v2: `i of c` -- position membership, the IntKey class. The left
// operand normalizes exactly as a subscript does (S8.2.1v4), so `1.0 of a`
// holds and `-1 of a`, `"1" of a` and `0 of {a: 1}` do not.
Bool fn_of(Item a_item, Item b_item) {
    // an error operand propagates, as for `in` and `at` (S7.6)
    if (get_type_id(a_item) == LMD_TYPE_ERROR ||
            get_type_id(b_item) == LMD_TYPE_ERROR) {
        return BOOL_ERROR;
    }
    int64_t int_key = -1;
    if (!lambda_item_to_int64_exact(a_item, &int_key)) return BOOL_FALSE;
    TypeId b_type = get_type_id(b_item);
    if (b_type == LMD_TYPE_VMAP) {
        // a VMap's IntKeys are map keys, not positions, so they may be negative
        VMap* vm = b_item.vmap;
        if (!vm || !vm->vtable) return BOOL_FALSE;
        int64_t count = vm->vtable->count(vm->data);
        for (int64_t i = 0; i < count; i++) {
            int64_t key = 0;
            if (lambda_item_to_int64_exact(vm->vtable->key_at(vm->data, i), &key) &&
                    key == int_key) {
                return BOOL_TRUE;
            }
        }
        return BOOL_FALSE;
    }
    if (int_key < 0) return BOOL_FALSE;
    if (is_element_family_type_id(b_type)) {
        // an element's IntKeys select its children; attributes are the `at` axis
        return int_key < lambda_content_count(b_type, b_item.element) ? BOOL_TRUE : BOOL_FALSE;
    }
    if (b_type == LMD_TYPE_MAP) return BOOL_FALSE;
    // array, list, range and text: the positions 0 .. len-1; a scalar or null
    // has no content, so its `len` is 0 and nothing is a position of it (S8.3.1v3)
    return int_key < fn_len(b_item) ? BOOL_TRUE : BOOL_FALSE;
}

// use struct overlays for static String with flexible array member
static struct { uint32_t len; uint8_t is_ascii; char chars[5]; } _str_null  = {4, 1, "null"};
static struct { uint32_t len; uint8_t is_ascii; char chars[5]; } _str_true  = {4, 1, "true"};
static struct { uint32_t len; uint8_t is_ascii; char chars[6]; } _str_false = {5, 1, "false"};
static struct { uint32_t len; uint8_t is_ascii; char chars[8]; } _str_error = {7, 1, "<error>"};
String& STR_NULL  = reinterpret_cast<String&>(_str_null);
String& STR_TRUE  = reinterpret_cast<String&>(_str_true);
String& STR_FALSE = reinterpret_cast<String&>(_str_false);
String& STR_ERROR = reinterpret_cast<String&>(_str_error);

static int fn_datetime_append_suffix(DateTime* dt, char* buf, size_t buf_size,
        int len) {
    if (dt->millisecond > 0) {
        len += snprintf(buf + len, buf_size - (size_t)len, ".%03d", dt->millisecond);
    }
    if (DATETIME_HAS_TIMEZONE(dt)) {
        int tz_offset = DATETIME_GET_TZ_OFFSET(dt);
        if (tz_offset == 0) {
            len += snprintf(buf + len, buf_size - (size_t)len, "z");
        } else {
            int hours = abs(tz_offset) / 60;
            int minutes = abs(tz_offset) % 60;
            len += snprintf(buf + len, buf_size - (size_t)len, "%+03d:%02d",
                tz_offset >= 0 ? hours : -hours, minutes);
        }
    }
    return len + snprintf(buf + len, buf_size - (size_t)len, "'");
}

// string() keeps its concise finite spelling, but NaN's sign is not semantic (S4.8.2).
static void format_string_float(char* buf, size_t capacity, double value) {
    if (isnan(value)) snprintf(buf, capacity, "nan");
    else snprintf(buf, capacity, "%g", value);
}

String* fn_string(Item itm) {
    TypeId type_id = get_type_id(itm);
    switch (type_id) {
    case LMD_TYPE_NULL:
        return &STR_NULL;
    case LMD_TYPE_BOOL:
        return itm.bool_val ? &STR_TRUE : &STR_FALSE;
    case LMD_TYPE_STRING:
        return itm.get_safe_string();
    case LMD_TYPE_BINARY: {
        Binary* bin = itm.get_safe_binary();
        StrBuf* sb = strbuf_new_cap(bin ? (size_t)binary_length(bin) * 2 + 6 : 6);
        if (!sb) return &STR_ERROR;
        // String conversion is deliberately lossless and readable; raw UTF-8
        // decoding requires an explicit codec rather than implicit text.
        format_binary_literal(sb, bin);
        String* result = heap_strcpy(sb->str, (int64_t)sb->length);
        strbuf_free(sb);
        return result ? result : &STR_ERROR;
    }
    case LMD_TYPE_SYMBOL: {
        // Symbol has different layout than String; create a String from symbol chars
        // heap_strcpy may collect before copying its source. Keep the Symbol's
        // owning Item exact-rooted so its inline character buffer stays live.
        RootFrame roots(1);
        Rooted<Item> rooted(roots, itm);
        Symbol* sym = rooted.get().get_safe_symbol();
        if (!sym) return &STR_NULL;
        return heap_strcpy(sym->chars, sym->len);
    }
    case LMD_TYPE_DTIME: {
        DateTime *dt = (DateTime*)itm.datetime_ptr;
        if (dt) {
            // Debug: Print the datetime precision and basic info
            log_debug("fn_string debug: DateTime precision=%d, hour=%d, minute=%d, second=%d, ms=%d",
                   dt->precision, dt->hour, dt->minute, dt->second, dt->millisecond);

            // Format datetime in Lambda format based on precision
            char buf[64];
            int len = 0;

            switch (dt->precision) {
                case DATETIME_PRECISION_YEAR_ONLY:
                    len = snprintf(buf, sizeof(buf), "t'%04d'", DATETIME_GET_YEAR(dt));
                    break;

                case DATETIME_PRECISION_DATE_ONLY:
                    len = snprintf(buf, sizeof(buf), "t'%04d-%02d-%02d'",
                        DATETIME_GET_YEAR(dt), DATETIME_GET_MONTH(dt), dt->day);
                    break;

                case DATETIME_PRECISION_TIME_ONLY: {
                    // Debug: Print the datetime values we're formatting
                    log_debug("fn_string debug: formatting time-only: %02d:%02d:%02d.%03d, tz_offset=%d",
                           dt->hour, dt->minute, dt->second, dt->millisecond,
                           DATETIME_HAS_TIMEZONE(dt) ? DATETIME_GET_TZ_OFFSET(dt) : -999);

                    // Format time-only without 'T' prefix
                    len = snprintf(buf, sizeof(buf), "t'%02d:%02d:%02d",
                        dt->hour, dt->minute, dt->second);

                    len = fn_datetime_append_suffix(dt, buf, sizeof(buf), len);
                    break;
                }

                case DATETIME_PRECISION_DATE_TIME:
                default: {
                    // Format full datetime with 'T' separator
                    len = snprintf(buf, sizeof(buf), "t'%04d-%02d-%02dT%02d:%02d:%02d",
                        DATETIME_GET_YEAR(dt), DATETIME_GET_MONTH(dt), dt->day,
                        dt->hour, dt->minute, dt->second);

                    len = fn_datetime_append_suffix(dt, buf, sizeof(buf), len);
                    break;
                }
            }

            return heap_strcpy(buf, len);
        } else {
            return &STR_NULL;
        }
    }
    case LMD_TYPE_INT: {
        // THE int renderer -- covers the whole C16 domain and the poison. The
        // i64 conversion this replaced clamped every value above 2^63, so
        // `string(2^70)` returned INT64_MAX while printing it was correct.
        double number = lambda_int_item_value(itm);
        char buffer[PRINT_INT_VALUE_CHARS_CAP];
        size_t length = print_int_value_chars(buffer, number);
        // the common renderer already fits the finite band/poison in a fixed buffer; avoid a transient StrBuf allocation.
        if (length) return heap_strcpy(buffer, (int64_t)length);
        StrBuf* sb = strbuf_new_cap(40);
        print_int_value(sb, number);
        String* result = heap_strcpy(sb->str, (int64_t)sb->length);
        strbuf_free(sb);
        return result;
    }
    case LMD_TYPE_COMPLEX: {
        RootFrame roots(1);
        Rooted<Item> rooted(roots, itm);
        StrBuf* sb = strbuf_new_cap(64);
        if (!sb) return &STR_ERROR;
        print_item(sb, rooted.get(), 1, null);
        String* result = heap_strcpy(sb->str, sb->length);
        strbuf_free(sb);
        return result ? result : &STR_ERROR;
    }
    case LMD_TYPE_INT64: {
        char buf[32];
        int64_t long_val = itm.get_int64();
        snprintf(buf, sizeof(buf), "%lld", (long long)long_val);
        int len = strlen(buf);
        return heap_strcpy(buf, len);
    }
    case LMD_TYPE_FLOAT: {
        char buf[32];
        format_string_float(buf, sizeof(buf), itm.get_double());
        int len = strlen(buf);
        return heap_strcpy(buf, len);
    }
    case LMD_TYPE_NUM_SIZED: {
        char buf[32];
        NumSizedType st = itm.get_num_type();
        if (st == NUM_FLOAT16 || st == NUM_FLOAT32) {
            format_string_float(buf, sizeof(buf), itm.get_num_sized_as_double());
        } else {
            snprintf(buf, sizeof(buf), "%" PRId64, itm.get_num_sized_as_int64());
        }
        int len = strlen(buf);
        return heap_strcpy(buf, len);
    }
    case LMD_TYPE_UINT64: {
        char buf[32];
        snprintf(buf, sizeof(buf), "%" PRIu64, itm.get_uint64());
        int len = strlen(buf);
        return heap_strcpy(buf, len);
    }
    case LMD_TYPE_DECIMAL:  case LMD_TYPE_RANGE:  case LMD_TYPE_ARRAY:
    case LMD_TYPE_ARRAY_NUM:
    case LMD_TYPE_MAP:  case LMD_TYPE_ELEMENT:   {
        StrBuf* sb = strbuf_new();
        print_item(sb, itm, 1, null);  // make list print as list, instead of beaking onto multiple lines
        String* result = heap_strcpy(sb->str, sb->length);
        strbuf_free(sb);
        return result;
    }
    case LMD_TYPE_PATH: {
        Path* path = (Path*)itm.item;
        if (!path) return &STR_NULL;
        StrBuf* sb = strbuf_new();
        path_to_source(path, sb);
        String* result = heap_strcpy(sb->str, sb->length);
        strbuf_free(sb);
        return result;
    }
    case LMD_TYPE_TYPE: {
        // convert Type value to its name string, e.g. type(123) → "int"
        TypeType* type_type = (TypeType*)itm.type;
        if (!type_type || !type_type->type) return &STR_NULL;
        const char* name = type_alias_name(type_type->type);
        if (!name && type_type->type->type_id == LMD_TYPE_NUM_SIZED) {
            name = get_num_sized_type_name((NumSizedType)type_type->type->kind);
        } else if (!name) {
            name = get_type_name(type_type->type->type_id);
        }
        if (name) return heap_strcpy((char*)name, strlen(name));
        return &STR_NULL;
    }
    case LMD_TYPE_ERROR:
        // pointer-returning ABI cannot carry ItemError; never render an error as ordinary text.
        return nullptr;
    default:
        // for other types
        log_error("fn_string unhandled type: %s", get_type_name(itm._type_id));
        return &STR_NULL;
    }
}

Type* base_type(TypeId type_id) {
    return (type_id <= 0 || type_id >= LMD_TYPE_COUNT) ?
        &LIT_TYPE_ERROR : ((TypeInfo*)context->type_info)[type_id].lit_type;
}

Type* const_type(int64_t type_index) {
    ArrayList* type_list = (ArrayList*)context->type_list;
    if (type_index < 0 || type_index >= type_list->length) {
        return &LIT_TYPE_ERROR;
    }
    Type* type = (Type*)(type_list->data[type_index]);
    return type;
}

TypePattern* const_pattern(int64_t pattern_index) {
    ArrayList* type_list = (ArrayList*)context->type_list;
    if (pattern_index < 0 || pattern_index >= type_list->length) {
        log_error("const_pattern: invalid index %d", pattern_index);
        return nullptr;
    }
    Type* type = (Type*)(type_list->data[pattern_index]);
    if (type->kind != TYPE_KIND_PATTERN) {
        log_error("const_pattern: index %d is not a pattern, got type: %s (kind=%d)", pattern_index, get_type_name(type->type_id), type->kind);
        return nullptr;
    }
    return (TypePattern*)type;
}

TypePattern* const_pattern_with_tl(int64_t pattern_index, void* type_list_ptr) {
    void* saved = context->type_list;
    context->type_list = type_list_ptr;
    TypePattern* r = const_pattern(pattern_index);
    context->type_list = saved;
    return r;
}

Type* fn_type(Item item) {
    TypeType *type = (TypeType *)heap_calloc(sizeof(TypeType) + sizeof(Type), LMD_TYPE_TYPE);
    Type *item_type = (Type *)((uint8_t *)type + sizeof(TypeType));
    type->type = item_type;  type->type_id = LMD_TYPE_TYPE;
    TypeId storage_type = get_type_id(item);
    TypeId resolved_type = storage_type;
    // C16 surface rule: the poison values `int` and `float` share report as the
    // narrower domain, the same convention that makes `type(1)` be `int`. Only
    // the surface answer moves -- the decoder still sees them as doubles.
    if (lambda_item_is_merged_poison(item.item)) resolved_type = LMD_TYPE_INT;
    // D3.1.1 phase 2: a nominal value reports its DECLARED type, whatever its
    // structural kind, so `name(type(p))` is still "Point". Checked before the
    // structural arms below, which would otherwise collapse it to map/element.
    if (lambda_value_nominal(storage_type, (const void*)(uintptr_t)item.item)) {
        type->type = (Type*)item.element->type;
        return (Type*)type;
    }
    if (resolved_type == LMD_TYPE_ELEMENT && item.element && item.element->type) {
        // preserve tag metadata for element type values instead of collapsing to generic element.
        type->is_kind_reflection = true;
        type->type = (Type*)item.element->type;
        return (Type*)type;
    }
    if (resolved_type == LMD_TYPE_MAP && item.map && item.map->type) {
        TypeMap* map_type = (TypeMap*)item.map->type;
        if (map_type->struct_name) {
            // keep named map aliases visible while anonymous maps still collapse to generic map.
            type->is_kind_reflection = true;
            type->type = (Type*)map_type;
            return (Type*)type;
        }
    }
    if (item_is_list(item)) {
        // S2.5.1v2: a list is a specialized array and type() names its kind
        type->type = &TYPE_LIST;
        return (Type*)type;
    }
    if (resolved_type == LMD_TYPE_DECIMAL) {
        Decimal* dec = item.get_decimal();
        if (dec && dec->storage_kind == DECIMAL_BIGINT) {
            // integer is a language type carried by Decimal storage; hide the carrier from type().
            type->type = &TYPE_INTEGER;
            return (Type*)type;
        }
    }
    resolved_type = item_semantic_type_id(resolved_type);
    if (resolved_type == LMD_TYPE_TYPE) {
        // the type of a type value is `type` itself: the compact TYPE_TYPE,
        // whose identity S5.5.2 equality compares. A fresh prefix with that tag
        // is neither -- `type(int) == type` was false -- and every unwrapper
        // would read it as a TypeType and step past its end
        type->type = &TYPE_TYPE;
        return (Type*)type;
    }
    if (resolved_type != LMD_TYPE_RAW_POINTER) {
        // self-tagged floats do not carry LMD_TYPE_FLOAT in the raw high byte.
        item_type->type_id = resolved_type;
    }
    else if (item.item == 0) {
        // handle raw 0 value (from y2it(nullptr) etc.) as null
        item_type->type_id = LMD_TYPE_NULL;
    }
    else if (item.container) {
        item_type->type_id = item.container->type_id;
    }
    else {
        // fallback to null for any other case
        item_type->type_id = LMD_TYPE_NULL;
    }
    // normalize specialized types to their base type for consistent comparison
    // e.g., array[int], array[int64], array[float] all map to 'array'
    //        vmap maps to 'map'
    TypeId tid = item_type->type_id;
    if (tid == LMD_TYPE_ARRAY_NUM) {
        item_type->type_id = LMD_TYPE_ARRAY;
    } else if (tid == LMD_TYPE_VMAP) {
        item_type->type_id = LMD_TYPE_MAP;
    } else if (tid == LMD_TYPE_NUM_SIZED) {
        // preserve the sub-type in the kind field for sized numerics
        item_type->kind = item.get_num_type();
    }
    // a container or function kind is its singleton: every reader of an
    // array, map, element or function type may take a bare prefix with that
    // tag for the extended struct and read past its end
    switch (item_type->type_id) {
    case LMD_TYPE_ARRAY: type->type = (Type*)&TYPE_ARRAY; break;
    case LMD_TYPE_MAP: type->type = &TYPE_MAP; break;
    case LMD_TYPE_ELEMENT: type->type = &TYPE_ELMT; break;
    case LMD_TYPE_FUNC: type->type = &TYPE_FUNC; break;
    default: break;
    }
    return (Type*)type;
}

Item lambda_type_value_from_contract(Type* contract) {
    if (!contract) return ItemError;
    TypeType* value = (TypeType*)heap_calloc(sizeof(TypeType), LMD_TYPE_TYPE);
    if (!value) return ItemError;
    value->type_id = LMD_TYPE_TYPE;
    value->kind = TYPE_KIND_SIMPLE;
    value->type = contract;
    return {.type = value};
}

static Symbol* fn_name_symbol_from_chars(const char* name, size_t len) {
    if (!name || len == 0) return nullptr;
    return heap_create_symbol(name, len);
}

static Symbol* fn_name_symbol_from_strview(StrView name) {
    return fn_name_symbol_from_chars(name.str, name.length);
}

static Symbol* fn_name_from_type(Type* type) {
    if (!type) return nullptr;
    if (const char* alias = type_alias_name(type)) {
        return fn_name_symbol_from_chars(alias, strlen(alias));
    }
    // D3.1.1 phase 2: a nominal type answers with its declared name whatever
    // its structural kind, so `name(type(p))` stays "Point" after the flip.
    if (TypeNominal* record = type_nominal_record(type)) {
        Symbol* nominal_name = fn_name_symbol_from_strview(record->type_name);
        if (nominal_name) return nominal_name;
    }
    // the generic `map`, `element` and `object` are bare Types with no shape
    // fields to read: `name(map)` read a TypeMap's name past their end
    switch (lambda_type_is_concrete_attr_shape(type) ? type->type_id : LMD_TYPE_NULL) {
    case LMD_TYPE_ELEMENT: {
        TypeElmt* elmt_type = (TypeElmt*)type;
        Symbol* elmt_name = name_key_symbol_ns(elmt_type->name.str, elmt_type->name.length, elmt_type->ns);
        if (elmt_name) return elmt_name;
        const char* fallback = get_type_name(type->type_id);
        return fn_name_symbol_from_chars(fallback, fallback ? strlen(fallback) : 0);
    }
    case LMD_TYPE_MAP: {
        TypeMap* map_type = (TypeMap*)type;
        if (map_type->struct_name) {
            return fn_name_symbol_from_chars(map_type->struct_name, strlen(map_type->struct_name));
        }
        break;
    }
    default:
        break;
    }
    const char* name = get_type_name(type->type_id);
    return fn_name_symbol_from_chars(name, name ? strlen(name) : 0);
}

/**
 * fn_name(item) - return the (local) name of an element, function, or type
 * Returns the name as a symbol, or nullptr if the item doesn't have a name.
 */
Symbol* fn_name(Item item) {
    TypeId type_id = get_type_id(item);

    switch (type_id) {
    case LMD_TYPE_NULL:
    case LMD_TYPE_ERROR:
        return nullptr;
    case LMD_TYPE_MAP: {
        // D3.1.1 phase 2: a nominal MAP answers with its declared name; a
        // structural map still has none.
        if (lambda_value_nominal(type_id, item.map)) {
            return fn_name_from_type((Type*)item.map->type);
        }
        return nullptr;
    }
    case LMD_TYPE_ELEMENT: {
        // name() reads intrinsic tag metadata; user attrs like name: must only affect .name.
        Element* elmt = item.element;
        if (!elmt || !elmt->type) return nullptr;
        return fn_name_from_type((Type*)elmt->type);
    }
    case LMD_TYPE_VELMT: {
        // D9.5.5: read the virtual intrinsic tag, rooting both owner and result across symbol allocation.
        RootFrame roots(2);
        Rooted<Item> owner(roots, item);
        Item tag = ItemNull;
        if (element_tag_for(owner.get(), &tag) != VIRTUAL_OP_OK ||
                !is_text_type_id(get_type_id(tag))) return nullptr;
        Rooted<Item> rooted_tag(roots, tag);
        return fn_name_symbol_from_chars(rooted_tag.get().get_chars(), rooted_tag.get().get_len());
    }
    case LMD_TYPE_FUNC: {
        // return the function's name as a symbol
        Function* fn = item.function;
        if (!fn) return nullptr;
        // function name is stored in the name field
        if (fn->name && strlen(fn->name) > 0) return fn_name_symbol_from_chars(fn->name, strlen(fn->name));
        // We return null for anonymous functions
        return nullptr;
    }
    case LMD_TYPE_TYPE: {
        TypeType* type_type = (TypeType*)item.type;
        if (!type_type || !type_type->type) return nullptr;
        return fn_name_from_type(type_type->type);
    }
    case LMD_TYPE_SYMBOL: {
        // for symbols, just return the symbol itself (it's already a name)
        return item.get_safe_symbol();
    }
    default:
        return nullptr;
    }
}

// returns the TypeId of an item for use in MIR-compiled code
// declared extern "C" to allow calling from C code (path.c)
extern "C" TypeId item_type_id(Item item) {
    return item.type_id();
}

extern "C" Input* input_from_target(Target* target, String* type, String* flavor);
extern "C" Input* input_from_target_with_name_parent(Target* target, String* type,
    String* flavor, NamePool* name_parent);

static bool input_schema_collect_type(Type* type, NamePool* name_pool,
        ArrayList* visited) {
    if (!type || !name_pool || !visited) return true;
    for (int i = 0; i < visited->length; i++) {
        if (arraylist_get(visited, i) == type) return true;
    }
    if (!arraylist_append(visited, type)) return false;

    // Declarations wrap their semantic type.  Follow that edge before
    // examining fields so schema names are admitted exactly once regardless
    // of whether the caller supplied a named declaration or its body.
    Type* semantic_type = type_field_unwrap_simple_decl(type);
    if (semantic_type != type) {
        return input_schema_collect_type(semantic_type, name_pool, visited);
    }

    if (type->type_id == LMD_TYPE_MAP || type->type_id == LMD_TYPE_ELEMENT) {
        TypeMap* map_type = (TypeMap*)type;
        if (type->type_id == LMD_TYPE_ELEMENT) {
            TypeElmt* element_type = (TypeElmt*)type;
            if (element_type->name.str && element_type->name.length > 0 &&
                    !name_pool_create_len(name_pool, element_type->name.str,
                        element_type->name.length)) {
                return false;
            }
        }
        FOR_EACH_MAP_FIELD(map_type, field) {
            if (field->name && !name_pool_create_len(name_pool,
                    field->name->str, field->name->length)) return false;
            if (!input_schema_collect_type(field->type, name_pool, visited)) return false;
        }
        if (TypeNominal* record = type_nominal_record(type)) {
            // walk the nominal base chain, which is where inheritance lives now
            for (TypeNominal* base = record->base; base; base = base->base) {
                (void)base;  // records carry no shape of their own to collect
            }
        }
        return true;
    }
    if (type->type_id == LMD_TYPE_ARRAY) {
        return input_schema_collect_type(((TypeArray*)type)->nested,
            name_pool, visited);
    }
    if (type->type_id == LMD_TYPE_TYPE) {
        switch (type->kind) {
        case TYPE_KIND_SIMPLE:
            return input_schema_collect_type(((TypeType*)type)->type,
                name_pool, visited);
        case TYPE_KIND_UNARY:
            return input_schema_collect_type(((TypeUnary*)type)->operand,
                name_pool, visited);
        case TYPE_KIND_BINARY:
            return input_schema_collect_type(((TypeBinary*)type)->left,
                    name_pool, visited) &&
                input_schema_collect_type(((TypeBinary*)type)->right,
                    name_pool, visited);
        case TYPE_KIND_CONSTRAINED:
            return input_schema_collect_type(((TypeConstrained*)type)->base,
                name_pool, visited);
        case TYPE_KIND_BINDER:
            return input_schema_collect_type(((TypeBinder*)type)->bound,
                name_pool, visited);
        case TYPE_KIND_BOUND_REF:
            return input_schema_collect_type(((TypeBoundRef*)type)->bound,
                name_pool, visited);
        case TYPE_KIND_PARAM: {
            TypeParam* param = (TypeParam*)type;
            return input_schema_collect_type(param->full_type, name_pool, visited) &&
                input_schema_collect_type(param->contract_type, name_pool, visited);
        }
        default:
            return true;
        }
    }
    if (TypeFunc* fn = lambda_type_func_signature(type)) {
        if (!input_schema_collect_type(fn->returned, name_pool, visited) ||
                !input_schema_collect_type(fn->inferred_return, name_pool, visited) ||
                !input_schema_collect_type(fn->return_contract, name_pool, visited) ||
                !input_schema_collect_type(fn->error_type, name_pool, visited)) return false;
        for (TypeParam* param = fn->param; param; param = param->next) {
            if (!input_schema_collect_type(param->full_type, name_pool, visited) ||
                    !input_schema_collect_type(param->contract_type, name_pool, visited)) return false;
        }
        for (uint16_t slot = 0; slot < fn->binder_count; slot++) {
            TypeBinder* binder = fn->binders ? fn->binders[slot] : NULL;
            if (binder && !input_schema_collect_type(binder->bound, name_pool, visited)) {
                return false;
            }
        }
    }
    return true;
}

static bool input_schema_prepare_name_parent(Type* schema_type, NamePool* name_pool) {
    if (!schema_type || !name_pool) return true;
    ArrayList* visited = arraylist_new(16);
    if (!visited) return false;
    bool ok = input_schema_collect_type(schema_type, name_pool, visited);
    arraylist_free(visited);
    return ok;
}

#ifndef LAMBDA_IME_RESOURCE_IO
static Item parse_captured_input(Item node, String* type, String* flavor, Item options,
        const InputScriptParser* parser) {
    const char* deferred = nullptr;
    const char* layer = usd_layer_format(type, nullptr);
    if (layer) {
        String* binary = heap_create_name("binary");
        return parse_usd_bytes(fs_node_input(node, binary, nullptr, parser), layer);
    }
    Item value = fs_node_input_deferred(node, type, flavor, parser, &deferred);
    if (!deferred) return parsed_input_result(node, value);
    if (get_type_id(value) != LMD_TYPE_STRING)
        return runtime_error_itemf(ERR_PARSE_ERROR, "input: captured Script source is not text");
    RootFrame roots(1);
    Rooted<Item> source(roots, ItemNull);
    // The archive retains this snapshot; the Script evaluator needs a GC-owned copy.
    String* copy = heap_strcpy(value.get_chars(), value.get_len());
    if (!copy) return ItemError;
    source.set((Item){.item = s2it(copy)});
    return parse_tex_script(source.get(), options, deferred, nullptr, true);
}
#endif

static Item input_resource(Item target_item, Item type, bool template_url_only) {
    GUARD_ERROR2(target_item, type);
    RootFrame input_roots(4);
    Rooted<Item> input_target_root(input_roots, target_item);
    Rooted<Item> input_options_root(input_roots, type);
    Rooted<Item> input_type_root(input_roots, ItemNull);
    Rooted<Item> input_flavor_root(input_roots, ItemNull);
    virtual_error_reporter = [](Item error) {
        if (context) eval_context_set_last_error(context, it2err(error));
    };
#ifndef LAMBDA_IME_RESOURCE_IO
    ZipLimits limits = zip_default_limits();
    ZipError zip_error = {};
    if (get_type_id(type) == LMD_TYPE_MAP) {
        IoFsOptionMap option_map = {};
        Item error = ItemNull;
        if (!io_fs_options_open(type, "input", SYSFUNC_INPUT2, &option_map, &error)) return error;
    }
    if (!fs_zip_options(type, &limits, nullptr, &zip_error)) {
        return runtime_error_item(ERR_TYPE_MISMATCH, zip_error.message, nullptr);
    }
    InputZipLimitsScope zip_scope(&limits);
    bool fs_target = fs_node_is(target_item);
#else
    // The IME reads only local signed resources and its own JSON overlay.
    bool fs_target = false;
#endif

    // Dry-run mode: return fabricated input data
    if (lambda_dry_run_enabled()) {
        log_debug("dry-run: fabricated input() call");
        const char* content = "{\"name\": \"dry-run\", \"version\": \"1.0\", \"items\": [1, 2, 3], \"active\": true}";
        // check type hint for more realistic fabrication
        TypeId tid = get_type_id(type);
        if (is_text_type_id(tid)) {
            String* ts = fn_string(type);
            if (ts) {
                if (strcmp(ts->chars, "html") == 0) content = "<html><head><title>Mock</title></head><body><p>Dry-run</p></body></html>";
                else if (strcmp(ts->chars, "text") == 0 || strcmp(ts->chars, "txt") == 0) content = "Dry-run fabricated content.\nLine 2.\nLine 3: 42, 3.14\n";
                else if (strcmp(ts->chars, "csv") == 0) content = "name,age,city\nAlice,30,NYC\nBob,25,LA\n";
                else if (strcmp(ts->chars, "yaml") == 0 || strcmp(ts->chars, "yml") == 0) content = "name: dry-run\nversion: 1\n";
                else if (strcmp(ts->chars, "xml") == 0) content = "<root><item id=\"1\">mock</item></root>";
                else if (strcmp(ts->chars, "markdown") == 0 || strcmp(ts->chars, "md") == 0) content = "# Mock\n\nDry-run content.\n";
            }
        }
        String* result_str = heap_strcpy((char*)content, strlen(content));
        return {.item = s2it(result_str)};
    }
    String *type_str = NULL, *flavor_str = NULL;
    Type* schema_type = NULL;

    // Validate target type: must be string, symbol, or path
    TypeId target_type_id = get_type_id(target_item);
    if (!fs_target && !is_text_type_id(target_type_id) && target_type_id != LMD_TYPE_PATH) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "input target must be a string, symbol, or path, got type: %s",
            get_type_name(target_type_id));
    }

    // Convert target Item to Target struct
    Url* cwd = context ? (Url*)context->cwd : NULL;
    Target* target = fs_target ? nullptr : item_to_target(target_item.item, cwd);
    // Match the admitted resource class before a cache hit or acquisition.
    if (template_url_only && (!target ||
            (target->scheme != TARGET_SCHEME_HTTP && target->scheme != TARGET_SCHEME_HTTPS))) {
        if (target) target_free(target);
        return runtime_error_item(ERR_PROC_IN_FN,
            "input: a generative template requires an HTTP(S) URL", NULL);
    }
    if (!fs_target && !target) {
        return runtime_error_itemf(ERR_INVALID_URL, "input: failed to resolve target");
    }

    if (target) log_debug("fn_input2: target scheme=%d, type=%d", target->scheme, target->type);

    TypeId type_id = get_type_id(type);
    if (type_id == LMD_TYPE_NULL) {
        // No type specified
        type_str = NULL;
    }
    else if (is_text_type_id(type_id)) {
        // Legacy behavior: type is a simple string/symbol
        type_str = fn_string(type);
        input_type_root.set((Item){.item = s2it(type_str)});
    }
    else if (type_id == LMD_TYPE_MAP) {
        log_debug("input type is a map");
        // New behavior: type is a map with options
        Map* options_map = type.map;

        // Extract 'type' from map
        bool is_found;
        Item input_type = _map_get((TypeMap*)options_map->type, options_map->data, "type", &is_found);
        if (!is_found || !input_type.item || input_type._type_id == LMD_TYPE_NULL) { // missing 'type' key
            type_str = NULL;
        } else {
            TypeId type_value_type = get_type_id(input_type);
            if (is_text_type_id(type_value_type)) {
                type_str = fn_string(input_type);
                input_type_root.set((Item){.item = s2it(type_str)});
            }
            else {
                Item failure = runtime_error_itemf(ERR_TYPE_MISMATCH,
                    "input type option must be a string or symbol, got type: %s",
                    get_type_name(type_value_type));
                target_free(target);
                return failure;
            }
        }

        // Extract 'flavor' from map
        Item input_flavor = _map_get((TypeMap*)options_map->type, options_map->data, "flavor", &is_found);
        if (!is_found || !input_flavor.item || input_flavor._type_id == LMD_TYPE_NULL) { // missing 'flavor' key
            flavor_str = NULL;
        } else {
            TypeId flavor_value_type = get_type_id(input_flavor);
            if (is_text_type_id(flavor_value_type)) {
                flavor_str = fn_string(input_flavor);
                input_flavor_root.set((Item){.item = s2it(flavor_str)});
            }
            else {
                Item failure = runtime_error_itemf(ERR_TYPE_MISMATCH,
                    "input flavor option must be a string or symbol, got type: %s",
                    get_type_name(flavor_value_type));
                target_free(target);
                return failure;
            }
        }

        Item input_schema = _map_get((TypeMap*)options_map->type, options_map->data,
            "schema", &is_found);
        if (is_found && input_schema.item && input_schema._type_id != LMD_TYPE_NULL) {
            if (get_type_id(input_schema) != LMD_TYPE_TYPE) {
                return lambda_type_error(input_schema, &TYPE_TYPE,
                    "input schema option");
            }
            schema_type = input_schema.type;
        }
    }
    else {
        Item failure = runtime_error_itemf(ERR_TYPE_MISMATCH,
            "input format must be a string, symbol, map, or null, got type: %s",
            get_type_name(type_id));
        target_free(target);
        return failure;
    }

    if (format_option_has_nul(type_str) || format_option_has_nul(flavor_str)) {
        target_free(target);
        return runtime_error_item(ERR_INVALID_OPERATION, "input: format options cannot contain NUL", NULL);
    }

    // Check if context is properly initialized
    if (!context) {
        Item failure = runtime_error_itemf(ERR_INVALID_STATE, "input: runtime context is not initialized");
        target_free(target);
        return failure;
    }

    const InputScriptParser parser = lambda_input_script_parser(context->runtime);
#ifndef LAMBDA_IME_RESOURCE_IO
    if (fs_target) {
        Item result = parse_captured_input(input_target_root.get(), type_str, flavor_str,
            input_options_root.get(), parser.context ? &parser : nullptr);
        if (get_type_id(result) == LMD_TYPE_ERROR) {
            if (context) eval_context_set_last_error(context, it2err(result));
            return result;
        }
        return schema_type ? lambda_type_check(result, schema_type, "input schema") : result;
    }
#endif

    // Pre-register exact schema fields before parsing so known Input names hit
    // the retained static/dynamic parent; parser-only misses stay id-less per
    // D3.4.4 and D5.6.2.
    if (schema_type && !input_schema_prepare_name_parent(schema_type,
            context->name_pool)) {
        Item failure = runtime_error_itemf(ERR_OUT_OF_MEMORY, "input: failed to prepare schema names");
        target_free(target);
        return failure;
    }

    log_debug("input type: %s, flavor: %s", type_str ? type_str->chars : "null", flavor_str ? flavor_str->chars : "null");

    // A schema-backed input inherits the schema/runtime pool; a schemaless
    // input keeps the existing id-less Input seam required by D5.6.2.
    const char* deferred_tex_type = nullptr;
    const char* layer = usd_layer_format(type_str, target);
    if (layer) {
        type_str = heap_create_name("binary");
        input_type_root.set({.item = s2it(type_str)});
    }
    Input *input = input_from_target_with_io_deferred(target, type_str, flavor_str,
        schema_type ? context->name_pool : nullptr, eval_context_security_io(context),
        parser.context ? &parser : nullptr, &deferred_tex_type);
    if (!input) {
        // input() is a can-raise effect: a loader failure must not become a
        // successful null, or callers cannot distinguish failed execution from
        // a valid input whose root happens to be null.
        Item failure = runtime_error_itemf(ERR_IO_ERROR, "input: failed to load target '%s'",
            target->original ? target->original : "<path target>");
        target_free(target);
        return failure;
    } else if (input->parse_failed) {
        Item failure = input_parse_error_item("input", input, type_str);
        target_free(target);
        return failure;
    }
    if (deferred_tex_type) {
        // Input owns the acquired source; Script values must live in the runtime heap.
        RootFrame roots(1);
        Rooted<Item> source(roots, ItemNull);
        Item raw = input->root;
        if (get_type_id(raw) != LMD_TYPE_STRING) {
            target_free(target);
            return runtime_error_itemf(ERR_PARSE_ERROR, "input: Script source is not text");
        }
        String* copy = heap_strcpy(raw.get_chars(), raw.get_len());
        if (!copy) { target_free(target); return ItemError; }
        source.set((Item){.item = s2it(copy)});
        StrBuf* rendered_base = nullptr;
        const char* base = target->original;
        if (!base && target->type == TARGET_TYPE_PATH) {
            if (target_is_remote(target)) {
                rendered_base = strbuf_new();
                if (rendered_base && !target_to_url_string(target, rendered_base)) {
                    strbuf_free(rendered_base); rendered_base = nullptr;
                }
            } else rendered_base = (StrBuf*)target_to_local_path(target, cwd);
            if (!rendered_base || !rendered_base->str) {
                if (rendered_base) strbuf_free(rendered_base);
                target_free(target);
                return runtime_error_itemf(ERR_INVALID_STATE, "input: failed to resolve TeX document base");
            }
            base = rendered_base->str;
        }
        Item parsed = parse_tex_script(source.get(), input_options_root.get(), deferred_tex_type, base);
        if (rendered_base) strbuf_free(rendered_base);
        target_free(target);
        if (schema_type && get_type_id(parsed) != LMD_TYPE_ERROR)
            return lambda_type_check(parsed, schema_type, "input schema");
        return parsed;
    }
    target_free(target);

    // todo: input should be cached in context
    Item result = (input && input->root.item) ? input->root : ItemNull;
    if (layer) result = parse_usd_bytes(result, layer);
    if (item_is_error(result)) return result;
    if (schema_type && result.item) {
        // Keep input schema admission on the shared TE-10 boundary so its
        // conversion and validator-path diagnostics cannot diverge from bindings.
        return lambda_type_check(result, schema_type, "input schema");
    }
    return input ? result : ItemError;
}

Item fn_input2(Item target, Item options) {
    return input_resource(target, options, false);
}

Item fn_input_template_url(Item target, Item options) {
    return input_resource(target, options, true);
}

// declared extern "C" to allow calling from C code (path.c)
extern "C" Item fn_input1(Item url) {
    return fn_input2(url, ItemNull);
}

// ============================================================================
// The force step `#` (PTH31-PTH39)
// ============================================================================
// S2.4.3v4: both explicit dereference and bare provider access use this
// walker. Constructing a captured address makes no provider request.

// A path may run from a provider to the deepest node of a document with no `#`
// at the boundary, so the walk that finds the boundary needs somewhere to stash
// the steps it passed. A document deeper than this is navigated by forcing the
// prefix explicitly.
enum { FORCE_MAX_TRAILING_STEPS = 64 };

// The canonical spelling (S2.4.2v4) is the document context's key, so two
// spellings of one location share a head and `===` holds across them.
static String* force_location_key(Path* path) {
    StrBuf* sb = strbuf_new();
    path_to_string(path, sb);
    String* key = heap_strcpy(sb->str, sb->length);
    strbuf_free(sb);
    return key;
}

// One trailing step, applied to the forced value. `fn_member`/`fn_index` are
// the ordinary in-memory navigation (S7.1) — PTH34 requires the result to be
// identical to navigating the value by hand, so this must not be a second
// lookup path.
static Item force_apply_step(Item value, Path* step) {
    switch (PATH_GET_SEG_TYPE(step)) {
    case LPATH_SEG_INT:
        return fn_index(value, (Item){.item = i2it(step->int_value)});
    case LPATH_SEG_NORMAL: {
        if (!step->name) return ItemNull;
        String* name = heap_strcpy(step->name, step->name_length);
        return fn_member(value, (Item){.item = s2it(name)});
    }
    // S8.2.5/PTH82: once a step has entered a document, the wildcards
    // enumerate the parsed value
    case LPATH_SEG_WILDCARD:
        return fn_step_items(value);
    case LPATH_SEG_WILDCARD_REC:
        return fn_step_closure(value);
    // S2.4.7: inside a document a query step is the value query
    case LPATH_SEG_QUERY:
        return fn_query(value, (Item){.item = step->query_type},
            (step->flags & PATH_FLAG_QUERY_SELF) ? 1 : 0);
    case LPATH_SEG_PARENT:
    case LPATH_SEG_ROOT:
        return fn_navigate_value(value, PATH_GET_SEG_TYPE(step) == LPATH_SEG_ROOT);
    default:
        return ItemNull;
    }
}

// Force one document location and publish it in the per-evaluation document
// context, so a second force of the same location yields the SAME node
// (PTH50v3) and `p#body.0 === p#body.0` holds (PTH45v2).
static Item force_document(Path* doc_path, bool* raised) {
    *raised = false;
    const SecurityIOClient* io = eval_context_security_io(context);
    if (io) {
        PathScheme scheme = path_get_scheme(doc_path);
        if (scheme == PATH_SCHEME_SYS) {
            *raised = true;
            return runtime_error_itemf(ERR_FILE_ACCESS_DENIED,
                "system information is unavailable in this resource scope");
        }
        // A document snapshot is context-owned; a new provider force still
        // needs authority before an already-captured head may be reused.
        if (scheme != PATH_SCHEME_TEMP && scheme != PATH_SCHEME_DOCUMENT) {
            StrBuf* path = (StrBuf*)lambda_local_path_for_provider(doc_path);
            int32_t kind;
            bool allowed = path && security_io_input_kind(io, path->str, &kind, nullptr);
            if (path) strbuf_free(path);
            if (!allowed) {
                *raised = true;
                return runtime_error_itemf(ERR_FILE_ACCESS_DENIED,
                    "document force is unavailable in this resource scope");
            }
        }
    }
    RootFrame roots(3);
    Rooted<Item> location(roots, ItemNull), head(roots, ItemNull), target(roots, ItemNull);
    String* key = force_location_key(doc_path);
    if (!key) return ItemNull;
    // Provider resolution can collect before the location is published.
    location.set((Item){.item = s2it(key)});
    Document* existing = doc_context_lookup(key->chars, key->len);
    if (existing && existing->deferred) {
        // Capturing the supplied address does not parse its path-based source.
        head.set(fn_input1(existing->deferred_target));
        if (item_is_error(head.get())) { *raised = true; return head.get(); }
        String* retained_key = location.get().get_string();
        if (!doc_context_install(existing->path, retained_key->chars, retained_key->len,
                head.get(), 0)) {
            *raised = true;
            return ItemError;
        }
        existing->deferred = false;
        existing->deferred_target = ItemNull;
    }
    if (existing) return existing->head;
    if (path_get_scheme(doc_path) == PATH_SCHEME_TEMP ||
            path_get_scheme(doc_path) == PATH_SCHEME_DOCUMENT) return ItemNull;

    if (path_get_scheme(doc_path) == PATH_SCHEME_SYS) {
        // PTH37: an in-memory reference is a TOTAL read — absence is null
        // (S7.1.1v3), never a raise.
        head.set(path_resolve_for_iteration(doc_path));
        if (head.get().item == ItemError.item) return ItemNull;
    } else {
        // PTH36: `input`/`fetch` are pn-family effectful readers, so an
        // unreadable document RAISES (S7.4.5) rather than answering null.
#ifdef LAMBDA_NO_FILE_IO
        set_runtime_error(ERR_IO_ERROR, "external document providers are excluded from this profile");
        *raised = true;
        return ItemError;
#else
        target.set((Item){.path = doc_path});
        if (io && !path_is_absolute(doc_path)) {
            StrBuf* local = (StrBuf*)lambda_local_path_for_provider(doc_path);
            if (!local) {
                *raised = true;
                return runtime_error_itemf(ERR_IO_ERROR, "cannot project relative document address");
            }
            target.set((Item){.item = s2it(heap_strcpy(local->str, local->length))});
            strbuf_free(local);
        }
        head.set(fn_input1(target.get()));
#endif
        if (head.get().item == ItemError.item) { *raised = true; return ItemError; }
    }
    if (head.get().item == ItemNull.item) return ItemNull;
    key = location.get().get_string();
    if (!doc_context_install(doc_path, key->chars, key->len, head.get(), 0)) {
        *raised = true;
        return ItemError;
    }
    return head.get();
}

// S2.4.4v2: a provider node owns a metadata-only address until a content read.
static Item provider_document(ProviderNode* node) {
    if (node->loaded && !eval_context_security_io(context)) return node->document;
    bool raised = false;
    Item observed = force_document(node->path, &raised);
    if (raised || item_is_error(observed)) return observed;
    if (!node->loaded) node->document = observed;
    node->loaded = true;
    return node->document;
}

static VirtualOpStatus provider_tag(void* data, Item* out) {
    const char* tag = ((ProviderNode*)data)->directory ? "dir" : "file";
    Symbol* symbol = fn_name_symbol_from_chars(tag, strlen(tag));
    *out = symbol ? Item{.item = y2it(symbol)} : ItemError;
    return symbol ? VIRTUAL_OP_OK : VIRTUAL_OP_ERROR;
}

static VirtualOpStatus provider_named_child(void* data, Item key, Item* out) {
    ProviderNode* node = (ProviderNode*)data;
    if (!is_text_type_id(get_type_id(key))) return VIRTUAL_OP_MISSING;
    RootFrame roots(3);
    Rooted<Item> name(roots, key);
    Rooted<Item> doc(roots, ItemNull);
    Rooted<Item> result(roots, ItemNull);
    if (node->directory) {
        Path* child = path_extend_len(context->pool, node->path, key.get_chars(), key.get_len());
        *out = child ? fn_force({.path = child}) : ItemNull;
    } else {
        doc.set(provider_document(node));
        if (item_is_error(doc.get())) {
            *out = doc.get();
            return VIRTUAL_OP_ERROR;
        }
        result.set(fn_member(doc.get(), name.get()));
        if (get_type_id(result.get()) == LMD_TYPE_NULL &&
                (get_type_id(doc.get()) == LMD_TYPE_ELEMENT || get_type_id(doc.get()) == LMD_TYPE_VELMT)) {
            // A file can expose the parsed root's named child, for example HTML's body.
            TypeElmt tag = {};
            tag.type_id = LMD_TYPE_ELEMENT;
            tag.name = {name.get().get_chars(), (size_t)name.get().get_len()};
            TypeType pattern = {};
            pattern.type_id = LMD_TYPE_TYPE;
            pattern.type = &tag;
            result.set(fn_child_query(doc.get(), {.type = &pattern}));
            // HTML input wraps its root element in a document container.
            Item root_tag = ItemNull;
            if (get_type_id(result.get()) == LMD_TYPE_NULL &&
                    element_tag_for(doc.get(), &root_tag) == VIRTUAL_OP_OK &&
                    root_tag.get_len() == 9 && memcmp(root_tag.get_chars(), "#document", 9) == 0)
                result.set(fn_query(doc.get(), {.type = &pattern}, 0));
        }
        *out = result.get();
    }
    return item_is_error(*out) ? VIRTUAL_OP_ERROR :
        get_type_id(*out) == LMD_TYPE_NULL ? VIRTUAL_OP_MISSING : VIRTUAL_OP_OK;
}

static Item provider_directory_addresses(ProviderNode* node) {
    return node->children ? path_resolve_for_iteration(node->children) : ItemError;
}

static VirtualOpStatus provider_child(void* data, int64_t index, Item* out) {
    ProviderNode* node = (ProviderNode*)data;
    if (index < 0) return VIRTUAL_OP_MISSING;
    if (node->directory) {
        Item entries = provider_directory_addresses(node);
        if (item_is_error(entries)) *out = entries;
        else {
            Item entry = item_at(entries, index);
            *out = get_type_id(entry) == LMD_TYPE_PATH ? fn_force(entry) : ItemNull;
        }
    } else {
        Item document = provider_document(node);
        *out = item_is_error(document) ? document : fn_index(document, {.item = i2it(index)});
    }
    return item_is_error(*out) ? VIRTUAL_OP_ERROR :
        get_type_id(*out) == LMD_TYPE_NULL ? VIRTUAL_OP_MISSING : VIRTUAL_OP_OK;
}

static int64_t provider_child_count(void* data) {
    ProviderNode* node = (ProviderNode*)data;
    if (node->directory) return fn_len(provider_directory_addresses(node));
    return fn_len(provider_document(node));
}

static VirtualOpStatus provider_prepare(void* data, Item* out) {
    ProviderNode* node = (ProviderNode*)data;
    *out = node->directory ? provider_directory_addresses(node) : provider_document(node);
    return item_is_error(*out) ? VIRTUAL_OP_ERROR : VIRTUAL_OP_OK;
}

const VelmtVtable provider_node_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VELMT, {VIRTUAL_PRINT_METADATA},
        [](void* data) { mem_free(data); },
        [](void* data, gc_heap* heap) { gc_mark_item(heap, ((ProviderNode*)data)->document.item); },
        nullptr},
    {provider_tag, nullptr, {provider_named_child, nullptr, nullptr, nullptr,
        [](void*) -> int64_t { return 0; },
        [](void*, int64_t, Item*) { return VIRTUAL_OP_MISSING; }, nullptr},
        {provider_child_count, provider_child, nullptr, nullptr, provider_prepare}}
};

static Item provider_node(Path* path, bool directory) {
    ProviderNode* node = (ProviderNode*)mem_calloc(1, sizeof(ProviderNode), MEM_CAT_EVAL);
    if (!node) return ItemError;
    node->path = path;
    node->children = directory ? path_wildcard(context->pool, path) : nullptr;
    node->directory = directory;
    node->document = ItemNull;
    Item item = velmt_new(&provider_node_vtable, node, nullptr, nullptr);
    if (get_type_id(item) != LMD_TYPE_VELMT) { mem_free(node); return ItemError; }
    return item;
}

static bool filesystem_path(Path* path) {
    PathScheme scheme = path_get_scheme(path);
    return scheme == PATH_SCHEME_FILE || scheme == PATH_SCHEME_LOGICAL ||
        scheme == PATH_SCHEME_REL || scheme == PATH_SCHEME_PARENT;
}

static Item provider_lookup(Path* path) {
#ifdef LAMBDA_NO_FILE_IO
    return runtime_error_itemf(ERR_IO_ERROR, "filesystem provider is excluded");
#else
    if (path_get_scheme(path) == PATH_SCHEME_FILE && !path_file_authority_is_available(path))
        return runtime_error_itemf(ERR_IO_ERROR, "remote file authority is unavailable");
    StrBuf* buf = (StrBuf*)lambda_local_path_for_provider(path);
    if (!buf) return runtime_error_itemf(ERR_IO_ERROR, "cannot project filesystem address");
    int32_t kind;
    SecurityIOResult status;
    bool found = security_io_input_kind(eval_context_security_io(context), buf->str, &kind, &status);
    strbuf_free(buf);
    if (found) return provider_node(path_qualify_default(context->pool, path),
        kind == SECURITY_OBJECT_DIRECTORY);
    if (status.system_error == ENOENT || status.system_error == ENOTDIR) return ItemNull;
    return runtime_error_itemf(ERR_FILE_ACCESS_DENIED, "filesystem node is unavailable");
#endif
}

static Item provider_step(ProviderNode* node, Item type, bool inclusive, LPathSegmentType step) {
    if (node->directory) {
        Pool* pool = context->pool;
        Path* path = step == LPATH_SEG_QUERY
            ? path_query(pool, node->path, pin_query_type(type), inclusive)
            : step == LPATH_SEG_WILDCARD ? path_wildcard(pool, node->path)
                : path_wildcard_recursive(pool, node->path);
        return path ? fn_force({.path = path}) : ItemError;
    }
    Item document = provider_document(node);
    if (item_is_error(document)) return document;
    if (step == LPATH_SEG_QUERY) return fn_query(document, type, inclusive);
    return step == LPATH_SEG_WILDCARD ? fn_step_items(document) : fn_step_closure(document);
}

// ============================================================================
// `temp.` documents (PTH44v2, PTH76)
// ============================================================================
// Runtime data gains identity by being PLACED IN A DOCUMENT: `temp.` is the
// in-memory provider root, and its documents live for the evaluation (SO20).
// `temp(...)` and `temp.'name'` are the same pairing `input(p)` and `p#`
// already have — the function acts, the dotted form addresses.

static Path* temp_path_for(String* name) {
    Pool* pool = context ? context->pool : NULL;
    Path* root = path_get_root(PATH_SCHEME_TEMP);
    if (!pool || !root || !name) return NULL;
    return path_extend_len(pool, root, name->chars, name->len);
}

static Item temp_document(Item name_item, Item content, bool has_content) {
    TypeId name_tid = get_type_id(name_item);
    if (!is_text_type_id(name_tid)) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "temp: document name must be a string or symbol, got type: %s",
            get_type_name(name_tid));
    }
    String* name = fn_string(name_item);
    Path* path = temp_path_for(name);
    if (!path) {
        return runtime_error_itemf(ERR_IO_ERROR, "temp: no document context");
    }
    String* key = force_location_key(path);
    if (!key) return ItemError;
    Document* existing = doc_context_lookup(key->chars, key->len);
    if (has_content) {
        // PTH76: creation RAISES when the name is taken. Silently replacing
        // would make `temp` a Tier-3 write in disguise, and the whole point of
        // the immediate form is that it is document management, not an edit.
        if (existing) {
            return runtime_error_itemf(ERR_IO_ERROR,
                "temp: document '%s' already exists", name->chars);
        }
        Document* doc = doc_context_install(path, key->chars, key->len, content, 0);
        return doc ? doc->head : ItemError;
    }
    if (existing) return existing->head;
    // `temp(name)` on an unknown name creates an EMPTY document (root `{}`) so
    // the address is live and `open t = temp('x') { … }` has something to open.
    Pool* pool = context ? context->pool : NULL;
    TypeMap* empty_shape = pool
        ? (TypeMap*)alloc_type(pool, LMD_TYPE_MAP, sizeof(TypeMap)) : NULL;
    Map* empty_map = empty_shape ? map_alloc_for_type(empty_shape, 0) : NULL;
    if (!empty_map) {
        return runtime_error_itemf(ERR_OUT_OF_MEMORY, "temp: failed to create document");
    }
    Item empty = {.item = (uint64_t)(uintptr_t)empty_map};
    Document* doc = doc_context_install(path, key->chars, key->len, empty, 0);
    return doc ? doc->head : ItemError;
}

Item fn_temp1(Item name) { return temp_document(name, ItemNull, false); }
Item fn_temp2(Item name, Item content) { return temp_document(name, content, true); }

// ============================================================================
// Address-of `&` and reference equality `===` (PTH40-PTH45v2)
// ============================================================================

// PTH42: identity is the container's PATH WITHIN ITS DOCUMENT, and lineage
// lives in the document's node table rather than in the node — no parent
// pointers are added to Lambda values (S10.4.3v2, S10.5.3v2). So `&` walks the
// table to the root and spells the path on the way back down.
enum { ADDRESS_OF_MAX_DEPTH = 256 };

Item fn_address_of(Item value) {
    TypeId tid = get_type_id(value);
    if (tid == LMD_TYPE_ERROR) return value;
    // PTH41: scalars never carry identity — a scalar read yields an Item, and an
    // identity on it would have to be manufactured per read. PTH52v3: a local
    // COW copy carries nothing either, so it is simply absent from the table.
    if (ProviderNode* node = provider_node_data(value)) return {.path = node->path};
    const void* container = (const void*)(uintptr_t)value.item;
    const DocNodeEntry* entry = doc_context_find_node(container);
    if (!entry || !entry->doc || !entry->doc->path) return ItemNull;

    // Collect the chain root-ward, then extend the document's own path back
    // down. The two loops are the `&` cost: O(depth), no per-node storage.
    const DocNodeEntry* chain[ADDRESS_OF_MAX_DEPTH];
    int depth = 0;
    for (const DocNodeEntry* walk = entry; walk && walk->parent;
            walk = doc_context_find_node(walk->parent)) {
        if (depth >= ADDRESS_OF_MAX_DEPTH) return ItemNull;
        chain[depth++] = walk;
    }
    Pool* pool = context ? context->pool : NULL;
    Path* path = entry->doc->path;
    for (int i = depth - 1; i >= 0; i--) {
        const DocNodeEntry* step = chain[i];
        path = step->key_name
            ? path_extend_len(pool, path, step->key_name, step->key_name_length)
            : path_extend_int(pool, path, step->key_index);
        if (!path) return ItemNull;
    }
    return (Item){.item = (uint64_t)(uintptr_t)path};
}

// PTH45v2: `a === b` is `&a != null and &a == &b`. In practice it is pointer
// equality, which is sound because document nodes never move (D5.3.1), a
// `commit` always creates new nodes, and local copies carry no identity. The
// generation is part of the comparison because two nodes at one location across
// a commit are different nodes — and the table entry is per node, so comparing
// the registered entries compares both halves at once.
Item fn_ref_eq_value(Item a, Item b) {
    GUARD_ERROR2(a, b);
    return (Item){.item = b2it(fn_ref_eq(a, b))};
}

Bool fn_ref_eq(Item a, Item b) {
    // S1.9: equality is total. Identity-less operands compare FALSE, never a
    // compile error — this is the SO39 sub-question, settled.
    const DocNodeEntry* ea = doc_context_find_node((const void*)(uintptr_t)a.item);
    if (!ea) return BOOL_FALSE;
    return a.item == b.item ? BOOL_TRUE : BOOL_FALSE;
}

// PTH48: a symbol is a URN and needs a resolver mapping the name to a location.
// Lambda's resolver has no identity/namespace table yet, so the read is total
// and empty — it must never fall back to a lexical binding, a module export, or
// the sys-func registry (S1.8, S2.4.3v3).
static Item force_symbol(Item ref) {
    (void)ref;
    return ItemNull;
}

// ============================================================================
// Wildcard forcing (S2.4.6, PTH81-PTH84)
// ============================================================================
// A wildcard path is a lazy reference until `#`. Forcing it splits the path at
// its first wildcard: over a directory the step enumerates entries (`*` one
// level, `**` the closure with its base) and the remaining steps continue per
// match; anywhere else the prefix is forced and the wildcard enumerates the
// parsed value. So a step applied to a file match enters that file, and `**`
// alone never reads one (PTH82).

struct ForceSeenKey {
    char* chars;
    size_t len;
};

static uint64_t force_seen_hash(const void* item, uint64_t seed0, uint64_t seed1) {
    const ForceSeenKey* key = (const ForceSeenKey*)item;
    return hashmap_hash_lenstr(key->chars, key->len, seed0, seed1);
}

static int force_seen_compare(const void* a, const void* b, void* udata) {
    (void)udata;
    const ForceSeenKey* x = (const ForceSeenKey*)a;
    const ForceSeenKey* y = (const ForceSeenKey*)b;
    return hashmap_compare_lenstr(x->chars, x->len, y->chars, y->len);
}

// PTH83: a path result is a set in first-appearance order, deduplicated by its
// canonical spelling (S2.4.2v5); document values are a run and never deduped.
static void force_wild_push_one(Array* result, struct hashmap* seen, Item value) {
    if (get_type_id(value) == LMD_TYPE_NULL) return;
    if (ProviderNode* node = provider_node_data(value)) {
        StrBuf* sb = strbuf_new();
        path_to_string(node->path, sb);
        ForceSeenKey probe = {sb->str, sb->length};
        bool fresh = hashmap_get(seen, &probe) == NULL;
        if (fresh) {
            ForceSeenKey key = {mem_strdup(sb->str, MEM_CAT_EVAL), sb->length};
            hashmap_set(seen, &key);
        }
        strbuf_free(sb);
        if (!fresh) return;
    }
    array_push_verbatim(result, value);
}

static void force_wild_push(Array* result, struct hashmap* seen, Item value) {
    if (!item_is_list(value)) {
        force_wild_push_one(result, seen, value);
        return;
    }
    RootFrame roots(1);
    Rooted<Item> run(roots, value);
    int64_t count = fn_len(run.get());
    for (int64_t i = 0; i < count; i++) {
        force_wild_push_one(result, seen, item_at(run.get(), i));
    }
}

// A wildcard run exposes the first provider failure with its original error.
static Item force_wild_collect(Path* path, Array* result, struct hashmap* seen) {
    Path* wild = NULL;
    for (Path* probe = path; probe && probe->parent; probe = probe->parent) {
        LPathSegmentType type = PATH_GET_SEG_TYPE(probe);
        if (type == LPATH_SEG_WILDCARD || type == LPATH_SEG_WILDCARD_REC ||
                type == LPATH_SEG_QUERY) wild = probe;
    }
    RootFrame roots(3);
    Rooted<Item> value(roots, ItemNull);
    Rooted<Item> matches(roots, ItemNull);
    Rooted<Item> entry(roots, ItemNull);
    if (!wild) {
        value.set(fn_force((Item){.item = (uint64_t)(uintptr_t)path}));
        if (item_is_error(value.get())) return value.get();
        force_wild_push(result, seen, value.get());
        return ItemNull;
    }
    // the steps after the wildcard, leaf-first
    Path* trailing[FORCE_MAX_TRAILING_STEPS];
    int trailing_count = 0;
    for (Path* probe = path; probe != wild; probe = probe->parent) {
        if (trailing_count >= FORCE_MAX_TRAILING_STEPS) {
            return runtime_error_itemf(ERR_IO_ERROR,
                "'#' reference has more than %d steps past its wildcard",
                FORCE_MAX_TRAILING_STEPS);
        }
        trailing[trailing_count++] = probe;
    }
    Path* prefix = wild->parent;
    if (!path_is_directory(prefix)) {
        // the wildcard lands inside a document (or a provider value): force the
        // prefix and enumerate in memory
        value.set(fn_force((Item){.item = (uint64_t)(uintptr_t)prefix}));
        if (item_is_error(value.get())) return value.get();
        value.set(force_apply_step(value.get(), wild));
        if (item_is_error(value.get())) return value.get();
        for (int i = trailing_count - 1; i >= 0 && value.get().item != ItemNull.item; i--) {
            value.set(force_apply_step(value.get(), trailing[i]));
            if (item_is_error(value.get())) return value.get();
        }
        force_wild_push(result, seen, value.get());
        return ItemNull;
    }
    Pool* pool = context->pool;
    // S2.4.7v2: directory queries test entry nodes without demanding payloads.
    bool query = PATH_GET_SEG_TYPE(wild) == LPATH_SEG_QUERY;
    bool keep_base = query && (wild->flags & PATH_FLAG_QUERY_SELF);
    Item query_type = {.item = query ? wild->query_type : 0};
    matches.set(path_resolve_for_iteration(query ? path_wildcard_recursive(pool, prefix) : wild));
    if (item_is_error(matches.get())) return matches.get();
    int64_t count = fn_len(matches.get());
    for (int64_t i = query && !keep_base ? 1 : 0; i < count; i++) {
        Item match = item_at(matches.get(), i);
        if (get_type_id(match) != LMD_TYPE_PATH) continue;
        entry.set(provider_lookup(match.path));
        if (item_is_error(entry.get())) return entry.get();
        if (query && fn_is(entry.get(), query_type) != BOOL_TRUE) continue;
        if (trailing_count == 0) {
            force_wild_push_one(result, seen, entry.get());
            continue;
        }
        Path* full = (Path*)(uintptr_t)match.item;
        for (int j = trailing_count - 1; j >= 0; j--) {
            full = path_append_op(pool, full, trailing[j]);
        }
        Item failure = force_wild_collect(full, result, seen);
        if (item_is_error(failure)) return failure;
    }
    return ItemNull;
}

// The matches of a wildcard or query path as one array, never collapsed.
static Item force_wildcard_matches(Path* path) {
    RootFrame roots(1);
    Rooted<Array*> result(roots, array_plain());
    struct hashmap* seen = hashmap_new(sizeof(ForceSeenKey), 16, 0, 0,
        force_seen_hash, force_seen_compare, NULL, NULL);
    Item failure = force_wild_collect(path, result.get(), seen);
    size_t iter = 0;
    void* entry = NULL;
    while (hashmap_iter(seen, &iter, &entry)) mem_free(((ForceSeenKey*)entry)->chars);
    hashmap_free(seen);
    return item_is_error(failure) ? failure : (Item){.array = result.get()};
}

static Item force_wildcard(Path* path) {
    Item matches = force_wildcard_matches(path);
    return item_is_error(matches) ? matches : list_collapse_value(matches);
}

// `for`, `len` and printing enumerate a query path, or a wildcard with steps
// after it, through the force walk, so they see what `#` yields (S2.4.7).
extern "C" Item lambda_path_enumerate(Path* path) {
    return force_wildcard_matches(path);
}

Item fn_force(Item ref) {
    TypeId tid = get_type_id(ref);
    if (tid == LMD_TYPE_ERROR) return ref;
    if (tid == LMD_TYPE_SYMBOL) return force_symbol(ref);
    if (tid != LMD_TYPE_PATH) {
        // PTH37: forcing a non-reference is a static type error where the type
        // is known and an error() value otherwise (S7.10).
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "'#' forces a reference (symbol or path), got type: %s",
            get_type_name(tid));
    }
    Path* path = ref.path;
    if (!path) return ItemNull;
    if (path_get_scheme(path) == PATH_SCHEME_FILE && !path_file_authority_is_available(path))
        return runtime_error_itemf(ERR_IO_ERROR, "remote file authority is unavailable");
    if (path_has_wildcards(path)) return force_wildcard(path);

    // PTH34: force the longest prefix that names a document, then apply the
    // remaining steps in memory. `a.b#c.d`, `a.b.c.d#` and `a.b#.c.d` are one
    // value because all three arrive here with the same full path.
    Path* trailing[FORCE_MAX_TRAILING_STEPS];
    int trailing_count = 0;
    Path* doc_path = path_longest_existing_prefix(path);
    if (path_get_scheme(path) == PATH_SCHEME_DOCUMENT) {
        // The captured root identifies the document selected at capture time.
        doc_path = path;
        while (doc_path->parent && !path_is_root(doc_path)) doc_path = doc_path->parent;
    } else if (path_get_scheme(path) == PATH_SCHEME_SYS) {
        Path* first = path;
        while (first->parent && !path_is_root(first->parent)) first = first->parent;
        // The virtual user exposes a normal value hierarchy after its root.
        if (first->name && strcmp(first->name, "user") == 0) doc_path = first;
    } else if (path_get_scheme(path) == PATH_SCHEME_TEMP) {
        for (Path* prefix = path; prefix && !path_is_root(prefix); prefix = prefix->parent) {
            String* key = force_location_key(prefix);
            if (key && doc_context_lookup(key->chars, key->len)) { doc_path = prefix; break; }
        }
    }
    if (!doc_path) {
        // No cheap existence probe (http) or nothing exists: the whole path is
        // the document, and forcing it reports the real failure.
        doc_path = path;
    } else {
        for (Path* probe = path; probe && probe != doc_path; probe = probe->parent) {
            if (trailing_count >= FORCE_MAX_TRAILING_STEPS) {
                return runtime_error_itemf(ERR_IO_ERROR,
                    "'#' reference has more than %d steps past its document",
                    FORCE_MAX_TRAILING_STEPS);
            }
            trailing[trailing_count++] = probe;
        }
    }

    bool raised = false;
    RootFrame roots(1);
    Rooted<Item> value(roots, filesystem_path(doc_path) ? provider_lookup(doc_path)
        : force_document(doc_path, &raised));
    if (raised || item_is_error(value.get())) return value.get();
    if (trailing_count) {
        ProviderNode* node = provider_node_data(value.get());
        if (node && node->directory) return provider_lookup(path);
    }
    for (int i = trailing_count - 1; i >= 0; i--) {
        if (get_type_id(value.get()) == LMD_TYPE_NULL || item_is_error(value.get())) break;
        value.set(force_apply_step(value.get(), trailing[i]));
    }
    return value.get();
}

Item open_document_target(Item target) {
    RootFrame roots(1);
    Rooted<Item> value(roots, get_type_id(target) == LMD_TYPE_PATH ? fn_force(target) : target);
    ProviderNode* node = provider_node_data(value.get());
    return node && !node->directory ? provider_document(node) : value.get();
}

// A relative selector walks from this receiver, independent of the ambient base.
static Item follow_relative_path(Item item, Path* path) {
    if (path_is_absolute(path)) return ItemNull;
    ArrayList* steps = arraylist_new(8);
    for (Path* step = path; step; step = step->parent) {
        if (path_is_root(step) && PATH_GET_SEG_TYPE(step) != LPATH_SEG_ROOT) break;
        arraylist_append(steps, step);
    }
    RootFrame roots(1);
    Rooted<Item> value(roots, item);
    for (int i = steps->length - 1; i >= 0; i--) {
        if (item_is_error(value.get()) || get_type_id(value.get()) == LMD_TYPE_NULL) break;
        value.set(force_apply_step(value.get(), (Path*)arraylist_get(steps, i)));
    }
    arraylist_free(steps);
    return value.get();
}

// parse(str, format) - parse a string into Lambda data structures
// Unlike input() which reads from files/URLs, parse() works on in-memory strings.
// 2nd arg can be a format symbol ('json, 'yaml, etc.) or an options map like input().
extern "C" Input* input_from_source(const char* source, Url* url, String* type, String* flavor);
extern "C" Input* input_from_source_with_positions(const char* source, Url* url, String* type, String* flavor);

// ---------------------------------------------------------------------------
// parse(src, {type: 'markdown' | 'html', sourcepos: 'spans', window: [first, last],
// prescan: {states, valid, labels}}) — the source editor's highlight parse
// (vibe/radiant/Radiant_Design_Source_Editor.md CED16v3, CED18v2). `src` is a string,
// an array of lines, or the editor buffer's array of line chunks, read in
// place. The result is [kinds, spans, states, restart, labels]: span kinds as
// symbols, spans as flat ints (kind index, block flag, line, col, end line, end
// col; 0-based lines, code-point columns), the state per chunk boundary as flat
// ints (BOUNDARY_STATE_FIELDS per boundary), and for Markdown each chunk's link
// reference labels (an array of strings per chunk); the last three go back in
// the next call's `prescan`.
// ---------------------------------------------------------------------------

#ifndef LAMBDA_IME_RESOURCE_IO
struct HighlightLineSource {
    Array* chunks = nullptr;          // array of arrays of strings
    Array* flat = nullptr;            // array of strings
    char* owned = nullptr;            // a string source, split in place
    lam::ArrayList<char*> owned_lines;
    lam::ArrayList<int64_t> starts;   // first line of each chunk
    int64_t count = 0;
};

// Lines of a flat source are grouped as the editor buffer groups them, so the
// restart cache has the same grain either way.
static const int64_t HIGHLIGHT_FLAT_CHUNK = 256;

static const char* highlight_string_chars(Item item, size_t* len) {
    if (get_type_id(item) != LMD_TYPE_STRING) { *len = 0; return ""; }
    String* str = item.get_safe_string();
    if (!str) { *len = 0; return ""; }
    *len = str->len;
    return str->chars;
}

static const char* highlight_line_at(void* ctx, int64_t index, size_t* len) {
    HighlightLineSource* src = (HighlightLineSource*)ctx;
    *len = 0;
    if (index < 0 || index >= src->count) return "";
    if (src->owned) {
        char* line = src->owned_lines[(size_t)index];
        *len = strlen(line);
        return line;
    }
    if (src->flat) return highlight_string_chars(array_get(src->flat, index), len);
    int64_t lo = 0, hi = (int64_t)src->starts.length();
    while (lo < hi) {
        int64_t mid = (lo + hi) / 2;
        if (src->starts[(size_t)mid] <= index) lo = mid + 1; else hi = mid;
    }
    int64_t k = lo - 1;
    Item chunk = array_get(src->chunks, k);
    if (get_type_id(chunk) != LMD_TYPE_ARRAY) return "";
    return highlight_string_chars(array_get(chunk.array, index - src->starts[(size_t)k]), len);
}

static bool highlight_source_init(HighlightLineSource* src, Item item) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_STRING) {
        size_t len = 0;
        const char* chars = highlight_string_chars(item, &len);
        src->owned = mem_dup_n(chars, len, MEM_CAT_INPUT_MARKUP);
        if (!src->owned) return false;
        char* line = src->owned;
        for (char* p = src->owned; ; p++) {
            if (*p == '\n' || *p == '\0') {
                bool at_end = *p == '\0';
                if (p > line && p[-1] == '\r') p[-1] = '\0';
                *p = '\0';
                src->owned_lines.push_back(line);
                if (at_end) break;
                line = p + 1;
            }
        }
        src->count = (int64_t)src->owned_lines.length();
    } else if (type == LMD_TYPE_ARRAY) {
        Array* arr = item.array;
        bool chunked = arr->length > 0 && get_type_id(array_get(arr, 0)) == LMD_TYPE_ARRAY;
        if (chunked) {
            src->chunks = arr;
            for (int64_t k = 0; k < arr->length; k++) {
                Item chunk = array_get(arr, k);
                if (get_type_id(chunk) != LMD_TYPE_ARRAY) return false;
                src->starts.push_back(src->count);
                src->count += chunk.array->length;
            }
            return src->count > 0;
        }
        src->flat = arr;
        src->count = arr->length;
    } else {
        return false;
    }
    for (int64_t start = 0; start < src->count; start += HIGHLIGHT_FLAT_CHUNK) src->starts.push_back(start);
    return src->count > 0;
}

static int64_t highlight_int(Item item, int64_t fallback) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_INT || type == LMD_TYPE_INT64) return it2l(item);
    return fallback;
}

// An int list may be a plain array or a numeric one (`[lo, hi]` literals and
// arithmetic results are ARRAY_NUM); read both through the generic accessors.
static bool highlight_is_list(Item item) {
    TypeId type = get_type_id(item);
    return type == LMD_TYPE_ARRAY || type == LMD_TYPE_ARRAY_NUM;
}

static int64_t highlight_list_int(Item list, int64_t index) {
    return highlight_int(fn_index(list, {.item = i2it(index)}), 0);
}

static Item highlight_map_field(Item map_item, const char* key) {
    if (get_type_id(map_item) != LMD_TYPE_MAP) return ItemNull;
    bool found = false;
    Item value = _map_get((TypeMap*)map_item.map->type, map_item.map->data, key, &found);
    return found ? value : ItemNull;
}

static Item fn_parse_highlight_spans(bool html, Item src_item, Item window_item, Item prescan_item) {
    using namespace lambda::markup;
    HighlightLineSource source;
    if (!highlight_source_init(&source, src_item)) {
        if (source.owned) mem_free(source.owned);
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "parse: sourcepos 'spans' needs a non-empty string, line array or chunk array");
    }
    int64_t first = 0, last = source.count - 1;
    if (highlight_is_list(window_item) && fn_len(window_item) == 2) {
        first = highlight_list_int(window_item, 0);
        last = highlight_list_int(window_item, 1);
    }
    lam::ArrayList<BoundaryState> cache;
    HighlightLabels cached_labels;
    cached_labels.reset();
    int64_t valid = 0;
    Item states_item = highlight_map_field(prescan_item, "states");
    if (highlight_is_list(states_item)) {
        int64_t n = fn_len(states_item);
        int64_t f = BOUNDARY_STATE_FIELDS;
        for (int64_t i = 0; i + f - 1 < n; i += f) {
            BoundaryState st;
            st.restart = RestartState{(int32_t)highlight_list_int(states_item, i),      // INT_CAST_OK: state codes
                                      (int32_t)highlight_list_int(states_item, i + 1),  // INT_CAST_OK: fence char
                                      (int32_t)highlight_list_int(states_item, i + 2)}; // INT_CAST_OK: fence length
            st.link = (int32_t)highlight_list_int(states_item, i + 3);  // INT_CAST_OK: packed pre-scan state
            st.skip = (int32_t)highlight_list_int(states_item, i + 4);  // INT_CAST_OK: line count
            cache.push_back(st);
        }
        valid = highlight_int(highlight_map_field(prescan_item, "valid"), (int64_t)cache.length());
    }
    Item labels_item = highlight_map_field(prescan_item, "labels");
    if (get_type_id(labels_item) == LMD_TYPE_ARRAY) {
        for (int64_t k = 0; k < labels_item.array->length; k++) {
            Item chunk = array_get(labels_item.array, k);
            if (get_type_id(chunk) != LMD_TYPE_ARRAY) break;
            for (int64_t i = 0; i < chunk.array->length; i++) {
                size_t len = 0;
                const char* label = highlight_string_chars(array_get(chunk.array, i), &len);
                cached_labels.add(label, len);
            }
            cached_labels.close_chunk();
        }
    }

    HighlightLines lines = {&source, highlight_line_at, source.count,
                            source.starts.data(), (int64_t)source.starts.length()};
    HighlightCache given = {cache.data(), (int64_t)cache.length(), valid, &cached_labels};
    HighlightResult hl;
    bool ok = html
        ? html_highlight_window(&lines, first, last, &given, &hl)
        : markdown_highlight_window(&lines, first, last, &given, &hl);
    if (source.owned) mem_free(source.owned);
    if (!ok) {
        return runtime_error_itemf(ERR_OUT_OF_MEMORY, "parse: the highlight parse could not allocate");
    }

    // Every allocation below may collect: each array is rooted, and slots are
    // reserved before a fresh symbol is pushed so the push cannot allocate.
    RootFrame roots(8);
    Rooted<Array*> result(roots, array_plain());
    Rooted<Array*> kinds(roots, array_plain());
    Rooted<Array*> spans(roots, array_plain());
    Rooted<Array*> states(roots, array_plain());
    Rooted<Array*> labels(roots, array_plain());
    Rooted<Array*> chunk_labels(roots, nullptr);
    Rooted<Item> label_item(roots, ItemNull);
    for (size_t i = 0; i < hl.kinds.length(); i++) {
        if (!array_reserve_append_slots(kinds.get(), 1)) return ItemError;
        Symbol* sym = heap_create_symbol(hl.kinds[i].name, strlen(hl.kinds[i].name));
        array_push(kinds.get(), {.item = y2it(sym)});
    }
    for (size_t i = 0; i < hl.spans.length(); i++) {
        const MarkupSpan& span = hl.spans[i];
        array_push(spans.get(), {.item = i2it(span.kind)});
        array_push(spans.get(), {.item = i2it(span.block)});
        array_push(spans.get(), {.item = i2it(span.line)});
        array_push(spans.get(), {.item = i2it(span.col)});
        array_push(spans.get(), {.item = i2it(span.end_line)});
        array_push(spans.get(), {.item = i2it(span.end_col)});
    }
    for (size_t i = 0; i < hl.states.length(); i++) {
        array_push(states.get(), {.item = i2it(hl.states[i].restart.kind)});
        array_push(states.get(), {.item = i2it(hl.states[i].restart.a)});
        array_push(states.get(), {.item = i2it(hl.states[i].restart.b)});
        array_push(states.get(), {.item = i2it(hl.states[i].link)});
        array_push(states.get(), {.item = i2it(hl.states[i].skip)});
    }
    for (int64_t k = 0; k < hl.labels.chunks(); k++) {
        chunk_labels.set(array_plain());
        for (int64_t i = hl.labels.first[(size_t)k]; i < hl.labels.first[(size_t)k + 1]; i++) {
            const char* label = hl.labels.label(i);
            label_item.set({.item = s2it(heap_strcpy(label, (int64_t)strlen(label)))});
            array_push(chunk_labels.get(), label_item.get());
        }
        array_push(labels.get(), {.array = chunk_labels.get()});
    }
    array_push(result.get(), {.array = kinds.get()});
    array_push(result.get(), {.array = spans.get()});
    array_push(result.get(), {.array = states.get()});
    array_push(result.get(), {.item = i2it(hl.restart_line)});
    array_push(result.get(), {.array = labels.get()});
    return {.array = result.get()};
}
#endif

// latex/tex options for the TeX expansion engine (Lambda_Design_TeX_Engine): the
// names stay owned by the caller's map for the duration of the parse
static void collect_names(Map* options_map, const char* key, ArrayList* names) {
    bool is_found = false;
    Item list = _map_get((TypeMap*)options_map->type, options_map->data, key, &is_found);
    if (!is_found || get_type_id(list) != LMD_TYPE_ARRAY) return;
    Array* arr = list.array;
    for (int64_t i = 0; i < arr->length; i++) {
        Item name = array_get(arr, i);
        if (is_text_type_id(get_type_id(name))) arraylist_append(names, (void*)fn_string(name)->chars);
    }
}

static bool parse_tex_options(Map* options_map, InputParseOptions* options,
                              ArrayList* adapter_names, ArrayList* raw_names,
                              ArrayList* chaptered_names) {
    bool is_found = false;
    Item ini = _map_get((TypeMap*)options_map->type, options_map->data, "ini", &is_found);
    if (is_found && get_type_id(ini) == LMD_TYPE_BOOL) options->tex_ini = it2b(ini);
    Item base = _map_get((TypeMap*)options_map->type, options_map->data, "base", &is_found);
    if (is_found && is_text_type_id(get_type_id(base))) options->tex_base = fn_string(base)->chars;
    collect_names(options_map, "packages", adapter_names);
    options->tex_adapters = (const char* const*)adapter_names->data;
    options->tex_adapter_count = adapter_names->length;
    collect_names(options_map, "raw", raw_names);
    options->tex_raw_commands = (const char* const*)raw_names->data;
    options->tex_raw_command_count = raw_names->length;
    collect_names(options_map, "chaptered", chaptered_names);
    options->tex_chaptered = (const char* const*)chaptered_names->data;
    options->tex_chaptered_count = chaptered_names->length;
    return options->tex_ini || options->tex_base || options->tex_adapter_count ||
        options->tex_raw_command_count;
}

// GM5.1: `parse(text, g)` runs the first rule of grammar g, `parse(text, g,
// 'rule')` the named one; a rule type (`g.rule`) names its own entry. GM11: the
// third argument may instead be an options map, `{rule: 'expr', spans: true}`.
// A failure raises like every input parser's (GM5.2).
static Item fn_parse_grammar(Item str_item, Type* type, Item rule_item) {
    TypeGrammar* grammar = lambda_type_grammar(type);
    uint32_t entry = GRAMMAR_NO_RULE;
    if (grammar) {
        entry = grammar->entry_rule;
    } else if (TypeGrammarRule* rule = lambda_type_grammar_rule(type)) {
        grammar = rule->grammar;
        entry = rule->index;
    }
    if (!grammar) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH, "parse: 2nd argument must be a grammar");
    }
    bool spans = false;
    if (get_type_id(rule_item) == LMD_TYPE_MAP) {
        Map* options = rule_item.map;
        bool found = false;
        Item rule_option = _map_get((TypeMap*)options->type, options->data, "rule", &found);
        Item spans_option = _map_get((TypeMap*)options->type, options->data, "spans", &found);
        if (found && get_type_id(spans_option) != LMD_TYPE_NULL) {
            if (get_type_id(spans_option) != LMD_TYPE_BOOL) {
                return runtime_error_itemf(ERR_TYPE_MISMATCH, "parse: the spans option is a bool");
            }
            spans = it2b(spans_option);
        }
        rule_item = rule_option;
    }
    TypeId rule_type = get_type_id(rule_item);
    if (rule_type != LMD_TYPE_NULL) {
        if (!is_text_type_id(rule_type) || !lambda_type_grammar(type)) {
            return runtime_error_itemf(ERR_TYPE_MISMATCH,
                "parse: the rule is named by a symbol, after a grammar: parse(text, g, 'rule') "
                "or parse(text, g, {rule: 'rule'})");
        }
        entry = grammar_find_rule(grammar, rule_item.get_chars(), rule_item.get_len());
        if (entry == GRAMMAR_NO_RULE) {
            return runtime_error_itemf(ERR_PARSE_ERROR, "parse: grammar '%.*s' has no rule '%.*s'",
                (int)grammar->name->len, grammar->name->chars,
                (int)rule_item.get_len(), rule_item.get_chars());
        }
    }
    bool byte_input = get_type_id(str_item) == LMD_TYPE_BINARY;
    if (get_type_id(str_item) != LMD_TYPE_STRING && !byte_input) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH, "parse: 1st argument must be a string or binary, got type: %s",
            get_type_name(get_type_id(str_item)));
    }
    RootFrame roots(2);
    Rooted<Item> source(roots, str_item);
    Rooted<Item> result(roots, ItemNull);
    // grammar results are runtime values; a private parse region must not accumulate on refresh.
    Pool* parse_pool = mem_pool_create(NULL, MEM_ROLE_INPUT, "grammar.parse");
    Input* input = parse_pool ? Input::create(parse_pool) : NULL;
    if (!input) {
        if (parse_pool) mem_pool_destroy(parse_pool);
        return runtime_error_itemf(ERR_OUT_OF_MEMORY, "parse: failed to allocate grammar parser input");
    }
    Binary* binary = byte_input ? source.get().get_safe_binary() : NULL;
    const char* chars = binary ? (const char*)binary_data(binary) : source.get().get_chars();
    size_t length = binary ? binary_length(binary) : source.get().get_len();
    if (!grammar_parse(grammar, entry, input, chars, length, spans, true, byte_input)) {
        result.set(input_parse_error_item("parse", input, NULL));
        mem_pool_destroy(parse_pool);
        return result.get();
    }
    result.set(input->root);
    mem_pool_destroy(parse_pool);
    return result.get();
}

Item fn_parse3(Item str_item, Item grammar_item, Item rule_item) {
    GUARD_ERROR3(str_item, grammar_item, rule_item);
    if (get_type_id(grammar_item) != LMD_TYPE_TYPE) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "parse: the 3-argument form is parse(text, grammar, 'rule'), got type: %s",
            get_type_name(get_type_id(grammar_item)));
    }
    return fn_parse_grammar(str_item, grammar_item.type, rule_item);
}

Item copy_parsed_value(Item value);

class ScopedValueParse {
    Pool* pool_;
public:
    Input* input;
    explicit ScopedValueParse(const char* location = "parse://inline") : pool_(pool_create()), input(nullptr) {
        Url* url = pool_ ? url_parse(location) : nullptr;
        if (!url) return;
        if (!pool_add_cleanup(pool_, [](void* p) { url_destroy((Url*)p); }, url)) {
            url_destroy(url);
            return;
        }
        input = Input::create(pool_, url);
    }
    Item adopt();
    ~ScopedValueParse() { if (pool_) pool_destroy(pool_); }
    ScopedValueParse(const ScopedValueParse&) = delete;
    ScopedValueParse& operator=(const ScopedValueParse&) = delete;
};

// lazy parser values keep one native owner through their GC-visible wrappers.
struct ParsedInputOwner { Pool* pool; uint32_t refs; };
struct ParsedVirtual { ParsedInputOwner* owner; Item source; };

static void parsed_input_release(ParsedInputOwner* owner) {
    if (--owner->refs) return;
    pool_destroy(owner->pool);
    mem_free(owner);
}

class ParsedInputGuard {
    ParsedInputOwner* owner_;
public:
    explicit ParsedInputGuard(ParsedInputOwner* owner) : owner_(owner) { owner_->refs++; }
    ~ParsedInputGuard() { parsed_input_release(owner_); }
    ParsedInputGuard(const ParsedInputGuard&) = delete;
    ParsedInputGuard& operator=(const ParsedInputGuard&) = delete;
};

static Item parsed_input_adopt(ParsedInputOwner* owner, Item source);
static const VArrayOps* parsed_virtual_children(ParsedVirtual* proxy) {
    return get_type_id(proxy->source) == LMD_TYPE_VELMT
        ? &proxy->source.velmt->vtable->element.children : &proxy->source.varray->vtable->items;
}
static void* parsed_virtual_data(ParsedVirtual* proxy) {
    return ((VirtualContainer*)proxy->source.container)->data;
}
static void parsed_virtual_destroy(void* data) {
    ParsedVirtual* proxy = (ParsedVirtual*)data;
    parsed_input_release(proxy->owner);
    mem_free(proxy);
}
static VirtualOpStatus parsed_virtual_prepare(void* data, Item* error) {
    ParsedVirtual local = *(ParsedVirtual*)data;
    ParsedVirtual* proxy = &local;
    ParsedInputGuard hold(proxy->owner);
    const VArrayOps* ops = parsed_virtual_children(proxy);
    Item result = ItemNull;
    VirtualOpStatus status = ops->prepare ? ops->prepare(parsed_virtual_data(proxy), &result) : VIRTUAL_OP_OK;
    if (status == VIRTUAL_OP_ERROR) *error = parsed_input_adopt(proxy->owner, result);
    return status;
}
static int64_t parsed_virtual_count(void* data) {
    ParsedVirtual* proxy = (ParsedVirtual*)data;
    return parsed_virtual_children(proxy)->count(parsed_virtual_data(proxy));
}
enum ParsedVirtualFace { PARSED_CHILD, PARSED_TAG, PARSED_NAMESPACE, PARSED_ATTR, PARSED_KEY, PARSED_VALUE };
static VirtualOpStatus parsed_virtual_get(void* data, ParsedVirtualFace face,
        int64_t index, Item key, Item* out) {
    ParsedVirtual local = *(ParsedVirtual*)data;
    ParsedVirtual* proxy = &local;
    ParsedInputGuard hold(proxy->owner);
    Item result = ItemNull;
    void* payload = parsed_virtual_data(proxy);
    VirtualOpStatus status = VIRTUAL_OP_MISSING;
    if (face == PARSED_CHILD) status = parsed_virtual_children(proxy)->get_at(payload, index, &result);
    else {
        const VelmtOps* ops = &proxy->source.velmt->vtable->element;
        switch (face) {
        case PARSED_TAG: status = ops->tag(payload, &result); break;
        case PARSED_NAMESPACE:
            status = ops->namespace_uri ? ops->namespace_uri(payload, &result) : VIRTUAL_OP_MISSING; break;
        case PARSED_ATTR: status = ops->attrs.get(payload, key, &result); break;
        case PARSED_KEY: status = ops->attrs.key_at(payload, index, &result); break;
        case PARSED_VALUE: status = ops->attrs.value_at(payload, index, &result); break;
        default: break;
        }
    }
    if (status == VIRTUAL_OP_OK || status == VIRTUAL_OP_ERROR) {
        *out = parsed_input_adopt(proxy->owner, result);
        if (item_is_error(*out)) return VIRTUAL_OP_ERROR;
    }
    return status;
}
static const VArrayOps parsed_children = {
    parsed_virtual_count,
    [](void* p, int64_t i, Item* out) { return parsed_virtual_get(p, PARSED_CHILD, i, ItemNull, out); },
    nullptr, nullptr, parsed_virtual_prepare
};
static const VArrayVtable parsed_array_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VARRAY, {}, parsed_virtual_destroy, nullptr, nullptr}, parsed_children
};
static const VelmtVtable parsed_element_vtable = {
    {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VELMT, {}, parsed_virtual_destroy, nullptr, nullptr},
    {
        [](void* p, Item* out) { return parsed_virtual_get(p, PARSED_TAG, 0, ItemNull, out); },
        [](void* p, Item* out) { return parsed_virtual_get(p, PARSED_NAMESPACE, 0, ItemNull, out); },
        {
            [](void* p, Item key, Item* out) { return parsed_virtual_get(p, PARSED_ATTR, 0, key, out); },
            nullptr, nullptr, nullptr,
            [](void* p) -> int64_t {
                ParsedVirtual* proxy = (ParsedVirtual*)p;
                return proxy->source.velmt->vtable->element.attrs.count(parsed_virtual_data(proxy));
            },
            [](void* p, int64_t i, Item* out) { return parsed_virtual_get(p, PARSED_KEY, i, ItemNull, out); },
            [](void* p, int64_t i, Item* out) { return parsed_virtual_get(p, PARSED_VALUE, i, ItemNull, out); },
        }, parsed_children
    }
};
static Item parsed_input_adopt(ParsedInputOwner* owner, Item source) {
    TypeId type = get_type_id(source);
    if (type != LMD_TYPE_VELMT && type != LMD_TYPE_VARRAY) return copy_parsed_value(source);
    ParsedVirtual* proxy = (ParsedVirtual*)mem_alloc(sizeof(ParsedVirtual), MEM_CAT_INPUT_OTHER);
    if (!proxy) return ItemError;
    owner->refs++;
    *proxy = {owner, source};
#ifndef LAMBDA_IME_RESOURCE_IO
    // account native snapshots so abandoned lazy parses can trigger collection.
    Archive* archive = fs_node_is(source) ? fs_node_archive(source) : nullptr;
    if (archive && !heap_track_byte_storage(archive->snapshot, GC_EXTERNAL_KIND_OTHER)) {
        parsed_virtual_destroy(proxy);
        return ItemError;
    }
#endif
    VirtualContainer* native = (VirtualContainer*)source.container;
    Item result = type == LMD_TYPE_VELMT
        ? velmt_new(&parsed_element_vtable, proxy, native->host_type, native->host_data)
        : varray_new(&parsed_array_vtable, proxy, native->host_type, native->host_data);
    if (get_type_id(result) != type) { parsed_virtual_destroy(proxy); return ItemError; }
    return result;
}
#ifndef LAMBDA_IME_RESOURCE_IO
static ParsedInputOwner* parsed_input_owner(Item value) {
    TypeId type = get_type_id(value);
    VirtualContainer* proxy = (VirtualContainer*)value.container;
    return ((type == LMD_TYPE_VELMT && proxy->vtable == &parsed_element_vtable) ||
            (type == LMD_TYPE_VARRAY && proxy->vtable == &parsed_array_vtable))
        ? ((ParsedVirtual*)proxy->data)->owner : nullptr;
}
static Item parsed_input_result(Item borrowed_from, Item result) {
    ParsedInputOwner* owner = parsed_input_owner(borrowed_from);
    if (!owner) return result;
    ParsedInputGuard hold(owner);
    return parsed_input_adopt(owner, result);
}
#endif
Item ScopedValueParse::adopt() {
    if (get_type_id(input->root) != LMD_TYPE_VELMT && get_type_id(input->root) != LMD_TYPE_VARRAY)
        return copy_parsed_value(input->root);
    ParsedInputOwner* owner = (ParsedInputOwner*)mem_alloc(sizeof(ParsedInputOwner), MEM_CAT_INPUT_OTHER);
    if (!owner) return ItemError;
    *owner = {pool_, 1};
    pool_ = nullptr;
    Item result = parsed_input_adopt(owner, input->root);
    parsed_input_release(owner);
    return result;
}

// Capture only authorized resources within the selected document or package root.
static bool tex_capture_file(const SecurityIOClient* io, const char* base, const char* scope,
        const char* name, uint64_t limit, char** bytes, size_t* length, bool* missing, bool* no_base) {
    *bytes = nullptr; *length = 0; *missing = false; *no_base = false;
    if (!name || !*name || name[0] == '/' || strstr(name, "..")) return false;
    bool bundled = !strcmp(scope, "bundled");
    if (!bundled && strcmp(scope, "local")) return false;
    char* root = nullptr;
    if (bundled) {
        char* location = host_path_join(HOST_PATH_HOME, "package/doc/latex/tex");
        int32_t kind = -1; SecurityIOResult status = {};
        root = location ? input_tex_resolve_path(io, location, &kind, &status, true) : nullptr;
        mem_free(location);
        if (root && kind != SECURITY_OBJECT_DIRECTORY) { mem_free(root); root = nullptr; }
    }
    else {
        if (!base || !*base || (strstr(base, "://") && strncmp(base, "file://", 7))) {
            *missing = true; *no_base = true; return true;
        }
        const char* location = !strncmp(base, "file://", 7) ? base + 7 : base;
        int32_t kind = -1; SecurityIOResult status = {};
        char* resolved = input_tex_resolve_path(io, location, &kind, &status);
        if (!resolved) return false;
        root = kind == SECURITY_OBJECT_DIRECTORY ? resolved : file_path_dirname(resolved);
        if (root != resolved) mem_free(resolved);
    }
    if (!root) return false;
    bool absent = false;
    for (int attempt = 0; attempt < (bundled ? 2 : 1); attempt++) {
        char* dir = attempt ? file_path_join(root, "binding") : mem_strdup(root, MEM_CAT_INPUT_OTHER);
        char* joined = dir ? file_path_join(dir, name) : nullptr;
        mem_free(dir);
        int32_t kind = -1; SecurityIOResult status = {};
        char* resolved = joined ? input_tex_resolve_path(io, joined, &kind, &status) : nullptr;
        mem_free(joined);
        if (!resolved) {
            absent = status.decision == SECURITY_ALLOWED && (status.system_error == ENOENT || status.system_error == ENOTDIR);
            if (!absent) { mem_free(root); return false; }
            continue;
        }
        bool inside = input_tex_path_inside(root, resolved);
        if (!inside || kind != SECURITY_OBJECT_FILE) { mem_free(resolved); mem_free(root); return false; }
        bool ok = security_io_read_bytes(io, resolved, false, limit, MEM_CAT_INPUT_OTHER, bytes, length, &status);
        mem_free(resolved); mem_free(root);
        return ok;
    }
    mem_free(root); *missing = absent; return absent;
}

// A resource-free kernel snapshot belongs to one evaluator heap (D6.4.2).
struct TexKernelCacheEntry {
    Item preload;
    bool rooted;
};
enum TexKernelProfile { TEX_KERNEL_TEX, TEX_KERNEL_LATEX, TEX_KERNEL_MATH, TEX_KERNEL_PROFILE_COUNT };
struct TexKernelCache {
    EvalContext* owner;
    TexKernelCacheEntry entries[TEX_KERNEL_PROFILE_COUNT];
};
static const uint32_t tex_kernel_cache_owner = 0x5445584B; // TEXK

static void tex_kernel_cache_clear_entry(TexKernelCache* cache, TexKernelCacheEntry* entry) {
    if (entry->rooted) {
        heap_unregister_gc_root_for(cache->owner, &entry->preload.item);
        entry->rooted = false;
    }
    entry->preload = ItemNull;
}

static void tex_kernel_cache_clear(void* data) {
    TexKernelCache* cache = (TexKernelCache*)data;
    for (int i = 0; i < TEX_KERNEL_PROFILE_COUNT; i++)
        tex_kernel_cache_clear_entry(cache, &cache->entries[i]);
}

static void tex_kernel_cache_destroy(void* data) {
    tex_kernel_cache_clear(data); mem_free(data);
}

static TexKernelCache* tex_kernel_cache() {
    if (!context) return nullptr;
    TexKernelCache* cache = (TexKernelCache*)context_capsule_extension(context, tex_kernel_cache_owner, 1);
    if (!cache) {
        cache = (TexKernelCache*)mem_calloc(1, sizeof(*cache), MEM_CAT_EVAL);
        if (!cache) return nullptr;
        cache->owner = context;
        static const ContextCapsuleOps ops = {"tex-kernel-cache", CONTEXT_CAPSULE_LIFETIME_REALM,
            0, nullptr, tex_kernel_cache_clear, tex_kernel_cache_destroy};
        if (!context_capsule_extension_install(context, tex_kernel_cache_owner, 1, cache, &ops)) {
            mem_free(cache); return nullptr;
        }
    }
    return cache;
}

static void tex_kernel_cache_store(TexKernelCache* cache, TexKernelCacheEntry* entry, Item preload) {
    if (!entry->rooted) {
        entry->preload = ItemNull;
        if (!heap_register_gc_root_for(cache->owner, &entry->preload.item)) return;
        entry->rooted = true;
    }
    entry->preload = preload;
}

static Item parse_tex_script(Item source, Item options, const char* format, const char* base, bool captured_member) {
    // The caller's converted option may not survive allocations during a restart.
    struct BasePath {
        char* value;
        explicit BasePath(const char* path) : value(path ? mem_strdup(path, MEM_CAT_INPUT_OTHER) : nullptr) {}
        ~BasePath() { mem_free(value); }
    } base_path(base);
    if (base && !base_path.value) return ItemError;
    // The kernel and all restart state must stay visible to the precise GC.
    RootFrame roots(11);
    Rooted<Item> text(roots, source);
    Rooted<Item> settings(roots, get_type_id(options) == LMD_TYPE_MAP ? options : ItemNull);
    Rooted<Item> result(roots, ItemNull);
    Rooted<Item> scope(roots, ItemNull);
    Rooted<Item> name(roots, ItemNull);
    Rooted<Item> data(roots, ItemNull);
    Rooted<Item> base_item(roots, ItemNull);
    Rooted<Item> kernel_item(roots, ItemNull);
    Rooted<Item> preload(roots, ItemNull);
    Rooted<Item> checkpoint(roots, ItemNull);
    Rooted<Item> format_item(roots, ItemNull);
    String* format_name = heap_strcpy(format, strlen(format));
    if (!format_name) return ItemError;
    format_item.set((Item){.item = s2it(format_name)});
    if (get_type_id(text.get()) == LMD_TYPE_BINARY) {
        // use the rooted slot after allocating the format name.
        Binary* bytes = text.get().get_safe_binary();
        String* converted = heap_strcpy((const char*)binary_data(bytes), binary_length(bytes));
        if (!converted) return ItemError;
        text.set((Item){.item = s2it(converted)});
    }
    // The math input contract represents an empty source as null.
    bool ascii_math = !strcmp(format, "math-ascii");
    bool math = !strcmp(format, "math");
    if ((math || ascii_math) && !text.get().get_len()) return ItemNull;
    // math and TeX input cannot accept a literal NUL, including in file-loaded text.
    if (memchr(text.get().get_chars(), 0, text.get().get_len()))
        return runtime_error_itemf(ERR_PARSE_ERROR, "parse: Input format does not accept a literal NUL byte");
    const char* package = tex_script_parser_package(format);
    const char* host = "lambda.doc.latex.tex_engine.host";
    Runtime* runtime = context ? context->runtime : nullptr;
    if (ascii_math) {
        // asciimath shares the Script math digester without loading a TeX kernel.
        Item args[] = {text.get()};
        result.set(interp_call_package_export(runtime, package, "ascii_math", args, 1));
        return tex_read_math_reply(result.get(), "AsciiMath");
    }
    if (base_path.value) {
        String* name = heap_strcpy(base_path.value, strlen(base_path.value));
        if (!name) return ItemError;
        base_item.set((Item){.item = s2it(name)});
    }
    MapReader config = MapReader::fromItem(settings.get());
    Item ini = config.get("ini").item();
    if (get_type_id(ini) != LMD_TYPE_BOOL || !it2b(ini)) {
        char* path = host_path_join(HOST_PATH_HOME, "package/doc/latex/tex_engine/kernel.tex");
        char* bytes = nullptr; size_t length = 0;
        bool loaded = path && security_io_read_bytes(context ? eval_context_security_io(context) : nullptr,
            path, false, INPUT_TEX_RESOURCE_BYTE_LIMIT, MEM_CAT_INPUT_OTHER, &bytes, &length, nullptr);
        mem_free(path);
        if (!loaded) return runtime_error_itemf(ERR_IO_ERROR, "parse: TeX kernel unavailable or denied");
        String* kernel = heap_strcpy(bytes, length);
        mem_free(bytes);
        if (!kernel) return ItemError;
        kernel_item.set((Item){.item = s2it(kernel)});
    }
    if (math) {
        // D11.2.1: check the kernel read even on the raw path. A raw formula
        // never consumes the bytes and therefore needs no expansion snapshot.
        Item source_arg = text.get();
        result.set(interp_call_package_export(runtime, tex_math_digest_package,
            "try_raw_math", &source_arg, 1));
        if (get_type_id(result.get()) != LMD_TYPE_NULL)
            return tex_read_math_reply(result.get(), format);
    }
    Item initial[] = {settings.get(), base_item.get(), kernel_item.get(), (Item){.item = b2it(captured_member)},
        (Item){.item = b2it(!math)}};
    settings.set(interp_call_package_export(runtime, host, "host_options", initial, 5));
    if (get_type_id(settings.get()) != LMD_TYPE_MAP) return ItemError;

    // The facade compares kernel settings independently of the document's captures and path.
    TexKernelCache* cache = tex_kernel_cache();
    TexKernelProfile profile = math ? TEX_KERNEL_MATH : !strcmp(format, "tex") ? TEX_KERNEL_TEX : TEX_KERNEL_LATEX;
    TexKernelCacheEntry* cache_entry = cache ? &cache->entries[profile] : nullptr;
    if (cache_entry) {
        Item args[] = {settings.get(), (Item){.item = b2it(math)},
            cache_entry->rooted ? cache_entry->preload : ItemNull};
        preload.set(interp_call_package_export(runtime, host, "host_kernel_preload", args, 3));
        if (get_type_id(preload.get()) == LMD_TYPE_MAP)
            tex_kernel_cache_store(cache, cache_entry, preload.get());
        else preload.set(ItemNull);
    }
    const uint64_t resource_bytes = INPUT_TEX_RESOURCE_BYTE_LIMIT;
    uint64_t captured = 0; int local_files = 0; int requests = 0;
    for (;;) {
        bool expl3_requested = false;
        for (;;) {
            bool reused = get_type_id(preload.get()) == LMD_TYPE_MAP;
            Item args[] = {text.get(), settings.get(), format_item.get(), preload.get(), checkpoint.get()};
            if (math) {
                Item expanded_args[] = {text.get(), settings.get(), preload.get(), checkpoint.get()};
                result.set(interp_call_package_export(runtime, package, "host_expand_parse", expanded_args, 4));
            } else result.set(interp_call_package_export(runtime, package, "host_parse", args, 5));
            if (get_type_id(result.get()) != LMD_TYPE_MAP)
                return runtime_error_itemf(ERR_PARSE_ERROR, "parse: Script %s engine failed", format);
            Item issue = MapReader(result.get().map).get("issue").item();
            if (!is_text_type_id(get_type_id(issue)) || strcmp(issue.get_chars(), "tex-expl3-preload-needed")) break;
            if (expl3_requested || !reused) return ItemError;
            expl3_requested = true;
            // a different kernel must run the document from its initial state.
            checkpoint.set(ItemNull);
            Item prior = preload.get();
            preload.set(interp_call_package_export(runtime, host, "host_expl3_preload", &prior, 1));
            if (get_type_id(preload.get()) != LMD_TYPE_MAP) return ItemError;
            if (cache_entry && cache_entry->rooted && cache_entry->preload.item == prior.item)
                tex_kernel_cache_store(cache, cache_entry, preload.get());
        }
        MapReader reply(result.get().map);
        Item issue = reply.get("issue").item();
        if (get_type_id(issue) == LMD_TYPE_NULL) return reply.get("root").item();
        if (!is_text_type_id(get_type_id(issue)) || strcmp(issue.get_chars(), "tex-resource-needed")) {
            Item detail = reply.get("unsupported").item();
            return runtime_error_itemf(ERR_PARSE_ERROR, "parse: Script %s engine: %s%s%s", format,
                is_text_type_id(get_type_id(issue)) ? issue.get_chars() : "unsupported input",
                is_text_type_id(get_type_id(detail)) ? ": " : "",
                is_text_type_id(get_type_id(detail)) ? detail.get_chars() : "");
        }
        checkpoint.set(reply.get("checkpoint").item());
        MapReader request = reply.get("request").asMap();
        scope.set(request.get("scope").item()); name.set(request.get("name").item());
        if (!is_text_type_id(get_type_id(scope.get())) || !is_text_type_id(get_type_id(name.get())))
            return runtime_error_itemf(ERR_PARSE_ERROR, "parse: invalid TeX resource request");
        if (memchr(scope.get().get_chars(), 0, scope.get().get_len()) ||
                memchr(name.get().get_chars(), 0, name.get().get_len()))
            return runtime_error_itemf(ERR_PARSE_ERROR, "parse: TeX resource names cannot contain NUL");
        // Every retry still needs a new recorded lookup, including absent files.
        if (++requests > 20000000) return runtime_error_itemf(ERR_PARSE_ERROR, "parse: TeX resource request budget exceeded");
        char* bytes = nullptr; size_t length = 0; bool missing = false; bool no_base = false;
        bool local = !strcmp(scope.get().get_chars(), "local");
        if (!tex_capture_file(context ? eval_context_security_io(context) : nullptr, base_path.value,
                scope.get().get_chars(), name.get().get_chars(), local ? resource_bytes - captured : resource_bytes,
                &bytes, &length, &missing, &no_base))
            return runtime_error_itemf(ERR_IO_ERROR, "parse: TeX resource unavailable or denied");
        if (!missing) {
            if (local && (++local_files > INPUT_TEX_LOCAL_FILE_LIMIT || (captured += length) > resource_bytes)) {
                mem_free(bytes);
                return runtime_error_itemf(ERR_PARSE_ERROR, "parse: TeX resource budget exceeded");
            }
            if (length) data.set(heap_binary_value_from_bytes(bytes, length));
            else { String* empty = heap_strcpy("", 0); data.set(empty ? (Item){.item = s2it(empty)} : ItemError); }
            mem_free(bytes);
            if (item_is_error(data.get())) return ItemError;
        } else data.set(ItemNull);
        Item captured_args[] = {settings.get(), scope.get(), name.get(), data.get(), (Item){.item = b2it(no_base)}};
        settings.set(interp_call_package_export(runtime, host, "host_capture", captured_args, 5));
        if (get_type_id(settings.get()) != LMD_TYPE_MAP) return ItemError;
    }
}

Item fn_parse2(Item str_item, Item type) {
    GUARD_ERROR2(str_item, type);
    // symbol-to-string option conversions allocate; retain earlier conversions through parser dispatch.
    RootFrame parse_roots(4);
    Rooted<Item> parse_source_root(parse_roots, str_item);
    Rooted<Item> parse_options_root(parse_roots, type);
    Rooted<String*> parse_type_root(parse_roots, (String*)NULL);
    Rooted<String*> parse_flavor_root(parse_roots, (String*)NULL);
    if (get_type_id(type) == LMD_TYPE_TYPE &&
            (lambda_type_grammar(type.type) || lambda_type_grammar_rule(type.type))) {
        return fn_parse_grammar(str_item, type.type, ItemNull);
    }

    // parse the 2nd argument (format symbol or options map) - same logic as fn_input2
    String* type_str = NULL;
    String* flavor_str = NULL;
    bool source_positions = false;
    InputParseOptions parse_options = {};
    const InputScriptParser parser = lambda_input_script_parser(context ? context->runtime : nullptr);
    parse_options.script_parser = parser.context ? &parser : nullptr;
    // Symbol/string formats, including byte-to-text conversion, need no TeX option storage.
    struct TexNameLists {
        ArrayList* adapters;
        ArrayList* raw;
        ArrayList* chaptered;
        ~TexNameLists() {
            if (adapters) arraylist_free(adapters);
            if (raw) arraylist_free(raw);
            if (chaptered) arraylist_free(chaptered);
        }
    } names = {};
    bool highlight_spans = false;   // sourcepos: 'spans'
    Item window_item = ItemNull;
    Item prescan_item = ItemNull;

    TypeId type_id = get_type_id(type);
    if (type_id == LMD_TYPE_NULL) {
        type_str = NULL;  // auto-detect
    }
    else if (is_text_type_id(type_id)) {
        type_str = fn_string(type);
        parse_type_root.set(type_str);
    }
    else if (type_id == LMD_TYPE_MAP) {
        Map* options_map = type.map;
        bool is_found;

        // extract 'type' from map
        Item input_type = _map_get((TypeMap*)options_map->type, options_map->data, "type", &is_found);
        if (is_found && input_type.item && input_type._type_id != LMD_TYPE_NULL) {
            TypeId type_value_type = get_type_id(input_type);
            if (is_text_type_id(type_value_type)) {
                type_str = fn_string(input_type);
                parse_type_root.set(type_str);
            } else {
                return runtime_error_itemf(ERR_TYPE_MISMATCH,
                    "parse: type option must be a string or symbol, got type: %s",
                    get_type_name(type_value_type));
            }
        }

        // extract 'flavor' from map
        Item input_flavor = _map_get((TypeMap*)options_map->type, options_map->data, "flavor", &is_found);
        if (is_found && input_flavor.item && input_flavor._type_id != LMD_TYPE_NULL) {
            TypeId flavor_value_type = get_type_id(input_flavor);
            if (is_text_type_id(flavor_value_type)) {
                flavor_str = fn_string(input_flavor);
                parse_flavor_root.set(flavor_str);
            } else {
                return runtime_error_itemf(ERR_TYPE_MISMATCH,
                    "parse: flavor option must be a string or symbol, got type: %s",
                    get_type_name(flavor_value_type));
            }
        }

        // extract 'sourcepos' from map: markup blocks record their source lines
        Item input_sourcepos = _map_get((TypeMap*)options_map->type, options_map->data, "sourcepos", &is_found);
        if (is_found && input_sourcepos.item && input_sourcepos._type_id != LMD_TYPE_NULL) {
            TypeId sourcepos_type = get_type_id(input_sourcepos);
            if (is_text_type_id(sourcepos_type) &&
                str_eq_const(input_sourcepos.get_chars(), input_sourcepos.get_len(), "spans")) {
                highlight_spans = true;
                window_item = _map_get((TypeMap*)options_map->type, options_map->data, "window", &is_found);
                if (!is_found) window_item = ItemNull;
                prescan_item = _map_get((TypeMap*)options_map->type, options_map->data, "prescan", &is_found);
                if (!is_found) prescan_item = ItemNull;
            } else if (sourcepos_type != LMD_TYPE_BOOL) {
                return runtime_error_itemf(ERR_TYPE_MISMATCH,
                    "parse: sourcepos option must be a bool or 'spans', got type: %s",
                    get_type_name(sourcepos_type));
            } else {
                source_positions = it2b(input_sourcepos);
            }
        }
        Item whitespace = _map_get((TypeMap*)options_map->type, options_map->data, "preserve_whitespace", &is_found);
        if (is_found && get_type_id(whitespace) != LMD_TYPE_NULL) {
            if (get_type_id(whitespace) != LMD_TYPE_BOOL) {
                return runtime_error_itemf(ERR_TYPE_MISMATCH, "parse: preserve_whitespace option must be a bool");
            }
            parse_options.xml_preserve_whitespace = it2b(whitespace);
        }
        names.adapters = arraylist_new(8);
        names.raw = arraylist_new(8);
        names.chaptered = arraylist_new(8);
        if (!names.adapters || !names.raw || !names.chaptered)
            return runtime_error_itemf(ERR_OUT_OF_MEMORY, "parse: could not allocate format options");
        parse_tex_options(options_map, &parse_options, names.adapters, names.raw,
            names.chaptered);
    }
    else {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "parse: 2nd argument must be a format symbol or options map, got type: %s",
            get_type_name(type_id));
    }

    // Registry names are C strings; reject an option that would select a prefix.
    if (format_option_has_nul(type_str) || format_option_has_nul(flavor_str)) {
        return runtime_error_item(ERR_INVALID_OPERATION, "parse: format options cannot contain NUL", NULL);
    }

    if (highlight_spans) {
#ifdef LAMBDA_IME_RESOURCE_IO
        return runtime_error_itemf(ERR_INVALID_OPERATION, "parse: highlighting is unavailable in this build");
#else
        bool html = type_str && strcmp(type_str->chars, "html") == 0;
        if (!html && (!type_str || strcmp(type_str->chars, "markdown") != 0)) {
            return runtime_error_itemf(ERR_TYPE_MISMATCH, "parse: sourcepos 'spans' supports types 'markdown' and 'html'");
        }
        return fn_parse_highlight_spans(html, str_item, window_item, prescan_item);
#endif
    }

    str_item = parse_source_root.get();
    // captured ZIP members are values: parsing them never reacquires their source (S12.4.1v2).
#ifndef LAMBDA_IME_RESOURCE_IO
    if (fs_node_is(str_item)) {
        Item result = parse_captured_input(str_item, type_str, flavor_str,
            parse_options_root.get(), parse_options.script_parser);
        return result;
    }
#endif

    TypeId str_type = get_type_id(str_item);
    if (str_type != LMD_TYPE_STRING && str_type != LMD_TYPE_BINARY) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "parse: 1st argument must be text, immutable bytes, or a captured ZIP member, got type: %s",
            get_type_name(str_type));
    }
    String* str = str_type == LMD_TYPE_STRING ? str_item.get_safe_string() : nullptr;
    Binary* binary = str_type == LMD_TYPE_BINARY ? str_item.get_safe_binary() : nullptr;
    if (!str && !binary) {
        return runtime_error_itemf(ERR_INVALID_STATE, "parse: string value is unavailable");
    }
    // Only a complete canonical unsigned JSON integer in the immediate
    // domain needs no Input. Leave -0, promotion, options and diagnostics
    // to the JSON reader (including leading zeroes and trailing bytes).
    if (str && str->len && is_text_type_id(type_id) && type_str &&
            str_eq_const(type_str->chars, type_str->len, "json") &&
            str->chars[0] >= '0' && str->chars[0] <= '9' &&
            (str->len == 1 || str->chars[0] != '0')) {
        const char* end = nullptr;
        int64_t number;
        if (str_to_int64(str->chars, str->len, &number, &end) &&
                end == str->chars + str->len && number <= INT53_MAX)
            return {.item = i2it(number)};
    }
    if (type_str && (!strcmp(type_str->chars, "tex") || !strcmp(type_str->chars, "latex") ||
            !strcmp(type_str->chars, "latex-ts"))) {
        return parse_tex_script(parse_source_root.get(), parse_options_root.get(), type_str->chars, parse_options.tex_base);
    }
    const char* script_math = type_str
        ? input_math_script_format(type_str->chars, flavor_str ? flavor_str->chars : nullptr) : nullptr;
    if (script_math) {
        return parse_tex_script(parse_source_root.get(), parse_options_root.get(), script_math, parse_options.tex_base);
    }
    const char* layer = usd_layer_format(type_str, nullptr);
    bool crate = is_usdc_binary(binary);
    if (layer && !strcmp(layer, "usdc") && !crate)
        return runtime_error_itemf(ERR_PARSE_ERROR, "USDC: expected PXR-USDC bytes");
    if (crate && (layer || !type_str || !strcmp(type_str->chars, "auto"))) {
        Item bytes = parse_source_root.get();
        return interp_call_package_export(context->runtime, "lambda.scene.usdc", "decode", &bytes, 1);
    }
    // plain text has no parser state or Input-owned objects to retain.
    if (type_str && strcmp(type_str->chars, "text") == 0) {
        RootFrame roots(1);
        Rooted<Item> source(roots, str_item);
        String* text = heap_strcpy(str ? str->chars : (const char*)binary_data(binary),
            str ? str->len : binary_length(binary));
        return text ? (Item){.item = s2it(text)} : ItemError;
    }

    ScopedValueParse owner;
    if (!owner.input) return runtime_error_itemf(ERR_OUT_OF_MEMORY, "parse: could not create value parser");
    parse_options.source_positions = source_positions;
    parse_options.io = context ? eval_context_security_io(context) : nullptr;
    const char* deferred_tex_type = nullptr;
    if (!input_parse_source_n(owner.input, str ? str->chars : (const char*)binary_data(binary),
            str ? str->len : binary_length(binary), type_str, flavor_str, &parse_options, &deferred_tex_type))
        return runtime_error_itemf(ERR_OUT_OF_MEMORY, "parse: could not initialize value parser");
    if (owner.input->parse_failed || get_type_id(owner.input->root) == LMD_TYPE_ERROR)
        return input_parse_error_item("parse", owner.input, type_str);
    if (deferred_tex_type)
        return parse_tex_script(parse_source_root.get(), parse_options_root.get(), deferred_tex_type,
            parse_options.tex_base);
    return owner.adopt();
}

Item fn_parse1(Item str_item) {
    return fn_parse2(str_item, ItemNull);
}

Item fn_parse_html_fragment1(Item str_item) {
#ifdef LAMBDA_IME_RESOURCE_IO
    (void)str_item;
    return runtime_error_itemf(ERR_INVALID_OPERATION, "parse_html_fragment is unavailable in this build");
#else
    GUARD_ERROR1(str_item);

    // HTML fragment parsing is non-admissive: null is reserved for a valid
    // absence, not for a rejected argument or failed parser allocation.
    TypeId str_type = get_type_id(str_item);
    if (str_type != LMD_TYPE_STRING) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "parse_html_fragment: argument must be a string, got type: %s",
            get_type_name(str_type));
    }

    String* str = str_item.get_safe_string();
    if (!str) {
        return runtime_error_itemf(ERR_INVALID_STATE,
            "parse_html_fragment: string value is unavailable");
    }

    ScopedValueParse owner("parse://html-fragment");
    Input* input = owner.input;
    if (!input) return runtime_error_itemf(ERR_OUT_OF_MEMORY,
        "parse_html_fragment: failed to allocate parser input");

    Html5Parser* parser = html5_fragment_parser_create(input->pool, input->arena, input);
    Html5ParserScope parser_scope(parser);
    if (!parser) {
        return runtime_error_itemf(ERR_OUT_OF_MEMORY,
            "parse_html_fragment: failed to allocate HTML fragment parser");
    }
    if (!html5_fragment_parse(parser, str->chars)) {
        return runtime_error_itemf(ERR_PARSE_ERROR,
            "parse_html_fragment: failed to parse the HTML fragment");
    }

    Element* fragment = html5_fragment_get_body(parser);
    input->root = fragment ? Item{.element = fragment} : ItemNull;
    if (!fragment) {
        return runtime_error_itemf(ERR_PARSE_ERROR,
            "parse_html_fragment: parser produced no fragment body");
    }
    return owner.adopt();
#endif
}

extern "C" String* format_data(Item item, String* type, String* flavor, Pool *pool);
bool format_gltf_bytes(Item root_item, bool binary, struct StrBuf* out, const char** error);

// D7.6.1: format returns an Item, so a failure is an error value, never text.
// It returned String*: an error operand became the text "<error>" on both
// tiers, and a bad format argument's NULL read as error on T0 but null on the
// JIT (LR07-18).
Item fn_format2(Item item, Item type) {
    // an error operand is the result (S7.10.4)
    if (get_type_id(item) == LMD_TYPE_ERROR) return item;
    if (get_type_id(type) == LMD_TYPE_ERROR) return type;
    // datetime formatting: format(dt) or format(dt, pattern)
    TypeId item_type_id = get_type_id(item);
    if (item_type_id == LMD_TYPE_DTIME) {
        DateTime dt = item.get_datetime();
        StrBuf* buf = strbuf_new();
        TypeId type_id = get_type_id(type);

        if (type_id == LMD_TYPE_NULL) {
            // default: ISO 8601 format
            datetime_format_lambda(buf, &dt);
        }
        else if (is_text_type_id(type_id)) {
            const char* pattern_chars = type.get_chars();
            size_t pattern_length = type.get_len();
            // check for named format presets
            if (str_eq_const(pattern_chars, pattern_length, "iso") ||
                str_eq_const(pattern_chars, pattern_length, "iso8601")) {
                datetime_format_iso8601(buf, &dt);
            }
            else if (str_eq_const(pattern_chars, pattern_length, "date")) {
                // format date portion only: YYYY-MM-DD
                datetime_format_pattern(buf, &dt, "YYYY-MM-DD");
            }
            else if (str_eq_const(pattern_chars, pattern_length, "time")) {
                // format time portion only: HH:mm:ss
                datetime_format_pattern(buf, &dt, "HH:mm:ss");
            }
            else {
                // custom pattern format
                datetime_format_pattern_n(buf, &dt, pattern_chars, pattern_length);
            }
        }
        else {
            log_error("format: datetime format must be a string pattern, got type: %s", get_type_name(type_id));
            datetime_format_lambda(buf, &dt);
        }

        size_t len = buf->length;
        String* result = heap_strcpy(buf->str, len);
        strbuf_free(buf);
        return (Item){.item = s2it(result)};
    }

    TypeId type_id = get_type_id(type);
    // converting symbol options allocates: root the source and each option before
    // converting the next, including the options map itself (D6.3.3).
    RootFrame format_roots(5);
    Rooted<Item> source(format_roots, item);
    Rooted<String*> rooted_type(format_roots, nullptr);
    Rooted<String*> rooted_flavor(format_roots, nullptr);
    Rooted<Item> rooted_options(format_roots, type);
    Rooted<Item> script_target(format_roots, ItemNull);

    if (type_id == LMD_TYPE_NULL) {
        rooted_type.set(nullptr);  // use default
    }
    else if (is_text_type_id(type_id)) {
        // Legacy behavior: type is a simple string or symbol
        rooted_type.set(fn_string(rooted_options.get()));
    }
    else if (type_id == LMD_TYPE_MAP) {
        log_debug("format type is a map");
        // New behavior: type is a map with options
        Map* options_map = type.map;

        // Extract 'type' from map
        bool is_found;
        Item format_type = _map_get((TypeMap*)options_map->type, options_map->data, "type", &is_found);
        if (!is_found || !format_type.item || format_type._type_id == LMD_TYPE_NULL) { // missing 'type' key
            rooted_type.set(nullptr);
        } else {
            TypeId type_value_type = get_type_id(format_type);
            if (is_text_type_id(type_value_type)) {
                rooted_type.set(fn_string(format_type));
            }
            else {
                log_debug("format type must be a string or symbol, got type: %s", get_type_name(type_value_type));
                // todo: push error
                rooted_type.set(nullptr);  // format type ignored
            }
        }

        // Extract 'flavor' from map
        options_map = rooted_options.get().map;
        Item format_flavor = _map_get((TypeMap*)options_map->type, options_map->data, "flavor", &is_found);
        if (!is_found || !format_flavor.item || format_flavor._type_id == LMD_TYPE_NULL) { // missing 'flavor' key
            rooted_flavor.set(nullptr);
        } else {
            TypeId flavor_value_type = get_type_id(format_flavor);
            if (is_text_type_id(flavor_value_type)) {
                rooted_flavor.set(fn_string(format_flavor));
            }
            else {
                log_debug("format flavor must be a string or symbol, got type: %s", get_type_name(flavor_value_type));
                // todo: push error
                rooted_flavor.set(nullptr);  // format flavor ignored
            }
        }
    }
    else {
        return runtime_error_itemf(ERR_FORMAT_ERROR,
            "format: the format must be a string, symbol, or map, got %s", get_type_name(type_id));
    }

    if (format_option_has_nul(rooted_type.get()) || format_option_has_nul(rooted_flavor.get())) {
        return runtime_error_item(ERR_FORMAT_ERROR, "format: format options cannot contain NUL", NULL);
    }
    log_debug("format item type: %s, flavor: %s", rooted_type.get() ? rooted_type.get()->chars : "null",
        rooted_flavor.get() ? rooted_flavor.get()->chars : "null");
    ScriptFormatRoute route = script_format_route(rooted_type.get() ? rooted_type.get()->chars : nullptr,
        rooted_flavor.get() ? rooted_flavor.get()->chars : nullptr);
    // Scene3D authoring uses the package bindings. Parsed layers and standalone
    // NURBS keep the native codec route, including calls from the adapter.
    const char* requested = rooted_type.get() ? rooted_type.get()->chars : nullptr;
    if (requested && !strcmp(requested, "usdc")) {
        if (get_type_id(source.get()) == LMD_TYPE_ELEMENT &&
                ItemReader(source.get().to_const()).asElement().hasTag("usdLayer")) {
            Item layer = source.get();
            return interp_call_package_export(context->runtime, "lambda.scene.usdc", "encode", &layer, 1);
        }
        route = {"lambda.scene.usd", "usdc", "type"};
    }
    if (requested && (!strcmp(requested, "usda") || !strcmp(requested, "usdz")) &&
            get_type_id(source.get()) == LMD_TYPE_ELEMENT) {
        auto node = ItemReader(source.get().to_const()).asElement();
        if (!node.hasTag("geometry") && !node.hasTag("usdLayer") && !node.hasTag("usdPackage"))
            route = {"lambda.scene.usd", !strcmp(requested, "usda") ? "usda" : "usdz", "type"};
    }
    if (route.target) {
        // Package evaluation can allocate; keep all arguments precisely rooted (D6.3.3).
        String* target_string = heap_strcpy(route.target, strlen(route.target));
        script_target.set(Item{.item = s2it(target_string)});
        Item args[3] = {source.get(), script_target.get(),
            type_id == LMD_TYPE_MAP ? rooted_options.get() : ItemNull};
        return interp_call_package_export(context->runtime,
            route.package, "format_native", args, 3);
    }
    const char* type_name = rooted_type.get() ? rooted_type.get()->chars : nullptr;
    bool usd = type_name && (!strcmp(type_name, "usda") || !strcmp(type_name, "usdz"));
    if (usd || (type_name && (!strcmp(type_name, "gltf") || !strcmp(type_name, "glb")))) {
#ifdef LAMBDA_IME_RESOURCE_IO
        return runtime_error_itemf(ERR_FORMAT_ERROR, "format: %s is unavailable in this build", type_name);
#else
        // GLB is bytes, and an unsupported scene construct deserves its own message.
        StrBuf* bytes = strbuf_new(); const char* reason = nullptr;
        bool binary = !strcmp(type_name, "glb") || !strcmp(type_name, "usdz");
        bool ok = (usd ? format_runtime_usd : format_gltf_bytes)(source.get(), binary, bytes, &reason);
        Item output = ItemError;
        if (!ok) output = runtime_error_itemf(ERR_FORMAT_ERROR, "format: %s export: %s", usd ? "USD" : "glTF", reason);
        else if (binary) output = (Item){.item = x2it(heap_binary_from_bytes(bytes->str, (int64_t)bytes->length))};
        else output = (Item){.item = s2it(heap_strcpy(bytes->str, bytes->length))};
        strbuf_free(bytes); return output;
#endif
    }
    JsonFormatOptions json_options = {false, 2};
    const JsonFormatOptions* selected_json_options = NULL;
    if (type_id == LMD_TYPE_MAP && type_name && strcmp(type_name, "json") == 0) {
        // Keep option decoding outside the writer; the source/options stay rooted.
        bool found = false;
        Map* options = rooted_options.get().map;
        Item compact = _map_get((TypeMap*)options->type, options->data, "compact", &found);
        if (found) {
            if (get_type_id(compact) != LMD_TYPE_BOOL)
                return runtime_error_itemf(ERR_FORMAT_ERROR, "format: compact must be bool");
            json_options.compact = compact.bool_val != 0;
        }
        Item indent = _map_get((TypeMap*)options->type, options->data, "indent", &found);
        if (found) {
            int64_t width = 0;
            if (!lambda_item_to_int64_exact(indent, &width) || width < 0 || width > INT_MAX)
                return runtime_error_itemf(ERR_FORMAT_ERROR, "format: indent must be a non-negative integer");
            json_options.indent_width = (int)width;
            if (!width) json_options.compact = true;
        }
        selected_json_options = &json_options;
    }
    // the formatter's staging result ends after the GC-owned return copy.
    ScopedFormatPool output_owner("runtime.format");
    if (!output_owner.get()) return runtime_error_itemf(ERR_OUT_OF_MEMORY,
        "format: could not allocate output owner");
    String* result = format_data_with_json_options(source.get(), rooted_type.get(),
        rooted_flavor.get(), output_owner.get(), selected_json_options);
    if (!result) {
        return runtime_error_itemf(ERR_FORMAT_ERROR, "format: could not format a %s value",
            get_type_name(get_type_id(item)));
    }
    // re-allocate as GC-tracked string (format_data uses pool directly, no GCHeader)
    return (Item){.item = s2it(heap_strcpy(result->chars, result->len))};
}

Item fn_format1(Item item) {
    return fn_format2(item, ItemNull);
}

// A positional selection by array needs a sequence face. Text is left out: a
// positional selection keeps its kind (S7.1.2) and a gather over it is unruled.
static bool index_source_has_sequence_face(TypeId type_id) {
    return type_id == LMD_TYPE_ARRAY || type_id == LMD_TYPE_ARRAY_NUM ||
        type_id == LMD_TYPE_VARRAY || type_id == LMD_TYPE_RANGE ||
        type_id == LMD_TYPE_ELEMENT || type_id == LMD_TYPE_VELMT;
}

// A bool array is a mask; any other array key is an index array.
static bool index_array_is_mask(Item index_array) {
    if (get_type_id(index_array) == LMD_TYPE_ARRAY_NUM)
        return index_array.array_num->get_elem_type() == ELEM_BOOL;
    Array* arr = index_array.array;
    if (!arr || arr->length == 0) return false;
    for (int64_t i = 0; i < arr->length; i++) {
        if (get_type_id(array_item_read(arr, i)) != LMD_TYPE_BOOL) return false;
    }
    return true;
}

// S8.2.4v3: a positional selection by array is NumPy's and always yields an
// array. An index array is a batch of scalar reads that keeps its own length
// -- `a[[1, 3, 9]]` is `[a[1], a[3], null]` -- each position reading as `a[i]`
// does, so one out of range, negative, fractional or not a number is null
// (S7.1.1v3, S7.2.1, S8.2.1v4); a nested index array selects again, so the
// result keeps the index array's shape. A mask selects the positions it marks.
static Item fn_index_select(Item source, Item index_array) {
    bool mask = index_array_is_mask(index_array);
    int64_t count = fn_seq_count(index_array);
    RootFrame roots(3);
    Rooted<Item> rooted_source(roots, source);
    Rooted<Item> rooted_index(roots, index_array);
    Rooted<Array*> rooted_out(roots, array_plain());
    for (int64_t i = 0; i < count; i++) {
        Item key = item_at(rooted_index.get(), i);
        TypeId key_type = get_type_id(key);
        Item value = ItemNull;
        if (mask) {
            if (key_type != LMD_TYPE_BOOL || !key.bool_val) continue;
            value = fn_index(rooted_source.get(), (Item){.item = i2it(i)});
        } else if (is_numeric_type_id(key_type) || key_type == LMD_TYPE_ARRAY ||
                key_type == LMD_TYPE_ARRAY_NUM) {
            value = fn_index(rooted_source.get(), key);
        }
        array_push_verbatim(rooted_out.get(), value);
    }
    return seq_finish_array({.array = rooted_out.get()});
}

// generic field access function for any type
Item fn_index(Item item, Item index_item) {
    // computed error metadata uses the same member path as dot access; other
    // keys preserve the failure (S7.4.4, S8.2.1v4, S7.9.3).
    TypeId item_type = get_type_id(item);
    if (item_type == LMD_TYPE_ERROR) return fn_member(item, index_item);
    if (item_is_error(index_item)) return index_item;
    if (item_type == LMD_TYPE_NULL) {
        return ItemNull;
    }
    if (item_type != LMD_TYPE_PATH && get_type_id(index_item) == LMD_TYPE_PATH)
        return follow_relative_path(item, index_item.path);
    if (item_type == LMD_TYPE_VMAP) {
        // S8.2.4v3: a type key is a query on every container, a VMap included;
        // taken as a map key it read `null` for `m[int]`
        if (get_type_id(index_item) == LMD_TYPE_TYPE) return fn_child_query(item, index_item);
        // VMap integer-looking keys are still map keys, not sequence offsets.
        VMap* vm = item.vmap;
        // Host-backed VMaps resolve through their host hook without a storage
        // vtable; rejecting them here made callback metadata appear absent.
        if (vm && (vm->host_type || vm->vtable)) return vmap_get_by_item(vm, index_item);
        return ItemNull;
    }
    if (item_type == LMD_TYPE_PATH) return fn_path_key(item, index_item);

    // Arithmetic-derived semantic integers are decimal-backed Items. Sequence
    // access must consume their exact value instead of rejecting the storage tag.
    int64_t index = -1;
    if (lambda_item_to_int64_exact(index_item, &index)) {
        // Numeric keys are positional only for indexable faces. Sending a
        // numeric key to item_at for a map/object used to log an unsupported
        // type even though S7.1.1v2 requires a quiet null read.
        switch (item_type) {
        case LMD_TYPE_ARRAY:
        case LMD_TYPE_ARRAY_NUM:
        case LMD_TYPE_VARRAY:
        case LMD_TYPE_RANGE:
        // S8.2.1v3: a nominal value exposes the same two faces as its
        // structural kind, so an IntKey selects a content child here rather
        // than reading as null.
        case LMD_TYPE_ELEMENT:
        case LMD_TYPE_VELMT:
        case LMD_TYPE_STRING:
        case LMD_TYPE_SYMBOL:
        case LMD_TYPE_BINARY:
        case LMD_TYPE_VMAP:
            return item_at(item, index);
        default:
            return ItemNull;
        }
    }

    TypeId index_type = get_type_id(index_item);
    switch (index_type) {
    case LMD_TYPE_STRING:  case LMD_TYPE_SYMBOL:
        return fn_member(item, index_item);
    default: {
        // check for type value (pointer-based, so _type_id is 0)
        if (index_type == LMD_TYPE_TYPE) {
            return fn_child_query(item, index_item);
        }
        // range index: s[i to j] → slice(item, start, end+1)
        if (index_type == LMD_TYPE_RANGE) {
            Range* rng = index_item.range;
            if (rng) {
                if (rng->is_char) {
                    log_error("fn_index: character ranges cannot be used as slice bounds");
                    return ItemError;
                }
                Item start_it = {.item = i2it(rng->start)};
                Item end_it = {.item = i2it(rng->end + 1)}; // range end is inclusive, slice end is exclusive
                return fn_slice(item, start_it, end_it);
            }
            return ItemNull;
        }
        // boolean mask index: arr[mask] — select elements where mask is true
        if (index_type == LMD_TYPE_ARRAY_NUM && item_type == LMD_TYPE_ARRAY_NUM &&
                index_array_is_mask(index_item)) {
            return fn_mask_index(item, index_item);
        }
        // S8.2.4v3: any other array key is a positional selection
        if ((index_type == LMD_TYPE_ARRAY || index_type == LMD_TYPE_ARRAY_NUM) &&
                index_source_has_sequence_face(item_type)) {
            return fn_index_select(item, index_item);
        }
        log_debug("invalid index type %d", index_item._type_id);
        return ItemNull;
    }
    }

    return ItemNull;
}

// All dynamic member stores enter through this boundary so a key-domain
// mismatch cannot be truncated into index zero (or silently dropped by a map
// setter). Reads remain total in fn_index; writes are hard language errors.
static Item virtual_member_write_result(VirtualOpStatus status, Item result,
        const char* face, bool indexed, int64_t index) {
    if (status == VIRTUAL_OP_OK) return ItemNull;
    if (status == VIRTUAL_OP_ERROR) {
        return item_is_error(result) ? result : ItemError;
    }
    if (status == VIRTUAL_OP_MISSING) {
        if (indexed) {
            return runtime_error_itemf(ERR_INDEX_OUT_OF_BOUNDS,
                "%s write index %lld is out of bounds", face, (long long)index);
        } else {
            return runtime_error_itemf(ERR_TYPE_MISMATCH, "%s does not accept this key", face);
        }
    } else {
        return runtime_error_itemf(ERR_TYPE_MISMATCH, "%s is read-only", face);
    }
}

Item fn_index_set(Item item, Item key, Item value) {
    TypeId item_type = get_type_id(item);
    if (item_type == LMD_TYPE_ERROR) return item;

    if (item_type == LMD_TYPE_VMAP) {
        // VMap's established hash backend accepts arbitrary Item keys. Keep
        // that ABI while the new VArray/Velmt carriers enforce face-specific
        // key domains (D9.5.5).
        return vmap_set(item, key, value);
    }

    int64_t index = 0;
    bool has_index_key = lambda_item_to_int64_exact(key, &index);
    bool has_name_key = is_text_type_id(get_type_id(key));

    if (item_type == LMD_TYPE_ARRAY || item_type == LMD_TYPE_ARRAY_NUM) {
        if (!has_index_key) {
            return runtime_error_itemf(ERR_TYPE_MISMATCH,
                "invalid sequence member write: key must be an exact non-negative integer");
        }
        return fn_array_set(item.array, index, value);
    }
    if (item_type == LMD_TYPE_VARRAY) {
        if (!has_index_key || index < 0) {
            return runtime_error_itemf(ERR_TYPE_MISMATCH,
                "invalid virtual array member write: key must be an exact non-negative integer");
        }
        Item result = ItemNull;
        VirtualOpStatus status = varray_set(item.varray, index, value, &result);
        return virtual_member_write_result(status, result, "virtual array", true, index);
    }
    if (item_type == LMD_TYPE_ELEMENT) {
        if (has_index_key) return fn_array_set(item.array, index, value);
        if (has_name_key) return fn_map_set(item, key, value);
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "invalid element member write: key must be an exact integer or string/symbol");
    }
    if (item_type == LMD_TYPE_VELMT) {
        Item result = ItemNull;
        if (has_index_key && index >= 0) {
            VirtualOpStatus status = velmt_child_set(item.velmt, index, value, &result);
            return virtual_member_write_result(status, result,
                "virtual element child face", true, index);
        }
        if (has_name_key) {
            if (virtual_host_member_set(item, key, value, &result)) {
                return item_is_error(result) ? result : ItemNull;
            }
            VirtualOpStatus status = velmt_attr_set(item.velmt, key, value, &result);
            return virtual_member_write_result(status, result,
                "virtual element attribute face", false, 0);
        }
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "invalid virtual element member write: key must be an exact non-negative integer or string/symbol");
    }
    if (item_type == LMD_TYPE_MAP) {
        if (has_name_key) return fn_map_set(item, key, value);
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "invalid named member write: key must be string or symbol");
    }
    return runtime_error_itemf(ERR_TYPE_MISMATCH,
        "invalid member write: base has no writable member face");
}

int64_t fn_int64_index(Item item) {
    int64_t value = INT64_MIN;
    return lambda_item_to_int64_exact(item, &value) ? value : INT64_MIN;
}

// A multi-key read of anything but a typed array is an invalid member read,
// which is null (S7.1.1v3). Both tiers check here: array_num_at_nd reads the
// N-D flag from the Container header, which a String or other non-container
// payload does not have.
Item fn_index_nd(Item item, int ndim, int64_t* indices) {
    if (get_type_id(item) != LMD_TYPE_ARRAY_NUM) return ItemNull;
    return array_num_at_nd(item.array_num, ndim, indices);
}

// S12.3.3v2: the one method walk — own methods, then the base chain. Shared by
// the ANY lane (fn_member) and the static lane (item_attr) so a bare `obj.m`
// cannot resolve differently depending on which lane compiled the access.
extern "C" const TypeMethod* lambda_object_find_method(const TypeObject* type,
        const char* key) {
    // D3.1.1 phase 2: methods hang off the nominal RECORD, so the walk is the
    // record's base chain — the shape's own kind no longer participates.
    const TypeNominal* record = type_nominal_record((const Type*)type);
    for (const TypeNominal* t = record; t; t = t->base) {
        for (const TypeMethod* m = t->methods; m; m = m->next) {
            if (m->name && m->name->str && key && strcmp(m->name->str, key) == 0) return m;
        }
    }
    return NULL;
}

static Item object_environment_storage(bool create) {
    if (!context || !context->heap) return ItemError;
    if (context->heap->object_environments_root)
        return {.item = context->heap->object_environments_root};
    if (!create) return ItemNull;
    RootFrame roots(1);
    Rooted<Item> shape(roots, map_literal_begin());
    if (get_type_id(shape.get()) != LMD_TYPE_MAP) return ItemError;
    Item storage = native_collection_create((TypeMap*)shape.get().map->type,
        context->pool, NATIVE_COLLECTION_MAP, true);
    if (get_type_id(storage) != LMD_TYPE_MAP) return ItemError;
    context->heap->object_environments_root = storage.item;
    return storage;
}

static Item object_environment_get(Item owner) {
    if (!context || !context->heap || !context->heap->object_environments_root) return ItemNull;
    Item storage = {.item = context->heap->object_environments_root};
    NativeCollectionNode* node = native_collection_find_node(native_collection_data(storage), owner);
    Item table = native_collection_node_raw_item(node, NATIVE_COLLECTION_NODE_VALUE);
    return get_type_id(table) == LMD_TYPE_MAP ? table : ItemNull;
}

Item lambda_object_copy_environment(Item destination, Item source) {
    if (!context || !context->heap || !context->heap->object_environments_root) return destination;
    RootFrame roots(3);
    Rooted<Item> target(roots, destination), original(roots, source);
    Rooted<Item> table(roots, object_environment_get(original.get()));
    if (get_type_id(table.get()) != LMD_TYPE_MAP) return target.get();
    // declaration/instance snapshots share immutable method environments;
    // later declaration additions detach their private table (S9.1.4v2).
    cow_mark_shared(table.get());
    Item storage = {.item = context->heap->object_environments_root};
    return native_collection_set(native_collection_data(storage), target.get(), table.get())
        ? target.get() : ItemError;
}

Item lambda_object_type_value(Item type, Item base) {
    RootFrame roots(3);
    Rooted<Item> declared(roots, type), parent(roots, base), result(roots, ItemNull);
    if (get_type_id(declared.get()) != LMD_TYPE_TYPE) return ItemError;
    result.set(lambda_type_value_from_contract(runtime_boundary_unwrap_type(declared.get().type)));
    if (get_type_id(result.get()) == LMD_TYPE_ERROR) return result.get();
    return lambda_object_copy_environment(result.get(), parent.get());
}

Item lambda_object_capture_method(Item type, const char* name, Item function) {
    RootFrame roots(5);
    Rooted<Item> owner(roots, type), captured(roots, function);
    Rooted<Item> table(roots, object_environment_get(owner.get())), key(roots, ItemNull);
    Rooted<Item> storage(roots, object_environment_storage(true));
    if (get_type_id(storage.get()) != LMD_TYPE_MAP || !name ||
            get_type_id(captured.get()) != LMD_TYPE_FUNC) return ItemError;
    table.set(get_type_id(table.get()) == LMD_TYPE_MAP
        ? cow_prepare_write(table.get()) : map_literal_begin());
    if (get_type_id(table.get()) != LMD_TYPE_MAP) return ItemError;
    String* string = heap_create_name(name);
    if (!string) return ItemError;
    key.set({.item = s2it(string)});
    Item stored = fn_map_set(table.get(), key.get(), captured.get());
    if (get_type_id(stored) == LMD_TYPE_ERROR) return stored;
    return native_collection_set(native_collection_data(storage.get()), owner.get(), table.get())
        ? owner.get() : ItemError;
}

static Item lambda_bind_object_method(const TypeMethod* method, Item self) {
    RootFrame roots(4);
    Rooted<Item> receiver(roots, self);
    Rooted<Item> captured(roots, ItemNull);
    Rooted<void*> environment(roots, (void*)NULL);
    Rooted<Function*> result(roots, (Function*)NULL);
    // a saved fn method owns a receiver snapshot; pn methods retain the
    // caller's already-detached writable receiver (S12.3.3v2/S9.3.1).
    if (!method->is_proc) receiver.set(cow_capture_value(receiver.get()));
    // A method carries a compiled entry only once it has been JIT-compiled;
    // under T0 it has an AST definition instead. Binding used to require
    // compiled_fn, so a bare `obj.m` read null on the interpreter tier while
    // `obj.m()` worked — the call path builds the interpreted closure itself.
    if (!method->compiled_fn) {
        Function* interpreted = interp_bind_object_method(method, receiver.get());
        if (!interpreted) return ItemNull;
        return {.item = (uint64_t)(uintptr_t)interpreted};
    }
    int captures = method->ast_def ? ast_function_capture_count(method->ast_def) : 0;
    void* bound_environment = (void*)(uintptr_t)receiver.get().item;
    if (captures) {
        captured.set(object_environment_get(receiver.get()));
        captured.set(get_type_id(captured.get()) == LMD_TYPE_MAP
            ? item_attr(captured.get(), method->name->str) : ItemNull);
        if (get_type_id(captured.get()) != LMD_TYPE_FUNC ||
                captured.get().function->def != method->ast_def)
            return runtime_error_itemf(ERR_TYPE_MISMATCH, "method '%s' has no lexical environment", method->name->str);
        // the bound environment owns the receiver and the declaring Function;
        // that Function already owns all of its exact captured slots (D6.1.1).
        environment.set(heap_calloc_closure_env(2 * sizeof(Item)));
        if (!environment.get()) return ItemError;
        owned_item_slot_store((Item*)environment.get(), 2, 0, receiver.get());
        owned_item_slot_store((Item*)environment.get(), 2, 1, captured.get());
        bound_environment = environment.get();
    }
    result.set(to_closure_named(method->compiled_fn, method->arity,
        bound_environment, method->compiled_name));
    Function* bound = result.get();
    if (!bound) return ItemError;
    bound->method = method;
    if (captures) bound->closure_field_count = 2;
    // A method table keeps raw code, so reattach its TypeFunc when rebuilding
    // the bound closure; dynamic dispatch needs it to validate and marshal calls.
    lambda_function_set_type(bound, method->fn_type);
    lambda_function_mark_mir_context_abi(bound);
    if (method->is_proc) {
        lambda_function_mark_lambda_boxed_procedure(bound);
    } else {
        lambda_function_mark_lambda_boxed_function(bound);
    }
    return {.item = (uint64_t)(uintptr_t)bound};
}

Item lambda_object_prepare_method_call(Item callable, Item* root,
        const Item* keys, int64_t count) {
    if (get_type_id(callable) != LMD_TYPE_FUNC || !callable.function->method ||
            !callable.function->method->is_proc) return callable;
    if (!root) return runtime_error_itemf(ERR_IMMUTABLE_ASSIGNMENT,
        "mutating method requires a writable receiver place");
    RootFrame roots(3);
    Rooted<Item> function(roots, callable), owner(roots, *root), receiver(roots, ItemNull);
    // detach the entire place before binding its writable leaf. The ordinary
    // COW walker preserves snapshots retained through an ancestor (S9.1.3v3).
    owner.set(cow_prepare_write(owner.get()));
    if (get_type_id(owner.get()) == LMD_TYPE_ERROR) return owner.get();
    owned_item_slot_store(root, 1, 0, owner.get());
    receiver.set(count ? cow_path_borrow_keys(owner.get(), keys, count) : owner.get());
    if (get_type_id(receiver.get()) == LMD_TYPE_ERROR) return receiver.get();
    Function* bound = function.get().function;
    if (bound->closure_field_count)
        owned_item_slot_store((Item*)bound->closure_env, bound->closure_field_count, 0, receiver.get());
    else bound->closure_env = (void*)(uintptr_t)receiver.get().item;
    return function.get();
}

// S12.3.3v2 / S8.2.1v3: object member access — key domain first, then the
// type's methods. `obj.m` and its dynamic form `obj["m"]` are one operation,
// so both lanes route here. The method-eligible builtin tier is deliberately
// absent: it is a call-site rule (S12.3.3v2), applied in build_ast, so a bare
// miss stays null and `m[key]` probing on plain maps keeps working (LR02-17).
extern "C" Item lambda_object_member(Item self, const char* key) {
    Object* obj = self.object;
    if (!obj || !key) return ItemNull;
    bool is_found = false;
    Item field_val = _map_get((TypeMap*)obj->type, obj->data, (char*)key, &is_found);
    if (is_found) return field_val;
    const TypeNominal* nominal = ((TypeMap*)obj->type)->nominal;
    if (nominal && nominal->extension && nominal->extension->member) {
        Item inherited = nominal->extension->member(self, key, strlen(key), &is_found);
        // S7.1.1v3: a guest's absent-property sentinel must read as Lambda null.
        return is_found || item_is_error(inherited) ? inherited : ItemNull;
    }
    const TypeMethod* method = lambda_object_find_method((TypeObject*)obj->type, key);
    if (!method) return ItemNull;
    // OB6 rules a bare `pn` method reference a compile error, but the rejection
    // cannot live here: MIR lowers a `pn` method CALL by lowering its callee
    // member expression as a value through this very lane, so refusing to bind
    // a proc method here silently turns `c.bump()` into a no-op on the JIT tier
    // (measured). Only build_ast can tell a bare reference from a sanctioned
    // callee — it holds `call->function` — and that needs an AST flag plus a
    // validation point, since the member node is built before the call node
    // that consumes it. Tracked as LR02-18.
    return lambda_bind_object_method(method, self);
}

// The single authority for a Path's built-in properties, shared by fn_member
// (the ANY-typed member lane) and item_attr (the statically-typed lane, which
// the T0 interpreter and the C transpiler also use). The two used to carry
// diverging copies — item_attr lacked path/extension/scheme/depth/mode and
// fn_member lacked is_file and metadata auto-load — so the value of `p.extension`
// depended on which lane compiled the access (tier mismatch, SI3v2/D4.3.1).
extern "C" bool path_is_property_name(const char* k) {
    if (!k) return false;
    static const char* const names[] = {
        "name", "is_dir", "is_file", "is_link", "size", "modified",
        "path", "extension", "scheme", "depth", "parent", "mode"};
    for (size_t i = 0; i < sizeof(names) / sizeof(names[0]); i++) {
        if (strcmp(k, names[i]) == 0) return true;
    }
    return false;
}

extern "C" Item path_property_get(Path* path, const char* k) {
    if (!path || !k) return ItemNull;

    // structural properties (always available)
    if (strcmp(k, "name") == 0) {
        // return the leaf segment name (e.g. "file.txt")
        if (path->name) return {.item = s2it(heap_create_name(path->name, path->name_length))};
        return ItemNull;
    }
    if (strcmp(k, "path") == 0) {
        // return the full OS path string (e.g. "./lib/file.txt")
        StrBuf* sb = strbuf_new();
        path_to_os_path(path_qualify_default(eval_context_get_pool(), path), sb);
        String* result = heap_strcpy(sb->str, sb->length);
        strbuf_free(sb);
        return {.item = s2it(result)};
    }
    if (strcmp(k, "extension") == 0) {
        // return file extension (e.g. "txt" from "file.txt")
        if (path->name) {
            const char* ext = str_file_ext(path->name, path->name_length, NULL);
            if (ext) {
                return {.item = s2it(heap_create_name(ext + 1, path->name_length - (ext + 1 - path->name)))};
            }
        }
        return ItemNull;
    }
    if (strcmp(k, "scheme") == 0) {
        const char* scheme_name = path_get_scheme_name(path);
        if (scheme_name) return {.item = s2it(heap_create_name(scheme_name))};
        return ItemNull;
    }
    if (strcmp(k, "depth") == 0) {
        return {.item = i2it(path_depth(path))};
    }
    if (strcmp(k, "parent") == 0) {
        // return the parent path (go up one directory level);
        // path->parent is the next segment up in the linked list
        if (path->parent && path->parent->parent) return {.path = path->parent};
        return ItemNull;
    }

    // metadata properties (require stat'd metadata; loaded on first access)
    if (strcmp(k, "size") == 0 || strcmp(k, "modified") == 0 ||
        strcmp(k, "is_dir") == 0 || strcmp(k, "is_file") == 0 ||
        strcmp(k, "is_link") == 0 || strcmp(k, "mode") == 0) {
#ifdef LAMBDA_NO_FILE_IO
        return runtime_error_itemf(ERR_IO_ERROR, "filesystem metadata provider is excluded");
#else
        if (!path_load_metadata(path)) return runtime_error_itemf(ERR_FILE_ACCESS_DENIED,
            "path metadata is unavailable in this resource scope");
        PathMeta* meta = path->meta;
        if (!meta) {
            // path doesn't exist or couldn't be stat'd
            if (strcmp(k, "size") == 0) return {.item = i2it(-1)};  // -1 for unknown/error
            if (strcmp(k, "modified") == 0 || strcmp(k, "mode") == 0) return ItemNull;
            return {.item = b2it(false)};  // false for boolean flags
        }
        // v5: a byte count is an `int` (the int53 band reaches 9 PB), so it
        // boxes inline. `box_int64_value` here was a pre-v5 leftover from
        // 32-bit `int`, and it was the only reason this path could touch the
        // number stack.
        if (strcmp(k, "size") == 0) return {.item = i2it(meta->size)};
        if (strcmp(k, "modified") == 0) return push_k(meta->modified);
        if (strcmp(k, "is_dir") == 0) return {.item = b2it((meta->flags & PATH_META_IS_DIR) != 0)};
        if (strcmp(k, "is_file") == 0) return {.item = b2it((meta->flags & PATH_META_IS_DIR) == 0)};
        if (strcmp(k, "is_link") == 0) return {.item = b2it((meta->flags & PATH_META_IS_LINK) != 0)};
        if (strcmp(k, "mode") == 0) return {.item = i2it(meta->mode)};
#endif
    }

    log_debug("path_property_get: unknown path property '%s'", k);
    return ItemNull;
}

// A Path is a container pointer and so its own Item carrier.
static inline Item path_step_item(Path* path) {
    return path ? (Item){.item = (uint64_t)(uintptr_t)path} : ItemNull;
}

Item fn_path_key(Item path_item, Item key) {
    if (get_type_id(path_item) != LMD_TYPE_PATH || !path_item.path) return ItemNull;
    Pool* pool = context ? context->pool : NULL;
    // S2.4.2v5 through S8.2.1v4: an exact non-negative integral key is one
    // IntKey step, so `p.1`, `p[1]` and `p[1.0]` agree; a negative or
    // fractional number names no key and reads as null.
    int64_t int_key = -1;
    if (lambda_item_to_int64_exact(key, &int_key)) {
        if (int_key < 0) return ItemNull;
        return path_step_item(path_extend_int(pool, path_item.path, int_key));
    }
    if (is_text_type_id(key._type_id) && key.get_chars()) {
        return path_step_item(path_extend_len(pool, path_item.path, key.get_chars(), key.get_len()));
    }
    return ItemNull;
}

Item fn_path_step(Item path_item, int64_t step_type, const char* name,
        int64_t name_length, int64_t int_value) {
    if (get_type_id(path_item) != LMD_TYPE_PATH || !path_item.path) return ItemNull;
    Pool* pool = context ? context->pool : NULL;
    Path* path = path_item.path;
    Path* next;
    switch ((LPathSegmentType)step_type) {
    case LPATH_SEG_WILDCARD: next = path_wildcard(pool, path); break;
    case LPATH_SEG_WILDCARD_REC: next = path_wildcard_recursive(pool, path); break;
    case LPATH_SEG_PARENT: next = path_select_parent(pool, path); break;
    case LPATH_SEG_ROOT: next = path_select_root(pool, path); break;
    case LPATH_SEG_INT: next = path_extend_int(pool, path, int_value); break;
    default: next = path_extend_len(pool, path, name ? name : "", name_length); break;
    }
    return path_step_item(next);
}

Item fn_member(Item item, Item key) {
    TypeId type_id = get_type_id(item);

    if (type_id == LMD_TYPE_PATH) {
        Path* path = item.path;
        if (path) {
            // path metadata and structural property access
            if (is_text_type_id(key._type_id)) {
                const char* k = key.get_chars();
                if (k && path_is_property_name(k)) return path_property_get(path, k);
            }
            return fn_path_key(item, key);
        }
        return ItemNull;
    }

    switch (type_id) {
    case LMD_TYPE_NULL:
        return ItemNull;  // null-safe: null.field returns null
    case LMD_TYPE_ERROR: {
        // error member properties: .code and .message
        // Error propagation accepts only named properties. A numeric computed
        // member must preserve the error instead of treating its payload bits
        // as a Symbol pointer (S7.1.1).
        if (!is_text_type_id(get_type_id(key))) return item;
        const char* k = key.get_chars();
        if (!k) return item;  // error propagation

        // A legacy sentinel has no diagnostic owner. The ambient mirror may
        // belong to a handled, unrelated failure and is never its payload.
        LambdaError* err = it2err(item);
        if (strcmp(k, "code") == 0) {
            return {.item = i2it(err ? err->code : ERR_USER_ERROR)};
        }
        if (strcmp(k, "message") == 0) {
            if (err && err->message) {
                String* msg = heap_strcpy(err->message, err->message_length);
                return {.item = s2it(msg)};
            }
            String* msg = heap_create_name("Error");
            return {.item = s2it(msg)};  // default message
        }
        // S7.4.4's other members: the wrapped cause and the source location.
        // Each had fallen through to the error itself (LR10-10); an absent one
        // reads null (S7.1.1v3).
        if (strcmp(k, "source") == 0) {
            return err && err->cause ? err2it(err->cause) : ItemNull;
        }
        if (strcmp(k, "file") == 0) {
            const char* file = err ? err->location.file : NULL;
            return file ? (Item){.item = s2it(heap_strcpy(file, strlen(file)))} : ItemNull;
        }
        if (strcmp(k, "line") == 0 || strcmp(k, "column") == 0) {
            uint32_t value = !err ? 0 : k[0] == 'l' ? err->location.line
                : err->location.column;
            return value ? (Item){.item = i2it(value)} : ItemNull;
        }

        return item;  // error propagation for other properties
    }
    case LMD_TYPE_DTIME: {
        // datetime member properties
        DateTime dt = item.get_datetime();
        // Datetime properties are named; protect the text accessor from a
        // numeric member key on malformed/adversarial source (S4, S7.1.1).
        if (!is_text_type_id(get_type_id(key))) return ItemNull;
        const char* k = key.get_chars();
        if (!k) return ItemNull;

        // date properties
        if (strcmp(k, "year") == 0)         return {.item = i2it(DATETIME_GET_YEAR(&dt))};
        if (strcmp(k, "month") == 0)        return {.item = i2it(DATETIME_GET_MONTH(&dt))};
        if (strcmp(k, "day") == 0)          return {.item = i2it(dt.day)};
        if (strcmp(k, "weekday") == 0)      return {.item = i2it(datetime_weekday(&dt))};
        if (strcmp(k, "yearday") == 0)      return {.item = i2it(datetime_yearday(&dt))};
        if (strcmp(k, "week") == 0)         return {.item = i2it(datetime_week_number(&dt))};
        if (strcmp(k, "quarter") == 0)      return {.item = i2it(datetime_quarter(&dt))};

        // time properties
        if (strcmp(k, "hour") == 0)         return {.item = i2it(dt.hour)};
        if (strcmp(k, "minute") == 0)       return {.item = i2it(dt.minute)};
        if (strcmp(k, "second") == 0)       return {.item = i2it(dt.second)};
        if (strcmp(k, "millisecond") == 0)  return {.item = i2it(dt.millisecond)};

        // timezone properties
        if (strcmp(k, "timezone") == 0) {
            if (!DATETIME_HAS_TIMEZONE(&dt)) return ItemNull;
            return {.item = i2it(DATETIME_GET_TZ_OFFSET(&dt))};
        }
        if (strcmp(k, "utc_offset") == 0) {
            if (!DATETIME_HAS_TIMEZONE(&dt)) return ItemNull;
            int tz = DATETIME_GET_TZ_OFFSET(&dt);
            char buf[8];
            int h = abs(tz) / 60, m = abs(tz) % 60;
            int len = snprintf(buf, sizeof(buf), "%c%02d:%02d", tz >= 0 ? '+' : '-', h, m);
            Symbol* sym = heap_create_symbol(buf, len);
            return {.item = y2it(sym)};
        }
        if (strcmp(k, "is_utc") == 0) {
            if (!DATETIME_HAS_TIMEZONE(&dt)) return {.item = b2it(false)};
            return {.item = b2it(DATETIME_GET_TZ_OFFSET(&dt) == 0)};
        }

        // meta properties
        // v5: unix-ms is an `int` (the int53 band reaches year 285,000), so it
        // boxes inline rather than taking a number home — same pre-v5 leftover.
        if (strcmp(k, "unix") == 0)           return {.item = i2it(datetime_to_unix_ms(&dt))};
        if (strcmp(k, "is_date") == 0)        return {.item = b2it(dt.precision == DATETIME_PRECISION_DATE_ONLY || dt.precision == DATETIME_PRECISION_YEAR_ONLY)};
        if (strcmp(k, "is_time") == 0)        return {.item = b2it(dt.precision == DATETIME_PRECISION_TIME_ONLY)};
        if (strcmp(k, "is_leap_year") == 0)   return {.item = b2it(datetime_is_leap_year_dt(&dt))};
        if (strcmp(k, "days_in_month") == 0)  return {.item = i2it(datetime_days_in_month_dt(&dt))};

        // extraction properties (return transformed datetime)
        if (strcmp(k, "date") == 0) {
            DateTime result = dt;
            result.hour = 0;
            result.minute = 0;
            result.second = 0;
            result.millisecond = 0;
            result.precision = DATETIME_PRECISION_DATE_ONLY;
            return push_k(result);
        }
        if (strcmp(k, "time") == 0) {
            DateTime result;
            memset(&result, 0, sizeof(DateTime));
            DATETIME_SET_YEAR_MONTH(&result, 1970, 1);
            result.day = 1;
            result.hour = dt.hour;
            result.minute = dt.minute;
            result.second = dt.second;
            result.millisecond = dt.millisecond;
            result.tz_offset_biased = dt.tz_offset_biased;
            result.precision = DATETIME_PRECISION_TIME_ONLY;
            result.format_hint = dt.format_hint;
            return push_k(result);
        }
        if (strcmp(k, "utc") == 0) {
            DateTime* result = datetime_to_utc(context->pool, &dt);
            if (result) return push_k(*result);
            return ItemNull;
        }
        if (strcmp(k, "local") == 0) {
            DateTime* result = datetime_to_local(context->pool, &dt);
            if (result) return push_k(*result);
            return ItemNull;
        }

        log_debug("fn_member: unknown datetime property '%s'", k);
        return ItemNull;
    }
    case LMD_TYPE_MAP:
    case LMD_TYPE_ELEMENT: {
        // D3.1.1 phase 2: a nominal container resolves its methods after its
        // fields (S12.3.3v2); a structural one has no method tier. The kinds
        // share this prologue because they share the attribute face; they part
        // only at the fallback, where an element also answers `name` with its
        // tag.
        if (is_text_type_id(key._type_id) &&
                lambda_value_nominal(type_id, item.container)) {
            return lambda_object_member(item, (const char*)key.get_chars());
        }
        return type_id == LMD_TYPE_MAP ? map_get(item.map, key)
                                       : elmt_get(item.element, key);
    }
    case LMD_TYPE_VMAP: {
        VMap *vm = item.vmap;
        // A host projection is a map even when it has no local vtable; its
        // properties are supplied by vmap_get_by_item's host dispatch.
        if (!vm || (!vm->host_type && !vm->vtable)) return ItemNull;
        return vmap_get_by_item(vm, key);
    }
    case LMD_TYPE_VELMT: {
        Item projected = ItemNull;
        if (jube_member_projected_get(item, key, &projected)) return projected;
        RootFrame roots(2);
        Rooted<Item> owner(roots, item);
        Rooted<Item> member(roots, key);
        if (is_text_type_id(get_type_id(member.get())))
            return velmt_attr_get(owner.get().velmt, member.get());
        if (provider_node_data(owner.get())) return fn_index(owner.get(), member.get());
        return ItemNull;
    }
    case LMD_TYPE_ARRAY:
    case LMD_TYPE_ARRAY_NUM:
    case LMD_TYPE_VARRAY: {
        // Handle built-in properties for List type
        if (is_text_type_id(key._type_id)) {
            const char* k = key.get_chars();
            if (k && strcmp(k, "length") == 0) {
                return {.item = i2it(fn_len(item))};
            }
            // S8.2.6: the list's own members first, then a name maps over a run;
            // an array is not a run, so its name reads stay null (S8.2.1v4)
            if (item_is_list(item)) return run_step_member(item, key);
        }
        int64_t index = -1;
        // Numeric dotted members are IntKey access (`a.1`), not NameKey
        // lookup; route them through the existing indexed-array helper.
        if (lambda_item_to_int64_exact(key, &index)) {
            return item_at(item, index);
        }
        return ItemNull;
    }
    case LMD_TYPE_TYPE: {
        // GM5v2: a grammar's rules are its members, and each is a type
        if (TypeGrammar* grammar = lambda_type_grammar(item.type)) {
            Type* rule = is_text_type_id(key._type_id)
                ? grammar_rule_type(grammar, key.get_chars(), key.get_len()) : NULL;
            return rule ? (Item){.item = (uint64_t)(uintptr_t)rule} : ItemNull;
        }
        // S2.2.2v2: `symbol.empty` names the one zero-length symbol
        TypeType* type_value = (TypeType*)item.type;
        if (type_value && type_value->type && type_value->type->type_id == LMD_TYPE_SYMBOL &&
                is_text_type_id(key._type_id) && key.get_len() == 5 &&
                strncmp(key.get_chars(), "empty", 5) == 0) {
            return {.item = y2it(symbol_empty())};
        }
        return ItemNull;
    }
    // todo: built-in properties for other types
    default:
        return ItemNull;
    }
}

extern "C" Item fn_member_by_id(Item item, NameId name_id) {
    // A generated static member name is already resolved in the active module
    // state. Maps and objects can consume that identity directly; only the
    // id-less/input and non-map property paths need the legacy boxed fallback.
    if (name_id == NAME_ID_NONE) return ItemNull;
    TypeId type_id = get_type_id(item);
    bool is_found = false;
    switch (type_id) {
    case LMD_TYPE_MAP: {
        Map* map = item.map;
        if (map) {
            Item result = map_get_by_name_id((Container*)map,
                (TypeMap*)map->type, map->data, name_id, &is_found);
            if (is_found) return result;
        }
        break;
    }
    default:
        break;
    }

    // Id-less input shapes and built-in properties still require spelling
    // semantics. This is cold relative to generated map field hops and
    // preserves fn_member's path, datetime, vmap, array, and element rules.
    Item key = lambda_name_id_to_item(name_id);
    return fn_member(item, key);
}

// The attribute half of a container's length, read through the shared Map face
// (D3.1.1). `length` is the entry count only while every entry is a named
// field: a spread is one nameless link slot covering many, so those shapes
// count through the same flattening walk iteration uses (S8.3.1).
static inline int64_t map_attr_count(const Map* owner) {
    TypeMap* shape = owner ? (TypeMap*)owner->type : NULL;
    if (!shape) return 0;
    return shape->has_spread ? map_flat_field_count(shape, owner->data) : shape->length;
}

// length of an item's content, relates to indexed access, i.e. item[index]
// S8.3.3v3: count(x) is the size of the run x is (S2.5.5v2, S11.1.6v2): 0 for
// null, len(x) for a list, and 1 for any other value -- an array or text is
// one item. It is what `len` cannot say about a query or any `T*`: a lone
// match is the value itself, and a lone array match counts as one item.
Item fn_count_checked(Item item) {
    GUARD_ERROR1(item);
    if (item_is_list(item)) return fn_len_checked(item);
    return (Item){.item = i2it(get_type_id(item) == LMD_TYPE_NULL ? 0 : 1)};
}


extern "C" Item fn_len_checked(Item item) {
    GUARD_ERROR1(item);
    Item error = virtual_content_error(item);
    // ItemNull carries a nonzero tag; only an error tag indicates a failed host read (S7.4.1).
    return get_type_id(error) == LMD_TYPE_ERROR ? error : (Item){.item = i2it(fn_len(item))};
}

int64_t fn_len(Item item) {
    TypeId type_id = get_type_id(item);
    int64_t size = 0;
    switch (type_id) {
    case LMD_TYPE_ARRAY:
        size = item.array->length;
        break;
    case LMD_TYPE_VARRAY:
        size = varray_count(item.varray);
        break;
    case LMD_TYPE_RANGE:
        size = item.range->length;
        break;
    case LMD_TYPE_ARRAY_NUM:
        size = array_num_iter_count(item.array_num);
        break;
    case LMD_TYPE_MAP: {
        // A map is iterable exactly like an array -- `for (v in m)` walks its
        // entries -- so its length is that entry count.
        size = map_attr_count(item.map);
        break;
    }
    case LMD_TYPE_VMAP: {
        VMap* vm = item.vmap;
        if (vm && vm->vtable) size = vm->vtable->count(vm->data);
        break;
    }
    case LMD_TYPE_ELEMENT: {
        // S8.3.1v2: length IS the for-iterable length, and `for (x in e)` walks
        // the attribute values and then the content items, so an element's
        // length is attributes plus content — `len(<e a:1, b:2, "t">)` is 3.
        // Nominal and structural elements answer alike (LR09-8 closed).
        size = map_attr_count((Map*)item.element) + item.element->length;
        break;
    }
    case LMD_TYPE_VELMT:
        size = velmt_attr_count(item.velmt) + velmt_child_count(item.velmt);
        break;
    case LMD_TYPE_BINARY:
        // Binary length is a byte count, including embedded NUL bytes.
        size = item.get_len();
        break;
    case LMD_TYPE_STRING:  case LMD_TYPE_SYMBOL: {
        // returns the character length of text values
        const char* chars = item.get_chars();
        if (!chars) { size = 0; break; }
        bool is_ascii = false;
        uint32_t len = item.get_len();
        if (type_id == LMD_TYPE_STRING) {
            String* str = item.get_safe_string();
            is_ascii = str->is_ascii != 0;
        }
        size = is_ascii ? (int64_t)len : (int64_t)str_utf8_count(chars, len);
        break;
    }
    case LMD_TYPE_PATH: {
        // Lazy evaluation: resolve path content if not cached, then get length
        Path* path_val = item.path;
        if (!path_val) { size = 0; break; }
        Item resolved = path_resolve_for_iteration(path_val);
        // S7.6: len remains total, including an inaccessible provider.
        size = resolved.item == ItemError.item ? 0 : fn_len(resolved);
        break;
    }
    case LMD_TYPE_ERROR:
        // Formal semantics 7.6: `len` is a value function, so an error
        // propagates -- iterating an error yields an error, not nothing, which
        // is what distinguishes it from `len(null)` = 0. The parameter is
        // `any \ error` (7.7), so an error is rejected at the call boundary and
        // never reaches this body; the arm is a defensive floor. It answers 0
        // rather than a numeric error marker, which a double lane cannot reject
        // and which once reached callers as a real length -- `err |> ~` took it as an
        // iteration bound and attempted repeated 2 GB allocations.
        size = 0;
        break;
    default: // NULL and scalar types
        size = 0;
        break;
    }
    return size;
}

// Native len variants — type-specialized, avoid Item type switch overhead
// Used when compile-time type is known. The transpiler must unbox Items to raw
// pointers before calling these (emit_unbox_container strips tag bits).
// Physical VArray/Velmt carriers use fn_len_checked before these NO_GC leaves.

extern "C" int64_t fn_len_l(List* list) {
    if (!list) return 0;
    // Runtime check: nested numeric literals may have been auto-promoted from
    // List/Array to N-D ArrayNum (the JIT dispatched based on static type).
    if (list->type_id == LMD_TYPE_ARRAY_NUM) {
        return array_num_iter_count((ArrayNum*)list);
    }
    return list->length;
}


extern "C" int64_t fn_len_s(String* str) {
    if (!str) return 0;
    return str->is_ascii ? (int64_t)str->len : (int64_t)str_utf8_count(str->chars, str->len);
}

// content(e) — the element's content items as a read-only ARRAY VIEW.
//
// The view shadow-copies the element's content meta fields (items pointer and
// length) and does NOT copy the item slots, so `content(e)[i]` costs nothing
// over `e[i]` and the graph package's per-node walks stay allocation-free.
// Borrowing is expressed with the container view contract that ArrayNum
// already uses (LR09-9): `is_view` set, and `extra` holding an ArrayNumShape
// whose `base` is the owning element. That descriptor is what keeps the base
// alive through a collection and what lets the GC re-point `items` after the
// base's buffer is compacted — a plain aliased pointer would dangle, because
// element content buffers do move (`gc_compact_data`).
//
// Read-only for now: `is_mutable_view` stays 0 and every write path refuses a
// view, so aliasing can never be observed as a second writable handle. Whether
// writes should pass through to the element is deliberately left open.
Item fn_content(Item item) {
    GUARD_ERROR1(item);
#ifndef LAMBDA_IME_RESOURCE_IO
    if (fs_node_is(item)) {
        RootFrame roots(1);
        Rooted<Item> owner(roots, item);
        return parsed_input_result(owner.get(), fs_node_content(owner.get()));
    }
#endif
    if (get_type_id(item) == LMD_TYPE_VELMT) {
        Item error = virtual_content_error(item);
        if (get_type_id(error) == LMD_TYPE_ERROR) return error;
        // Other virtual hosts expose the same immutable child-view contract.
        RootFrame roots(1);
        Rooted<Item> owner(roots, item);
        struct ChildView { Item owner; };
        static const VArrayVtable vtable = {
            {LAMBDA_VIRTUAL_ABI_VERSION, LMD_TYPE_VARRAY, {},
                [](void* p) { mem_free(p); },
                [](void* p, gc_heap* gc) { gc_mark_item(gc, ((ChildView*)p)->owner.item); }, nullptr},
            {[](void* p) -> int64_t { return velmt_child_count(((ChildView*)p)->owner.velmt); },
                [](void* p, int64_t i, Item* out) -> VirtualOpStatus {
                    Velmt* e = ((ChildView*)p)->owner.velmt;
                    return e->vtable->element.children.get_at(e->data, i, out);
                }, nullptr, nullptr, nullptr}
        };
        ChildView* view = (ChildView*)mem_calloc(1, sizeof(ChildView), MEM_CAT_INPUT_OTHER);
        if (!view) return ItemError;
        view->owner = owner.get();
        Item result = varray_new(&vtable, view, nullptr, nullptr);
        if (!result.item) { mem_free(view); return ItemError; }
        return result;
    }
    TypeId type_id = get_type_id(item);
    if (type_id != LMD_TYPE_ELEMENT) {
        return lambda_type_error(item, &TYPE_ELMT, "content");
    }
    Element* elmt = item.element;
    if (!elmt) return ItemNull;

    // The view must be ROOTED across the descriptor allocation: that allocation
    // can collect, and with conservative stack scanning retired (D-rule) a view
    // held only in this frame is invisible to the collector. Without this the
    // view was reclaimed mid-construction and its slot handed to the next
    // array, so `content(e)` silently returned a later, unrelated array.
    RootFrame roots(2);
    Rooted<Element*> rooted_base(roots, elmt);
    Rooted<Array*> rooted_view(roots,
        (Array*)heap_calloc(sizeof(Array), LMD_TYPE_ARRAY));
    Array* view = rooted_view.get();
    if (!view) return ItemError;
    view->type_id = LMD_TYPE_ARRAY;

    ArrayNumShape* shape = (ArrayNumShape*)heap_data_alloc(sizeof(ArrayNumShape));
    if (!shape) return ItemError;
    memset(shape, 0, sizeof(ArrayNumShape));
    view = rooted_view.get();     // reload: the allocation above may have moved nothing,
    elmt = rooted_base.get();     // but the rooted handles are the authoritative pointers
    shape->ndim = 1;
    shape->is_c_contig = 1;
    shape->is_f_contig = 1;
    shape->backing_kind = ARRAY_NUM_BACKING_GC_VIEW;
    shape->offset = 0;
    shape->base = (void*)elmt;

    view->is_view = 1;
    view->is_mutable_view = 0;
    view->items = elmt->items;
    view->length = elmt->length;
    // A view never owns storage, so it must not look growable: capacity 0 keeps
    // every push/realloc path away from the borrowed buffer.
    view->capacity = 0;
    view->extra = (int64_t)(uintptr_t)shape;
    return {.array = view};
}

// The number of positions a POSITIONAL traversal visits — the shared notion
// behind the mapping pipe, `last`, and the set operators, all of which pair a
// count with an IntKey read. It is NOT fn_len for an element: an IntKey reaches
// content only (S8.2.1v3) while len also counts attributes (S8.3.1v2), and an
// element's attributes describe the value rather than being members of it (a
// group element's attributes are its key, its children are the rows). Before
// S8.3.1v2 the two happened to agree, which is why every one of these callers
// was written against fn_len and silently gained a trailing null per attribute
// once they diverged (LR09-9).
extern "C" int64_t fn_seq_count(Item item) {
    TypeId type_id = get_type_id(item);
    if (type_id == LMD_TYPE_ELEMENT) return item.element ? item.element->length : 0;
    return fn_len(item);
}


// substring system function - extracts a substring from start to end (exclusive)
Item fn_substring(Item str_item, Item start_item, Item end_item) {
    GUARD_ERROR3(str_item, start_item, end_item);
    TypeId str_tid = get_type_id(str_item);
    if (!is_text_type_id(str_tid)) {
        return ItemNull;
    }

    int64_t start = 0;
    int64_t end = 0;
    LambdaSliceStatus status = lambda_slice_offsets(start_item, end_item, &start, &end);
    if (status == LAMBDA_SLICE_ABSENT) return ItemNull;
    if (status == LAMBDA_SLICE_INVALID) {
        return ItemNull;
    }

    // use type-aware accessors: String and Symbol have different struct layouts
    // String: {len, is_ascii, chars[]}, Symbol: {len, ns*, chars[]}
    const char* chars = str_item.get_chars();
    uint32_t str_len = str_item.get_len();
    if (!chars || str_len == 0) {
        return str_item; // return empty string/symbol
    }

    // helper: return result as string or symbol depending on input type
    bool is_symbol = (str_tid == LMD_TYPE_SYMBOL);

    // is_ascii only exists on String, not Symbol; symbols use UTF-8 path
    bool is_ascii = false;
    if (!is_symbol) {
        String* str = str_item.get_safe_string();
        if (!str) return ItemNull;
        is_ascii = str->is_ascii != 0;
    }

    // ASCII fast path: char index == byte index
    if (is_ascii) {
        int64_t char_len = (int64_t)str_len;
        // negative offsets clamp, they do not wrap from the end
        lambda_clamp_slice_range(char_len, &start, &end);
        if (start >= end) {
            if (is_symbol) return {.item = y2it(heap_create_symbol("", 0))};
            String* empty = (String *)heap_alloc(sizeof(String) + 1, LMD_TYPE_STRING);
            empty->len = 0;
            empty->flags = 0;
            empty->is_ascii = 1;
            empty->chars[0] = '\0';
            return {.item = s2it(empty)};
        }
        long result_len = (long)(end - start);
        // Single-character slices can reuse the same immutable strings as indexing.
        if (result_len == 1) {
            String* shared = get_ascii_char_string((unsigned char)chars[start]);
            if (shared) return {.item = s2it(shared)};
        }
        String* result = (String *)heap_alloc(sizeof(String) + result_len + 1, LMD_TYPE_STRING);
        result->len = result_len;
        result->flags = 0;
        result->is_ascii = 1;
        str_copy(result->chars, result_len + 1, chars + start, result_len);
        return {.item = s2it(result)};
    }

    // negative offsets clamp, they do not wrap from the end
    int64_t char_len = (int64_t)str_utf8_count(chars, str_len);
    lambda_clamp_slice_range(char_len, &start, &end);
    if (start >= end) {
        if (is_symbol) return {.item = y2it(heap_create_symbol("", 0))};
        String* empty = (String *)heap_alloc(sizeof(String) + 1, LMD_TYPE_STRING);
        empty->len = 0;
        empty->flags = 0;
        empty->is_ascii = 1;
        empty->chars[0] = '\0';
        return {.item = s2it(empty)};
    }

    // convert char indices to byte indices
    long byte_start = (long)str_utf8_char_to_byte(chars, str_len, (size_t)start);
    long byte_end = (long)str_utf8_char_to_byte(chars, str_len, (size_t)end);

    if (byte_start >= str_len || byte_end < 0) {
        if (is_symbol) return {.item = y2it(heap_create_symbol("", 0))};
        String* empty = (String *)heap_alloc(sizeof(String) + 1, LMD_TYPE_STRING);
        empty->len = 0;
        empty->flags = 0;
        empty->is_ascii = 1;
        empty->chars[0] = '\0';
        return {.item = s2it(empty)};
    }

    long result_len = byte_end - byte_start;
    if (is_symbol) return {.item = y2it(heap_create_symbol(chars + byte_start, result_len))};
    String* result = (String *)heap_alloc(sizeof(String) + result_len + 1, LMD_TYPE_STRING);
    result->len = result_len;
    result->flags = 0;
    result->is_ascii = 0;  // UTF-8 path — not necessarily ASCII
    str_copy(result->chars, result_len + 1, chars + byte_start, result_len);

    return {.item = s2it(result)};
}

// contains system function - checks if a string contains a substring
Bool fn_contains(Item str_item, Item substr_item) {
    GUARD_BOOL_ERROR2(str_item, substr_item);
    TypeId coll_type = get_type_id(str_item);
    // null doesn't contain anything, and nothing contains null
    if (coll_type == LMD_TYPE_NULL || get_type_id(substr_item) == LMD_TYPE_NULL) {
        return BOOL_FALSE;
    }

    // --- List/Array: check if any element equals the item ---
    if (coll_type == LMD_TYPE_ARRAY) {
        List* list = str_item.array;
        if (!list) return BOOL_FALSE;
        for (int64_t i = 0; i < list->length; i++) {
            if (fn_eq(array_item_read(list, i), substr_item) == BOOL_TRUE) {
                return BOOL_TRUE;
            }
        }
        return BOOL_FALSE;
    }
    if (coll_type == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* arr = str_item.array_num;
        return array_num_find_equal(arr, substr_item, false) >= 0 ? BOOL_TRUE : BOOL_FALSE;
    }

    // --- Map: check if any key matches ---
    if (coll_type == LMD_TYPE_MAP) {
        Map* map = str_item.map;
        if (!map) return BOOL_FALSE;
        Item val = map_get(map, substr_item);
        return (get_type_id(val) != LMD_TYPE_NULL) ? BOOL_TRUE : BOOL_FALSE;
    }

    // --- Element: check attribute keys and children ---
    if (coll_type == LMD_TYPE_ELEMENT) {
        Element* el = str_item.element;
        if (!el) return BOOL_FALSE;
        // check children
        for (int64_t i = 0; i < el->length; i++) {
            if (fn_eq(el->items[i], substr_item) == BOOL_TRUE) {
                return BOOL_TRUE;
            }
        }
        return BOOL_FALSE;
    }

    // --- String: substring check ---
    if (coll_type != LMD_TYPE_STRING) {
        log_debug("fn_contains: first argument must be a string, list, map, or element");
        return BOOL_ERROR;
    }

    if (get_type_id(substr_item) != LMD_TYPE_STRING) {
        log_debug("fn_contains: second argument must be a string for string contains");
        return BOOL_ERROR;
    }

    String* str = str_item.get_safe_string();
    String* substr = substr_item.get_safe_string();

    if (!str || !substr) {
        return BOOL_FALSE;
    }

    // shared bounded byte search preserves embedded NUL and UTF-8 substrings.
    return str_find(str->chars, str->len, substr->chars, substr->len) != STR_NPOS
        ? BOOL_TRUE : BOOL_FALSE;
}


// starts_with(str, prefix) - check if string starts with prefix
Bool fn_starts_with(Item str_item, Item prefix_item) {
    GUARD_BOOL_ERROR2(str_item, prefix_item);
    TypeId str_type = get_type_id(str_item);
    TypeId prefix_type = get_type_id(prefix_item);

    if (str_type == LMD_TYPE_NULL) return BOOL_FALSE;
    if (prefix_type == LMD_TYPE_NULL) return BOOL_TRUE;

    if ((!is_text_type_id(str_type)) ||
        (!is_text_type_id(prefix_type))) {
        log_debug("fn_starts_with: arguments must be strings or symbols");
        return BOOL_ERROR;
    }

    const char* str_chars = str_item.get_chars();
    uint32_t str_len = str_item.get_len();
    const char* prefix_chars = prefix_item.get_chars();
    uint32_t prefix_len = prefix_item.get_len();

    if (!str_chars || !prefix_chars) return BOOL_FALSE;
    if (prefix_len == 0) return BOOL_TRUE;
    if (str_len < prefix_len) return BOOL_FALSE;

    return (memcmp(str_chars, prefix_chars, prefix_len) == 0) ? BOOL_TRUE : BOOL_FALSE;
}


// ends_with(str, suffix) - check if string ends with suffix
Bool fn_ends_with(Item str_item, Item suffix_item) {
    GUARD_BOOL_ERROR2(str_item, suffix_item);
    TypeId str_type = get_type_id(str_item);
    TypeId suffix_type = get_type_id(suffix_item);

    if (str_type == LMD_TYPE_NULL) return BOOL_FALSE;
    if (suffix_type == LMD_TYPE_NULL) return BOOL_TRUE;

    if ((!is_text_type_id(str_type)) ||
        (!is_text_type_id(suffix_type))) {
        log_debug("fn_ends_with: arguments must be strings or symbols");
        return BOOL_ERROR;
    }

    const char* str_chars = str_item.get_chars();
    uint32_t str_len = str_item.get_len();
    const char* suffix_chars = suffix_item.get_chars();
    uint32_t suffix_len = suffix_item.get_len();

    if (!str_chars || !suffix_chars) return BOOL_FALSE;
    if (suffix_len == 0) return BOOL_TRUE;
    if (str_len < suffix_len) return BOOL_FALSE;

    size_t offset = str_len - suffix_len;
    return (memcmp(str_chars + offset, suffix_chars, suffix_len) == 0) ? BOOL_TRUE : BOOL_FALSE;
}

// index_of raw search helper — -1 is retained only for C/JS adapters.
// The public Lambda wrapper below converts absence to null.
static int64_t fn_index_of_raw_impl(Item str_item, Item sub_item, bool reverse) {
    // This raw helper keeps the C-family -1 ABI for foreign adapters. Lambda's
    // public wrapper maps its broad-input no-answer result to null.
    if (get_type_id(str_item) == LMD_TYPE_ERROR || get_type_id(sub_item) == LMD_TYPE_ERROR) {
        return -1;
    }
    TypeId coll_type = get_type_id(str_item);
    if (coll_type == LMD_TYPE_ARRAY) {
        List* list = str_item.array;
        if (!list) return -1;
        if (!reverse) {
            for (int64_t i = 0; i < list->length; i++) {
                if (fn_eq(array_item_read(list, i), sub_item) == BOOL_TRUE) return i;
            }
        } else {
            for (int64_t i = list->length - 1; i >= 0; i--) {
                if (fn_eq(array_item_read(list, i), sub_item) == BOOL_TRUE) return i;
            }
        }
        return -1;
    }
    if (coll_type == LMD_TYPE_ARRAY_NUM) {
        return array_num_find_equal(str_item.array_num, sub_item, reverse);
    }

    TypeId sub_type = get_type_id(sub_item);
    if (!is_text_type_id(coll_type) || !is_text_type_id(sub_type)) {
        log_debug("fn_%sindex_of: arguments must be strings/symbols or first arg must be a list",
            reverse ? "last_" : "");
        return -1;
    }
    const char* str_chars = str_item.get_chars();
    uint32_t str_len = str_item.get_len();
    const char* sub_chars = sub_item.get_chars();
    uint32_t sub_len = sub_item.get_len();
    if (!str_chars || !sub_chars) return -1;

    bool is_ascii = false;
    if (coll_type == LMD_TYPE_STRING) {
        String* str = str_item.get_safe_string();
        if (!str) return -1;
        is_ascii = str->is_ascii != 0;
    } else {
        is_ascii = str_is_ascii(str_chars, str_len);
    }
    if (sub_len == 0) {
        if (!reverse) return 0;
        return is_ascii ? (int64_t)str_len : (int64_t)str_utf8_count(str_chars, str_len);
    }
    if (str_len < sub_len) return -1;

    // byte matching is shared; Lambda's result remains a code-point index.
    size_t found = reverse ? str_rfind(str_chars, str_len, sub_chars, sub_len)
        : str_find(str_chars, str_len, sub_chars, sub_len);
    return found == STR_NPOS ? -1 : is_ascii ? (int64_t)found
        : (int64_t)str_utf8_count(str_chars, found);
}

int64_t fn_index_of_raw(Item str_item, Item sub_item) {
    return fn_index_of_raw_impl(str_item, sub_item, false);
}

// Lambda's public search result uses null for absence. Keep the raw -1 helper
// separate because JavaScript's String#indexOf family requires that sentinel.
static Item fn_nullable_int_result(int64_t result) {
    return result < 0 ? ItemNull : (Item){.item = i2it(result)};
}

Item fn_index_of(Item str_item, Item sub_item) {
    // preserve the original error payload; only a successful no-match becomes null.
    GUARD_ERROR2(str_item, sub_item);
    return fn_nullable_int_result(fn_index_of_raw(str_item, sub_item));
}

// last_index_of raw search helper — -1 is retained only for C/JS adapters.
// The public Lambda wrapper below converts absence to null.
int64_t fn_last_index_of_raw(Item str_item, Item sub_item) {
    return fn_index_of_raw_impl(str_item, sub_item, true);
}

Item fn_last_index_of(Item str_item, Item sub_item) {
    GUARD_ERROR2(str_item, sub_item);
    return fn_nullable_int_result(fn_last_index_of_raw(str_item, sub_item));
}

// Helper: check if character is ASCII whitespace
static inline bool is_ascii_whitespace(unsigned char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\v' || c == '\f';
}

// trim(str) - remove leading and trailing whitespace
Item fn_trim(Item str_item) {
    GUARD_ERROR1(str_item);
    TypeId str_type = get_type_id(str_item);

    // null trims to empty string
    if (str_type == LMD_TYPE_NULL) return ItemNull;

    if (!is_text_type_id(str_type)) {
        log_debug("fn_trim: argument must be a string or symbol");
        return ItemError;
    }

    const char* chars = str_item.get_chars();
    uint32_t len = str_item.get_len();
    if (!chars || len == 0) {
        return str_item;
    }

    // find start (skip leading whitespace)
    size_t start = 0;
    while (start < len && is_ascii_whitespace((unsigned char)chars[start])) {
        start++;
    }

    // find end (skip trailing whitespace)
    size_t end = len;
    while (end > start && is_ascii_whitespace((unsigned char)chars[end - 1])) {
        end--;
    }

    if (start >= end) {
        // Trimming can legitimately produce an empty string; only solid symbols collapse to null.
        if (str_type == LMD_TYPE_SYMBOL) return ItemNull;
        String* empty = heap_strcpy("", 0);
        return {.item = s2it(empty)};
    }

    size_t result_len = end - start;
    if (str_type == LMD_TYPE_SYMBOL) {
        return {.item = y2it(heap_create_symbol(chars + start, result_len))};
    }

    String* result = (String *)heap_alloc(sizeof(String) + result_len + 1, LMD_TYPE_STRING);
    result->len = result_len;
    result->flags = 0;
    result->is_ascii = str_is_ascii(chars + start, result_len) ? 1 : 0;
    str_copy(result->chars, result_len + 1, chars + start, result_len);
    return {.item = s2it(result)};
}

// trim_start(str) - remove leading whitespace
Item fn_trim_start(Item str_item) {
    GUARD_ERROR1(str_item);
    TypeId str_type = get_type_id(str_item);

    // null trims to null
    if (str_type == LMD_TYPE_NULL) return ItemNull;

    if (!is_text_type_id(str_type)) {
        log_debug("fn_trim_start: argument must be a string or symbol");
        return ItemError;
    }

    const char* chars = str_item.get_chars();
    uint32_t len = str_item.get_len();
    if (!chars || len == 0) {
        return str_item;
    }

    // find start (skip leading whitespace)
    size_t start = 0;
    while (start < len && is_ascii_whitespace((unsigned char)chars[start])) {
        start++;
    }

    if (start == 0) {
        return str_item;  // no leading whitespace
    }

    size_t result_len = len - start;
    if (result_len == 0) {
        // Trimming can legitimately produce an empty string; only solid symbols collapse to null.
        if (str_type == LMD_TYPE_SYMBOL) return ItemNull;
        String* empty = heap_strcpy("", 0);
        return {.item = s2it(empty)};
    }
    if (str_type == LMD_TYPE_SYMBOL) {
        return {.item = y2it(heap_create_symbol(chars + start, result_len))};
    }

    String* result = (String *)heap_alloc(sizeof(String) + result_len + 1, LMD_TYPE_STRING);
    result->len = result_len;
    result->flags = 0;
    result->is_ascii = str_is_ascii(chars + start, result_len) ? 1 : 0;
    str_copy(result->chars, result_len + 1, chars + start, result_len);
    return {.item = s2it(result)};
}

// trim_end(str) - remove trailing whitespace
Item fn_trim_end(Item str_item) {
    GUARD_ERROR1(str_item);
    TypeId str_type = get_type_id(str_item);

    // null trims to null
    if (str_type == LMD_TYPE_NULL) return ItemNull;

    if (!is_text_type_id(str_type)) {
        log_debug("fn_trim_end: argument must be a string or symbol");
        return ItemError;
    }

    const char* chars = str_item.get_chars();
    uint32_t slen = str_item.get_len();
    if (!chars || slen == 0) {
        return str_item;
    }

    // find end (skip trailing whitespace)
    size_t end = slen;
    while (end > 0 && is_ascii_whitespace((unsigned char)chars[end - 1])) {
        end--;
    }

    if (end == slen) {
        return str_item;  // no trailing whitespace
    }

    if (end == 0) {
        // Trimming can legitimately produce an empty string; only solid symbols collapse to null.
        if (str_type == LMD_TYPE_SYMBOL) return ItemNull;
        String* empty = heap_strcpy("", 0);
        return {.item = s2it(empty)};
    }

    if (str_type == LMD_TYPE_SYMBOL) {
        return {.item = y2it(heap_create_symbol(chars, end))};
    }

    String* result = (String *)heap_alloc(sizeof(String) + end + 1, LMD_TYPE_STRING);
    result->len = end;
    result->flags = 0;
    result->is_ascii = str_is_ascii(chars, end) ? 1 : 0;
    str_copy(result->chars, end + 1, chars, end);
    return {.item = s2it(result)};
}

// lower/upper (S17.7.2): Unicode full case mapping, locale-independent, as
// ECMAScript's toLowerCase/toUpperCase, shared with LambdaJS; they had mapped
// ASCII letters only. The text is mapped into a malloc'd buffer before the
// result is allocated, so a collection there cannot move the source mid-copy.
static Item text_case_map(Item str_item, bool to_upper) {
    GUARD_ERROR1(str_item);
    TypeId str_type = get_type_id(str_item);

    // null maps to null
    if (str_type == LMD_TYPE_NULL) return ItemNull;

    if (!is_text_type_id(str_type)) {
        log_debug("fn_%s: argument must be a string or symbol", to_upper ? "upper" : "lower");
        return ItemError;
    }

    const char* chars = str_item.get_chars();
    uint32_t len = str_item.get_len();
    if (!chars || len == 0) return str_item;

    // no special case reaches ASCII, so ASCII text maps byte by byte
    bool ascii = str_is_ascii(chars, len);
    if (ascii) {
        char first = to_upper ? 'a' : 'A';
        uint32_t i = 0;
        while (i < len && (chars[i] < first || chars[i] > first + 25)) i++;
        if (i == len) return str_item;  // nothing to map
    }

    StrBuf* mapped = strbuf_new_cap(len + 1);
    bool changed = true;
    if (ascii) {
        strbuf_append_str_n(mapped, chars, len);
        if (to_upper) str_to_upper(mapped->str, chars, len);
        else str_to_lower(mapped->str, chars, len);
    } else {
        changed = utf8_case_map(chars, len, to_upper, mapped);
    }
    if (!changed) {
        strbuf_free(mapped);
        return str_item;
    }
    Item result = str_type == LMD_TYPE_SYMBOL
        ? (Item){.item = y2it(heap_create_symbol(mapped->str, mapped->length))}
        : (Item){.item = s2it(heap_strcpy(mapped->str, (int64_t)mapped->length))};
    strbuf_free(mapped);
    return result;
}

// lower(str) - convert string to lowercase
Item fn_lower(Item str_item) {
    return text_case_map(str_item, false);
}

// upper(str) - convert string to uppercase
Item fn_upper(Item str_item) {
    return text_case_map(str_item, true);
}

// url_resolve(base, relative) - resolve a relative URL against a base URL
Item fn_url_resolve(Item base_item, Item relative_item) {
    GUARD_ERROR2(base_item, relative_item);
    TypeId base_type = get_type_id(base_item);
    TypeId rel_type = get_type_id(relative_item);

    if ((!is_text_type_id(base_type)) ||
        (!is_text_type_id(rel_type))) {
        log_debug("fn_url_resolve: arguments must be strings");
        return ItemError;
    }

    const char* base_chars = base_item.get_chars();
    const char* rel_chars = relative_item.get_chars();
    if (!base_chars || !rel_chars || memchr(base_chars, 0, base_item.get_len()) ||
            memchr(rel_chars, 0, relative_item.get_len())) {
        return ItemNull;
    }

    // parse the base URL
    Url* base_url = url_parse(base_chars);
    if (!base_url || !base_url->is_valid) {
        log_debug("fn_url_resolve: invalid base URL '%s'", base_chars);
        if (base_url) url_destroy(base_url);
        return ItemNull;
    }

    // resolve the relative URL against the base
    Url* resolved = url_resolve_relative(rel_chars, base_url);
    if (!resolved || !resolved->is_valid) {
        log_debug("fn_url_resolve: failed to resolve '%s' against '%s'", rel_chars, base_chars);
        if (resolved) url_destroy(resolved);
        url_destroy(base_url);
        return ItemNull;
    }

    // get the href string from the resolved URL
    const char* href = url_get_href(resolved);
    if (!href) {
        url_destroy(resolved);
        url_destroy(base_url);
        return ItemNull;
    }

    uint32_t len = (uint32_t)strlen(href);
    String* result = heap_strcpy(href, len);

    url_destroy(resolved);
    url_destroy(base_url);
    return {.item = s2it(result)};
}

// url_encode(text) - percent-encode all but RFC 3986's unreserved characters
// (letters, digits, - . _ ~), as query strings and OAuth requests take them
Item fn_url_encode(Item text_item) {
    GUARD_ERROR1(text_item);
    if (!is_text_type_id(get_type_id(text_item))) {
        log_debug("fn_url_encode: the argument must be text");
        return ItemError;
    }
    static uint8_t unreserved[256];
    static bool ready = false;
    if (!ready) {
        for (int c = 0; c < 256; c++) {
            unreserved[c] = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') ||
                c == '-' || c == '.' || c == '_' || c == '~';
        }
        ready = true;
    }
    char* encoded = url_encode_with_table(text_item.get_chars(), text_item.get_len(), unreserved);
    if (!encoded) return ItemError;
    String* result = heap_strcpy(encoded, (int64_t)strlen(encoded));
    mem_free(encoded);
    return {.item = s2it(result)};
}

bool text_item_is_ascii(Item item) {
    TypeId type = get_type_id(item);
    if (type == LMD_TYPE_STRING) {
        String* string = item.get_string();
        return string && string->is_ascii;
    }
    if (type == LMD_TYPE_SYMBOL) {
        const char* chars = item.get_chars();
        uint32_t len = item.get_len();
        return len == 0 || (chars && str_is_ascii(chars, len));
    }
    return false;
}

static String* split_heap_string_slice(Rooted<Item>& rooted_source, size_t offset,
        size_t len, bool source_is_ascii) {
    String* part = (String*)heap_alloc(sizeof(String) + len + 1, LMD_TYPE_STRING);
    // The allocation can compact the source string, so reload its interior
    // character address from the exact root before examining or copying it.
    const char* chars = rooted_source.get().get_chars() + offset;
    part->len = (uint32_t)len;
    part->flags = 0;
    // A source's false bit is conservative, but its true bit proves every
    // substring ASCII. This avoids re-scanning each copied split segment.
    part->is_ascii = source_is_ascii ? 1 : 0;
    str_copy(part->chars, len + 1, chars, len);
    return part;
}

// T28-5 (N5): the literal scan shared by split(), replace() and find().
// Returns the index of the leftmost occurrence of `needle` starting at or
// after `from`, or SIZE_MAX. The case-sensitive scan is lib's `str_find`, the
// one candidate-scan kernel (memchr to the next first byte, a second-byte
// filter, memcmp only at candidates). The byte-at-a-time loops this replaced
// called `memcmp` at EVERY position, and paid it twice (the count pass, then
// the split/replace pass): a quarter of three_way_merge, and four fifths of
// revcomp, whose complement is a chain of replace() calls.
// A case-insensitive search goes to RE2 instead (S17.7.1), whose folding the
// pattern path shares. Leftmost-first like the loops it replaces; callers step
// past a match by `needle_len`, which keeps matches non-overlapping.
static size_t literal_find(const char* chars, size_t chars_len, size_t from,
        const char* needle, size_t needle_len) {
    if (!chars || !needle || needle_len == 0 || needle_len > chars_len) {
        return SIZE_MAX;
    }
    size_t last = chars_len - needle_len;   // last index a match may start at
    if (from > last) return SIZE_MAX;
    size_t at = str_find(chars + from, chars_len - from, needle, needle_len);
    return at == STR_NPOS ? SIZE_MAX : from + at;
}

// Non-overlapping match count: split()'s part count, replace()'s output size
// and find()'s window total. A one-byte needle goes to the SWAR byte counter,
// because a dense one ("A" in DNA) would pay a memchr call per match.
static int64_t count_literal_matches(const char* chars, size_t chars_len,
        const char* needle, size_t needle_len) {
    if (!chars || !needle || needle_len == 0 || needle_len > chars_len) return 0;
    if (needle_len == 1) {
        return (int64_t)str_count_byte(chars, chars_len, needle[0]);
    }
    int64_t count = 0;
    size_t pos = 0;
    for (;;) {
        size_t at = literal_find(chars, chars_len, pos, needle, needle_len);
        if (at == SIZE_MAX) return count;
        count++;
        pos = at + needle_len;
    }
}

static int64_t split_whitespace_part_count(const char* chars, size_t chars_len) {
    int64_t count = 0;
    size_t pos = 0;
    while (pos < chars_len) {
        while (pos < chars_len && (chars[pos] == ' ' || chars[pos] == '\t' ||
                chars[pos] == '\n' || chars[pos] == '\r' || chars[pos] == '\f' ||
                chars[pos] == '\v')) {
            pos++;
        }
        if (pos == chars_len) break;
        count++;
        while (pos < chars_len && chars[pos] != ' ' && chars[pos] != '\t' &&
                chars[pos] != '\n' && chars[pos] != '\r' && chars[pos] != '\f' &&
                chars[pos] != '\v') {
            pos++;
        }
    }
    return count;
}

static int64_t split_utf8_part_count(const char* chars, size_t chars_len) {
    int64_t count = 0;
    for (size_t pos = 0; pos < chars_len; count++) {
        int char_len = (int)str_utf8_char_len((unsigned char)chars[pos]);
        pos += char_len > 0 ? (size_t)char_len : 1;
    }
    return count;
}

static bool literal_type_pattern_item(Item type_item, Item* literal_item);
// runtime_pattern_from_type is declared in re2_wrapper.hpp (shared with io.grep)

// split(str, sep) - split string by separator; a constructor, so its result
// is an array of strings (S2.5.7)
static List* split_string_list(void) {
    List* result = list();
    if (!result) return NULL;
    LaneStorageDesc lane = {};
    if (lambda_type_lane_storage_desc(&TYPE_STRING, &lane)) {
        // Text split has a full inferred string[] result. Construct that
        // pointer carrier directly; an open incompatible mutation widens it,
        // while an explicit boundary may certify it (D4.3.3, D2.4.3).
        array_native_lane_configure((Array*)result, &lane);
    }
    return result;
}

static void split_adopt_string_lane(List* result) {
    if (!result || array_has_native_lane((Array*)result)) return;
    for (int64_t index = 0; index < result->length; index++) {
        if (get_type_id(result->items[index]) != LMD_TYPE_STRING) return;
    }
    LaneStorageDesc lane = {};
    if (!lambda_type_lane_storage_desc(&TYPE_STRING, &lane)) return;
    array_native_lane_configure((Array*)result, &lane);
    for (int64_t index = 0; index < result->length; index++) {
        Item value = result->items[index];
        if (!array_native_lane_store((Array*)result, index, value)) return;
    }
}

static void split_literal_string_into(Rooted<Item>& rooted_str,
        Rooted<Item>& rooted_sep, Rooted<List*>& rooted_result,
        uint32_t str_len, uint32_t sep_len, bool source_is_ascii) {
    const char* source_chars = rooted_str.get().get_chars();
    const char* separator_chars = rooted_sep.get().get_chars();
    int64_t part_count = count_literal_matches(source_chars, str_len,
        separator_chars, sep_len) + 1;
    (void)array_reserve_append_slots((Array*)rooted_result.get(), part_count);
    size_t start = 0;
    size_t p = 0;

    for (;;) {
        // Slice and append may collect, so retain indices and reload bytes.
        const char* str_chars = rooted_str.get().get_chars();
        const char* sep_chars = rooted_sep.get().get_chars();
        size_t at = literal_find(str_chars, str_len, p, sep_chars, sep_len);
        if (at == SIZE_MAX) break;
        String* part = split_heap_string_slice(rooted_str, start, at - start,
            source_is_ascii);
        array_push((Array*)rooted_result.get(), {.item = s2it(part)});
        p = at + sep_len;
        start = p;
    }

    String* part = split_heap_string_slice(rooted_str, start, str_len - start,
        source_is_ascii);
    array_push((Array*)rooted_result.get(), {.item = s2it(part)});
}

// Private MIR split storage. Two unsigned offsets fit in the positive
// int53 domain. Outside that range or for Unicode, keep the ordinary
// string array. Neither the offsets nor their owner escape (S17.1.1).
enum { SPLIT_OFFSET_BITS = 53 / 2, SPLIT_OFFSET_MASK = (1 << SPLIT_OFFSET_BITS) - 1 };

extern "C" Item lambda_split_spans(Item text, Item separator) {
    if (get_type_id(text) != LMD_TYPE_STRING || get_type_id(separator) != LMD_TYPE_STRING ||
            !text_item_is_ascii(text) || separator.get_len() != 1 ||
            text.get_len() > SPLIT_OFFSET_MASK || !text_item_is_ascii(separator))
        return fn_split(text, separator);
    RootFrame roots(2);
    Rooted<Item> source(roots, text);
    Rooted<Item> delimiter(roots, separator);
    size_t length = text.get_len();
    int64_t count = count_literal_matches(text.get_chars(), length, separator.get_chars(), 1) + 1;
    ArrayNum* offsets = array_num_new_uninit(ELEM_INT, count);
    if (!offsets || offsets->length != count) return ItemError;
    // allocation can move both strings. The scan itself cannot collect.
    const char* bytes = source.get().get_chars();
    const char* sep = delimiter.get().get_chars();
    int64_t* data = (int64_t*)offsets->data;
    size_t begin = 0;
    for (int64_t i = 0; i < count; i++) {
        size_t end = i + 1 == count ? length : literal_find(bytes, length, begin, sep, 1);
        data[i] = ((int64_t)begin << SPLIT_OFFSET_BITS) | (int64_t)end;
        begin = end + 1;
    }
    return {.array_num = offsets};
}

struct SplitSpan {
    int64_t start, length;
    bool read(Item source, Item token) {
        if (get_type_id(token) != LMD_TYPE_INT || get_type_id(source) != LMD_TYPE_STRING) return false;
        int64_t bits = lambda_int_item_to_i64(token);
        start = bits >> SPLIT_OFFSET_BITS;
        length = (bits & SPLIT_OFFSET_MASK) - start;
        return start >= 0 && length >= 0 && start + length <= source.get_len();
    }
};

static Item materialize_split_span(Item source, int64_t start, int64_t length) {
    RootFrame roots(1);
    Rooted<Item> text(roots, source);
    // s2it evaluates a non-null argument twice. Allocate and copy only once.
    String* part = split_heap_string_slice(text, start, length, true);
    return {.item = s2it(part)};
}

extern "C" Item lambda_span_field(Item source, Item table, Item key, int64_t materialize) {
    // Only the private producer above can supply numeric storage here.
    // Public split results and non-native indices retain checked dispatch.
    if (get_type_id(table) != LMD_TYPE_ARRAY_NUM) return fn_index(table, key);
    int64_t index;
    if (get_type_id(key) == LMD_TYPE_INT) index = lambda_int_item_to_i64(key);
    else if (!lambda_item_to_int64_exact(key, &index)) return fn_index(table, key);
    if ((uint64_t)index >= (uint64_t)table.array_num->length) return ItemNull;
    Item token = {.item = i2it(((int64_t*)table.array_num->data)[index])};
    if (!materialize) return token;
    SplitSpan span;
    if (!span.read(source, token)) return ItemError;
    return materialize_split_span(source, span.start, span.length);
}

extern "C" Item lambda_span_len(Item source, Item token) {
    SplitSpan span;
    return span.read(source, token) ? (Item){.item = i2it(span.length)} : fn_len_checked(token);
}

extern "C" Item lambda_span_compare(Item source, Item token, Item literal, int64_t negate) {
    SplitSpan span;
    if (!span.read(source, token))
        return negate ? fn_ne_value(token, literal) : fn_eq_value(token, literal);
    bool equal = span.length == literal.get_len() &&
        !memcmp(source.get_chars() + span.start, literal.get_chars(), span.length);
    return {.item = b2it(equal != (negate != 0) ? BOOL_TRUE : BOOL_FALSE)};
}

extern "C" Item lambda_span_find(Item source, Item token, Item needle) {
    SplitSpan span;
    if (!span.read(source, token)) return fn_index_of(token, needle);
    if (item_is_error(needle)) return needle;
    if (!is_text_type_id(get_type_id(needle))) return ItemNull;
    if (!needle.get_len()) return {.item = i2it(0)};
    size_t at = str_find(source.get_chars() + span.start, span.length, needle.get_chars(), needle.get_len());
    return fn_nullable_int_result(at == STR_NPOS ? -1 : (int64_t)at);
}

extern "C" Item lambda_span_slice(Item source, Item token, Item from, Item to) {
    SplitSpan span;
    if (!span.read(source, token)) return fn_slice3(token, from, to);
    GUARD_ERROR2(from, to);
    int64_t begin = 0, end = 0;
    if (lambda_slice_offsets(from, to, &begin, &end) != LAMBDA_SLICE_OK) return ItemNull;
    lambda_clamp_slice_range(span.length, &begin, &end);
    return materialize_split_span(source, span.start + begin, end - begin);
}

extern "C" Item lambda_span_int(Item source, Item token) {
    SplitSpan span;
    if (!span.read(source, token)) return fn_int(token);
    return lambda_int_from_text(source.get_chars() + span.start, span.length);
}

Item fn_split_literal_items(Item str_item, Item sep_item) {
    GUARD_ERROR2(str_item, sep_item);
    String* source = get_type_id(str_item) == LMD_TYPE_STRING ? it2s(str_item) : NULL;
    String* separator = get_type_id(sep_item) == LMD_TYPE_STRING ? it2s(sep_item) : NULL;
    if (!source || !separator || !source->is_ascii || !separator->is_ascii ||
            source->len == 0 || separator->len == 0) {
        log_error("split-literal-items: expected nonempty ASCII strings");
        return ItemError;
    }
    uint32_t str_len = source->len;
    uint32_t sep_len = separator->len;
    RootFrame roots(3);
    Rooted<Item> rooted_str(roots, str_item);
    Rooted<Item> rooted_sep(roots, sep_item);
    Rooted<List*> rooted_result(roots, list());
    if (!rooted_result.get()) return ItemError;
    split_literal_string_into(rooted_str, rooted_sep, rooted_result,
        str_len, sep_len, true);
    return {.array = rooted_result.get()};
}

Item fn_split(Item str_item, Item sep_item) {
    // every split operand participates in dispatch, so no error may fall through to null or whitespace handling
    GUARD_ERROR2(str_item, sep_item);
    TypeId str_type = get_type_id(str_item);
    TypeId sep_type = get_type_id(sep_item);

    Item literal_pattern = {.item = 0};
    if (literal_type_pattern_item(sep_item, &literal_pattern)) {
        sep_item = literal_pattern;
        sep_type = LMD_TYPE_STRING;
    }

    // typed array split: split(arr, n) → n equal parts along axis 0
    if (str_type == LMD_TYPE_ARRAY_NUM) {
        int64_t n = 0;
        if (!lambda_item_to_int64_exact(sep_item, &n)) {
            return ItemNull;
        }
        return fn_array_split(str_item, n, 0);
    }

    // null separator means split on whitespace (Python convention)
    bool null_sep = (sep_type == LMD_TYPE_NULL);

    // pattern-based split: split(str, pattern)
    if (sep_type == LMD_TYPE_TYPE) {
        Type* type = (Type*)(sep_item.item & 0x00FFFFFFFFFFFFFF);
        TypePattern* pattern = runtime_pattern_from_type(type);
        if (pattern) {
            if (pattern->is_symbol) {
                return ItemNull;
            }
            if (str_type == LMD_TYPE_NULL) return {.array = split_string_list()};
            if (!is_text_type_id(str_type)) {
                return ItemNull;
            }
            List* ps = pattern_split(pattern, str_item, false);
            if (ps) split_adopt_string_lane(ps);
            return {.array = ps};
        }
    }

    if ((str_type != LMD_TYPE_NULL && !is_text_type_id(str_type)) ||
        (!null_sep && !is_text_type_id(sep_type))) {
        return ItemNull;
    }
    if (str_type == LMD_TYPE_NULL) return {.array = split_string_list()};

    RootFrame roots(3);
    Rooted<Item> rooted_str(roots, str_item);
    Rooted<Item> rooted_sep(roots, sep_item);
    Rooted<List*> rooted_result(roots, (List*)NULL);

    uint32_t str_len = str_item.get_len();
    uint32_t sep_len = null_sep ? 0 : sep_item.get_len();

    // Segments are separate elements, so every append below uses array_push,
    // which stores the item verbatim (D3.3.1). list_push would concatenate each
    // string onto the previous one under S16.7's content rules.
    List* result = split_string_list();
    rooted_result.set(result);
    bool source_is_ascii = text_item_is_ascii(rooted_str.get());

    if (!rooted_str.get().get_chars() || str_len == 0) {
        // S17.1.1 (ECMAScript rule): an empty subject yields [] when the
        // delimiter matches the empty string — the empty separator, and the
        // Python-shaped whitespace form which has no JS analogue — and [""]
        // otherwise, matching "".split(",") === [""].
        if (!null_sep && sep_len != 0) {
            (void)array_reserve_append_slots((Array*)rooted_result.get(), 1);
            String* only = split_heap_string_slice(rooted_str, 0, 0, source_is_ascii);
            array_push((Array*)rooted_result.get(), {.item = s2it(only)});
        }
        return {.array = rooted_result.get()};
    }

    if (null_sep) {
        // null separator: split on whitespace (like Python str.split(None))
        // strips leading/trailing whitespace, splits on runs of whitespace
        const char* source_chars = rooted_str.get().get_chars();
        int64_t part_count = split_whitespace_part_count(source_chars, str_len);
        (void)array_reserve_append_slots((Array*)rooted_result.get(), part_count);
        size_t p = 0;
        while (p < str_len) {
            const char* str_chars = rooted_str.get().get_chars();
            // skip whitespace
            while (p < str_len && (str_chars[p] == ' ' || str_chars[p] == '\t' || str_chars[p] == '\n' ||
                    str_chars[p] == '\r' || str_chars[p] == '\f' || str_chars[p] == '\v')) {
                p++;
            }
            if (p >= str_len) break;
            // find end of word
            size_t word_start = p;
            while (p < str_len && str_chars[p] != ' ' && str_chars[p] != '\t' && str_chars[p] != '\n' &&
                    str_chars[p] != '\r' && str_chars[p] != '\f' && str_chars[p] != '\v') {
                p++;
            }
            String* part = split_heap_string_slice(rooted_str, word_start, p - word_start,
                source_is_ascii);
            array_push((Array*)rooted_result.get(), {.item = s2it(part)});
        }
        return {.array = rooted_result.get()};
    }

    if (!rooted_sep.get().get_chars() || sep_len == 0) {
        // empty string separator: split into individual characters
        const char* source_chars = rooted_str.get().get_chars();
        int64_t part_count = split_utf8_part_count(source_chars, str_len);
        (void)array_reserve_append_slots((Array*)rooted_result.get(), part_count);
        size_t p = 0;
        while (p < str_len) {
            const char* str_chars = rooted_str.get().get_chars();
            int char_len = (int)str_utf8_char_len((unsigned char)str_chars[p]);
            if (char_len <= 0) char_len = 1;  // fallback for invalid UTF-8
            String* part = split_heap_string_slice(rooted_str, p, (size_t)char_len,
                source_is_ascii);
            array_push((Array*)rooted_result.get(), {.item = s2it(part)});
            p += char_len;
        }
        return {.array = rooted_result.get()};
    }

    // Both Lambda's inferred lane and JS's tagged lane use one literal scan.
    split_literal_string_into(rooted_str, rooted_sep, rooted_result, str_len,
        sep_len, source_is_ascii);

    return {.array = rooted_result.get()};
}

// split(str, sep, keep_delim) - 3-arg version with keep_delim boolean
// split(arr, n, axis) - typed array split into n equal parts along axis
Item fn_split3(Item str_item, Item sep_item, Item keep_item) {
    GUARD_ERROR3(str_item, sep_item, keep_item);
    TypeId str_type = get_type_id(str_item);
    TypeId sep_type = get_type_id(sep_item);
    TypeId keep_type = get_type_id(keep_item);

    Item literal_pattern = {.item = 0};
    if (literal_type_pattern_item(sep_item, &literal_pattern)) {
        sep_item = literal_pattern;
        sep_type = LMD_TYPE_STRING;
    }

    // typed array split with explicit axis: split(arr, n, axis)
    if (str_type == LMD_TYPE_ARRAY_NUM) {
        int64_t n = 0, axis = 0;
        if (!lambda_item_to_int64_exact(sep_item, &n) ||
                !lambda_item_to_int64_exact(keep_item, &axis)) {
            return ItemNull;
        }
        return fn_array_split(str_item, n, axis);
    }

    if (keep_type != LMD_TYPE_BOOL && keep_type != LMD_TYPE_NULL) return ItemNull;
    bool keep_delim = (keep_type == LMD_TYPE_BOOL && it2b(keep_item));

    // pattern-based split with keep_delim
    if (sep_type == LMD_TYPE_TYPE) {
        Type* type = (Type*)(sep_item.item & 0x00FFFFFFFFFFFFFF);
        TypePattern* pattern = runtime_pattern_from_type(type);
        if (pattern) {
            if (pattern->is_symbol) {
                return ItemNull;
            }
            if (str_type == LMD_TYPE_NULL) return {.array = split_string_list()};
            if (!is_text_type_id(str_type)) {
                return ItemNull;
            }
            List* ps = pattern_split(pattern, str_item, keep_delim);
            if (ps) split_adopt_string_lane(ps);
            return {.array = ps};
        }
    }

    // string-based split with keep_delim
    if (!keep_delim) {
        // no keep_delim, delegate to 2-arg version
        return fn_split(str_item, sep_item);
    }

    // keep_delim string split
    if ((str_type != LMD_TYPE_NULL && !is_text_type_id(str_type)) ||
        (!is_text_type_id(sep_type))) {
        return ItemNull;
    }
    if (str_type == LMD_TYPE_NULL) return {.array = split_string_list()};

    uint32_t str_len = str_item.get_len();
    uint32_t sep_len = sep_item.get_len();

    RootFrame roots(3);
    Rooted<Item> rooted_str(roots, str_item);
    Rooted<Item> rooted_sep(roots, sep_item);
    Rooted<List*> rooted_result(roots, (List*)NULL);


    List* result = split_string_list();
    rooted_result.set(result);
    if (!rooted_str.get().get_chars() || str_len == 0 || !rooted_sep.get().get_chars() || sep_len == 0) {
        return {.array = rooted_result.get()};
    }

    bool source_is_ascii = text_item_is_ascii(rooted_str.get());
    bool separator_is_ascii = text_item_is_ascii(rooted_sep.get());
    int64_t match_count = count_literal_matches(rooted_str.get().get_chars(), str_len,
        rooted_sep.get().get_chars(), sep_len);
    (void)array_reserve_append_slots((Array*)rooted_result.get(),
        match_count * 2 + 1);
    size_t start = 0;
    size_t p = 0;

    for (;;) {
        // re-read after every allocating round, as in fn_split
        const char* str_chars = rooted_str.get().get_chars();
        const char* sep_chars = rooted_sep.get().get_chars();
        size_t at = literal_find(str_chars, str_len, p, sep_chars, sep_len);
        if (at == SIZE_MAX) break;
        // push part before separator
        String* part = split_heap_string_slice(rooted_str, start, at - start,
            source_is_ascii);
        array_push((Array*)rooted_result.get(), {.item = s2it(part)});

        // push the delimiter
        String* delim = split_heap_string_slice(rooted_sep, 0, sep_len,
            separator_is_ascii);
        array_push((Array*)rooted_result.get(), {.item = s2it(delim)});

        p = at + sep_len;
        start = p;
    }

    // add the last part
    String* part = split_heap_string_slice(rooted_str, start, str_len - start,
        source_is_ascii);
    array_push((Array*)rooted_result.get(), {.item = s2it(part)});

    return {.array = rooted_result.get()};
}

// ord raw helper — -1 is retained only for C/JS adapters.
// The public Lambda wrapper below converts absence to null.
int64_t fn_ord_str(String* str) {
    // 0 is U+0000, a real character, so it cannot stand for "no answer".
    if (!str || str->len == 0) return -1;
    uint32_t codepoint = 0;
    int decoded = str_utf8_decode(str->chars, str->len, &codepoint);
    if (decoded <= 0) return -1;
    return (int64_t)codepoint;
}

int64_t fn_ord_raw(Item str_item) {
    TypeId type = get_type_id(str_item);

    // Code points are non-negative, so the raw -1 sentinel cannot collide with
    // a real answer. The Lambda wrapper normalizes it to the uniform null value.
    if (!is_text_type_id(type)) {
        log_debug("fn_ord: argument must be a string or symbol, got type %d", type);
        return -1;
    }

    const char* chars = str_item.get_chars();
    uint32_t byte_len = str_item.get_len();

    // an empty string has no first character, so it has no ordinal
    if (!chars || byte_len == 0) {
        return -1;
    }

    uint32_t codepoint = 0;
    int decoded = str_utf8_decode(chars, byte_len, &codepoint);
    if (decoded <= 0) {
        return -1; // invalid UTF-8
    }
    return (int64_t)codepoint;
}

Item fn_ord(Item str_item) {
    GUARD_ERROR1(str_item);
    return fn_nullable_int_result(fn_ord_raw(str_item));
}


// chr(int) - return 1-char string from Unicode code point
Item fn_chr(Item cp_item) {
    GUARD_ERROR1(cp_item);
    TypeId type = get_type_id(cp_item);

    // return empty string for null/invalid input
    if (type == LMD_TYPE_NULL) {
        String* empty = heap_strcpy("", 0);
        return {.item = s2it(empty)};
    }

    int64_t codepoint = 0;
    if (!lambda_item_to_int64_exact(cp_item, &codepoint) ||
            codepoint < 0 || codepoint > 0x10FFFF) {
        log_debug("fn_chr: code point %lld out of range (0..0x10FFFF)", (long long)codepoint);
        String* empty = heap_strcpy("", 0);
        return {.item = s2it(empty)};
    }

    // immutable ASCII characters share the same storage as string indexing and JS.
    if (codepoint < 128) {
        String* shared = get_ascii_char_string((unsigned char)codepoint);
        if (shared) return {.item = s2it(shared)};
    }

    char buf[4];
    size_t len = str_utf8_encode((uint32_t)codepoint, buf, sizeof(buf));
    if (len == 0) {
        String* empty = heap_strcpy("", 0);
        return {.item = s2it(empty)};  // invalid code point (e.g., surrogate)
    }

    String* result = heap_strcpy(buf, len);
    return {.item = s2it(result)};
}

// Expose only Unicode metadata; terminal width accumulation stays in Lambda.
Item fn_io_cell_width(Item cp_item) {
    GUARD_ERROR1(cp_item);
    int64_t cp = 0;
    if (!lambda_item_to_int64_exact(cp_item, &cp) || cp < 0 || cp > 0x10FFFF ||
            (cp >= 0xD800 && cp <= 0xDFFF)) return ItemNull;
    return {.item = i2it(utf8proc_charwidth((utf8proc_int32_t)cp))};
}

Item fn_io_unicode_category(Item cp_item) {
    GUARD_ERROR1(cp_item);
    int64_t cp = 0;
    if (!lambda_item_to_int64_exact(cp_item, &cp) || cp < 0 || cp > 0x10FFFF ||
            (cp >= 0xD800 && cp <= 0xDFFF)) return ItemNull;
    const char* category = utf8proc_category_string((utf8proc_int32_t)cp);
    return {.item = s2it(heap_strcpy(category, strlen(category)))};
}

// join(strs, sep) - join list of strings with separator
Item fn_join2(Item list_item, Item sep_item) {
    GUARD_ERROR2(list_item, sep_item);
    TypeId list_type = get_type_id(list_item);
    TypeId sep_type = get_type_id(sep_item);

    // null list joins to null
    if (list_type == LMD_TYPE_NULL) return ItemNull;

    if (list_type != LMD_TYPE_ARRAY && list_type != LMD_TYPE_ARRAY) {
        log_debug("fn_join2: first argument must be a list or array");
        return ItemError;
    }

    // allow null/empty separator - treat as empty string
    const char* sep_chars = nullptr;
    size_t sep_len = 0;

    if (is_text_type_id(sep_type)) {
        sep_chars = sep_item.get_chars();
        sep_len = sep_chars ? sep_item.get_len() : 0;
    } else if (sep_type != LMD_TYPE_NULL) {
        log_debug("fn_join2: separator must be a string, symbol, or null");
        return ItemError;
    }

    RootFrame roots(2);
    if (!roots.valid()) return ItemError;
    Rooted<Item> rooted_list(roots, list_item);
    Rooted<Item> rooted_sep(roots, sep_item);

    // calculate total length and carry the conservative ASCII proof through
    // the existing pass so joined ASCII strings retain O(1) indexing.
    size_t total_len = 0;
    List* source = list_item.array;
    int64_t count = source->length;
    bool is_ascii = sep_type == LMD_TYPE_NULL || text_item_is_ascii(sep_item);
    for (int64_t i = 0; i < count; i++) {
        // A native-lane source stores raw payloads in `items[]`, so read it
        // through the lane accessor -- `split()` produces such a list (D3.3.1).
        Item item = array_item_read((Array*)source, i);
        TypeId item_type = get_type_id(item);
        if (is_text_type_id(item_type)) {
            // classification already proves String storage; retain that proof for its metadata.
            String* string = item_type == LMD_TYPE_STRING ? item.get_string() : nullptr;
            size_t length = string ? string->len : item.get_len();
            if (!lam::checked_add(total_len, length, &total_len)) return ItemError;
            is_ascii = is_ascii && (string ? string->is_ascii : text_item_is_ascii(item));
        }
    }

    if (count > 1 && sep_len > 0) {
        if (!lam::checked_mul_add((size_t)(count - 1), sep_len, total_len, &total_len)) return ItemError;
    }

    // the heap allocator takes a signed byte count; reject overflow before narrowing.
    if (total_len > (size_t)INT_MAX - sizeof(String) - 1) return ItemError;
    String* result = (String *)heap_alloc(sizeof(String) + total_len + 1, LMD_TYPE_STRING);
    if (!result) return ItemError;
    // Result allocation may compact container storage and can reclaim the
    // separator unless both semantic inputs remain exact-rooted.
    list_item = rooted_list.get();
    sep_item = rooted_sep.get();
    sep_chars = is_text_type_id(sep_type) ? sep_item.get_chars() : nullptr;
    result->len = total_len;
    result->flags = 0;
    result->is_ascii = is_ascii ? 1 : 0;

    // build result
    char* p = result->chars;

    source = list_item.array;
    for (int64_t i = 0; i < count; i++) {
        if (i > 0 && sep_len > 0) {
            memcpy(p, sep_chars, sep_len);
            p += sep_len;
        }
        // A native-lane source stores raw payloads in `items[]`, so read it
        // through the lane accessor -- `split()` produces such a list (D3.3.1).
        Item item = array_item_read((Array*)source, i);
        TypeId item_type = get_type_id(item);
        if (is_text_type_id(item_type)) {
            const char* item_chars = item.get_chars();
            uint32_t item_len = item.get_len();
            if (item_chars && item_len > 0) {
                memcpy(p, item_chars, item_len);
                p += item_len;
            }
        }
    }

    result->chars[total_len] = '\0';
    return {.item = s2it(result)};
}

typedef struct FindReplaceOptions {
    int64_t limit;
    int64_t last;
    bool has_limit;
    bool has_last;
    bool ignore_case;
} FindReplaceOptions;

static bool parse_find_replace_options(Item options_item, FindReplaceOptions* options) {
    options->limit = 0;
    options->last = 0;
    options->has_limit = false;
    options->has_last = false;
    options->ignore_case = false;
    TypeId options_type = get_type_id(options_item);
    if (options_type == LMD_TYPE_NULL) return true;
    if (options_type != LMD_TYPE_MAP) {
        log_debug("parse_find_replace_options: options must be a map");
        return false;
    }

    // D3.1.1: an object cannot be viewed as a Map* — its shape and buffer sit
    // at Element's offsets — so the attribute face is reached by kind.
    TypeMap* options_shape = lambda_attr_shape(options_type, options_item.map);
    void* options_data = lambda_attr_data(options_type, options_item.map);
    // an empty map has no shape or buffer, and sets no option; it was
    // rejected, so `replace(s, "a", "-", {})` returned an error
    if (!options_shape || !options_data) return true;
    bool is_found = false;
    Item limit_item = _map_get(options_shape, options_data, "limit", &is_found);
    if (is_found && get_type_id(limit_item) != LMD_TYPE_NULL) {
        int64_t limit = 0;
        if (!lambda_item_to_int64_exact(limit_item, &limit)) {
            log_debug("parse_find_replace_options: limit must be an integer");
            return false;
        }
        if (limit < 0) {
            log_debug("parse_find_replace_options: limit must be non-negative");
            return false;
        }
        options->limit = limit;
        options->has_limit = true;
    }

    is_found = false;
    Item last_item = _map_get(options_shape, options_data, "last", &is_found);
    if (is_found && get_type_id(last_item) != LMD_TYPE_NULL) {
        int64_t last = 0;
        if (!lambda_item_to_int64_exact(last_item, &last)) {
            log_debug("parse_find_replace_options: last must be an integer");
            return false;
        }
        if (last < 0) {
            log_debug("parse_find_replace_options: last must be non-negative");
            return false;
        }
        options->last = last;
        options->has_last = true;
    }
    if (options->has_limit && options->has_last) {
        log_debug("parse_find_replace_options: limit and last cannot be used together");
        return false;
    }

    is_found = false;
    Item ignore_item = _map_get(options_shape, options_data, "ignore_case", &is_found);
    if (is_found && get_type_id(ignore_item) != LMD_TYPE_NULL) {
        if (get_type_id(ignore_item) != LMD_TYPE_BOOL) {
            log_debug("parse_find_replace_options: ignore_case must be bool");
            return false;
        }
        options->ignore_case = it2b(ignore_item);
    }
    return true;
}

static int64_t options_legacy_pattern_limit(FindReplaceOptions options) {
    if (options.has_last) return options.last == 0 ? 0 : -options.last;
    if (options.has_limit) return options.limit;
    return 0;
}

static void select_match_window(int64_t total, FindReplaceOptions options, int64_t* first, int64_t* count) {
    *first = 0;
    if (total <= 0) {
        *count = 0;
        return;
    }
    if (options.has_last) {
        if (options.last <= 0) {
            *count = 0;
            return;
        }
        int64_t requested = options.last;
        if (requested < total) {
            *first = total - requested;
            *count = requested;
        } else {
            *count = total;
        }
    } else if (options.has_limit) {
        *count = options.limit < total ? options.limit : total;
    } else {
        *count = total;
    }
}

static bool item_string_is_ascii(Item item, TypeId item_type) {
    if (item_type == LMD_TYPE_NULL || item_type == LMD_TYPE_SYMBOL) return true;
    if (item_type != LMD_TYPE_STRING) return false;
    String* str = item.get_safe_string();
    return str && str->is_ascii != 0;
}

static bool literal_type_pattern_item(Item type_item, Item* literal_item) {
    if (!literal_item || get_type_id(type_item) != LMD_TYPE_TYPE) return false;
    Type* type = type_item.type;
    if (!type) return false;
    // TypePattern shares the TYPE tag but has no TypeType payload; only the
    // simple wrapper layout may be unwrapped before inspecting a literal.
    if (type->type_id == LMD_TYPE_TYPE && type->kind == TYPE_KIND_SIMPLE) {
        type = ((TypeType*)type)->type;
    }
    if (!type || !type->is_literal || type->type_id != LMD_TYPE_STRING) return false;
    String* literal = ((TypeString*)type)->string;
    if (!literal) return false;
    *literal_item = (Item){.item = s2it(literal)};
    return true;
}

TypePattern* runtime_pattern_from_type(Type* type) {
    if (!type) return nullptr;
    if (type->kind == TYPE_KIND_PATTERN) return (TypePattern*)type;
    const char* error_msg = nullptr;
    return compile_literal_type_pattern(context ? context->pool : nullptr,
        type, false, &error_msg);
}

// replace() of one byte by one byte at every match: a branch-free select over
// the whole source, which the compiler vectorizes (NEON/SSE2), instead of a
// search per match -- DNA complement chains match every third or fourth byte.
static void translate_byte(char* __restrict dest, const char* __restrict src,
        size_t len, char from, char to) {
    for (size_t i = 0; i < len; i++) dest[i] = src[i] == from ? to : src[i];
}

static Item fn_replace_impl(Item str_item, Item old_item, Item new_item, FindReplaceOptions options) {
    TypeId str_type = get_type_id(str_item);
    TypeId old_type = get_type_id(old_item);
    TypeId new_type = get_type_id(new_item);

    // null string has nothing to replace
    if (str_type == LMD_TYPE_NULL) return ItemNull;
    // S7.10.7: validate the text faces before null-pattern short-circuiting.
    if (!is_text_type_id(str_type) ||
            (new_type != LMD_TYPE_NULL && !is_text_type_id(new_type))) return ItemNull;
    // null search pattern means nothing to find — return string unchanged
    if (old_type == LMD_TYPE_NULL) return str_item;
    // null replacement — treat as empty string (delete matches)
    // note: transpiler converts "" to ITEM_NULL, so we must handle this without calling get_chars on null
    bool new_is_null = (new_type == LMD_TYPE_NULL);

    // Literal-only type aliases remain exact string needles for the search APIs.
    Item literal_pattern = {.item = 0};
    if (literal_type_pattern_item(old_item, &literal_pattern)) {
        old_item = literal_pattern;
        old_type = LMD_TYPE_STRING;
    }

    // pattern-based replacement: replace(str, pattern, repl_str[, options])
    if (old_type == LMD_TYPE_TYPE) {
        Type* type = (Type*)(old_item.item & 0x00FFFFFFFFFFFFFF);
        TypePattern* pattern = runtime_pattern_from_type(type);
        if (pattern) {
            if (pattern->is_symbol) {
                return ItemNull;
            }
            // an empty subject still holds an empty match, which a pattern
            // like \(d*) replaces (S17.6.1): "" becomes "-", as in JS
            const char* str_chars = str_item.get_chars();
            uint32_t str_len = str_item.get_len();
            if (!str_chars) { str_chars = ""; str_len = 0; }
            const char* repl_chars = new_is_null ? "" : new_item.get_chars();
            uint32_t repl_len = new_is_null ? 0 : new_item.get_len();

            if ((options.has_limit && options.limit == 0) ||
                (options.has_last && options.last == 0)) return str_item;
            int64_t pattern_limit = options_legacy_pattern_limit(options);
            // S17.6.1: one semantics with or without options. Matches step as
            // ECMAScript replaceAll steps them, empty ones included, and the
            // replacement is literal text. The plain call used RE2's
            // GlobalReplace, which skipped an empty match after a non-empty one
            // and rewrote `\0`..`\9` in the replacement.
            String* result = pattern_replace_all_options(pattern, str_chars, str_len,
                repl_chars ? repl_chars : "", repl_chars ? repl_len : 0,
                pattern_limit, options.ignore_case);
            if (!result) return str_item;
            return {.item = s2it(result)};
        }
    }

    if (!is_text_type_id(old_type)) return ItemNull;

    const char* str_chars = str_item.get_chars();
    uint32_t str_len = str_item.get_len();
    const char* old_chars = old_item.get_chars();
    uint32_t old_len = old_item.get_len();
    const char* new_chars = new_is_null ? "" : new_item.get_chars();
    uint32_t new_len_val = new_is_null ? 0 : new_item.get_len();

    if (!str_chars || str_len == 0) return str_item;
    if (!old_chars || old_len == 0) return str_item;  // nothing to replace

    // S17.7.1: case-insensitive literal text folds as a pattern does, in RE2
    if (options.ignore_case) {
        if ((options.has_limit && options.limit == 0) ||
            (options.has_last && options.last == 0)) return str_item;
        String* replaced = literal_replace_all_ignore_case(str_chars, str_len, old_chars,
            old_len, new_chars ? new_chars : "", new_chars ? new_len_val : 0,
            options_legacy_pattern_limit(options));
        if (!replaced) return str_item;
        if (str_type != LMD_TYPE_SYMBOL) return {.item = s2it(replaced)};
        // copy the bytes out first: allocating the symbol may collect `replaced`
        StrBuf* bytes = strbuf_new_cap(replaced->len + 1);
        strbuf_append_str_n(bytes, replaced->chars, replaced->len);
        Symbol* symbol = heap_create_symbol(bytes->str, bytes->length);
        strbuf_free(bytes);
        return {.item = y2it(symbol)};
    }

    int64_t total = count_literal_matches(str_chars, str_len, old_chars, old_len);
    int64_t first = 0, replace_count = 0;
    // Limit is applied before replacement so first/last-N semantics match find().
    select_match_window(total, options, &first, &replace_count);
    if (replace_count == 0) return str_item;

    size_t replacement_len = new_chars ? new_len_val : 0;
    size_t new_len = str_len + (size_t)replace_count * (replacement_len - old_len);

    char* dest = NULL;
    String* result = NULL;
    char* symbol_buf = NULL;
    if (str_type == LMD_TYPE_SYMBOL) {
        symbol_buf = (char*)pool_alloc(context->pool, new_len + 1);
        dest = symbol_buf;
    } else {
        result = (String *)heap_alloc(sizeof(String) + new_len + 1, LMD_TYPE_STRING);
        result->len = new_len;
        // Preserve is_ascii when both source and replacement are ASCII; otherwise byte-indexing callers may fall back to UTF-8 scans.
        bool src_ascii = item_string_is_ascii(str_item, str_type);
        bool repl_ascii = new_is_null || item_string_is_ascii(new_item, new_type);
        result->flags = 0;
        result->is_ascii = (src_ascii && repl_ascii) ? 1 : 0;
        dest = result->chars;
    }

    if (old_len == 1 && replacement_len == 1 && replace_count == total) {
        translate_byte(dest, str_chars, str_len, old_chars[0], new_chars[0]);
        dest += str_len;
    } else {
        // Copy the span before each selected match, then its replacement;
        // matches outside the window stay inside the copied spans.
        size_t copied = 0;
        size_t pos = 0;
        int64_t ordinal = 0;
        int64_t replaced = 0;
        while (replaced < replace_count) {
            size_t at = literal_find(str_chars, str_len, pos, old_chars, old_len);
            if (at == SIZE_MAX) break;
            if (ordinal >= first) {
                memcpy(dest, str_chars + copied, at - copied);
                dest += at - copied;
                if (replacement_len > 0) {
                    memcpy(dest, new_chars, replacement_len);
                    dest += replacement_len;
                }
                copied = at + old_len;
                replaced++;
            }
            ordinal++;
            pos = at + old_len;
        }
        memcpy(dest, str_chars + copied, str_len - copied);
        dest += str_len - copied;
    }
    *dest = '\0';

    if (str_type == LMD_TYPE_SYMBOL) return {.item = y2it(heap_create_symbol(symbol_buf, new_len))};
    return {.item = s2it(result)};
}

// replace(str, old, new) - replace all occurrences of old with new
Item fn_replace(Item str_item, Item old_item, Item new_item) {
    GUARD_ERROR3(str_item, old_item, new_item);
    FindReplaceOptions options = {0, 0, false, false, false};
    return fn_replace_impl(str_item, old_item, new_item, options);
}

Item fn_replace3(Item str_item, Item old_item, Item new_item) {
    return fn_replace(str_item, old_item, new_item);
}

Item fn_replace4(Item str_item, Item old_item, Item new_item, Item options_item) {
    GUARD_ERROR3(str_item, old_item, new_item);
    if (get_type_id(options_item) == LMD_TYPE_ERROR) return options_item;
    FindReplaceOptions options;
    if (!parse_find_replace_options(options_item, &options)) return ItemNull;
    return fn_replace_impl(str_item, old_item, new_item, options);
}

static Item find_empty_result(bool count_only) {
    return count_only ? Item{.item = i2it(0)} : Item{.array = array()};
}

// len(null) is zero, including when the match-array allocation is fused away.
static Item find_invalid_result(bool count_only) {
    return count_only ? Item{.item = i2it(0)} : ItemNull;
}

static Item fn_find_impl(Item source_item, Item pattern_item, FindReplaceOptions options,
        bool count_only = false) {
    TypeId source_type = get_type_id(source_item);
    TypeId pattern_type = get_type_id(pattern_item);

    Item literal_pattern = {.item = 0};
    if (literal_type_pattern_item(pattern_item, &literal_pattern)) {
        pattern_item = literal_pattern;
        pattern_type = LMD_TYPE_STRING;
    }

    if (source_type != LMD_TYPE_NULL && !is_text_type_id(source_type)) {
        return find_invalid_result(count_only);
    }

    const char* str_chars = source_type == LMD_TYPE_NULL ? "" : source_item.get_chars();
    uint32_t str_len = source_type == LMD_TYPE_NULL ? 0 : source_item.get_len();
    // a pattern can match the empty subject (`"" is \(d*)`), so only the
    // literal search below may skip it
    if (!str_chars) { str_chars = ""; str_len = 0; }

    // pattern argument: check if it's a TypePattern
    if (pattern_type == LMD_TYPE_TYPE) {
        Type* type = (Type*)(pattern_item.item & 0x00FFFFFFFFFFFFFF);
        TypePattern* pattern = runtime_pattern_from_type(type);
        if (pattern) {
            if (pattern->is_symbol) {
                return find_invalid_result(count_only);
            }
            if (source_type == LMD_TYPE_NULL) return find_empty_result(count_only);
            if ((options.has_limit && options.limit == 0) ||
                (options.has_last && options.last == 0)) {
                return find_empty_result(count_only);
            }
            int64_t pattern_limit = options_legacy_pattern_limit(options);
            if (count_only) return {.item = i2it(pattern_find_count_options(pattern,
                str_chars, str_len, pattern_limit, options.ignore_case))};
            List* r = pattern_find_all_options(pattern, str_chars, str_len, pattern_limit, options.ignore_case);
            return {.array = r};
        }
    }

    // plain string search
    if (!is_text_type_id(pattern_type)) {
        return find_invalid_result(count_only);
    }
    if (str_len == 0) return find_empty_result(count_only);

    const char* needle = pattern_item.get_chars();
    uint32_t needle_len = pattern_item.get_len();

    if (!needle || needle_len == 0) return find_empty_result(count_only);

    // S17.7.1: case-insensitive literal text folds as a pattern does, in RE2
    if (options.ignore_case) {
        // literal folding keeps its existing checked search; the pattern and
        // byte-literal paths below can count without constructing match records.
        if (count_only) {
            RootFrame roots(1);
            Rooted<Item> found(roots, ItemNull);
            found.set(fn_find_impl(source_item, pattern_item, options));
            return fn_len_checked(found.get());
        }
        List* result = list();
        RootFrame roots(1);
        Rooted<List*> rooted_result(roots, result);
        if ((options.has_limit && options.limit == 0) ||
            (options.has_last && options.last == 0)) return {.array = rooted_result.get()};
        List* found = literal_find_all_ignore_case(str_chars, str_len, needle, needle_len,
            options_legacy_pattern_limit(options));
        return found ? (Item){.array = (Array*)found} : (Item){.array = rooted_result.get()};
    }

    int64_t total = count_literal_matches(str_chars, str_len, needle, needle_len);
    int64_t first = 0, selected_count = 0;
    // Limit selects the visible match window; replacement uses the same helper.
    select_match_window(total, options, &first, &selected_count);
    if (count_only) return {.item = i2it(selected_count)};
    List* result = list();
    RootFrame roots(2);
    Rooted<List*> rooted_result(roots, result);
    Rooted<Map*> rooted_match(roots, (Map*)NULL);
    if (selected_count == 0) return {.array = rooted_result.get()};

    int64_t ordinal = 0;
    int64_t pushed = 0;
    size_t pos = 0;
    size_t indexed_byte = 0;
    int64_t indexed_codepoints = 0;
    while (pushed < selected_count) {
        size_t at = literal_find(str_chars, str_len, pos, needle, needle_len);
        if (at == SIZE_MAX) break;
        if (ordinal >= first) {
            // Match and slice offsets share the same code-point index unit.
            indexed_codepoints += (int64_t)str_utf8_count(str_chars + indexed_byte,
                at - indexed_byte);
            indexed_byte = at;
            Map* m = create_match_map_ext(str_chars + at, needle_len, indexed_codepoints);
            // The match is not reachable from the result until list_push
            // finishes, and that push may grow the list and collect.
            rooted_match.set(m);
            // find() builds an array of matches: the verbatim append
            array_push_verbatim((Array*)rooted_result.get(), {.map = rooted_match.get()});
            rooted_match.set((Map*)NULL);
            pushed++;
        }
        ordinal++;
        pos = at + needle_len;
    }

    return {.array = rooted_result.get()};
}

// find(str, pattern_or_string) -> [{value, index}, ...]
// Finds all non-overlapping matches in the source string.
// Second argument can be a string literal or a compiled pattern.
Item fn_find2(Item source_item, Item pattern_item) {
    GUARD_ERROR2(source_item, pattern_item);
    FindReplaceOptions options = {0, 0, false, false, false};
    return fn_find_impl(source_item, pattern_item, options);
}

static Item find_with_options(Item source_item, Item pattern_item,
        Item options_item, bool count_only) {
    GUARD_ERROR3(source_item, pattern_item, options_item);
    FindReplaceOptions options;
    if (!parse_find_replace_options(options_item, &options)) return find_invalid_result(count_only);
    return fn_find_impl(source_item, pattern_item, options, count_only);
}

// find(str, pattern, options) -> [{value, index}, ...] or null
Item fn_find3(Item source_item, Item pattern_item, Item options_item) {
    return find_with_options(source_item, pattern_item, options_item, false);
}

// a sole len consumer observes the same match window and errors, without
// allocating the discarded array/maps (S2.5.7v4, S7.9.3, S17.7.1).
Item fn_len_find2(Item source_item, Item pattern_item) {
    GUARD_ERROR2(source_item, pattern_item);
    FindReplaceOptions options = {0, 0, false, false, false};
    return fn_find_impl(source_item, pattern_item, options, true);
}

Item fn_len_find3(Item source_item, Item pattern_item, Item options_item) {
    return find_with_options(source_item, pattern_item, options_item, true);
}

// normalize with 1 arg (defaults to NFC)
Item fn_normalize1(Item str_item) {
    Item nfc_type = {.item = s2it(heap_strcpy((char*)"nfc", 3))};
    return fn_normalize(str_item, nfc_type);
}

// datetime() - creates current DateTime in UTC
DateTime fn_datetime0() {
    DateTime dt;
    memset(&dt, 0, sizeof(DateTime));

    // get current time
    time_t now = time(NULL);
    struct tm* tm_utc = gmtime(&now);
    if (tm_utc) {
        DATETIME_SET_YEAR_MONTH(&dt, tm_utc->tm_year + 1900, tm_utc->tm_mon + 1);
        dt.day = tm_utc->tm_mday;
        dt.hour = tm_utc->tm_hour;
        dt.minute = tm_utc->tm_min;
        dt.second = tm_utc->tm_sec;
        dt.millisecond = 0;
    }

    // set as UTC timezone
    DATETIME_SET_TZ_OFFSET(&dt, 0);
    dt.precision = DATETIME_PRECISION_DATE_TIME;
    dt.format_hint = DATETIME_FORMAT_ISO8601_UTC;

    return dt;
}

// datetime(str) - parse datetime from string
DateTime fn_datetime1(Item arg) {
    log_debug("fn_datetime1: parse from arg");
    TypeId arg_type = get_type_id(arg);

    // propagate error inputs
    if (arg_type == LMD_TYPE_ERROR) return DATETIME_MAKE_ERROR();

    if (is_text_type_id(arg_type)) {
        const char* chars = arg.get_chars();
        uint32_t len = arg.get_len();
        DateTime* parsed = datetime_parse_lambda(context->pool, chars);
        if (parsed) {
            DateTime dt = *parsed;
            dt.precision = DATETIME_PRECISION_DATE_TIME;
            return dt;
        }
        log_error("datetime: failed to parse string '%.*s'", (int)len, chars);
    }
    else {
        // interpret as unix milliseconds
        int64_t ms = 0;
        if (lambda_item_to_int64_exact(arg, &ms)) {
            DateTime* parsed = datetime_from_unix_ms(context->pool, ms);
            if (parsed) {
                DateTime dt = *parsed;
                dt.precision = DATETIME_PRECISION_DATE_TIME;
                return dt;
            }
        }
        if (arg_type == LMD_TYPE_DTIME) return arg.get_datetime();
    }

    return DATETIME_MAKE_ERROR();  // error sentinel instead of all-zeros
}

// date() - current date in UTC (date-only precision)
DateTime fn_date0() {
    DateTime dt = fn_datetime0();
    dt.hour = 0;
    dt.minute = 0;
    dt.second = 0;
    dt.millisecond = 0;
    dt.precision = DATETIME_PRECISION_DATE_ONLY;
    return dt;
}

// date(dt) - extract date portion from datetime
DateTime fn_date1(Item arg) {
    log_debug("fn_date1: extract date from arg");
    TypeId arg_type = get_type_id(arg);

    // propagate error inputs
    if (arg_type == LMD_TYPE_ERROR) return DATETIME_MAKE_ERROR();

    if (arg_type == LMD_TYPE_DTIME) {
        DateTime dt = arg.get_datetime();
        dt.hour = 0;
        dt.minute = 0;
        dt.second = 0;
        dt.millisecond = 0;
        dt.precision = DATETIME_PRECISION_DATE_ONLY;
        return dt;
    }
    else if (is_text_type_id(arg_type)) {
        const char* chars = arg.get_chars();
        uint32_t len = arg.get_len();
        DateTime* parsed = datetime_parse_lambda(context->pool, chars);
        if (parsed) {
            DateTime dt = *parsed;
            dt.hour = 0;
            dt.minute = 0;
            dt.second = 0;
            dt.millisecond = 0;
            dt.precision = DATETIME_PRECISION_DATE_ONLY;
            return dt;
        }
        log_error("date: failed to parse string '%.*s'", (int)len, chars);
    }

    return DATETIME_MAKE_ERROR();  // error sentinel instead of all-zeros
}

// date(y, m, d) - construct date from year, month, day
DateTime fn_date3(Item y, Item m, Item d) {
    log_debug("fn_date3: construct date from y/m/d");

    // propagate error inputs
    GUARD_DATETIME_ERROR3(y, m, d);

    DateTime dt;
    memset(&dt, 0, sizeof(DateTime));

    int64_t year_value = 0, month_value = 0, day_value = 0;
    if (!lambda_item_to_int64_exact(y, &year_value) ||
            !lambda_item_to_int64_exact(m, &month_value) ||
            !lambda_item_to_int64_exact(d, &day_value) ||
            year_value < INT_MIN || year_value > INT_MAX) {
        log_error("date: year, month, and day must be integer-valued numbers");
        return DATETIME_MAKE_ERROR();
    }
    int year = (int)year_value;
    int month = (int)month_value;
    int day_val = (int)day_value;

    // validate ranges
    if (month < 1 || month > 12) {
        log_error("date: month must be 1-12, got %d", month);
        return DATETIME_MAKE_ERROR();
    }
    if (day_val < 1 || day_val > 31) {
        log_error("date: day must be 1-31, got %d", day_val);
        return DATETIME_MAKE_ERROR();
    }

    DATETIME_SET_YEAR_MONTH(&dt, year, month);
    dt.day = day_val;
    dt.precision = DATETIME_PRECISION_DATE_ONLY;

    return dt;
}

// time() - current time in UTC (time-only precision)
DateTime fn_time0() {
    DateTime dt = fn_datetime0();
    // keep hour/minute/second/millisecond, set default date to match parsed literals
    DateTime result;
    memset(&result, 0, sizeof(DateTime));
    DATETIME_SET_YEAR_MONTH(&result, 1970, 1);
    result.day = 1;
    result.hour = dt.hour;
    result.minute = dt.minute;
    result.second = dt.second;
    result.millisecond = dt.millisecond;
    result.tz_offset_biased = dt.tz_offset_biased;
    result.precision = DATETIME_PRECISION_TIME_ONLY;
    result.format_hint = dt.format_hint;
    return result;
}

// time(dt) - extract time portion from datetime
DateTime fn_time1(Item arg) {
    log_debug("fn_time1: extract time from arg");
    TypeId arg_type = get_type_id(arg);

    // propagate error inputs
    if (arg_type == LMD_TYPE_ERROR) return DATETIME_MAKE_ERROR();

    if (arg_type == LMD_TYPE_DTIME) {
        DateTime src = arg.get_datetime();
        DateTime dt;
        memset(&dt, 0, sizeof(DateTime));
        DATETIME_SET_YEAR_MONTH(&dt, 1970, 1);
        dt.day = 1;
        dt.hour = src.hour;
        dt.minute = src.minute;
        dt.second = src.second;
        dt.millisecond = src.millisecond;
        dt.tz_offset_biased = src.tz_offset_biased;
        dt.precision = DATETIME_PRECISION_TIME_ONLY;
        dt.format_hint = src.format_hint;
        return dt;
    }
    else if (is_text_type_id(arg_type)) {
        const char* chars = arg.get_chars();
        DateTime* parsed = datetime_parse_lambda(context->pool, chars);
        if (parsed) {
            DateTime dt;
            memset(&dt, 0, sizeof(DateTime));
            DATETIME_SET_YEAR_MONTH(&dt, 1970, 1);
            dt.day = 1;
            dt.hour = parsed->hour;
            dt.minute = parsed->minute;
            dt.second = parsed->second;
            dt.millisecond = parsed->millisecond;
            dt.tz_offset_biased = parsed->tz_offset_biased;
            dt.precision = DATETIME_PRECISION_TIME_ONLY;
            dt.format_hint = parsed->format_hint;
            return dt;
        }
        log_error("time: failed to parse string '%.*s'", (int)arg.get_len(), arg.get_chars());
    }

    return DATETIME_MAKE_ERROR();  // error sentinel instead of all-zeros
}

// time(h, m, s) - construct time from hour, minute, second
DateTime fn_time3(Item h, Item m, Item s) {
    log_debug("fn_time3: construct time from h/m/s");

    // propagate error inputs
    GUARD_DATETIME_ERROR3(h, m, s);

    DateTime dt;
    memset(&dt, 0, sizeof(DateTime));

    int64_t hour_value = 0, minute_value = 0, second_value = 0;
    if (!lambda_item_to_int64_exact(h, &hour_value) ||
            !lambda_item_to_int64_exact(m, &minute_value) ||
            !lambda_item_to_int64_exact(s, &second_value)) {
        log_error("time: hour, minute, and second must be integer-valued numbers");
        return DATETIME_MAKE_ERROR();
    }
    int hour_val = (int)hour_value;
    int minute_val = (int)minute_value;
    int second_val = (int)second_value;

    // validate ranges
    if (hour_val < 0 || hour_val > 23) {
        log_error("time: hour must be 0-23, got %d", hour_val);
        return DATETIME_MAKE_ERROR();
    }
    if (minute_val < 0 || minute_val > 59) {
        log_error("time: minute must be 0-59, got %d", minute_val);
        return DATETIME_MAKE_ERROR();
    }
    if (second_val < 0 || second_val > 59) {
        log_error("time: second must be 0-59, got %d", second_val);
        return DATETIME_MAKE_ERROR();
    }

    // set default date values to match parsed time-only literals
    DATETIME_SET_YEAR_MONTH(&dt, 1970, 1);
    dt.day = 1;
    dt.hour = hour_val;
    dt.minute = minute_val;
    dt.second = second_val;
    dt.precision = DATETIME_PRECISION_TIME_ONLY;

    return dt;
}

// justnow() - current datetime with millisecond precision
DateTime fn_justnow() {
    DateTime dt;
    memset(&dt, 0, sizeof(DateTime));

    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);

    struct tm* tm_utc = gmtime(&ts.tv_sec);
    if (tm_utc) {
        DATETIME_SET_YEAR_MONTH(&dt, tm_utc->tm_year + 1900, tm_utc->tm_mon + 1);
        dt.day = tm_utc->tm_mday;
        dt.hour = tm_utc->tm_hour;
        dt.minute = tm_utc->tm_min;
        dt.second = tm_utc->tm_sec;
        dt.millisecond = (int)(ts.tv_nsec / 1000000);
    }

    DATETIME_SET_TZ_OFFSET(&dt, 0);
    dt.precision = DATETIME_PRECISION_DATE_TIME;
    dt.format_hint = DATETIME_FORMAT_ISO8601_UTC;

    return dt;
}

// now() - current datetime in UTC; keep the procedural spelling separate so
// the effect checker can distinguish clock reads from pure constructors.
DateTime pn_now() {
    return fn_datetime0();
}

// today() - current date in UTC; reuse date() so both names share precision
// and midnight normalization.
DateTime pn_today() {
    return fn_date0();
}

// Set current variadic arguments (called before variadic function body)
// Returns the previous vargs pointer so it can be restored after the call
List* set_vargs(List* vargs) {
    List* prev = context ? context->current_vargs : NULL;
    if (context) context->current_vargs = vargs;
    return prev;
}

// Restore previous variadic arguments after a variadic function completes
void restore_vargs(List* prev) {
    if (context) context->current_vargs = prev;
}

// varg() - returns all variadic arguments as a list
Item fn_varg0() {
    List* current_vargs = context ? context->current_vargs : NULL;
    if (current_vargs == NULL) {
        log_debug("fn_varg0: no variadic args, returning empty list");
        // return an empty list - allocate directly without frame context
        List* empty = (List*)heap_calloc(sizeof(List), LMD_TYPE_ARRAY);
        empty->type_id = LMD_TYPE_ARRAY;
        empty->length = 0;
        empty->capacity = 0;
        empty->items = NULL;
        return {.array = empty};
    }
    return {.array = current_vargs};
}

// varg(n) - returns the nth variadic argument
Item fn_varg1(Item index_item) {
    int64_t index = 0;
    if (!lambda_item_to_int64_exact(index_item, &index)) {
        log_debug("fn_varg1: index must be an integer-valued number");
        return ItemNull;
    }
    List* current_vargs = context ? context->current_vargs : NULL;
    if (current_vargs == NULL) {
        log_debug("fn_varg1: no variadic args available");
        return ItemNull;
    }
    if (index < 0 || index >= current_vargs->length) {
        log_debug("fn_varg1: index %lld out of bounds (length %lld)", index, current_vargs->length);
        return ItemNull;
    }
    return current_vargs->items[index];
}

// ============================================================================
// COMPOUND ASSIGNMENT SUPPORT (procedural only)
// ============================================================================

// Convert a specialized array (ArrayInt, ArrayInt64, ArrayFloat) to a generic Array in place.
// The struct pointer stays the same — only the type_id and items buffer change.
// All specialized array types share the same struct layout (Container + items_ptr + length + extra + capacity),
// so this in-place conversion is safe.
static bool array_native_lane_supported(const LaneStorageDesc* desc) {
    return desc && (desc->kind == LANE_STORAGE_POINTER || (desc->nullable &&
        (desc->kind == LANE_STORAGE_INT || desc->kind == LANE_STORAGE_BOOL ||
         desc->kind == LANE_STORAGE_FLOAT64 || desc->kind == LANE_STORAGE_ITEM ||
         desc->kind == LANE_STORAGE_SIZED_I64 || desc->kind == LANE_STORAGE_TYPED_ITEM)));
}

static bool runtime_array_representation_matches_contract(Item value,
        const LaneStorageDesc* desc) {
    if (!desc) return false;
    TypeId value_type = get_type_id(value);
    if (value_type == LMD_TYPE_ARRAY) {
        return array_native_lane_matches_desc(value.array, desc);
    }
    if (value_type != LMD_TYPE_ARRAY_NUM || desc->nullable || !value.array_num) {
        return false;
    }
    // ArrayNum is the legacy non-nullable carrier for the three scalar lanes;
    // its element tag is already a whole-container representation proof.
    switch (desc->kind) {
    case LANE_STORAGE_INT:
        return value.array_num->get_elem_type() == ELEM_INT;
    case LANE_STORAGE_BOOL:
        // bool[] uses the non-nullable packed byte lane just like int[] and
        // float[] use their legacy ArrayNum lanes. Omitting this proof sent a
        // valid bool store through the post-write validator, which treated the
        // still-correct ArrayNum carrier as an untyped array contract failure.
        return value.array_num->get_elem_type() == ELEM_BOOL;
    case LANE_STORAGE_FLOAT64:
        return value.array_num->get_elem_type() == ELEM_FLOAT64;
    default:
        return false;
    }
}

static bool array_rebuild_native_lane(Item source, const LaneStorageDesc* desc,
        Item* rebuilt) {
    if (!rebuilt || !array_native_lane_supported(desc)) return false;
    TypeId source_type = get_type_id(source);
    if (source_type != LMD_TYPE_ARRAY && source_type != LMD_TYPE_ARRAY_NUM &&
            source_type != LMD_TYPE_ELEMENT) return false;
    Array* source_array = source.array;
    if (!source_array || (source_type == LMD_TYPE_ARRAY && js_array_has_props(source_array)) ||
            (source_type == LMD_TYPE_ARRAY_NUM &&
             (source_array->is_view || source_array->is_ndim))) {
        // A view aliases its ArrayNum backing. Replacing it would silently
        // sever write-through, so nullable mutation through views is deferred.
        return false;
    }

    RootFrame roots(2);
    Rooted<Item> rooted_source(roots, source);
    Rooted<Array*> rooted_result(roots, array_plain());
    Array* result = rooted_result.get();
    if (!result) return false;
    source_array = rooted_source.get().array;
    int64_t length = source_array->length;
    if (length < 0) return false;
    result->flags = source_array->flags;
    result->is_heap = 1;
    result->is_static = 0;
    result->is_immortal = 0;
    result->is_data_migrated = 0;
    result->array_flags = 0;
    array_native_lane_configure(result, desc);
    result->length = length;
    result->capacity = length;
    if (length > 0) {
        size_t bytes = 0;
        if (!lam::checked_mul((size_t)length,
                array_native_lane_slot_size((LaneStorageKind)desc->kind), &bytes)) {
            return false;
        }
        result->items = (Item*)heap_data_calloc(bytes);
        result = rooted_result.get();
        if (!result->items) return false;
    }
    for (int64_t index = 0; index < length; index++) {
        Item value = item_at(rooted_source.get(), index);
        result = rooted_result.get();
        if (!array_native_lane_store(result, index, value)) return false;
    }
    // A lane rebuild preserves values and their semantic contract; only its
    // carrier changed. Retain the certificate rather than forcing a rescan.
    rooted_result.get()->rep_cert = source_array->rep_cert;
    *rebuilt = {.array = rooted_result.get()};
    return true;
}

// The collector traces an object by its header tag, not by Container.type_id,
// so an ArrayNum widened in place must be retagged in the same no-safepoint
// step that installs its Items. Left tagged ArrayNum, it was traced as raw
// numbers and the containers it now held were freed (D5.3.1).
static void retag_widened_array_num(Array* arr) {
    if (arr->is_heap) {
        heap_retag_container((Container*)arr, LMD_TYPE_ARRAY_NUM, LMD_TYPE_ARRAY);
    } else {
        arr->type_id = LMD_TYPE_ARRAY;
    }
}

static void convert_specialized_to_generic(Array* arr) {
    TypeId old_type = arr->type_id;
    int64_t len = arr->length;
    // A native lane is the Array's specialized carrier: its slots are words
    // of the declared layout (D4.2.6), decoded one by one like a compact lane.
    bool native_lane = old_type == LMD_TYPE_ARRAY && array_has_native_lane(arr);
    if (old_type != LMD_TYPE_ARRAY_NUM && !native_lane) {
        // shouldn't happen — caller should only call for specialized types
        return;
    }

    // need room for items + extras (float/int64 values stored at end of buffer)
    int64_t new_capacity = len * 2 + 4;
    if (new_capacity < 8) new_capacity = 8;

    RootFrame roots(1);
    Rooted<Array*> rooted_arr(roots, arr);
    Item* new_items = (Item*)heap_data_calloc(new_capacity * sizeof(Item));
    arr = rooted_arr.get();
    if (!new_items) {
        log_error("convert_specialized_to_generic: allocation failed");
        return;
    }

    int64_t extra_count = 0;
    for (int64_t i = 0; i < len; i++) {
        // array_num_read_item is the sole decoder for every compact lane.
        // Reading ELEM_I8/U8/I16/F32 via `items` addressed the first byte
        // as an i64 and corrupted both the conversion and adjacent data.
        // A float or wide lane slot decodes to a pointer into the old buffer,
        // so every wide value is copied into the new tail below.
        Item value = native_lane ? array_native_lane_read(arr, i)
            : array_num_read_item((ArrayNum*)arr, i);
        TypeId value_type = get_type_id(value);
        if (value_type == LMD_TYPE_FLOAT) {
            double* slot = (double*)(new_items + (new_capacity - extra_count - 1));
            *slot = value.get_double();
            new_items[i] = lambda_float_ptr_to_item(slot);
            extra_count++;
        } else if (value_type == LMD_TYPE_INT64) {
            int64_t* slot = (int64_t*)(new_items + (new_capacity - extra_count - 1));
            *slot = value.get_int64();
            new_items[i] = {.item = l2it(slot)};
            extra_count++;
        } else if (value_type == LMD_TYPE_UINT64) {
            uint64_t* slot = (uint64_t*)(new_items + (new_capacity - extra_count - 1));
            *slot = value.get_uint64();
            new_items[i] = {.item = u2it(slot)};
            extra_count++;
        } else {
            new_items[i] = value;
        }
    }
    arr->extra = extra_count;

    arr->items = new_items;
    arr->capacity = new_capacity;
    if (old_type == LMD_TYPE_ARRAY_NUM) retag_widened_array_num(arr);
    if (native_lane) array_native_lane_clear(arr);
    // Widening through an open write abandons the exact declared-array proof.
    arr->rep_cert = NULL;
    log_debug("convert_specialized_to_generic: converted type %d to generic Array, len=%lld", old_type, len);
}

// S1.6: an N-D ArrayNum is invisibly the sequence of its leading-axis rows, so
// `m[i] = v` replaces row i. A rank-2 row replaced by a flat sequence of the
// same length whose scalars all fit the lane keeps the packed carrier.
static bool array_num_ndim_row_store(ArrayNum* arr, int64_t row, Item value) {
    ArrayNumShape* shape = (ArrayNumShape*)(uintptr_t)arr->extra;
    TypeId value_type = get_type_id(value);
    if (shape->ndim != 2 || vector_is_ndim(value)) return false;
    if (value_type != LMD_TYPE_ARRAY && value_type != LMD_TYPE_ARRAY_NUM) return false;
    // a list written into a slot splices (S2.5.6), so it never stays a row
    if (value.array->is_spreadable) return false;
    int64_t row_len = array_num_shape_dims(shape)[1];
    int64_t value_len = value_type == LMD_TYPE_ARRAY ? value.array->length
        : array_num_iter_count(value.array_num);
    if (value_len != row_len) return false;
    for (int64_t j = 0; j < row_len; j++) {
        if (!array_num_admits_value(arr, item_at(value, j))) return false;
    }
    for (int64_t j = 0; j < row_len; j++) {
        int64_t coordinate[2] = {row, j};
        if (item_is_error(array_num_set_nd_admitted(arr, 2, coordinate, item_at(value, j)))) {
            return false;
        }
    }
    return true;
}

// Any other row write widens the N-D array in place to a generic Array of its
// rows. Each row is an owned copy: a row view would alias the flat buffer this
// conversion abandons. convert_specialized_to_generic widened the flat leaves
// instead, so `m[0] = [9, 2]` on [[1, 2], [1, 2]] gave [[9, 2], 2, 1, 2].
static bool convert_ndim_to_generic_rows(Array* arr) {
    ArrayNum* source = (ArrayNum*)arr;
    ArrayNumShape* shape = (ArrayNumShape*)(uintptr_t)source->extra;
    ArrayNumElemType elem_type = source->get_elem_type();
    // the shape side table lives in a data zone that a collection may move
    int ndim = shape->ndim;
    int64_t dims[LAMBDA_ARRAY_NUM_MAX_NDIM], strides[LAMBDA_ARRAY_NUM_MAX_NDIM];
    for (int ax = 0; ax < ndim; ax++) {
        dims[ax] = array_num_shape_dims(shape)[ax];
        strides[ax] = array_num_shape_strides(shape)[ax];
    }
    int64_t row_len = 1;
    for (int ax = 1; ax < ndim; ax++) row_len *= dims[ax];

    RootFrame roots(3);
    Rooted<Array*> rooted_arr(roots, arr);
    Rooted<Array*> rooted_rows(roots, array_plain());
    Rooted<ArrayNum*> rooted_row(roots, (ArrayNum*)NULL);
    if (!rooted_rows.get()) return false;
    for (int64_t r = 0; r < dims[0]; r++) {
        rooted_row.set(ndim == 2 ? array_num_new(elem_type, row_len)
            : array_num_new_ndim(elem_type, row_len, ndim - 1, dims + 1));
        if (!rooted_row.get()) return false;
        for (int64_t j = 0; j < row_len; j++) {
            // unravel leaf j of the row over the trailing axes
            int64_t offset = r * strides[0], rest = j;
            for (int ax = ndim - 1; ax >= 1; ax--) {
                offset += (rest % dims[ax]) * strides[ax];
                rest /= dims[ax];
            }
            Item leaf = array_num_read_item((ArrayNum*)rooted_arr.get(), offset);
            array_num_store_admitted(rooted_row.get(), j, leaf);
        }
        array_push_verbatim(rooted_rows.get(), {.array_num = rooted_row.get()});
    }

    int64_t count = dims[0];
    int64_t capacity = count < 8 ? 8 : count;
    Item* items = (Item*)heap_data_calloc(capacity * sizeof(Item));
    if (!items) return false;
    for (int64_t r = 0; r < count; r++) items[r] = rooted_rows.get()->items[r];
    arr = rooted_arr.get();
    arr->items = items;
    arr->length = count;
    arr->capacity = capacity;
    arr->extra = 0;
    arr->is_ndim = 0;
    retag_widened_array_num(arr);
    arr->rep_cert = NULL;
    return true;
}

// S9.1.1: `push(b, v)` is `b' = b ++ [v]`. An open packed array (one with no
// declared contract) keeps its lane when every appended item fits it exactly
// and otherwise widens in place to a generic Array, as an index write does
// (fn_array_set); array_push then spreads a list (D3.3.1). Refusing here left
// `push` onto an unannotated number literal a silent no-op (LR12-27). A view or
// an N-D array cannot grow, as splice refuses them.
Item array_num_push_open(Item owner, Item value) {
    ArrayNum* packed = owner.array_num;
    if (!packed || packed->is_view || packed->is_ndim) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "push cannot grow an array view or an N-D array; copy() or ravel() first");
    }
    if (value.item == ITEM_NULL_SPREADABLE) return owner;
    RootFrame roots(2);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_value(roots, value);
    TypeId value_type = get_type_id(value);
    bool spread = (value_type == LMD_TYPE_ARRAY || value_type == LMD_TYPE_ARRAY_NUM) &&
        value.array && value.array->is_spreadable;
    int64_t count = spread ? value.array->length : 1;
    bool fits = true;
    for (int64_t j = 0; j < count && fits; j++) {
        fits = array_num_admits_value(packed,
            spread ? item_at(rooted_value.get(), j) : rooted_value.get());
    }
    if (fits) {
        int64_t length = packed->length;
        packed = array_num_reserve_capacity(packed, length + count);
        if (!packed) return ItemError;
        rooted_owner.set({.array_num = packed});
        for (int64_t j = 0; j < count; j++) {
            array_num_store_admitted(packed, length + j,
                spread ? item_at(rooted_value.get(), j) : rooted_value.get());
        }
        packed->length = length + count;
        return rooted_owner.get();
    }
    convert_specialized_to_generic(rooted_owner.get().array);
    array_push(rooted_owner.get().array, rooted_value.get());
    return rooted_owner.get();
}

// S2.5.6: a list written into a sequence slot (`a[i] = v`) splices there --
// element i is replaced by the list's items and every later index moves. A
// packed array keeps its lane when every item fits it (a typed array's items
// were admitted first); otherwise it widens and the sequence is rebuilt.
static Item array_splice_list_at(Array* arr, int64_t index, Item list) {
    RootFrame roots(3);
    Rooted<Array*> rooted_arr(roots, arr);
    Rooted<Item> rooted_list(roots, list);
    Rooted<Array*> rooted_snapshot(roots, (Array*)NULL);
    int64_t count = fn_seq_count(list);
    if (arr->type_id == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* packed = (ArrayNum*)arr;
        if (packed->is_view || packed->is_ndim) {
            return runtime_error_itemf(ERR_TYPE_MISMATCH,
                "a list cannot splice into an array view or an N-D array");
        }
        bool fits = true;
        for (int64_t j = 0; j < count && fits; j++) {
            fits = array_num_admits_value(packed, item_at(rooted_list.get(), j));
        }
        if (fits) {
            int64_t length = packed->length;
            packed = array_num_reserve_capacity(packed, length - 1 + count);
            if (!packed) return ItemError;
            size_t width = ELEM_TYPE_SIZE[packed->get_elem_type() >> 4];
            char* data = (char*)packed->data;
            memmove(data + (size_t)(index + count) * width, data + (size_t)(index + 1) * width,
                (size_t)(length - index - 1) * width);
            packed->length = length - 1 + count;
            for (int64_t j = 0; j < count; j++) {
                array_num_store_admitted(packed, index + j, item_at(rooted_list.get(), j));
            }
            return ItemNull;
        }
        convert_specialized_to_generic(rooted_arr.get());
    }
    // Rebuild from a snapshot: the sequence append splices the list at i and
    // every other item goes back as it was, in the array's own lane.
    rooted_snapshot.set(array_plain());
    if (!rooted_snapshot.get()) return ItemError;
    int64_t length = rooted_arr.get()->length;
    for (int64_t i = 0; i < length; i++) {
        array_push_verbatim(rooted_snapshot.get(), array_get(rooted_arr.get(), i));
    }
    Array* live = rooted_arr.get();
    live->length = 0;
    if (!array_has_native_lane(live)) live->extra = 0;
    for (int64_t i = 0; i < length; i++) {
        if (i == index) array_push(rooted_arr.get(), rooted_list.get());
        else array_push_verbatim(rooted_arr.get(), array_get(rooted_snapshot.get(), i));
    }
    return ItemNull;
}

// S2.6.5: a content write leaves an element's content normalized exactly as
// if it had been built afresh -- `null` or `""` removes the child, a list
// splices in place, and strings or binaries that end up adjacent merge. The
// children are snapshot and appended back through the content append.
static Item element_content_set(Element* elmt, int64_t index, Item value) {
    RootFrame roots(3);
    Rooted<Element*> rooted_elmt(roots, elmt);
    Rooted<Item> rooted_value(roots, value);
    Rooted<Array*> rooted_snapshot(roots, array_plain());
    if (!rooted_snapshot.get()) return ItemError;
    int64_t length = elmt->length;
    for (int64_t i = 0; i < length; i++) {
        array_push_verbatim(rooted_snapshot.get(), list_get((List*)rooted_elmt.get(), i));
    }
    Element* live = rooted_elmt.get();
    live->length = 0;
    live->extra = 0;
    for (int64_t i = 0; i < length; i++) {
        Item child = i == index ? rooted_value.get() : array_get(rooted_snapshot.get(), i);
        list_push((List*)rooted_elmt.get(), child);
    }
    return ItemNull;
}

// array indexed assignment: arr[i] = val
// Handles Array, ArrayInt, ArrayInt64, ArrayFloat, and element content
Item fn_array_set(Array* arr, int64_t index, Item value) {
    if (!arr || ((uintptr_t)arr >> 56)) {
        static int _err_count = 0;
        _err_count++;
        if (_err_count <= 10) {
            log_error("fn_array_set: null or invalid array pointer (ptr=%p, idx=%lld, val_type=%d, count=%d)",
                      (void*)arr, (long long)index, get_type_id(value), _err_count);
        }
        return ItemError;
    }
    TypeId arr_type = arr->type_id;
    if (arr->is_static) {
        log_error("fn_array_set: cannot mutate static array");
        return ItemError;
    }
    // An N-D array's elements are its leading-axis rows; its `length` counts
    // leaves, so the flat index paths below must not see it.
    if (arr_type == LMD_TYPE_ARRAY_NUM && vector_is_ndim({.array_num = (ArrayNum*)arr})) {
        ArrayNum* nd = (ArrayNum*)arr;
        int64_t rows = array_num_iter_count(nd);
        if (index < 0 || index >= rows) {
            return runtime_error_itemf(ERR_INDEX_OUT_OF_BOUNDS,
                "fn_array_set: index %lld out of bounds (length %lld)",
                (long long)index, (long long)rows);
        }
        if (nd->is_view && !nd->is_mutable_view) {
            log_error("fn_array_set: cannot mutate a read-only view; copy() first");
            return ItemError;
        }
        if (array_num_ndim_row_store(nd, index, value)) return ItemNull;
        if (nd->is_view) {
            // a view aliases its base's buffer and cannot change representation
            return runtime_error_itemf(ERR_TYPE_MISMATCH,
                "fn_array_set: an N-D array view row takes only a row of its own shape; copy() first");
        }
        RootFrame roots(2);
        Rooted<Array*> rooted_arr(roots, arr);
        Rooted<Item> rooted_value(roots, value);
        if (!convert_ndim_to_generic_rows(rooted_arr.get())) return ItemError;
        arr = rooted_arr.get();
        value = rooted_value.get();
        arr_type = arr->type_id;
    }
    // A borrowing view aliases someone else's buffer. `content(e)` is read-only
    // for now (LR09-9), so refuse rather than write through — the ARRAY_NUM arm
    // below makes the same check for its own views. An ArrayNum view's element
    // `index` sits at its strides from `data` (a row of a transposed matrix
    // steps by its base's row length); mapped on this branch, which only views
    // take, so an owned array's write pays nothing for it.
    int64_t slot = index;
    if (arr->is_view) {
        if (!arr->is_mutable_view && arr_type != LMD_TYPE_ARRAY_NUM) {
            log_error("fn_array_set: cannot mutate a read-only view; copy() first");
            return ItemError;
        }
        if (arr_type == LMD_TYPE_ARRAY_NUM) {
            slot = array_num_element_offset((ArrayNum*)arr, index);
        }
    }

    int64_t len = arr->length;
    if (index < 0 || index >= len) {
        // indexed writes must be fail-stop; silent log-and-continue hid mutation bugs from pn callers.
        return runtime_error_itemf(ERR_INDEX_OUT_OF_BOUNDS,
            "fn_array_set: index %lld out of bounds (length %lld)",
            (long long)index, (long long)len);
    }

    if (arr_type == LMD_TYPE_ELEMENT) {
        return element_content_set((Element*)arr, index, value);
    }
    if (item_is_list(value)) {
        lambda_array_clear_rep_cert({.array = arr});
        return array_splice_list_at(arr, index, value);
    }

    // A raw mutation may retain an exact proof only when its replacement
    // already proves the certified element contract. Recheck the carrier
    // after the store: open writes may still widen its physical layout
    // (D4.3.3).
    ArrayRepCert* prior_cert = arr->rep_cert;
    bool preserve_cert = prior_cert && prior_cert->immediate_element &&
        lambda_value_rep_proves_contract(value, prior_cert->immediate_element);
    lambda_array_clear_rep_cert({.array = arr});

    switch (arr_type) {
    case LMD_TYPE_ARRAY: {
        // generic Array with Item* items — use internal array_set
        if (array_has_native_lane(arr)) {
            if (!array_native_lane_store(arr, index, value)) {
                // open pointer lanes widen like ArrayNum; typed boundaries
                // admitted their replacement before this raw setter (D4.3.3).
                RootFrame roots(2);
                Rooted<Array*> rooted_arr(roots, arr);
                Rooted<Item> rooted_value(roots, value);
                convert_specialized_to_generic(rooted_arr.get());
                arr = rooted_arr.get();
                if (array_has_native_lane(arr)) return ItemError;
                array_set(arr, index, rooted_value.get());
            }
        } else {
            array_set(arr, index, value);
        }
        break;
    }
    case LMD_TYPE_ARRAY_NUM: {
        ArrayNum* num_arr = (ArrayNum*)arr;
        // `slot` is `index` mapped through a view's strides (above).
        // A source-language typed boundary has already admitted this value.
        // The exact-width store covers every ArrayNum element kind; falling
        // through to the legacy int-only arm corrupts compact buffers.
        if (array_num_store_admitted(num_arr, slot, value)) break;
        if (num_arr->is_view) {
            if (!num_arr->is_mutable_view) {
                log_error("fn_array_set: cannot mutate a read-only view; copy() first");
                return ItemError;
            }
            // mutable view: write through via the element setter, which coerces to
            // the element type, handles every compact type, and never detaches the
            // view's aliased storage (data is pre-offset, so data[slot] hits base).
            array_num_set_item(num_arr, slot, value);
            break;
        }
        TypeId val_type = get_type_id(value);
        ArrayNumElemType etype = num_arr->get_elem_type();
        if (elem_type_is_compact(etype) && etype != ELEM_BOOL) {
            // An open compact array may widen, but it may never route a value
            // through the i64 `items` alias: that alias addresses only the
            // first compact element and turns one store into buffer damage.
            convert_specialized_to_generic(arr);
            array_set(arr, index, value);
            break;
        }
        if (etype == ELEM_FLOAT64) {
            if (val_type == LMD_TYPE_FLOAT) {
                num_arr->float_items[index] = value.get_double();
            } else if (val_type == LMD_TYPE_INT) {
                num_arr->float_items[index] = lambda_int_item_value(value);
            } else if (val_type == LMD_TYPE_INT64) {
                num_arr->float_items[index] = (double)value.get_int64();
            } else if (val_type == LMD_TYPE_UINT64) {
                num_arr->float_items[index] = (double)value.get_uint64();
            } else {
                convert_specialized_to_generic(arr);
                array_set(arr, index, value);
            }
        } else if (etype == ELEM_INT64) {
            if (val_type == LMD_TYPE_INT64) {
                num_arr->items[index] = value.get_int64();
            } else if (val_type == LMD_TYPE_INT) {
                num_arr->items[index] = (int64_t)lambda_int_item_to_i64(value);
            } else {
                convert_specialized_to_generic(arr);
                array_set(arr, index, value);
            }
        } else if (etype == ELEM_UINT64) {
            if (val_type == LMD_TYPE_UINT64) {
                ((uint64_t*)num_arr->data)[index] = value.get_uint64();
            } else if (val_type == LMD_TYPE_INT) {
                ((uint64_t*)num_arr->data)[index] = (uint64_t)lambda_int_item_to_i64(value);
            } else {
                // Preserve the old elements as owner-backed u64 Items before
                // widening an inferred typed array to a heterogeneous array.
                convert_specialized_to_generic(arr);
                array_set(arr, index, value);
            }
        } else if (etype == ELEM_BOOL) {
            if (val_type == LMD_TYPE_BOOL) {
                // Every bool write keeps the packed carrier, so a valid
                // bool[] parameter never loses its representation proof by
                // being mutated.
                array_num_set_item(num_arr, index, value);
            } else {
                // A non-bool write must widen exactly like the numeric lanes.
                // Coercing it through array_num_set_item stored `false` for a
                // string — silent data loss on an untyped `fill(n, true)`
                // array, which the language allows to hold mixed values.
                // A *declared* bool[] never reaches here with a non-bool: the
                // checked setter admits the element first.
                convert_specialized_to_generic(arr);
                array_set(arr, index, value);
            }
        } else {
            // ELEM_INT -- v5: an i64 LANE array. The whole int domain fits,
            // poison included, because poison rides as a lane sentinel.
            if (val_type == LMD_TYPE_INT) {
                num_arr->items[index] = lambda_int_item_to_lane(value.item);
            } else if (val_type == LMD_TYPE_INT64) {
                int64_t lval = value.get_int64();
                if (lval >= INT53_MIN && lval <= INT53_MAX) {
                    num_arr->items[index] = lval;
                } else {
                    convert_specialized_to_generic(arr);
                    array_set(arr, index, value);
                }
            } else {
                convert_specialized_to_generic(arr);
                array_set(arr, index, value);
            }
        }
        break;
    }
    default:
        log_error("fn_array_set: unsupported array type %d", arr_type);
        return ItemError;
    }
    if (preserve_cert) {
        lambda_array_install_rep_cert({.array = arr}, prior_cert);
        if (!lambda_array_rep_proves_cert({.array = arr}, prior_cert, true)) {
            lambda_array_clear_rep_cert({.array = arr});
        }
    }
    return ItemNull;
}

// compatible packed writes share the lossless conversion; callers prove an integer and a valid float slot.
void map_field_store_int_as_float(void* field_ptr, Item value) {
    *(double*)field_ptr = lambda_int_item_value(value);
}

// helper: store a value at a field pointer, according to its storage type
bool map_field_store(void* field_ptr, Item value, TypeId value_type) {
    if (!field_ptr) return false;
    switch (value_type) {
    case LMD_TYPE_NULL:  *(void**)field_ptr = NULL; break;
    case LMD_TYPE_UNDEFINED:  *(bool*)field_ptr = false; break;
    case LMD_TYPE_BOOL:  *(bool*)field_ptr = value.bool_val; break;
    // Maps use int's canonical i64 lane too, so the nullable form can reserve
    // ItemNull without changing either the field width or its shape offset.
    case LMD_TYPE_INT:   *(int64_t*)field_ptr = lambda_int_item_to_lane(value.item); break;
    case LMD_TYPE_INT64: *(int64_t*)field_ptr = value.get_int64(); break;
    case LMD_TYPE_UINT64: *(uint64_t*)field_ptr = value.get_uint64(); break;
    case LMD_TYPE_NUM_SIZED:
        // Keep the packed Item: the TypeId alone does not carry i8 versus u32.
        *(Item*)field_ptr = value;
        break;
    case LMD_TYPE_FLOAT: *(double*)field_ptr = value.get_double(); break;
    case LMD_TYPE_DTIME: *(DateTime**)field_ptr = value.get_datetime_ptr(); break;
    case LMD_TYPE_STRING: {
        *(String**)field_ptr = value.get_safe_string();
        break;
    }
    case LMD_TYPE_SYMBOL: {
        *(Symbol**)field_ptr = value.get_safe_symbol();
        break;
    }
    case LMD_TYPE_BINARY: {
        *(Binary**)field_ptr = value.get_safe_binary();
        break;
    }
    case LMD_TYPE_COMPLEX:
        *(Complex**)field_ptr = value.get_complex();
        break;
    case LMD_TYPE_ARRAY: case LMD_TYPE_ARRAY_NUM: case LMD_TYPE_RANGE:
    case LMD_TYPE_MAP: case LMD_TYPE_ELEMENT:  {
        // this stores an admitted physical pointer, including virtual carriers
        // (D9.5.5). Only absence changes encoding in the slot (D2.6.2).
        *(Container**)field_ptr = value.item == ITEM_NULL ? NULL : value.container;
        break;
    }
    case LMD_TYPE_ANY: {
        TypeId actual_type = get_type_id(value);
        TypedItem titem = {.type_id = actual_type, .item = value.item};
        switch (actual_type) {
        case LMD_TYPE_NULL:
        case LMD_TYPE_ERROR:
        case LMD_TYPE_UNDEFINED:
            break;
        case LMD_TYPE_BOOL:
            titem.bool_val = value.bool_val;
            break;
        case LMD_TYPE_INT:
            // TypedItem's int arm follows the shaped-field carrier: the double
            // view, exact over the whole band and for poison.
            titem.double_val = lambda_int_item_value(value);
            break;
        case LMD_TYPE_INT64:
            titem.long_val = value.get_int64();
            break;
        case LMD_TYPE_UINT64:
            titem.uint64_val = value.get_uint64();
            break;
        case LMD_TYPE_FLOAT:
            titem.double_val = value.get_double();
            break;
        case LMD_TYPE_DTIME:
            titem.datetime_ptr = value.get_datetime_ptr();
            break;
        case LMD_TYPE_DECIMAL:
            // Abstract numeric map fields use TypedItem storage; preserve the
            // decimal owner so integer-domain decimals round-trip as values.
            titem.decimal = value.get_decimal();
            break;
        case LMD_TYPE_STRING:
            titem.string = value.get_safe_string();
            break;
        case LMD_TYPE_BINARY:
            titem.binary = value.get_safe_binary();
            break;
        case LMD_TYPE_COMPLEX:
            titem.pointer = value.get_complex();
            break;
        case LMD_TYPE_SYMBOL:
            titem.symbol = value.get_safe_symbol();
            break;
        case LMD_TYPE_ARRAY: case LMD_TYPE_ARRAY_NUM: case LMD_TYPE_RANGE:
        case LMD_TYPE_MAP: case LMD_TYPE_VMAP: case LMD_TYPE_VARRAY:
        case LMD_TYPE_ELEMENT: case LMD_TYPE_VELMT:
            titem.container = value.container;
            break;
        case LMD_TYPE_TYPE:
            titem.type = value.type;
            break;
        case LMD_TYPE_FUNC:
            titem.function = value.function;
            break;
        case LMD_TYPE_PATH:
            titem.path = value.path;
            break;
        default:
            titem = {.type_id = LMD_TYPE_ERROR};
            break;
        }
        *(TypedItem*)field_ptr = titem;
        break;
    }
    case LMD_TYPE_FUNC: case LMD_TYPE_VMAP: case LMD_TYPE_VARRAY:
    case LMD_TYPE_VELMT: case LMD_TYPE_DECIMAL:
    case LMD_TYPE_TYPE: case LMD_TYPE_PATH: {
        // store as opaque pointer (low 56 bits)
        *(void**)field_ptr = (void*)(uintptr_t)(value.item & 0x00FFFFFFFFFFFFFF);
        break;
    }
    case LMD_TYPE_ERROR:
        // shaped error reads consume the full Item, including its payload (S7.4.4).
        *(Item*)field_ptr = value;
        break;
    default:
        log_error("map_field_store: unsupported type %d", value_type);
        return false;
    }
    return true;
}

// Preserve boxed values in constructor null/error recipes when copying an admitted field.
static bool map_shape_store_value(void* slot, const ShapeEntry* field, Item value) {
    if (!slot || !field) return false;
    if (map_shape_field_store_native_lane(slot, field, value)) return true;
    if (shape_entry_storage(field)->kind == LANE_STORAGE_ITEM) {
        *(Item*)slot = value;
        return true;
    }
    return map_field_store(slot, value, shape_entry_storage_type_id(field));
}

struct MutableCloneEntry {
    void* src;
    Item dst;
};

struct MutableCloneContext {
    HashMap* visited;
    bool owned_parse;
};

static TypeMap* mutable_shape_type(TypeId container_type, Type* type) {
    // Generic maps/objects/elements carry compact global descriptors. Treating
    // those two-byte prefixes as TypeMap headers reads unrelated memory during
    // COW; only an allocated descriptor with the matching container tag owns a
    // shape chain and byte-size contract.
    if (!type || type == &TYPE_MAP || type == &TYPE_OBJECT || type == &TYPE_ELMT ||
            !typemap_ptr_is_plausible(type) || type->type_id != container_type) {
        return NULL;
    }
    return (TypeMap*)type;
}

static uint64_t mutable_clone_entry_hash(const void* item, uint64_t seed0, uint64_t seed1) {
    uintptr_t ptr = (uintptr_t)((const MutableCloneEntry*)item)->src;
    return hashmap_hash_bytes(&ptr, sizeof(ptr), seed0, seed1);
}

static int mutable_clone_entry_cmp(const void* a, const void* b, void* udata) {
    (void)udata;
    const MutableCloneEntry* ea = (const MutableCloneEntry*)a;
    const MutableCloneEntry* eb = (const MutableCloneEntry*)b;
    if (ea->src == eb->src) return 0;
    return ea->src < eb->src ? -1 : 1;
}

static MutableCloneContext mutable_clone_context_new() {
    MutableCloneContext clone_ctx = {0};
    clone_ctx.visited = hashmap_new(sizeof(MutableCloneEntry), 16, 0, 0,
        mutable_clone_entry_hash, mutable_clone_entry_cmp, NULL, NULL);
    return clone_ctx;
}

static void mutable_clone_context_free(MutableCloneContext* clone_ctx) {
    if (clone_ctx && clone_ctx->visited) {
        hashmap_free(clone_ctx->visited);
        clone_ctx->visited = NULL;
    }
}

static bool mutable_clone_lookup(MutableCloneContext* clone_ctx, void* src, Item* dst) {
    if (!clone_ctx || !clone_ctx->visited || !src) return false;
    MutableCloneEntry probe = {.src = src};
    const MutableCloneEntry* found = (const MutableCloneEntry*)hashmap_get(clone_ctx->visited, &probe);
    if (!found) return false;
    if (dst) *dst = found->dst;
    return true;
}

static void mutable_clone_register(MutableCloneContext* clone_ctx, void* src, Item dst) {
    if (!clone_ctx || !clone_ctx->visited || !src) return;
    MutableCloneEntry entry = {.src = src, .dst = dst};
    hashmap_set(clone_ctx->visited, &entry);
}

static Item clone_mutable_item(Item value, MutableCloneContext* clone_ctx);

static bool mutable_clone_needs_container_path(Item value) {
    switch (get_type_id(value)) {
    case LMD_TYPE_ARRAY:
    case LMD_TYPE_ARRAY_NUM:
    case LMD_TYPE_MAP:
    case LMD_TYPE_ELEMENT:
        return true;
    default:
        return false;
    }
}

static void* mutable_clone_owner_data(Item owner) {
    // D3.1.1: one attribute face, one accessor — no per-kind cast needed.
    return lambda_attr_data(get_type_id(owner), owner.container);
}

static void clone_mutable_shape_data(TypeMap* map_type, Item dst_owner, Item src_owner,
                                     MutableCloneContext* clone_ctx) {
    if (!map_type || !mutable_clone_owner_data(dst_owner) ||
            !mutable_clone_owner_data(src_owner)) return;
    ShapeEntry* entry = map_type->shape;
    while (entry) {
        if (entry->byte_offset < 0) {
            entry = typemap_next_field(map_type, entry);
            continue;
        }
        void* src_data = mutable_clone_owner_data(src_owner);
        if (!entry->name) {
            // Map spread slots are recursive raw Map* links, not normal typed
            // fields; storing a TypedItem here makes _map_get treat tag bytes
            // as a nested map pointer.
            Map* nested_src = map_shape_field_to_map(src_data, entry);
            Item field_clone = nested_src ? clone_mutable_item({.map = nested_src}, clone_ctx) : ItemNull;
            // Recursive cloning can compact the destination data zone; reload
            // its owner-relative field address only after the recursion.
            void* dst_field = (char*)mutable_clone_owner_data(dst_owner) + entry->byte_offset;
            *(Map**)dst_field = get_type_id(field_clone) == LMD_TYPE_MAP ?
                field_clone.map : NULL;
        } else {
            Item field_value = _map_read_field(entry, src_data);
            Item field_clone = clone_mutable_item(field_value, clone_ctx);
            // Cloned maps must keep the original physical slot layout. Extended
            // contracts such as `string | error` use the raw Item lane even
            // though their semantic TypeId is LMD_TYPE_TYPE.
            void* dst_field = (char*)mutable_clone_owner_data(dst_owner) + entry->byte_offset;
            map_shape_store_value(dst_field, entry, field_clone);
        }
        entry = typemap_next_field(map_type, entry);
    }
}

static void clone_mutable_container_flags(Container* dst, Container* src) {
    if (!dst || !src) return;
    // COW clones must become runtime-owned mutable containers even when the
    // source was a static literal or input-pool document node.
    dst->flags = src->flags;
    dst->is_heap = 1;
    dst->is_static = 0;
    dst->is_data_migrated = 0;
    // The copy's storage is heap data written in the mutable encoding, never
    // the input arena or const pool. Inheriting `is_immortal` from a parsed
    // document made cow_prepare_write treat the copy as shared again, so every
    // later write copied it once more and a write the compiler (rightly) did
    // not republish was lost (LR12-39).
    dst->is_immortal = 0;
}

static Item clone_mutable_array(Array* src, MutableCloneContext* clone_ctx) {
    if (!src) return ItemNull;
    Item existing;
    if (mutable_clone_lookup(clone_ctx, src, &existing)) return existing;
    RootFrame roots(3);
    Rooted<Array*> rooted_src(roots, src);
    Rooted<Array*> rooted_dst(roots, (Array*)NULL);
    Rooted<Item> rooted_child(roots, ItemNull);
    Array* dst = array_plain();
    if (!dst) return ItemNull;
    rooted_dst.set(dst);
    src = rooted_src.get();
    clone_mutable_container_flags((Container*)dst, (Container*)src);
    dst->type_id = LMD_TYPE_ARRAY;
    dst->rep_cert = src->rep_cert;
    // Mutable values may contain cycles through arrays/maps; register the
    // destination before cloning children so back-edges keep object identity.
    mutable_clone_register(clone_ctx, src, {.array = rooted_dst.get()});
    if (array_has_native_lane(src)) {
        dst->array_flags = src->array_flags;
        dst->map_kind = src->map_kind;
        dst->reserved_state = src->reserved_state;
        dst->length = src->length;
        dst->capacity = src->capacity;
        if (src->capacity > 0) {
            size_t bytes = 0;
            if (!lam::checked_mul((size_t)src->capacity, array_native_lane_slot_size(src), &bytes)) {
                return ItemNull;
            }
            dst->items = (Item*)heap_data_alloc(bytes);
            dst = rooted_dst.get();
            src = rooted_src.get();
            if (!dst->items) return ItemNull;
            memcpy(dst->items, src->items, bytes);
        }
        return {.array = rooted_dst.get()};
    }
    for (int64_t i = 0; i < src->length; i++) {
        src = rooted_src.get();
        rooted_child.set(clone_mutable_item(src->items[i], clone_ctx));
        if (clone_ctx->owned_parse && get_type_id(rooted_child.get()) == LMD_TYPE_ERROR) return rooted_child.get();
        // array_push can collect while relocating the destination backing.
        array_push_verbatim(rooted_dst.get(), rooted_child.get());
    }
    return {.array = rooted_dst.get()};
}

static Item clone_mutable_array_num(ArrayNum* src, MutableCloneContext* clone_ctx) {
    if (!src) return ItemNull;
    Item existing;
    if (mutable_clone_lookup(clone_ctx, src, &existing)) return existing;
    RootFrame roots(1);
    Rooted<ArrayNum*> source(roots, src);
    // A copy-on-write detachment has no clone context and must own writable lanes.
    if (clone_ctx && clone_ctx->owned_parse) {
        Item shared = binary_schema_adopt_numeric_view(src);
        if (get_type_id(shared) != LMD_TYPE_NULL) {
            if (!item_is_error(shared)) mutable_clone_register(clone_ctx, source.get(), shared);
            return shared;
        }
    }
    Item copy = array_num_snapshot(src);
    if (get_type_id(copy) != LMD_TYPE_ARRAY_NUM) return copy;
    clone_mutable_container_flags(copy.container, source.get());
    copy.array_num->is_view = 0;
    copy.array_num->is_mutable_view = 0;
    mutable_clone_register(clone_ctx, source.get(), copy);
    return copy;
}

// Parsed value trees reuse the clone traversal, but rebuild shapes in the runtime owner.
static Item clone_parsed_attributes(Item source, MutableCloneContext* clone_ctx) {
    bool element = get_type_id(source) == LMD_TYPE_ELEMENT;
    RootFrame roots(3);
    Rooted<Item> destination(roots, ItemNull);
    Rooted<Item> child(roots, ItemNull);
    Rooted<Item> key(roots, ItemNull);
    if (element) {
        TypeElmt* type = (TypeElmt*)source.element->type;
        Target* ns = runtime_copy_namespace(type->ns);
        if (type->ns && !ns) return ItemError;
        TypeElmt* shape = runtime_shape_tree_element_root(type->name.str, type->name.length, ns);
        if (!shape) return ItemError;
        Element* copy = elmt_with_type(shape);
        if (!copy) return ItemError;
        destination.set({.element = copy});
    } else destination.set(map_literal_begin());
    if (get_type_id(destination.get()) == LMD_TYPE_ERROR) return destination.get();
    mutable_clone_register(clone_ctx, source.container, destination.get());
    TypeMap* type = (TypeMap*)(element ? source.element->type : source.map->type);
    for (ShapeEntry* field = type->shape; field; field = typemap_next_field(type, field)) {
        if (!field->name || field->byte_offset < 0) continue;
        child.set(clone_mutable_item(_map_read_field(field, mutable_clone_owner_data(source)), clone_ctx));
        if (get_type_id(child.get()) == LMD_TYPE_ERROR) return child.get();
        Target* ns = runtime_copy_namespace(field->ns);
        if (field->ns && !ns) return ItemError;
        Symbol* name = name_key_symbol_ns(field->name->str, field->name->length, ns);
        if (!name) return ItemError;
        key.set({.item = y2it(name)});
        Item status = map_literal_put(destination.get(), key.get(), child.get());
        if (get_type_id(status) == LMD_TYPE_ERROR) return status;
    }
    if (element) {
        // Transfer the parser's stored child boundaries. Constructing new
        // content here would merge adjacent parser-produced text nodes.
        for (int64_t i = 0; i < source.element->length; i++) {
            child.set(clone_mutable_item(source.element->items[i], clone_ctx));
            if (get_type_id(child.get()) == LMD_TYPE_ERROR) return child.get();
            array_append_one((Array*)destination.get().element, child.get());
        }
    }
    return destination.get();
}

static Item clone_mutable_map(Item src_item, MutableCloneContext* clone_ctx) {
    Map* src = src_item.map;
    if (!src || !src->type) return ItemNull;
    TypeMap* source_type = mutable_shape_type(LMD_TYPE_MAP, (Type*)src->type);
    Item existing;
    if (mutable_clone_lookup(clone_ctx, src, &existing)) return existing;
    RootFrame roots(2);
    Rooted<Map*> rooted_src(roots, src);
    Rooted<Map*> rooted_dst(roots, (Map*)NULL);
    Map* dst = (Map*)heap_calloc(sizeof(Map), LMD_TYPE_MAP);
    if (!dst) return ItemNull;
    rooted_dst.set(dst);
    src = rooted_src.get();
    clone_mutable_container_flags((Container*)dst, (Container*)src);
    dst->type_id = LMD_TYPE_MAP;
    dst->map_kind = src->map_kind;
    dst->type = src->type;
    int data_cap = src->data_cap > 0 ? src->data_cap :
        (source_type ? source_type->byte_size : 0);
    dst->data_cap = data_cap;
    // Register before descending into fields because map graphs can cycle
    // through `any` fields or spread-map slots.
    mutable_clone_register(clone_ctx, src, {.map = rooted_dst.get()});
    if (data_cap > 0) {
        rooted_dst.get()->data = heap_data_calloc((size_t)data_cap);
        if (source_type) {
            clone_mutable_shape_data(source_type, {.map = rooted_dst.get()},
                {.map = rooted_src.get()}, clone_ctx);
        } else if (rooted_src.get()->data) {
            // An opaque generic map has no shape metadata to guide child
            // ownership, but its raw data still needs to survive the clone.
            memcpy(rooted_dst.get()->data, rooted_src.get()->data, (size_t)data_cap);
        }
    }
    return lambda_object_copy_environment({.map = rooted_dst.get()}, {.map = rooted_src.get()});
}

static Item clone_mutable_element(Item src_item, MutableCloneContext* clone_ctx) {
    Element* src = src_item.element;
    if (!src || !src->type) return ItemNull;
    if (container_is_virtual_list(src)) return ItemError;
    TypeMap* source_type = mutable_shape_type(LMD_TYPE_ELEMENT, (Type*)src->type);
    Item existing;
    if (mutable_clone_lookup(clone_ctx, src, &existing)) return existing;
    RootFrame roots(3);
    Rooted<Element*> rooted_src(roots, src);
    Rooted<Element*> rooted_dst(roots, (Element*)NULL);
    Rooted<Item> rooted_child(roots, ItemNull);
    Element* dst = (Element*)heap_calloc(sizeof(Element), LMD_TYPE_ELEMENT);
    if (!dst) return ItemNull;
    rooted_dst.set(dst);
    src = rooted_src.get();
    clone_mutable_container_flags((Container*)dst, (Container*)src);
    dst->type_id = LMD_TYPE_ELEMENT;
    dst->map_kind = src->map_kind;
    dst->type = src->type;
    mutable_clone_register(clone_ctx, src, {.element = rooted_dst.get()});

    for (int64_t i = 0; i < src->length; i++) {
        src = rooted_src.get();
        rooted_child.set(clone_mutable_item(src->items[i], clone_ctx));
        if (clone_ctx->owned_parse && get_type_id(rooted_child.get()) == LMD_TYPE_ERROR) return rooted_child.get();
        // array_push can collect while relocating the destination backing.
        array_push_verbatim((Array*)rooted_dst.get(), rooted_child.get());
    }

    int data_cap = src->data_cap > 0 ? src->data_cap :
        (source_type ? source_type->byte_size : 0);
    dst->data_cap = data_cap;
    if (data_cap > 0) {
        rooted_dst.get()->data = heap_data_calloc((size_t)data_cap);
        if (source_type) {
            clone_mutable_shape_data(source_type, {.element = rooted_dst.get()},
                {.element = rooted_src.get()}, clone_ctx);
        } else if (rooted_src.get()->data) {
            memcpy(rooted_dst.get()->data, rooted_src.get()->data, (size_t)data_cap);
        }
    }
    return lambda_object_copy_environment({.element = rooted_dst.get()}, {.element = rooted_src.get()});
}

static Item clone_mutable_item(Item value, MutableCloneContext* clone_ctx) {
    if (clone_ctx->owned_parse && (get_type_id(value) == LMD_TYPE_MAP || get_type_id(value) == LMD_TYPE_ELEMENT)) {
        // aliases must share a copied node instead of repeatedly expanding its graph.
        Item existing;
        if (mutable_clone_lookup(clone_ctx, value.container, &existing)) return existing;
        return clone_parsed_attributes(value, clone_ctx);
    }
    switch (get_type_id(value)) {
    case LMD_TYPE_ARRAY: return clone_mutable_array(value.array, clone_ctx);
    case LMD_TYPE_ARRAY_NUM: return clone_mutable_array_num(value.array_num, clone_ctx);
    case LMD_TYPE_MAP: return clone_mutable_map(value, clone_ctx);
    case LMD_TYPE_ELEMENT: return clone_mutable_element(value, clone_ctx);
    default: break;
    }
    if (!clone_ctx->owned_parse) return value;
    switch (get_type_id(value)) {
    case LMD_TYPE_STRING: {
        String* src = value.get_safe_string();
        String* copy = heap_strcpy(src->chars, src->len);
        return copy ? (Item){.item = s2it(copy)} : ItemError;
    }
    case LMD_TYPE_SYMBOL: {
        Symbol* src = value.get_symbol();
        Target* ns = runtime_copy_namespace(src->ns);
        if (src->ns && !ns) return ItemError;
        Symbol* copy = name_key_symbol_ns(src->chars, src->len, ns);
        return copy ? (Item){.item = y2it(copy)} : ItemError;
    }
    case LMD_TYPE_BINARY: {
        Binary* src = value.get_safe_binary();
        return heap_binary_value_from_bytes((const char*)binary_data(src), binary_length(src));
    }
    case LMD_TYPE_PATH: return {.path = path_clone(context->pool, value.path)};
    case LMD_TYPE_COMPLEX: {
        Complex* src = value.get_complex();
        return complex_new(src->real, src->imag);
    }
    case LMD_TYPE_ERROR: {
        LambdaError* error = it2err(value);
        return error ? err2it(err_create_heap_n(error->code, error->message, error->message_length,
            &error->location)) : ItemError;
    }
    case LMD_TYPE_DTIME: return push_k(value.get_datetime());
    case LMD_TYPE_DECIMAL: {
        Decimal* src = value.get_decimal();
        mpd_t* payload = mpd_new(decimal_fixed_context());
        if (!payload) return ItemError;
        uint32_t status = 0;
        mpd_qcopy(payload, decimal_mpd(src), &status);
        if (status) { mpd_del(payload); return ItemError; }
        Decimal* copy = (Decimal*)heap_alloc(sizeof(Decimal), LMD_TYPE_DECIMAL);
        if (!copy) { mpd_del(payload); return ItemError; }
        return decimal_take_mpd(copy, src->storage_kind, payload) ? (Item){.item = c2it(copy)} : ItemError;
    }
    default: return scalar_storage_read(value, false);
    }
}

Item copy_parsed_value(Item value) {
    MutableCloneContext clone_ctx = mutable_clone_context_new();
    if (!clone_ctx.visited) return ItemError;
    clone_ctx.owned_parse = true;
    Item copied = clone_mutable_item(value, &clone_ctx);
    mutable_clone_context_free(&clone_ctx);
    return copied;
}

Item fn_mutable_value(Item value) {
    cow_profile_note_mutable_value();
    // Scalar var bindings never need alias isolation; avoid allocating the
    // cycle-tracking table on this hot path.
    if (!mutable_clone_needs_container_path(value)) return value;
    MutableCloneContext clone_ctx = mutable_clone_context_new();
    Item cloned = clone_mutable_item(value, &clone_ctx);
    mutable_clone_context_free(&clone_ctx);
    return cloned;
}

bool cow_item_is_container(Item value) {
    return cow_type_is_container(get_type_id(value));
}

static Container* cow_item_container(Item value) {
    if (!cow_item_is_container(value)) return NULL;
    return value.container;
}

typedef struct CowProfileTypeCounters {
    uint64_t share_marks;
    uint64_t unique_mutations;
    uint64_t shared_copies;
    uint64_t copied_bytes;
} CowProfileTypeCounters;

typedef struct CowProfileCounters {
    CowProfileTypeCounters by_type[LMD_TYPE_COUNT];
    uint64_t vmap_snapshots;
    uint64_t vmap_rejections;
    uint64_t mutable_value_calls;
    uint64_t map_admit_calls;
    uint64_t union_admit_calls;
    uint64_t union_map_rep_cache_hits;
    uint64_t union_map_rep_cache_misses;
    uint64_t union_map_semantic_cache_hits;
    uint64_t union_map_deep_validations;
    uint64_t map_admit_relation_cache_hits;
    uint64_t map_admit_relation_cache_misses;
    uint64_t map_admit_exact_shape_hits;
    uint64_t map_admit_storage_compatible_hits;
    uint64_t map_admit_readonly_validations;
    uint64_t map_admit_reifications;
    uint64_t map_admit_deep_clone_calls;
    uint64_t map_admit_fields_visited;
    uint64_t map_admit_bytes_copied;
    uint64_t array_checked_store_calls;
    uint64_t array_checked_store_direct;
    uint64_t array_checked_store_unique_inplace;
    uint64_t array_checked_store_cow_detach;
    uint64_t array_checked_store_rebuild;
    uint64_t array_checked_store_full_clone;
    uint64_t array_checked_store_bytes_copied;
    // LambdaJS: full realm-slot reservation walks (js_realm_intrinsic_slots_
    // ensure_roots). One per realm store; Result44 found it on every
    // intrinsic prototype lookup (20x), so the count is pinned by test.
    uint64_t js_realm_slot_reservations;
    uint64_t string_builder[STRING_BUILDER_COUNTER_COUNT];
} CowProfileCounters;

static CowProfileCounters g_cow_profile = {};
static int g_cow_profile_enabled = -1;
static bool g_cow_profile_sites_enabled = false;
static bool g_cow_profile_registered = false;

typedef enum CowProfileSiteEvent {
    COW_SITE_SHARE_MARK,
    COW_SITE_UNIQUE_WRITE,
    COW_SITE_SHARED_COPY,
} CowProfileSiteEvent;

typedef struct CowProfileSiteCounters {
    uint8_t state;
    uintptr_t caller;
    uint64_t count;
    uint64_t bytes;
    TypeId type_id;
    CowProfileSiteEvent event;
} CowProfileSiteCounters;

// Diagnostic-only bounded census. Ordinary release code never touches this
// table; a full table reports overflow rather than silently losing totals.
static CowProfileSiteCounters g_cow_profile_sites[16384] = {};
static uint64_t g_cow_profile_site_overflow = 0;
static_assert(__atomic_always_lock_free(sizeof(uint8_t), 0) &&
              __atomic_always_lock_free(sizeof(uint64_t), 0),
    "COW diagnostic counters must lower to non-calling atomic instructions");
#if defined(__GNUC__) || defined(__clang__)
#define COW_PROFILE_CALLER() ((uintptr_t)__builtin_extract_return_addr(__builtin_return_address(0)))
#else
#define COW_PROFILE_CALLER() ((uintptr_t)0)
#endif

static void cow_profile_note_site(CowProfileSiteEvent event, TypeId type_id,
        uintptr_t caller, uint64_t count, uint64_t bytes = 0) {
    if (!g_cow_profile_sites_enabled) return;
    if (!count) return;
    uintptr_t hash = caller ^ ((uintptr_t)type_id << 5) ^
        ((uintptr_t)event * UINT64_C(0x9e3779b97f4a7c15));
    for (size_t probe = 0; probe < 16384; probe++) {
        CowProfileSiteCounters* site = &g_cow_profile_sites[(hash + probe) & 16383];
        uint8_t state = __atomic_load_n(&site->state, __ATOMIC_ACQUIRE);
        if (state == 0) {
            uint8_t empty = 0;
            if (__atomic_compare_exchange_n(&site->state, &empty, 1, false,
                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                site->caller = caller;
                site->type_id = type_id;
                site->event = event;
                __atomic_store_n(&site->state, 2, __ATOMIC_RELEASE);
                state = 2;
            } else {
                state = empty;
            }
        }
        while (state == 1) state = __atomic_load_n(&site->state, __ATOMIC_ACQUIRE);
        if (site->caller != caller || site->type_id != type_id ||
                site->event != event) {
            continue;
        }
        __atomic_fetch_add(&site->count, count, __ATOMIC_RELAXED);
        __atomic_fetch_add(&site->bytes, bytes, __ATOMIC_RELAXED);
        return;
    }
    __atomic_fetch_add(&g_cow_profile_site_overflow, count, __ATOMIC_RELAXED);
}

static bool cow_profile_truthy(const char* value) {
    return value && value[0] && strcmp(value, "0") != 0 &&
        strcmp(value, "false") != 0 && strcmp(value, "off") != 0 &&
        strcmp(value, "no") != 0;
}

bool cow_profile_enabled(void) {
#ifdef LAMBDA_NO_FILE_IO
    return false;
#else
    if (g_cow_profile_enabled >= 0) return g_cow_profile_enabled != 0;
    g_cow_profile_enabled = cow_profile_truthy(getenv("COW_EXEC_PROFILE")) ? 1 : 0;
    g_cow_profile_sites_enabled = g_cow_profile_enabled &&
        cow_profile_truthy(getenv("COW_EXEC_PROFILE_SITES"));
    if (g_cow_profile_enabled && !g_cow_profile_registered) {
        // Register once so a release benchmark can emit its counters without
        // putting any output or allocation into the raw mutation path.
        atexit(cow_profile_dump);
        g_cow_profile_registered = true;
    }
    return g_cow_profile_enabled != 0;
#endif
}

bool cow_profile_sites_enabled(void) {
    (void)cow_profile_enabled();
    return g_cow_profile_sites_enabled;
}

static void string_profile_note(StringBuilderCounter counter, uint64_t count) {
    if (cow_profile_enabled()) g_cow_profile.string_builder[counter] += count;
}

static void string_profile_append(int count, size_t copied, bool inplace) {
    // One disabled-profile branch per append, including multi-piece appends.
    if (!cow_profile_enabled()) return;
    g_cow_profile.string_builder[STRING_APPEND_CALLS]++;
    g_cow_profile.string_builder[STRING_APPEND_PIECES] += count - 1;
    g_cow_profile.string_builder[inplace ? STRING_INPLACE_APPENDS : STRING_GROWTH_COPIES]++;
    g_cow_profile.string_builder[STRING_COPIED_BYTES] += copied;
}

struct CowProfileLifetime {
    CowProfileLifetime() {
        // Initialize once at process startup so a no-COW workload can still
        // prove its zero-copy hot path in the requested release profile.
        (void)cow_profile_enabled();
    }
};

static CowProfileLifetime g_cow_profile_lifetime;

static CowProfileTypeCounters* cow_profile_for(Item value) {
    TypeId type_id = get_type_id(value);
    if (type_id >= LMD_TYPE_COUNT) return NULL;
    return &g_cow_profile.by_type[type_id];
}

static uint64_t cow_one_level_copy_bytes(Item value) {
    switch (get_type_id(value)) {
    case LMD_TYPE_ARRAY:
        return sizeof(Array) + (uint64_t)value.array->length *
            array_native_lane_slot_size(value.array);
    case LMD_TYPE_MAP:
        return sizeof(Map) + (uint64_t)value.map->data_cap;
    case LMD_TYPE_ARRAY_NUM: {
        ArrayNum* array = value.array_num;
        if (!array) return 0;
        int elem_size = ELEM_TYPE_SIZE[array->get_elem_type() >> 4];
        return sizeof(ArrayNum) + (uint64_t)(elem_size > 0 ? elem_size : 0) *
            (uint64_t)array->length;
    }
        return sizeof(Object) + (uint64_t)value.object->data_cap;
    case LMD_TYPE_ELEMENT:
        return sizeof(Element) + (uint64_t)value.element->data_cap +
            (uint64_t)value.element->length * sizeof(Item);
    case LMD_TYPE_VMAP:
        // Backend storage is opaque here; snapshot count records the exact
        // backend event while this is the stable VMap header cost.
        return sizeof(VMap);
    case LMD_TYPE_VARRAY:
        return sizeof(VArray);
    case LMD_TYPE_VELMT:
        return sizeof(Velmt);
    default:
        return 0;
    }
}

void cow_profile_note_mutable_value(void) {
    if (cow_profile_enabled()) g_cow_profile.mutable_value_calls++;
}

void cow_profile_note_map_admit_bytes(uint64_t bytes) {
    if (cow_profile_enabled()) g_cow_profile.map_admit_bytes_copied += bytes;
}

void cow_profile_note_vmap_snapshot(void) {
    if (cow_profile_enabled()) g_cow_profile.vmap_snapshots++;
}

void cow_profile_note_vmap_rejection(void) {
    if (cow_profile_enabled()) g_cow_profile.vmap_rejections++;
}

void cow_profile_count_js_realm_reservation(void) {
    if (cow_profile_enabled()) g_cow_profile.js_realm_slot_reservations++;
}

void cow_profile_dump(void) {
#ifndef LAMBDA_NO_CONSOLE_DUMP
    if (!cow_profile_enabled()) return;
    host_path_ensure(HOST_PATH_TEMP);
    const char* output_path = getenv("COW_EXEC_PROFILE_OUT");
    if (!output_path || !output_path[0]) output_path = host_path_dir(HOST_PATH_TEMP, "cow_exec_profile.tsv");

    StrBuf* output = strbuf_new();
    if (!output) return;
    strbuf_append_str(output, "type\tshare_marks\tunique_mutations\tshared_copies\tcopied_bytes\n");
    for (int i = 0; i < LMD_TYPE_COUNT; i++) {
        CowProfileTypeCounters* counters = &g_cow_profile.by_type[i];
        if (counters->share_marks == 0 && counters->unique_mutations == 0 &&
                counters->shared_copies == 0 && counters->copied_bytes == 0) continue;
        strbuf_append_str(output, get_type_name((TypeId)i));
        strbuf_append_char(output, '\t');
        strbuf_append_uint64(output, counters->share_marks);
        strbuf_append_char(output, '\t');
        strbuf_append_uint64(output, counters->unique_mutations);
        strbuf_append_char(output, '\t');
        strbuf_append_uint64(output, counters->shared_copies);
        strbuf_append_char(output, '\t');
        strbuf_append_uint64(output, counters->copied_bytes);
        strbuf_append_char(output, '\n');
    }
    strbuf_append_str(output, "vmap_snapshots\t");
    strbuf_append_uint64(output, g_cow_profile.vmap_snapshots);
    strbuf_append_str(output, "\nvmap_rejections\t");
    strbuf_append_uint64(output, g_cow_profile.vmap_rejections);
    strbuf_append_str(output, "\nfn_mutable_value_calls\t");
    strbuf_append_uint64(output, g_cow_profile.mutable_value_calls);
    strbuf_append_str(output, "\nunion_admit_calls\t");
    strbuf_append_uint64(output, g_cow_profile.union_admit_calls);
    strbuf_append_str(output, "\nunion_map_rep_cache_hits\t");
    strbuf_append_uint64(output, g_cow_profile.union_map_rep_cache_hits);
    strbuf_append_str(output, "\nunion_map_rep_cache_misses\t");
    strbuf_append_uint64(output, g_cow_profile.union_map_rep_cache_misses);
    strbuf_append_str(output, "\nunion_map_semantic_cache_hits\t");
    strbuf_append_uint64(output, g_cow_profile.union_map_semantic_cache_hits);
    strbuf_append_str(output, "\nunion_map_deep_validations\t");
    strbuf_append_uint64(output, g_cow_profile.union_map_deep_validations);
    strbuf_append_str(output, "\nmap_admit_calls\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_calls);
    strbuf_append_str(output, "\njs_realm_slot_reservations\t");
    strbuf_append_uint64(output, g_cow_profile.js_realm_slot_reservations);
    strbuf_append_str(output, "\nmap_admit_relation_cache_hits\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_relation_cache_hits);
    strbuf_append_str(output, "\nmap_admit_relation_cache_misses\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_relation_cache_misses);
    strbuf_append_str(output, "\nmap_admit_exact_shape_hits\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_exact_shape_hits);
    strbuf_append_str(output, "\nmap_admit_storage_compatible_hits\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_storage_compatible_hits);
    strbuf_append_str(output, "\nmap_admit_readonly_validations\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_readonly_validations);
    strbuf_append_str(output, "\nmap_admit_reifications\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_reifications);
    strbuf_append_str(output, "\nmap_admit_deep_clone_calls\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_deep_clone_calls);
    strbuf_append_str(output, "\nmap_admit_fields_visited\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_fields_visited);
    strbuf_append_str(output, "\nmap_admit_bytes_copied\t");
    strbuf_append_uint64(output, g_cow_profile.map_admit_bytes_copied);
    strbuf_append_str(output, "\narray_checked_store_calls\t");
    strbuf_append_uint64(output, g_cow_profile.array_checked_store_calls);
    strbuf_append_str(output, "\narray_checked_store_direct\t");
    strbuf_append_uint64(output, g_cow_profile.array_checked_store_direct);
    strbuf_append_str(output, "\narray_checked_store_unique_inplace\t");
    strbuf_append_uint64(output, g_cow_profile.array_checked_store_unique_inplace);
    strbuf_append_str(output, "\narray_checked_store_cow_detach\t");
    strbuf_append_uint64(output, g_cow_profile.array_checked_store_cow_detach);
    strbuf_append_str(output, "\narray_checked_store_rebuild\t");
    strbuf_append_uint64(output, g_cow_profile.array_checked_store_rebuild);
    strbuf_append_str(output, "\narray_checked_store_full_clone\t");
    strbuf_append_uint64(output, g_cow_profile.array_checked_store_full_clone);
    strbuf_append_str(output, "\narray_checked_store_bytes_copied\t");
    strbuf_append_uint64(output, g_cow_profile.array_checked_store_bytes_copied);
    static const char* string_counters[] = {
        "string_append_calls", "string_append_pieces", "string_inplace_appends",
        "string_growth_copies", "string_copied_bytes", "string_freezes",
        "string_generic_joins"
    };
    for (int i = 0; i < STRING_BUILDER_COUNTER_COUNT; i++) {
        strbuf_append_all(output, 2, "\n", string_counters[i]);
        strbuf_append_char(output, '\t');
        strbuf_append_uint64(output, g_cow_profile.string_builder[i]);
    }
    strbuf_append_char(output, '\n');
    if (write_text_file_atomic(output_path, output->str ? output->str : "") != 0) {
        log_error("cow profile: failed to write '%s'", output_path);
    }
    strbuf_free(output);

    if (!g_cow_profile_sites_enabled) return;
    const char* sites_path = getenv("COW_EXEC_PROFILE_SITES_OUT");
    if (!sites_path || !sites_path[0]) sites_path = host_path_dir(HOST_PATH_TEMP, "cow_exec_sites.tsv");
    StrBuf* sites = strbuf_new();
    if (!sites) return;
    strbuf_append_str(sites, "event\ttype\tcaller_pc\tcount\tbytes\tnative_symbol\tsymbol_offset\n");
    uint64_t site_counts[LMD_TYPE_COUNT][3] = {};
    uint64_t site_bytes[LMD_TYPE_COUNT][3] = {};
    for (size_t index = 0; index < 16384; index++) {
        CowProfileSiteCounters* site = &g_cow_profile_sites[index];
        if (__atomic_load_n(&site->state, __ATOMIC_ACQUIRE) != 2 ||
                !site->count) continue;
        const char* event = site->event == COW_SITE_SHARE_MARK ? "share_mark" :
            site->event == COW_SITE_UNIQUE_WRITE ? "unique_write" : "shared_copy";
        const char* symbol = "";
        uintptr_t symbol_offset = 0;
#if !defined(_WIN32)
        Dl_info info = {};
        if (site->caller && dladdr((void*)site->caller, &info) && info.dli_sname) {
            symbol = info.dli_sname;
            symbol_offset = site->caller - (uintptr_t)info.dli_saddr;
        }
#endif
        strbuf_append_format(sites, "%s\t%s\t0x%llx\t%llu\t%llu\t%s\t0x%llx\n",
            event, get_type_name(site->type_id),
            (unsigned long long)site->caller,
            (unsigned long long)site->count,
            (unsigned long long)site->bytes, symbol,
            (unsigned long long)symbol_offset);
        if (site->type_id < LMD_TYPE_COUNT) {
            site_counts[site->type_id][site->event] += site->count;
            site_bytes[site->type_id][site->event] += site->bytes;
        }
    }
    // Runtime-only calls have no MIR return PC. Keep their aggregate as a
    // visible fallback so the site census never silently drops COW work.
    for (int type = 0; type < LMD_TYPE_COUNT; type++) {
        const CowProfileTypeCounters* counters = &g_cow_profile.by_type[type];
        const uint64_t totals[] = {counters->share_marks,
            counters->unique_mutations, counters->shared_copies};
        const char* events[] = {"share_mark", "unique_write", "shared_copy"};
        for (int event = 0; event < 3; event++) {
            uint64_t total_bytes = event == COW_SITE_SHARED_COPY
                ? counters->copied_bytes : 0;
            if (totals[event] < site_counts[type][event] ||
                    total_bytes < site_bytes[type][event]) {
                log_error("cow profile sites: site totals exceed aggregate for type %d event %d",
                    type, event);
                continue;
            }
            uint64_t missing = totals[event] - site_counts[type][event];
            uint64_t missing_bytes = total_bytes - site_bytes[type][event];
            if (missing || missing_bytes) {
                strbuf_append_format(sites, "%s\t%s\t0x0\t%llu\t%llu\t\t0x0\n",
                    events[event], get_type_name((TypeId)type),
                    (unsigned long long)missing,
                    (unsigned long long)missing_bytes);
            }
        }
    }
    strbuf_append_format(sites, "overflow\t-\t-\t%llu\t0\t\t\n",
        (unsigned long long)g_cow_profile_site_overflow);
    if (write_text_file_atomic(sites_path, sites->str ? sites->str : "") != 0) {
        log_error("cow profile sites: failed to write '%s'", sites_path);
    }
    strbuf_free(sites);
#endif
}

typedef struct LambdaExecCallRow {
    uint8_t state;
    uint8_t kind;
    const char* name;
    uint64_t count;
} LambdaExecCallRow;

// Compilation registers names once; diagnostic MIR increments only its fixed
// row. No lookup, lock, or counter instruction exists in ordinary MIR
// (D6.4.4). A saturated table has an explicit overflow row in the report.
static LambdaExecCallRow g_lambda_exec_calls[8192] = {};
static uint64_t g_lambda_exec_call_overflow = 0;
static int g_lambda_exec_profile_enabled = -1;

static void lambda_exec_profile_dump(void) {
#ifndef LAMBDA_NO_CONSOLE_DUMP
    const char* path = getenv("LAMBDA_EXEC_PROFILE_OUT");
    if (!path || !path[0]) path = host_path_dir(HOST_PATH_TEMP, "lambda_exec_profile.tsv");
    StrBuf* output = strbuf_new();
    if (!output) return;
    strbuf_append_str(output, "kind\tname\tcount\n");
    static const char* kinds[] = {"unknown", "helper", "raw", "boxed",
        "indirect", "unknown", "root_store", "root_reload", "frame_entry",
        "dense_attempt", "dense_fast", "field_attempt", "field_fast",
        "layout_items_reload", "layout_length_reload", "satellite_body",
        "satellite_insns", "satellite_publish_us"};
    static_assert(sizeof(kinds) / sizeof(kinds[0]) == LAMBDA_EXEC_KIND_COUNT);
    for (size_t i = 0; i < 8192; i++) {
        LambdaExecCallRow* row = &g_lambda_exec_calls[i];
        if (__atomic_load_n(&row->state, __ATOMIC_ACQUIRE) != 2) continue;
        uint64_t count = __atomic_load_n(&row->count, __ATOMIC_RELAXED);
        if (!count) continue;
        const char* kind = row->kind < LAMBDA_EXEC_KIND_COUNT
            ? kinds[row->kind] : kinds[0];
        strbuf_append_format(output, "%s\t%s\t%llu\n", kind,
            row->name ? row->name : "<unnamed>",
            (unsigned long long)count);
    }
    strbuf_append_format(output, "overflow\t-\t%llu\n",
        (unsigned long long)__atomic_load_n(&g_lambda_exec_call_overflow,
            __ATOMIC_RELAXED));
    if (write_text_file_atomic(path, output->str ? output->str : "") != 0) {
        log_error("lambda-exec-profile: failed to write '%s'", path);
    }
    strbuf_free(output);
    for (size_t i = 0; i < 8192; i++) {
        if (__atomic_load_n(&g_lambda_exec_calls[i].state,
                __ATOMIC_ACQUIRE) == 2) free((void*)g_lambda_exec_calls[i].name);
    }
#endif
}

extern "C" bool lambda_exec_profile_enabled(void) {
#ifdef LAMBDA_NO_FILE_IO
    return false;
#else
    int state = __atomic_load_n(&g_lambda_exec_profile_enabled,
        __ATOMIC_ACQUIRE);
    if (state >= 0) return state != 0;
    int uninitialized = -1;
    if (__atomic_compare_exchange_n(&g_lambda_exec_profile_enabled,
            &uninitialized, -2, false, __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
        bool enabled = cow_profile_truthy(getenv("LAMBDA_EXEC_PROFILE"));
        if (enabled) atexit(lambda_exec_profile_dump);
        __atomic_store_n(&g_lambda_exec_profile_enabled, enabled ? 1 : 0,
            __ATOMIC_RELEASE);
        return enabled;
    }
    do {
        state = __atomic_load_n(&g_lambda_exec_profile_enabled,
            __ATOMIC_ACQUIRE);
    } while (state == -2);
    return state != 0;
#endif
}

extern "C" uint64_t lambda_exec_profile_register_call(const char* name,
        uint64_t kind) {
    if (!lambda_exec_profile_enabled() || !name || !name[0] ||
            kind < LAMBDA_EXEC_CALL_HELPER ||
            kind >= LAMBDA_EXEC_KIND_COUNT) return 0;
    uint64_t hash = UINT64_C(1469598103934665603) ^ kind;
    for (const unsigned char* p = (const unsigned char*)name; *p; p++) {
        hash = (hash ^ *p) * UINT64_C(1099511628211);
    }
    for (size_t probe = 0; probe < 8192; probe++) {
        size_t index = (hash + probe) & 8191;
        LambdaExecCallRow* row = &g_lambda_exec_calls[index];
        uint8_t state = __atomic_load_n(&row->state, __ATOMIC_ACQUIRE);
        if (state == 0) {
            uint8_t empty = 0;
            if (__atomic_compare_exchange_n(&row->state, &empty, 1, false,
                    __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE)) {
                row->name = str_dup(name, strlen(name));
                if (!row->name) {
                    // leave the slot occupied so concurrent probes cannot reuse it.
                    __atomic_store_n(&row->state, 3, __ATOMIC_RELEASE);
                    return 0;
                }
                row->kind = (uint8_t)kind;
                __atomic_store_n(&row->state, 2, __ATOMIC_RELEASE);
                return index + 1;
            }
            state = empty;
        }
        while (state == 1) {
            state = __atomic_load_n(&row->state, __ATOMIC_ACQUIRE);
        }
        if (state == 2 && row->kind == kind && row->name &&
                strcmp(row->name, name) == 0) return index + 1;
    }
    return 0;
}

static void lambda_exec_profile_increment(uint64_t id, uint64_t count) {
    if (id == 0 || id > 8192) {
        __atomic_fetch_add(&g_lambda_exec_call_overflow, count,
            __ATOMIC_RELAXED);
    } else {
        __atomic_fetch_add(&g_lambda_exec_calls[id - 1].count, count,
            __ATOMIC_RELAXED);
    }
}

extern "C" void lambda_exec_profile_add(const char* name, LambdaExecCallKind kind, uint64_t count) {
    lambda_exec_profile_increment(lambda_exec_profile_register_call(name, kind), count);
}

extern "C" uint64_t lambda_exec_profile_note_call(uint64_t id) {
    lambda_exec_profile_increment(id, 1);
    return 0;
}

Item cow_mark_shared(Item value) {
    Container* container = cow_item_container(value);
    if (container && (container->cow_state & COW_STATE_SHARED) == 0) {
        if (cow_profile_enabled()) {
            CowProfileTypeCounters* counters = cow_profile_for(value);
            if (counters) counters->share_marks++;
        }
        container->cow_state |= COW_STATE_SHARED;
    }
    return value;
}

// S9.1.2/S9.3.1: a value that reaches a second owner -- another binding, a
// container slot, or a plain (non-`var`) parameter -- is captured BY VALUE.
// Under COW that capture is a share-mark, so the next write through EITHER
// handle detaches at cow_prepare_write and neither observer sees the other's
// update. Binding only marks the header; a later write owns any allocation.
Item cow_bind_var(Item value) {
    return cow_mark_shared(value);
}

// S9.3.1: placing a value into a container captures it BY VALUE. Under COW the
// capture is a share-mark; the copy is deferred to whichever side writes first,
// where cow_prepare_write detaches it.
//
// capture only marks the header and cannot allocate; a later COW-aware write
// materializes numeric views too, preserving their S9.2.2v2 snapshot semantics.
// The escape hatch is RETIRED (2026-08-29, after the flip soaked): insertion
// capture (S9.3.1), plain-param snapshots (S9.1.3/CW29), and the CW24v2
// place diagnostics are unconditionally the semantics. LAMBDA_COW_CAPTURE is
// no longer consulted anywhere.
Item cow_capture_value(Item value) {
    return cow_mark_shared(value);
}

static Item cow_profile_mark_with_caller(Item value, uintptr_t caller,
        bool binding) {
    TypeId type_id = get_type_id(value);
    CowProfileTypeCounters* counters = cow_profile_for(value);
    uint64_t before = counters ? counters->share_marks : 0;
    Item result = binding ? cow_bind_var(value) : cow_capture_value(value);
    if (counters) cow_profile_note_site(COW_SITE_SHARE_MARK, type_id, caller,
        counters->share_marks - before);
    return result;
}


Item cow_capture_value_profiled(Item value) {
    return cow_profile_mark_with_caller(value, COW_PROFILE_CALLER(), false);
}


static bool cow_rmw_container_unshared(Item value) {
    Container* container = cow_item_container(value);
    return container && !container->is_static && !container->is_immortal &&
        !(container->cow_state & COW_STATE_SHARED);
}

// CW34 (COW §11.11): bind a read-modify-write handle. `value` was just read
// from `root` through `count` intermediate keys (at most two). The handle
// may alias the place -- no share-mark, so its writes land in place and the
// store-back is a no-op -- only while EVERY container on that spine is
// unshared: an outside observer of the root or of an intermediate level would
// see the in-place writes. A static or immortal link counts as shared. Any
// other spine takes the ordinary snapshot bind. No allocation happens here:
// the marks are bits and fn_index on a container is a read.
Item cow_bind_rmw_handle(Item root, Item value, int64_t count, Item key1, Item key2) {
    Item current = root;
    for (int64_t link = 0; ; link++) {
        if (!cow_rmw_container_unshared(current)) {
            return cow_bind_var(value);
        }
        if (link >= count) break;
        current = fn_index(current, link == 0 ? key1 : key2);
    }
    return value;
}

// the direct-parent case cannot index, allocate or reenter; retain the same
// sharing policy while exposing that narrower call effect (D5.4.4, D6.3.2).
Item cow_bind_rmw_root(Item root, Item value) {
    return cow_rmw_container_unshared(root) ? value : cow_bind_var(value);
}

static Item cow_shape_child(ShapeEntry* entry, void* data) {
    if (!entry->name) return {.map = map_shape_field_to_map(data, entry)};
    const LaneStorageDesc* storage = shape_entry_storage(entry);
    // scalar lanes cannot own a COW child. Avoid boxing them during every
    // shaped copy; dynamic slots still use the complete decoder (D3.4.6).
    switch (storage->kind) {
    case LANE_STORAGE_INT:
    case LANE_STORAGE_BOOL:
    case LANE_STORAGE_SIZED_I64:
    case LANE_STORAGE_FLOAT64:
        return ItemNull;
    case LANE_STORAGE_POINTER:
        if (!is_container_type_id((TypeId)storage->value_domain)) return ItemNull;
        break;
    default:
        break;
    }
    return _map_read_field(entry, data);
}


// A one-level clone marks the source's children shared because two maps now
// reference them. When the pre-image is UNIQUE, though, the caller is about to
// replace it at its only binding, so it dies in the same step and no second
// observer of those children ever exists -- the marks are an artifact of the
// transaction, not a record of real sharing.
//
// Leaving them cost correctness, not just copies. Under CW3's monotonic 1-bit
// flag a mark is never cleared, so the next element write through a child --
// `var xs = h.xs; xs[i] = v`, which BOTH tiers otherwise alias (the C4.1
// field-read behaviour) -- took the copy-on-write path in T0 and published to
// the local instead of the map, while MIR Direct wrote in place. That is how
// typed jetstream/hashmap2 lost every store on the interpreter tier and
// returned the EMPTY sentinel for every lookup.
//
// Clearing is gated on the pre-image being unshared, which is exactly the
// condition under which it is unreachable after the swap. If anything else
// still observes the old root (`var snap = h` before the write), the root
// carries COW_STATE_SHARED, the marks stay, and COW keeps its guarantee (S9.1.2).

static void cow_unmark_shape_children(TypeMap* type, void* data) {
    if (!type || !data) return;
    FOR_EACH_MAP_FIELD(type, entry) {
        if (entry->byte_offset < 0) continue;
        Item child = cow_shape_child(entry, data);
        Container* container = cow_item_container(child);
        if (container && !container->is_static && !container->is_immortal) {
            container->cow_state &= ~COW_STATE_SHARED;
        }
    }
}

// Also the S9.3.1 capture for a freshly built shaped literal: every field of a
// new map/object/element holds a value that just entered a second owner, so one
// walk over the finished shape captures the whole literal.
void cow_mark_shape_children(TypeMap* type, void* data) {
    if (!type || !data) return;
    FOR_EACH_MAP_FIELD(type, entry) {
        if (entry->byte_offset < 0) continue;
        cow_mark_shared(cow_shape_child(entry, data));
    }
}

static Item cow_clone_array_one_level(Array* source) {
    if (!source) return ItemError;
    RootFrame roots(2);
    Rooted<Array*> rooted_source(roots, source);
    Rooted<Array*> rooted_copy(roots, array_plain());
    if (!rooted_copy.get()) return ItemError;
    source = rooted_source.get();
    clone_mutable_container_flags((Container*)rooted_copy.get(), (Container*)source);
    if (array_has_native_lane(source)) {
        // Nullable typed-array reification stores raw lane words in a generic
        // Array. Treating those words as Items during COW cloning makes values
        // such as integer lane `1` look like a pointer and dereferences it in
        // get_type_id; copy the physical lane and mark only decoded references.
        Array* copy = rooted_copy.get();
        copy->array_flags = source->array_flags;
        copy->map_kind = source->map_kind;
        copy->reserved_state = source->reserved_state;
        copy->length = source->length;
        copy->capacity = source->capacity;
        if (source->capacity > 0) {
            size_t bytes = 0;
            if (!lam::checked_mul((size_t)source->capacity,
                    array_native_lane_slot_size(source), &bytes)) {
                return ItemError;
            }
            copy->items = (Item*)heap_data_alloc(bytes);
            if (!copy->items) return ItemError;
            memcpy(copy->items, source->items, bytes);
        }
        for (int64_t index = 0; index < source->length; index++) {
            cow_mark_shared(array_native_lane_read(source, index));
        }
        copy->cow_state &= ~COW_STATE_SHARED;
        // identical lanes and children retain the full layout proof (D4.3.3).
        copy->rep_cert = source->rep_cert;
        return {.array = copy};
    }
    for (int64_t index = 0; index < source->length; index++) {
        source = rooted_source.get();
        Item child = source->items[index];
        cow_mark_shared(child);
        array_push_verbatim(rooted_copy.get(), child);
    }
    rooted_copy.get()->cow_state &= ~COW_STATE_SHARED;
    rooted_copy.get()->rep_cert = rooted_source.get()->rep_cert;
    return {.array = rooted_copy.get()};
}

static Item cow_clone_map_like_one_level(Item source_item) {
    TypeId type_id = get_type_id(source_item);
    Container* source = source_item.container;
    if (!source) return ItemError;
    RootFrame roots(2);
    Rooted<Item> rooted_source(roots, source_item);
    Rooted<Item> rooted_copy(roots, ItemNull);
    size_t size = type_id == LMD_TYPE_MAP ? sizeof(Map) :
        sizeof(Element);
    Container* copy = (Container*)heap_calloc(size, type_id);
    if (!copy) return ItemError;
    rooted_copy.set({.container = copy});
    source = rooted_source.get().container;
    clone_mutable_container_flags(copy, source);
    copy->type_id = type_id;
    copy->map_kind = source->map_kind;

    TypeMap* type = NULL;
    void* source_data = NULL;
    void** copy_data = NULL;
    int* copy_cap = NULL;
    int source_cap = 0;
    if (type_id == LMD_TYPE_MAP) {
        Map* src = rooted_source.get().map;
        Map* dst = rooted_copy.get().map;
        dst->type = src->type;
        type = mutable_shape_type(type_id, (Type*)src->type);
        source_data = src->data;
        copy_data = &dst->data;
        copy_cap = &dst->data_cap;
        source_cap = src->data_cap;
    } else if (false) {
        Object* src = rooted_source.get().object;
        Object* dst = rooted_copy.get().object;
        dst->type = src->type;
        type = mutable_shape_type(type_id, (Type*)src->type);
        source_data = src->data;
        copy_data = &dst->data;
        copy_cap = &dst->data_cap;
        source_cap = src->data_cap;
        // D3.1.1: content is the object's own items — same one-level copy with
        // child marks the element branch does below. Without it the detached
        // copy would share the source's children, and a write through either
        // alias would be visible in both (S9.1.2).
        for (int64_t index = 0; index < src->length; index++) {
            src = rooted_source.get().object;
            Object* live_dst = rooted_copy.get().object;
            Item child = src->items[index];
            cow_mark_shared(child);
            array_push_verbatim((Array*)live_dst, child);
        }
        source_data = rooted_source.get().object->data;
        copy_data = &rooted_copy.get().object->data;
        copy_cap = &rooted_copy.get().object->data_cap;
    } else {
        Element* src = rooted_source.get().element;
        Element* dst = rooted_copy.get().element;
        dst->type = src->type;
        type = mutable_shape_type(type_id, (Type*)src->type);
        source_data = src->data;
        copy_data = &dst->data;
        copy_cap = &dst->data_cap;
        source_cap = src->data_cap;
        for (int64_t index = 0; index < src->length; index++) {
            src = rooted_source.get().element;
            dst = rooted_copy.get().element;
            Item child = src->items[index];
            cow_mark_shared(child);
            array_push_verbatim((Array*)dst, child);
        }
    }
    int data_cap = source_cap > 0 ? source_cap : (type ? type->byte_size : 0);
    if (source_data && data_cap > 0) {
        // memcpy fills the entire packed buffer before its first safepoint;
        // zeroing it first doubles the bytes written by shared-map copies.
        *copy_data = heap_data_alloc_uninit((size_t)data_cap);
        if (!*copy_data) return ItemError;
        if (type_id == LMD_TYPE_MAP) {
            source_data = rooted_source.get().map->data;
            copy_data = &rooted_copy.get().map->data;
            copy_cap = &rooted_copy.get().map->data_cap;
        } else if (false) {
            source_data = rooted_source.get().object->data;
            copy_data = &rooted_copy.get().object->data;
            copy_cap = &rooted_copy.get().object->data_cap;
        } else {
            source_data = rooted_source.get().element->data;
            copy_data = &rooted_copy.get().element->data;
            copy_cap = &rooted_copy.get().element->data_cap;
        }
        // Shape data stores scalar payloads by value and container references by
        // pointer, so byte-copying preserves layout while child marks establish COW.
        memcpy(*copy_data, source_data, (size_t)data_cap);
        *copy_cap = data_cap;
        cow_mark_shape_children(type, source_data);
    }
    rooted_copy.get().container->cow_state &= ~COW_STATE_SHARED;
    return lambda_object_copy_environment(rooted_copy.get(), rooted_source.get());
}

static Item element_with_replacement_content(Item element, Item children,
                                             bool presentation) {
    if (get_type_id(element) != LMD_TYPE_ELEMENT ||
            get_type_id(children) != LMD_TYPE_ARRAY || !element.element ||
            !element.element->type || !children.array) {
        return runtime_error_item(ERR_TYPE_MISMATCH,
            "with_content: expected an element and an array of children", nullptr);
    }
    RootFrame roots(3);
    Rooted<Item> source(roots, element);
    Rooted<Item> content(roots, children);
    Rooted<Item> result(roots, ItemNull);
    TypeElmt* contract = (TypeElmt*)source.get().element->type;
    int count = (int)contract->length;
    RootSpan attributes((size_t)(count > 0 ? count : 1));
    int index = 0;
    FOR_EACH_MAP_FIELD(contract, field) {
        attributes.items()[index++] = map_shape_field_to_item(
            source.get().element->data, field);
        cow_capture_value(attributes.items()[index - 1]);
    }
    // Use the ordinary literal allocator/fill so UI storage and GC roots obey
    // the same ownership boundary as authored elements (D5.5.2, D3.4.5).
    Element* copy = elmt_with_type(contract);
    if (!copy) return runtime_error_item(ERR_OUT_OF_MEMORY,
        "with_content: could not allocate the element", nullptr);
    result.set({.element = copy});
    if (!elmt_fill_items(result.get().element, attributes.items(), count))
        return runtime_error_item(ERR_OUT_OF_MEMORY,
            "with_content: could not copy the attributes", nullptr);
    if (presentation && (contract->nominal || contract->content_list)) {
        // A presentation is a new structural value, not an altered nominal instance (S2.1.4).
        contract = elmt_clone_type_for_mutation(result.get().element, context->pool, true);
        if (!contract) return runtime_error_item(ERR_OUT_OF_MEMORY,
            "present_content: could not allocate the presentation shape", nullptr);
        contract->nominal = nullptr;
        contract->is_nominal = false;
        contract->has_named_shape = false;
        contract->struct_name = nullptr;
        contract->type_index = -1;
        contract->content_list = nullptr;
    }
    for (int64_t at = 0; at < content.get().array->length; at++) {
        Item child = content.get().array->items[at];
        cow_capture_value(child);
        list_push_spread((List*)result.get().element, child);
    }
    // A new content sequence must still satisfy a declared element pattern;
    // nominal identity alone does not prove the replacement's content.
    if (contract->content_list) {
        if (!context || !context->validator) return ItemError;
        context->validator->set_fast_mode(true);
        ValidationResult* verdict = validate_against_element_type(
            context->validator, result.get().to_const(), contract);
        context->validator->set_fast_mode(false);
        if (!verdict || !verdict->valid) return runtime_error_item(ERR_TYPE_MISMATCH,
            "with_content: replacement violates the element content contract", nullptr);
    }
    if (contract->nominal && !lambda_type_matches(result.get(), (Type*)contract))
        return runtime_error_item(ERR_TYPE_MISMATCH,
            "with_content: replacement violates the element constraint", nullptr);
    return result.get();
}

Item lambda_element_with_content(Item element, Item children) {
    return element_with_replacement_content(element, children, false);
}

Item lambda_element_present_content(Item element, Item children) {
    return element_with_replacement_content(element, children, true);
}

static Item cow_clone_one_level(Item source) {
    switch (get_type_id(source)) {
    case LMD_TYPE_ARRAY: return cow_clone_array_one_level(source.array);
    case LMD_TYPE_ARRAY_NUM: return clone_mutable_array_num(source.array_num, NULL);
    case LMD_TYPE_MAP:
    case LMD_TYPE_ELEMENT: return cow_clone_map_like_one_level(source);
    default: return source;
    }
}

Item slot_image(Item value) {
    // S2.5.6: a single-value slot of a persistent container -- a map field, an
    // attribute, an object field -- holds no list; the list is stored as the
    // array it is. The image is a one-level copy, so the list itself, which may
    // still be bound and spread elsewhere, keeps its kind.
    if (!item_is_list(value)) return value;
    return seq_finish_kind(cow_clone_one_level(value), false);
}


Item cow_prepare_write(Item old) {
    Container* container = cow_item_container(old);
    if (!container) return old;
    // The MVP file has no mutable child storage; do not detach a truncated
    // base-sized copy or share an active native builder through COW.
    if (container_is_virtual_list(container)) return ItemError;
    if (!container->is_static && !container->is_immortal &&
            (container->cow_state & COW_STATE_SHARED) == 0) {
        if (cow_profile_enabled()) {
            CowProfileTypeCounters* counters = cow_profile_for(old);
            if (counters) counters->unique_mutations++;
        }
        return old;
    }

    Item replacement = get_type_id(old) == LMD_TYPE_VMAP
        ? vmap_clone_for_cow(old) : cow_clone_one_level(old);
    if (get_type_id(replacement) == LMD_TYPE_ERROR) return replacement;
    if (cow_profile_enabled()) {
        CowProfileTypeCounters* counters = cow_profile_for(old);
        if (counters) {
            counters->shared_copies++;
            uint64_t bytes = cow_one_level_copy_bytes(old);
            counters->copied_bytes += bytes;
        }
    }

    Container* replacement_container = cow_item_container(replacement);
    if (replacement_container) replacement_container->cow_state &= ~COW_STATE_SHARED;
    return replacement;
}

// S9.1.2/D6.3: the compiler proves this snapshot cannot escape its activation.
// Its GC-owned header is precisely rooted; compact int/bool payloads contain
// no roots and can live in the caller's fixed scratch span. Other shapes keep
// ordinary COW, including a share mark before the first write.
Item lambda_array_scalar_snapshot(Item value, void* scratch, int64_t scratch_bytes) {
    if (get_type_id(value) != LMD_TYPE_ARRAY_NUM || !value.array_num || !scratch)
        return cow_mark_shared(value);
    ArrayNum* source = value.array_num;
    ArrayNumElemType kind = source->get_elem_type();
    if (source->is_view || source->is_ndim || source->type || source->Map::data ||
            (kind != ELEM_INT && kind != ELEM_BOOL) || source->length < 0 ||
            (source->length && !source->data) ||
            source->length > scratch_bytes / ELEM_TYPE_SIZE[kind >> 4])
        return cow_mark_shared(value);
    RootFrame roots(1);
    Rooted<ArrayNum*> rooted_source(roots, source);
    ArrayNum* copy = (ArrayNum*)heap_calloc(sizeof(ArrayNum), LMD_TYPE_ARRAY_NUM);
    if (!copy) return ItemError;
    source = rooted_source.get();
    copy->type_id = LMD_TYPE_ARRAY_NUM;
    copy->set_elem_type(kind);
    copy->length = source->length;
    copy->capacity = source->length;
    copy->rep_cert = source->rep_cert;
    copy->data = scratch;
    if (source->length) memcpy(scratch, source->data,
        (size_t)source->length * ELEM_TYPE_SIZE[kind >> 4]);
    return {.array_num = copy};
}

Item cow_prepare_write_profiled(Item old) {
    uintptr_t caller = COW_PROFILE_CALLER();
    TypeId type_id = get_type_id(old);
    CowProfileTypeCounters* counters = cow_profile_for(old);
    uint64_t unique_before = counters ? counters->unique_mutations : 0;
    uint64_t copies_before = counters ? counters->shared_copies : 0;
    uint64_t bytes_before = counters ? counters->copied_bytes : 0;
    Item result = cow_prepare_write(old);
    if (counters) {
        cow_profile_note_site(COW_SITE_UNIQUE_WRITE, type_id, caller,
            counters->unique_mutations - unique_before);
        cow_profile_note_site(COW_SITE_SHARED_COPY, type_id, caller,
            counters->shared_copies - copies_before,
            counters->copied_bytes - bytes_before);
    }
    return result;
}

static ShapeEntry* map_find_shape_entry(TypeMap* tm, const char* key_cstr,
    size_t key_len, Target* ns = NULL);
Item cow_path_set(Item owner, Item path, Item value);
static MapContractRelation runtime_map_contract_relation_cached(
    const TypeMap* candidate, const TypeMap* expected);

static ShapeEntry* runtime_named_map_field(Type* expected, Item key) {
    // N? must admit the replacement against N's field before publishing it;
    // checking only the post-state can corrupt a caller-owned lane (D4.2.5).
    expected = lambda_type_nonnull_map_contract(expected);
    // The open `map` annotation is the plain TYPE_MAP singleton, not a TypeMap:
    // it declares no fields, and reading it as one walked past the struct
    // (`var m: map = {}; m["a"] = 1` segfaulted on the JIT).
    if (!expected || expected->type_id != LMD_TYPE_MAP || expected == &TYPE_MAP) return NULL;
    const char* chars = NULL;
    uint32_t length = 0;
    TypeId key_type = get_type_id(key);
    if (key_type == LMD_TYPE_STRING || key_type == LMD_TYPE_SYMBOL) {
        chars = key.get_chars();
        length = key.get_len();
    }
    if (!chars) return NULL;
    return map_find_shape_entry((TypeMap*)expected, chars, length,
        key_type == LMD_TYPE_SYMBOL ? symbol_lambda_namespace(key.get_safe_symbol()) : NULL);
}

// Resolve a declared map/array path before its write. This is deliberately
// contract-only: the caller separately proves the current root's physical
// layout, then validates the selected leaf before the raw COW walk publishes
// it (D4.2.5).
Type* lambda_map_path_contract_step(Type* current, Item key, bool* open_leaf) {
    *open_leaf = false;
    current = runtime_boundary_unwrap_type(current);
    if (!current) return NULL;
    Type* map_contract = lambda_type_nonnull_map_contract(current);
    if (map_contract) {
        ShapeEntry* field = runtime_named_map_field(map_contract, key);
        return field ? field->type : NULL;
    }
    LambdaArrayContractInfo array_info = {};
    int64_t array_index = 0;
    // an open array constrains the carrier, not its descendants. A valid
    // indexed write below it cannot invalidate the declared outer record;
    // the COW walker still checks the entire path before the leaf store
    // (D4.2.5, S7.1.3v2).
    if (current->type_id == LMD_TYPE_ANY) {
        // an `any` step is open the same way: nothing below it is declared
        *open_leaf = true;
        return &TYPE_ANY;
    }
    if (current == &TYPE_ARRAY && lambda_item_to_int64_exact(key, &array_index)) {
        *open_leaf = true;
        return &TYPE_ANY;
    }
    if (!lambda_array_contract_info(current, &array_info) ||
            !lambda_item_to_int64_exact(key, &array_index)) {
        return NULL;
    }
    return array_info.immediate_element;
}

static Type* runtime_map_path_leaf_contract(Type* root_contract, Item path) {
    if (get_type_id(path) != LMD_TYPE_ARRAY || !path.array || path.array->length <= 0) {
        return NULL;
    }
    Type* current = root_contract;
    for (int64_t index = 0; index < path.array->length && current; index++) {
        bool open_leaf = false;
        current = lambda_map_path_contract_step(current, item_at(path, index), &open_leaf);
        if (open_leaf) return current;
    }
    return current;
}

bool lambda_map_rep_proves_contract(Item value, TypeMap* expected) {
    if (get_type_id(value) != LMD_TYPE_MAP || !value.map || !expected) return false;
    TypeMap* candidate = (TypeMap*)value.map->type;
    if (!candidate || !typemap_ptr_is_plausible(candidate)) return false;
    MapContractRelation relation = runtime_map_contract_relation_cached(candidate,
        expected);
    // a compatible shape crosses once to publish the trusted descriptor;
    // returning early here would keep every later boundary on the cache path.
    return relation == MAP_CONTRACT_EXACT_TRUSTED ||
        (relation == MAP_CONTRACT_STORAGE_COMPATIBLE &&
         (!expected->is_trusted_contract || candidate->nominal != expected->nominal));
}

// A raw COW relink may retain a proof only when the replacement already has
// the same representation. This never turns an open write into a contract.
bool lambda_value_rep_proves_contract(Item value, Type* contract) {
    if (!contract) return false;
    // an open leaf carries no representation to prove (T27-4)
    if (contract->type_id == LMD_TYPE_ANY) return get_type_id(value) != LMD_TYPE_ERROR;
    // a builtin scalar contract is proven by the value's own tag (T27-4)
    Type* bare = runtime_boundary_unwrap_type(contract);
    if ((bare == &TYPE_INT || bare == &TYPE_BOOL || bare == &TYPE_FLOAT) &&
            get_type_id(value) == bare->type_id) {
        return true;
    }
    if (get_type_id(value) == LMD_TYPE_NULL) return lambda_type_accepts_null(contract);
    LambdaArrayContractInfo array_info = {};
    if (lambda_array_contract_info(contract, &array_info)) {
        return lambda_array_rep_proves(value, contract, true);
    }
    if (lambda_type_nonnull_map_contract(contract)) {
        return lambda_map_rep_proves_contract(value,
            (TypeMap*)runtime_boundary_nonnull_map_arm(contract));
    }
    LaneStorageDesc lane = lambda_lane_storage_desc_for(contract);
    return lane.base_contract && lane.base_contract->kind == TYPE_KIND_SIMPLE &&
        lane.value_domain == get_type_id(value) && lambda_type_matches(value, contract);
}

static Item cow_path_set_impl(Item owner, Item path, int64_t fixed_count,
    const Item* fixed_keys, Item value, bool publish_in_place);

// `path` is the dynamic descriptor; a NULL path writes through `fixed_count`
// fixed keys (cow_path_set_impl's two ABI shapes).
static Item runtime_map_path_write_proven(Item owner, Item path, int64_t fixed_count,
        const Item* fixed_keys, Item value, Type* leaf_contract, const char* boundary,
        bool inplace) {
    // Admit only the incoming leaf. All other fields retain the root's
    // established contract; COW relinks preserve its layouts (D4.2.5).
    if (lambda_value_rep_proves_contract(value, leaf_contract)) {
        return cow_path_set_impl(owner, path, fixed_count, fixed_keys, value, inplace);
    }
    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_path(roots, path);
    Rooted<Item> rooted_value(roots, value);
    // the leaf check may allocate; keep the caller's fixed keys alive across it
    RootSpan key_roots((size_t)fixed_count);
    Item local_keys[LAMBDA_PATH_KEYS_MAX];
    Item* keys = key_roots.valid() ? key_roots.items() : local_keys;
    for (int64_t i = 0; i < fixed_count; i++) keys[i] = fixed_keys[i];
    rooted_value.set(lambda_type_check(rooted_value.get(), leaf_contract, boundary));
    if (get_type_id(rooted_value.get()) == LMD_TYPE_ERROR) return rooted_value.get();
    return cow_path_set_impl(rooted_owner.get(), rooted_path.get(), fixed_count, keys,
        rooted_value.get(), inplace);
}

// D3.4.3: runtime-grown plain maps share their types through one transition
// tree per heap generation of a context. It is a capsule extension rather than
// an EvalContext slot, so the context layout that separately built modules read
// is unchanged.
// Every runtime-grown map shares this one tree, so its budget sits far above an
// Input's 1,024 map types; past it a map keeps a private type (D3.4.3).
static const int RUNTIME_SHAPE_GRAPH_BUDGET = 65536;

static void runtime_shape_tree_destroy(void* capsule) {
    // D5.2.5: the Input's arena holds every tree node, so it goes as a whole.
    // Destroying the tree's own pool runs the Input's registered cleanup
    // (input_pool_cleanup), which releases the document resources once.
    mem_pool_destroy(((Input*)capsule)->pool);
}

static const ContextCapsuleOps runtime_shape_tree_ops = {
    "runtime_shape_tree", CONTEXT_CAPSULE_LIFETIME_REALM, 0, NULL, NULL,
    runtime_shape_tree_destroy
};

void runtime_shape_tree_release(EvalContext* owner) {
    // LR03-43: the tree's edges and entries carry NameIds of the runtime name
    // pool, and every map on a tree node lives on the heap, so the tree ends
    // with that heap generation. Kept across runtime_reset_heap, the next
    // pool's recycled ids matched stale edges: a batch script's group-by
    // `region` followed the previous script's `r` edge.
    context_capsule_drop(owner, CONTEXT_CAPSULE_RUNTIME_SHAPE_TREE);
}

Input* runtime_shape_tree(void) {
    if (!context) return NULL;
    // core shape storage uses an indexed owner, independent of optional JS/host registrations.
    Input* tree = (Input*)context_capsule(context, CONTEXT_CAPSULE_RUNTIME_SHAPE_TREE);
    if (tree) return tree;
    // The tree owns a pool of its own, as InputManager's global_pool does, so
    // its teardown is the capsule's alone: in context->pool (the heap's pool) a
    // heap reset ran the Input's pool cleanup and freed its struct while the
    // capsule still pointed at it.
    Pool* tree_pool = mem_pool_create(NULL, MEM_ROLE_INPUT, "runtime.shape_tree.pool");
    if (!tree_pool) return NULL;
    tree = Input::create(tree_pool, nullptr, nullptr);
    if (!tree || !tree->arena || !tree->type_list ||
            !context_capsule_install(context, CONTEXT_CAPSULE_RUNTIME_SHAPE_TREE, tree,
                &runtime_shape_tree_ops)) {
        mem_pool_destroy(tree_pool);
        return NULL;
    }
    tree->shape_graph_budget = RUNTIME_SHAPE_GRAPH_BUDGET;
    // D3.4.3: maps grow from literal, contract, nominal, parsed and private
    // types too, through edges this tree keeps in its own table
    tree->keeps_external_edges = true;
    return tree;
}

// Impl_Map_Transition_Coverage P3: the runtime tree's root for elements of one
// tag, so runtime-built elements (group-by groups, join tuples) start on a
// shared node; NULL keeps the caller on a private type.
TypeElmt* runtime_shape_tree_element_root(const char* tag, size_t length, Target* ns) {
    Input* tree = runtime_shape_tree();
    if (!tree || !tree->name_pool || !tag) return NULL;
    String* name = name_pool_create_len(tree->name_pool, tag, length);
    return name ? elmt_tree_root(tree, name, ns) : NULL;
}

static bool container_uses_ui_arena(const Container* container) {
    return container && !container->is_heap && container->type_id == LMD_TYPE_ELEMENT &&
        context && context->ui_mode && context->arena;
}

static Input* shape_tree_for_container(Container* container) {
    if (container_uses_ui_arena(container) && arena_owns(context->arena, container)) {
        // a document may outlive a shared loader's heap generation.
        Input* input = ui_result_input(context->arena, false);
        if (input) input->keeps_external_edges = true;
        return input;
    }
    return runtime_shape_tree();
}

// D3.4.3: an add follows (or mints) an edge of the runtime or document tree.
// an empty plain map starts at the root; a node of the tree
// follows its own edges; any other type -- a literal's, a contract's, a
// nominal type's, a parsed document's or a private type -- is an external
// parent, which the tree grows from without writing it. Maps built from the
// same start by the same adds then share one type, and a path of n fields
// holds n entries; copying the whole shape into the pool per add cost O(n²)
// entries that were never reclaimed (LR03-38). Data grows by doubling. A type
// the tree declines -- fan-out, budget, JS shape metadata, spread slots --
// keeps the private path.
static bool map_extend_via_shape_tree(Item map_item, Item key, Item value) {
    TypeId container_type = get_type_id(map_item);
    TypeId key_type = get_type_id(key);
    if ((container_type != LMD_TYPE_MAP && container_type != LMD_TYPE_ELEMENT &&
            container_type != LMD_TYPE_ARRAY && container_type != LMD_TYPE_ARRAY_NUM) ||
            (key_type != LMD_TYPE_STRING && key_type != LMD_TYPE_SYMBOL)) {
        return false;
    }
    // S8.2.2v4: a Lambda symbol without a namespace is the global STRING name
    // of its characters, so `m['k'] = v` and every spread key share the edges
    // `m["k"] = v` takes. A qualified symbol keeps the private path until keys
    // carry their namespace (LR03-40); a JS Symbol never reaches a plain
    // Lambda map's growth path.
    String* key_string = NULL;
    Symbol* key_symbol = NULL;
    if (key_type == LMD_TYPE_STRING) {
        key_string = key.get_safe_string();
        if (!key_string) return false;
    } else {
        key_symbol = key.get_safe_symbol();
        if (!key_symbol || !symbol_is_lambda_name(key_symbol) ||
                symbol_lambda_namespace(key_symbol)) return false;
    }
    TypeId value_type = get_type_id(value);
    bool is_element = container_type == LMD_TYPE_ELEMENT;
    // D3.1.1: an element shares Map's attribute face (type, data, data_cap)
    Map* map = map_item.map;
    if (!map || value_type == LMD_TYPE_ERROR) return false;
    // a generator's prototype uses the ordinary attribute face. Share its layout, never its data
    // or suspended activation, so each invocation need not leave a private shape in the pool (D3.4.3).
    if (!is_element && container_type != LMD_TYPE_ARRAY_NUM && map->map_kind != MAP_KIND_PLAIN &&
            map->map_kind != MAP_KIND_ORDERED && map->map_kind != MAP_KIND_GENERATOR) return false;
    bool ui_mode = is_element && context && context->ui_mode && context->arena;
    bool ui_element = ui_mode && !map->is_heap && arena_owns(context->arena, map);
    if (ui_mode && !ui_element) return false;
    TypeMap* old_type = (TypeMap*)map->type;
    Input* tree = shape_tree_for_container((Container*)map);
    // a tree node takes its kind from its parent, so a container whose type is
    // of the other kind keeps the private path
    // both array carriers use a TypeMap attribute face; ArrayNum's map_kind selects its numeric lane.
    TypeId shape_kind = container_type == LMD_TYPE_ARRAY || container_type == LMD_TYPE_ARRAY_NUM
        ? LMD_TYPE_MAP : container_type;
    if (!old_type || !tree || old_type->type_id != shape_kind) return false;
    // `{}`, a fresh map and a computed-key literal all start at the root, so
    // they share one path; every other type is the parent itself
    bool empty_plain = !is_element && old_type->length == 0 && !old_type->shape &&
        !old_type->nominal && !old_type->is_trusted_contract && !old_type->has_spread;
    TypeMap* parent = empty_plain ? NULL : old_type;
    ShapeEntry* entry = NULL;
    TypeMap* target = key_string
        ? type_tree_add_map_field(tree, parent, key_string, value_type, &entry)
        : type_tree_add_map_field_chars(tree, parent, key_symbol->chars,
            key_symbol->len, value_type, &entry);
    if (!target || !entry) return false;

    int64_t old_size = empty_plain ? 0 : old_type->byte_size;
    int64_t needed = target->byte_size;
    RootFrame roots(2);
    Rooted<Map*> rooted_map(roots, map);
    Rooted<Item> rooted_value(roots, value);
    if (ui_element) {
        Item held = rooted_value.get();
        if (!ui_prepare_element_field(&held)) return false;
        rooted_value.set(held);
    }
    if (!map->data || map->data_cap < needed) {
        int64_t capacity = map->data_cap > 0 ? (int64_t)map->data_cap : 32;
        while (capacity < needed) capacity *= 2;
        if (capacity > INT_MAX) return false;
        void* new_data = ui_element ? arena_calloc(context->arena, (size_t)capacity)
                                    : heap_data_calloc((size_t)capacity);
        if (!new_data) return false;
        map = rooted_map.get();
        if (map->data && old_size > 0) memcpy(new_data, map->data, (size_t)old_size);
        map->data = new_data;
        map->data_cap = (int)capacity;
        if (ui_element) map->is_data_migrated = 0;
    }
    map = rooted_map.get();
    map_field_store((char*)map->data + entry->byte_offset, rooted_value.get(), value_type);
    map->type = target;
    return true;
}

static bool map_extend_open_shape(Item map_item, Item key, Item value) {
    // roots do not rebase scalar borrows when growth compacts packed data (D6.2.2, D6.3.3).
    uint64_t value_home;
    value = lambda_item_adopt_scalar_home(value, &value_home);
    if (map_extend_via_shape_tree(map_item, key, value)) return true;
    // S2.1.4 part 3: a nominal instance is OPEN — it may hold fields its type
    // does not declare. Element-shaped values are admitted too: since D3.1.1
    // every container shares Map's attribute face at the same offsets, so the
    // upcast below is valid and only the attribute face is touched (the content
    // items are left alone).
    TypeId extend_tid = get_type_id(map_item);
    if (!lambda_type_id_has_attr_face(extend_tid) && extend_tid != LMD_TYPE_ARRAY &&
            extend_tid != LMD_TYPE_ARRAY_NUM) return false;
    Map* map = map_item.map;
    if (!map || !map->type || !context || !context->pool) return false;
    const char* key_chars = NULL;
    uint32_t key_length = 0;
    TypeId key_type = get_type_id(key);
    if (key_type == LMD_TYPE_STRING) {
        String* key_string = key.get_safe_string();
        key_chars = key_string ? key_string->chars : NULL;
        key_length = key_string ? key_string->len : 0;
    } else if (key_type == LMD_TYPE_SYMBOL) {
        Symbol* key_symbol = key.get_safe_symbol();
        key_chars = key_symbol ? key_symbol->chars : NULL;
        key_length = key_symbol ? key_symbol->len : 0;
    }
    if (!key_chars) return false;

    TypeMap* old_type = (TypeMap*)map->type;
    if (!map->data && old_type->byte_size > 0) return false;
    int old_count = 0;
    int64_t new_size = old_type->byte_size;
    FOR_EACH_MAP_FIELD(old_type, entry) {
        old_count++;
    }
    TypeId value_type = get_type_id(value);
    new_size += type_info[value_type].byte_size;
    shape_tree_stats_note_private_copy(old_count);

    RootFrame roots(2);
    Rooted<Map*> rooted_map(roots, map);
    Rooted<Item> rooted_value(roots, value);
    bool is_element = extend_tid == LMD_TYPE_ELEMENT;
    bool arena_element = container_uses_ui_arena(map);
    if (arena_element) {
        Item held = rooted_value.get();
        if (!ui_prepare_element_field(&held)) return false;
        rooted_value.set(held);
    }
    TypeMap* new_type = (TypeMap*)alloc_type(context->pool,
        is_element ? LMD_TYPE_ELEMENT : LMD_TYPE_MAP,
        is_element ? sizeof(TypeElmt) : sizeof(TypeMap));
    if (!new_type) return false;
    if (is_element) {
        TypeElmt* old_element = (TypeElmt*)old_type;
        TypeElmt* new_element = (TypeElmt*)new_type;
        // a plain map type on an element container has no element fields
        if (typemap_has_element_layout(old_type)) {
            new_element->name = old_element->name;
            new_element->name_id = old_element->name_id;
            new_element->content_list = old_element->content_list;
            new_element->ns = old_element->ns;
        }
    }
    // ui elements live in an arena; their dynamic attribute buffers must have
    // the same owner because the collector cannot trace pointers from that arena.
    void* new_data = arena_element
        ? arena_calloc(context->arena, new_size > 0 ? (size_t)new_size : 1)
        : heap_data_calloc(new_size > 0 ? (size_t)new_size : 1);
    if (!new_data) return false;
    map = rooted_map.get();
    old_type = (TypeMap*)map->type;

    ShapeEntry* first = NULL;
    ShapeEntry* last = NULL;
    int64_t offset = old_type->byte_size;
    FOR_EACH_MAP_FIELD(old_type, old) {
        ShapeEntry* entry = (ShapeEntry*)pool_calloc(context->pool, sizeof(ShapeEntry));
        if (!entry) return false;
        *entry = *old;
        entry->chain_next = NULL;
        entry->chain_index = 0;  // a private chain holds no tree positions (D3.4.3)
        if (old->byte_offset >= 0) {
            // adding an open field must not move a verified declared prefix.
            entry->byte_offset = old->byte_offset;
            int size = shape_entry_storage_size(old);
            memcpy((char*)new_data + old->byte_offset, (char*)map->data + old->byte_offset,
                (size_t)size);
        } else {
            entry->byte_offset = -1;
        }
        if (last) last->chain_next = entry;
        else first = entry;
        last = entry;
    }

    ShapeEntry* added = (ShapeEntry*)pool_calloc(context->pool,
        sizeof(ShapeEntry) + sizeof(StrView));
    if (!added) return false;
    StrView* name = (StrView*)((char*)added + sizeof(ShapeEntry));
    char* name_copy = (char*)pool_calloc(context->pool, (size_t)key_length + 1);
    if (!name_copy) return false;
    memcpy(name_copy, key_chars, key_length);
    name->str = name_copy;
    name->length = key_length;
    added->name = name;
    added->ns = key_type == LMD_TYPE_SYMBOL ? symbol_lambda_namespace(key.get_safe_symbol()) : NULL;
    String* key_ref = key_type == LMD_TYPE_STRING ? key.get_string() : NULL;
    const NameMeta* key_meta = key_ref ? property_key_meta(key_ref) : NULL;
    // pooled keys already carry the canonical hash and identity; read the metadata once.
    added->name_hash = key_meta && key_meta->hash ? key_meta->hash : typemap_name_hash(name->str, (int)name->length);
    added->name_id = key_meta ? key_meta->name_id : NAME_ID_NONE;
    added->key_kind = key_meta ? key_meta->key_kind : NAME_KEY_STRING;
    shape_entry_set_type(added, type_info[value_type].type);
    added->byte_offset = offset;
    map_field_store((char*)new_data + offset, rooted_value.get(), value_type);
    if (last) last->chain_next = added;
    else first = added;

    new_type->shape = first;
    new_type->last = added;
    new_type->length = old_count + 1;
    new_type->byte_size = new_size;
    // execution-owned shapes are reached through their container, never the
    // cached compiler type list or its concurrent satellite readers (D8.3.5).
    new_type->type_index = -1;
    // the copied chain above carries old_type's entries verbatim, spread slots included
    new_type->has_spread = old_type->has_spread;
    new_type->has_named_shape = old_type->has_named_shape;
    // the extended descriptor retains nominal identity and the unchanged
    // verified declared prefix (D4.2.5, S2.1.4).
    new_type->is_trusted_contract = false;
    new_type->nominal = old_type->nominal;
    new_type->is_nominal = old_type->is_nominal;
    new_type->verified_contract = typemap_preserved_contract(new_type, old_type);
    new_type->struct_name = old_type->struct_name;
    new_type->is_private_clone = true;
    typemap_hash_build(new_type, context->pool);

    // The candidate is private. Publishing the new shape/data pair together
    // makes the additional open field immediately match its physical slot.
    map = rooted_map.get();
    map->type = new_type;
    map->data = new_data;
    map->data_cap = (int)new_size;
    if (arena_element) map->is_data_migrated = 0;
    return true;
}

static inline __attribute__((always_inline)) Item map_set_impl(Item map_item, Item key, Item value,
    const TypeMap* expected_shape, ShapeEntry* resolved_field);

static Item lambda_map_set_checked_impl(Item owner, Item key, Item value, Type* expected,
        const char* boundary, bool publish_in_place) {
    // The open `map` annotation admits every map, so a write needs no field or
    // post-state check and therefore no cloned transaction: it is the untyped
    // COW write. The transactional path cloned the whole map per store, which
    // made a counting loop over a `var m: map` quadratic.
    Type* contract = runtime_boundary_unwrap_type(expected);
    if (contract == &TYPE_MAP) {
        TypeId owner_type = get_type_id(owner);
        if (owner_type == LMD_TYPE_MAP || owner_type == LMD_TYPE_VMAP) {
            return map_set_cow(owner, key, value);
        }
    }
    // A declared field write preserves every other field's established proof;
    // admit only the replacement, including T[] fields (D4.2.5/D4.3.3).
    ShapeEntry* field = runtime_named_map_field(contract, key);
    TypeMap* shape = field ? (TypeMap*)runtime_boundary_nonnull_map_arm(contract) : NULL;
    if (field && lambda_map_rep_proves_contract(owner, shape)) {
        RootFrame roots(3);
        Rooted<Item> rooted_owner(roots, owner);
        Rooted<Item> rooted_key(roots, key);
        Rooted<Item> rooted_value(roots, value);
        if (!lambda_value_rep_proves_contract(rooted_value.get(), field->type)) {
            rooted_value.set(lambda_type_check(rooted_value.get(), field->type, boundary));
            if (get_type_id(rooted_value.get()) == LMD_TYPE_ERROR) return rooted_value.get();
        }
        if (!publish_in_place) rooted_owner.set(cow_prepare_write(rooted_owner.get()));
        if (get_type_id(rooted_owner.get()) == LMD_TYPE_ERROR) return rooted_owner.get();
        // After detachment the writer rechecks exact layout identity before
        // reusing this field. Structural conformance alone is insufficient.
        Item status = map_set_impl(rooted_owner.get(), rooted_key.get(), rooted_value.get(), shape, field);
        return get_type_id(status) == LMD_TYPE_ERROR ? status : rooted_owner.get();
    }
    // Typed map writes are transactional at the root boundary. Clone first,
    // then validate/store on the private candidate; a failed field check or
    // post-state check therefore cannot corrupt the original map or a COW
    // snapshot that still observes it.
    Item checked_value = field ? lambda_type_check(value, field->type, boundary) : value;
    if (get_type_id(checked_value) == LMD_TYPE_ERROR) return checked_value;

    // A var parameter arrives after the caller has detached its writable root.
    // Check the pre-state before a direct store: known members are already
    // checked above and open members preserve map conformance, so this keeps
    // the in/out write transactional without hiding the replacement in the
    // callee's local binding.
    if (publish_in_place && !lambda_type_matches(owner, contract)) {
        return lambda_type_error(owner, contract, boundary);
    }

    RootFrame roots(4);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_key(roots, key);
    Rooted<Item> rooted_value(roots, checked_value);
    // Whether the pre-image had another observer, sampled BEFORE the clone marks
    // anything. A unique pre-image is dead the moment the caller publishes the
    // candidate, so the marks its clone leaves on the shared children are an
    // artifact of this transaction -- see cow_unmark_shape_children.
    Container* owner_container = cow_item_container(rooted_owner.get());
    bool owner_was_unique = owner_container &&
        (owner_container->cow_state & COW_STATE_SHARED) == 0;
    Rooted<Item> rooted_candidate(roots, publish_in_place ? rooted_owner.get() :
        cow_clone_one_level(rooted_owner.get()));
    if (get_type_id(rooted_candidate.get()) == LMD_TYPE_ERROR) return rooted_candidate.get();
    if (!publish_in_place && rooted_candidate.get().item == rooted_owner.get().item) {
        // Only VMap currently falls through the generic clone helper. Its
        // separate COW implementation is already private-by-construction.
        rooted_candidate.set(vmap_clone_for_cow(rooted_owner.get()));
        if (get_type_id(rooted_candidate.get()) == LMD_TYPE_ERROR) return rooted_candidate.get();
    }
    // An undeclared key the map already holds is an open member written before:
    // update it in place. Extending the shape again stored a duplicate entry per
    // write (S2.1.4 open instances), as the COW path writer below already avoids.
    TypeId candidate_type = get_type_id(rooted_candidate.get());
    bool open_member_present = !field &&
        (candidate_type == LMD_TYPE_MAP || candidate_type == LMD_TYPE_ELEMENT) &&
        runtime_named_map_field((Type*)lambda_attr_shape(candidate_type,
            rooted_candidate.get().map), rooted_key.get());
    if (field || open_member_present) {
        Item set_result = fn_map_set(rooted_candidate.get(), rooted_key.get(), rooted_value.get());
        if (get_type_id(set_result) == LMD_TYPE_ERROR) return set_result;
    } else if (!map_extend_open_shape(rooted_candidate.get(), rooted_key.get(),
                   rooted_value.get())) {
        return lambda_type_error(rooted_value.get(), contract, boundary);
    }
    if (!lambda_type_matches(rooted_candidate.get(), contract)) {
        ValidationResult* validation = NULL;
        (void)runtime_validate_value_against_type(rooted_candidate.get(), contract, &validation);
        return lambda_type_error_with_validation(rooted_candidate.get(), contract, boundary, validation);
    }
    // The candidate is about to replace a pre-image nothing else could observe,
    // so hand it back owning its children outright rather than carrying the
    // clone's transactional marks forward.
    if (!publish_in_place && owner_was_unique &&
            get_type_id(rooted_candidate.get()) == LMD_TYPE_MAP) {
        Map* candidate_map = rooted_candidate.get().map;
        if (candidate_map) {
            cow_unmark_shape_children((TypeMap*)candidate_map->type, candidate_map->data);
        }
    }
    return rooted_candidate.get();
}

Item lambda_map_set_checked(Item owner, Item key, Item value, Type* expected,
        const char* boundary) {
    return lambda_map_set_checked_impl(owner, key, value, expected, boundary, false);
}

Item lambda_map_set_checked_inplace(Item owner, Item key, Item value, Type* expected,
        const char* boundary) {
    return lambda_map_set_checked_impl(owner, key, value, expected, boundary, true);
}

// The contract-generic body of the nested checked setters. `contract` is the
// unwrapped root contract: a record, or an array whose path steps through a
// record (`bag[0].size = v` on `Box[]`, LR12-13). Every step resolves through
// lambda_map_path_contract_step, which walks both kinds (D4.2.5).
static Item runtime_container_path_set_checked(Item owner, Item path, Item value,
        Type* contract, const char* boundary) {
    // Nested annotated writes validate the proposed root, not merely the final
    // slot. Start from a detached top-level container so a failed post-state
    // check cannot mutate the old root or a snapshot that still observes it.
    Type* leaf_contract = runtime_map_path_leaf_contract(contract, path);
    // a certified array root proves its element layouts as a record does its
    // fields, so either kind takes the leaf-only admission (D4.2.5)
    if (leaf_contract && lambda_value_rep_proves_contract(owner, contract)) {
        return runtime_map_path_write_proven(owner, path, 0, NULL, value,
            leaf_contract, boundary, false);
    }
    RootFrame roots(4);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_path(roots, path);
    Rooted<Item> rooted_value(roots, value);
    Rooted<Item> rooted_candidate(roots, cow_clone_one_level(rooted_owner.get()));
    if (get_type_id(rooted_candidate.get()) == LMD_TYPE_ERROR ||
            rooted_candidate.get().item == rooted_owner.get().item) {
        return lambda_type_error(rooted_owner.get(), contract, boundary);
    }
    Item write_result = cow_path_set(rooted_candidate.get(), rooted_path.get(),
        rooted_value.get());
    if (get_type_id(write_result) == LMD_TYPE_ERROR) return write_result;
    Item converted_root = lambda_type_check(rooted_candidate.get(), contract, boundary);
    if (get_type_id(converted_root) == LMD_TYPE_ERROR) return converted_root;
    return converted_root;
}

// NM-O8, typed arm. A `var`/plain-`pn` parameter root writes through to the
// caller, so it cannot be validated by swapping in a detached candidate -- the
// caller would never see the swap. Check the pre-state conforms (the same
// contract lambda_map_set_checked_inplace relies on for the flat store), write
// in place, then re-check the post-state.
static Item runtime_container_path_set_checked_inplace(Item owner, Item path,
        Item value, Type* contract, const char* boundary) {
    RootFrame roots(6);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_path(roots, path);
    Rooted<Item> rooted_value(roots, value);
    Type* leaf_contract = runtime_map_path_leaf_contract(contract, rooted_path.get());
    if (leaf_contract &&
            lambda_value_rep_proves_contract(rooted_owner.get(), contract)) {
        return runtime_map_path_write_proven(rooted_owner.get(), rooted_path.get(),
            0, NULL, rooted_value.get(), leaf_contract, boundary, true);
    }
    if (!lambda_type_matches(rooted_owner.get(), contract)) {
        return lambda_type_error(rooted_owner.get(), contract, boundary);
    }
    // Validate and coerce on a detached candidate FIRST: a rejected nested
    // write must leave the caller's record untouched (writing 3.5 into an
    // `int` field in place and then failing the post-check left the lane
    // holding float bits -- proc_type_numeric_structural_admission read
    // `inf`), and the candidate's post-check is also where numeric structural
    // admission converts the stored value (3 -> 3.0 into a `float` field).
    Rooted<Item> rooted_candidate(roots, cow_clone_one_level(rooted_owner.get()));
    if (get_type_id(rooted_candidate.get()) == LMD_TYPE_ERROR ||
            rooted_candidate.get().item == rooted_owner.get().item) {
        return lambda_type_error(rooted_owner.get(), contract, boundary);
    }
    Item staged = cow_path_set(rooted_candidate.get(), rooted_path.get(),
        rooted_value.get());
    if (get_type_id(staged) == LMD_TYPE_ERROR) return staged;
    Rooted<Item> rooted_converted(roots,
        lambda_type_check(rooted_candidate.get(), contract, boundary));
    if (get_type_id(rooted_converted.get()) == LMD_TYPE_ERROR) return rooted_converted.get();
    // then land the COERCED leaf in the caller's own record through the same path
    Rooted<Item> rooted_leaf(roots, rooted_converted.get());
    for (int64_t i = 0; i < rooted_path.get().array->length; i++) {
        Item key = rooted_path.get().array->items[i];
        rooted_leaf.set(fn_index(rooted_leaf.get(), key));
        if (get_type_id(rooted_leaf.get()) == LMD_TYPE_ERROR) return rooted_leaf.get();
    }
    Item write_result = cow_path_set_inplace(rooted_owner.get(), rooted_path.get(),
        rooted_leaf.get());
    if (get_type_id(write_result) == LMD_TYPE_ERROR) return write_result;
    return rooted_owner.get();
}

Item lambda_map_path_set_checked(Item owner, Item path, Item value, Type* expected,
        const char* boundary) {
    Type* contract = runtime_boundary_unwrap_type(expected);
    if (!contract || (contract->type_id != LMD_TYPE_MAP &&
            !lambda_type_nonnull_map_contract(contract))) {
        return lambda_type_error(value, expected, boundary);
    }
    return runtime_container_path_set_checked(owner, path, value, contract, boundary);
}

Item lambda_map_path_set_checked_inplace(Item owner, Item path, Item value,
        Type* expected, const char* boundary) {
    Type* contract = runtime_boundary_unwrap_type(expected);
    if (!contract || (contract->type_id != LMD_TYPE_MAP &&
            !lambda_type_nonnull_map_contract(contract))) {
        return lambda_type_error(value, expected, boundary);
    }
    return runtime_container_path_set_checked_inplace(owner, path, value, contract,
        boundary);
}

// T27-4: the fixed-descriptor twin of the two checked path setters above. The
// compiler resolved `leaf_contract` from the declared root and the key kinds;
// bit 16+i of `shape` marks key i as an index, whose exactness is the one part
// of that resolution only the runtime can confirm. A proven root writes through
// one rooted walk with no path array and no per-store contract walk; everything
// else materializes the descriptor and takes the unchanged transactional path
// (D4.2.5). `keys` is a caller span of any length up to LAMBDA_PATH_KEYS_MAX:
// the cap used to be three keys, and a deeper typed store (`a.l0[i][j][k].f`)
// then built a heap path array on every write.
Item lambda_container_path_set_checked_keys(Item owner, Item value, const Item* keys,
        int64_t shape, Type* expected, Type* leaf_contract, const char* boundary) {
    int64_t count = shape & 0xff;
    bool inplace = (shape & 0x100) != 0;
    Type* contract = runtime_boundary_unwrap_type(expected);
    if (count < 1 || count > LAMBDA_PATH_KEYS_MAX) {
        return lambda_type_error(value, expected, boundary);
    }
    bool keys_match_leaf = leaf_contract &&
        contract && (contract->type_id == LMD_TYPE_MAP ||
            lambda_type_nonnull_map_contract(contract) ||
            lambda_array_contract_canonical(contract));
    for (int64_t i = 0; keys_match_leaf && i < count; i++) {
        int64_t ignored = 0;
        if ((shape >> (16 + i)) & 1) {
            keys_match_leaf = lambda_item_to_int64_exact(keys[i], &ignored);
        }
    }
    bool ndim_root = get_type_id(owner) == LMD_TYPE_ARRAY_NUM && owner.array_num->is_ndim;
    if (keys_match_leaf && !ndim_root && lambda_value_rep_proves_contract(owner, contract)) {
        return runtime_map_path_write_proven(owner, ItemNull, count, keys, value,
            leaf_contract, boundary, inplace);
    }
    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_value(roots, value);
    // array_plain may collect; root the caller's keys before building the path
    RootSpan key_roots((size_t)count);
    Item local_keys[LAMBDA_PATH_KEYS_MAX];
    Item* rooted_keys = key_roots.valid() ? key_roots.items() : local_keys;
    for (int64_t i = 0; i < count; i++) rooted_keys[i] = keys[i];
    Rooted<Item> rooted_path(roots, {.array = array_plain()});
    for (int64_t i = 0; i < count; i++) {
        array_push_verbatim(rooted_path.get().array, rooted_keys[i]);
    }
    if (lambda_array_contract_canonical(contract)) {
        return inplace
            ? lambda_array_path_set_checked_inplace(rooted_owner.get(), rooted_path.get(),
                rooted_value.get(), expected, boundary)
            : lambda_array_path_set_checked(rooted_owner.get(), rooted_path.get(),
                rooted_value.get(), expected, boundary);
    }
    return inplace
        ? lambda_map_path_set_checked_inplace(rooted_owner.get(), rooted_path.get(),
            rooted_value.get(), expected, boundary)
        : lambda_map_path_set_checked(rooted_owner.get(), rooted_path.get(),
            rooted_value.get(), expected, boundary);
}

Item lambda_map_path_set_checked_keys(Item owner, Item value, const Item* keys,
        int64_t shape, Type* expected, Type* leaf_contract) {
    // this shared path adapter also handles array roots; report the receiving
    // boundary rather than the adapter's historical map-only spelling.
    const char* boundary = !lambda_array_contract_canonical(expected) ? "typed nested map assignment" :
        get_type_id(owner) == LMD_TYPE_ARRAY_NUM && owner.array_num->is_ndim
            ? "typed multi-dimensional array assignment" : "typed nested array assignment";
    return lambda_container_path_set_checked_keys(owner, value, keys, shape, expected,
        leaf_contract, boundary);
}

static Type* runtime_array_contract_element(Type* expected) {
    Type* element = lambda_array_contract_element(expected);
    return runtime_contract_uses_binder(element) ? element : runtime_boundary_unwrap_type(element);
}

HASHMAP_DEFINE_PTRKEY_HASH(array_rep_contract, LambdaArrayRepCertCacheEntry, contract,
    hashmap_hash_pointer_fast_identity)

ArrayRepCert* lambda_array_rep_cert_resolve(Type* contract) {
    Pool* pool = eval_context_get_pool();
    if (!pool || !contract) return NULL;
    Heap* heap = context ? context->heap : NULL;
    if (!heap) return lambda_array_rep_cert_create(pool, contract);

    // every spelling stays resolved for this heap lifetime, including modules
    // with more contracts than the old bounded cache could retain
    if (!heap->array_rep_cert_by_contract)
        heap->array_rep_cert_by_contract = array_rep_contract_new(0);
    HashMap* contracts = heap->array_rep_cert_by_contract;
    if (!contracts) return lambda_array_rep_cert_create(pool, contract);
    LambdaArrayRepCertCacheEntry key = {contract, NULL};
    const LambdaArrayRepCertCacheEntry* existing =
        (const LambdaArrayRepCertCacheEntry*)hashmap_get(contracts, &key);
    if (existing) return existing->cert;
    ArrayRepCert* cert = NULL;
    size_t cursor = 0;
    void* item = NULL;
    while (hashmap_iter(contracts, &cursor, &item)) {
        const LambdaArrayRepCertCacheEntry* entry = (const LambdaArrayRepCertCacheEntry*)item;
        if (entry->cert && entry->contract &&
                lambda_array_contract_compatible(entry->contract, contract, true)) {
            cert = entry->cert;
            break;
        }
    }

    if (!cert) cert = lambda_array_rep_cert_create(pool, contract);
    if (!cert) return NULL;
    key.cert = cert;
    hashmap_set(contracts, &key);
    return cert;
}

static bool runtime_array_cert_proves_primitive_values(const ArrayRepCert* cert) {
    // a scalar carrier alone cannot prove a literal element value (D4.3.3)
    return cert && (cert->flags & ARRAY_REP_CERT_PRIMITIVE_VALUES);
}

// A packed primitive lane plus an owned exact-rank shape is an exact decoder
// for its matching nested array contract. Keep certificate installation in
// this shared runtime helper so compiler fast paths cannot publish a raw
// ArrayNum to later borrowed-write boundaries (D4.3.3, S9.2.2).
static bool runtime_array_admit_primitive_contract(Item value, Type* expected,
        Item* converted) {
    if (!lambda_array_contract_is_plain(expected)) return false;
    if (get_type_id(value) != LMD_TYPE_ARRAY_NUM || !value.array_num) return false;
    // T29-5: intern first -- a warm boundary hits the pointer cache -- and let
    // the certificate's resolved lane and rank decide, instead of re-deriving
    // them from the contract on every fill (nqueens2's per-call admissions)
    ArrayRepCert* cert = lambda_array_rep_cert_resolve(expected);
    if (!runtime_array_cert_proves_primitive_values(cert) ||
            !lambda_array_num_matches_cert(value, cert)) return false;
    lambda_array_install_rep_cert(value, cert);
    *converted = value;
    return true;
}

// The empty array reified straight into `expected`'s certified numeric lane.
// Returns false when the contract has no numeric lane (the caller admits the
// generic empty array through the full check); a lane that fails to certify
// leaves *admitted null.
static bool runtime_array_new_empty_numeric(Type* expected, Item* admitted,
        ArrayRepCert* known_cert = NULL) {
    *admitted = ItemNull;
    ArrayNumElemType element = ELEM_INT;
    if (known_cert && known_cert->rank == 1 && known_cert->has_array_num_lane) {
        element = known_cert->array_num_elem;
    } else {
        Type* element_type = runtime_array_contract_element(expected);
        if (!element_type || !lambda_array_num_elem_type_for_contract(element_type, &element))
            return false;
    }
    ArrayNum* reified = array_num_new(element, 0);
    Item reified_value = {.array_num = reified};
    if (reified && known_cert && lambda_array_num_matches_cert(reified_value, known_cert)) {
        lambda_array_install_rep_cert(reified_value, known_cert);
        *admitted = reified_value;
    } else if (reified) {
        runtime_array_admit_primitive_contract(reified_value, expected, admitted);
    }
    return true;
}

Item lambda_array_admit_numeric_contract(Item value, Type* expected,
        const char* boundary) {
    if (get_type_id(value) == LMD_TYPE_ERROR) return value;
    if (!lambda_array_contract_is_plain(expected))
        return lambda_type_check(value, expected, boundary);

    Item admitted = ItemNull;
    if (runtime_array_admit_primitive_contract(value, expected, &admitted)) {
        return admitted;
    }

    if (get_type_id(value) == LMD_TYPE_ARRAY && value.array &&
            value.array->length == 0 && !value.array->is_view &&
            runtime_array_new_empty_numeric(expected, &admitted)) {
        return admitted.item != ITEM_NULL ? admitted
            : lambda_type_error(value, expected, boundary);
    }

    return lambda_type_check(value, expected, boundary);
}

static bool runtime_try_primitive_fill_length(int64_t length, Item value,
        ArrayRepCert* cert, Item* result) {
    TypeId value_type = get_type_id(value);
    if (runtime_array_cert_proves_primitive_values(cert) && cert->rank == 1 &&
            !(cert->flags & ARRAY_REP_CERT_COUNTED) &&
            ((cert->array_num_elem == ELEM_INT && value_type == LMD_TYPE_INT) ||
             (cert->array_num_elem == ELEM_BOOL && value_type == LMD_TYPE_BOOL) ||
             (cert->array_num_elem == ELEM_FLOAT64 && value_type == LMD_TYPE_FLOAT) ||
             (cert->array_num_elem == ELEM_UINT64 && value_type == LMD_TYPE_UINT64))) {
        // metadata resolution cannot collect; the kernel copies scalar bits before
        // allocation and never reads the source again, so no argument roots are needed
        Item built = lambda_fill_primitive(length, value, cert->array_num_elem);
        if (get_type_id(built) != LMD_TYPE_ERROR) lambda_array_install_rep_cert(built, cert);
        *result = built;
        return true;
    }
    return false;
}

static bool runtime_try_primitive_fill_contract(Item count, Item value, Type* expected,
        ArrayRepCert** resolved, Item* result) {
    if (!lambda_array_contract_is_plain(expected)) { *resolved = NULL; return false; }
    int64_t length = -1;
    ArrayRepCert* cert = get_type_id(value) != LMD_TYPE_ERROR && !item_is_list(value) &&
            lambda_item_to_int64_exact(count, &length) && length >= 0
        ? lambda_array_rep_cert_resolve(expected) : NULL;
    *resolved = cert;
    return runtime_try_primitive_fill_length(length, value, cert, result);
}

bool lambda_try_fill_for_contract(Item count, Item value, Type* expected, Item* result) {
    ArrayRepCert* cert = NULL;
    return runtime_try_primitive_fill_contract(count, value, expected, &cert, result);
}

// A fresh fill can establish its destination certificate before returning;
// the existing admission owns empty, counted and incompatible carrier cases.
Item lambda_fill_for_contract(Item count, Item value, Type* expected, const char* boundary) {
    ArrayRepCert* cert = NULL;
    Item exact = ItemNull;
    if (runtime_try_primitive_fill_contract(count, value, expected, &cert, &exact)) return exact;
    RootSpan argument_roots(2);
    if (!argument_roots.valid()) return ItemError;
    Item* arguments = argument_roots.items();
    arguments[0] = count;
    arguments[1] = value;
    int64_t length = -1;
    if (cert && lambda_item_to_int64_exact(count, &length) && length == 0) {
        Item empty = ItemNull;
        if (runtime_array_new_empty_numeric(expected, &empty, cert) &&
                empty.item != ITEM_NULL) return empty;
    }
    Item filled = fn_fill(arguments[0], arguments[1]);
    // the matching carrier check and publication cannot allocate; only the
    // dynamic admission below needs a live result root
    if (runtime_array_cert_proves_primitive_values(cert) &&
            lambda_array_num_matches_cert(filled, cert)) {
        lambda_array_install_rep_cert(filled, cert);
        return filled;
    }
    RootFrame roots(1);
    Rooted<Item> built(roots, filled);
    return lambda_array_admit_numeric_contract(built.get(), expected, boundary);
}

Item lambda_fill_for_contract_int_lane_resolved(int64_t count, Item value,
        Type* expected, const char* boundary, ArrayRepCert* cert) {
    // the compiler proved a plain primitive T[] destination and an int lane;
    // poison, negative counts and metadata misses retain the full diagnostic path
    if (count >= 0 && count <= INT53_MAX) {
        Item exact = ItemNull;
        if (runtime_try_primitive_fill_length(count, value, cert, &exact)) return exact;
    }
    return lambda_fill_for_contract({.item = i2it(count)}, value, expected, boundary);
}



// A list written into a typed array splices its items there (S2.5.6), so
// each item -- not the list -- crosses the element contract. The admitted
// items stay a list, which the store then splices.
static Item runtime_admit_list_items(Item list, Type* element_type, const char* boundary) {
    RootFrame roots(2);
    Rooted<Item> rooted_list(roots, list);
    Rooted<Array*> rooted_admitted(roots, array_plain());
    if (!rooted_admitted.get()) return ItemError;
    int64_t count = fn_seq_count(list);
    for (int64_t j = 0; j < count; j++) {
        Item checked = lambda_type_check(item_at(rooted_list.get(), j), element_type, boundary);
        if (get_type_id(checked) == LMD_TYPE_ERROR) return checked;
        array_push_verbatim(rooted_admitted.get(), checked);
    }
    rooted_admitted.get()->is_spreadable = 1;
    return {.array = rooted_admitted.get()};
}

static Item lambda_array_set_checked_impl(Item owner, int64_t index, Item value, Type* expected,
        const char* boundary, bool publish_in_place, const LaneStorageDesc* lane_hint,
        Type* element_hint = NULL, bool uncounted_primitive = false) {
    if (cow_profile_enabled()) {
        g_cow_profile.array_checked_store_calls++;
        if (publish_in_place) g_cow_profile.array_checked_store_unique_inplace++;
    }
    ArrayNum* direct = get_type_id(owner) == LMD_TYPE_ARRAY_NUM ? owner.array_num : NULL;
    if (direct && direct->rep_cert && !direct->is_ndim && !direct->is_view &&
            !direct->is_static && !direct->is_immortal &&
            !(direct->cow_state & COW_STATE_SHARED) && index >= 0 && index < direct->length) {
        Type* leaf = direct->rep_cert->leaf_element;
        // a bounded scalar write preserves rank/count; refined leaves retain admission
        if ((leaf == &TYPE_INT || leaf == &TYPE_BOOL || leaf == &TYPE_FLOAT) &&
                get_type_id(value) == leaf->type_id &&
                (uncounted_primitive
                    ? lambda_array_rep_proves_uncounted_primitive(owner, element_hint)
                    : lambda_array_rep_proves(owner, expected, true))) {
            if (!publish_in_place) (void)cow_prepare_write(owner); // unique; diagnostic accounting only
            if (array_num_store_admitted(direct, index, value)) {
                if (cow_profile_enabled()) g_cow_profile.array_checked_store_direct++;
                return owner;
            }
        }
    }
    // An annotated array owns a clean element contract. Create the candidate
    // before touching the original so a bad dynamic value cannot trigger
    // ArrayNum-to-Array degradation or leak through a COW snapshot.
    Type* element_type = element_hint ? element_hint : runtime_array_contract_element(expected);
    if (!element_type) return lambda_type_error(value, expected, boundary);
    Item checked_value = item_is_list(value)
        ? runtime_admit_list_items(value, element_type, boundary)
        : lambda_value_rep_proves_contract(value, element_type) ? value
            : lambda_type_check(value, element_type, boundary);
    if (get_type_id(checked_value) == LMD_TYPE_ERROR) return checked_value;

    // A lane tag proves neither rank nor a named record's field layout. Admit
    // an erased source before the checked write; in-place pn stores cannot
    // replace their ABI-owned object and must already carry this proof.
    if (!lambda_array_rep_proves(owner, expected, true)) {
        if (publish_in_place) return lambda_type_error(owner, expected, boundary);
        Item admitted_owner = ItemNull;
        if (!runtime_type_admit_array(owner, expected, &admitted_owner)) {
            return lambda_type_error(owner, expected, boundary);
        }
        owner = admitted_owner;
    }

    LaneStorageDesc lane_desc = {};
    bool has_lane_contract = false;
    if (lane_hint) {
        lane_desc = *lane_hint;
        has_lane_contract = true;
    } else {
        has_lane_contract = lambda_type_array_lane_storage_desc(element_type, &lane_desc);
    }
    bool owner_representation_proven = has_lane_contract &&
        runtime_array_representation_matches_contract(owner, &lane_desc);
    if (publish_in_place && !owner_representation_proven &&
            !lambda_type_matches(owner, expected)) {
        return lambda_type_error(owner, expected, boundary);
    }

    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_value(roots, checked_value);
    Item candidate = publish_in_place ? rooted_owner.get() :
        cow_prepare_write(rooted_owner.get());
    Rooted<Item> rooted_candidate(roots, candidate);
    if (!publish_in_place && cow_profile_enabled() &&
            rooted_candidate.get().item != rooted_owner.get().item) {
        if (get_type_id(rooted_owner.get()) == LMD_TYPE_ARRAY_NUM) {
            g_cow_profile.array_checked_store_full_clone++;
        } else {
            g_cow_profile.array_checked_store_cow_detach++;
        }
        g_cow_profile.array_checked_store_bytes_copied +=
            cow_one_level_copy_bytes(rooted_owner.get());
    }
    TypeId candidate_type = get_type_id(rooted_candidate.get());
    if (candidate_type != LMD_TYPE_ARRAY && candidate_type != LMD_TYPE_ARRAY_NUM &&
            candidate_type != LMD_TYPE_ELEMENT) {
        return lambda_type_error(rooted_owner.get(), expected, boundary);
    }
    if (candidate_type == LMD_TYPE_ARRAY_NUM && array_native_lane_supported(&lane_desc) &&
            !runtime_array_representation_matches_contract(rooted_candidate.get(), &lane_desc)) {
        if (publish_in_place) {
            // The current pn-var ABI owns an ArrayNum pointer. Publishing an
            // Array replacement needs a separate ABI transition, so reject it.
            return runtime_error_itemf(ERR_TYPE_MISMATCH,
                "nullable native array write through pn var is not implemented");
        }
        Item rebuilt = ItemNull;
        if (cow_profile_enabled()) g_cow_profile.array_checked_store_rebuild++;
        if (!array_rebuild_native_lane(rooted_candidate.get(), &lane_desc, &rebuilt)) {
            return lambda_type_error(rooted_candidate.get(), expected, boundary);
        }
        rooted_candidate.set(rebuilt);
        candidate_type = LMD_TYPE_ARRAY;
    }
    // fn_array_set deliberately clears a proof for raw callers. Retain the
    // old exact certificate across this already-admitted write so hot typed
    // loops do not allocate a replacement proof per element (D4.3.3).
    ArrayRepCert* prior_cert = rooted_candidate.get().array->rep_cert;
    // COW preserves the admitted layout. A bounded scalar store cannot change
    // its rank, count or lane, so retain that certificate (D4.3.3).
    if (candidate_type == LMD_TYPE_ARRAY_NUM && owner_representation_proven &&
            prior_cert && prior_cert == rooted_owner.get().array->rep_cert &&
            !rooted_candidate.get().array_num->is_ndim &&
            !rooted_candidate.get().array_num->is_view &&
            !rooted_candidate.get().array_num->is_static &&
            index >= 0 && index < rooted_candidate.get().array_num->length &&
            array_num_store_admitted(rooted_candidate.get().array_num, index,
                rooted_value.get())) {
        if (cow_profile_enabled()) g_cow_profile.array_checked_store_direct++;
        return rooted_candidate.get();
    }
    Item set_result = fn_array_set(rooted_candidate.get().array, index, rooted_value.get());
    if (get_type_id(set_result) == LMD_TYPE_ERROR) return set_result;
    // The raw store can retain an exact proof for a boxed element replacement.
    // Reuse it here instead of validating every untouched element again.
    bool post_store_proven = lambda_array_rep_proves(rooted_candidate.get(), expected, true) ||
        (has_lane_contract &&
            runtime_array_representation_matches_contract(rooted_candidate.get(), &lane_desc));
    if (cow_profile_enabled() && post_store_proven) {
        g_cow_profile.array_checked_store_direct++;
    }
    if (!post_store_proven && !lambda_type_matches(rooted_candidate.get(), expected)) {
        ValidationResult* validation = NULL;
        (void)runtime_validate_value_against_type(rooted_candidate.get(), expected, &validation);
        // The validator inspected the rebuilt array. Reporting only the leaf
        // value hid that candidate context even though its path identifies the
        // failed index.
        return lambda_type_error_with_validation(rooted_candidate.get(), expected, boundary,
            validation);
    }
    ArrayRepCert* cert = prior_cert && prior_cert->array_contract &&
            (prior_cert->array_contract == lambda_array_contract_canonical(expected) ||
             lambda_array_contract_compatible(prior_cert->array_contract, expected, true))
        ? prior_cert : lambda_array_rep_cert_resolve(expected);
    if (!cert) return lambda_type_error(rooted_candidate.get(), expected, boundary);
    lambda_array_install_rep_cert(rooted_candidate.get(), cert);
    return rooted_candidate.get();
}


Item lambda_array_set_checked_preplanned(Item owner, Item key, Item value,
        Type* expected, Type* element, const LaneStorageDesc* lane,
        const char* boundary, bool inplace, bool uncounted_primitive) {
    if (get_type_id(key) == LMD_TYPE_ARRAY_NUM) {
        return inplace
            ? lambda_array_mask_assign_checked_inplace(owner, key, value, expected)
            : lambda_array_mask_assign_checked(owner, key, value, expected);
    }
    int64_t index = 0;
    if (!lambda_item_to_int64_exact(key, &index)) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "invalid typed array member write: key must be an exact integer");
    }
    return lambda_array_set_checked_impl(owner, index, value, expected, boundary,
        inplace, lane, element, uncounted_primitive);
}

Item lambda_array_set_checked_item(Item owner, Item key, Item value, Type* expected,
        const char* boundary) {
    return lambda_array_set_checked_preplanned(owner, key, value, expected,
        NULL, NULL, boundary, false);
}

Item lambda_array_set_checked_inplace(Item owner, int64_t index, Item value, Type* expected,
        const char* boundary) {
    return lambda_array_set_checked_impl(owner, index, value, expected, boundary, true, NULL);
}


static Item lambda_array_set_nd_checked_impl(Item owner, int ndim, int64_t* indices,
        Item value, Type* expected, const char* boundary, bool publish_in_place);

// A nested write must be checked against the declared root contract.  The
// generic COW path only knows Item tags, so `rows[0][1] = value` previously
// let an invalid leaf widen the inner carrier and silently falsify `T[][]`.
static Item lambda_array_path_set_checked_impl(Item owner, Item path, Item value,
        Type* expected, const char* boundary, bool publish_in_place) {
    if (get_type_id(path) != LMD_TYPE_ARRAY || !path.array ||
            path.array->length <= 0) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "typed nested array assignment requires a non-empty index path");
    }

    int64_t path_length = path.array->length;
    LambdaArrayContractInfo root_info = {};
    ArrayNum* root_array = get_type_id(owner) == LMD_TYPE_ARRAY_NUM
        ? owner.array_num : NULL;
    ArrayNumShape* root_shape = root_array && root_array->is_ndim
        ? (ArrayNumShape*)(uintptr_t)root_array->extra : NULL;
    if (root_shape && path_length <= LAMBDA_ARRAY_NUM_MAX_NDIM &&
            root_shape->ndim == path_length &&
            lambda_array_contract_info(expected, &root_info) &&
            root_info.rank == path_length) {
        int64_t indices[LAMBDA_ARRAY_NUM_MAX_NDIM];
        for (int64_t depth = 0; depth < path_length; depth++) {
            if (!lambda_item_to_int64_exact(item_at(path, depth), &indices[depth]) ||
                    indices[depth] < 0) {
                return lambda_type_error(owner, expected, boundary);
            }
        }
        // An owned N-D ArrayNum stores nested primitive arrays as one flat
        // leaf lane. Walking through item_at() would allocate row views and
        // then try to relink one into that scalar buffer; write the admitted
        // leaf at its full coordinate instead (D4.3.3, S7.1.3v2, S9.2.2).
        return lambda_array_set_nd_checked_impl(owner, (int)path_length, indices,
            value, expected, boundary, publish_in_place);
    }

    // A path that leaves the array spine for a record field has no
    // index-only walk below; the contract-generic setter resolves each step
    // and validates the rebuilt root (LR12-13, D4.2.5).
    for (int64_t depth = 0; depth < path_length; depth++) {
        int64_t ignored = 0;
        if (!lambda_item_to_int64_exact(item_at(path, depth), &ignored)) {
            Type* contract = runtime_boundary_unwrap_type(expected);
            return publish_in_place
                ? runtime_container_path_set_checked_inplace(owner, path, value,
                    contract, boundary)
                : runtime_container_path_set_checked(owner, path, value,
                    contract, boundary);
        }
    }

    RootFrame roots(6);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_path(roots, path);
    Rooted<Item> rooted_value(roots, value);
    Rooted<Item> rooted_admitted_root(roots, ItemNull);
    Rooted<Item> rooted_current(roots, ItemNull);
    Rooted<Item> rooted_checked_value(roots, ItemNull);

    rooted_admitted_root.set(lambda_type_check(rooted_owner.get(), expected, boundary));
    if (item_is_error(rooted_admitted_root.get())) return rooted_admitted_root.get();
    if (publish_in_place &&
            rooted_admitted_root.get().item != rooted_owner.get().item) {
        // A var root has no replacement channel at this boundary. Its caller
        // must already have admitted/detached the declared representation.
        return lambda_type_error(rooted_owner.get(), expected, boundary);
    }

    // Validate every coordinate and the final element before mutating or
    // relinking a child. This keeps a rejected nested write transactional.
    Item probe = rooted_admitted_root.get();
    Type* probe_contract = expected;
    for (int64_t depth = 0; depth < path_length; depth++) {
        LambdaArrayContractInfo info = {};
        int64_t index = 0;
        if (!lambda_array_contract_info(probe_contract, &info) ||
                !lambda_item_to_int64_exact(item_at(rooted_path.get(), depth), &index) ||
                index < 0) {
            return lambda_type_error(probe, probe_contract, boundary);
        }
        if (depth + 1 == path_length) {
            rooted_checked_value.set(lambda_type_check(rooted_value.get(),
                info.immediate_element, boundary));
            if (item_is_error(rooted_checked_value.get())) return rooted_checked_value.get();
            break;
        }
        Item child = item_at(probe, index);
        if (get_type_id(child) == LMD_TYPE_NULL ||
                !lambda_array_contract_canonical(info.immediate_element)) {
            return runtime_error_itemf(ERR_INDEX_OUT_OF_BOUNDS,
                "typed nested array assignment index is out of bounds");
        }
        probe = child;
        probe_contract = info.immediate_element;
    }

    Item candidate = publish_in_place ? rooted_admitted_root.get() :
        cow_prepare_write(rooted_admitted_root.get());
    if (item_is_error(candidate)) return candidate;
    rooted_current.set(candidate);
    Type* current_contract = expected;

    for (int64_t depth = 0; depth < path_length; depth++) {
        LambdaArrayContractInfo info = {};
        int64_t index = 0;
        if (!lambda_array_contract_info(current_contract, &info) ||
                !lambda_item_to_int64_exact(item_at(rooted_path.get(), depth), &index) ||
                index < 0) {
            return lambda_type_error(rooted_current.get(), current_contract, boundary);
        }
        if (depth + 1 == path_length) {
            Item write_result = lambda_array_set_checked_inplace(rooted_current.get(),
                index, rooted_checked_value.get(), current_contract, boundary);
            return item_is_error(write_result) ? write_result : candidate;
        }

        Item child = item_at(rooted_current.get(), index);
        Item admitted_child = lambda_type_check(child, info.immediate_element, boundary);
        if (item_is_error(admitted_child)) return admitted_child;
        Item private_child = cow_prepare_write(admitted_child);
        if (item_is_error(private_child)) return private_child;
        if (private_child.item != child.item) {
            Item link_result = fn_array_set(rooted_current.get().array, index, private_child);
            if (item_is_error(link_result)) return link_result;
        }
        rooted_current.set(private_child);
        current_contract = info.immediate_element;
    }
    return ItemError;
}

Item lambda_array_path_set_checked(Item owner, Item path, Item value, Type* expected,
        const char* boundary) {
    return lambda_array_path_set_checked_impl(owner, path, value, expected,
        boundary, false);
}

Item lambda_array_path_set_checked_inplace(Item owner, Item path, Item value,
        Type* expected, const char* boundary) {
    return lambda_array_path_set_checked_impl(owner, path, value, expected,
        boundary, true);
}

static Item lambda_array_set_nd_checked_impl(Item owner, int ndim, int64_t* indices,
        Item value, Type* expected, const char* boundary, bool publish_in_place) {
    LambdaArrayContractInfo contract_info = {};
    Type* element_type = lambda_array_contract_info(expected, &contract_info)
        ? runtime_boundary_unwrap_type(contract_info.leaf_element) : NULL;
    if (!element_type || !indices || ndim < 1) {
        return lambda_type_error(value, expected, boundary);
    }
    RootFrame roots(4);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_value(roots, value);
    Rooted<Item> rooted_admitted(roots, ItemNull);
    Rooted<Item> rooted_candidate(roots, ItemNull);
    rooted_value.set(lambda_type_check(rooted_value.get(), element_type, boundary));
    if (item_is_error(rooted_value.get())) return rooted_value.get();
    rooted_admitted.set(lambda_type_check(rooted_owner.get(), expected, boundary));
    if (item_is_error(rooted_admitted.get())) return rooted_admitted.get();
    if (publish_in_place && rooted_admitted.get().item != rooted_owner.get().item) {
        return lambda_type_error(rooted_owner.get(), expected, boundary);
    }
    rooted_candidate.set(publish_in_place ? rooted_admitted.get() :
        cow_prepare_write(rooted_admitted.get()));
    if (item_is_error(rooted_candidate.get()) ||
            get_type_id(rooted_candidate.get()) != LMD_TYPE_ARRAY_NUM) {
        return lambda_type_error(rooted_candidate.get(), expected, boundary);
    }
    ArrayRepCert* prior_cert = rooted_candidate.get().array_num->rep_cert;
    Item result = array_num_set_nd_admitted(rooted_candidate.get().array_num,
        ndim, indices, rooted_value.get());
    if (item_is_error(result)) return result;
    if (prior_cert) {
        lambda_array_install_rep_cert(rooted_candidate.get(), prior_cert);
    } else {
        ArrayRepCert* cert = lambda_array_rep_cert_resolve(expected);
        if (!cert) return lambda_type_error(rooted_candidate.get(), expected, boundary);
        lambda_array_install_rep_cert(rooted_candidate.get(), cert);
    }
    return rooted_candidate.get();
}

Item lambda_array_set_nd_checked(Item owner, int ndim, int64_t* indices, Item value,
        Type* expected) {
    return lambda_array_set_nd_checked_impl(owner, ndim, indices, value, expected,
        "typed multi-dimensional array assignment", false);
}

Item lambda_array_set_nd_checked_inplace(Item owner, int ndim, int64_t* indices,
        Item value, Type* expected) {
    return lambda_array_set_nd_checked_impl(owner, ndim, indices, value, expected,
        "typed multi-dimensional array assignment", true);
}



static Item lambda_array_push_checked_impl(Item owner, Item value, Type* expected,
        const char* boundary, bool publish_in_place) {
    Type* element_type = runtime_array_contract_element(expected);
    if (!element_type) return lambda_type_error(value, expected, boundary);
    if (item_is_list(value)) {
        // S2.5.6: a pushed list splices. Every item is admitted before the
        // first is pushed, so a bad item cannot leave a partial append.
        RootFrame roots(2);
        Rooted<Item> rooted_owner(roots, owner);
        Rooted<Item> rooted_items(roots, runtime_admit_list_items(value, element_type,
            boundary));
        if (item_is_error(rooted_items.get())) return rooted_items.get();
        int64_t count = fn_seq_count(rooted_items.get());
        for (int64_t j = 0; j < count; j++) {
            Item next = lambda_array_push_checked_impl(rooted_owner.get(),
                item_at(rooted_items.get(), j), expected, boundary, publish_in_place);
            if (item_is_error(next)) return next;
            rooted_owner.set(next);
        }
        return rooted_owner.get();
    }

    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_value(roots, value);
    Rooted<Item> rooted_candidate(roots, ItemNull);
    Item admitted_value = lambda_type_check(rooted_value.get(), element_type, boundary);
    if (item_is_error(admitted_value)) return admitted_value;
    rooted_value.set(admitted_value);

    if (!lambda_array_rep_proves(rooted_owner.get(), expected, true)) {
        if (publish_in_place) return lambda_type_error(rooted_owner.get(), expected, boundary);
        Item admitted_owner = ItemNull;
        if (!runtime_type_admit_array(rooted_owner.get(), expected, &admitted_owner)) {
            return lambda_type_error(rooted_owner.get(), expected, boundary);
        }
        rooted_owner.set(admitted_owner);
    }

    rooted_candidate.set(publish_in_place ? rooted_owner.get() :
        cow_prepare_write(rooted_owner.get()));
    TypeId candidate_type = get_type_id(rooted_candidate.get());
    if (candidate_type == LMD_TYPE_ARRAY_NUM) {
        ArrayNum* array = rooted_candidate.get().array_num;
        if (array->is_view || array->is_ndim || array->length == INT64_MAX) {
            return lambda_type_error(rooted_candidate.get(), expected, boundary);
        }
        ArrayNum* grown = array_num_reserve_capacity(array, array->length + 1);
        if (!grown) return lambda_type_error(rooted_candidate.get(), expected, boundary);
        rooted_candidate.set({.array_num = grown});
        array = rooted_candidate.get().array_num;
        if (!array_num_store_admitted(array, array->length, rooted_value.get())) {
            return lambda_type_error(rooted_value.get(), element_type, boundary);
        }
    } else if (candidate_type == LMD_TYPE_ARRAY) {
        Array* array = rooted_candidate.get().array;
        if (!array || array->is_view || array->length == INT64_MAX ||
                !array_reserve_append_slots(array, 1)) {
            return lambda_type_error(rooted_candidate.get(), expected, boundary);
        }
        array = rooted_candidate.get().array;
        if (array_has_native_lane(array)) {
            if (!array_native_lane_store(array, array->length, rooted_value.get())) {
                return lambda_type_error(rooted_value.get(), element_type, boundary);
            }
        } else {
            array_set(array, array->length, rooted_value.get());
        }
        array->length++;
    } else {
        return lambda_type_error(rooted_candidate.get(), expected, boundary);
    }

    if (!lambda_array_rep_proves(rooted_candidate.get(), expected, true)) {
        ArrayRepCert* cert = lambda_array_rep_cert_resolve(expected);
        if (!cert) return lambda_type_error(rooted_candidate.get(), expected, boundary);
        lambda_array_install_rep_cert(rooted_candidate.get(), cert);
    }
    return rooted_candidate.get();
}

Item lambda_array_push_checked(Item owner, Item value, Type* expected,
        const char* boundary) {
    return lambda_array_push_checked_impl(owner, value, expected, boundary, false);
}

Item lambda_array_push_checked_inplace(Item owner, Item value, Type* expected,
        const char* boundary) {
    return lambda_array_push_checked_impl(owner, value, expected, boundary, true);
}

// CW32v2: numeric mask stores (`arr[mask] = v`) mutate the packed buffer in
// place. Under mark-only binds the owner may be shared, so the wrapper
// prepares first and returns the (possibly replaced) owner for mandatory
// republication -- the raw fn_index_assign keeps reference semantics (CW21).
Item index_assign_cow(Item owner, Item key, Item value) {
    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_key(roots, key);
    Rooted<Item> rooted_value(roots, value);
    Item replacement = cow_prepare_write(rooted_owner.get());
    if (get_type_id(replacement) == LMD_TYPE_ERROR) return replacement;
    rooted_owner.set(replacement);
    Item result = fn_index_assign(rooted_owner.get(), rooted_key.get(),
        rooted_value.get());
    if (item_is_error(result)) return result;
    return rooted_owner.get();
}

// CW32v2: the MIR lane-store cold arm's entry -- machine index, no key
// decode. Prepares (detaching a shared owner with one packed memcpy), then
// delegates to the raw setter (CW21) and returns the owner for mandatory
// republication into the binding.
static Item array_set_cow_impl(Item owner, Item key, int64_t index,
        Item value, bool semantic_key) {
    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_key(roots, key);
    Rooted<Item> rooted_value(roots, value);
    Item replacement = cow_prepare_write(rooted_owner.get());
    if (item_is_error(replacement)) return replacement;
    rooted_owner.set(replacement);
    TypeId kind = get_type_id(replacement);
    if (kind != LMD_TYPE_ARRAY && kind != LMD_TYPE_ARRAY_NUM &&
            !(semantic_key && kind == LMD_TYPE_ELEMENT)) {
        log_error("cow array mutation rejected non-array owner type %d", kind);
        return ItemError;
    }
    if (semantic_key && !lambda_item_to_int64_exact(rooted_key.get(), &index)) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "invalid sequence member write: key must be an exact integer");
    }
    // A rich error is not equal to the payload-less sentinel. Preserve the
    // setter's completion before publishing the detached owner (S7.7.6).
    Item status = fn_array_set(rooted_owner.get().array, index, rooted_value.get());
    return item_is_error(status) ? status : rooted_owner.get();
}

Item array_num_set_cow_idx(Item owner, int64_t index, Item value) {
    return array_set_cow_impl(owner, ItemNull, index, value, false);
}


Item member_set_cow(Item owner, Item key, Item value) {
    Item replacement = cow_prepare_write(owner);
    if (get_type_id(replacement) == LMD_TYPE_ERROR) return replacement;

    Item result = fn_index_set(replacement, key, value);
    if (get_type_id(result) == LMD_TYPE_ERROR) return result;
    return replacement;
}

Item map_set_cow(Item owner, Item key, Item value) {
    Item replacement = cow_prepare_write(owner);
    if (get_type_id(replacement) == LMD_TYPE_ERROR) return replacement;
    TypeId type_id = get_type_id(replacement);
    if (type_id != LMD_TYPE_MAP &&
            type_id != LMD_TYPE_ELEMENT && type_id != LMD_TYPE_VMAP) {
        log_error("cow map mutation rejected non-map owner type %d", type_id);
        return ItemError;
    }
    if (type_id == LMD_TYPE_VMAP) return vmap_set_cow(replacement, key, value);
    Item result = fn_map_set(replacement, key, value);
    if (get_type_id(result) == LMD_TYPE_ERROR) return result;
    return replacement;
}

// D3.4.6/D5.4.4: retain canonical mutation and child capture while reusing a
// resolved descriptor only when the prepared owner's exact shape still fits.
Item map_set_cow_resolved(Item owner, NameId key_id, Item value,
        const TypeMap* shape, ShapeEntry* field) {
    Item key = lambda_name_id_to_item(key_id);
    if (get_type_id(owner) != LMD_TYPE_MAP) return map_set_cow(owner, key, value);
    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_value(roots, value);
    Rooted<Item> rooted_key(roots, key);
    rooted_owner.set(cow_prepare_write(rooted_owner.get()));
    if (item_is_error(rooted_owner.get())) return rooted_owner.get();
    Item status = map_set_impl(rooted_owner.get(), rooted_key.get(),
        rooted_value.get(), shape, field);
    return item_is_error(status) ? status : rooted_owner.get();
}

// Diagnostic entries carry the MIR call PC through a native setter without
// putting stack inspection in the ordinary helper path.
template<class Setter>
static Item cow_profile_set_with_caller(Item owner, Item key, Item value,
        uintptr_t caller, Setter setter) {
    TypeId type_id = get_type_id(owner);
    CowProfileTypeCounters* counters = cow_profile_for(owner);
    uint64_t unique_before = counters ? counters->unique_mutations : 0;
    uint64_t copies_before = counters ? counters->shared_copies : 0;
    uint64_t bytes_before = counters ? counters->copied_bytes : 0;
    Item result = setter(owner, key, value);
    if (counters) {
        cow_profile_note_site(COW_SITE_UNIQUE_WRITE, type_id, caller,
            counters->unique_mutations - unique_before);
        cow_profile_note_site(COW_SITE_SHARED_COPY, type_id, caller,
            counters->shared_copies - copies_before,
            counters->copied_bytes - bytes_before);
    }
    return result;
}


Item map_set_cow_resolved_profiled(Item owner, NameId key_id, Item value,
        const TypeMap* shape, ShapeEntry* field) {
    return cow_profile_set_with_caller(owner, lambda_name_id_to_item(key_id), value,
        COW_PROFILE_CALLER(), [key_id, shape, field](Item owner, Item key, Item value) {
            (void)key;
            return map_set_cow_resolved(owner, key_id, value, shape, field);
        });
}

Item member_set_cow_profiled(Item owner, Item key, Item value) {
    return cow_profile_set_with_caller(owner, key, value,
        COW_PROFILE_CALLER(), member_set_cow);
}

Item cow_path_set_raw(Item owner, Item key, Item value) {
    // The compiler links each copied child before descending, so this helper
    // must remain a rooted raw write and never perform another COW decision.
    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_key(roots, key);
    Rooted<Item> rooted_value(roots, value);
    TypeId owner_type = get_type_id(rooted_owner.get());
    int64_t index = 0;
    if ((owner_type == LMD_TYPE_ARRAY || owner_type == LMD_TYPE_ELEMENT ||
            owner_type == LMD_TYPE_ARRAY_NUM) &&
            lambda_item_to_int64_exact(rooted_key.get(), &index)) {
        // The common setter checks logical bounds and stores admitted integer
        // lanes exactly; the legacy coercing setter loses full-width bits.
        if (get_type_id(fn_array_set(rooted_owner.get().array, index,
                rooted_value.get())) == LMD_TYPE_ERROR) {
            return ItemError;
        }
        return rooted_owner.get();
    }
    if (owner_type == LMD_TYPE_MAP ||
            owner_type == LMD_TYPE_ELEMENT || owner_type == LMD_TYPE_VMAP) {
        if (owner_type == LMD_TYPE_MAP &&
                !runtime_named_map_field((Type*)lambda_attr_shape(owner_type,
                        rooted_owner.get().map),
                    rooted_key.get()) &&
                !map_extend_open_shape(rooted_owner.get(), rooted_key.get(),
                    rooted_value.get())) {
            log_error("cow path mutation could not extend map shape");
            return ItemError;
        }
        fn_map_set(rooted_owner.get(), rooted_key.get(), rooted_value.get());
        return rooted_owner.get();
    }
    log_error("cow path mutation rejected owner type %d", owner_type);
    return ItemError;
}

// row values snapshot; only a path writer may use the internal write-through row.
Item cow_path_index(Item owner, Item key) {
    int64_t index;
    if (get_type_id(owner) == LMD_TYPE_ARRAY_NUM &&
            lambda_item_to_int64_exact(key, &index)) {
        return array_num_get_borrowed(owner.array_num, index);
    }
    return fn_index(owner, key);
}

// a place writer detaches the spine under an already prepared root. Builtins
// mutate its installed leaf; inout calls retain a rooted home and reinstall
// replacements afterward (D5.4.6). Plain container arguments may retain an
// ancestor, so their home leaf is isolated before the callee starts.
// both dynamic arrays and compiler-rooted key spans use this same walker.
static Item cow_path_borrow_impl(Item owner, Item path, int64_t fixed_count,
        const Item* fixed_keys, bool value_leaf = false, bool home_leaf = false) {
    bool dynamic_path = get_type_id(path) != LMD_TYPE_NULL;
    if (dynamic_path && (get_type_id(path) != LMD_TYPE_ARRAY || !path.array ||
            path.array->length <= 0)) {
        log_error("cow path borrow requires a non-empty array path");
        return ItemError;
    }
    if (!dynamic_path && (fixed_count < 1 || fixed_count > LAMBDA_PATH_KEYS_MAX)) {
        log_error("cow fixed path borrow requires 1..%d keys", (int)LAMBDA_PATH_KEYS_MAX);
        return ItemError;
    }
    RootFrame roots(5);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_path(roots, path);
    Rooted<Item> rooted_current(roots, owner);
    Rooted<Item> rooted_child(roots, ItemNull);
    Rooted<Item> rooted_key(roots, ItemNull);
    // a GC-free context (no runtime) has no span and needs no root
    RootSpan key_roots(dynamic_path ? 0 : (size_t)fixed_count);
    Item local_keys[LAMBDA_PATH_KEYS_MAX];
    Item* fixed_rooted = dynamic_path ? NULL
        : key_roots.valid() ? key_roots.items() : local_keys;
    for (int64_t i = 0; !dynamic_path && i < fixed_count; i++) {
        fixed_rooted[i] = fixed_keys[i];
    }
    int64_t count = dynamic_path ? rooted_path.get().array->length : fixed_count;

    for (int64_t i = 0; i < count; i++) {
        rooted_key.set(dynamic_path ? item_at(rooted_path.get(), i) : fixed_rooted[i]);
        if (get_type_id(rooted_key.get()) == LMD_TYPE_NULL) {
            return value_leaf ? ItemNull : ItemError;
        }
        rooted_child.set(cow_path_index(rooted_current.get(), rooted_key.get()));
        if (!cow_item_is_container(rooted_child.get())) {
            if (value_leaf) return rooted_child.get();
            // scalar leaves travel through the caller's rooted Item home too.
            if (i + 1 == count) return rooted_child.get();
            log_error("cow path borrow encountered a non-container link");
            return ItemError;
        }
        // the place and its transported home are two owners until publication.
        // isolate the home so a plain argument retaining an ancestor stays a snapshot.
        if (home_leaf && i + 1 == count) {
            return cow_prepare_write(cow_mark_shared(rooted_child.get()));
        }
        Item pre_detach = rooted_child.get();
        rooted_child.set(cow_prepare_write(rooted_child.get()));
        if (get_type_id(rooted_child.get()) == LMD_TYPE_ERROR) return ItemError;
        if (rooted_child.get().item != pre_detach.item &&
                get_type_id(cow_path_set_raw(rooted_current.get(), rooted_key.get(),
                    rooted_child.get())) == LMD_TYPE_ERROR) return ItemError;
        rooted_current.set(rooted_child.get());
    }
    return rooted_current.get();
}

// D7.6.4 step 2: a native writes a level in place only when nothing else can
// observe it; a shared, static or immortal container needs a copy first.
bool cow_item_is_unique(Item value) {
    Container* container = cow_item_container(value);
    return container && !container->is_static && !container->is_immortal &&
        (container->cow_state & COW_STATE_SHARED) == 0;
}

// D7.6.3: before a typed place reloads a native procedure's home, the caller
// checks that the value kept its kind (D7.6.4 step 5): the container kind, an
// ArrayNum's element kind (the map_kind byte) and a map's or element's shape.
// A changed kind is a defect of the native; the place keeps its old value.
Item lambda_var_home_check_kind(Item before, Item after, const char* procedure) {
    TypeId kind = get_type_id(before);
    bool kept = get_type_id(after) == kind;
    if (kept && kind == LMD_TYPE_ARRAY_NUM) {
        kept = ((Container*)(uintptr_t)before.item)->map_kind ==
            ((Container*)(uintptr_t)after.item)->map_kind;
    } else if (kept && (kind == LMD_TYPE_MAP || kind == LMD_TYPE_ELEMENT)) {
        kept = ((Map*)(uintptr_t)before.item)->type == ((Map*)(uintptr_t)after.item)->type;
    }
    if (kept) return after;
    log_error("var-home: native procedure '%s' changed the kind of a typed var argument",
        procedure ? procedure : "<native>");
    return runtime_error_item(ERR_TYPE_MISMATCH,
        "a native procedure changed the kind of a typed var argument", NULL);
}

Item cow_path_borrow_home(Item owner, Item path) {
    return cow_path_borrow_impl(owner, path, 0, NULL, false, true);
}


Item cow_path_borrow(Item owner, Item path) {
    return cow_path_borrow_impl(owner, path, 0, NULL);
}

Item cow_path_borrow_fixed(Item owner, int64_t count, Item key0, Item key1,
        Item key2) {
    Item keys[3] = {key0, key1, key2};
    return cow_path_borrow_impl(owner, ItemNull, count, keys);
}

// the key-span form, for a descriptor of any length the compiler evaluated
Item cow_path_borrow_keys(Item owner, const Item* keys, int64_t count) {
    return cow_path_borrow_impl(owner, ItemNull, count, keys);
}

// Tune31 Phase III A1: a typed `var record.field` borrow can read its known
// packed field directly. A changed carrier retains the fixed generic walk, so
// the layout is still checked at the runtime boundary (D4.3.3, D5.4.4).
Item cow_path_borrow_typed_map_field(Item owner, TypeMap* expected_shape,
        ShapeEntry* expected_field, Item fallback_key) {
    if (get_type_id(owner) != LMD_TYPE_MAP || !owner.map ||
            owner.map->type != expected_shape || !expected_field ||
            expected_field->byte_offset < 0 || !owner.map->data ||
            !shape_entry_storage_fits_data(expected_field, owner.map->data_cap)) {
        return cow_path_borrow_fixed(owner, 1, fallback_key, ItemNull, ItemNull);
    }

    RootFrame roots(4);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_key(roots, fallback_key);
    Rooted<Item> rooted_child(roots, map_shape_field_to_item(owner.map->data,
        expected_field));
    if (!cow_item_is_container(rooted_child.get())) {
        // Preserve the ordinary helper's diagnostic and error transport for a
        // malformed typed carrier instead of treating it as an unchecked slot.
        return cow_path_borrow_fixed(rooted_owner.get(), 1, rooted_key.get(),
            ItemNull, ItemNull);
    }

    Item pre_detach = rooted_child.get();
    rooted_child.set(cow_prepare_write(rooted_child.get()));
    if (get_type_id(rooted_child.get()) == LMD_TYPE_ERROR) return ItemError;
    if (rooted_child.get().item == pre_detach.item) return rooted_child.get();

    // `cow_prepare_write` may collect. Reload the rooted map and its data
    // before storing the detached child (D5.4.4, D6.3.1-4).
    Map* live_owner = rooted_owner.get().map;
    if (!live_owner || live_owner->type != expected_shape || !live_owner->data ||
            !shape_entry_storage_fits_data(expected_field, live_owner->data_cap)) {
        return ItemError;
    }
    void* field_ptr = map_field_ptr(live_owner->data, expected_field);
    if (!map_shape_field_store_native_lane(field_ptr, expected_field,
            rooted_child.get()) && !map_field_store(field_ptr, rooted_child.get(),
            shape_entry_storage_type_id(expected_field))) {
        return ItemError;
    }
    return rooted_child.get();
}

// S9.2.2 for builtin in-place mutators: the same spine detach as a `var`
// place borrow, yielding the installed private leaf -- or, for a place that
// holds no container, the value itself for the mutator to reject.
Item cow_place_leaf(Item owner, Item path) {
    return cow_path_borrow_impl(owner, path, 0, NULL, true);
}

Item cow_place_leaf_keys(Item owner, const Item* keys, int64_t count) {
    // the caller roots evaluated keys; the shared walker still detaches each link.
    return cow_path_borrow_impl(owner, ItemNull, count, keys, true);
}



// NM-O8: `publish_in_place` skips the ROOT detach. A `var` parameter's root was
// already detached by the caller before the call, and a plain `pn` parameter
// writes through to the caller under the current pn ABI -- which is exactly the
// selection the FLAT member/element store already makes via
// `is_var_param` (lambda_map_set_checked_inplace). The nested
// path store never made it, so it detached the callee's own root and published
// the replacement into the callee's binding: `b.xs[0] = 99` was visible inside
// the procedure and lost at the caller, while `b.cur = "X"` was not. Children
// are still detached and reinstalled either way; only the root is left alone.
// `path` selects the dynamic descriptor; a NULL path takes `fixed_count` rooted
// keys instead, the same two ABI shapes cow_path_borrow_impl accepts (T27-4).
// T29-5: an index path whose owner is a packed N-D ArrayNum (a comprehension
// of equal numeric rows builds one) stores the leaf at its full coordinate.
// The per-link walk materialized a row view per store through fn_index only
// to write through it into the same buffer -- an allocation per write. The
// owner must already be prepared (unique, or a caller-detached `var` root).
// Anything this does not cover -- a rank mismatch, a view, an out-of-range
// coordinate, a value outside the lane -- returns false with no effect, and
// the caller's per-link walk keeps its semantics and diagnostics.
static bool cow_packed_index_store(Item owner, int64_t count, const Item* keys,
        Item value) {
    if (get_type_id(owner) != LMD_TYPE_ARRAY_NUM || count < 2 ||
            count > LAMBDA_ARRAY_NUM_MAX_NDIM) return false;
    ArrayNum* arr = owner.array_num;
    if (!arr || !arr->is_ndim || arr->is_view || arr->is_static) return false;
    ArrayNumShape* shape = (ArrayNumShape*)(uintptr_t)arr->extra;
    if (!shape || shape->ndim != count || shape->base) return false;
    int64_t* dims = array_num_shape_dims(shape);
    int64_t* strides = array_num_shape_strides(shape);
    int64_t offset = 0;
    for (int64_t axis = 0; axis < count; axis++) {
        int64_t index = 0;
        if (!lambda_item_to_int64_exact(keys[axis], &index) || index < 0 ||
                index >= dims[axis]) return false;
        offset += index * strides[axis];
    }
    // the same certificate rule as fn_array_set: keep the proof only when the
    // stored value proves the certified leaf element
    ArrayRepCert* prior_cert = arr->rep_cert;
    LambdaArrayContractInfo info = {};
    bool preserve_cert = prior_cert && prior_cert->array_contract &&
        lambda_array_contract_info(prior_cert->array_contract, &info) &&
        info.leaf_element && lambda_value_rep_proves_contract(value, info.leaf_element);
    if (!array_num_store_admitted(arr, offset, value)) return false;
    if (!preserve_cert) lambda_array_clear_rep_cert(owner);
    return true;
}


static Item cow_path_set_impl(Item owner, Item path, int64_t fixed_count,
        const Item* fixed_keys, Item value, bool publish_in_place) {
    bool dynamic_path = get_type_id(path) != LMD_TYPE_NULL;
    if (dynamic_path && (get_type_id(path) != LMD_TYPE_ARRAY || !path.array ||
            path.array->length <= 0)) {
        log_error("cow path mutation requires a non-empty array path");
        return ItemError;
    }
    if (!dynamic_path && (fixed_count < 1 || fixed_count > LAMBDA_PATH_KEYS_MAX)) {
        log_error("cow fixed path mutation requires 1..%d keys", (int)LAMBDA_PATH_KEYS_MAX);
        return ItemError;
    }

    // Every spine link may allocate while it is detached, so all live owners,
    // keys, and the incoming value need exact roots across raw setter calls.
    RootFrame roots(7);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_path(roots, path);
    Rooted<Item> rooted_value(roots, value);
    Rooted<Item> rooted_current(roots, ItemNull);
    Rooted<Item> rooted_child(roots, ItemNull);
    Rooted<Item> rooted_key(roots, ItemNull);
    Rooted<Item> rooted_replacement(roots, ItemNull);
    // fixed keys arrive in caller memory the collector cannot see; a GC-free
    // context (no runtime) has no span and needs no root, as for RootFrame
    RootSpan key_roots(dynamic_path ? 0 : (size_t)fixed_count);
    Item local_keys[LAMBDA_PATH_KEYS_MAX];
    Item* fixed_rooted = dynamic_path ? NULL
        : key_roots.valid() ? key_roots.items() : local_keys;
    for (int64_t i = 0; !dynamic_path && i < fixed_count; i++) {
        fixed_rooted[i] = fixed_keys[i];
    }
    int64_t count = dynamic_path ? rooted_path.get().array->length : fixed_count;

    rooted_current.set(publish_in_place ? rooted_owner.get()
                                        : cow_prepare_write(rooted_owner.get()));
    if (get_type_id(rooted_current.get()) == LMD_TYPE_ERROR) return ItemError;
    // The top-level replacement survives every child detach; returning an
    // unrooted local here used a pre-compaction address for nested writes.
    rooted_replacement.set(rooted_current.get());
    if (count >= 2 && count <= LAMBDA_ARRAY_NUM_MAX_NDIM &&
            get_type_id(rooted_current.get()) == LMD_TYPE_ARRAY_NUM) {
        // T29-5: a packed N-D owner takes the whole coordinate at once
        Item packed_keys[LAMBDA_ARRAY_NUM_MAX_NDIM];
        for (int64_t i = 0; i < count; i++) {
            packed_keys[i] = dynamic_path ? item_at(rooted_path.get(), i)
                : fixed_rooted[i];
        }
        if (cow_packed_index_store(rooted_current.get(), count, packed_keys,
                rooted_value.get())) {
            return rooted_replacement.get();
        }
    }

    for (int64_t i = 0; i < count; i++) {
        rooted_key.set(dynamic_path ? item_at(rooted_path.get(), i) : fixed_rooted[i]);
        if (get_type_id(rooted_key.get()) == LMD_TYPE_NULL) return ItemError;
        if (i + 1 == count) {
            if (get_type_id(cow_path_set_raw(rooted_current.get(), rooted_key.get(), rooted_value.get())) ==
                    LMD_TYPE_ERROR) return ItemError;
            return rooted_replacement.get();
        }

        rooted_child.set(cow_path_index(rooted_current.get(), rooted_key.get()));
        if (!cow_item_is_container(rooted_child.get()) &&
                get_type_id(rooted_child.get()) != LMD_TYPE_ARRAY_NUM) {
            log_error("cow path mutation encountered a non-container child");
            return ItemError;
        }
        Item pre_detach = rooted_child.get();
        rooted_child.set(cow_prepare_write(rooted_child.get()));
        if (get_type_id(rooted_child.get()) == LMD_TYPE_ERROR) return ItemError;
        // Reinstall only when the child actually moved. In the steady state
        // the whole spine is already unique, so cow_prepare_write is the
        // identity and this store would rewrite the slot with the value it
        // already holds -- a dynamic shape lookup per link per write, wasted.
        if (rooted_child.get().item != pre_detach.item &&
                get_type_id(cow_path_set_raw(rooted_current.get(), rooted_key.get(),
                    rooted_child.get())) == LMD_TYPE_ERROR) return ItemError;
        rooted_current.set(rooted_child.get());
    }
    return ItemError;
}

Item cow_path_set_keys(Item owner, Item value, const Item* keys, int count, bool inplace) {
    return cow_path_set_impl(owner, ItemNull, count, keys, value, inplace);
}

Item cow_path_set(Item owner, Item path, Item value) {
    return cow_path_set_impl(owner, path, 0, NULL, value, false);
}

Item cow_path_set_inplace(Item owner, Item path, Item value) {
    return cow_path_set_impl(owner, path, 0, NULL, value, true);
}

// shape rebuilds preserve the container's allocator: GC data, UI arena, or
// runtime-pool migration (never the input pool owning the original data).
static void* container_rebuild_data_alloc(const Container* container, int64_t byte_size) {
    size_t bytes = byte_size > 0 ? (size_t)byte_size : 1;
    if (container_uses_ui_arena(container)) return arena_calloc(context->arena, bytes);
    return container->is_heap ? heap_data_calloc(bytes)
        : pool_calloc(context->pool, bytes);
}

// Publish a rebuilt data buffer and retire the old one by its allocator: GC data
// is abandoned to the collector, a markup container's earlier runtime-pool
// migration is freed, and input-pool data is left to its input's lifecycle.
static void container_rebuild_data_install(Container* container, void** data_slot,
        int* cap_slot, void* new_data, int64_t byte_size) {
    void* old_data = *data_slot;
    *data_slot = new_data;
    *cap_slot = (int)byte_size;
    if (container->is_heap) return;
    if (old_data && container->is_data_migrated) pool_free(context->pool, old_data);
    // ui growth and retyping share the document arena; only pool migration is reclaimable here.
    container->is_data_migrated = !container_uses_ui_arena(container);
}

// rebuild a map/element shape when a field's type changes
// creates new ShapeEntry chain + TypeMap/TypeElmt, allocates new data buffer, copies fields
// non-UI markup migrates to the runtime pool; UI markup stays in its document arena.
// is_data_migrated records only the pool transition.
// D3.4.5: move a container's fields from `old_map_type` onto `new_type` --
// the same fields in order, `changed_entry` laid out anew and holding
// `new_value` -- and install the pair. This is the shared half of a
// type-changing write, whether `new_type` is a private rebuild or a shared
// tree target (Impl_Map_Transition_Coverage P2).
static bool container_move_to_type(void** type_slot, void** data_slot, int* cap_slot,
        Container* container, TypeMap* old_map_type, TypeMap* new_type,
        ShapeEntry* changed_entry, Item new_value, int fixed_slot_count, ShapeEntry* removed_entry = NULL,
        const TypeMapRetypePlan* plan = NULL) {
    // a heap-owned payload can stay in place when every surviving field keeps its lane.
    // validate the entire layout before the no-GC value/type commit (D3.4.5, D6.3).
    if (container->is_heap && *data_slot && !fixed_slot_count &&
            new_type->byte_size <= *cap_slot) {
        ShapeEntry* replacement = plan ? plan->replacement : NULL;
        bool compatible = plan ? plan->reuse_payload :
            typemap_payload_reusable(old_map_type, new_type, changed_entry, removed_entry, &replacement);
        // the immutable plan already classified this lane with the shared storage resolver.
        TypeId storage = replacement ? (plan ? plan->storage_type : shape_entry_storage_type_id(replacement)) : LMD_TYPE_NULL;
        // these simple stores neither allocate nor retain a borrowed numeric home.
        bool immediate_store = !replacement || (replacement->type == type_info[storage].type &&
            (storage == LMD_TYPE_INT || storage == LMD_TYPE_FLOAT || storage == LMD_TYPE_NULL ||
             storage == LMD_TYPE_BOOL || storage == LMD_TYPE_UNDEFINED || storage == LMD_TYPE_STRING ||
             storage == LMD_TYPE_ARRAY || storage == LMD_TYPE_MAP));
        if (compatible && immediate_store && (!changed_entry || replacement)) {
            // deletion publishes only the new layout; it has no scalar value to retain.
            if (replacement) {
                uint64_t value_home = 0;
                Item held = lambda_item_adopt_scalar_home(new_value, &value_home);
                if (!map_field_store((char*)*data_slot + replacement->byte_offset, held, storage))
                    return false;
            }
            *type_slot = new_type;
            return true;
        }
    }
    void* old_data = NULL;
    int64_t new_byte_size = new_type->byte_size;
    int field_index = 0;
    // allocate new data buffer
    // Shape rebuild is already a cold path. A structured frame avoids leaving
    // registered native addresses behind on a non-local recovery edge while
    // keeping both unpublished owners exact through the data allocation.
    RootFrame roots(2);
    if (!roots.valid()) return false;
    Rooted<Container*> rooted_container(roots, container);
    // a borrowed scalar may point inside the old data buffer that GC moves.
    uint64_t value_home = 0;
    Rooted<Item> rooted_value(roots, lambda_item_adopt_scalar_home(new_value, &value_home));

    void* new_data = container_rebuild_data_alloc(container, new_byte_size);
    if (!new_data) {
        log_error("map_rebuild: data allocation failed");
        return false;
    }
    container = rooted_container.get();
    new_value = rooted_value.get();

    // Re-read old_data after allocation: GC may have fired during
    // heap_data_calloc, compacting *data_slot from nursery to tenured.
    // The local old_data would then point to freed nursery memory.
    old_data = *data_slot;

    // copy field values from old buffer to new buffer
    ShapeEntry* old_e = old_map_type->shape;
    ShapeEntry* new_e = new_type->shape;
    field_index = 0;
    while (old_e && new_e) {
        if (old_e == removed_entry) { old_e = typemap_next_field(old_map_type, old_e); continue; }
        if ((old_e->byte_offset < 0 && old_e != changed_entry) || new_e->byte_offset < 0) {
            old_e = typemap_next_field(old_map_type, old_e);
            new_e = typemap_next_field(new_type, new_e);
            field_index++;
            continue;
        }
        void* old_field = (char*)old_data + old_e->byte_offset;
        void* new_field = (char*)new_data + new_e->byte_offset;

        if (old_e == changed_entry) {
            // The new ShapeEntry owns the semantic contract. In particular,
            // `int?` must encode null as its lane sentinel rather than using
            // the historical raw Item fallback selected by TypeId alone.
            if (!map_shape_field_store_native_lane(new_field, new_e, new_value)) {
            // Store according to the rebuilt shape, not the source Item tag.
            // Composite contracts such as `int[]` use the self-describing
            // TypedItem slot even though their current value is an Array
            // pointer; using the value tag here leaves `_map_read_field`
            // interpreting that pointer as an uninitialized TypedItem.
            map_field_store(new_field, new_value,
                shape_entry_storage_type_id(new_e));
            }
        } else {
            // unchanged field — copy the bytes across unchanged
            int sz = field_index < fixed_slot_count ? (int)sizeof(void*) :
                shape_entry_storage_size(old_e);
            memcpy(new_field, old_field, sz);
        }
        field_index++;
        old_e = typemap_next_field(old_map_type, old_e);
        new_e = typemap_next_field(new_type, new_e);
    }

    *type_slot = new_type;

    // replace data, retiring the old buffer with its allocator
    container_rebuild_data_install(container, data_slot, cap_slot, new_data,
        new_byte_size);

    log_debug("map_rebuild: type change complete, fields=%lld, byte_size=%ld, migrated=%d",
              (long long)new_type->length, new_byte_size, container->is_data_migrated);
    return true;
}

static bool map_rebuild_for_type_change(void** type_slot, void** data_slot, int* cap_slot,
                                        TypeId container_type_id,
                                        Container* container,
                                        ShapeEntry* changed_entry,
                                        Type* new_field_contract, Item new_value) {
    TypeMap* old_map_type = (TypeMap*)*type_slot;
    if (!new_field_contract) {
        log_error("map_rebuild: missing replacement field contract");
        return false;
    }

    // count existing fields
    int field_count = 0;
    ShapeEntry* e = old_map_type->shape;
    while (e) { field_count++; e = typemap_next_field(old_map_type, e); }
    // No artificial upper bound: rebuild only uses heap/pool allocation per field,
    // no stack arrays or fixed-size buffers. globalThis legitimately has 100+ fields.
    if (field_count <= 0) {
        log_error("map_rebuild: invalid field count %d", field_count);
        return false;
    }

    // Constructor fields form a fixed-width prefix; properties appended later
    // remain packed and must not inherit the prefix's 8-byte write invariant.
    int fixed_slot_count = typemap_fixed_slot_prefix_count(old_map_type);

    // build new shape chain with updated type for the changed field
    ShapeEntry* first = NULL;
    ShapeEntry* prev = NULL;
    ShapeEntry* last = NULL;

    e = old_map_type->shape;
    int field_index = 0;
    int64_t byte_offset = (int64_t)fixed_slot_count * (int64_t)sizeof(void*);
    while (e) {
        Type* field_contract = e == changed_entry ? new_field_contract : e->type;

        // allocate ShapeEntry + embedded StrView
        ShapeEntry* ne = (ShapeEntry*)pool_calloc(context->pool,
            sizeof(ShapeEntry) + sizeof(StrView));
        if (!ne) {
            log_error("map_rebuild: ShapeEntry allocation failed");
            return false;
        }
        StrView* nv = (StrView*)((char*)ne + sizeof(ShapeEntry));
        nv->str = e->name->str;
        nv->length = e->name->length;
        ne->name = nv;
        ne->name_hash = e->name_hash ? e->name_hash : typemap_name_hash(nv->str, (int)nv->length);
        ne->name_id = e->name_id;
        ne->key_kind = e->key_kind;
        // Retain an unchanged field's full contract. Replacing `number` or a
        // union with its LMD_TYPE_TYPE carrier makes the packed Item look like
        // a Type* and corrupts it on the next validation read.
        shape_entry_set_type(ne, field_contract);
        // an explicit replacement materializes a former virtual descriptor.
        bool virtual_field = e->byte_offset < 0 && e != changed_entry;
        bool fixed_slot = !virtual_field && field_index < fixed_slot_count;
        ne->byte_offset = virtual_field ? -1 : (fixed_slot ? e->byte_offset : byte_offset);
        ne->ns = e->ns;
        // Preserve property attribute flags (JSPD_IS_ACCESSOR, NW, NE, NC, etc.)
        // and default_value across shape rebuild. Without this, accessors lose
        // their IS_ACCESSOR flag and writable/enum/config flags get reset to JS
        // defaults whenever a sibling field's type transitions trigger a rebuild.
        ne->flags = e->flags;
        ne->default_value = e->default_value;
        ne->accessor = e->accessor;
        if (e == changed_entry && e->byte_offset < 0) {
            ne->flags &= (uint8_t)~JSPD_IS_ACCESSOR;
            ne->accessor = NULL;
        }

        if (!first) first = ne;
        if (prev) prev->chain_next = ne;
        last = ne;
        prev = ne;
        if (!fixed_slot && !virtual_field) {
            byte_offset += ne->storage.byte_size;
        }
        field_index++;
        e = typemap_next_field(old_map_type, e);
    }
    int64_t new_byte_size = byte_offset;

    TypeMap* new_type = NULL;
    // rebuilt shapes belong to this execution pool, not the retained module's
    // compiler registry; the container owns their direct reference (D8.3.5).

    if (container_type_id == LMD_TYPE_ELEMENT) {
        TypeElmt* old_et = (TypeElmt*)old_map_type;
        TypeElmt* new_et = (TypeElmt*)alloc_type(context->pool,
            LMD_TYPE_ELEMENT, sizeof(TypeElmt));
        new_et->shape = first;
        new_et->last = last;
        new_et->length = field_count;
        new_et->byte_size = new_byte_size;
        // an element container may carry a plain map type, whose allocation
        // ends before these fields; reading them copied garbage into the tag
        if (typemap_has_element_layout(old_map_type)) {
            new_et->name = old_et->name;
            new_et->content_list = old_et->content_list;
            new_et->ns = old_et->ns;
        }
        // S2.1.4/OB16: a nominal instance is OPEN — extending it with a field is
        // an ordinary member addition, and every shape reached that way must
        // keep pointing at the SAME nominal record, or the value would silently
        // stop being an instance of its type and lose its methods (LR03-8).
        new_et->nominal = old_map_type->nominal;
        new_et->is_nominal = old_map_type->is_nominal;
        new_et->type_index = -1;

        // Populate/grow hash table for O(1) property lookup.
        typemap_hash_build((TypeMap*)new_et, context->pool);

        new_type = (TypeMap*)new_et;
    } else {
        TypeMap* new_mt = (TypeMap*)alloc_type(context->pool,
            LMD_TYPE_MAP, sizeof(TypeMap));
        new_mt->shape = first;
        new_mt->last = last;
        new_mt->length = field_count;
        new_mt->byte_size = new_byte_size;
        new_mt->nominal = old_map_type->nominal;   // S2.1.4/OB16, see above
        new_mt->is_nominal = old_map_type->is_nominal;
        new_mt->type_index = -1;
        new_mt->has_named_shape = old_map_type->has_named_shape;
        new_mt->is_trusted_contract = false;
        new_mt->struct_name = old_map_type->struct_name;
        new_mt->is_private_clone = old_map_type->is_private_clone;
        new_mt->is_shared_constructor_shape = false;
        new_mt->is_transition_shared_shape = false;
        new_mt->transitions = NULL;
        new_mt->js_meta = old_map_type->js_meta;

        // Populate/grow hash table for O(1) property lookup.
        typemap_hash_build(new_mt, context->pool);

        // Preserve only the verified fixed constructor prefix. Appended packed
        // fields are never valid targets for slot-indexed stores.
        if (fixed_slot_count > 0) {
            ShapeEntry** entries = (ShapeEntry**)pool_calloc(context->pool,
                fixed_slot_count * sizeof(ShapeEntry*));
            if (entries) {
                ShapeEntry* se = first;
                for (int i = 0; i < fixed_slot_count && se; i++, se = typemap_next_field(new_mt, se)) {
                    entries[i] = se;
                }
                new_mt->slot_entries = entries;
                new_mt->slot_count = fixed_slot_count;
            }
        }

        new_type = new_mt;
    }

    return container_move_to_type(type_slot, data_slot, cap_slot, container, old_map_type,
        new_type, changed_entry, new_value, fixed_slot_count);
}

static bool container_retype_field(Container* owner, TypeId kind, void** type_slot,
        void** data_slot, int* cap_slot, ShapeEntry* field, Item value) {
    TypeMap* source = (TypeMap*)*type_slot;
    TypeId tid = get_type_id(value);
    Input* tree = shape_tree_for_container(owner);
    const TypeMapRetypePlan* plan = NULL;
    TypeMap* target = tree ? type_tree_retype_field(tree, source, field, tid, &plan) : NULL;
    if (target) return container_move_to_type(type_slot, data_slot, cap_slot,
        owner, source, target, field, value, 0, NULL, plan);
    return map_rebuild_for_type_change(type_slot, data_slot, cap_slot,
        kind, owner, field, type_info[tid].type, value);
}

// D3.4.3/D3.4.5: share mutation without repeating admission around the resolved-field entry.
bool map_shape_has_plain_storage(Item owner, const TypeMap* shape, TypeId type) {
    return !shape->js_meta && shape->type_id == type && !shape->is_shared_constructor_shape &&
        !shape->slot_entries && shape->slot_count == 0 && !owner.container->has_ctor_reserved &&
        (type != LMD_TYPE_MAP || owner.map->map_kind == MAP_KIND_PLAIN);
}

enum MapShapeKeyMode { MAP_SHAPE_RESOLVED, MAP_SHAPE_KEY, MAP_SHAPE_TEXT };
template<MapShapeKeyMode key_mode>
static inline bool map_shape_set_impl(Map* map, String* key, Item value, ShapeEntry* field,
        bool preserve_storage = false) {
    TypeMap* type = (TypeMap*)map->type;
    if (!type || type->js_meta || !key) return false;
    // lookup cannot change the value's type; retain its admission result across the lookup call.
    TypeId tid = get_type_id(value);
    if (tid == LMD_TYPE_ERROR) return false;
    if constexpr (key_mode == MAP_SHAPE_KEY) field = typemap_hash_lookup_key(type, key);
    if constexpr (key_mode == MAP_SHAPE_TEXT) field = typemap_hash_lookup(type, key->chars, key->len);
    if (!field) return map_extend_open_shape(Item{.map = map}, Item{.item = s2it(key)}, value);
    if (typemap_verified_contract(type) &&
            !lambda_value_rep_proves_contract(value, field->type)) {
        // even a same-TypeId child can violate a richer field contract.
        return container_retype_field(map, LMD_TYPE_MAP, &map->type, &map->data,
            &map->data_cap, field, value);
    }
    if (field->byte_offset >= 0 && field->type->type_id == tid)
        return map_field_store((char*)map->data + field->byte_offset, value, tid);
    if (preserve_storage && field->byte_offset >= 0) {
        // JS Number writes and generic slots need no physical shape change (D3.4.3).
        void* destination = (char*)map->data + field->byte_offset;
        const LaneStorageDesc* storage = shape_entry_storage(field);
        if (storage->kind == LANE_STORAGE_TYPED_ITEM && storage->value_domain == LMD_TYPE_ANY)
            return map_field_store(destination, value, LMD_TYPE_ANY);
        if (field->type == &TYPE_FLOAT && tid == LMD_TYPE_INT) {
            map_field_store_int_as_float(destination, value);
            return true;
        }
        if (field->type == &TYPE_MAP && tid == LMD_TYPE_NULL)
            return map_field_store(destination, value, LMD_TYPE_NULL);
    }
    return container_retype_field(map, LMD_TYPE_MAP, &map->type, &map->data,
        &map->data_cap, field, value);
}

bool map_shape_set(Map* map, String* key, Item value) {
    return map_shape_set_impl<MAP_SHAPE_KEY>(map, key, value, NULL);
}

bool map_shape_set_text(Map* map, String* key, Item value) {
    return map_shape_set_impl<MAP_SHAPE_TEXT>(map, key, value, NULL);
}

bool map_shape_set_resolved(Map* map, String* key, ShapeEntry* field, Item value, bool preserve_storage) {
    return map_shape_set_impl<MAP_SHAPE_RESOLVED>(map, key, value, field, preserve_storage);
}

template<MapShapeKeyMode key_mode>
static inline bool map_shape_delete_impl(Map* map, String* key, ShapeEntry* removed) {
    TypeMap* old = (TypeMap*)map->type;
    if (!old || old->js_meta || (key_mode != MAP_SHAPE_RESOLVED && !key)) return false;
    if constexpr (key_mode == MAP_SHAPE_KEY) removed = typemap_hash_lookup_key(old, key);
    if constexpr (key_mode == MAP_SHAPE_TEXT) removed = typemap_hash_lookup(old, key->chars, key->len);
    if (!removed) return true;
    Input* tree = runtime_shape_tree();
    const TypeMapRetypePlan* plan = NULL;
    TypeMap* target = tree ? type_tree_delete_field(tree, map, removed, &plan) : NULL;
    if (!target) {
        // the bounded tree declined: retain family identity in a private filtered chain.
        target = (TypeMap*)alloc_type(context->pool, LMD_TYPE_MAP, sizeof(TypeMap));
        if (!target) return false;
        target->nominal = old->nominal; target->is_nominal = old->is_nominal;
        target->has_spread = old->has_spread;
        target->type_index = -1; target->is_private_clone = true;
        FOR_EACH_MAP_FIELD(old, field) {
            if (field == removed) continue;
            ShapeEntry* copy = (ShapeEntry*)pool_calloc(context->pool, sizeof(ShapeEntry));
            if (!copy) return false;
            *copy = *field; copy->chain_next = NULL; copy->chain_index = 0;
            // virtual descriptors retain their cell and consume no packed bytes.
            if (copy->byte_offset >= 0) {
                copy->byte_offset = target->byte_size;
                target->byte_size += shape_entry_storage_size(copy);
            }
            if (target->last) target->last->chain_next = copy;
            else target->shape = copy;
            target->last = copy; target->length++;
        }
        typemap_hash_build(target, context->pool);
    }
    if (!target->length) {
        // empty shapes have no traced data buffer; leave the old storage for GC.
        map->type = target; map->data = NULL; map->data_cap = 0;
        return true;
    }
    return container_move_to_type(&map->type, &map->data, &map->data_cap,
        map, old, target, NULL, ItemNull, 0, removed, plan);
}

bool map_shape_delete(Map* map, String* key) {
    return map_shape_delete_impl<MAP_SHAPE_KEY>(map, key, NULL);
}

bool map_shape_delete_text(Map* map, String* key) {
    return map_shape_delete_impl<MAP_SHAPE_TEXT>(map, key, NULL);
}

bool map_shape_delete_resolved(Map* map, ShapeEntry* field) {
    return map_shape_delete_impl<MAP_SHAPE_RESOLVED>(map, NULL, field);
}

// map/element field assignment: obj.field = val
// Supports in-place update (same type), numeric coercion (INT↔FLOAT, INT↔INT64),
// and shape rebuild for type changes (e.g. int→string, null→container).
static bool map_shared_ctor_shape_should_detach_for_type(TypeMap* tm,
        TypeId field_type, TypeId value_type) {
    if (!typemap_is_shared_shape(tm)) return false;
    if (field_type == value_type) return false;
    // The null placeholder is the dynamic Item lane. It preserves each
    // instance's tagged value and has precise GC tracing, so a first source
    // write must not turn the shared constructor recipe into a type transition.
    if (field_type == LMD_TYPE_NULL) return false;
    // A Map pointer lane already represents a null child as a null pointer,
    // which `_map_read_field` reboxes as ItemNull. Keep the immutable recipe
    // for recursive object-literal base cases instead of creating a null-tagged
    // transition that makes their guarded field reads miss.
    if (field_type == LMD_TYPE_MAP && value_type == LMD_TYPE_NULL) return false;
    // FLOAT stores its numeric payload in the same double carrier as INT.
    if (field_type == LMD_TYPE_FLOAT && value_type == LMD_TYPE_INT) return false;
    return true;
}

static ShapeEntry* map_find_shape_entry(TypeMap* tm, const char* key_cstr, size_t key_len, Target* ns) {
    if (!tm || !key_cstr) return NULL;
    if (key_len <= INT_MAX) {
        ShapeEntry* hit = typemap_hash_lookup(tm, key_cstr, (int)key_len);
        if (hit && target_equal(hit->ns, ns)) return hit;
    }
    ShapeEntry* entry = tm->shape;
    while (entry) {
        if (target_equal(entry->ns, ns) && entry->name && entry->name->str && entry->name->length == key_len &&
                memcmp(entry->name->str, key_cstr, key_len) == 0) {
            return entry;
        }
        entry = typemap_next_field(tm, entry);
    }
    return NULL;
}

// D4.2.5: admission into a named map contract reifies into the contract's
// declared layout. Field admission converts each value where it lies, so a map
// whose fields sit in another order (`{b: "s", a: 1}` for `{a: int, b: string}`)
// kept its own offsets, and publishing the contract over them misaddressed every
// direct read -- `p.b` read the `1` as a string pointer. Move each field by name
// into a buffer laid out by the contract. `map` is the unique admission candidate.
static TypeMap* map_contract_layout(TypeMap* source, TypeMap* contract) {
    if (source->length == contract->length) return contract;
    // extras remain after the declared prefix; reuse the bounded shape tree,
    // falling back to one private descriptor when its budget declines an edge.
    Input* tree = runtime_shape_tree();
    TypeMap* target = contract;
    bool private_shape = false;
    FOR_EACH_MAP_FIELD(source, field) {
        if (!field->name || field->byte_offset < 0 || field->flags || field->accessor ||
                field->key_kind != NAME_KEY_STRING || field->ns) return NULL;
        if (map_find_shape_entry(contract, field->name->str, field->name->length)) continue;
        TypeMap* grown = NULL;
        ShapeEntry* added = NULL;
        if (!private_shape && tree) {
            grown = type_tree_add_map_field_chars(tree, target, field->name->str,
                field->name->length, field->type->type_id, &added);
            if (grown && added->type != field->type)
                grown = type_tree_retype_contract(tree, grown, added, field->type);
        }
        if (grown) { target = grown; continue; }
        if (!private_shape) {
            Map scratch = {};
            scratch.type = target;
            target = map_clone_typemap_for_mutation(&scratch, context->pool, true);
            if (!target) return NULL;
            private_shape = true;
        }
        added = shape_entry_copy_as(type_alloc_of_pool(context->pool), field,
            field->type->type_id, target->last);
        if (!added) return NULL;
        added->byte_offset = target->byte_size;
        if (!target->shape) target->shape = added;
        target->last = added;
        target->length++;
        target->byte_size += shape_entry_storage_size(added);
    }
    if (private_shape) {
        target->verified_contract = typemap_preserved_contract(target, contract);
        typemap_hash_build(target, context->pool);
    }
    return target;
}

static bool map_relayout_to_contract(Map* map, TypeMap* contract,
        const Item* admitted_prefix = NULL) {
    RootFrame roots(1);
    Rooted<Container*> rooted_map(roots, (Container*)map);
    TypeMap* target = map_contract_layout((TypeMap*)map->type, contract);
    if (!target) return false;
    void* new_data = container_rebuild_data_alloc((Container*)map, target->byte_size);
    if (!new_data) return false;
    // the allocation may have collected, moving the map's old buffer
    map = (Map*)rooted_map.get();
    TypeMap* current = (TypeMap*)map->type;
    int position = 0;
    FOR_EACH_MAP_FIELD(target, field) {
        if (!field->name || field->byte_offset < 0) continue;
        Item value;
        if (admitted_prefix && position < contract->length) {
            value = admitted_prefix[position];
        } else {
            ShapeEntry* source = map_find_shape_entry(current, field->name->str,
                field->name->length);
            if (!source) return false;
            // neither the read nor the store allocates, so the old buffer stays put
            value = map_shape_field_to_item(map->data, source);
        }
        position++;
        void* slot = (char*)new_data + field->byte_offset;
        if (!map_shape_store_value(slot, field, value)) return false;
    }
    container_rebuild_data_install((Container*)map, &map->data, &map->data_cap,
        new_data, target->byte_size);
    map->type = target;
    return true;
}

static bool map_has_plain_layout(const TypeMap* shape) {
    if (!shape || shape->nominal || shape->is_nominal || shape->js_meta ||
            shape->has_spread || shape->slot_count || shape->is_shared_constructor_shape) return false;
    FOR_EACH_MAP_FIELD(shape, field) {
        if (!field->name || !field->name->str || !field->type || field->byte_offset < 0 || field->flags ||
                field->accessor || field->key_kind != NAME_KEY_STRING || field->ns) return false;
    }
    return true;
}

// Admit a complete plain prefix and move the packed record only once (D4.2.5).
// Optional omissions and exotic fields still use the general admission walk.
static bool map_admit_plain_prefix(Rooted<Item>& candidate, TypeMap* expected,
        RuntimeTypeEnv* env, bool* admitted) {
    Map* map = candidate.get().map;
    TypeMap* source = (TypeMap*)map->type;
    if (!expected->is_trusted_contract || map->map_kind != MAP_KIND_PLAIN ||
            map->has_ctor_reserved || binary_schema_from_type((Type*)expected) ||
            runtime_contract_uses_binder((Type*)expected) || !source || (Type*)source == &TYPE_MAP ||
            source->length < expected->length ||
            !map_has_plain_layout(expected) || !map_has_plain_layout(source)) return true;
    RootSpan values((size_t)expected->length);
    if (expected->length && !values.valid()) return false;
    int position = 0;
    FOR_EACH_MAP_FIELD(expected, field) {
        ShapeEntry* current = map_find_shape_entry(source, field->name->str, field->name->length);
        if (!current) return field->is_optional;
        values.items()[position++] = _map_read_field(current, candidate.get().map->data);
    }
    position = 0;
    FOR_EACH_MAP_FIELD(expected, field) {
        if (cow_profile_enabled()) g_cow_profile.map_admit_fields_visited++;
        Item converted = ItemNull;
        if (!runtime_type_admit_value_env(values.items()[position], field->type, env, &converted))
            return false;
        values.items()[position++] = converted;
    }
    *admitted = map_relayout_to_contract(candidate.get().map, expected, values.items());
    return *admitted;
}

static bool runtime_type_admit_map_env(Item value, Type* expected, RuntimeTypeEnv* env,
        Item* converted, bool relation_proven = false) {
    if (get_type_id(value) != LMD_TYPE_MAP || !value.map || !expected ||
            expected->type_id != LMD_TYPE_MAP) {
        return false;
    }

    // A map conversion must isolate only the root being reified. Its fields and
    // unchanged nested containers remain shared until a later write detaches
    // them; deep cloning here made validation cost grow with the full graph.
    if (cow_profile_enabled()) {
        cow_profile_note_map_admit_bytes(cow_one_level_copy_bytes(value));
    }
    RootFrame roots(3);
    // COW already records whether this root has aliases. Reifying a unique
    // map in place publishes the verified contract to later boundary reads;
    // cloning every admission kept the original generic shape alive and made
    // the same recursive tree node pay the conversion repeatedly. Shared or
    // static roots still detach through the normal COW path.
    Rooted<Item> rooted_candidate(roots, cow_prepare_write(value));
    Rooted<Item> rooted_field(roots, ItemNull);
    Rooted<Item> rooted_converted(roots, ItemNull);
    if (get_type_id(rooted_candidate.get()) != LMD_TYPE_MAP) {
        return false;
    }

    TypeMap* expected_map = (TypeMap*)expected;
    bool admitted_prefix = false;
    if (!map_admit_plain_prefix(rooted_candidate, expected_map, env, &admitted_prefix))
        return false;
    if (admitted_prefix) {
        *converted = rooted_candidate.get();
        return true;
    }
    // Plain record membership is fully established by the field admissions.
    // A second schema walk can reject admitted error data in an any field.
    bool fields_proven = !type_nominal_record(expected) && !binary_schema_from_type(expected) &&
        !expected_map->has_spread && !expected_map->js_meta;
    FOR_EACH_MAP_FIELD(expected_map, expected_field) {
        if (!expected_field->name || !expected_field->name->str || !expected_field->type) {
            fields_proven = false;
            continue;
        }
        if (expected_field->ns || expected_field->key_kind != NAME_KEY_STRING ||
                expected_field->flags || expected_field->accessor) fields_proven = false;
        if (cow_profile_enabled()) g_cow_profile.map_admit_fields_visited++;
        Map* candidate_map = rooted_candidate.get().map;
        TypeMap* candidate_type = candidate_map ? (TypeMap*)candidate_map->type : NULL;
        ShapeEntry* candidate_field = map_find_shape_entry(candidate_type,
            expected_field->name->str, expected_field->name->length);
        if (!candidate_field) {
            // Absence is permitted without inventing a null-valued stored key.
            if (expected_field->is_optional) continue;
            return false;
        }
        if (candidate_type->nominal || candidate_type->js_meta || candidate_field->ns ||
                candidate_field->key_kind == NAME_KEY_PRIVATE ||
                candidate_field->flags || candidate_field->accessor) fields_proven = false;

        rooted_field.set(_map_read_field(candidate_field, candidate_map->data));
        Item field_converted = ItemNull;
        if (!runtime_type_admit_value_env(rooted_field.get(), expected_field->type,
                env, &field_converted)) {
            return false;
        }
        rooted_converted.set(field_converted);

        candidate_map = rooted_candidate.get().map;
        candidate_type = candidate_map ? (TypeMap*)candidate_map->type : NULL;
        candidate_field = map_find_shape_entry(candidate_type,
            expected_field->name->str, expected_field->name->length);
        if (!candidate_field || !candidate_field->type) return false;
        LaneStorageDesc expected_lane = {};
        LaneStorageDesc candidate_lane = {};
        bool expected_native_lane = shape_entry_uses_native_lane(expected_field,
            &expected_lane);
        bool candidate_native_lane = shape_entry_uses_native_lane(candidate_field,
            &candidate_lane);
        bool value_changed = rooted_converted.get().item != rooted_field.get().item;
        // A dynamic ANY field can hold the right value while retaining a
        // different packed width/offset. Direct MIR reads use the admitted
        // contract's layout, so publish that layout instead of accepting the
        // value-only match and letting later fields be read at the wrong byte.
        bool semantic_reification = !lambda_type_contract_semantically_compatible(
            candidate_field->type, expected_field->type);
        bool storage_reification = candidate_field->byte_offset != expected_field->byte_offset ||
            shape_entry_storage_type_id(candidate_field) !=
                shape_entry_storage_type_id(expected_field);
        if (candidate_native_lane != expected_native_lane) storage_reification = true;
        if (candidate_native_lane && expected_native_lane &&
                (candidate_lane.kind != expected_lane.kind ||
                    candidate_lane.byte_size != expected_lane.byte_size ||
                    candidate_lane.nullable != expected_lane.nullable ||
                    candidate_lane.base_contract != expected_lane.base_contract)) {
            storage_reification = true;
        }
        bool needs_reification = semantic_reification || storage_reification ||
            (expected_native_lane && !candidate_native_lane);
        if (!value_changed && !needs_reification) continue;

        if (needs_reification) {
            // `fn_map_set` deliberately widens an int back into a float slot.
            // Boundary admission instead changes the detached candidate shape so
            // the stored field's observable tag satisfies the named contract.
            // The nullable case also changes its physical carrier even though
            // the source int already satisfies the optional semantic contract.
            // Repeated structural admission must reuse a layout, rather than
            // retain a private field chain in the runtime pool on every call.
            Input* tree = runtime_shape_tree();
            TypeMap* target = tree ? type_tree_retype_contract(tree, candidate_type,
                candidate_field, expected_field->type) : NULL;
            bool moved = target ? container_move_to_type((void**)&candidate_map->type,
                &candidate_map->data, &candidate_map->data_cap, (Container*)candidate_map,
                candidate_type, target, candidate_field, rooted_converted.get(), 0)
                : map_rebuild_for_type_change((void**)&candidate_map->type,
                    &candidate_map->data, &candidate_map->data_cap, LMD_TYPE_MAP,
                    (Container*)candidate_map, candidate_field, expected_field->type,
                    rooted_converted.get());
            if (!moved) return false;
        } else {
            String* field_name = heap_create_name(expected_field->name->str,
                expected_field->name->length);
            if (!field_name) return false;
            rooted_field.set({.item = s2it(field_name)});
            fn_map_set(rooted_candidate.get(), rooted_field.get(), rooted_converted.get());
        }
    }

    // relation_proven means every field already passed the structural semantic
    // relation; the loop above owns the conversion proof and a graph-wide
    // validator would rescan unchanged child maps.
    // dependent structural fields have already passed the env-aware walk.
    // Rechecking their unbound descriptors outside that environment rejects
    // valid selections; nominal identity/constraints still need their check.
    bool dependent_fields_proven = runtime_contract_uses_binder(expected) &&
        !type_nominal_record(expected) && !binary_schema_from_type(expected);
    if (!relation_proven && !fields_proven && !dependent_fields_proven &&
            !lambda_type_matches(rooted_candidate.get(), expected)) return false;
    Map* admitted = rooted_candidate.get().map;
    // The loop converts each field where it lies; fields written in another
    // order still sit at other offsets, so the contract's layout is reached
    // only by moving them (D4.2.5).
    TypeMap* reified = (TypeMap*)admitted->type;
    MapContractRelation final_relation = lambda_map_contract_relation(reified, expected_map);
    // the buffer's real size: a zero cap means the current type's byte size
    int64_t data_size = admitted->data_cap > 0 ? admitted->data_cap : reified->byte_size;
    if (final_relation == MAP_CONTRACT_NEEDS_REIFICATION ||
            (final_relation == MAP_CONTRACT_STORAGE_COMPATIBLE &&
             reified->length > expected_map->length)) {
        if (!map_relayout_to_contract(admitted, expected_map)) return false;
    } else if (data_size >= expected_map->byte_size && (relation_proven ||
            (final_relation == MAP_CONTRACT_STORAGE_COMPATIBLE &&
             reified->length == expected_map->length))) {
        // Reification constructed the expected lane layout field by field; use
        // the canonical contract descriptor so later exact admissions remain
        // O(1) instead of validating this freshly converted root again. A root
        // that ends storage-compatible with no open extras adopts it too
        // (D4.2.5): kept on its private copy, every typed write missed the
        // direct store's shape guard and took the checked setter (LR07-44).
        admitted->data_cap = (int)data_size;
        admitted->type = expected_map;
    }
    *converted = rooted_candidate.get();
    return true;
}

// A plain unary `T[]` -- spelled as the array operator or as the homogeneous
// TypeArray carrier (`nested`, no per-slot tuple patterns) -- constrains only
// its elements: the validator checks a TypeArray's length for tuple patterns
// alone, and a refined contract keeps its constrained wrapper here. A counted
// `T[n]` qualifies too: admission checks its lengths up front
// (lambda_array_value_meets_counts). Once every element is admitted under T,
// the whole-array validator walk only repeats that proof, deeply, through
// every nested element graph (T27-1). Missing the
// TypeArray spelling sent every empty `[]` bound to a declared `int[]` or
// `Node[]` field through a full validator setup.
bool lambda_array_contract_is_plain(Type* expected) {
    Type* outer = runtime_boundary_unwrap_type(expected);
    if (!outer) return false;
    if (outer->type_id == LMD_TYPE_TYPE && outer->kind == TYPE_KIND_UNARY) {
        return ((TypeUnary*)outer)->op == OPERATOR_ARRAY;
    }
    if (outer == &TYPE_ARRAY || outer == &TYPE_LIST ||
            (outer->type_id != LMD_TYPE_ARRAY && outer->type_id != LMD_TYPE_ARRAY_NUM)) {
        return false;
    }
    TypeArray* homogeneous = (TypeArray*)outer;
    return homogeneous->nested && !homogeneous->item_patterns;
}

static bool runtime_type_admit_array_env_impl(Item value, Type* expected, RuntimeTypeEnv* env,
        Item* converted);

// S11.1.6v2/S2.5.6: an annotation checks a list without changing its kind. When
// admission packs or rebuilds the list, the fresh container inherits the bit.
static bool runtime_type_admit_array_env(Item value, Type* expected, RuntimeTypeEnv* env,
        Item* converted) {
    bool is_list = item_is_list(value);
    if (!runtime_type_admit_array_env_impl(value, expected, env, converted)) return false;
    if (is_list) {
        TypeId type_id = get_type_id(*converted);
        if (type_id == LMD_TYPE_ARRAY) converted->array->is_spreadable = 1;
        else if (type_id == LMD_TYPE_ARRAY_NUM) converted->array_num->is_spreadable = 1;
    }
    return true;
}

// The candidate the element-wise admission below checks and may rewrite: its
// elements, in a container the source does not share. An owned rank-one
// ArrayNum is its own flat lane, so a one-level copy presents them. A view's
// lane may be strided, and an N-D carrier's elements are its leading-axis rows while its
// `length` counts leaves (S11.1.1v3), so both present their elements, scalars
// or rows, as a fresh boxed sequence. Copying a view here is observably right:
// a view in value position is a snapshot (S9.2.2), and a `var` parameter, the
// one borrow position, never crosses a contract it would re-represent -- E207
// demands an exact argument type there.
static Item runtime_array_admission_candidate(Item value) {
    if (get_type_id(value) == LMD_TYPE_ARRAY_NUM && value.array_num &&
            (value.array_num->is_view || value.array_num->is_ndim)) {
        void* boxed = ensure_typed_array(value, LMD_TYPE_ANY);
        return boxed ? (Item){.array = (Array*)boxed} : ItemNull;
    }
    return cow_clone_one_level(value);
}

static bool runtime_type_admit_array_env_impl(Item value, Type* expected, RuntimeTypeEnv* env,
        Item* converted) {
    Type* element_type = runtime_array_contract_element(expected);
    TypeId source_type = get_type_id(value);
    bool binder_dependent = runtime_contract_uses_binder(expected);
    if (!element_type) {
        return false;
    }
    if (source_type == LMD_TYPE_RANGE) {
        // A range is array-like at the language boundary but has no mutable
        // element storage. Materialize it through the same recursive element
        // admission used for an open Array, then let the normal lane rebuild
        // establish the target representation/certificate (D4.1.1).
        Range* range = value.range;
        if (!range || range->length < 0) return false;
        RootFrame roots(3);
        Rooted<Range*> rooted_range(roots, range);
        Rooted<Array*> rooted_materialized(roots, array());
        Rooted<Item> rooted_element(roots, ItemNull);
        if (!rooted_materialized.get() || !array_reserve_append_slots(
                rooted_materialized.get(), rooted_range.get()->length)) {
            return false;
        }
        for (int64_t index = 0; index < rooted_range.get()->length; index++) {
            Range* live_range = rooted_range.get();
            Item source_element = live_range->is_char
                ? fn_chr({.item = i2it(live_range->start + index)})
                : (Item){.item = i2it(live_range->start + index)};
            rooted_element.set(source_element);
            Item admitted = ItemNull;
            if (!runtime_type_admit_value_env(rooted_element.get(), element_type,
                    env, &admitted)) {
                return false;
            }
            rooted_element.set(admitted);
            Array* materialized = rooted_materialized.get();
            array_set(materialized, materialized->length, rooted_element.get());
            materialized->length++;
        }
        return runtime_type_admit_array_env({.array = rooted_materialized.get()},
            expected, env, converted);
    }
    if (source_type != LMD_TYPE_ARRAY && source_type != LMD_TYPE_ARRAY_NUM &&
            source_type != LMD_TYPE_ELEMENT) {
        return false;
    }
    Type* semantic_element = type_field_unwrap_simple_decl(element_type);
    if (semantic_element && semantic_element->type_id == LMD_TYPE_ANY &&
            source_type == LMD_TYPE_ARRAY_NUM) {
        // `any[]` needs a boxed outer sequence: an N-D ArrayNum's scalar
        // `items` buffer would flatten its rows during a later open write.
        // Re-enter through the normal Array path so the boxed result receives
        // the same in-place boundary certificate a `var any[]` callee needs
        // to make checked writes through its caller-owned header (D4.3.3,
        // S9.2.2).
        RootFrame roots(1);
        Rooted<Item> rooted_value(roots, value);
        void* boxed = ensure_typed_array(rooted_value.get(), LMD_TYPE_ANY);
        if (!boxed) return false;
        return runtime_type_admit_array_env({.array = (Array*)boxed}, expected, env,
            converted);
    }
    if (!binder_dependent && lambda_array_rep_proves(value, expected, true)) {
        *converted = value;
        return true;
    }

    // ArrayNum's lane is an exact scalar decoder, not a hint. Once the owned
    // rank-one carrier matches the full primitive T[] contract, walking every
    // element only reconstructs the proof that the carrier already provides.
    // Keep views, shaped arrays, nullable/refined contracts, and all lane
    // conversions on the checked path in the helper.
    if (!binder_dependent && runtime_array_admit_primitive_contract(value, expected,
            converted)) return true;

    // Every path below certifies through this one interned certificate.
    // S11.1.1v3: `T[n]` is `T[]` with a fixed length, per axis -- `int[2][3]`
    // is three arrays of two. The two certificate paths above check a counted
    // contract's lengths through ARRAY_REP_CERT_COUNTED; the paths below prove
    // elements only, so each counted axis is checked here, once, and the flag
    // spares an uncounted contract the walk. A range or an `any[]` packed
    // source re-enters admission, reaching this.
    ArrayRepCert* cert = lambda_array_rep_cert_resolve(expected);
    if (!cert) return false;
    if ((cert->flags & ARRAY_REP_CERT_COUNTED) &&
            !lambda_array_value_meets_counts(value, expected)) return false;

    LambdaArrayContractInfo contract_info = {};
    ArrayNumElemType compact_type = ELEM_INT;
    bool target_has_numeric_lane = lambda_array_num_elem_type_for_contract(
        element_type, &compact_type);
    LaneStorageDesc target_lane = {};
    // A lane is a carrier proof. A literal element contract selects one value
    // out of that carrier, so it keeps the per-element admission below rather
    // than certifying the source in place (D4.3.3, D7.3.2).
    bool target_has_native_lane = lambda_type_layout_proves_contract(element_type) &&
        lambda_type_array_lane_storage_desc(element_type, &target_lane) &&
        array_native_lane_supported(&target_lane);
    if (!binder_dependent && source_type == LMD_TYPE_ARRAY && value.array &&
            !value.array->is_ndim && !value.array->is_view &&
            target_has_native_lane &&
            array_native_lane_matches_desc(value.array, &target_lane) &&
            lambda_array_contract_info(expected, &contract_info) &&
            contract_info.rank == 1) {
        // A matching producer-maintained lane is the same physical proof as
        // an ArrayNum element tag. The explicit crossing installs the full
        // contract certificate without cloning and rescanning every element
        // (D4.3.3, D2.4.3).
        lambda_array_install_rep_cert(value, cert);
        *converted = value;
        return true;
    }
    if (source_type == LMD_TYPE_ARRAY && value.array && !array_has_native_lane(value.array) &&
            !target_has_native_lane && !target_has_numeric_lane) {
        // A boxed target (including a union element) needs no replacement when
        // every admitted Item is unchanged. Publish the certificate on that
        // same carrier so later reads do not copy and revalidate its graph.
        // Element conversions still take the transactional copy path below;
        // pointer lanes and compact ArrayNum lanes both need their physical
        // rebuild, including empty numeric arrays (D4.3.3, S9.2.2).
        RootFrame roots(2);
        Rooted<Item> rooted_value(roots, value);
        Rooted<Item> rooted_element(roots, ItemNull);
        bool needs_copy = false;
        for (int64_t index = 0; index < rooted_value.get().array->length; index++) {
            rooted_element.set(item_at(rooted_value.get(), index));
            Item admitted = ItemNull;
            if (!runtime_type_admit_value_env(rooted_element.get(), element_type,
                    env, &admitted)) {
                return false;
            }
            if (admitted.item != rooted_element.get().item) {
                needs_copy = true;
                break;
            }
        }
        if (!needs_copy) {
            // Element identity alone does not prove occurrence/rank constraints.
            // A plain unary `T[]` has none: every element was just admitted
            // under T, so the whole-array validator walk only repeats that
            // proof -- deeply, through every nested element graph. prettier_ast
            // rebuilt uncertified `Doc[]` accumulators per step and paid the
            // walk each time (T27-1, D4.2.3 "on first crossing").
            if (!lambda_array_contract_is_plain(expected) &&
                    !lambda_type_matches(rooted_value.get(), expected)) {
                return false;
            }
            lambda_array_install_rep_cert(rooted_value.get(), cert);
            *converted = rooted_value.get();
            return true;
        }
    }

    // S11.1.1v3 preserves rank: an ArrayNum of rank r is exactly a rank-r
    // contract over its leaf lane -- `reshape(v, [2, 2])` is an `int[][]`,
    // never an `int[]`, whose elements would be its rows. The rows are
    // leading-axis views, but every leaf lives in one flat, exact scalar
    // lane: validate that lane directly and certify the same array without
    // breaking its reshape/write-through semantics. A rank mismatch falls
    // through and is rejected below, as `[[1]] is int[]` is false. Only a
    // dense array is its flat lane: a strided view (a transposed matrix or
    // its row) is copied below into the lane a typed read assumes.
    ArrayNumElemType leaf_type = ELEM_INT;
    if (source_type == LMD_TYPE_ARRAY_NUM && value.array_num &&
            array_num_is_dense(value.array_num) &&
            lambda_array_contract_info(expected, &contract_info) &&
            contract_info.rank == array_num_rank(value.array_num) &&
            lambda_array_num_elem_type_for_contract(contract_info.leaf_element,
                &leaf_type) &&
            value.array_num->get_elem_type() == leaf_type) {
        Type* leaf_element = runtime_boundary_unwrap_type(contract_info.leaf_element);
        RootFrame roots(2);
        Rooted<Item> rooted_value(roots, value);
        Rooted<Item> rooted_element(roots, ItemNull);
        for (int64_t index = 0; index < rooted_value.get().array_num->length; index++) {
            rooted_element.set(array_num_read_item(rooted_value.get().array_num, index));
            Item admitted = ItemNull;
            if (!runtime_type_admit_value_env(rooted_element.get(), leaf_element,
                    env, &admitted) ||
                    get_type_id(admitted) != get_type_id(rooted_element.get())) {
                return false;
            }
        }
        lambda_array_install_rep_cert(rooted_value.get(), cert);
        *converted = rooted_value.get();
        return true;
    }

    // The candidate only has to leave the source untouched while its elements
    // are admitted and replaced, which a one-level COW copy does (D5.4.2): its
    // children are shared and marked, never rewritten here. fn_mutable_value
    // deep-cloned the whole element graph instead -- every admission of an
    // uncertified `Doc[]` copied the entire document subtree (prettier_ast2).
    RootFrame roots(4);
    Rooted<Item> rooted_candidate(roots, runtime_array_admission_candidate(value));
    Rooted<Item> rooted_element(roots, ItemNull);
    Rooted<Item> rooted_converted(roots, ItemNull);
    Rooted<ArrayNum*> rooted_packed(roots, (ArrayNum*)NULL);
    TypeId candidate_type = get_type_id(rooted_candidate.get());
    if ((candidate_type != LMD_TYPE_ARRAY && candidate_type != LMD_TYPE_ARRAY_NUM &&
            candidate_type != LMD_TYPE_ELEMENT) || rooted_candidate.get().item == value.item) {
        return false;
    }

    int64_t length = rooted_candidate.get().array->length;
    for (int64_t index = 0; index < length; index++) {
        rooted_element.set(item_at(rooted_candidate.get(), index));
        Item element_converted = ItemNull;
        if (!runtime_type_admit_value_env(rooted_element.get(), element_type, env,
                &element_converted)) {
            return false;
        }
        rooted_converted.set(element_converted);
        if (rooted_converted.get().item == rooted_element.get().item) continue;

        if (get_type_id(rooted_candidate.get()) == LMD_TYPE_ARRAY_NUM ||
                array_has_native_lane(rooted_candidate.get().array)) {
            // A Float ArrayNum has no per-item tags. Reify it before publishing
            // converted elements so `3.0 -> int` cannot remain physically float.
            // A native lane holds only its own layout: the one-level clone of
            // an `int?[]` refused the `i8` or `float` its element converts to,
            // rejecting a value a boxed source admits. The target lane is
            // rebuilt below either way.
            convert_specialized_to_generic(rooted_candidate.get().array);
        }
        if (get_type_id(fn_array_set(rooted_candidate.get().array, index,
                rooted_converted.get())) == LMD_TYPE_ERROR) {
            return false;
        }
    }

    if (target_has_numeric_lane &&
            (get_type_id(rooted_candidate.get()) != LMD_TYPE_ARRAY_NUM ||
             rooted_candidate.get().array_num->get_elem_type() != compact_type)) {
        ArrayNum* packed = array_num_new(compact_type, length);
        if (!packed) return false;
        rooted_packed.set(packed);
        for (int64_t index = 0; index < length; index++) {
            Item admitted = item_at(rooted_candidate.get(), index);
            if (!array_num_store_admitted(rooted_packed.get(), index, admitted)) {
                return false;
            }
        }
        rooted_candidate.set({.array_num = rooted_packed.get()});
    }

    LaneStorageDesc lane_desc = {};
    if (lambda_type_array_lane_storage_desc(element_type, &lane_desc) &&
            array_native_lane_supported(&lane_desc) &&
            !array_native_lane_matches_desc(rooted_candidate.get().array, &lane_desc)) {
        Item rebuilt = ItemNull;
        if (!array_rebuild_native_lane(rooted_candidate.get(), &lane_desc, &rebuilt)) {
            return false;
        }
        rooted_candidate.set(rebuilt);
    }
    // every element was admitted above; only a non-plain contract adds a
    // whole-array constraint for the validator to check (T27-1)
    if (!lambda_array_contract_is_plain(expected) &&
            !lambda_type_matches(rooted_candidate.get(), expected)) return false;
    lambda_array_install_rep_cert(rooted_candidate.get(), cert);
    *converted = rooted_candidate.get();
    return true;
}

static uint32_t runtime_map_contract_cache_base(const TypeMap* candidate,
        const Type* expected) {
    uintptr_t candidate_bits = (uintptr_t)candidate >> 4;
    uintptr_t expected_bits = (uintptr_t)expected >> 4;
    uint64_t hash = (uint64_t)candidate_bits ^ ((uint64_t)expected_bits << 1);
    hash ^= hash >> 33;
    hash *= UINT64_C(0xff51afd7ed558ccd);
    hash ^= hash >> 33;
    return (uint32_t)hash & (LAMBDA_MAP_CONTRACT_CACHE_CAPACITY - 1);
}

static MapContractRelation runtime_map_contract_relation_cached(
        const TypeMap* candidate, const TypeMap* expected) {
    if (!candidate || !expected) return MAP_CONTRACT_INCOMPATIBLE;
    // An exact trusted shape is already the answer; hashing it only repeats
    // the proof every time a typed node crosses a boundary (D4.2.5).
    if (expected->is_trusted_contract &&
            (candidate == expected || candidate->verified_contract == expected))
        return MAP_CONTRACT_EXACT_TRUSTED;
    Heap* heap = context ? context->heap : NULL;
    if (!heap) return lambda_map_contract_relation(candidate, expected);

    // Map admission is a hot nested-store operation. A full table scan made a
    // larger cache slower than a miss: a compact bounded probe keeps repeated
    // typed record paths O(1) while a round-robin fallback preserves progress
    // under adversarial shape churn (D4.2.5).
    uint32_t base = runtime_map_contract_cache_base(candidate, expected);
    for (uint32_t probe = 0; probe < 8; probe++) {
        LambdaMapContractCacheEntry* entry = &heap->map_contract_cache[
            (base + probe) & (LAMBDA_MAP_CONTRACT_CACHE_CAPACITY - 1)];
        if (entry->candidate == candidate && entry->expected == expected) {
            if (cow_profile_enabled()) {
                g_cow_profile.map_admit_relation_cache_hits++;
            }
            return (MapContractRelation)entry->relation;
        }
        if (!entry->candidate) {
            if (cow_profile_enabled()) g_cow_profile.map_admit_relation_cache_misses++;
            MapContractRelation relation = lambda_map_contract_relation(candidate, expected);
            entry->candidate = candidate;
            entry->expected = expected;
            entry->relation = (uint8_t)relation;
            return relation;
        }
    }

    if (cow_profile_enabled()) g_cow_profile.map_admit_relation_cache_misses++;
    MapContractRelation relation = lambda_map_contract_relation(candidate, expected);
    uint32_t slot = heap->map_contract_cache_next++ %
        LAMBDA_MAP_CONTRACT_CACHE_CAPACITY;
    heap->map_contract_cache[slot].candidate = candidate;
    heap->map_contract_cache[slot].expected = expected;
    heap->map_contract_cache[slot].relation = (uint8_t)relation;
    return relation;
}

// A union has no shared packed layout, so it preserves the carrier of the
// selected member.  When a map already has the exact or storage-compatible
// layout of one trusted arm, that shape is the admission proof; recursively
// walking its fields would only re-establish an invariant maintained by every
// map write.  Arms that need reification or contain an incompatible field stay
// on the full validator path (D4.2.5, D7.3.2-D7.3.3).
enum UnionMapProofKind { UNION_MAP_EXACT_PROOF, UNION_MAP_STORAGE_PROOF, UNION_MAP_SEMANTIC_PROOF };

static bool runtime_union_map_proves(TypeMap* candidate, Type* expected,
        UnionMapProofKind proof, int depth = 0) {
    expected = runtime_boundary_unwrap_type(expected);
    if (!candidate || !expected || depth > 64) return false;
    if (lambda_type_is_union(expected)) {
        TypeBinary* binary = (TypeBinary*)expected;
        return runtime_union_map_proves(candidate, binary->left, proof, depth + 1) ||
            runtime_union_map_proves(candidate, binary->right, proof, depth + 1);
    }
    if (expected->type_id != LMD_TYPE_MAP || expected == &TYPE_MAP ||
            !((TypeMap*)expected)->is_trusted_contract) return false;
    if (proof == UNION_MAP_EXACT_PROOF)
        return candidate == (TypeMap*)expected || candidate->verified_contract == (TypeMap*)expected;
    if (proof == UNION_MAP_STORAGE_PROOF) {
        MapContractRelation relation = runtime_map_contract_relation_cached(candidate, (TypeMap*)expected);
        return relation == MAP_CONTRACT_EXACT_TRUSTED || relation == MAP_CONTRACT_STORAGE_COMPATIBLE;
    }
    // This certificate is semantic only. Immutable scalar-field domains can
    // preserve a completed union validation without claiming any arm's offsets.
    // Mutable/erased nested layouts and value-dependent terms retain deep checks.
    if (!typemap_is_shared_shape(candidate) || candidate->has_spread || candidate->js_meta ||
            type_nominal_record(candidate) || type_nominal_record(expected)) return false;
    FOR_EACH_MAP_FIELD((TypeMap*)expected, wanted) {
        if (!wanted->name || wanted->ns || wanted->flags || wanted->accessor ||
                wanted->key_kind != NAME_KEY_STRING) return false;
        ShapeEntry* actual = typemap_hash_lookup(candidate, wanted->name->str, (int)wanted->name->length);
        if (!actual) {
            if (wanted->is_optional) continue;
            return false;
        }
        if (actual->ns || actual->flags || actual->accessor ||
                actual->key_kind != NAME_KEY_STRING || (actual->is_optional && !wanted->is_optional)) return false;
        Type* domain = runtime_boundary_unwrap_type(actual->type);
        bool scalar = domain && domain->type_id > LMD_TYPE_RAW_POINTER &&
            domain->type_id < LMD_TYPE_CONTAINER && is_global_simple_type(domain);
        if ((!scalar && domain != &TYPE_ANY) ||
                !lambda_type_contract_is_subtype(domain, wanted->type)) return false;
    }
    return true;
}

// D4.2.5: a current trusted layout proves membership in its own union
// arm. No relation lookup, semantic validation or shape change is needed.
bool lambda_map_exact_union_arm(Item value, Type* expected) {
    if (get_type_id(value) != LMD_TYPE_MAP || !value.map ||
            !lambda_type_is_union(runtime_boundary_unwrap_type(expected))) return false;
    TypeMap* candidate = (TypeMap*)value.map->type;
    return candidate && typemap_ptr_is_plausible(candidate) &&
        runtime_union_map_proves(candidate, expected, UNION_MAP_EXACT_PROOF);
}

static LambdaMapContractCacheEntry* runtime_union_map_cache_entry(Heap* heap,
        TypeMap* candidate, Type* expected, bool* found) {
    uint32_t base = runtime_map_contract_cache_base(candidate, expected);
    for (uint32_t probe = 0; probe < 8; probe++) {
        LambdaMapContractCacheEntry* entry = &heap->map_contract_cache[
            (base + probe) & (LAMBDA_MAP_CONTRACT_CACHE_CAPACITY - 1)];
        if (entry->candidate == candidate && entry->expected == expected) {
            *found = true;
            return entry;
        }
        if (!entry->candidate) { *found = false; return entry; }
    }
    *found = false;
    return &heap->map_contract_cache[heap->map_contract_cache_next++ % LAMBDA_MAP_CONTRACT_CACHE_CAPACITY];
}

static bool runtime_union_map_admission_proves_cached(TypeMap* candidate, Type* expected) {
    Heap* heap = context ? context->heap : NULL;
    // private descriptors can retag in place, so their identity cannot key a proof.
    bool cacheable = heap && typemap_is_shared_shape(candidate);
    bool found = false;
    LambdaMapContractCacheEntry* entry = cacheable
        ? runtime_union_map_cache_entry(heap, candidate, expected, &found) : NULL;
    if (found) {
        if (cow_profile_enabled()) g_cow_profile.union_map_rep_cache_hits++;
        if (entry->relation == MAP_CONTRACT_UNION_SEMANTIC_PROVEN) {
            if (cow_profile_enabled()) g_cow_profile.union_map_semantic_cache_hits++;
            return true;
        }
        return entry->relation == MAP_CONTRACT_UNION_MEMBER_PROVEN;
    }
    if (cow_profile_enabled()) g_cow_profile.union_map_rep_cache_misses++;
    bool proven = runtime_union_map_proves(candidate, expected, UNION_MAP_EXACT_PROOF) ||
        runtime_union_map_proves(candidate, expected, UNION_MAP_STORAGE_PROOF);
    if (entry) *entry = {candidate, expected, (uint8_t)(proven
        ? MAP_CONTRACT_UNION_MEMBER_PROVEN : MAP_CONTRACT_UNION_MEMBER_UNPROVEN)};
    return proven;
}


bool lambda_type_try_admit(Item value, Type* expected, Type** env, Item* converted) {
    RootFrame roots(1);
    Rooted<Item> source(roots, value);
    RuntimeTypeEnv view = {env, NULL, NULL, 0};
    return runtime_type_admit_value_env(source.get(), expected, env ? &view : NULL, converted);
}

static bool runtime_type_admit_value_env(Item value, Type* expected, RuntimeTypeEnv* env,
        Item* converted) {
    if (!converted) return false;
    if (expected && expected->type_id == LMD_TYPE_TYPE &&
            expected->kind == TYPE_KIND_BINDER) {
        return runtime_type_admit_binder(value, (TypeBinder*)expected, env, converted);
    }
    if (expected && expected->type_id == LMD_TYPE_TYPE &&
            expected->kind == TYPE_KIND_BOUND_REF) {
        TypeBoundRef* ref = (TypeBoundRef*)expected;
        Type* resolved = runtime_bound_reference(ref, env);
        return resolved && runtime_type_admit_value_env(value, resolved, env, converted);
    }
    expected = runtime_boundary_unwrap_type(expected, env);
    if (!expected) return false;
    // The bare string singleton cannot convert or refine a string value.
    if (expected == &TYPE_STRING && get_type_id(value) == LMD_TYPE_STRING) {
        *converted = value;
        return true;
    }
    // T27-4: `any` admits every non-error value unchanged (lambda_type_matches
    // answers true at once); the numeric, array and map probes below only
    // rediscovered that on every open leaf store, e.g. richards'
    // `w.tasks[tid].pp = ...` below an untyped `array` field. Errors keep the
    // full path, whose answer depends on the contract accepting error.
    if (expected->type_id == LMD_TYPE_ANY && get_type_id(value) != LMD_TYPE_ERROR) {
        *converted = value;
        return true;
    }
    if (lambda_type_is_union(expected) && cow_profile_enabled())
        g_cow_profile.union_admit_calls++;
    if (get_type_id(value) != LMD_TYPE_ERROR && lambda_type_accepts_error(expected)) {
        // S11.4.6v4: membership in T | E cannot bypass T's conversion/reification.
        Type* normal = lambda_type_normal_admission_contract(
            context ? context->pool : NULL, expected);
        if (!normal) return false;
        if (normal != expected)
            return runtime_type_admit_value_env(value, normal, env, converted);
    }
    bool binder_dependent = runtime_contract_uses_binder(expected);
    TypeId value_type = get_type_id(value);
    if (!binder_dependent && (value_type == LMD_TYPE_MAP ||
            value_type == LMD_TYPE_ARRAY || value_type == LMD_TYPE_ARRAY_NUM) &&
            lambda_value_rep_proves_contract(value, expected)) {
        if (get_type_id(value) == LMD_TYPE_MAP && cow_profile_enabled()) {
            g_cow_profile.map_admit_calls++;
            Type* arm = runtime_boundary_nonnull_map_arm(expected);
            if (arm && value.map->type == arm && ((TypeMap*)arm)->is_trusted_contract)
                g_cow_profile.map_admit_exact_shape_hits++;
            else {
                g_cow_profile.map_admit_storage_compatible_hits++;
                g_cow_profile.map_admit_readonly_validations++;
            }
        }
        // Maintained shapes/certificates include contract and carrier facts;
        // raw writes invalidate them before publishing (D2.4.3).
        *converted = value;
        return true;
    }
    if (!binder_dependent && get_type_id(value) == LMD_TYPE_MAP && value.map &&
            lambda_type_is_union(expected)) {
        TypeMap* candidate = (TypeMap*)value.map->type;
        if (candidate && typemap_ptr_is_plausible(candidate) &&
                runtime_union_map_admission_proves_cached(candidate, expected)) {
            *converted = value;
            return true;
        }
    }

    LambdaNumericKind source_kind = lambda_numeric_kind_from_item(value);
    // S11.1.6v2: `T?` is `T | null`, so a nullable numeric contract admits a
    // non-null number exactly as its base does -- the base's boundary picks the
    // representation, as the JIT's nullable F64 lane does (S11.4.5, D4.2.6).
    // Membership alone kept `5` an int in a `float?` binding on T0 while the
    // JIT stored 5.0. This covers the two native nullable lanes, `int?` and
    // `float?`, whose MIR carriers re-represent; the sized and wide optionals
    // keep membership, as their MIR carriers do. A value already of the base's
    // kind needs no re-representation either.
    Type* numeric_contract = expected;
    if (source_kind != LAMBDA_NUM_INVALID) {
        bool nullable = false;
        Type* base = lambda_type_nullable_lane_base(expected, &nullable);
        LambdaNumericKind base_kind = nullable && base
            ? lambda_numeric_kind_from_type(base) : LAMBDA_NUM_INVALID;
        if ((base_kind == LAMBDA_NUM_INT || base_kind == LAMBDA_NUM_FLOAT) &&
                base_kind != source_kind) {
            numeric_contract = base;
        }
    }
    LambdaNumericKind target_kind = lambda_numeric_kind_from_type(numeric_contract);
    if (source_kind != LAMBDA_NUM_INVALID && target_kind != LAMBDA_NUM_INVALID &&
            target_kind != LAMBDA_NUM_INTEGER) {
        // A declared concrete numeric boundary establishes the destination
        // representation, even when membership would accept the source tag.
        // Checking lambda_type_matches first left an int-tagged value at a
        // float boundary, after which a native float body could unbox it as
        // the wrong physical lane.
        if (!lambda_numeric_boundary_admit(value, numeric_contract, converted)) return false;
        // S11.2.1: a literal contract then admits its one value only; the
        // carrier admission alone let `x: 1` take any int (LR03-11)
        Item literal;
        if (lambda_literal_contract_value(numeric_contract, &literal)) {
            return fn_eq(*converted, literal) == BOOL_TRUE;
        }
        return true;
    }

    // An array annotation is a complete rank-and-element contract, not a
    // TypeId comparison. Route it before generic membership can erase a named
    // record layout or accept a matching leaf lane at the wrong rank.
    LambdaArrayContractInfo array_info = {};
    if (lambda_array_contract_info(expected, &array_info)) {
        return runtime_type_admit_array_env(value, expected, env, converted);
    }

    // A trusted compiler-built map contract is an admission certificate only
    // when the candidate carries that exact TypeMap. Dynamic and JS-created
    // shapes still take the validator/conversion path even if their bytes line up.
    //
    // The named contract is reached through its non-null arm: `N?` is a
    // TypeUnary whose OWN type_id is LMD_TYPE_TYPE, so testing the wrapper hid
    // the map arm and the value fell through to the lambda_type_matches
    // shortcut below -- structurally admitted, never reified. A self-referential
    // record is necessarily optional (its recursion terminates on null), so the
    // whole graph kept the literal's packed layout while direct field reads
    // addressed it with the contract's byte offsets (D4.2.5).
    Type* expected_map_contract = runtime_boundary_nonnull_map_arm(expected);
    if (get_type_id(value) == LMD_TYPE_MAP && expected_map_contract) {
        if (cow_profile_enabled()) g_cow_profile.map_admit_calls++;
        TypeMap* expected_map = (TypeMap*)expected_map_contract;
        if (binder_dependent) {
            return runtime_type_admit_map_env(value, expected_map_contract, env,
                converted);
        }
        TypeMap* candidate_map = value.map ? (TypeMap*)value.map->type : NULL;
        if (candidate_map && typemap_ptr_is_plausible(candidate_map)) {
            MapContractRelation relation = runtime_map_contract_relation_cached(
                candidate_map, expected_map);
            if (relation == MAP_CONTRACT_STORAGE_COMPATIBLE) {
                if (cow_profile_enabled()) {
                    g_cow_profile.map_admit_storage_compatible_hits++;
                    g_cow_profile.map_admit_readonly_validations++;
                }
                // The candidate shape is maintained by every map write: a
                // type-changing store retags or rebuilds its ShapeEntry before
                // publishing the value. Once every field has the same semantic
                // contract and physical lane as the expected shape, rescanning
                // the packed value through the schema validator only repeats
                // the proof already made by the shape relation.
                if (expected_map->is_trusted_contract &&
                        candidate_map->nominal == expected_map->nominal) {
                    RootFrame roots(1);
                    Rooted<Item> candidate(roots, cow_prepare_write(value));
                    if (get_type_id(candidate.get()) != LMD_TYPE_MAP) return false;
                    Map* map = candidate.get().map;
                    if (candidate_map->length > expected_map->length) {
                        if (!map_relayout_to_contract(map, expected_map)) return false;
                    } else {
                        // the lanes already match; only the descriptor changes.
                        if (!map->data_cap) map->data_cap = (int)candidate_map->byte_size;
                        map->type = expected_map;
                    }
                    *converted = candidate.get();
                    return true;
                }
                *converted = value;
                return true;
            }
            if (relation == MAP_CONTRACT_NEEDS_REIFICATION ||
                    relation == MAP_CONTRACT_INCOMPATIBLE) {
                if (cow_profile_enabled()) g_cow_profile.map_admit_reifications++;
                // The static relation deliberately rejects erased `any` fields,
                // but the runtime value may still satisfy the named contract.
                // Route that conservative result through field admission rather
                // than letting the generic validator accept a physically
                // incompatible shape that direct MIR reads would misaddress.
                return runtime_type_admit_map_env(value, expected_map_contract, env,
                    converted, relation == MAP_CONTRACT_NEEDS_REIFICATION);
            }
        }
    }

    // Preserve an already conforming union member rather than arbitrarily
    // re-representing it through an earlier union arm.
    bool union_map_validation = !binder_dependent && get_type_id(value) == LMD_TYPE_MAP &&
        value.map && lambda_type_is_union(expected);
    if (union_map_validation && cow_profile_enabled()) g_cow_profile.union_map_deep_validations++;
    if (!binder_dependent && lambda_type_matches(value, expected)) {
        if (union_map_validation && context && context->heap) {
            TypeMap* candidate = (TypeMap*)value.map->type;
            if (runtime_union_map_proves(candidate, expected, UNION_MAP_SEMANTIC_PROOF)) {
                bool found = false;
                LambdaMapContractCacheEntry* entry = runtime_union_map_cache_entry(
                    context->heap, candidate, expected, &found);
                *entry = {candidate, expected, MAP_CONTRACT_UNION_SEMANTIC_PROVEN};
            }
        }
        *converted = value;
        return true;
    }

    if (expected->type_id == LMD_TYPE_TYPE && expected->kind == TYPE_KIND_BINARY &&
            ((TypeBinary*)expected)->op == OPERATOR_UNION) {
        TypeBinary* union_type = (TypeBinary*)expected;
        return runtime_type_admit_value_env(value, union_type->left, env, converted) ||
            runtime_type_admit_value_env(value, union_type->right, env, converted);
    }

    if (source_kind != LAMBDA_NUM_INVALID && target_kind != LAMBDA_NUM_INVALID) {
        // A numeric pair reached this DEFERRED boundary but cannot be represented
        // exactly in the target contract. Do not let type-directional membership
        // turn that failed conversion into a truncating native unbox.
        return lambda_numeric_boundary_admit(value, expected, converted);
    }

    if (expected->type_id == LMD_TYPE_MAP) {
        return runtime_type_admit_map_env(value, expected, env, converted);
    }
    return false;
}

// Resolve a field in a freshly installed shape. A ShapeEntry created from an
// unpooled key carries NAME_ID_NONE, so probing by NameId alone can miss even
// though the field is right there — and the callers below then fall back to the
// entry from the *previous* shape, which map_rebuild_for_type_change cannot find
// in the chain it is rebuilding and therefore silently skips, losing the write.
// Same two-probe rule as js_named_fast_lookup: identity first, byte seam second.
static ShapeEntry* map_resolve_entry_in_shape(TypeMap* shape, NameRef key_ref,
        const char* key_cstr, size_t key_len, Target* ns = NULL) {
    if (!shape) return NULL;
    if (key_ref && property_key_id(key_ref) != NAME_ID_NONE) {
        ShapeEntry* hit = typemap_hash_lookup_by_name_id(shape,
            property_key_id(key_ref), property_key_hash(key_ref));
        if (hit && target_equal(hit->ns, ns)) return hit;
    }
    return map_find_shape_entry(shape, key_cstr, key_len, ns);
}

static ShapeEntry* map_detach_shared_ctor_shape_for_type(Item map_item,
        TypeMap** map_type_slot, void** type_slot, const char* key_cstr,
        size_t key_len, NameRef key_ref, ShapeEntry* entry, TypeId value_type, Target* ns = NULL) {
    // constructor pre-shapes and their JS transitions belong to Map storage.
    if (get_type_id(map_item) != LMD_TYPE_MAP) return entry;
    if (!map_type_slot || !*map_type_slot || !entry || !entry->type) return entry;
    TypeId field_type = entry->type->type_id;
    if (!map_shared_ctor_shape_should_detach_for_type(*map_type_slot, field_type, value_type)) {
        return entry;
    }
    NameId operation_name_id = key_ref ? property_key_id(key_ref) : NAME_ID_NONE;
    bool js_active = js_realm_runtime_has_input();
    // a Lambda context may have a JS capsule before its Input exists; use
    // the Lambda pool until that realm can own transitions (D6.4.1).
    TypeMap* transition = js_active ? js_typemap_transition_for_type(map_item, entry,
        operation_name_id, value_type) : NULL;
    if (transition) {
        *map_type_slot = transition;
        if (type_slot) *type_slot = transition;
        ShapeEntry* refreshed = map_resolve_entry_in_shape(transition, key_ref,
            key_cstr, key_len, ns);
        if (refreshed) return refreshed;
    }
    TypeMap* clone = js_active ? js_typemap_clone_for_mutation_pub(map_item)
        : map_clone_typemap_for_mutation(map_item.map, context->pool);
    if (!clone) return NULL;
    *map_type_slot = clone;
    if (type_slot) *type_slot = clone;
    // Ordinary Input and runtime strings use the id-less byte seam; identity
    // keys recover the cloned slot by NameId.
    ShapeEntry* refreshed = map_resolve_entry_in_shape(clone, key_ref,
        key_cstr, key_len, ns);
    if (refreshed) return refreshed;
    // The clone installed itself on the map, so the pre-detach entry is no
    // longer in the live chain. Returning it anyway is what silently dropped a
    // width-changing store: map_rebuild_for_type_change matches the changed
    // field by pointer and simply skips one it cannot find. Fail loudly instead
    // — the caller turns NULL into an error rather than a wrong answer.
    log_error("map_detach: '%.*s' not found in detached shape %p",
        (int)key_len, key_cstr ? key_cstr : "", (void*)clone);
    return NULL;
}

// keep ordinary setters free of descriptor arguments and hint branches while
// sharing the mutation body with resolved stores; an out-of-line adapter made
// every existing fn_map_set pay for the five-argument general entry.
static inline __attribute__((always_inline)) Item map_set_impl(Item map_item, Item key, Item value,
        const TypeMap* expected_shape, ShapeEntry* resolved_field) {
    if (item_is_list(value)) {
        // a field or attribute stores the list's array image (S2.5.6); the
        // copy is a safepoint, so the owner and key stay rooted across it
        RootFrame roots(2);
        Rooted<Item> rooted_map(roots, map_item);
        Rooted<Item> rooted_key(roots, key);
        Item image = slot_image(value);
        return fn_map_set(rooted_map.get(), rooted_key.get(), image);
    }
    if (get_type_id(key) == LMD_TYPE_STRING) {
        String* name = key.get_string();
        if (!utf8_key_is_canonical(name->chars, name->len)) {
            resolved_field = NULL;
            name = heap_create_name(name->chars, name->len);
            if (!name) return ItemError;
            key.item = s2it(name);
        }
    }
    Target* key_ns = get_type_id(key) == LMD_TYPE_SYMBOL
        ? symbol_lambda_namespace(key.get_safe_symbol()) : NULL;
    TypeId map_type_id = get_type_id(map_item);

    // VMap: in-place mutation via vtable
    if (map_type_id == LMD_TYPE_VMAP) {
        // VMap backing storage is lazy for host wrappers; route all writes
        // through the public setter so ordinary maps allocate on first write.
        return vmap_set(map_item, key, value);
    }

    // support both Map and Element (Element has map-like attributes)
    TypeMap* map_type = NULL;
    void** type_slot = NULL;
    void** data_slot = NULL;
    int* cap_slot = NULL;

    if (map_type_id == LMD_TYPE_MAP) {
        Map* mp = map_item.map;
        if (!mp) { log_error("fn_map_set: null map"); return ItemError; }
        if (mp->is_static) { log_error("fn_map_set: cannot mutate static map"); return ItemError; }
        type_slot = &mp->type;
        data_slot = &mp->data;
        cap_slot = &mp->data_cap;
    } else if (false) {
        Object* obj = map_item.object;
        if (!obj) { log_error("fn_map_set: null object"); return ItemError; }
        if (obj->is_static) { log_error("fn_map_set: cannot mutate static object"); return ItemError; }
        type_slot = &obj->type;
        data_slot = &obj->data;
        cap_slot = &obj->data_cap;
    } else if (map_type_id == LMD_TYPE_ELEMENT) {
        Element* el = (Element*)map_item.container;
        if (!el) { log_error("fn_map_set: null element"); return ItemError; }
        if (el->is_static) { log_error("fn_map_set: cannot mutate static element"); return ItemError; }
        type_slot = &el->type;
        data_slot = &el->data;
        cap_slot = &el->data_cap;
    } else {
        log_error("fn_map_set: not a map or element (type=%d)", map_type_id);
        return ItemError;
    }

    map_type = (TypeMap*)*type_slot;
    if (!map_type) {
        log_error("fn_map_set: no shape");
        return ItemError;
    }

    // get key text; Lambda strings/symbols are length-bearing even when their
    // chars are NUL-terminated, and JS property names may contain any byte.
    const char* key_cstr = NULL;
    size_t key_len = 0;
    String* key_string = NULL;
    TypeId key_type = get_type_id(key);
    if (key_type == LMD_TYPE_STRING) {
        key_string = key.get_safe_string();
        key_cstr = key_string ? key_string->chars : NULL;
        key_len = key_string ? key_string->len : 0;
    } else if (key_type == LMD_TYPE_SYMBOL) {
        Symbol* sym = key.get_safe_symbol();
        key_cstr = sym ? sym->chars : NULL;
        key_len = sym ? sym->len : 0;
    } else {
        log_error("fn_map_set: key must be string or symbol");
        return ItemError;
    }
    if (!key_cstr) {
        log_error("fn_map_set: null key string");
        return ItemError;
    }
    if (!map_type->shape) {
        if (map_extend_open_shape(map_item, key, value)) return ItemNull;
        log_error("fn_map_set: unable to create field '%s'", key_cstr);
        return ItemError;
    }
    NameRef key_ref = key_type == LMD_TYPE_STRING &&
        string_is_pooled(key_string) ? key_string : NULL;
    NameId key_id = key_ref ? property_key_id(key_ref) : NAME_ID_NONE;
    bool identity_key = key_ref && property_key_requires_identity(key_ref);

    // find field in shape
    TypeId value_type = get_type_id(value);
    ShapeEntry* entry = map_type->shape;
    // A1: the hash table answers a plain Lambda string key, so a member write
    // no longer walks every field; building an n-key map was O(n²) on these
    // lookups alone (LR03-38). A hit is the field. A miss is final only on a
    // tree node, whose table holds every field by construction (D3.4.3); a
    // private type can gain entries its table never saw (elmt_put), so it
    // keeps the walk, as JS shapes and identity keys do.
    bool table_answers = !identity_key && !map_type->js_meta &&
        map_type == expected_shape && resolved_field &&
        resolved_field->key_kind == NAME_KEY_STRING && target_equal(resolved_field->ns, key_ns);
    if (table_answers) entry = resolved_field;
    if (!table_answers && !identity_key && !map_type->js_meta && key_len <= INT_MAX &&
            typemap_hash_is_usable(map_type)) {
        ShapeEntry* hit = typemap_hash_lookup(map_type, key_cstr, (int)key_len);
        if (hit ? hit->key_kind == NAME_KEY_STRING && target_equal(hit->ns, key_ns) : map_type->is_transition_shared_shape) {
            table_answers = true;
            entry = hit;
        }
    }
    while (entry) {
        bool name_matches = false;
        if (identity_key) {
            // Symbol/private diagnostic bytes are not property identity.
            name_matches = entry->name_id != NAME_ID_NONE && entry->name_id == key_id;
        } else if (entry->key_kind == NAME_KEY_STRING) {
            // Ordinary Input fields have no NameId, so this is the explicit
            // byte-confirmation seam; pointer equality is never identity.
            name_matches = shape_field_name_equals(entry, key_cstr, key_len);
        }
        if (name_matches && target_equal(entry->ns, key_ns)) {
            if (entry->byte_offset < 0) {
                log_error("fn_map_set: attempted store to virtual shape field");
                return ItemError;
            }
            // arena-owned elements cannot trace replacement GC values;
            // attribute overrides need the same roots as initial stores.
            if (map_type_id == LMD_TYPE_ELEMENT && context &&
                    context->ui_mode && context->arena &&
                    !ui_prepare_element_field(&value)) return ItemError;
            if (map_type_id == LMD_TYPE_MAP &&
                    map_ctor_offset_is_reserved(map_item.map, entry->byte_offset)) {
                // An RHS, parameter initializer or inherited setter can publish
                // another key first. Reserve storage without preordering creation.
                bool published_after = false;
                for (ShapeEntry* next = typemap_next_field(map_type, entry); next;
                        next = typemap_next_field(map_type, next)) {
                    if (!map_ctor_offset_is_reserved(map_item.map, next->byte_offset)) {
                        published_after = true;
                        break;
                    }
                }
                if (published_after) {
                    map_type = js_typemap_clone_for_mutation_pub(map_item);
                    if (!map_type) return ItemError;
                    *type_slot = map_type;
                    entry = map_resolve_entry_in_shape(map_type, key_ref, key_cstr, key_len, key_ns);
                    if (!entry) return ItemError;
                    typemap_move_field_to_end(map_type, entry);
                }
            }
            // A typed field's contract is richer than the value's TypeId.
            // Reinstalling a certified T[] must not retag it as open array.
            if (typemap_verified_contract(map_type)) {
                if (!lambda_value_rep_proves_contract(value, entry->type)) {
                    // raw writes revoke a richer field proof even when its
                    // coarse tag stays MAP/ARRAY (D3.4.5).
                    return container_retype_field(map_item.container, map_type_id, type_slot,
                        data_slot, cap_slot, entry, value) ? ItemNull : ItemError;
                }
                if (map_type_id == LMD_TYPE_MAP) {
                    map_ctor_initialize_offset(map_item.map, entry->byte_offset);
                }
                void* field_ptr = (char*)*data_slot + entry->byte_offset;
                if (!map_shape_field_store_native_lane(field_ptr, entry, value)) {
                    map_field_store(field_ptr, value, shape_entry_storage_type_id(entry));
                }
                return ItemNull;
            }
            TypeId field_type = entry->type->type_id;
            bool plain_shape = map_shape_has_plain_storage(map_item, map_type, map_type_id);
            // D3.4.3/D3.4.5: Lambda shared shapes use the context's tree,
            // never the JS constructor path, which requires an active JS realm.
            if (plain_shape && field_type != LMD_TYPE_ANY &&
                    map_shared_ctor_shape_should_detach_for_type(map_type, field_type, value_type)) {
                return container_retype_field(map_item.container, map_type_id, type_slot,
                    data_slot, cap_slot, entry, value) ? ItemNull : ItemError;
            }
            if (!plain_shape) entry = map_detach_shared_ctor_shape_for_type(map_item, &map_type,
                type_slot, key_cstr, key_len, key_ref, entry, value_type, key_ns);
            if (!entry || !entry->type) return ItemError;
            // A reserved constructor slot becomes observable only at the
            // source assignment that reaches this storage write.
            if (map_type_id == LMD_TYPE_MAP) {
                map_ctor_initialize_offset(map_item.map, entry->byte_offset);
            }
            field_type = entry->type->type_id;
            void* field_ptr = (char*)*data_slot + entry->byte_offset;

            // D4.2.5: an `any` field is a TypedItem lane that every value
            // fits, so a write of another kind stores in place and the field
            // keeps its declared contract. Comparing the wrapper's TypeId with
            // the value's rebuilt the shape around the value's kind on every
            // kind change, minting a pool shape each time (LR03-37).
            const LaneStorageDesc* storage = shape_entry_storage(entry);
            if (storage->kind == LANE_STORAGE_TYPED_ITEM &&
                    storage->value_domain == LMD_TYPE_ANY && value_type != LMD_TYPE_ERROR) {
                map_field_store(field_ptr, value, LMD_TYPE_ANY);
                return ItemNull;
            }

            if (field_type == LMD_TYPE_NULL && typemap_is_shared_shape(map_type)) {
                // A shared constructor placeholder is a raw Item lane. Source
                // order can move it out of the leading fixed prefix, but it
                // must still retain the null descriptor for mixed instances.
                map_field_store_dynamic_item(field_ptr, value);
                return ItemNull;
            }

            LaneStorageDesc lane = {};
            if (shape_entry_uses_native_lane(entry, &lane) &&
                    map_shape_field_store_native_lane(field_ptr, entry, value)) {
                return ItemNull;
            }

            if (field_type == value_type) {
                // same type — fast path: in-place update
                map_field_store(field_ptr, value, value_type);
                return ItemNull;
            }

            // FLOAT field + INT value → widen int to double (lossless, no reshape)
            if (field_type == LMD_TYPE_FLOAT && value_type == LMD_TYPE_INT) {
                map_field_store_int_as_float(field_ptr, value);
                return ItemNull;
            }

            // `int` and `int64` both occupy eight bytes, but their slot
            // carriers differ (double versus int64_t).  Rebuild the field so
            // subsequent reads use the carrier that was actually written.

            // NULL → INT/FLOAT/STRING/FUNC fast path — same byte size (all 8 bytes)
            // Avoids map_rebuild_for_type_change which allocates from data zone and
            // can trigger GC compaction that corrupts field data at scale.
            // Safe for JS constructor objects (non-pooled shapes).
            // An error is never a field contract: retagging a SHARED literal
            // shape to `error` here made every later literal at that site
            // fail its own construction ("unknown map storage type error").
            if (field_type == LMD_TYPE_NULL && value_type != LMD_TYPE_ERROR) {
                int old_bsz = shape_entry_storage_size(entry);
                int new_bsz = lambda_lane_storage_size(type_info[value_type].type);
                if (old_bsz == new_bsz) {
                    map_field_store(field_ptr, value, value_type);
                    shape_entry_set_type(entry, type_info[value_type].type);
                    return ItemNull;
                }
            }

            // Container/null type change — fast path (same byte size = sizeof(void*))
            // NULL↔MAP, NULL↔ARRAY, MAP↔ELEMENT, etc. all store pointers,
            // and _map_read_field handles null pointers for all container types.
            // No shape rebuild needed — just update the value in-place.
            // UNDEFINED and BOOL are included because:
            //   - For UNDEFINED: _map_read_field ignores the stored value entirely
            //     (returns a constant), so an 8-byte slot with zeros is fine.
            //   - For BOOL: stored as 1 byte but in shaped (JS constructor) objects
            //     the slot is always 8 bytes. Avoiding rebuild preserves slot alignment.
            //   - Key invariant: shaped objects have all 8-byte slots. Rebuild would
            //     break JIT-compiled code that uses hardcoded byte_offset = slot*8.
            {
                bool old_is_ptr = (field_type == LMD_TYPE_NULL || field_type == LMD_TYPE_MAP ||
                    field_type == LMD_TYPE_VMAP || field_type == LMD_TYPE_VARRAY ||
                    field_type == LMD_TYPE_ELEMENT || field_type == LMD_TYPE_VELMT ||
                    field_type == LMD_TYPE_ARRAY || field_type == LMD_TYPE_ARRAY_NUM ||
                    field_type == LMD_TYPE_RANGE ||
                    field_type == LMD_TYPE_UNDEFINED || field_type == LMD_TYPE_BOOL);
                bool new_is_ptr = (value_type == LMD_TYPE_NULL || value_type == LMD_TYPE_MAP ||
                    value_type == LMD_TYPE_VMAP || value_type == LMD_TYPE_VARRAY ||
                    value_type == LMD_TYPE_ELEMENT || value_type == LMD_TYPE_VELMT ||
                    value_type == LMD_TYPE_ARRAY || value_type == LMD_TYPE_ARRAY_NUM ||
                    value_type == LMD_TYPE_RANGE ||
                    value_type == LMD_TYPE_UNDEFINED || value_type == LMD_TYPE_BOOL);
                if (old_is_ptr && new_is_ptr) {
                    // safety: only do in-place update when byte sizes match.
                    // shaped (constructor) objects always use 8-byte slots, but
                    // regular map_put objects use type_info byte sizes which
                    // differ for UNDEFINED(1)/BOOL(1) vs pointer types(8).
                    int old_bsz = shape_entry_storage_size(entry);
                    int new_bsz = lambda_lane_storage_size(type_info[value_type].type);
                    if (old_bsz != new_bsz) {
                        // fall through to map_rebuild_for_type_change
                    } else {
                        map_field_store(field_ptr, value, value_type);
                        // Update the ShapeEntry type so GC can properly trace
                        // container pointers stored in formerly-NULL fields, and
                        // so a stored null is not read back as a zero-valued T.
                        // The T→NULL downgrade is gated on this instance owning
                        // the shape — see shape_entry_retag_is_safe.
                        if (shape_entry_retag_is_safe(map_type, value_type)) {
                            shape_entry_set_type(entry, type_info[value_type].type);
                        }
                        return ItemNull;
                    }
                }
            }

            // Shaped JS objects preallocate fixed 8-byte slots and publish
            // slot_entries for slot-indexed access.  Do not run the generic
            // Lambda map rebuild here: it packs fields by type byte size and
            // breaks the slot*8 layout used by compiled JS accessors.
            if (typemap_entry_uses_fixed_slot(map_type, entry)) {
                map_field_store(field_ptr, value, value_type);
                if (shape_entry_retag_is_safe(map_type, value_type)) {
                    shape_entry_set_type(entry, type_info[value_type].type);
                }
                return ItemNull;
            }

            // type change — rebuild shape with new field type
            log_debug("fn_map_set: type change for '%s' (%d → %d), rebuilding shape",
                      key_cstr, field_type, value_type);
            Container* cont = map_item.container;
            // D3.4.5 through the runtime tree (Impl_Map_Transition_Coverage
            // P2): a plain Lambda map or element retyped the same way as
            // another takes one shared target instead of minting a private
            // chain per write, and its later adds grow from that target in the
            // tree. JS shapes keep their own transitions and the rebuild.
            if (plain_shape) {
                return container_retype_field(cont, map_type_id, type_slot,
                    data_slot, cap_slot, entry, value) ? ItemNull : ItemError;
            }
            // JS data properties admit values of any type. Once a packed,
            // non-constructor property changes type, retain that contract in
            // a TypedItem lane instead of rebuilding its whole shape for each
            // subsequent assignment (D3.4.5). Keep the initial numeric lane,
            // which also supports lossless integer writes to a float field.
            bool initial_numeric = field_type == LMD_TYPE_UNDEFINED &&
                (value_type == LMD_TYPE_INT || value_type == LMD_TYPE_FLOAT);
            bool dynamic_js_field = map_type_id == LMD_TYPE_MAP &&
                (map_item.map->map_kind == MAP_KIND_PLAIN ||
                 map_item.map->map_kind == MAP_KIND_DESC) && map_type->js_meta &&
                !map_type->nominal && !map_type->is_nominal && !map_type->slot_entries &&
                map_type->slot_count == 0 && !map_type->is_shared_constructor_shape &&
                value_type != LMD_TYPE_ERROR && !initial_numeric;
            map_rebuild_for_type_change(type_slot, data_slot, cap_slot,
                                        map_type_id, cont, entry,
                                        type_info[dynamic_js_field ? LMD_TYPE_ANY : value_type].type, value);
            return ItemNull;
        }
        entry = table_answers ? NULL : typemap_next_field(map_type, entry);
    }
    // S2.1.4 part 3 / S9.1.6: a name is in a map's key domain, so an unknown
    // member write GROWS the shape rather than failing. Growth was previously
    // only reachable from the cow-path caller, which is why an ordinary
    // `p.z = 9` on a declared type silently did nothing on T0 and errored on
    // MIR. The hard error remains for anything that cannot grow — a non-name
    // key, or a value with no attribute face.
    if (map_extend_open_shape(map_item, key, value)) return ItemNull;
    log_error("fn_map_set: field '%s' not found", key_cstr);
    return ItemError;
}

Item fn_map_set(Item map_item, Item key, Item value) {
    return map_set_impl(map_item, key, value, NULL, NULL);
}

Item map_literal_begin(void) {
    Map* map = (Map*)heap_calloc(sizeof(Map), LMD_TYPE_MAP);
    if (!map) {
        return runtime_error_itemf(ERR_OUT_OF_MEMORY, "computed map literal allocation failed");
    }
    map->type_id = LMD_TYPE_MAP;
    map->type = &EmptyMap;
    return (Item){.map = map};
}

Element* elmt_literal_begin(TypeElmt* type) {
    if (!type) return NULL;
    // Reuse the ordinary element allocator so UI-mode literals retain their
    // DomElement representation while their attribute shape grows at runtime.
    // The literal's TypeElmt is passed directly: its type_index belongs to the
    // DEFINING module's type list, and the active context->type_list is the
    // running script's, so an index lookup here handed every module-defined
    // computed-key/spread element literal a foreign type (graph/* crashes).
    return elmt_with_type(type);
}

// computed tags share the runtime shape tree and the ordinary element allocator.
Item elmt_dynamic_begin(Item tag) {
    if (!is_text_type_id(get_type_id(tag))) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "computed element tag must evaluate to string or symbol");
    }
    RootFrame roots(1);
    Rooted<Item> rooted_tag(roots, tag);
    if (!runtime_shape_tree()) {
        return runtime_error_itemf(ERR_OUT_OF_MEMORY, "computed element shape allocation failed");
    }
    TypeElmt* type = runtime_shape_tree_element_root(rooted_tag.get().get_chars(),
        rooted_tag.get().get_len(), NULL);
    if (!type) return runtime_error_itemf(ERR_OUT_OF_MEMORY, "computed element tag allocation failed");
    Element* element = elmt_with_type(type);
    if (!element) return runtime_error_itemf(ERR_OUT_OF_MEMORY, "computed element allocation failed");
    return (Item){.element = element};
}

Item map_literal_put(Item owner, Item key, Item value) {
    if (!is_text_type_id(get_type_id(key))) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "computed map key must evaluate to string or symbol");
    }
    RootFrame roots(3);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_key(roots, key);
    Rooted<Item> rooted_value(roots, value);
    Item result = fn_map_set(rooted_owner.get(), rooted_key.get(), rooted_value.get());
    if (get_type_id(result) == LMD_TYPE_ERROR) {
        return runtime_error_itemf(ERR_INVALID_OPERATION, "computed map key could not be stored");
    }
    return rooted_owner.get();
}

static bool map_literal_capture_field(Item owner, Item key, Item value) {
    cow_capture_value(value);
    return !item_is_error(value) && !item_is_error(map_literal_put(owner, key, value));
}

static bool map_literal_copy_prefix(Rooted<Item>& owner, Rooted<Item>& source, TypeMap* shape) {
    // A first spread has no collisions. Build the same untyped transition
    // path as insertion, then allocate and populate its data once (D3.4.3).
    constexpr int max_fields = 128;
    if (!shape || (Type*)shape == &TYPE_MAP || shape->length < 4 || shape->length > max_fields ||
            get_type_id(owner.get()) != LMD_TYPE_MAP || owner.get().map->type != &EmptyMap ||
            source.get().map->map_kind != MAP_KIND_PLAIN || source.get().map->has_ctor_reserved ||
            !map_has_plain_layout(shape)) return false;
    Input* tree = runtime_shape_tree();
    if (!tree) return false;
    RootSpan values((size_t)shape->length);
    if (!values.valid()) return false;
    // own each scalar before destination allocation can move the source's packed data (D6.2.2).
    uint64_t homes[max_fields];
    uintptr_t shape_slot = ((uintptr_t)shape >> 4) % LAMBDA_MAP_SPREAD_CACHE_CAPACITY;
    TypeMap** cached = context->heap ? &context->heap->map_spread_shapes[shape_slot] : NULL;
    TypeMap* target = cached ? *cached : NULL;
    ShapeEntry* expected = target && target->length == shape->length ? target->shape : NULL;
    int position = 0;
    FOR_EACH_MAP_FIELD(shape, field) {
        Item value = _map_field_value(shape, source.get().map->data, field);
        if (item_is_error(value)) return false;
        values.items()[position] = lambda_item_adopt_scalar_home(value, &homes[position]);
        position++;
        // The cache only proposes a shape. Check each actual tag and name;
        // optional fields and hash collisions can change the projection.
        if (expected && expected->type->type_id == get_type_id(value) &&
                (expected->name == field->name ||
                    (expected->name->length == field->name->length &&
                        !memcmp(expected->name->str, field->name->str, field->name->length)))) {
            expected = typemap_next_field(target, expected);
        } else {
            target = NULL;
            expected = NULL;
        }
    }
    if (!target) {
        position = 0;
        FOR_EACH_MAP_FIELD(shape, field) {
            target = type_tree_add_map_field_chars(tree, target, field->name->str,
                field->name->length, get_type_id(values.items()[position++]), NULL);
            if (!target) return false;
        }
        if (cached) *cached = target;
    }
    void* data = container_rebuild_data_alloc(owner.get().container, target->byte_size);
    if (!data) return false;
    position = 0;
    FOR_EACH_MAP_FIELD(target, field) {
        Item value = values.items()[position++];
        cow_capture_value(value);
        if (!map_field_store((char*)data + field->byte_offset, value, get_type_id(value))) return false;
    }
    Map* map = owner.get().map;
    container_rebuild_data_install((Container*)map, &map->data, &map->data_cap, data, target->byte_size);
    map->type = target;
    return true;
}

Item map_literal_spread(Item owner, Item source) {
    TypeId source_type = get_type_id(source);
    if (source_type != LMD_TYPE_MAP && source_type != LMD_TYPE_VMAP &&
            source_type != LMD_TYPE_ELEMENT) {
        return runtime_error_itemf(ERR_TYPE_MISMATCH,
            "map literal spread requires a map-like value or element");
    }

    RootFrame roots(4);
    Rooted<Item> rooted_owner(roots, owner);
    Rooted<Item> rooted_source(roots, source);
    Rooted<Item> rooted_key(roots, ItemNull);
    Rooted<Item> rooted_value(roots, ItemNull);
    if (source_type == LMD_TYPE_MAP) {
        TypeMap* shape = (TypeMap*)source.map->type;
        if (map_literal_copy_prefix(rooted_owner, rooted_source, shape)) return rooted_owner.get();
        if (shape && shape->is_transition_shared_shape && !shape->js_meta && !shape->has_spread) {
            // each shared shape field already identifies its packed slot and
            // unique name. Skip building and looking up a temporary key list.
            FOR_EACH_MAP_FIELD(shape, field) {
                if (!field->name) continue;
                if (field->ns) {
                    Symbol* key = name_key_symbol_ns(field->name->str, field->name->length, field->ns);
                    if (!key) return ItemError;
                    rooted_key.set({.item = y2it(key)});
                } else {
                    String* key = heap_create_name(field->name->str, field->name->length);
                    if (!key) return ItemError;
                    rooted_key.set({.item = s2it(key)});
                }
                rooted_value.set(_map_field_value(shape, rooted_source.get().map->data, field));
                if (!map_literal_capture_field(rooted_owner.get(), rooted_key.get(), rooted_value.get()))
                    return ItemError;
            }
            return rooted_owner.get();
        }
    }
    SymbolKeyList* keys = item_keys(rooted_source.get());
    int64_t key_count = symbol_key_list_len(keys);
    for (int64_t index = 0; index < key_count; index++) {
        Symbol* symbol = symbol_key_list_at(keys, index);
        rooted_key.set((Item){.item = y2it(symbol)});
        if (source_type == LMD_TYPE_VMAP) {
            // item_keys reifies VMap text keys as Symbols, while HashMap VMaps
            // retain String keys. Re-enter through the VMap name seam so a
            // spread does not turn every reified field into null.
            rooted_value.set(vmap_get_by_symbol(rooted_source.get().vmap, symbol));
        } else {
            rooted_value.set(fn_index(rooted_source.get(), rooted_key.get()));
        }
        if (!map_literal_capture_field(rooted_owner.get(), rooted_key.get(), rooted_value.get())) {
            symbol_key_list_free(keys);
            return ItemError;
        }
    }
    symbol_key_list_free(keys);
    return rooted_owner.get();
}

Item map_literal_build(const AstNode* fields, int64_t argument_count, ...) {
    if (argument_count <= 0) return ItemError;
    // Capture the evaluated keys and values before constructing the map. The
    // caller's AST supplies static keys and identifies spread entries (D6.3.3).
    RootSpan args((size_t)argument_count);
    if (!args.valid()) return ItemError;
    va_list packet;
    va_start(packet, argument_count);
    for (int64_t i = 0; i < argument_count; i++)
        args.words()[i] = va_arg(packet, uint64_t);
    va_end(packet);
    RootFrame roots(1);
    Rooted<Item> owner(roots, map_literal_begin());
    if (item_is_error(owner.get())) return owner.get();
    int64_t index = 0;
    for (const AstNode* field = fields; field; field = field->next) {
        const AstNamedNode* named = (const AstNamedNode*)field;
        if (named->is_spread) {
            owner.set(map_literal_spread(owner.get(), args.items()[index++]));
        } else {
            Item key = named->key ? args.items()[index++] : (Item){.item = s2it(named->name)};
            owner.set(map_literal_put(owner.get(), key, args.items()[index++]));
        }
        if (item_is_error(owner.get())) return owner.get();
    }
    return owner.get();
}
