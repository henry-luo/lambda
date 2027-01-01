# Prettier and jq after Result56

2027-01-01 · Darwin arm64 · Release investigation after [P1–P5](Lambda_Benchmark_Result56_Typed_Analysis.md#implementation-follow-up)

**P6–P10 are implemented.** See the [implementation follow-up](#implementation-follow-up) for the release comparison. The original experiments and proposals below explain why these five changes were selected. The benchmark sources, inputs, expected outputs, logging configuration and v56 archive remain unchanged.

## Measurements

The first three columns are workload medians from [v56](../../test/benchmark/benchmark_results_v56.json). The next two are fresh release medians in milliseconds. The percent change compares the two fresh medians. Negative means faster with types.

| Workload | v56 untyped | v56 typed | v56 C2MIR | Now untyped | Now typed | Change | Typed wins |
|---|---:|---:|---:|---:|---:|---:|---:|
| Prettier AST | 547.77 | 362.42 | 36.86 | 509.73 | 350.47 | −31.2% | 6/6 |
| jq Mix | 2,006.25 | 1,857.05 | 958.30 | 1,924.09 | 1,772.30 | −7.9% | 5/6 |
| jq Tree | 1,037.90 | 1,050.22 | 6,189.69 | 883.01 | 953.62 | +8.0% | 1/6 |
| jq Records | 310.60 | 333.78 | 935.14 | 293.43 | 320.47 | +9.2% | 0/6 |
| jq BF | 121.72 | 38.84 | 1,774.18 | 116.70 | 36.80 | −68.5% | 6/6 |

Prettier and Mix were the two typed losses to C2MIR in v56, at 9.83× and 1.94× the reference time. The [C Prettier port](../../test/benchmark/text/c2mir/prettier_ast.c) uses C structs, resettable document storage and a mutable output buffer. The [C jq port](../../test/benchmark/text/c2mir/jq_core.h) interprets jq bytecode. Lambda runs direct translations of the queries. The jq ratios include this algorithm and representation difference. C2MIR was not rerun.

### Default execution

Four more alternating pairs used the same scripts with both tier environment variables unset. Process wall time includes startup, compilation, execution and output capture. The same two typed regressions remain under the default tier policy (D8.3.1v3, D8.3.2).

| Workload | Untyped ms | Typed ms | Change | Typed wins |
|---|---:|---:|---:|---:|
| Prettier AST | 873.17 | 705.05 | −19.3% | 4/4 |
| jq Mix | 2,366.81 | 2,247.10 | −5.1% | 4/4 |
| jq Tree | 1,046.32 | 1,171.26 | +11.9% | 1/4 |
| jq Records | 391.86 | 421.84 | +7.7% | 0/4 |
| jq BF | 172.24 | 77.72 | −54.9% | 4/4 |

### Method

- Main checkout `c3d9e3719` with the P1–P5 changes, release SHA-256 `937a133293ac5694caac39fef35b6f3f9c659cf060e7775953b42410187ddbcb`. The release and runtime diff matched the prior P1–P5 comparison.
- Ran `LAMBDA_EXEC_BACKEND=jit ./lambda.exe run test/benchmark/text/<name>.ls` and the corresponding `<name>2.ls` in alternating order, six fresh processes per variant. Used the in-script timing with stdout and stderr captured. Checked the complete timing-stripped stdout against the existing goldens, including the formatted Prettier text.
- Temporary copies used clock readings around each stage, summed over the original rounds. Five runs per instrumented script. Medians of stages need not sum to the median total. Allocation and GC can move time across adjacent stages.
- Each diagnostic comparison used its own interleaved original control, six runs per variant unless specified. Helper and copy counts came from separate caller and COW profiles. Counts locate work and do not measure its duration. Changing contracts or parsing behavior in a probe tests a hypothesis. Matching a fixture cannot establish general equivalence. The savings below overlap.

## 1. jq Mix — move ordinary error logging to the reporting boundary

Of 27 filters, the handled-error comprehension took **1,465 of 1,796 ms**. Grouping took 122 ms and sorting 61 ms. [jq_mix2.ls](../../test/benchmark/text/jq_mix2.ls#L180) deliberately raises and catches 65,536 errors in each of seven rounds, then reads each message back as an integer.

| Four alternating pairs per experiment | Default logging | Diagnostic `--no-log` |
|---|---:|---:|
| Original typed script | 1,864.99 ms | 713.32 ms |
| Instrumented script | 1,788.57 ms | 724.42 ms |
| Handled-error filter alone | 1,456.98 ms | 315.89 ms |
| Runtime error 318 lines per process | 458,752 | 0 |

The original script produced 19.66 MB of stderr with default logging. Disabling logging saved 61.7% overall in that comparison. In four additional logging-disabled JIT pairs the untyped and typed medians were 819 and 715 ms. The exact cost depends on the log sink. These measurements isolate logging overhead and do not predict a production speedup. Keep the runner and `log.conf` unchanged.

1. In [lambda-eval.cpp](../../lambda/runtime/lambda-eval.cpp#L194), `publish_runtime_diagnostic` logs each constructed error before the caller can handle it. Separate error *creation* from *reporting*. Retain the rich value, origin, cause, trace and context mirror. Make per-construction tracing opt-in. Report an unhandled completion once at its owning boundary. Audit CLI, embedding and interpreter/JIT exits first, including callers that currently rely on eager logging. Preserve required store diagnostics and system fault reporting (S7.4.1v2, S7.4.4, S7.6.1v9, S7.7.6v2, S7.11.4).
2. Reprofile with normal logging. [runtime_error_payload](../../lambda/runtime/lambda-eval.cpp#L476) and the diagnostic publication path both capture a raw trace. Explore a single capture at the original error site with safe ownership for the payload and mirror. [runner.cpp](../../lambda/runtime/runner.cpp#L1392) can free the previous mirror on replacement. Never alias two independently freed traces or reconstruct a stack after unwinding. Preserve precise roots (D6.3.3).
3. Require all 458,752 raises and recoveries to execute. Check nested handlers, rethrows, message, cause, source location and stacks, plus an uncaught error, boundary failure and fault. Compare stderr as well as stdout. Then reassess grouping and sorting.

## 2. Prettier and jq Records — construct typed arrays once

**Prettier spends 220 of 344 ms building documents and 124 ms rendering.** The JSON AST is read before the timer. Focus on the arrays of child documents that cross into [concat_docs and join_docs](../../test/benchmark/text/prettier_ast2.ls#L44). The typed profile recorded 352,513 `lambda_type_check_lazy` calls and 735,232 map admissions. Every recorded map admission matched the exact shape. There were no map reifications or deep clones.

| Temporary change | Control → probe, ms | Evidence |
|---|---:|---|
| Open only the `Doc.parts` field to `array` | 361.54 → 361.23 | Same 735,232 map admissions |
| Open that field and the `concat_docs` parameter only | 358.60 → 575.42 | 3,598,848 map admissions and 1,303,297 lazy checks |
| Open all `Doc[]` contracts, retaining the `Doc` record | 361.61 → 290.57 | Both counts fall to zero |
| Open jq Records `string[]` contracts | 323.15 → 297.34 | 85,020 lazy checks fall to zero |

The partial change **regressed by 60%**. It deferred proof to later typed consumers. Preserve the proof across construction, fields, calls and reads. The all-open probes also change representation, so their gains cannot all be assigned to one helper.

**Implementation.** Start in [MIR array_literal](../../lambda/runtime/mir/mir_lower.cpp#L6123). Nonprimitive literals commonly use `array_plain` plus `array_push`. Propagate the destination contract to fresh homogeneous literals and then comprehensions. For exact, already-admitted document shapes or guaranteed strings, build the proper storage directly and install its existing representation certificate on success. Reuse [runtime array admission](../../lambda/runtime/lambda-eval.cpp#L16298) for uncertain elements, conversions, views, spreads, counted types and binder-dependent contracts. Evaluate each element once in order, preserve the timing of failures and keep live values rooted. A producer may certify only the contract its stored bytes establish (D2.4.3, D3.4.5, D4.2.5, D4.2.6, S11.4.10, S2.5.6, S9.3.1).

**Records.** Most of the typed penalty appears in transforming orders (82.3 vs 68.7 ms), collecting paths (21.8 vs 16.5) and doubling quantities plus collecting numbers (27.9 vs 24.8). In the same 323.15 ms control group, opening only the SKU/unique-string path took 305.65 ms, and opening only key lists took 312.90 ms. Start with the fresh string comprehensions in [transform_order](../../test/benchmark/text/jq_records2.ls#L13) and [jq_collect_paths](../../test/benchmark/jq_query_typed.ls#L24). Keep the annotations. Test mixed elements, wrong shapes, nullable values, failed admissions, aliases and GC during construction.

## 3. jq Tree — specialize append after proving the value is an integer

| Stage across seven rounds | Untyped ms | Typed ms |
|---|---:|---:|
| Bump scalar leaves | 477.78 | 484.09 |
| Collect paths | 329.50 | 325.05 |
| Flatten leaves | 80.98 | 148.37 |
| Accumulate checksum | 7.89 | 8.89 |

The flatten difference alone is 67.4 ms. [jq_flatten_into](../../test/benchmark/jq_query_typed.ls#L51) receives an unrestricted value and an `int[]` destination. All 917,504 leaves take `lambda_array_push_checked`. The COW profile shows zero array copies. [MIR push lowering](../../lambda/runtime/mir/mir_lower.cpp#L5371) already has a fast path for a proven integer in a native register. A boxed leaf misses it.

- Opening the destination and local leaves array reduced 975.27 to 912.62 ms. A type test with an annotated local alone still made all 917,504 checked calls and gave no speedup.
- Keeping `int[]`, guarding `v is int`, using `int(v)^` on success and preserving checked append otherwise reduced 968.54 to 920.53 ms in six wins. Checked calls fell to **105**. Converting without the fallback took 889.91 vs 971.86 ms. The latter changes semantics on other inputs.

**Implementation.** Extend the existing push lowering to prove an actual tagged integer on the success edge, then reuse the native append guards. On any miss, pass the original boxed value to the checked helper. Keep owner representation, certificate, uniqueness, range, capacity and publication checks. Never coerce a string or float to make it admissible. Test bad values and list splicing, capacity growth, views, shared arrays, wide values and error propagation through a borrowed output (D2.5.2, D2.5.3, D3.3.1, S2.5.6, S9.1.3v4).

After closing the typed gap, profile the two larger shared stages. The bump comprehension makes 917,497 calls each to `item_keys` and `list_collapse_item`. Investigate array-only iteration and direct result construction when cardinality and non-spreading are proven. Path collection already uses `fn_join_fresh_array_item` 1,834,994 times. Preserve every path in order and its immutable prefix snapshot (S9.1.2, S9.3.1). Check collections per stage because large collections sometimes moved between bump and path construction.

## 4. Prettier — remove repeated work from dispatch and rendering

The following temporary rewrites preserved all document contracts and matched the entire formatted golden. Each was compared against the same 353.53 ms typed control.

| Change | Median ms | Time saved | Mechanism in separate profiles |
|---|---:|---:|---|
| Read `node.type` once in `print_node`, `print_statement` and `expression_precedence` | 331.54 | 6.2% | `fn_member_by_id` calls 2,995,968 → 1,135,872 |
| Compute the group width once if needed | 322.35 | 8.8% | `flat_length` entries 3,559,936 → 1,785,088 |
| Pass column and indent as integers | 336.05 | 4.9% | `map_alloc_for_type` calls 2,762,756 → 1,836,804 |
| Combine the three changes | **279.66** | **20.9%** | Faster in 6/6 pairs |

Combining all three with open document arrays measured 189.49 vs 361.54 ms. That 47.6% reduction is exploratory and includes weakened contracts. A compiler patch must retain the original contracts.

1. At [group rendering](../../test/benchmark/text/prettier_ast2.ls#L131), `fits` repeats the same width computation after the threshold check. Reuse an already computed successful result along the dominated path after inlining. Preserve short-circuiting when the mode is already flat, propagated errors, fault handling and evaluation order. Restrict reuse to proven pure, deterministic operations with unchanged inputs (S12.1.1v5, S3.4).
2. In [member_read](../../lambda/runtime/mir/mir_lower.cpp#L6774), reuse identical reads from the same stable receiver in a dispatch chain. Compute at first demand, invalidate across possible writes or observable reads and preserve missing-field behavior. Use compiler-local values, with no dynamic inline cache (S7.1.1v3, S9.1.1, D7.4.1).
3. Consider splitting small nonescaping records across private recursive calls, starting with `RenderContext`. Keep boxed entry points, preserve GC roots and materialize a real record on escape (D7.3.1, D6.3.3, D3.4.5). The standalone probe won only 4/6 pairs. Do this after the first two changes. The original workload also copied 38.43 MB through string appends. Measure any further string work against the existing P5 append optimization.

## 5. jq Records — avoid full parser setup for simple JSON numbers

The parsed-name stage took **69.3 ms typed and 71.5 ms untyped**. It accounts for 40,005 calls to `fn_parse2`, separate from 4,500 round-trip parses. [jq_tonumber_or](../../test/benchmark/jq_query_typed.ls) receives a suffix of a user name. All 2,667 selected suffixes per round are canonical one- or two-digit unsigned decimals. Substituting integer conversion for that call on this fixture took 254.60 vs 329.48 ms. Treat the difference as a budget for both variants. Integer conversion has different acceptance and failure rules.

**Implementation.** Investigate an exact JSON scalar path before [ScopedValueParse](../../lambda/runtime/lambda-eval.cpp#L8119) allocation. Reuse the input layer's numeric recognizer and representation rules (D9.1.1v4, D9.1.3v2). Initially accept only an explicit JSON format, ordinary string input, default options, a fully consumed canonical nonnegative integer and a proven exact result type and range. Fall back for signs, leading zeros, embedded NUL, whitespace, fractions, exponents, overflow, malformed text and source-position options. Compare value, numeric type, failures and recovery against the full parser. Preserve object round trips and left-to-right sums.

## 6. jq BF — keep the fast scans and reduce copies

The typed implementation already wins by 68.5%. The profile shows 1,019,910 calls to `get_ascii_char_string` across scanning and execution. The one-character slice already has an ASCII fast path. [assign_cell](../../test/benchmark/text/jq_bf2.ls#L26) copies the memory array into a local, updates it and replaces the field. A temporary explicit `var` borrow reduced array copies from 97,940 to 39,380 and copied bytes from 16.10 MB to 6.48 MB. Time fell from 36.80 to 32.78 ms in six wins.

Only pursue this if it helps other callers. Prove exclusive ownership, no live alias and no observable partial mutation on failure before transforming a copy-update-return sequence. Otherwise keep COW. Verify null padding, nested loops, invalid programs, snapshots and failed writes (S9.1.2, S9.1.3v4, D5.4.3, D5.4.4). Do not precompute the bracket matches.

## Validation and separate coverage issue

Run each proposed change against its parent with identical release settings, six alternating pairs of unchanged typed and untyped inputs, normal logging, golden checks and separate default process measurements. Confirm the intended helper count changes independently. Use fresh runs for noisy results. Check stack safety, GC stress and the full Lambda baseline at the implementation milestone. Compare with the original v56 references only after the unchanged scripts pass.

The four separate `jq_*_vm.ls` entrypoints have no usable v56 timing. All four again exited 1 before execution. [jq_vm.ls](../../test/benchmark/jq_vm.ls#L346) reports E201 at line 346 when a fallible string is bound to `string`, and E200 at lines 435 and 437 where `^` follows an already recovered integer. Audit the remaining diagnostics against S7.5.1v6 and S7.7.2v2, restore all four checksum runs and measure the VM separately. The direct query results above all passed.

## Implementation follow-up

The control is the P1–P5 release above. The new release has SHA-256 `99b650b8f62c014f0c9a2cd3f4022a791c1149cb4d48e796e4fa0ec9013b134f`. Both use the main checkout and the same optimized build configuration.

### P5 to P10 release comparison

**All four targeted typed workloads improved.** jq Mix saved 1.26 seconds of JIT workload time. The size of that gain depends on the cost of logging. Prettier saved 136 ms in the JIT workload and 83 ms in automatic-mode wall time.

Each row uses six alternating control and candidate pairs per execution mode. The JIT columns show median in-script milliseconds. Auto wall measures median milliseconds for the entire process under automatic tiering, including startup and captured output. Negative changes mean less time. Wins count pairs in which the candidate took less time. All 240 timed processes ran with normal logging and matched the existing timing-stripped goldens, including the formatted Prettier text. Profiling ran separately. These are combined changes and cannot identify each step's independent contribution.

| Workload | JIT P5 | JIT P10 | Change | Wins | Auto wall P5 | Auto wall P10 | Change | Wins |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| Prettier AST typed | 377.75 | 241.52 | -36.1% | 6/6 | 743.50 | 660.55 | -11.2% | 6/6 |
| jq Mix typed | 1,916.46 | 659.08 | -65.6% | 6/6 | 2,254.62 | 924.12 | -59.0% | 6/6 |
| jq Records typed | 336.46 | 247.63 | -26.4% | 6/6 | 431.84 | 344.05 | -20.3% | 6/6 |
| jq Tree typed | 997.59 | 929.78 | -6.8% | 5/6 | 1,128.67 | 1,051.36 | -6.9% | 6/6 |
| jq BF typed | 38.23 | 37.99 | -0.6% | 2/6 | 80.67 | 80.06 | -0.8% | 4/6 |
| Prettier AST untyped | 558.67 | 457.16 | -18.2% | 6/6 | 914.95 | 803.50 | -12.2% | 6/6 |
| jq Mix untyped | 2,026.92 | 764.07 | -62.3% | 6/6 | 2,343.79 | 1,047.29 | -55.3% | 6/6 |
| jq Records untyped | 322.32 | 244.41 | -24.2% | 6/6 | 398.07 | 329.90 | -17.1% | 6/6 |
| jq Tree untyped | 917.60 | 912.79 | -0.5% | 5/6 | 1,043.81 | 1,044.77 | +0.1% | 3/6 |
| jq BF untyped | 121.61 | 122.84 | +1.0% | 1/6 | 175.15 | 175.31 | +0.1% | 2/6 |

Against the archived v56 C2MIR medians, typed Prettier still takes 6.55× the reference time (241.52 vs 36.86 ms). Typed jq Mix now takes 0.69× (659.08 vs 958.30 ms). These historical ratios include the implementation differences described above. The paired measurements compare Lambda releases only.

### Residual differences

Eight new pairs per mode alternated untyped and typed scripts on the P10 binary. Default wall time used both tier selectors unset. jq Tree reached approximate parity. The typed overhead in jq Records narrowed from the earlier 9.2% JIT gap to 1.6%.

| Workload and metric | Untyped ms | Typed ms | Change | Typed wins |
|---|---:|---:|---:|---:|
| jq Records JIT | 240.60 | 244.49 | +1.6% | 2/8 |
| jq Records default wall | 330.55 | 341.67 | +3.4% | 2/8 |
| jq Tree JIT | 907.19 | 895.43 | -1.3% | 5/8 |
| jq Tree default wall | 1,032.65 | 1,031.28 | -0.1% | 5/8 |

**Untyped jq BF regressed slightly.** In 16 additional JIT pairs the median rose from 121.85 to 123.26 ms (+1.2%, one win). Process wall time rose 0.9%. The typed repeat moved from 37.84 to 37.97 ms (+0.3%, six wins). The untyped profiles had identical address-normalized MIR, helper counts and COW counts. The cause of the small slowdown remains unresolved.

### What changed

| Step | Implementation | Evidence from separate typed JIT profiles |
|---|---|---|
| P6 | A rich error owns one captured trace and serves as the precisely rooted context diagnostic. Creation uses debug logging. An uncaught completion still reaches the existing reporting boundary. Diagnostic-only errors retain error logging (S7.4.4, S7.6.1v9, D6.3.3). | jq Mix still made 458,752 calls each to construct, stamp and raise errors. Eager error 318 lines fell from 458,752 to zero. |
| P7 | Finalize fresh, one-dimensional string and trusted record arrays after splicing. Validate every tag and exact record shape before changing storage and installing the certificate. Other values follow normal admission (S11.4.10, D3.4.5, D4.2.5, D4.2.6). | Prettier map admissions fell from 735,232 to zero and lazy checks from 352,513 to 101,121. jq Records replaced 85,020 lazy checks with 85,020 verified array finalizations. |
| P8 | Test boxed inputs for a finite integer before the native append. Retain the representation, certificate, ownership and capacity guards. The checked path receives the original value on any miss (D2.5.2, D2.5.3, D3.3.1, S2.5.6, S9.1.3v4). | Checked pushes fell from 917,504 to 105 in jq Tree, 40,005 to 150 in Records and 134,379 to 48,510 in Mix. |
| P9 | Reuse stable plain-map text reads in a dispatch chain. A short-circuit comparison can reuse a pure integer result after evaluating and checking both arguments and confirming identical input pointers. A single self-tail edge can reuse its own rooted scalar record after staging the new fields (S9.1.1, S9.1.2, S12.1.1v5, D7.3.1, D7.4.1). | Prettier member calls fell from 2,995,968 to 1,112,064, width calculations from 3,559,936 to 1,785,088, and record allocations in `render_parts_at` from 1,172,992 to 667,392. |
| P10 | For explicit JSON text without options, recognize a fully consumed canonical nonnegative integer through the shared integer reader. Return an immediate only in range. All other inputs keep the full parser (D9.1.1v4, D9.1.3v2). | jq Records still made 40,005 name parses and 4,500 object round trips. The optimization is inside `fn_parse2`, so these counts verify coverage rather than time saved. |

P9 keeps the public calling convention and the actual record. Only a private, unshared allocation from the same tail site is eligible. The initial caller value and any record read by a sibling argument remain untouched. In the [regression fixture](../../test/lambda/mvp/mir_mvp_text_queries.ls) ten iterations required one allocation in `roll` and ten in `lag`. The separate jq BF proposal remains outside P6–P10.

### Correctness checks

- Both JIT and automatic execution matched the checked-in outputs for all 144 benchmark scripts. The verification pass used `--no-log`. The timed pairs used normal logging.
- The full Lambda baseline runner passed 5,358 tests, skipped three validator tests and reported zero failures. The first sandboxed run exposed the two issues below and denied access needed by local servers and media playback. After the fixes, the full 31-suite rerun used host access, including the 601 MIR emission and 371 GC stress cases.
- The [focused test](../../test/benchmark/test_lambda_mir_mvp.py) covers interpreter, automatic and JIT execution with three GC settings. It checks retained errors and nested causes, shape mismatches, list expansion, rejected appends, snapshots, changed arguments and recursive record ownership. All 70 focused tests passed.
- An independent 441-input probe compared values, numeric membership tests, error codes and messages with the P5 parser in each execution mode. It included integer boundaries, embedded NULs, malformed numbers, whitespace, signed zero, fractions and exponents. All outputs matched.
- An uncaught nested E318 exited with status 1 and printed each source location once in all three modes. The open union test now checks the rejected value's message in its handler and separately checks that stderr omits the caught error (S7.4.4, S7.6.1v9).
- The baseline also detected a redundant last-index calculation in the earlier forward scan optimization. The control already had it. Forward scans now compare the exclusive end with the array length. Reverse scans retain the inclusive bound (S7.1.1v3, D2.5.2). Both existing bounds checks passed without changing their MIR expectations.
