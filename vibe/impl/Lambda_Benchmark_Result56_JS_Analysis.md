# LambdaJS tuning after Result56

2027-01-02 · Darwin arm64 · P21–P25 implementation

**Mandelbrot, Prettier AST, Triangl and Text Search show the clearest AUTO gains.** The generator changes remove private argument arrays from millions of calls. The time saved in jq is much smaller. The comparison below separates process startup from the workload interval.

## Completion record

- P21–P25 implemented on master in the primary checkout at `8858572a0`, 2027-01-02. The comparison release is `temp/p1620/r8.exe` (SHA-256 prefix `2b6d12a5`). The final release is `temp/p2125/f.exe` (`46016dc5`). Scripts and logs are in `temp/p2125/`, with the earlier profiles in `temp/js56plan/`.
- D6.1.1v3, D6.3.1, D7.4.1 and D8.4.1–D8.4.5 still apply. No formal rulings, benchmark inputs or archived results changed. Keep the general loop and call thresholds. Allow more work for newly admitted method continuations.
- All 72 workloads passed the output comparison in both JS modes on both implementation builds. All 40,261 enabled Test262 cases passed on each build. Paired release checks cover 16 AUTO workloads and eight forced-MIR workloads. Remaining issues are in the [runtime ledger](../Lambda_Issue_Ledger.md#lambdajs-triangl-memory-and-havlak-calls-after-p21p25--2027-01-02).

## Release measurements

Fresh release processes alternate old then new and new then old. The tables show per-build medians and the median of the pairwise wall changes, so the latter can differ slightly from the ratio of the displayed medians. The interval is the script's own timer and can include first-use compilation (D8.4.2). Peak RSS is the per-process high-water mark from Darwin `wait4`. The forced and AUTO series overlapped through Mandelbrot and part of Triangl. Each series ran sequentially. Treat small differences as inconclusive. The before build already includes the earlier post-v56 first-call improvements.

### Default AUTO

| Workload | Pairs | Wall before → after, ms | Paired wall Δ | Interval before → after, ms | Peak RSS before → after, MiB |
|---|---:|---:|---:|---:|---:|
| Sieve | 17 | 12.67 → 12.25 | -2.1% | 2.78 → 2.33 | 15.1 → 15.1 |
| Queens | 13 | 53.77 → 53.25 | -0.7% | 36.25 → 35.42 | 31.9 → 31.7 |
| Permute | 13 | 32.99 → 33.02 | +0.7% | 19.56 → 19.54 | 25.3 → 25.5 |
| JSON | 7 | 237.61 → 237.42 | -1.2% | 188.54 → 186.26 | 86.6 → 85.8 |
| DeltaBlue | 5 | 751.58 → 747.37 | -0.7% | 609.56 → 609.77 | 195.4 → 194.0 |
| Mandelbrot | 3 | 5,947.63 → 60.16 | -99.0% | 5,933.34 → 47.00 | 73.4 → 27.6 |
| Triangl | 3 | 5,531.77 → 2,302.30 | -58.4% | 5,494.42 → 2,259.87 | 105.2 → 127.9 |
| Prettier AST | 3 | 6,976.97 → 2,345.11 | -66.5% | 6,920.89 → 2,263.97 | 845.2 → 173.8 |
| Text Search | 2 | 30,822.92 → 15,077.75 | -51.1% | 30,776.40 → 15,029.96 | 69.2 → 69.1 |
| Navier–Stokes | 3 | 7,377.19 → 6,415.49 | -12.6% | 7,259.53 → 6,302.19 | 46.6 → 45.5 |
| Havlak | 2 | 10,751.49 → 10,553.97 | -1.8% | 10,637.06 → 10,434.41 | 283.8 → 251.3 |
| HashMap | 3 | 3,732.18 → 3,528.83 | -5.4% | 3,703.53 → 3,514.07 | 212.8 → 126.4 |
| Matrix Statistics | 11 | 1,103.55 → 1,096.88 | +0.3% | 494.80 → 495.19 | 57.4 → 56.1 |
| Parse Integers | 3 | 2,502.75 → 2,502.29 | -0.3% | 1,222.91 → 1,231.86 | 49.3 → 49.1 |
| Log Pipeline | 2 | 10,866.16 → 10,939.95 | +0.7% | 10,775.08 → 10,872.65 | 68.5 → 68.0 |
| jq_records | 1 | 53,900.18 → 52,100.67 | -3.3% | 53,565.71 → 51,683.49 | 6,938.4 → 7,022.1 |

Mandelbrot, Prettier AST, Triangl and Text Search exceeded their time targets. Prettier also used 79% less peak RSS. The startup controls stayed within 2.1% on the paired wall metric. Extending Matrix Statistics from three to eleven pairs narrowed the paired difference from +1.7% to +0.3%. Log Pipeline contains no direct calls to the two targeted Math methods and showed little change.

**Limits and regressions.** The single jq_records pair showed 3.3% lower wall time and 1.2% higher peak RSS. The other three jq workloads have output checks only against Node, without a paired speedup claim. The 10% jq goal remains open. Navier improved 12.6% and Havlak 1.8% against the 15% target. Triangl used 22.7 MiB more peak RSS. Its continuation grew from 18,935 to 24,364 instructions at constant roots and homes while GC cycles fell from 37 to zero. The [follow-up](#triangl-peak-memory-follow-up) below addresses this regression.

### Forced MIR

| Workload | Pairs | Wall before → after, ms | Paired wall Δ | Interval before → after, ms | Peak RSS before → after, MiB |
|---|---:|---:|---:|---:|---:|
| Sieve | 9 | 17.10 → 16.53 | -2.1% | 4.84 → 4.77 | 15.6 → 15.3 |
| Queens | 9 | 65.75 → 65.80 | -0.7% | 34.28 → 34.23 | 42.5 → 43.1 |
| Permute | 9 | 44.45 → 44.30 | +0.1% | 20.65 → 20.38 | 29.8 → 29.6 |
| Mandelbrot | 5 | 43.05 → 43.25 | +0.7% | 29.95 → 30.01 | 17.5 → 17.2 |
| Triangl | 5 | 151.82 → 152.15 | +0.1% | 121.83 → 121.86 | 23.2 → 23.0 |
| Prettier AST | 3 | 870.58 → 859.82 | -1.8% | 781.96 → 773.11 | 160.7 → 160.8 |
| Navier–Stokes | 3 | 771.71 → 764.08 | -1.4% | 637.59 → 630.89 | 173.8 → 176.7 |
| Text Search | 3 | 4,283.00 → 4,262.89 | -0.4% | 4,241.06 → 4,221.97 | 36.8 → 35.2 |

Forced MIR wall changes were within 2.1% on these controls. To separate first-call costs from repeated work, the existing six-call diagnostic ran five fresh forced-MIR processes per build on each AWFY control. The median first invocation and median of the next five calls were as follows in ms.

| Workload | First before → after | Warm before → after |
|---|---:|---:|
| Queens | 28.997 → 28.832 | 0.417 → 0.414 |
| Permute | 16.952 → 17.364 | 0.917 → 0.911 |
| Sieve | 2.591 → 2.542 | 0.078 → 0.077 |
| List | 10.772 → 10.630 | 0.448 → 0.447 |

### Complete JS sweep

One fresh run per engine on each of 72 rows passed with the same [runner](../../test/benchmark/run_benchmarks.py) bundles, wrappers and Node.js 22.13.0. All 144 LambdaJS outputs matched Node after removal of the timer. This includes the full Prettier document, Text Search checksum 91395120, 29,760 Triangl solutions, the Navier frame-15 digest −257786486 and all four jq checksums. For timer-only rows the check covers execution and timing output. The sweep ran multiple jq processes alongside the other workloads and overlapped diagnostic work. Use the ratios as a record of this run only. The paired releases above provide the performance comparison. The v56 archive remains unchanged.

| Final LambdaJS / Node | Geometric mean | LambdaJS faster | Geometric mean excluding jq |
|---|---:|---:|---:|
| Forced MIR interval | 3.20× | 19 / 72 | 2.79× |
| AUTO wall | 4.10× | 13 / 72 | 3.56× |

Separate AUTO diagnostics with `/usr/bin/time -l` showed 814.4 → 779.2 billion retired instructions on jq_records (−4.3%), 249 → 210 GC cycles and 6,782 → 6,828 MiB peak memory footprint. Prettier AST dropped from 121.1 to 46.3 billion retired instructions and 849 → 157 MiB peak footprint. These are single observations. Concurrent memory pressure made the resident set particularly variable in this diagnostic. Peak footprint includes more than resident memory.

The raw evidence in `temp/p2125/` includes `f-idle.json`, `f-forced.json`, `warm-idle.log`, `f-row-*.json`, `f-sweep.log`, `f.exe-records.err`, `r8.exe-records.err` and the corresponding Prettier logs. The runner and summary scripts are `verify.py`, `pairs.py`, `results.py` and `table.py`.

## jq peak memory follow-up

The jq workloads run the same JavaScript query engine in LambdaJS and
Node.js. C2MIR runs its C port. All comparisons use whole-process peak
resident memory, including query compilation before the script timer.

### Full query results

**Geometric mean peak RSS fell 87.8% in AUTO and 71.9% in MIR.** The
comparison uses one release launch per workload and mode on Darwin arm64,
from `5145dc5b01db` to `6fa66d49684d` (SHA-256 prefixes). All eight
LambdaJS launches passed the original checksum checks on both builds.
Each reference ratio uses the four matched workloads in the tuned run.

| Workload | AUTO before → after, MiB | AUTO wall Δ | MIR before → after, MiB | MIR wall Δ |
|---|---:|---:|---:|---:|
| jq_mix | 9,457 → 3,299 | −21.0% | 9,384 → 3,035 | −14.4% |
| jq_records | 7,037 → 762 | −1.3% | 3,453 → 1,075 | −11.9% |
| jq_bf | 9,327 → 273 | −6.8% | 3,444 → 773 | −7.0% |
| jq_tree | 9,279 → 1,859 | −3.4% | 5,350 → 1,483 | −4.4% |
| **Geometric mean** | **8,711 → 1,063** | **−8.5%** | **4,943 → 1,390** | **−9.5%** |

On these four queries AUTO still used 4.34× Node.js and 8.01× C2MIR.
MIR used 5.68× Node.js and 10.48× C2MIR. Across all 72 workloads the
LambdaJS peak dropped from 59.7 to 52.1 MiB in AUTO and 46.5 to 43.7 MiB
in MIR. The largest increase elsewhere was Havlak MIR at 272 → 390 MiB.
That row also varied on the intermediate build. Three alternating pairs
against the original build had medians of 277 → 281 MiB.

### Why jq_mix slowed down

The first memory fix made `jq_mix` slower. The follow-up brings both modes
below their original execution times. The full seven-round script verified
checksum 98172625 in all six launches. Times exclude startup and parsing.

| Mode | Original s | First memory fix s | With reuse s | Δ vs first fix | Δ vs original |
|---|---:|---:|---:|---:|---:|
| MIR | 134.47 | 156.87 | 119.12 | −24.1% | −11.4% |
| AUTO | 164.08 | 210.11 | 129.49 | −38.4% | −21.1% |

On the other three jq workloads the largest execution time change against
the first memory fix was +1.2% (`jq_records` MIR). These are single runs.

**MIR peak RSS varied.** The suite measured 2,163 → 3,035 MiB for
`jq_mix`. Repeating just that full script in reverse order produced
2,186 → 2,124 MiB, with both checksums correct. The timing improvement
repeated at 156.74 → 121.36 s. The same pair reduced minor page faults
from 32,039,192 to 13,614,524 and system CPU from 54.22 to 25.73 s.
The report retains the suite sample. These two pairs support the speed
improvement but leave the size of the MIR memory change uncertain.
AUTO peak RSS was 3,320 → 3,299 MiB in the suite.

The filter responsible for the peak improved in isolation. In three
alternating release pairs the Ackermann filter fell from 7,455 to 1,916 MiB
and median AUTO wall fell from 8.23 to 7.77 s. Three consecutive rounds in
one process took 25.09 s before the macOS remap and 22.18 s after it.

The slowdown came from repeatedly evicting the same active generator
chains. A diagnostic query substituted the verified Ackermann result
of 253 and ran the remaining 26 filters once. All releases returned
148015043. Child resource usage separates the kernel cost of resetting
and faulting pages back in from the JavaScript work.

| AUTO diagnostic | Script s | System CPU s | Minor faults | Peak MiB |
|---|---:|---:|---:|---:|
| Before stack remap, `d48a67079ca6` | 15.21 | 3.67 | 100,078 | 505 |
| Remap every compacted stack, `dec3d25c4f42` | 21.15 | 8.66 | 5,301,415 | 397 |
| Bounded reuse, `6fa66d49684d` | 10.89 | 0.32 | 129,180 | 390 |

The group containing repeat, recursion, pyramid and tree filters alone
went from 2,845,833 to 55,679 minor faults and 7.58 to 1.84 s. The
diagnostic filters and reduced round counts stayed outside the benchmark.

**Stack reuse (D6.1.1v3).** A deep chain repeatedly parked more live
pages than the 32 MiB budget. Evicting the oldest half on every pass
made those pages fault back in on the next pass. A stack qualifies for
extra space only after restoration from an image and a subsequent yield.
The thread counts those pages only while parked and caps the allowance
at four native stack budgets (128 MiB). First parks still share 32 MiB.
Collection ignores the allowance and trims to 16 MiB. The queue order,
precise root tracing, guard pages and saved addresses stay unchanged.
This policy trades up to 128 MiB per thread between collections for
fewer remaps. The limit applies to the accounted parked pages, excluding
running stacks, oversized pinned frames and copied images.

### Why memory grew

- **Generator prototypes (D3.4.3, D6.3.1, D8.4.5).** A source generator
  can need an explicit prototype link when called through its compiled
  implementation. Each link went through `mvp_lmd_set_prototype`.
  `map_extend_via_shape_tree` rejected the generator carrier, so every new
  instance copied its layout into the evaluation pool. Collection reclaimed
  instances while the layouts stayed until teardown. In a reduced one-round
  records diagnostic, 419 of 560 pool growth traces passed through the
  prototype setter. Letting the existing transition tree admit the generator
  attribute face cut live pool bytes from 311.0 MB to 17.3 MB. The nominal
  parent and key identity remain part of the transition. Each generator
  keeps its own traced prototype slot, arguments and activation.
- **MIR code size (D7.2.2, D8.4.2).** Loading the jq helper alone peaked at
  3,422 MiB in forced MIR. Optimization level zero still took 3,447 MiB.
  The emitter exempted function loops from its register budget even when
  a large parser loop repeated the same generic property checks. Applying
  the existing budget inside loops reduced the parser from 149,096 to
  97,582 MIR instructions. Sending computed reads on unknown receivers
  through the existing property reader reduced it further to 52,828.
  The key is converted once after checking the base. Writes keep their
  original evaluation order. Total helper volume fell from 978,201 to
  809,298 instructions.
- **Suspended stacks on macOS (D6.1.1v3, D6.3.6).** The first two changes
  still left `jq_mix` above 7 GiB. A VM snapshot showed 6.4 GiB resident in
  anonymous mappings, with only 321 MiB dirty there. The peak coincided
  with about 141,000 suspended stacks. Splitting the filters isolated the
  Ackermann query. A trial that collected earlier at allocation safepoints
  still needed 7,414 MiB for that query, so the GC policy stayed unchanged.
  Darwin can keep pages resident after `MADV_FREE_REUSABLE`. A cold fiber
  now replaces its own writable mapping with fresh demand-zero pages once
  its native frames and both side stacks have been saved. Its guard and
  addresses stay fixed. If the reset fails, the existing discard and
  reclaim path remains available. Other platforms keep that path. The
  isolated query returned 253 at 1,938 MiB. The remaining live continuation
  images and recursive calls are still significant.

The reduced release probes used the original helper with a shorter query
round count. With the first two changes, one records round fell from
903 to 602 MiB in AUTO and from 3,428 to 1,105 MiB in MIR. At four
rounds AUTO fell from 2,301 to 785 MiB.
Both releases produced the same checksums at those round counts. These
diagnostic runs are separate from the full workloads in the
[memory comparison](../../test/benchmark/Memory_Comparison_20270102.md).

### Verification of the jq changes

All 315 JS script tests, 122 JS optimizer tests and 15 activation tests
passed. The repeated-park test checks that the second pass over a chain
beyond the base budget needs no new image allocation, then collects,
resumes and abandons stacks. The Lambda baseline passed 5,366 with three
skips. Test262 passed all 40,261 enabled cases with 2,652 skipped.
The rebuilt release matched the benchmark binary byte for byte.
The benchmark tooling passed 53 tests with four optional
runtime skips. Both timing and memory-only CLI summaries matched the raw
peaks on Sieve. An independent check reproduced both sets of headline
ratios from 576 valid process peaks.

The [known auxiliary jq VM failures](Lambda_Benchmark_Result56_Prettier_Jq.md#validation-and-separate-coverage-issue)
reproduced on both releases. Those four launches contribute no reference
measurements. The new native C2MIR `text/spelling` row completes coverage
of all 72 canonical workloads. It took 0.197 ms to check 7,110 tokens,
59.3 ms for the whole process and 31.5 MiB peak RSS. Its timer excludes
vocabulary setup and the final comparison of 720 issue records. A separate
check matched all 109,904 distinct dictionary entries against the Python
implementation. Shifting the final issue offset caused validation to fail
as expected. The standalone runner verified all 74 C ports, including two
workloads deduplicated in the report.

## Triangl peak memory follow-up

**The extra memory came from generating a large AUTO loop continuation.**
The interpreter passed an array or a typed-array view as an unknown value.
Each indexed operation then emitted code for unrelated receiver kinds.
A shortened diagnostic that found just 114 solutions already reached 127.7 MiB
versus 132.6 MiB for 29,760 solutions. Neither collected garbage. Lowering
the compiler optimization level alone still took 122.5 MiB on the full input.

The [interpreter](../../lambda/js/js_interp_plan.cpp) now checks ordinary
arrays and typed-array views on every transfer. A mismatch keeps that
invocation in the interpreter (D8.4.5). The [MIR planner](../../lambda/js/mir/js_mir_plan.cpp)
uses the checked kind only for parameters of the private continuation.
A JS typed array enters as a map-backed object. Its backing pointer, current
bounds and element type remain dynamic. Indexed operations keep their
key and storage guards, including checks after coercion (D6.3.1, D8.4.4).
The full continuation shrank from 24,364 to 10,775 MIR instructions.
No GC thresholds or promotion thresholds changed.

### Paired AUTO measurements

Five alternating pairs used fresh release processes, the unmodified script
and no warmups. The control was `bb5ebcd0d` (binary SHA-256 prefix
`46016dc5`). The candidate was `5145dc5b`. Both returned 29,760 solutions
on every run. The following changes compare the two medians.

| Triangl measurement | Control | Candidate | Change |
|---|---:|---:|---:|
| Process peak RSS | 128.59 MiB | 49.52 MiB | −61.5% |
| Execution interval | 2,153.90 ms | 1,813.64 ms | −15.8% |
| Process wall time | 2,195.17 ms | 1,833.27 ms | −16.5% |

The five new peaks ranged from 49.17 to 50.78 MiB. Each was below the
previous 105.2 MiB median before P21–P25. Three additional pairs per row
showed Matrix Statistics falling from 58.08 to 51.86 MiB. Prettier AST
moved from 182.33 to 176.72 MiB with overlapping ranges. Mandelbrot,
Parse Integers and HashMap each moved less than 0.5% in median RSS.
The initial three Navier–Stokes pairs overlapped a build and showed 3.7%
higher median RSS. Five fresh pairs on an idle host measured 47.27 → 47.09
MiB with all ten density checks passing. The increase did not reproduce.

The [benchmark runner](../../test/benchmark/Benchmarking_Guide.md#memory-profiling)
now records RSS with each timing sample. On macOS the physical footprint
reported separately by `time -l` can be much larger than RSS. For example,
the earlier jq_records diagnostic reported 1,236 MiB RSS and 6,828 MiB
footprint. The 3,056,644,624 generator carrier bytes count cumulative allocation
across 11.65 million calls. Measure retained bytes at suspension, after
collection and after completion before changing those allocations (D6.1.1v3).

### Verification

All 72 AUTO outputs matched the saved Node.js 22.13.0 results after timer
removal. The 313 script, 122 optimization and 36 emission tests passed.
The new cross-tier test checks a changed receiver, a different element width,
an indexed getter and a collection between calls. The release passed all
40,261 enabled Test262 cases. The Lambda baseline passed 5,366 with three
skips. Local evidence is in `temp/jsrss/` under `tri.log`, `view-tri.log`,
`paired-tri.json`, `controls.json`, `nav-idle.json`, `jscheck.log` and `test262.log`.
The archived v56 results are unchanged.

## Implementation and evidence

**P21 · Generator storage and delegation.** A synchronous generator with simple parameters and up to four actual arguments stores its snapshot in the traced allocation for the generator. Each slot has its own scalar storage. A compact frame shares that allocation. Eager parameter initialization, wider calls and async generators keep their existing argument path. The [generator implementation](../../lambda/js/mir/js_mir_generators.cpp) admits a terminal conditional only if both arms end in a single final suspension. A trusted intrinsic delegate can pass a completion directly to its parent. Custom iterator results keep object identity and observable getter order. Multi-suspension loops and cleanup still use full activations (D6.1.1v3, D6.3.1).

With `JS_GENERATOR_STATS=1` on an instrumented implementation build, jq_records made 11,646,650 synchronous MIR generator calls, all simple and small. Of these, 4,776,918 used compact frames and 40,226 used the new conditional shape. The corresponding jq_tree counts were 32,112,740, 11,927,641 and zero. The compact classifier alone therefore has little leverage in these workloads. The counters also reported 5,950,879 and 105,513,057 delegate requests respectively. These include observable operations and do not measure eliminated calls. Byte counts cover the carrier allocation only.

**P22 · Promoted Math calls.** For two-argument calls to unshadowed `Math.min` and `Math.max`, [MIR lowering](../../lambda/js/mir/js_mir_mir.cpp) checks the active realm, lexical environment, own data slots and exact callable on each execution. A miss resolves the ordinary callee and receiver before evaluating the shared argument list once. The guard supports descriptor-backed globals. There is no mutable call-site cache (D7.4.1).

**P23 · Indexed views.** Promoted loops check a canonical nonnegative integer key and the actual typed-array carrier at each access. The shared view operations use current bounds and recheck storage after coercion. No raw backing pointer survives JS effects. Generic property dispatch passes its parsed numeric key through once, preserving the difference between numeric `-0` and the string `"-0"` (D2.3.5, D6.3.1). Emitting mixed-key guards outside loops grew Permute’s swap from 3,151 to 3,951 MIR instructions. The final build limits those guards to loops.

**P24 · Method continuations.** The [handoff proof](../../lambda/js/js_interp_plan.cpp) now covers simple public methods in classic scripts that do not depend on a method receiver, home or suspension. The continuation starts at the loop test with the original strictness and lexical boundary. A diagnostic at 10,000 backedges compiled 1,559 MIR instructions for Sieve during its only invocation. The method default is now 30,000. Ordinary loops still use 10,000 and an explicit `JS_LOOP_JIT_THRESHOLD` overrides both (D8.4.5).

**P25 · Callbacks and lexical access.** Complete ordinary functions in classic scripts can promote checked switches, contained arrows, simple rest bindings and literal defaults. Every dependency still passes the scan. Module wrappers retain their separate proof. Ordinary interpreter frames can read a slot directly when the scope, record and name match. Dynamic environments, split parameters, hosted cells and shadowing fall back to the ordinary binding machinery. The current slot retains TDZ checks. Navier’s captured solvers stay interpreted (D8.4.3, D8.4.5).

The final compiler trace confirms promotion of Prettier’s `flatLength`, `printNode`, `printStatement`, `concat` and `render`. All five now run in promoted bodies. The trace also confirms that Sieve stays interpreted, Mandelbrot emits a 1,269-instruction continuation and Permute’s swap returns to 3,151 instructions.

A separate release link with temporary counters (`temp/p2125/count.py`, `counter.err`) measured one complete, passing Havlak operation. It counted 1,691,067 calls through the interpreter call-expression host interface, 2,582,784 entries through the host wrapper and 15,807 interpreted function creations, including 15,691 arrows. These counts overlap. The eight rejected arrows accounted for 22,137 interpreted calls. The [basic-block initializer](../../test/benchmark/awfy/havlak2_bundle.js#L901) ran 15,650 times. The [work-list callback](../../test/benchmark/awfy/havlak2_bundle.js#L1001) was created 15,650 times but ran only 4,845 times. Their enclosing methods already promote. These counts favor investigating repeated host transitions before broadening standalone arrow admission beyond the D8.4.5 proof.

## Validation

- All 312 JS script tests, 122 optimization tests and 36 MIR emission tests passed. Six new [script tests](../../test/test_js_script_gtest.cpp) cover suspended GC roots and delegation, callee replacement, indexed views, resizing during conversion, method strictness and closure identity.
- `make test262-baseline` passed all 40,261 enabled cases with zero regressions on the final release. The harness skipped 2,652 files.
- `make test-lambda-baseline` had 5,349 passes, 17 failures and three skips in the sandbox. All failing cases passed with local networking and media access. The reruns passed 155 server cases, 82 network and sync cases, and DOM media playback. One additional MIR HTTP timeout during the concurrent Test262 run cleared on a separate server rerun.

## Archived v56 analysis before P21

All 72 workloads have three successful samples in each of the four JS columns. The [runner](../../test/benchmark/run_benchmarks.py) reports two different comparisons. The forced-MIR timer can include lazy compilation on first use. The default AUTO timer covers the entire process. For a tier comparison, take the median of the forced run's own `_status_detail.lambdajs.samples[].wall_ms` and compare it with AUTO wall time (D8.4.2).

| v56 LambdaJS / Node.js 22.13.0 | Geometric mean | Median ratio | LambdaJS faster | Geometric mean excluding jq |
|---|---:|---:|---:|---:|
| Forced MIR, workload interval | 4.73× | 4.16× | 18 / 72 | 4.20× |
| AUTO, process wall | 5.30× | 4.77× | 13 / 72 | 4.68× |

Versus [v55](../../test/benchmark/benchmark_results_v55.json), AUTO wall fell on 65 of 71 common rows. The geometric mean time ratio was 0.73×. The forced interval rose to 2.59× on the same rows. Historical snapshots mix startup policy and execution changes. The [post-v56 first-call work](Lambda_Benchmark_Result56_Analysis.md#nine-runs-per-release) already cut Queens from 252 to 31 ms and Permute from 101 to 19 ms in paired forced-MIR runs.

**Four jq rows account for 96.4% of the positive workload-time gap and 84.6% of the positive AUTO wall gap.** Compute each share as the group's sum of `max(LambdaJS − Node, 0)` divided by the suite's corresponding sum. This weights long runs heavily. The four rows improved against v55 in both modes and still cost 593.8 s of the 702.1 s positive wall gap per sum of medians. A 10% cut in their AUTO times would save 60.7 s on that measure. Use the 68-row result alongside this total to track breadth.

| v56 workload | MIR interval, ms | MIR wall, ms | AUTO wall, ms | Node wall, ms | AUTO / MIR wall |
|---|---:|---:|---:|---:|---:|
| jq_tree | 172,594 | 179,665 | 216,017 | 4,684 | 1.20× |
| jq_mix | 146,440 | 153,119 | 177,712 | 3,610 | 1.16× |
| jq_bf | 119,498 | 126,055 | 159,582 | 2,609 | 1.27× |
| jq_records | 41,735 | 48,286 | 53,272 | 1,839 | 1.10× |
| Text Search | 4,168 | 4,210 | 30,331 | 743 | 7.20× |
| Log Pipeline | 3,907 | 3,957 | 10,807 | 854 | 2.73× |
| Havlak | 2,761 | 3,044 | 10,506 | 116 | 3.45× |
| Navier–Stokes | 610 | 729 | 7,072 | 78 | 9.70× |
| Three-Way Merge | 1,334 | 1,359 | 6,900 | 883 | 5.08× |
| Prettier AST | 708 | 792 | 6,859 | 122 | 8.66× |
| Mandelbrot | 36 | 58 | 5,725 | 51 | 99.34× |
| Triangl | 117 | 148 | 5,457 | 96 | 36.91× |
| Parse Integers | 39 | 130 | 2,634 | 59 | 20.23× |

AUTO took at least twice the forced wall time on 34 rows, at least five times on 22, and beat forced MIR on 15. The last group includes JSON, DeltaBlue and Sieve. Preserve those startup wins.

## Proposed implementation order

The targets below are decision thresholds for experiments. Actual gains need paired release measurements.

### P21 · Reduce generator setup and suspension costs

The [jq driver](../../test/benchmark/text/jq/jq_helper.js#L3954) loads inputs and compiles the filter before the timer. It times iteration over the compiled program. Both engines run the JS implementation. The Lambda Script jq optimizations are separate.

| Inclusive worker samples | jq_records AUTO | jq_records MIR | jq_tree AUTO |
|---|---:|---:|---:|
| Generator construction, `mvp_lmd_generator_call_source` | 17.2% | 7.2% | 14.1% |
| Iterator value step, `mvp_lmd_iterator_step_read_value` | 17.8% | 38.1% | 10.1% |
| Suspended interpreter body | 17.6% | — | 46.6% |
| Heap collection | 14.1% | 13.1% | 17.0% |

These stacks overlap. A value step can run user code. The percentages bound where to investigate and cannot be added or treated as removable overhead. Both jq workloads show activation destruction under collection.

1. In [js_mir_generators.cpp](../../lambda/js/mir/js_mir_generators.cpp#L743), count creations by arity, simple versus eager parameter setup, compact versus full activation, resumes, delegated steps and allocated bytes. Start with a small, precisely traced argument snapshot for proven simple parameters. Materialize the JS array only where required. Keep parameter side effects, prototype lookup order, receiver identity and scalar ownership intact.
2. The [compact classifier](../../lambda/js/mir/js_mir_generators.cpp#L35) already handles final standalone `yield` and `yield*`. If counts justify it, admit a terminal conditional with a single suspension per arm, then evaluate simple delegation loops separately. The [jq iterator and branch methods](../../test/benchmark/text/jq/jq_helper.js#L1515) illustrate both shapes. Prove every resume position and live value. Retain full activations for unsupported suspension, cleanup and exception paths (D6.1.1v3).
3. Preserve the existing intrinsic value-only step. Check overridden iterators, getters, `return`, `throw`, `finally`, cross-realm objects and GC during suspension. Aim for at least 10% lower jq_records and jq_tree wall time with fewer allocations. Confirm jq_mix and jq_bf independently before extrapolating.

### P22 · Guard built-in calls in promoted functions

Text Search promotes all three search functions. On the full workload, 47.4% of AUTO samples included `mvp_lmd_dynamic_global`, versus zero observed in forced MIR. Log Pipeline showed 15.8% in AUTO. [Promoted units](../../lambda/js/mir/js_mir_satellite.cpp#L147) enable global reflection. [Slot planning](../../lambda/js/mir/js_mir_program.cpp#L921) then treats Math as observable, which constrains [direct Math lowering](../../lambda/js/mir/js_mir_plan.cpp#L47).

A temporary 48-round Text Search probe retained the three-way algorithm check and used Node's checksum 856227. Times are median workload ms.

| Probe | AUTO | Forced MIR | Node |
|---|---:|---:|---:|
| Original inner-loop call | 1,069 | 181 | 27 |
| Resolve Math.max once per Boyer–Moore invocation | 578 | 254 | 27 |
| Integer comparison for this input | 499 | 200 | 27 |

Forced MIR at optimization level 1 took 160 ms on the original probe. The optimization level alone does not explain the gap. The modified inputs isolate costs. Neither rewrite is generally valid for JS.

- Predict the intrinsic at compile time. Check the active realm, lexical shadowing, plain data descriptors and exact callable identity before using the existing numeric operation. Preserve callee-before-arguments order, receiver and single evaluation on a miss. Recheck across effects that can mutate the binding. D7.4.1 excludes mutable site caches.
- Test replacement through aliases, accessors, proxies, argument side effects, signed zero and NaN. Aim for at least 25% less full Text Search AUTO wall time. Track generic global resolutions and Log Pipeline separately. Reprofile the remaining array accesses before extending the optimization.

### P23 · Retain typed-array information during loop handoff

Triangl already transfers to MIR. The continuation contains 18,935 MIR instructions versus 4,055 for whole-unit `main`. Forcing entry on call one still takes 5.65 s wall versus 5.73 s at default thresholds in the paired probe. The AUTO profile contains `mvp_lmd_typed_array_property` on 39.5% of stacks, canonical numeric-key handling on 26.8% and number-to-string conversion on 12.9%. These overlap.

1. [Property dispatch](../../lambda/js/mir/js_mir_runtime_classes.cpp#L367) checks the numeric key and then [the operation](../../lambda/js/mir/js_mir_objects.cpp#L124) parses the same key again. Pass the checked numeric result and negative-zero flag through once. Handle proven ordinary numeric indices before formatting a string, keeping the shared semantic operation on a miss.
2. [Continuation inputs](../../lambda/js/js_interp_plan.cpp#L1077) currently preserve primitive facts only. Carry checked element and view information into lowering. Reuse [typed array lanes](../../lambda/js/mir/js_mir_mir.cpp#L2210) only for a compatible backing store. General JS typed-array objects need their view checks. Revalidate after effects, never retain a raw pointer across a safepoint.
3. Check `-0` versus the key `"-0"`, out-of-bounds stores with coercion, detached and resizable views, subclasses and proxies (D2.3.5, D6.3.1, D8.4.4). First target a 2× AUTO speedup on Triangl with 29,760 solutions. Measure the effect on Matrix Statistics and Parse Integers separately.

### P24 · Transfer hot loops inside eligible methods

[Mandelbrot](../../test/benchmark/awfy/mandelbrot2_bundle.js#L106) calls its compute method once. The outer loop runs 500 times. [Handoff](../../lambda/js/js_interp_plan.cpp#L1016) selects a top-level loop and counts nested work toward that loop. [Continuation compilation](../../lambda/js/js_interp_plan.cpp#L1175) asks for admission with `hot_entry=false`, and [method admission](../../lambda/js/js_interp_plan.cpp#L904) currently requires a hot function entry. The default diagnostic run emitted no MIR. Lowering the backedge threshold from 10,000 to 100 still emitted none.

| Separate threshold probe, wall ms | Default AUTO | First-call promotion |
|---|---:|---:|
| Mandelbrot | 6,107 | 43 |
| Sieve | 12.9 | 21.8 |
| Permute | 36.2 | 42.7 |
| Queens | 58.8 | 63.0 |
| JSON | 247 | 300 |

Reuse the public-method proof for hot loop tails. Start with simple parameters and tails independent of `this`, `super`, private names, captured writes and suspension. Account for method strictness and the named-expression check. Carry only validated live inputs. Transfer once at the original loop test without replaying initialization or earlier effects (D8.4.5). Record the rejection reason and backedge count. Aim for sub-250 ms AUTO on Mandelbrot and stable short-script startup. Test labels, abrupt completion, getters and mutation before the handoff.

### P25 · Reduce interpreter work in callbacks and nested functions

- **Prettier AST.** Diagnostics reject `flatLength`, `printNode` and `printStatement` for unplanned syntax. `concat` and `render` hit the compound-value or pattern restriction. The [recursive length calculation](../../test/benchmark/text/prettier_ast.js#L42) uses a switch and a nested reduce callback. Generic reduce appears on 54.1% of AUTO stacks, including recursive work. Extend the [admission scan](../../lambda/js/js_interp_plan.cpp#L636) first for checked switches and closed nested arrows whose complete activation is inside the selected body. Admit simple rest or literal defaults separately. Preserve fallthrough, TDZ, default evaluation and captured-cell identity. Test the printed document byte for byte.
- **Havlak.** The admission log contains 72 eligible records and eight rejections for arrow shape. Interpreter-to-host calls appear on 34.1% of samples. Measure crossings and closure allocations per operation after the callback change. Confirm whether the rejected arrows contribute before widening admission.
- **Navier–Stokes.** `lin_solve`, `advect` and `project` report closure capture. [Plain environment lookup](../../lambda/js/js_interp_bindings.cpp#L717) appears on 26.7% of sampled stacks. Precompute static name exclusions and scope ownership in the shared binding plan. Use a checked frame-relative slot read for stable lexical paths. Retain live cells and exact lookup for dynamic scopes, TDZ, host bindings and parameter environments. Keep captured solvers interpreted unless the entire dependency proof is closed. D8.4.3 and D8.4.5 prohibit compiling dynamic source or bridging a live AST environment.

Measure these changes independently. Aim for 15% lower AUTO wall time on the targeted workload for each change. Include HashMap as a closure-heavy cross-check. Avoid widening admission just to improve compilation counts.

## Original probe methodology and validation plan

The fresh probes used the P16–P20 release at `8858572a0` (`temp/p1620/r8.exe`, SHA-256 prefix `2b6d12a5`) and Node.js 22.13.0. Each timing below is the median of three fresh processes with rotating order. The full scripts used the runner's bundles and wrappers, with the density check after frame 15 on Navier–Stokes. Each output matched Node after removing the timer. Some runs overlapped separate profiling processes. Use the large differences for prioritization and repeat small deltas on an idle host.

| Follow-up, ms | MIR interval | MIR wall | AUTO wall | Node wall |
|---|---:|---:|---:|---:|
| Text Search | 4,267 | 4,310 | 31,437 | 854 |
| Havlak | 3,065 | 3,295 | 11,387 | 141 |
| Navier–Stokes | 660 | 802 | 7,604 | 84 |
| Prettier AST | 809 | 902 | 7,339 | 127 |
| Mandelbrot | 30 | 44 | 6,107 | 55 |
| Triangl | 124 | 162 | 5,789 | 102 |
| DeltaBlue | 454 | 726 | 788 | 48 |
| JSON | 265 | 440 | 248 | 36 |
| Queens | 34 | 65 | 57 | 34 |
| Permute | 21 | 45 | 34 | 33 |
| Sieve | 4.7 | 17 | 13 | 33 |

- The threshold probes independently set `JS_FUNC_JIT_THRESHOLD=1` or `JS_LOOP_JIT_THRESHOLD=100`. The Text Search variant changed only the round count and expected checksum before the isolated call experiments. Diagnostic runs used `LAMBDA_COMPILER_TIMING=1` separately.
- Sampling used a separate link of release objects with a linker map (SHA-256 prefix `8ffd8315`). The executable layout differed, so all attributed stacks came from that exact mapped executable. Worker samples used a 1 ms interval over short windows of 2–5 s. Each symbol counts at most once per stack. Anonymous frames were left unattributed. These snapshots are directional and include callees. The jq checks returned 878885883 for records in both modes and 313746104 for tree in AUTO.
- For each implementation, alternate fresh before/after releases on an idle host. Report AUTO wall, MIR wall, first invocation and warmed work separately. Check the same outputs, timings, allocation counters and peak memory. Retain Navier's 15-frame density digest `-257786486` and Text Search checksum `91395120`. Keep Queens, Permute, Sieve, JSON and DeltaBlue as startup and warm controls.
- Run focused JS parity and Test262 cases for each changed path, then `make test-lambda-baseline` and `make test262-baseline`. Finally repeat the 72-row benchmark with the same Node version and report both aggregate measures. Preserve the v56 snapshot and fixtures.
