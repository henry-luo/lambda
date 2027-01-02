# Result56 typed Lambda performance

2027-01-01 · Darwin arm64 · Result56 analysis and P1–P5 release comparison

The [implementation follow-up](#implementation-follow-up)
records the compiler changes, guard conditions, release comparisons and
remaining regressions. The original analysis and annotation probes below
describe the starting point.

**Initial recommendation.** Controlled
experiments recovered most of the typed penalty in Base64, Fast Diff and
Navier-Stokes. For default execution, start with type binders in frequently
called functions. For the largest gap to C2MIR, focus on array indexing in
Text Search. Keep the benchmark sources and the original snapshot fixed
while testing compiler changes.

## What v56 measured

[Result56 JSON](../../test/benchmark/benchmark_results_v56.json) records
three runs per cell on release `b23d77fc00`. Ratios use unrounded positive
medians from successful cells. A value below 1 means typed Lambda was faster.
Each benchmark has equal weight in the geometric mean.

| Time measured | Reference | Pairs | Typed faster | Tied | Typed slower | Typed / reference |
|---|---|---:|---:|---:|---:|---:|
| Forced JIT workload | C2MIR | 69 | 24 | 0 | 45 | 1.824× |
| Forced JIT workload | Untyped JIT | 68 | 52 | 3 | 13 | 0.630× |
| AUTO process wall | C2MIR process wall | 70 | 47 | 0 | 23 | 0.740× |
| AUTO process wall | Untyped AUTO | 69 | 58 | 0 | 11 | 0.731× |

The [published report](../../test/benchmark/Overall_Result56.md) counts
70 matched C2MIR workload cells. Its geometric mean drops the zero typed
`sumfp` measurement, leaving 69 positive ratios. Spelling lacks a C port
and typed Splay failed. Untyped Cube3D and Navier-Stokes also failed in
v56. These exclusions differ by comparison. AUTO includes startup,
interpretation and promotion under D8.3.1v3. C2MIR runs separate C ports
through MIR's C frontend. Its wall time includes the C toolchain.

| Suite | C2MIR pairs | Typed / C2MIR | Untyped pairs | Typed / untyped |
|---|---:|---:|---:|---:|
| R7RS | 9 | 0.74× | 9 | 0.83× |
| AWFY | 14 | 3.27× | 14 | 0.45× |
| BEng | 8 | 1.22× | 8 | 0.79× |
| Kostya | 7 | 1.56× | 7 | 0.67× |
| Larceny | 11 | 1.06× | 11 | 0.73× |
| Julia | 4 | 3.71× | 4 | 0.64× |
| Text | 11 | 1.27× | 12 | 0.56× |
| JetStream | 5 | 17.33× | 3 | 0.63× |

The median typed/C2MIR workload ratio was 1.48×. Of 69 positive pairs,
28 were at least 2×, 16 at least 5× and six at least 10×. AWFY is the
clearest systematic gap. Typed beat untyped on all 14 rows and trailed
C2MIR on all 14, though Mandelbrot differed by just 0.009 ms.

**Hashmap distorts the average.** Its archived 4,962.59 ms versus
2.62 ms was 1,892×. The [previous fix](Lambda_Benchmark_Result56_Analysis.md#follow-up-on-the-v56-release)
removed repeated copies. The patched release now measures 10.37 ms typed
versus 37.99 ms untyped. Excluding Hashmap from both sides of the archived
comparison gives 1.65× over 68 rows. Excluding the four jq rows as well
gives 1.87× over 64. Lambda implements those queries directly, while
[C2MIR executes a jq VM](../../test/benchmark/text/c2mir/jq_core.h).
The same outputs can involve different work. Neither sensitivity check
estimates a new full-suite run.

## Where C2MIR leads

The following five rows account for 84.7% of the 3,412 ms summed positive
gaps after excluding Hashmap. Each row contributes one median workload.
This ranks milliseconds within this suite, without weighting by production
frequency or counting faster rows as offsets.

| v56 workload | Typed ms | C2MIR ms | Ratio | Extra ms | First experiment |
|---|---:|---:|---:|---:|---|
| text_search | 1,492.69 | 436.72 | 3.42× | 1,055.97 | Prove index ranges across nested loops |
| jq_mix | 1,857.05 | 958.30 | 1.94× | 898.75 | Time each of the 27 filters separately |
| havlak | 427.72 | 54.27 | 7.88× | 373.45 | Reuse checked record paths and measure temporary allocations |
| prettier_ast | 362.42 | 36.86 | 9.83× | 325.56 | Specialize known document fields and measure builder allocations |
| triangl | 284.41 | 49.40 | 5.76× | 235.01 | Propagate constant array element ranges through indirect indexes |

### Proposed compiler work in priority order

1. **Keep typed array reads in native scalar registers.** Compare
   `array_read_values`, `admit` and `narrow_dense_locals` in
   [mir_lower.cpp](../../lambda/runtime/mir/mir_lower.cpp). The latter
   skips declared locals in its inferred narrowing passes and separately
   handles fallible declarations. Check where facts diverge between
   `var b: int = bytes[i]` and its inferred equivalent. Carry a proven
   in-bounds element type to the declared local and through loop updates.
   Retain checked execution for unproven accesses, errors and changed
   carriers (D4.2.4, D4.2.6, D2.5.2, S7.1.1v3, S7.1.3v3). Verify that
   repeated checks disappear from the fast loop. Annotation probes below
   isolate the trigger, while the precise compiler pass still needs tracing.
2. **Avoid redundant work at hot call boundaries.** In AUTO, the
   `interp_binding` path in `direct_call` builds an argument array and
   calls `fn_call_borrowed_into`. First avoid constructing a type environment
   for a single binder proven unobservable after ordinary admission. Preserve
   selection when the name is read, repeated, referenced by another contract
   or otherwise observable (S11.4.8v2). Then investigate direct edges within
   promoted clusters for tiny leaf functions. Retain the boxed entry at
   every cross-tier boundary (D7.3.1, D7.3.2, D8.3.2, D8.3.3).
3. **Extend range proofs across nested loops.** The emitted MIR for
   [naive_search](../../test/benchmark/text/text_search2.ls) retains
   overflow branches, storage guards and bounds checks in the inner
   comparison. For nonnegative starts, prove from the two loop tests that
   `position + offset < len(text)`. Hoist stable array checks and reuse
   the sum. Check KMP fallback indexes separately. For
   [Triangl](../../test/benchmark/larceny/triangl2.ls), prove that the
   three unchanged move tables map 0–35 into 0–14. Invalidate these facts
   on mutation. Both profiles show few runtime helpers in the inner loops,
   so compare emitted branches and machine-code samples before expanding
   this optimization (D8.2.5, D8.2.6, D3.2.1).
4. **Reduce repeated record checks, copies and allocations.** Havlak
   recorded 1.15M typed map allocations, 931k write preparations and 849k
   path lookups. Prettier recorded 2.76M typed map allocations and 3.00M
   generic member reads. Separate external JSON access from stable `Doc`
   access. Reuse exact offsets only for verified layouts, and test local
   construction without intermediate maps for nonescaping values. Include
   CD (11.01×), DeltaBlue (15.11×), Microdiff (13.36×) and Richards
   (5.48× in v56) as controls. Preserve snapshots and exact GC roots
   (D3.4.5, D4.2.5, D4.2.6, S9.1.3v4).
5. **Optimize string building and profile jq separately.** Base64
   (16.32×) made 333,300 `fn_strcat5` calls in both variants. Julia
   integer parsing (14.35×) made 1.68M calls each to `fn_chr` and
   `fn_strcat` including warmup. Test appending proven ASCII directly to
   a private builder with one final freeze, and reuse a single quotient
   for decimal extraction where integer semantics allow. Keep Unicode,
   escaping strings and null-sink writes covered. For jq_mix, isolate
   458,752 intentional raise/catch operations from array construction and
   traversal before choosing an optimization. Preserve the caught message
   and error location. Helper counts alone cannot attribute elapsed time.

## Which typed programs lost to untyped?

I reran every v56 loss on the [patched release](Lambda_Benchmark_Result56_Analysis.md#matrix-startup-richards-and-lambdajs-first-use)
with SHA-256 `1cf223707e5bec79537a54d2fcbe225855398bce3437c202e5a611edadd90a9a`.
Each pair used fresh processes with alternating order, 6 pairs per Text
case and 12 elsewhere. All 612 runs across 29 comparisons, including
the five extra JIT checks below, matched the corresponding golden
output after timer removal. Profiling was separate. A positive penalty
means typed took longer. Pair counts show consistency, not a significance
test. No C2MIR cells were remeasured.

### Forced JIT workload time

| Workload | v56 typed penalty | Repeat typed ms | Repeat untyped ms | Repeat penalty | Slower pairs |
|---|---:|---:|---:|---:|---:|
| jetstream/hashmap | +3.7% | 10.3665 | 37.9945 | -72.7% | 0/12 |
| text/jq_records | +7.5% | 305.6370 | 285.9510 | +6.9% | 6/6 |
| text/jq_tree | +1.2% | 925.1240 | 883.1165 | +4.8% | 6/6 |
| text/spelling | +1.2% | 448.1270 | 451.4350 | -0.7% | 2/6 |
| text/fast_diff | +5.5% | 37.2865 | 35.2405 | +5.8% | 6/6 |
| kostya/base64 | +27.8% | 7.2805 | 5.7330 | +27.0% | 12/12 |
| jetstream/crypto_sha1 | +7.2% | 20.1165 | 18.9520 | +6.1% | 11/12 |
| larceny/puzzle | +3.6% | 3.7095 | 3.6495 | +1.6% | 7/12 |
| r7rs/mbrot | +5.6% | 0.4015 | 0.3765 | +6.6% | 11/12 |
| larceny/divrec | +2.0% | 0.7940 | 0.7465 | +6.4% | 7/12 |
| r7rs/fibfp | +0.8% | 0.4835 | 0.4795 | +0.8% | 5/12 |
| larceny/ray | +3.8% | 0.1050 | 0.1035 | +1.4% | 10/12 |
| r7rs/cpstak | +2.2% | 0.1220 | 0.1230 | -0.8% | 5/12 |

Five v56 JIT cases had all typed samples above all untyped samples.
They were Hashmap, Base64, jq_records, crypto_sha1 and mbrot. Hashmap
now wins decisively. Spelling and cpstak also reversed in the repeat.
For fibfp, divrec and puzzle, rerun longer batches before changing any
code. For ray the repeated median difference was 1.5 microseconds.
Use a larger batch of the same computation to separate timer precision
from call overhead.

### AUTO process wall time

| Workload | v56 typed penalty | Repeat typed ms | Repeat untyped ms | Repeat penalty | Slower pairs |
|---|---:|---:|---:|---:|---:|
| text/three_way_merge | +22.6% | 4182.8861 | 3524.2456 | +18.7% | 6/6 |
| jetstream/crypto_sha1 | +38.1% | 159.0640 | 119.8850 | +32.7% | 12/12 |
| text/jq_records | +8.6% | 409.3929 | 381.5637 | +7.3% | 5/6 |
| text/jq_tree | +0.6% | 1060.9669 | 1003.8339 | +5.7% | 5/6 |
| kostya/brainfuck | +6.8% | 75.1859 | 71.1332 | +5.7% | 9/12 |
| julia/iteration_pi_sum | +7.6% | 23.5026 | 21.7233 | +8.2% | 12/12 |
| awfy/queens | +12.2% | 12.9741 | 11.0222 | +17.7% | 12/12 |
| r7rs/ack | +4.1% | 30.5997 | 29.2085 | +4.8% | 10/12 |
| beng/pidigits | +8.4% | 7.0726 | 6.5901 | +7.3% | 11/12 |
| awfy/mandelbrot | +1.4% | 29.6648 | 28.9131 | +2.6% | 12/12 |
| r7rs/sum | +2.9% | 7.3790 | 7.0670 | +4.4% | 10/12 |

Three-way merge is the first AUTO target. It already wins under forced
JIT. For the small AUTO losses, split process startup, interpreter time,
promotion and compiled execution before changing thresholds. Compare
Queens and Ack with synchronous promotion for diagnosis. For Brainfuck
count dispatches and checked tape accesses. For iteration_pi_sum verify
that the compiled numeric loop is reached early enough. Preserve
counter-driven promotion (D8.3.2).

### Additional forced-JIT pairs

The repaired JetStream rows expose two more cases. Splay took 218.91 ms
typed versus 182.65 ms untyped (+19.9%). Navier-Stokes took 96.60 versus
80.69 ms (+19.7%). Typed lost all 12 pairs in both. Cube3D won at 3.15
versus 12.96 ms. Julia integer parsing won at 20.79 versus 24.05 ms,
and formatted output at 34.83 versus 66.30 ms.

## Diagnostic experiments and acceptance tests

These are isolated edits to temporary copies on the same release. Each
reported variant passed the original output check. Work counts and timing
boundaries stayed fixed. The aim is to recover the faster behavior while
keeping the original typed contracts. No runtime, benchmark or official
result was changed.

| Probe | Original ms | Variant ms | What changed |
|---|---:|---:|---|
| Base64, 15 runs | 7.562 | 5.986 | Infer only the local byte reads `b0`, `b1`, `b2` |
| Fast Diff, 10 runs | 38.365 | 34.441 | Infer only `down` and `across` in the LCS loop |
| Navier-Stokes, 10 runs | 97.614 | 81.499 | Infer only `last_x` in `lin_solve` |
| Navier-Stokes, 10 runs | 97.614 | 68.045 | Infer scalar `var` locals throughout the solver |
| mbrot, 15 runs | 0.401 | 0.378 | Infer the matrix local and matching mutable parameter |
| Three-way merge AUTO, 4 runs | 4,306.16 | 3,128.52 | Keep `string[]` on `word_at` and omit only `as W` |

- **Negative controls.** Inferring Base64's lookup table or the row
  indexes in Navier-Stokes barely moved the median. Changing only solver
  return annotations also had little effect. Untyped mbrot with the typed
  matrix comprehension took 0.374 versus 0.377 ms. Fast Diff compares
  strings in the untyped program and integer arrays in the typed program.
  The within-typed experiment isolates a narrower issue than that source
  comparison.
- **Three-way merge.** The `word_at` wrapper made 30,845,745
  `lambda_type_check_env_status` calls. Omitting the unused binder removed
  every one of those checks, with about 30.84M wrapper calls still present.
  Removing only `as B` on `merge_lines` changed 4,280.55 to 4,290.29 ms.
  Include tests where a binder is referenced in a return contract or read
  in the body to prevent unsound elimination (S11.4.8v2).
- **jq_tree and jq_records.** The typed `jq_bump_scalars` wrapper alone
  made 5,504,982 capture calls. The entire untyped run made 917,566.
  Separate scalar captures from container snapshots on recursive calls.
  In Records, the `jq_slice_start` and `jq_slice_end` wrappers accounted for
  600,975 conversions to native integer values. Investigate exact direct
  calls for imported helpers with a complete argument proof, and keep the
  boxed fallback for other inputs (D7.3.1, D7.3.2, S9.1.3v4).
- **Splay.** Of 1,018,655 checked map writes, 990,659 came from
  `splay_node` and its two rotation helpers. Reuse verified nullable child
  layouts where valid, checking null transitions and preserving aliases
  before direct writes. Test shared subtrees, invalid writes and forced GC.
- **crypto_sha1.** Typed execution recorded 651,851 stack checks versus
  19,876 untyped, plus 251,625 preplanned checked array writes. Inspect
  the general compiler's small scalar call and typed array-store decisions.
  For AUTO, count boxed calls across promoted units. Keep arithmetic,
  error propagation and real stack guards intact (D2.5.2, D8.3.3).

For each proposed fix, compare unchanged scripts on two release binaries
in alternating order. Require matching outputs, a drop in the targeted
counter or generated branch count, and a repeatable improvement in the
relevant time metric. Check the other metric and untyped controls for
regressions. Repeat the full suite with fresh C2MIR measurements before
publishing a new aggregate.

The local analysis directory `temp/v56_typed/` contains `comparison.csv`
for all 72 rows, raw `pairs.json`, diagnostic profiles and probe results.

## Implementation follow-up

The largest typed workload reductions were Julia integer parsing (38.7%),
Navier–Stokes (35.8%), Base64 (24.9%), Splay (17.3%) and Text Search
(6.4%). AUTO three-way merge saved 1.03 seconds of process time. The
confirmation runs found two small AUTO process regressions, 0.82 ms in
Base64 and 0.56 ms in Fast Diff.

This follow-up compares the release immediately before P1–P5 with a
release containing all five changes. Both use the same checkout of
`c3d9e3719`, Darwin arm64, the release build with full LTO, and unchanged
benchmark programs, work counts, timers and output files. Result56 remains
the historical snapshot. Its C2MIR times were not refreshed.

### Changes and limits of the proofs

1. **Array reads.** In short loop blocks, stage independent primitive
   reads for private typed locals once. When all are present, consumers
   can use their integer, float or boolean registers. On absence, use
   those same values for ordinary admission in source order. This keeps
   the distinction between null on a missing read and an error stored by
   a failed declaration (S7.1.1v3, S7.7.2v2, D4.2.4, D2.5.2).
   For a carried scalar such as Navier–Stokes' `last_x`, the existing
   loop guard can now cover several indexes that each advance by one
   after the last access. Check both endpoints before running the loop
   and publish the final scalar once. Conditional updates, changing
   strides and writes through other aliases require separate proofs.
   The fallback uses boxed helpers and retains the integer success type
   for later lookups. Compiling a second speculative graph here increased
   Base64 AUTO process wall time by 13.8% in an intermediate build.
2. **Binder selection.** The private, read-only, single-site array proof
   now applies to promoted definitions. Resolve the original lexical
   owner across the compiler's shallow copy. Keep ordinary admission at
   the boxed boundary. Body and return references, repeated selections
   and captured binders still require the environment (S11.4.8v2,
   D8.3.3). The existing capture test also exposed a control failure in
   the interpreter. Capturing `W` now reads its selection, and an inner
   function reads its closure slot before looking for a local selection.
3. **Scan bounds.** Guard a short-circuit integer array comparison with
   a single forward or reverse unit step. Check the array carriers,
   endpoints and invariant offsets before the loop. Constraining two
   nonnegative operands to half the finite integer range proves their
   sum fits. The original comparison still handles special integer values.
   Negative starts and failed proofs use the checked loop (S7.1.1v3,
   D2.5.2, D8.2.6). KMP's data-dependent jumps and Triangl's indirect
   move tables need different proofs.
4. **Record reads and writes.** Defer loading a name until a checked
   write needs it. An admitted nullable child can use its pointer lane,
   including a null replacement. Shared owners still detach through the
   resolved COW writer. The checked runtime reuses a field only for the
   exact prepared layout, with normal lookup after key normalization
   or a shape change (D3.4.5, D3.4.6, D4.2.5, S9.1.3v4). Compact
   captures skip tagged scalars. Generic external JSON reads and
   allocation of escaping records still use their existing paths.
5. **Text construction.** A consuming string assignment of the form
   `s = s ++ chr(code)` evaluates the operands once. The first short
   ASCII append reserves 16 bytes. Subsequent ASCII bytes can use a
   private, unborrowed buffer with space for the terminator. Escaping
   prefixes still freeze. Unicode, invalid code points and errors use
   the existing character conversion and join behavior (S10.6.1v3).
   The change does not rewrite decimal division or jq exception handling.

### Validation and mechanism checks

- The [regression fixture](../../test/lambda/mvp/mir_mvp_typed_hot_paths.ls)
  and its golden cover present and absent reads, a carried float, a zero-trip
  loop, negative and very large scan offsets, reverse comparison, shared and
  cleared nullable children, rejection without publication, a return binder,
  escaped prefixes, embedded NUL, Unicode and an invalid code point.
  The interpreter and JIT of the control agreed on the expected output.
  The [MIR tests](../../test/benchmark/test_lambda_mir_mvp.py) check
  interpreter, forced early promotion and JIT, including forced collection
  with poisoning and a seeded collection schedule. The separate binder case
  checks captured and repeated selections and invalid arguments.
- The candidate passed 69 focused MIR tests and 447 selected Lambda GTests.
  For each of the 72 benchmark names, both scripts matched their goldens in
  forced JIT and AUTO, including the timing marker (288/288). The complete
  multi-component baseline was outside this focused run.
- In a separate unprofiled MIR dump, the first `b64_encode` five-part append
  had three deferred type-check call sites before it in the control and
  none in the candidate. The slow arm remains. The full function grew from
  2,682 to 2,833 MIR lines. The first backedge containing indexed loads in
  `naive_search` went from 15 jumps/branches and three call sites to three
  branches and zero calls. In `lin_solve`, the first loop containing a
  floating multiply went from four generic index call sites to zero.
  These counts describe the static MIR in each region.
- Execution profiles were separate from timed runs. Counts below include
  benchmark warmup. AUTO promotion timing can move the exact call count.

| Workload | Helper or operation | Control | Candidate |
|---|---|---:|---:|
| AUTO three-way merge | `lambda_type_check_env_status` | 30,857,442 | 0 |
| AUTO three-way merge | Boxed `word_at` entries | 30,846,462 | 30,846,214 |
| Splay | `lambda_map_set_checked` | 1,018,655 | 11,999 |
| Splay | `map_set_cow_resolved` | 0 | 933,020 |
| Julia parsing | Separate `fn_chr` and `fn_strcat` | 1,683,958 each | 0 |
| Julia parsing | `fn_strcat_chr` | 0 | 1,683,958 |
| Julia parsing | `fn_string_freeze` | 200,000 | 200,000 |
| jq_tree | `cow_capture_value` | 5,505,034 | 4,587,527 |
| jq_mix | `lambda_raise_operand` and `lambda_error_stamp_site` | 458,752 each | 458,752 each |

### Matched release measurements

Control SHA-256 starts with `3ff8e1df4888`, candidate with `937a133293ac`.
Each pair ran the same script in two fresh processes, alternating which
binary ran first, using
[`run_once`](../../test/benchmark/run_paired_benchmarks.py). Every timed
sample was checked against the original golden with the timing line removed.
The reported change is the ratio of medians minus one. A negative change is
faster. Wins count pairs where the candidate took less time. Small differences
with split pairs are inconclusive. The tables report selected workloads only. Script names
are relative to `test/benchmark/` with the `.ls` extension omitted. A final
`2` identifies the typed variant. All times are milliseconds.

The main comparison has 280 pairs. A separate 64-pair confirmation below
checks small AUTO regressions. In total, 688 timed runs matched the
original goldens. The workspace retains the samples, script hashes and
full executable hashes in `temp/p15/paired-results.json`.

#### Typed scripts under forced JIT

| Script | Control workload ms | Candidate workload ms | Change | Wins | Wall change |
|---|---:|---:|---:|---:|---:|
| `kostya/base642` | 7.970 | 5.985 | -24.9% | 11/12 | -3.4% |
| `text/fast_diff2` | 40.250 | 40.099 | -0.4% | 6/12 | +0.6% |
| `jetstream/navier_stokes2` | 103.709 | 66.560 | -35.8% | 12/12 | -18.5% |
| `julia/parse_integers2` | 22.003 | 13.492 | -38.7% | 12/12 | -19.0% |
| `jetstream/splay2` | 229.495 | 189.727 | -17.3% | 11/12 | -13.1% |
| `awfy/richards2` | 85.033 | 84.079 | -1.1% | 10/12 | -0.2% |
| `awfy/cd2` | 146.709 | 147.906 | +0.8% | 4/12 | +0.3% |
| `awfy/deltablue2` | 15.715 | 15.790 | +0.5% | 6/12 | +0.2% |
| `julia/matrix_statistics2` | 13.149 | 13.013 | -1.0% | 9/12 | -1.2% |
| `text/text_search2` | 1,492.755 | 1,397.070 | -6.4% | 6/6 | -6.5% |
| `awfy/havlak2` | 425.141 | 424.935 | 0.0% | 2/6 | +0.2% |
| `text/prettier_ast2` | 363.337 | 366.707 | +0.9% | 2/6 | +1.2% |
| `text/microdiff2` | 28.491 | 28.642 | +0.5% | 3/6 | -1.2% |
| `text/jq_tree2` | 962.058 | 975.792 | +1.4% | 2/6 | +1.2% |
| `text/jq_records2` | 329.139 | 327.964 | -0.4% | 4/6 | -0.2% |
| `text/jq_mix2` | 1,840.835 | 1,848.735 | +0.4% | 2/6 | +0.6% |
| `larceny/triangl2` | 288.133 | 284.985 | -1.1% | 4/6 | -1.1% |

#### AUTO process wall time

| Script | Control wall ms | Candidate wall ms | Change | Wins | Workload change |
|---|---:|---:|---:|---:|---:|
| `text/three_way_merge2` | 4,270.476 | 3,245.133 | -24.0% | 4/4 | -24.1% |
| `kostya/base642` | 28.789 | 29.248 | +1.6% | 2/8 | -6.6% |
| `text/fast_diff2` | 62.459 | 63.287 | +1.3% | 0/8 | +1.2% |
| `jetstream/navier_stokes2` | 406.252 | 374.892 | -7.7% | 8/8 | -7.9% |
| `julia/parse_integers2` | 56.161 | 42.767 | -23.8% | 8/8 | -38.0% |
| `jetstream/splay2` | 337.511 | 298.939 | -11.4% | 8/8 | -12.7% |
| `awfy/richards2` | 249.013 | 247.044 | -0.8% | 6/8 | -0.8% |
| `julia/matrix_statistics` | 159.071 | 158.994 | 0.0% | 5/8 | -0.4% |
| `text/three_way_merge` | 3,605.918 | 3,594.886 | -0.3% | 3/4 | -0.3% |

#### Untyped controls under forced JIT

| Script | Control workload ms | Candidate workload ms | Change | Wins | Wall change |
|---|---:|---:|---:|---:|---:|
| `kostya/base64` | 6.280 | 6.231 | -0.8% | 4/8 | -1.2% |
| `text/fast_diff` | 38.084 | 36.813 | -3.3% | 7/8 | -2.7% |
| `jetstream/navier_stokes` | 82.748 | 82.532 | -0.3% | 4/8 | +0.1% |
| `julia/parse_integers` | 25.679 | 25.697 | +0.1% | 3/8 | +0.6% |
| `jetstream/splay` | 189.805 | 189.197 | -0.3% | 7/8 | -0.9% |
| `awfy/richards` | 227.734 | 228.510 | +0.3% | 1/8 | +0.1% |
| `julia/matrix_statistics` | 21.307 | 21.069 | -1.1% | 7/8 | +0.4% |
| `text/text_search` | 4,053.565 | 4,048.925 | -0.1% | 3/4 | -0.2% |

### Confirmation and remaining gaps

Two short AUTO workloads had slower first-pass process medians.
A separate set of 32 alternating pairs per script confirmed the direction.

| Typed AUTO | Control wall ms | Candidate wall ms | Wall change | Wall wins | Workload change |
|---|---:|---:|---:|---:|---:|
| Base64 | 28.798 | 29.622 | +2.9% | 1/32 | -5.1% |
| Fast Diff | 63.155 | 63.717 | +0.9% | 6/32 | +0.8% |

- **Base64.** The compact checked arm reduced the first candidate's
  3,369 MIR lines to 2,833. Forced-JIT wall time improved 3.4%.
  AUTO workload time improved in 31/32 confirmation pairs, but the process
  still took an extra 0.82 ms. Measure promotion, code generation and
  process teardown separately before attributing that difference. Try
  sharing the checked string lookup sequence across branches.
- **Fast Diff.** The JIT result was split 6/12. On this candidate the typed
  script still takes 40.10 ms versus 36.81 ms untyped. Next profile the
  index arithmetic and writes to the LCS table. Both row indexes count
  down and a conditional selects the write, so the lockstep proof for
  independent ascending indexes does not eliminate this whole loop.
- **Record and jq controls.** Splay is within 0.3% of untyped on the
  candidate. Havlak and Prettier show no clear benefit. Fewer captures
  did not improve jq_tree, which measured 1.4% slower with two wins in
  six. Isolate construction, generic member reads and recursive calls
  before broadening the record optimization. jq_mix still performs the
  same intentional exception work. Measure each filter independently.
- **Remaining C2MIR gap.** Text Search saved about 96 ms, far short of
  the original 1,056 ms gap. The `boyer_moore_search` body kept the
  same MIR line and branch counts. Investigate why its larger context
  lacks the proof available in the isolated reverse-scan fixture, and
  profile KMP separately. A fresh matched C2MIR run is needed for a
  current ratio.

The typed and untyped candidate medians above come from separate
same-source release comparisons. Use them as a guide to remaining gaps,
without treating them as alternating typed-versus-untyped pairs.
