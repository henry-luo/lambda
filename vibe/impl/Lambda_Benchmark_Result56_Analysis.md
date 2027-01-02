# Result56 versus Result53–55

Analysis date: 2027-01-01. Runtime source: `b23d77fc0002746859e7e098c9decba4d9d882c9`.
This is a comparison of recorded release snapshots, not a fresh paired A/B.
The historical comparison used the original results. The [follow-up](#follow-up-on-the-v56-release) measures separate runtime changes.
Execution modes follow D8.3.1 and D8.4.2; no formal ruling changed.

Sources: [v53](../../test/benchmark/benchmark_results_v53.json),
[v54](../../test/benchmark/benchmark_results_v54.json),
[v55](../../test/benchmark/benchmark_results_v55.json), and
[v56](../../test/benchmark/benchmark_results_v56.json).
Derived per-row metrics and the analysis script are under
`temp/benchmark_v56_comparison/`.

## Aggregate movement

Each table row uses the same successful, positive `(suite, benchmark)` cells
across all four snapshots. Values are the geometric mean of per-benchmark
`v56 / baseline` timing ratios, expressed as percentage time changes.
Negative means faster. Failed, missing and zero-resolution cells are excluded;
the new spelling workload is excluded because older snapshots lack it.

| Mode | Shared rows | vs v53 | vs v54 | vs v55 |
|---|---:|---:|---:|---:|
| Lambda untyped JIT execution | 69 | -45.5% | -31.9% | +0.4% |
| Lambda typed JIT execution | 69 | -35.1% | -29.7% | -1.4% |
| Lambda untyped default, end-to-end | 67 | -18.7% | -9.1% | -39.8% |
| Lambda typed default, end-to-end | 68 | -15.8% | -14.6% | -30.9% |
| LambdaJS forced MIR, workload interval | 71 | +164.8% | +160.5% | +158.9% |
| LambdaJS default, end-to-end | 67 | -44.6% | -45.2% | -24.2% |

The default execution path improves substantially. JIT execution retains the
large gains made since v53/v54 but is approximately flat against the tuned v55
snapshot. Excluding Hashmap alone, JIT time falls 6.2% untyped and 9.7% typed
against v55, over 68 matched positive rows each.

## Largest regression: Lambda Hashmap

| Mode | v53 | v54 | v55 | v56 | v56 / v55 |
|---|---:|---:|---:|---:|---:|
| Untyped JIT | 72.440 ms | 71.939 ms | 44.250 ms | 4,784.770 ms | 108.1x |
| Typed JIT | 26.503 ms | 28.090 ms | 12.374 ms | 4,962.590 ms | 401.1x |
| Untyped default, end-to-end | 173.215 ms | 165.215 ms | 195.205 ms | 4,748.888 ms | 24.3x |
| Typed default, end-to-end | 127.343 ms | 119.163 ms | 151.452 ms | 4,555.768 ms | 30.1x |

Both current Lambda source SHA-256 values exactly match the source identities
stored with v55's tuned JIT cells. The typed v55 samples are
12.374, 12.318 and 12.495 ms; v56 samples are 4,962.590, 4,947.410 and
4,990.090 ms. Untyped samples likewise have no overlap. This is an open runtime
performance regression signal, not a changed benchmark workload or timer noise.
The responsible runtime change has not been isolated.

Other observed JIT regressions against v55 include untyped Richards
256.623 → 462.636 ms (+80.3%), untyped integer parsing 26.145 → 47.774 ms
(+82.7%), and typed matrix statistics 12.635 → 16.393 ms (+29.7%).
Richards and matrix-statistics Lambda sources also match the v55 source hashes.

## Improvements and LambdaJS split

- Typed Mandelbrot: 29.412 → 18.853 ms, 35.9% less time.
- Typed jq_tree: 1,547.200 → 1,050.220 ms, 32.1% less time.
- Untyped default Collatz: 1,109.092 → 157.206 ms, 85.8% less time.
- Typed default jq_records: 2,554.582 → 427.286 ms, 83.3% less time.
- LambdaJS jq_tree workload time: 466.867 → 172.594 s, 63.0% less time.

LambdaJS has a different result in the two modes: default end-to-end execution
improves, while forced-MIR workload timing regresses. AWFY's forced-MIR suite
geomean grows 15.86x against v55. Queens is the largest example:
0.474 → 265.467 ms (560.3x). The checked-in Queens bundle is byte-identical to
the v55 main snapshot's source commit. Compilation that happens inside the
timed workload contributes to these timings; they do not isolate warmed,
steady-state execution. Profiling is needed before attributing the slowdown
to generated execution, compilation, or a particular tier transition.

## Coverage and comparison limits

Three formerly passing Lambda variants now fail compiler validation on both
JIT and AUTO: untyped cube3d and navier_stokes (E228, S7.5.1v6), and typed splay
(E207 inout contract mismatch, S9.1.3v4). These are coverage losses rather than
timed slowdowns. All four auxiliary jq VM rows were already `exit_1` in v55;
their v56 validation failures are not new regressions. Diagnostic records are
retained in the v56 JSON.

The snapshots span October/November 2026 and January 2027. Platform strings
agree, but identical hardware is not established. Across matched JIT rows
outside AWFY, Node and native C2MIR controls are roughly 6–8% faster in v56.
After dividing each row by its control, Lambda JIT is about 6–8% slower
relative to those controls. Thus small absolute JIT gains are not evidence of
an equally large compiler improvement. The large Hashmap and forced-MIR JS
changes are far beyond that scale.

v55's JIT cells include separately merged tuning runs; its default-path cells
retain the earlier main snapshot. v56's AWFY Node cells were refreshed using
the checked-in bundles because the original external require wrappers did not
reliably match the adapted workloads. Node-normalized AWFY comparisons need
particular care. v52 is omitted from the headline table because its metadata
records concurrent `mediaanalysisd` CPU load during the matrix.

Only the v56 release archive is available in this checkout. A qualified v55
archive on the same host is needed for a causal paired comparison. Hashmap is
the first investigation priority, followed by forced-MIR JS profiling.

## Follow-up on the v56 release

The original snapshot above remains unchanged. The paired runs use the
archived v56 binary and a new release from the same checkout, with the same
scripts and host for each pair. The comparison uses three alternating pairs,
no warmups and medians in milliseconds. Process wall time includes startup
and any script warmup. These are targeted tests, so they do not establish
whole-suite changes.

### What changed

- **Hashmap** (S9.1.2, S9.1.3v4). The plain integer argument in
  `int_slot_set(hm.nexts, slot, hm.heads[bucket])` reads the borrowed root.
  The compiler therefore treated it as a possible container alias. The v56
  release copied the entire numeric array on all 90,000 inserts, moving
  64,878,480,000 bytes in the typed run. A direct Lambda procedure admits
  scalar arguments before its body can mutate a place. The shared AST now
  uses that contract to rule out aliasing. Container-valued siblings still
  require snapshots. The new test reproduces four unnecessary copies in four
  writes on v56 in JIT, AUTO and interpreter mode. The patched versions
  report zero. Both Hashmap variants report zero full array copies.
- **Imported functions** (D8.2.4, D8.3.1v3). Large imports used compact code
  for every function, even small loops. Moving the same integer parsing
  code into an entry module cut execution from about 47 to 27 ms. Release
  compilation now keeps guarded operations for loop functions within the
  existing inline cost limit. This spends more compile time on some imports.
- **LambdaJS** (D8.4.2). A diagnostic loop around Queens in one v56 process
  took 239 ms on first use and 0.4–0.6 ms per subsequent iteration. Private
  units generate machine code on demand. They now use the existing cold
  optimization budget for large functions at level 2. Guarded method inlining
  also stops at the existing register budget. Queens emits 25,428 MIR
  instructions, down from 29,009. The timing harness is unchanged.
- **Validation** (S7.5.1v6, S7.6.3v3, S9.1.3v4). Cube3d and Navier-Stokes
  propagate fallible operations. Typed Splay declares its mutable random
  state as `RngState` and propagates errors through rotations, traversal
  and updates. The same three corrected scripts pass on the archived release.
  Their work counts and output checks are unchanged.

### Paired Lambda JIT releases

| Workload | v56 execution | Patched execution | v56 wall | Patched wall |
|---|---:|---:|---:|---:|
| richards untyped | 458.30 | 368.11 | 500.52 | 414.97 |
| richards typed | 114.16 | 108.35 | 171.91 | 169.70 |
| parse_integers untyped | 47.03 | 25.48 | 139.38 | 113.85 |
| parse_integers typed | 26.93 | 21.97 | 81.06 | 74.94 |
| matrix_statistics untyped | 23.08 | 22.95 | 93.31 | 111.58 |
| matrix_statistics typed | 15.67 | 12.98 | 62.74 | 61.47 |
| formatted_output untyped | 95.96 | 70.89 | 234.86 | 205.97 |
| formatted_output typed | 41.40 | 37.26 | 119.41 | 113.73 |
| hashmap untyped | 4,781.84 | 40.59 | 4,888.96 | 152.54 |
| hashmap typed | 4,707.40 | 10.89 | 4,751.40 | 55.09 |

Hashmap AUTO untyped wall time fell from 4,680.71 to 127.04 ms.
Hashmap AUTO typed wall time fell from 4,502.31 to 92.86 ms.

### Paired LambdaJS releases under forced MIR

Across all 14 AWFY rows, geometric mean workload time fell 34.7%.
Across all 14 AWFY rows, geometric mean process time fell 25.0%.

| Workload | v56 execution | Patched execution | v56 wall | Patched wall |
|---|---:|---:|---:|---:|
| sieve | 9.21 | 8.95 | 21.99 | 21.62 |
| permute | 99.69 | 39.36 | 132.61 | 70.96 |
| queens | 250.60 | 61.35 | 304.23 | 100.01 |
| towers | 49.45 | 49.06 | 71.94 | 71.68 |
| bounce | 42.18 | 21.24 | 121.20 | 96.73 |
| list | 31.87 | 32.27 | 50.66 | 50.85 |
| storage | 16.99 | 9.38 | 91.08 | 80.69 |
| mandelbrot | 33.01 | 32.68 | 46.65 | 46.28 |
| nbody | 281.98 | 183.92 | 326.41 | 223.81 |
| richards | 446.04 | 306.54 | 507.05 | 365.17 |
| json | 298.57 | 225.02 | 482.58 | 382.94 |
| deltablue | 750.00 | 376.00 | 1,058.40 | 617.85 |
| havlak | 2,783.61 | 2,801.58 | 3,030.35 | 3,011.11 |
| cd | 1,189.76 | 691.72 | 1,428.86 | 916.40 |

### Remaining costs and verification

The largest tradeoff in this sample is untyped matrix statistics. Its timed
work barely changed and wall time increased 19.6%. The module also compiles
the new specialized loops on startup for workloads that never call them.
Typed matrix statistics improved 17.2% in the measured interval. Untyped
Richards improved 19.7% but remains above v55's 256.6 ms. Forced-MIR Queens
still pays first-call generation cost. List and Havlak workload medians
increased 1.3% and 0.6% respectively. Three pairs give little evidence about
changes that small.

The paired runner used to include the Text suite even with an AWFY filter.
The registry now honors suite filters by default. A fresh run limited to
the 14 AWFY rows supplies the JavaScript table. The Julia suite tests now
compare the successful computation across annotation and error propagation
differences and verify the complete generated JavaScript against the current
manifest profile. The old frozen Tune14 list lacks Julia rows.

The patched executable has SHA-256
`4fdc04f88adf0e6f469cb674bb38ed9607836a4c452cc28d8dfb6ff71491afaa`.
The local paired artifacts are `temp/v56_perf/lambda.json`, `auto.json`
and `js.json`. All 78 pairs had matching output after removal of the timer
and passed their script checks. The four auxiliary jq VM rows were outside
the tested population.

On the patched release, all 144 standard Lambda scripts matched their
expected output in both JIT and AUTO (288 checks). The 68 focused MIR
checks, six Julia harness tests and all 40,261 Test262 baseline cases passed.

## Matrix startup, Richards and LambdaJS first use

This second follow-up keeps the v56 snapshot and its timing boundaries
intact. The first patched release above is the control. Only the compiler
and recursion test changed during this pass.

### Why the timings changed

- **Matrix statistics** (D8.2.4, D8.2.6). The shared Julia module includes
  four workloads. Importing it generates code for all four. Inlining
  checked callees into compact wrappers repeated that work and lost the
  specialized array operations available at a kernel's own entry. Compact
  callers now reuse those entries. Closed kernels and calls forwarding
  mutable arguments remain eligible for inlining. Where a specialized
  entry exists, its checked fallback uses compact code.
- **Richards** (D8.3.1v3, S9.1.3v4). Several short procedures take a
  mutable record and repeatedly access its fields. The size of the import
  pushed them onto the generic path even though each procedure was small.
  Release builds retain guarded operations for these procedures within the
  existing function cost limit. The compiler checks ownership of each
  member access in the same indexed scan it uses for call sites.
- **LambdaJS** (D8.4.2, D8.2.6, S7.11.4). With lazy native generation,
  expanding branching recursive methods repeats the code for all nested
  dispatch guards on first use. The compiler keeps the original call for
  such methods and still permits one expansion for a simple recursive
  method. The default optimization level for private units with classes
  uses the existing cold compilation policy. Shared code keeps its prior
  policy. The extended `BoundedMethodRecursion` test checks the emitted
  calls, stack guards and results for both shapes.

An experiment also prevented inlining methods with multiple computed
property accesses. It saved more startup time but slowed repeated Queens
and Permute calls by about 14% and 18%. The final implementation retains
those inlining opportunities.

### Nine runs per release

Each row rotates the order of archived v56, the previous patch and the
final release. Each invocation is a fresh process. All samples had a
passing script check and matching output after removing the timer. Times
are medians in milliseconds. Lambda uses forced JIT and LambdaJS uses
forced MIR (D8.3.1v3 and D8.4.2).

| Workload | v56 execution | Previous execution | Final execution | v56 wall | Previous wall | Final wall |
|---|---:|---:|---:|---:|---:|---:|
| Matrix statistics untyped | 23.08 | 22.72 | 21.18 | 94.13 | 110.73 | 93.24 |
| Matrix statistics typed | 15.83 | 13.11 | 13.22 | 62.61 | 60.62 | 58.26 |
| Richards untyped | 463.30 | 372.36 | 226.72 | 502.03 | 419.74 | 298.78 |
| Richards typed | 114.14 | 108.04 | 83.92 | 171.37 | 168.57 | 157.54 |
| LambdaJS Queens | 252.07 | 61.15 | 31.30 | 306.35 | 101.07 | 61.11 |
| LambdaJS Permute | 101.38 | 40.84 | 19.34 | 134.84 | 73.20 | 42.09 |
| LambdaJS Sieve | 9.08 | 9.15 | 4.55 | 21.67 | 22.08 | 16.02 |
| LambdaJS List | 32.40 | 32.64 | 16.98 | 50.79 | 51.30 | 33.64 |

Untyped matrix wall time fell 15.8% from the previous patch and is
within 1% of archived v56. The final release's first launch took 466.64 ms
and remains in the sample. Its timed work stayed between 21.0 and 21.5 ms
across all nine runs. The two Richards execution medians are 11.7% and
14.7% below the historical v55 results of 256.623 and 98.349 ms. The v55
binary was unavailable for a paired comparison.

The v55 Queens workload took 0.474 ms with eager generation. Commit
`e48fd66c6` switched private units to lazy generation, so the measured
interval now includes compilation on first use. In a separate diagnostic
that ran the timed body six times in each of five processes, the median
of the 25 subsequent calls was 0.406 ms for Queens, down from 0.417 ms.
Permute went from 0.863 to 0.890 ms, Sieve from 0.073 to 0.076 ms and
List from 0.436 to 0.443 ms. The main benefit is on first use.

### Supporting measurements

Separate profiling runs recorded 3,206,000 `it2d` conversions in untyped
matrix statistics before this pass and 4,000 after. Untyped Richards
generic member lookups fell from 6,992,450 to 1,280,050 and
`cow_capture_value` calls from 10,162,950 to 1,250. Queens MIR volume fell
from 25,428 instructions to 20,050. Permute fell from 18,320 to 12,977.

Across all 14 forced-MIR AWFY rows, three alternating pairs gave a 23.4%
reduction in geometric mean workload time and a 15.8% reduction in wall
time against the previous patch. JavaScript Richards was nearly unchanged
at 316.13 ms versus 313.11 ms. The largest increase was 1.1% for DeltaBlue
workload time. Three pairs cannot resolve differences this small.

Five pairs in AUTO mode showed little change in wall time. Untyped matrix
statistics went from 159.02 to 159.60 ms and untyped Richards from 405.02
to 408.11 ms. Typed Richards went from 254.31 to 245.36 ms. Queens went
from 52.04 to 51.97 ms. Five forced-JIT pairs for other workloads in the
Julia module showed wall time falling 23.1% for iteration pi sum, 14.0%
for integer parsing and 6.8% for formatted output. Both Hashmap variants
retained their earlier gains.

### Verification and reproducibility

A second comparison after the correctness runs checked whether the initial
matrix launch outlier affected the conclusion. Over 15 fresh processes per
binary, median untyped matrix wall times were 95.67 ms for archived v56,
112.99 ms for the first patch and 93.52 ms for the final patch. The final
range was 92.07–111.99 ms.

All 144 Lambda scripts matched their golden outputs in JIT and AUTO.
The 68 focused Lambda compiler tests, six Julia harness tests and 40,261
Test262 baseline cases passed. All 122 JavaScript optimization tests passed
on the trace-enabled host. The 22 tuning tests also passed with emission
checks targeting the release binary. Timing runs used only release builds.

The final release SHA-256 is
`1cf223707e5bec79537a54d2fcbe225855398bce3437c202e5a611edadd90a9a`.
Local raw measurements in `temp/v56_perf2/` are `confirm.json`,
`recheck.json`, `adjacent.json`, `awfy.json` and `auto.json`. Their keys
`v56`, `before` and `d` identify the archived release, first patch and
final patch respectively. The local `confirm.sh` uses the repository's
paired runner with strict timing and matching output checks.
