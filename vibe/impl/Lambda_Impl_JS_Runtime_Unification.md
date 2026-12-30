# LambdaJS runtime unification and refactoring

**Implementation report, 2026-12-25.** All eight stages are integrated.
Lambda and JS share storage, promotion mechanics, compiler utilities and
context ownership. JS retains its own observable coercion, descriptors,
iteration and scheduling rules under **D8.4.1–D8.4.6**. AUTO still uses
the same default admission thresholds.

[Results](#qualification) · [Measurements](#release-comparison) ·
[Retirements](#retirements-and-dependencies) · [Original sequence](#sequence) ·
[Validation protocol](#validation)

## Current checkpoint

**Eight stages implemented and checked, updated 2026-12-26.** Main checkout
`master` at `0bf704345`, control `bbe92d21c`, Input `3b267f7` and Radiant
`289412d`, macOS arm64. The original plan and its
[four review issues](../Lambda_Issue_Ledger.md#js-callable-census-20261225)
were pending when implementation began.

The two languages share storage, promotion and lifetime mechanics.
They keep separate semantic walkers, thresholds and host policy
(**D8.4.1–D8.4.6**, **D8.2.3**, **D6.3.3**, **D7.2.2**, **D7.4.1**).
The [ownership map](#where-to-make-the-next-change) and
[inventory](#retirements-and-dependencies) identify the live providers.

[Qualification](#qualification) includes 81,717 parity passes, 40,261
mixed-mode Test262 passes, the complete Lambda and Radiant baselines
and all four source profiles. The [paired release](#release-comparison)
reduced AUTO execution time 96.6% for calls and 76.2% for Map iteration.
Field reads and Map lookup missed their planning targets. The historical
compiler timing tests remain unqualified under **D8.6.4**.

The [Error subclass assertion](../Lambda_Issue_Ledger.md#js-hosted-resume-20261225)
now checks the lazy stack descriptor and exact own keys under **D3.1.5**
and **D8.4.4**. All 874 MVP tests pass with unchanged runtime code.
Outstanding results are the [PDF comparison](../Radiant_Issue_Ledger.md#ri-377)
and [failed CommonJS imports](../Lambda_Issue_Ledger.md#js-cjs-partial-exports-20261225).
Preserve the reported uncaught task error and original expectations.

Evidence is in `temp/js-runtime-unification/`. The control and final
releases are `finished/{lambda,candidate}.exe`. See
`{verify8j,finalK,finalC,finalDg}.log`. The CLI, headless and no-MIR
checks passed. The normal debug host is restored. Its 149-symbol export
check passed for all three declared modules. No migration flag remains.

**2026-12-30, D9.4.5v2.** [Unsupported Node providers](../jube/JS_Issue_Ledger.md#js14-node-retirement)
were retired. The Lambda Test262 baseline passed all 40,261 selected cases.
The optional Node replay kept all 80 previous local passes. Failed CommonJS
loads remain independent work under D8.4.4 and D8.4.6.

## Implementation and control history

Evidence is under `temp/js-runtime-unification/`. Retain the original release
`lambda.exe` there as the control. Its 162 primary and 126 threshold runs
matched every oracle. `control.json` records source, tests and build
identities. Review gates passed for exception transport, the runner and
the three declared module images. Callable dispatch, dependency discovery,
the original helper graph and the all-images scan required repairs.
The eight-stage change preserved all references, formal rulings and
existing expectations. The subclass test correction followed on 2026-12-26.

- Stage 1 implemented. Zero Clang errors in release, debug, no-MIR and
  headless. The same 22 signature candidates appeared in every profile.
  Only an orphan image imported the old errors and large installers.
  Preserved the ignored binaries and hashes under `retired-module-images/`.
  The three packaged modules pass with 149 exports. The paired release
  runner in `test/benchmark/js_mvp_lmd/paired.py` passed a control smoke test.
- The original debug archive produced 1,185 passes and [14 failures](../Lambda_Issue_Ledger.md#js-hosted-resume-20261225)
  across four focused suites. Rebuilding the provider archive and applying
  the callable ownership fix cleared 13. The remaining own-stack conflict
  is documented. Always build `lambda-rt-cpp` before linking focused tests.
- Stage 2 implemented. The expanded audit identified 60 invocation cases
  and now reports zero. Math, the four generic array edits, Atomics,
  RegExp, collection, Symbol and URI bindings select their entries at
  creation. Focused debug suites passed 1,198 of 1,199. Exception, callable,
  parity-runner and JS/Node discovery checks pass (`typed{test,gates}.log`).
- Stage 3 implemented. Shared `ArgumentSpan` and `JsOwnedCallActivation`
  cover bridge, bound, construct and suspension paths. The four focused
  suites passed 1,199 of 1,200 with the same own-stack conflict. All 48
  targeted GC stress checks, five exports per Lambda tier and the three-tier
  targeted JS parity run passed. Local HTTP fixtures need loopback access.
- The Stage 2 release comparison (`stage2.json`) matched all 56 paired
  results. Median execution changes ranged from −2.1% to +0.5% across
  calls, dense arrays, Map iteration and strings in AUTO and MIR.
- Stage 4 implemented. The shared promotion helpers saturate entry, tail and
  loop counters and publish checked entries on the owner. AUTO now compiles
  one isolated selection, with original binding identity and no script replay.
  It still parses a private source slice with the selected declarations
  because compiler scratch must stay private (**D8.2.4–D8.2.6**).
  Appending 1,024 unrelated declarations changed the old handoff expression
  end offset from 352 to 30,903. Both new selections use 157 bytes,
  11 indexed references and one function (`selectedloop*.log`).
  The private, guarded recursive Number body uses the existing compiler.
  All seven paired AUTO call samples matched, median 178.877 → 6.279 ms
  (`nums.json`, before the planning file split). Stack exhaustion throws,
  replacements are live and misses take T0 before effects. The four focused
  suites passed 1,202 of 1,203 after the split (same own-stack conflict).
- Stage 5 implemented. Shared key classification, single descriptor
  normalization and packed field access are in place. 255 targeted cases
  passed (`prop5e.log`). Holders, receiver, traps and accessors stay in JS.
- Stage 6 implemented. The native and ordered tables share numeric key
  operations. Boxed stores and backing growth use Lambda's ownership code.
  Guarded iterator pairs preserve live storage and close behavior. Two pairs
  bypassed allocation, four remained observable (`pair6b.log`). AUTO
  112.026 → 87.711 ms and AST 110.976 → 51.995 ms for Map iteration.
  Lookup and fields were within 1% of control in AUTO (`b6.json`).
  Both tiers now use the same guard on promoted iteration.
- Stage 7 implemented. Shared JS scanners, canonical numeric strings, truth
  and protocol queries passed the three-tier primitive and descriptor probes.
  The original typed-array classifier failed the `"1e-7"` key in every tier.
  Two structural checks caught the first JIT import spelling. The stable
  import names now point to the shared kernels (`q7.log`). Date, Intl and
  realm RegExp operations have separate providers. Regex compilation keeps
  the original router and native cache. The relocated RegExp provider
  retains the 49 original lines naming C++ standard library types in its
  RE2 and Unicode code. A comparison with `bbe92d21c:lambda/js/js_runtime.cpp`
  found identical lines in identical order. This split introduces no new
  uses of those types.
- Stage 8 integrated. The common runner uses the capsule lifecycle interface.
  Reset clears transient state and retains the preamble Input on partial
  reset. Module identity, loading and publication share one registry probe.
  Scoped import depth, turn draining and result publication apply to both
  tiers. Host globals, streams, URL and performance now have distinct owners.
  The CLI, no-MIR and headless profiles built. No-MIR executed classes,
  dynamic source and aliased exports. The macOS no-MIR profile now includes
  the native presenter once. The last registry and property audit retired
  the remaining object enumerability wrapper.
- Late guard checks reproduced allocation after loop promotion and loss of a
  wide sparse-array entry. Generated loops now check the same pair protocol,
  and dense stores preserve the sparse tail while growing scalar storage.
  All 62 focused forced-GC checks passed at this point (`sparse8b.log`).
  Extended the promoted case to replace IteratorClose between calls.
- The CLI and the Lambda-side Radiant adapters now use the narrow lifecycle
  API. The final Object and Reflect provider owns enumeration, receiver and
  deletion semantics. JSON calls the canonical IsArray operation. The focused
  suites passed 1,208 of 1,209 (`obj8dbg.log`) and the new JSON, IteratorClose
  and primitive assertions passed in `newobj8.log`.
- The release portfolio identified a repeatable AUTO Richards cost.
  Diagnostic controls reproduced it in both typed and untyped scripts.
  Reusing the typed contract lookup failed to reduce the cost. That trial was
  removed. A focused append test instead reproduced loss of the handoff slot
  (8 live in capacity 8). The shared store now preserves sequential growth,
  spare storage and scalar-tail ownership. The three boxed growth tests and
  all 63 focused forced-GC checks passed (`handoff_after.log`).
  Richards returned to within 2% of control in both variants
  (`after-append.json`). The five-program Lambda and JS comparisons
  matched all answers.
- The scaled forced-MIR growth probe isolated a 25% enumeration cost.
  Ordinary in-capacity stores now stay inline with checked growth and
  per-destination scalar storage. On the repeated 2,000-round probe the
  read median changed from 7.081 to 6.743 ms and the combined median
  from 39.926 to 38.992 ms (`scale8d.log`).
- Repaired [MVP compiler reporting](../Lambda_Issue_Ledger.md#js-compiler-metrics-20261225).
  Both release and debug report 760 instructions for `object_growth.js`
  and 844 for the aliased entry module, equal to the dumps. All four
  reader, publication and reset tests passed (`metrics8g.log`). The JS
  harness uses Lambda's worker limit for per-script captures and unique
  tier-specific manifest paths for mixed execution.
- The control's initial full-MIR compiler warmup failed four of 537
  fixtures. Two already pass after the hosted suspension fix. The remaining
  closed constructor and boolean-field failures now have focused regressions.
  Six focused tests passed normally and under forced collection and
  poisoning (`bool8d.log`, `stress8extra.log`). All four original failures
  now match their goldens in release (`release8e.log`).
- First measured release has SHA-256
  `cb865090f64de141089c308d87eb7af8fd2f5eb2ed2eb4e20766ba3f1b70c51b`.
  All three profiles built and ran their selected checks. The paired
  portfolio and 15-pair Richards repeat completed.
  The compiler comparison is ineligible. The historical timing manifests
  are absent. The task control failed its JS warmup and reported zero
  compiler work. Stopped that comparison during its Lambda warmup.
  See `temp/ast_tune/unification8-lambda/js/run_0.log`. No historical
  or task-relative compiler-time win is established.
- The full hosted MIR pass caught a [descriptor result regression](../Lambda_Issue_Ledger.md#js-define-host-return-20261225)
  in React, React Redux, React Router and Zustand. Isolated the issue
  with snapshots and a small DOM probe. The storage helper now returns
  status and the public call returns its rooted target. Added a standalone
  test for string and symbol keys, accessors and Reflect rejection.
  The regression passed all modes. The four affected release fixtures passed.
- Fixed the [native test link dependencies](../Lambda_Issue_Ledger.md#js-parity-test-providers-20261225)
  and two [file-batch failures](../Lambda_Issue_Ledger.md#js-file-batch-20261225).
  The command-line host now uses the same module detector for file batches.
  The timer path can initialize libuv before any guest timer is scheduled.
  All 36 direct records passed on their first attempt in the three tiers.
- The release file tests passed before the Hotwire integration test
  exposed the lost String operations. A direct host probe localized
  the fault to the shared String algorithm. The reduced DOM probe,
  the unmodified Hotwire test and the full parity rerun now pass.
  The property tests also cover a scheduled exception after the
  top-level body succeeds. See `extra8j.log`, `qualified8j.log`
  and `finished/parity.json`.

<a id="results"></a>

## Implementation evidence

<a id="qualification"></a>

### Qualification

Logs in this table are under `temp/js-runtime-unification/`.

| Check | Measured result |
|---|---|
| Full parity | 81,717 passed. AST and MIR each ran 584 JS and 40,261 Test262. All nine contracts passed in AST, AUTO and MIR, including HTTP and view fixtures. See `finished/parity.json`. |
| Selected Test262 and JS host | 40,261 passed in mixed mode. The harness excluded 2,652 of 42,913 inputs. Separately, 584 JS and 20 TS passed. See `mixed8j.log` and `js8j.log`. |
| Focused native JS tests | Coercion 15/15, interpreter 288/288 and emission 36/36 in `focus8k.log`. MVP improved from 873/874 to 874/874 after the 2026-12-26 assertion correction. See `temp/js-error-subclass/suiteError.log`. |
| Memory and code generation | Rooting audit, 368 MIR stress cases, 63 targeted collect-and-poison cases, 122 JS optimization tests and 25 MIR budget tests passed. See `root8j.log`, `stress8k.log` and `opt8k.log`. |
| Builds and native modules | All 242 native test projects linked. Physics, input value and Chromium passed all 144 cases. All three packaged modules passed the 149-symbol host check. |
| CLI, headless and no-MIR | CLI without JS matched 101 Lambda expression lines. Headless matched aliased exports in AST, AUTO and MIR. No-MIR matched those exports in AST, plus class and dynamic-evaluation results of 42. The default debug host was rebuilt and checked. See `finalDg.log`, `smokes8l.log` and `lastdebug8.log`. |
| Lambda baseline | 5,328 passed, six skipped and one failed. All 2,513 Lambda script tests passed. The [phase 6 PDF](../Radiant_Issue_Ledger.md#ri-377) differs from the golden, with byte-identical output from both releases in both tiers. See `lambda8.log` and `pdf-control/`. |
| Radiant baseline | Passed. 8,262 full passes, 297 partial results and 20 skips out of 8,579. This includes 630/630 in baseline-js and three known visual failures classified as partial. See `radiant8.log`. |
| Node | 17 passed, 2,444 failed, 520 skipped and no crash or timeout. The control passed 18 with the same selection. The [lost pass](../Lambda_Issue_Ledger.md#js-node-provider-20261225) previously suppressed an uncaught task error. A separate [failed import probe](../Lambda_Issue_Ledger.md#js-cjs-partial-exports-20261225) still diverges across tiers in both releases. |

**Compiler evidence under D8.6.4.** The final cold release capture
of `JavaScriptTests/JsFileTest.*` has 539 distinct successful records.
Each reports a positive `build_transpile_us` and finalized MIR volume.
The sum is 35,846,018 instructions. The 24 `lib_*` fixtures and
`underscore_lib` account for 17,129,101. Against the preceding candidate
capture, all 538 shared instruction counts match. The new DOM String
regression accounts for all 1,249 additional instructions. See
`temp/ast_tune/unification8-final-check/js/manifest.tsv` and
`temp/js-runtime-unification/finished/mir-volume.json`.

The historical paired manifests are unavailable. The task control's
537-file warmup failed four fixtures and emitted zero compiler work.
That disqualifies it for the one-warmup, five-run time comparison.
The final capture verifies instrumentation and volume only. Neither
the 10% Lambda nor the 20% JS compiler-time reduction is established.
The [source count](#retirements-and-dependencies) is a separate check.

### Where to make the next change

| Stage | Shared work and entry points | JS responsibility |
|---|---|---|
| 1. Inventory | [Helper graph](../../utils/js_runtime_helper_audit.py), [dispatch census](../../utils/js_callable_census.py) and [negative tests](../../utils/test_js_runtime_audits.py) | Resolve generated imports, overloads, conditional builds and host edges before deletion. |
| 2. Callable dispatch | [Builtin catalog](../../lambda/js/js_builtin_catalog.def) and [arity declarations](../../lambda/js/js_native_arities.h) | Choose the direct target at creation. Callers preserve the callee's observable identity (**D7.2.2**). |
| 3. Arguments | [Root frames and ArgumentSpan](../../lambda/runtime/lambda-root-frame.hpp), [host ABI](../../lambda/js/js_host_abi.h) | [Call entry](../../lambda/js/js_runtime_call.cpp) borrows rooted spans. [Activation state](../../lambda/js/js_runtime_state.hpp) owns persistent receiver and constructor state (**D6.3.3**, **D7.4.2**). |
| 4. Promotion | [Promotion counters](../../lambda/runtime/ast-core.hpp), [JS analysis](../../lambda/js/mir/js_mir_plan.cpp), [selected compilation](../../lambda/js/mir/js_mir_satellite.cpp) and [math lowering](../../lambda/js/mir/js_mir_math.cpp) | [Interpreter](../../lambda/js/js_interp.cpp) decides where a handoff is safe. Dynamic source stays interpreted (**D8.4.3**). |
| 5. Properties | [Key and descriptor operations](../../lambda/js/js_props.cpp), [Object and Reflect](../../lambda/js/js_object_ops.cpp) | Resolve the receiver, descriptors, traps and builtins. Read the shape's value domain before native access (**D3.4.6**). |
| 6. Collections | [Boxed stores](../../lambda/runtime/collection_runtime.hpp), [growth](../../lambda/runtime/collection_runtime.cpp), [numeric keys](../../lambda/runtime/collection_key.hpp) | [Iterator operations](../../lambda/js/mir/js_mir_generators.cpp) can pass a pair directly only while the guards prove its identity is unobservable. |
| 7. Primitives | [Coercion](../../lambda/js/js_runtime_value.cpp), [protocol operations](../../lambda/js/js_builtin_ops.hpp) | [Date](../../lambda/js/js_date.cpp), [Intl](../../lambda/js/js_intl.cpp) and [RegExp](../../lambda/js/js_regexp_runtime.cpp) own their JS behavior. |
| 8. Lifetime | [Context interface](../../lambda/js/js_context.hpp), [module registry](../../lambda/runtime/module_registry.cpp) and [realm scope](../../lambda/js/js_realm.hpp) | [Execution](../../lambda/js/js_execution.cpp) publishes results. [Event loop](../../lambda/js/js_event_loop.cpp) drains turns. [Host globals](../../lambda/js/js_host_globals.cpp) install the platform surface. |

### Release comparison

Same checkout, Apple arm64, normal optimized split release with full LTO.
The original `bbe92d21c` binary is the control. Each row uses one warmup
pair then seven alternating fresh process pairs with equality checks.
All 189 kernel pairs (nine scripts × three modes × seven), 70 application
pairs and 49 host pairs matched. Individual medians include the same seven
observations on each side. The percentage column gives the median of the
seven paired execution changes. Its spread is the median absolute deviation
in percentage points. Wall time includes startup. The application rows use
AUTO and the untyped Lambda fixtures. Diagnostics ran separately.
The control SHA-256 is
`4cb15f06535e4a77be0dd2ddc0606c50774dee9b7c01bfda50dd056226da903c`.
The measured candidate SHA-256 is
`15ea067ab5e33c8e8cedbb0f7577f1d752abe220c1b5cffb381f70e0d3a18622`.
This is the host that passed full parity. All paths in the comparison and
resource sections are relative to `temp/js-runtime-unification/finished/`
unless specified.

| Fixture | Execution ms, control → candidate | Paired change | Spread | Wall ms, control → candidate |
|---|---:|---:|---:|---:|
| object_fields | 24.41 → 24.10 | 0.0% | 1.3 | 31.71 → 31.54 |
| object_growth | 15.48 → 13.56 | −12.4% | 0.8 | 23.50 → 21.92 |
| object_retype | 20.09 → 19.83 | −0.9% | 0.9 | 26.83 → 26.36 |
| object_delete | 15.10 → 14.69 | −2.6% | 0.7 | 21.89 → 21.66 |
| map_lookup | 24.73 → 24.55 | −0.5% | 0.4 | 32.58 → 32.70 |
| map_iteration | 110.29 → 26.15 | −76.2% | 0.3 | 117.23 → 33.51 |
| dense_array | 121.49 → 122.40 | +1.8% | 1.0 | 129.10 → 129.77 |
| calls | 180.93 → 6.155 | −96.6% | 0.0 | 188.11 → 12.71 |
| strings | 5.939 → 5.809 | −2.8% | 1.4 | 11.63 → 11.63 |
| Lambda nbody | 102.44 → 102.71 | +0.5% | 0.9 | 125.83 → 127.62 |
| Lambda richards | 401.62 → 400.98 | −0.7% | 1.4 | 411.62 → 410.53 |
| Lambda deltablue | 280.21 → 280.92 | +0.4% | 0.7 | 294.40 → 296.32 |
| Lambda binarytrees | 8.226 → 8.113 | −1.5% | 0.5 | 20.15 → 20.36 |
| Lambda splay | 271.13 → 270.76 | −0.1% | 0.6 | 305.07 → 303.23 |
| JS nbody | 367.04 → 365.44 | −0.4% | 0.7 | 391.14 → 389.95 |
| JS richards | 703.17 → 712.70 | +1.5% | 1.0 | 756.65 → 763.87 |
| JS deltablue | 594.16 → 588.63 | −0.9% | 0.3 | 725.17 → 720.31 |
| JS binarytrees | 37.49 → 37.48 | +0.1% | 0.6 | 51.05 → 50.11 |
| JS splay | 479.83 → 476.40 | −4.4% | 4.9 | 1133.29 → 1120.60 |

AUTO exceeded both 20% targets. The paired changes were −96.6% for calls
and −76.2% for Map iteration. AST iteration improved 53.5%. Object growth
improved 12.4% in AUTO. Field reads (0.0%) and Map lookup (−0.5%) missed
the 10% targets. Their emitted bodies retained the original instruction,
root and scalar home counts. Dense array time increased 1.8% in AUTO.
No application or kernel showed a paired median slowdown above 3%.
The JS Splay result has high spread. See `end-{kernels,lambda,js}.json`.

**Repeat checks.** An intermediate release slowed Lambda Richards by
3.7%. After repairing append capacity, a 15-pair repeat reported +1.0%
with a 1.9 point spread (`../repeat-Richards.json`). On the final release
the main portfolio gives −0.7%. A separate seven-pair repeat gives +2.6%
untyped and −0.2% typed (`after-append.json`). These runs do not show
a consistent change above the 3% threshold.

Forced-MIR string execution took 0.082 → 0.083 ms. With 200× iterations,
it took 1.598 → 1.597 ms. With 100× iterations, MIR field reads took
33.857 → 33.787 ms, retyping 29.759 → 29.878 and deletion 84.063 → 85.160.
At 20× rounds Map iteration took 2,089.332 → 344.211 ms in AUTO and
20.979 → 21.171 ms in MIR. At 20× iterations Map lookup took
190.425 → 194.751 ms in AUTO and 100.131 → 101.899 ms in MIR.
The longer growth case in MIR took 39.864 → 39.039 ms. All 77 pairs
matched their scaled oracles. See `expanded-objects.json` and
`scaled-oracles.json`.

**Host checks.** Median wall ms for a cold expression were 7.730 → 7.679.
A Lambda import of JS took 8.899 → 8.636, aliased ESM exports 8.668 → 8.384,
TypeScript arithmetic 7.374 → 7.554, DOM text coercion 27.783 → 27.553
and the Node next-tick, promise and timer sequence 9.442 → 9.082.
A 1,000-load CommonJS loop took 9.398 → 9.263 with one initialization
and the same exports object throughout. See `host-pairs.json`.

**Admission.** A separate 42 pairs varied one threshold per script.
The candidate call median was 6.210 ms at default, 7.609 at the first
call and 775.704 with function promotion deferred. The iteration median
was 25.988 ms at default, 25.280 on the first backedge and 52.142 with
loop promotion deferred. The guarded interpreter alone improves the
original 111.001 ms deferred run. Thresholds remain unchanged.
See `single-param.json` and **D8.4.2–D8.4.4**.

### Resource and compilation diagnostics

Separate single-run release traces use `/usr/bin/time -l`,
`LAMBDA_GC_STATS=1`, `LAMBDA_COMPILER_TIMING=1` and AUTO. Each workload
reproduced the same result. Peak RSS includes process startup. The last
column counts promotions observed in source-selection logs, one per
`js-p2-source` record. See `trace8-{lambda,candidate}-*.log`.

| Case | Peak RSS MiB, control → candidate | Collections | Promotions |
|---|---:|---:|---:|
| Calls | 16.22 → 15.12 | 0 → 0 | 1 → 1 |
| Map iteration | 35.50 → 17.66 | 3 → 0 | 0 → 1 |
| Dense array | 22.05 → 21.70 | 0 → 0 | 1 → 1 |
| Map lookup | 21.73 → 21.41 | 0 → 0 | 1 → 1 |
| Object fields | 18.09 → 17.75 | 0 → 0 | 1 → 1 |

The recursive body changed from 975 instructions, five root slots and
nine scalar homes to 84 instructions with no slots or homes plus a
422-instruction wrapper with one slot and four homes. The promoted
iteration body has 1,625 instructions, ten slots and 18 homes.
These are static per-function counts.

Separate dynamic probes used the original and final release binaries.
The table gives the observed high-water mark of the main thread's
exact-root stack, in eight-byte slots. It also gives the last public GC
allocation checkpoint that triggered an extra collection. Both include
initialization. The measurements exclude native allocations and scalar
moves that never enter the public GC allocator.

| AUTO case | Peak root slots, control → candidate | Public GC checkpoints, control → candidate |
|---|---:|---:|
| Calls | 420 → 155 | 2,585 → 2,585 |
| Map iteration | 57 → 57 | 1,003,388 → 3,199 |
| Dense array | 41 → 41 | 2,595 → 2,595 |
| Map lookup | 57 → 57 | 12,589 → 12,589 |
| Object fields | 48 → 48 | 2,578 → 2,578 |

- LLDB observed stores starting at the first exported root frame. A hardware
  write watchpoint advanced along the side stack, including writes of
  zero. A fresh run confirmed the first untouched slot. This measures the
  observed span of the selected activation (**D6.3.3**). Other fibers,
  temporary native buffers and scalar homes are outside this count. Each
  run reproduced the expected answer. See `extent.json` and
  `../extent8final.log`. The debugger ran separately from timed runs.
- The [public GC schedule](../../lambda/runtime/gc/gc_heap.c) advances
  `force_allocation_count` only at eligible allocations. Locate its last
  increment with `LAMBDA_GC_FORCE_EVERY` and `LAMBDA_GC_STATS`.
  Verify the extra collection on four intervals through that increment
  and its absence on the next four sampled intervals. For the control
  Map run search only the final interval after the last natural GC.
  Growth changed from 43,027 to 42,952. Retyping, deletion and strings
  stayed at 2,579, 2,580 and 2,585. See `force-counts.json` and
  `../extent8final.log`. These counts exclude native allocation.

The forced-GC regression observes 48 direct pairs, then 48
materialized pairs and 48 closes after altering the array iterator's
`return`. This guards observability across promotion (**D6.3.3**,
**D8.4.5**).

For a separate structural check, 100 stable named reads in AST and AUTO
added exactly 100 `named_fast_hit` events over the zero-read control.
A missing property added zero hits. The compiled MIR body bypassed
this event. See `../counters-{ast,mir,auto}-{stable,missing}[-zero].tsv`.
These events count successful lookups only.

**Diagnostic counters.** A separate release link inserted counters in
temporary copies of the providers. All nine AUTO fixture answers and
eight shorter workloads in all three tiers passed. No measurement of
time uses this link. See `../metrics/{counts.py,events.json}` and
`../opcount8c.log`. Each short probe subtracts an otherwise identical
zero-trip run.

- Each set of 100 computed-key reads entered `mvp_lmd_property_key`
  exactly 100 times. The 100 stable reads added 100 resolved data
  reads in AST and AUTO, zero generic `Get` calls and no `heap_alloc`
  calls. Missing keys added zero resolved reads. MIR can bypass these
  helpers. A zero count at that boundary does not imply zero work.
- With 100 alternating string and number writes to a constructor
  field, AST and AUTO performed 200 own-field probes and 200 retype
  operations. In the full AUTO retyping kernel, `container_retype_field`
  ran 200,002 times including two startup calls. The growth kernel
  reached `map_extend_open_shape` 20,652 times, versus 652 in the
  dense array control. The 42 extensions outside the transition tree
  were common to both. These are transition requests, not counts of
  unique shape objects (**D3.4.3**).
- Map lookup made 201,000 bucket probes, including 1,000 inserts,
  and 200,000 comparisons inside bucket walks. Iteration made 1,000
  probes and zero comparisons there. Repeated writes of `5e-324` to
  one boxed slot required zero repacks. Interleaving each with a
  narrow write retired the scalar payload. With 100 iterations this
  exercised 14 repacks in AST and AUTO and 19 in MIR (**D6.2.1**).
- Concatenating one character 100 times added 5,960 requested string
  bytes in AST and AUTO, 5,950 in MIR. These are cumulative requests
  through `heap_alloc` for `LMD_TYPE_STRING`, including headers. They
  exclude native scratch and interned names. In the same loop AST and
  AUTO each made 200 calls to `mvp_lmd_primitive_to_string`. In the
  explicit Number and String probe they made 300 calls to
  `mvp_lmd_primitive_to_number` and 100 to the string helper. These
  counts include loop and addition operations (**S1.11**, **D8.4.4**).

### Retirements and dependencies

No replacement backend, selectable old implementation or new optimization
switch is required. The source census and runtime tests cover separate risks.

| Area | Retired | Still required |
|---|---|---|
| ABI and helpers | Three name macros, timer forwards and their registry rows, two unused error constructors, 18 unreachable arity overloads, local forwards and a redundant object attribute wrapper | All nine generated `js_call_export_N_into` bridges, the typed error path, variable-arity live factories and `js_schedule_timer` (**D7.4.2**, **D9.4.6**) |
| Calls | 60 invocation-time catalog cases, duplicated copied-span setup, private function flag numbers and layout aliases | Catalog identity at installation, JS target and receiver semantics, precise argument roots and result homes (**D7.2.2**, **D6.2.1–D6.2.3**, **D6.3.3**) |
| Compilation | Full script replay at isolated promotion, generated source name discovery, duplicated promotion counters and local pattern classifiers | Native and boxed entry checks, guarded T0 fallback, distinct JS and Lambda semantic walks (**D7.4.1**, **D8.4.2–D8.4.4**) |
| Properties and values | Local array index parsers, duplicate descriptor conversions, separate BigInt classification in globals and redundant string-to-number and truth paths | Typed-array canonical numeric keys, proxy and host policy, JS BigInt and signed-zero semantics, both RegExp engines and one existing cache (**S1.11**, **S3.1v2**, **D3.4.3**) |
| Containers and lifetime | Duplicate reserve and scalar ownership paths, repeated deleted-entry search, parallel import-depth counters and direct JS-state reads in the common runner | Native weak links and ordered tombstones use distinct tracing and cursor rules. The realm retains its preamble only on partial reset (**D3.2.1**, **D5.5.2**, **D6.4.1–D6.4.4**) |

Four untracked images without manifests were archived under
`temp/js-runtime-unification/retired-module-images/modules/`.
They are `lang-python`, `node-crypto`, `node-net` and `node-zlib`.
No declared module or host allowlist entry was removed. See the
[orphan image record](../Lambda_Issue_Ledger.md#js-orphan-module-images-20261225).

**Final helper inventory.** The profile graphs have no Clang diagnostics.
Counts refer to distinct signatures in `final-*/functions.tsv`. They include
static helpers and generated declarations. A count change is not by itself
proof of a retirement.

| Profile | Referenced before → after | Unreached before → after | Test only | Conditional | Unparsed |
|---|---:|---:|---:|---:|---:|
| Release | 4,667 → 4,632 | 22 → 0 | 14 | 20 | 1 |
| Debug | 4,678 → 4,643 | 22 → 0 | 14 | 6 | 1 |
| No MIR | 4,629 → 4,591 | 46 → 24 | 29 | 18 | 4 |
| Headless | 4,667 → 4,632 | 22 → 0 | 14 | 20 | 1 |

Each of the 24 no-MIR candidates has a production caller in release.
The parser misses the local RAII destructor `PollScope`. Three additional
inline accessors in `js_mir_plan.hpp` lack a no-MIR consumer. All remain.
See `audit8j.log`, `finalgate8.log` and the [audit record](../Lambda_Issue_Ledger.md#js-runtime-audit-20261225).

**Source accounting.** The following physical counts include untracked
C/C++ sources in the checkout, using the **D8.6.4** extensions. Additions
and deletions include moves. Only the net change counts here.

| Production scope | Control | Added | Removed | Candidate | Net |
|---|---:|---:|---:|---:|---:|
| `lambda/js` | 150,173 | 32,797 | 33,478 | 149,492 | −681 |
| `lambda/runtime` | 165,756 | 379 | 287 | 165,848 | +92 |
| Combined | 315,929 | 33,176 | 33,765 | 315,340 | −589 |

The other five affected C/C++ files outside those directories total
43 added and 48 removed. The catalog definition adds five net lines.
The formal source checker counted 319,606 → 315,340 against `e66e5b5c`,
below the 317,606 cap. A temporary index included new files without
changing the checkout's staging area. The older work accounts for most
of that reduction. See `audit8j.log` and `production-delta.json`.

**Concentration and coupling.** JS went from 60 to 72 C/C++ implementation
files. Their combined size went from 127,091 to 126,063 lines. The four
largest fell from 73,555 to 49,081 lines, or 57.9% to 38.9% of that
scope. `js_runtime.cpp` is still large at 24,223 lines. The JS interpreter
grew from 8,002 to 8,095. Some complexity moved into focused providers.

In the two release inventories, distinct function-to-target references
from `js_runtime.cpp` to `js_globals.cpp` dropped from 325 to 132. The
reverse direction dropped from 1,224 to 337. Counting every cross-file
reference of this kind in the JS graph, including data targets and new
owners, gives 9,003 → 9,390. These are distinct source and target symbol
pairs per file pair in `{audit,final}-release/parsed.json`. They do not
measure how often a call executes.

Direct quoted includes from JS sources increased from 888 to 1,030 as
providers split. Of those, JS-to-JS edges grew from 649 to 767. JS
includes into the runtime went from 130 to 148. Runtime includes
into JS fell from 29 to 27. Direct includes of `js_runtime_state.hpp`
dropped from six to zero in `lambda/runtime` and from three to zero in
the other affected host files. Within JS they rose from 23 to 25.
These are source edges, without transitive expansion or system headers.
The split reduces coupling to private state in common callers but increases
the total number of includes.

## Original review and proposal

The measurements, line references and intended changes from here on
describe the original control. The implementation report above supersedes
its status and the candidate estimates.

## What the current tree does

The [earlier unification design](../Lambda_Design_JS_Unified.md),
[interpreter alignment](JS_Interpreter_MVP_Alignment.md),
[call and ownership work](Lambda_Impl_JS2_Calls_Ownership.md) and
[helper audit](JS_MVP_Lmd_Runtime_Helper_Audit.md) explain prior decisions.
The evidence below comes from this revision. Older file maps predate the
move to `lambda/js/mir` and the split repositories.

| Area | Already shared | Remaining work |
|---|---|---|
| Execution | `EvalContext`, `RuntimeExecutionScope`, context capsules, activations, jobs, module registry | Reduce direct access to JS state during entry, cleanup and nested calls. Keep realm and checkpoint ordering explicit. |
| Compilation | `AstIndex`, `CompilerPassManager`, `FnPromotionCell` and `MirEmitter` | Replace repeated construction of source for hot continuations with checked index views. Keep JS inference and admission separate. |
| Values | `Item`, exact roots, scalar homes, shape transitions, array storage, numeric and UTF routines | Share argument and storage mechanics. Resolve JS coercion and property effects once before entering a primitive operation. |
| Builtins | `js_builtin_catalog.def`, typed call and construct entries, shared array, iterator and collection algorithms | Remove catalog-ID dispatch on invocation. Consolidate the remaining equivalent routines behind those entries. |

A classic script reaches [js_execution.cpp](../../lambda/js/js_execution.cpp)
and [js_interp_execute_script](../../lambda/js/js_interp.cpp#L7288).
The latter calls [mvp_lmd_interpreter_ops](../../lambda/js/mir/js_mir_dynamic.cpp#L511)
to obtain the ordinary realm operations. Direct evaluation and hosted calls
also use this family with different binding policies. The no-MIR profile in
[build_lambda_config.json](../../build_lambda_config.json#L1448) excludes
`js_mir_mir.cpp` while keeping runtime providers. Deleting everything named
`mvp_lmd_*` or moving the whole directory under a MIR build guard would
break interpreted execution. The previous MIR engine and separate native
interpreter path have already been retired.

### Where the structure is costly

The 60 `.c` and `.cpp` files under `lambda/js` total 127,091 physical lines
at the review commit. Four files contain 73,555 of them (57.9%). This
count excludes headers, generated table includes and JavaScript fixtures.
It describes concentration only. It cannot establish the **D8.6.4** delta.

| File | Lines | Example from the current source | First boundary to extract |
|---|---:|---|---|
| [js_runtime.cpp](../../lambda/js/js_runtime.cpp) | 33,004 | `js_get_key_core` spans 994 lines. `js_create_regex_impl` spans 940. | Ordinary property lookup, regexp construction, and call adapters as independent changes |
| [js_globals.cpp](../../lambda/js/js_globals.cpp) | 19,151 | `js_set_completion_with_key` spans 391 lines. `js_object_get_own_property_descriptor` spans 378. | Move descriptor and Set algorithms to the property owner. Keep publication in globals. |
| [js_mir_mir.cpp](../../lambda/js/mir/js_mir_mir.cpp) | 13,398 | `walk` spans 841 lines, `expression` 820 and `call` 767. | Separate plan building, expression/call lowering and unit compilation. Share emitter operations only where the proof agrees. |
| [js_interp.cpp](../../lambda/js/js_interp.cpp) | 8,002 | `js_interp_eval` spans 506 lines alongside admission, continuation compilation and module entry. | Move promotion policy and compilation requests out of the walker. |

The local Clang graph counts 325 distinct caller–target pairs from
`js_runtime.cpp` to `js_globals.cpp` and 1,224 in the other direction.
Examples include prototype lookup, descriptor queries, name creation and
error construction. These are static references, including overloads and
generated definitions. They do not measure call frequency. A direct include
scan of C/C++ source and headers in JS, runtime, DOM, Jube and `modules/`
found 63 users of `js_runtime.h` and 43 of `js_runtime_state.hpp`. The
latter includes six runtime and twelve DOM consumers. Measure dependencies
across replacement modules too, so renaming either file cannot improve the count.

<a id="measurements"></a>

## Release measurements

The table shows medians in milliseconds on macOS 15.5 arm64. Each tier
uses a fresh process for one warmup and five samples per fixture. Forced
tiers are diagnostic controls. A measured gap is a reason to investigate.
Only a paired run can establish an improvement.

| Fixture | AUTO execution | AST execution | MIR execution | AUTO wall | MIR wall |
|---|---:|---:|---:|---:|---:|
| `calls` | 175.915 | 769.008 | 2.342 | 182.407 | 9.697 |
| `map_iteration` | 108.883 | 108.671 | 1.074 | 115.427 | 12.628 |
| `dense_array` | 115.178 | 3,384.046 | 52.582 | 122.363 | 61.672 |
| `map_lookup` | 23.665 | 147.481 | 5.151 | 31.142 | 16.188 |
| `object_fields` | 23.748 | 190.852 | 0.316 | 30.595 | 6.643 |
| `object_retype` | 19.737 | 56.736 | 0.270 | 25.901 | 8.238 |
| `object_growth` | 14.722 | 13.760 | 1.842 | 20.820 | 11.133 |
| `object_delete` | 14.553 | 13.286 | 0.858 | 20.627 | 10.737 |
| `strings` | 5.797 | 3.975 | 0.078 | 11.332 | 6.715 |

[AST timing](../../lambda/js/js_execution.cpp#L154) includes promotion
during execution. [Forced MIR timing](../../lambda/js/mir/js_mir_mir.cpp#L12954)
starts after compilation. Wall time covers process launch through exit.
A separate trace enabled `LAMBDA_COMPILER_TIMING=1` without `--no-log`.
Use it for code shape, never for timing comparisons.

- **Calls.** `fib` is eligible and promotes. The AUTO satellite reports
  975 instructions, five roots and nine homes. The whole-unit version
  reports 80 instructions, zero roots and zero homes. The recorded link
  level was 1 for the satellite and 2 for the full unit. The
  [satellite cap](../../lambda/js/mir/js_mir_mir.cpp#L12317) is applied
  after MIR emission, so it cannot explain the instruction count difference.
  Measure its effect on native execution separately. The satellite accepts
  open inputs. Its [compiler setup](../../lambda/js/mir/js_mir_mir.cpp#L13115)
  enables BigInt, symbols, receiver and callback support. Inspect the direct
  recursive edges and boxing before assuming all of that machinery is
  necessary on a proven numeric path.
- **Iteration.** No satellite was emitted for `map_iteration` under defaults.
  The fixture calls `work` once. Its counted loops run 1,000 and 200 times.
  [The nested for-of path](../../lambda/js/js_interp.cpp#L4689) steps and
  binds each item without contributing to the outer handoff counter.
  Forcing an early function check produced `compound value or pattern`.
  Forced MIR has [direct pair binding](../../lambda/js/mir/js_mir_mir.cpp#L8969).
  The AST path already skips some iterator result objects. Measure the
  remaining pair arrays, binding work and environment clones separately.
- **Promotion cost.** In a separate seven-fixture AUTO probe, setting both
  `JS_FUNC_JIT_THRESHOLD` and `JS_LOOP_JIT_THRESHOLD` to 1 changed
  `object_fields` from 23.428 to 2.652 ms. `calls` changed from 173.416
  to 172.178 and `map_iteration` from 107.947 to 108.111. Deferring both
  counters to 100,000,000 improved `strings` from 5.621 to 3.780 ms.
  These are combined sensitivity checks. Keep defaults unchanged while
  isolating each cause. Include short scripts in every comparison.

### Reproduction

Use the release compilation target with an isolated output to leave the
normal host untouched. From the repository root, for example

```sh
out=temp/js-runtime-unification
mkdir -p "$out"
make build-lambda-split SPLIT_PROFILE=release SPLIT_OUTPUT="$out/lambda.exe" JOBS=8
python3 utils/check_host_exports.py --host "$out/lambda.exe"
JS_EXEC_BACKEND=auto JS_MIR_INTERP=0 "$out/lambda.exe" js --no-log --timing \
  -p "$(cat test/benchmark/js_mvp_lmd/calls.js)"
```

Build SHA-256 was `4cb15f06535e4a77be0dd2ddc0606c50774dee9b7c01bfda50dd056226da903c`.
The debug marker check in [Developer Guide §7](../../doc/dev/Developer_Guide.md#73-build-gotchas)
found zero matches. Clear inherited `JS_*` and `LAMBDA_*` overrides before
setting the explicit mode. Use the six `oracles` in
[objects.py](../../test/benchmark/js_mvp_lmd/objects.py) and the
`dense_array`, `calls` and `strings` expectations from
[run.py](../../test/benchmark/js_mvp_lmd/run.py). The long `numeric` case
was outside this screen. Rotate `auto, mir, ast` by fixture and round.
Require exit zero, the expected printed number and a `__TIMING__` record.
Take the median of each column independently. Local scripts and raw records
in `temp/js-runtime-unification/` are `bench.py`, `cases.json`,
`threshold.py`, `threshold.json`, `jsdiag.log` and `jsprobe.log`.
The two fixture files supply oracles only. The former comparison runner
still references pre-split paths and treats the old MVP and JS entry modes
as separate engines.

<a id="sequence"></a>

## Implementation sequence

Land each row in reversible changes. Keep a replacement and retirement
together when migrating a caller. Test fixtures can precede that change.
A later row can start once its stated inputs exist.

| Stage | Requires | Reviewable result |
|---|---|---|
| [1](#inventory) | Current revision | Reproducible inventories, negative checks and first safe deletions |
| [2](#callables) | 1 | Direct intrinsic targets, callable census green before file moves |
| [3](#arguments) | 1–2 | Shared rooted arguments and a narrower host boundary |
| [4](#promotion) | 3 | Better hot code and less repeated compiler work |
| [5](#properties) | 2–3 | One JS property decision per operation over Lambda storage |
| [6](#collections) | 3, 5 | Shared collection mechanics and faster iteration |
| [7](#primitives) | 2–3 | Shared primitive operations and independent builtin modules |
| [8](#lifecycle) | 4–7 | Explicit lifecycle ownership, remaining deletions and full qualification |

<a id="inventory"></a>

### 1. Make the audit reliable and retire proven leftovers

1. Correct [js_runtime_helper_audit.py](../../utils/js_runtime_helper_audit.py)
   using [split_paths.py](../../utils/split_paths.py). Enumerate configured
   Input and Radiant roots, Lambda, modules and the three test roots.
   Include the owner-built ThorVG headers and use a C++ inventory that runs
   without a separately installed Lambda grammar. Fail on missing sources
   or Clang errors. Fingerprint the active include roots and profile.
2. Model formatted MIR import families, macro expansions, overload signatures,
   callback tables, Jube exports and no-JS stubs explicitly. Test that a
   generated bridge survives and that an unused registry-only symbol is
   still reported. Check debug, release, no-MIR and headless configurations.
3. Fix [test discovery](../../utils/check_js_node_test_separation.py#L36)
   to skip installed dependency trees. The 40 observed reports all came
   from untracked `node_modules` files, 38 under React and two under Hotwire.
   Add controls for both an authored untracked Node import and a dependency.
   Keep every authored file under inspection. Also report unexpected
   module images separately from built, declared modules. Preserve the
   all-images audit and qualify a clean build against the export list.
   Never expand the allowlist to satisfy retired binaries.
4. Save the manifest, dependencies, exports, output hashes, compiler timing
   coverage and reference counts. Use the [paired runner](../../test/benchmark/run_paired_benchmarks.py)
   for longer JS workloads. Extend existing tooling for the nine small
   cases above, with a binary override and separate wall and execution
   times. Do not depend on the absent `test/js_runtime_bench/` directory.

<a id="retirement"></a>

#### Retirement decisions

The unmodified audit failed at the old `lib` root. A local, uncommitted
analysis copy with the path, include and grammar corrections reported
4,658 production-referenced functions, 31 for review, 14 test-only,
20 conditional and one unparsed definition. It had zero Clang diagnostics.
See `audit_split.py`, `cpp.yml` and `split/{audit.json,functions.tsv}`
under the evidence directory. The graph cannot authorize deletion by itself.

| Disposition | Evidence and required action |
|---|---|
| Remove directly | Replace the three [local name macros](../../lambda/js/js_runtime.cpp#L125) with `js_name_item`, including async hooks and compile-cache users. Drop the unused local declaration of `js_map_shape_lookup_ext` in [lambda-mem.cpp](../../lambda/runtime/lambda-mem.cpp#L236). Retain its live definition. |
| First two removal candidates | `js_setTimeout_args` and `js_setInterval_args` have declarations, forwarding bodies and registry rows. The [native timer adapter](../../lambda/js/js_runtime.cpp#L9303) and [MIR host](../../lambda/js/mir/js_mir_host.cpp#L236) call `js_schedule_timer`. Verify generated names and archived imports. Then remove the two rows, declarations and `JS_TIMER_FORWARD_ARGS` together. Test extra arguments, cancellation and nested callback GC. |
| Two API candidates | `js_throw_invalid_arg_value` and `js_throw_out_of_range` have `LAMBDA_RT_API` declarations but no located callers or Jube allowlist entries. Check static consumers, built modules and all platforms before removing declarations and definitions. Preserve the live type-error formatter. |
| Eighteen overload candidates | Twelve `js_install_native_constructor` and six `js_new_distinct_native_constructor` signatures were unreached for arities 3–8. Verify by signature across profiles. Narrow only the constructor installer expansion if proven. Shared factory, function, method and export arities have different users. |
| Keep all nine export bridges | [em_js_export_call](../../lambda/runtime/mir_function_value.hpp#L99) constructs `js_call_export_%d_into` for 0–8 arguments. Exercise both endpoints and a wide return from Lambda interpreter and JIT. A literal search misses this ABI. |
| Keep outside the deletion set | Fourteen test-only entries include preamble and realm contracts. Conditional definitions need their owning builds. `PollScope` at [js_dom_realm.cpp](../../lambda/js/js_dom_realm.cpp#L1162) is a local lifetime guard. Keep required RegExp legacy properties, Test262 support and no-JS stubs. |

Retire stale header declarations, import rows, stubs, flags and obsolete
build entries in the same change as each proven deletion. Verify no stale
references remain in emitted code, host exports or modules. Maintain
**D9.4.2** and **D9.4.6**. When an active consumer is found, retain the
entry and record the edge in the audit.

<a id="callables"></a>

### 2. Resolve builtin behavior when creating the callable

**First runtime change.** `make test-js-callable-catalog` reports 38 cases
against a limit of zero. The [check](../../utils/js_callable_census.py#L305)
looks in `js_runtime.cpp` for this metric and also reads a retired lowering
filename. A file move could hide the violation. Update the inventory to
follow active sources before moving any implementation. Count semantic
selection separately from metadata publication and compile-time lowering.
Test a misplaced dispatcher and a missing input path. Keep the zero limit.

- Start with [Math](../../lambda/js/js_runtime.cpp#L26287). The 34 labels
  include eight boxed Lambda operations, twelve unary math functions and
  fourteen other cases. Bind typed targets from
  [the existing catalog](../../lambda/js/js_builtin_catalog.hpp#L180).
  Reuse the current Lambda math functions on admitted numeric inputs.
  JS still owns ordered conversions, arity, reentry, NaN, signed zero,
  infinities and each realm's randomness. Remove both unary switches and
  the remaining per-call ID switch. Migrate [math_call](../../lambda/js/mir/js_mir_program.cpp#L442)
  in the same slice. An immutable operation pointer may select the adapter
  at creation under **D7.2.2**.
- Bind `copyWithin`, `toSorted`, `toSpliced` and `with` directly to the
  existing generic algorithms. Remove the four runtime labels and the
  parallel [method-number table](../../lambda/js/mir/js_mir_arrays.cpp#L229).
  Keep the receiver, species, callback and result-home contracts intact.
- Review the other 35 **lines** matching `case JS_BUILTIN_` in
  `js_mir_library.cpp`, `js_mir_generators.cpp` and `js_mir_regexp.cpp`.
  Some lines carry several labels. Distinguish installation metadata from
  invocation, including ID comparisons outside switches. Replace invocation
  decisions only. Keep constructor capabilities and aliases in the catalog.

**Exit.** Zero invocation-time catalog selections found by the expanded
check and manual review. Run callable, exception, detached-method, alias,
prototype override, cross-realm, Math and array tests in each tier. Compare
builtin-heavy release cases and confirm there is no new indirect lookup
per invocation. Only then split the files.

<a id="arguments"></a>

### 3. Share argument storage and isolate host entry points

Start at [js_prepare_owned_argument_span](../../lambda/js/js_runtime.cpp#L12635)
and [InterpArgumentRoots](../../lambda/runtime/interp.cpp#L745).
The JS helper already centralizes copying, but eight callers repeat the
reserve-or-borrow decision. Lambda already borrows interpreter scratch
and falls back to [RootSpan](../../lambda/runtime/lambda-root-frame.hpp#L59).

1. Extract the common bounded span operation beside `RootSpan`. Use a
   frame-owned range when the caller proves its lifetime. Otherwise
   reserve once, copy once and release at the existing activation boundary.
   Count zero-length, borrowed and copied arguments separately. Validate
   provenance in debug builds. Keep Lambda scratch selection in the Lambda
   walker and JS receiver, spread, bound argument order and `newTarget` in JS.
2. Migrate the JS call and construct entry points plus the Lambda dynamic
   bridge. Retire the repeated setup and the old JS helper when the last
   caller moves. Keep the direct Lambda operand ABI (**D7.4.2**) and
   companion results (**D6.2.1**). A root slot and the payload of a wide
   scalar serve different purposes. Preserve destination-owned homes and
   the conservative JS return path under **D6.2.2–D6.2.3** and **DO24**.
3. Group call and construct adapters with [js_runtime_function.cpp](../../lambda/js/js_runtime_function.cpp)
   and the existing `js_function.hpp`. Separate the narrow C declarations
   needed by [interp.cpp](../../lambda/runtime/interp.cpp#L2721),
   [lambda-mem.cpp](../../lambda/runtime/lambda-mem.cpp#L44) and the
   registry from C++ internals. Move declarations once, without a parallel
   forwarder API. Check `no_js_stubs.cpp` and built Node modules.
4. Route realm entry, callback scope and suspension through the existing
   `RuntimeExecutionScope`, `JsOwnedCallActivation` and
   [activation hooks](../../lambda/runtime/activation.cpp). Review each
   save/restore pair before merging. Distinct nested and root turns retain
   their current timing and queue ownership.

**Exit.** Assert one copy at most for an unrooted contiguous argument span
and none for a proven borrowed one. Bound concatenation and actual
conversions are separate work. Exercise zero, fixed, spread and reentrant
calls, proxy construction, throws, generators and async resumes. Run
`CallerResultHomeRetiresCalleeNumberTemporaries` and
`EscapedNumericReceiversOwnTheirScalarHomes` with collection and poisoning.
No raw stack scanning, pending flags or result-home elision
(**D6.3.1–D6.3.6**, **D7.4.3**).

<a id="promotion"></a>

### 4. Improve AUTO code using the existing compiler

Split this stage into independently measured changes. Use
[Lambda's promotion path](../../lambda/runtime/interp.cpp#L8434),
[JS admission](../../lambda/js/js_interp.cpp#L6033) and the common
`FnPromotionCell`. Share saturating counters, state transitions, checked
publication and failure cleanup where their contracts agree. Keep separate
admission proofs, threshold parsing and live-value mapping. The two
languages currently accept different threshold ranges and have different
loop defaults. Preserve both.

**4a. Specialize proven recursive edges first.** Inspect the finalized
`fib` dumps for generic arithmetic, recursive dispatch, boxing, safepoints
and homes. Compare the existing whole-unit numeric plan to the satellite
plan using the same source definition. Reuse [Lambda's plan facts](../../lambda/runtime/mir/mir_plan.cpp)
for effects, representation and ranges where proven equivalent. Reuse
[MirEmitter](../../lambda/runtime/mir_emitter_shared.hpp) for calls,
roots and scalar returns. Keep the JS boxed entry. An internal numeric
edge needs proof or guards for input representation, binding identity,
effects and JS overflow behavior. On a miss invoke the ordinary semantic
operation with evaluated operands. Never restart a function after effects.
Check replaced bindings, recursion depth, fractions, NaN, signed zero,
BigInt, object coercion, throws and live module imports. Compare against
the 975-instruction case and neighboring non-recursive calls.

**4b. Eliminate repeated compilation work.** The current
[loop handoff](../../lambda/js/js_interp.cpp#L6325) copies the original
source and adds a function. [The loop compiler](../../lambda/js/mir/js_mir_mir.cpp#L13177)
parses that source, searches for the synthetic name, and calls
[the function compiler](../../lambda/js/mir/js_mir_mir.cpp#L13024).
The latter walks the function set, builds dependency declarations and
compiles another source slice. That first copy scales with the whole file.

- First measure copied bytes, index visits, frontend invocations, pass
  times and emitted functions on identical loops in small and large files.
  This is a scaling hypothesis. The small trace spends more time in
  code generation than in parsing.
- Feed the existing pass manager an immutable selection of original
  function, referenced bindings, loop ordinal and live inputs from
  `AstIndex`. Begin with closed functions, then eligible loop tails.
  Keep compiler scratch in the compilation unit. Preserve the original
  script's ownership, module goal, strictness, source locations and closure
  identity. Prove any compiler mutation is private before reusing a tree.
  If a separate unit is required, copy only the selected facts and rebuild
  affected indexes (**D8.2.4–D8.2.6**).
- Retire the replaced text assembly, global-name rediscovery and preparatory
  parse as each supported form migrates. Keep unsupported definitions in
  the AST through normal admission. No mixed-environment bridge, duplicate
  declarations, source replay or dynamic compilation of `eval`
  (**D8.3.2**, **D8.4.2–D8.4.5**).

**4c. Separate compilation modules at the migrated boundaries.** Keep
planning, lowering and executable lifetime in distinct translation units
under `lambda/js/mir`. The JS-specific `LmdValue` carries ranges, literals
and numeric presence. Move common conversion and liveness to the shared
emitter only where two emitters need the same operation. Keep JS semantic
coercion explicit (**D2.3.4–D2.3.5**). Keep the shared pass schedule.

**Exit.** No extra full-script parse for a migrated handoff. Both hot
and cold results must improve or remain within the agreed noise band.
Check direct and indirect recursion, forced rejection, captured variables,
TDZ, changed live-in kinds, class methods and generator instance identity
in [the interpreter suite](../../test/test_js_script_gtest.cpp). Evaluate
threshold tuning last with a single parameter varied at a time.

<a id="properties"></a>

### 5. One JavaScript property decision over Lambda shapes

Start with ordinary own data reads, then writes, then descriptors. Today
[js_props.cpp](../../lambda/js/js_props.cpp#L213),
[js_get_key_core](../../lambda/js/js_runtime.cpp#L4411),
[js_set_completion_with_key](../../lambda/js/js_globals.cpp#L6739) and
[the MIR runtime](../../lambda/js/mir/js_mir_objects.cpp#L749) overlap in
key classification, field checks and dispatch.

1. Use the existing key lanes and `js_property_name_to_array_index` /
   `js_property_key_to_array_index`. Replace `js_parse_array_index`,
   `js_array_parse_index_name` and `js_array_key_is_index` where only
   output width and failure convention differ. Keep canonical numeric
   index strings for typed arrays distinct. Convert a user key once.
2. Extend the existing own-slot result for present data, accessor, missing
   and an operation requiring the full algorithm. Preserve explicit
   exceptions. Use Lambda's `map_shape_field_to_item`,
   [map_shape_set_resolved](../../lambda/runtime/lambda-eval.cpp#L15655)
   and transition tree for validated storage. Do not cache a raw field
   pointer, data address or stale descriptor across a getter, proxy,
   collecting allocation or shape change.
3. Let the JS property owner handle inherited receivers, accessors,
   deletion, attribute compatibility and enumeration. Migrate both
   descriptor paths field by field. Preserve symbols, private identity,
   prototype order, strict failures and exotic operations. Keep host
   adapters only where the ABI or backing differs. Remove replaced reads,
   walks and mutation branches in the same patch.
4. Move descriptor handling from `js_globals.cpp` into `js_props.cpp` and
   `js_property_attrs.cpp` by responsibility. Give remaining object
   operations a focused module. Globals should install the callable and
   hold realm data. Move direct consumers to focused declarations.

**Exit.** Count key conversions, own probes, shape transitions and
generic misses. A stable own hit should perform one lookup, with zero
additional allocations. Check missing versus present `undefined`,
accessor reentry, quiet and throwing writes, proxy traps, deletes,
retyping, index limits, CSS/DOM host objects and frozen arrays. Guarded
MIR misses must reach the same operation (**D3.1.5**, **D3.4.3**,
**D3.4.7**, **D7.4.1**). Compare all four object fixtures.

<a id="collections"></a>

### 6. Share collection storage operations and speed up iteration

**Arrays.** Compare [js_array_store_owned](../../lambda/js/js_runtime.cpp#L778),
[array_store_owned](../../lambda/js/mir/js_mir_runtime.cpp#L580) and
[collection_runtime.cpp](../../lambda/runtime/collection_runtime.cpp#L41).
The first grows through `expand_list` and calls `array_set`. The second
adopts a scalar before growth, can repack retired homes, and reserves
through `array_reserve_append_slots`. The runtime also reaches back into JS
to unlink externally owned buffers.

- Give Lambda's collection runtime one checked operation to reserve a
  boxed destination and store an already resolved value. Use its existing
  capacity, scalar-tail relocation and `array_set` helpers. Preserve an
  allocation-free existing-slot path. Return a checked status to both JS
  adapters. Verify the owner and value survive growth even when the value
  points into that same array. Publish length after initialization.
- Keep JS holes, indexed prototype checks, sparse policy, numeric lane
  conversion and writable-length decisions outside the storage operation.
  Distinguish arena, GC and external buffers. Test exactly-once unlink on
  conversion, GC and shutdown before removing the duplicate reserve loops.
  Preserve the ordinary Lambda and UI collection paths (**D3.2.1–D3.2.2**,
  **D5.5.2**, **D6.1.3**).

**Maps and sets.** [NativeCollectionData](../../lambda/runtime/native_collection.cpp)
owns linked entries including weak references. Lambda also uses it for
owner associations. [OrderedMap](../../lambda/js/mir/js_mir_objects.cpp#L1366)
has indexed slots, tombstones and live cursors. GC traces them differently.
Keep both physical representations until liveness and performance evidence
justifies changing one. Unify equivalent operations in this order.

1. Compare `js_same_value_zero`, `mvp_lmd_same_value_zero` and native
   hash/equality for packed integers, wide integers, doubles, signed zeros,
   NaNs, strings, BigInt and identity keys. They currently recognize
   different numeric carriers. Share normalization only on the common
   domain. Test equality implies equal hashes within each store.
2. Reuse `JsCollectionStorageOps` for the existing collection algorithms.
   Keep a direct path for proven builtins. Preserve the current Map/Set
   order and weak collection tracing. Remove repeated storage walks when
   the common cursor supplies the same invalidation and deletion behavior.
3. For [map iteration](../../lambda/js/mir/js_mir_generators.cpp#L360),
   measure pair allocations in `mvp_lmd_map_entry` and interpreter binding
   cost. Extend the existing `sequence_next_value` path for immediately
   destructured pairs only when the iterator, cached next, array iterator
   and binding pattern prove the pair unobservable. Read into two rooted
   values. Decide before advancing the cursor. A failed guard must never
   consume an entry twice. Retain fresh pairs for public `next()`, observable
   patterns, proxies, overridden iterators and custom close handlers.
4. Separately evaluate counting valid nested iterator work toward an
   enclosing loop head. Handoff only at a proven resumable head. Never
   transfer a partially consumed iterator or relax capture admission to
   improve the benchmark (**D8.3.2**, **D8.4.5**).

**Exit.** Compare `dense_array`, `map_lookup`, `map_iteration` and
mutation-heavy controls. Report allocation, repack, probe and promotion
counts. Cover delete/reinsert, clear during iteration, abrupt completion,
custom iteration, retained entries and collection during callbacks.
Re-run [the iterator alignment cases](JS_Interpreter_MVP_Alignment.md)
including the already optimized result-object path.

<a id="primitives"></a>

### 7. Consolidate primitive operations and separate builtin families

- [js_runtime_value.cpp](../../lambda/js/js_runtime_value.cpp#L140) and
  [js_mir_runtime.cpp](../../lambda/js/mir/js_mir_runtime.cpp#L125) both
  cover numeric conversion. Start by sending finite formatting and special
  values through `js_double_to_string`, retaining the single-digit fast
  path. It already uses Lambda's `lambda_finite_double_to_shortest`.
  Compare full-string and prefix parsing, radix rounding, whitespace,
  infinities and malformed input before consolidating each shared step.
  Keep object conversion and explicit BigInt conversion with JS.
- Route both truth tests to a single JS primitive kernel with the required
  ABI result width. Test `undefined`, null, both numeric zeroes, NaN, BigInt,
  empty strings and abrupt completions. Lambda's **S3.1v2** makes ordinary
  numbers truthy. JS must retain its own truth and coercion semantics
  (**S1.11**, **D1.3**, **D2.3.5**, **D8.4.4**).
- Reuse the existing UTF-16 length, substring and iterator helpers and
  [shared UTF routines](../../lambda-input/lib/utf.h). Preserve JS code
  units, lone surrogates, empty matches and callback order. Keep ordinary
  string operations separate from RegExp dispatch. Place construction and
  flags with [js_regexp_compile.cpp](../../lambda/js/js_regexp_compile.cpp)
  where lifetimes agree. Keep capture state and replacement behavior with
  the owning realm. Preserve both regular expression engines and the
  router. Add no second compilation cache.
- Extract the remaining Intl, Date and host installation groups by owner
  after their dependencies have moved. Keep generated data intact.
  Retire superseded local parsers, key aliases, wrappers and declarations
  as their last callers migrate. Do not count movement as simplification.

**Exit.** Differentially check coercion order, primitive values, thrown
values and realm identity across AST, AUTO, MIR and dynamic source.
Use the coercion and regex GTests, existing JS files, Test262 and text
workloads. Track transient bytes and conversion counts alongside latency.

<a id="lifecycle"></a>

### 8. Finish the lifecycle split and close out retired code

The remaining boundary is mostly ownership. Keep Lambda in charge of
context, scheduling, module identity, memory and root lifetime. Keep JS
in charge of realms, binding semantics, microtask checkpoints and host
policy. The following changes reduce how much either side must know.

| Owner | Work and retirement |
|---|---|
| [runtime-state.h](../../lambda/runtime/runtime-state.h#L48) and [context_capsule.cpp](../../lambda/runtime/context_capsule.cpp) | Replace direct JS state access in common runners with the existing context entry and lifecycle operations. Preserve thread handoff, nested activation and recovery. Remove redundant JS state includes and manual forward declarations as consumers migrate. |
| [js_runtime_state.cpp](../../lambda/js/js_runtime_state.cpp#L1520) | Pair init, partial batch reset, full reset, trace and destroy by owner for realm, promises, modules and host state. Use the current capsule and ambient hooks. Preserve reset ordering, retained Input arena and precisely traced persistent state. Delete parallel reset lists after proving repeated fresh and reused contexts agree. |
| [js_execution.cpp](../../lambda/js/js_execution.cpp#L97) and [js_event_loop.cpp](../../lambda/js/js_event_loop.cpp) | Separate outer-turn setup, script evaluation, completion publication and job draining. Document which entry may drain and who owns its error. Verify one checkpoint per required turn, including timers and top-level await. Keep the existing scheduler and queue. |
| [js_source_module.cpp](../../lambda/js/js_source_module.cpp#L102) and [module_registry.cpp](../../lambda/runtime/module_registry.cpp) | Preserve namespace publication, hoisting, live reads, cycles and `.ls` crossings. Share lookup and ownership through existing descriptors. Keep CJS and ES evaluation policy distinct. Delete duplicate adapter state only after cold, warm and failed-load tests agree. |
| [js_mir_program.cpp](../../lambda/js/mir/js_mir_program.cpp) and [js_mir_dynamic.cpp](../../lambda/js/mir/js_mir_dynamic.cpp) | Expose runtime operations used by the AST through small runtime headers. Keep compiler planning and machine code in compiler-only units. Move a provider only with its consumers, removing the former definition. Build no-MIR after each change. |
| DOM and Jube | Move host-specific implementation behind the existing adapters. Keep public exports allowlisted, refresh consumers of changed headers, and preserve profiles without JS or DOM. No change to package or demo runtime paths. |

These boundaries follow **D6.4.1–D6.4.4**, **D7.5.1–D7.5.3**,
**D8.4.3–D8.4.6**, **D8.5.1**, **D9.1.1v4**, **D9.1.3v2**,
**D9.3.6v2**, **D9.4.1–D9.4.2**, **D9.4.6** and **D9.5.1–D9.5.2**.
Do not move new runtime dependencies into Input or Radiant.

**Exit.** Rebuild every affected host and module. Compare fresh process,
repeated realm, reused batch and worker results. Verify no cross-realm
handles, retained roots, duplicate jobs or live stale module state after
reset. Re-run the inventory and publish the removed symbols, surviving
consumers and before/after include edges.

<a id="validation"></a>

## Validation and rollout

### Correctness

| When | Checks |
|---|---|
| Before changing runtime code | Record the four [open issues](../Lambda_Issue_Ledger.md#js-callable-census-20261225) and current failure sets. Run `make test-js-callable-catalog`, `make test-js-exception-catalog`, `make test-js-node-test-separation` and `make test-js-parity-runner` independently. |
| Each migrated operation | Add a failing behavioral or structural regression before replacement. Run the corresponding [JS suites](../../test/README.md), `make test-js-parity SUITE=targeted` and focused forced-GC runs. Require nonempty selections. Exercise AST, MIR and AUTO, dynamic source where applicable, and both sides of every guard. |
| Calls, storage or activation | Run `make test-gc-rooting-core`, `make test-mir-gc-stress` and affected fixtures with `LAMBDA_GC_FORCE_EVERY=1` and `LAMBDA_GC_POISON_FREED=1`. Compare ordinary and stressed output byte for byte. Include collection during argument conversion, getters, iteration, suspension and teardown. |
| Compiler or ABI | Run `test_js_mir_emission_gtest`, `test_mir_ratchet_gtest`, `make test-js-opt` and JS/TS import fixtures. Build `make build-cli`, `make build-headless` and `make build-nomir`. Verify interpreted classes, modules and dynamic source with no MIR. Rebuild Node modules and run `make check-host-exports` and `make node-baseline`. |
| Milestone and final | Run `make test-lambda-baseline`, `make test262-baseline` and `make test-js-parity`. Full parity covers AST/MIR baselines and the three-tier focused contracts. Run `make test-radiant-baseline` for the final host and after DOM or lifecycle changes. Check the actual test inventory, skips and partial results. |

Run build-changing targets serially. They may replace `lambda.exe`.
Keep isolated release artifacts for performance runs. No weakened Test262
runner, changed expected output, removed case or raised tolerance may
count as a repair. A new crash, wrong answer, missing case or unstable
result blocks the affected change. Preserve its reproduction and continue
independent slices.

### Performance and deletion accounting

- **Runtime proposal.** Compare control and candidate from the same source
  boundary, build flags, architecture and fixture hashes. Rotate order,
  use at least seven fresh pairs after warmup, verify every result, and
  report paired medians, spread, wall time and execution time separately.
  Aim for at least 20% lower AUTO execution time on each of `calls` and
  `map_iteration`, and 10% on `object_fields` and `map_lookup`. Treat these
  as planning targets. Repeat any apparent slowdown beyond 3% on substantive
  cases or outside control variation. For sub-millisecond cases report
  absolute deltas and larger repeated workloads.
- **Representative controls.** Include cold small scripts, retained module
  loads, JS/TS imports, a DOM page, Node callbacks and the paired
  `richards`, `deltablue`, `splay`, `nbody` and `binarytrees` workloads.
  Compare peak memory, GC activity, exact-root high water and allocation
  counts in separate diagnostic runs. Measure both languages when changing
  a shared operation. Reject a speedup that depends on skipped work,
  an altered observable result, or a reproducible regression elsewhere.
- **Compiler accounting.** For the broader **D8.6.4** consolidation, use
  [the fixed manifest protocol](../Lambda_Design_Unified_AST.md#57-compiler-time-observability-is-part-of-the-compiler-contract)
  with paired Lambda and JS compiler timing records, one warmup and five
  measured release runs. Sum `build_transpile_us` per run and compare
  medians against the designated historical control. Require complete
  matching manifests, exclude cache hits, and record finalized MIR volume.
  The formal exit criteria are 2,000 net lines removed, 10% lower Lambda
  compile time and 20% lower JS compile time. These are project-wide
  criteria. This review did not requalify them or set a new anchor.
  Keep the separate zero-slack emission budgets and dynamic liveness
  checks (**D8.6.1–D8.6.3**).
- **Per change.** Record removed/added production lines across both
  directories including new shared files, functions and dispatch branches
  retired, direct dependencies and tested profiles. Credit no moves,
  formatting, deleted comments, generated expansion or test deletions.
  Record performance changes against the immediate control as well as
  the original baseline. If a change fails its tests or cost comparison,
  revert that slice as a unit. Do not leave a selectable legacy engine,
  duplicate production algorithm or permanent migration flag behind.
