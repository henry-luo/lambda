//==============================================================================
// T0 AST interpreter tests (D8.3.1, vibe/impl/Lambda_Impl_Ast_Interp.md §5)
//
// Three layers:
//   1. Differential — every script in the committed P0 subset must produce
//      byte-identical output under LAMBDA_EXEC_BACKEND=interp and the default tier,
//      with zero fallbacks. The goldens are the shared oracle (SI3/D4.3.1).
//   2. Walker micro-tests — one small source per node family, compared across
//      tiers so a divergence names the construct that caused it.
//   3. Frame-plan properties — generated deep expressions must evaluate without
//      the walker ever exceeding its statically planned scratch window (R1).
//
// The interpreter is driven as a subprocess: that is the same surface the gate
// measures, and it keeps the test independent of runtime link order.
//==============================================================================

#include <gtest/gtest.h>
#include "test_lambda_tier_helpers.hpp"
#include "lib/file.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>

#ifdef _WIN32
    #include <process.h>
    #define LAMBDA_EXE "lambda.exe"
    #define popen _popen
    #define pclose _pclose
#else
    #include <unistd.h>
    #define LAMBDA_EXE "./lambda.exe"
#endif

namespace {

struct RunResult {
    std::string stdout_text;
    std::string stderr_text;
    int exit_code = 0;
};

long interp_test_process_id() {
#ifdef _WIN32
    return (long)_getpid();
#else
    return (long)getpid();
#endif
}

static unsigned long interp_gtest_run_sequence = 0;

// The project's own harness (test_lambda_helpers.hpp) trims trailing whitespace
// on both sides before comparing, and several goldens are stored without a
// final newline. Compare on the same footing or every such script fails on
// both tiers for a reason that has nothing to do with the interpreter.
std::string trim_trailing(const std::string& text) {
    size_t end = text.find_last_not_of(" \t\r\n");
    return end == std::string::npos ? std::string() : text.substr(0, end + 1);
}

std::string read_file(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return std::string();
    std::ostringstream buffer;
    buffer << in.rdbuf();
    return buffer.str();
}

// Runs a script with an explicit tier. `tier` may be null for the default path.
// `procedural` selects `lambda.exe run <script>`, which is how a `pn main()`
// script is executed at all — invoking one directly runs no main and produces
// empty output, so a run-mode defect would compare equal on both tiers.
RunResult run_script(const std::string& script, const char* tier,
                     bool procedural = false) {
    RunResult result;
    char err_path[128];
    // A fixed stderr path races with another interpreter gtest invocation and
    // can make this run read an empty or unrelated summary after pclose().
    snprintf(err_path, sizeof(err_path), "temp/interp_gtest_stderr_%ld_%lu.txt",
             interp_test_process_id(), ++interp_gtest_run_sequence);
    std::string command;
    if (tier) command += std::string("LAMBDA_EXEC_BACKEND=") + tier + " ";
    command += "LAMBDA_RSS_REPORT=1 ";
    command += LAMBDA_EXE;
    if (procedural) command += " run";
    command += " " + script + " 2>" + err_path;

    FILE* pipe = popen(command.c_str(), "r");
    if (!pipe) { result.exit_code = -1; return result; }
    char chunk[4096];
    while (fgets(chunk, sizeof(chunk), pipe)) result.stdout_text += chunk;
    int status = pclose(pipe);
#ifdef _WIN32
    result.exit_code = status;
#else
    result.exit_code = WEXITSTATUS(status);
#endif
    result.stderr_text = read_file(err_path);
    ::remove(err_path);
    return result;
}

// The run summary is printed on stderr precisely so stdout stays comparable.
long summary_field(const std::string& stderr_text, const char* key) {
    size_t at = stderr_text.rfind(key);
    if (at == std::string::npos) return -1;
    return strtol(stderr_text.c_str() + at + strlen(key), nullptr, 10);
}

// Each list line is `<script>` or `<script>\t<field>`; the subset list's field
// is the invocation mode, the exclusion list's is the reject reason.
struct ListEntry {
    std::string script;
    std::string field;
    bool procedural() const { return field == "run"; }
};

std::vector<ListEntry> read_list(const std::string& path) {
    std::vector<ListEntry> entries;
    std::ifstream in(path);
    std::string line;
    while (std::getline(in, line)) {
        if (line.empty() || line[0] == '#') continue;
        size_t tab = line.find('\t');
        if (tab == std::string::npos) entries.push_back({line, ""});
        else entries.push_back({line.substr(0, tab), line.substr(tab + 1)});
    }
    return entries;
}

void write_script(const std::string& path, const std::string& source) {
    ::system("mkdir -p temp");
    std::ofstream out(path, std::ios::binary);
    out << source;
}

// log.txt accumulates across runs, so a scratch-overflow assertion has to
// start from an empty log or it would report an earlier case's failure.
void truncate_log() { std::ofstream clear("log.txt", std::ios::trunc); }

// Compares a source snippet across both tiers and asserts the interpreter ran
// it rather than bouncing to the JIT.
void expect_tiers_agree(const std::string& name, const std::string& source) {
    std::string path = "temp/interp_case_" + name + ".ls";
    write_script(path, source);
    RunResult jit = run_script(path, "jit");
    RunResult interp = run_script(path, "interp");
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0)
        << name << ": expected the walker to execute this source, not fall back";
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text))
        << name << ": tier outputs diverge";
    EXPECT_EQ(jit.exit_code, interp.exit_code) << name << ": tier exit codes diverge";
}

// D8.3.2: suspending procedures stay on T0 task activations without promotion.
void expect_task_tiers_agree(const char* path, const char* expected) {
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        RunResult result = run_script(path, tier, true);
        EXPECT_EQ(result.exit_code, 0) << result.stderr_text;
        EXPECT_EQ(trim_trailing(result.stdout_text), trim_trailing(expected));
        if (strcmp(tier, "jit") != 0) {
            EXPECT_EQ(summary_field(result.stderr_text, "executed="), 1);
            EXPECT_EQ(summary_field(result.stderr_text, "fallback="), 0);
            EXPECT_EQ(summary_field(result.stderr_text, "excluded="), 0);
        }
    }
}

//==============================================================================
// 1. Differential over the committed subset
//==============================================================================

class InterpSubsetTest : public ::testing::TestWithParam<ListEntry> {};

TEST_P(InterpSubsetTest, MatchesGoldenWithoutFallback) {
    const ListEntry& entry = GetParam();
    const std::string& script = entry.script;
    std::string golden_path = script.substr(0, script.size() - 3) + ".txt";
    std::string golden = read_file(golden_path);
    ASSERT_FALSE(golden.empty()) << "missing golden for " << script;

    RunResult interp = run_script(script, "interp", entry.procedural());
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0)
        << script << " fell back to the JIT; it must leave the subset list";
    EXPECT_EQ(trim_trailing(golden), trim_trailing(interp.stdout_text))
        << script << " diverges from its golden";
}

std::vector<ListEntry> subset_scripts() {
    std::vector<ListEntry> scripts = read_list("test/lambda/interp_p0_subset.txt");
    if (scripts.empty()) scripts.push_back({"", ""});   // keep the suite instantiable
    return scripts;
}

INSTANTIATE_TEST_SUITE_P(P0Subset, InterpSubsetTest,
    ::testing::ValuesIn(subset_scripts()),
    [](const ::testing::TestParamInfo<ListEntry>& info) {
        std::string name = info.param.script;
        // Parameter names must remain unique once the partition includes
        // same-basename fixtures from `test/lambda/` and `test/lambda/proc/`
        // (for example `vmap.ls`). Keep the relative directory in the GTest
        // name so the full P1 subset can be instantiated without aborting.
        const std::string root = "test/lambda/";
        if (name.compare(0, root.size(), root) == 0) {
            name = name.substr(root.size());
        }
        if (name.size() > 3) name = name.substr(0, name.size() - 3);
        for (char& c : name) if (!isalnum((unsigned char)c)) c = '_';
        return name.empty() ? std::string("none") : name;
    });

//==============================================================================
// 2. Walker micro-tests, one per node family
//==============================================================================

TEST(InterpWalker, LiteralsAndArithmetic) {
    expect_tiers_agree("literals",
        "1\n2.5\ntrue\nnull\n'sym'\n\"str\"\n1 + 2 * 3\n(7 - 2) / 2\n-5\nnot true\n");
}

TEST(InterpWalker, ViewStateAndHandlerAreAdmitted) {
    // State defaults run with the model rooted; the handler is a separate
    // activation with the view's state and body bindings (S12.1.3).
    expect_tiers_agree("view_handler_state",
        "view int state count: len([1, 2, 3]) + len([4, 5]) {\n"
        "  let doubled = count * 2\n"
        "  doubled\n"
        "}\n"
        "on click() { count = count + 1 }\n"
        "apply(42)\n");
}

TEST(InterpWalker, FunctionLocalsKeepTheirSlotsInsideViewStateOverlays) {
    expect_tiers_agree("view_local_slots",
        "fn bump(count) => count + 1\n"
        "fn invoke(callback, count) => callback(count)\n"
        "view <probe> state count: 10 {\n"
        "  let callback = (count) => bump(count)\n"
        "  let snapshot = () => count\n"
        "  <result local:bump(20), callback:invoke(callback,30), state:snapshot()>\n"
        "}\n"
        "apply(<probe>)\n");
}

TEST(InterpWalker, ShortCircuitAndTruthiness) {
    expect_tiers_agree("shortcircuit",
        "let a = 1\nlet b = 0\na and b\na or b\nfalse and 1\ntrue or 0\n"
        "if (a) \"yes\" else \"no\"\nif (b) \"yes\" else \"no\"\n");
}

TEST(InterpWalker, BindingsAndClosures) {
    expect_tiers_agree("closures",
        "let base = 10\nfn add(x, y) { x + y }\nlet plus = (n) => n + base\n"
        "add(1, 2)\nplus(5)\n(let inner = 3, inner * 2)\n");
}

TEST(InterpWalker, ContainersAndAccess) {
    expect_tiers_agree("containers",
        "let nums = [1, 2, 3]\nlet words = [\"a\", \"b\"]\nlet m = {x: 1, y: \"two\"}\n"
        "nums\nwords\nm\nnums[0]\nnums[2]\nm.x\nm.y\nlen(nums)\n");
}

TEST(InterpWalker, RepeatedStaticMemberAccess) {
    // Static dotted names must retain their source meaning while linking to
    // the active NamePool only once per interpreter activation (D5.6.2).
    expect_tiers_agree("static_member_links",
        "let record = {left: 2, nested: {right: 3}}\n"
        "[for (i in 1 to 64) record.left + record.nested.right]\n");
}

TEST(InterpWalker, RepeatedCaptureRead) {
    // Frame planning links this use of `base` to its closure slot; its value
    // remains the Lambda snapshot capture required by D7.2.3.
    expect_tiers_agree("capture_slot_link",
        "fn make_adder(base) { (n) => n + base }\n"
        "let add = make_adder(7)\n"
        "[for (i in 1 to 64) add(i)]\n");
}

TEST(InterpWalker, TypeBinderContractsAgreeAcrossAllTiers) {
    // S4.2.2/D8.3.3: binder joining and dependent-result specialization
    // stay on the boxed boundary, so T0, eager MIR, and the shipped default agree.
    const char* path = "test/lambda/type_binder.ls";
    RunResult default_tier = run_script(path, NULL);
    RunResult jit = run_script(path, "jit");
    RunResult interp = run_script(path, "interp");
    EXPECT_EQ(trim_trailing(default_tier.stdout_text), "[int, 1, 3, 2, 2, 2]");
    EXPECT_EQ(trim_trailing(default_tier.stdout_text), trim_trailing(jit.stdout_text));
    EXPECT_EQ(trim_trailing(default_tier.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(default_tier.exit_code, 0);
    EXPECT_EQ(jit.exit_code, 0);
    EXPECT_EQ(interp.exit_code, 0);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);

    // S11.4.8v2/D4.1.4: leading `as T` shares the ordinary non-error
    // boundary and binder representation in every tier.
    const char* leading_path = "test/lambda/type_binder_leading.ls";
    RunResult leading_default = run_script(leading_path, NULL);
    RunResult leading_jit = run_script(leading_path, "jit");
    RunResult leading_interp = run_script(leading_path, "interp");
    EXPECT_EQ(trim_trailing(leading_default.stdout_text), "[int, string, float]");
    EXPECT_EQ(trim_trailing(leading_default.stdout_text),
        trim_trailing(leading_jit.stdout_text));
    EXPECT_EQ(trim_trailing(leading_default.stdout_text),
        trim_trailing(leading_interp.stdout_text));
    EXPECT_EQ(leading_default.exit_code, 0);
    EXPECT_EQ(leading_jit.exit_code, 0);
    EXPECT_EQ(leading_interp.exit_code, 0);

    // D7.3.1: the fifth exact key crosses the bounded raw-variant cap;
    // direct scalar and shape-guarded container-pointer edges stay tier-identical.
    const char* raw_variant_path = "test/lambda/type_binder_raw_variants.ls";
    RunResult raw_default = run_script(raw_variant_path, NULL);
    RunResult raw_jit = run_script(raw_variant_path, "jit");
    RunResult raw_interp = run_script(raw_variant_path, "interp");
    EXPECT_EQ(trim_trailing(raw_default.stdout_text),
        trim_trailing(read_file("test/lambda/type_binder_raw_variants.txt")));
    EXPECT_EQ(trim_trailing(raw_default.stdout_text),
        trim_trailing(raw_jit.stdout_text));
    EXPECT_EQ(trim_trailing(raw_default.stdout_text),
        trim_trailing(raw_interp.stdout_text));
    EXPECT_EQ(raw_default.exit_code, 0);
    EXPECT_EQ(raw_jit.exit_code, 0);
    EXPECT_EQ(raw_interp.exit_code, 0);

    // D7.3.4: a task-free `pn` follows the same direct raw-edge proof as a
    // `fn`, but keeps its boxed entry for the dynamic `any` call.
    const char* proc_raw_variant_path = "test/lambda/proc/type_binder_proc_raw.ls";
    RunResult proc_raw_default = run_script(proc_raw_variant_path, NULL, /*procedural=*/true);
    RunResult proc_raw_jit = run_script(proc_raw_variant_path, "jit", /*procedural=*/true);
    RunResult proc_raw_interp = run_script(proc_raw_variant_path, "interp", /*procedural=*/true);
    EXPECT_EQ(trim_trailing(proc_raw_default.stdout_text), "[3, 2.5, 7, 9]");
    EXPECT_EQ(trim_trailing(proc_raw_default.stdout_text),
        trim_trailing(proc_raw_jit.stdout_text));
    EXPECT_EQ(trim_trailing(proc_raw_default.stdout_text),
        trim_trailing(proc_raw_interp.stdout_text));
    EXPECT_EQ(proc_raw_default.exit_code, 0);
    EXPECT_EQ(proc_raw_jit.exit_code, 0);
    EXPECT_EQ(proc_raw_interp.exit_code, 0);
    EXPECT_EQ(summary_field(proc_raw_interp.stderr_text, "fallback="), 0);

    // A caller can pre-admit this map without an environment. The callee must
    // still walk its nested binder and reject the mismatched dependent value.
    write_script("temp/interp_type_binder_nested.ls",
        "fn select(a: {x: any as V}, b: V) V => b;\n"
        "let source: any = {x: 1};\n"
        "select(source, \"wrong\")^\n");
    write_script("temp/interp_type_binder_nested.txt", "");
    RunResult nested_jit = run_script("temp/interp_type_binder_nested.ls", "jit");
    RunResult nested_interp = run_script("temp/interp_type_binder_nested.ls", "interp");
    EXPECT_NE(nested_jit.exit_code, 0);
    EXPECT_EQ(nested_jit.exit_code, nested_interp.exit_code);
    EXPECT_EQ(trim_trailing(nested_jit.stdout_text), trim_trailing(nested_interp.stdout_text));
    EXPECT_NE(strstr(nested_jit.stderr_text.c_str(), "error[E201]"), nullptr);
    EXPECT_NE(strstr(nested_jit.stderr_text.c_str(), "type check at argument 2"), nullptr);
    EXPECT_EQ(summary_field(nested_interp.stderr_text, "fallback="), 0);
}

TEST(InterpWalker, NullableBoolFieldLaneAgreesAcrossAllTiers) {
    // T29-2: a bool field read through an optional record element is the
    // nullable bool lane. The JIT published it under the wrapper contract's
    // TypeId, so a declared return crashed on the raw byte and a local branch
    // tested it as an Item (D2.3.4-D2.3.5, D2.4.2).
    const std::string path = "test/lambda/proc/typed_record_bool_lane.ls";
    const std::string golden = read_file("test/lambda/proc/typed_record_bool_lane.txt");
    RunResult interp = run_script(path, "interp", true);
    RunResult jit = run_script(path, "jit", true);
    RunResult default_tier = run_script(path, NULL, true);
    EXPECT_EQ(interp.exit_code, 0) << interp.stderr_text;
    EXPECT_EQ(jit.exit_code, 0) << jit.stderr_text;
    EXPECT_EQ(default_tier.exit_code, 0) << default_tier.stderr_text;
    EXPECT_EQ(trim_trailing(interp.stdout_text), trim_trailing(golden));
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(golden));
    EXPECT_EQ(trim_trailing(default_tier.stdout_text), trim_trailing(golden));
}

TEST(InterpWalker, SystemFunctionsAndMethods) {
    expect_tiers_agree("sysfuncs",
        "let s = \"Hello\"\nlen(s)\nupper(s)\nlower(s)\ncontains(s, \"ell\")\n"
        "let nums = [3, 1, 2]\nsum(nums)\nmin(nums)\nmax(nums)\nnums.len()\n");
}

TEST(InterpWalker, OrderedComparisonAbsorbsNull) {
    // S6.1.2: `null < x` -> null by absorption, the same rule as `null + 1`.
    // The JIT's lane lowerings answered in signed (or IEEE) order and folded the
    // null sentinel into `false` -- the falsy answer, but a bool where the
    // interpreter produced null. Observable as `type(...)`, and sharper at a
    // declared boundary, where `let r: bool = xs[10] > 0` raised E201 under the
    // interpreter and quietly bound `false` under the JIT. Equality is NOT
    // absorbing and must stay bool.
    expect_tiers_agree("ordered_null_absorption",
        "let xs: int[] = fill(3, 7)\nlet fs: float[] = fill(3, 1.5)\n"
        "type(xs[9] > 0)\ntype(xs[9] < 0)\ntype(xs[9] >= 0)\ntype(xs[9] <= 0)\n"
        "type(0 > xs[9])\ntype(0 < xs[9])\n"
        "type(fs[9] > 0.5)\ntype(fs[9] <= 0.5)\ntype(xs[9] > 0.5)\n"
        "type(xs[9] == 0)\ntype(xs[9] != 0)\n"
        "xs[0] > 0\nxs[0] < 0\nfs[0] >= 1.5\n"
        "if (xs[9] > 0) \"taken\" else \"not-taken\"\n");
}

TEST(InterpWalker, AllocatingConstFoldSurvivesTheEagerPipeline) {
    // `type(x)` returns a Type*, so folding it allocates. The eager pipeline
    // compiles before runner_setup_context()/heap_init(), so the fold pass ran
    // with `context->heap` NULL and faulted in heap_calloc -- the whole process
    // died on `type(42)` under LAMBDA_EXEC_BACKEND=jit while the interpreter printed
    // `int`. RC14 makes inertness the contract for every fold failure, so this
    // asserts what inertness means here: both tiers print, and both exit 0.
    expect_tiers_agree("const_fold_allocating",
        "type(42)\ntype(true)\ntype(1 > 0)\ntype(1.5 * 2.0)\ntype(\"ab\")\n"
        "type(1 + 2)\n");
}

TEST(InterpWalker, NamedPureSystemArgsKeepTheirPositionalAbi) {
    // The system registry has no formal-name table: MIR evaluates the named
    // value in source order, including when the pipe supplies argument zero.
    expect_tiers_agree("named_sys_pipe",
        "let m = [[1, 5, 3], [4, 2, 6]]\n"
        "min(m, axis: 0)\n"
        "m |> min(axis: 0)\n"
        "m |> max(axis: 1)\n");
}

TEST(InterpWalker, DeferredDeclarationFailureSkipsItsDeclaringBlock) {
    // A dynamic decimal reaches the int boundary only at runtime. Both tiers
    // must abandon the function before the following expression can run.
    expect_tiers_agree("declaration_boundary_skip",
        "fn dynamic_decimal() any { 3.5m }\n"
        "fn must_stop() {\n"
        "  let rejected: int = dynamic_decimal()\n"
        "  \"unreachable\"\n"
        "}\n"
        "must_stop()\n");
}

TEST(InterpWalker, DeferredParameterFailureReturnsAtTheCallBoundary) {
    // The direct-call boundary owns a rejected parameter. MIR returns before
    // the callee body or an enclosing `or` expression can turn it into a value.
    expect_tiers_agree("parameter_boundary_skip",
        "fn dynamic_decimal() any { 3.5m }\n"
        "fn must_not_enter(value: int) int { value }\n"
        "must_not_enter(dynamic_decimal()) or 9\n");
}

TEST(InterpWalker, NamedAndInlinePatterns) {
    // Pattern values have no slab binding: both tiers must materialize their
    // module-local TypePattern before `is`, match, or a partial text operation.
    expect_tiers_agree("patterns",
        "type digits = \\(\"\\d\"+)\n"
        "type symbol_digits = \\('\\d'+)\n"
        "\"123\" is digits\n"
        "'123' is symbol_digits\n"
        "\"123\" is \\(\"\\d\"+)\n"
        "match \"42\" { case digits: \"number\" default: \"other\" }\n"
        "replace(\"a1b2\", digits, \"x\")\n");
}

TEST(InterpWalker, OrderedForWindowsUseSharedSortKeys) {
    // Ordered comprehensions must sort their emitted rows before selecting the
    // requested window; the key stream is separate from the spreadable output.
    expect_tiers_agree("ordered_for",
        "for (x in [3, 1, 4, 1, 5] order by x desc limit 3 offset 1) x\n");
}

TEST(InterpWalker, GroupedForMaterializesRowsBeforeAggregateBody) {
    // Group keys are evaluated against the filtered row scope, whereas the
    // body observes only the materialized `into` Element and its child rows.
    expect_tiers_agree("grouped_for",
        "for (x in [1, 2, 3, 4], let parity = x % 2 where x > 1 "
        "group by parity as p into g order by g.p desc) "
        "{key: g.p, total: sum(g |> ~)}\n");
}

TEST(InterpWalker, JoinedForPreservesTupleAndLeftJoinBindings) {
    // S14.1 requires tuple-stream joins to retain prior index bindings and
    // null-pad the optional source without allowing null keys to match.
    expect_tiers_agree("joined_for",
        "let orders = [{cid: 1, item: \"a\"}, {cid: 9, item: \"z\"}]\n"
        "let customers = [{id: 1, name: \"Ann\"}]\n"
        "for (i, o in orders, j, c? in customers on o.cid == c.id) "
        "{order_pos: i, customer_pos: j, item: o.item, name: c.name}\n");
}

TEST(InterpWalker, HigherOrderCalls) {
    expect_tiers_agree("hof",
        "fn apply(f, v) { f(v) }\nlet dbl = (x) => x * 2\napply(dbl, 21)\n"
        "reduce([1, 2, 3, 4], (a, b) => a + b)\n");
}

TEST(InterpWalker, ForwardReferencedTopLevelFunction) {
    // build_content's pass 1 hoists every top-level definition, so a call may
    // legally precede its textual definition; the walker hoists to match.
    expect_tiers_agree("hoisting",
        "let early = later(4)\nfn later(n) { n * n }\nearly\n");
}

TEST(InterpWalker, OptionalParameterDefault) {
    expect_tiers_agree("defaults",
        "fn greet(name, greeting: string = \"hi\") { greeting }\n"
        "greet(\"a\")\ngreet(\"a\", \"yo\")\n");
}

TEST(InterpWalker, ProceduralMainIsInvokedUnderRunMode) {
    // `lambda.exe run` calls a user-defined `pn main()` and makes its result the
    // script result. A script whose only top-level item is that definition also
    // has to bind it: it sits directly under AST_SCRIPT rather than inside a
    // content list, and evaluating it as an expression would leave it unbound.
    std::string path = "temp/interp_case_procmain.ls";
    write_script(path, "pn main() {\n    let base = 40\n    base + 2\n}\n");
    RunResult jit = run_script(path, "jit", /*procedural=*/true);
    RunResult interp = run_script(path, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(jit.stdout_text, interp.stdout_text) << "run-mode tiers diverge";
    EXPECT_NE(interp.stdout_text.find("42"), std::string::npos)
        << "run mode produced no main() result: [" << interp.stdout_text << "]";
}

TEST(InterpWalker, IntegerBoundedRangeIndicesUseCowAssignment) {
    // A `to` range is AST-typed any, but an explicit integer bound makes every
    // successful iteration integral; nested arithmetic must retain that proof.
    const char* path = "temp/interp_case_range_index.ls";
    write_script(path,
        "pn main() {\n"
        "    var values = [null, null, null, null]\n"
        "    for i in 0 to 1 {\n"
        "        for j in 0 to 1 { values[i * 2 + j] = i * 2 + j }\n"
        "    }\n"
        "    print(string(int(values[0])))\n"
        "    print(string(int(values[1])))\n"
        "    print(string(int(values[2])))\n"
        "    print(string(int(values[3])))\n"
        "}\n");
    RunResult jit = run_script(path, "jit", /*procedural=*/true);
    RunResult interp = run_script(path, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text))
        << "integer range-index stores diverge across tiers";
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, Uint64TypedArrayKeepsItsFullWidthLane) {
    // A u64[] literal must retain ELEM_UINT64 through a checked COW write;
    // routing it through generic storage would erase the typed-index proof.
    const std::string script = "test/lambda/proc/proc_uint64_array_set.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, ProperTypedArrayContractsKeepExactLanesAndRecordLayouts) {
    // T[] admission must cover compact numeric lanes and named map elements in
    // both tiers; the checked push path also rejects an out-of-range u8 value
    // without publishing a partial append (D4.1.1, D4.3.3).
    const char* script = "test/lambda/proc/proc_proper_typed_array.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, NullableNativeTypedArraysKeepTheirDestinationLane) {
    // Optional array elements are full contracts, so T0 must enter the same
    // nullable native carrier used by MIR before its checked COW write.
    const char* scripts[] = {
        "test/lambda/proc/proc_nullable_native_array.ls",
        "test/lambda/proc/proc_nullable_native_float_array.ls",
        "test/lambda/proc/proc_nullable_native_int64_array.ls",
        "test/lambda/proc/proc_nullable_native_wide_array_storage.ls",
        "test/lambda/proc/proc_nullable_native_sized_array.ls",
        "test/lambda/proc/proc_nullable_native_pointer.ls",
        "test/lambda/proc/proc_nullable_native_extended_pointer.ls",
    };
    for (const char* script : scripts) {
        RunResult jit = run_script(script, "jit", /*procedural=*/true);
        RunResult interp = run_script(script, "interp", /*procedural=*/true);
        EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0) << script;
        EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text)) << script;
        EXPECT_EQ(jit.exit_code, interp.exit_code) << script;
    }
}

TEST(InterpWalker, NullableWideMapFieldsOwnTheirDestinationStorage) {
    const char* script = "test/lambda/proc/proc_nullable_native_wide_map_storage.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, GenericSortOwnsWideScalarValues) {
    const char* script = "test/lambda/proc/proc_sort_wide_scalar_ownership.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, NumericMaskAssignmentUsesTheVectorStore) {
    // A typed bool mask owns its lane/shape checks in fn_index_assign; T0 must
    // use that same in-place vector store for scalar, block, and N-D writes.
    const char* script = "test/lambda/proc/proc_mask_assign.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, InvalidMemberAccessUsesNullReadsAndHardWriteErrors) {
    // S7.1.1v2 makes every invalid read null; S7.1.3v2 makes every invalid
    // write an ItemError that crosses the pn handler in both execution tiers.
    const char* script = "test/lambda/proc/proc_invalid_member_access.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, DirectNumericNdimIndicesUseArrayNumHelpers) {
    // Fixed coordinates on a direct N-D numeric literal must retain ArrayNum's
    // axis bounds and in-place store semantics across both execution tiers.
    const char* script = "test/lambda/proc/proc_ndim_index_write.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, DirectVmapSetUsesTheCowReplacement) {
    // A direct VMap receiver must publish vmap_set_cow's replacement so a
    // later alias observes its own snapshot rather than the writer's update.
    const char* script = "test/lambda/proc/vmap.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, OpenItemMarkupMutationUsesRuntimeCow) {
    // `any | error` is a boxed open contract, so its map/Element writes must
    // keep the runtime COW ownership bridge instead of being rejected as a
    // typed structural write.
    const char* script = "test/lambda/proc/proc_markup_mutation.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, ObjectMethodsUseTracedCowReceiver) {
    // A bound T0 method keeps self in a GC-traced closure slot. Procedural
    // methods must detach and publish that receiver before field write-back,
    // while ordinary methods read the same receiver without mutating aliases.
    const char* scripts[] = {
        "test/lambda/proc/proc_object_counter.ls",
        "test/lambda/proc/object_mutation.ls",
    };
    for (const char* script : scripts) {
        RunResult jit = run_script(script, "jit", /*procedural=*/true);
        RunResult interp = run_script(script, "interp", /*procedural=*/true);
        EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0) << script;
        EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text)) << script;
        EXPECT_EQ(jit.exit_code, interp.exit_code) << script;
    }
}

TEST(InterpWalker, NestedDeclaredMapWritesUseFullContract) {
    // Nested writes must validate the rebuilt Person root, so dynamic numeric
    // fields are converted at admission and a rejected child write is atomic.
    const char* script = "test/lambda/proc/proc_type_numeric_structural_admission.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, ElementLiteralMutationUsesTheMatchingCowLayout) {
    // Element attributes and children occupy distinct layouts; the walker must
    // dispatch their direct literal writes through map- and array-COW alike.
    const std::string script = "test/lambda/proc/proc_element_mutation.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, ImmutableProcAliasStaysSynchronous) {
    // Native concurrency analysis conservatively treats an indirect pn call as
    // await-capable. T0 may execute only the immutable-alias case after its
    // source-level proof finds no task edge.
    const std::string script = "test/lambda/proc/proc_closure_mutation.ls";
    RunResult jit = run_script(script, "jit", /*procedural=*/true);
    RunResult interp = run_script(script, "interp", /*procedural=*/true);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, ImmutableProcAliasWithTaskStaysInterpreted) {
    // D8.3.2: an indirect suspending call needs no MIR satellite.
    const char* path = "temp/interp_case_proc_alias_task.ls";
    write_script(path,
        "pn worker() { sleep(1)^ }\n"
        "pn main() { let run = worker\n run() }\n");
    write_script("temp/interp_case_proc_alias_task.txt", "");
    expect_task_tiers_agree(path, "");
}

TEST(InterpWalker, ExplicitInterpreterRunsSuspendingProcedure) {
    const char* path = "temp/interp_case_strict_task.ls";
    write_script(path, "pn main() { sleep(1)^; print(\"task executed\\n\") }\n");
    write_script("temp/interp_case_strict_task.txt", "task executed\n");
    expect_task_tiers_agree(path, "task executed\n");
}

TEST(InterpWalker, ExplicitInterpreterRunsSuspendingImport) {
    // imported AST templates execute on T0 task activations too (D8.3.2).
    write_script("temp/interp_case_strict_provider.ls",
        "pub pn worker() { sleep(1)^ }\n");
    write_script("temp/interp_case_strict_provider.txt", "");
    const char* path = "temp/interp_case_strict_import.ls";
    write_script(path, "import .interp_case_strict_provider\n"
        "pn main() { worker(); print(\"import executed\\n\") }\n");
    write_script("temp/interp_case_strict_import.txt", "import executed\n");
    expect_task_tiers_agree(path, "import executed\n");
}

TEST(InterpFallback, ExplicitInterpreterRejectsUnboundMethodReceiver) {
    // D8.3.1: an unsupported receiver still fails before any T0 execution.
    const char* path = "temp/interp_case_unbound_method_receiver.ls";
    write_script(path,
        "type Counter { value: int, fn get() => value }\n"
        "fn create() => <Counter value: 7>\n"
        "create().get()^\n");
    write_script("temp/interp_case_unbound_method_receiver.txt", "7\n");
    expect_interp_rejection(LAMBDA_EXE, path, "AST_NODE_CALL_EXPR", false);
    RunResult automatic = run_script(path, "auto");
    EXPECT_EQ(automatic.exit_code, 0) << automatic.stderr_text;
    EXPECT_EQ(trim_trailing(automatic.stdout_text), "7");
    EXPECT_EQ(summary_field(automatic.stderr_text, "fallback="), 1);
}

TEST(InterpWalker, QueensRunsEntirelyUnderInterpreter) {
    // both source variants must solve and validate the board under strict T0
    const char* scripts[] = {
        "test/benchmark/awfy/queens.ls", "test/benchmark/awfy/queens2.ls"
    };
    for (const char* script : scripts) {
        auto interp = run_script(script, "interp", true);
        ASSERT_EQ(interp.exit_code, 0) << script << interp.stderr_text;
        EXPECT_EQ(summary_field(interp.stderr_text, "executed="), 1) << script;
        EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0) << script;
        EXPECT_EQ(summary_field(interp.stderr_text, "excluded="), 0) << script;
        auto timing = interp.stdout_text.find("__TIMING__:");
        ASSERT_LT(timing, interp.stdout_text.size()) << script;
        EXPECT_EQ(trim_trailing(interp.stdout_text.substr(0, timing)),
            trim_trailing(read_file("test/benchmark/awfy/queens.txt"))) << script;
    }
}

TEST(InterpWalker, DerivedUntypedIndicesKeepCheckedStoresAndSnapshots) {
    // dynamic arithmetic keys keep S7.1.3v2 checks and S9.1.2/S9.1.3 COW
    const char* script = "test/lambda/proc/proc_derived_untyped_index.ls";
    for (const char* tier : {"interp", "jit"}) {
        auto result = run_script(script, tier, true);
        ASSERT_EQ(result.exit_code, 0) << tier << result.stderr_text;
        EXPECT_EQ(trim_trailing(result.stdout_text),
            trim_trailing(read_file("test/lambda/proc/proc_derived_untyped_index.txt")))
            << tier;
        if (strcmp(tier, "interp") == 0) {
            EXPECT_EQ(summary_field(result.stderr_text, "executed="), 1);
            EXPECT_EQ(summary_field(result.stderr_text, "fallback="), 0);
            EXPECT_EQ(summary_field(result.stderr_text, "excluded="), 0);
        }
    }
}

//==============================================================================
// 3. Frame-plan properties
//==============================================================================

// The plan pass computes a static scratch bound per function. A deeply nested
// expression is the shape most likely to undercount it, and an undercount would
// leave an Item unrooted across a collection — so the walker logs
// `interp: scratch overflow` and this test pins that log line to zero.
TEST(InterpFramePlan, DeepNestingStaysInsideThePlannedWindow) {
    for (int depth : {8, 32, 128}) {
        std::string source = "let base = 1\n";
        std::string expr = "base";
        for (int i = 0; i < depth; i++) {
            expr = "(" + expr + " + " + std::to_string(i % 7) + ")";
        }
        source += expr + "\n";
        std::string name = "deep" + std::to_string(depth);
        truncate_log();
        expect_tiers_agree(name, source);

        std::string log = read_file("log.txt");
        EXPECT_EQ(log.find("interp: scratch overflow"), std::string::npos)
            << "frame plan undercounted scratch at nesting depth " << depth;
    }
}

// Nested calls stack the callee plus each pending argument, which is the other
// direction the Sethi-Ullman bound has to cover.
TEST(InterpFramePlan, NestedCallArgumentsStayInsideThePlannedWindow) {
    std::string source =
        "fn f3(a, b, c) { a + b + c }\n"
        "f3(f3(1, 2, 3), f3(4, 5, 6), f3(f3(7, 8, 9), 10, 11))\n";
    truncate_log();
    expect_tiers_agree("nestedcalls", source);
    std::string log = read_file("log.txt");
    EXPECT_EQ(log.find("interp: scratch overflow"), std::string::npos)
        << "frame plan undercounted scratch for nested calls";
    EXPECT_EQ(log.find("interp: planned argument span exceeds activation window"),
        std::string::npos) << "frame plan undercounted ordinary call arguments";
}

TEST(InterpFramePlan, NominalMatchPatternsStayInsideThePlannedWindow) {
    // A type-name arm keeps its evaluated Type value live while fn_is runs;
    // account for that temporary above eval_match's four context homes.
    const char* script = "test/lambda/object_pattern.ls";
    RunResult jit = run_script(script, "jit");
    RunResult interp = run_script(script, "interp");
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
    EXPECT_EQ(interp.stderr_text.find("interp: scratch overflow"), (size_t)-1)
        << "frame plan undercounted a nominal match pattern";
}

// Recursion beyond the budget must produce a clean S7.4.3-channel fault, not a
// crash. Fault timing may differ from T1 (S7.11.4); reaching the fault at all
// is what this pins.
TEST(InterpFramePlan, RecursionDepthBudgetFaultsCleanly) {
    std::string path = "temp/interp_case_deeprec.ls";
    write_script(path, "fn down(n) { if (n <= 0) 0 else 1 + down(n - 1) }\ndown(200000)\n");
    RunResult interp = run_script(path, "interp");
    EXPECT_NE(interp.exit_code, -1) << "interpreter did not survive deep recursion";
    // The property under test is T0's: the fault lands on the recovery frame
    // and is reported, instead of killing the process. The JIT tier is not
    // asserted here — the depth at which its native guard fires depends on
    // ambient stack state, and fault *timing* may differ across tiers anyway
    // (S7.11.4).
    EXPECT_NE(interp.stderr_text.find("Stack overflow"), std::string::npos)
        << "expected a clean fault, got stdout=[" << interp.stdout_text
        << "] stderr=[" << interp.stderr_text << "]";
}

static void expect_promotion_probe(const char* script, bool procedural,
        const char* workers, const char* expected_output, const char* const* required,
        const char* const* forbidden) {
    // Debug diagnostics go to a file. Each subprocess gets its own copy of
    // the checked-in routing so concurrent runs cannot truncate its trace.
    char directory[128], config[160], trace[160];
    snprintf(directory, sizeof(directory), "temp/interp_promotion_%ld_%lu",
        interp_test_process_id(), ++interp_gtest_run_sequence);
    snprintf(config, sizeof(config), "%s/log.conf", directory);
    snprintf(trace, sizeof(trace), "%s/log.txt", directory);
    ASSERT_TRUE(create_dir(directory));
    ASSERT_EQ(file_copy("log.conf", config, nullptr), 0);

    const char* run_args[] = {LAMBDA_EXE, "run", script, nullptr};
    const char* direct_args[] = {LAMBDA_EXE, script, nullptr};
    const ShellEnvEntry env[] = {
        {"LAMBDA_EXEC_BACKEND", "auto"}, {"LAMBDA_LOG_DIR", directory},
        {"LAMBDA_LOG_LEVEL", "debug"}, {"LAMBDA_SATELLITE_THREADS", workers},
        {nullptr, nullptr}
    };
    ShellOptions options = {};
    options.env = env;
    options.timeout_ms = 60000;
    ShellResult run = shell_exec(LAMBDA_EXE, procedural ? run_args : direct_args, &options);
    EXPECT_EQ(run.exit_code, 0) << (run.stderr_buf ? run.stderr_buf : "");
    EXPECT_EQ(trim_trailing(run.stdout_buf ? run.stdout_buf : ""), expected_output);
    shell_result_free(&run);

    const auto messages = read_file(trace);
    EXPECT_FALSE(messages.empty()) << trace;
    for (; required && *required; required++)
        EXPECT_NE(strstr(messages.c_str(), *required), nullptr) << *required << " in " << trace;
    for (; forbidden && *forbidden; forbidden++)
        EXPECT_EQ(strstr(messages.c_str(), *forbidden), nullptr) << *forbidden << " in " << trace;
}

TEST(InterpPromotion, LargeSourceUsesNativeMirUnlessDiagnosticRequested) {
    char directory[128], source[160], config[160], trace[160];
    snprintf(directory, sizeof(directory), "temp/interp_mir_policy_%ld_%lu",
        interp_test_process_id(), ++interp_gtest_run_sequence);
    snprintf(source, sizeof(source), "%s/large.ls", directory);
    snprintf(config, sizeof(config), "%s/log.conf", directory);
    snprintf(trace, sizeof(trace), "%s/log.txt", directory);
    ASSERT_TRUE(create_dir(directory));
    ASSERT_EQ(file_copy("log.conf", config, nullptr), 0);

    // Cross the old O0 source-size threshold with the same executable body.
    FILE* file = fopen(source, "w");
    ASSERT_NE(file, nullptr);
    for (int line = 0; line < 1000; line++) {
        fputs("// padding for source size\n", file);
    }
    fputs("1 + 2\n", file);
    ASSERT_EQ(fclose(file), 0);

    const ShellEnvEntry env[] = {
        {"LAMBDA_LOG_DIR", directory}, {"LAMBDA_LOG_LEVEL", "notice"},
        {"LAMBDA_MIR_LOG_CODE_ADDR", "1"}, {"JS_MIR_INTERP", "0"},
        {"LAMBDA_JS_LARGE_INTERP", "1"}, {"LAMBDA_LAZY_MIR", "0"},
        {nullptr, nullptr}
    };
    ShellOptions options = {};
    options.env = env;
    options.timeout_ms = 60000;
    for (bool diagnostic : {false, true}) {
        const char* args[] = {LAMBDA_EXE, "--tier=jit", "--optimize=0",
            diagnostic ? "--mir-interp" : source, diagnostic ? source : nullptr,
            nullptr};
        remove(trace);
        ShellResult run = shell_exec(LAMBDA_EXE, args, &options);
        EXPECT_EQ(run.exit_code, 0) << (run.stderr_buf ? run.stderr_buf : "");
        EXPECT_STREQ(run.stdout_buf, "3\n");
        shell_result_free(&run);
        const auto messages = read_file(trace);
        const bool native_main = strstr(messages.c_str(), "mir-code-addr: main ") != nullptr;
        EXPECT_EQ(native_main, !diagnostic) << trace;
    }
}

TEST(InterpPromotion, TailIterationsQueueAtDefaultThreshold) {
    // four self-tail edges leave a definition one edge short of the default
    // threshold. This guards against accidentally using call_count (which
    // also includes the outer entry) as the handoff budget (D8.3.2).
    const char* below_path = "temp/interp_case_tail_handoff_below.ls";
    write_script(below_path,
        "pn loop(n: int, acc: int) int {\n"
        "    if (n <= 0) { return acc }\n"
        "    return loop(n - 1, acc + 1)\n"
        "}\n"
        "pn main() {\n"
        "    print(loop(4, 0))\n"
        "    print(\"\\n\")\n"
        "}\n");
    const char* queued[] = {"queued satellite function='loop'", nullptr};
    expect_promotion_probe(below_path, true, "1", "4", nullptr, queued);

    // The fifth direct self-tail boundary queues a private image. The active
    // frame remains T0 (there is no loop-entry OSR), and later call boundaries
    // publish the completed image (D8.3.4).
    const char* handoff_path = "temp/interp_case_tail_handoff.ls";
    write_script(handoff_path,
        "pn loop(n: int, acc: int) int {\n"
        "    if (n <= 0) { return acc }\n"
        "    return loop(n - 1, acc + 1)\n"
        "}\n"
        "pn main() {\n"
        "    print(loop(20, 0))\n"
        "    print(\"\\n\")\n"
        "}\n");
    expect_promotion_probe(handoff_path, true, "1", "20", queued, nullptr);
}

TEST(InterpPromotion, SnapshotKeepsInferredFloatLaneMetadata) {
    // A private satellite must retain its inferred float formal while lowering
    // Item-ABI system calls; otherwise a raw double reaches fn_string as I64.
    const char* required[] = {"queued satellite function='fmt'",
        "queued satellite function='render_many'", nullptr};
    // With one worker, fmt is already lowering when the script exits. Its
    // queued successor must be retired before runtime teardown, not compiled
    // against the disappearing document Runtime.
    const char* forbidden[] = {"satellite image function='render_many'",
        "Generating native code", "unexpected operand mode", nullptr};
    expect_promotion_probe("test/lambda/transpile_float_fmt_satellite.ls", false, "1",
        "\"12.34\"", required, forbidden);
}

//==============================================================================
// 4. Fallback accounting
//==============================================================================

// Every excluded script must avoid T0 execution, never silently half-
// interpreted (R4). A node:none row can fail before the runner emits a
// summary, so its parsed executed count is -1 rather than zero.
TEST(InterpFallback, ExcludedScriptsAreCountedNotInterpreted) {
    std::vector<ListEntry> excluded = read_list("test/lambda/interp_excluded.txt");
    // A fully promoted corpus legitimately has no fallback rows; the list
    // header still exists so the three-way partition remains explicit (R4).
    int checked = 0;
    for (const ListEntry& entry : excluded) {
        if (checked++ >= 12) break;   // a sample; the sweep covers the full list
        RunResult interp = run_script(entry.script, "interp");
        long executed = summary_field(interp.stderr_text, "executed=");
        EXPECT_LE(executed, 0) << entry.script
            << " is on the exclusion list but ran under T0";
        EXPECT_LE(summary_field(interp.stderr_text, "fallback="), 0) << entry.script;
    }
}

TEST(InterpWalker, GenericUint64ArrayReadsKeepTheirLane) {
    // The interpreter re-reads a generic array's raw u64 carrier after the
    // shared accessor narrows it, preserving the declared numeric identity
    // without inspecting native lane words as Item pointers (D4.2.3).
    const char* script = "test/lambda/sized_numeric_collections.ls";
    RunResult jit = run_script(script, "jit");
    RunResult interp = run_script(script, "interp");
    EXPECT_EQ(summary_field(interp.stderr_text, "executed="), 1);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, FixedArityCallsBeyondFourUseFixedAbi) {
    // Every declared-arity system function calls a fixed C ABI, however many
    // arguments it takes. The JIT used to hand five-plus-argument calls to its
    // vararg prototype, and on Darwin arm64 varargs travel on the stack, so a
    // fixed-arity callee read its trailing operands from unset registers. The
    // dom catalog's five-argument set_base_and_extent row exposes it: the
    // golden is the oracle, the interpreter the cross-check.
    // DOM mutators are procedures (D7.1.1), so the script runs as `pn main()`
    const char* script = "test/lambda/proc/dom_range_selection_ops.ls";
    RunResult jit = run_script(script, "jit", true);
    RunResult interp = run_script(script, "interp", true);
    EXPECT_EQ(summary_field(interp.stderr_text, "executed="), 1);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
    EXPECT_EQ(trim_trailing(jit.stdout_text),
              trim_trailing(read_file("test/lambda/proc/dom_range_selection_ops.txt")));
    EXPECT_EQ(trim_trailing(jit.stdout_text), trim_trailing(interp.stdout_text));
    EXPECT_EQ(jit.exit_code, interp.exit_code);
}

TEST(InterpWalker, CharacterRangeIndexUsesCheckedStore) {
    // S7.1.3v3: character keys reach the hard write error, never index zero.
    const char* path = "temp/interp_case_char_range_index.ls";
    write_script(path,
        "pn main() {\n"
        "    var values = [null, null, null]\n"
        "    for c in \"a\" to \"c\" { values[c] = c }\n"
        "}\n");
    write_script("temp/interp_case_char_range_index.txt", "");
    RunResult interp = run_script(path, "interp", true);
    EXPECT_NE(interp.exit_code, 0);
    EXPECT_TRUE(interp.stdout_text.empty());
    EXPECT_NE(strstr(interp.stderr_text.c_str(), "error[E201]"), nullptr)
        << interp.stderr_text;
    EXPECT_EQ(summary_field(interp.stderr_text, "executed="), 1);
    EXPECT_EQ(summary_field(interp.stderr_text, "fallback="), 0);
}

TEST(InterpWalker, DerivedDynamicNdimCoordinatesUseCheckedStore) {
    // coordinates are decoded dynamically before the shared checked store
    const char* path = "temp/interp_case_derived_ndim_index.ls";
    write_script(path,
        "pn write_coords(var values, i, j) { values[i + 0, j + 0] = 99 }\n"
        "pn main() {\n"
        "    var values = [[1, 2], [3, 4]]\n"
        "    write_coords(values, 0, 1)^\n"  // propagate the checked store failure (S7.7.6v2)
        "    print(values[0, 1] ++ \"\\n\")\n"
        "}\n");
    write_script("temp/interp_case_derived_ndim_index.txt", "99\n");
    const char* tiers[] = {"interp", "auto", "jit"};
    for (const char* tier : tiers) {
        SCOPED_TRACE(tier);
        RunResult result = run_script(path, tier, true);
        ASSERT_EQ(result.exit_code, 0) << result.stderr_text;
        EXPECT_EQ(trim_trailing(result.stdout_text),
            trim_trailing(read_file("temp/interp_case_derived_ndim_index.txt")));
        if (strcmp(tier, "interp") == 0) {
            EXPECT_EQ(summary_field(result.stderr_text, "executed="), 1);
            EXPECT_EQ(summary_field(result.stderr_text, "fallback="), 0);
        }
    }
}

}  // namespace
