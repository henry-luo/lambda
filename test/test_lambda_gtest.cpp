//==============================================================================
// Lambda Script Tests - Auto-Discovery Based (MIR Direct path)
//
// This file auto-discovers and tests Lambda scripts against expected outputs
// using the MIR Direct transpilation path (default JIT).
//==============================================================================

#include "test_lambda_helpers.hpp"
#include "test_lambda_tier_helpers.hpp"
#include "test_ast_tune_capture.hpp"
#include "lib/shell.h"
#include "lib/strbuf.h"
#include "lib/thread_pool.h"
#include <string.h>

TEST(LambdaBatchTiming, CurrentAndLegacyRecordsPreserveAllAvailableFields) {
    LambdaCompilerTiming timing = {};
    const char* current = "COMPILER_TIMING schema=1 parse_us=1 ast_build_us=2 bind_us=3 "
        "validate_us=4 index_us=5 analysis_us=6 mir_lower_us=7 module_finalize_us=8 "
        "link_us=9 build_transpile_us=10 compile_peak_rss_bytes=123456";
    ASSERT_TRUE(parse_lambda_timing_line(current,&timing));
    EXPECT_EQ(timing.analysis_us,6u);
    EXPECT_EQ(timing.mir_lower_us,7u);
    EXPECT_EQ(timing.compile_peak_rss_bytes,123456u);
    const char* legacy = "COMPILER_TIMING schema=1 parse_us=1 ast_build_us=2 bind_us=3 "
        "validate_us=4 index_us=5 mir_lower_us=7 module_finalize_us=8 link_us=9 build_transpile_us=10";
    ASSERT_TRUE(parse_lambda_timing_line(legacy,&timing));
    EXPECT_EQ(timing.analysis_us,0u);
    EXPECT_EQ(timing.compile_peak_rss_bytes,0u);
    EXPECT_EQ(timing.build_transpile_us,10u);
}

TEST(LambdaBatchTiming, InvalidFieldsDoNotPublishPartialRecords) {
    const char* prefix = "COMPILER_TIMING schema=1 parse_us=1 ast_build_us=2 bind_us=3 "
        "validate_us=4 index_us=5 mir_lower_us=7 module_finalize_us=8 link_us=9 ";
    const char* invalid[] = {"", "build_transpile_us=-1", "build_transpile_us=1x",
        "build_transpile_us=18446744073709551616", "build_transpile_us=1 analysis_us=bad",
        "build_transpile_us=1 index_us=6"};
    for (const char* suffix : invalid) {
        char record[1024];
        snprintf(record,sizeof(record),"%s%s",prefix,suffix);
        LambdaCompilerTiming timing = {};
        timing.parse_us = 99;
        EXPECT_FALSE(parse_lambda_timing_line(record,&timing));
        EXPECT_EQ(timing.parse_us,99u);
        EXPECT_EQ(timing.valid,0);
    }
}

//==============================================================================
// Directory Configuration for Baseline Tests
//==============================================================================

// Functional scripts (executed with ./lambda.exe <script>)
static const char* FUNCTIONAL_TEST_DIRECTORIES[] = {
    "test/lambda",
    "test/lambda/chart",
    "test/lambda/docx",
    "test/lambda/pptx",
    "test/lambda/ebook",
    "test/lambda/docbook",
    "test/lambda/latex",
    "test/lambda/math",
    "test/lambda/music",
    "test/lambda/editor",
    "test/lambda/editing",
    "test/lambda/edit",
    "test/lambda/slide",
    "test/lambda/scene3d",
    "test/lambda/physics",
    "test/lambda/navigation",
    "test/lambda/procart",
    "test/lambda/paint",
    "test/lambda/ui_dtna",
    "test/lambda/ui_bold",
    "test/lambda/ui_wired",
    "test/lambda/ui_clay",
    "test/lambda/ui_blade",
    "test/lambda/map",
    "test/lambda/grammar",
    "test/lambda/diff",
    "test/lambda/readability",
    "test/lambda/mail",
    "test/lambda/sem",
    "test/demo/doom/tests",
    "test/demo/photo/tests",
    "test/demo/scene3d/cellscope/tests",
    "test/demo/draw/tests",
    "test/demo/sketch/tests",
    "test/demo/word/tests",
    "test/demo/sheet/tests",
    "test/demo/dbench/tests",
    "test/demo/finder/tests",
    "test/demo/photo-album/tests",
    "test/demo/note/tests",
    "test/demo/readability/tests",
    "test/demo/archive/tests",
    "test/demo/chat/tests",
    "test/demo/mail/tests",
    "test/demo/greetings/tests",
    "test/demo/dreamhome/tests",
    "test/demo/marble-drop/tests",
    "test/demo/soundflow/tests",
    "test/demo/procart/tests",
    "test/lambda/graph/mermaid",
    "test/lambda/graph/graphviz",
    "test/lambda/graph/structurizr",
    // Add more functional test directories here as needed
};
static const size_t NUM_FUNCTIONAL_TEST_DIRECTORIES = sizeof(FUNCTIONAL_TEST_DIRECTORIES) / sizeof(FUNCTIONAL_TEST_DIRECTORIES[0]);

TEST(ErrorSemanticsTests, OperatorsPreserveErrorsAcrossTiers) {
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/error_operator_value_flow.ls",
            "test/lambda/error_operator_value_flow.txt", false, tier);
        test_lambda_script_against_file("test/lambda/proc/error_operator_short_circuit.ls",
            "test/lambda/proc/error_operator_short_circuit.txt", true, tier);
    }
}

// AUTO runs a cold function on T0, so only a forced JIT run reaches the
// u64 type-call lowering this script guards.
TEST(NumericConversionTests, UntypedU64ConversionAgreesAcrossTiers) {
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/u64_conversion_untyped.ls",
            "test/lambda/u64_conversion_untyped.txt", false, tier);
    }
}

struct LambdaTierFixture {
    const char* const* scripts;
    const char* const* expected;
    size_t count;
    const char* tier;
    bool check_errors;
};

static void test_lambda_tier_fixture(void* opaque) {
    const LambdaTierFixture* fixture = (const LambdaTierFixture*)opaque;
    SCOPED_TRACE(fixture->tier);
    if (fixture->check_errors) {
        for (size_t i = 0; i < fixture->count; i++) {
            SCOPED_TRACE(fixture->scripts[i]);
            const ShellEnvEntry env[] = {{"LAMBDA_EXEC_BACKEND", fixture->tier},
                {"LAMBDA_LOG_LEVEL", "ERROR"}, {NULL, NULL}};
            const char* args[] = {LAMBDA_EXE, fixture->scripts[i], NULL};
            ShellOptions options = {};
            options.env = env;
            options.timeout_ms = 30000;
            ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
            EXPECT_FALSE(result.timed_out);
            EXPECT_EQ(result.exit_code, 0) << (result.stderr_buf ? result.stderr_buf : "");
            char* expected = read_text_file(fixture->expected[i]);
            EXPECT_NE(expected, nullptr);
            if (expected) EXPECT_STREQ(result.stdout_buf, expected);
            free(expected);
            EXPECT_EQ(strstr(result.stderr_buf ? result.stderr_buf : "", "runtime error"), nullptr)
                << (result.stderr_buf ? result.stderr_buf : "");
            shell_result_free(&result);
        }
        return;
    }
    test_lambda_batch_against_files(fixture->scripts, fixture->expected,
        fixture->count, false, fixture->tier);
}

// small groups overlap costly tiers; larger fixture sets amortize process startup.
static void test_pure_fixtures_across_tiers(const char* const* fixtures,
        size_t fixture_count, const char* directory = nullptr, const char* demo = nullptr,
        bool check_errors = false) {
    // overlap each fixture's tiers; large demo work must start before the package tail.
    const char* tiers[] = {"jit", "auto", "interp"};
    const size_t tier_count = sizeof(tiers) / sizeof(tiers[0]);
    size_t count = fixture_count + (demo ? 1 : 0);
    if (count == 0) return;
    size_t batch_size = count > 2 * test_batch_worker_limit(count) ? 2 : 1;
    size_t batch_count = (count + batch_size - 1) / batch_size;
    size_t job_count = batch_count * tier_count;
    char (*paths)[2][512] = (char (*)[2][512])calloc(count, sizeof(*paths));
    const char** scripts = (const char**)calloc(count * 2, sizeof(const char*));
    ASSERT_NE(paths, nullptr);
    ASSERT_NE(scripts, nullptr);
    const char** expected = scripts + count;
    for (size_t i = 0; i < count; i++) {
        bool is_demo = demo && i == 0;
        const char* dir = is_demo ? "test/demo/procart/tests" : directory;
        const char* name = is_demo ? demo : fixtures[i - (demo ? 1 : 0)];
        snprintf(paths[i][0], sizeof(paths[i][0]), "%s%s%s.ls", dir ? dir : "", dir ? "/" : "", name);
        snprintf(paths[i][1], sizeof(paths[i][1]), "%s%s%s.txt", dir ? dir : "", dir ? "/" : "", name);
        scripts[i] = paths[i][0]; expected[i] = paths[i][1];
    }
    // source size estimates fixture cost; put larger batches ahead of the short tail.
    if (batch_size > 1) for (size_t i = 1; i < count; i++) {
        const char* script = scripts[i]; const char* golden = expected[i];
        int64_t bytes = file_size(script);
        size_t j = i;
        while (j > 0 && file_size(scripts[j - 1]) < bytes) {
            scripts[j] = scripts[j - 1]; expected[j] = expected[j - 1]; j--;
        }
        scripts[j] = script; expected[j] = golden;
    }
    LambdaTierFixture* jobs = (LambdaTierFixture*)calloc(job_count, sizeof(LambdaTierFixture));
    ASSERT_NE(jobs, nullptr);
    // Only grouped tier fixtures use the larger exclusive budget. A single
    // fixture can be a complete demo with much higher peak model memory.
    size_t maximum_workers = batch_size > 1 ? 6 : 4;
    ThreadPool* pool = tp_create((int)test_batch_worker_limit(job_count, maximum_workers));
    // schedule eager compilation early for larger sets so a cold JIT batch
    // does not outlast the other tiers after the worker pool drains.
    size_t eager_jobs = batch_size > 1 ? batch_count : 0;
    size_t first_remaining_tier = eager_jobs ? 1 : 0;
    size_t remaining_tiers = tier_count - first_remaining_tier;
    for (size_t i = 0; i < job_count; i++) {
        size_t batch = i, tier = 0;
        if (i >= eager_jobs) {
            size_t remaining = i - eager_jobs;
            batch = remaining / remaining_tiers;
            tier = first_remaining_tier + remaining % remaining_tiers;
        }
        size_t start = batch * batch_size;
        size_t size = count - start < batch_size ? count - start : batch_size;
        jobs[i] = {scripts + start, expected + start, size, tiers[tier], check_errors};
        if (!pool || !tp_submit(pool, test_lambda_tier_fixture, &jobs[i])) {
            if (pool) tp_wait_all(pool);
            test_lambda_tier_fixture(&jobs[i]);
        }
    }
    if (pool) tp_destroy(pool);
    free(scripts);
    free(paths);
    free(jobs);
}

TEST(ProcartTests, KeyedNoiseIsExactAcrossTiers) {
    const char* fixtures[] = {"test/lambda/procart/rng", "test/lambda/procart/noise",
        "test/lambda/procart/sample", "test/lambda/procart/geom", "test/lambda/procart/grid",
        "test/lambda/procart/lsystem", "test/lambda/procart/text", "test/lambda/procart/wfc",
        "test/lambda/procart/wfc_native", "test/lambda/procart/erosion_native",
        "test/lambda/procart/geom_native", "test/lambda/procart/field", "test/lambda/procart/extensions",
        "test/lambda/transpose_singleton", "test/lambda/interp_ndim_return",
        "test/mir/lambda/u64_bitwise_native", "test/mir/lambda/null_item_comparison",
        "test/lambda/procart/terrain"};
    test_pure_fixtures_across_tiers(fixtures, sizeof(fixtures) / sizeof(fixtures[0]));
}

// D8.3.1: admission must include the checked operations the walker implements.
TEST(InterpreterAdmissionTests, CheckedSubscriptsAcrossTiers) {
    const char* functional[] = {"test/lambda/subscript_selection",
        "test/lambda/image_gif_disposal", "test/lambda/docbook/docbook_article",
        "test/lambda/editor/photos_tone"};
    test_pure_fixtures_across_tiers(functional, sizeof(functional) / sizeof(functional[0]));
    const char* procedural[] = {"interp_checked_subscripts", "proc_ndim_index_write",
        "subscript_last_scope", "image_raster_snapshots", "object_method_write"};
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/eps/vector.ls",
            "test/lambda/eps/vector.txt", true, tier);
        for (const char* name : procedural) {
            char script[256], golden[256];
            snprintf(script, sizeof(script), "test/lambda/proc/%s.ls", name);
            snprintf(golden, sizeof(golden), "test/lambda/proc/%s.txt", name);
            test_lambda_script_against_file(script, golden, true, tier);
        }
    }
}

// Reuse the package/demo fixture shape for both procedural expansion gates.
static void test_procart_fixtures_across_tiers(const char* const* fixtures,
        size_t fixture_count, const char* demo) {
    test_pure_fixtures_across_tiers(fixtures, fixture_count, "test/lambda/procart", demo);
}

// Drawing admission and immutable expansion must agree across tiers (PG12 / S1.6).
TEST(ProcartDrawingTests, ExpansionAndAdmissionAcrossTiers) {
    const char* fixtures[] = {"drawing_adjust", "drawing_primitives", "drawing_rules", "drawing_settings", "drawing_names"};
    test_procart_fixtures_across_tiers(fixtures, sizeof(fixtures) / sizeof(fixtures[0]), "procart_grammar");
}

// Architectural growth and detail selection share the same pure skeleton (PG13 / S1.6).
TEST(ProcartPlantTests, ArchitectureAndDevelopmentAcrossTiers) {
    const char* fixtures[] = {"plant_architecture", "plant_turtle3d", "plant_development", "plant_organs"};
    test_procart_fixtures_across_tiers(fixtures, sizeof(fixtures) / sizeof(fixtures[0]), "procart_trees");
}

// surface resources, organ coordinates and baked atlases replay on every tier (PG14 / S1.6).
TEST(ProcartSurfaceTests, BindingsAndCoordinatesAcrossTiers) {
    const char* fixtures[] = {"surface_patterns", "surface_coordinates"};
    test_procart_fixtures_across_tiers(fixtures, sizeof(fixtures) / sizeof(fixtures[0]), "procart_surfaces");
}

// environment samples and seeded organ poses agree across execution tiers (PG15 / S1.6).
TEST(ProcartEnvironmentTests, SolarPlantsAndWindAcrossTiers) {
    const char* fixtures[] = {"environment", "herb_environment"};
    test_procart_fixtures_across_tiers(fixtures, sizeof(fixtures) / sizeof(fixtures[0]), "procart_environment");
}

// PG16 / S1.6: stand-alone animal morphology and surface recipes share the package gate.
TEST(ProcartAnimalTests, SpecimensAndSurfacesAcrossTiers) {
    const char* fixtures[] = {"animal_morphology", "animal_surfaces", "animal_poses"};
    test_procart_fixtures_across_tiers(fixtures, sizeof(fixtures) / sizeof(fixtures[0]), nullptr);
}

// Golden output alone cannot catch raised errors that paint probing subsequently handles.
TEST(ChartAnimationTests, PaintFallbackDoesNotRaiseAcrossTiers) {
    const char* fixtures[] = {"test/lambda/chart/test_animation_colors"};
    test_pure_fixtures_across_tiers(fixtures, 1, nullptr, nullptr, true);
}

TEST(NativeFontTests, CachedMathFactsKeepIndependentValuesAcrossTiers) {
    for (const char* tier : {"interp", "auto", "jit"}) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/proc/math_metrics_cache.ls",
            "test/lambda/proc/math_metrics_cache.txt", true, tier);
    }
}

TEST(DocBookTests, PinnedXslTngBodiesAgree) {
    const char* modes[] = {NULL, "--chunked"};
    for (const char* mode : modes) {
        const char* args[] = {"python3", "test/docbook_reference_check.py", mode, NULL};
        ShellOptions options = {};
        options.timeout_ms = 60000;
        options.merge_stderr = true;
        ShellResult result = shell_exec("python3", args, &options);
        EXPECT_EQ(result.exit_code, 0) << (result.stdout_buf ? result.stdout_buf : "");
        shell_result_free(&result);
    }
}

TEST(UiDtnaTests, RejectedDocumentReleasesItsErrorBeforeTheHeap) {
    const char* tiers[] = {"interp", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        const ShellEnvEntry env[] = {{"LAMBDA_EXEC_BACKEND", tier}, {NULL, NULL}};
        const char* args[] = {LAMBDA_EXE, "--no-log", "render",
            "test/ui/dtna_error_document.ls", "-o", "temp/dtna_rejected.png", NULL};
        ShellOptions options = {};
        options.env = env;
        options.timeout_ms = 30000;
        options.merge_stderr = true;
        ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
        EXPECT_FALSE(result.timed_out);
        // Render load rejection returns 1; a signal must not masquerade as rejection.
        EXPECT_EQ(result.exit_code, 1) << (result.stdout_buf ? result.stdout_buf : "");
        shell_result_free(&result);
    }
}

TEST(DoomDemoTests, GeometryInputAndResourceContractsMatchGoldens) {
    const char* fixtures[] = {"test/demo/doom/tests/core_test",
        "test/demo/doom/tests/physics_test", "test/demo/doom/tests/mechanics_test",
        "test/demo/doom/tests/combat_test", "test/demo/doom/tests/pickups_test",
        "test/demo/doom/tests/ai_test", "test/demo/doom/tests/clock_test",
        "test/demo/doom/tests/sprites_test",
        "test/demo/doom/tests/effects_test",
        "test/demo/doom/tests/weapons_test",
        "test/demo/doom/tests/camera_test",
        "test/demo/doom/tests/audio_test",
        "test/demo/doom/tests/oracle_test",
        "test/demo/doom/tools/verify_maps"};
    // Resource loading reads the actual CLI entry path, so run directly
    // instead of test-batch, whose argv identifies the batch driver.
    for (const char* fixture : fixtures) {
        StrBuf* script = strbuf_new();
        StrBuf* golden = strbuf_new();
        strbuf_append_str(script, fixture); strbuf_append_str(script, ".ls");
        strbuf_append_str(golden, fixture); strbuf_append_str(golden, ".txt");
        test_lambda_script_against_file(script->str, golden->str, false);
        strbuf_free(script); strbuf_free(golden);
    }
}

// Procedural scripts (executed with ./lambda.exe run <script>)
static const char* PROCEDURAL_TEST_DIRECTORIES[] = {
    "test/lambda/proc",
    "test/lambda/paint/proc",
    "test/lambda/archive",
    "test/lambda/ime",
    "test/lambda/docbook/proc",
    "test/demo/word/tests/proc",
    "test/demo/dbench/tests/proc",
    "test/demo/photo/tests/proc",
    "test/demo/photo-album/tests/proc",
    "test/demo/procart/tests/proc",
    "test/lambda/conc",
    "test/lambda/pdf",
    "test/lambda/eps",
    "test/benchmark/awfy",
    "test/benchmark/r7rs",
    "test/benchmark/beng",
    "test/benchmark/kostya",
    "test/benchmark/larceny",
    // Add more procedural test directories here as needed
};
static const size_t NUM_PROCEDURAL_TEST_DIRECTORIES = sizeof(PROCEDURAL_TEST_DIRECTORIES) / sizeof(PROCEDURAL_TEST_DIRECTORIES[0]);

// D8.3.1: compiler regressions exercise their explicit lane; ordinary goldens
// retain AUTO and the existing cross-tier production checks.
static const struct {
    const char* directory;
    const char* compiler;
} COMPILER_TEST_DIRECTORIES[] = {
    {"test/lambda/mvp", "mvp"},
};

//==============================================================================
// Test Discovery
//==============================================================================

// Discover all tests from all configured directories
std::vector<LambdaTestInfo> discover_all_tests() {
    std::vector<LambdaTestInfo> all_tests;

    // Discover functional script tests
    for (size_t i = 0; i < NUM_FUNCTIONAL_TEST_DIRECTORIES; i++) {
        std::vector<LambdaTestInfo> dir_tests = discover_tests_in_directory(FUNCTIONAL_TEST_DIRECTORIES[i], false);
        all_tests.insert(all_tests.end(), dir_tests.begin(), dir_tests.end());
    }

    // Discover procedural script tests
    for (size_t i = 0; i < NUM_PROCEDURAL_TEST_DIRECTORIES; i++) {
        std::vector<LambdaTestInfo> dir_tests = discover_tests_in_directory(PROCEDURAL_TEST_DIRECTORIES[i], true);
        all_tests.insert(all_tests.end(), dir_tests.begin(), dir_tests.end());
    }
    for (const auto& directory : COMPILER_TEST_DIRECTORIES) {
        auto dir_tests = discover_tests_in_directory(directory.directory, true);
        for (auto& test : dir_tests) test.compiler = directory.compiler;
        all_tests.insert(all_tests.end(), dir_tests.begin(), dir_tests.end());
    }

    // Filter out slow benchmark tests. The MIR skip list was retired on
    // 2026-09-25, once every entry matched its golden on interp, jit and auto:
    // the object tests after LR07-23, object_direct_access after its `open`
    // field was renamed, and beng_fasta once its seed became a `var` parameter.
    std::vector<LambdaTestInfo> filtered;
    for (const auto& test : all_tests) {
        if (is_slow_benchmark(test.test_name)) continue;
        filtered.push_back(test);
    }
    return filtered;
}

// Global test list (populated before main)
static std::vector<LambdaTestInfo> g_lambda_tests;

// GTest filters match the full parameterized test name:
// AutoDiscovered/LambdaScriptTest.ExecuteAndCompare/<test_name>
static bool lambda_filter_wildcard_match(const char* pattern, const char* text) {
    while (*pattern) {
        if (*pattern == '*') {
            pattern++;
            if (*pattern == '\0') return true;
            while (*text) {
                if (lambda_filter_wildcard_match(pattern, text)) return true;
                text++;
            }
            return lambda_filter_wildcard_match(pattern, text);
        }
        if (*pattern == '?') {
            if (*text == '\0') return false;
            pattern++;
            text++;
            continue;
        }
        if (*pattern != *text) return false;
        pattern++;
        text++;
    }
    return *text == '\0';
}

static bool lambda_filter_pattern_list_matches(
    const char* patterns, const char* patterns_end, const char* full_name)
{
    const char* pat = patterns;
    while (pat < patterns_end) {
        const char* pat_end = pat;
        while (pat_end < patterns_end && *pat_end != ':') pat_end++;

        if (pat_end > pat) {
            char pattern[512];
            size_t len = (size_t)(pat_end - pat);
            if (len >= sizeof(pattern)) len = sizeof(pattern) - 1;
            memcpy(pattern, pat, len);
            pattern[len] = '\0';
            if (lambda_filter_wildcard_match(pattern, full_name)) return true;
        }

        pat = pat_end + 1;
    }
    return false;
}

static bool lambda_script_matches_gtest_filter(const LambdaTestInfo& test, const char* filter) {
    if (!filter || filter[0] == '\0') filter = "*";

    char full_name[512];
    snprintf(full_name, sizeof(full_name),
             "AutoDiscovered/LambdaScriptTest.ExecuteAndCompare/%s",
             test.test_name.c_str());

    const char* negative_patterns = strchr(filter, '-');
    const char* positive_end = negative_patterns ? negative_patterns : filter + strlen(filter);
    bool positive_match = positive_end == filter ||
        lambda_filter_pattern_list_matches(filter, positive_end, full_name);
    if (!positive_match) return false;

    if (negative_patterns) {
        const char* negative_start = negative_patterns + 1;
        const char* negative_end = filter + strlen(filter);
        if (lambda_filter_pattern_list_matches(negative_start, negative_end, full_name)) return false;
    }
    return true;
}

//==============================================================================
// Parameterized Test Class for Lambda Scripts (Batch Mode)
//==============================================================================

class LambdaScriptTest : public ::testing::TestWithParam<LambdaTestInfo> {
public:
    static std::unordered_map<std::string, BatchResult> batch_results;
    static bool batch_executed;

    static void SetUpTestSuite() {
        if (batch_executed) return;

        // keep the full gtest filter; truncating long colon-separated filters drops scripts from the batch.
        std::string gtest_filter = ::testing::GTEST_FLAG(filter);
        std::vector<std::string> scripts;
        std::vector<bool> procs;
        for (const auto& test : g_lambda_tests) {
            if (test.missing_expected) continue;  // fails in its test body without running
            if (test.compiler) continue;  // these run with their explicit compiler below
            if (!lambda_script_matches_gtest_filter(test, gtest_filter.c_str())) continue;
            scripts.push_back(test.script_path);
            procs.push_back(test.is_procedural);
        }

        batch_results = execute_lambda_batch(scripts, procs,
                                             lambda_capture_batch_chunk_size());
        batch_executed = true;
    }
};

std::unordered_map<std::string, BatchResult> LambdaScriptTest::batch_results;
bool LambdaScriptTest::batch_executed = false;

TEST_P(LambdaScriptTest, ExecuteAndCompare) {
    const LambdaTestInfo& info = GetParam();
    ASSERT_FALSE(info.missing_expected) << "No expected output " << info.expected_path
        << " for " << info.script_path << ": " LAMBDA_MISSING_GOLDEN_HINT;
    if (info.compiler) {
        RecordProperty("lambda_compiler", info.compiler);
        test_lambda_script_against_file(info.script_path.c_str(), info.expected_path.c_str(),
            info.is_procedural, "jit", info.compiler);
        return;
    }

    // Look up batch result
    auto it = batch_results.find(info.script_path);
    ASSERT_TRUE(it != batch_results.end())
        << "Script not found in batch results: " << info.script_path;

    const BatchResult& br = it->second;
    char elapsed_us_buf[64];
    snprintf(elapsed_us_buf, sizeof(elapsed_us_buf), "%lld", br.elapsed_us);
    RecordProperty("lambda_script_elapsed_us", elapsed_us_buf);
    char elapsed_ms_buf[64];
    snprintf(elapsed_ms_buf, sizeof(elapsed_ms_buf), "%.3f", (double)br.elapsed_us / 1000.0);
    RecordProperty("lambda_script_elapsed_ms", elapsed_ms_buf);
    ast_tune_append_timing_row("lambda", info.script_path.c_str(),
        info.test_name.c_str(), br.status, &br.timing, br.has_timing,
        br.has_volume);

    ASSERT_EQ(br.status, 0) << "Script execution failed: " << info.script_path;

    // Extract output (handle ##### Script marker)
    char* actual_output = extract_script_output(br.output);
    ASSERT_NE(actual_output, nullptr) << "Could not extract output for: " << info.script_path;

    trim_trailing_whitespace(actual_output);
    strip_timing_lines(actual_output);
    trim_trailing_whitespace(actual_output);

    // Read expected output
    char* expected_output = read_expected_output(info.expected_path.c_str());
    ASSERT_NE(expected_output, nullptr) << "Could not read expected file: " << info.expected_path;

    ASSERT_STREQ(expected_output, actual_output)
        << "Output mismatch for script: " << info.script_path
        << " (expected " << strlen(expected_output) << " chars, got " << strlen(actual_output) << " chars)";

    free(expected_output);
    free(actual_output);
}

// Custom name generator for better test output
std::string LambdaTestNameGenerator(const ::testing::TestParamInfo<LambdaTestInfo>& info) {
    return info.param.test_name;
}

// This will be populated in main() before RUN_ALL_TESTS()
INSTANTIATE_TEST_SUITE_P(
    AutoDiscovered,
    LambdaScriptTest,
    ::testing::ValuesIn(g_lambda_tests),
    LambdaTestNameGenerator
);

//==============================================================================
// Negative Tests - verify transpiler reports errors gracefully without crashing
//==============================================================================

TEST(LambdaTypedPathTests, PreservesSnapshotsAndRejectsInvalidWrites) {
    test_lambda_script_against_file("test/mir/lambda/typed_path_store.ls",
        "test/mir/lambda/typed_path_store.txt", true);
}

// The default auto tier interprets this cold main, so pin the JIT as well: its
// typed index guard dereferenced a null `rows[1].values` receiver (SIGSEGV)
// while auto and interp printed the golden.
TEST(LambdaTypedPathTests, PreservesSnapshotsAndRejectsInvalidWritesJit) {
    test_lambda_script_against_file("test/mir/lambda/typed_path_store.ls",
        "test/mir/lambda/typed_path_store.txt", true, "jit");
}

// LR07-49: `string(f())`, where f returns an annotated i64/u64 local, reached
// print as a bare String* on the JIT (the call's carrier was the boxed lane but
// the raw return was never boxed). The MIR check and the stress run never read
// this fixture's values, so pin them on the default tier and the JIT.
TEST(LambdaTypedPathTests, WideIntNativeLaneValues) {
    test_lambda_script_against_file("test/mir/lambda/wide_int_native_lane.ls",
        "test/mir/lambda/wide_int_native_lane.txt", true);
}

TEST(LambdaTypedPathTests, WideIntNativeLaneValuesJit) {
    test_lambda_script_against_file("test/mir/lambda/wide_int_native_lane.ls",
        "test/mir/lambda/wide_int_native_lane.txt", true, "jit");
}

TEST(LambdaTypedPathTests, ReopensBoxedTypedAdapterResultForNativeConsumer) {
    test_lambda_script_against_file(
        "test/mir/lambda/result47_untyped_native_adapter.ls",
        "test/mir/lambda/result47_untyped_native_adapter.txt", true, "jit");
}

// Tune27 (§10.15): the baseline runs the auto tier, where a once-called body
// stays in T0 and a JIT-only defect hides behind a T0 golden -- the nullable
// float store that stored its null sentinel as an element was found only by
// running every goldened fixture on every tier. These pin the rounds' fixtures
// on interp, jit and auto (S9.1.2, S9.1.3, S7.1.3v2, D8.3.3).
struct TierParityFixture {
    const char* script;
    const char* expected;
    const char* interp_unsupported = nullptr;
};
static const TierParityFixture kTune27TierParity[] = {
    {"test/lambda/proc/ledger_pipe_call_snapshot.ls", "test/lambda/proc/ledger_pipe_call_snapshot.txt", NULL},
    {"test/lambda/proc/ledger_nested_borrow_arguments.ls", "test/lambda/proc/ledger_nested_borrow_arguments.txt", NULL},
    // S1.6/S9.1.3v4: these formerly diverged only on explicit T0 or eager JIT.
    {"test/mir/lambda/mvp_call_ownership.ls", "test/mir/lambda/mvp_call_ownership.txt"},
    {"test/lambda/builtin_function_values.ls", "test/lambda/builtin_function_values.txt"},
    {"test/lambda/scene3d/midtown.ls", "test/lambda/scene3d/midtown.txt"},
    {"test/lambda/js_array_props_tail_bridge.ls", "test/lambda/js_array_props_tail_bridge.txt"},
    {"test/lambda/last_defect_receiver.ls", "test/lambda/last_defect_receiver.txt"},
    {"test/lambda/ledger_optional_fields.ls", "test/lambda/ledger_optional_fields.txt"},
    {"test/lambda/proc/ledger_record_boundary_once.ls", "test/lambda/proc/ledger_record_boundary_once.txt"},
    {"test/lambda/proc/interp_var_writeback.ls", "test/lambda/proc/interp_var_writeback.txt"},
    {"test/lambda/proc/proc_fill_bool_inferred_read.ls", "test/lambda/proc/proc_fill_bool_inferred_read.txt"},
    // S12.1.2v3/S9.1.4v2: pure local control and escaping snapshots agree.
    {"test/lambda/fn_local_control.ls", "test/lambda/fn_local_control.txt"},
    {"test/lambda/fn_local_return_paths.ls", "test/lambda/fn_local_return_paths.txt"},
    {"test/lambda/fn_local_scalar_snapshot.ls", "test/lambda/fn_local_scalar_snapshot.txt"},
    {"test/lambda/fn_local_values.ls", "test/lambda/fn_local_values.txt"},
    {"test/lambda/fn_local_snapshots.ls", "test/lambda/fn_local_snapshots.txt"},
    {"test/lambda/fn_local_named_snapshots.ls", "test/lambda/fn_local_named_snapshots.txt"},
    {"test/lambda/fn_local_confined_capture.ls", "test/lambda/fn_local_confined_capture.txt"},
    {"test/lambda/fn_local_capture_modes.ls", "test/lambda/fn_local_capture_modes.txt"},
    {"test/lambda/fn_local_capture_flow.ls", "test/lambda/fn_local_capture_flow.txt"},
    {"test/lambda/fn_local_decomposition.ls", "test/lambda/fn_local_decomposition.txt"},
    {"test/lambda/fn_local_loop_handoff.ls", "test/lambda/fn_local_loop_handoff.txt"},
    {"test/lambda/fn_local_literal_ownership.ls", "test/lambda/fn_local_literal_ownership.txt"},
    {"test/mir/lambda/fn_local_return_lanes.ls", "test/mir/lambda/fn_local_return_lanes.txt"},
    {"test/mir/lambda/fn_local_optimizations.ls", "test/mir/lambda/fn_local_optimizations.txt"},
    {"test/lambda/fn_local_decomposition_capture.ls", "test/lambda/fn_local_decomposition_capture.txt"},
    {"test/lambda/proc/fn_local_decomposition_snapshot.ls", "test/lambda/proc/fn_local_decomposition_snapshot.txt"},
    {"test/lambda/fn_local_capture_roots.ls", "test/lambda/fn_local_capture_roots.txt"},
    {"test/lambda/fn_local_capture_iterations.ls", "test/lambda/fn_local_capture_iterations.txt"},
    {"test/lambda/fn_local_colour_poly.ls", "test/lambda/fn_local_colour_poly.txt"},
    {"test/lambda/fn_local_roots.ls", "test/lambda/fn_local_roots.txt"},
    {"test/lambda/proc/fn_local_proc_snapshot.ls", "test/lambda/proc/fn_local_proc_snapshot.txt"},
    // S12.1.1v3: procedural preparation and pure construction on every tier.
    {"test/lambda/proc/element_prepared_parts.ls",
     "test/lambda/proc/element_prepared_parts.txt"},
    {"test/lambda/pdf/output_pages.ls", "test/lambda/pdf/output_pages.txt"},
    {"test/lambda/pdf/output_functional.ls", "test/lambda/pdf/output_functional.txt"},
    {"test/lambda/pdf/output_streaming.ls", "test/lambda/pdf/output_streaming.txt"},
    {"test/lambda/archive_input.ls", "test/lambda/archive_input.txt"},
    {"test/lambda/archive_errors.ls", "test/lambda/archive_errors.txt"},
    {"test/lambda/archive_retained_member.ls", "test/lambda/archive_retained_member.txt"},
    {"test/lambda/proc/archive_output.ls", "test/lambda/proc/archive_output.txt"},
    {"test/lambda/zip_input.ls", "test/lambda/zip_input.txt"},
    {"test/lambda/zip_jar.ls", "test/lambda/zip_jar.txt"},
    {"test/lambda/zip_errors.ls", "test/lambda/zip_errors.txt"},
    {"test/lambda/zip_retained_member.ls", "test/lambda/zip_retained_member.txt"},
    {"test/lambda/proc/zip_output.ls", "test/lambda/proc/zip_output.txt"},
    {"test/lambda/proc/zip_jar_output.ls", "test/lambda/proc/zip_jar_output.txt"},
    {"test/lambda/map_virtual_admission.ls", "test/lambda/map_virtual_admission.txt"},
    {"test/lambda/map_virtual_equality.ls", "test/lambda/map_virtual_equality.txt"},
    {"test/lambda/proc/cow_var_typed_rebind.ls", "test/lambda/proc/cow_var_typed_rebind.txt"},
    {"test/lambda/proc/cow_var_nullable_record.ls", "test/lambda/proc/cow_var_nullable_record.txt"},
    {"test/lambda/proc/cow_var_nullable_record_typed_handle.ls",
     "test/lambda/proc/cow_var_nullable_record_typed_handle.txt"},
    {"test/lambda/proc/cow_place_mutator.ls", "test/lambda/proc/cow_place_mutator.txt"},
    {"test/lambda/proc/cow_rmw_sibling_borrow.ls", "test/lambda/proc/cow_rmw_sibling_borrow.txt"},
    {"test/lambda/proc/cow_move_out_bind.ls", "test/lambda/proc/cow_move_out_bind.txt"},
    // Tune28: D5.4.5 place-copy marks and CW36 branch store-backs
    {"test/lambda/proc/cow_place_copy_place_written.ls",
     "test/lambda/proc/cow_place_copy_place_written.txt"},
    {"test/lambda/proc/cow_rmw_branch_store_back.ls",
     "test/lambda/proc/cow_rmw_branch_store_back.txt"},
    // D4.2.5/D4.3.3: proof consumers retain checked mutation and lane parity.
    {"test/mir/lambda/persistent_record_consumers.ls", "test/mir/lambda/persistent_record_consumers.txt"},
    {"test/mir/lambda/persistent_array_consumers.ls", "test/mir/lambda/persistent_array_consumers.txt"},
    {"test/lambda/proc/tune27_nullable_lane_store.ls", "test/lambda/proc/tune27_nullable_lane_store.txt"},
    {"test/lambda/proc/tune27_fixed_path_store.ls", "test/lambda/proc/tune27_fixed_path_store.txt"},
    {"test/lambda/proc/tune27_loop_accumulator.ls", "test/lambda/proc/tune27_loop_accumulator.txt"},
    {"test/lambda/proc/tune27_int_sentinel_arith.ls", "test/lambda/proc/tune27_int_sentinel_arith.txt"},
    {"test/lambda/proc/interp_typed_var_rebind.ls", "test/lambda/proc/interp_typed_var_rebind.txt"},
    // S3.4 / D2.3.4: boxed equality errors stay boxed in boolean consumers.
    {"test/mir/lambda/untyped_scalar_flow.ls", "test/mir/lambda/untyped_scalar_flow.txt"},
    {"test/mir/lambda/tune33_boxed_predicates.ls", "test/mir/lambda/tune33_boxed_predicates.txt"},
    {"test/mir/lambda/tune33_native_fact_flow.ls", "test/mir/lambda/tune33_native_fact_flow.txt"},
    {"test/mir/lambda/tune33_inline_numeric.ls", "test/mir/lambda/tune33_inline_numeric.txt"},
    {"test/mir/lambda/tune33_finite_affine_loops.ls", "test/mir/lambda/tune33_finite_affine_loops.txt"},
    {"test/mir/lambda/tune33_record_descriptor_reads.ls", "test/mir/lambda/tune33_record_descriptor_reads.txt"},
    {"test/mir/lambda/tune26_nullable_float_store.ls", "test/mir/lambda/tune26_nullable_float_store.txt"},
    {"test/mir/lambda/tune27_contract_reuse.ls", "test/mir/lambda/tune27_contract_reuse.txt"},
    {"test/mir/lambda/tune27_literal_extent_dense.ls", "test/mir/lambda/tune27_literal_extent_dense.txt"},
    {"test/mir/lambda/tune27_dense_store_guard.ls", "test/mir/lambda/tune27_dense_store_guard.txt"},
    {"test/mir/lambda/tune27_place_borrow.ls", "test/mir/lambda/tune27_place_borrow.txt"},
    {"test/mir/lambda/tune27_call_defined_binding.ls", "test/mir/lambda/tune27_call_defined_binding.txt"},
    {"test/mir/lambda/tune27_float_literal_nullable.ls", "test/mir/lambda/tune27_float_literal_nullable.txt"},
    // the fixed matrix guard keeps short inputs on the checked arm (S7.1.3v2).
    {"test/mir/lambda/result49_literal_matrix_extent.ls",
     "test/mir/lambda/result49_literal_matrix_extent.txt"},
    {"test/mir/lambda/result49_guarded_small_array.ls",
     "test/mir/lambda/result49_guarded_small_array.txt"},
    {"test/mir/lambda/result49_read_handle_call.ls",
     "test/mir/lambda/result49_read_handle_call.txt"},
    {"test/mir/lambda/result49_char_pair_compare.ls",
     "test/mir/lambda/result49_char_pair_compare.txt"},
    // List fixes P4 (S12.3.5v2): the retired `item_spread` marked its operand,
    // and on the JIT that operand could be a pooled constant literal -- the
    // same function then returned a list on every later call, where the
    // interpreter returned an array. The divergence is only visible on a tier
    // that compiles, so this fixture is pinned to all three.
    {"test/lambda/spread_star.ls", "test/lambda/spread_star.txt"},
    // S11.4.1v3 (J1/J2): the JIT alone skipped deferred boundary checks -- a
    // literal read as `null`, and concrete values bound to `T[]?`, `T*`, `N?`
    // and reassigned `var`s -- while T0 raised E201. Only a compiling tier
    // can show it, so the fixture is pinned to all three.
    {"test/lambda/proc/boundary_deferred_checks.ls",
     "test/lambda/proc/boundary_deferred_checks.txt"},
    // S11.1.1v3/S11.1.6v2: admitted `T?[]` native lanes read by every consumer,
    // nullable element contracts, and rank. The JIT keeps its own lane reads
    // and call-result unboxing, so these are pinned to all three tiers.
    {"test/lambda/type_nullable_array.ls", "test/lambda/type_nullable_array.txt"},
    {"test/lambda/type_array_rank.ls", "test/lambda/type_array_rank.txt"},
    // S11.1.1v3: counted ranks (`int[2][3]`) parse and count each axis.
    {"test/lambda/type_counted_rank.ls", "test/lambda/type_counted_rank.txt"},
    {"test/lambda/proc/native_lane_consumers.ls",
     "test/lambda/proc/native_lane_consumers.txt"},
    // D4.2.5: a reordered literal reifies into its contract's layout by
    // name. The JIT adopted the contract and filled it in source order, so
    // both tiers misread it, and only a compiling tier shows the first half.
    {"test/lambda/proc/map_contract_reordered_literal.ls",
     "test/lambda/proc/map_contract_reordered_literal.txt"},
    // S11.1.6v2 + S11.4.5: a `float?` / `float | null` contract admits an int
    // as `float` does. The JIT failed MIR verification on `let x: float? = 5`
    // and T0 kept the int, so only all three tiers together show both.
    {"test/lambda/proc/nullable_float_lane_admission.ls",
     "test/lambda/proc/nullable_float_lane_admission.txt"},
    // S7.1.1v3/S7.10.5v3: null through the numeric functions and unary
    // operators. The JIT's native libm, rounding and unary lanes computed on
    // the null sentinel's bits, which only a compiling tier shows.
    {"test/lambda/proc/null_numeric_propagation.ls",
     "test/lambda/proc/null_numeric_propagation.txt"},
    // S11.1.1v3: views and N-D arrays cross contracts with no exact packed
    // lane on both tiers, and the JIT's `len` of an annotated N-D binding
    // read the cached leaf count, which only a compiling tier shows.
    {"test/lambda/proc/array_view_admission.ls",
     "test/lambda/proc/array_view_admission.txt"},
    // S11.1.6v2/D2.4.1: `bool?`/`string?` call results and null pointer lanes
    // bound by `let`/`var`. The JIT stored a call's raw lane as an Item and
    // re-tagged a binding's ItemNull, which only a compiling tier shows.
    {"test/lambda/proc/nullable_lane_bindings.ls",
     "test/lambda/proc/nullable_lane_bindings.txt"},
    // S11.1.5v2: a call through a function-type contract yields the signature's
    // return type, curried calls included. The JIT unboxes such a call result
    // by that type and a map literal lays out its field by it, so a result
    // typed as the wrong kind segfaulted on both tiers.
    {"test/lambda/fn_type_curried_call.ls", "test/lambda/fn_type_curried_call.txt"},
    // Typed Array 4 Scope 3: a view reads and writes through its strides. A
    // row of a transposed matrix read and wrote its base's next elements on
    // both tiers; the JIT's own fast paths must keep bailing for views.
    {"test/lambda/proc/array_view_strides.ls",
     "test/lambda/proc/array_view_strides.txt"},
    // S7.9.3/S1.6: a `bool` system function's error result stays an error.
    // The JIT narrowed any/all through truthiness (`false`) and branched on
    // the BOOL_ERROR of contains/starts_with as truth; interp kept the Item.
    {"test/lambda/proc/sysfunc_bool_error_lane.ls",
     "test/lambda/proc/sysfunc_bool_error_lane.txt"},
    // S4.1.1/S4.2.2 (LR04-9): int() keeps in-band values exact and passes
    // inf/nan through. T0 wrapped parsed text to int32, returned in-band
    // floats beyond int32 as floats, and read int(nan) as 0.
    {"test/lambda/int_conversion_band.ls", "test/lambda/int_conversion_band.txt"},
    // S4.1.6: every numeric/text conversion retains int53 saturation and kind.
    {"test/lambda/int_conversion_saturation.ls", "test/lambda/int_conversion_saturation.txt"},
    // S7.4.4 (LR10-7): an error value owns its code and message. Both tiers
    // read context->last_error, so every error reported the last one built.
    {"test/lambda/error_value_payload.ls", "test/lambda/error_value_payload.txt"},
    // S1.6 (LR07-17): the JIT's const fold read an imported literal's span in
    // the importer's own source, so `pub let A = 10` imported as 0. The
    // baseline runs goldens on `auto` only, which hid it in import_vars too.
    {"test/lambda/import_const_exports.ls", "test/lambda/import_const_exports.txt"},
    {"test/lambda/import_vars.ls", "test/lambda/import_vars.txt"},
    // S11.4.5 (LR03-11): in-range sized admission and wrapping conversions.
    {"test/lambda/sized_admission_values.ls", "test/lambda/sized_admission_values.txt"},
    // S11.2.1 (LR03-11): literal types are singletons in `is` and admission.
    {"test/lambda/type_literal_admission.ls", "test/lambda/type_literal_admission.txt"},
    // S9.1.1 (LR12-27): push onto an open numeric array appends, keeping the
    // lane or widening; it had been a silent no-op on every tier.
    {"test/lambda/proc/push_open_packed.ls", "test/lambda/proc/push_open_packed.txt"},
    // S7.10.2/S11.4.9/S1.6 (LR07-18): rows that return an error declare it, so
    // the JIT keeps the error instead of unboxing it into "<error>", nan or 0.
    {"test/lambda/proc/sysfunc_text_error_lane.ls",
     "test/lambda/proc/sysfunc_text_error_lane.txt"},
    // S7.7.4v2: error reassignment keeps the inferred string outcome and tail.
    {"test/lambda/proc/inferred_string_error_outcome.ls",
     "test/lambda/proc/inferred_string_error_outcome.txt"},
    // The same defect was already pinned here, hidden because the baseline
    // runs goldens on `auto`, which starts in T0.
    {"test/lambda/slice_float_indices.ls", "test/lambda/slice_float_indices.txt"},
    // S3.1 (LR07-21): a for-in over bool elements bound the fetched Item in
    // bool's 0/1 lane, so the JIT's `if`, `not` and `where` read `false` as
    // true; `auto` starts in T0 and hid it.
    {"test/lambda/proc/for_in_bool_truthiness.ls",
     "test/lambda/proc/for_in_bool_truthiness.txt"},
    // S1.6 (LR07-23..27): goldens that failed only on the JIT, found by running
    // every golden with LAMBDA_EXEC_BACKEND=jit. A method's `_b` wrapper re-boxed its
    // Item result (six segfaults), a widened bool array's slow read folded "x"
    // to false (D4.3.1), a repeated literal key read its first entry, a
    // string-pattern `case` compared with `==`, and a direct store wrote a raw
    // int64 over an `i64?` field's TypedItem.
    {"test/lambda/object_method_receiver.ls", "test/lambda/object_method_receiver.txt"},
    {"test/lambda/proc/proc_fill_bool_lane.ls", "test/lambda/proc/proc_fill_bool_lane.txt"},
    {"test/lambda/map_duplicate_key_lookup.ls", "test/lambda/map_duplicate_key_lookup.txt"},
    {"test/lambda/match_string_pattern.ls", "test/lambda/match_string_pattern.txt"},
    {"test/lambda/proc/proc_nullable_native_i64_map.ls",
     "test/lambda/proc/proc_nullable_native_i64_map.txt"},
    // S11.1.3 (LR03-18, LR03-14): a range type admits its members inside a
    // union, map or array type and at a parameter, on every tier (D4.1.1).
    {"test/lambda/range_type_membership.ls", "test/lambda/range_type_membership.txt"},
    // S11.4.10 (LR03-20): an object literal admits each field against its
    // declared contract; construction stored any value unchecked.
    {"test/lambda/object_field_admission.ls", "test/lambda/object_field_admission.txt"},
    // S11.2.1: a constrained type admits its base as `x is <base>` does and a
    // named arm runs its predicates; both tiers had compared the base's TypeId.
    {"test/lambda/constrained_type_base.ls", "test/lambda/constrained_type_base.txt"},
    // S10.1.3: `~key` is null in a single-subject body. The JIT read an
    // enclosing pipe's index or failed to compile; T0 segfaulted in a value arm.
    {"test/lambda/current_key_subject.ls", "test/lambda/current_key_subject.txt"},
    // S11.4.6/S10.1.7v2 (LR03-24, LR03-25): a predicate is an ordinary `fn`
    // expression over its declaring scope. T0 answered `false` outside an
    // allow-list and read an imported predicate's constants in the importer,
    // so `auto` flipped a hot function's answer when the JIT took over.
    {"test/lambda/constrained_type_predicate.ls",
     "test/lambda/constrained_type_predicate.txt"},
    // S8.2.4v3 (LR07-32..36): type keys step lists and drop null matches,
    // positional selections gather; a run-time-typed key read element 0 on the
    // JIT only, and `last` there resolved against an outer container.
    {"test/lambda/subscript_selection.ls", "test/lambda/subscript_selection.txt"},
    {"test/lambda/proc/subscript_last_scope.ls", "test/lambda/proc/subscript_last_scope.txt"},
    // S10.1.1v2 (LR07-37): `|`, `&`, `!` are the type operators only and never
    // collapse to a value; `1 | 2` and `int | null` had been `[]` on both tiers.
    {"test/lambda/type_set_operators_expr.ls", "test/lambda/type_set_operators_expr.txt"},
    // S11.1.7: `none`, the empty type -- literal-decided operations reduce to
    // it in value and type context alike, and it is below every type.
    {"test/lambda/type_none.ls", "test/lambda/type_none.txt"},
    // LR03-30: a one-literal alias is a type value (S11.2.1); `type T = 1` had
    // published the literal Type's address as an int on both tiers.
    {"test/lambda/type_literal_alias.ls", "test/lambda/type_literal_alias.txt"},
    // S11.4.12: structural recursive aliases survive ordinary value transport.
    {"test/lambda/recursive_type_values.ls", "test/lambda/recursive_type_values.txt"},
    // S16.6.7v2: a procedure arrow is an anonymous AST_NODE_PROC; each tier
    // must create, call, pass, refuse and promote it as a named nested `pn`.
    // Its `start` launch runs in T0 too (vibe/Lambda_Design_Runtime_Async.md RA12).
    {"test/lambda/proc/pn_arrow.ls", "test/lambda/proc/pn_arrow.txt"},
    // S1.6 (LR03-19): an object type strides its fields by storage size; a
    // union- or range-typed field overlapped the next and read back `inf`.
    {"test/lambda/object_boxed_field_layout.ls", "test/lambda/object_boxed_field_layout.txt"},
    {"test/lambda/proc/object_boxed_field_write.ls",
     "test/lambda/proc/object_boxed_field_write.txt"},
    // S5.5.2 (LR03-29): type equality compares normalized forms, and the hash
    // agrees with it; every compound type had compared equal by its tag.
    {"test/lambda/type_repr_equality.ls", "test/lambda/type_repr_equality.txt"},
    // S11.1.4v2 (LR03-21): a union's arms may split a range under `<:`.
    {"test/lambda/range_subtype_union.ls", "test/lambda/range_subtype_union.txt"},
    // S11.4.6 (LR03-26): an inline pattern island admits as a constrained
    // base, a union arm or a field; the JIT's `case \(d+):` never matched.
    {"test/lambda/pattern_island_type.ls", "test/lambda/pattern_island_type.txt"},
    // S11.1.2v4: quoted classes and domain inference must agree on every tier.
    {"test/lambda/pattern_quoted_classes.ls", "test/lambda/pattern_quoted_classes.txt"},
    // S2.5.1v2: `is` against `type(x)` tests the kind; `type((1, 2))` crashed.
    {"test/lambda/type_of_kind_is.ls", "test/lambda/type_of_kind_is.txt"},
    // S12.3.2 (LR07-19): a method's named arguments bind by name, as a direct
    // call's do; both tiers had bound them by position.
    {"test/lambda/object_method_named_args.ls", "test/lambda/object_method_named_args.txt"},
    // S7.4.4 (LR10-10): error(msg, source), the .source/.file/.line/.column
    // members, and an error kept whole inside a map field.
    {"test/lambda/error_members.ls", "test/lambda/error_members.txt"},
    // S7.7.1 (LR10-8): a raised non-error crosses the declared return; the JIT
    // had handed it to the handler as a success value.
    {"test/lambda/raise_non_error.ls", "test/lambda/raise_non_error.txt"},
    // S7.9.3 (LR12-25): print renders an error; it had printed nothing.
    {"test/lambda/proc/print_error_value.ls", "test/lambda/proc/print_error_value.txt"},
    // S11.4.3 (LR12-25): a system function's rejected error operand is the
    // call's value; both tiers had returned it from the enclosing function.
    {"test/lambda/proc/rejected_error_value_flow.ls",
     "test/lambda/proc/rejected_error_value_flow.txt"},
    // S11.4.3 (LR12-36): the same for an operand typed `any`, in every call
    // form; the JIT had read `err |> len` as 0.
    {"test/lambda/proc/rejected_error_any_operand.ls",
     "test/lambda/proc/rejected_error_any_operand.txt"},
    // TE-17 I3 (LR12-24): a defect-capable call's result is `T | error`; the
    // JIT had read the error's bits as a number in lanes, slots and stores.
    {"test/lambda/proc/defect_value_flow.ls", "test/lambda/proc/defect_value_flow.txt"},
    // S11.4.1v3 (LR03-13): a call through a declared function-type contract
    // checks its result; the JIT had read a string as 0.
    {"test/lambda/contract_return_check.ls", "test/lambda/contract_return_check.txt"},
    // D3.4.3 / D3.4.4: maps grow through the runtime tree from symbol
    // keys and from external parents (literal, parsed, contract, nominal,
    // retyped, element types); the parsed copy also pins LR12-39
    {"test/lambda/proc/map_symbol_key_tree.ls", "test/lambda/proc/map_symbol_key_tree.txt"},
    {"test/lambda/proc/map_external_parent.ls", "test/lambda/proc/map_external_parent.txt"},
    // a type definition read in a function, and a call returning a type value,
    // give that type; the JIT gave a `pub type` a module slot and unboxed a
    // type-valued call as the value its type names (`0` for `int`)
    {"test/lambda/import_type_values.ls", "test/lambda/import_type_values.txt"},
    // a `raise` in one match arm ends only that arm; the JIT leaked its exit
    // to an enclosing `if`, whose join then read the match value as null
    {"test/lambda/match_raise_arm_join.ls", "test/lambda/match_raise_arm_join.txt"},
    // tail position passes only through forms whose value is one child's
    // value; the JIT let it leak into constructors and operators around a
    // self-call, which then returned the callee's value without the wrapper
    {"test/lambda/tail_position_constructors.ls", "test/lambda/tail_position_constructors.txt"},
    {"test/lambda/any_lane_range_sized_store.ls", "test/lambda/any_lane_range_sized_store.txt"},
    // a self call inside a for comprehension is not a tail call: in a function
    // with a real tail call elsewhere, the JIT's TCO turned it into a jump back
    // to the start and returned one item's value instead of the comprehension
    {"test/lambda/tail_call_in_comprehension.ls", "test/lambda/tail_call_in_comprehension.txt"},
    // closures snapshot captures (D7.2.3): T0 read a module-level comprehension
    // variable's module slot (LR01-19), and set a let-list's function literal
    // apart as a declaration (LR01-20)
    {"test/lambda/closure_capture_comprehension.ls", "test/lambda/closure_capture_comprehension.txt"},
    // ruled ledger defects must agree on interp, JIT and AUTO.
    {"test/lambda/ledger_named_error_ack.ls", "test/lambda/ledger_named_error_ack.txt"},
    {"test/lambda/ledger_literal_contracts.ls", "test/lambda/ledger_literal_contracts.txt"},
    {"test/lambda/ledger_arrow_values.ls", "test/lambda/ledger_arrow_values.txt"},
    {"test/lambda/ledger_literal_type_syntax.ls", "test/lambda/ledger_literal_type_syntax.txt"},
    {"test/lambda/proc/ledger_lane_widening.ls", "test/lambda/proc/ledger_lane_widening.txt"},
    {"test/lambda/proc/ledger_cow_value_boundaries.ls", "test/lambda/proc/ledger_cow_value_boundaries.txt"},
    {"test/lambda/proc/ledger_tail_place_borrow.ls", "test/lambda/proc/ledger_tail_place_borrow.txt"},
    {"test/lambda/proc/ledger_place_insertion.ls", "test/lambda/proc/ledger_place_insertion.txt"},
    {"test/lambda/proc/ledger_parsed_element_index.ls", "test/lambda/proc/ledger_parsed_element_index.txt"},
    // S1.6/S7.7.2-S7.7.6/D8.3.2: keep these ledger fixes on every tier.
    {"test/lambda/ledger_long_names.ls", "test/lambda/ledger_long_names.txt"},
    {"test/lambda/ledger_call_carriers.ls", "test/lambda/ledger_call_carriers.txt"},
    {"test/lambda/ledger_parameter_result_site.ls", "test/lambda/ledger_parameter_result_site.txt"},
    {"test/lambda/proc/ledger_containment.ls", "test/lambda/proc/ledger_containment.txt"},
    {"test/lambda/proc/ledger_matrix_rows.ls", "test/lambda/proc/ledger_matrix_rows.txt"},
    // S7.1.3v3/S7.6.7v5: retain store failures and procedure-handler values.
    {"test/lambda/proc/ledger_index_write_error.ls", "test/lambda/proc/ledger_index_write_error.txt"},
    {"test/lambda/proc/handler_results.ls", "test/lambda/proc/handler_results.txt"},

};

TEST(LambdaTierParityTests, UnannotatedIndexWriteStopsMain) {
    const char* tiers[] = {"interp", "jit", "auto"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        const ShellEnvEntry env[] = {{"LAMBDA_EXEC_BACKEND", tier}, {NULL, NULL}};
        const char* args[] = {LAMBDA_EXE, "run", "--no-log",
            "test/lambda/negative/runtime/index_write_out_of_bounds.ls", NULL};
        ShellOptions options = {};
        options.env = env;
        options.timeout_ms = 30000;
        ShellResult result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
        EXPECT_FALSE(result.timed_out);
        EXPECT_EQ(result.exit_code, 1);
        EXPECT_STREQ(result.stdout_buf ? result.stdout_buf : "", "");
        EXPECT_NE(strstr(result.stderr_buf ? result.stderr_buf : "", "error[E302]"), nullptr)
            << (result.stderr_buf ? result.stderr_buf : "");
        shell_result_free(&result);
    }
}

// explicit exclusions used to pass this test by silently executing MIR
TEST(LambdaTierParityTests, Tune27FixturesHonorTierSupport) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    const size_t count = sizeof(kTune27TierParity) / sizeof(kTune27TierParity[0]);
    const char* scripts[count];
    const char* expected[count];
    // procedural fixtures may write the same paths on each tier; keep tiers sequential.
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        size_t selected = 0;
        for (size_t f = 0; f < count; f++) {
            if (t == 0 && kTune27TierParity[f].interp_unsupported) {
                expect_interp_rejection(LAMBDA_EXE, kTune27TierParity[f].script,
                    kTune27TierParity[f].interp_unsupported);
            } else {
                scripts[selected] = kTune27TierParity[f].script;
                expected[selected++] = kTune27TierParity[f].expected;
            }
        }
        test_lambda_batch_against_files(scripts, expected, selected, true, tiers[t]);
    }
}

// Sets an environment variable for the child scripts of one test and restores
// the previous value when the test leaves scope, even through an assertion.
class ScopedTestEnv {
    const char* name_;
    char* saved_;

public:
    ScopedTestEnv(const char* name, const char* value) : name_(name) {
        const char* previous = shell_getenv(name);
        saved_ = previous ? strdup(previous) : NULL;
        shell_setenv(name, value);
    }
    ~ScopedTestEnv() {
        if (saved_) shell_setenv(name_, saved_);
        else shell_unsetenv(name_);
        free(saved_);
    }
    ScopedTestEnv(const ScopedTestEnv&) = delete;
    ScopedTestEnv& operator=(const ScopedTestEnv&) = delete;
};

TEST(LambdaTierParityTests, PromotedCallsPreserveArguments) {
    ScopedTestEnv function_threshold("LAMBDA_FUNC_JIT_THRESHOLD", "2");
    ScopedTestEnv synchronous("LAMBDA_SATELLITE_SYNC", "1");
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/interp_promoted_optional_args.ls",
            "test/lambda/interp_promoted_optional_args.txt", false, tier);
        test_lambda_script_against_file("test/lambda/proc/interp_promoted_mutated_arguments.ls",
            "test/lambda/proc/interp_promoted_mutated_arguments.txt", true, tier);
    }
}

TEST(LambdaCompilerSelectionTests, MvpLanePreservesExplicitInterpreterAndAuto) {
    ScopedTestEnv compiler("LAMBDA_TEST_MIR_COMPILER", "mvp");
    ScopedTestEnv inherited_compiler("LAMBDA_MIR_COMPILER", "mvp");
    const char* tiers[] = {nullptr, "jit", "interp", "auto"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier ? tier : "ordinary script");
        LambdaTestCompilerEnv environment(tier);
        ASSERT_TRUE(environment.valid);
        EXPECT_STREQ(environment.entries[0].value, tier ? tier : "jit");
        EXPECT_STREQ(environment.entries[1].value, "mvp");
        test_lambda_script_against_file("test/benchmark/r7rs/fib2.ls",
            "test/benchmark/r7rs/fib2.txt", true, tier);
    }
}

TEST(LambdaTierParityTests, FunctionLocalStateSurvivesCollectionAndPromotion) {
    ScopedTestEnv forced_gc("LAMBDA_GC_FORCE_EVERY", "1");
    ScopedTestEnv poison("LAMBDA_GC_POISON_FREED", "1");
    ScopedTestEnv function_threshold("LAMBDA_FUNC_JIT_THRESHOLD", "1");
    ScopedTestEnv loop_threshold("LAMBDA_LOOP_JIT_THRESHOLD", "2");
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/fn_local_roots.ls",
            "test/lambda/fn_local_roots.txt", false, tier);
        test_lambda_script_against_file("test/lambda/fn_local_capture_modes.ls",
            "test/lambda/fn_local_capture_modes.txt", false, tier);
        test_lambda_script_against_file("test/lambda/fn_local_capture_flow.ls",
            "test/lambda/fn_local_capture_flow.txt", false, tier);
        test_lambda_script_against_file("test/lambda/fn_local_decomposition.ls",
            "test/lambda/fn_local_decomposition.txt", false, tier);
        test_lambda_script_against_file("test/lambda/fn_local_decomposition_capture.ls",
            "test/lambda/fn_local_decomposition_capture.txt", false, tier);
        test_lambda_script_against_file("test/lambda/proc/fn_local_decomposition_snapshot.ls",
            "test/lambda/proc/fn_local_decomposition_snapshot.txt", true, tier);
        test_lambda_script_against_file("test/lambda/fn_local_capture_roots.ls",
            "test/lambda/fn_local_capture_roots.txt", false, tier);
        test_lambda_script_against_file("test/lambda/fn_local_capture_iterations.ls",
            "test/lambda/fn_local_capture_iterations.txt", false, tier);
    }
}

TEST(LambdaTierParityTests, FunctionLoopsHandOffWithoutLosingCollectedValues) {
    ScopedTestEnv loop_threshold("LAMBDA_LOOP_JIT_THRESHOLD", "2");
    ScopedTestEnv function_threshold("LAMBDA_FUNC_JIT_THRESHOLD", "1000000");
    ScopedTestEnv synchronous("LAMBDA_SATELLITE_SYNC", "1");
    ScopedTestEnv forced_gc("LAMBDA_GC_FORCE_EVERY", "1");
    ScopedTestEnv poison("LAMBDA_GC_POISON_FREED", "1");
    test_lambda_script_against_file("test/lambda/fn_local_loop_handoff.ls",
        "test/lambda/fn_local_loop_handoff.txt", false, "auto");
}

TEST(LambdaTierParityTests, LoopInputGuardsPreserveRebindingAndSnapshots) {
    ScopedTestEnv loop_threshold("LAMBDA_LOOP_JIT_THRESHOLD", "1");
    ScopedTestEnv function_threshold("LAMBDA_FUNC_JIT_THRESHOLD", "1000000");
    ScopedTestEnv synchronous("LAMBDA_SATELLITE_SYNC", "1");
    ScopedTestEnv forced_gc("LAMBDA_GC_FORCE_EVERY", "1");
    ScopedTestEnv poison("LAMBDA_GC_POISON_FREED", "1");
    for (const char* tier : {"interp", "auto", "jit"}) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/proc/interp_loop_input_guards.ls",
            "test/lambda/proc/interp_loop_input_guards.txt", true, tier);
    }
}

TEST(LambdaTierParityTests, DynamicCallScalarsSurviveMovingArgumentStorage) {
    ScopedTestEnv forced_gc("LAMBDA_GC_FORCE_EVERY", "37");
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/dynamic_call_scalar_ownership.ls",
            "test/lambda/dynamic_call_scalar_ownership.txt", false, tier);
    }
}

TEST(LambdaTierParityTests, ObjectMethodCallsRespectEffectBounds) {
    ScopedTestEnv forced_gc("LAMBDA_GC_FORCE_EVERY", "1");
    ScopedTestEnv poison("LAMBDA_GC_POISON_FREED", "1");
    for (const char* tier : {"interp", "auto", "jit"}) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/effect_method_bounds.ls",
            "test/lambda/effect_method_bounds.txt", false, tier);
    }
}

TEST(LambdaTierParityTests, FloatAssignmentsKeepTheirNativeDescriptor) {
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/proc/float_assignment_descriptor.ls",
            "test/lambda/proc/float_assignment_descriptor.txt", true, tier);
    }
}

TEST(LambdaTierParityTests, NumericRecurrenceProofsTerminateAcrossCarrierInference) {
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        test_lambda_script_against_file("test/lambda/proc/numeric_join_reentry.ls",
            "test/lambda/proc/numeric_join_reentry.txt", true, tier);
    }
}

// LR01-16: the auto tier hands a function to its satellite whenever a worker
// finishes, so a defect in how satellites are published appears only for some
// timings. LAMBDA_SATELLITE_SYNC pins each hand-off to the promoting call, and
// the two thresholds move that call. Both fixtures read properties through
// several satellites whose key suffixes are placed at publication (D8.3.5).
TEST(LambdaTierParityTests, SatellitePublicationKeepsPropertyKeys) {
    static const TierParityFixture fixtures[] = {
        {"test/lambda/satellite_property_keys.ls", "test/lambda/satellite_property_keys.txt"},
        {"test/lambda/gc_shape_any_lane.ls", "test/lambda/gc_shape_any_lane.txt"},
    };
    static const char* const thresholds[] = {"1", "5"};
    ScopedTestEnv sync("LAMBDA_SATELLITE_SYNC", "1");
    for (const char* threshold : thresholds) {
        ScopedTestEnv jit_threshold("LAMBDA_FUNC_JIT_THRESHOLD", threshold);
        for (const TierParityFixture& fixture : fixtures) {
            char trace[256];
            snprintf(trace, sizeof(trace), "%s at threshold %s", fixture.script, threshold);
            SCOPED_TRACE(trace);
            test_lambda_script_against_file(fixture.script, fixture.expected, false, "auto");
        }
    }
}

// D8.3.4: a published satellite lowers copied definitions, but recursive
// calls resolve the source definition. Force publication at two call counts so
// both functional and procedural self calls retain their tail-call identity.
TEST(LambdaTierParityTests, SatellitePublicationKeepsTailCallIdentity) {
    static const char* const thresholds[] = {"1", "5"};
    ScopedTestEnv sync("LAMBDA_SATELLITE_SYNC", "1");
    for (const char* threshold : thresholds) {
        ScopedTestEnv jit_threshold("LAMBDA_FUNC_JIT_THRESHOLD", threshold);
        SCOPED_TRACE(threshold);
        test_lambda_script_against_file("test/lambda/tail_call.ls",
            "test/lambda/tail_call.txt", false, "auto");
        test_lambda_script_against_file("test/lambda/proc/tail_call_proc.ls",
            "test/lambda/proc/tail_call_proc.txt", true, "auto");
    }
}

// D8.3.2: a `for` statement hands its activation to compiled code at a head
// test and the continuation resumes the walk on T0's snapshot. Low loop
// thresholds force every shape in the fixture to hand off mid-walk, and
// synchronous publication makes the handoff point deterministic.
TEST(LambdaTierParityTests, ForStatementLoopHandoffResumesWalk) {
    static const char* const thresholds[] = {"2", "5"};
    ScopedTestEnv sync("LAMBDA_SATELLITE_SYNC", "1");
    for (const char* threshold : thresholds) {
        ScopedTestEnv loop_threshold("LAMBDA_LOOP_JIT_THRESHOLD", threshold);
        SCOPED_TRACE(threshold);
        test_lambda_script_against_file("test/lambda/proc/for_loop_handoff.ls",
            "test/lambda/proc/for_loop_handoff.txt", true, "auto");
    }
}

// D8.3.2/S7.6.3v3: a module callee uses boxed dispatch in a satellite.
TEST(LambdaTierParityTests, PropagatedLoopCallsKeepBoxedResults) {
    static const char* const thresholds[] = {"1", "5"};
    ScopedTestEnv sync("LAMBDA_SATELLITE_SYNC", "1");
    ScopedTestEnv functions("LAMBDA_FUNC_JIT_THRESHOLD", "1000000");
    ScopedTestEnv collect("LAMBDA_GC_FORCE_EVERY", "1");
    ScopedTestEnv poison("LAMBDA_GC_POISON_FREED", "1");
    for (const char* threshold : thresholds) {
        ScopedTestEnv loops("LAMBDA_LOOP_JIT_THRESHOLD", threshold);
        SCOPED_TRACE(threshold);
        test_lambda_script_against_file("test/lambda/proc/admission_loop_call_outcomes.ls",
            "test/lambda/proc/admission_loop_call_outcomes.txt", true, "auto");
    }
}

// LR07-46 (D6.3.3): a map filter loop re-stored its frame top beneath the key
// list's RootFrame on the JIT only (a crash, or lost string members), while the
// auto tier ran it in T0 and printed the golden.
TEST(LambdaRootPublicationTests, MapKeyLoopAgreesOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/root_publication_map_keys.ls",
            "test/mir/lambda/root_publication_map_keys.txt", true, tiers[t]);
    }
}

// Tune31 T31-1: a nested counter initialized from the compact outer counter
// must retain its native arithmetic in every execution tier (S4.1.1-S4.1.5).
TEST(LambdaTune31Tests, NestedCounterAgreesOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/tune31_nested_counter.ls",
            "test/mir/lambda/tune31_nested_counter.txt", true, tiers[t]);
    }
}

TEST(LambdaTune31Tests, RecursiveArrayWitnessAgreesOnEveryTier) {
    // derived keys use the checked setter through recursive var forwarding
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/tune31_recursive_array_witness.ls",
            "test/mir/lambda/tune31_recursive_array_witness.txt", true, tiers[t]);
    }
}

// Tune31 Phase II F / D4.3.3: the raw witness is an implementation fact,
// so the inferred parameter's output and snapshot semantics must agree across
// interpreter, direct JIT, and automatic tier selection.
TEST(LambdaTune31Tests, InferredFloatStoreAgreesOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/tune31_inferred_float_store.ls",
            "test/mir/lambda/tune31_inferred_float_store.txt", true, tiers[t]);
    }
}

TEST(LambdaTune31Tests, InferredVarFloatStoreAgreesOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/tune31_inferred_var_float_store.ls",
            "test/mir/lambda/tune31_inferred_var_float_store.txt", true, tiers[t]);
    }
}

// Tune31 Phase II F / S7.1.3v2: the inferred fast arm must never bypass a
// null widening or an out-of-range error path.
TEST(LambdaTune31Tests, InferredFloatStoreFallbacksAgreeOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file(
            "test/mir/lambda/tune31_inferred_float_store_fallback.ls",
            "test/mir/lambda/tune31_inferred_float_store_fallback.txt", true, tiers[t]);
    }
}

TEST(LambdaTune31Tests, AppendBuilderReturnAgreesOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/tune31_append_builder_return.ls",
            "test/mir/lambda/tune31_append_builder_return.txt", true, tiers[t]);
    }
}

TEST(LambdaTune31Tests, NestedBuilderReturnAgreesOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/tune31_nested_builder_return.ls",
            "test/mir/lambda/tune31_nested_builder_return.txt", true, tiers[t]);
    }
}

TEST(LambdaTune31Tests, BoolNullEqualityAgreesOnEveryTier) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file("test/mir/lambda/tune31_bool_null_equality.ls",
            "test/mir/lambda/tune31_bool_null_equality.txt", true, tiers[t]);
    }
}

TEST(LambdaTune31Tests, BoolNullEqualityWriteKeepsGenericPath) {
    static const char* const tiers[] = {"interp", "jit", "auto"};
    for (size_t t = 0; t < 3; t++) {
        SCOPED_TRACE(tiers[t]);
        test_lambda_script_against_file(
            "test/mir/lambda/tune31_bool_null_equality_reassign.ls",
            "test/mir/lambda/tune31_bool_null_equality_reassign.txt", true, tiers[t]);
    }
}

TEST(LambdaTypedPathTests, ReusesFullArrayContractsAcrossCalls) {
    test_lambda_script_against_file("test/mir/lambda/typed_array_reuse.ls",
        "test/mir/lambda/typed_array_reuse.txt", true);
}

TEST(LambdaTypedPathTests, CertifiesMatchingPrimitiveArrayNumCarriers) {
    test_lambda_script_against_file("test/mir/lambda/tune26_primitive_admission.ls",
        "test/mir/lambda/tune26_primitive_admission.txt", true);
}

TEST(LambdaTypedPathTests, ReusesDeclaredBoolArrayProofAcrossDenseLoop) {
    test_lambda_script_against_file("test/mir/lambda/tune26_dense_declared_bool.ls",
        "test/mir/lambda/tune26_dense_declared_bool.txt", true);
}

TEST(LambdaTypedPathTests, PacksNullableFloatLiteralsAndPreservesNullMembers) {
    test_lambda_script_against_file("test/mir/lambda/tune27_float_literal_nullable.ls",
        "test/mir/lambda/tune27_float_literal_nullable.txt", true);
}

TEST(LambdaTypedPathTests, PrunesDeadLayoutReloadsWithoutStaleArrayReads) {
    test_lambda_script_against_file("test/mir/lambda/tune27_layout_reload_liveness.ls",
        "test/mir/lambda/tune27_layout_reload_liveness.txt", true);
}

TEST(LambdaTypedPathTests, StoresThroughModuleConstantSubscriptsInPlace) {
    test_lambda_script_against_file("test/mir/lambda/tune27_module_const_index_store.ls",
        "test/mir/lambda/tune27_module_const_index_store.txt", true);
}

TEST(LambdaTypedPathTests, ReusesFiniteProofAcrossPositiveSubtractionLoop) {
    test_lambda_script_against_file("test/mir/lambda/tune26_finite_sub_loop.ls",
        "test/mir/lambda/tune26_finite_sub_loop.txt", true);
}

TEST(LambdaTypedPathTests, ReusesFiniteProofAcrossDescendingSumLoop) {
    test_lambda_script_against_file("test/mir/lambda/tune26_descending_sum.ls",
        "test/mir/lambda/tune26_descending_sum.txt", true);
}

TEST(LambdaTypedPathTests, PreservesIntegerParityAcrossFiniteAndSentinelLanes) {
    test_lambda_script_against_file("test/mir/lambda/tune26_parity_compare.ls",
        "test/mir/lambda/tune26_parity_compare.txt", true);
}

TEST(LambdaTypedPathTests, PreservesLiteralOrderedComparisonSentinelSemantics) {
    test_lambda_script_against_file("test/mir/lambda/tune26_literal_ordered_compare.ls",
        "test/mir/lambda/tune26_literal_ordered_compare.txt", true);
}

TEST(LambdaTypedPathTests, PreservesDynamicOrderedComparisonSentinelSemantics) {
    test_lambda_script_against_file("test/mir/lambda/tune26_dynamic_ordered_compare.ls",
        "test/mir/lambda/tune26_dynamic_ordered_compare.txt", true);
}

TEST(LambdaTypedPathTests, PreservesDynamicEqualityComparisonSentinelSemantics) {
    test_lambda_script_against_file("test/mir/lambda/tune26_dynamic_equality_compare.ls",
        "test/mir/lambda/tune26_dynamic_equality_compare.txt", true);
}

TEST(LambdaTypedPathTests, ReusesReadonlyArrayProofBesideVarDestination) {
    test_lambda_script_against_file("test/mir/lambda/tune26_var_readonly_peer.ls",
        "test/mir/lambda/tune26_var_readonly_peer.txt", true);
}

TEST(LambdaTypedPathTests, ReusesFiniteProofAcrossBoundedInduction) {
    test_lambda_script_against_file("test/mir/lambda/tune26_bounded_induction.ls",
        "test/mir/lambda/tune26_bounded_induction.txt", true);
}

TEST(LambdaTypedPathTests, PreservesSnapshotsAcrossSameOwnerStoreLoop) {
    test_lambda_script_against_file("test/mir/lambda/tune26_same_owner_store.ls",
        "test/mir/lambda/tune26_same_owner_store.txt", true);
}

TEST(LambdaTypedPathTests, ReusesUniqueVarParameterProofAcrossStoreLoop) {
    test_lambda_script_against_file("test/mir/lambda/tune26_var_param_unique.ls",
        "test/mir/lambda/tune26_var_param_unique.txt", true);
}

TEST(LambdaTypedPathTests, ReusesVarFloatProofAcrossComputedStoreLoop) {
    test_lambda_script_against_file("test/mir/lambda/tune26_var_float_store.ls",
        "test/mir/lambda/tune26_var_float_store.txt", true);
}

TEST(LambdaTypedPathTests, PreservesPlainParameterSnapshotsAcrossComputedStoreLoop) {
    test_lambda_script_against_file("test/mir/lambda/tune26_plain_param_snapshot_loop.ls",
        "test/mir/lambda/tune26_plain_param_snapshot_loop.txt", true);
}

TEST(LambdaTypedPathTests, LazilySnapshotsPlainBoolArrayParameter) {
    test_lambda_script_against_file("test/mir/lambda/tune26_plain_bool_param_lazy_snapshot.ls",
        "test/mir/lambda/tune26_plain_bool_param_lazy_snapshot.txt", true);
}

TEST(LambdaTypedPathTests, ReusesExclusiveTypedVarReborrow) {
    test_lambda_script_against_file("test/mir/lambda/tune26_typed_reborrow.ls",
        "test/mir/lambda/tune26_typed_reborrow.txt", true);
}

TEST(LambdaTune31Tests, VarPathBorrowKeepsSnapshotIsolated) {
    test_lambda_script_against_file("test/mir/lambda/tune31_var_path_borrow.ls",
        "test/mir/lambda/tune31_var_path_borrow.txt", true);
}

TEST(LambdaTune31Tests, VarPathBorrowPreparesAfterBodySideShare) {
    test_lambda_script_against_file("test/mir/lambda/tune31_var_path_reborrow_shared.ls",
        "test/mir/lambda/tune31_var_path_reborrow_shared.txt", true);
}

TEST(LambdaTypedPathTests, PublishesNestedTypedVarArrayDetach) {
    test_lambda_script_against_file("test/mir/lambda/tune26_typed_var_home_chain.ls",
        "test/mir/lambda/tune26_typed_var_home_chain.txt", true);
}

TEST(LambdaTypedPathTests, PreservesCowStateAcrossLoopBackedge) {
    test_lambda_script_against_file("test/mir/lambda/tune26_loop_cow_backedge.ls",
        "test/mir/lambda/tune26_loop_cow_backedge.txt", true);
}

TEST(LambdaTypedPathTests, StoresNullableFloatLaneThroughColdTypedFallback) {
    test_lambda_script_against_file("test/mir/lambda/tune26_nullable_float_store.ls",
        "test/mir/lambda/tune26_nullable_float_store.txt", true);
}

TEST(LambdaTypedPathTests, ReifiesFreshNumericFillAtTypedDeclaration) {
    test_lambda_script_against_file("test/mir/lambda/tune26_fill_contract_reify.ls",
        "test/mir/lambda/tune26_fill_contract_reify.txt", true);
}

// Helper to test that a script reports type errors but doesn't crash
// Note: Lambda currently exits with code 0 even on type errors (errors are reported to stderr)
void test_lambda_script_expects_error(const char* script_path) {
    const char* args[] = {LAMBDA_EXE, "--no-log", script_path, NULL};
    ShellOptions options = {0};
    options.merge_stderr = true;
    // Negative script paths are argv data and must not pass through shell parsing.
    ShellResult shell_result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    std::string output;
    if (shell_result.stdout_buf) {
        output.assign(shell_result.stdout_buf, shell_result.stdout_len);
    }
    shell_result_free(&shell_result);

    // Should contain error messages (type_error, [ERR!], or error[E...])
    bool has_error_msg = output.find("type_error") != std::string::npos ||
                         output.find("[ERR!]") != std::string::npos ||
                         output.find("error[E") != std::string::npos;
    EXPECT_TRUE(has_error_msg) << "Expected error messages in output for: " << script_path
                               << "\nOutput was: " << output;

    // Should NOT contain crash indicators
    EXPECT_EQ(output.find("Segmentation fault"), std::string::npos)
        << "Transpiler crashed on: " << script_path;
    EXPECT_EQ(output.find("SIGABRT"), std::string::npos)
        << "Transpiler aborted on: " << script_path;
}

TEST(LambdaNegativeTests, test_func_param_type_errors) {
    test_lambda_script_expects_error("test/lambda/negative/func_param_negative.ls");
}

TEST(LambdaNegativeTests, test_bare_vector_comparison_error) {
    test_lambda_script_expects_error("test/lambda/negative/semantic/bare_vector_comparison.ls");
}

TEST(LambdaNegativeTests, test_lambda_namespace_root_reserved) {
    test_lambda_script_expects_error("test/lambda/negative/semantic/lambda_namespace_root.ls");
}

TEST(LambdaNegativeTests, test_condition_lint_masks) {
    const char* script_path = "test/lambda/negative/semantic/condition_lint_masks.ls";
    const char* args[] = {LAMBDA_EXE, script_path, NULL};
    ShellOptions options = {0};
    options.merge_stderr = true;
    ShellResult shell_result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    char output[65536];
    size_t output_len = shell_result.stdout_len;
    if (output_len >= sizeof(output)) output_len = sizeof(output) - 1;
    if (shell_result.stdout_buf && output_len > 0) {
        memcpy(output, shell_result.stdout_buf, output_len);
    }
    output[output_len] = '\0';
    int exit_code = shell_result.exit_code;
    shell_result_free(&shell_result);

    EXPECT_EQ(exit_code, 0) << "Lint probe should not fail:\n" << output;
    EXPECT_TRUE(strstr(output, "lambda_condition_lint") != nullptr)
        << "Expected condition lint warning:\n" << output;
    EXPECT_TRUE(strstr(output, "elementwise comparison used as if condition") != nullptr)
        << "Expected direct mask-condition warning:\n" << output;
    EXPECT_TRUE(strstr(output, "if condition has container type") != nullptr)
        << "Expected container-condition warning:\n" << output;
    EXPECT_TRUE(strstr(output, "elementwise comparison used as where condition") != nullptr)
        << "Expected where mask-condition warning:\n" << output;
    EXPECT_TRUE(strstr(output, "elementwise comparison used as while condition") != nullptr)
        << "Expected while mask-condition warning:\n" << output;
    EXPECT_TRUE(strstr(output, "mask branchcontainer branch") != nullptr)
        << "Expected script output to still be produced:\n" << output;
}

void test_lambda_proc_script_expects_error(const char* script_path) {
    const char* args[] = {LAMBDA_EXE, "--no-log", "run", script_path, NULL};
    ShellOptions options = {0};
    options.merge_stderr = true;
    ShellResult shell_result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    char output[8192];
    size_t output_len = shell_result.stdout_len;
    if (output_len >= sizeof(output)) output_len = sizeof(output) - 1;
    if (shell_result.stdout_buf && output_len > 0) {
        memcpy(output, shell_result.stdout_buf, output_len);
    }
    output[output_len] = '\0';
    int exit_code = shell_result.exit_code;
    shell_result_free(&shell_result);
    EXPECT_NE(exit_code, 0) << "Expected failure for: " << script_path
                                         << "\nOutput was: " << output;

    bool has_error_msg = strstr(output, "Error:") != nullptr ||
                         strstr(output, "[ERR!]") != nullptr ||
                         strstr(output, "error[E") != nullptr;
    EXPECT_TRUE(has_error_msg) << "Expected error messages in output for: " << script_path
                               << "\nOutput was: " << output;

    EXPECT_EQ(strstr(output, "Segmentation fault"), nullptr)
        << "Runtime crashed on: " << script_path;
    EXPECT_EQ(strstr(output, "SIGABRT"), nullptr)
        << "Runtime aborted on: " << script_path;
}

TEST(LambdaAdmissionTests, DeferredArrayRejectionContinues) {
    const char* tiers[] = {"interp", "jit", "auto"};
    for (const char* tier : tiers) {
        test_lambda_script_against_file("test/lambda/proc/deferred_array_rejection.ls",
            "test/lambda/proc/deferred_array_rejection.txt", true, tier);
    }
}

TEST(LambdaNegativeTests, test_type_enforcement_typed_map_write) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_map_write.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_typed_array_write) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_array_write.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_nested_array_write) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_nested_array_write.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_ndim_array_write) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_ndim_array_write.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_mask_array_write) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_mask_array_write.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_dynamic_arity) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_dynamic_arity.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_dynamic_declaration) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_dynamic_declaration.ls");
}

TEST(LambdaNegativeTests, nullable_array_rejects_null_without_widening) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/nullable_array_reject_null.ls");
}

TEST(LambdaNegativeTests, nullable_pointer_array_rejects_null_without_widening) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/nullable_pointer_array_reject_null.ls");
}

TEST(LambdaNegativeTests, nullable_map_rejects_non_lane_value) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/nullable_map_reject_wrong_type.ls");
}

TEST(LambdaAdmissionTests, DeferredAbsentReadRejectionContinues) {
    const char* tiers[] = {"interp", "jit", "auto"};
    for (const char* tier : tiers) {
        test_lambda_script_against_file("test/lambda/proc/deferred_absent_rejection.ls",
            "test/lambda/proc/deferred_absent_rejection.txt", true, tier);
    }
}

TEST(LambdaNegativeTests, test_type_enforcement_dynamic_map) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_dynamic_map.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_dynamic_parameter) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_dynamic_parameter.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_static_float_to_int_parameter) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforce_static_float_to_int_parameter.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_dynamic_return) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforcement_dynamic_return.ls");
}

TEST(LambdaNegativeTests, test_type_enforcement_input_schema) {
    test_lambda_proc_script_expects_error("test/lambda/negative/runtime/type_enforce_input_schema.ls");
}

TEST(LambdaBinaryTests, output_writes_decoded_bytes) {
    const char* script_path = "test/lambda/proc/proc_binary_output.ls";
    const char* args[] = {LAMBDA_EXE, "--no-log", "run", script_path, NULL};
    ShellOptions options = {0};
    options.merge_stderr = true;
    ShellResult shell_result = lambda_test_shell_exec(LAMBDA_EXE, args, &options);
    ASSERT_EQ(shell_result.exit_code, 0);
    shell_result_free(&shell_result);

    FILE* file = fopen("./temp/binary_output.bin", "rb");
    ASSERT_NE(file, nullptr);
    unsigned char bytes[5] = {0};
    size_t count = fread(bytes, 1, sizeof(bytes), file);
    fclose(file);
    const unsigned char expected[] = {0xDE, 0xAD, 0xBE, 0xEF};
    ASSERT_EQ(count, sizeof(expected));
    EXPECT_EQ(memcmp(bytes, expected, sizeof(expected)), 0);
}

static void patch_lambda_gtest_json_case_times() {
    std::string output = ::testing::GTEST_FLAG(output);
    const char* json_prefix = "json:";
    if (output.compare(0, strlen(json_prefix), json_prefix) != 0) return;

    std::string json_path = output.substr(strlen(json_prefix));
    if (json_path.empty()) return;

    FILE* file = fopen(json_path.c_str(), "rb");
    if (!file) return;
    fseek(file, 0, SEEK_END);
    long file_size = ftell(file);
    fseek(file, 0, SEEK_SET);
    if (file_size <= 0) {
        fclose(file);
        return;
    }

    std::string json;
    json.resize((size_t)file_size);
    size_t read_size = fread(&json[0], 1, (size_t)file_size, file);
    fclose(file);
    if (read_size != (size_t)file_size) return;

    const char* elapsed_key = "\"lambda_script_elapsed_us\": \"";
    const char* time_key = "\"time\": \"";
    size_t pos = 0;
    bool changed = false;
    while ((pos = json.find(elapsed_key, pos)) != std::string::npos) {
        size_t value_start = pos + strlen(elapsed_key);
        size_t value_end = json.find('"', value_start);
        if (value_end == std::string::npos) break;

        long long elapsed_us = atoll(json.c_str() + value_start);
        size_t next_pos = value_end;
        if (elapsed_us > 0) {
            size_t time_pos = json.rfind(time_key, pos);
            if (time_pos != std::string::npos) {
                size_t time_value_start = time_pos + strlen(time_key);
                size_t time_value_end = json.find('"', time_value_start);
                if (time_value_end != std::string::npos && time_value_end < pos) {
                    char time_buf[64];
                    snprintf(time_buf, sizeof(time_buf), "%.3fs", (double)elapsed_us / 1000000.0);
                    size_t old_len = time_value_end - time_value_start;
                    json.replace(time_value_start, old_len, time_buf);
                    long diff = (long)strlen(time_buf) - (long)old_len;
                    next_pos = (size_t)((long)next_pos + diff);
                    changed = true;
                }
            }
        }
        pos = next_pos;
    }

    if (!changed) return;
    file = fopen(json_path.c_str(), "wb");
    if (!file) return;
    fwrite(json.c_str(), 1, json.size(), file);
    fclose(file);
}

//==============================================================================
// Main - discovers tests before running
//==============================================================================

int main(int argc, char **argv) {
    // Discover all lambda script tests before initializing Google Test
    g_lambda_tests = discover_all_tests();

    printf("Discovered %zu lambda script tests:\n", g_lambda_tests.size());
    for (const auto& test : g_lambda_tests) {
        printf("  - %s\n", test.test_name.c_str());
    }
    printf("\n");

    ::testing::InitGoogleTest(&argc, argv);

    // In batch mode (no filter), disable logging for speed.
    // In filtered mode, keep logging enabled for debugging.
    std::string gtest_filter = ::testing::GTEST_FLAG(filter);
    if (gtest_filter == "*") {
#ifdef _WIN32
        _putenv_s("LAMBDA_NO_LOG", "1");
#else
        setenv("LAMBDA_NO_LOG", "1", 1);
#endif
    } else {
#ifdef _WIN32
        _putenv_s("LAMBDA_NO_LOG", "");
#else
        unsetenv("LAMBDA_NO_LOG");
#endif
    }

    int result = RUN_ALL_TESTS();
    patch_lambda_gtest_json_case_times();
    return result;
}
