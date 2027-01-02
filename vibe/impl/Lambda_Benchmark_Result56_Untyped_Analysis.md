# Result56 follow-up on untyped Lambda performance

2027-01-02 · Darwin arm64 · release baseline `ac07cea83` · P16–P20

P16–P20 change the interpreter, shared AST analysis, MIR lowering and
runtime helpers. The benchmark sources, expected output and saved v56
snapshot are unchanged. The original analysis and source experiments
below use the **pre-P16** release.

## Release verification

Each target uses ten alternating pairs against the same pre-P16 binary.
The times are separate process medians in ms. The percentage is the median
of the ten paired changes, followed by its 95% bootstrap interval in
percentage points (5,000 resamples, seed 123). Negative means faster.
Profiles were captured separately. The runner checked the full expected
output after stripping timing lines.

| Untyped workload | JIT body before → after | Paired change [95% interval] | AUTO wall before → after | Paired change [95% interval] |
|---|---:|---:|---:|---:|
| Diviter | 216.22 → 215.79 | −0.3% [−3.9, +0.1] | 3,493.57 → 8.83 | −99.7% [−99.8, −99.7] |
| Text Search | 4,258.32 → 1,617.80 | −62.0% [−62.1, −60.9] | 4,541.13 → 2,069.28 | −54.4% [−55.7, −54.0] |
| Triangl | 594.64 → 437.14 | −26.9% [−28.7, −25.6] | 805.34 → 698.32 | −13.0% [−14.2, −11.0] |
| Havlak | 5,148.12 → 2,303.22 | −55.5% [−55.9, −54.5] | 8,431.26 → 5,678.06 | −33.0% [−35.6, −31.4] |
| Three-Way Merge | 2,134.44 → 2,098.91 | −0.7% [−3.4, +1.9] | 3,795.52 → 2,089.90 | −45.3% [−45.6, −42.8] |
| Log Pipeline | 4,067.12 → 2,879.71 | −29.0% [−31.4, −27.1] | 5,557.07 → 4,740.56 | −14.4% [−15.9, −13.7] |

The ten-pair runs used candidate `bf7a74fc` for P16–P19 except Havlak
JIT, which was repeated on release `0188b75f` after a build
overlapped the first measurement. Log Pipeline also uses `0188b75f`.
This revision specialized private split reads, corrected duplicate
string allocation and excluded pipe injection during borrow setup.
Other compilation activity overlapped parts of the first Havlak AUTO
and Three-Way Merge JIT runs. Their intervals describe these runs alone.
The intervals for Diviter and Three-Way Merge JIT include zero.
Three more isolated Havlak AUTO pairs on `0188b75f` measured
8,288.78 → 5,376.11 ms (−35.1% paired). The typed Three-Way Merge
control also benefited from P19, with AUTO wall time of 3,383.29 →
1,499.81 ms (−55.3% paired, interval [−56.0, −52.9], ten wins).

### Counters and costs

| Profile | Before | Release `0188b75f` |
|---|---:|---:|
| Diviter AUTO entries into the two compiled arithmetic helpers | 1,980 | 0 |
| Text Search JIT packed builders in `main` | 0 | 9 |
| Triangl JIT `index_assign_cow` calls | 7,759,069 | 0 |
| Havlak JIT shared copy volume | 3,055.23 MB | 847.03 MB |
| Three-Way Merge AUTO `merge_words` calls through `fn_call_borrowed_into` | 30,522,270 | 0 |
| Three-Way Merge instructions across AUTO images | 13,277 | 13,647 |
| Three-Way Merge maximum observed publication latency | 42.35 ms | 39.45 ms |
| Log Pipeline JIT ordinary splits / private span splits | 2,160,000 / 0 | 0 / 2,160,000 |
| Log Pipeline JIT collections / mark time | 57 / 12.31 ms | 43 / 8.99 ms |

These are individual instrumented processes. Promotion timing varies.
P19 added 2.8% to the measured instruction count. The publication times
do not establish a reliable latency change. Havlak's numeric and other
arrays account for all the copy savings, with map traffic unchanged at
114.36 MB. Triangl already had zero shared copies.

The first Log Pipeline version reduced token materialization but regressed
AUTO by 8.4%. Its string tag macro evaluated the allocating argument twice.
The final version allocates each escaping string once, checks the private
table's index directly and can search an indexed field without first
copying it.

Based on the actual 12,000 generated rows and 180 passes, the parser
needs 5.04 million whole-field strings instead of 19.44 million. That
reduces their payload from 254.52 to 54.83 MB. Including the eight-byte
`String` header and terminator gives **429.48 → 100.19 MB** of estimated
allocation requests for these fields. This calculation excludes GC
metadata, offset tables and the 28.8 million slices passed to `set_field`.
It measures only one part of total memory use.

### Controls and validation

On both `0188b75f` and the final release `2b6d12a5`, all **288**
timing-stripped checks passed across 72 workloads in typed and untyped
JIT and AUTO. These were output sweeps.
The paired runs above provide stronger timing evidence.

The following figures give median paired changes against `ac07cea83`.
The untyped Prettier AST entries, untyped Hashmap AUTO and typed Hashmap
JIT use 20 pairs each. The others use ten. Small changes warrant further
testing across builds.

| Control | Untyped JIT body | Untyped AUTO wall | Typed JIT body | Typed AUTO wall |
|---|---:|---:|---:|---:|
| Prettier AST | +1.8% | +1.1% | +1.2% | +0.7% |
| Richards | +0.2% | +0.7% | +0.1% | +1.9% |
| jq BF | −0.7% | 0.0% | −0.4% | +0.5% |
| Hashmap | +0.3% | +0.4% | +2.3% | +0.2% |
| Fib | — | +1.1% | — | +1.4% |
| Matrix Statistics | — | 0.0% | — | −0.1% |

Untyped Prettier AST moved from 466.95 to 475.16 ms JIT
(interval [+1.2, +2.5]) and 766.18 to 775.07 ms AUTO
([+0.4, +2.3]). All 42,055 lines of its profiled JIT MIR agree after
normalizing process addresses. Its JIT call counts and copy counters
also match, and both AUTO profiles generated 45,584 instructions.
Typed Hashmap JIT increased from 11.42 to 11.62 ms ([+0.8, +3.3]),
with no clear wall-time change. Its 10,109 profiled MIR lines also match
after normalizing addresses.

After the P17 precedence correction, three more Text Search pairs on
release `2b6d12a5` gave **4,228.53 → 1,688.08 ms** JIT (−60.1%) and
**4,526.44 → 2,006.14 ms** AUTO wall (−55.7%). Every pair improved.
Five-pair checks of individual adverse sweep observations in Sum, SumFP,
CD, Triangl, Spelling, Hyphen, Log Pipeline, Raytrace3D, GCbench and
Fast Diff all had intervals spanning zero.

Ten fresh pairs on `2b6d12a5` still showed a small **untyped Prettier
AST JIT regression**, 467.60 → 477.01 ms (+2.4% paired, interval
[+0.7, +12.1]). Its AUTO wall change (+0.9%, [−0.7, +2.5]) and the
typed Hashmap JIT change (−1.5%, [−2.9, +3.3]) were inconclusive.
See the [issue ledger](../Lambda_Issue_Ledger.md) for follow-up.

## Implementation

- **P16** · [Integer loops](../../lambda/runtime/interp.cpp). Require one
  subtraction and an independent optional counter. Check finite operands,
  stable slots, the positive step and the final range using widened arithmetic.
  Keep sequential evaluation for repeated writes and dependent reads.
  Untyped slots qualify only for this closed form (S4.1.1–S4.1.2,
  S4.4.2, D4.3.1–D4.3.2, D8.3.2).
- **P17** · [Array construction](../../lambda/runtime/array_builder.hpp)
  shares a use audit between T0 and MIR. Fresh open integer builders can
  widen on a miss. MIR first retains any proven append contract. An
  `ord` projection predicts integer storage only for a variable subscript,
  so isolated missing constant reads stay open. A loop comparing indexed
  inputs can use a version guarded by the read-only parameters' actual
  packed layout. Literal
  Boolean stores use the same writable-lane check as other Boolean values.
  Bounds, errors and copy-on-write checks remain in effect. No receiving
  contract is added (D2.5.1–D2.5.3, D4.3.1–D4.3.3, S7.1.1v3,
  S7.1.3v3, S11.4.1v5).
- **P18** · [Nested updates](../../lambda/runtime/build_ast.cpp). Allow
  a propagating test in the read-only prefix of a handle chain. Keep the
  original initialization and store order. A later propagation, changing
  key or observable alias still requires snapshot semantics. Each level
  reuses the existing ownership checks in T0 and MIR (S9.1.2, S9.1.3v4,
  D5.4.4, D6.3.1).
- **P19** · [AUTO compilation](../../lambda/runtime/mir/mir_driver.cpp).
  A caller may compile a private copy of a queued or published read-only
  leaf of at most 32 indexed body nodes. A full loop or two-member entry
  cluster may add one such leaf if the last peer calls it at least twice.
  Public promotion cells and explicit cluster caps are preserved
  (D7.4.2, D8.3.2–D8.3.4).
- **P20** · [Local split tokens](../../lambda/runtime/mir/mir_lower.cpp).
  MIR first proves that the split table stays local. For one-byte literal
  delimiters and ASCII sources shorter than 2²⁶ bytes, store two offsets per
  field and keep the original string rooted. Supported token uses include
  length, first match, slice, equality with a literal and integer conversion.
  Unicode takes the ordinary path. Escaping slices such as the key and
  value passed to `set_field` still become strings (S5.1.1v2, S7.1.2v2,
  S17.1.1, S17.4.1, D4.3.2, D6.3.1).

The four new [procedural fixtures](../../test/lambda/proc/) cover integer
dependencies, widening, failed stores, saved snapshots, early failure,
Unicode, empty and missing fields, source reassignment and conversion errors.
They passed in T0, AUTO and eager JIT, both normally and with forced GC,
freed-memory poisoning and synchronous promotion at threshold one.

The aggregate Lambda baseline reported 5,348 passes, 18 failures and
three skips. Seventeen failures passed outside the sandbox in focused
server, media playback, sync and WebSocket reruns. The remaining failure,
[`tune31_append_builder_return`](../../test/mir/lambda/tune31_append_builder_return.mir-check),
caught an early prediction taking precedence over an exact proof. After
correcting planner precedence and eligibility, all 601 MIR emission tests
passed with the original expectations. The aggregate gate was not repeated.

## What changed since v56 before P16

The [saved v56 results](../../test/benchmark/benchmark_results_v56.json)
predate [P1–P5](Lambda_Benchmark_Result56_Typed_Analysis.md),
[P6–P10](Lambda_Benchmark_Result56_Prettier_Jq.md) and
[P11–P15 and the warm-up fix](Lambda_Benchmark_Result56_Prettier_P10.md).
I reran all 72 entries on the current release. This is a diagnostic comparison.
The official v56 snapshot and benchmark programs are unchanged.

Each ratio is the geometric mean of **untyped time divided by reference
time** across comparable positive medians. Below 1 means untyped was faster.
The timed body excludes most startup work in eager JIT. AUTO wall time
includes process startup, interpretation, promotion and compilation under
D8.3.1v3–D8.3.4. C2MIR wall time includes compiling the C port.

| Measurement | v56 ratio (pairs) | Current ratio (pairs) | Untyped faster / tied / slower now |
|---|---:|---:|---:|
| JIT body vs typed | 1.587× (68) | 1.624× (71) | 16 / 1 / 54 |
| JIT body vs C2MIR | 2.655× (69) | 2.432× (71) | 22 / 0 / 49 |
| AUTO wall vs typed | 1.369× (69) | 1.383× (72) | 13 / 0 / 59 |
| AUTO wall vs C2MIR | 0.990× (69) | 0.919× (71) | 42 / 0 / 29 |

- On the same 69 untyped rows with usable v56 results excluding `sumfp`,
  current time / v56 time was 0.845× for JIT and 0.839× for AUTO.
  Hashmap fell from 4,784.77 to 39.66 ms JIT and Richards from 462.64 to
  210.38 ms. These historical runs used different schedules. Treat small
  differences as inconclusive.
- On the same 68 typed comparisons, the JIT ratio rose from 1.587× to
  1.619×. On that set, untyped time fell 15.7% and typed time fell
  17.4%. Today 23 of 71 untyped bodies take at least twice as long
  as typed. The median ratio is 1.37×.
- Removing the near-zero `sumfp` timer raises the JIT ratio against C2MIR
  to 2.613×. Separately, removing just the four jq rows raises it to
  2.812×. Their [C reference runs a jq VM](../../test/benchmark/text/c2mir/jq_core.h).
  Removing Diviter alone reduces the AUTO ratio against typed to 1.277×.
- “Untyped” denotes the suite's primary Lambda script. Some contain
  annotations. Typed variants and C ports can change data structures or
  algorithms. Use the source experiments below to isolate specific costs.

## Where the time goes

Current medians in milliseconds. The final column uses the untyped program
in both runs to separate tier costs from differences between programs.

| Workload | JIT untyped | JIT typed | C2MIR body | AUTO untyped | AUTO typed | Untyped AUTO wall − JIT wall |
|---|---:|---:|---:|---:|---:|---:|
| Havlak | 4,433 | 396 | 57 | 7,455 | 2,723 | +2,782 |
| Log Pipeline | 3,605 | 502 | 511 | 4,461 | 1,116 | +755 |
| Text Search | 3,986 | 1,353 | 436 | 4,258 | 1,547 | +211 |
| Diviter | 193 | 192 | 226 | 3,182 | 7.72 | +2,980 |
| Three-Way Merge | 1,881 | 1,353 | 2,325 | 3,559 | 3,179 | +1,638 |
| Triangl | 539 | 271 | 49 | 750 | 554 | +173 |
| Prettier AST | 431 | 220 | 33 | 686 | 441 | +144 |

Havlak, Log Pipeline and Text Search account for **84.7% of the 11.54 s**
of positive JIT differences against typed and **84.9% of the 12.98 s**
against C2MIR. Add Diviter and those four account for **86.9% of the
16.06 s** of positive AUTO differences against typed. These sums count one
median per row and ignore wins. They rank opportunity by elapsed time.
They are sensitive to benchmark iteration counts and do not predict a
user workload's speedup.

## Original proposals and experiments

The experiments used temporary script copies with the original expected
output. Paired figures compare the medians of three alternating pairs on
one binary. Single-run diagnostics are marked separately. These figures
show the effect of source changes. The implementation results above
use the unchanged suite.

### P16. Correct the integer loop shortcut and guard untyped inputs

[Diviter](../../test/benchmark/larceny/diviter.ls#L7) is essentially tied
with typed in eager JIT. AUTO takes 412× as long. In a separate AUTO profile
both untyped helpers entered promoted code 990 times each, with generic
value checks in their loops. Lowering the promotion threshold alone would
leave those checks. The interpreter's
[integer loop entry](../../lambda/runtime/interp.cpp#L5621) requires
declared integer shapes, which lets the typed version use a quotient and
remainder calculation in place of repeated subtraction.

| Same loop, temporary declarations | Original AUTO wall ms | Probe ms | Change |
|---|---:|---:|---:|
| Only integer parameters | 3,238 | 288 | −91.1% |
| Integer parameters and local counters | 3,279 | 7.56 | −99.8% |

1. **Fix the existing wrong answers first.** See the
   [reproducer](#integer-loop-reproducer). Require exactly one subtraction
   from the tested variable, an invariant positive divisor and at most
   one independent accumulator updated once by a constant. Compare actual
   bindings and slots. Exclude effects, captures, views and aliases.
2. Separate the structural proof from declared types. For this proven
   form only, inspect the boxed inputs once at loop entry. Require finite
   integers and compute trip count and final values in widened arithmetic.
   Prove the whole progression stays in range. Commit the slots together
   only after all checks pass. Otherwise execute ordinary code with the
   original slots. Preserve loop accounting and interrupt handling.
3. Compare T0, AUTO and eager JIT over changed bounds, duplicate writes,
   zero trips, both update orders, aliases, mixed types, nonfinite integers
   and range edges. Use bounded cases for nonpositive steps. Keep the
   closure and arithmetic rules of S4.1.1, S4.1.2 and S4.4.2, with
   D4.3.1–D4.3.2 and D8.3.2 governing specialization and promotion.

### P17. Retain primitive array information through construction and reads

[Text Search](../../test/benchmark/text/text_search.ls#L24) pushes
`ord(text[index])` into an empty array. Three searches reuse the corpus
12,288 times each. The untyped JIT already avoids calls to `fn_index` in
the scans. The remaining opportunity is to avoid repeated checks in the
generated loops. The [append analysis](../../lambda/runtime/mir/mir_plan.cpp#L2873)
needs an exact element domain, and the
[scan lowering](../../lambda/runtime/mir/mir_lower.cpp#L9911) needs a native
counter and array layout facts.

- Giving `to_codes` an `int[]^` return and the search functions matching
  array parameters, plus integer starts, cut JIT **4,045 → 1,433 ms
  (−64.6%)** and AUTO **4,372 → 1,648 ms (−62.3%)**. Loop bodies stayed
  unchanged. A separate stage timing put the naive scan at 1,841 → 425 ms,
  KMP at 1,426 → 534 ms and Boyer–Moore at 801 → 471 ms.
- **Avoid consumer-only conversion.** In single runs, typing just the array
  parameters took 40,745 ms. With typed starts it took 45,597 ms. Admitting
  the corpus once before those calls brought it to 1,519 ms. This is
  consistent with repeated [array validation and packing](../../lambda/runtime/lambda-eval.cpp#L16513).
  Count admitted elements and packed bytes to verify that attribution.
- [Triangl](../../test/benchmark/larceny/triangl.ls#L27) gives a second
  test. Its 7,759,069 generic array updates were unique, with zero copies.
  Giving just the stack an `int[]` binding with error propagation cut JIT
  545 → 339 ms (−37.9%). Doing the same for the `bool[]` board cut
  558 → 395 ms (−29.3%). The stack probe still called the generic write
  helper 7.76 million times. Measure read and index improvements separately
  from stores. The stack change also cut AUTO 783 → 583 ms (−25.5%).
  The two array probes have overlapping effects.

Extend the existing [private array analysis](../../lambda/runtime/mir/mir_plan.cpp#L4046)
to prove successful primitive appends and `fill` results. Carry the
producer's representation to known read-only call sites and check the
physical layout, rank and bounds before native access. Keep error outcomes
boxed until discharged. Invalidate facts on unknown mutation, escape or
representation change. A speculative builder must preserve its existing
prefix and accept the original mixed values on a miss. Never add a source
contract or persist an inferred certificate on a shared value
(D2.5.1–D2.5.3, D4.3.1–D4.3.3, S11.4.1v5, S7.7.2v2).
Start with naive and reverse scans, then prove KMP's table accesses
independently. Test Unicode, empty arrays, heterogeneous pushes, invalid
reads and failed stores under S7.1.1v3, S7.1.3v3 and S17.4.1.

### P18. Borrow proven nested update paths in both tiers

[Havlak's two setters](../../test/benchmark/awfy/havlak.ls#L55) read three
levels into local variables, lazily allocate missing nodes, change one
leaf and write the parents back in reverse order. They account for
11.80 million of 12.14 million `index_assign_cow` calls. The
[typed version](../../test/benchmark/awfy/havlak2.ls#L14) uses flat vectors
and IDs. Its full 11.2× advantage includes that redesign.

A temporary version kept the sparse 16 × 16 × 32 layout and used direct
path stores in just those setters, propagating allocation errors. JIT
fell **4,731 → 2,030 ms (−57.1%)**, AUTO **7,630 → 5,468 ms (−28.3%)**.
Separate copy-on-write profiles show where the savings came from.

| Shared copies, decimal MB | Original | Direct paths | Typed program |
|---|---:|---:|---:|
| Numeric arrays | 540.9 | 114.0 | 8.8 |
| Other arrays | 2,400.0 | 618.7 | 6.5 |
| Maps | 114.4 | 114.4 | 12.7 |
| Total | 3,055.2 | 847.0 | 28.1 |

Extend [read-modify-write analysis](../../lambda/runtime/build_ast.cpp#L14228)
to chains of local handles. Begin with the existing-child case. Require
stable keys, no observable aliases or intervening reads of the parent,
and one matching store-back on every path after mutation. Check uniqueness
along the entire path at runtime. On a missing child, sharing or failed
proof, keep the original snapshot operations. Only handle lazy creation
after proving no partial parent update can escape on an error or early
return. The source probe's early stores are unsafe as a general rewrite.

Share the static decision between tiers and reuse the
[existing binding mechanism](../../lambda/runtime/mir/mir_lower.cpp#L1282).
Root every live owner and reload interior pointers after allocation.
Test saved snapshots, shared siblings, changing keys, failures and forced
GC (S9.1.2, S9.1.3v4, S9.3.1, D5.4.3–D5.4.6, D6.3.1). Track copied
bytes by kind as well as time. A one-run flat 8,192-element replacement
took 6,088 ms, so blanket flattening lacks support.

### P19. Keep small read-only helpers inside hot AUTO callers

[Three-Way Merge](../../test/benchmark/text/three_way_merge.ls#L35)
beat the C port in JIT but lost 1.64 s going from JIT process time to
AUTO. In the AUTO profile, `merge_words` called the
[resident function adapter](../../lambda/runtime/mir/mir_lower.cpp#L5086)
30.48 million times. The boxed `word_at` entry ran exactly that many
times even though the helper appeared in three compiled images.

- Inlining that one bounds check and read at the three call sites cut
  AUTO **3,616 → 1,865 ms (−48.4%)**. A single JIT screening run was
  1,851 ms, close to the original 1,881 ms. This isolates the main
  opportunity in AUTO.
- Giving just `words` a `string[]` parameter cut JIT 1,942 → 1,561 ms
  (−19.6%). The 27.29 million `fn_index` calls in the helper disappeared,
  but the boxed calls remained. AUTO **regressed** 3,578 → 3,752 ms
  (+4.8%) in all three pairs.

Instrument why each hot edge leaves its compiled image. The
[cluster selector](../../lambda/runtime/mir/mir_driver.cpp#L204) currently
treats already queued or compiled peers differently for loop and function
images. Try a private copy of a tiny statically resolved read-only leaf
under the existing size budget, or direct-call an eligible peer within
the same image. Preserve evaluation order, boxed public entry, contract
checks, roots and safe publication. Exclude recursive, capturing,
suspending and mutable-argument functions in the first experiment
(D7.4.2, D8.3.2–D8.3.4). Track adapter calls, generated instructions,
publication latency and short Prettier runs. P12 already found a cost to
enlarging clusters indiscriminately.

### P20. Avoid temporary strings in local token processing

[Log Pipeline](../../test/benchmark/text/log_pipeline.ls#L79) splits a
line, indexes tokens, slices keys and values and builds a record.
The [typed scanner](../../test/benchmark/text/log_pipeline2.ls#L80)
uses spans and scalar totals. Its 502 ms time includes a different parsing
strategy. The untyped profile recorded 2.16 million splits, 21.60 million
indexed reads in the parser, 16.56 million separator searches, 28.79 million
slice calls and 14.40 million boxed `set_field` calls. Array and map
shared-copy counts were zero.

Giving the line, token, key and value string types cut JIT **3,642 →
3,291 ms (−9.6%)** and AUTO **4,655 → 4,346 ms (−6.6%)**. In single
runs, adding a record contract took 4,194 ms. Pairing the original log
generator with the typed scanner took 564 ms. Removing its explicit
scalar and array types took 6,493 ms. Both representation and algorithm
matter. The scanner assumes the benchmark's input format.

First preserve successful string and integer facts through `split`, indexing
and [separator search](../../lambda/runtime/lambda-eval.cpp#L9752).
Then keep a rooted source string and offset pairs for nonescaping local
tokens. Start with a single ASCII delimiter and proven ASCII input. Compare
keys and parse valid decimal spans directly. Materialize any string that
escapes, is retained by a record or crosses an unknown call. Preserve
empty fields, the first separator, missing fields, Unicode code-point
indices, clamped slices and the original conversion errors. Fall back to
the existing operations wherever equivalence is unproven (S7.1.1v3,
S7.1.2v2, S17.4.1, D4.3.2, D6.3.1). Measure splits, slices, allocated
bytes and GC time before considering scalar replacement of records.

## Broader coverage and acceptance criteria

For the suite geometric mean, also study repeated map reads and writes.
Untyped Richards made 3.51 million `map_shape_field_to_item` and 1.52
million `cow_path_set_keys` calls, yet copied just 2.4 kB of maps.
Prettier AST made 11.02 million `fn_member_by_id` calls. jq BF made 1.18
million `map_set_cow_resolved` calls. Test reuse of a checked layout and
field offset within a stable binding, invalidated by replacement, sharing
or shape change. Preserve missing-key semantics, ownership and precise
roots (S7.1.1v3, S9.1.2, D4.3.2, D5.4.4, D6.3.1). Confirm with counters
before generalizing. High call counts alone cannot assign elapsed time.

For each proposal, run the unchanged target scripts in at least ten
alternating release pairs against the same baseline. Report paired time
changes and intervals, JIT body and AUTO wall separately, plus the target
counter. Require exact expected output and tier agreement on the new
edge cases. Rerun noisy or adverse changes before attributing them.
Include typed and untyped controls, small startup workloads, Prettier,
Richards, jq BF and Hashmap. Recheck the 72 rows and Lambda baseline at
the milestone. Keep each speedup conditional on its own evidence.

## Integer loop reproducer

Recorded in the [Lambda issue ledger](../Lambda_Issue_Ledger.md).
The original [shortcut](../../lambda/runtime/interp.cpp#L5448) overwrote
`subtract_index` when it saw a second subtraction. Its accumulator test
also accepted an update to the divisor when that divisor was a variable.
These break the assumptions behind division by a single invariant step (S4.1.1, S4.1.2, S4.4.2, D4.3.1).

```lambda
fn twice(x: int, y: int) int {
    var a: int = x
    while (a >= y) {
        a = a - y
        a = a - y
    }
    return a
}
fn change(x: int, y: int) int {
    var a: int = x
    var b: int = y
    while (a >= b) {
        a = a - b
        b = b + 1
    }
    return a
}
pn main() {
    print([twice(10, 3), change(10, 3)]); print("\n")
}
```

Run with `LAMBDA_EXEC_BACKEND=interp`, `jit` and `auto` using
`./lambda.exe run <script> --no-log`. The first loop subtracts six per
iteration. The second subtracts three and then four. Eager JIT returns the
expected `[-2, 3]`. T0 with zero fallbacks and default AUTO both returned
`[1, 1]` before P16. All three tiers now agree, including on a third
[test](../../test/lambda/proc/guarded_integer_loops.ls) that reads the
new value of a counter in the same iteration.

## Measurement notes

- Lambda release SHA-256
  `fe386460fb3a95886367a6ddd7e64becaf3c9cbb22bcdb391c042e0c9d1ca8ad`.
  The P16–P19 candidate was
  `bf7a74fc2686abfa861a77fddcada85e8fc1f8252fd34cceb935c582db4d2c42`,
  the corrected P20 build was
  `0188b75f4806d6862cfb19fb11fc6a1c6073d15be3a117f28f4eda04e4171c74`
  and the final release after the P17 precedence fix was
  `2b6d12a5ecb6f22a2e6cf09744de70f259c30af8a6498144b4fef712d0224b42`.
- The pre-P16 survey
  used the [benchmark registry](../../test/benchmark/run_benchmarks.py),
  [paired runner](../../test/benchmark/run_paired_benchmarks.py) and
  [C port commands](../../test/benchmark/run_c2mir_benchmarks.py).
  Three fresh processes per cell, reversing lane order in round two,
  normal logging, captured output, 180 s timeout. The five lanes were
  untyped JIT, typed JIT, untyped AUTO, typed AUTO and C2MIR.
  Profiling, MIR inspection and stage timing were separate.
- Checked output with timing removed. There were 1,077 retained samples
  including rechecks. Spelling has no C port. C Havlak and CD print a
  final integer omitted from their runner's expected string. All three
  rechecks of each matched the full Lambda golden. Both JIT `sumfp`
  timers were rechecked after zeros. Typed still reported zero, so its
  body is omitted from ratios. Wins and ties use unrounded medians,
  with no noise threshold. Three pairs are exploratory evidence.

## All pre-P16 medians

Times in ms. U and T identify untyped and typed Lambda. C identifies
the C2MIR port. A dash marks an unavailable or zero measurement.

| Benchmark | JIT U | JIT T | C body | AUTO U wall | AUTO T wall | C wall |
|---|---:|---:|---:|---:|---:|---:|
| r7rs/fib | 0.501 | 0.493 | 1.01 | 10.81 | 10.24 | 46.61 |
| r7rs/fibfp | 0.469 | 0.477 | 0.909 | 12.31 | 11.01 | 45.08 |
| r7rs/tak | 0.061 | 0.062 | 0.104 | 9.58 | 8.39 | 38.05 |
| r7rs/cpstak | 0.122 | 0.126 | 0.199 | 10.26 | 8.65 | 37.55 |
| r7rs/sum | 0.084 | 0.083 | 0.230 | 7.58 | 7.60 | 36.64 |
| r7rs/sumfp | 0.001 | — | 0.062 | 7.03 | 6.98 | 40.23 |
| r7rs/nqueens | 0.820 | 0.596 | 0.408 | 43.29 | 16.18 | 37.82 |
| r7rs/fft | 0.200 | 0.047 | 0.021 | 24.43 | 16.04 | 37.55 |
| r7rs/mbrot | 0.366 | 0.417 | 0.339 | 17.54 | 11.65 | 37.17 |
| r7rs/ack | 4.78 | 4.74 | 10.16 | 28.11 | 30.88 | 46.72 |
| awfy/sieve | 0.017 | 0.017 | 0.014 | 9.79 | 9.60 | 37.85 |
| awfy/permute | 0.134 | 0.067 | 0.022 | 16.79 | 10.69 | 37.47 |
| awfy/queens | 0.130 | 0.026 | 0.018 | 11.29 | 13.06 | 41.70 |
| awfy/towers | 0.256 | 0.138 | 0.027 | 15.59 | 15.41 | 41.85 |
| awfy/bounce | 0.054 | 0.034 | 0.022 | 11.32 | 9.52 | 37.32 |
| awfy/list | 0.167 | 0.076 | 0.021 | 11.37 | 9.38 | 41.61 |
| awfy/storage | 0.365 | 0.331 | 0.107 | 12.60 | 11.73 | 37.12 |
| awfy/mandelbrot | 18.94 | 18.95 | 18.20 | 29.02 | 29.74 | 57.29 |
| awfy/nbody | 2.10 | 1.31 | 1.26 | 120.45 | 52.00 | 40.51 |
| awfy/richards | 210.38 | 78.86 | 18.99 | 392.09 | 233.39 | 59.80 |
| awfy/json | 2.44 | 1.05 | 0.280 | 32.92 | 29.60 | 44.48 |
| awfy/deltablue | 31.79 | 14.64 | 0.976 | 266.97 | 217.14 | 46.06 |
| awfy/havlak | 4,433.14 | 395.95 | 57.06 | 7,455.22 | 2,723.02 | 105.05 |
| awfy/cd | 284.11 | 142.03 | 13.03 | 642.57 | 464.86 | 59.05 |
| beng/binarytrees | 2.83 | 1.87 | 4.70 | 18.88 | 15.79 | 43.40 |
| beng/fannkuch | 0.306 | 0.242 | 0.126 | 23.17 | 16.01 | 38.41 |
| beng/fasta | 0.440 | 0.321 | 0.216 | 12.56 | 13.07 | 40.03 |
| beng/knucleotide | 0.445 | 0.285 | 0.220 | 17.30 | 13.06 | 39.51 |
| beng/pidigits | 0.375 | 0.360 | 0.042 | 6.96 | 6.97 | 42.02 |
| beng/regexredux | 0.686 | 0.637 | 0.966 | 6.89 | 6.80 | 40.58 |
| beng/revcomp | 0.536 | 0.389 | 0.318 | 8.75 | 8.86 | 47.29 |
| beng/spectralnorm | 0.278 | 0.225 | 0.300 | 17.16 | 16.54 | 39.93 |
| kostya/brainfuck | 74.01 | 57.70 | 21.61 | 70.98 | 74.87 | 60.15 |
| kostya/matmul | 3.96 | 4.08 | 5.27 | 32.42 | 31.72 | 43.66 |
| kostya/primes | 1.76 | 0.833 | 1.39 | 55.49 | 52.68 | 39.44 |
| kostya/base64 | 6.25 | 5.95 | 0.471 | 40.69 | 29.16 | 39.11 |
| kostya/levenshtein | 3.35 | 1.06 | 0.671 | 21.93 | 15.58 | 39.37 |
| kostya/json_gen | 3.52 | 1.23 | 1.20 | 40.96 | 30.95 | 40.03 |
| kostya/collatz | 141.28 | 140.53 | 184.39 | 152.48 | 148.89 | 222.16 |
| larceny/triangl | 539.02 | 271.18 | 48.87 | 750.27 | 554.37 | 87.71 |
| larceny/array1 | 0.098 | 0.099 | 0.259 | 105.06 | 96.13 | 38.48 |
| larceny/deriv | 14.57 | 5.11 | 3.02 | 28.07 | 18.69 | 42.75 |
| larceny/diviter | 192.53 | 192.24 | 226.18 | 3,181.53 | 7.72 | 263.90 |
| larceny/divrec | 0.794 | 0.805 | 4.29 | 20.17 | 18.14 | 42.20 |
| larceny/gcbench | 93.87 | 58.69 | 108.10 | 129.66 | 84.09 | 148.00 |
| larceny/paraffins | 0.224 | 0.075 | 0.040 | 20.31 | 15.83 | 40.06 |
| larceny/pnpoly | 1.61 | 1.52 | 1.54 | 30.00 | 26.85 | 42.47 |
| larceny/puzzle | 3.77 | 3.81 | 1.07 | 32.81 | 25.90 | 40.07 |
| larceny/quicksort | 0.226 | 0.207 | 0.199 | 27.35 | 20.92 | 39.33 |
| larceny/ray | 0.103 | 0.107 | 0.131 | 38.24 | 24.56 | 39.67 |
| julia/parse_integers | 24.65 | 11.59 | 1.80 | 67.13 | 38.49 | 87.77 |
| julia/matrix_statistics | 20.81 | 12.94 | 7.66 | 155.97 | 142.77 | 94.38 |
| julia/iteration_pi_sum | 2.93 | 2.94 | 2.93 | 22.01 | 23.41 | 87.25 |
| julia/formatted_output | 69.84 | 24.74 | 6.92 | 140.13 | 63.54 | 93.04 |
| text/fast_diff | 34.60 | 39.32 | 10.37 | 112.63 | 61.91 | 49.58 |
| text/microdiff | 29.81 | 27.57 | 2.06 | 70.95 | 58.85 | 44.15 |
| text/spelling | 449.38 | 449.49 | — | 677.58 | 684.19 | — |
| text/hyphen | 38.12 | 7.14 | 1.27 | 81.69 | 47.63 | 71.05 |
| text/prettier_ast | 430.89 | 220.26 | 33.46 | 685.82 | 441.03 | 88.97 |
| text/text_search | 3,986.41 | 1,353.39 | 435.60 | 4,257.67 | 1,547.11 | 490.02 |
| text/three_way_merge | 1,880.89 | 1,352.88 | 2,324.57 | 3,559.38 | 3,178.67 | 2,366.96 |
| text/log_pipeline | 3,604.96 | 501.51 | 510.66 | 4,460.80 | 1,115.52 | 553.28 |
| text/jq_mix | 765.75 | 651.79 | 932.43 | 1,046.16 | 917.53 | 1,023.64 |
| text/jq_records | 232.58 | 235.51 | 896.17 | 317.68 | 333.45 | 980.09 |
| text/jq_bf | 121.11 | 36.91 | 1,835.84 | 170.04 | 77.10 | 1,919.78 |
| text/jq_tree | 924.07 | 901.07 | 6,145.82 | 1,049.37 | 1,002.94 | 6,235.04 |
| jetstream/cube3d | 13.73 | 3.21 | 0.382 | 94.79 | 124.54 | 43.26 |
| jetstream/navier_stokes | 82.14 | 65.75 | 29.12 | 407.53 | 374.63 | 71.18 |
| jetstream/splay | 188.62 | 190.04 | 26.73 | 299.56 | 298.03 | 69.93 |
| jetstream/hashmap | 39.66 | 10.80 | 2.49 | 126.99 | 91.46 | 41.76 |
| jetstream/crypto_sha1 | 19.71 | 21.27 | 2.29 | 120.12 | 162.18 | 42.27 |
| jetstream/raytrace3d | 24.10 | 5.32 | 1.75 | 143.58 | 84.78 | 47.28 |
