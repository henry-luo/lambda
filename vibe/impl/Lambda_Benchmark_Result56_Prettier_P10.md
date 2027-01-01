# Prettier performance after P10

2027-01-01 · Darwin arm64 · [P6–P10 results](Lambda_Benchmark_Result56_Prettier_Jq.md#implementation-follow-up)

## Completion record

2027-01-02 · P11–P15 implemented on master c3d9e3719 with the local P1–P10 changes.
The release, paired comparisons, 72 focused tests, two satellite and handoff
tests, width and GC checks and 288 benchmark output comparisons passed.
The Lambda baseline passed with three existing skips. The verified release
is restored. The measurements below supersede the experimental
recommendations in the original investigation.

## AUTO string copying during warm-up

2027-01-02 · Follow-up to P15 · Darwin arm64

**Median AUTO string copying fell 97.0%, from 162.61 MB to 4.90 MB.**
The optimized formatter finished all 256 rounds 2.3% faster. The source,
fixture, promotion thresholds and background compilation policy stayed
fixed. This section compares the P15 release below with the follow-up
release `fe386460fb3a95886367a6ddd7e64becaf3c9cbb22bcdb391c042e0c9d1ca8ad`.

### Where the copies came from

Before native publication, T0 evaluated each `out = out ++ piece` in
`render_into` through the general `fn_join`. The join had no ownership
information, so it recopied the entire prefix on each leaf. A single
interpreted document copied 7,600,379 bytes for 6,820 bytes of output.
The delay until publication determined how many times AUTO paid that cost
(D8.3.2–D8.3.4).

The [frame planner](../../lambda/runtime/interp_plan.cpp) now checks each
exact `var string` output. It accepts direct self-appends and reborrows of
the same recursive parameter. An observed prefix, a replacement, or a
capture disqualifies the writer. For two runtime strings the
[interpreter](../../lambda/runtime/interp.cpp) uses the existing growing
buffer with both operands rooted. Other operands keep general join
dispatch (S10.6.1v3, D6.3.3).

An unshared literal-initialized local can keep the buffer across successive
borrows. Ordinary reads freeze it. The MIR planner now accounts for a
buffer received through a borrow even if the caller never appends directly.
Projected or untracked homes seal the string on publication (S9.1.1,
S9.1.2, S9.1.3v4, S9.3.1, D5.4.6). Staging the result of `fn_strcat_chr`
before tagging also prevents a second append on the Unicode fallback.

### Release measurements

The table gives bytes copied by the string builder. The 256-round AUTO
row uses the median of five alternating pairs with only `COW_EXEC_PROFILE`
enabled. The other rows include execution and caller profiling. Additional
profiling shifts publication timing, so only compare within a row.

| Optimized formatter | P15 bytes | Follow-up bytes |
|---|---:|---:|
| Interpreter, 1 round | 7,600,379 | 20,978 |
| AUTO, 8 rounds | 60,801,860 | 167,117 |
| AUTO, 256 rounds | 162,605,946 | 4,901,933 |
| AUTO, 256 rounds, synchronous publication | 4,861,020 | 4,861,020 |
| Eager JIT, 256 rounds | 4,860,979 | 4,860,979 |

The interpreter reused its buffer 2,151 times per document. Over 256
rounds AUTO and JIT both reused it 550,656 times. The remaining bytes
include the output itself, buffer growth and other joins. In the five
AUTO pairs the P15 range was 136.01–165.84 MB. The follow-up range was
4.898–4.903 MB. A separate AUTO run with caller and execution profiling
went from 205.39 MB to 4.92 MB.

Each wall measurement used a new process, alternating release order,
normal logging, no profiling and no concurrent build. The same source
ran on both sides. Every output matched the full golden and checksum
56483873. Intervals are paired 95% bootstrap estimates of the wall
median ratio with 10,000 resamples and seed 20270102.

| Tier and formatter | P15 wall ms | Follow-up wall ms | Change | Interval | Wins |
|---|---:|---:|---:|---:|---:|
| AUTO optimized, 8 rounds | 64.16 | 58.98 | −8.1% | −23.0% to +6.6% | 16/20 |
| AUTO optimized, 256 rounds | 376.86 | 368.08 | −2.3% | −3.0% to −1.9% | 20/20 |
| AUTO original typed, 256 rounds | 458.56 | 457.73 | −0.2% | −0.8% to +0.5% | 12/20 |
| JIT optimized, 256 rounds | 206.62 | 206.81 | +0.1% | −0.5% to +0.7% | 9/16 |
| JIT original typed, 256 rounds | 334.56 | 332.03 | −0.8% | −1.4% to −0.1% | 13/16 |

The eight-round wall estimate is noisy. Its timed loop improved in all
20 pairs, with medians of 52.72 and 45.56 ms. The optimized 256-round
AUTO loop went from 363.31 to 356.06 ms.

The [regression fixture](../../test/lambda/mvp/mir_mvp_string_outputs.ls)
checks snapshots across recursive and separate calls, a plain argument
that aliases a borrow, container insertion, a projected field, Unicode
and dynamic suffixes. The [performance guard](../../test/benchmark/test_lambda_mir_mvp.py)
holds AUTO below promotion for one full document and bounds copying by
eight times the golden file size. This avoids a timing-dependent pass.

All 73 focused checks, the satellite GC and loop handoff checks, and all
288 benchmark output comparisons passed. Both formatters matched the P15
reference at 11 widths in four tier configurations. They also passed eight
two-round GC checks with freed-memory poisoning and 40 asynchronous
first-hit runs. Seven runtime fixtures passed 42 additional AUTO checks
across synchronous and asynchronous promotion and three GC settings.
`make test-lambda-baseline` passed 5,362 tests with zero failures and
three existing validator skips. The restored release matched the recorded
hash and passed the snapshot fixture.

<a id="p11p15-implementation"></a>

## P11–P15 implementation

**The unchanged typed benchmark improved from 626.84 to 452.61 ms AUTO
wall time (−27.8%).** With the opt-in formatter the combined improvement
was 41.3% in AUTO and 39.3% in eager JIT. Eager JIT remains the fastest
choice for this 256-round test. The untyped and typed suite scripts, input,
goldens and v56 archive are unchanged.

```sh
python3 test/benchmark/text/generate_prettier_variant.py
LAMBDA_EXEC_BACKEND=jit ./lambda.exe run test/benchmark/text/prettier_ast2.ls
LAMBDA_EXEC_BACKEND=jit ./lambda.exe run temp/prettier_ast_optimized.ls
```

### Matched release measurements

Each row starts its own P10 control. Ten alternating fresh-process pairs
per AUTO row and eight per JIT row, with normal logging, no profiles and
no competing builds. The columns give median milliseconds and the change
between wall medians. Wins count lower wall time within a pair. Every run
matched the complete formatted output and checksum 56483873. The timed
loop reads the same parsed AST and rebuilds and renders every document.

| Tier and formatter on P10 → final runtime | P10 loop | Final loop | P10 wall | Final wall | Change | Wins |
|---|---:|---:|---:|---:|---:|---:|
| AUTO original typed → same | 614.35 | 440.18 | 626.84 | 452.61 | −27.8% | 10/10 |
| AUTO original typed → optimized | 619.64 | 357.23 | 631.11 | 370.64 | −41.3% | 10/10 |
| AUTO optimized → same | 357.38 | 361.37 | 369.92 | 374.32 | +1.2% | 3/10 |
| AUTO original untyped → same | 774.15 | 694.81 | 787.00 | 707.99 | −10.0% | 10/10 |
| JIT original typed → same | 233.65 | 225.78 | 336.14 | 327.28 | −2.6% | 7/8 |
| JIT original typed → optimized | 233.60 | 121.34 | 335.64 | 203.64 | −39.3% | 8/8 |
| JIT optimized → same | 121.57 | 121.36 | 204.87 | 203.19 | −0.8% | 6/8 |

The 48.1% reduction in the JIT loop combines engine and formatter changes.
The two gains overlap. The new formatter no longer has the original
mutually recursive render and width walks, and its AUTO wall median rose
4.4 ms when holding the optimized source fixed. A 24-pair repeat of this
last comparison split evenly at 12 wins per runtime. Its wall medians
were 381.23 and 381.58 ms (+0.1%, paired 95% interval −0.7% to +0.9%).

### Promotion safeguards

[P11](../../lambda/runtime/mir/mir_lower.cpp) resolves the original
function and copied satellite header through the same planned identity
for both loop conversion and the second-edge exclusion. The promoted
private `roll` peer entered once and allocated one record in ten steps.
The sibling read in `lag` still forced ten records. The second back edge
in `remember` preserved the saved record (S9.1.2, D6.3.1, D7.3.3).

[P12](../../lambda/runtime/mir/mir_driver.cpp) keeps the two-definition
entry budget unless a small function has an eligible direct callee that
calls it back. The evaluator finds that edge from the frozen AST index
and gives it priority. Expanded groups admit at most eight definitions
and 384 indexed body nodes in total. Procedures, closures, async functions,
generators and unindexed bodies cannot expand the group. Loop continuations
retain three slots. Entry hits, queued and compiled peer exclusions,
boxed public entry and safe-point publication are unchanged
(D7.4.2, D8.3.2–D8.3.4).

An initial 1,024-node budget also widened the large AST dispatcher.
It cost 13.3% at eight rounds. A diagnostic exclusion of those branches
restored the short run, motivating the smaller budget. No source names
or benchmark inputs enter the policy.

| Unchanged workload | Pairs | P10 wall ms | Final wall ms | Change |
|---|---:|---:|---:|---:|
| AUTO typed Prettier, 1 round | 10 | 27.69 | 27.25 | −1.6% |
| AUTO typed Prettier, 8 rounds | 10 | 111.88 | 110.75 | −1.0% |
| AUTO typed Prettier, 8 rounds, repeat | 24 | 113.10 | 113.54 | +0.4% |
| AUTO typed Prettier, 32 rounds | 10 | 163.06 | 149.98 | −8.0% |
| AUTO AWFY DeltaBlue typed | 10 | 226.16 | 228.55 | +1.1% |
| AUTO AWFY DeltaBlue typed, repeat | 24 | 227.80 | 228.27 | +0.2% |
| JIT AWFY DeltaBlue typed | 8 | 267.76 | 263.54 | −1.6% |
| AUTO AWFY Richards typed | 10 | 244.87 | 246.13 | +0.5% |
| AUTO JetStream Splay typed | 10 | 292.92 | 293.87 | +0.3% |

The small positive deltas remain visible. DeltaBlue's 24-pair repeat
won only 8 pairs, although the median difference was under 0.5 ms.
The large global-cap regression did not recur. With deterministic
publication, the final default and a three-slot diagnostic cap produced
identical DeltaBlue body and instruction counts (57 bodies, 49,217
MIR instructions). A cap of two also trims loop continuations.

The paired bootstrap used 10,000 resamples and seed 20270102. Its
two-sided 95% interval for the AUTO wall change on the 256-round control
was −28.5% to −26.9%. For the 24-pair repeats the intervals were −0.4%
to +3.1% for DeltaBlue and −1.1% to +2.5% for eight rounds. These samples
cannot rule out small regressions.

Six further paired caller profiles on the **final runtime** compared
`LAMBDA_SATELLITE_CLUSTER_CAP=2` with default selection on original typed
Prettier. Both emitted 39 images. Median generic `fn_call_borrowed_into`
calls fell from 2.84 million to 1.74 million. Total instrumented MIR
instructions rose from 33,815 to 34,825 and compiled bodies from 48 to
52, including 9 and 13 repeated body names. Median queue-to-publication
time for `render_doc` rose from 149.4 to 151.9 ms. This is a diagnostic
cost comparison. Profiling adds instructions and affects queue timing.

`LAMBDA_EXEC_PROFILE=1` adds `satellite_body` counts by source name,
`satellite_insns` by target and `satellite_publish_us` for successfully
published ordinary entries. Counts aggregate names across images.
Use `LAMBDA_EXEC_PROFILE_CALLERS=1` for the associated call edges and
`LAMBDA_EXEC_PROFILE_OUT` for the TSV path (D6.4.4).

### Typed construction and rendering

- **P13** uses the existing checked pointer-array finalizer for eligible
  fresh empty literals. Only the empty sequence has unconditional proof.
  A nonempty splice still checks the actual elements. Open, nullable,
  constrained, counted and binder-dependent contracts keep ordinary
  admission (D3.4.5, D4.2.6, S11.4.10). Eager lazy checks in the original
  workload fell from 101,121 to zero.
- The [Lambda variant](../../test/benchmark/text/prettier_ast_optimized.ls.in)
  passes a view of the input nodes and statement mode to the join.
  A single comprehension prints each child once and emits separators
  directly into the typed array. Calls to `fn_join_fresh_array_item`
  fell from 257,024 to 5,376 in eager JIT (S2.5.6, S9.3.1).
- **P14** gives the root one private output string. The renderer borrows
  the output and returns the updated column, propagating failure before
  the root publishes the string (D5.4.6, S7.7.3). The combined JIT
  variant reduced map allocations from 2,257,156 to 961,284 and copied
  string bytes from 38.43 MB to 4.86 MB.
- **P15** stores width on each immutable document. Concatenation saturates
  at the large-length limit, groups and indent forward their child width,
  and if-break uses its flat branch. A typed text helper computes length
  once. The recursive width walk disappeared and JIT `fn_len_s` calls fell
  from 1,316,864 to 483,328 (S7.7.2v2, S12.1.1v5).

The [generator](../../test/benchmark/text/generate_prettier_variant.py)
shares the original AST traversal, fixture settings, indentation, timer
and checksum. The fused traversal, destination passing and cached width
are explicit formatter changes. General compiler fusion, escaping record
elimination and transactional string forwarding would need additional
alias and failure-order proofs.

The original AUTO script now copies 41.39 MB versus P10's 101.60 MB in
a separate profile. The optimized script still copied 187–203 MB during
two asynchronous runs. Synchronous publication at default hit thresholds
reduced that to 4.86 MB. The [warm-up follow-up](#auto-string-copying-during-warm-up)
above identifies the T0 copy site and measures the fix.

### Verification and reproduction

- Darwin arm64, main checkout `c3d9e3719` plus P1–P10, then these changes.
  The original P10 control hash is recorded below. Final
  `make build-release-compile` SHA-256
  `b75415d849c0c384464ac2147a05f350018740c0344931b3c92743276644ee97`.
  The existing v56 files retain their original provenance.
- All 144 suite scripts matched goldens in each of JIT and AUTO.
  The 72 focused checks and two satellite GC and loop handoff tests passed.
  `make test-lambda-baseline` passed 5,360 tests with zero failures.
  The three existing XML validator skips were malformed structure,
  namespace conflicts and invalid encoding.
  The [fixture](../../test/lambda/mvp/mir_mvp_text_queries.ls) covers sibling
  aliases, empty arrays and forced promotion. Six recursive and typed
  fixtures passed 36 synchronous and asynchronous AUTO checks across
  normal, every-allocation and seeded GC with freed-memory poisoning.
- Both scripts matched eager P10 byte-for-byte at widths 1, 20, 40, 59,
  60, 61, 79, 80, 81, 120 and 1000 in interpreter, JIT, default AUTO and
  first-hit synchronous AUTO. Two-round outputs also matched with seeded
  GC in all four settings and in 40 first-hit asynchronous runs across
  one, two, four and eight worker threads.
- Local samples and verification logs are in `temp/p1115/`. Use
  `release-pairs.json` for all timing pairs and bootstrap bounds, `b-metrics.json`,
  `b-campaign.log`, `b-later.log`, `b-gate.log`, `b-validate.log`,
  `b-verify.log` and `b-baseline.log`. The original prototype evidence
  below predates implementation.

## Original P10 investigation

The following recommendations and measurements describe the earlier
experiments before the implementation above.

**For the existing 256-round test, use eager JIT now. For the runtime, fix self-tail recognition first and widen promotion groups selectively.** A release prototype ran the unchanged typed script in 442 ms under AUTO, down from 639 ms. A separate rewrite of the formatter nearly halved the JIT workload. Keep the two comparisons separate when tracking engine progress.

```sh
LAMBDA_EXEC_BACKEND=jit ./lambda.exe run test/benchmark/text/prettier_ast2.ls
```

## What can be gained

Eight fresh processes per configuration in rotating order. All used the same AST, width 80 and 256 complete document builds and renders. Each row matched the full formatted golden and checksum 56483873. These are medians in milliseconds. Compare wall times across tiers because AUTO can compile during the timed region (D8.3.1v3, D8.3.2).

| Engine | Formatter | Tier | In-script | Process wall |
|---|---|---|---:|---:|
| P10 | Original typed | AUTO | 627.70 | 639.18 |
| P11 + P12 experiment | Original typed | AUTO | 428.83 | 441.90 |
| P10 | Original typed | JIT | 235.44 | 338.99 |
| P10 | P13–P15 experiment | JIT | 121.38 | 203.47 |
| P10 | P13–P15 experiment | AUTO | 355.81 | 368.58 |
| P11 + P12 experiment | P13–P15 experiment | AUTO | 343.71 | 356.89 |

The engine experiment won 8/8 AUTO pairs on the original script, saving 30.9% wall time. On the revised formatter it saved a further 3.2% over the revised formatter alone. The two optimizations remove overlapping work. The original **untyped** test also improved in a separate six-round comparison, 786.08 → 677.00 ms AUTO wall (−13.9%, 6/6). Its P10 eager JIT wall time was 566.13 ms.

A fresh six-run reference comparison measured **33.21 ms C2MIR vs 228.16 ms typed Lambda JIT** in-script, and **89.11 vs 328.49 ms** wall. The [C port](../../test/benchmark/text/c2mir/prettier_ast.c#L1050) resets document and child-pointer arenas every round, emits separators while visiting nodes, and writes into one output buffer. Its timer wraps the C main body, including input and checksum. Lambda times just the formatting loop and prints the whole document later. C2MIR checks the checksum only. The ratio is directional.

Seven runs with clocks around the two stages showed where to look.

| Original typed stage | JIT ms | AUTO ms |
|---|---:|---:|
| Build the document | 136.53 | 251.03 |
| Render to text | 88.73 | 369.29 |

Instrumentation splits the original procedure and can change promotion timing. Stage medians need not sum to other runs' totals. The original AST is read before the Lambda timer. Reusing the entire built document across iterations would change the workload.

## Runtime work on the unchanged benchmark

### P11. Recognize self-tail calls in promoted code

[Satellite compilation](../../lambda/runtime/mir/mir_driver.cpp#L350) copies each definition header while retaining the original body and parameters. [Tail lowering](../../lambda/runtime/mir/mir_lower.cpp#L7223) compares the direct call's original function pointer with the copy. A missed match emits an actual call each iteration, which also prevents the owned accumulator and private tail record from taking their loop paths.

Use [`mvp_function`](../../lambda/runtime/mir/mir_plan.cpp#L100) to resolve the target to the current planned function. Use the same identity in [the sibling-alias check](../../lambda/runtime/mir/mir_lower.cpp#L7197) so a second recursive edge cannot escape detection. Preserve all remaining eligibility checks, simultaneous argument updates, failure propagation, snapshots and precise roots (S9.1.2, D6.3.1, D7.3.3, D8.3.3).

### P12. Keep hot recursive callees together

[The queue](../../lambda/runtime/interp.cpp#L287) limits ordinary images to two definitions and loop continuations to three. [The cluster selector](../../lambda/runtime/mir/mir_driver.cpp#L223) can lower this limit with an environment variable. Setting it to eight on the stock binary cannot increase the queue's limit. The experiment raised the ceiling for ordinary images in a temporary build and then used the existing cap. External entries still cross the boxed wrapper (D8.3.3). Internal edges can pass native operands (D7.4.2).

| Six rotations on the original typed script | AUTO wall ms |
|---|---:|
| P10 | 646.91 |
| Experimental build capped at two | 642.09 |
| Two plus P11 | 631.93 |
| Eight | 481.49 |
| Eight plus P11 | 444.39 |
| Sixteen plus P11 | 442.86 |

At eight, P11 alone improved wall time another 7.7%. Separate caller profiles explain the interaction. Counts vary with asynchronous publication.

| Per process | P10 AUTO | Eight | Eight plus P11 | P10 eager |
|---|---:|---:|---:|---:|
| Generic `fn_call_borrowed_into` calls | 2,834,800 | 1,248,329 | 1,259,213 | 0 |
| `flat_length` frame entries | 4,056,459 | 2,058,230 | 1,735,321 | 1,785,088 |
| `map_alloc_for_type` calls | 2,708,124 | 2,688,443 | 2,214,752 | 2,257,156 |
| String bytes copied, decimal MB | 101.6 | 101.6 | 41.9 | 38.4 |
| In-place string appends | 0 | 0 | 263,538 | 278,784 |

The wider group pulls more of the renderer and width walk into the same image. P11 then turns eligible self calls into loop edges. Raising the cap again to sixteen saved only 1.5 ms here. Also including already queued or compiled peers at eight took **844 ms** in another sweep even with fewer generic calls. Keep the existing publication rules and avoid duplicating pending work (D8.3.4). Lowering both promotion thresholds to one took 663 ms against a 624 ms control.

**Do not raise the global cap unconditionally.** Five fresh processes per shorter loop count showed the following tradeoff on the same document.

| Formatting rounds | P10 AUTO wall ms | Eight plus P11 ms | P10 eager ms |
|---:|---:|---:|---:|
| 1 | 28.43 | 27.10 | 101.60 |
| 8 | 115.06 | 129.90 | 109.07 |
| 32 | 165.54 | 167.64 | 133.54 |

A six-round cross-check confirmed a second cost. DeltaBlue regressed in all six pairs at eight, including the trial without P11 (316.48 ms). A global increase would carry a significant regression into another benchmark.

| AUTO wall ms | P10 | P11 at two | P11 at four | P11 at eight |
|---|---:|---:|---:|---:|
| Typed Prettier | 637.13 | 617.10 | 502.81 | 439.39 |
| Typed DeltaBlue | 224.82 | 225.17 | 239.27 | 323.23 |

**Ship P11 independently once verified. Gate P12 on the DeltaBlue and short-run results.** Keep hit counters as the only promotion trigger. At selection time, test prioritizing direct callees that lead back to the hot definition or pass large argument lists, then stop at a measured code-size budget. Measure emitted code, duplicate compilation work and publication latency as well as calls avoided. The proposed selection policy is untested (D8.3.2–D8.3.4).

## Where eager JIT still spends time

Eight rotating rounds on P10. These are temporary Lambda Script changes. All retain typed `Doc[]` and rebuild the document every iteration. Each of the first five variants beat the original in eight of eight in-script comparisons.

| Change | JIT workload ms | Change | JIT wall ms |
|---|---:|---:|---:|
| Original | 236.96 | — | 341.15 |
| P13 build separated children in one pass | 194.62 | −17.9% | 295.74 |
| P14 render into a single string | 195.92 | −17.3% | 299.64 |
| P15 compute widths while constructing documents | 208.84 | −11.9% | 294.62 |
| P13 + P14 | 150.70 | −36.4% | 248.48 |
| P13 + P14 + P15 | 122.43 | −48.3% | 205.41 |
| Reuse the existing typed empty array alone | 229.15 | −3.3% | 332.20 |
| Hoist literal text documents alone | 235.33 | −0.7% | 360.14 |

### P13. Build child arrays once

[Printing children](../../test/benchmark/text/prettier_ast2.ls#L174) appends a singleton array on every step. [Joining them](../../test/benchmark/text/prettier_ast2.ls#L60) walks those results and builds another array. The [C port](../../test/benchmark/text/c2mir/prettier_ast.c#L572) fills one child list. A single Lambda comprehension visits each node once, emits the first document alone, then emits a separator and document for each remaining node. The producer and finalizer still check the typed elements. Calls to `fn_join_fresh_array_item` fell from 257,024 to 5,376. Two separate comprehensions also helped, 203.44 vs 239.76 ms in a separate sweep.

**Small runtime change first.** [`array_literal`](../../lambda/runtime/mir/mir_lower.cpp#L6220) takes an early plain-array exit for an empty literal if [`mvp_array_element`](../../lambda/runtime/mir/mir_plan.cpp#L275) finds no primitive lane. This bypasses P7's pointer-array certification. Reusing the script's already admitted empty array removed 100,864 of 101,121 lazy checks. Test a fresh certified empty owner for eligible uncounted string and record arrays before the plain exit. Retain normal admission for unknown, counted, nullable, refined or binder-dependent cases. Reusing a constant in a probe also removes allocations, so the full 3.3% is not a prediction for certification alone.

**Larger runtime change.** Recognize a private tail accumulator that appends one or two values and never exposes previous versions. Reserve capacity when the cardinality is proven, or grow an exclusive buffer. Preserve old versions on aliases, list expansion, capture semantics, left-to-right failures and admission at each crossing (S2.5.6, S7.7.3, S9.1.2, S9.3.1, S11.4.10, D4.2.6). Combining two distinct passes needs a stronger proof of order and error behavior. Keep that as a formatter change until such a proof exists.

### P14. Write the output once

[The renderer](../../test/benchmark/text/prettier_ast2.ls#L109) returns a record containing text and the next column. Its parent appends the child's text to another accumulator. The experiment uses a private procedural renderer with a borrowed output string, scalar column and indent, a Boolean flat flag and an integer result. The root owns the buffer. No partial output is returned on failure. It keeps the original width and line-break decisions. In the separate profile, `map_alloc_for_type` calls fell from 2,257,156 to 910,852 and string bytes copied from 38.43 MB to 4.86 MB. Merely splitting the context into scalars saved 5.2%. Collecting chunks and joining once saved 7.2% in an earlier sweep.

For the runtime, first remove private result records that are immediately projected. A later optimization could forward a caller-owned string destination through a proven chain of sole-use append consumers. Retain boxed public entries, precise roots and the ordinary path for escaping intermediate strings, snapshots, multiple consumers and fallible operations without a safe rollback point (S9.1.2, S9.1.3v4, S12.1.1v5, D5.4.6, D6.3.1, D7.3.1). The procedural rewrite measures the combined opportunity. It changes the internal API.

### P15. Compute flat width from child widths

P9 shares the repeated query within a group test. [Nested groups](../../test/benchmark/text/prettier_ast2.ls#L85) still walk shared subtrees. Store the capped width on the immutable document during construction. A text leaf uses its string length. A concatenation adds child widths up to the original cap. Indent and group forward the child width. An if-break uses the flat branch. Ordinary, soft and hard lines contribute one, zero and the cap respectively.

Keep `text_doc(any)` and pass the converted value into a helper with a `string` parameter. An earlier probe using a local of uncertain type introduced 483,328 extra lazy checks and regressed from 237.60 to 394.01 ms. The typed helper removed those extra checks. The three combined changes reduced calls to `fn_len_s` from 1,316,864 to 483,328 and eliminated the recursive width walk. P15 is a formatter optimization. A compiler would also have to prove that eager evaluation cannot surface errors from an unselected branch (S7.7.2v2, S12.1.1v5).

## Reproduction and limits

- Main checkout `c3d9e3719` plus P1–P10, release SHA-256 `99b650b8f62c014f0c9a2cd3f4022a791c1149cb4d48e796e4fa0ec9013b134f`. Fresh processes used normal logging, captured output, and default tier selectors unset or `LAMBDA_EXEC_BACKEND=jit`. Counts came from separate execution and COW profiles. The C reference used the repository's C2MIR timer and checksum.
- The two temporary engine binaries used local copies of `interp.cpp` and, for P11, `mir_lower.cpp`, the project's optimized release compile and link commands and existing release archives. The two-definition comparison also caps continuations at two via the existing diagnostic knob. Eight and sixteen leave continuations at three. No changes to the installed binary, runtime sources, benchmark corpus or archived v56 results.
- A separate one-round check compared the entire output at widths 1, 20, 40, 59, 60, 61, 79, 80, 81, 120 and 1000 with eager P10. The revised script on P10 JIT and both scripts on the experimental AUTO build with synchronous promotion matched at all eleven widths. Six selected recursion, borrow and typed fixtures on the experimental build passed under three GC settings each. This leaves the full baseline, broader performance comparisons and asynchronous promotion stress for implementation.
- Local evidence lives under `temp/pretty10/`. The principal measurements are `base.json`, `tiers.json`, `identity.json`, `rounds.json`, `combined.json`, `final.json` and `verify.log`. The experimental formatter is `typedwidth-fused-append.ls`. These temporary files are outside the benchmark suite.
