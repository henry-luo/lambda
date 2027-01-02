# Lambda Benchmark Guide

This document describes how to prepare, run, and report Lambda benchmarks across eight suites.

**Canonical snapshot workflow:** use `python3 test/benchmark/run_standard_benchmarks.py --typed` from the project root (a variant flag is required — see [Choosing the Lambda variant](#choosing-the-lambda-variant-required-in-time-mode)). It refuses to run on battery power or against a debug build, rebuilds a clean release binary, verifies that JS execution profiling markers are absent from `lambda.exe`, runs the standardized benchmark matrix, writes a matching `benchmark_results_vN.json`, and can generate an `Overall_ResultN.md` report from that JSON. Afterwards, archive the binary into `test/benchmark/exe/` (§5).

> **Reading results across snapshots:** absolute timings drift systematically
> between dates — ~10% on every engine between Result12 and Result13, including
> untouched QuickJS and Node — and quiescing the machine does not remove it.
> Adjust each row by that row's QuickJS control, or better, A/B the two archived
> binaries on one machine at one moment. See `vibe/Lambda_Tuning_Proposal.md`
> §1.3.

## Pure kernels and procedural timing

Under S12.1.2v3, algorithmic kernels may use `fn` with local `var`, `while`,
`break`, `continue` and `return`. Keep `pn main()` for `clock()` and `print()`.
A rebound value parameter needs a local working variable; explicit inout
parameters and their callers remain procedures (S9.1.3v2, D7.1.2).

The [function-local migration manifest](function_local_migration.json) records
converted helpers and retained-procedure reasons. To compare an original
benchmark source snapshot with the migrated tree on one release binary, use
`compare_function_local.py`; its [implementation record](<../../vibe/impl/Lambda_Impl_Function_Local_Benchmarks (done).md>)
contains the reconstruction and run commands. It checks identical non-timing
output, alternates paired runs, and reports JIT execution and AUTO process
wall time separately. This comparison supplements the standard snapshot
workflow above. In a worktree, use `make build-release-compile` per Developer
Guide §7 and preserve the release binary before baseline targets relink it.
The 2026-11-02 migration converts 419 functions in 105 source files; all 222
paired JIT/AUTO rows meet the 5% and 0.1 ms budget with identical output.
[Raw samples and provenance](function_local_results.json) and
[unchanged failing controls](function_local_baseline_failures.json) accompany
the implementation record. To check the bounded process helper independently,
run `python3 -m unittest discover -s test/interp -p test_lambda_process.py`.

---

## 1. Benchmark Suites

| Suite | Dir | Count | Source | Focus |
|-------|-----|------:|--------|-------|
| **R7RS** | `r7rs/` | 10 | [r7rs-benchmarks](https://ecraven.github.io/r7rs-benchmarks/) | Scheme classics: recursion, numeric, closures |
| **AWFY** | `awfy/` | 14 | [Are We Fast Yet](https://github.com/smarr/are-we-fast-yet) | Cross-language OOP/micro/macro benchmarks |
| **BENG** | `beng/` | 10 | [Benchmarks Game](https://benchmarksgame-team.pages.debian.net/) | Real-world: GC, regex, FASTA, BigInt, N-body |
| **Kostya** | `kostya/` | 7 | [kostya/benchmarks](https://github.com/kostya/benchmarks) | Community: brainfuck, matmul, base64, JSON |
| **Larceny** | `larceny/` | 12 | [Larceny/Gabriel](https://www.larcenists.org/) | Gabriel suite: search, symbolic, allocation |
| **JetStream** | `jetstream/` | 9 | [JetStream](https://browserbench.org/JetStream/) | SunSpider/Octane classics: n-body, deltablue, richards, splay |
| **Text libraries** | `text/` | 12 | Library sources, shared fixtures, and the installed English dictionary | diff, spelling, hyphenation, formatting, search, merge, log processing, and four jq workloads |
| **Julia microbenchmarks** | `julia/` | 4 | [Julia Microbenchmarks](https://github.com/JuliaLang/Microbenchmarks) | Integer conversion, small-matrix statistics, reciprocal-square summation and formatted output |

The eight suites declare **78 entries**. The runner keeps **72 workloads**
after deduplicating shared workloads across suites.

Each registered benchmark has a Lambda script (`.ls`), a JavaScript equivalent
(`.js`), a Go port (`go/cmd/<suite>/<name>/`), and a Python port (`python/`,
`jetstream/<name>.py`, or `text/python/`). The text-library suite runs with
`-s text` when selected alone and is included in the default report population.
Its Go and Python ports use the same fixture data,
round counts, algorithms, and checksums as the checked-in Node scripts.

All 78 entries also have native Julia ports under `julia/<suite>/<name>.jl`.
See [Julia ports](julia/README.md) for validation commands, typing choices,
warmup accounting, and the documented Splay/DeltaBlue implementation differences.
The `-s julia` suite has matching ports in Lambda (typed/untyped), JavaScript,
Python, native C, Go and Julia. It uses explicit scalar algorithms, deterministic
inputs, one complete warmup in every language, and synchronous output writes.
See its [workload contract and independent verifier](julia/SUITE.md).

### File naming

| Pattern | Purpose |
|---------|---------|
| `fib.ls` | Original Lambda implementation (unit test) |
| `fib2.ls` | **Benchmark version** with timing + type annotations |
| `fib2.js` | **JS benchmark** with `__TIMING__` output |
| `fib2_bundle.js` | **Standalone JS bundle** (AWFY only, no `require()`) |

For the BENG suite, the convention is simpler: `binarytrees.ls` and `js/binarytrees.js`.

---

## 2. Engines

| Engine         | Key        | Type        | Command                              |
| -------------- | ---------- | ----------- | ------------------------------------ |
| **MIR Direct** | `mir`      | JIT         | `./lambda.exe run script.ls`         |
| **C2MIR**      | `c2mir`    | JIT         | `python3 test/benchmark/run_c2mir_benchmarks.py` |
| **LambdaJS**   | `lambdajs` | AST / MIR   | `./lambda.exe js script.js`          |
| **QuickJS**    | `quickjs`  | Interpreter | `qjs --std -m wrapper.js`            |
| **Node.js**    | `nodejs`   | JIT (V8)    | `node script.js`                     |
| **Go**         | `go`       | Native      | `python3 test/benchmark/run_go_benchmarks.py` |
| **Python**     | `python`   | Interpreter | `python3 script.py`                  |
| **Julia**      | `julia`    | JIT         | `python3 test/benchmark/run_julia_benchmarks.py` |

- **MIR Direct**: Lambda → MIR IR → native. Default compiler path, lowest startup.
- **C2MIR** uses [native C ports](C2MIR_COVERAGE.md) compiled by the pinned
  MIR C frontend. The standalone runner verifies 74 ports covering all 72
  deduplicated rows. For `spelling`, only tokenization, dictionary lookup and
  issue construction count toward execution time. Process wall time and peak
  RSS include dictionary decoding and validation of the complete issue list.
- **LambdaJS** defaults to AUTO. Supported units start in the AST interpreter and hot code can promote to MVP-Lmd MIR (**D8.4.2**, **D8.4.5**).
- **Node.js**: Google V8 with optimizing JIT. Full Node.js API. **Version-pinned**: the
  runner aborts (exit 2) unless `node --version` matches `PINNED_NODE_VERSION` in
  `run_benchmarks.py` (currently `v22.13.0`), because V8 changes across releases make a
  run incomparable with earlier result files. The check only fires when the `nodejs`
  engine is selected, so `-e mir,...` runs are unaffected. To measure another build on
  purpose, set `LAMBDA_BENCH_NODE_VERSION=<version>`; once that version is the series
  baseline, bump `PINNED_NODE_VERSION` and note it in the result doc.
- **QuickJS**: Lightweight interpreter. Needs a polyfill wrapper (auto-generated).
- **Python**: CPython interpreter. AWFY benchmarks use the official AWFY Python harness with iteration counts read from each checked-in Node wrapper.
- **Julia**: use `julia` on PATH or set `JULIA_EXE`. Default execution timing follows
  one full warmup with fresh inputs; `julia_e2e` includes startup, compilation and
  warmup. Set `JULIA_BENCH_WARMUP=0` for a process with only one workload. Julia
  requires no external Julia packages and runs with one thread.

### QuickJS wrapper

QuickJS has no Node.js `process` or `console` globals by default. The runner
auto-generates wrappers under `temp/`; benchmark timing uses QuickJS's native
global `performance.now()`:

```javascript
import * as std from 'std';
if (typeof process === 'undefined') {
    globalThis.process = {
        stdout: { write: function(s) { std.out.puts(s); std.out.flush(); } },
        argv: ['-', '-'],
        exit: function(code) { std.exit(code); }
    };
}
// ... original JS code follows
```

### AWFY bundle files

AWFY's original JS wrappers use `require()` to load source from
`ref/are-we-fast-yet/`. The runner uses the checked-in `*_bundle.js` files for
LambdaJS, QuickJS and Node.js. These bundles include the benchmark dependencies
and preserve the adapted workloads: NBody runs 36,000 steps, and Richards uses
`COUNT=1000`. Unmodified upstream modules use different verification or workload
settings, so the original wrappers are unsuitable for this comparison.

### JetStream standardized wrappers

JetStream reference JS files expose a `Benchmark` class, but the per-file
`runIteration()` count is not uniform. The standardized benchmark path detects
the underlying function and its own loop count, then times one `runIteration()`
worth of work. For example, a file with eight calls uses this wrapper:

```javascript
var _t0 = performance.now();
for (var _i = 0; _i < 8; _i++) { runBenchmarkFunction(); }
var _t1 = performance.now();
console.log("__TIMING__:" + (_t1 - _t0).toFixed(3));
```

The counts range from one to 50 across the registered JetStream files. Go and
Python use those same per-file counts. `navier_stokes` times one frame and
finishes the later frames after timing to check its checksum. Non-JetStream
suites use the checked-in timing loop/load in each benchmark file.

---

## 3. Timing Protocol

Every benchmark must emit a `__TIMING__` line to stdout. The runner parses it via regex:

```
__TIMING__:<milliseconds>
```

This measures **self-reported execution time** — only the computation, excluding process startup, JIT warmup, and file I/O. The runner also measures **wall-clock time** externally.

### Lambda script pattern (`.ls`)

```javascript
pn main() {
    let t0 = clock()          // start timer

    // ... benchmark computation ...

    let elapsed = (clock() - t0) * 1000.0   // ms
    print("__TIMING__:" ++ string(elapsed) ++ "\n")
}
```

`clock()` returns seconds as a float. Multiply by 1000 for milliseconds.

### JavaScript pattern (`.js`)

```javascript
const __t0 = performance.now();

// ... benchmark computation ...

const __t1 = performance.now();
process.stdout.write("__TIMING__:" + (__t1 - __t0) + "\n");
```

`performance.now()` returns monotonic milliseconds in LambdaJS, Node.js, and
QuickJS, so no runtime-specific conversion is needed.

### Timing placement rules

| Case | Strategy |
|------|----------|
| Pure computation | Wrap entire computation |
| File I/O (BENG: knucleotide, regexredux, revcomp) | Start timer **after** `fs.readFileSync()` |
| AWFY (via helper) | `awfy_helper.js` wraps `innerBenchmarkLoop()` |
| Correctness check | Include verification in timed section or not — be consistent |

---

## 4. Preparing a New Benchmark

### 4.1 Lambda script

1. Write the benchmark as a procedural `pn main() { ... }` script.
2. Add type annotations where possible (helps MIR JIT).
3. Wrap the computation with `clock()` timing.
4. Print `__TIMING__:<ms>\n` to stdout.
5. Print a PASS/FAIL line for correctness verification.
6. Save as `<name>2.ls` (or `<name>.ls` for BENG/Kostya/Larceny).

### 4.2 JavaScript equivalent

1. Translate the same algorithm to idiomatic JavaScript.
2. Add `performance.now()` timing around the computation.
3. Print `__TIMING__:<ms>\n` via `process.stdout.write()`.
4. Save as `<name>2.js` (or `js/<name>.js` for BENG).

### 4.3 AWFY-specific

AWFY benchmarks reuse official source from `ref/are-we-fast-yet/benchmarks/JavaScript/`:

1. Create `<name>2.js` using the helper:
   ```javascript
   'use strict';
   const { runAWFY } = require('./awfy_helper');
   runAWFY('Name', require('../../../ref/are-we-fast-yet/benchmarks/JavaScript/<name>'));
   ```
2. Create `<name>2_bundle.js` — a standalone file that inlines all AWFY dependencies plus the `__TIMING__` wrapper. The runner uses it for LambdaJS, QuickJS and Node.js; keep its workload and verification aligned with the Lambda port.

### 4.4 Python equivalent

1. Translate the same algorithm to Python.
2. Add timing and print `__TIMING__:<ms>\n`.
3. Save in the suite's `python/` subdirectory.

### 4.5 Register in the runner

Add the benchmark tuple to the appropriate list in `run_benchmarks.py`:

```python
R7RS = [
    ...
    ("name", "category", "test/benchmark/r7rs/name2.ls", "test/benchmark/r7rs/name2.js", "test/benchmark/r7rs/python/name.py"),
]
```

---

## 5. Running Benchmarks

All commands run from the **project root** (`/Users/henryluo/Projects/Lambda`).
The single unified runner is `test/benchmark/run_benchmarks.py`.

### Standard snapshot run

For checked-in result reports, use the standard workflow script instead of manually assembling commands:

```bash
python3 test/benchmark/run_standard_benchmarks.py --report-output test/benchmark/Overall_Result9.md --report-title "Lambda Benchmark Results: Round 9" --typed
```

Default behavior, in order:

- **Aborts if the machine is on battery power.** Checked first, before the
  build, because it is the cheapest gate and failing it invalidates everything
  after it. Both macOS and Linux throttle CPU frequency and disable turbo on
  battery, which moves results by far more than any tuning change this suite is
  used to measure. Detection is `pmset -g batt` on macOS and
  `/sys/class/power_supply/*/online` (type `Mains`) on Linux; on a platform
  where neither works the runner prints a warning and continues rather than
  blocking. Override with `--skip-power-check`.
- Runs `make release` first. Never benchmark a debug build.
- **Aborts if `lambda.exe` is a debug build**, detected by the
  `Running DEBUG build` banner string that `lambda/main.cpp` compiles in only
  for debug configurations. This runs *even with* `--skip-build`, where a stale
  debug binary left over from a test cycle is exactly the likely mistake.
  The gate itself lives in `run_benchmarks.py` (`check_release_build()`), which
  this workflow imports, so it fires on **every** entry point — including a
  hand-run `run_benchmarks.py` — not only on the snapshot workflow.
- Checks `lambda.exe` with `strings` and rejects binaries containing profiling markers such as `JS_EXEC_PROFILE`.
- Clears `JS_EXEC_PROFILE` and `JS_EXEC_PROFILE_OUT` from the benchmark environment.
- Ensures the Test262 baseline runner exists, then runs the complete release
  Test262 baseline as a mandatory gate. Any failing test aborts the snapshot
  before the benchmark matrix begins. The report records the wall time of the
  Test262 harness itself (excluding runner-build setup) and its prep, batch,
  sync, async, retry, partial, timing, memory, and evaluation phase breakdown
  as a LambdaJS runtime meter.
- Caches that exact, Test262-validated release binary in `test/benchmark/exe/`
  before the benchmark matrix. The cache name includes the Result number and
  commit and deliberately omits `.exe`, so broad test cleanup does not remove
  it. A pre-existing cache entry must be byte-identical; otherwise the run
  aborts rather than attaching a report to an ambiguous executable.
- Runs `test/benchmark/run_benchmarks.py -e mir,c2mir,lambdajs,nodejs -n 3 -t 180 --results-output test/benchmark/benchmark_results_v9.json --fresh`, forwarding whichever of `--typed` / `--legacy` you passed (one is required — see [Choosing the Lambda variant](#choosing-the-lambda-variant-required-in-time-mode)).
- Derives the matching JSON path from `--report-output`; for example, `Overall_Result9.md` pairs with `benchmark_results_v9.json`.
- Starts snapshot runs from an empty result file by default. Use `--merge` only when intentionally refreshing part of an existing JSON.
- Writes run logs under `temp/benchmark_vN/`: `power_check.log`,
  `build_release.log`, `release_check.log`, `profile_check.log`,
  `test262_prepare.log`, `test262_baseline.log`, `benchmark.log`, and
  `report.log`.
- If `--report-output` is provided, generates the report from the JSON via `test/benchmark/gen_overall_result.py`.

Use `--skip-build` only for a quick local recheck when you already know `lambda.exe` is a fresh release binary. Use `run_benchmarks.py` directly only for exploratory filters or one-off diagnosis.

### Which runner should I use?

`run_standard_benchmarks.py` is the **snapshot workflow**. It prepares one
reproducible ResultN measurement and then delegates execution to
`run_benchmarks.py`. Use it for a checked-in `benchmark_results_vN.json` and
matching `Overall_ResultN.md`.

`run_benchmarks.py` is the **measurement engine**. It launches the selected
benchmark processes, creates JetStream timing wrappers, extracts
`__TIMING__` values, takes medians, applies the inter-suite cooldown, and
writes per-row status metadata. It does not build Lambda or validate the host
or build configuration, so use it directly only when those conditions are
already known.

| Need | Use | What it adds |
|---|---|---|
| A new comparable ResultN report | `run_standard_benchmarks.py` | AC/release/profile/Test262 gates, exact-binary cache, fresh versioned JSON, logs, and report generation |
| A focused benchmark or a publication-matrix archive replay | `run_benchmarks.py` | Suite, benchmark, engine, mode, and executable selection without rebuilding |
| Matched-host causal A/B between two Lambda binaries | `run_paired_benchmarks.py` | Alternating control/candidate order, per-pair status/timing, binary hashes, and stdout equality |
| Time, memory, or MIR-vs-C measurement | `run_benchmarks.py` | The three measurement modes and their runner-specific options |

For example, run a new snapshot through the workflow:

```bash
python3 test/benchmark/run_standard_benchmarks.py \
  --report-output test/benchmark/Overall_ResultN.md --typed
```

For a targeted LambdaJS investigation against an archived binary, invoke the
measurement engine with an explicit executable and avoid modifying result JSON:

```bash
LAMBDA_EXE=./test/benchmark/exe/lambda-vN-<commit> \
  python3 test/benchmark/run_benchmarks.py \
  -e lambdajs -s jetstream -b crypto_sha1 -n 5 --no-save --typed
```

For a causal matched-host comparison of two Lambda release binaries, use the
interleaved runner. It alternates control/candidate order on each pair, keeps
raw per-sample timing, peak RSS and status records, hashes stdout after removing only the
`__TIMING__` line, and writes the artifact under `temp/`:

```bash
python3 test/benchmark/run_paired_benchmarks.py \
  --control temp/lambda-control-release.exe \
  --candidate ./lambda.exe \
  -s jetstream -b crypto_sha1 --variants typed --pairs 41 \
  --output temp/action_a_crypto_typed.json
```

Use `--variants both` with `-s awfy --pairs 9` for the typed/untyped AWFY
gate. Both input files must already be release binaries; this runner does not
build or replace them. A candidate/control median ratio below `1.0` is faster,
and every pair must have matching stdout before the result can be used as a
performance claim.

The memory comparison uses only measured pairs with valid timing, matching
output, successful oracle checks and two available peaks. Warmups and failed
observations stay in the raw data. Check `peak_rss_pairs_valid` for coverage
and `candidate_over_control_peak_rss_ratio` for the ratio of the two
`median_peak_rss_bytes` values. A value below 1 means the candidate used
less resident memory.

### Isolating the LambdaJS interpreter

Use [the checked kernel runner](js_mvp_lmd/paired.py) with `--tier ast`
to keep both releases in T0 (**D8.4.2**). The three workloads below
are opt-in. They cover loop control, captured variables and generator
calls. The [interpreter plan](../../vibe/impl/Lambda_Impl_JS_Interpreter_Structure.md#release-comparison)
includes the larger set, results and AWFY commands.

```bash
python3 -B test/benchmark/js_mvp_lmd/paired.py \
  --control temp/lambda-control-release.exe --candidate ./lambda.exe \
  --tier ast --pairs 9 --bench loop_control --bench lexical_calls \
  --bench generator_calls --output temp/interpreter.json
```

For `run_paired_benchmarks.py --language js`, set `JS_EXEC_BACKEND=ast`
in the environment. Its `--tier interp` option selects the Lambda Script
interpreter. Keep AUTO and MIR measurements separate.

### Archiving the binary (`test/benchmark/exe/`)

**The standard snapshot runner caches the binary automatically before the
benchmark begins.** The following remains useful for manual/direct runner use:

```bash
# omit .exe so broad test cleanup does not remove the archived binary
cp -p lambda.exe test/benchmark/exe/lambda-vN-<commit>
shasum -a 256 test/benchmark/exe/lambda-vN-<commit>   # record in MANIFEST.md
```

`test/benchmark/exe/` is **git-ignored** (~20 MB per binary) and carries a
`MANIFEST.md` recording each file's Result number, commit, size, checksum, and
whether its size matches that run's `_metadata.lambda_exe_size_bytes`.

Why this matters more than "avoiding a rebuild": **absolute timings are not
comparable across dates.** Measured between Result12 and Result13, every engine
— including untouched QuickJS and Node — shifted ~10%, and the QuickJS/Node
control moved 6%, which does not go away on a quiesced machine. Keeping the old
binary lets you A/B two snapshots *on one machine at one moment*, where that
offset cancels entirely.

That is not theoretical. Re-running `jetstream/richards.ls` against both
archived binaries back to back gave 303.4 ms (v12) vs 187.5 ms (v13) =
**1.62x**, matching the 1.60x control-adjusted figure derived from the matrix —
while neither absolute matched its own recorded value (356.7 / 203.6 ms).

Binaries embed no version or commit string, and Result12's recorded size
collides with five leftover `temp/lambda_*.exe` scratch builds, so a binary that
was not archived at run time is effectively unidentifiable afterwards. Archive
at run time or lose it.

To verify the exact command sequence and output pairing without running benchmarks:

```bash
python3 test/benchmark/run_standard_benchmarks.py --report-output test/benchmark/Overall_Result9.md --dry-run --typed
```

### Modes

The runner supports three benchmark modes via `-m/--mode`:

| Mode | Description | Default runs | Output file |
|------|-------------|:------------:|-------------|
| **time** (default) | Execution time, process wall time and peak RSS | 3 | `benchmark_results_v3.json` by default; snapshot runs use `benchmark_results_vN.json` |
| **memory** | Peak resident set size (RSS) only | 1 | `memory_results.json` |
| **mir-vs-c** | MIR Direct vs C2MIR port wall time and peak RSS | 3 | `temp/mir_vs_c_bench.csv` |

### Exploratory full run (all 6 suites × 6 engines)

```bash
python3 test/benchmark/run_benchmarks.py --typed
```

- Time mode requires `--typed` or `--legacy`; see [Choosing the Lambda variant](#choosing-the-lambda-variant-required-in-time-mode).
- Default: 3 runs per benchmark per engine, reports median.
- Timeout: 120 seconds per run.
- Results merged into `test/benchmark/benchmark_results_v3.json`.
- This direct command is useful for exploration, but checked-in result reports should use `run_standard_benchmarks.py` so build mode, profiling checks, engines, timeout, and report generation are consistent.
- Direct runs can also write a chosen JSON with `--results-output test/benchmark/benchmark_results_vN.json`.
- Add `--fresh` when a direct run should start from an empty JSON instead of merging into existing results.

### Filtering by suite, benchmark, or engine

```bash
# Run only JetStream suite
python3 test/benchmark/run_benchmarks.py -s jetstream --typed

# Run AWFY + BENG suites
python3 test/benchmark/run_benchmarks.py -s awfy,beng --typed

# Run the canonical nbody & richards rows (AWFY)
python3 test/benchmark/run_benchmarks.py -b nbody,richards --typed

# Combine: AWFY mandelbrot + nbody only
python3 test/benchmark/run_benchmarks.py -s awfy -b mandelbrot,nbody --typed

# Only MIR and Node.js engines
python3 test/benchmark/run_benchmarks.py -e mir,nodejs --typed

# 5 runs per engine instead of default 3
python3 test/benchmark/run_benchmarks.py -b deltablue -n 5 --typed
```

Filters use **case-insensitive substring matching**: `-b nbody` matches `nbody` in all suites.

### Memory profiling

The standard time run collects **peak resident set size (RSS)** from the same
process as each timing sample. The overall Markdown report adds a memory
section when those measurements exist. To inspect LambdaJS on one workload,
run the following commands with a release binary.

```bash
JS_EXEC_BACKEND=auto python3 test/benchmark/run_benchmarks.py --typed \
  -s larceny -b triangl -e lambdajs -n 3 --fresh --results-output temp/triangl.json
python3 test/benchmark/generate_memory_report.py temp/triangl.json temp/triangl-memory.md
```

Each peak covers startup, compilation, execution and any output checks until
exit. It measures process residency. It cannot isolate live heap bytes, add
up concurrent process trees or measure the macOS physical footprint. The
runner reaps each child with `wait4` and converts `ru_maxrss` from Linux
KiB or macOS bytes to bytes. Other platforms still report time and leave
memory unavailable. The runner now launches the engine directly. Allow for
the removed shell startup cost when comparing short wall times with earlier
rounds. The script timer still reads the same `__TIMING__` marker.

In time-mode JSON, `_status_detail[engine].samples` retains each launch's
`peak_rss_bytes`. The row's `_peak_rss_bytes[engine]` is the median of
available successful peaks. A failed run, a typed fallback or an unavailable
reading never contributes a zero. The two timers for Node.js and other
reference engines share a launch. The report shows each such peak once.
Lambda and LambdaJS have distinct launches for the pinned compiled and
default execution modes (D8.3.1, D8.4.2 and D8.4.5). On the standard run
`lambdajs` measures MIR and `lambdajs_e2e` measures AUTO. When comparing
versions, use the same tier and variant settings. `compare_results.py` lists
matched changes by suite, benchmark and launch mode, including the largest
relative increases and reductions.

### Reading the geometric means

The overall report puts execution time, wall time and peak RSS together at
the top. The memory report and terminal summary use the same RSS calculation.

- **Peak RSS geo mean** takes the geometric mean of the per-workload median
  peaks in bytes, then converts the result to MiB or GiB. Each workload
  has equal weight, regardless of its suite size or number of repetitions.
- **RSS / Node.js** and **RSS / C2MIR** take the geometric mean of the
  per-workload ratios `engine peak / reference peak`. Each reference
  is 1.00x in its own column. A ratio of 0.80x means
  20% less memory and 1.25x means 25% more. A row requires a positive,
  finite measurement for both engines. Time ratios use their own matched
  populations. Missing time or memory measurements can change coverage.
- **Lower / matched** counts strict wins out of the matched workloads for
  that reference. Ties count only in the denominator. For example, a
  workload without a C port can still contribute to the absolute mean and
  the Node.js comparison. The Lambda jq VM is a separate engine and never
  substitutes for the C2MIR port.

The suite and workload tables show ratios in parentheses, in Node.js then
C2MIR order when both are available. Execution and wall times use Node.js.
The standard benchmark includes both memory references. For a custom run,
select `--typed -e mir,c2mir,lambdajs,nodejs` to include all Lambda variants.
Check the maximum as well as the geometric mean to spot workloads whose
individual memory use could exceed a deployment limit.

### Standalone memory runs

For the standalone memory artifact with its original `_raw_bytes` format,
use memory mode.

```bash
# Peak RSS for all benchmarks (default 1 run)
python3 test/benchmark/run_benchmarks.py -m memory

# Peak RSS for AWFY only, 3 runs
python3 test/benchmark/run_benchmarks.py -m memory -s awfy -n 3
```

The standalone memory report accepts both JSON formats. Historical timing snapshots without peaks retain their original timing-only report.

### MIR Direct vs C2MIR comparison

```bash
# Compare MIR vs C2MIR for all suites (untyped only)
python3 test/benchmark/run_benchmarks.py -m mir-vs-c

# Include typed R7RS variants
python3 test/benchmark/run_benchmarks.py -m mir-vs-c --typed

# Only R7RS suite
python3 test/benchmark/run_benchmarks.py -m mir-vs-c -s r7rs --typed
```

Measures wall-clock time in microseconds. Only uses MIR and C2MIR engines.

### Choosing the Lambda variant (required in time mode)

Every benchmark has two Lambda sources: an untyped `<bench>.ls` and a typed
`<bench>2.ls`. The registry stores only the typed path; the untyped one is
**derived** by `mir_script_variants()` stripping the `2`. Time mode therefore
has to be told which of them to measure, and **it will not guess** — running it
without `--typed` or `--legacy` exits with an error.

```bash
# Recommended: measure BOTH variants
python3 test/benchmark/run_benchmarks.py -e mir --typed

# Legacy single-column run, for comparability with historical result files
python3 test/benchmark/run_benchmarks.py -e mir --legacy
```

| Flag | Scripts run | `mir` key holds | `mir_typed` key holds |
|---|---|---|---|
| `--typed` | `<bench>.ls` **and** `<bench>2.ls` | untyped time | typed time (or untyped fallback) |
| `--legacy` | `<bench>2.ls` only | **typed** time | absent |

Under `--typed`, typed columns fall back to the untyped value where no typed
source exists; the report generator renders that fallback with `*`.

> **Why the flag is mandatory.** This used to default to the `--legacy`
> behaviour, which timed the *typed* script and printed it under the **MIR-U**
> ("untyped") heading, writing it to the same `mir` result key that `--typed`
> uses for the *untyped* script. The `mir` key therefore meant different things
> depending on a flag nothing downstream inspected, so diffing a default-run
> JSON against a `--typed`-run JSON silently compared typed against untyped.
> Making the choice explicit removes the ambiguity; `--legacy` is retained only
> so existing `benchmark_results_vN.json` snapshots stay reproducible.

Time-mode runs record the choice in `_metadata`: `typed_variants`,
`legacy_variants`, and `mir_key_source` (a plain-language statement of which
script the `mir` key came from). Prefer reading `mir_key_source` over inferring
the variant from the presence of `mir_typed`.

Memory mode measures the Lambda registry path by default and accepts `--typed` for both variants. It uses the default Lambda tier and forced MIR for LambdaJS. In `mir-vs-c` mode, `--typed` includes typed R7RS variants.

### Listing and dry-run

```bash
# List all 72 canonical benchmarks across 8 suites
python3 test/benchmark/run_benchmarks.py --list

# Preview what would run without executing
python3 test/benchmark/run_benchmarks.py --dry-run -b nbody -e mir,nodejs --typed

# Run without saving results to JSON
python3 test/benchmark/run_benchmarks.py -b fib -s r7rs --no-save --typed
```

### CLI reference

| Flag | Description |
|------|-------------|
| `-m, --mode` | `time` (default), `memory`, or `mir-vs-c` |
| `-s, --suite` | Comma-separated suite filter (substring match) |
| `-b, --bench` | Comma-separated benchmark filter (substring match) |
| `-e, --engines` | Comma-separated engine filter: `mir,c2mir,go,lambdajs,quickjs,nodejs,python,julia` |
| `-n, --runs` | Number of runs per engine (default: 3 for time, 1 for memory) |
| `-t, --timeout` | Timeout per run in seconds (default: 120) |
| `--typed` | In time mode, run both MIR variants (`mir` = untyped, `mir_typed` = typed); in mir-vs-c mode, include typed R7RS variants. **Time mode requires this or `--legacy`** |
| `--legacy` | Time mode only: legacy single-column run — times ONLY the typed `<bench>2.ls` and reports it under the `MIR-U` heading. Kept for comparability with historical result files |
| `--list` | List all available benchmarks and exit |
| `--dry-run` | Show what would run without executing |
| `--no-save` | Don't write results to JSON/CSV |
| `--results-output` | Write time or memory results to a chosen JSON path |
| `--fresh` | Start from an empty result set instead of merge mode |

### Manual single-benchmark run

```bash
# Lambda MIR Direct
./lambda.exe run test/benchmark/r7rs/fib2.ls

# C2MIR native reference port (MIR's own C frontend, not a Lambda path)
python3 test/benchmark/run_c2mir_benchmarks.py --suite r7rs

# LambdaJS
./lambda.exe js test/benchmark/r7rs/fib2.js

# Node.js
node test/benchmark/r7rs/fib2.js

# QuickJS (needs wrapper — or use the auto-generated one in temp/)
qjs --std -m temp/qjs_fib2.js

# Python
python3 test/benchmark/r7rs/python/fib.py
```

### Prerequisites

| Dependency | Install |
|------------|---------|
| `./lambda.exe` | `make release` (must use release build for benchmarking) |
| `node` | [nodejs.org](https://nodejs.org/) — must be the pinned `v22.13.0` (see [Engines](#engines)) |
| `qjs` | `brew install quickjs` (macOS) |
| `python3` | Pre-installed on macOS/Linux |
| AWFY source (official Python harness or original JS wrappers only) | `ref/are-we-fast-yet/` (git submodule or clone); JS benchmark runs use checked-in bundles |
| JetStream source | `ref/JetStream/` (for Node.js JetStream benchmarks) |

> **IMPORTANT**: Never benchmark with a debug build. Always use `make release`.
> Both runners enforce this: `run_benchmarks.py` aborts (before any timing) when
> `LAMBDA_EXE` contains the `Running DEBUG build` banner. Note that
> `make test-lambda-baseline` overwrites `./lambda.exe` with a debug build, so
> rebuild with `make release` after a test pass.

---

## 6. Results and Reporting

### Data files

| File | Mode | Format |
|------|------|--------|
| `benchmark_results_vN.json` | time | Execution and wall times (ms), peak RSS (bytes) when available, metadata and status |
| `benchmark_results_v3.json` | time | Historical/default exec time result file for older direct runs |
| `memory_results.json` | memory | Peak RSS (MiB) and raw bytes per engine |
| `temp/mir_vs_c_bench.csv` | mir-vs-c | C2MIR vs MIR Direct (μs), time ratio and each median peak RSS in bytes |

`benchmark_results_vN.json` structure:

```json
{
  "_metadata": {
    "schema_version": 2,
    "mode": "time",
    "started_at": "2026-06-27T12:14:00",
    "engines": ["mir", "lambdajs", "quickjs", "nodejs"],
    "runs": 3,
    "timeout_s": 180,
    "lambda_commit": "...",
    "profile_check": "passed",
    "log_dir": "temp/benchmark_v9"
  },
  "r7rs": {
    "fib": {
      "category": "recursive",
      "mir": 1.96,
      "lambdajs": 10.8,
      "quickjs": 17.4,
      "nodejs": 1.64,
      "_status": {
        "mir": "ok",
        "lambdajs": "ok",
        "quickjs": "ok",
        "nodejs": "ok"
      }
    }
  }
}
```

Each engine value is the **self-reported exec time in milliseconds** (median of N runs). A value of `null` means no usable timing was recorded. The companion `_status` field records why when the current runner knows it, such as `timeout`, `exit_1`, `missing_file`, `wrapper_unavailable`, `wall_fallback`, or `ok`. Older results that were backfilled after the fact may use `not_recorded` for missing cells.

The direct runner defaults to **merge mode**: only the benchmarks you run are overwritten and existing results are preserved. Snapshot runs use `--fresh` through `run_standard_benchmarks.py` so a versioned `benchmark_results_vN.json` cannot accidentally inherit stale rows.

### Generate the report

```bash
python3 test/benchmark/gen_overall_result.py --output test/benchmark/Overall_Result9.md --title "Lambda Benchmark Results: Round 9"
```

Reads the selected benchmark JSON and writes a chosen `Overall_ResultN.md` with:
- Run metadata: current date, platform, Lambda commit hash, Node.js version (observed and
  pinned), and QuickJS version
- Per-suite tables for the selected engines
- Geometric mean time ratios against Node.js and peak RSS ratios against
  Node.js and C2MIR per suite and overall
- A single overall metric for current runner snapshots, because known duplicate workloads are filtered before execution
- Legacy deduplicated/raw overall metrics when reporting historical JSON files without runner policy metadata
- A Notable Results section with missing timings, largest LambdaJS/Node.js ratios, and LambdaJS wins
- The standardized JetStream per-file `runIteration()` workload note

`gen_result3.py` and `gen_result_doc.py` are historical generators for older report formats. Do not use them for new checked-in result snapshots.

### Pipeline summary

```
prepare scripts  →  run benchmarks  →  report
 (.ls + .js + .py)   run_standard_benchmarks.py   gen_overall_result.py
                          ↓                    ↓
              benchmark_results_vN.json   Overall_ResultN.md
              memory_results.json
              temp/mir_vs_c_bench.csv
```

---

## 7. Methodology Notes

- **Median of N runs** (default N=3 for time, N=1 for memory). The median filters outliers from GC pauses or system load.
- **Self-reported exec time** is the primary comparison metric. It isolates algorithmic performance from process startup overhead (~15–40 ms for Lambda/Node).
- **Wall-clock time** is also measured internally but exec time is preferred when available.
- **Fresh vs merge mode**: `run_standard_benchmarks.py` uses `--fresh` by default for checked-in snapshots. Direct `run_benchmarks.py` invocations remain merge-mode unless `--fresh` is passed.
- **Status metadata**: Time-mode JSON stores `_metadata` at top level and `_status` per benchmark row so missing timings can be distinguished from successful timings.
- **Snapshot logs**: Standard snapshot runs write logs to `temp/benchmark_vN/`. Logs are not committed, but they preserve build, profile-check, benchmark, and report-generation output for local diagnosis.
- **Canonical duplicate workloads**: The runner keeps one row for mandelbrot, nbody, richards, and deltablue from AWFY, and primes from Kostya. New snapshots therefore report one `Overall` population without a deduplication pass; historical JSON files without the runner policy metadata retain the legacy `Overall dedup`/`Overall raw` report.
- **Process-group kill**: The runner uses `os.setsid` + `os.killpg` for reliable timeout handling, ensuring child processes don't leak.
- **Timeout**: 120 seconds per run (configurable via `-t`). MIR-vs-C mode auto-raises to 300s.
- **QuickJS wrappers** are auto-generated in `temp/` and not committed.
- **AWFY Python harness**: AWFY Python benchmarks run via the official AWFY `harness.py` with per-benchmark class name mapping and iteration counts.
- **JetStream JS wrappers**: Auto-generated in `temp/` for LambdaJS, QuickJS, and Node.js. The standardized report path uses each file's own `Benchmark.runIteration()` count.
- **Known engine limitations**:
  - Forced LambdaJS AST runs reject unsupported units (**D8.4.2**). Keep failures visible and compare only successful pairs with matching outputs.
  - QuickJS: No `fs` module (fails BENG file-reading benchmarks), stack overflow on deep recursion (fails `ack`).
  - MIR: Some `.ls` benchmarks fail due to runtime issues (recorded as `---` in results).

---

## 8. Transpile Profiling

The transpile profiler measures **compilation overhead** — the time Lambda spends parsing, building the AST, transpiling to MIR, and generating native code — before any user code executes. This is distinct from the execution benchmarks above, which measure runtime performance.

### What it measures

The profiler breaks each script's compilation into 4 phases:

| Phase | What happens |
|-------|-------------|
| **Tree-sitter Parse** | Source text → concrete syntax tree (CST) |
| **AST Build** | CST → typed abstract syntax tree (includes import resolution) |
| **MIR Transpile** | AST → MIR intermediate representation (`transpile_mir_ast` + `MIR_link`) |
| **JIT Codegen** | MIR → native machine code (`jit_init` + `jit_gen_func`) |

Timing is captured via `LAMBDA_PROFILE=1`, which enables instrumentation in the Lambda runtime. Profile data is written to `temp/phase_profile.txt` as a TSV file, then parsed by the Python script.

### Script discovery

The profiler discovers scripts from two source categories:

| Category | Directories | Filter |
|----------|------------|--------|
| **Benchmark suites** | `test/benchmark/{awfy,r7rs,beng,kostya,larceny}` | `.ls` files with matching `.txt` expected output |
| **Gtest scripts** | `test/lambda/`, `test/lambda/{chart,latex,math,proc}` | `.ls` files with matching `.txt` expected output |

Scripts that require features not supported by MIR Direct are automatically skipped (e.g., object-related tests).

### Running the profiler

```bash
# Profile all scripts (benchmark + gtest)
python3 test/benchmark/profile_transpile.py

# Only benchmark suite scripts
python3 test/benchmark/profile_transpile.py -s benchmark

# Only gtest scripts
python3 test/benchmark/profile_transpile.py -s gtest

# Filter by script name (substring match)
python3 test/benchmark/profile_transpile.py -b fib,nbody

# 3 iterations per script (uses median)
python3 test/benchmark/profile_transpile.py -n 3

# Sort by transpile phase time
python3 test/benchmark/profile_transpile.py --sort transpile

# Show only top 20 slowest scripts
python3 test/benchmark/profile_transpile.py --top 20

# Also produce CSV output
python3 test/benchmark/profile_transpile.py --csv

# List all discovered scripts without running
python3 test/benchmark/profile_transpile.py --list
```

### CLI reference

| Flag | Description |
|------|-------------|
| `-s, --suite` | Comma-separated suite filter: `benchmark`, `gtest`, `awfy`, `r7rs`, `beng`, `kostya`, `larceny`, `lambda`, `chart`, `latex`, `math`, `proc` |
| `-b, --benchmarks` | Comma-separated script name filter (substring match) |
| `-n, --iterations` | Number of iterations per script (default: 1, uses median) |
| `--sort` | Sort by: `total` (default), `parse`, `ast`, `transpile`, `jit`, `name` |
| `--top` | Show only top N slowest scripts |
| `--csv` | Also produce CSV output alongside the Markdown report |
| `--timeout` | Timeout per script in seconds (default: 60) |
| `--list` | List all discovered scripts and exit |
| `--exe` | Path to lambda executable (default: `./lambda.exe`) |

### Report format

The report splits results into two sets:

- **Set 1: Standalone scripts** (modules == 1) — single-module timings that directly reflect each compilation phase. MIR Transpile typically dominates (~70%).
- **Set 2: Scripts with imports** (modules > 1) — multi-module timings where AST Build dominates (~80%) due to recursive import resolution. A "Modules" column shows how many modules were compiled.

Each set includes:
- Phase summary table (total, average, percentage)
- Per-suite breakdown table
- Per-script breakdown sorted by total time (descending)

### Output files

| File | Description |
|------|-------------|
| `temp/transpiling_result.md` | Full Markdown report (auto-generated) |
| `temp/transpiling_result.csv` | CSV export (when `--csv` is used) |
| `Transpile_Result.md` | Published report (copy from `temp/`) |
| `temp/phase_profile.txt` | Raw TSV profile data (transient, per-script) |

---

## 9. File Reference

| File | Purpose |
|------|---------|
| `run_standard_benchmarks.py` | **Canonical snapshot workflow**: clean release build, profiling-marker check, standardized engine matrix, optional report generation |
| `run_benchmarks.py` | **Unified runner**: 6 suites × 6 engines, time/memory/mir-vs-c modes |
| `gen_overall_result.py` | Generates current `Overall_ResultN.md` reports from a matching benchmark JSON |
| `profile_transpile.py` | **Transpile profiler**: compilation phase timing for all Lambda scripts |
| `gen_result3.py` | Historical generator for `Overall_Result3.md` |
| `summarize_benchmarks.py` | Prints summary tables to stdout |
| `benchmark_results_vN.json` | Versioned execution time results (ms per engine per benchmark) for checked-in snapshots |
| `benchmark_results_v3.json` | Historical/default execution time result file used by older direct runs |
| `memory_results.json` | Peak RSS memory results (MiB and raw bytes) |
| `Overall_ResultN.md` | Current generated result reports, created from matching `benchmark_results_vN.json` files |
| `Overall_Result3.md` | Historical Round 3 report |
| `Transpile_Result.md` | Transpile profiling report (standalone vs with-imports) |
| `awfy/awfy_helper.js` | AWFY timing wrapper for Node.js |
| `awfy/*_bundle.js` | Standalone AWFY bundles for LambdaJS/QuickJS |
| `_old/` | Archived previous runner scripts (for reference) |
