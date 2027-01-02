# Lambda interpreter performance after Result56

2027-01-02 · Darwin arm64 · Release · Proposals P26–P30

**Start with private string appends (P26).** They have the clearest
opportunity to save both time and memory. For the largest reduction in
total interpreter time, follow with scalar expressions and indexed reads
(P27–P28). Keep the integer-loop and typed-record changes independent so
their correctness, time and memory can each be verified. These are
proposals. No runtime changes or projected speedups are included.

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
[handoff logic](../../lambda/runtime/interp.cpp#L7142) queues one loop
continuation and [checks its ordinal](../../lambda/runtime/interp.cpp#L6548)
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

## Optimization proposals

### P26. Reuse private local string buffers

The interpreter's generic [text join](../../lambda/runtime/lambda-eval.cpp#L901)
copies the prefix because the result may have aliases. The
[planner](../../lambda/runtime/interp_plan.cpp#L1852) marks owned appends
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

Extend [the existing proof](../../lambda/runtime/interp_plan.cpp#L1636)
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
[`interp_snapshot_binding_alias`](../../lambda/runtime/interp.cpp#L4907)
accounted for 143/782 Mandelbrot samples, 122/765 typed matrix samples and
124/782 typed Navier–Stokes samples. These percentages include callees and
should be considered separately from the leaf percentages.

1. Check the live value first. A plain integer, Boolean or inline float
   cannot share mutable container storage. Skip the AST ownership walk
   and array contract lookup for these values when no `var`-borrow
   bookkeeping is due. Keep coercion, assignment outcome and error handling
   in [`exec_binding_assign`](../../lambda/runtime/interp.cpp#L5783).
   This also benefits declarations. Confirm with snapshot and alias tests
   (S7.7.4v2, S9.1.2, S9.1.3v4).
2. For [binary operations](../../lambda/runtime/interp.cpp#L1713) on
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
[planned local read](../../lambda/runtime/interp.cpp#L6037). The gain to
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

- [The index arm](../../lambda/runtime/interp.cpp#L6253) already has a
  rooted receiver, an exact integer key and a typed packed-array path.
  Reuse the same decoder for a live rank-one, non-view numeric array
  with a supported element representation. Check bounds before decoding.
  Avoid allocating an `InterpFieldPlan` for every untyped access.
  Preserve the existing ordinary array and binary paths. Keep views,
  masks, multidimensional indexing and computed keys on their general
  paths (S7.1.1v3, S7.2.1–S7.2.2, S9.2.2v2).
- For a resolved, single-argument system `len` on an ordinary dense array,
  read the length from the rooted owner and return a checked packed
  integer. Bypass the general [call preparation](../../lambda/runtime/interp.cpp#L2504)
  only for a pure, plain argument. For the log parser, test direct ASCII
  access through the shared character helper under a live ASCII flag.
  Preserve code-point indexing, embedded NUL, invalid indices and nested
  `last`. Avoid decoded copies or offset tables (S2.5.9v2, S7.2.2).

### P29. Extend guarded integer loops without losing AUTO handoffs

Typed `sum` took 10.7 ms against 84.8 ms untyped on essentially the
same loop. T0 made 1,833 versus 12,003,333 evaluator visits. The
[linear loop executor](../../lambda/runtime/interp.cpp#L5408) currently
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
  out of the [conditional loop walk](../../lambda/runtime/interp.cpp#L5631).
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
[`interp_destination` path](../../lambda/runtime/interp.cpp#L3226)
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
original release. The measurements do not establish memory neutrality
for any proposed implementation.
