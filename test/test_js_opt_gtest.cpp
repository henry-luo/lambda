#include "js_execution_modes.hpp"
// Focused JavaScript optimization-contract tests.
//
// Formal MIR fixtures retain their JS behavior and trace-on/off differential,
// with physical lowering contracts in test/mir/js_opt. Retained AST kernel
// tests use runtime trace counters. Profile-enabled children are functional
// checks; release timing stays free of contract tracing overhead.

#include <gtest/gtest.h>
#include <gtest/gtest-spi.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>

#ifdef _WIN32
#include <direct.h>
#include <io.h>
#define OPT_ACCESS _access
#define OPT_MKDIR(path) _mkdir(path)
#else
#include <sys/stat.h>
#include <unistd.h>
#define OPT_ACCESS access
#define OPT_MKDIR(path) mkdir(path, 0755)
#endif

extern "C" {
#include "lib/shell.h"
}

#include "../lambda/js/js_exec_profile.h"
#include "lambda/lambda.h"
#include "test_mir_check_helpers.hpp"

namespace {

static const char* kOptDir = "./temp/js_opt_contract";

static const char* kEventNames[JS_OPT_EVENT_COUNT] = {
#define JS_OPT_EVENT(id, name) name,
#include "../lambda/js/js_exec_profile_events.def"
#undef JS_OPT_EVENT
};

static const char* kReasonNames[JS_OPT_REASON_COUNT] = {
    "none",
    "hole_or_sparse",
    "prototype_accessor",
    "not_extensible",
    "length_not_writable",
    "capture_bearing_short_regex",
    "keyless_cache_entry",
    "shape_changed",
    "named_fast_no_key",
    "named_fast_host_dynamic",
    "named_fast_no_receiver",
    "named_fast_no_entry",
    "named_fast_attributes",
    "named_fast_bounds",
    "named_fast_reserved",
    "named_fast_deleted",
    "named_fast_value_type"
};

struct TraceResult {
    int schema;
    uint64_t events[JS_OPT_EVENT_COUNT][4];
    uint64_t reasons[JS_OPT_REASON_COUNT];
};

static void ensure_opt_dir() {
    if (OPT_ACCESS("./temp", 0) != 0) OPT_MKDIR("./temp");
    if (OPT_ACCESS(kOptDir, 0) != 0) OPT_MKDIR(kOptDir);
}

static bool write_text(const char* path, const char* text) {
    FILE* file = fopen(path, "wb");
    if (!file) return false;
    size_t length = text ? strlen(text) : 0;
    bool ok = fwrite(text ? text : "", 1, length, file) == length;
    fclose(file);
    return ok;
}

static char* read_text(const char* path) {
    FILE* file = fopen(path, "rb");
    if (!file) return NULL;
    if (fseek(file, 0, SEEK_END) != 0) { fclose(file); return NULL; }
    long size = ftell(file);
    if (size < 0 || fseek(file, 0, SEEK_SET) != 0) { fclose(file); return NULL; }
    char* text = (char*)malloc((size_t)size + 1);
    if (!text) { fclose(file); return NULL; }
    size_t read = fread(text, 1, (size_t)size, file);
    fclose(file);
    if (read != (size_t)size) { free(text); return NULL; }
    text[size] = '\0';
    return text;
}

static void normalize_child_output(const char* input, char* output, size_t capacity) {
    if (!output || capacity == 0) return;
    size_t out = 0;
    for (size_t i = 0; input && input[i] && out + 1 < capacity;) {
        // The normal log prefix contains wall-clock time. It is useful in a
        // failure, but not part of the JS semantic result being compared.
        if (i + 9 < strlen(input) && input[i] >= '0' && input[i] <= '9' &&
                input[i + 1] >= '0' && input[i + 1] <= '9' && input[i + 2] == ':' &&
                input[i + 3] >= '0' && input[i + 3] <= '9' &&
                input[i + 4] >= '0' && input[i + 4] <= '9' && input[i + 5] == ':' &&
                input[i + 6] >= '0' && input[i + 6] <= '9' &&
                input[i + 7] >= '0' && input[i + 7] <= '9' && input[i + 8] == ' ') {
            memcpy(output + out, "00:00:00 ", 9);
            out += 9;
            i += 9;
            continue;
        }
        output[out++] = input[i++];
    }
    output[out] = '\0';
}

static char* canonicalize_mir(const char* input) {
    if (!input) return NULL;
    size_t size = strlen(input);
    char* output = (char*)malloc(size * 2 + 1);
    if (!output) return NULL;
    size_t out = 0;
    for (size_t i = 0; i < size;) {
        if (input[i] >= '0' && input[i] <= '9') {
            size_t start = i;
            while (i < size && input[i] >= '0' && input[i] <= '9') i++;
            size_t digits = i - start;
            unsigned long long value = 0;
            for (size_t j = start; j < i; j++) {
                value = value * 10u + (unsigned long long)(input[j] - '0');
            }
            size_t line_start = start;
            while (line_start > 0 && input[line_start - 1] != '\n') line_start--;
            const char* line_end = strchr(input + line_start, '\n');
            // bound the search to this line; rescanning the remaining artifact per register is quadratic.
            bool is_stack_guard_pointer = false;
            static const char guard[] = "lambda_stack_overflow_error,";
            const char* limit = line_end ? line_end : input + size;
            for (const char* scan = input + line_start; scan + sizeof(guard) - 1 <= limit; scan++) {
                if (*scan == guard[0] && memcmp(scan, guard, sizeof(guard) - 1) == 0) {
                    is_stack_guard_pointer = true; break;
                }
            }
            // MIR pointer operands have host-dependent decimal widths. AArch64
            // static-recipe addresses may sit above 2^48; tagged Items start
            // at 2^56, so this still preserves language-value constants.
            bool is_user_pointer = value >= 4300000000ULL &&
                value < 72057594037927936ULL;
            uint64_t tag = value >> 56;
            uint64_t payload = value & UINT64_C(0x00ffffffffffffff);
            static const struct { uint64_t tag; const char* token; } tagged_pointers[] = {
                {LMD_TYPE_STRING, "<string-ptr>"},
                {LMD_TYPE_SYMBOL, "<symbol-ptr>"},
                {LMD_TYPE_FLOAT, "<float-ptr>"},
            };
            const char* tagged_token = NULL;
            if (payload >= 4300000000ULL)
                for (const auto& entry : tagged_pointers)
                    if (tag == entry.tag) { tagged_token = entry.token; break; }
            if (is_stack_guard_pointer || is_user_pointer || tagged_token) {
                // subnormal literals retain a float-home pointer; packed +/-0 and inline scalars are constants.
                const char* token = tagged_token ? tagged_token : "<ptr>";
                size_t length = strlen(token);
                memcpy(output + out, token, length);
                out += length;
            } else {
                memcpy(output + out, input + start, digits);
                out += digits;
            }
            continue;
        }
        output[out++] = input[i++];
    }
    output[out] = '\0';
    return output;
}

static int event_id(const char* name) {
    for (int i = 0; i < JS_OPT_EVENT_COUNT; i++) {
        if (strcmp(name, kEventNames[i]) == 0) return i;
    }
    return -1;
}

static int reason_id(const char* name) {
    for (int i = 0; i < JS_OPT_REASON_COUNT; i++) {
        if (strcmp(name, kReasonNames[i]) == 0) return i;
    }
    return -1;
}

static bool parse_u64(char** cursor, uint64_t* out) {
    if (!cursor || !*cursor || !out) return false;
    char* end = NULL;
    unsigned long long value = strtoull(*cursor, &end, 10);
    if (end == *cursor) return false;
    *cursor = end;
    *out = (uint64_t)value;
    return true;
}

static bool parse_trace(char* text, TraceResult* out) {
    if (!text || !out) return false;
    memset(out, 0, sizeof(*out));
    char* line = strstr(text, "JS_OPT_TRACE schema=");
    if (!line) return false;
    if (strstr(line + strlen("JS_OPT_TRACE schema="), "JS_OPT_TRACE schema=")) {
        return false;
    }
    char* schema = line + strlen("JS_OPT_TRACE schema=");
    char* schema_end = NULL;
    out->schema = (int)strtol(schema, &schema_end, 10);
    if (schema_end == schema || out->schema != 1) return false;

    char* events = strstr(schema_end, " events=");
    char* reasons = strstr(schema_end, " reasons=");
    if (!events || !reasons || reasons <= events) return false;
    events += strlen(" events=");
    char* reason_data = reasons + strlen(" reasons=");
    *reasons = '\0';
    reasons = reason_data;
    bool seen_events[JS_OPT_EVENT_COUNT] = {};
    bool seen_reasons[JS_OPT_REASON_COUNT] = {};

    char* token = strtok(events, ",\r\n");
    while (token) {
        char* equal = strchr(token, '=');
        if (!equal) return false;
        *equal = '\0';
        int id = event_id(token);
        if (id < 0 || seen_events[id]) return false;
        seen_events[id] = true;
        char* cursor = equal + 1;
        for (int i = 0; i < 4; i++) {
            if (!parse_u64(&cursor, &out->events[id][i])) return false;
            if (i != 3 && *cursor++ != '/') return false;
        }
        if (*cursor != '\0') return false;
        token = strtok(NULL, ",\r\n");
    }

    token = strtok(reasons, ",\r\n");
    while (token) {
        char* equal = strchr(token, '=');
        if (!equal) return false;
        *equal = '\0';
        int id = reason_id(token);
        if (id < 0 || seen_reasons[id]) return false;
        seen_reasons[id] = true;
        char* cursor = equal + 1;
        if (!parse_u64(&cursor, &out->reasons[id]) || *cursor != '\0') return false;
        token = strtok(NULL, ",\r\n");
    }
    for (int i = 0; i < JS_OPT_EVENT_COUNT; i++) if (!seen_events[i]) return false;
    for (int i = 0; i < JS_OPT_REASON_COUNT; i++) if (!seen_reasons[i]) return false;
    return true;
}

// run against the executable supplied by the test target. `make test-js-opt`
// builds the ordinary debug host, which carries the compile-time hooks;
// callers may override that path for a different instrumented binary.
static const char* opt_executable() {
    const char* configured = getenv("LAMBDA_JS_OPT_EXE");
    if (configured && configured[0]) return configured;
#ifdef _WIN32
    return "lambda.exe";
#else
    return "./lambda.exe";
#endif
}

static bool run_fixture_mode_backend(const char* name, const char* source,
                                     bool trace_enabled, const char* backend,
                                     TraceResult* trace, char* output,
                                     size_t output_size, int timeout_ms = 30000) {
    ensure_opt_dir();
    char script_path[512];
    char trace_path[512];
    char mir_path[512];
    snprintf(script_path, sizeof(script_path), "%s/%s.js", kOptDir, name);
    snprintf(trace_path, sizeof(trace_path), "%s/%s%s.trace", kOptDir, name,
        trace_enabled ? "" : "_off");
    snprintf(mir_path, sizeof(mir_path), "%s/%s%s.mir", kOptDir, name,
        trace_enabled ? "" : "_off");
    remove(trace_path);
    remove(mir_path);
    if (!write_text(script_path, source)) return false;

    const char* executable = opt_executable();
    // MIR dumping is intentionally gated by --no-log. Keep logging enabled for
    // this child so the finalized artifact is available for the differential
    // contract below; the child writes diagnostics to its normal log sink.
    const char* args[] = {executable, "js", script_path, NULL};
    ShellEnvEntry env[5] = {};
    int env_count = 0;
    // This suite contracts the finalized MIR lowering. AUTO now selects the
    // AST executor for supported programs, so choose MIR unless a test is
    // explicitly exercising another backend.
    env[env_count++] = {"JS_EXEC_BACKEND", backend ? backend : "mir"};
    // Keep the compilation profile mode identical in both runs. The
    // differential toggles only contract tracing; changing the profiler
    // mode would legitimately enable/disable unrelated MIR probes.
    env[env_count++] = {"JS_OPT_TRACE", trace_enabled ? "1" : "0"};
    env[env_count++] = {"JS_OPT_TRACE_OUT", trace_path};
    env[env_count++] = {"LAMBDA_MIR_DUMP_PATH", mir_path};
    ShellOptions options = {};
    options.env = env;
    options.timeout_ms = timeout_ms;
    options.merge_stderr = true;
    ShellResult result = shell_exec(executable, args, &options);
    bool ok = result.exit_code == 0 && !result.timed_out;
    int exit_code = result.exit_code;
    bool timed_out = result.timed_out;
    if (output && output_size > 0) {
        if (result.stdout_buf) {
            snprintf(output, output_size, "%s", result.stdout_buf);
        } else {
            output[0] = '\0';
        }
    }
    shell_result_free(&result);
    // Report which of these failure modes fired: they are otherwise
    // indistinguishable at the call site, which is what made a stale
    // non-profiling executable look like 19 unrelated contract failures.
    if (!ok) {
        fprintf(stderr, "js-opt fixture '%s': child %s exited %d%s\n",
            name, executable, exit_code, timed_out ? " (timed out)" : "");
        return false;
    }
    if (!trace_enabled) return OPT_ACCESS(trace_path, 0) != 0;

    char* trace_text = read_text(trace_path);
    if (!trace_text) {
        // A clean exit with no trace means the trace hooks compiled away:
        // js_opt_trace_dump() is a no-op inline unless LAMBDA_JS_EXEC_PROFILE
        // is defined for the build under test.
        fprintf(stderr,
            "js-opt fixture '%s': %s ran cleanly but wrote no trace to '%s'.\n"
            "  That binary was built without LAMBDA_JS_EXEC_PROFILE.\n"
            "  Rebuild it with `make debug`, or set LAMBDA_JS_OPT_EXE to a"
            " profiling build.\n",
            name, executable, trace_path);
        return false;
    }
    bool parsed = parse_trace(trace_text, trace);
    free(trace_text);
    if (!parsed) {
        fprintf(stderr, "js-opt fixture '%s': malformed trace at '%s'\n",
            name, trace_path);
    }
    return parsed;
}

static bool run_fixture_mode(const char* name, const char* source, bool trace_enabled,
                             TraceResult* trace, char* output, size_t output_size,
                             int timeout_ms = 30000) {
    return run_fixture_mode_backend(name, source, trace_enabled, NULL, trace,
        output, output_size, timeout_ms);
}

static bool run_fixture(const char* name, const char* source, TraceResult* trace,
                        char* output, size_t output_size) {
    bool ok = run_fixture_mode(name, source, true, trace, output, output_size);
    if (ok) {
        // shared emission checks replace retired LJS trace hooks; retain the exact behavioral fixture.
        char script[512], sidecar[512];
        snprintf(script, sizeof(script), "%s/%s.js", kOptDir, name);
        snprintf(sidecar, sizeof(sidecar), "test/mir/js_opt/%s.mir-check", name);
        mir_check::run_fixture(script, sidecar, mir_check::LANG_JS);
    }
    return ok;
}

static void expect_trace_off_same(const char* name, const char* source,
                                  const char* trace_output,
                                  const char* backend = NULL) {
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend(name, source, false, backend, NULL,
        output, sizeof(output), 30000));
    char normalized_trace_output[4096];
    char normalized_output[4096];
    normalize_child_output(trace_output, normalized_trace_output,
        sizeof(normalized_trace_output));
    normalize_child_output(output, normalized_output, sizeof(normalized_output));
    EXPECT_STREQ(normalized_trace_output, normalized_output);

    // The AST backend shares runtime helpers but has no finalized MIR artifact.
    if (backend && strcmp(backend, "ast") == 0) return;

    char mir_path[512];
    char mir_off_path[512];
    snprintf(mir_path, sizeof(mir_path), "%s/%s.mir", kOptDir, name);
    snprintf(mir_off_path, sizeof(mir_off_path), "%s/%s_off.mir", kOptDir, name);
    char* mir = read_text(mir_path);
    char* mir_off = read_text(mir_off_path);
    ASSERT_NE(mir, nullptr) << "trace-on finalized MIR artifact is missing";
    ASSERT_NE(mir_off, nullptr) << "trace-off finalized MIR artifact is missing";
    char* canonical_mir = canonicalize_mir(mir);
    char* canonical_mir_off = canonicalize_mir(mir_off);
    ASSERT_NE(canonical_mir, nullptr);
    ASSERT_NE(canonical_mir_off, nullptr);
    EXPECT_STREQ(canonical_mir, canonical_mir_off);
    free(canonical_mir);
    free(canonical_mir_off);
    free(mir);
    free(mir_off);
}

static char* copy_text(const char* text) {
    if (!text) return NULL;
    size_t size = strlen(text);
    char* copy = (char*)malloc(size + 1);
    if (!copy) return NULL;
    memcpy(copy, text, size + 1);
    return copy;
}

static char* make_long_regex_source() {
    const int repetitions = 1200;
    const int capacity = repetitions * 2 + 256;
    char* source = (char*)malloc((size_t)capacity);
    if (!source) return NULL;
    int pos = snprintf(source, (size_t)capacity,
        "var a = /[");
    for (int i = 0; i < repetitions && pos + 8 < capacity; i++) {
        source[pos++] = (char)('a' + (i % 26));
    }
    pos += snprintf(source + pos, (size_t)(capacity - pos),
        "]+/; var b = /[");
    for (int i = 0; i < repetitions && pos + 8 < capacity; i++) {
        source[pos++] = (char)('a' + (i % 26));
    }
    pos += snprintf(source + pos, (size_t)(capacity - pos),
        "]+/; console.log(a.test('abc') && b.test('abc')); console.log('OPT_OK');\n");
    return source;
}

static void expect_ok_output(const char* output) {
    ASSERT_NE(output, nullptr);
    ASSERT_NE(strstr(output, "OPT_OK"), nullptr) << output;
}

}  // namespace

TEST(JsOpt, MirCanonicalizationPreservesTextTagsAndScalarConstants) {
    char text[256];
    snprintf(text, sizeof(text), "%llu %llu %llu %llu %llu %llu 42 360287974484639744",
        (unsigned long long)(((uint64_t)LMD_TYPE_STRING << 56) | UINT64_C(0x123456789)),
        (unsigned long long)(((uint64_t)LMD_TYPE_SYMBOL << 56) | UINT64_C(0x123456789)),
        (unsigned long long)UINT64_C(0x123456789),
        (unsigned long long)(((uint64_t)LMD_TYPE_FLOAT << 56) | UINT64_C(0x123456788)),
        (unsigned long long)ITEM_FLOAT_P0, (unsigned long long)ITEM_FLOAT_N0);
    char* normalized = canonicalize_mir(text);
    ASSERT_NE(normalized, nullptr);
    char expected[256];
    snprintf(expected, sizeof(expected),
        "<string-ptr> <symbol-ptr> <ptr> <float-ptr> %llu %llu 42 360287974484639744",
        (unsigned long long)ITEM_FLOAT_P0, (unsigned long long)ITEM_FLOAT_N0);
    EXPECT_STREQ(normalized, expected);
    free(normalized);
}

TEST(JsOpt, PropertySiteCacheContractRejectsMutableCells) {
    mir_check::expect_js_no_site_caches(
        "\tcall\tp, mvp_lmd_class_property, %r1, %r2, %r3, 0, 0\n"
        "\tcall\tp, mvp_lmd_class_property_fixed, %r1, %r2, %r3, 0, 0\n");
    EXPECT_NONFATAL_FAILURE(mir_check::expect_js_no_site_caches(
        "\tcall\tp, mvp_lmd_class_property, %r1, %r2, %r3, 0, 0, 123\n"),
        "D7.4.1: obsolete JS property cache operand");
    EXPECT_NONFATAL_FAILURE(mir_check::expect_js_no_site_caches(
        "\tcall\tp, mvp_lmd_class_property_fixed, %r1, %r2, %r3, 0, 0, %r4\n"),
        "D7.4.1: obsolete JS property cache operand");
    EXPECT_NONFATAL_FAILURE(mir_check::expect_js_no_site_caches(
        "\tcall\tp, mvp_lmd_class_property, %r1, %r2, %r3, 0, 0, 0\n"),
        "D7.4.1: obsolete JS property cache operand");
}

TEST(JsOpt, TraceParserFailsClosed) {
    const char* source = "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("trace_parser", source, &trace,
                            output, sizeof(output)));
    char trace_path[512];
    snprintf(trace_path, sizeof(trace_path), "%s/%s.trace", kOptDir,
        "trace_parser");
    char* valid = read_text(trace_path);
    ASSERT_NE(valid, nullptr);

    size_t size = strlen(valid);
    char* duplicate = (char*)malloc(size * 2 + 1);
    ASSERT_NE(duplicate, nullptr);
    memcpy(duplicate, valid, size);
    memcpy(duplicate + size, valid, size + 1);
    EXPECT_FALSE(parse_trace(duplicate, &trace));
    free(duplicate);

    char* unknown_schema = copy_text(valid);
    ASSERT_NE(unknown_schema, nullptr);
    char* schema = strstr(unknown_schema, "JS_OPT_TRACE schema=1");
    ASSERT_NE(schema, nullptr);
    schema[strlen("JS_OPT_TRACE schema=")] = '2';
    EXPECT_FALSE(parse_trace(unknown_schema, &trace));
    free(unknown_schema);

    char* unknown_event = copy_text(valid);
    ASSERT_NE(unknown_event, nullptr);
    char* event = strstr(unknown_event, "scope_lookup_cache_hit");
    ASSERT_NE(event, nullptr);
    event[0] = 'X';
    EXPECT_FALSE(parse_trace(unknown_event, &trace));
    free(unknown_event);

    char* truncated = copy_text(valid);
    ASSERT_NE(truncated, nullptr);
    char* reasons = strstr(truncated, " reasons=");
    ASSERT_NE(reasons, nullptr);
    *reasons = '\0';
    EXPECT_FALSE(parse_trace(truncated, &trace));
    free(truncated);
    free(valid);
}

TEST(JsOpt, RegexCompileCacheHit) {
    char* source = make_long_regex_source();
    ASSERT_NE(source, nullptr);
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("regex_compile_cache_hit", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("regex_compile_cache_hit", source, output);
    free(source);
}

TEST(JsOpt, RegexMediumCaptureFreeLoopReusesCompiledMatcher) {
    const char* source =
        "function makeRegex() { return /[A-Za-z0-9_\\u00A0-\\u00FF]/g; }\n"
        "var first = makeRegex(); var second = makeRegex();\n"
        "first.lastIndex = 4;\n"
        "if (first === second || second.lastIndex !== 0) throw new Error('shared object state');\n"
        "for (var i = 0; i < 32; i++) {\n"
        "  if (!makeRegex().test('Z')) throw new Error('bad matcher');\n"
        "}\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("regex_medium_capture_free_loop", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("regex_medium_capture_free_loop", source, output);
}

TEST(JsOpt, RegexShortCaptureUsesFreshWrapper) {
    const char* source =
        "var a = /(a)/; var b = /(a)/;\n"
        "console.log(a.exec('a')[1] + b.exec('a')[1]);\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("regex_short_capture", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("regex_short_capture", source, output);
}

TEST(JsOpt, RegexTestUsesCompiledPatternAfterPublicMetadataOverride) {
    const char* source =
        "var regex = /x/;\n"
        "Object.defineProperty(regex, 'source', { value: '^\\\\p{Script=Han}+$', configurable: true });\n"
        "Object.defineProperty(regex, 'flags', { value: 'u', configurable: true });\n"
        "if (!regex.test('x') || regex.test('漢'))\n"
        "  throw new Error('RegExp test read mutable public metadata');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("regexp_compiled_metadata", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("regexp_compiled_metadata", source, output);
}

TEST(JsOpt, BuiltinRegexBulkPathsKeepProtocolOverrides) {
    const char* source =
        "var words = 'one 22 two'.match(new RegExp('[a-z]+', 'g'));\n"
        "var replaced = 'one 22 two'.replace(new RegExp('[a-z]+', 'g'), '[$&]');\n"
        "var literal = 'aba'.replace(new RegExp('a', 'g'), 'xy');\n"
        "var legacy = [RegExp.input, RegExp.lastMatch, RegExp.leftContext, RegExp.rightContext];\n"
        "function customExec(value) { return null; }\n"
        "var custom = new RegExp('a', 'g'); custom.exec = customExec;\n"
        "var customResult = 'a'.match(custom);\n"
        "var frozen = new RegExp('a', 'g');\n"
        "Object.defineProperty(frozen, 'lastIndex', { writable: false });\n"
        "var caught = false; try { 'a'.match(frozen); } catch (error) { caught = error.name === 'TypeError'; }\n"
        "if (words.join(',') !== 'one,two' || replaced !== '[one] 22 [two]' ||\n"
        "    literal !== 'xybxy' || legacy.join('|') !== 'aba|a|ab|' ||\n"
        "    customResult !== null || !caught) throw new Error('bulk regexp changed protocol');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("regexp_bulk_protocol", source, true,
        "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GT(trace.events[JS_OPT_REGEX_BULK_MATCH_HIT][1], 0u);
    EXPECT_GT(trace.events[JS_OPT_REGEX_BULK_REPLACE_HIT][1], 0u);
    EXPECT_GT(trace.events[JS_OPT_REGEX_BULK_MATCH_FALLBACK][2], 1u);
    expect_trace_off_same("regexp_bulk_protocol", source, output, "ast");
}

TEST(JsOpt, RegexFlagsDescriptorReadsPreserveAccessorsDataAndAbruptCompletion) {
    const char* source = R"JS(
        var original=Object.getOwnPropertyDescriptor(RegExp.prototype,'flags');
        var rx=/a/g, receivers=[];
        Object.defineProperty(RegExp.prototype,'flags',{configurable:true,get:function(){
            receivers.push(this);return original.get.call(this);
        }});
        var matches=Array.from('aba'.matchAll(rx));
        if(matches.length!==2||matches[0].index!==0||matches[1].index!==2||
            receivers.indexOf(rx)===-1||receivers.some(function(x){return !(x instanceof RegExp)}))
            throw new Error('flags getter lost receiver or iteration semantics');
        Object.defineProperty(RegExp.prototype,'flags',{configurable:true,value:'g'});
        if(Array.from('aba'.matchAll(/a/g)).length!==2)throw new Error('flags data descriptor lost');
        var marker={},caught;
        Object.defineProperty(RegExp.prototype,'flags',{configurable:true,get:function(){throw marker}});
        try{'a'.matchAll(/a/g)}catch(error){caught=error}
        if(caught!==marker)throw new Error('flags getter exception lost');
        Object.defineProperty(RegExp.prototype,'flags',{configurable:true,get:undefined});
        caught=false;try{'a'.matchAll(/a/g)}catch(error){caught=error instanceof TypeError}
        if(!caught)throw new Error('undefined flags getter bypassed');
        Object.defineProperty(RegExp.prototype,'flags',original);
        console.log('OPT_OK');
    )JS";
    for (const char* backend : {"ast", "mir"}) {
        SCOPED_TRACE(backend);
        TraceResult trace;
        char output[4096];
        ASSERT_TRUE(run_fixture_mode_backend("regexp_flags_descriptor", source, true,
            backend, &trace, output, sizeof(output)));
        expect_ok_output(output);
        expect_trace_off_same("regexp_flags_descriptor", source, output, backend);
    }
}

TEST(JsOpt, DenseArrayStoreTakesFastPath) {
    const char* source =
        // A tagged element array reaches the fused Set kernel; an empty
        // numeric array is intentionally handled by its separate storage lane.
        "var a = [1, 'seed']; a[0] = 2; a[1] = 3;\n"
        "console.log(a[0] + a[1]); console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("array_dense_store", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("array_dense_store", source, output);
}

TEST(JsOpt, NumberIndexOwnReadKeepsDescriptorAndHoleFallback) {
    const char* source =
        "function read(array) { return array[1]; }\n"
        "var own = ['a', 'own'];\n"
        "var hole = new Array(2);\n"
        "Array.prototype[1] = 'inherited';\n"
        "var first = read(own), second = read(hole);\n"
        "Object.defineProperty(own, '1', { get: function() { return 'getter'; } });\n"
        "var third = read(own);\n"
        "delete Array.prototype[1];\n"
        "if (first !== 'own' || second !== 'inherited' || third !== 'getter')\n"
        "  throw new Error('Number index read changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("number_index_own_read", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("number_index_own_read", source, output);
}

TEST(JsOpt, RuntimeNumberHeadKeepsCoercingCasesOnSlowPath) {
    const char* source =
        "function operate(a, b, op) {\n"
        "  if (op === 0) return a + b;\n"
        "  if (op === 1) return a - b;\n"
        "  if (op === 2) return a * b;\n"
        "  if (op === 3) return a / b;\n"
        "  if (op === 4) return a & b;\n"
        "  if (op === 5) return a | b;\n"
        "  if (op === 6) return a ^ b;\n"
        "  if (op === 7) return a << b;\n"
        "  if (op === 8) return a >> b;\n"
        "  return a >>> b;\n"
        "}\n"
        "var calls = 0;\n"
        "var coercing = { valueOf: function() { calls++; return 4; } };\n"
        "if (operate(1.5, 2.5, 0) !== 4 || operate(9, 2, 1) !== 7 ||\n"
        "    operate(3, 4, 2) !== 12 || operate(9, 2, 3) !== 4.5 ||\n"
        "    operate(5, 3, 4) !== 1 || operate(5, 3, 5) !== 7 ||\n"
        "    operate(5, 3, 6) !== 6 || operate(5, 3, 7) !== 40 ||\n"
        "    operate(-16, 2, 8) !== -4 || operate(-1, 1, 9) !== 2147483647 ||\n"
        "    operate('x', 2, 0) !== 'x2' || operate(coercing, 1, 0) !== 5 ||\n"
        "    operate(coercing, 1, 4) !== 0 || calls !== 2)\n"
        "  throw new Error('runtime number head changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("runtime_number_head", source, true,
        "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GT(trace.events[JS_OPT_RUNTIME_NUMBER_HEAD_HIT][1], 9u);
    EXPECT_GT(trace.events[JS_OPT_RUNTIME_NUMBER_HEAD_FALLBACK][2], 2u);
    expect_trace_off_same("runtime_number_head", source, output, "ast");
}

TEST(JsOpt, RuntimeNumberCompareHeadKeepsRelationalCoercion) {
    const char* source =
        "function relation(left, right) {\n"
        "  return [left < right, left > right, left <= right, left >= right].join(',');\n"
        "}\n"
        "var coercions = 0;\n"
        "var coercing = { valueOf: function() { coercions++; return 4; } };\n"
        "if (relation(2, 3) !== 'true,false,true,false' ||\n"
        "    relation(NaN, 3) !== 'false,false,false,false' ||\n"
        "    relation(coercing, 3) !== 'false,true,false,true' || coercions !== 4)\n"
        "  throw new Error('runtime number comparison changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("runtime_number_compare_head", source,
        true, "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GT(trace.events[JS_OPT_RUNTIME_NUMBER_COMPARE_HEAD][1], 7u);
    EXPECT_GT(trace.events[JS_OPT_RUNTIME_BOXED_COMPARE_CALL][1], 3u);
    expect_trace_off_same("runtime_number_compare_head", source, output, "ast");
}

TEST(JsOpt, RuntimeOwnDenseElementHeadsPreserveFallbackSemantics) {
    const char* source =
        "var values = [1, 'two']; Object.preventExtensions(values);\n"
        "values[0] = 3;\n"
        "var hole = new Array(1); Object.prototype[0] = 'prototype';\n"
        "var inherited = hole[0]; delete Object.prototype[0];\n"
        "if (values[0] !== 3 || inherited !== 'prototype') "
        "throw new Error('own dense element head changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("runtime_own_dense_element", source,
        true, "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GT(trace.events[JS_OPT_ARRAY_OWN_ELEMENT_GET_HIT][1], 0u);
    EXPECT_GT(trace.events[JS_OPT_ARRAY_OWN_ELEMENT_GET_FALLBACK][2], 0u);
    EXPECT_GT(trace.events[JS_OPT_ARRAY_SET_FAST_HIT][1], 0u);
    expect_trace_off_same("runtime_own_dense_element", source, output, "ast");
}

TEST(JsOpt, DenseReduceRevalidatesAfterCallbackMutation) {
    const char* source =
        "var values = [1, 2, 3];\n"
        "var total = values.reduce(function(acc, value, index, source) {\n"
        "  if (index === 0) delete source[1];\n"
        "  return acc + value;\n"
        "}, 0);\n"
        "var getter_calls = 0; var accessor = [1, 2];\n"
        "Object.defineProperty(accessor, '1', { get: function() {\n"
        "  getter_calls++; return 4; }, configurable: true });\n"
        "var accessor_total = accessor.reduce(function(acc, value) {\n"
        "  return acc + value;\n"
        "}, 0);\n"
        "if (total !== 4 || accessor_total !== 5 || getter_calls !== 1) "
        "throw new Error('reduce dense leaf changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("dense_reduce_revalidation", source,
        true, "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GT(trace.events[JS_OPT_ARRAY_REDUCE_DENSE_ELEMENT][1], 0u);
    EXPECT_GT(trace.events[JS_OPT_ARRAY_REDUCE_PREROOTED_ARGS][1], 0u);
    expect_trace_off_same("dense_reduce_revalidation", source, output, "ast");
}

TEST(JsOpt, MirNumberPlanUsesF64AndKeepsPartialFactsBoxed) {
    const char* source =
        "function nativeNumberLoop() {\n"
        "  let total = 0; for (let i = 0; i < 16; i++) total = total + 0.5;\n"
        "  return total === 8;\n"
        "}\n"
        "function boolMutation() {\n"
        "  let value = true; value = value + 0.5; return value === 1.5;\n"
        "}\n"
        "function partialNumber(value) { return value + 1; }\n"
        "if (!nativeNumberLoop() || !boolMutation() || partialNumber('n') !== 'n1') "
        "throw new Error('number plan changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_number_plan", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_number_plan", source, output);
}

TEST(JsOpt, BoxedLoopNumberPairKeepsCoercingFallback) {
    const char* source =
        "function pair(left, right, stringify) {\n"
        "  if (stringify) left = String(left);\n"
        "  let result;\n"
        "  for (let index = 0; index < 1; index++)\n"
        "    result = [left + right, left - right];\n"
        "  return result;\n"
        "}\n"
        "let numbers = pair(4, 3);\n"
        "if (numbers[0] !== 7 || numbers[1] !== 1) throw new Error('Number pair');\n"
        "let strings = pair('4', 3);\n"
        "if (strings[0] !== '43' || strings[1] !== 1) throw new Error('string pair');\n"
        "let changed = pair(4, 3, true);\n"
        "if (changed[0] !== '43' || changed[1] !== 1) throw new Error('widened pair');\n"
        "let calls = 0; let object = { valueOf() { calls++; return 4; } };\n"
        "let coerced = pair(object, 3);\n"
        "if (coerced[0] !== 7 || coerced[1] !== 1 || calls !== 2)\n"
        "  throw new Error('coercing pair');\n"
        "let big = pair(4n, 3n);\n"
        "if (big[0] !== 7n || big[1] !== 1n) throw new Error('BigInt pair');\n"
        "let zero = pair(-0, 0);\n"
        "if (!Object.is(zero[1], -0)) throw new Error('negative zero pair');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("boxed_loop_number_pair", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("boxed_loop_number_pair", source, output);
}

TEST(JsOpt, GuardedNumericPeerCarriesNumberThroughLoopState) {
    const char* source =
        "function blend(r, x, step) { return r + x * step; }\n"
        "function orbit(r, i, step, x, y) {\n"
        "  const cr = r + x * step, ci = i + y * step;\n"
        "  let zr = cr, zi = ci, count = 0;\n"
        "  while (count < 64) {\n"
        "    const zr2 = zr * zr, zi2 = zi * zi;\n"
        "    if (zr2 + zi2 > 16) return count;\n"
        "    const next = zr2 - zi2 + cr;\n"
        "    zi = 2 * zr * zi + ci; zr = next; count++;\n"
        "  }\n"
        "  return count;\n"
        "}\n"
        "function rewritten(r, x, step) { r += 'x'; return r + x * step; }\n"
        "function captured(r, x, step) {\n"
        "  function change() { r = '2'; }\n"
        "  change(); return r + x * step;\n"
        "}\n"
        "let coercions = 0;\n"
        "const values = ['2', 1n, { valueOf() { coercions++; return 3; } }];\n"
        "if (blend(2, 3, 0.5) !== 3.5 || blend(values[0], 2, 0.5) !== '21' ||\n"
        "    blend(values[2], 2, 0.5) !== 4 || coercions !== 1 ||\n"
        "    orbit(-1, -0.5, 0.005, 0, 0) !== 5 ||\n"
        "    rewritten(2, 2, 0.5) !== '2x1' ||\n"
        "    captured(2, 2, 0.5) !== '21')\n"
        "  throw new Error('guarded numeric peer changed semantics');\n"
        "let threw = false;\n"
        "try { blend(values[1], 2, 0.5); } catch (error) { threw = error instanceof TypeError; }\n"
        "if (!threw) throw new Error('BigInt addition did not retain the boxed path');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("guarded_numeric_peer", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("guarded_numeric_peer", source, output);
}

TEST(JsOpt, NumericBindingProofSeparatesInitializersFromLoopWrites) {
    const char* source =
        "function rotate(size) {\n"
        "  let a = 0, b = 0, c = 0, index = 0;\n"
        "  while (index < size) {\n"
        "    const next = a - b + size;\n"
        "    b = 2 * next * b + size;\n"
        "    a = next * next; c = b * b; index++;\n"
        "  }\n"
        "  return a + c;\n"
        "}\n"
        "function mutableSource(size) {\n"
        "  let seed = 0; seed = '2';\n"
        "  let carried = seed; const doubled = size * 2;\n"
        "  return carried + doubled;\n"
        "}\n"
        "function cycleWiden(size) {\n"
        "  let a = 0, b = 0, index = 0;\n"
        "  while (index < size) { a = b; b = a + 'x'; index++; }\n"
        "  return a;\n"
        "}\n"
        "function initializerCycle(size) {\n"
        "  let first = second, second = first; return first + size;\n"
        "}\n"
        "const dynamic = ['2'];\n"
        "if (rotate(1) !== 2 || rotate(2) !== 340 ||\n"
        "    rotate(dynamic[0]) !== 778408 || mutableSource(2) !== '24' ||\n"
        "    cycleWiden(2) !== '0x')\n"
        "  throw new Error('numeric binding cycle changed semantics');\n"
        "let rejected = false;\n"
        "try { initializerCycle(1); }\n"
        "catch (error) { rejected = error instanceof ReferenceError; }\n"
        "if (!rejected) throw new Error('initializer cycle lost its TDZ error');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("numeric_binding_cycle", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("numeric_binding_cycle", source, output);
}

TEST(JsOpt, NativeNumberUpdatesKeepPostfixAndGenericSemantics) {
    const char* source =
        "function nativeUpdate(value) {\n"
        "  let before = value++;\n"
        "  let after = --value;\n"
        "  return before * 10 + after;\n"
        "}\n"
        "function nativePostfix(value) { return value++; }\n"
        "function dynamicUpdate(value) { return value++; }\n"
        "if (nativeUpdate(2.5) !== 27.5 || !Object.is(nativePostfix(-0), -0) ||\n"
        "    dynamicUpdate('2') !== 2 || dynamicUpdate(1n) !== 1n) {\n"
        "  throw new Error('native update changed semantics');\n"
        "}\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("native_number_update", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("native_number_update", source, output);
}

TEST(JsOpt, NativeAliasCompoundAssignmentKeepsGenericSemantics) {
    const char* source =
        "function subtractLoop(x, y) {\n"
        "  let r = x; let q = 0;\n"
        "  while (r >= y) { r -= y; q++; }\n"
        "  return q;\n"
        "}\n"
        "function chainedSubtract(x, y) {\n"
        "  let first = x; let cursor = first; let count = 0;\n"
        "  while (cursor >= y) { cursor -= y; count++; }\n"
        "  return count;\n"
        "}\n"
        "function assignedSubtract(x, y) {\n"
        "  let first = x; let cursor = 0; cursor = first; let count = 0;\n"
        "  while (cursor >= y) { cursor -= y; count++; }\n"
        "  return count;\n"
        "}\n"
        "function overwrittenAlias(x, y) {\n"
        "  let cursor = 0; cursor = x; cursor = '12'; return cursor >= y;\n"
        "}\n"
        "if (subtractLoop(12, 3) !== 4 || subtractLoop('12', 3) !== 4 ||\n"
        "    subtractLoop('12', '3') !== 0 || subtractLoop(12n, 3n) !== 4) {\n"
        "  throw new Error('alias compound assignment changed semantics');\n"
        "}\n"
        "if (chainedSubtract(12, 3) !== 4 || chainedSubtract('12', 3) !== 4 ||\n"
        "    chainedSubtract('12', '3') !== 0 || chainedSubtract(12n, 3n) !== 4) {\n"
        "  throw new Error('chained alias compound assignment changed semantics');\n"
        "}\n"
        "if (assignedSubtract(12, 3) !== 4 || assignedSubtract('12', 3) !== 4 ||\n"
        "    assignedSubtract('12', '3') !== 0 || assignedSubtract(12n, 3n) !== 4 ||\n"
        "    !overwrittenAlias('not-a-number', 3)) {\n"
        "  throw new Error('assigned alias compound assignment changed semantics');\n"
        "}\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("native_alias_compound", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("native_alias_compound", source, output);
}

TEST(JsOpt, NativeForInitializerAliasKeepsGenericSemantics) {
    const char* source =
        "function sumUntil(start) {\n"
        "  let total = 0;\n"
        "  for (let cursor = start; cursor < 5; cursor += 1) total += cursor;\n"
        "  return total;\n"
        "}\n"
        "let coercions = 0;\n"
        "let numeric = { valueOf() { coercions++; return 2; } };\n"
        "if (sumUntil(2) !== 9 || sumUntil(2.5) !== 10.5 ||\n"
        "    sumUntil('x') !== 0 || sumUntil(numeric) !== 9 || coercions !== 3)\n"
        "  throw new Error('for initializer alias changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("native_for_initializer_alias", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("native_for_initializer_alias", source, output);
}

TEST(JsOpt, BoxedBodyClosedNumberLocalKeepsDynamicArgumentsGeneric) {
    const char* source =
        "function countTo(limit) {\n"
        "  let total = 0;\n"
        "  for (let index = 0; index < limit; index += 1) total += index;\n"
        "  return total;\n"
        "}\n"
        "function addOne(value) { let local = value; local += 1; return local; }\n"
        "let coercions = 0;\n"
        "let numeric = { valueOf() { coercions++; return 3; } };\n"
        "if (countTo(4) !== 6 || countTo('3') !== 3 || countTo(numeric) !== 3 ||\n"
        "    addOne('x') !== 'x1' || addOne(numeric) !== 4 || coercions !== 5)\n"
        "  throw new Error('boxed closed number local changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("boxed_closed_number_local", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("boxed_closed_number_local", source, output);
}

TEST(JsOpt, RuntimeHelperCensusKeepsGenericCoercionAndIndexSemantics) {
    const char* source =
        "function bump(value) { return value++; }\n"
        "function lower(value) { return --value; }\n"
        "function ordered(left, right) { return left < right; }\n"
        "function integralIndex(value) { const index = 1.0; return value[index]; }\n"
        "function indexed(value) { const index = 1.5; return value[index]; }\n"
        "let coercions = 0;\n"
        "let two = { valueOf() { coercions++; return 2; } };\n"
        "let five = { valueOf() { coercions++; return 5; } };\n"
        "let values = [7, 9]; values[1.5] = 'fractional';\n"
        "if (bump(two) !== 2 || lower(five) !== 4 || !ordered(two, five) ||\n"
        "    integralIndex(values) !== 9 || indexed(values) !== 'fractional' ||\n"
        "    coercions !== 4) {\n"
        "  throw new Error('runtime helper census changed generic semantics');\n"
        "}\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("runtime_helper_census", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("runtime_helper_census", source, output);
}

TEST(JsOpt, DiscardedGenericUpdateFusesToNumericAndUpdate) {
    const char* source =
        "function genericLoop(value) {\n"
        "  for (let index = 0; index < 4; index++) value++;\n"
        "  return value;\n"
        "}\n"
        "let coercions = 0;\n"
        "let value = { valueOf() { coercions++; return 2; } };\n"
        "if (genericLoop('2') !== 6 || genericLoop(value) !== 6 || coercions !== 1)\n"
        "  throw new Error('discarded update changed coercion or result');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("discarded_generic_update", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("discarded_generic_update", source, output);
}

TEST(JsOpt, CompanionDenseReadPreservesHoles) {
    const char* source =
        "function middle(values) {\n"
        "  let result = undefined;\n"
        "  for (let index = 0; index < 3; index++) {\n"
        "    if (index === 1) result = values[index];\n"
        "  }\n"
        "  return result;\n"
        "}\n"
        "let dense = [1, 2, 3]; dense.note = 'companion';\n"
        "let hole = new Array(3); hole[0] = 1; hole[2] = 3; hole.note = 'companion';\n"
        "if (middle(dense) !== 2 || middle(hole) !== undefined)\n"
        "  throw new Error('companion dense read changed own-element behavior');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("companion_dense_read", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("companion_dense_read", source, output);
}

TEST(JsOpt, MirNativeNumberIndexKeepsKeyUnboxed) {
    const char* source =
        "function nativeRead(value) { return value[0]; }\n"
        "function numericSum(value) {\n"
        "  let total = 0; for (let i = 0; i < value.length; i++) total += value[i];\n"
        "  return total;\n"
        "}\n"
        "function negativeZeroRead(value) { return value[-0]; }\n"
        "function negativeRead(value) { return value[-1]; }\n"
        "function fractionalRead(value) { const index = 1.5; return value[index]; }\n"
        "function nanRead(value) { return value[0 / 0]; }\n"
        "function infinityRead(value) { return value[1 / 0]; }\n"
        "function largeRead(value) { return value[4294967295]; }\n"
        "function stringRead(value) { return value[1]; }\n"
        "function partialRead(value, index) { return value[index]; }\n"
        "function packedTaggedRead() {\n"
        "  const values = ['dense', 'read']; let text = '';\n"
        "  for (let i = 0; i < values.length; i++) text += values[i]; return text;\n"
        "}\n"
        "function accessorFallbackRead() {\n"
        "  const values = ['stale']; Object.defineProperty(values, '0', {\n"
        "    get: function() { return 'accessor'; }, configurable: true });\n"
        "  return values[0];\n"
        "}\n"
        "var array = [4, 5]; array[-1] = 'negative'; array[1.5] = 'fractional';\n"
        "array[NaN] = 'nan'; array[Infinity] = 'infinity'; array[4294967295] = 'large';\n"
        "var hole = new Array(1); Object.prototype[0] = 'proto-index';\n"
        "var result = nativeRead(array) === 4 && numericSum(array) === 9 &&\n"
        "  numericSum(new Uint8Array([4, 5])) === 9 && fractionalRead(array) === 'fractional' &&\n"
        "  negativeZeroRead(array) === 4 && negativeRead(array) === 'negative' &&\n"
        "  nanRead(array) === 'nan' && infinityRead(array) === 'infinity' &&\n"
        "  largeRead(array) === 'large' && largeRead(new Uint8Array(1)) === undefined &&\n"
        "  stringRead('abc') === 'b' && partialRead(array, 1) === 5 &&\n"
        "  packedTaggedRead() === 'denseread' && accessorFallbackRead() === 'accessor' &&\n"
        "  nativeRead(hole) === 'proto-index';\n"
        "delete Object.prototype[0];\n"
        "if (!result) throw new Error('native index changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_native_index", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_native_index", source, output);
}

TEST(JsOpt, BoxedNumericArrayKeyKeepsDenseReadAndPropertyFallback) {
    const char* source =
        "function repeatedRead(table, wrapped) {\n"
        "  let total = 0;\n"
        "  for (let index = 0; index < 128; index += 1) total += table[wrapped[0]];\n"
        "  return total;\n"
        "}\n"
        "const table = [11, 22]; table.true = 7; table['1.5'] = 9; table['01'] = 5;\n"
        "const numeric = [1]; const zero = [0]; const negativeZero = [-0];\n"
        "const truthy = [true]; const fractional = [1.5]; const text = ['01'];\n"
        "const tiny = [Number.MIN_VALUE]; table[Number.MIN_VALUE] = 17;\n"
        "const hole = new Array(1); Object.prototype[0] = 33;\n"
        "const result = repeatedRead(table, numeric) === 2816 &&\n"
        "  repeatedRead(table, truthy) === 896 && repeatedRead(table, fractional) === 1152 &&\n"
        "  repeatedRead(table, text) === 640 &&\n"
        "  repeatedRead(table, zero) === 1408 &&\n"
        "  repeatedRead(table, negativeZero) === 1408 &&\n"
        "  repeatedRead(table, tiny) === 2176 &&\n"
        "  repeatedRead(hole, zero) === 4224 && hole[0] === 33;\n"
        "delete Object.prototype[0];\n"
        "if (!result) throw new Error('boxed numeric key changed property semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("boxed_numeric_array_key", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("boxed_numeric_array_key", source, output);
}

TEST(JsOpt, ArrayLengthExpansionInvalidatesPackedIndexedRead) {
    const char* source =
        "function twice(array) { let sum = 0;\n"
        "  for (let i = 0; i < 2; i++) sum += array[1]; return sum; }\n"
        "let calls = 0; const dense = [1];\n"
        "dense.length = { valueOf() { const temporary = [calls];\n"
        "  calls += 1; return temporary[0] + 3 - temporary[0]; } };\n"
        "const sparse = [1]; sparse.length = 500000;\n"
        "Object.prototype[1] = 99;\n"
        "const result = calls === 2 && twice(dense) === 198 &&\n"
        "  twice(sparse) === 198 &&\n"
        "  (1 in dense) && (1 in sparse);\n"
        "delete Object.prototype[1];\n"
        "if (!result) throw new Error('length-created hole bypassed prototype Get');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("array_length_packed_hole", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("array_length_packed_hole", source, output);
}

TEST(JsOpt, MirLiteralFieldPlanUsesExactShape) {
    const char* source =
        "function literalFields() {\n"
        "  const point = { x: 7.5, label: 'field' };\n"
        "  return point.x + ':' + point.label;\n"
        "}\n"
        "function makeReturnedPoint() { return { x: 3.5, label: 'returned' }; }\n"
        "function returnedFields() {\n"
        "  return makeReturnedPoint().x + ':' + makeReturnedPoint().label;\n"
        "}\n"
        "function consumeDirectArgument(point) { return point.x + ':' + point.label; }\n"
        "function directArgumentFields() {\n"
        "  return consumeDirectArgument({ x: 5.5, label: 'argument' });\n"
        "}\n"
        "function typeTransitionFallback() {\n"
        "  const point = { x: 1.5 }; point.x = 'changed'; return point.x;\n"
        "}\n"
        "function directStore() {\n"
        "  const point = { x: 1.5 }; point.x = 2.5; return point.x;\n"
        "}\n"
        "function frozenStoreFallback() {\n"
        "  const point = { x: 1.5 }; Object.freeze(point); point.x = 2.5; return point.x;\n"
        "}\n"
        "function accessorFallback() {\n"
        "  const point = { x: 1.5 }; let stored = 'accessor'; Object.defineProperty(point, 'x', {\n"
        "    get: function() { return stored; }, set: function(value) { stored = value; }, configurable: true });\n"
        "  point.x = 'setter';\n"
        "  return point.x;\n"
        "}\n"
        "class ClassFieldPlan {\n"
        "  x = 6.5; label = 'class';\n"
        "  read() { return this.x + ':' + this.label; }\n"
        "  store() { this.x = 8.5; return this.x; }\n"
        "}\n"
        "function classFields() {\n"
        "  const point = new ClassFieldPlan(); return point.read() + ':' + point.store();\n"
        "}\n"
        "function classAccessorEscapeFallback() {\n"
        "  const point = new ClassFieldPlan();\n"
        "  Object.defineProperty(point, 'x', { get: function() { return 'escaped'; }, configurable: true });\n"
        "  return point.read();\n"
        "}\n"
        "if (literalFields() !== '7.5:field' || returnedFields() !== '3.5:returned' ||\n"
        "    directArgumentFields() !== '5.5:argument' ||\n"
        "    directStore() !== 2.5 ||\n"
        "    typeTransitionFallback() !== 'changed' || frozenStoreFallback() !== 1.5 ||\n"
        "    accessorFallback() !== 'setter' || classFields() !== '6.5:class:8.5' ||\n"
        "    classAccessorEscapeFallback() !== 'escaped:class') throw new Error('field plan changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_literal_field", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_literal_field", source, output);
}

TEST(JsOpt, GenericBinaryCoercionRoutesCaughtErrors) {
    const char* source =
        "function symbolMultiply() {\n"
        "  try { return Symbol('bad') * 2; }\n"
        "  catch (error) { return error instanceof TypeError; }\n"
        "}\n"
        "function valueOfAdd() {\n"
        "  const value = { valueOf() { throw new Error('coercion'); } };\n"
        "  try { return 1 + value; }\n"
        "  catch (error) { return error.message; }\n"
        "}\n"
        "function getterMultiply() {\n"
        "  const point = { x: 1.5 };\n"
        "  Object.defineProperty(point, 'x', { get() { return Symbol('bad'); } });\n"
        "  try { return point.x * 2; }\n"
        "  catch (error) { return error instanceof TypeError; }\n"
        "}\n"
        "if (!symbolMultiply() || valueOfAdd() !== 'coercion' ||\n"
        "    !getterMultiply()) throw new Error('binary coercion escaped catch');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("generic_binary_catch", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("generic_binary_catch", source, output);
}

TEST(JsOpt, ExactMathMaxCallKeepsGetArgumentsAndFallback) {
    const char* source =
        "const original = Math.max; let order = '';\n"
        "function first() { order += 'a'; return -0; }\n"
        "function second() { order += 'b'; return 0; }\n"
        "function maxPair(a, b) { return Math.max(a, b); }\n"
        "for (let i = 0; i < 16; i++) {\n"
        "  if (!Object.is(maxPair(first(), second()), 0)) throw new Error('zero');\n"
        "}\n"
        "if (order !== 'ab'.repeat(16) || !Object.is(maxPair(-0, -0), -0) ||\n"
        "    !Number.isNaN(maxPair(NaN, 1)) ||\n"
        "    maxPair(1e308, 2e307) !== 1e308) throw new Error('numeric max');\n"
        "let calls = 0; const coercing = { valueOf() { calls++; return 4; } };\n"
        "if (maxPair(1, coercing) !== 4 || calls !== 1) throw new Error('coercion');\n"
        "function replace() { Math.max = (a, b) => 77; return 5; }\n"
        "if (Math.max(2, replace()) !== 5 || Math.max(2, 3) !== 77)\n"
        "  throw new Error('retrieved callable');\n"
        "Math.max = original;\n"
        "function shadow(Math) { return Math.max(2, 3); }\n"
        "if (shadow({ max(a, b) { return a + b + 1; } }) !== 6)\n"
        "  throw new Error('shadowed Math');\n"
        "Object.defineProperty(Math, 'max', { configurable: true, get() {\n"
        "  throw new Error('get failed'); } });\n"
        "let caught = false; try { Math.max(1, 2); } catch (error) {\n"
        "  caught = error.message === 'get failed'; }\n"
        "Object.defineProperty(Math, 'max', { configurable: true, writable: true,\n"
        "  value: original });\n"
        "if (!caught) throw new Error('Get escaped catch');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("exact_math_max_call", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("exact_math_max_call", source, output);
}

TEST(JsOpt, GuardedNumericWhileKeepsIndexedReadsAndGenericEntry) {
    const char* source =
        "function probe(start, hole) {\n"
        "  const items = [1, 2, 3];\n"
        "  if (hole) delete items[1];\n"
        "  let index = start[0]; let total = 0;\n"
        "  while (index < 3) {\n"
        "    if (items[index] === 2) break;\n"
        "    total += items[index]; index++;\n"
        "  }\n"
        "  return [index, total];\n"
        "}\n"
        "let getterCalls = 0;\n"
        "Object.defineProperty(Object.prototype, '1', { configurable: true,\n"
        "  get() { getterCalls++; return 2; } });\n"
        "const number = probe([0], false); const text = probe(['0'], false);\n"
        "const missing = probe([0], true); const zero = probe([-0], false);\n"
        "const nan = probe([NaN], false); const wide = probe([1e308], false);\n"
        "let coercionThrows = false; const bad = { valueOf() {\n"
        "  throw new Error('index coercion'); } };\n"
        "try { probe([bad], false); } catch (error) {\n"
        "  coercionThrows = error.message === 'index coercion'; }\n"
        "let symbolThrows = false; try { probe([Symbol('index')], false); }\n"
        "catch (error) { symbolThrows = error instanceof TypeError; }\n"
        "delete Object.prototype[1];\n"
        "if (number[0] !== 1 || number[1] !== 1 || text[0] !== 1 ||\n"
        "    text[1] !== 1 || missing[0] !== 1 || missing[1] !== 1 ||\n"
        "    getterCalls !== 1 || zero[0] !== 1 || zero[1] !== 1 ||\n"
        "    !Number.isNaN(nan[0]) || nan[1] !== 0 ||\n"
        "    wide[0] !== 1e308 || wide[1] !== 0 ||\n"
        "    !coercionThrows || !symbolThrows)\n"
        "  throw new Error('guarded while changed Number or Get');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("guarded_numeric_while", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("guarded_numeric_while", source, output);
}

TEST(JsOpt, RecursiveLiteralReturnShapeUsesGuardedMapSlots) {
    const char* source =
        "function makeNode(depth) {\n"
        "  if (depth === 0) return { left: null, right: null };\n"
        "  return { left: makeNode(depth - 1), right: makeNode(depth - 1) };\n"
        "}\n"
        "function checkNode(node) {\n"
        "  if (node.left === null) return 1;\n"
        "  return 1 + checkNode(node.left) + checkNode(node.right);\n"
        "}\n"
        "if (checkNode(makeNode(2)) !== 7 ||\n"
        "    checkNode({ left: null, right: null }) !== 1)\n"
        "  throw new Error('recursive literal plan changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("recursive_literal_field", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("recursive_literal_field", source, output);
}

namespace {

struct MvpMirTuningCase {
    const char* name;
    const char* fixture;
    const char* source;
};

// keep callback-free admission cases separate: reflection would disable their numeric proofs.
static const MvpMirTuningCase kMvpMirTuningCases[] = {
    {"ScalarLoopBesideDynamicSource", "mvp_scalar_loop_region", R"JS(
function sum(n) {
    let total = 0;
    for (let i = 0; i < n && i < 4; i++) total += i;
    return total;
}
function dynamic() { return eval('40 + 2'); }
if (dynamic() !== 42 || sum(4) !== 6 || sum(Infinity) !== 6 ||
    sum(NaN) !== 0 || sum(-0) !== 0 || sum('3') !== 3 ||
    sum(undefined) !== 0 || sum(null) !== 0 || sum(true) !== 0 || sum(3n) !== 3)
    throw new Error('scalar loop result');
let conversions = 0;
const bound = { valueOf() { conversions++; return 3; } };
if (sum(bound) !== 3 || conversions !== 4) throw new Error('replayed loop conversion');
const marker = {};
let attempts = 0, caught;
try { sum({ valueOf() { if (++attempts === 2) throw marker; return 3; } }); }
catch (error) { caught = error; }
if (caught !== marker || attempts !== 2) throw new Error('loop throw');
let typeError = false;
try { sum(Symbol('limit')); } catch (error) { typeError = error instanceof TypeError; }
if (!typeError) throw new Error('loop symbol conversion');
console.log('OPT_OK');
)JS"},
    {"StringEqualityKernel", "mvp_string_equality", R"JS(
function same(a, b, expected) {
    if ((a === b) !== expected || (a == b) !== expected ||
        (a !== b) === expected || (a != b) === expected)
        throw new Error('string equality');
}
function order(a, b) {
    return a < b && b > a && a <= b && b >= a;
}
function classify(value) {
    switch (value) {
        case '😀': return 1;
        case 'a\0b': return 2;
        default: return 0;
    }
}
const values = ['', '', 'a', 'a', 'ab', 'a\0b', 'a\0c', 'é',
    String.fromCharCode(233), '😀', String.fromCharCode(0xd83d, 0xde00),
    '\ud83d', '\ude00', '😁', 'prefix', 'prefix-long'];
const groups = [0, 0, 1, 1, 2, 3, 4, 5, 5, 6, 6, 7, 8, 9, 10, 11];
for (let i = 0; i < values.length; i++)
    for (let j = 0; j < values.length; j++)
        same(values[i], values[j], groups[i] === groups[j]);
if (!order('a', 'ab') || !order('a\0b', 'a\0c') || !order('😀', '\ue000') ||
    classify(values[10]) !== 1 || classify(values[5]) !== 2 || classify('a') !== 0)
    throw new Error('string ordering or switch');
let effects = '';
function left() { effects += 'l'; return 'a'; }
function right() { effects += 'r'; return 'a'; }
if (!(left() === right()) || effects !== 'lr') throw new Error('operand evaluation');
console.log('OPT_OK');
)JS"},
    {"PrimitiveReceiverBesideHostImport", "mvp_primitive_receiver_host", R"JS(
const fs = require("fs");
function missing(value) { return value.absent; }
function text(value) { return value.toString(); }
function nullable(value) { return value.absent; }
if (!fs.existsSync("test/test_js_opt_gtest.cpp") ||
    missing("abc") !== undefined || missing(42) !== undefined || missing(true) !== undefined ||
    text("abc") !== "abc" || text(42) !== "42" || text(false) !== "false")
    throw new Error("primitive property changed beside native import");
let nullError = false, undefinedError = false;
try { nullable(null); } catch (error) { nullError = error instanceof TypeError; }
try { nullable(undefined); } catch (error) { undefinedError = error instanceof TypeError; }
if (!nullError || !undefinedError) throw new Error("nullish property lost its error");
console.log("OPT_OK");
)JS"},
    {"NativeCallGuard", "mvp_native_call_guard", R"JS(
const fs = require("fs");
let effects = "";
function invoke(fn, path) { return fn((effects += "A", path)); }
function guest(path) { effects += "G"; return path === "test/test_js_opt_gtest.cpp"; }
const path = "test/test_js_opt_gtest.cpp";
if (!invoke(fs.existsSync, path) || effects !== "A" ||
    !invoke(guest, path) || effects !== "AAG")
    throw new Error("native or guest call changed arguments");
let caught = false;
try { invoke({}, path); } catch (error) { caught = error instanceof TypeError; }
if (!caught || effects !== "AAGA") throw new Error("invalid call skipped or replayed argument");
const marker = { kept: 42 };
function throwing() { effects += "T"; throw marker; }
caught = false;
try { invoke(throwing, path); } catch (error) { caught = error === marker; }
if (!caught || effects !== "AAGAAT") throw new Error("call completion replayed effects");
console.log("OPT_OK");
)JS"},
    {"DeclaredFunctionGlobalRead", "mvp_declared_function_global_read", R"JS(
function dynamicNeighbor() { return eval("1"); }
function helper(value) { return value + 1; }
function invoke() { return helper(41); }
const first = invoke();
globalThis.helper = value => value + 2;
if (dynamicNeighbor() !== 1 || first !== 42 || invoke() !== 43 ||
    Object.getOwnPropertyDescriptor(globalThis, "helper").configurable)
    throw new Error("declared function read lost live object binding");
console.log("OPT_OK");
)JS"},
    {"DenseLoopBesideEval", "mvp_local_dense_loop", R"JS(
function dynamicNeighbor() { return eval("1"); }
function sum(hole) {
    const values = [1, 2, 3, 4];
    if (hole) delete values[2];
    let total = 0;
    for (let index = 0; index < 4; index++) {
        total += values[0] === 1 ? 1 : 0;
        total += values[index] === index + 1 ? 1 : 0;
    }
    return total;
}
let getterCalls = 0;
let throwRead = false;
const marker = new Error("read marker");
Object.defineProperty(Array.prototype, "2", {
    configurable: true,
    get() { getterCalls++; if (throwRead) throw marker; return 3; }
});
let dense, sparse, caught = false;
try {
    dense = sum(false);
    sparse = sum(true);
    throwRead = true;
    try { sum(true); } catch (error) { caught = error === marker; }
} finally {
    delete Array.prototype[2];
}
if (dynamicNeighbor() !== 1 || dense !== 8 || sparse !== 8 || getterCalls !== 2 || !caught)
    throw new Error("local dense loop changed fallback effects");
console.log("OPT_OK");
)JS"},
    {"NumberComparisonCoercion", "mvp_number_comparison_coercion", R"JS(
function compare(values, number) {
    const value = values[0];
    return (value < number ? 1 : 0) | (value <= number ? 2 : 0) |
        (value > number ? 4 : 0) | (value >= number ? 8 : 0) |
        (number < value ? 16 : 0) | (number <= value ? 32 : 0) |
        (number > value ? 64 : 0) | (number >= value ? 128 : 0);
}
function check(value, expected) {
    if (compare([value], 4) !== expected) throw new Error("numeric comparison");
}
check(3, 195); check("3", 195); check(4, 170); check(5, 60);
check(null, 195); check(false, 195); check(undefined, 0); check(NaN, 0);
check(Infinity, 60); check(-Infinity, 195);
if (compare([], 4) !== 0 || compare([-0], 0) !== 170)
    throw new Error("numeric comparison absence or signed zero");
let calls = 0;
const object = { valueOf() { calls++; return "3"; } };
check(object, 195);
if (calls !== 8) throw new Error("repeated conversion");
const marker = { tag: 42 };
let caught = false;
try { compare([{ valueOf() { calls++; throw marker; } }], 4); }
catch (error) { caught = error === marker; }
if (!caught || calls !== 9) throw new Error("conversion exception");
let symbolCalls = 0, symbolError = false;
try { compare([{ valueOf() { symbolCalls++; return Symbol("number"); } }], 4); }
catch (error) { symbolError = error instanceof TypeError; }
if (!symbolError || symbolCalls !== 1) throw new Error("symbol conversion");
let events = "";
const observed = { get 0() {
    events += "G";
    return { valueOf() { events += "C"; return 3; } };
} };
function ordered(values) { return values[0] < (events += "R", 4); }
function reversed(values) { return (events += "L", 4) > values[0]; }
if (!ordered(observed) || events !== "GRC") throw new Error("operand order");
events = "";
if (!reversed(observed) || events !== "LGC") throw new Error("reverse operand order");
console.log("OPT_OK");
)JS"},
    {"IntegralIndexBesideEval", "mvp_local_integral_index", R"JS(
function dynamicNeighbor() { return eval("1"); }
function sum(limit, hole) {
    const values = [10, 20, 30];
    if (hole) delete values[1];
    let index = 0, total = 0;
    while (index < limit) {
        total += values[index];
        index++;
    }
    return total;
}
function fractional(half) {
    const values = [10, 20];
    values["0.5"] = 7;
    let index = 0;
    if (half) index += 0.5;
    return values[index];
}
let reads = 0, conversions = 0, throwing = false, caught = false;
const marker = new Error("index getter");
Object.defineProperty(Array.prototype, "1", {
    configurable: true,
    get() { reads++; if (throwing) throw marker; return 20; }
});
let dense, sparse;
try {
    dense = sum(3, false);
    sparse = sum({valueOf() { conversions++; return 3; }}, true);
    throwing = true;
    try { sum(3, true); } catch (error) { caught = error === marker; }
} finally {
    delete Array.prototype[1];
}
if (dynamicNeighbor() !== 1 || dense !== 60 || sparse !== 60 ||
    reads !== 2 || conversions !== 4 || !caught || sum(NaN, false) !== 0 ||
    sum(-0, false) !== 0 || fractional(false) !== 10 || fractional(true) !== 7)
    throw new Error("local integer index lost fallback or fractional writes");
console.log("OPT_OK");
)JS"},
    {"OrderedLoopBesideEval", "mvp_local_ordered_loop", R"JS(
function dynamicNeighbor() { return eval("1"); }
function sum(mode, wipe) {
    const values = [1, 2, 3];
    let index = 0, total = 0;
    if (mode === 1) index = void 0;
    if (mode === 2) index = 0 / 0;
    if (mode === 3) index = 1 / 0;
    if (mode === 4) index = -0;
    while (index < 3) {
        total += values[index] === index + 1 ? index : 0;
        if (wipe && index === 1) index = void 0;
        total += index;
        index++;
    }
    return [index, total];
}
function ownEval() {
    let index = 0, total = 0;
    while (index < 3) {
        eval("index = undefined");
        total += index;
        index++;
    }
    return [index, total];
}
const normal = sum(0, false), absent = sum(1, false), nan = sum(2, false);
const wide = sum(3, false), zero = sum(4, false), wiped = sum(0, true), evaluated = ownEval();
if (dynamicNeighbor() !== 1 || normal[0] !== 3 || normal[1] !== 6 ||
    absent[0] !== undefined || absent[1] !== 0 ||
    !Number.isNaN(nan[0]) || nan[1] !== 0 || wide[0] !== Infinity || wide[1] !== 0 ||
    zero[0] !== 3 || zero[1] !== 6 || !Number.isNaN(wiped[0]) || !Number.isNaN(wiped[1]) ||
    !Number.isNaN(evaluated[0]) || !Number.isNaN(evaluated[1]))
    throw new Error("local ordered loop changed Number or eval effects");
console.log("OPT_OK");
)JS"},
    {"SourceConstructorLayout", "mvp_source_constructor_layout", R"JS(
function create(a,b) { return new Record(a,b); }
function Record(a,b) { this.a=a; this.b=b; }
let one=create(3,5),two=create('text',null);
Object.defineProperty(Record.prototype,'a',{set(v){this.seen=v},configurable:true});
let three=create(7,9);
if (one.a!==3 || one.b!==5 || two.a!=='text' || two.b!==null ||
    three.seen!==7 || Object.hasOwn(three,'a') || three.b!==9)
    throw new Error('source constructor layout or inherited setter');
console.log('OPT_OK');
)JS"},
    {"SourcePrototypeMethodTarget", "mvp_source_prototype_method", R"JS(
function call(o,x) { return o.read(x); }
function Record(value) { this.value=value; }
Record.prototype={read:function(x){return this.value+x}};
let object=new Record(7),total=0;
for(let i=0;i<4;i++)total+=call(object,i);
let captured=object.read((Record.prototype.read=function(x){return 100+x},2));
if(total!==34 || captured!==9 || call(object,3)!==103)
    throw new Error('source method target or argument order');
console.log('OPT_OK');
)JS"},
    {"ReflectiveOwnDataUsesSharedLookup", "mvp_reflective_own_data", R"JS(
function read(object) { return object.value; }
function C(value) { this.value = value; }
const object = new C(7);
Object.setPrototypeOf(object, {value: 11});
if (read(object) !== 7) throw new Error('own data read');
Object.defineProperty(object, 'value', {get() { return 9; }, configurable: true});
if (read(object) !== 9) throw new Error('accessor fallback');
delete object.value;
if (read(object) !== 11) throw new Error('inherited fallback');
console.log('OPT_OK');
)JS"},
    {"BoundedNativeRecursion", "mvp_bounded_native_recursion", R"JS(
function count(n) {
    let one = 1;
    if (n === 0) return one;
    return one + count(n - 1);
}
function rotate(n, a, b) {
    if (n === 0) return 100 * a + b;
    return rotate(n - 1, b, a);
}
if (count(40) !== 41 || rotate(7, 2, 3) !== 302)
    throw new Error('recursive scalar result or argument snapshot');
console.log('OPT_OK');
)JS"},
    {"BoundedMethodRecursion", "mvp_bounded_method_recursion", R"JS(
class Counter {
    constructor(value) { this.value = value; }
    sum(n) {
        if (n === 0) return this.value;
        let total = 0;
        for (let i = 0; i < 2; i++) total += this.sum(n - 1);
        return total;
    }
    branch(n) {
        if (n < 2) return this.value;
        let total = 0;
        for (let i = 0; i < 2; i++) total += this.branch(n - 1) + this.branch(n - 2);
        return total;
    }
}
const a = new Counter(2), b = new Counter(7);
if (a.sum(3) !== 16 || a.value !== 2 || b.sum(2) !== 28 || b.value !== 7)
    throw new Error('recursive method receiver or local snapshot');
if (a.branch(4) !== 56 || b.branch(3) !== 70)
    throw new Error('branching method receiver or recursive result');
console.log('OPT_OK');
)JS"},
    {"NonrecursiveEarlyReturnKeepsCall", "mvp_nonrecursive_early_return", R"JS(
function scan(n) {
    let total = 0;
    for (let i = 0; i < n; i++) total += i;
    if (total > 0) return total;
    return 0;
}
function driver(n) { return scan(n); }
if (driver(10) !== 45 || driver(0) !== 0)
    throw new Error('nonrecursive early return');
console.log('OPT_OK');
)JS"},
    {"ClosedImplicitGlobalNumericKey", "mvp_implicit_numeric_key", R"JS(
function fill() {
    const values = [0, 0, 0];
    for (implicitIndex = 0; implicitIndex < 3; implicitIndex++)
        values[implicitIndex] = implicitIndex + 1;
    return values[0] + values[1] + values[2];
}
if (fill() !== 6) throw new Error('implicit numeric key');
console.log('OPT_OK');
)JS"},
    {"ImplicitKeyDestructuringRejectsNumericProof", "mvp_implicit_destructured_key", R"JS(
function fill() {
    const values = [1];
    implicitKey = 0;
    [[implicitKey]] = [['named']];
    values[implicitKey] = 7;
    return values[0] === 1 && values.named === 7;
}
if (!fill()) throw new Error('destructuring bypassed key inventory');
console.log('OPT_OK');
)JS"},
    {"ReflectiveGlobalRetainsPropertyFallback", "mvp_reflective_global_key", R"JS(
function fill() {
    const values = [1];
    implicitKey = 0;
    globalThis.implicitKey = 'named';
    values[implicitKey] = 7;
    return values[0] === 1 && values.named === 7;
}
if (!fill()) throw new Error('reflective global bypassed key fallback');
console.log('OPT_OK');
)JS"},
    {"UnknownArrayNumericConsumer", "mvp_unknown_array_numeric_consumer", R"JS(
function product(a, b) { return a[0] * b[0]; }
function difference(a, b) { return a[0] - b[0]; }
if (product(['7'], [2]) !== 14 || difference([[7]], [2]) !== 5 ||
    product([5e-324], [2]) !== 1e-323 || !isNaN(product([], [2])) ||
    !isNaN(difference([undefined], [2])))
    throw new Error('numeric element conversion or absence');
console.log('OPT_OK');
)JS"},
    {"NumericConsumerRetainsCallbacksAndOwnership", "mvp_numeric_consumer_callbacks", R"JS(
function product(a, b) { return a[0] * b.value; }
let order = '';
const a = [{ valueOf() { order += 'a'; return 7; } }];
const b = { get value() { order += 'b'; return 2; } };
if (product(a, b) !== 14 || order !== 'ba')
    throw new Error('operand coercion order');
const wide = [5e-324];
const mutating = { get value() { wide[0] = 1; return 2; } };
if (product(wide, mutating) !== 1e-323)
    throw new Error('scalar element lifetime');
const hole = new Array(1);
Array.prototype[0] = 9;
const inherited = product(hole, { value: 2 });
delete Array.prototype[0];
if (inherited !== 18) throw new Error('prototype element fallback');
console.log('OPT_OK');
)JS"},
    {"RepeatedDeferredNumericKey", "mvp_repeated_deferred_numeric_key", R"JS(
const keys = [0];
function put(owner) {
    for (let i = 0; i < 2; i++) owner[keys[0]] = i + 10;
}
const array = [], object = {};
put(array); keys[0] = 1; put(array);
keys[0] = true; put(object); keys[0] = null; put(object);
keys[0] = 1.5; put(object); keys[0] = -0; put(array);
if (array.length !== 2 || array[0] !== 11 || array[1] !== 11 ||
    object.true !== 11 || object.null !== 11 || object['1.5'] !== 11)
    throw new Error('deferred Number or named key');
console.log('OPT_OK');
)JS"},
    {"DeferredObjectKeyKeepsRhsOrder", "mvp_deferred_object_key_order", R"JS(
function put(owner, key) { owner[key] = rhs(); }
function rhs() { order += 'r'; index = 1; return 7; }
let order = '', index = 0;
const key = { toString() { order += 'k'; return index; } };
const array = [];
put(array, key);
if (order !== 'rk' || array[0] !== undefined || array[1] !== 7)
    throw new Error('deferred key converted before RHS');
console.log('OPT_OK');
)JS"},
};

class JsMvpMirOpt : public ::testing::TestWithParam<MvpMirTuningCase> {};

TEST_P(JsMvpMirOpt, EmissionAndSemantics) {
    const MvpMirTuningCase& test = GetParam();
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture(test.fixture, test.source, &trace, output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same(test.fixture, test.source, output);
}

INSTANTIATE_TEST_SUITE_P(Tuning, JsMvpMirOpt, ::testing::ValuesIn(kMvpMirTuningCases),
    [](const ::testing::TestParamInfo<MvpMirTuningCase>& info) { return info.param.name; });

}  // namespace

TEST(JsOpt, StringLeavesProfileAsciiAndUnicode) {
    const char* source =
        "var ascii = 'ab,cd'; var asciiNeedle = new String('b'); var unicode = 'A😀,B';\n"
        "var value = ascii.indexOf(asciiNeedle) + ascii.split(',').length + ascii.slice(1).length +\n"
        "  ascii.charCodeAt(0.5) + (ascii + 'z').length;\n"
        "value += unicode.indexOf('😀') + unicode.split(',').length + unicode.slice(1).length +\n"
        "  unicode.charCodeAt(1) + (unicode + 'z').length;\n"
        "var escaped = '%' + 'F'; escaped = escaped + '0'; escaped = escaped + '%';\n"
        "escaped = escaped + '9'; escaped = escaped + 'F'; escaped = escaped + '%';\n"
        "escaped = escaped + '9'; escaped = escaped + '9'; escaped = escaped + '%';\n"
        "escaped = escaped + '8'; escaped = escaped + '2';\n"
        "var decoded = decodeURIComponent(escaped);\n"
        "if (!(value > 0) || decoded.length !== 2 || decoded.charCodeAt(0) !== 55357 ||\n"
        "    decoded.charCodeAt(1) !== 56898)\n"
        "  throw new Error('string leaf profile changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("string_leaves", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("string_leaves", source, output);
}

TEST(JsOpt, TaggedAsciiSplitKeepsElementAndLimitSemantics) {
    const char* source =
        "let parts = 'a,,b,'.split(',');\n"
        "if (parts.length !== 4 || parts[0] !== 'a' || parts[1] !== '' ||\n"
        "    parts[2] !== 'b' || parts[3] !== '')\n"
        "  throw new Error('literal split elements changed');\n"
        "parts[1] = 'x'; parts.push('z');\n"
        "if (parts[1] !== 'x' || parts[4] !== 'z')\n"
        "  throw new Error('split result mutation changed');\n"
        "let limited = 'a,b,c'.split(',', 2);\n"
        "if (limited.length !== 2 || limited[0] !== 'a' || limited[1] !== 'b')\n"
        "  throw new Error('split limit changed');\n"
        "let unicode = 'A😀,B'.split(',');\n"
        "if (unicode.length !== 2 || unicode[0] !== 'A😀' || unicode[1] !== 'B')\n"
        "  throw new Error('unicode split fallback changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("tagged_ascii_split", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("tagged_ascii_split", source, output);
}

TEST(JsOpt, MirAsciiStringCallsKeepCapabilityFallback) {
    const char* source =
        "function scan(text, needle, index) { return text.indexOf(needle) + text.charCodeAt(index); }\n"
        "if (scan('trace', 'a', 1) !== 116) throw new Error('ASCII intrinsic miss');\n"
        "var original = String.prototype.indexOf; var calls = 0;\n"
        "String.prototype.indexOf = function(value) { calls += 1; return value === 'a' ? 40 : -1; };\n"
        "if (scan('trace', 'a', 1) !== 154 || calls !== 1) throw new Error('replacement bypassed');\n"
        "String.prototype.indexOf = original;\n"
        "if (scan('tracé', 'é', 4) !== 237)\n"
        "  throw new Error('Unicode fallback changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_ascii_string_call", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_ascii_string_call", source, output);
}

TEST(JsOpt, AsciiSubstringValueCacheReusesLeaves) {
    const char* source =
        "var source = 'alpha:bravo'; var text = '';\n"
        "for (var i = 0; i < 4; i++) text += source.slice(0, 5);\n"
        "if (text !== 'alphaalphaalphaalpha') throw new Error('substring cache changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("ascii_substring_cache", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("ascii_substring_cache", source, output);
}

TEST(JsOpt, NonExtensibleArrayFallsBack) {
    const char* source =
        "var a = [1, 'seed']; Object.preventExtensions(a); a[2] = 1;\n"
        "console.log(a.length); console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("array_non_extensible", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("array_non_extensible", source, output);
}

TEST(JsOpt, Result29NumberIndexedLaneUsesSharedReferenceSemantics) {
    const char* source =
        "var array = [10, 20]; var numberKey = 1.0;\n"
        "var old = array[numberKey]; array[numberKey] = old + 5;\n"
        "if (old !== 20 || array[1] !== 25) throw new Error('bad indexed lane');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("result29_number_indexed_lane", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("result29_number_indexed_lane", source, output);
}

TEST(JsOpt, Result29TypedArrayUsesSharedReferenceSemantics) {
    const char* source =
        "function indexedGuards() {\n"
        "  const typed = new Uint8Array(8); const exact = 1 | 0;\n"
        "  typed[exact] = 3; typed[2] = 5;\n"
        "  return typed[exact] + typed[2];\n"
        "}\n"
        "if (indexedGuards() !== 8) throw new Error('typed array lane changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("result29_typed_array_guard", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("result29_typed_array_guard", source, output);
}

TEST(JsOpt, Result29TypedArrayGuardRejectsShadowedConstructor) {
    const char* source =
        "function shadowed(Uint8Array) {\n"
        "  var values = new Uint8Array(2); values[0] = 7; return values[0];\n"
        "}\n"
        "function FakeTypedArray(length) { return {0: 1, length: length}; }\n"
        "if (shadowed(FakeTypedArray) !== 7 || shadowed(globalThis.Uint8Array) !== 7)\n"
        "  throw new Error('shadowed constructor was specialized');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("result29_shadowed_typed_array", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("result29_shadowed_typed_array", source, output);
}

TEST(JsOpt, OrdinaryEnumerationInspectsDescriptorsWithoutMaterializingThem) {
    const char* source =
        "var proto = { inherited: 7 };\n"
        "var object = Object.create(proto); object.own = 1;\n"
        "Object.defineProperty(object, 'hidden', { value: 2, enumerable: false });\n"
        "var objectKeys = []; for (var key in object) objectKeys.push(key);\n"
        "var values = Object.values(object).join(',');\n"
        "var array = [3, 4]; array.extra = 5;\n"
        "Object.defineProperty(array, '1', { enumerable: false });\n"
        "var arrayKeys = []; for (var index in array) arrayKeys.push(index);\n"
        "var arrayValues = Object.values(array).join(',');\n"
        "if (objectKeys.join(',') !== 'own,inherited' || values !== '1' ||\n"
        "    arrayKeys.join(',') !== '0,extra' || arrayValues !== '3,5')\n"
        "  throw new Error('ordinary enumeration changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("ordinary_enumeration_inspect", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("ordinary_enumeration_inspect", source, output);
}

TEST(JsOpt, StaticNumericArrayLiteralUsesCompactInitializer) {
    const char* source =
        "var first = [0, 1.5, 2, 3];\n"
        "var second = [0, 1.5, 2, 3];\n"
        "var nested = [[4, 5, 6], [7, 8, 9]];\n"
        "first[1] = 11; nested[0][0] = 12;\n"
        "if (second[1] !== 1.5 || nested[1][2] !== 9 ||\n"
        "    first.join(',') !== '0,11,2,3' || nested[0][0] !== 12)\n"
        "  throw new Error('static numeric array literal changed identity');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("static_numeric_array_literal", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("static_numeric_array_literal", source, output);
}

TEST(JsOpt, StaticPrimitiveObjectLiteralUsesCompactInitializer) {
    const char* source =
        "var first = { number: 1.5, label: 'first', enabled: true, absent: null, number: 2 };\n"
        "var second = { number: 1.5, label: 'first', enabled: true, absent: null, number: 2 };\n"
        "first.number = 9; first.label = 'changed'; first.extra = 7;\n"
        "var descriptor = Object.getOwnPropertyDescriptor(second, 'number');\n"
        "if (second.number !== 2 || second.label !== 'first' || !second.enabled ||\n"
        "    second.absent !== null || Object.keys(second).join(',') !==\n"
        "    'number,label,enabled,absent' || !descriptor.writable ||\n"
        "    !descriptor.enumerable || !descriptor.configurable || first === second)\n"
        "  throw new Error('static object literal changed identity or properties');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("static_primitive_object_literal", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("static_primitive_object_literal", source, output);
}

TEST(JsOpt, StaticCompositeLiteralRecipePreservesFreshNestedValues) {
    const char* source =
        "function makeValue() {\n"
        "  return { nested: { list: [1, , 3], marker: 'first', marker: 'last' }, ready: true };\n"
        "}\n"
        "var first = makeValue(); var second = makeValue();\n"
        "first.nested.list[0] = 9; first.nested.marker = 'changed';\n"
        "if (second === first || second.nested === first.nested ||\n"
        "    second.nested.list[0] !== 1 || (1 in second.nested.list) ||\n"
        "    second.nested.list[2] !== 3 || second.nested.marker !== 'last' ||\n"
        "    Object.keys(second).join(',') !== 'nested,ready')\n"
        "  throw new Error('static composite literal recipe changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("static_composite_literal_recipe", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("static_composite_literal_recipe", source, output);
}

TEST(JsOpt, ConstructorAssignedFieldsUseGuardedLayout) {
    const char* source =
        "class ConstructorAssignedPlan {\n"
        "  constructor() { this.x = 6.5; this.label = 'constructor'; }\n"
        "  read() { return this.x + ':' + this.label; }\n"
        "  store() { this.x = 8.5; return this.x; }\n"
        "}\n"
        "var point = new ConstructorAssignedPlan();\n"
        "if (Object.keys(point).join(',') !== 'x,label' ||\n"
        "    point.read() !== '6.5:constructor' || point.store() !== 8.5)\n"
        "  throw new Error('constructor layout changed source-order properties');\n"
        "Object.defineProperty(point, 'x', { get: function() { return 'escaped'; }, configurable: true });\n"
        "if (point.read() !== 'escaped:constructor')\n"
        "  throw new Error('constructor layout skipped accessor fallback');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("constructor_assigned_fields", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("constructor_assigned_fields", source, output);
}

TEST(JsOpt, PlainFunctionEntryFieldsUseGuardedLayout) {
    const char* source =
        "function EntryPlan(value) {\n"
        "  this.weight = 6.5; this.label = 'entry'; this.value = value;\n"
        "}\n"
        "EntryPlan.prototype = {\n"
        "  read: function() { return this.weight + ':' + this.label + ':' + this.value; },\n"
        "  replace: function() { this.weight = 8.5; return this.weight; }\n"
        "};\n"
        "var entry = new EntryPlan('payload');\n"
        "if (Object.keys(entry).join(',') !== 'weight,label,value' ||\n"
        "    entry.read() !== '6.5:entry:payload' || entry.replace() !== 8.5)\n"
        "  throw new Error('plain entry shape changed source-order properties');\n"
        "Object.defineProperty(EntryPlan.prototype, 'weight', {\n"
        "  get: function() { return 3.5; },\n"
        "  set: function(value) {}, configurable: true\n"
        "});\n"
        "var intercepted = new EntryPlan('value');\n"
        "if (Object.hasOwn(intercepted, 'weight') ||\n"
        "    intercepted.read() !== '3.5:entry:value')\n"
        "  throw new Error('plain entry shape skipped inherited setter fallback');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("plain_function_entry_fields", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("plain_function_entry_fields", source, output);
}

TEST(JsOpt, PlainFunctionHashMapPrefixUsesGuardedLayout) {
    const char* source =
        "function HashMapPlan(capacity) {\n"
        "  if (capacity == null) capacity = 4;\n"
        "  if (capacity < 0) throw new Error('bad capacity');\n"
        "  this._capacity = capacity; this._elementCount = 0;\n"
        "  this._elementData = new Array(this._capacity);\n"
        "  this._loadFactor = 0.75; this._modCount = 0; this._computeThreshold();\n"
        "}\n"
        "HashMapPlan.prototype = {\n"
        "  _computeThreshold: function() { this._threshold = this._elementData.length * this._loadFactor; },\n"
        "  size: function() { return this._elementCount; },\n"
        "  capacity: function() { return this._capacity; },\n"
        "  total: function() { return this._capacity + this._elementCount; }\n"
        "};\n"
        "var map = new HashMapPlan(5);\n"
        "if (Object.keys(map).join(',') !== '_capacity,_elementCount,_elementData,_loadFactor,_modCount,_threshold' ||\n"
        "    map._elementData.length !== 5 || map.size() !== 0 || map.capacity() !== 5 ||\n"
        "    map.total() !== 5 || map._threshold !== 3.75)\n"
        "  throw new Error('plain hashmap prefix changed own-field semantics');\n"
        "var setterCalls = 0;\n"
        "Object.defineProperty(HashMapPlan.prototype, '_capacity', {\n"
        "  get: function() { return 3; },\n"
        "  set: function(value) { setterCalls++; }, configurable: true\n"
        "});\n"
        "var intercepted = new HashMapPlan(7);\n"
        "if (setterCalls !== 1 || Object.hasOwn(intercepted, '_capacity') ||\n"
        "    intercepted._elementData.length !== 3 || intercepted.capacity() !== 3 ||\n"
        "    intercepted.total() !== 3)\n"
        "  throw new Error('plain hashmap prefix hid inherited setter state');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("plain_function_hashmap_prefix", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("plain_function_hashmap_prefix", source, output);
}

TEST(JsOpt, PlainFunctionFieldsFollowLocalAliases) {
    const char* source =
        "function AliasEntry(value) {\n"
        "  this.rank = 6.5; this.label = 'alias'; this.value = value;\n"
        "}\n"
        "const ConstructorAlias = AliasEntry;\n"
        "var entry = new ConstructorAlias('payload');\n"
        "var alias = entry;\n"
        "var alias2 = alias;\n"
        "if (alias2.rank + ':' + alias2.label + ':' + alias2.value !== '6.5:alias:payload')\n"
        "  throw new Error('plain alias fields changed semantics');\n"
        "Object.defineProperty(AliasEntry.prototype, 'rank', {\n"
        "  get: function() { return 3.5; }, set: function(value) {}, configurable: true\n"
        "});\n"
        "var intercepted = new AliasEntry('value');\n"
        "if (Object.hasOwn(intercepted, 'rank') || intercepted.rank !== 3.5)\n"
        "  throw new Error('plain alias fields skipped inherited setter fallback');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("plain_function_local_alias_fields", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("plain_function_local_alias_fields", source, output);
}

TEST(JsOpt, PlainFunctionFieldsUseSeparatelyAssignedPrototypeMethods) {
    const char* source =
        "function SeparateEntry(value) {\n"
        "  this.rank = 6.5; this.label = 'separate'; this.value = value;\n"
        "}\n"
        "SeparateEntry.prototype.read = function() {\n"
        "  return this.rank + ':' + this.label + ':' + this.value;\n"
        "};\n"
        "SeparateEntry.prototype.replace = function() { this.rank = 8.5; return this.rank; };\n"
        "var entry = new SeparateEntry('payload');\n"
        "if (entry.read() !== '6.5:separate:payload' || entry.replace() !== 8.5)\n"
        "  throw new Error('separate prototype methods changed semantics');\n"
        "Object.defineProperty(SeparateEntry.prototype, 'rank', {\n"
        "  get: function() { return 3.5; }, set: function(value) {}, configurable: true\n"
        "});\n"
        "var intercepted = new SeparateEntry('value');\n"
        "if (Object.hasOwn(intercepted, 'rank') ||\n"
        "    intercepted.read() !== '3.5:separate:value')\n"
        "  throw new Error('separate prototype methods skipped inherited setter fallback');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("plain_function_separate_prototype_fields", source,
        &trace, output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("plain_function_separate_prototype_fields", source,
        output);
}

TEST(JsOpt, DynamicConstructorFieldsReuseReservedShapeTransitions) {
    const char* source =
        "class DynamicConstructorPlan {\n"
        "  constructor(value, size) {\n"
        "    this.value = value;\n"
        "    this.storage = size === 0 ? null : new Array(size);\n"
        "    this.index = 11;\n"
        "  }\n"
        "  read() { return this.value; }\n"
        "}\n"
        "var source = { marker: 7 };\n"
        "var first = new DynamicConstructorPlan(source, 0);\n"
        "var second = new DynamicConstructorPlan(9, 3);\n"
        "var firstDescriptor = Object.getOwnPropertyDescriptor(first, 'value');\n"
        "if (first === second || first.read() !== source || second.read() !== 9 ||\n"
        "    first.storage !== null || second.storage.length !== 3 ||\n"
        "    Object.keys(first).join(',') !== 'value,storage,index' ||\n"
        "    Object.keys(second).join(',') !== 'value,storage,index' ||\n"
        "    !firstDescriptor || !firstDescriptor.writable || !firstDescriptor.enumerable || !firstDescriptor.configurable)\n"
        "  throw new Error('dynamic constructor fields changed transition semantics');\n"
        "var setterCalls = 0;\n"
        "Object.defineProperty(DynamicConstructorPlan.prototype, 'value', { set: function(value) { setterCalls++; }, configurable: true });\n"
        "var intercepted = new DynamicConstructorPlan(4, 0);\n"
        "if (setterCalls !== 1 || Object.hasOwn(intercepted, 'value') ||\n"
        "    Object.keys(intercepted).join(',') !== 'storage,index')\n"
        "  throw new Error('dynamic constructor reservation hid inherited setter');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("dynamic_constructor_fields", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("dynamic_constructor_fields", source, output);
}

TEST(JsOpt, ReservedConstructorStoresKeepSetFallbackAndSingleRhsEvaluation) {
    const char* source =
        "var calls = 0; var captured = null; var seen = 0;\n"
        "function next(tag) { calls++; return { tag: tag, call: calls }; }\n"
        "class ReservedStorePlan {\n"
        "  constructor() {\n"
        "    this.first = next('first');\n"
        "    this.second = next('second');\n"
        "  }\n"
        "}\n"
        "Object.defineProperty(ReservedStorePlan.prototype, 'first', {\n"
        "  set: function(value) {\n"
        "    seen = value.call; captured = this; Object.preventExtensions(this);\n"
        "  }, configurable: true\n"
        "});\n"
        "var threw = false;\n"
        "try { new ReservedStorePlan(); }\n"
        "catch (error) { threw = error instanceof TypeError; }\n"
        "if (!threw || calls !== 2 || seen !== 1 || !captured ||\n"
        "    Object.hasOwn(captured, 'first') || Object.hasOwn(captured, 'second') ||\n"
        "    Object.keys(captured).length !== 0) throw new Error('reserved store');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("reserved_constructor_store_set_fallback", source,
        &trace, output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("reserved_constructor_store_set_fallback", source,
        output);
}

TEST(JsOpt, OrdinaryDataStorePublishesChangingPlainFieldTypes) {
    const char* source =
        "class StorePlan {\n"
        "  constructor() { this.slot = null; }\n"
        "  replace(value) { this.slot = value; return this.slot; }\n"
        "}\n"
        "var plan = new StorePlan();\n"
        "var objectValue = { marker: 7 };\n"
        "if (plan.replace(3) !== 3 || plan.replace(objectValue) !== objectValue ||\n"
        "    plan.replace(undefined) !== undefined ||\n"
        "    (Object.preventExtensions(plan), plan.replace('done')) !== 'done' ||\n"
        "    plan.slot !== 'done' ||\n"
        "    Object.keys(plan).join(',') !== 'slot')\n"
        "  throw new Error('plain data store changed field semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("ordinary_data_store_type_transition", source,
        &trace, output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("ordinary_data_store_type_transition", source,
        output);
}

TEST(JsOpt, ConstructorShapeDeclinesReceiverEscapingRhs) {
    const char* source =
        "function publish(receiver) {\n"
        "  Object.defineProperty(receiver, 'later', { value: 'published', writable: true, enumerable: true, configurable: true });\n"
        "  return { payload: 7 };\n"
        "}\n"
        "class ConstructorEscapePlan {\n"
        "  constructor() { this.first = publish(this); this.later = 11; }\n"
        "  read() { return this.first.payload + this.later; }\n"
        "}\n"
        "var value = new ConstructorEscapePlan();\n"
        "if (value.read() !== 18 || Object.keys(value).join(',') !== 'later,first')\n"
        "  throw new Error('receiver escape fallback changed constructor order');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("constructor_escape_refusal", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("constructor_escape_refusal", source, output);
}

TEST(JsOpt, LoopStableModuleNameIdSurvivesNestedEval) {
    const char* source =
        "function nameIdLoop(receiver) {\n"
        "  var total = 0;\n"
        "  for (let index = 0; index < 8; index += 1)\n"
        "    total += receiver.tune13ModuleNameField;\n"
        "  return total;\n"
        "}\n"
        "var getterCalls = 0; var receiver = {};\n"
        "Object.defineProperty(receiver, 'tune13ModuleNameField', {\n"
        "  get: function() {\n"
        "    getterCalls += 1;\n"
        "    if (getterCalls === 4) eval('var tune13NestedEval = 1');\n"
        "    return 2;\n"
        "  }, configurable: true });\n"
        "if (nameIdLoop(receiver) !== 16 || getterCalls !== 8)\n"
        "  throw new Error('loop name id changed nested-eval property access');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("loop_stable_module_name_id", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("loop_stable_module_name_id", source, output);
}

TEST(JsOpt, MirLightCallKeepsDynamicFunctionSemantics) {
    const char* source =
        "function plus(left, right) { return left + right; }\n"
        "function receiverValue() { return this.marker; }\n"
        "function argumentValue() { return arguments[0]; }\n"
        "var invoke = plus; var total = 0;\n"
        "for (var index = 0; index < 24; index += 1) total = invoke(total, index);\n"
        "var receiver = { marker: 17 }; var readReceiver = receiverValue;\n"
        "var readArgument = argumentValue;\n"
        "if (total !== 276 || readReceiver.call(receiver) !== 17 ||\n"
        "    readArgument(23) !== 23)\n"
        "  throw new Error('light call changed dynamic function semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_light_call", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_light_call", source, output);
}

TEST(JsOpt, MirThisCallPreservesReceiverAndMethodHome) {
    const char* source =
        "class Vault {\n"
        "  #bonus;\n"
        "  constructor(value, bonus) { this.value = value; this.#bonus = bonus; }\n"
        "  read() { return this.value + this.#bonus; }\n"
        "}\n"
        "var value = new Vault(12, 5);\n"
        "var invoke = value.read;\n"
        "if (invoke.call(value) !== 17)\n"
        "  throw new Error('this entry lost receiver or method home');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_this_call", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_this_call", source, output);
}

TEST(JsOpt, ReceiverOnlyBoundCallForwardsRootedArguments) {
    const char* source =
        "function add(left, right) { return this.base + left + right; }\n"
        "var bound = add.bind({ base: 3 });\n"
        "var rebound = bound.bind({ base: 99 });\n"
        "var withPrefix = add.bind({ base: 3 }, 4);\n"
        "if (bound(5, 6) !== 14 || rebound(1, 2) !== 6 || withPrefix(5) !== 12)\n"
        "  throw new Error('bound call forwarding changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("bound_call_forward_args", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("bound_call_forward_args", source, output);
}

TEST(JsOpt, PackedNumberStoreKeepsNativeWriteAndAccessorMiss) {
    const char* source =
        "function updateNumbers(values) {\n"
        "  for (let index = 0; index < values.length; index += 1)\n"
        "    values[index] = values[index] + 0.5;\n"
        "  return values[0] + values[1] + values[2];\n"
        "}\n"
        "var values = [1.5, 2.5, 3.5];\n"
        "if (updateNumbers(values) !== 9)\n"
        "  throw new Error('packed Number store changed direct update');\n"
        "var observed = '';\n"
        "Object.defineProperty(values, '1', {\n"
        "  get: function() { observed += 'g'; return 9.5; },\n"
        "  set: function(value) { observed += 's' + value; }, configurable: true });\n"
        "updateNumbers(values);\n"
        "if (observed !== 'gs10g' || values[0] !== 2.5 || values[2] !== 4.5)\n"
        "  throw new Error('packed Number store skipped accessor miss');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("packed_number_store", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("packed_number_store", source, output);
}

TEST(JsOpt, NavierStokesWriteReferenceSurvivesRhsIndexUpdates) {
    char* benchmark = read_text("test/benchmark/jetstream/navier-stokes.js");
    ASSERT_NE(benchmark, nullptr);
    const char* frames =
        "\nfor (var frame = 0; frame < 15; frame++) runNavierStokes();\n"
        "console.log('OPT_OK');\n";
    size_t source_size = strlen(benchmark) + strlen(frames) + 1;
    char* source = (char*)malloc(source_size);
    ASSERT_NE(source, nullptr);
    snprintf(source, source_size, "%s%s", benchmark, frames);
    free(benchmark);

    char output[4096];
    // The canonical 15-frame workload exercises the checksum in a debug host.
    ASSERT_TRUE(run_fixture_mode("navier_write_reference", source, false,
        NULL, output, sizeof(output), 120000));
    expect_ok_output(output);
    free(source);
}

TEST(JsOpt, WriteReferenceRetainsClosureMutation) {
    const char* source =
        "function directWrite() {\n"
        "  let values = [0, 0];\n"
        "  let index = 0;\n"
        "  values[index] = ++index;\n"
        "  return values[0] === 1 && values[1] === 0;\n"
        "}\n"
        "function closureWrite() {\n"
        "  let values = [0, 0];\n"
        "  let index = 0;\n"
        "  function move() { index = 1; return 7; }\n"
        "  values[index] = move();\n"
        "  return values[0] === 7 && values[1] === 0;\n"
        "}\n"
        "if (!directWrite() || !closureWrite())\n"
        "  throw new Error('write Reference changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("write_reference_rhs", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("write_reference_rhs", source, output);
}

TEST(JsOpt, PackedNumericStrictEqualityKeepsDirectNumberLoads) {
    const char* source =
        "function equalCount(left, right) {\n"
        "  var hits = 0;\n"
        "  for (let index = 0; index < left.length; index += 1) {\n"
        "    if (left[index] === right[index]) hits += 1;\n"
        "  }\n"
        "  return hits;\n"
        "}\n"
        "var left = [1, 2, NaN, -0];\n"
        "var right = [1, 9, NaN, 0];\n"
        "if (equalCount(left, right) !== 2) throw new Error('numeric strict equality changed');\n"
        "var getterCalls = 0;\n"
        "Object.defineProperty(left, '1', { get: function() { getterCalls += 1; return 9; }, configurable: true });\n"
        "if (equalCount(left, right) !== 3 || getterCalls !== 1)\n"
        "  throw new Error('packed strict equality skipped generic miss');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("packed_numeric_strict_equality", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("packed_numeric_strict_equality", source, output);
}

TEST(JsOpt, PackedStrictEqualityGuardsDynamicNumberKeys) {
    const char* source =
        "function equalCount(left, right, keys) {\n"
        "  let hits = 0;\n"
        "  for (let index = 0; index < keys.length; index += 1) {\n"
        "    if (left[keys[index]] === right[keys[index]]) hits += 1;\n"
        "  }\n"
        "  return hits;\n"
        "}\n"
        "let conversions = 0;\n"
        "const objectKey = { [Symbol.toPrimitive]: function() { conversions += 1; return '0'; } };\n"
        "const left = [7, 8, 9]; const right = [7, 8, 9];\n"
        "if (equalCount(left, right, [0, 1, '2', objectKey, 3]) !== 5 ||\n"
        "    conversions !== 2) throw new Error('dynamic key semantics changed');\n"
        "let getterCalls = 0;\n"
        "Object.defineProperty(left, '1', { get: function() { getterCalls += 1; return 8; } });\n"
        "if (equalCount(left, right, [1]) !== 1 || getterCalls !== 1)\n"
        "  throw new Error('descriptor miss semantics changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("packed_dynamic_number_keys", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("packed_dynamic_number_keys", source, output);
}

TEST(JsOpt, ArrayLengthSubtractionGuardsBothReceivers) {
    const char* source =
        "function difference(left, right) {\n"
        "  let total = 0;\n"
        "  for (let index = 0; index < 3; index += 1)\n"
        "    total += left.length - right.length;\n"
        "  return total;\n"
        "}\n"
        "if (difference([1, 2, 3], [4]) !== 6)\n"
        "  throw new Error('array length subtraction changed');\n"
        "let order = '';\n"
        "const left = { get length() { order += 'L'; return 10; } };\n"
        "const right = { get length() { order += 'R'; return 3; } };\n"
        "const indirect = difference;\n"
        "if (indirect(left, right) !== 21 || order !== 'LRLRLR')\n"
        "  throw new Error('generic length Get order changed: ' + order);\n"
        "let reads = 0;\n"
        "const bad = { get length() { reads += 1; throw new Error('left'); } };\n"
        "try { indirect(bad, right); throw new Error('missing throw'); }\n"
        "catch (error) { if (error.message !== 'left' || reads !== 1 ||\n"
        "      order !== 'LRLRLR') throw error; }\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("array_length_subtract", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("array_length_subtract", source, output);
}

TEST(JsOpt, NumberArrayLengthComparisonKeepsGenericGet) {
    const char* source =
        "function countBelowLength(receiver) {\n"
        "  let hits = 0;\n"
        "  for (let index = 0; index < 4; index += 1)\n"
        "    if (index < receiver.length) hits += 1;\n"
        "  return hits;\n"
        "}\n"
        "if (countBelowLength([1, 2]) !== 2)\n"
        "  throw new Error('array length comparison changed');\n"
        "let reads = 0;\n"
        "const ordinary = { get length() { reads += 1; return '2'; } };\n"
        "const indirect = countBelowLength;\n"
        "if (indirect(ordinary) !== 2 || reads !== 4)\n"
        "  throw new Error('generic comparison changed');\n"
        "const bad = { get length() { throw new Error('length'); } };\n"
        "try { indirect(bad); throw new Error('missing throw'); }\n"
        "catch (error) { if (error.message !== 'length') throw error; }\n"
        "const coercion = { valueOf() { throw new Error('coercion'); } };\n"
        "for (const compare of [() => 1 < coercion, () => coercion == 1,\n"
        "                       () => Symbol('x') < 1]) {\n"
        "  try { if (compare()) throw new Error('missing comparison throw'); }\n"
        "  catch (error) { if (error.message !== 'coercion' &&\n"
        "      !(error instanceof TypeError)) throw error; }\n"
        "}\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("number_array_length_compare", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("number_array_length_compare", source, output);
}

TEST(JsOpt, AsciiDecimalNumberUsesExactShortParse) {
    const char* source =
        "if (Number('00042') !== 42 || Number('999999999999999') !== 999999999999999)\n"
        "  throw new Error('short decimal changed');\n"
        "if (Number('-0') !== 0 || 1 / Number('-0') !== -Infinity ||\n"
        "    Number(' 42 ') !== 42 || Number('0x2a') !== 42 ||\n"
        "    Number('1000000000000000') !== 1000000000000000)\n"
        "  throw new Error('generic numeric grammar changed');\n"
        "if (!Number.isNaN(Number('12x'))) throw new Error('invalid digit accepted');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("ascii_decimal_number", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("ascii_decimal_number", source, output);
}

static char* make_large_static_numeric_array_source() {
    const int length = 10001;
    const char* prefix = "var values = [";
    const char* suffix = "];\n"
        "if (values.length !== 10001 || values[0] !== 1 || values[10000] !== 1) "
        "throw new Error('large compact initializer changed values');\n"
        "console.log('OPT_OK');\n";
    size_t capacity = strlen(prefix) + (size_t)length * 2 + strlen(suffix) + 1;
    char* source = (char*)malloc(capacity);
    if (!source) return NULL;
    char* out = source;
    memcpy(out, prefix, strlen(prefix));
    out += strlen(prefix);
    for (int index = 0; index < length; index++) {
        *out++ = '1';
        if (index + 1 < length) *out++ = ',';
    }
    memcpy(out, suffix, strlen(suffix) + 1);
    return source;
}

TEST(JsOpt, StaticNumericArrayLiteralInitializesSparseLengthArray) {
    char* source = make_large_static_numeric_array_source();
    ASSERT_NE(source, nullptr);
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("static_numeric_array_sparse_length", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("static_numeric_array_sparse_length", source, output);
    free(source);
}

TEST(JsOpt, Result29DenseFillPreservesHoles) {
    const char* source =
        "var values = new Array(20000); values.fill(3, 100, 19900);\n"
        "if (0 in values || !(100 in values) || 19999 in values ||\n"
        "    values[100] !== 3 || values[19899] !== 3) throw new Error('fill changed holes');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("result29_dense_fill", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("result29_dense_fill", source, output);
}

TEST(JsOpt, Result29ArrayConstructedPrototypeIsPreserved) {
    const char* source =
        "function NewTarget() {}\n"
        "NewTarget.prototype = {marker: 23};\n"
        "var reflected = Reflect.construct(Array, [3], NewTarget);\n"
        "if (Object.getPrototypeOf(reflected).marker !== 23 || reflected.length !== 3)\n"
        "  throw new Error('constructed prototype was lost');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("result29_array_constructed_prototype", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("result29_array_constructed_prototype", source, output);
}

TEST(JsOpt, Result29IndexedFallbacksPreserveReferenceSemantics) {
    const char* source =
        "'use strict';\n"
        "var accessorArray = []; accessorArray[1] = 3; var seen = 0;\n"
        "Object.defineProperties(accessorArray, {\n"
        "  '1': {set: function (value) { seen = value; }, enumerable: true, configurable: true}\n"
        "});\n"
        "accessorArray[1] = 11;\n"
        "var rejectingProxy = new Proxy({}, {set: function () { return false; }});\n"
        "var proxyError = ''; try { rejectingProxy[4] = 10; } catch (error) { proxyError = error.name; }\n"
        "var fractional = [10, 20]; fractional[1.5] = 7;\n"
        "if (seen !== 11 || accessorArray[1] !== undefined || proxyError !== 'TypeError' ||\n"
        "    fractional[1.5] !== 7 || fractional[1] !== 20) throw new Error('indexed fallback changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("result29_indexed_fallbacks", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("result29_indexed_fallbacks", source, output);
}

TEST(JsOpt, Result29SuperIndexedAssignmentKeepsNullBaseError) {
    const char* source =
        "'use strict';\n"
        "var count = 0;\n"
        "class NullSuperWrite {\n"
        "  static run() { super[0] = count += 1; }\n"
        "}\n"
        "Object.setPrototypeOf(NullSuperWrite, null);\n"
        "var errorName = ''; try { NullSuperWrite.run(); } catch (error) { errorName = error.name; }\n"
        "if (errorName !== 'TypeError' || count !== 1) throw new Error('super reference changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("result29_super_indexed_assignment", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("result29_super_indexed_assignment", source, output);
}

TEST(JsOpt, NamedLoadStoreUsesTierBPath) {
    const char* source =
        "function f(o) { o.x = o.x + 1; return o.x; }\n"
        "var a = {x: 1}; var n = 0;\n"
        "for (var i = 0; i < 8; i++) n += f(a);\n"
        "console.log(n); console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("named_fast_path", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("named_fast_path", source, output);
}

TEST(JsOpt, AstOwnNamedReadsReachTheSharedDataKernel) {
    const char* source =
        "function read(object) {\n"
        "  let sum = 0;\n"
        "  for (let i = 0; i < 1024; i++) sum += object.value;\n"
        "  return sum;\n"
        "}\n"
        "let object = {value: -1.25};\n"
        "Object.freeze(object);\n"
        "if (read(object) !== -1280) throw new Error('own read changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("ast_own_named_data", source, true,
        "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GE(trace.events[JS_OPT_NAMED_FAST_HIT][1], 1024u);
    expect_trace_off_same("ast_own_named_data", source, output, "ast");
}

TEST(JsOpt, AstNumericParametersUseThePrimitiveComparisonKernel) {
    const char* source =
        "function below(value, limit) { return value < limit; }\n"
        "let count = 0;\n"
        "for (let i = 0; i < 1024; i++) if (below(i & 15, 16)) count++;\n"
        "if (count !== 1024) throw new Error('primitive comparison changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("ast_primitive_comparison", source, true,
        "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GE(trace.events[JS_OPT_AST_PRIMITIVE_COMPARE][1], 1024u);
    expect_trace_off_same("ast_primitive_comparison", source, output, "ast");
}

TEST(JsOpt, ModuleNumericPromotionRetainsItsLightCallProof) {
    const char* source =
        "export {};\n"
        "function below(value) { return value < 128; }\n"
        "let count = 0;\n"
        "for (let i = 0; i < 1024; i++) if (below(i & 127)) count++;\n"
        "let coercions = 0;\n"
        "if (count !== 1024 || !below(64n) ||\n"
        "    !below({valueOf() { coercions++; return 64; }}) || coercions !== 1)\n"
        "  throw new Error('numeric promotion changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("module_numeric_promotion", source, true,
        "auto", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GT(trace.events[JS_OPT_MIR_LIGHT_CALL][1], 0u);
    EXPECT_GT(trace.events[JS_OPT_MIR_LIGHT_DIRECT_ACTIVATION][1], 0u);
    expect_trace_off_same("module_numeric_promotion", source, output, "auto");
}

TEST(JsOpt, AstExistingNamedStoresReuseTheResolvedSlot) {
    const char* source =
        "function write(object) {\n"
        "  for (let i = 0; i < 1024; i++) object.value = i;\n"
        "  return object.value;\n"
        "}\n"
        "if (write({value: 0}) !== 1023) throw new Error('own store changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("ast_existing_named_store", source, true,
        "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GE(trace.events[JS_OPT_NAMED_FAST_HIT][1], 1024u);
    expect_trace_off_same("ast_existing_named_store", source, output, "ast");
}

TEST(JsOpt, NamedFastNoEntryProfileAttributesPropertyName) {
    const char* source =
        "var base = { profileProbe: 17 };\n"
        "var object = Object.create(base);\n"
        "object.profileProbe = 23;\n"
        "if (object.profileProbe !== 23) throw new Error('prototype read changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("named_fast_no_entry_profile", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("named_fast_no_entry_profile", source, output);
}

TEST(JsOpt, HostDynamicReadsRemainGlobalOnly) {
    const char* source =
        "globalThis.event = 17;\n"
        "var ordinary = { event: 23, innerWidth: 29, length: 31 };\n"
        "function read(object) { return object.event + ':' + object.innerWidth + ':' + object.length; }\n"
        "if (globalThis.event !== 17 || read(ordinary) !== '23:29:31')\n"
        "  throw new Error('host dynamic receiver changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("host_dynamic_global_only", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("host_dynamic_global_only", source, output);
}

TEST(JsOpt, NamedDataDescriptorReadSkipsOnlyIrrelevantAttributes) {
    const char* source =
        "function read(object) { return object.hidden + object.fixed; }\n"
        "function readGetter(object) { return object.getter; }\n"
        "var object = {}; var getterCalls = 0;\n"
        "Object.defineProperty(object, 'hidden', { value: 7, enumerable: false });\n"
        "Object.defineProperty(object, 'fixed', { value: 8, writable: false, configurable: false });\n"
        "Object.defineProperty(object, 'getter', { get: function() { getterCalls += 1; return 9; } });\n"
        "if (read(object) !== 15 || readGetter(object) !== 9 || getterCalls !== 1)\n"
        "  throw new Error('descriptor read changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("named_data_descriptor_read", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("named_data_descriptor_read", source, output);
}

TEST(JsOpt, DynamicPropertyKeyKeepsOneCanonicalNameThroughPrototypeGet) {
    const char* source =
        "function read(object, suffix) { return object['com' + suffix]; }\n"
        "var getterCalls = 0;\n"
        "var prototype = {};\n"
        "Object.defineProperty(prototype, 'computed', { get: function() {\n"
        "  getterCalls += 1; return 17; }, configurable: true });\n"
        "var child = Object.create(prototype);\n"
        "if (read(child, 'puted') !== 17 || getterCalls !== 1)\n"
        "  throw new Error('dynamic property key changed inherited Get');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("dynamic_property_key_prototype_get", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("dynamic_property_key_prototype_get", source, output);
}

TEST(JsOpt, NamedFunctionDataReadPreservesStrictPoisonPills) {
    const char* source =
        "function target(left, right) { return left + right; }\n"
        "function strictTarget() { 'use strict'; }\n"
        "function readMetadata(fn) { return fn.name + ':' + fn.length; }\n"
        "function readCaller(fn) { try { return fn.caller; } catch (error) { return error.name; } }\n"
        "if (readMetadata(target) !== 'target:2' || readCaller(strictTarget) !== 'TypeError')\n"
        "  throw new Error('function metadata read changed semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("named_function_data_read", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("named_function_data_read", source, output);
}

TEST(JsOpt, ArrayLengthNameUsesOwnNoGcHead) {
    const char* source =
        "function direct(values) {\n"
        "  let count = 0;\n"
        "  for (let index = 0; index < values.length; index += 1) count += 1;\n"
        "  return count;\n"
        "}\n"
        "function runtimeHead(values) { return values.length; }\n"
        "function computed(values) { return values['length']; }\n"
        "function contentOverride() {\n"
        "  Object.defineProperty(arguments, 'length', {value: 9});\n"
        "  return direct(arguments);\n"
        "}\n"
        "if (direct([1, 2, 3]) !== 3 || runtimeHead([4, 5]) !== 2 ||\n"
        "    computed([6, 7]) !== 2 ||\n"
        "    contentOverride(1, 2) !== 9)\n"
        "  throw new Error('array length changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("array_length_name_head", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("array_length_name_head", source, output);
}

TEST(JsOpt, PrimitiveStringLengthUsesOwnNoGcHead) {
    const char* source =
        "function direct(text) { return text.length; }\n"
        "function computed(text) { return text['length']; }\n"
        "var astral = String.fromCodePoint(0x1f642);\n"
        "if (direct('abc') !== 3 || direct(astral) !== 2 ||\n"
        "    computed('four') !== 4 || direct(new String('abc')) !== 3)\n"
        "  throw new Error('string length changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("primitive_string_length_name_head", source,
                            &trace, output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("primitive_string_length_name_head", source,
                          output);
}

TEST(JsOpt, PrimitiveStringConcatAvoidsGenericAddSetup) {
    const char* source =
        "function concat(left, right) { return left + right; }\n"
        "var coercions = 0;\n"
        "var object = { toString: function() { coercions += 1; return 'object'; } };\n"
        "if (concat('left', 'right') !== 'leftright' ||\n"
        "    concat('prefix:', object) !== 'prefix:object' || coercions !== 1)\n"
        "  throw new Error('string concat changed coercion semantics');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("primitive_string_concat_head", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("primitive_string_concat_head", source, output);
}

TEST(JsOpt, DeferredMirFunctionPublicationKeepsFinalMetadata) {
    const char* source =
        "function make(prefix) {\n"
        "  return function(first, second) { return prefix + first + second; };\n"
        "}\n"
        "var first = make('a');\n"
        "var second = make('b');\n"
        "var desc = Object.getOwnPropertyDescriptor(first, 'length');\n"
        "var firstSource = first.toString(); var secondSource = second.toString();\n"
        "if (first('1', '2') !== 'a12' || second('3', '4') !== 'b34' ||\n"
        "    first.length !== 2 || !desc || desc.value !== 2 ||\n"
        "    desc.writable || desc.enumerable || !desc.configurable ||\n"
        "    firstSource !== secondSource ||\n"
        "    firstSource.indexOf('return prefix + first + second') < 0)\n"
        "  throw new Error('deferred function metadata changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("deferred_mir_function_metadata", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("deferred_mir_function_metadata", source, output);
}

TEST(JsOpt, LazyMirFunctionMetadataPreservesReflectionAndDeletion) {
    const char* source =
        "function sample(first, second) { return first + second; }\n"
        "if (!Object.hasOwn(sample, 'name') || !Object.hasOwn(sample, 'length') ||\n"
        "    sample.name !== 'sample' || sample.length !== 2)\n"
        "  throw new Error('lazy function metadata read changed');\n"
        "var names = Object.getOwnPropertyNames(sample);\n"
        "if (names.indexOf('length') < 0 || names.indexOf('name') < 0 ||\n"
        "    names.indexOf('length') > names.indexOf('name'))\n"
        "  throw new Error('lazy function metadata key order changed');\n"
        "var descriptor = Object.getOwnPropertyDescriptor(sample, 'name');\n"
        "if (!descriptor || descriptor.value !== 'sample' || descriptor.writable ||\n"
        "    descriptor.enumerable || !descriptor.configurable || !delete sample.name ||\n"
        "    Object.hasOwn(sample, 'name') || sample.name !== '')\n"
        "  throw new Error('lazy function metadata descriptor changed');\n"
        "function prototypeFirst() {}\n"
        "prototypeFirst.prototype; prototypeFirst.extra = 1;\n"
        "var prototypeNames = Object.getOwnPropertyNames(prototypeFirst);\n"
        "if (!(prototypeNames.indexOf('length') < prototypeNames.indexOf('name') &&\n"
        "      prototypeNames.indexOf('name') < prototypeNames.indexOf('prototype') &&\n"
        "      prototypeNames.indexOf('prototype') < prototypeNames.indexOf('extra')))\n"
        "  throw new Error('lazy prototype key order changed');\n"
        "function definedFirst() {}\n"
        "Object.defineProperty(definedFirst, 'extra', { value: 1 });\n"
        // ECMAScript MakeConstructor creates prototype before later user-defined properties.
        "var definedNames = Object.getOwnPropertyNames(definedFirst);\n"
        "if (!(definedNames.indexOf('length') < definedNames.indexOf('name') &&\n"
        "      definedNames.indexOf('name') < definedNames.indexOf('prototype') &&\n"
        "      definedNames.indexOf('prototype') < definedNames.indexOf('extra')))\n"
        "  throw new Error('lazy define key order changed');\n"
        "function deletedFirst() {}\n"
        "if (!delete deletedFirst.name || Object.hasOwn(deletedFirst, 'name') ||\n"
        "    deletedFirst.name !== '')\n"
        "  throw new Error('lazy metadata delete changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("lazy_mir_function_metadata", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("lazy_mir_function_metadata", source, output);
}

TEST(JsOpt, LazyNativeMetadataPreservesReflectionMutationAndAccessors) {
    const char* source =
        "function check(fn, name, length) {\n"
        "  var keys = Reflect.ownKeys(fn);\n"
        "  if (keys[0] !== 'length' || keys[1] !== 'name') throw Error('native key order');\n"
        "  for (var key of ['length', 'name']) {\n"
        "    var d = Object.getOwnPropertyDescriptor(fn, key);\n"
        "    if (!d || d.writable || d.enumerable || !d.configurable) throw Error('native descriptor');\n"
        "  }\n"
        "  if (fn.name !== name || fn.length !== length) throw Error('native metadata');\n"
        "}\n"
        "if (!Object.hasOwn(JSON.parse, 'name') || !Object.hasOwn(JSON.parse, 'length') ||\n"
        "    Reflect.set(Math.ceil, 'length', 9) || Math.ceil.length !== 1) throw Error('native first observation');\n"
        // mutation before a metadata read must still preserve the initial key prefix.
        "Object.defineProperty(Math.abs, 'extra', {value: 1});\n"
        "check(Math.abs, 'abs', 1);\n"
        "if (Reflect.ownKeys(Math.abs)[2] !== 'extra' || Math.abs(-7) !== 7) throw Error('native extra');\n"
        "check(Object.getOwnPropertyDescriptor(Map.prototype, 'size').get, 'get size', 0);\n"
        "if (!delete JSON.stringify.name || Object.hasOwn(JSON.stringify, 'name') ||\n"
        "    JSON.stringify.name !== '') throw Error('native deletion');\n"
        "Object.defineProperty(JSON.stringify, 'name', {value: 'renamed', configurable: true});\n"
        "if (JSON.stringify.name !== 'renamed' || JSON.stringify.length !== 3) throw Error('native redefine');\n"
        "Object.freeze(Array.prototype.includes);\n"
        "var frozen = Object.getOwnPropertyDescriptor(Array.prototype.includes, 'length');\n"
        "if (Array.prototype.includes.name !== 'includes' || frozen.value !== 1 ||\n"
        "    frozen.configurable || ![1, 2].includes(2)) throw Error('native freeze');\n"
        "console.log('OPT_OK');\n";
    for (const char* backend : js_test_execution_modes()) {
        SCOPED_TRACE(backend);
        char name[96], output[4096];
        snprintf(name, sizeof(name), "lazy_native_metadata_%s", backend);
        TraceResult trace;
        ASSERT_TRUE(run_fixture_mode_backend(name, source, true, backend,
            &trace, output, sizeof(output)));
        expect_ok_output(output);
    }
}

TEST(JsOpt, NumericLocalFactsSurviveBoxedAndVoidReturns) {
    const char* source =
        "function boxed(limit) {\n"
        "  let total = 0;\n"
        "  for (let i = 0; i < limit; i++) total += i * 0.5;\n"
        "  return { total: total };\n"
        "}\n"
        "function voidLoop(limit) {\n"
        "  let total = 0;\n"
        "  for (let i = 0; i < limit; i++) total += i * 0.5;\n"
        "  console.log('void:' + total);\n"
        "}\n"
        "function mixed(flag) {\n"
        "  let total = 0;\n"
        "  if (flag) total = 'x';\n"
        "  total += 1;\n"
        "  return total;\n"
        "}\n"
        "console.log('boxed:' + boxed(4).total);\n"
        "voidLoop(4);\n"
        "console.log('mixed:' + mixed(false) + ',' + mixed(true));\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("numeric_locals_boxed_void", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_NE(strstr(output, "boxed:3"), nullptr) << output;
    EXPECT_NE(strstr(output, "void:3"), nullptr) << output;
    EXPECT_NE(strstr(output, "mixed:1,x1"), nullptr) << output;
    expect_trace_off_same("numeric_locals_boxed_void", source, output);
}

TEST(JsOpt, TypedArrayStoresUseGuardedNumericKeyLeaf) {
    const char* source =
        "function fill() {\n"
        "  let bytes = new Uint8Array(4);\n"
        "  let ints = new Int32Array(4);\n"
        "  let floats = new Float64Array(4);\n"
        "  for (let i = 0; i < 4; i++) {\n"
        "    bytes[i] = i + 1;\n"
        "    floats[i] = i + 0.5;\n"
        "  }\n"
        "  ints[0] = -1; ints[1] = 2147483648;\n"
        "  ints[2] = 4294967297.75; ints[3] = -1.75;\n"
        "  bytes[-0] = 9;\n"
        "  return bytes[0] + ':' + bytes[3] + ':' + floats[0] + ':' + floats[3] +\n"
        "    ':' + ints[0] + ':' + ints[1] + ':' + ints[2] + ':' + ints[3];\n"
        "}\n"
        "function reassigned() {\n"
        "  let data = new Uint8Array(1);\n"
        "  data = [0];\n"
        "  data[0] = 7;\n"
        "  return data[0];\n"
        "}\n"
        "function coerciveResize() {\n"
        "  let buffer = new ArrayBuffer(4, { maxByteLength: 4 });\n"
        "  let data = new Int32Array(buffer);\n"
        "  let value = { valueOf() { buffer.resize(0); return 7; } };\n"
        "  data[0] = value;\n"
        "  return data.length + ':' + data[0];\n"
        "}\n"
        "console.log('typed:' + fill());\n"
        "console.log('fallback:' + reassigned());\n"
        "console.log('coercion:' + coerciveResize());\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("typed_array_store_leaf", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    // ToPropertyKey maps numeric -0 to "0"; string "-0" is the excluded typed index.
    EXPECT_NE(strstr(output, "typed:9:4:0.5:3.5:-1:-2147483648:1:-1"), nullptr) << output;
    EXPECT_NE(strstr(output, "fallback:7"), nullptr) << output;
    EXPECT_NE(strstr(output, "coercion:0:undefined"), nullptr) << output;
    expect_trace_off_same("typed_array_store_leaf", source, output);
}

TEST(JsOpt, TypedArrayObjectKeyGetCoercesAfterSet) {
    const char* source =
        "function nested(keys, key, asArray) {\n"
        "  let bytes = new Uint8Array(2);\n"
        "  if (asArray) bytes = [0, 0];\n"
        "  bytes[keys[key]] = 7;\n"
        "  return bytes[keys[key]];\n"
        "}\n"
        "if (nested([0], 0, false) !== 7 || nested(['0'], 0, false) !== 7 ||\n"
        "    nested([0], 0, true) !== 7)\n"
        "  throw new Error('nested typed key changed value');\n"
        "let conversions = 0;\n"
        "const objectKey = { [Symbol.toPrimitive]() { conversions++; return '0'; } };\n"
        "if (nested([objectKey], 0, false) !== 7 || conversions !== 2)\n"
        "  throw new Error('coercing key changed order');\n"
        "const symbol = Symbol('typed-key');\n"
        "const typed = new Uint8Array(1); typed[symbol] = 9;\n"
        "const symbolKey = { [Symbol.toPrimitive]() { return symbol; } };\n"
        "if (typed[symbolKey] !== 9) throw new Error('symbol key lost');\n"
        "let caught = false;\n"
        "try { typed[{ [Symbol.toPrimitive]() { throw new Error('key'); } }]; }\n"
        "catch (error) { caught = error.message === 'key'; }\n"
        "if (!caught) throw new Error('key conversion did not throw');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("nested_typed_array_key", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("nested_typed_array_key", source, output);
}

TEST(JsOpt, TypedArrayParameterUsesGuardedPhysicalAccess) {
    const char* source =
        "function transform(data, limit) {\n"
        "  let total = 0;\n"
        "  for (let i = 0; i < limit; i++) {\n"
        "    data[i] = data[i] + 0.5;\n"
        "    total += data[i];\n"
        "  }\n"
        "  return total;\n"
        "}\n"
        "function multiply(data, limit) {\n"
        "  let scale = 2;\n"
        "  let total = 0;\n"
        "  for (let i = 0; i < limit; i++) total += scale * data[i];\n"
        "  return total;\n"
        "}\n"
        "function int32Transform(data, limit) {\n"
        "  let total = 0;\n"
        "  for (let i = 0; i < limit; i++) { data[i] = data[i] + 1; total += data[i]; }\n"
        "  return total;\n"
        "}\n"
        "let data = new Float64Array(4);\n"
        "for (let i = 0; i < 4; i++) data[i] = i;\n"
        "console.log('sum:' + transform(data, 4));\n"
        "console.log('product:' + multiply(data, 4));\n"
        "let ints = new Int32Array(3); ints[0] = -2; ints[1] = 2147483647; ints[2] = -1;\n"
        "console.log('int32:' + int32Transform(ints, 3) + ':' + ints[0] + ':' + ints[1] + ':' + ints[2]);\n"
        "let indirectMultiply = multiply;\n"
        "console.log('wrong-kind:' + indirectMultiply([2], 1));\n"
        "data = [3];\n"
        "data[0] += 2;\n"
        "console.log('fallback:' + data[0]);\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("typed_array_parameter_access", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_NE(strstr(output, "sum:8"), nullptr) << output;
    EXPECT_NE(strstr(output, "product:16"), nullptr) << output;
    EXPECT_NE(strstr(output, "int32:-2147483649:-1:-2147483648:0"), nullptr) << output;
    EXPECT_NE(strstr(output, "wrong-kind:4"), nullptr) << output;
    EXPECT_NE(strstr(output, "fallback:5"), nullptr) << output;
    expect_trace_off_same("typed_array_parameter_access", source, output);
}

TEST(JsOpt, NestedTypedArrayArithmeticRetainsNumberResultAfterGenericMiss) {
    const char* source =
        "function transform(data) {\n"
        "  let scale = 5;\n"
        "  let product = scale * data[0] - scale * data[1];\n"
        "  data[2] = data[0] - product;\n"
        "  return product + ':' + data[2];\n"
        "}\n"
        "let typed = new Float64Array(3); typed[0] = 2; typed[1] = 3;\n"
        "console.log('typed:' + transform(typed));\n"
        "let indirect = transform;\n"
        "console.log('array:' + indirect([2, 3, 0]));\n"
        "let coercions = 0;\n"
        "let objects = [{ valueOf() { coercions++; return 2; } },\n"
        "               { valueOf() { coercions++; return 3; } }, 0];\n"
        "console.log('object:' + indirect(objects) + ':' + coercions);\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("nested_typed_array_number_result", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_NE(strstr(output, "typed:-5:7"), nullptr) << output;
    EXPECT_NE(strstr(output, "array:-5:7"), nullptr) << output;
    EXPECT_NE(strstr(output, "object:-5:7:3"), nullptr) << output;
    expect_trace_off_same("nested_typed_array_number_result", source, output);
}

TEST(JsOpt, LeftTypedArrayArithmeticRetainsNumberResultAfterGenericMiss) {
    const char* source =
        "function transform(data) {\n"
        "  let scale = 5;\n"
        "  let product = data[0] * scale - data[1] * scale;\n"
        "  data[2] = data[0] - product;\n"
        "  return product + ':' + data[2];\n"
        "}\n"
        "let typed = new Float64Array(3); typed[0] = 2; typed[1] = 3;\n"
        "console.log('typed:' + transform(typed));\n"
        "let indirect = transform;\n"
        "console.log('array:' + indirect([2, 3, 0]));\n"
        "let coercions = 0;\n"
        "let objects = [{ valueOf() { coercions++; return 2; } },\n"
        "               { valueOf() { coercions++; return 3; } }, 0];\n"
        "console.log('object:' + indirect(objects) + ':' + coercions);\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("left_typed_array_number_result", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_NE(strstr(output, "typed:-5:7"), nullptr) << output;
    EXPECT_NE(strstr(output, "array:-5:7"), nullptr) << output;
    EXPECT_NE(strstr(output, "object:-5:7:3"), nullptr) << output;
    expect_trace_off_same("left_typed_array_number_result", source, output);
}

TEST(JsOpt, TypedArrayKindFollowsStableDirectParameterForwarding) {
    const char* source =
        "function leaf(data) { return data[0]; }\n"
        "function forward(data, count) {\n"
        "  return count ? forward(data, count - 1) : leaf(data);\n"
        "}\n"
        "let values = new Int32Array(1); values[0] = -3;\n"
        "if (forward(values, 1) !== -3) throw new Error('forwarded Int32Array changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("typed_array_parameter_forwarding", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("typed_array_parameter_forwarding", source, output);
}

TEST(JsOpt, TypedArrayKindRejectsConflictingDirectCallers) {
    const char* source =
        "function leaf(data) { return data[0]; }\n"
        "let signed = new Int32Array(1); signed[0] = -3;\n"
        "let unsigned = new Uint8Array(1); unsigned[0] = 5;\n"
        "if (leaf(signed) !== -3 || leaf(unsigned) !== 5)\n"
        "  throw new Error('mixed typed callers changed');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("typed_array_parameter_conflict", source, &trace,
        output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("typed_array_parameter_conflict", source, output);
}

TEST(JsOpt, MirLogicalJoinPublishesMergedCarrier) {
    const char* source =
        "function logicalJoinCarrier(e) {\n"
        "  try { return (null == e._pf && (e._pf = {ready: true}), e._pf); }\n"
        "  catch (error) { return 'threw'; }\n"
        "}\n"
        "var state = {_pf: {ready: true}};\n"
        "var throwing = {}; Object.defineProperty(throwing, '_pf', {get: function() { throw new Error('expected'); }});\n"
        "if (!logicalJoinCarrier(state).ready || logicalJoinCarrier(throwing) !== 'threw') throw new Error('bad join');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_logical_join_carrier", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_logical_join_carrier", source, output);
}

TEST(JsOpt, MirConditionalJoinPublishesMergedCarrier) {
    const char* source =
        "function conditionalJoinCarrier(flag, state) {\n"
        "  'use strict';\n"
        "  try { return ((flag ? (state.x = {ready: true}) : state.x), state.x); }\n"
        "  catch (error) { return 'threw'; }\n"
        "}\n"
        "var state = {x: {ready: true}};\n"
        "var throwingGet = {}; Object.defineProperty(throwingGet, 'x', {get: function() { throw new Error('expected'); }});\n"
        "var throwingSet = {}; Object.defineProperty(throwingSet, 'x', {value: 0, writable: false});\n"
        "if (!conditionalJoinCarrier(false, state).ready || conditionalJoinCarrier(false, throwingGet) !== 'threw' || conditionalJoinCarrier(true, throwingSet) !== 'threw') throw new Error('bad join');\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("mir_conditional_join_carrier", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("mir_conditional_join_carrier", source, output);
}

TEST(JsOpt, UriErrorCacheRegistersRootAndHits) {
    const char* source =
        "for (let i = 0; i < 256; i++) {\n"
        "  try { decodeURIComponent('%E0%00'); }\n"
        "  catch (error) { if (!(error instanceof URIError)) throw error; }\n"
        "}\n"
        "console.log('OPT_OK');\n";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture("uri_error_cache", source, &trace,
                            output, sizeof(output)));
    expect_ok_output(output);
    expect_trace_off_same("uri_error_cache", source, output);
}

TEST(JsOpt, BuiltinQuantifiedClassesUseWideBulkReplace) {
    const char* source = R"JS(let cases=[['\\d+','é12漢34😀','é#漢#😀'],['\\D+','é12漢34😀','#12#34#'],['\\w+','éAb_漢09😀','é#漢#😀'],['\\W+','éAb_漢09😀','#Ab_#09#'],['\\s+','é\t \u00a0漢\u3000😀','é#漢#😀'],['\\S+','é\t \u00a0漢\u3000😀','#\t \u00a0#\u3000#']];let ok=true;for(let row of cases){let r=new RegExp(row[0],'g');r.lastIndex=99;ok=ok&&row[1].replace(r,'#')===row[2]&&r.lastIndex===0}if(!ok)throw new Error('wide class replacement');console.log('OPT_OK');)JS";
    TraceResult trace;
    char output[4096];
    ASSERT_TRUE(run_fixture_mode_backend("regexp_wide_bulk_classes", source, true,
        "ast", &trace, output, sizeof(output)));
    expect_ok_output(output);
    EXPECT_GE(trace.events[JS_OPT_REGEX_BULK_REPLACE_HIT][1], 6u);
    expect_trace_off_same("regexp_wide_bulk_classes", source, output, "ast");
}
