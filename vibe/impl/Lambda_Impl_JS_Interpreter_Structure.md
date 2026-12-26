# LambdaJS interpreter structure and performance

## Current checkpoint

**2026-12-26, complete.** The main checkout started clean at
`master` `e2dd141b0`, Input `3b267f7`, Radiant `289412d` and test
data `ab8ffa0d9` on macOS arm64. The interpreter was 8,095 lines.
This pass follows [runtime unification](Lambda_Impl_JS_Runtime_Unification.md)
and the earlier [activation planning](JS_Interpreter_MVP_Alignment.md).

The goal was to simplify and speed up the T0 walker. Lambda and JS
retain separate language semantics on the shared runtime
(**D8.4.1–D8.4.6**). The AUTO policy, MIR admission, dynamic source,
live bindings and suspension behavior stay in place. The walker uses
exact roots and destination-owned scalar homes (**D6.2.1–D6.2.3**,
**D6.3.3**) and immutable plan facts (**D7.4.1**, **D8.2.4**).

The uncommitted implementation is complete on the main checkout.
The release (`ccb90340b425…`) and debug builds include the consolidated
closure factory. Both AST and MIR passed the pinned 40,261 Test262
cases and 584 JS files. All 39 focused checks, forced collection and
no-MIR tests passed. Radiant passed. The only Lambda failure is
[RI-377](../Radiant_Issue_Ledger.md#ri-377), reproduced byte for byte
on the original release. Details are in [verification](#verification).
Local evidence is under `temp/js-interpreter/`.

The [paired release comparison](#release-comparison) measured
31.1% less execution time on the 12 forced-AST kernels and 5.9% less
on four Are We Fast Yet programs. This closes the interpreter pass.
The outstanding PDF review belongs to Radiant.

## Implementation sequence

1. Establish checked forced-AST release controls. Include lexical
   captures, numeric work, calls, arrays, properties and iteration.
2. Separate interpreter entry, module loading, admission and promotion
   from execution. Give the interpreter one private frame contract.
   Retire the operation-name macros and obsolete entry paths.
3. Organize scope lookup, dynamic source, reference and pattern handling.
   Resolve safe local references once. Preserve dynamic scope precedence,
   temporal dead zones, const, name inference and callback order.
4. Separate expression dispatch from compound operations. Consolidate
   statement completions, loop heads, labels and iterator close rules.
5. Consolidate call preparation, closure creation, generator and async
   entry. Reuse checked Lambda root-window machinery where lifetimes
   agree. Keep receiver, parameter, argument and resume policy in JS.
6. Compare paired releases. Exercise forced AST, AUTO, MIR, no-MIR,
   collection and poisoning, the JS suites and the shared-runtime gates.
   Record open failures and remove superseded helpers with their callers.

## Where to make changes

[The public entry API](../../lambda/js/js_interp.hpp) stays small.
[The walker contract](../../lambda/js/js_interp_internal.hpp) contains
frame, reference, completion and environment ownership and the private
interfaces between these files. The nine implementation files and this
header total 7,938 lines. The largest implementation file is 1,364 lines.

| Responsibility | Implementation |
|---|---|
| Script preparation, evaluation, module linking and export publication (**D8.4.6**) | [js_interp.cpp](../../lambda/js/js_interp.cpp) |
| Lexical scope, parameter aliases, declarations, imports and environment cells | [js_interp_bindings.cpp](../../lambda/js/js_interp_bindings.cpp) |
| Direct eval, declaration conflicts, and access to the caller's live cells (**D8.4.3**) | [js_interp_dynamic.cpp](../../lambda/js/js_interp_dynamic.cpp) |
| Reference evaluation and expression dispatch, with individual handlers for literals, unary, binary, assignment, arrays and objects | [js_interp_expr.cpp](../../lambda/js/js_interp_expr.cpp) |
| Destructuring, statements, control transfer, exceptions and iterator closing | [js_interp_stmt.cpp](../../lambda/js/js_interp_stmt.cpp) |
| Receiver resolution, call and construct expressions, optional chains and templates | [js_interp_invoke.cpp](../../lambda/js/js_interp_invoke.cpp) |
| Closure creation, function entry, parameters, ordinary and suspended bodies | [js_interp_function.cpp](../../lambda/js/js_interp_function.cpp) |
| Class construction, fields, methods, private names and static initialization | [js_interp_class.cpp](../../lambda/js/js_interp_class.cpp) |
| Coverage checks, parameter proofs, promotion and loop continuations (**D8.4.2**, **D8.4.5**) | [js_interp_plan.cpp](../../lambda/js/js_interp_plan.cpp) |

### Ownership and reuse

* **D6.3.3, D8.4.1.** Lambda and LambdaJS share [ScratchSpan](../../lambda/runtime/interp_scratch.hpp)
  and [ArgumentSpan](../../lambda/runtime/lambda-root-frame.hpp).
  The [JS activation scan](../../lambda/js/js_ast_children.cpp) accounts
  for nested binary operands and known argument counts in its existing
  256-slot limit. A borrow checks capacity, clears released slots and
  restores the previous top in stack order. Unplanned calls keep their
  own exact roots. Calls with spread or observable argument objects still
  materialize them. Lambda retains its own binding and call semantics.
* **D6.2.2, D6.3.3, D8.4.3–D8.4.4.** A direct local reference holds
  the live environment or activation and an index. It never caches the
  current value at an AST site. Numeric updates and compound operations
  can use the shared JS arithmetic helpers after checking the owner,
  mutability and Number representation. Postfix preserves the old
  Number. Compound operations copy its payload before evaluating the
  right operand once. If coercion becomes observable, the operation
  continues with that evaluated operand. TDZ, const, BigInt, mapped
  parameters, object environments, modules and dynamic names keep
  their checked behavior. Failed reads and failed ToNumeric now stop
  immediately.
* **D7.4.1, D8.2.4, D8.4.5.** One definition-level parameter proof
  covers the restricted self-recursive Number expression already
  understood by the promotion planner. T0 checks the live callee,
  module, argument count, numeric types and scope before borrowing.
  A rebound name or mismatched call uses an ordinary activation.
  The walker still evaluates the expression and dispatches each call.
  No tier threshold or compiled eligibility rule changed.
* **D6.1.1v3, D6.3.3.** A single rooted chain holds parameters, separate
  body variables when required, and lexical declarations. Closures see
  the same records after suspension. Generator defaults run on the
  original argument span before the prototype lookup. Async functions
  take a stable copy on their own activation and release the packed
  arguments after binding. Both enter the same suspended body with the
  caller's realm, source origin and captured `with` chain.
* **D8.4.4–D8.4.5.** One loop cursor runs `for`, `while` and `do…while`.
  A captured `for` binding gets a new record before the first test and
  before each update. Only a matching continue re-enters the loop.
  Iterator close preserves an existing throw through synchronous return
  or asynchronous rejection. Handoff stays at an eligible loop test.

### Retired paths

The operation-name macros, error forwarding helpers, call-return and
array-pattern macros, duplicated block entry, repeated loop bodies and
unreachable `typeof` lookup are gone. One AST body adapter replaces the
three equivalent entries in [js_runtime.cpp](../../lambda/js/js_runtime.cpp).
The internal AST entry no longer accepts an unused result-home argument.
The native call ABI still owns return publication (**D6.2.1–D6.2.3**).
The [suspended activation](../../lambda/runtime/suspended_activation.hpp)
no longer stores a separate parameter-record root or initialization flag.
The generator adapter no longer packs and then recopies arguments.
The same closure factory derives strict, generator and async flags for
functions, class methods and object methods. The AST payload captures
an arrow's lexical `this` and `new.target` once. This removes two method
constructors and the second pair of lexical stores after wrapping.

[The helper audit](../../utils/js_runtime_helper_audit.py) now follows the
interpreter's C++ calls instead of assuming that its implementation is
always live. The release scan had zero compiler diagnostics and zero
unreached interpreter candidates. It classified 4,941 production
functions, 14 test-only and 20 conditional definitions. The existing
unclassified DOM `PollScope` is outside this work. The no-MIR scan
also had zero diagnostics. All 27 candidates without a consumer in
that configuration have production callers in the release scan.
Four belong to these interpreter modules and support MIR captures,
direct eval and live references.

## Verification

The four new [interpreter regression groups](../../test/test_js_script_gtest.cpp)
exercise postfix and compound updates, early exceptions, lookup under
`with` and direct eval, live self-rebinding, temporary roots across
nested calls, captured loop headers, labelled transfers through
`finally`, iterator close, and suspended parameter and catch bindings.
The activation test checks the reserved six-slot minimum for nested
three-argument calls and checks the recursive parameter plan directly.
[The parity runner](../../test/run_js_parity.mjs) selects all four in
each execution mode (**D8.4.2–D8.4.5**).

| Check | Result | Local report |
|---|---|---|
| Pinned Test262 baseline, final release | 40,261 passed per tier, AST and MIR, zero divergent or shared failures | `final-262.json` |
| JS file baseline, rebuilt debug host | 584 passed per tier, AST and MIR. All 584 also passed AUTO in the Lambda baseline | `final-files.json`, `ilambda.log` |
| Debug JS scripts and MVP-Lmd | 294 and 874 passed | `iscript3.log`, `imvp3.log` |
| Force collection on every allocation and poison freed memory | 4 new, 55 other script and 46 runtime cases passed | `istress3check.log` |
| AST, AUTO and MIR runtime, ownership, optimization, HTTP and DOM | 13 per tier, 39 passed | `final-targeted.json` |
| Coercion, MIR emission, JS optimization and MIR budgets | 15, 36, 122 and 25 passed | `iopt3.log` |
| Helper and catalog checks, Node test separation and parity runner tests | Passed | `ifinalaudit.log`, `scan-release/audit.json`, `scan-nomir/audit.json` |
| `test-gc-rooting-core` with the freshly built debug host | Exact-root checks, effect and hazard checks and 368 MIR stress cases passed | `igc3.log` |
| `make build-nomir` | Aliased exports matched the golden. A generator, arrow, lexical `super`, `new.target` and recursion check returned 48 under forced GC, as in the three release modes | `inomir3.log`, `iclosure3.log` |
| `make test-lambda-baseline` | 5,328 passed, 6 skipped and 1 pre-existing PDF failure | `ilambda.log` |
| `make test-radiant-baseline` | Passed. 8,262 full, 297 partial and 20 skipped. The JS layout suite passed 630 of 630 | `iradiant.log` |

The parity runs used `node test/run_js_parity.mjs` with `--suite=test262`,
`--suite=js` and `--suite=targeted`. The first used the final release
via `LAMBDA_TEST262_EXE`. The focused checks used the rebuilt debug
runners and `LAMBDA_JS_OPT_EXE` pointed at the debug host. The rooting
gate reused this host immediately after the baseline build. The
forced collection selection set `LAMBDA_GC_FORCE_EVERY=1` and
`LAMBDA_GC_POISON_FREED=1`.

The file runner exercises local media. The macOS sandbox stopped
`dom_media_playback` early in both modes, including the control. With
macOS media access and offline audio the fixture reached
`MEDIA_PLAYBACK_DONE`. The HTTP and DOM contracts also used local
fixture access. No test or expected output was relaxed.

[RI-377](../Radiant_Issue_Ledger.md#ri-377) remains open under
**D10.1.6**. The phase 6 PDF checks fail at object 4, byte 514.
The fixture has a rounded border. Its golden has four straight fills.
Running `test/lambda/pdf/output_phase6.ls` with the MIR cache disabled
in both Lambda interpreter and JIT modes produced byte-identical
PDFs for control and final releases (SHA-256 `95a93eddadcb…`,
`ipdfcheck.log` and `ipdf3.log`). The renderer and golden are unchanged.

## Release comparison

Built the original and candidate with `make build-lambda-split
SPLIT_PROFILE=release SPLIT_OUTPUT=... JOBS=8` in the main checkout.
Both passed the release check and the 149-entry host export check.
The executables were 29,038,440 and 29,021,960 bytes.
Their SHA-256 digests are recorded in `final-perf.json`, starting with
`6b812668c3db` and `ccb90340b425` respectively.

The [paired runner](../../test/benchmark/js_mvp_lmd/paired.py) sets
`JS_EXEC_BACKEND=ast` and `JS_MIR_INTERP=0`. Each row uses the identical
source on both releases, one warm-up pair, nine measured pairs in
alternating order, and a checked numeric result. The table shows median
execution time in milliseconds and the change relative to the control.
The interval is a two-sided 95% paired bootstrap interval for the
candidate/control ratio of medians, using 10,000 resamples.

| Workload | Control ms | Candidate ms | Change | Ratio interval |
|---|---:|---:|---:|---:|
| `loop_control` | 166.646 | 85.249 | -48.8% | 0.462–0.527 |
| `lexical_calls` | 120.584 | 81.390 | -32.5% | 0.667–0.683 |
| `generator_calls` | 20.674 | 18.183 | -12.0% | 0.871–0.886 |
| `object_fields` | 193.947 | 128.815 | -33.6% | 0.650–0.677 |
| `object_growth` | 13.946 | 11.185 | -19.8% | 0.788–0.810 |
| `object_retype` | 58.054 | 42.846 | -26.2% | 0.722–0.756 |
| `object_delete` | 13.395 | 10.327 | -22.9% | 0.763–0.784 |
| `map_lookup` | 151.779 | 120.184 | -20.8% | 0.783–0.804 |
| `map_iteration` | 51.893 | 40.824 | -21.3% | 0.776–0.796 |
| `strings` | 3.964 | 2.869 | -27.6% | 0.698–0.734 |
| `calls` | 764.458 | 380.463 | -50.2% | 0.479–0.501 |
| `dense_array` | 3353.568 | 1846.258 | -44.9% | 0.540–0.566 |

All 108 pairs had correct output. The candidate took less time in every pair.
The geometric mean of the 12 time ratios is 0.689, a **31.1% time
reduction**. This comparison covers these kernels only. It excludes
parsing and process startup.

The [general runner](../../test/benchmark/run_paired_benchmarks.py) also
ran four Are We Fast Yet programs under forced AST with seven alternating
pairs each. Both executables printed PASS for each program. The
geometric mean of the time ratios is 0.941, a **5.9% time reduction**.

| Program | Control ms | Candidate ms | Change | Ratio interval |
|---|---:|---:|---:|---:|
| `queens` | 6.748 | 5.944 | -11.9% | 0.872–0.889 |
| `bounce` | 7.365 | 7.214 | -2.1% | 0.967–0.990 |
| `storage` | 10.439 | 9.623 | -7.8% | 0.919–0.941 |
| `json` | 59.695 | 58.773 | -1.5% | 0.977–0.990 |

### AUTO and MIR

A three-pair check (`final-tiers.json`) put MIR 0.5% slower overall.
A 15-pair repeat of calls, generators and map iteration
(`final-recheck.json`) was within 0.1% for MIR. To check the entire
selection, the final comparison used 15 alternating pairs for every
kernel in each tier (`final-cross.json`). All 360 pairs matched their
oracles. The geometric mean of the time ratios showed **9.3% less
time in AUTO** and **0.4% less in MIR**. Eleven of the twelve MIR
intervals include parity. There is no clear general MIR change.

| Workload | AUTO change | AUTO ratio interval | MIR change | MIR ratio interval |
|---|---:|---:|---:|---:|
| `loop_control` | -13.2% | 0.856–0.882 | -0.1% | 0.971–1.013 |
| `lexical_calls` | -32.1% | 0.672–0.685 | -1.0% | 0.974–1.010 |
| `generator_calls` | -2.7% | 0.954–0.985 | 0.0% | 0.991–1.016 |
| `object_fields` | -6.0% | 0.929–0.945 | +1.2% | 0.985–1.037 |
| `object_growth` | -4.4% | 0.947–0.959 | -1.2% | 0.967–0.996 |
| `object_retype` | -6.4% | 0.927–0.950 | -0.3% | 0.966–1.053 |
| `object_delete` | -10.4% | 0.890–0.904 | -1.6% | 0.959–1.015 |
| `map_lookup` | -6.5% | 0.921–0.939 | -0.1% | 0.980–1.011 |
| `map_iteration` | -3.7% | 0.952–0.982 | +0.1% | 0.982–1.022 |
| `strings` | -19.4% | 0.791–0.814 | 0.0% | 0.939–1.038 |
| `calls` | -0.5% | 0.990–1.007 | -1.1% | 0.962–1.020 |
| `dense_array` | -0.5% | 0.978–1.009 | -0.6% | 0.990–1.003 |

The largest AUTO gain was in captured calls, which spend substantial
time in T0. AUTO recursive calls and dense arrays had intervals spanning
parity. Promotion can leave little time in the walker. The benchmarks
do not establish a browser, startup or general application speedup.

### Reproduce

Use separate original and candidate release outputs, then run from the
checkout root. The three interpreter workloads are explicit selections
so the historical default benchmark set stays stable. To repeat the
AUTO and MIR table, use the same kernel command with
`--tier auto --tier mir --pairs 15` in place of `--tier ast --pairs 9`
and change the output to `"$d/final-cross.json"`.

```sh
d=temp/js-interpreter
python3 -B test/benchmark/js_mvp_lmd/paired.py \
  --control "$d/control/lambda.exe" --candidate "$d/final/lambda.exe" \
  --output "$d/final-perf.json" --tier ast --pairs 9 \
  --bench loop_control --bench lexical_calls --bench generator_calls \
  --bench object_fields --bench object_growth --bench object_retype \
  --bench object_delete --bench map_lookup --bench map_iteration \
  --bench strings --bench calls --bench dense_array
JS_EXEC_BACKEND=ast JS_MIR_INTERP=0 python3 -B test/benchmark/run_paired_benchmarks.py \
  --control "$d/control/lambda.exe" --candidate "$d/final/lambda.exe" \
  --output "$d/final-awfy.json" --language js --suite awfy \
  --bench storage,bounce,queens,json --pairs 7 --warmups 1 --timeout 60
```
