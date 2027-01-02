# Lambda interpreter performance after Result56

2027-01-02 · Darwin arm64 · Release · P26–P30

The [implementation results](#implementation-results) compare P26–P30
with a new release control from `2c80a75bb`. The analysis below records
the earlier measurements that motivated each change.

## Measurement

The [January release comparison](../../test/benchmark/memory_comparison_20270102.json)
records eager MIR and AUTO. Under D8.3.1v3, AUTO starts in the AST interpreter
(T0), can publish compiled definitions and can fall back for a whole module.
I ran the same 72 workloads in each variant with T0 forced. The
[measurements](../../test/benchmark/interpreter_comparison_20270102.json)
add a third, independent series to that comparison. All times and memory
measurements use the same release executable, SHA-256 prefix `6fa66d49684d`,
from the changes committed as `09d3863cf`. The two interpreter sources and
benchmark inputs are unchanged at `ef43688ec`.

**143 of 144 scripts completed in T0.** All completed scripts matched their
goldens with no fallback. The typed `jq_bf` module was rejected during planning
at an indexed assignment. Its rejection contributes no time or RSS sample.

| Script variant | T0 / AUTO execution | T0 / eager execution | T0 / AUTO wall | T0 / eager wall | T0 peak | AUTO peak | Eager peak |
|---|---:|---:|---:|---:|---:|---:|---:|
| Untyped, 72 | 4.85× | 29.89× | 3.85× | 3.11× | 18.83 MiB | 30.08 MiB | 28.60 MiB |
| Typed, 71 | 6.05× | 41.42× | 4.58× | 4.67× | 18.95 MiB | 26.95 MiB | 23.09 MiB |

Each ratio is the geometric mean of paired positive measurements. Execution
uses the script timer from each child, including any compilation inside that
interval. Wall time includes process startup, planning, warm-up, compilation
and teardown. Peak is the geometric mean of individual process high-water
marks. T0 used **37.4% less RSS untyped and 29.7% less typed than AUTO**, and
34.2% and 18.0% less than eager MIR. It also beat AUTO on wall time for
15 untyped and 12 typed scripts in this single pass.

The eager execution ratio is sensitive to tiny denominators. Typed `sumfp`
reported zero in eager mode, so that comparison uses 70 pairs. Untyped
`sumfp` reported about 1 µs. At the opposite extreme, `diviter` reaches an
existing closed-form repeated-subtraction rule in T0. Restricting the sample
to eager execution of at least 1 ms gives **18.40×** untyped (44) and
**29.38×** typed (42). Use wall time to judge first calls.

Across 71 matched scripts, typed T0 took **0.961×** the execution time and
**1.004×** the peak RSS of untyped T0. It was faster in 42 cases, over 10%
faster in 21 and over 10% slower in 15. Differences in algorithms and runtime
contracts matter. A larger typed T0/eager ratio does not imply a slower
typed interpreter.

### Where the time goes

| Suite | Scripts U / T | T0 execution ms U / T | T0 / AUTO execution U / T | T0 / AUTO wall U / T | T0 / AUTO peak U / T |
|---|---:|---:|---:|---:|---:|
| R7RS | 10 / 10 | 36 / 28 | 6.98 / 7.13 | 3.18 / 3.38 | 0.71 / 0.81 |
| AWFY | 14 / 14 | 65 / 59 | 2.20 / 2.86 | 1.96 / 2.39 | 0.49 / 0.60 |
| BENG | 8 / 8 | 6.9 / 7.1 | 1.77 / 2.19 | 1.54 / 1.67 | 0.76 / 0.81 |
| Kostya | 7 / 7 | 852 / 743 | 22.05 / 21.41 | 17.19 / 16.97 | 0.99 / 0.98 |
| Larceny | 11 / 11 | 94 / 95 | 3.57 / 4.78 | 3.05 / 3.89 | 0.55 / 0.60 |
| Julia | 4 / 4 | 1,174 / 938 | 41.75 / 46.09 | 28.91 / 32.99 | 0.61 / 0.85 |
| JetStream | 6 / 6 | 701 / 843 | 4.79 / 6.40 | 4.36 / 5.39 | 0.45 / 0.49 |
| Text | 12 / 11 | 2,242 / 2,758 | 4.73 / 7.41 | 4.55 / 6.55 | 0.69 / 0.75 |

All suite entries are geometric means. U and T denote untyped and typed.
By **sum** of timed intervals, `text_search` and `log_pipeline` account
for 56% of untyped and 65% of typed time. Their repetition counts give
them much more weight in elapsed time than in the geometric mean.

| Workload | T0 seconds U / T | AUTO seconds U / T | T0 evaluator visits U / T, millions |
|---|---:|---:|---:|
| `text_search` | 106.14 / 90.35 | 1.94 / 1.56 | 14,531 / 14,531 |
| `log_pipeline` | 15.88 / 56.82 | 4.13 / 1.04 | 1,220 / 8,611 |
| `three_way_merge` | 8.35 / 9.85 | 2.01 / 1.53 | 735 / 711 |
| `matrix_statistics` | 4.55 / 3.37 | 0.062 / 0.081 | 1,174 / 1,174 |
| `prettier_ast` | 3.14 / 4.17 | 0.726 / 0.444 | 228 / 281 |
| `jq_mix` | 1.74 / 1.67 | 1.01 / 0.876 | 80 / 80 |

Visits count whole-process entries to `eval_expr`, including setup and
warm-up. Specialized loops can do substantial work outside that counter.
For example, Julia's matrix test took 8.90 / 7.05 seconds of T0 wall time.
Dividing the timed interval by all visits would understate per-visit costs.

The [typed log parser](../../test/benchmark/text/log_pipeline2.ls#L93)
scans each character and accumulates decimal digits. Its
[untyped counterpart](../../test/benchmark/text/log_pipeline.ls#L89)
uses native `split`, `index_of` and `slice`. The 3.58× time difference
therefore measures different work. Both text-search programs explicitly
convert text to code points before timing the three search algorithms.

### Repeated checks and first calls

These are medians from five fresh processes per tier, variant and workload.
The separate full sweep above keeps its original one sample per script.

| Workload | T0 execution ms U / T | AUTO execution ms U / T | Eager execution ms U / T | T0 peak MiB U / T |
|---|---:|---:|---:|---:|
| `json_gen` | 114.6 / 114.5 | 35.0 / 24.3 | 3.70 / 1.23 | 257.8 / 227.2 |
| `base64` | 425.6 / 436.4 | 16.8 / 19.7 | 6.35 / 6.07 | 100.0 / 109.8 |
| `array1` | 100.4 / 92.1 | 99.7 / 91.5 | 0.104 / 0.103 | 10.4 / 10.6 |
| `primes` | 279.0 / 264.3 | 50.7 / 45.9 | 1.65 / 0.86 | 11.4 / 11.5 |
| `nbody` | 527.9 / 456.6 | 103.1 / 33.5 | 2.21 / 1.42 | 10.5 / 10.8 |
| `sum` | 84.8 / 10.7 | 0.93 / 1.40 | 0.084 / 0.086 | 10.2 / 10.2 |
| `diviter` | 0.47 / 0.48 | 0.58 / 0.57 | 197.3 / 197.3 | 10.1 / 10.2 |
| `sieve` | 1.48 / 1.36 | 1.58 / 1.46 | 0.015 / 0.017 | 10.3 / 10.3 |
| `fib` | 87.5 / 83.3 | 5.22 / 4.19 | 0.51 / 0.54 | 10.2 / 10.2 |
| `ack` | 478.1 / 557.8 | 23.5 / 26.2 | 4.77 / 4.70 | 18.9 / 18.9 |
| `splay` | 801.8 / 2,217.6 | 270.4 / 267.5 | 191.5 / 194.9 | 183.2 / 191.8 |
| `gcbench` | 1,128.6 / 1,602.3 | 118.6 / 72.0 | 99.9 / 62.7 | 28.6 / 27.0 |

The untyped `ack` result changed from 747 ms in the screen to 478 ms
in the repeats. Its typed/untyped ranking reversed. Treat single-run
comparisons as screening evidence only.

**AUTO sees a different mix of interpreter work.** In separate instrumented
runs, AUTO retained about 0.009% of T0 visits on `text_search`, 0.19% / 0.03%
on `log_pipeline`, 0.34% / 0.28% on `matrix_statistics` and 3.5% / 2.2% on
`splay`. The corresponding values were 15.5% / 16.2% on `jq_mix` and
5.7% / 6.1% on `navier_stokes`. These are visit ratios. They cannot
predict the percentage of wall time saved.

**The two loops in `array1` expose a missed handoff.** The first fills
10,000 elements. The second performs a million reads. The
[handoff logic](../../lambda/runtime/interp.cpp#L6932) queues one loop
continuation and [checks its ordinal](../../lambda/runtime/interp.cpp#L6464)
at the head. The first loop can finish before publication, leaving the
second with no usable entry. This matches the
[earlier finding](Lambda_Impl_Interp_Tune2.md#126-benchmark-round-and-threshold-evidence-2026-10-03)
at today's 1,024-backedge threshold. AUTO recorded one compiled loop body
and all 14.1 million T0 visits. In three diagnostic runs per setting,
`LAMBDA_SATELLITE_SYNC=1` reduced median visits to about 11,300 and
wall time from 106.7 / 97.9 to 8.7 / 9.5 ms. On `primes` it left visit
counts unchanged and increased wall time. Keep asynchronous publication
and the default thresholds (D8.3.2–D8.3.4). Extra compiled images would
spend memory and give no benefit in forced T0.

## Original optimization proposals

### P26. Reuse private local string buffers

The interpreter's generic [text join](../../lambda/runtime/lambda-eval.cpp#L901)
copies the prefix because the result may have aliases. The
[planner](../../lambda/runtime/interp_plan.cpp#L1888) marks owned appends
for proven `var` outputs. Local accumulators such as `json` and `result`
miss this rule. Both variants recorded zero in-place appends in T0.

| Workload | T0 generic joins per run | T0 bytes copied | AUTO bytes copied U / T | Eager bytes copied U / T |
|---|---:|---:|---:|---:|
| `base64` | 1,333,506 | 2,226,778,487 | 47,322,491 / 57,985,393 | 2,966,077 / 2,966,075 |
| `json_gen` | 380,004 | 623,165,082 | 107,759,042 / 102,763,010 | 2,354,046 / 1,427,796 |

These counters sum bytes copied across a process. Peak memory depends on
which allocations overlap. Median eager RSS was only 19.5 / 20.1 MiB on
`base64` and 19.1 / 13.8 MiB on `json_gen`. Both Prettier variants also
copied 101.7 MB each in T0, though many of their joins may have no private
owner. Measure the eligible subset separately.

Extend [the existing proof](../../lambda/runtime/interp_plan.cpp#L1691)
to literal-initialized, unshared, uncaptured frame locals. Require a direct
self-prefix assignment whose suffix cannot observe or reborrow the owner.
For untyped slots verify both live tags before calling the existing
`fn_strcat`. Reuse the existing borrow and append flags. Keep every
observing read, return, snapshot and tier transfer sealed. Reject uncertain
ownership and retain the normal join on errors, nulls, non-text operands
or aliasing (S10.6.1v3, S9.1.2, S9.1.3v4). No second builder, larger
growth factor or retained buffer pool. Check cumulative copied bytes,
in-place counts and peak RSS together.

### P27. Skip container checks for scalars and shorten expression evaluation

In short stack samples, `eval_expr` and `eval_binary` together accounted
for 45% of leaf samples in untyped Mandelbrot, 52% in typed matrix
statistics and 43% in the typed log parser. The call chain through
[`interp_snapshot_binding_alias`](../../lambda/runtime/interp.cpp#L4963)
accounted for 143/782 Mandelbrot samples, 122/765 typed matrix samples and
124/782 typed Navier–Stokes samples. These percentages include callees and
should be considered separately from the leaf percentages.

1. Check the live value first. A plain integer, Boolean or inline float
   cannot share mutable container storage. Skip the AST ownership walk
   and array contract lookup for these values when no `var`-borrow
   bookkeeping is due. Keep coercion, assignment outcome and error handling
   in [`exec_binding_assign`](../../lambda/runtime/interp.cpp#L5690).
   This also benefits declarations. Confirm with snapshot and alias tests
   (S7.7.4v2, S9.1.2, S9.1.3v4).
2. For [binary operations](../../lambda/runtime/interp.cpp#L1752) on
   literal or plain local leaves, reuse `interp_frame_slot_read` and
   the existing constant and arithmetic facts. Guard the live tags, then
   use the shared comparison or arithmetic kernel. Omit scratch stores
   only across a proven non-allocating path. A miss must enter ordinary
   evaluation once, with left-to-right effects, source location, fuel,
   errors and short-circuiting preserved (S3.4, S4.1.1–S4.1.2, S10.2.3).
   A direct read gives no authority for a direct write. Keep scalar homes
   and GC roots current (D6.2.2, D6.3.3).

Measure those two changes separately on Mandelbrot, matrix statistics,
Navier–Stokes, `ack` and the small `sieve` control. There is already a
[planned local read](../../lambda/runtime/interp.cpp#L1716). The gain to
test is avoiding repeated calls into the walker and unnecessary work
around those reads.

### P28. Shorten dense indexing and length queries

Untyped `text_search` spent 98/779 samples under `fn_index` against 1/663
typed. Untyped matrix statistics showed 86/774 under the same helper.
In typed text search, `eval_call` and `lambda_invoke_system_function`
together took 15% of leaf samples. The inner loops repeatedly call
`len`. Measure that call separately before expanding to other built-ins.
The typed `array1` counter already shows 10,000 direct checked stores
for 10,000 writes. Prioritize its million reads.

- [The index arm](../../lambda/runtime/interp.cpp#L6169) already has a
  rooted receiver, an exact integer key and a typed packed-array path.
  Reuse the same decoder for a live rank-one, non-view numeric array
  with a supported element representation. Check bounds before decoding.
  Avoid allocating an `InterpFieldPlan` for every untyped access.
  Preserve the existing ordinary array and binary paths. Keep views,
  masks, multidimensional indexing and computed keys on their general
  paths (S7.1.1v3, S7.2.1–S7.2.2, S9.2.2v2).
- For a resolved, single-argument system `len` on an ordinary dense array,
  read the length from the rooted owner and return a checked packed
  integer. Bypass the general [call preparation](../../lambda/runtime/interp.cpp#L2201)
  only for a pure, plain argument. For the log parser, test direct ASCII
  access through the shared character helper under a live ASCII flag.
  Preserve code-point indexing, embedded NUL, invalid indices and nested
  `last`. Avoid decoded copies or offset tables (S2.5.9v2, S7.2.2).

### P29. Extend guarded integer loops without losing AUTO handoffs

Typed `sum` took 10.7 ms against 84.8 ms untyped on essentially the
same loop. T0 made 1,833 versus 12,003,333 evaluator visits. The
[linear loop executor](../../lambda/runtime/interp.cpp#L5335) currently
limits untyped loops to the closed-form subtraction case. Separately,
typed Collatz still took 7.87 seconds versus 19.55 untyped. Its
`interp_fast_int_eval` and `interp_fast_int_exec` routines accounted for
617/778 leaf samples combined.

- First allow the existing bounded linear executor to accept untyped
  locals after proving frame ownership, independent writes and finite
  integer operands. Reuse its eight-operation storage. Reject repeated
  targets, reads after writes, captures, shared homes, views and borrows.
  Use the existing int53 checks, commit a whole successful iteration,
  and resume at the first uncommitted iteration on a miss. Test overflow,
  poison, changing bounds, dependent writes, zero divisors and interrupts
  (S4.1.1–S4.1.2, S4.4.2, D4.3.3).
- Then move invariant checks on binding location and literal decoding
  out of the [conditional loop walk](../../lambda/runtime/interp.cpp#L5543).
  Retain the per-iteration rollback and interrupt poll. Do not generate a
  second instruction stream or add benchmark-specific algebra.
- Test forced T0 first. In AUTO avoid consuming an entire eligible loop
  without its publication checks. Account for the same backedges and
  stop at the normal loop-head handoff points, or leave those loops on
  their existing path (D8.3.2, D8.3.4). Check both `sum` and `diviter`
  for regressions. The fast result for `diviter` is specific to its shape.

### P30. Carry proven record layouts through typed boundaries

Typed `splay` took 2.77× the untyped median with almost identical T0
visit counts. It made **792,000 deep union validations**, compared with
zero in eager MIR. The validator appeared in 422/771 typed stack samples
and none of the untyped samples. Typed T0 copied fewer bytes in map
detachments (56.3 MB vs 65.5 MB). The evidence points first to admission.
The [recursive payload](../../test/benchmark/jetstream/splay2.ls#L253)
is a strong candidate. Trace the responsible return and parameter sites
before changing their handling.

For fresh maps whose keys and field representations prove exactly one
trusted union arm, investigate carrying that destination through a
single-use local to the return. Reuse the existing
[`interp_destination` path](../../lambda/runtime/interp.cpp#L3280)
and its no-field-plan fallback. Calling the current
[`plan_destination`](../../lambda/runtime/interp_plan.cpp#L703) on
more literals would allocate extra plans. Use only already available
shape and field proofs, with no added per-literal allocation. Preserve
existing arm selection and diagnostic order. Semantic compatibility
alone cannot authorize layout reads (D4.2.3–D4.2.5). Keep full checks
for ambiguous arms, mutable nested data without a current proof,
binders, computed keys and errors.

Typed `gcbench` showed a different problem. All 3,222,190 map admissions
hit an exact shape, and binding coercion appeared in 252/772 samples.
Typed Prettier had 2,680,064 exact hits in 2,715,392 map admissions.
Check whether a current exact-shape proof can answer these boundaries
earlier through [`interp_boundary_value_proven`](../../lambda/runtime/interp.cpp#L1277).
Keep the existing [deep-validation rules](../../lambda/runtime/lambda-eval.cpp#L16873)
on a miss. Do not add a cache or weaken validation to improve a counter.

## Acceptance criteria

1. Compare each change with the unchanged release on identical inputs
   and the same tier. Alternate baseline and candidate order for at
   least five pairs per target, then check the full suite. Require a
   reproducible reduction in the targeted work and elapsed time. Record
   both execution and process wall time for T0 and AUTO. Eager MIR
   remains a control for shared helpers.
2. **No peak-memory increase.** Compare per-script median peak RSS and
   geometric means separately for each variant and tier. Hold any
   positive delta for additional pairs and allocation tracing. Reject
   repeatable growth on even one workload. Do not offset it with savings
   elsewhere. Inspect the high-water outliers, including `json_gen`,
   `base64`, `ack`, `spelling`, `jq_mix` and `jq_tree`.
3. Check AST sizes, planner allocations, scratch and root slot counts,
   native stack usage and resident code. Keep frames static and roots
   precise (D6.1.1v3, D6.1.2). Reuse AST facts (D8.2.5) and avoid inline
   caches or per-site feedback (D7.4.1). A change that adds no heap
   allocations can still raise peak RSS.
4. Require all currently admitted goldens to keep passing without
   fallback. Run focused tests under forced and poisoned GC, synchronous
   and asynchronous promotion, then `make test-lambda-interp` and
   `make test-lambda-baseline` for the implementation. Track
   [typed jq BF](../Lambda_Issue_Ledger.md#t0-bare-array-index-assignment)
   separately. Admission changes would change the comparison population.

## Reproduction and limits

Use the release hash recorded in the data. For example, from the repository
root with that release installed as `lambda.exe` run

```sh
LAMBDA_EXEC_BACKEND=interp LAMBDA_TIER=interp LAMBDA_RSS_REPORT=1 ./lambda.exe run test/benchmark/text/text_search2.ls
```

The sweep used [the benchmark process helper](../../test/benchmark/benchmark_process.py)
for Darwin `wait4.ru_maxrss` in bytes. It used the canonical suite list,
both script paths and the strict timing parser. Compare output after
removing timing and outer whitespace with the corresponding `.txt` or
Prettier's full `.formatted.txt`. The first 12-second screen timed out
on five scripts. Each completed under a 600-second allowance and only
the completed attempts enter the results. For the reference, take
`exec_ms`, `wall_ms` and `peak_rss_bytes` from the same
`_status_detail` sample per engine. The reference and T0 sweep ran at
different times. Use the rotated five-run checks for stronger comparisons.

Separate diagnostic processes collected AUTO execution profiles, copy
counters and synchronous-publication probes. Native stacks came from
short macOS `sample` windows of up to one second at 1 ms intervals on
a private release relink with local symbols. Its machine code differed
from the timing binary. Use those samples to identify likely costs,
especially where they agree with the original binary's counters. They
can include warm-up and do not estimate whole-run speedups. The JSON
records top-of-stack counts and selected inclusive counts separately.
All benchmark times, RSS, visit counts and copy counters used the
original release.

## Implementation results

P26–P30 lowered median execution time on **119 of 143** admitted T0
scripts and **99 of 144** AUTO scripts. Both variants used less peak RSS
by geometric mean. **The per-script memory criterion remains unmet.**
The changes are measured together. Counters identify the work removed,
but the timings do not isolate the contribution of each change.

### Release measurements

[Paired measurements and counters](../../test/benchmark/interpreter_tuning_20270102.json)
compare release `571308291a98` from `2c80a75bb` with `f678b7fe9bba`
including the lifetime guard. Both used the same Darwin arm64 release
configuration and the same benchmark inputs. Negative changes mean less
time or memory. Each script contributes one ratio of medians to the
geometric mean, regardless of its pair count.

| Tier and variant | Scripts | Execution change | Wall change | Peak RSS change | Peak RSS in MiB, control → candidate |
|---|---:|---:|---:|---:|---:|
| T0 untyped | 72 | −14.8% | −11.6% | −6.4% | 19.21 → 17.98 |
| T0 typed | 71 | −12.6% | −10.3% | −7.7% | 19.66 → 18.15 |
| AUTO untyped | 72 | −4.4% | −3.0% | −3.5% | 31.40 → 30.32 |
| AUTO typed | 72 | −3.9% | −2.8% | −3.8% | 28.18 → 27.11 |

The main comparison used four workers, each running one fresh child at
a time on a disjoint set of cases. Some correctness tests and additional
measurement batches ran concurrently. Repeated pairs alternate build
order within a batch. The table includes serial follow-ups for noisy
cases. Absolute times depend on system load. The one-pair results are
screening observations. The JSON includes all pairs, including a separate
16-script eager MIR control. Its small sample is excluded from both tiers
above. Across the three modes there are 1,371 successful pairs.

Follow-ups included scripts selected for higher time or memory. To
check how that selection affected the summary, the initial sweep alone
reduced T0 execution by 15.9% untyped and 11.7% typed, and T0 peak RSS
by 5.7% and 7.6%. AUTO execution fell 4.7% and 2.8% in that sweep,
and AUTO peak RSS fell 4.1% and 3.6%. The JSON records the initial
pair counts and the follow-up method.

| Selected T0 case | Pairs | Execution ms | Change | Wall ms | Peak RSS MiB |
|---|---:|---:|---:|---:|---:|
| `base64` U | 5 | 563.59 → 205.17 | −63.6% | 581.64 → 217.12 | 134.06 → 29.14 |
| `base64` T | 5 | 543.46 → 246.45 | −54.7% | 559.69 → 261.95 | 138.55 → 29.44 |
| `json_gen` U | 5 | 143.75 → 59.82 | −58.4% | 168.95 → 70.27 | 287.72 → 29.70 |
| `json_gen` T | 5 | 149.06 → 68.07 | −54.3% | 169.40 → 81.75 | 338.00 → 29.69 |
| `mandelbrot` U | 5 | 2,541.67 → 2,202.75 | −13.3% | 2,550.58 → 2,215.36 | 10.62 → 10.67 |
| `matrix_statistics` T | 5 | 4,071.61 → 3,259.90 | −19.9% | 8,091.36 → 6,517.99 | 14.44 → 14.36 |
| `navier_stokes` T | 5 | 5,953.56 → 5,267.69 | −11.5% | 5,969.79 → 5,279.34 | 21.94 → 22.00 |
| `array1` U | 5 | 107.60 → 69.66 | −35.3% | 115.68 → 81.46 | 10.59 → 10.47 |
| `array1` T | 5 | 97.76 → 78.54 | −19.7% | 109.45 → 88.56 | 10.78 → 10.86 |
| `text_search` U | 1 | 124,961.00 → 97,149.00 | −22.3% | 124,978.46 → 97,159.15 | 15.48 → 15.44 |
| `text_search` T | 1 | 117,196.00 → 87,873.80 | −25.0% | 117,214.99 → 87,891.54 | 15.17 → 15.23 |
| `sum` U | 5 | 97.49 → 6.04 | −93.8% | 108.58 → 20.22 | 10.34 → 10.33 |
| `sum` T | 5 | 12.44 → 6.38 | −48.7% | 24.30 → 18.24 | 10.36 → 10.39 |
| `collatz` T | 5 | 9,255.35 → 5,906.67 | −36.2% | 9,266.09 → 5,914.19 | 10.39 → 10.41 |
| `splay` T | 5 | 2,652.60 → 1,051.86 | −60.3% | 2,704.57 → 1,083.14 | 192.09 → 107.98 |
| `gcbench` T | 5 | 1,737.92 → 1,552.71 | −10.7% | 1,754.38 → 1,571.90 | 27.19 → 27.31 |
| `prettier_ast` T | 5 | 4,566.95 → 4,453.91 | −2.5% | 4,586.90 → 4,467.33 | 38.69 → 38.38 |
| `spelling` T | 17 | 1,553.16 → 1,450.47 | −6.6% | 1,590.85 → 1,483.92 | 78.30 → 79.92 |
| `jq_mix` U | 17 | 1,912.22 → 1,903.94 | −0.4% | 1,939.13 → 1,936.83 | 352.22 → 355.03 |
| `jq_mix` T | 17 | 2,036.30 → 2,014.60 | −1.1% | 2,071.69 → 2,033.76 | 499.42 → 497.41 |
| `jq_tree` T | 17 | 4,024.56 → 3,908.19 | −2.9% | 4,131.25 → 4,040.61 | 485.77 → 487.48 |
| `havlak` T | 5 | 6,995.77 → 6,678.87 | −4.5% | 7,030.25 → 6,707.02 | 133.56 → 87.94 |

Every value pair reads from control to candidate. U means untyped and T
means typed. The `text_search` times include more than 14.5 billion
evaluator visits per script. Those counts stayed the same.

### Regressions and memory limits

Of the 143 admitted T0 scripts, 69 had higher median RSS. In AUTO,
66 of 144 did. The aggregate improvements therefore do not satisfy
criterion 2. Several small increases persisted across repeated runs.

| T0 script | Additional median RSS | Pairs with higher RSS | Tracked peak bytes on both releases |
|---|---:|---:|---:|
| `ray` T | 112 KiB | 11 of 11 | 435,689 |
| `json` U | 96 KiB | 11 of 11 | 769,051 |
| `fib` T | 64 KiB | 10 of 11 | 367,465 |
| `tak` T | 48 KiB | 11 of 11 | 367,691 |
| `microdiff` U | 48 KiB | 10 of 11 | 966,442 |

Separate diagnostic runs used `MEMTRACK_MODE=STATS` and
`LAMBDA_MEMORY_STATS=1`. For these five cases both releases showed
identical tracked allocation counts and peaks. These counters cover
only part of the process. The additional resident pages remain
unexplained. Moving the certificate guard out of line did not eliminate
the increases, so that experiment was discarded.

Larger processes showed more variation. In T0, median RSS rose
2.81 MiB on untyped `jq_mix` (9 of 17 pairs higher), 1.625 MiB on
typed `spelling` (7 of 17) and 1.72 MiB on typed `jq_tree` (12 of 17).
In two separate untyped `jq_mix`
diagnostic pairs both builds recorded identical copy counters, 16
collections and a final 96 MiB data threshold. The initial AUTO
untyped `cube3d` increase of 21.25 MiB over three pairs reversed to
a decrease of 5.92 MiB over eight serial follow-up pairs.

Execution regressed on several recursive workloads. In seven T0 pairs,
untyped `deriv` took 6.4% longer, untyped `list` 6.3%, untyped
`divrec` 5.4%, and `fibfp` 5.4% untyped and 4.4% typed. Untyped
`prettier_ast` took 3.8% longer in five pairs while the typed script
improved by 2.5%. The timings do not identify the cause. A follow-up
could count failed integer guards on floating-point and recursive paths.

### Changes and safeguards

| Change | Work removed | When ordinary evaluation still applies |
|---|---|---|
| P26 | The [planner](../../lambda/runtime/interp_plan.cpp#L1638) recognizes a direct self-append or a typed temporary consumed by the next assignment. The existing string builder reuses capacity. | Ordinary reads and tier transfers seal private prefixes. Shared locals, closures, observing suffixes and non-string operands retain snapshot semantics (S9.1.2, S10.6.1v3). |
| P27 | Immediate scalars skip container alias checks. [Integer expressions](../../lambda/runtime/interp.cpp#L1752) can consume two local or literal leaves directly. | A missed guard falls through before either operand executes. Saturation, errors, short circuits and constant-evaluation fuel keep the ordinary rules (S4.1.2, S7.7.4v2, S10.2.3). |
| P28 | A checked rank-one numeric read uses the live lane. Local array `len` skips general call preparation. String reads use the shared ASCII helper. | Views, higher ranks, general calls and Unicode retain their shared helpers. The receiver stays rooted throughout nested `last` and index evaluation (S7.2.2, S9.2.2v2, D6.3.3). |
| P29 | The [loop walker](../../lambda/runtime/interp.cpp#L5543) validates slots at entry and reads parsed literals. Independent untyped writes can use the bounded linear executor. | Staged writes commit together. The conditional executor saves all targets and restores them on failure. Active AUTO handoffs retain their head checks for newly eligible loops (D8.3.2, S4.1.2). |
| P30 | Both tiers share the single-use and unique-arm checks. A [fresh record](../../lambda/runtime/interp.cpp#L3214) can use a trusted destination when each field already fits. Exact arm membership can discharge a later boundary. | Ambiguity, missing proofs, computed keys and binders keep ordinary admission. A destination hint cannot force a conversion or suppress a diagnostic (D4.2.5). |

The first P30 version lowered typed `splay` execution from 2,196 to
958 ms, but median peak RSS grew from 195 to 210 MiB across five pairs.
The diagnostic run showed fewer collections and a larger nursery trigger.
The revised version [materializes](../../lambda/runtime/const_materialize.cpp#L234)
an all-literal `int[]` field of a proven single-use returned record once
in the unit's constant pool. Its static storage forces detachment on write
(D5.1.1, D5.4.2, S9.1.2). This removed 3,840,000 element evaluations
in typed `splay` and left GC pacing unchanged.

No AST node, frame, scratch budget or root set grew (D6.1.1v3, D6.1.2).
The previous per-site numeric index plans and the loop's 32-entry literal
table were removed. Clang `-fstack-usage` on the release translation unit
without link-time optimization reported 208 → 192 bytes for `eval_expr`,
96 → 96 for `eval_binary`, and 1,376 → 240 + 768 bytes for the integer
loop and its now out-of-line linear helper. These are compiler estimates.
Both linked executables have the same `__TEXT` and `__DATA` segment sizes.
The constant pool retains one header and its packed values per eligible
vector, even if the function is never called. Static and immortal arrays
cannot retain a certificate from an execution heap that can die before
the unit (D5.1.2, D8.5.1). A native regression test failed before that
guard and passes with it.

### Work counters

Separate T0 diagnostic processes enabled `COW_EXEC_PROFILE`. The copy
counts below are cumulative for the process. Peak RSS is measured
independently with profiling disabled.

| Workload | Counter | Control | P26–P30 |
|---|---|---:|---:|
| `base64`, each variant | String bytes copied | 2,226,778,487 | 5,966,487 |
| `base64`, each variant | In-place appends | 0 | 332,400 |
| `json_gen`, each variant | String bytes copied | 623,165,082 | 7,559,070 |
| `json_gen`, each variant | In-place appends | 0 | 19,880 |
| `sum`, untyped | Evaluator visits | 12,003,333 | 1,833 |
| `splay`, typed | Deep union checks | 792,000 | 0 |
| `splay`, typed | Map reifications | 12,000 | 0 |
| `gcbench`, typed | Map admissions | 3,222,190 | 0 |
| `prettier_ast`, typed | Map admissions | 2,715,392 | 735,232 |

Prettier still copied 101,716,836 string bytes in typed T0. The local
append rule does not cover its remaining joins.

### Correctness

The four expanded procedure goldens cover published string snapshots,
dynamic string and array operands, Unicode and NUL indexing, overflow and
remainder recovery, dependent writes, and recursive record admission.
They also verify that mutating one returned vector leaves the next
invocation unchanged. All four matched under forced T0, AUTO and eager
MIR, including runs with GC on each allocation, freed memory poisoning,
and promotion thresholds of one with synchronous and asynchronous
publication (D6.3.3, D8.3.2).

Two existing interpreter fixtures also failed against the control. The
generated coordinate-write test now propagates the checked call's error
as required by S7.7.6v2. The LaTeX golden includes the default enumeration
class added by `cac279ac3`. Both control tiers and the candidate produced
identical output, and the renderer and CSS already select that class.

The final `make test-lambda-interp` passed all 1,612 tests.
`make test-lambda-baseline` passed 5,383 with three XML validator tests
skipped. Both suites ran with local socket access. Both releases matched
the 143 admitted T0 goldens without fallback and all 144 AUTO goldens.
The existing [typed jq BF exclusion](../Lambda_Issue_Ledger.md#t0-bare-array-index-assignment)
remains E501 on `AST_NODE_INDEX_ASSIGN_STAM` under forced T0.
