# Lambda Core Runtime — Central Issue Ledger

> **Consolidated from the per-area "Known Issues & Future Improvements" sections of
> the former core-runtime design set (areas `LR01`–`LR13`)**, plus
> verified items from the former sibling `vibe/Lambda_Issue*.md` ledgers (§14)
> and the retired Outstanding rollup's design gaps (§15).
>
> **This is the central issue ledger for Lambda language and runtime issues.**
> Fixed and obsolete core records are archived in the sibling
> [fixed issue ledger](<Lambda_Issue_Ledger (fixed).md>). Package-specific work
> belongs in its implementation plan; TeX, LaTeX and expl3 package issues are
> in the [script TeX engine implementation plan](impl/Lambda_Impl_Latex_Script_Engine.md).
> General language and runtime defects found while working on a package remain
> here. Formal rulings live in the formal specs and design records.
>
> **Audience:** engine developers. **Status:** working ledger (`vibe/`), not normative.
> Semantic and design rulings are cited by `S#` / `D#` per CLAUDE.md rule 17;
> where no formal ruling covers a point, the vibe ledger ID is given.

<a id="viewer-mir-retention"></a>

- [Published worker images retain complete MIR contexts](<Lambda_Issue_Ledger (fixed).md#viewer-mir-retention>).

<a id="rebuild-target-validation"></a>

- [Event targets repeat the ownership walk on template rebuild](<Lambda_Issue_Ledger (fixed).md#rebuild-target-validation>).

## Headless scene resumes late after an idle interval — 2026-12-26

**Fixed in the Lambda host.** Under D9.5.6v2 the document adapter advances
the host scheduler. Lambda `96bb86efd` with Radiant `902ebcc` counted the
elapsed virtual time only while animations were active. The scheduler
stayed at 0.406667 s while the virtual clock reached 4393.333 ms. A scene
driver created on resume consequently started at scheduler time 4.410 s.
This blocked the automatic playback check after a cast change.

Reproduce with the Homer Human fixture `python -B human/tests/portrait_clock.py`
from a Homer checkout, with `LAMBDA_ROOT` pointing to a split release. It
pauses Rowan at 1.04 s, selects all twelve performers and resumes the same
take at quarter speed. With 160 ms per switch the old driver held the pose
for about four simulated seconds. The test keeps the existing pixel check and adds
playhead samples.

The explicit headless time step now advances an idle, host-anchored
scheduler without sampling any animation. Playback remained at the held
pose before Play. At 48, 160 and 240 ms per change, each 173-sample run
advanced on the next frame, measured 0.250001× and needed zero image
assertion retries. The normal window clock and Radiant sources are unchanged.

<a id="pdf-column-fragments"></a>

- [PDF export fills the gutter between column fragments](<Lambda_Issue_Ledger (fixed).md#pdf-column-fragments>).

<a id="dom-adoption-journal"></a>

- [Source mutation records outlive the provisional iframe document](<Lambda_Issue_Ledger (fixed).md#dom-adoption-journal>).

<a id="layout-wpt-setup"></a>

- [Local layout scripts stop on WPT setup](<Lambda_Issue_Ledger (fixed).md#layout-wpt-setup>).

<a id="radiant-duplicate-check-tile-replay"></a>

## Radiant duplicate check still expects the old tile replay switch — 2026-12-28

**Open, Lambda tooling (D9.1.1v4 / D9.1.3v2).** On Lambda `2348c5d0b`
and Radiant `76b7ed3`, `make check-radiant-dup` exits 2 before scanning.
The start marker for the `radiant/tile_pool.cpp` switch at
[`test/dedup/exclude.json`](../test/dedup/exclude.json#L110) is absent
from the committed file. The tile worker calls `dl_replay_tile` in
`display_list_replay.cpp`. Review the obsolete exclusion separately.
This blocks the duplicate check only. See `temp/ri-five/dup-radiant.log`.

<a id="phase6-jit-diagnostics"></a>

## JIT diagnostics during phase 6 PDF generation — 2026-12-26

**Open.** On macOS arm64 at `eb7b5aeb7`, run
`LAMBDA_EXEC_BACKEND=jit ./lambda.exe run test/lambda/pdf/output_phase6.ls`.
The debug host reports 12 live `eval` allocations totaling 263 bytes
at shutdown (**D5.2.1**). With `LAMBDA_DISABLE_MIR_CACHE=1`, the debug
and release hosts also report failures to record dependencies for
`doc/pdf/output.ls` and the importer (**D8.5.1**). The release control
at `e2dd141b0` reproduces the dependency diagnostic. The interpreter
reports neither. Causes and any relationship between the two diagnostics
are unconfirmed. Both tiers return the expected script result and identical
PDF bytes. This is separate from [RI-377](<Radiant_Issue_Ledger (fixed).md#ri-377>).
See `temp/ri-377/{default,debug,control}-jit.stderr`.

<a id="first-timer-async-resource"></a>

## First timer in a realm could keep a collected async resource — 2026-12-26

**Fixed.** On `aa1c8b27c`, a document could crash in
`timer_close_native_handle` when its first timer finished.
`js_async_hooks_create_resource` passed an unrooted new object to
`js_async_hooks_stamp_resource`. The first stamp in a realm also creates the
root resource, and a collection at that allocation freed the new object. The
timer then rooted and later closed the freed object (**D6.3.3**). The creator
now roots the object until the stamp returns.

The forced-GC timer gates did not catch it. With a collection at every
allocation, the root resource reused the freed slot, so the timer and the root
resource shared one live object.
`JsTimers.FirstTimerKeepsItsAsyncResourceAcrossCollection` checks that they
are separate, and fails on the old code. A Homer Chimera page that crashed in
11 of 17 headless replays on the old build passed 30 of 30 on the fixed one.

<a id="missing-module-error-fields"></a>

## Missing-module error could lose its name and code — 2026-12-26

**Fixed.** `js_require_module_not_found` built the error from two unrooted
strings, then allocated the `code` string while the error itself was unrooted
(**D6.3.3**). With a collection at every allocation, a failed `require` threw
an error with a wrong name and no `code`. With freed memory poisoned as well,
it threw an unrelated `TypeError`. The strings and the error now stay rooted
until the throw.
`JsModuleResolution.MissingModuleErrorKeepsItsFieldsAcrossCollection` checks
the name, code and message, and fails on the old code.

<a id="js-node-provider-20261225"></a>

## Node baseline still requires removed host factories

**Open, 2026-12-25.** `node-core` advertises `assert`, `http` and
`cluster`. The corresponding factories in
[the provider](../lambda/module/node_core/node_core_module.cpp)
delegate to [the host](../lambda/jube/jube_registry.cpp).
Commit `bc68bf228` removed these host entries. Only `module`, `url`
and `events` remain in that host table. The host export check verifies
native symbols and cannot establish that a JS specifier returns a
namespace. The old binaries without manifests did not provide these
entries. Both hosts return an object for `require("path")` and fail
on `require("assert")`. Restoring compatibility needs module-owned
implementations and provider tests under **D9.4.1–D9.4.2**,
**D9.4.5–D9.4.6**.

The original `bbe92d21c` release passed 18 and failed 2,443 of 2,461
selected Node tests. The final release passed 17 and failed
2,444, reproducing the first comparison. The same 520 were skipped. There were no crashes or timeouts.
The isolated runs used the same inventories because the official runner
can add successful slow files to its slow list. Compare
`temp/js-runtime-unification/node-{original,rechecked}/temp/node_official_times.tsv`.
Only `test-timers-immediate-unref-nested-once.js` changed status.
The common shim requires `assert`, and its partial exports lack
`mustNotCall`. The outer callback fails before it can unref an inner
immediate. The control suppressed that task error in AST and AUTO.
The unified drain propagates it as MIR already did (**D8.4.4**).
Each result repeated 28 times (`immediate8i.log`). The independent
`JavaScriptRegression.UncaughtTaskFailureReachesCli` check verifies
an uncaught callback changes the exit status. No baseline, provider
allowlist or test expectation was relaxed.

<a id="js-cjs-partial-exports-20261225"></a>

## Failed CommonJS evaluation exposes partial exports in AST

**Open, 2026-12-25.** Require a file twice where the body increments a
counter, sets `exports.ready=false` and throws an error. In both the
original and unification releases, AST and AUTO returned the partial
object twice. MIR propagated the exception twice. The body ran once
in each case. The CommonJS path can read the cached placeholder after
an abrupt load. This also explains why an absent native dependency can
surface later as an undefined method in the Node tests. Reproduce with
`temp/js-runtime-unification/{probe_cjs.js,broken.cjs}`. Separate the
live placeholder needed by a cycle from failed evaluation, preserving
ES module completion and binding rules under **D8.4.4**, **D8.4.6**.

<a id="js-dom-string-identity-20261225"></a>

## Hosted String conversion stops MIR frame navigation

**Repaired, 2026-12-25.** The initial parity check timed out after a
successful health request. Stage 6 sent the frame request. Stage 8 did
not. The server audit, native trace and a reduced document case showed
that `path.toString()` failed before URL construction. Moving the RegExp
operations had removed the adjacent return for `String.prototype.toString`
and `valueOf`. Both now return the unboxed string after receiver validation
(**D7.2.2**, **D8.4.4**). The independent
[DOM string fixture](../test/js/regression_dom_string_identity.js)
and Hotwire passed. See `temp/js-runtime-unification/{hotbis8,string8pre,qualified8j}.log`.

<a id="js-typed-array-root-20261225"></a>

## TypedArray prototype registration bypasses constructor ownership

**Repaired, 2026-12-25.** The structural audit flagged the local
`base_fn` in `js_get_typed_array_base_proto`. The address actually
belonged to a pool-allocated function. Its initialization duplicated
the existing native prototype helper. The shared
`js_initialize_native_constructor_prototype` now roots both operands
and registers the persistent field only for an unmanaged owner
(**D6.3.3**, **D7.2.2**). The unchanged audit checked 18,064 native
functions. The forced-GC gate passed. See `root8.log` and `root8j.log`.

<a id="js-file-batch-20261225"></a>

## File batches lose module identity and the first host timer

**Resolved, 2026-12-25.** In a cold MIR pass the per-file fallback
concealed twelve first-attempt failures. Eleven module files failed to
parse as classic scripts. Sending the same inputs as `module-source:`
succeeded. For paths, `js-test-batch` now calls the CLI's module detector.
Inline `source:` and `module-source:` records keep their explicit goals
(**D8.4.1**, **D8.4.4**, **D8.4.6**).

The remaining file, `performance_user_timing.js`, received no observer
notification. LLDB confirmed that the host timer preceded initialization
of libuv. The timer entry now starts the shared loop when absent without
clearing queued jobs (**D6.4.1–D6.4.2**, **D8.4.1**). All twelve files
passed directly in each of AST, AUTO and MIR. See
`JavaScriptRegression.FileBatchStartsHostTasksAndDetectsModules` and
`temp/js-runtime-unification/{obs8dbg,probeobs8,fixmodule-*}.log`.

<a id="js-parity-test-providers-20261225"></a>

## Parity build misses native test providers

**Resolved, 2026-12-25.** `make test-js-parity` stopped at the link
step for the native physics and input value tests. The first used
`lambda-lib` alone, omitting the data and scene APIs. The second listed
individual source files and omitted the document loader and recascade
providers. The generated projects now use the native dependencies from
`build_lambda_config.json`. Input value still compiles its unit directly.
Neither test requires the JS runtime. The 126 physics and 14 input
value tests and the Premake generator checks passed.

The next build exposed the same dependency issue in the Chromium
contenteditable runner. It includes the WPT DOM events harness and
uses `shell_exec` and `shell_result_free`. Its project now declares
`lambda-lib` like the two WPT consumers. All 242 test projects then
linked and the four Chromium cases passed. See `chromium8.log`,
`allprojects8.log` and `chromcheck8.log`. See **D9.1.1v4**,
**D9.1.3v2** and `temp/js-runtime-unification/{parity8,native8e,premake8f}.log`.

<a id="js-define-host-return-20261225"></a>

## Hosted Object.defineProperty exposed internal completion status

**Resolved, 2026-12-25.** The Stage 5 consolidation passed
the storage operation's success value through the document realm's
`Object.defineProperty`. On the aliased native function this returned
`true` for ordinary host objects. The next definition received the
boolean as its target. React, React Redux, React Router and Zustand
failed in forced MIR. Stages 2 and 4 still returned the target.

Under **D8.4.1**, **D3.1.5** and **D6.3.3**, storage propagates errors
and the public entry retains its rooted receiver. Reflect keeps its own
success and rejection results. Reproduce with
`test/js/regression_define_property_result.js` using the shared
`dom_module_props.html` document. Compare `temp/js-runtime-unification/`
logs `reactbisect8.log` and `identity8pre.log`. The direct regression
passes all three modes. The four affected libraries pass in release
(`qual8f.log`).

<a id="js-mir-closed-construct-20261225"></a>

## Closed ordinary construction reads an absent realm library

**2026-12-25, repaired in the unification change.** Forced MIR crashed
on `function C(a){this.x=a} new C(99)` and on `test/js/v20_new_return.js`
in the release control. LLDB located the dereference in
`mvp_lmd_object_from_constructor`. Isolated units can omit library
initialization. When the entry and program guards prove a local source
constructor, allocation now retains its own shape and prototype just as
ordinary construction does (**D8.4.1**, **D3.4.7**). Open units retain
their prototype walk. See `ClosedSourceConstructorUsesItsOwnAllocationShape`
and `temp/js-runtime-unification/{v20d8,minclosed,bool8d}.log`.

<a id="js-mir-bool-contract-20261225"></a>

## MIR treats undefined fields as boolean fields

**2026-12-25, repaired in the unification change.** A method setting
`this.active=true` on an own `active:undefined` left it undefined inside
the next callback. This broke the mutation scope in `test/js/lib_yup.js`
and skipped validation and numeric coercion. **D3.4.6** requires the
shape's contract. Both fields use `LANE_STORAGE_BOOL`. Generated reads
and writes now inspect the value domain. A different domain takes the
normal retyping path. See `BooleanStoresRetypeUndefinedBeforeCallbacks`
and `temp/js-runtime-unification/{yp8b,mut8b,bool8d}.log`.

<a id="js-compiler-metrics-20261225"></a>

## JavaScript compiler records lose MVP timings and MIR volume

**2026-12-25, repaired in the unification change.** Under **D8.6.4**,
the release control `bbe92d21c` reported zero instructions for
`object_growth.js` despite 760 finalized instructions in the dump.
The current lowering path did not publish its counters, the pass observer
still used the old names and both JS harness readers only recognized
schema 1. An imported module could also overwrite the entry dump.

The entry now publishes its selected program's pass data and finalized
counts. Reset clears both records. The direct and batch readers use the
common field parser, require all detailed schema 2 phases and continue to
accept schema 1. Compare the entry dump with
`JS_EXEC_BACKEND=mir sh utils/check_ast_tune_mir_volume.sh` on
`test/benchmark/js_mvp_lmd/object_growth.js` and
`test/js/module_aliased_exports.js`. The debug reports match 760 and
844 instructions respectively. See `temp/js-runtime-unification/`,
`volume8control.log` and `dbgm8d.log`. The old zero-valued samples
cannot establish an improvement in compiler time. The final cold
capture has 539 distinct successful records with nonzero build time
and volume in `temp/ast_tune/unification8-final-check/js/manifest.tsv`.
See the [capture and its limits](impl/Lambda_Impl_JS_Runtime_Unification.md#qualification).

<a id="js-hosted-resume-20261225"></a>

## Hosted suspension and Error subclass control failures

**Resolved, 2026-12-26.** The first hosted generator resume
activated its parser unit, even when the callable had no module binding.
LLDB confirmed the absent binding. Sharing the ordinary entry check
cleared all 13 suspension failures under **D8.4.4**. The full-MIR
`jsi35_eval_ast_semantics` and `tune4_construct_capabilities` fixtures
now also pass. See `dbgdyn2.log`, `typedtest.log` and `release8e.log`.

The [subclass assertion](../test/test_js_mvp_lmd_gtest.cpp#L4603)
predated the lazy own `stack` accessor added in `66de8ba915`
([JS03-L3](jube/JS_Issue_Ledger.md#js03-l3--nominal-error-instances-omit-captured-stacks--fixed-for-lazy-stack-access)).
LambdaJS reports `message,stack` and Node 24.14.1 reports `stack,message`.
The corrected test requires exactly those two keys, a configurable,
non-enumerable getter and setter, and no own stack on ordinary objects
constructed with an Error subclass as the new target (**D3.1.5**, **D8.4.4**).
Runtime behavior is unchanged. All 874 MVP tests passed. The three focused
Error tests passed under forced GC and the five [renderer cases](../test/online/error_stack_fixtures.cjs)
passed in AST, AUTO and MIR. See `temp/js-error-subclass/`.

The unchanged debug MVP suite at `bbe92d21c`
failed 14 of 867 tests. Thirteen involved hosted dynamic source or suspension
(**D8.4.4**, **D6.3.3**). `NativeErrorSubclassConstruction` also failed its
own-key and branding expression (**D3.1.5**). The three selected tests
also failed in isolation. The initial test-only relink reused that archive.
Evidence in `temp/js-runtime-unification/{jscontrol,minbase,s1}.log`.

<a id="js-callable-census-20261225"></a>

## JavaScript callable dispatch fails the catalog check

**Resolved, 2026-12-25.** The expanded audit captured 60 invocation cases
before migration. It now passes with zero, including the hosted adapters.
The new checks exercise moved dispatch, indirect selection via callable
state and missing inputs. See `temp/js-runtime-unification/typedgates.log`.

At `bbe92d21c`, `make test-js-callable-catalog`
reports 38 `builtin_semantic_cases` against a limit of zero. There are
34 Math and four Array case labels in
[the runtime](../lambda/js/js_runtime.cpp). For example,
[math_call](../lambda/js/mir/js_mir_program.cpp#L442) reads the method ID
on invocation. The [census](../utils/js_callable_census.py#L305) counts
this pattern in one file and still looks for a retired lowering file.
**D7.2.2** requires per-callee entries. Register typed targets and check
the active paths before splitting these files. See the
[implementation plan](impl/Lambda_Impl_JS_Runtime_Unification.md#callables)
and `temp/js-runtime-unification/jsgates.log`.

<a id="js-runtime-audit-20261225"></a>

## JavaScript helper audit misses split roots and generated imports

**Resolved, 2026-12-25.** All four profiles parse without diagnostics and retain all nine formatted
export bridges. The intersection had 22 candidates, checked against sources
and module imports before removal. The final release, debug and headless
graphs have no unreached candidates. All 24 remaining no-MIR candidates
have release callers. The local scope guard and compiler-only accessors
were reviewed manually (`temp/js-runtime-unification/audit8j.log`).

Original finding. On macOS arm64 at `bbe92d21c`,
`python3 utils/js_runtime_helper_audit.py` invokes `rg` on the removed
top-level `lib` and omits the ThorVG include directory for `js_websocket.cpp`.
The C++ inventory also loads the optional Lambda grammar from the working
directory. A diagnostic run with the actual roots and a C++ configuration
flags `js_call_export_0_into` through `js_call_export_8_into` as unreached.
[em_js_export_call](../lambda/runtime/mir_function_value.hpp#L99) generates
these names from arity. This blocks deletion based on the report alone
(**D7.4.2**, **D8.4.6**, **D9.1.1v4**). See the
[retirement checks](impl/Lambda_Impl_JS_Runtime_Unification.md#retirement)
and `temp/js-runtime-unification/{jsaudit.log,split/functions.tsv}`.

<a id="js-suite-discovery-20261225"></a>

## Installed dependencies enter the JS and Node separation check

**Resolved, 2026-12-25.** The gate passes with installed packages present. The new regression verifies
that an untracked authored import still fails.

Original finding. At `bbe92d21c` in a checkout with the React and
Hotwire fixture dependencies installed, `make test-js-node-test-separation`
reports 40 files, all untracked under those two `node_modules` directories.
[Discovery](../utils/check_js_node_test_separation.py#L36) recursively visits
dependencies. Check authored files, including new local tests, and verify
a misplaced Node import still fails. This blocks a clean local gate. See
[the plan](impl/Lambda_Impl_JS_Runtime_Unification.md#inventory) and
`temp/js-runtime-unification/jstests.log`.

<a id="js-orphan-module-images-20261225"></a>

## Local retired module binaries fail the host import audit

**Resolved, 2026-12-25.** The all-images gate now reports orphan images and continues checking every
import. Four untracked outputs with no manifests were archived with hashes
under `temp/js-runtime-unification/retired-module-images/`. All three
remaining declared modules pass, with the same 149-entry allowlist.

Original finding. On macOS arm64 at `bbe92d21c`,
`python3 utils/check_host_exports.py --host temp/js-runtime-unification/lambda.exe --modules`
reported 127 unlisted imports for `lang-python.dylib` and 134 for
`node-crypto.dylib`. Both are ignored local images with no tracked source
or manifest in their directories. The same release host passed with the
three available images that have tracked manifests (Node core, Node FS and
RDB drivers, 149 listed symbols). The images were inspected without loading
or rebuilding them. Preserve the **D9.4.6** allowlist and distinguish stale
outputs from new module dependencies. See [stage 1](impl/Lambda_Impl_JS_Runtime_Unification.md#inventory)
and `temp/js-runtime-unification/{jsmodexports,jsactive}.log`.

<a id="tetris-map-spread-20261224"></a>

## Intermittent invalid i64 read during the sustained redraw test

**Open, 2026-12-24.** On macOS arm64 with Lambda `aac7c525e` and the
[Radiant rendering refactor](impl/Radiant_Impl_Rendering_Structure.md#verification-results),
`RadiantViewTest.TetrisClosesAfterSustainedReactiveRedraws` exited 139
once under `make run-radiant-baseline`. The same viewer passed ten isolated
replays with the same event script and the next full baseline. This
affects baseline reliability.

The viewer UUID matches `lambda.exe`. Its 21:30:03 crash report and LLDB
locate the fault at `map_field_store+136` in
[map_literal_copy_prefix](../lambda/runtime/lambda-eval.cpp#L17269),
called by `map_literal_spread` and `eval_map`. Both the Item tag and type
argument are `LMD_TYPE_INT64`. The masked payload equals the address of
the failing load. The destination store had not run. How the payload
became invalid is unconfirmed (**D2.2.3**, **D6.2.2**, **D6.3.3**).
The [Papertrails incident](#papertrails-intermittent-native-crash-during-frame-evaluation)
also failed while reading an i64. The map construction paths differ and a
shared cause is unconfirmed. See `postbase.log`, `trace-*.log`,
`tracepc.log`, `redraw.log` and `recheckbase.log` under
`temp/radiant-render-impl/`.

<a id="interpreter-worker-fault-lifetime"></a>

## Stack overflow diagnostic outlives the interpreter worker — 2026-12-24

**Fixed.** On `617adb34b`, the [LR10-11 fixture](<Lambda_Issue_Ledger (fixed).md#lr10-11>)
could print E0 and abort because the interpreter worker returned a pointer to
its thread-local fault record. With macOS `MallocScribble=1`, both interpreter
and auto crashed during diagnostic formatting. The evaluator now owns the
preallocated record across the handoff (**S7.11.3**, **D6.4.1**, **D7.5.3**).
`EvalContextTest.PublishedFaultBelongsToItsEvaluator` checks isolation between
evaluators. The original three-tier test passed 100 times with scribbling
enabled. Evidence is under `temp/recursion-fault/`.

<a id="editing-gate-split-roots"></a>

## Lambda editing gate has stale source and library references — 2026-12-23

**Open.** On Lambda `acc506381` with Radiant `34f89ffef` and Input `626d0bc79`,
`make audit-editable-ownership` opens `radiant/editing_dom_waist.cpp`. The
source lives under the configured Radiant engine root. The Chromium editing
test reuses the DOM events launcher, which calls `shell_exec` and
`shell_result_free`. Its build target omits the Input-owned `lambda-lib`
dependency, and its link fails on those symbols. Both issues block the
aggregate editing gate (**D9.1.3v2**, **D10.2.1**). The WPT editing target
declares `lambda-lib` and passed all three selected cases. See
`temp/radiant-codebase-cleanup/editing-build.log` and `editing-wpt.log`.
[Cleanup qualification](impl/Radiant_Impl_Codebase_Cleanup.md#verification-results)

<a id="radiant-duplicate-check-split-roots"></a>

## Radiant duplicate check uses pre-split source paths — 2026-12-23

Fixed and archived. [Owner-root resolution and verification](<Lambda_Issue_Ledger (fixed).md#radiant-duplicate-check-split-roots>).

<a id="boxed-worker-mir-selectors"></a>

## MIR emission selectors missed boxed worker procedure entries — 2026-12-23

Fixed. The thread-worker change in `58465d31f` gives private boxed procedures
stable `_name_b_<source ID>` entry symbols so isolated workers can resolve
them in their own module (S13.1.3v2, D7.2.2). Seven MIR sidecars still selected
the retired `mvp_<function ID>_<name>` spelling for those bodies. They now
select the emitted symbols. The tail-recursion fixture also identifies the
actual boxed self-callee by name. All 595 MIR emission tests passed on the same
host after the selector corrections. See `temp/lambda-mir-disk-watch/mir-all.log`.

## Runtime-only CLI profile omits the WOFF2 include path — 2026-12-03

**Fixed.** The CLI profile replaced the shared include list while still
compiling Input's font decompressor, so a split checkout could not find
`woff2/decode.h`. Its profile now includes the Input-owned WOFF2 headers
(D9.1.1v4). `make lambda-cli` builds successfully and the Script AsciiMath
public and forced-GC checks pass in the resulting host. Evidence is under
`temp/asciimath-script-port/`.

## GLB format result has an incorrect static type

[Fixed 2026-12-02](<Lambda_Issue_Ledger (fixed).md#glb-format-result-has-an-incorrect-static-type>).

## Scene inner-paint writes skip scene mutation coverage

[Fixed 2026-12-02](<Lambda_Issue_Ledger (fixed).md#scene-inner-paint-writes-skip-scene-mutation-coverage>).

## Papertrails intermittent native crash during frame evaluation

**Status:** open; ownership and trigger unconfirmed. **Blocks:** reliable Homer
Papertrails walking-performance qualification. The user reported a native
`SIGSEGV` during `./homer_papertrail.sh`; the 2026-12-01 21:43 macOS crash
report shows `map_field_store` through `map_literal_spread` and
`interp_eval_view_activation`. During release profiling on 2026-12-01, two
instrumented walking replays of the in-progress Radiant retained-update build
also faulted with matching stripped-binary offsets `0xab0afc` and `0xab08a8`;
a separate temporary replay with hinge writes disabled faulted at different
stripped offsets. These incidents are not yet established as the same defect.
A 45-second uninstrumented replay and a 30-second debug replay passed, and a
30-second run of the hinge diagnostic on the original release runtime passed;
these passes do not disprove an intermittent failure. Obtain symbols and a
minimal reproducer, determine whether D6.3 precise rooting or another lifetime
invariant is involved, and retain the crash evidence until resolved. The related
performance blocker is [RI-309](Radiant_Issue_Ledger.md#ri-309).

On 2026-12-02 at 21:42, an ordinary 1280 × 800 crossing and resize replay
crashed after initial render. A linker map from a release relink with the
same `__TEXT,__text` address, length and SHA-256 as the crash executable
identified `map_field_store+0x50`, `map_extend_open_shape`, `fn_map_set`,
`map_literal_spread` and the interpreter's `eval_map`. The faulting
instruction read through the payload of an item tagged `LMD_TYPE_INT64`.
The matching prior and candidate release replays passed afterward, and
forced collection passed on the candidate. The evidence locates this
failure in an interpreter map spread. The reason the payload had become
invalid remains unconfirmed under D6.3.

On 2026-12-02 at 21:59, a full-workload 1280 × 800 walk crashed after
initial render and before its first timed sample. The crash binary matched
the mapped 21:42 release byte for byte across `array_push_spread` and the
first 904 instruction bytes of `array_push_spread_array_items`. These ranges
contain the two fault frames `array_push_spread_array_items+0x198` and
`array_push_spread+0x30`. The faulting instruction loaded array slot zero
through an invalid items pointer. The candidate retry passed. This frame
sequence differs from the 21:42 map-spread fault. The reason for the invalid
items pointer remains unconfirmed under D6.3.

## LR09-37 — Hot typed error handlers linked an unavailable predicate

Fixed and archived. See [the root cause and verification](<Lambda_Issue_Ledger (fixed).md#lr09-37>).

## LR09-36 — Generic string concatenation changed an existing operand

Fixed and archived. See [the root cause and verification](<Lambda_Issue_Ledger (fixed).md#lr09-36>).

## Interpreter task drain stalls a returned shell pipeline

Fixed and archived. See the
[resolution and benchmark evidence](<Lambda_Issue_Ledger (fixed).md#interpreter-task-drain-stalls-a-returned-shell-pipeline>).

## Checked store diagnostics lose their message

Fixed and archived. See the
[S7.7.6v2 diagnostic regression](<Lambda_Issue_Ledger (fixed).md#checked-store-diagnostics-lose-their-message>).

## Carrier conversion death test stalls on Darwin

Fixed and archived. See the
[D2.3.5 regression and runner timeout fix](<Lambda_Issue_Ledger (fixed).md#carrier-conversion-death-test-stalls-on-darwin>).

## Exclusive test suites omit progress updates

Fixed and archived. See the
[test runner progress regression](<Lambda_Issue_Ledger (fixed).md#exclusive-test-suites-omit-progress-updates>).

<a id="formal-semantics-edge-cases-20261124"></a>

## Formal semantics edge cases reproduced on 2026-11-24

**Open.** On the existing Lambda-opus host at checkout `433a458f3`
(dirty runtime tree, executable SHA-256 `26e6c872e5cab1e50d482fb95e096c3928b21447804d5c4754a4dd399242b97d`),
focused interpreter and eager-JIT probes reproduced the following cases.

- **Predicate failure changes the rows by tier (S1.6, S3.1v2, S14.1.2v2).**
  With `let e = error("guard")`, the top-level expression
  `[for (i in [1, 2, 3] where (if (i == 2) e else true)) i]`
  gives `[1, 3]` in the interpreter and `[1, 2, 3]` in the JIT, twice
  each. Replacing `e` with literal false or true gives identical rows
  across tiers. TE-22 leaves the resulting failure boundary open.
- **Integer sum loses an in-band result (S4.1.2–S4.1.3, S7.3.1,
  S13.4.1).** With `m = 9007199254740991`, both tiers return `inf` for
  `sum([m, 1, -1])`. S4.1.3 gives the exact final sum `m`. S7.3.1's
  unqualified equivalence to a sequential addition fold gives `inf`.
- **Historical empty binary filter result (S2.2.2v2, S2.5.8, S10.1.6v2).** For `let r = b'\x61' |: ~ != ~`, both tiers
  return true for `r is binary` and zero for `len(r)`. Filtering one
  symbol with the same predicate returns an error. A successful empty
  text result needs a per-kind contract. The earlier [conversion and slice
  fix](<Lambda_Issue_Ledger (fixed).md#empty-binary-results>) covered other producers.
  That case is closed. Both the prior release check and the 2026-12-23
  replay return `null` on interpreter and JIT.

Focused sources and tier outputs are under `temp/formal_semantics_audit_20261124/`.

<a id="lr12-73"></a>

## LR12-73 — Overlapping template updates can leave obsolete event owners

**Fixed in the working tree, 2026-11-27.** A click in `dtna_disclosure`
marks both the collapse template and its enclosing app dirty. When hash
iteration rendered the child first, the later parent render could publish
a different child source while the overlapping native patches kept the
earlier one. The next keyboard event could miss its author handler.
Reconciliation now renders dirty ancestors before their descendants so
their nested applications can refresh the child entries (**D5.5.3**).
The fixture passes all 13 assertions with the baseline font directory.

<a id="lr12-74"></a>

## LR12-74 — Standalone EPUB and diff views bypass registered package transforms

**Fixed in the working tree, 2026-11-28.** The standalone `view` route sent
`.epub`, `.diff` and `.patch` files through the generic file transform, so the
registered ebook and diff package handlers did not run. The CLI now resolves
these input kinds through the transform registry before constructing the view
(**D9.3.4**). The EPUB save/moved-book/resume checker passes, and the
`diff_patch` UI replay passes all 6 assertions.

<a id="lr12-75"></a>

## LR12-75 — Standalone SVG views lose their document resource context

**Fixed in the working tree, 2026-11-28.** The standalone `view` route sent
local SVG files to the document browser's isolated image preview, so relative
images were unavailable and the SVG's own DOM was not exposed. Standalone SVG
now opens in its document surface (**D10.1.5**); image previews retain their
isolated processing. The original `svg_relative_resource` replay passes all
5 assertions, the isolated foreign-object resource replay passes 12/12, and
the ordinary and archive image preview replays both pass.

<a id="lr12-76"></a>

## LR12-76 — An unordered DOM property hides unrelated client-box values

**Fixed in the working tree, 2026-11-28.** Adding `part` out of order in the
DOM property table made binary search miss `part`, `clientHeight` and
`clientLeft`. This broke scrolling, virtual grids and pointer geometry through
the shared DOM adapter (**D8.4.4 / D9.5.6v2**). The row is ordered and a
compile-time check now rejects unsorted or duplicate names. The positioning
baseline passes 139/139; focused client-box, Element.part, DBench, Sheet and
Scene3D checks pass. A separate DBench tab-restoration race was exposed by the
full run; its cause and repair are recorded in the
[DBench implementation plan](impl/Lambda_Impl_DBench.md#tab-viewport-restoration-race).
The final Radiant full gate passed 9,613 tests, with 297 partial and 20 skipped.
See `temp/radiant-full-failures/` for the test evidence.

<a id="lr12-72"></a>

## LR12-72 — DOM mutation seam signature blocks the split build

Fixed in the working tree and archived. See the
[resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-72>).
## Online wrapping-flex alignment and current Clay qualification — 2026-11-25

Radiant's [RI-236](<Radiant_Issue_Ledger (fixed).md#ri-236>) removes a wrapping-only
cross-width override that misplaced non-stretched nested flex children
(**D9.1.3v2**). Fourteen native checks, fourteen Chromium controls and layout
integer-cast lint pass. Gladia's action container centers again; its large
Canvas background and action text/filter rendering remain high-severity work.

A current matched Clay capture shows the complete pricing page and clears its
major review. Its authored 4000ms anti-flicker gate is covered by the generic
elapsed-load policy (**D10.1.7**, [JS13-L73](jube/JS_Issue_Ledger.md#js13-l73)).
Focused frozen/elapsed controls reproduce hidden/visible outcomes without
changing the 1000ms post-load window. Both reported null-selector startup errors
also occur in Chromium; no guest-code change is assigned to them. Inventory
becomes **82 high, zero critical, 985 low**. Remote's deadline failure is not
promoted. No broad baseline is repeated for this focused change after the
preceding dynamic milestone. [Evidence](../test/online/comparison/repairs.html#round-187).

## Online indexed frame publication — fixed 2026-11-25

Gladia's fingerprinting SDK selected `self[index]` after inserting an iframe.
Missing numeric Window properties and stale frame metadata made it fall back
to the main window, where its media-query probes replaced the page body.
The existing publisher now exposes child indices and refreshes affected frame
collections after structural edits (**D8.4.4 / D9.5.6v2**). Full WindowProxy and
cross-origin realm behavior remain outside this bounded repair.

Four regressions fail before repair. All four native checks, four Chromium
controls and four existing document-stream checks pass. One accumulated dynamic
baseline passes **630/630**. The normal capture restores the heading, copy,
navigation and announcement; error against the same reference falls from
77.55% to 10.78%. The large Canvas background and primary-action placement
remain major, so Gladia stays high. Inventory remains 83 high; no page clearance
is claimed. [JS13-L76](jube/JS_Issue_Ledger.md#js13-l76) owns the detailed record.
[Evidence](../test/online/comparison/repairs.html#round-186).

## Online capture load clock and document stream identity — fixed 2026-11-25

Explicit-window online captures now let JavaScript time advance during loading,
then retain the selected virtual frame for settlement/export (**D10.1.7**).
Timer migration preserves deadlines, order, cancellation and references. A
separate document-open defect returned the main document after opening a foreign
document, causing chained writes to escape into the parent; the existing
canonical wrapper helper now returns the receiver (**D8.4.4 / D9.5.6v2**).

The clock reduction fails on the preceding renderer; 49 focused capture checks,
two timer unit checks, four document-stream checks and four Chromium stream
controls pass. No additional broad baseline follows the recent 630/630 dynamic
milestone. The online inventory remains under review; no major clearance is
claimed. Ownership and limitations are recorded in
[JS13-L73](jube/JS_Issue_Ledger.md#js13-l73),
[JS13-L74](jube/JS_Issue_Ledger.md#js13-l74) and the cross-origin storage-frame
gap [JS13-L75](jube/JS_Issue_Ledger.md#js13-l75).
[Evidence](../test/online/comparison/repairs.html#round-185).

## Online generator module context — fixed 2026-11-25

[JS05-L9](jube/JS_Issue_Ledger.md) restores a lazy generator's defining
module before its first resume. Imported async helpers previously made the
body read their own module slots, turning Maple's private-brand WeakSet into
an unrelated function. The existing activation mechanism preserves the
correct selector across later parks (**D8.4.4 / D6.1.1v3**).
Twelve new AST/MIR cases, six Chromium controls, six existing generator/module
checks and the 630/630 dynamic milestone pass. Maple's initialization errors
disappear; its consent overlay and Anam's headline remain unresolved. The
large-difference inventory stays at83 high; no page clearance is claimed.
[Evidence](../test/online/comparison/repairs.html#round-184).

## Online comparison HTTP profile mismatch — fixed 2026-11-25

The online harness let Chromium send its default `HeadlessChrome` HTTP user
agent while Lambda used the shared browser-compatible input HTTP profile
(**D9.1.1v4 / D9.1.3v2**). Fable serves the former a Prerender.io document
with empty Emotion style elements and no executable application scripts.
The latter receives the working application. The large comparison difference
therefore compared different server documents, rather than two renders of
the same application.

`capture_snapshots.cjs` now reads `RADIANT_HTTP_CLIENT_USER_AGENT` from the
selected input owner and applies it to Chromium request headers. Chromium's
navigator identity remains its own. The actual HTTP profile is recorded in
the browser log, capture CSV and comparison metadata; older rows remain
unqualified for that field. No domain branch or copied user-agent literal
is added. URLs and the 1000ms post-load window remain unchanged (**D10.1.7**).

The local wire-header test fails with only that override removed. All sixteen
capture-harness tests pass after repair, including unchanged navigator identity,
input-root selection, redirects, rejected responses, frame timing and retries.
Fable's fresh matching-profile pair has no major omission and clears high.
Its previous browser reference is retained in comparison history; other browser
references remain intact. Evidence: `temp/online-visual-round208/`, especially
`capture-ua-before.log`, `capture-tests-after.log`, `fable-styles/`,
`ua-aligned/browser/saas_landing_294/` and the round183 comparison report.

The optional `LAMBDA_JS_ERROR_SOURCE_TRACE` diagnostic also records retained
AST spans for otherwise generic host errors, without evaluating guest properties.
Four focused checks cover disabled settings, bounded output and preserved
exception behavior (**D8.4.4**). It does not change guest error objects or
qualify missing Intl/ListFormat and font-loading APIs.

## Shadow-positioned ancestry and recovered startup frames — 2026-11-24

Native [RI-227](<Radiant_Issue_Ledger (fixed).md#ri-227>) repairs initial
containing-block discovery and paint/hit-test offsets across shadow roots.
Teachable's notice gains its correct width and bottom placement; its separate
`:host` variable gap leaves a transparent, unreadable overlay and stays high
under JS13-L2 (**D9.1.1v4 / D9.1.3v2**). All 33 focused checks, seven Chromium
controls and integer layout lint pass. One accumulated milestone after the
preceding focused rounds passes 630/630 dynamic and 3851/3852 static cases,
retaining the exact prior `dom_view_role_nested` failure.

Separate preceding-release rechecks restore pnpm's navigation and Podia's
complete main page, clearing both. Inventory becomes **88 high, zero critical,
979 low**. Six native frames refresh with their exact release pins; browser
references, URLs, history and 1061 other rows remain intact. Lokalise, Agora
and Modern Life retain their major differences. Chromium/Native JavaScript
clock equivalence remains unqualified on macOS; no partial capture change is
installed (**D10.1.7**).
[Evidence](../test/online/comparison/repairs.html#round-179). Goal remains active.

## Positioned paint restores Maven consent — fixed 2026-11-24

Native [RI-224](<Radiant_Issue_Ledger (fixed).md#ri-224>) repairs culling of
visible positioned descendants owned by an empty stacking context.
[RI-225](<Radiant_Issue_Ledger (fixed).md#ri-225>) applies owner overflow scopes
according to the existing containing-block resolver in both raster and shared
SVG/PDF traversal (**D9.1.1v4 / D9.1.3v2**). Maven Central's fully initialized
consent panel now paints and its major review clears. Inventory becomes
**92 high, zero critical, 975 low**. All **68 focused native checks**, sixteen
Chromium controls and integer layout lint pass. Milestone baselines run once
each: **630/630 dynamic**, **3851/3852 static**, retaining the exact prior
failure. Only Maven's native frame refreshes; browser references and review
history stay intact. No site workaround or capture-clock change (**D10.1.7**).
[Evidence](../test/online/comparison/repairs.html#round-175). Goal remains active.

## Online timing and intersection entry interfaces — fixed 2026-11-24

[JS13-L66](jube/JS_Issue_Ledger.md#js13-l66) recognizes the standard navigation
origin in user timing. Jetty's previously blank page recovers its heading,
navigation, explanatory text, button and announcement. Its large lazy hero
still retains a transparent placeholder, so a new manual review keeps it high.
[JS13-L67](jube/JS_Issue_Ledger.md#js13-l67) puts readonly intersection fields
on their intrinsic prototype with branded private storage and precise roots
(**D8.4.4 / D6.3.3 / D9.5.6v2**). This repairs feature detection and the isolated
polyfill reduction, while the live hero's next cause remains unisolated.
All **34 focused checks**, nine Chromium controls and **630/630 dynamic
baseline cases** pass. Native rendering and input are unchanged; the round197
static milestone is retained. Two native captures refresh, all browser
references stay intact, and inventory remains **93 high, zero critical,
974 low**. Capture timing is unchanged (**D10.1.7**).
[Evidence](../test/online/comparison/repairs.html#round-174). Goal remains active.

## Relational reconciliation and SVG sizing — fixed 2026-11-24

[JS13-L65](jube/JS_Issue_Ledger.md#js13-l65) guards leading sibling relations
with their enclosing selector anchors. Native [RI-223](<Radiant_Issue_Ledger (fixed).md#ri-223>)
keeps unrelated inline-style writes local, and [RI-222](<Radiant_Issue_Ledger (fixed).md#ri-222>)
transfers a definite SVG height through its natural ratio before fallback sizing
(**D8.4.4 / D9.1.1v4 / D9.1.3v2 / D9.5.6v2**).
All 65 focused checks pass. Milestone baselines run once: 630/630 dynamic and
3851/3852 static, retaining the exact previously recorded failure. Swag now
captures in 81.6 seconds after an earlier timeout; Maven's card text is readable.
Both keep major reviews for missing UI. Inventory remains **93 high, zero
critical, 974 low**; capture timing remains unchanged (**D10.1.7**).
[Evidence](../test/online/comparison/repairs.html#round-173).

## Root-positioned reflow — fixed 2026-11-24

[RI-221](<Radiant_Issue_Ledger (fixed).md#ri-221>) restores NVD's main content
by recalculating root-positioned descendants after the root height settles,
using the existing native containing-block and positioning helpers
(**D9.1.1v4 / D9.1.3v2**). All 59 focused checks pass. The milestone layout
baselines pass 630/630 dynamic cases and 3851/3852 static cases; the sole
static failure exactly matches the previously recorded `dom_view_role_nested`
result. Inventory is **93 high, zero critical, 974 low**. Capture timing remains
unchanged (**D10.1.7**).
[Evidence](../test/online/comparison/repairs.html#round-172).

## Text-element fragment tokenization — fixed 2026-11-24

[LI-111](<Lib_Input_Issue_Ledger (fixed).md#li-111>) fixes script `innerHTML`
source corruption by sharing Input's existing text-context tokenizer selection
(**D9.1.1v4 / D9.1.3v2**). Both new failing script regressions are repaired;
all 36 focused native, lexer and rendered DOM controls pass. The existing
raw-text script-mode limitation remains. No live-page clearance is attributed
to this parser repair.

A separate current-release review clears Infermedica, Wine Investment's home
and FAQ pages, and Setpoint. Further review clears Xolo and Vivid. Inventory is
**94 high, zero critical, 973 low**. Azure retains both missing top navigation
rows; NVD's footer overlaps its main content. Remote and Swag exceed the
150-second diagnostic deadline. Swag's sampled startup spends most time in
whole-document recascading; its mutation trigger is not yet isolated.
Lokalise retains its missing consent panel; Fable's browser receives unstyled
prerender HTML while Lambda renders the styled live application. References,
URLs and the 1000ms post-load frame remain unchanged (**D10.1.7**).
[Evidence](../test/online/comparison/repairs.html#round-171).

<a id="lr12-71"></a>

## LR12-71 — The viewer image prepass enters an uninitialized JavaScript realm

<a id="lr12-71"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-71>).

## CSSOM style notification lifetime — fixed 2026-11-23

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#cssom-style-notification-lifetime>).

## Normal document startup admission — fixed 2026-11-23

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#normal-document-startup-admission>).

Aircall's application DOM remains empty and Dayos retains its loading cover.

## Online selector-parser repair — 2026-11-23

Input-owned [LI-105/LI-106](<Lib_Input_Issue_Ledger (fixed).md#li-106>) repair
valid double-hyphen identifiers and invalid functional-selector recovery
(**D9.1.1v4 / D9.1.3v2**). Anam's cookie-only hiding rule had broadened to
all body divs. About now clears major review; Home's gallery returns but its
headline/actions remain missing. The shared 1000ms frame and admission limits
are unchanged (**D10.1.7**). All 32 focused render checks and 20 selector-group
tests pass; the milestone has 630 dynamic passes and 3851 static passes with
the previously recorded `dom_view_role_nested` failure retained.

## Class mutation invalidation and old-value lifetime — fixed 2026-11-23

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#class-mutation-invalidation-lifetime>).

## CSS dependency overinvalidation — fixed 2026-11-23

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#css-dependency-overinvalidation>).

The Swag capture still reaches its deadline.

## Current online article-image review — 2026-11-23

WebKit Blog's current matched-frame recheck clears its missing-large-images
review after the shared loading repairs. Its article grid, large images and
text render; smaller header differences remain. New articles and a changed
leading order are recorded separately as reference maintenance under
**D10.1.7**. The previous pair and review history remain archived; no complete
historical improvement is attributed to the timer fix. Inventory is now
**105 high, zero critical, 962 low**. All 280 JavaScript unit tests pass at
the three-fix milestone; full Lambda/Radiant baselines were not repeated.
Evidence: [comparison round163](../test/online/comparison/repairs.html#round-163).

## Nested browser timer scheduling — fixed 2026-11-23

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#nested-browser-timer-scheduling>).

## Script-free document image completion — fixed 2026-11-23

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#script-free-document-image-completion>).

Azure's client-created navigation remains absent.

## Computed custom-property serialization lifetime — fixed 2026-11-23

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#computed-custom-property-serialization-lifetime>).

<a id="online-framerauth-layout-timeout"></a>
## FramerAuth startup and remaining hero omission

**PARTIAL, 2026-11-21: load timeout resolved by RI-173; hero omission remains.**
The current native request loads and captures in 70.04s at the unchanged
150-second deadline and 1000ms post-load frame. Repeated SVG stroke-phase
attribute mutations were forcing HTML flow for otherwise paint-only animation
batches. [RI-173](Radiant_Issue_Ledger%20%28fixed%29.md#ri-173) records the shared
repair and focused qualification. The current matched browser/native pair
retains the manual high review. Browser instrumentation records opacity
Web Animations from an authored 0.001 to 1 on the hero heading/copy/actions;
automatic native Web Animations playback remains a documented feature gap.
No visibility or clock override is used. Evidence: `temp/online-visual-round125/`.

**Earlier evidence, 2026-11-20; root cause then unconfirmed.** After JS03-L3 and JS13-L27,
the current FramerAuth (`https://framerauth.com/`) diagnostic no longer logs
the former Framer fatal TypeError, but repeated layout work reaches the
unchanged 150-second outer capture deadline. No PNG is produced. The output
reports more than 30,000 block-content entries during startup. This resembles
the current Primer/Dock geometry-reconciliation stalls, but a shared cause is
not established. Native/host ownership follows **D9.1.1v4 / D9.1.3v2**.

The prior canonical high-severity pair is retained and the failed current
attempt is explicitly reported as a diagnostic. This blocks a new FramerAuth
comparison, not the independent title/stack repairs. Do not raise timeouts,
disable script layout or claim an elapsed-time improvement over a renderer
that exits the client path early with an error. Evidence:
`temp/online-visual-round118/saas_landing_207/`.

**2026-11-21 recheck:** JS13-L29 removes irrelevant preload/icon stylesheet
invalidation in focused controls, but the current FramerAuth diagnostic still
reaches the unchanged 150-second deadline without a PNG. Cache tracing shows
later repeated inline-style batches, including animated transforms, carrying
an unknown presentation-property code. This identifies the next investigation
path; it does not prove that those writes can bypass layout safely. The prior
canonical pair remains unchanged. Evidence: `temp/online-visual-round120/`.

**2026-11-21 CSSOM recheck:** JS13-L30 and RI-170 preserve authored
attribute notifications and property identity, and consume admitted paint
invalidation. JS13-L31 removes unrelated keyframe dependency fallback. The
combined release passes 23 focused controls; established-transform controls
need one layout instead of eleven. FramerAuth now records known transform
properties, but still reaches 150 seconds without a PNG. No live speed or
page-clearance claim follows from those controls. Its canonical comparison
remains high. Evidence: `temp/online-visual-round121/` and
`temp/online-visual-round122/`.

## Post-merge online renderer build repairs — 2026-11-21

The form-scan and build repairs are recorded in [LR12-65](<Lambda_Issue_Ledger (fixed).md#lr12-65>).

<a id="durable-scratch-spool-amplification"></a>
Scratch spool durability amplification was fixed and moved to the
[fixed ledger](<Lambda_Issue_Ledger (fixed).md#durable-scratch-spool-amplification>).

## Background Lambda promotion builds single-definition images — 2026-11-19

**Status:** OPEN. D8.3.3 specifies bounded direct-callee clusters. The
production queue calls `lambda_mvp_compile_function_snapshot`, whose snapshot
branch assembles only the target. The cluster collector still serves the
synchronous harness path for retaining a satellite across a LambdaJS native
export request. Collect the cluster on the evaluator and give the worker its
chosen definitions as frozen input under D8.3.4. Check publication when a
member also has a pending promotion, and retain the image before installing
the first entry. See the
[retirement audit](impl/Lambda_Impl_Interpreter_MIR_Unification.md#remaining-candidates-from-the-second-pass).

## LR12-65 — Form validity scan blocks the Lambda host build

<a id="lr12-65"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-65>).

<a id="lr12-66"></a>

## LR12-66 — FIXED

The host tests now use the optional containment and fragment-geometry groups.
See the [fixed record](<Lambda_Issue_Ledger (fixed).md#lr12-66>).

<a id="lr12-67"></a>

## LR12-67 — FIXED

The animation fixture retires effects before destroying their mock targets.
See the [fixed record](<Lambda_Issue_Ledger (fixed).md#lr12-67>).

<a id="lr12-68"></a>

## LR12-68 — FIXED

The host baseline exercises real stylesheet owners and standard line clamping.
See the [fixed record](<Lambda_Issue_Ledger (fixed).md#lr12-68>).

<a id="lr12-69"></a>

## LR12-69 — FIXED

Parser-head staging publishes child arrivals to mutation observers. See the
[load-time cascade repair](<Lambda_Issue_Ledger (fixed).md#lr12-69>).

<a id="lr12-70"></a>

## LR12-70 — FIXED

Both execution-tier parity tests pass after the JIT declaration optimizer
checks the AST kind before accessing the binding. See the
[fixed record](<Lambda_Issue_Ledger (fixed).md#lr12-70>).

<a id="lr12-67"></a>

## LR12-67 — `dom.set_attribute` stores a numeric list as an empty string

**OPEN**, reproduced on 2026-11-21 in Lambda `view` documents. No `S#`/`D#`
ruling covers it; the Lambda `import dom` surface is ES36 in the DOM API design.
`set_attribute` declares `value: string` and converts the value through
`dom_to_attr_cstr` → `js_to_string`. A Lambda numeric list such as
`[2.0, 1.0, 5.0]` or `[2, 1, 5]` becomes `""`. A string list gives `"x,y"` and
a number gives `"2.5"`. WebIDL DOMString conversion would give `"2,1,5"`, or
the call should be rejected as a type error. The silent empty value loses the
data. In Homer Studio, a scene3d camera `position` written this way during an
orbit drag became `""`, scene3d rejected the camera, and the stage stayed blank
until the next re-render. The studio now passes a string. The array branch of
`js_to_string` handles `LMD_TYPE_ARRAY_NUM`. The empty result comes from its
`toString` lookup or element access on a Lambda numeric array; this is
unconfirmed. Probe:
`~/Projects/Homer/studio/temp/auto/attr_conv.ls` with `attr_conv.json`.
[Attribute conversion](../lambda/dom/dom.cpp#L15406) · [Array ToString](../lambda/js/js_runtime_value.cpp#L640)

<a id="lr12-64"></a>

## LR12-64 — FIXED

Captured Node content accessors, registered detached mutation ownership and stable observer oldValues are qualified in the [fixed record](<Lambda_Issue_Ledger (fixed).md#lr12-64>).

<a id="lr12-62"></a>
The interpreter object-method effect-bound fix is recorded under S12.1.6v3
and D7.1.1v4 in the [fixed ledger](<Lambda_Issue_Ledger (fixed).md#lr12-62>).

## LR12-64 — Split host expects DOM and HTML declarations missing from its Input pin

**Status:** OPEN, 2026-11-20. Lambda `27d7f65817` with Input `3c41675`
fails to compile the split release host before the view-property refactor.
`dom.cpp`, `dom_events.cpp`, and `dom_formdata.cpp` use fields and declarations
absent in the pinned Input headers, including `DomToggleTaskTracker`,
`form_constructing_entries`, and `Html5ParseOptions::allow_declarative_shadow_roots`.
Reproduce with `make build-lambda-split SPLIT_PROFILE=release`. Input and Radiant's
release archives build separately. The mismatch blocks integrated validation,
while a native Radiant client can still exercise static layout. Provider ownership
is governed by D9.1.1v4 and D9.1.3v2. The baseline failure is captured in
`temp/view-prop-groups/build-before.log`.

## LR12-63 — JavaScript DOM fixtures fail in the Lambda baseline

**Status:** OPEN, 2026-11-19. The Lambda baseline reports exit 139 for
`dom_get_root_node`, `dom_replace_children` and
`regression_dom_template_fragment`, and an output mismatch for
`dom_module_props`. All four fail again in an isolated `test_js_gtest` rerun.
The cause and whether the current shared build artifacts contribute remain
unconfirmed. D8.4.1 and D9.5.5 cover the JavaScript runtime and DOM carrier
boundary. Evidence is in `test_output/test_js_gtest.log` from the baseline;
the separately recorded media playback stall also recurred in that run.
The Hotwire HTTP client fixture likewise exited 139 in an unrestricted
loopback rerun (`temp/sheet-clock/hotwire.log`); its relationship to the DOM
fixtures is unconfirmed.

On 2026-11-22, `dom_document_location_to_string` and `dom_module_props`
produced identical mismatched output on the hosts built before and after
RI-214. The unrestricted Hotwire auto-tier replay also stopped after the
first server response on both hosts. Evidence is in
`temp/radiant-ten-under-five/lambda-controls/`.

On 2026-11-24, the two identity fixtures were updated to assert the shared
`Location` instance and `Node` inheritance from `EventTarget` under
D8.4.4 and D9.5.4. The [Hotwire implementation record](impl/Lambda_Impl_Hotwire.md)
tracks the separate fragment insertion regression.

<a id="lr09-35"></a>
## LR09-35 — Disk watch can miss the first creation in the Lambda baseline

Fixed and archived. See the [macOS watch registration fix](<Lambda_Issue_Ledger (fixed).md#lr09-35>).

<a id="lr07-73"></a>
## LR07-73 — Windows UNC context directories are projected as local paths

**Status:** OPEN, 2026-11-18. Under S2.4.5v6, Windows projects every explicit
named host to its UNC namespace, including the current machine; `localhost`
remains the local provider. UNC `localhost` capture maps to the actual host
name. `shell_get_hostname` uses `GetComputerNameA` on Windows, which returns a
NetBIOS name; Microsoft documents Windows NetBIOS names as uppercase, so a
successful lookup for a machine named `localhost` should yield a distinct
named spelling. The helper returns lowercase `localhost` on lookup failure,
and capture declines that ambiguous result. Portable parser and projection
tests pass on the host; the provider and OS APIs still need a Windows run
under S2.4.5v6 and S2.4.8. [Computer naming rules](https://learn.microsoft.com/en-us/troubleshoot/windows-server/active-directory/naming-conventions-for-computer-domain-site-ou) · [GetComputerNameA](https://learn.microsoft.com/en-us/windows/win32/api/winbase/nf-winbase-getcomputernamea)

<a id="lr07-72"></a>
## LR07-72 — GC effect audit conflates unrelated function names

**Status:** PARTIAL, 2026-12-23 (D6.3.2, D6.3.3). The effect audit
now resolves lexical namespaces, classes, qualified calls and file-local
definitions. The recheck reports 39 findings. Constant-argument branches,
unresolved edges and the companion root rollback check remain open.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

**Original report, 2026-11-18.** The `utils/check_gc_effects.py` call graph
groups definitions by unqualified name. Its traversal follows unrelated
functions with common names such as `write` and `set`, producing thousands
of spurious paths and preventing `make test-gc-rooting` from completing.
The check also follows both sides of constant-argument branches, so those
reports need separate review. Resolve symbols and call sites without weakening
the D6.3.2 and D6.3.3 effect and root requirements. The companion
`check_gc_root_hazards.py` also treats persistent root registration with an
error-path rollback as a transient pair in `doc_context_install`,
`lambda_security_path_cache_store`, and `write_set_record`. The unrelated baseline
failure was previously recorded in the static-module design.
[Static-module checkpoint](Lambda_Design_Static_Modules.md)

## Isolated Radiant replay costs in Lambda — 2026-11-19

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#isolated-radiant-replay-costs>).

## LR12-61 — Identical CSS-dependent metadata forces layout again

<a id="lr12-61"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-61>).

## LR12-60 — Dataset metadata writes force avoidable geometry layouts

<a id="lr12-60"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-60>).

## LR12-59 — Event dispatch continues after host execution termination

<a id="lr12-59"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-59>).

## LR12-58 — Selected CSS frames lose effects at loader layout checkpoints

<a id="lr12-58"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-58>).

<a id="lr12-57"></a>
## LR12-57 — Bounded script admission leaves production hydration incomplete

**Status:** OPEN, 2026-11-18; capability/admission gap, not a confirmed JavaScript
semantic defect. Browser-host admission belongs to Lambda (**D9.5.6v2**).

Rogo's current document admits its Turbopack runtime, whose queue push override
is installed, while the Next bootstrap queue is not consumed. Two fetched
required dependencies are 158,957 and 207,242 bytes, exceeding the existing
128 KiB pre-layout async/defer admission cap. Their HTTP requests succeed. A
reduced own-array-push override passes both AST and MIR execution, excluding that
suspected dispatch defect. Increasing source budgets has not been qualified as
a fix; the later runtime requirements and rendering outcome remain unproven.

**2026-11-21 Setpoint recheck:** the current Astro entry remains 239,880
bytes against the 131,072-byte pre-layout defer limit. The loaded native
snapshot remains behind its initial gray cover. The same URL/hash and size were
already present in round18's diagnostic observations; this is not a newly
isolated semantic failure. The current source and size record are retained in
`temp/online-visual-round123/setpoint-module-0.{js,json}`. No limit changes.

This explains an admission barrier, not complete browser-framework parity.
Do not bypass admission or pretend that a longer snapshot window executes
skipped bundles. The current online page remains high. Exact chunk sizes and
bootstrap probes are retained under temp/online-visual-round83/ and round82/.

Round89 records a second concrete admission barrier on Affinity. Initial markup
keeps the four hero artwork panels inside `.Du9A7g` at opacity0 until client
startup supplies its visible class. All four stored image files are complete
(239238,338211,821357,567800 bytes); image availability alone does not reveal
that wrapper. Three required deferred bundles contain289144,174026 and323493
bytes, each above the unchanged128KiB pre-layout cap. This establishes a startup
admission barrier, without claiming that raising it would complete framework
execution. RI-136 independently repairs its native navigation coordinates;
the artwork omission and high review remain. Source, script/cache inventory and
qualified capture are in `temp/online-visual-round89/affinity/` and
`affinity-qualified/`. No opacity override or budget increase is adopted.


## LR12-56 — Web Animations excludes a supported shorthand before native parsing

<a id="lr12-56"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-56>).

Automatic Web Animations playback remains incomplete.

## LR12-55 — TreeWalker discards NodeFilter and lets cleanup delete all text

<a id="lr12-55"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#lr12-55>).

## Reader record contracts and input boundaries — 2026-11-17

<a id="reader-record-contracts"></a>

The reader record admission repair is archived with its [resolution and verification](<Lambda_Issue_Ledger (fixed).md#reader-record-admission>).

**Usability residue:** the reader needed explicit state types at spread
bindings, and a shared `TextScan` constructor where branch-result joins lost
field precision. `if (value is int)` does not yet prove an int admission in
the staged narrowing probe; the category-code input boundary explicitly
converts and recovers to the standard code. Qualified imported type names
also require a local binding (`let Reader = reader.Reader`) before use in
annotations, as documented in Lambda_Modules. These are recorded use cases,
not reasons to add blanket `any^` results. Reproductions and qualification:
[reader refactor record](impl/Lambda_Impl_Latex_Script_Engine.md#reader-records-and-error-boundaries--2026-11-17).

<a id="tex-open-record-extra-storage"></a>

[Open record admission erased overwritten extra fields — fixed record](<Lambda_Issue_Ledger (fixed).md#tex-open-record-extra-storage-fixed>).

<a id="tex-nullable-pointer-union"></a>

[Nullable pointer admission lost its scalar tag — fixed record](<Lambda_Issue_Ledger (fixed).md#tex-nullable-pointer-union-fixed>).

<a id="tex-imported-record-type"></a>

### Imported type bindings in record fields

[Fixed and archived](<Lambda_Issue_Ledger (fixed).md#tex-imported-record-type>).


### Guard narrowing after `is int` — OPEN enhancement

<a id="reader-is-int-narrowing"></a>

**Requested 2026-11-17.** The reader's category boundary still needs a checked
conversion after a positive type guard:

```lambda
if (custom is int) {
    let code = int(custom) ^ { standard };
    // validate the category range using code
}
```

Replacing that conversion with `let code: int = custom` inside the guarded
branch still produces E241, then E208 when the binding is returned from a
clean int function. This was reproduced on interpreter and JIT using the
final reader-refactor release host; see
temp/reader-refactor/narrowing-explicit-binding-fails.ls and
narrowing-review-{interp,jit}.{out,err}.

**Desired enhancement:** retain the positive `is int` fact for the tested,
unchanged binding inside the branch. Direct reads, typed local bindings,
arguments and returns should reuse that proof, without requiring conversion
or inventing an admission-error alternative. A reassignment must invalidate
the old fact, and a branch join must retain only facts established on every
incoming path. This preserves strict admission (S11.4.1v5) and error membership
(S11.4.3); it does not permit discarding unrelated error outcomes. S11.2.1
already specifies narrowing of `~` in a type-match arm. General flow-sensitive
narrowing remains an open design item in SO9; this entry identifies a concrete
use case and does not claim an implementation or a new normative ruling.

The reader's ambiguous capture recovery and independently optional result
fields are package design cleanup, not additional Lambda language issues.

<a id="reader-constrained-error-return"></a>

**Constrained error unions:** the prior shared-core/compiler repair is
[archived in the fixed ledger](<Lambda_Issue_Ledger (fixed).md#reader-constrained-error-return-fixed>).
**Current checkout follow-up (2026-11-18): FIXED in Input LI-076.** The shared
`lambda_type_accepts_error` and `lambda_type_accepts_null` walks again follow
constrained bases (S11.4.2v3, S11.4.6v4). The unchanged
`constrained_error_return` golden passes in AUTO, interpreter and JIT, including
forced/poisoned GC in both explicit tiers. The native runtime/error suite passes
340/340 with additional nested-nullability and top-exclusion assertions; 11
related goldens pass per tier. The full Lambda baseline passes 7,604/7,604;
the Input baseline passes 5,324 tests with three skipped cases. See
[Input LI-076](Lib_Input_Issue_Ledger.md#li-076).
Evidence: `temp/constrained-error-fix/`. No compiler or golden workaround.

**Performance residue: OPEN.** Three interleaved same-host release/JIT pairs
over 8,000 tokens preserve exact output. On the final pinned host, median
process CPU is 0.1999 seconds for the previous reader and 0.3184 seconds for
the first typed revision (1.59x). A later capture/EOF refactor measured
0.3236 versus 0.3262 seconds (1.008x) against that first typed revision on
the same host, with identical output; see release-token-bench-v2.json.
This includes startup and JIT compilation; it does not isolate hot scanning,
record admission, helper calls or changed scanner loops. Profile before
attributing the cost or changing admission/storage rules (S7.7.2v2, D3.4.6).
The scripts, per-sample output hashes and timings are in
temp/reader-refactor/release-token-bench-final.json; scope and host identity are in
the implementation record above.

## Numerical domain outcomes and total queries — 2026-11-17

<a id="numerical-query-conventions"></a>

The [total query input migration](<Lambda_Issue_Ledger (fixed).md#total-query-input-handling>) is also archived.

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#numerical-domain-outcomes>).

<a id="http-url-diagnostics"></a>

## HTTP debug/error logs can expose signed URL queries

[Fixed and archived](<Lambda_Issue_Ledger (fixed).md#http-url-diagnostics>).

## HTTP header map allocation fails after large sync capture — 2026-11-17

**Status:** Investigating. After a 1 MiB random-file capture, both a direct and
background `io.fetch` to the local S3 backend return code 309 while constructing
the response headers. The same request succeeds in a fresh process. Reproducer:
`temp/wasabi-integration/http-after-scan.ls`; test data and credentials are
isolated. The diagnostic release build confirmed that the shared shape tree rejects
the first header transition after capture; whether the graph or per-node fanout
limit was reached has not been distinguished. The old fetch code
incorrectly reported that as out-of-memory. The fix uses the existing private
shape fallback and copies temporary header names into its owning pool. Build and
regression verification are in progress; see [the sync checkpoint](impl/Lambda_Impl_Sync_Wasabi_Demo.md).
Runtime map shapes and precise roots follow D3.4.3 and D6.3.

## Online resource-timing interface branding — 2026-11-17

<a id="online-resource-timing-brand"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-resource-timing-brand>).

## Online Window.document accessor binding — 2026-11-17

<a id="online-window-document-accessor"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-window-document-accessor>).

## Online StorageEvent bootstrap interface — 2026-11-17

<a id="online-storage-event"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-storage-event>).

Coda's API 403 remains unexplained.

An independent Influx diagnosis confirms authored body visibility:hidden whose
277,099-byte deferred module is skipped by the unchanged 131,072-byte admission
limit. Its theme callback normally reveals the body. No limit increase or
unhide is adopted. Primer's saved orange cover retains an authored mid-animation
custom property, and Jetty's raw image is a transparent GIF until script updates
it; neither establishes a native paint/sizing bug.

## Online dynamically inserted script preparation — 2026-11-17

<a id="online-dynamic-script-preparation"></a>

**Status:** PARTIAL, 2026-11-22. DOM-created inline classic scripts now use the
document's evaluator at post-connection. Atomic insertion snapshots candidates
and checks that each is still in the preparation document when its turn comes.
Fragment markup stays inert, started script clones retain the started bit,
and nested classics defer their jobs until the enclosing script checkpoint.
The standalone probe and same-origin XHR reduction now turn green. Tests cover
AST and MIR execution. Dynamic classic and module external scripts and their
async/ordered scheduling are implemented. Dynamic inline modules and body
parser-arrival replay remain open. See the round153 and round157 qualifications
below.
**Task blocker:** no for independent layout repairs. Host/DOM ownership follows
**D9.1.3v2**, shared tier contracts **D8.4.4**, and capture timing **D10.1.7**.
No formal ruling or capture budget changes.

**2026-11-21 Attentive follow-up:** a valid initial Vimeo iframe and the
unmodified current player SDK pass the same constructor control in Lambda
and Chromium. On the retained full page, consent code removes iframe URLs
into `fs-consent-src` and disables the three SDK scripts. Chromium at the
1000ms frame has those scripts at type `fs-consent`, no `src`, and no Vimeo
global. Native executes the earlier collected SDK sources and then reports
three invalid-embed exceptions against the now-empty iframe URLs. This
persists after the independently qualified EventTarget repair JS13-L39.
The remaining defect is preparation against stale parser-task metadata,
not the Vimeo URL predicate or attribute reader. Correct scheduling must
distinguish changes before preparation from changes to an already-prepared
deferred script; blindly rechecking attributes at execution would be wrong.
No consent bypass, forced URL restoration or late execution filter is added.
Evidence: `temp/online-visual-round148/attentive-diagnostic.log`,
`attentive-probe-lambda-output.log`, `browser-attentive.json`, and
`attentive-after/` (**D8.4.4 / D9.5.6v2 / D10.1.7**).

**2026-11-21 parser preparation repair:** FIXED for live task snapshots and
head parser arrivals. The source scan now acts as a preload scan; each parser
candidate snapshots its current attributes, text and document base at its
preparation turn. Existing fetches are reused when the URL is unchanged.
Preparation precedes assignment to the existing defer/async queues, so later
attribute changes do not alter a prepared script. Native queue pins preserve
removed script identities, and adoption into another document cancels execution
against the original preparation document. Head staging remains silent; resume
publishes each new segment through the next script once, before its observer
checkpoint. The existing collector, resource policy, evaluator and source caps
are reused (**D8.4.4 / D9.5.6v2 / D6.3.3 / D5.5.1**). The HTML preparation
contract is [script preparation](https://html.spec.whatwg.org/multipage/scripting.html#prepare-the-script-element).

Thirteen shared controls cover disabled/redirected scripts, inline text,
activation, scheduling, prepared source retention, removal, adoption and head
segment visibility. All pass in the default host and MIR and in Chromium.
The final focused batch passes **64/64**, with **13/13** additional MIR cases
and **630/630** JavaScript layout baseline cases. The independent
[adoption teardown repair](<Lambda_Issue_Ledger (fixed).md#online-foreign-document-retirement>)
is archived. Evidence: `temp/online-visual-round152/`
(`qualified-focused.log`, `qualified-mir.log`, browser preparation results,
and `baseline-js-results.txt`). No clock, source budget or public state layout
changes; no full multi-category baseline or catalog capture sweep.

**Remaining body-arrival gap:** current Attentive still executes its three
body SDK tasks and reports the same invalid-embed errors. Its old/new native
pixels are identical; the refreshed browser pair remains **67.46% mean error /
91.47% changed area**, with a blank native frame. A minimal equivalent observer
disables the head script after repair, but misses the body script; Chromium
disables both. The post-DOM host does not replay body parsing/insertion arrivals.
The head repair does not complete incremental document parsing, and no body
notification shortcut or consent bypass is added. Evidence:
`body-arrival-probe.log`, `body-arrival-results.json` and
`live/saas_landing_123/` under round152. Attentive remains high severity;
dynamic modules and broader parser progression remain open
(**D9.5.6v2 / D10.1.7**).

**2026-11-21 Kotlin follow-up:** the current 2,032,728-byte parser-inserted
classic application bundle is admitted and executes; the qualified native
capture still shows its loading spinner. Bootstrap waits for i18next's
initialization promise. Its backend requests the en-US translation through
Webpack's `l.e(61)`, which appends a classic external script and awaits its
load/registration. The native post-connection callback
`prepare_connected_inline_script` excludes elements with `src`, so this
path cannot complete. This is the existing dynamic external preparation
gap, separate from initial script admission and native layout. Ownership
remains **D8.4.4 / D9.5.6v2**, with capture policy **D10.1.7**. No synchronous
append loader, fabricated load event, forced reveal or budget change is
introduced. Evidence: `temp/online-visual-round135/kotlin.html`,
`kotlin-app.js`, and `kotlin-current/` (release collected/settled task trace,
loadOK, 1000ms post-load, 9805.90ms capture). No canonical image is replaced.

**2026-11-21 dynamic classic external repair:** connected external classics now
prepare once from live DOM metadata and use the existing asynchronous fetch,
classic evaluator and host task queue. Default-async sources run by completion
order; setting `async=false` before preparation preserves insertion order.
Each source has its own task and microtask checkpoint. Prepared URLs survive
attribute changes and removal, and adoption checks the preparation document.
`currentScript`, load/error delivery, empty-URL handling and load blocking share
the existing scheduler. Reflected `src` writes now pass through the common
attribute setter, including observer attribute names and old values. Native
resource discovery yields script acquisition to the installed script host,
avoiding duplicate requests. No synchronous append loader or fabricated event
is introduced (**D8.4.4 / D9.5.6v2 / D6.3.3 / D9.1.3v2**).

The existing 5MiB per-source, 20MiB queue and 128KiB async/defer execution
limits remain unchanged. The existing 250ms load boundary pumps pending fetches
without advancing the selected virtual clock. Twenty Chromium controls cover
ordering, chains, removal, clones, connected IDL/setAttribute changes, errors,
empty responses, adoption, inert/unsupported scripts, observer metadata and a
script-created first remote stylesheet. Two extra controls retain the large
async/ordered source caps. The pre-Location candidate passes 95 focused host
checks and eight additional MIR cases. Evidence: `temp/online-visual-round153/`
(`focused-candidate.log`, `focused-mir.log`, `browser-dynamic*results.json`).
The stylesheet initialization defect is [RI-188](Radiant_Issue_Ledger.md#ri-188).

Kotlin's 10,929-byte translation chunk now executes. Its third-candidate frame
advances from a spinner to the header and language tabs, then a React error
fallback. The next reduced cause is missing enumerable Location components;
that repair and final page qualification are recorded in
[JS13-L40](jube/JS_Issue_Ledger.md#js13-l40). Dynamic modules, body parser-arrival
replay and broader incremental parsing remain open. This repair alone does not
clear the whole page or change capture policy (**D10.1.7**).

**Round153 final qualification:** the separate live Location repair
[JS13-L40](jube/JS_Issue_Ledger.md#js13-l40), finite-request checkpoint repair
[JS13-L41](jube/JS_Issue_Ledger.md#js13-l41), and virtual immediate repair
[JS13-L42](jube/JS_Issue_Ledger.md#js13-l42) complete the next bootstrap steps.
Kotlin now renders the documentation article, cards and current version;
its sidebar navigation remains absent. The matched1000ms pair is still high
at10.62% mean error /22.60% changed area. No whole-page clearance is claimed.
The prior renderer showed a spinner; image score alone does not represent
that content recovery. The final shared batch passes60 focused controls;
the JavaScript layout baseline passes630/630 once at this milestone.
The source caps, capture window and watchdog remain unchanged. No full
multi-category baseline or catalog sweep is repeated. Current evidence is
`temp/online-visual-round153/qualified-focused.log`, `baseline-js-results.txt`
and `live/kotlin_docs/final/`.

**2026-11-21 AWS follow-up:** the public documentation entry
`/assets/r/awsdocs-main-landing-page.2.0.0.js` is only6,743 bytes, but its
bootstrap awaits30 Webpack chunk promises before calling the page renderer.
Its loader creates external script elements and waits for their registration.
The retained initial HTML contains the page data in a hidden encoded-XML input,
rather than rendered main content. This is another concrete dependency on the
same dynamic external preparation gap; the small entry size does not establish
that the application has executed. Subsequent chunk admission/runtime support
is unqualified, and no new live capture or clearance is claimed. Evidence:
`temp/online-visual-round146/aws-landing.js` and
`temp/online-visual-round2/documents/aws_docs.html`. No synchronous append
loader, fabricated completion, source-limit or clock change is introduced
(**D8.4.4 / D9.5.6v2 / D10.1.7**).

**Round154 AWS qualification:** the completed dynamic classic path executes
26 current chunks. Four mandatory application chunks remain above the
unchanged128KiB async/defer cap:136065,440498,810439 and176737 bytes; a separate
329470-byte telemetry script is also skipped. The native before/after images
are identical and blank. The fresh browser pair remains high at12.86% mean
error. This advances acquisition/execution support without completing AWS
startup; no limit is raised or whole-page clearance claimed. Evidence:
`temp/online-visual-round154/live/aws_docs/`, with opt-in task diagnostics.
Kotlin's remaining transparent sidebar is separately reduced to the
[network/virtual-clock timing gap](jube/JS_Issue_Ledger.md#js13-l43), rather than
missing TOC data or geometry (**D8.4.4 / D6.4.4 / D10.1.7**).

**2026-11-22 dynamic external module qualification:** the existing connected
script preparation path now admits external modules and reuses the module
evaluator, strict lexical scope, relative imports, import.meta URL and module
evaluation cache. Dynamic inline modules remain outside this increment.
Thirteen native module controls cover ordering, removal, connected src,
failed fetch, runtime throw, imports, repeated URL evaluation, the existing
source cap and callback timer/chain ordering. Together with 25 classic controls
they pass 38/38. Three new callback cases also pass on MIR and Chromium; twenty
related request-timing and parser-preparation controls pass. The JavaScript
layout baseline passes 630/630 once at this milestone. The nested source
drain crash exposed during qualification is fixed in
[JS13-L45](jube/JS_Issue_Ledger.md#js13-l45).

Wine Investment now completes its small modules and captures without the
previous double free. Its regional dialog is still absent; no visual clearance
is claimed. NVD's current 2,691,323-byte module and Wine's 548,012-byte tag-manager
source still exceed the unchanged 128KiB scheduled-source limit. The latter
observation alone does not establish the dialog's complete dependency graph.
Evidence: `temp/online-visual-round156/{nvd-main.js,wine-core.js}` and
`temp/online-visual-round157/`. Ownership and host contracts remain
**D8.4.4 / D9.5.6v2 / D6.3.3 / D10.1.7**.

**2026-11-20 Aircall follow-up:** its 27,863-byte OneTrust stub executes, receives
the domain configuration (HTTP 200, 7,140 bytes) and geolocation (HTTP 200,
59 bytes), and appends `otBannerSdk.js`. The current host preparation callback
handles inline classics and excludes elements with `src`; dynamic external
execution remains open. The consent dialog is still absent in the current
1000ms capture. JS13-L22 separately repairs the inconsistent HTTP user agent;
Aircall's before/after native pixels are identical, so that repair is not a
visual clearance. Both independent endpoint profiles receive the same bot flag.
Evidence: `temp/online-visual-round111/aircall-sdk-probe.log` and paired captures. The exact
SDK fetched with the shared HTTP profile in round116 is 585747 bytes, above the
unchanged 128 KiB pre-layout async/defer cap. This is an additional admission
barrier, not evidence that implementing download alone would restore the dialog.
No partial synchronous append loader or budget increase was adopted.


On the original renderer, a newly created classic script with text assigned through HTMLScriptElement.text
and appended to document.head never executes. The standalone inline-script.html
probe logs only DYNAMIC_APPEND_RETURNED. Chromium logs DYNAMIC_SCRIPT_RAN before
that message and paints lime. The HTTP dynamic-settings.cjs reduction also
receives its XHR response with status200 in both engines, then appends its source.
Lambda logs SETTINGS_RESPONSE/SETTINGS_APPEND_RETURNED but never executes the
finisher; its white startup cover stays present. Chromium runs the finisher and
removes the cover. Thus this reduction is not a font wait, failed transport or
nonzero timer requirement.

The [HTML script preparation lifecycle](https://html.spec.whatwg.org/multipage/scripting.html#prepare-the-script-element)
governs when a connected element runs. The loader's `document.write` callback
still uses parser insertion and its own insertion cursor.

Archived Monese065 and Mode173 bootstraps create a VWO cover and load settings
through XHR followed by this script-text/append pattern. Their original captures
were white. The local reduction now works. These archived application captures
still need requalification with their remote settings and authored timers.

Evidence: temp/online-visual-round51/{inline-script.html,inline-script.log,
inline-browser.log,dynamic-settings.cjs,dynamic-settings-result.json}; pin
c4820dc947adc9c460968a46f86aad343a1428682900eb50d91f038b7f496b50.

## Online foreign-document adoption retirement — 2026-11-21

<a id="online-foreign-document-retirement"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-foreign-document-retirement>).

## Online observer zero-area intersections — 2026-11-17

<a id="online-observer-zero-area"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-observer-zero-area>).

## Online console inspection bindings — 2026-11-17

<a id="online-console-inspection"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-console-inspection>).

The Squarespace hero remains absent at the selected frame.

## Online DOM comment anchors — 2026-11-17

<a id="online-dom-comment-anchors"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-dom-comment-anchors>).

## Invalid select timeout silently disables the deadline — 2026-11-17

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#select-invalid-timeout>).

## Refreshing propagated recursive calls invents operator errors — 2026-11-16

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#propagated-operator-refresh>).

## Shared host artifacts retain benchmark snapshot headers — 2026-11-16

**Status:** OPEN build-configuration hazard; the CSS Shapes qualification uses
an isolated current-source host. The exact invalid-free mechanism remains
unconfirmed. D9.1.5 governs build identity, and D9.1.1v4 / D9.1.3v2 govern the
Input/Radiant/runtime boundary. No Lambda implementation was changed here.

During Radiant `make -j8 run-radiant-baseline`, the default standalone host
used shared runtime/adapter archives under this checkout's `build/lib/native/debug`.
The generated runtime and adapter Makefiles contained Input/Radiant include
roots under `temp/tex-port-baseline-20261116`, while the cached
`script_runner.d` still named headers under `temp/tex-script-f/baseline-src`.
Those objects and the current Input/Radiant archives were not a coherent source
selection. Radiant's ordinary host-dependency target did not rebuild every
cached object after this include-root change.

The `absolute_layout_within_border.html` layout fixture traps in malloc/free
with signal 5 (exit 133), with `script_task_collection_free` in the backtrace.
It references an unavailable optional `test_helper.js`; the older existing
`lambda.exe` reports that missing file and completes. The mixed host caused
748 static and 434 scripted runner errors in the first aggregate attempt;
those results are not current-source conformance evidence.

Fresh runtime/adapter objects were built in Radiant's
`temp/css-shapes/current-host`, overriding generated Make variables for the
object/archive destinations and all Input/Radiant include roots. No generated
Makefile or shared snapshot configuration was hand-edited. All 252 dependency
files in the fresh object directories have zero `temp/tex-` references. The
isolated host passes the crashing fixture at 100% elements/text, passes all
630 scripted baseline cases, and reproduces the existing static flex mismatch
also seen with the older Lambda host. The CSS Shapes JS fixture reports
`SHAPES_JS_PASS` through ordinary camelCase style writes, reflow and computed
style reads.

Evidence is in Radiant `temp/css-shapes/layout-failure-probe.log`,
`layout-current-host-probe.log`, `layout-current-host-baseline.log`,
`current-host/{build_host.py,rt-command.json,adapter-command.json}` and
`js-mutation.json`. Future shared builds must distinguish source/include roots
in object identity, or use isolated object and archive directories; restoring
another active benchmark's shared configuration was deliberately avoided.

## JIT tail recursion with open map state — 2026-11-16

**Status:** OPEN. A self-tail-recursive function that replaces an untyped map
argument completes 300,000 iterations in the interpreter but reports E308 in
JIT at 200,000; with a 16 MiB diagnostic stack, JIT completes 300,000. The
current MIR tail-call eligibility rejects boxed Item backedges; see
`temp/tex-script-f/tail-state-probe.ls` and its tier and stack logs. Extending
the optimization needs safe admission and safepoint-current roots for replaced
values (D6.3.1–D6.3.4, D8.2.6). This is a runtime limitation, independent of
the Script TeX driver's local-loop repair; no claim is made that the language
specification guarantees unbounded recursion.

## Standalone DOM media playback stalls with offline audio

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#standalone-dom-media-playback>).

## Context-owned libuv provider integration — 2026-11-14

**Status:** PARTIAL, 2026-12-23 (D7.5.1, D7.5.2). Independent native
schedulers now own their provider instances. Thread workers use that
same ownership. JavaScript and document hosts explicitly attach to their
existing shared reactor. Full host migration remains open. The combined
chart/PDF replay identified a teardown SIGSEGV in `uv__async_stop` before
the change. [Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

Original coordination record: [LI-027](Lib_Input_Issue_Ledger.md#li-027).

Input now provides `LambdaUvLoop` instances with independent libuv loops,
checkpoint handles and drain contexts. The native input tests cover four
concurrent owners and lifecycle refusal for active handles and requests. The
existing Lambda scheduler, JS event loop and other consumers still use the
legacy process-global `lambda_uv_*` API, so the reported teardown hang has
not been repaired or requalified by the provider change. Migrate all
context-owned users together, preserve per-context microtask/macrotask order,
then rerun the original complete concurrency reproduction and runtime gates.
The provider API and evidence are recorded in LI-027; no Lambda source or
build file was changed by the input owner.


Reproduced again during sync memory qualification on 2026-11-17 with the normal
release runtime: the 20-second shared chart/PDF phase passes, then
`ModuleStateSlabsArePrivateToEachEvalContext` spins on one CPU during cleanup.
The main thread waits in `pthread_join`; a surviving worker's sampled hot path
repeatedly enters libuv time/pthread-once routines. This matches LI-027's original
sequence; the exact list race remains unconfirmed. The run was stopped after
more than six minutes, without changing the test. Earlier cache/image and
cancellation cases passed. Evidence: `temp/sync-memory-impl/concurrency-release-final.log`,
`concurrency-stall.sample`, `concurrency-stall-symbols.txt`. The complete optional
concurrency suite remains unqualified; this does not invalidate the independently
passing 7,590-case Lambda baseline or 112 release GC/lifetime cases.

## Input format integration handoffs — 2026-11-14

**Status:** OPEN. D9.3.4 covers document processing; input ownership follows
D9.1.1v4 / D9.1.3v2. These findings block the affected rich-editing paths and
remain separate from the input-owned repairs.

The properties editor source-span scanner in
`lmd/package/editor/format/key_value.ls` chooses the first `=` or `:` without
checking escapes. The reproduction `../Lambda-opus/temp/edit-viewer/property-escape-probe.ls`
imports `a\=b=c` and reports editor name `a\` and value `b=c`, although the
properties key is `a=b` and its value is `c`. The input-owned parser is repaired
in [LI-051](Lib_Input_Issue_Ledger.md#li-051); the
editor still needs an escape-aware source-span model and spelling preservation.
The original observed output is in
`../Lambda-opus/temp/edit-viewer/property-escape-probe.log`; this is a source
inspection and historical reproduction, not a new Lambda integration run.

The AsciiDoc heading and title handoff is resolved for the recorded editing
case in [LI-044](<Lib_Input_Issue_Ledger (fixed).md#li-044>).
Input now parses the document title separately, maps body sections to their
corresponding headings, and carries metadata through Markdown front matter.
An isolated Lambda host linked existing Lambda/Radiant debug objects with the
updated input archives; the original parse/format/parse probe and six actual
editor import, edit, export and reopen checks pass. Evidence and binary hashes
are under `../lambda-input/temp/li044-editor-probe-current.log` and
`../lambda-input/temp/li026-comparison-binaries.json`. This is a focused
integration check, not a fresh full Lambda baseline. The earlier failed probe
is preserved at `../Lambda-opus/temp/edit-viewer/markup-roundtrip-probe.log`.

## Calmind script execution after resource retrieval — 2026-11-14

Visual follow-up, 2026-11-17: the current qualified release
`863bd80c209b6bec1e65565fc218fb814eb1cd47a06130518620de33dc57ab69`
retrieves and paints the first-party stylesheet and hero, closely matching the
retained browser reference. Round 61 promotes that fresh loaded capture to
the online inventory; the old canonical capture still showed the earlier
unstyled resource failure. This confirms the visual benefit of LI-026, rather
than a new script-runtime repair. The generic `main.js` exception remains
unlocalized and open. The saved HTML lacks the modal/button IDs queried by
that script, but this alone does not identify its exact failing statement.
The late pending-request watchdog still appears in the diagnostic log; the
renderer exits successfully and the document load and PNG checks pass.
Evidence: `temp/online-visual-round61/calmind-current-*`, `promotion.json`.

**Status:** OPEN — exact cause and ownership are unconfirmed. The observation
is in the Lambda script runner and event loop; it does not block the input
resource-header fix in [LI-026](<Lib_Input_Issue_Ledger (fixed).md#li-026>).
D9.1.1v4 covers ownership and D10.1.7 governs snapshot timing.

With the input fix, two isolated native renders fetched the first-party CSS
and images, but each reported a post-DOM `TypeError at byte 0` in
`https://calmind.com/wp-content/themes/calmind/assets/js/main.js`. One also
reported a pending-native-request snapshot drain watchdog; the other did not.
A separate request to `www.clarity.ms` reported a certificate error. No common
cause is established. Reproduce with `python3 temp/li026-render-pairs.py` from
`../lambda-input`, using its pinned hosts; evidence is in
`../lambda-input/temp/li026-render-pairs/{01-after,03-after}/render.log` and
`../lambda-input/temp/li026-comparison-binaries.json`. The live page and
network may change. Full dynamic-script qualification remains open.

## DOM replacement of nested-array children — 2026-11-14

**Status:** OPEN — host behavior inferred from source; end-to-end JS reproduction
not yet run. **Blocker:** not established. S2.6.4 retains array boundaries and
D5.5.1/D5.5.2 govern the DOM backing and lifetime seam.

Input's native DOM can expose a child stored inside a content array, for which
`dom_backed_node_index` returns -1 because its result denotes a direct parent
slot. The input-only control `../lambda-input/temp/ledger-dom-nested-index.log` confirms that
index result; input-owned nested-array insertions and removals are tracked in
[LI-052](Lib_Input_Issue_Ledger.md#li-052).

In `lambda/dom/dom.cpp`, the `dom_replace_child` branches that update Mark
backing require a nonnegative direct index. For a nested child they fall
through to a DOM-only insert and unlink, so source inspection predicts that
`replaceChild` leaves the old nested backing and omits the replacement. Run a
host-side nested-array replacement and serialization/rebuild control before
claiming a reproduced runtime defect. The input owner did not modify the
Lambda runtime or its tests.

## Sync implementation runtime findings — 2026-11-11

The local-repository follow-up fixed and archived [LR07-68](#lr07-68),
[LR12-51](#lr12-51), [LR12-52](#lr12-52) and [LR12-53](#lr12-53), with the final **7,458/7,458**
baseline and tier/GC evidence. The general builtin dynamic-call adapter gap
[LR07-69](#lr07-69) tracks the independent boxed builtin call repair.

Registered two defects found and fixed during CRDT implementation:
[LR07-66](<Lambda_Issue_Ledger (fixed).md#lr07-66>) preserves actual logical
operand outcomes before choosing a native Boolean lane (S3.4, D4.3.1);
[LR07-67](<Lambda_Issue_Ledger (fixed).md#lr07-67>) retains the imported
caller's success-domain proof after caret propagation (D4.3.1). Both are
resolved and archived with reductions, fixes and qualification evidence.
The separate timeout/cleanup crash is tracked in [LR01-24](#lr01-24). The
workspace member-access observation below retains its original probe; its
semantics and cause remain unconfirmed. Those two earlier archived records add no live issues.

## Node KeyObject native GC ownership — 2026-11-13

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#node-keyobject-native-gc-ownership>).

## mbedCrypto migration qualification — 2026-11-13

The native P-256 migration passes 7,473/7,473 Lambda baseline checks and the
standalone authenticated peer, DataChannel and LAN demo process gates. One
AUTO peer rerun during the concurrent aggregate received SIGKILL while starting
`28-serve` after intentional interruption/recovery (`returncode=-9`, empty
stdout/stderr). No native diagnostic established the cause. The unchanged
standalone retry passed every peer check after the aggregate finished; resource
contention is a hypothesis, not a root cause or a fixed runtime defect.
Evidence: `temp/mbedcrypto-only/peer-process-final.log`, `peer-standalone.log`,
`lambda-baseline-summary.json`; identities and limits are in the
[implementation checkpoint](<impl/Lambda_Impl_MbedCrypto_Only (done).md>). Existing
SIGKILL residue, [LR01-24](#lr01-24) and sibling LI-015 remain separate. No test
limits, goldens or runtime code were changed to suppress the failure.

## Recovery/scale integration findings — 2026-11-12

<a id="sync-recovery-scale-safety"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#sync-recovery-scale-safety>).

## Retention integration findings — 2026-11-12

<a id="sync-retention-safety"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#sync-retention-safety>).

## Durable document integration findings — 2026-11-12

<a id="sync-document-coverage"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#sync-document-coverage>).

## PDF roundtrip discovery includes an archive sentinel — 2026-11-12

<a id="lr12-50"></a>

LR12-50 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-50>).

## MVP handler lanes and a demo refusal — 2026-11-12

<a id="lr12-48"></a>

LR12-48 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-48>).

<a id="lr12-49"></a>

LR12-49 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-49>).

## Online JavaScript shape memory — 2026-11-11

<a id="lr03-46"></a>

- [LR03-46 — String wrapper and private object growth retain quadratic shape metadata](<Lambda_Issue_Ledger (fixed).md#lr03-46>).

## System-function results alias their arguments — 2026-11-11

<a id="lr12-47"></a>

LR12-47 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-47>).

## Place borrows and the watercolor timeout — 2026-11-11

<a id="lr12-45"></a>

**LR12-45 — RESOLVED:** a member place passed to a Lambda `pn` beside container
arguments is now borrowed in place on both tiers unless a plain argument may
alias it, and MVP no longer captures a binding passed to a forwarding wrapper
or left untyped by a native `var` call. See
[cause, fix and qualification](<Lambda_Issue_Ledger (fixed).md#lr12-45>).

<a id="lr12-46"></a>

**LR12-46 — RESOLVED:** the `proc_procart_watercolor_sim` timeout (recorded
here as LR12-45 by another session on the same day, renumbered because that ID
was already in use) came from promoted functions copying the whole cells array
on each store. See [cause, fix and qualification](<Lambda_Issue_Ledger (fixed).md#lr12-46>).

## Radiant integration layout-host selection — 2026-11-11

<a id="lr12-44"></a>

**LR12-44 — RESOLVED:** the user-approved Lambda layout/snapshot host selection
repair is applied. See [cause, patch and qualification](<Lambda_Issue_Ledger (fixed).md#lr12-44>).
Radiant RI-010 retains the ten independent layout comparisons.

## Numeric conversion and recursive type follow-up — 2026-11-03

The user adopted **S4.1.6 / S11.4.12v2**. `int()` now returns an int with
sign-preserving saturation; E240 stays fatal in strict and relaxed modes.
[LR04-9](<Lambda_Issue_Ledger (fixed).md#lr04-9>) and
[LR07-41](<Lambda_Issue_Ledger (fixed).md#lr07-41>) moved to the fixed ledger.
The inferred-string outcome from [LR07-18](#lr07-18) already follows
S7.7.4v2 and is covered by a new regression; its separate effect-policy
questions remain open. Focused qualification passed **102/102** tier/GC/
strictness runs; the final Lambda/input baseline passed **8,732/8,732**. [Implementation and qualification](<impl/Lambda_Impl_Ledger_Tier_Fixes (done).md>).

## Place borrows, row snapshots and async requalification — 2026-11-03

The user clarified **S9.1.3v3 / S9.2.2v2 / D5.4.6**. Rooted place homes now
publish rebinds, COW detaches and scalar updates on both tiers; row/view values
snapshot. [LR12-10](<Lambda_Issue_Ledger (fixed).md#lr12-10>) and
[LR12-14](<Lambda_Issue_Ledger (fixed).md#lr12-14>) moved to the fixed ledger.
[LR01-17](<Lambda_Issue_Ledger (fixed).md#lr01-17>) was already superseded by
runtime-async: its concurrency/async sweep passed 210/210 tier/GC runs.
The final Lambda/input baseline passed **8,718/8,718**.
[Implementation and qualification](<impl/Lambda_Impl_Place_Borrow_Views (done).md>).

## Undefined-name follow-up — 2026-11-03

The user adopted **S16.10.4**: an unresolved value name rejects compilation,
including in relaxed mode. The resolver now reports E202/E203 after binding
and call dispatch; [LR02-35](<Lambda_Issue_Ledger (fixed).md#lr02-35>) is fixed.
The baseline passed 8,704/8,712 in the sandbox; the eight listener cases passed
with loopback access. [Implementation and qualification](<impl/Lambda_Impl_Unresolved_Names (done).md>).

## Handler values and invalid writes follow-up — 2026-11-03

Fixed the direct-write residue of **LR12-27** under **S7.1.3v3 / S7.7.6v2**:
unannotated stores now preserve the existing containment/reporting boundary on
both tiers. The original out-of-range write reports E302 and exits one;
recoverable calls retain their error payload and container snapshots.
**LR10-13 / LR10-18** already conform to **S7.6.1v9 / S7.6.7v5** and moved to
the fixed ledger after rechecking. The caller policy for a discarded plain
procedure call was ruled and fixed later under [S7.5.5v2](#lr12-27).
The HTML/XML formatter fix is recorded under [LR09-31](<Lambda_Issue_Ledger (fixed).md#lr09-31>).

Qualification: **56/56** focused tier/promotion/GC runs; baseline
**8,700/8,708**, with all eight sandbox-denied listener cases passing their
socket-enabled rerun. See
[implementation and qualification](<impl/Lambda_Impl_Ledger_Handler_Write_Followup (done).md>).

## Type-operator precedence follow-up — 2026-11-03

The user adopted **S10.1.1v5**: ordinary expressions now use the type-pattern precedence `to` > `&` > `!` > `|`. The production C parser has distinct binding powers for these operators. The current three-tier/GC qualification is recorded in [resolved LR02-37](<Lambda_Issue_Ledger (fixed).md#lr02-37>).

## Names, containment and matrix-row follow-up — 2026-10-31

Implemented the long-name portion of **LR07-11**, correctness residues 1–4 of
**LR12-24**, and strict-T0 row stores for **LR12-31**, under existing
**S1.6 / S7.7.2–S7.7.6 / D7.1.3 / D8.3.2** rulings. LR07-11's scope
and loop caps and LR12-24's proof/join optimization residues remain open.
LR12-31 moved to the [fixed ledger](<Lambda_Issue_Ledger (fixed).md#lr12-31>).
Implementation and qualification: [containment follow-up](<impl/Lambda_Impl_Ledger_Containment_Followup (done).md>).
No pending ruling was decided.

## Names, presence and run-configuration follow-up — 2026-10-29

Implemented the remaining **S16.9.5** nominal/attribute presence cases,
**LR01-5** profile capacity and **LR12-6** owner-scoped dry-run configuration
(**D6.4.1–D6.4.4**). Their records are in the
[fixed ledger](<Lambda_Issue_Ledger (fixed).md>).
**LR03-40 / S8.2.2v6** has its four core discrepancies repaired, but remains
PARTIAL because Mark namespace serialization needs a ruling. No new policy was
chosen. Implementation, compatibility changes and qualification:
[names, presence and run-configuration follow-up](<impl/Lambda_Impl_Ledger_Names_Presence_Followup (done).md>).

## Parser, admission and formatting follow-up — 2026-10-29

Fixed **LR02-21**, **LR02-22**, **LR02-25**, **LR09-32**, **LR10-11** and
**LR10-20** under existing **S16.10.1v3 / S11.1.6v3 / S7.6.2v2 /
S7.11.1v2–S7.11.2v2** rulings and **PTH33**. All six moved to the
[fixed ledger](<Lambda_Issue_Ledger (fixed).md>). The **S16.9.5** typed-map
and pattern presence distinction was repaired in that pass; the nominal and
required-attribute follow-up is now [closed](<Lambda_Issue_Ledger (fixed).md#s16-9-5-gap>). No pending ruling was decided.

Implementation and final qualification:
[parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).
Qualification: Lambda baseline **8441/8441**, Test262 **40261/40261**,
release tier/GC checks **90/90**, ASan **14/14**, and S16 harnesses
**442/442 C**, **428/428 reference**.

## Error and activation follow-up — 2026-10-29

Fixed **LR02-32**, **LR02-33**, **LR08-13**, **LR10-14**, **LR10-15** and
**LR12-43** under existing **S7.4.4 / S8.2.4v3 / S11.4.1v3 / S12.3.4 /
S12.3.6 / D6.1.1 / D6.3.3 / D6.3.6** rulings. Five older records
already pass and now have permanent regression coverage: **LR05-16**,
**LR07-20**, **LR07-39**, **LR07-48** and **LR10-17**. All eleven moved to
the [fixed ledger](<Lambda_Issue_Ledger (fixed).md>), preserving their original
reports and distinguishing new fixes from verified existing repairs.
Pending-ruling items remain open.

Implementation and qualification:
[error and activation follow-up](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).
Qualification: Lambda baseline **8420/8420**, Test262 **40261/40261**,
release tier/GC checks **90/90**, native activation/runtime checks **34/34**,
and ASan live runtime/mesh assertions **22/22** and **17/17**. The unrestricted
auxiliary native runner's Jube/context failures remain explicitly recorded
in that implementation record.

## Ownership follow-up — 2026-10-29

Fixed **LR12-32**, **LR12-34** and **LR13-17** under existing **S9.1.2 /
S9.1.3 / S9.3.1 / S11.4.1v3 / S16.9.8 / D5.2.5** rulings. **LR12-41** was
already fixed and is now verified with a permanent regression. All four
records moved to the [fixed ledger](<Lambda_Issue_Ledger (fixed).md>).
No pending-ruling policy was changed.

Implementation and final qualification:
[ownership follow-up](<impl/Lambda_Impl_Ledger_Ownership_Followup (done).md>).
Qualification: Lambda baseline **8403/8403**, Test262 baseline
**40261/40261**, focused debug/release tier-and-GC checks **60/60**,
MIR emission **279/279** and size ratchet **20/20**. No emission budget
or expectation changes were needed.

## Ruled implementation pass — 2026-10-28

Twenty-two reproduced records were resolved under existing rulings and moved
to the [fixed ledger](<Lambda_Issue_Ledger (fixed).md>). The selected nineteen
items are complete except LR07-40's unknown-name residue: its duplicate-slot
half now reports E206 and the record remains PARTIAL. Four related fixes cover
named error acknowledgement, symbol documentation, input-note severity and
literal diagnostic names. No pending-ruling policy was changed.

Implementation details, fixtures, emission review and qualification:
[Lambda_Impl_Ledger_Ruled_Fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).
The final Lambda baseline is **8397/8398**, with one HTTP browser fixture
failure; the full HTTP suite passes **152/152** in isolation. Focused tier/GC
checks pass **78/78**, C S16 **428/428**, and Tree-sitter S16 **414/414**.
Test262 baseline was not run in this pass.

## Verification pass — 2026-08-24

Every live issue below was re-checked against the tree at `c568f0f93`. Three outcomes:

| Mark | Meaning |
|---|---|
| **OPEN** | Reproduced in current source; `file:line` anchors re-resolved. |
| **PARTIAL** | Some sub-claims fixed, a real residue remains. The residue is stated. |
| **RESOLVED** | Verified fixed or removed; moved to the [fixed issue ledger](<Lambda_Issue_Ledger (fixed).md>). |

### Second pass — 2026-08-25 (sibling ledgers)

`vibe/Lambda_Issue*.md` were reviewed and their claims re-tested. Outcome:

| Doc | Result |
|---|---|
| `Lambda_Issues_Outstanding.md` | **Reviewed in full and RETIRED 2026-08-25** → archived as `vibe/impl/Lambda_Issues_Outstanding (retired).md`. Its §3 was verified subsumed by §1–§13; §2/§4 were pointer indexes into docs that still own them; its OI design gaps and hygiene themes moved to §15. One item was genuinely missing from this ledger — LR12-8, now resolved and moved to [LR12-R8](<Lambda_Issue_Ledger (fixed).md#lr12-r8>). |
| `impl/Lambda_Issue_Type_Support (retired).md` | TS-1, TS-2, TS-7 verified **FIXED**; TS-5's dead-code half fixed; TS-9's C16 implementation has landed. TS-6, TS-8 confirmed open; TS-3, TS-4 open pending measurement → §14. |
| `Lambda_Issues8 (retired).md` | **All 28 entries triaged; 22 re-tested.** 17 fixed/closed, 9 open or partial (§14), 4 not re-tested (Radiant-retained, Structurizr fixtures, and an incremental-release build issue — each needs a fixture outside the core runtime). Earlier note: **Fixed:** unbraced scalar `if` in a block body; map literal after `if` (S16.4.1v2); multiline iterator + `where`; `list` as a for-binding (now a clear diagnostic); the double-quoted-key error cascade. **Ruled not a defect:** double-quoted map keys — the doc was wrong and is corrected. **Does not reproduce:** recursive params overwritten after descent. **Still open → §14:** dynamic map spread, element attribute spread, one-line Mark comprehensions, and the weak double-quoted-key diagnostic. |
| `Lambda_Issues5 (retired).md` | 7 entries re-tested. **Fixed:** postfix `^` in `let` (#4), chained comparisons (#5), string slicing (#11), `if`-expression value in a `pn` (#15), and §23's inline-`if` attribute value. **By design, not defects:** element-wise list `+` (#1), `let` reassignment rejected in a `pn` (#10). **Still open:** §23's attribute spread → §14. |
| `Lambda_Issues6 (retired).md` | 5 open entries re-tested. **Fixed:** bare map as an `if` branch (#31, via S16.4.1v2), the paren-comma branch form (#32), multi-line `++` (#33), and non-fatal parse errors (#35 — a malformed file now exits 1). **Not reproduced:** the MIR float-param inference failure (#34); it was "real only" and a synthetic reconstruction runs clean on both tiers. |
| `Lambda_Issues4_Lint (retired).md` | cppcheck re-run (2.17.1). E1 still stands and is now **invisible to the analyser** after the `malloc`→`mem_alloc` migration → §14. W3 (`alloca`) fixed where reported. Counts elsewhere are historical. |
| `vibe/impl/*(fixed).md` | Archives spot-checked. `Lambda_Issue_GC_Native_Rooting` genuinely resolved (its 107/244 figure is historical discovery data — a stale memory note quoting it as live was corrected). **`Lambda_Issues0 (fixed).md` is mislabelled**: #9 was deferred there and is now resolved in the fixed issue ledger; #15 and five more items remain without resolution. |
| `Lambda_Issues3 (retired).md` | A test-enhancement proposal, not a defect ledger — and **substantially implemented**: it reported `test/std/core/` missing with 19 tests in `test/std/`; there are now 157, of which 104 sit under `core/` across all four proposed subdirectories (target was 57). |

### Direct implementation pass — 2026-08-26

Seven reproduced implementation defects were fixed after root-cause review and
confirmation against the formal rules: LR01-1 (`S2.4.1v2`, `D3.4.1`), LR01-3
(`S1.8`), LR01-4 (`S2.4.2v4`), LR02-13 (`S12.1.4`, `S12.3.4`), LR05-4
(`S10.1.2`), LR12-2 (`S7.10.6`), and LR12-8 (`S9.1.1`, `S9.1.6`). They are
moved to the fixed issue ledger with the `-R` suffix. The
`make test-lambda-baseline` gate passes **3914/3914** after the changes.

### Numeric implementation pass — 2026-08-28

LR04-1 was re-verified against **S4.6.1** and resolved: decimal source
coefficients are parsed exactly, and exact `+`, `-`, and `*` results use a
local maximum-precision context and promote storage when needed. The mixed
float/decimal paths retain the existing shortest-round-trip conversion required
by **S4.7.1**. Focused decimal and numeric tests pass; the full Lambda baseline
passes **3978/3978**.

### Direct implementation pass — 2026-09-05

Six independently reproduced items were resolved without changing a language
ruling: LR02-18 (**S12.3.3v2**, **D3.1.4**), LR05-3 (**S6.2.2v3**), LR07-12,
LR08-8, LR10-1, and LR10-4. Focused JIT/T0 fixtures and the error regression
suite pass; the resolution records are in the fixed issue ledger.

### Closure verification pass — 2026-09-13

Four high-impact records were re-verified against the current tree and moved to
the fixed issue ledger: LR01-12 (`g_template_registry` is now owned by
`EvalContext`), LR07-7/LR08-3 (precise JIT-root classification and its collector
consumer now have fail-closed coverage), and LR12-9 (S9.1.2/S9.1.3/S9.3.1 COW
capture is unconditional; the escape hatch is retired). The root-witness
level-2 corpus sweep reports zero violations, and the COW fixtures pass under
forced GC and poison mode on JIT. [LR13-8](<Lambda_Issue_Ledger (fixed).md#lr13-8>) received a separate stable-shape semantic cache in the 2026-11-12 follow-up.
[LR12-6](<Lambda_Issue_Ledger (fixed).md#lr12-6>) closed on 2026-10-29.

The same pass also moved the stale RESOLVED records LR09-30, LR08-12, and
LR08-11. The duplicate active notices for LR11-6 and LR12-3 were removed; both
were already archived as LR11-R6 and LR12-R3.

LR09-4 was also reclassified on 2026-09-13. **S7.1.1v3** and **S8.2.1v4**
define invalid member/index reads as `null`, while invalid writes take the hard
error channel. The former JIT float-OOB lane mismatch is resolved as LR07-10
in the fixed issue ledger.

### Numeric and native-ABI pass — 2026-09-14

LR03-3 and LR07-10 were reproduced and resolved without changing a ruling.
The retired JIT workaround helpers are gone; bitwise lowering now requires both
an integer semantic contract and an actual native integer carrier. Every native
double out-of-bounds path produces the nullable-float lane, as **S7.1.1v3**
requires. `bitwise_invalid_operands.ls`, the wide/sized bitwise fixtures, and
the nullable-float fixtures pass under eager JIT.

LR03-5 and LR04-5 remain PARTIAL. A fallible numeric conversion boundary now
protects float admission and typed-lane storage, and the float/decimal edges
are regression-tested; the legacy scalar ABI and general decimal spelling path
still need larger architectural work.

Counts:

| Area ID | Area | Open | Partial | Resolved | Total |
|---|---|---:|---:|---:|---:|
| LR01 | Compilation pipeline, CLI & REPL | 6 | 2 | 0 | 8 |
| LR02 | Parsing & AST construction | 2 | 4 | 0 | 6 |
| LR03 | Value & type model | 3 | 1 | 0 | 4 |
| LR04 | Numbers, decimal & datetime | 5 | 1 | 0 | 6 |
| LR05 | Strings, symbols & vectors | 2 | 1 | 0 | 3 |
| LR06 | C transpiler (legacy C2MIR) | 0 | 0 | 0 | 0 |
| LR07 | MIR Direct transpiler & JIT | 9 | 0 | 0 | 9 |
| LR08 | Memory management & GC | 6 | 0 | 0 | 6 |
| LR09 | Runtime builtins | 3 | 0 | 0 | 3 |
| LR10 | Error handling | 1 | 0 | 0 | 1 |
| LR11 | Mark data API | 6 | 0 | 0 | 6 |
| LR12 | Procedural runtime | 5 | 0 | 0 | 5 |
| LR13 | Schema validator | 6 | 1 | 0 | 7 |
| TS / Issues8 / Lint / Issues0 | Sibling vibe ledgers | 5 | 1 | 0 | 6 |
| **Live total** | | **61** | **11** | **0** | **72** |

The active ledger now contains 72 live records, with the 64 previously counted
resolved records moved to the archive. Duplicate/split records and
verification-only findings remain represented there for provenance.
Two original entries each split into a resolved half and a surviving residue —
LR03 #4 (sentinels → LR03-R4 + LR03-5) and LR05 #3 (two string orderings →
LR05-R2 + LR05-R3). And two defects were **found during verification** rather
than extracted: LR02-8 through LR02-10, each marked as such in place (a fourth, LR02-11, was fixed the same day and is now LR02-R6).

The 2026-08-28 ledger cleanup removed seven non-live records: five source-marker
observations and two duplicate index entries. The fixed `LR05-2` classification
is archived alongside `LR05-R2`; both records are retained because they document
separate sides of the original split.

A follow-up syntax pass on 2026-08-24 added LR02-8 and LR02-9 and corrected three
stale markers outside this ledger: the `S16.1–S16.6` row in
`doc/Lambda_Formal_Semantics.md` Appendix A (said "wholly unimplemented"; the
harness passes 123/123 on the C parser and 118/118 on Tree-sitter), the
`§7.16` heading in `vibe/Lambda_Design_Syntax.md` (said OPEN, body says adopted
and implemented), and SO12's "does not parse" premise. The one genuinely
outstanding S16 task — O4's user-facing doc sweep — is now quantified in
Design_Syntax §6: **60 of 172** `lambda` code blocks in the four user docs no
longer parse.

The largest single change since the docs were written: **the C2MIR backend was
deleted from the tree** (`lambda/transpile.cpp`, `transpile-call.cpp`,
`lambda-embed.h`, `jit_compile_to_mir` all gone; no build defines
`LAMBDA_C2MIR`; the `--c2mir` CLI flag is not parsed). All nine LR06 issues are
therefore archived as obsolete, and every cross-doc "diverges from C2MIR"
framing (LR07-3) now reads as a plain MIR Direct gap rather than a backend
divergence.
This is consistent with CLAUDE.md rule 14.

### Semantics gap survey — 2026-09-21

A seven-area survey of runtime behaviour against `doc/Lambda_Formal_Semantics.md`
(probes under `temp/spec_survey/`) surfaced eight defects that return a **wrong
value with no error**. Each was re-reproduced on both tiers before filing:
[LR03-11](<Lambda_Issue_Ledger (fixed).md#lr03-11>), [LR04-9](<Lambda_Issue_Ledger (fixed).md#lr04-9>), [LR05-9](<Lambda_Issue_Ledger (fixed).md#lr05-9>), [LR07-17](<Lambda_Issue_Ledger (fixed).md#lr07-17>),
[LR07-18](#lr07-18), [LR10-7](<Lambda_Issue_Ledger (fixed).md#lr10-7>), [LR10-8](<Lambda_Issue_Ledger (fixed).md#lr10-8>), [LR12-27](#lr12-27).
The survey's spec gaps (behaviour no `S#` ruling covers) are not filed here —
they need rulings, not fixes. *2026-09-22:* the list/array kind gaps were ruled
(S2.5.6–S2.5.8, S10.6.1, S11.1.6v2 and companions, semantics 29.0.0) and filed as
[LR03-12](<Lambda_Issue_Ledger (fixed).md#lr03-12>), [LR05-10](<Lambda_Issue_Ledger (fixed).md#lr05-10>), [LR05-11](<Lambda_Issue_Ledger (fixed).md#lr05-11>),
[LR05-12](<Lambda_Issue_Ledger (fixed).md#lr05-12>), [LR12-28](<Lambda_Issue_Ledger (fixed).md#lr12-28>). P1 of the list fixes then found
[LR02-18](<Lambda_Issue_Ledger (fixed).md#lr02-18>) (reference grammar has no list literal) and fixed
[LR02-19](<Lambda_Issue_Ledger (fixed).md#lr02-19>) (let-group item loss, another wrong value with no error).
The effect-colour work of the same day (D7.1.1, ES48) fixed
[LR12-30](<Lambda_Issue_Ledger (fixed).md#lr12-30>) (an `fn` could call a built-in procedure). Moving the
effect examples into a `pn` found [LR10-9](<Lambda_Issue_Ledger (fixed).md#lr10-9>): E228 is checked only in
top-level expression statements. Triaging the baseline gate against a clean control
then found and fixed [LR01-16](<Lambda_Issue_Ledger (fixed).md#lr01-16>), an `auto`-tier satellite key-linking
defect that made 17 baseline scripts and the MathLive gate timing-dependent, and
filed [LR01-17](<Lambda_Issue_Ledger (fixed).md#lr01-17>). P2 of the list fixes (sequence operations keep their
input's kind) filed [LR05-13](<Lambda_Issue_Ledger (fixed).md#lr05-13>): query results have no ruled kind.
P5 (type families) closed [LR03-12](<Lambda_Issue_Ledger (fixed).md#lr03-12>), the last of the survey's
list/array gaps.
P4 (text, `++`, `*`) closed [LR05-9](<Lambda_Issue_Ledger (fixed).md#lr05-9>), [LR05-11](<Lambda_Issue_Ledger (fixed).md#lr05-11>) and
[LR05-12](<Lambda_Issue_Ledger (fixed).md#lr05-12>), and found one tier divergence of its own on the way: with
a filter over text now returning a string, the checker still typed the result
`array`, and the JIT folded `("abc" that p) == ""` to false where the
interpreter answered true (S1.6) — the result type, not the runtime, was the
defect.

### String function tuning survey — 2026-09-24

A survey of byte-level text processing (the [string function tuning proposal](Lambda_String_Func_Tuning.md), §5.1) found three defects that return a **wrong value with no error**. Each was reproduced on both tiers before filing:
- [LR05-14](<Lambda_Issue_Ledger (fixed).md#lr05-14>): `last_index_of` and `lastIndexOf` can return a position past the real last match.
- [LR05-15](<Lambda_Issue_Ledger (fixed).md#lr05-15>): indexing a non-ASCII symbol splits a character.
- [LR09-31](<Lambda_Issue_Ledger (fixed).md#lr09-31>): `format()` dropped large HTML/XML text.
  [LI-114](<Lib_Input_Issue_Ledger (fixed).md#li-114>) records the JSX and native LaTeX fixes.

The survey's other correctness claims are not yet reproduced; they stay in the proposal and are not filed here. *Later on 2026-09-24:* P0 of [the implementation](<impl/Lambda_Impl_String_Func_Tuning.md>) fixed LR05-14 and LR05-15, and both moved to the fixed archive.

### Grammar/C disagreement pass — 2026-09-25

The 2026-09-24 grammar work noted five disagreements between the two front ends without filing them. Each was re-run at `293b7a175` on `lambda.exe` and on the reference grammar, regenerated with the pinned tree-sitter CLI 0.25.10 (S16 harnesses: 343/343 C, 330/330 Tree-sitter). Under D8.1.1, each is judged against the rulings.
- **Four reproduce** and are filed as [LR02-24](<Lambda_Issue_Ledger (fixed).md#lr02-24>)–[LR02-27](#lr02-27). LR02-24 and LR02-26 were fixed on 2026-09-25, with LR02-20.
- **The fifth no longer reproduces.** The grammar had lexed keywords as type names (`let x: if = 1`, `fn f() pn { 1 }`). Since 538dca7b0 reserved them, both front ends reject every probe.
- **Checking LR02-24 found [LR03-14](<Lambda_Issue_Ledger (fixed).md#lr03-14>), and fixing it found [LR03-18](<Lambda_Issue_Ledger (fixed).md#lr03-18>).** Both had one cause and were fixed later on 2026-09-25 (see "Range type fix" below).

Setup note: the checkout first needed `npm install`. `node_modules` still held CLI 0.24.7, although `package.json` pins 0.25.10. The untracked ABI 14 `src/parser.c` then failed to compile against the committed ABI 15 `parser.h`. `test/ts_s16_conformance.sh` classifies a case by grepping for `ERROR|MISSING|Unexpected`, so it reads that compile failure as an accept.

### Wrong-value fix pass — 2026-09-25

The "wrong value, no error" group was triaged against the rulings; each defect a ruling covers was fixed on both tiers, and the rest wait on a decision.
- **Fixed and archived:** [LR03-11](<Lambda_Issue_Ledger (fixed).md#lr03-11>) (sized and literal admission), [LR07-16](<Lambda_Issue_Ledger (fixed).md#lr07-16>) (named arguments on a dynamic call, S12.3.2), [LR07-17](<Lambda_Issue_Ledger (fixed).md#lr07-17>) (imported literals, and a failed module init, D9.3.2), [LR10-7](<Lambda_Issue_Ledger (fixed).md#lr10-7>) (error members).
- **Fixed in part:** [LR04-9](<Lambda_Issue_Ledger (fixed).md#lr04-9>) (in-band `int()`), [LR07-18](#lr07-18) (error-returning rows, `format`), [LR12-27](#lr12-27) (push). Each keeps its residue.
- **Waiting on a ruling at the time:** [LR03-13](#lr03-13), [LR09-31](#lr09-31), [LR10-8](<Lambda_Issue_Ledger (fixed).md#lr10-8>), plus the residues above.
- **Found on the way, all reproduced:** [LR03-15](<Lambda_Issue_Ledger (fixed).md#lr03-15>), [LR03-16](<Lambda_Issue_Ledger (fixed).md#lr03-16>), [LR07-19](<Lambda_Issue_Ledger (fixed).md#lr07-19>)–[LR07-22](<Lambda_Issue_Ledger (fixed).md#lr07-22>), [LR10-10](<Lambda_Issue_Ledger (fixed).md#lr10-10>), [LR12-31](<Lambda_Issue_Ledger (fixed).md#lr12-31>)–[LR12-34](<Lambda_Issue_Ledger (fixed).md#lr12-34>). [LR07-21](<Lambda_Issue_Ledger (fixed).md#lr07-21>), the JIT's `for` over bools, has since been fixed and archived.

Three goldens had pinned wrong values and were corrected (`conc/cancel_*`), and several fixtures that are wrong only on the JIT had been hidden because goldens run on `auto`, which starts in T0. The new fixtures are pinned on every tier.

### Error containment pass — 2026-09-27

The six "error containment is only partly built" items were worked on both tiers.
- **Fixed and archived:** [LR10-9](<Lambda_Issue_Ledger (fixed).md#lr10-9>) (E228 in every position), [LR10-10](<Lambda_Issue_Ledger (fixed).md#lr10-10>) (the error members, `error(msg, source)`, `last_error` rooting) and [LR12-25](<Lambda_Issue_Ledger (fixed).md#lr12-25>) (`print` of an error, `string(err)` escaping containment).
- **Implemented, waiting on a ruling:** [LR03-13](#lr03-13) (a call through a declared function-type contract checks its result).
- **Ruled and fixed:** [LR10-8](<Lambda_Issue_Ledger (fixed).md#lr10-8>): `raise v` of a non-error is `raise error(v)` (S7.4.6, TE-21, user ruling of 2026-09-27).
- **TE-17 I3 landed, residue open:** [LR12-24](#lr12-24), with the D7.1.3 `may_defect` fixed point it was blocked on.
- **Found on the way, all reproduced:** [LR02-31](<Lambda_Issue_Ledger (fixed).md#lr02-31>), [LR10-14](<Lambda_Issue_Ledger (fixed).md#lr10-14>)–[LR10-16](<Lambda_Issue_Ledger (fixed).md#lr10-16>) and [LR12-36](<Lambda_Issue_Ledger (fixed).md#lr12-36>), which was fixed and archived later the same day. A `type` or function value in an `any` map slot read back as an error on both tiers (`typeditem_to_item` had no arm for either); fixed in passing.

Verified: `make test-lambda-baseline` 5974/5974 once the four emission-size probes are re-baselined (`test/mir/mir_budgets.json`, reasons recorded there). New fixtures, pinned on interp, jit and auto: `proc/defect_value_flow`, `proc/rejected_error_value_flow`, `contract_return_check`, `error_members`, `raise_non_error`, `proc/print_error_value`. `normalize_error`'s golden had pinned the hidden early return S7.7.1 forbids and now reads the value flow.

### JIT golden sweep — 2026-09-25

Goldens run on `auto`, which starts in T0, so a wrong value that only the JIT produces can pass the baseline. Running all 955 goldens through the harness with `LAMBDA_EXEC_BACKEND=jit` found 18 failures (`LAMBDA_EXEC_BACKEND=interp`: none). They came from five defects, all fixed and archived; each has a fixture pinned in `kTune27TierParity`, and the 955 goldens now pass on both tiers.
- [LR07-23](<Lambda_Issue_Ledger (fixed).md#lr07-23>): a method's boxed wrapper re-boxed its Item result (12 goldens, six of them segfaults).
- [LR07-24](<Lambda_Issue_Ledger (fixed).md#lr07-24>): a widened bool array's read folded the new value to `false`.
- [LR07-25](<Lambda_Issue_Ledger (fixed).md#lr07-25>): a repeated literal key read its first entry.
- [LR07-26](<Lambda_Issue_Ledger (fixed).md#lr07-26>): a string-pattern `case` compared with `==`.
- [LR07-27](<Lambda_Issue_Ledger (fixed).md#lr07-27>): a direct store wrote a raw int64 over an `i64?` field.

The first, per-file sweep also flagged 109 fixtures that are not JIT defects:
- **80 negative fixtures.** No harness compares their `.txt` files, which have drifted. Comparing the two tiers' output instead, 11 of the 159 negatives differ: [LR07-29](#lr07-29) and [LR10-11](<Lambda_Issue_Ledger (fixed).md#lr10-11>).
- **13 sweep artifacts.** Twelve math and LaTeX fixtures timed out under the sweep's parallel load, and `conc/conc_worker_mod.ls` was run without `run`.
- **5 fixtures on the harness's MIR skip list** (`MIR_SKIP_TESTS`), which the baseline never runs. `object`, `object_inherit`, `object_update` and `map_object_robustness` now pass on all three tiers. `object_direct_access` failed on all three because its field `open` is now a keyword. The first four, together with `object_default`, `object_pattern`, `object_constraint` and `typed_param_direct_access`, which already passed on every tier, were removed from the skip list the same day. `object_direct_access` followed once its field was renamed to `is_open`. The last three entries followed too. `beng_pidigits` and `beng_revcomp` already matched their goldens. `beng_fasta` passed its random seed through a plain parameter, which S9.1.3 made a snapshot, so its THREE section restarted the stream; with a `var` parameter it matches. The emptied skip list was then removed.
- **11 fixtures outside the baseline directories** (`ext/`, `sem/`, `wip/`, `jube/`, `proc-ext/`) fail identically on every tier.

Probing the fixes found [LR07-28](<Lambda_Issue_Ledger (fixed).md#lr07-28>), an untyped array that keeps its inferred element lane after a store widens it, and [LR03-17](#lr03-17), a repeated literal key whose write and read reach different entries.

### Range type fix — 2026-09-25

[LR03-18](<Lambda_Issue_Ledger (fixed).md#lr03-18>) (`is` against a union holding a range) and [LR03-14](<Lambda_Issue_Ledger (fixed).md#lr03-14>) (range-typed parameters) had one cause: a range type wore `LMD_TYPE_RANGE`, the tag of a range value, where D4.1.1 puts it under the shared `LMD_TYPE_TYPE` tag. The same cause made a range-typed map field segfault at a call boundary. All three are fixed on every tier; the two records are archived, and LR03-18's describes the segfault. Checking the fix found three older defects, each reproduced on the binary from before it, and left one residue:
- [LR03-19](<Lambda_Issue_Ledger (fixed).md#lr03-19>): in a nominal object type, a union- or range-typed field that is not last reads back a wrong value.
- [LR03-20](<Lambda_Issue_Ledger (fixed).md#lr03-20>): object construction does not check its field contracts. Fixed the same day.
- [LR07-30](<Lambda_Issue_Ledger (fixed).md#lr07-30>): a range-typed `var` changes its member's representation on the JIT.
- [LR03-21](<Lambda_Issue_Ledger (fixed).md#lr03-21>), the residue: `<:` does not split a range across union arms.

[LR03-16](<Lambda_Issue_Ledger (fixed).md#lr03-16>) gained two symptoms: an integer literal alias is not a type value, so `3 is Three` is `false`.

### Constrained type and `~key` fix pass — 2026-09-25

A review of the `that` proviso (S10.1.5v3) and of `T that cond` (S11.4.6) found four defects. Each was reproduced on both tiers and fixed on both, with fixtures pinned in `kTune27TierParity`:
- [LR03-22](<Lambda_Issue_Ledger (fixed).md#lr03-22>): a constrained type's base was tested by its TypeId, or not at all on the generic `fn_is` path.
- [LR03-23](<Lambda_Issue_Ledger (fixed).md#lr03-23>): a match arm naming a constrained type admitted its base alone, and an alias chain lost its inner predicates.
- [LR13-11](<Lambda_Issue_Ledger (fixed).md#lr13-11>): the validator refused every element of a constrained element type, so `[1, 2] is Pos[]` was `false`.
- [LR07-31](<Lambda_Issue_Ledger (fixed).md#lr07-31>): `~key` in a single-subject body read a stale register on the JIT, and T0 segfaulted on it in a handler's value arm. The JIT's value arm also hid a nested pipe's `~`.

Found on the way: [LR03-24](<Lambda_Issue_Ledger (fixed).md#lr03-24>) (T0 answers a predicate outside its allow-list with `false`, so `auto` flips a hot function's answer on promotion) and [LR03-25](<Lambda_Issue_Ledger (fixed).md#lr03-25>) (T0 reads an imported predicate's constants from the importing module), both fixed 2026-09-26 (next section); [LR03-26](<Lambda_Issue_Ledger (fixed).md#lr03-26>) (an inline pattern island never compiles as a constrained base), fixed 2026-09-26 by the type-value fix pass; and, still open, [LR10-12](#lr10-12) (a proviso answers null for an error operand, unruled).

The proviso itself matches S10.1.5v3 on both tiers. By S11.4.6 the generic path is still base-only: a first-class type value, a constrained type nested in a union, container or field, a declaration boundary, and an object type's field and object-level constraints (SO9). `doc/Lambda_Type.md` shows field and object constraints failing `is` (`<User name: ""> is User; // false`); both answer `true`.

### Predicate evaluation pass — 2026-09-26

The user ruled [LR03-24](<Lambda_Issue_Ledger (fixed).md#lr03-24>) the way S11.4.11 now reads (TE-20): a `that` predicate is an `fn` body over the scope it is written in, evaluated in full on every tier. Fixed with it, each on both tiers, with fixtures pinned in `kTune27TierParity`:
- [LR03-24](<Lambda_Issue_Ledger (fixed).md#lr03-24>): T0 answered `false` for a predicate outside its allow-list. The colour walk never entered a constraint body, so a `pn` call there compiled and the JIT ran it inside `is`.
- [LR03-25](<Lambda_Issue_Ledger (fixed).md#lr03-25>): T0 read an imported predicate's constants from the importer.

Found on the way and fixed with them: a closure that names a local constrained type did not capture what the predicate reads, so the JIT logged "undefined variable" and failed the test. T0, once it evaluated such predicates, also needed the names a predicate binds itself kept out of the declaring frame. Left open, and fixed later the same day by the hazard pass below: [LR03-27](<Lambda_Issue_Ledger (fixed).md#lr03-27>) (the JIT read an imported predicate's names in the importer) and [LR03-28](<Lambda_Issue_Ledger (fixed).md#lr03-28>) (a predicate that names its own type crashed compilation).

### Subscript probe pass — 2026-09-25/26

Probing slices, index arrays, multi-key subscripts and `last` while the query result shape was re-ruled (S8.2.4v2, then S8.2.4v3) found six defects, none covered by a golden — the goldens subscript with literal keys only. Five were fixed on 2026-09-26 with the S8.2.4v3 implementation (both tiers; `make test-lambda-baseline` see the spec's Appendix A row):
- [LR07-32](<Lambda_Issue_Ledger (fixed).md#lr07-32>): an `any`-typed key took the typed-array int fast path on the JIT.
- [LR07-33](<Lambda_Issue_Ledger (fixed).md#lr07-33>): the checker typed `a[r]` as the element and `m[i, j]` as the row, so a map field stored `0` or `null`.
- [LR07-34](<Lambda_Issue_Ledger (fixed).md#lr07-34>): `fn_int64_index` was emitted but not registered; with it, the interpreter's N-D key decoding and the JIT's unchecked N-D target.
- [LR07-35](<Lambda_Issue_Ledger (fixed).md#lr07-35>): a partial N-D subscript was `null`; it is now the leading-axis view [`Lambda_Typed_Array.md`](Lambda_Typed_Array.md) §5 records.
- [LR07-36](<Lambda_Issue_Ledger (fixed).md#lr07-36>): `last` resolved against an outer container on the JIT, a computed container was evaluated twice, and `a[last] = v` needed a preceding read.

[LR07-37](<Lambda_Issue_Ledger (fixed).md#lr07-37>), an inline `T | null` subscript key that was a set union rather than a type, was ruled (S10.1.1v2) and fixed the same day.

### Empty type pass — 2026-09-26

Implementing `none`, the empty type (S11.1.7), fixed two older defects on the way (spec Appendix A, S11.1.7 row): `==` on type values compared a payload tag, so `number == integer` was `true`, and `is` tested a bare numeric literal type by its tag. It found two more:
- [LR03-29](<Lambda_Issue_Ledger (fixed).md#lr03-29>), fixed later the same day by the type-value fix pass: type equality compared a compound type's payload tag only, so `(1 | 2) == (3 | 4)` was `true`.
- [LR03-30](<Lambda_Issue_Ledger (fixed).md#lr03-30>), fixed the same day: a one-literal alias `type T = 1` was not a type value, and a symbol alias admitted nothing. Its fix also restored `type(int) == type`, which the S11.1.7 identity comparison had made `false`, and found [LR03-31](<Lambda_Issue_Ledger (fixed).md#lr03-31>), also fixed that day: a bool literal type carried no value, so it admitted both bools.

The audit of the day's rulings (S8.2.4v3, S10.1.1v2, S11.1.7) that followed fixed two more defects and completed the rulings' residue: [LR07-38](<Lambda_Issue_Ledger (fixed).md#lr07-38>) (the JIT skipped a one-value numeric literal contract) and [LR13-12](<Lambda_Issue_Ledger (fixed).md#lr13-12>) (the validator refused bare datetime, binary and decimal arms and misread sized types). Container, bool, datetime and binary operands now read as literal types, `unique`/`intersect` take any number of operands, `!none` reduces, and a type query walks the virtual carriers (spec Appendix A rows S10.1.1v2, S8.2.4v3, S11.1.7).

The user then clarified S11.1.7 (spec 47.2.0): literal operands include containers, and its `int & string` sentence is implementation status, not a ruling. Container literals now decide (`[1] & [2]` is `none`). The pass fixed [LR03-32](<Lambda_Issue_Ledger (fixed).md#lr03-32>) (the reduction asked only a literal's own value, so `1 ! int` was `none` though `1.0 is 1`) and [LR13-13](<Lambda_Issue_Ledger (fixed).md#lr13-13>) (`1.0 is (1 | 2)` was `false`). It found two validator defects, still open: [LR13-14](<Lambda_Issue_Ledger (fixed).md#lr13-14>) (`[]` admits every array) and [LR13-15](<Lambda_Issue_Ledger (fixed).md#lr13-15>) (`{a: null} is {a: null}` is `false`).

### Procedure arrow pass — 2026-09-26

The user ruled the unnamed form of [LR02-21](<Lambda_Issue_Ledger (fixed).md#lr02-21>) as S16.6.7v2 (spec 48.0.0): `fn` never begins an anonymous function, and the procedure arrow `pn (x) => { … }` is the anonymous procedure ([Design_Syntax §7.30](Lambda_Design_Syntax.md)). Both front ends implement it; the S16 harnesses stand at C 372/372 and Tree-sitter 358/358, and `test/lambda/proc/pn_arrow.ls` is pinned in `kTune27TierParity`. That remaining value-name residue was fixed 2026-10-29 under S16.10.1v3; LR02-21 is archived. Probing the arrow found [LR10-13](<Lambda_Issue_Ledger (fixed).md#lr10-13>): a value-producing handler over a `pn` call yields `null`, where S7.6.7v3 makes it a compile error. A named `pn` does the same.

### Type-value fix pass — 2026-09-26

Seven records were closed on both tiers and archived, each with a fixture pinned in `kTune27TierParity`:
- [LR03-19](<Lambda_Issue_Ledger (fixed).md#lr03-19>): an object type's fields stride by storage size, so a union- or range-typed field no longer overlaps the next.
- [LR03-29](<Lambda_Issue_Ledger (fixed).md#lr03-29>): type equality compares normalized forms (S5.5.2), and the hash agrees with it (S5.6.2).
- [LR03-21](<Lambda_Issue_Ledger (fixed).md#lr03-21>): a union's arms may split a range under `<:`, and the S11.1.7 reduction splits one the same way.
- [LR03-26](<Lambda_Issue_Ledger (fixed).md#lr03-26>): an inline pattern island compiles where its type resolves, so it admits as a constrained base, a union arm or a field.
- [LR07-19](<Lambda_Issue_Ledger (fixed).md#lr07-19>): a method's named arguments bind by name, and a skipped optional parameter takes its default, as on a direct call.
- [LR03-15](<Lambda_Issue_Ledger (fixed).md#lr03-15>) and [LR03-16](<Lambda_Issue_Ledger (fixed).md#lr03-16>) no longer reproduced: LR13-12 and LR03-30, fixed earlier the same day, had their causes. They are now pinned by a fixture.

Found on the way and fixed with them, each covered by those fixtures:
- The JIT tested a `case \(d+):` arm with `==`, so an inline pattern arm never matched.
- `x is P` raised an error for a non-text value against a pattern, where the domain check makes it `false` (S11.1.2v2).
- `[1, 2] is type((3, 4))` crashed. `type(x)` wrapped a bare prefix that readers took for an array, map or function struct, and `fn_is` knew `list` and `array` only by their static wrappers.
- A direct call that named typed parameters out of order was rejected with E207.
- A named call that skipped a required parameter split the tiers; it is now E206.
- `name(map)`, `name(element)` and `name(object)` crashed, and so did `{a: int} <: map` and `<p> <: element`. Both read a shape past the end of the bare generic kinds. `object <: map` is now `false`, since `object` holds nominal values of every kind (S2.1.1v4), and `object`, `date` and `time` print and name as themselves rather than as `map` and `datetime` (`type_alias_name`).

Found and filed: [LR03-33](#lr03-33) (container patterns and function types still compare by kind), [LR03-34](<Lambda_Issue_Ledger (fixed).md#lr03-34>) (a pattern annotation is rejected statically), [LR03-35](#lr03-35) (an object literal drops an undeclared field), [LR07-39](<Lambda_Issue_Ledger (fixed).md#lr07-39>) (a default naming an earlier parameter fails on the JIT's direct call), [LR07-40](#lr07-40) (an unknown or repeated argument name is dropped silently) and [LR07-41](<Lambda_Issue_Ledger (fixed).md#lr07-41>) (the JIT crashes on a self-referencing union's value).

Verification: `make test-lambda-baseline` 5962/5962 (the forced-GC sweep included), the `kTune27TierParity` fixtures (three tiers), the named-argument negatives, every golden with `LAMBDA_EXEC_BACKEND=interp` (1005/1005) and `LAMBDA_EXEC_BACKEND=jit` (1004/1005). The one JIT miss, `latex/test_latex_m7`, timed out under the sweep's load and matches its golden alone. The validator gtest suites pass 154/154. `make test-radiant-baseline` had seven failures under the full parallel run: four page-load timeouts, the page suite's zengarden, one view UI fixture and the cascade-memory check. Each passes when rerun on its own.

### Hazard and recursion pass — 2026-09-26

A crash, two stale caps and three latent hazards were closed together, each with a regression that fails on the tree before the fix:
- [LR03-28](<Lambda_Issue_Ledger (fixed).md#lr03-28>) and [LR03-27](<Lambda_Issue_Ledger (fixed).md#lr03-27>): a `that` body is now an `fn` of its own, as TE-20 named, which both tiers call where the type is named. A body that names its own type recurses as any `fn` does, and an imported type's body runs in its declaring module on the JIT too (S11.4.11 status row).
- [LR08-6](<Lambda_Issue_Ledger (fixed).md#lr08-6>) and [LR11-4](<Lambda_Issue_Ledger (fixed).md#lr11-4>): the 64-field caps had gone with the shape pool and SCU10, but a shape draft that could not grow still truncated an edit silently, and the printer printed any map over 10,000 fields as `{[invalid map_type length]}`.
- [LR11-2](<Lambda_Issue_Ledger (fixed).md#lr11-2>): the render map's retransform skipped a dirty entry that an insert displaced behind its iterator.
- [LR11-3](<Lambda_Issue_Ledger (fixed).md#lr11-3>): MarkEditor chose which buffers to free or regrow from `ui_mode_` and from "not my arena, so malloc's"; it now asks the owner, and its child growth moves the owned scalar tail it had left behind.
- §15.1's masked memory-safety bug: the event-loop SIGSEGV band-aid was already gone; timer-callback stress fixtures now run in the forced-GC lane.

Verified on the tree merged with master: `make test-lambda-baseline` 5967/5967 (`Test262Prelim.RunnerContracts` needs the Test262 data, which a nested worktree reaches only when linked); every golden 1008/1008 with the tier pinned to `jit` and to `interp`. Before the merge, `make test-radiant-baseline` was green but for fixtures a nested worktree cannot reach through the tracked relative link `test/jquery-ui` (the four jQuery UI clicks, 31/31 assertions with the data linked) and two runs killed under load (the page suite and `RadiantViewTest.WindowScrollOnlyEmitsForPositionChanges`), each of which passes when rerun. Found on the way, not a defect of these: a `that` body cannot name a type declared after it, since only a type's own name is bound before its body and S10.1.7v2 reads an unbound bare name as `~.Name`, so two types cannot name each other.

### Site snippet pass — 2026-09-30

Running every Lambda snippet on the website (`site/`) against the current build found five defects: [LR01-18](<Lambda_Issue_Ledger (fixed).md#lr01-18>), [LR02-32](<Lambda_Issue_Ledger (fixed).md#lr02-32>), [LR02-33](<Lambda_Issue_Ledger (fixed).md#lr02-33>), [LR11-9](<Lambda_Issue_Ledger (fixed).md#lr11-9>) and [LR13-16](<Lambda_Issue_Ledger (fixed).md#lr13-16>). Two further findings are not defects. A constrained type used as a map field is enforced by its base only, by `is` and by `lambda validate` alike (`{age: 300} is {age: Age}` is `true`); S11.4.6 rules that interim ("enforce the base only, for now") and its status row records it. And `<body d *content(b)>` multiplies `d` by the array, because juxtaposed content continues through a binary `*`; `;` is the separator that makes the spread an item (`<body d; *content(b)>` works on both tiers), and the `error` child the product leaves is a value error flowing as data (S7.4.1).

### Std test triage — 2026-10-07

`test_lambda_gtest`, `test_lambda_extended_gtest` and `test_lambda_std_gtest` used to drop every `.ls` that had no golden, so 57 `test/std` scripts (added 2026-03, written against syntax that had since changed) and a few `test/lambda` scripts never ran. Discovery now fails a script without its golden unless it is named `_*`, `mod_*` or `schema_*` (`test/test_script_discovery.hpp`). Triage fixed and goldened 41 scripts, moved 12 compile-error scripts to `test/lambda/negative/` under `test_lambda_errors_gtest`, and parked nine as `_*.ls` (spec-correct output kept as `_*.expected.pending` where one exists): [LR02-32](<Lambda_Issue_Ledger (fixed).md#lr02-32>) (`_query_depth`), [LR02-34](<Lambda_Issue_Ledger (fixed).md#lr02-34>) (`_closures`), [LR02-35](<Lambda_Issue_Ledger (fixed).md#lr02-35>) (`_undefined_function`, `_undefined_variable`; reactivated as negative fixtures on 2026-11-03), [LR03-40](#lr03-40) (`_namespace_decl`, reactivated as `namespace_decl` on 2026-10-29), [LR03-41](#lr03-41) (`_type_declarations`, `_object_limits`), [LR10-19](<Lambda_Issue_Ledger (fixed).md#lr10-19>) (`_raise_in_pure_fn`), and the S11.4.6 base-only interim (`_object_constraint_fail`). [LR02-36](#lr02-36) was found along the way.

---


## 1. Compilation pipeline, CLI & REPL (LR01)

<a id="lr01-2"></a>**LR01-2 · `serve` is a stub · OPEN**
The subcommand exists but does nothing: `// TODO: Phase 5 — instantiate Server,
configure, and run` (`lambda/main.cpp:3818`).

<a id="lr01-6"></a>**LR01-6 · Fixed and non-reentrant static buffers · OPEN**
Module BSS name `char buf[256]` (`runner.cpp:565`); REPL synthetic path `char
script_path[64]` (`main.cpp:903`); the JS CLI thread stack is a 256 MB
`JS_CLI_STACK_SIZE` allocated per run (`main.cpp:264`, applied `:316`); and
non-reentrant `static char mir_error_msg[256]` (`main.cpp:1560`).

<a id="lr01-9"></a>**LR01-9 · Namespace export gaps (pub vars) · OPEN**
`module_build_lambda_namespace` still skips **pub vars** entirely —
`// This will be addressed when we add live binding support.`
(`lambda/runtime/module_registry.cpp:445`). Cross-language importers see only
functions.

<a id="lr01-10"></a>**LR01-10 · Built-in module names are hardcoded · PARTIAL**
`resolve_module_path` is gone; resolution now runs through
`resolve_imported_module` (`lambda/runtime/build_ast.cpp:2346`), which still
hardcodes `"math"` and `"io"` by `strview_equal` plus two builtin aliases.
*Residue:* adding a built-in still means editing this function — but the Jube
path is now data-driven (`registered_jube_module_name`, `jube_module_imports`),
so the hardcoding no longer blocks third-party modules.

<a id="lr01-11"></a>**LR01-11 · Registry registration is entry-path-asymmetric · OPEN**
`load_script` registers a module for cross-language import only when
`context && context->heap` exists (`runner.cpp:1136`). During pure
Lambda→Lambda import the context is not yet set up, so those modules are not
registered; only the JS→Lambda path, which sets up context first, registers
them. The adjacent comment (`:1135`) documents the asymmetry rather than fixing
it.

<a id="lr01-13"></a>**LR01-13 · Teardown ordering is load-bearing · OPEN**
`runtime_reset_heap` (`runner.cpp:1752`) and `runtime_cleanup` (`:1872`) both
construct a temporary `EvalContext`, hand it the retained `heap` / `name_pool` /
`type_list`, and rely on releasing the name pool only *after* heap destruction
(`:1825`, `:1939`). The ordering and the temporary-context trick are required
and are not free to reorder.


---


<a id="lr01-21"></a>LR01-21 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr01-21>).


<a id="lr01-22"></a>**LR01-22 · Experimental Lambda MIR MVP needs the new error rules · OPEN (2026-11-03)**

The production frontend enforces S7.7.2v2/S7.7.4v2 retained binding outcomes
and S11.4.6v4 normal admission through error unions. Experimental MVP fixtures
still use clean returns after fallible admissions/assignments and unchecked
loop conversions. Six incompatible fixtures were found against `88d30f849`;
the latest MVP work at `1b0927e30` brings the current count to eleven.
`admitted_call` explicitly rejects propagation, and unary admission excludes
`OPERATOR_PROPAGATE` (`lambda/runtime/mir/mir_plan.cpp`). Adapt fixtures and
prototype together; do not restore declaration exits or erase error outcomes.
Normal admission and post-binding recovery also need prototype qualification.
**USER, 2026-11-03: leave MVP adaptation to the ongoing main-checkout work.**
This merge preserves that implementation without claiming MVP qualification.
Evidence: `temp/error-handling-merge-20261103T054805Z/latest-mvp-frontend.json`
and `final-source-audit.json`.
[Production qualification](<impl/Lambda_Impl_Type_Error_Handling (done).md#production-integration-and-user-acceptance-2026-11-03>).

<a id="lr01-23"></a>LR01-23 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr01-23>).


<a id="lr01-25"></a>LR01-25 is [fixed and archived](<Lambda_Issue_Ledger (fixed).md#lr01-25>).

<a id="lr01-24"></a>LR01-24 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr01-24>).

## 2. Parsing & AST construction (LR02)

<a id="lr02-1"></a>**LR02-1 · Relational result type is representation-sensitive · PARTIAL**
`< <= > >=` still yields `TYPE_BOOL` or `set_type_any(tp, ANY_COMPARE)`
depending on operand openness (`build_ast.cpp:7270`–`7274`), and must stay in
lockstep with the transpiler's vectorized-comparison codegen ([LR07](#7-mir-direct-transpiler--jit-lr_07)).
*Residue:* the `ARRAY_NUM` third outcome the doc described is no longer produced
here, so the lockstep surface is narrower than documented but still real.

<a id="lr02-2"></a>LR02-2 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr02-2>).


<a id="lr02-3"></a>LR02-3 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr02-3>).


<a id="lr02-6"></a>**LR02-6 · Object literal routing · OPEN (note)**
Object construction goes through the element reduction path and resolves
object-typed tags before ordinary element construction. Retained as a structural
note, not a defect.

<a id="lr02-7"></a>**LR02-7 · Recursion / cycle guards remain load-bearing · PARTIAL**
*Fixed:* `MAX_BUILD_DEPTH` is gone; the `entry_count > 1000` cap in
`lookup_name` is replaced by a tortoise-hare cycle detector
(`build_ast.cpp:2645`–`2657`) after the fixed cap was found to fire on
legitimately large module scopes and cause a tier mismatch (SI3v2 — see
[Tier-mismatch fixes 2026-08-18]); the "skip invalid node and continue"
defensive-recovery arm is gone.
*Residue:* the cycle guard itself is still a safety net standing in for a
stronger structural invariant on scope entry lists.


<a id="lr02-17"></a>**LR02-17 · Bare `x.sum` on a map has never bound a builtin · OBSERVATION (verified 2026-09-03)**
Load-bearing evidence for **S12.3.3v2**, which makes the method-eligible
builtin tier a *call-site* rule: `x.name(...)` may reach a builtin, bare
`x.name` may not. The implementation has always behaved this way, by
construction rather than by intent — `get_sys_func_for_method`
(`build_ast.cpp:487`) is keyed on the parenthesized argument count, and its
only call site (`build_ast.cpp:8266`) sits inside the call-expression
builder, after `direct_lookup_object_method`. The member-expression builder
never consults the registry. Probe (release `lambda.exe`, commit `ababcb674`,
`temp/probe_bare_member2.ls`): on `let m = {a: 1, b: 2}`, `m.len()` → `2`
while bare `m.len` → `null` and `m.len == null` → `true`.

Why it matters: S8.2.1v4 now makes `obj["m"]` the dynamic form of `obj.m`,
reaching the type's methods. That is only safe because the builtin tier is
call-only — otherwise `m[key]` probing on a plain map would return a bound
builtin whenever `key` happened to spell one, instead of `null`. Any future
change that lets bare member access fall through to the registry silently
breaks that guarantee. Recorded as an observation, not a defect: nothing to
fix, but the property must not regress. [OB5, [Type_Object §16](Lambda_Type_Object.md)]



<a id="lr02-23"></a>**LR02-23 · S16.10.2 is silent on named-argument names, `not`, and the named values · OBSERVATION (2026-09-24)**
Two data-name questions surfaced while the reference grammar took over C's
keyword behaviour. Both parsers now agree on each, so nothing diverges, but
neither behaviour is ruled.
- **Named arguments.** C's `parse_call_argument` (:1666) takes any
  `token_is_key` word before `:`, so `f(if: 1)` and `f(type: 1)` parse. The
  grammar now does the same through `_data_name`; it used to admit `let` alone
  and to take or refuse the other keywords by accident of parse state. A
  keyword can never name the parameter (S16.10.1v2), so such an argument can
  only ever reach a builtin. Rule whether a named-argument name is a data name.
- **`not` and the named values.** S16.10.2 says container names admit
  keywords, yet both parsers refuse `not`, `true`, `false`, `inf` and `nan` as
  data names (`{true: 1}`, `m.not`). `token_is_name_word` omits `NOT` and
  `NAMED_VALUE`, and the grammar reserves the five words without admitting
  them as data names. Rule whether S16.10.2's "keywords" covers them.


<a id="lr02-27"></a>**LR02-27 · Function-type parameters without `: T`: C admits them untyped, the grammar rejects them (S11.1.5v2, S16.10.1v2) · OPEN, needs a ruling (found 2026-09-24)**
The two front ends read a function-type parameter differently.
- **C** (`parse_fn_type`, `parse_type_pattern.cpp:749`) takes any word as the parameter name, and `: T` is optional. So `type F = fn (x) int` declares an untyped parameter. `fn (int) int` declares one untyped parameter *named* `int`, although S16.10.1v2 bars that word as a name everywhere else (`fn g(int) { 1 }` is E201). The contract then checks nothing. With `let f: fn (int) int = (x) => x`, `f("s")` returns `"s"`, where `fn (x: int) int` reports E207 at the call.
- **The reference grammar** requires `name: T` in every slot (`fn_param`, `grammar.js:1332`), so it rejects `fn (int) int`, `pn (int) int` and `fn (x) int`.

The positional form is documented and used:
- `doc/Lambda_Type.md` describes `fn (int) int` as "Takes int, returns int", in its function-type table (:404–:412) and in `apply_fn` (:455).
- `doc/Doc_Convention.md` uses it in its `type`-marker example (:214, :232).
- The S11.1.5v2 fixture `test/lambda/proc/fn_pn_function_types.ls` spells it on five lines (`PureUnary`, `ProcUnary`, `apply_fn`, `apply_pn`, and the `is` checks).

S11.1.5v2 shows only named parameters, and Design_Syntax §7.29 leaves the form "Not decided here". Under D8.1.1, no ruling yet says which side is wrong.

**Needs a ruling:** may a signature spell a parameter by its type alone?
- **If it may,** C must read `int` as a type, and the grammar must accept the form.
- **If it may not,** C must reject it, and the docs and the fixture must migrate to `fn (x: int) int`.
- **Either way,** rule whether an untyped name (`fn (x) int`) is allowed.


**LR02-14/15 outcome (2026-08-27).** Both landed; baseline **3966/3966**.
S16.10.1 was narrowed to **v2** (spec 18.0.0) twice during implementation:
first from the whole keyword table to *capture-real* words only (the full ban
cost 332 corpus files and broke public APIs), then again to release
`else case default on` — S16.2.2v2 already called the first three
continuation-only, so they were never capture-real. Final counts: 60 barred,
28 allowed; `state` and `lambda` are barred by **reservation**, not capture.
Migration was 52 `.ls` files plus one `.mir-check` sidecar. The lasting
lesson is recorded in §7.24: allowing a word takes **two** changes — the
lexer bar and `token_is_identifier_like` — or declarations are accepted while
every use fails to parse.



---






<a id="lr02-36"></a>LR02-36 is [fixed and archived](<Lambda_Issue_Ledger (fixed).md#lr02-36>).

<a id="lr02-37"></a>LR02-37 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr02-37>).


## 3. Value & type model (LR03)

<a id="lr03-40"></a>**LR03-40 · Qualified-name integration · PARTIAL (core fixed 2026-10-29; Mark namespace encoding pending)**

**S8.2.2v6:** all four original discrepancies below are repaired. Source symbols
store local characters and resolved namespace identity; maps, source attributes,
parsed XML, Input copies, iteration and editor rebuilds preserve qualified and
global keys independently. XML formatting retains resolved identity and native
DOM/SVG consumers handle the new representation. `namespace_decl.ls` is active
again in the standard suite.

**Remaining:** Mark has no ruled namespace-URI encoding. Formatting a resolved
XML name as Mark and reparsing it loses namespace identity; the preserved
reproducer is `test/lambda/_namespace_mark_pending.ls`. Choosing new syntax or
reflection is outside this fix pass and needs a ruling (namespace design Q2).
The record stays PARTIAL for this format boundary. Implementation and focused/
aggregate qualification: [names, presence and run-configuration follow-up](<impl/Lambda_Impl_Ledger_Names_Presence_Followup (done).md>).

*Original report (2026-10-06; the four discrepancies below are now fixed):*

S8.2.2v4 makes a key's identity its resolved namespace plus its normalized characters, so `ns.a` and the global `a` are different keys and two prefixes that resolve to one namespace are one key. Four places disagree, and the user ruled on 2026-10-06 that each must follow the namespace design:
1. **The map face compares local characters only.** `fn_map_set` takes a `Symbol` key's `chars`/`len`, `map_get` goes through `key.get_chars()` into `_map_get` by bytes, and `shape_field_name_equals` and the hash lookups carry no namespace, so a qualified symbol written to a map lands on, or reads, the unqualified field of the same spelling. Element attribute reads (`target_equal(field->ns, symbol_lambda_namespace(key))`) and map/element equality (`map_find_matching_field`) already compare the namespace.
2. **An element literal desugars `ns.attr: v` into a nested map.** `<a xlink.href: "x", href: "y">` becomes `<a xlink: {href: "x"}, href: "y">` through `build_ns_attr_map_from_parts` (build_ast.cpp, the "legacy desugaring" at the element-attribute reduction). Ruled wrong: it was a workaround from before namespaces were defined; `xlink.href` is one qualified attribute key, keyed by the resolved namespace of `xlink` and the local name `href`.
3. **Parsed XML resolves nothing.** `parse("<a xmlns:xlink=… xlink:href=…/>", 'xml')` yields the attributes `xmlns:xlink` and `xlink:href` as flat names with the colon kept and `ShapeEntry::ns` NULL; no parser sets a namespace target. Ruled wrong for the same reason: a prefix declared by `xmlns:` must resolve to its namespace target and the attribute be keyed by (target, local name); the same holds for prefixed tags and `TypeElmt::ns`.
4. **A qualified symbol's characters include its prefix.** `namespace_symbol_type` (build_ast.cpp) spells the symbol `prefix.field` and attaches the resolved `Target*`; under S8.2.2v4 the normalized characters are the local name and the prefix is only how the namespace was written, so two prefixes bound to one namespace must compare equal.


<a id="lr03-2"></a>**LR03-2 · Hard-coded capacity caps · OPEN**
`TYPEMAP_HASH_CAPACITY` 32 and `TYPEMAP_HASH_DYNAMIC_MAX_CAPACITY` 32768
(`lambda/lambda-data.hpp:346`–`347`) bound the per-map hash table; on saturation
lookups silently fall back to the O(n) shape chain. `NAME_POOL_SYMBOL_LIMIT` 32
(`lambda/lambda.h:77`) and `LAMBDA_TCO_MAX_ITERATIONS` 1000000 (`:83`) are
likewise fixed. `ArrayNumShape.ndim` is bounded 1..32 — see [LR05-1](<Lambda_Issue_Ledger (fixed).md#lr05-1>).

<a id="lr03-5"></a>**LR03-5 · `it2d` / `it2b` coercions · PARTIAL**
*Improved 2026-09-14:* `item_try_to_double` is now the fallible numeric boundary.
Float contract admission, typed-array construction/storage, interpreter typed
float literals, and `float(decimal)` use it, so a nonnumeric Item or failed
decimal conversion returns `ItemError` before it can become a lane value.
`it2b` remains deliberate: all numbers, including floats and NaN, are truthy
under **S3.1–S3.2**.
*Residue:* the legacy `it2d` scalar ABI has no error return and still maps an
unproven Item to NaN. It is retained for callers that have already established a
numeric source; migrating every such native/guest call to a fallible boundary is
separate work.

<a id="lr03-13"></a>**LR03-13 · A function contract's return type is trusted, never checked · IMPLEMENTED 2026-09-27, waiting on a ruling (found 2026-09-24)**
`let h: fn (y: int) int = (y) => "s"` is admitted, and so is a function
declared `string`: admission tests the colour (**S11.1.5v2**), not the return.
A call through `h` is still typed `int`, so on the JIT `{v: h(3)}` is
`{ v: 0 }` (the result passes through `lambda_item_to_int_lane_c`), `h(3) + 1`
is `1`, and `let z: int = h(3)` binds `0` where the interpreter raises E201;
the interpreter's map lays out an int field and prints the string's pointer.
**S7.4.1** (*interfaces enforce*) and **S7.7.1** (declared returns are
boundaries) point at a check, but no ruling places it: on the call through the
contract where the callee is unresolved (failing as **S7.7.3**'s call-site
contagion does), at admission where the admitted function's return is known,
or both. Since 2026-09-24 a signature's return contract is the value type, as
a declaration's is (`test/lambda/fn_type_curried_call.ls`), so curried
contracts now behave the same way; before, a curried call typed as a
function and crashed a map literal instead.
*Implemented 2026-09-27, both tiers, placement unruled:* a call whose callee is a binding or parameter declared with a function-type contract checks its result against that contract's return where the call is made (`ast_call_contract_return`, `ast.hpp`; T0 `interp_check_contract_return`, the JIT before its unbox). The failure is the call's value (E201 "function return"), as S7.7.3's call-site contagion is. A direct callee's own declared return governs instead, and a contract with a binder or an open return is not checked. The JIT reads such a call as a boxed join (TE-17 I3). The alternative placement, at admission, is not built. Fixture `test/lambda/contract_return_check.ls`.

<a id="lr03-17"></a>LR03-17 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr03-17>).


<a id="lr03-33"></a>**LR03-33 · Container patterns and function types compare by kind under `==` · PARTIAL**

**2026-12-23 (S5.5.2, S5.6.2, S2.1.1v4).** Declared map, element,
and sequence patterns now compare structurally, including recursive
patterns. Structural kind reflection preserves its tagged shape for
existing inspection and normalizes to the kind for equality and hashing.
The function-type and datetime reflection questions remain open.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

**Original report, 2026-09-26.**
`lambda_type_repr_equal` compares a map, element, bracket-pattern or function type by kind alone. So `{a: int} == {b: string}`, `<p> == <div>`, `[int] == [string]` and `fn (x: int) int == fn (x: string) int` are all `true`. The cause is `type(x)`: S2.1.1v4 has it name the kind, but for an element it returns the element's own tagged shape, kept for `name(type(e))` (074321c54a), and for a named map alias its TypeMap. Nothing tells that shape from a declared pattern of the same kind, and structural comparison would make `type(<p>) == element` `false`, which about 70 library and fixture lines rely on (`type(c) == element`). The same split shows under `is`: `<div> is type(<p>)` is `false`, because the shape is tested as the pattern `<p>`, while `type(<p>) == element` is `true`. A fix has `type(x)` of a structural element or map return the kind, keeps the tag elsewhere for `name()`, and then compares patterns structurally. Function types also wait on S11.1.4v2's pending variance. Related, and unruled: `type()` names `datetime` for a date value, so `type(t'2025-01-01') == date` is `false`; S2.1.1v4 does not say whether `type()` names the `date`/`time` sub-kind, as it names `list` and `range`.

<a id="lr03-35"></a>**LR03-35 · An object literal drops a field its type does not declare (S2.1.4) · OPEN (found 2026-09-26, while fixing LR03-19)**
With `type P { a: int, b: string }`, `<P a: 1, b: "x", extra: 5>` prints `<P a: 1, b: "x">` and `.extra` is `null`, on both tiers and with no diagnostic. S2.1.4(3) makes an instance open: it may hold fields the type does not declare. A member addition does keep one (`p.z = 9`, fixture `proc/object_open_instance.ls`). No ruling says whether the literal keeps the field, as a shape transition, or rejects it; dropping it silently fits neither.


---


<a id="lr03-41"></a>**LR03-41 · Inherited-default override policy · PARTIAL, location fixed 2026-11-12; policy needs a ruling (found 2026-10-07, std test triage)**
**Original report (location now fixed):** `type Animal { name: string, sound: string = "..." }` then `type Dog : Animal { sound: string = "woof" }` is rejected with `error[E209]: duplicate definition of 'sound' in the same scope`, located at line 1 column 1 rather than at the redeclaration. S2.1.3v2 (and OB7) say only that attributes "merge", so whether a derived type may override an inherited field's default needs a ruling; the location is wrong either way. Parked tests: `test/std/core/statements/_type_declarations.ls`, `test/std/boundary/_object_limits.ls` (their pending goldens assume the override is allowed).

**Location fixed (S7.4.4):** synthetic scope entries now retain the written field's source span. `negative/semantic/inherited_field_location.ls` reports line 7, column 5 on interp/AUTO/JIT. The inherited-default policy remains unresolved; no override behavior or parked golden is changed. [Qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).



## 4. Numbers, decimal & datetime (LR04)


<a id="lr04-2"></a>**LR04-2 · BigInt still has practical caps · OPEN**
`bigint_precision_context` caps precision at 100000 digits
(`lambda-decimal.cpp:1224`, `:1594`) and shift helpers reject counts above
100000 bits (`:1773`, `:1803`); string ingest rejects above 100000 (`:1310`).
Implementation guardrails, not mathematical limits in the surface model.


<a id="lr04-5"></a>**LR04-5 · Float↔decimal round-trip via text is lossy and hot · PARTIAL**
*Improved 2026-09-14:* float spelling now probes at most `DBL_DECIMAL_DIG`
significant digits, the mathematically sufficient binary64 bound, rather than
21. Decimal→float accepts specials and in-range integral decimals directly and
has a fallible `decimal_try_to_double` boundary; it never silently substitutes
`0.0` on conversion failure. Subnormal and maximum-finite values round-trip in
the regression suite, satisfying **S4.7.1**.
*Residue:* mpdecimal exposes no direct binary64 import/export API. General
non-integral decimal conversion still needs its scientific spelling and `strtod`;
replacing that path requires a dedicated correctly-rounded converter or an
approved dependency.

<a id="lr04-6"></a>**LR04-6 · `error_code` / sentinel coupling · OPEN**
Division-by-zero and invalid decimal results can still collapse to a generic
`ItemError`; structured `LambdaError` codes are attached upstream — see
[§10](#10-error-handling-lr_10).

<a id="lr04-7"></a>**LR04-7 · DateTime range caps · OPEN**
`DATETIME_MAX_YEAR 4191` (`lib/datetime.h:95`) bounds years to −4000…+4191;
`tz_offset_biased : 11` (`:28`) bounds the offset to ±1023 minutes; milliseconds
are the finest precision. Out-of-range construction yields
`DATETIME_MAKE_ERROR()`.

## 5. Strings, symbols & vectors (LR05)


<a id="lr05-6"></a>**LR05-6 · Fixed-size buffer truncation in stencils · OPEN**
`STENCIL_MEDIAN_CAP 4096` (`lambda-vector.cpp:4045`) rejects larger median
kernels (`:4070`) and backs a 4096-element stack `medbuf` (`:4086`); `fn_otsu`
hard-codes 256 bins in a stack `int64_t h[256]` (`:4501`).

<a id="lr05-7"></a>**LR05-7 · utf8proc allocation crosses the allocator boundary · OPEN**
Normalizers return raw utf8proc-allocated buffers that callers must `raw_free`
(`utf_string.cpp:64`–`65`, `:90`); the `RAWALLOC_OK` annotations acknowledge
this sits outside the pool/GC discipline.


<a id="lr05-17"></a>**LR05-17 · String-pattern design questions with no formal open-issue entry · OPEN (logged 2026-10-23, string doc consolidation)**
These pattern questions are open in the vibe records but have no `SO#` entry in `doc/Lambda_Formal_Semantics.md` Appendix B (SO32 captures and SO47 the empty needle already have one):
- **SPO7, value half resolved 2026-11-03 (S10.1.1v5):** value expressions now use `to` > `&` > `!` > `|`; implementation qualification remains [LR02-37](#lr02-37). The island half is SP19.
- **SPO10:** what `.`, `...` and `"\s"` match across line terminators. Today `.` stops at a newline and `...` does not; the recommendation is a dotall `.` and the ECMAScript `\s` set.
- **SPO12, spelling half:** how to write a case-insensitive `is` or `match`. The folding rule is S17.7.1. SP16's `\tag( … )` family, which the recommendation leaned on, was superseded by SP24.
- **SPO1:** multi-letter and Unicode class names (`\p{Letter}`), deferred on 2026-08-07.
- **Rev 1 questions never ruled (2026-01-27):** whether recursive patterns are allowed, and how detailed a pattern-mismatch diagnostic should be.

Full text and recommendations: [Lambda_Design_String_Pattern.md §9](Lambda_Design_String_Pattern.md#9-open-issues-spo1spo14).

---


## 6. C transpiler — legacy C2MIR (LR06)

**All nine issues are archived in the [fixed issue ledger](<Lambda_Issue_Ledger (fixed).md#lr06-r1r9>).** The backend no longer exists in the tree.

## 7. MIR Direct transpiler & JIT (LR07)

These cluster around three structural facts: MIR's immutable register types, the
dual native-or-boxed value representation, and GC rooting under a non-moving
collector.

<a id="lr07-2"></a>**LR07-2 · "undeclared reg 0" guard · OPEN**
Value-less statements would return the invalid register 0 and crash MIR;
`emit_null_item_reg` (`transpile-mir.cpp:1227`) synthesizes a boxed-null
register instead. The same hazard recurs at the `match` and let/var/break/
continue null-move sites (`:3724`, `:4050`).

<a id="lr07-3"></a>**LR07-3 · Typed-array construction gap · OPEN**
MIR Direct still never emits `array_int()` / `array_int64()` / `array_float()`
even though the registry exports them (`sys_func_registry.c:1306`, `:1308`); it
always builds a generic `Array*`. Element access and mutation have partial fast
paths gated on an `elem_type` proven through `fill()` narrowing or mutation
analysis, guarded by `safe_native_int` (`transpile-mir.cpp:15236`–`15260`), with
frequent `item_at` / `fn_array_set` fallbacks.
*Reframed:* the doc described this as "diverges from C2MIR, in C2MIR's favour,
port it into MIR Direct." With C2MIR deleted there is no reference
implementation left to port — this is now a from-scratch MIR Direct feature.

<a id="lr07-6"></a>**LR07-6 · MATCH and vectorized-comparison results are forced boxed · OPEN**
To prevent callers re-boxing an already-boxed value and then dereferencing it as
a pointer.

<a id="lr07-8"></a>**LR07-8 · Bitwise ops are special-cased before generic dispatch · OPEN**
`band` / `bor` / `bxor` lower to a single MIR instruction and `shl` / `shr` are
guarded against out-of-range shift counts, hard-coded ahead of generic dispatch
because `SysFuncInfo` has no per-argument native-convention field. Paired with
[LR09-2](#9-runtime-builtins-lr_09).

<a id="lr07-9"></a>**LR07-9 · `uint8_t Bool` returns need masking · OPEN**
Runtime functions returning a `uint8_t` bool leave garbage in the upper 56 bits
of the MIR return register, so every bool box/unbox must call `emit_uext8`
(`transpile-mir.cpp:2796`, used `:3355`, `:8576`).

<a id="lr07-11"></a>**LR07-11 · Fixed-size structural caps · PARTIAL (long names fixed 2026-10-31)**
**S1.6:** source names, closure captures, imports and generated MIR/BSS/prototype
identities retain their complete spelling. Names sharing more than 128 bytes
remain distinct on interp, auto and jit; `ledger_long_names.ls` and its imported
module cover the former truncation paths.

**Residue:** `var_scopes[64]` and `loop_stack[32]` remain bounded; this pass does
not lift their independent structural caps. Implementation and qualification:
[containment follow-up](<impl/Lambda_Impl_Ledger_Containment_Followup (done).md>).

<a id="lr07-13"></a>**LR07-13 · Interpreter TCO iteration ceiling · OPEN**

The interpreter retains `LAMBDA_INTERP_TCO_MAX_ITERATIONS`; a correctly
transformed tail loop consumes no native stack. Review the remaining ceiling
against the execution/interrupt policy before changing it (D8.3.1–D8.3.2).
The old Full MIR iteration guard disappeared with that emitter. Its unused
`is_tco_function_safe` proof and two private walkers are removed in the
2026-11-10 helper audit; neither T0 nor MVP called them. T0's live recursive-call
identity and tail-position analysis remain. This retirement does not lift the
interpreter ceiling. [Audit and evidence](impl/Lambda_Impl_MIR_Full_Retirement.md#runtime-helper-audit-2026-11-10).


<a id="lr07-14"></a>**LR07-14 · Cross-cutting gaps · OPEN (rollup)**
Numeric result-domain inference is duplicated across AST / MIR / runtime;
`SysFuncInfo` has no complete data-driven argument convention, so some return
conventions still use ad-hoc switches; and there is no debug-mode validation
that a boxed value carries the representation the transpiler believes it does.
The Stack API is the physical ownership authority; `Lambda_Impl_Numbers.md` owns
the semantic-promotion consolidation.

---


<a id="lr07-18"></a>**LR07-18 · JIT turns error values into the string `"<error>"` · PARTIAL (found 2026-09-21; rows fixed 2026-09-25)**
`let m = max(["b","a","c"]); [type(m), m is error]` is `[string, false]` on the
JIT and `[error, true]` on the interpreter; `slice("hello", 1.5, 3)` does the
same. An error reaching a string-typed unboxing adapter becomes the static
7-character string `"<error>"` (`lambda/core/lambda-data.cpp:562`, `it2s`; the
same pattern at `lambda-eval.cpp:4020`). Contradicts **S7.4** / **S7.10**
(errors are never ordinary values) and **S1.6**.

*Fixed 2026-09-25:* the `max` case had been fixed by a20e59b4f. The rest were registry rows that return an ordinary error but declared `may_error=false`, so a call typed as its success shape and the JIT unboxed the error: `slice` (both arities), `take`, `drop`, `replace` (both), `url_resolve`, `symbol/2`, `chr`, `real`, `imag`, `ndim` and `sort/2` (a string became `"<error>"`, a symbol null, a float `nan`, an int `0`). They now declare it (S11.4.9, D7.1.3), and `sys_func_call_may_return_error` keeps provably clean calls clean: constant integer offsets on a text, materialized or range source; all-text `replace`; a complex `real`/`imag`; an error-free `chr` or `ndim` operand. `format` returned `String*`; it now returns an Item (D7.6.1), so an error operand stays an error instead of the text `"<error>"`, and a bad format is an error on both tiers. The string builders keep their in-place appends: a `string | error` part of an owned chain or a flattened leaf takes a cold error edge or the all-string guard (hyphen2's append profile is unchanged at 11,092 calls). Corpus: three typed benchmark bindings (`hyphen_typed.ls`, `json2.ls`) and `openapi_json` rescue with `or ""`, and `Lambda_Func.md`'s variadic `printf` example, which never worked (`format` has no printf mode), was replaced. Fixture `test/lambda/proc/sysfunc_text_error_lane.ls`; `slice_float_indices.ls` is now pinned on every tier (it was wrong on the JIT, hidden by `auto`).
*Requalified 2026-11-03:* **the inferred-string reassignment residue is fixed**
by S7.7.4v2's continued binding outcomes. `var line = "a"; line = line ++
slice(s, 1.5, 3)` retains the error and executes later statements on interp,
auto and jit, including forced poisoned GC and low promotion thresholds.
`proc/inferred_string_error_outcome.ls` pins explicit recovery, later appends,
snapshots and capture transport. No new runtime change is needed for this
reported case. [Qualification](<impl/Lambda_Impl_Ledger_Tier_Fixes (done).md>).

*Remaining effect-policy questions (not reproduced tier mismatches):*
- **Unproven `int` offsets.** `fn f(s: string, i: int) => slice(s, i, i + 1)` is now E208, because `int` admits `nan` and `inf` and a non-finite offset errors. Whether such an offset should clamp or read as absent (S7.10.2 admission) is unruled; a ruling would let an `int`-typed offset prove the call clean.
- **`format`.** A function returning `format(x, 'json')` is E208 too: formatting a value that holds a complex number fails.




<a id="lr07-29"></a>LR07-29 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-29>).


<a id="lr07-40"></a>**LR07-40 · Unknown argument names are dropped; duplicate slots are diagnosed (S12.3.2) · PARTIAL (found 2026-09-26, while fixing LR07-19)**
Original reproducer: with `fn f(a, b = 2) => [a, b]`, both `f(1, zz: 5)` and `f(5, a: 1)` silently produced `[1, 2]`; argument normalization either skipped an unknown name or overwrote a filled slot. **Fixed 2026-10-28:** duplicate positional/named and named/named slots report E206 before normalization, including method calls. Positional arguments after named ones still fill the next empty slot, as documented. **Residue:** unknown argument names are still ignored; their policy remains outside this implementation pass. See [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).

<a id="lr07-42"></a>**LR07-42 · An async procedure's state machine grows quadratically with its calls: ~300 ms to compile `beng/knucleotide` (D8.3.1) · OPEN (found 2026-10-03, by the AUTO benchmark sweep)**
`test/benchmark/beng/knucleotide.ls` (rewritten in `c839925ca`) runs a 2–3 ms workload, but AUTO takes ~318 ms end to end and eager JIT ~236 ms (quiet machine, release). The v50 binary shows the same cost on the new script, so this is a codegen cost, not a recent regression. `main` reads its input with `io.read(INPUT_PATH)^`. That makes it an async procedure (the concurrency planner logs "pn main suspends because it calls io_read"), and an async procedure must run as a resumable MIR state machine. T0 therefore compiles it synchronously at first entry, together with its 8 direct callees (`interp_make_closure` → `compile_ast_function_satellite`). Under `LAMBDA_SATELLITE_CLUSTER_SKIP`, the image costs 315 ms with every member and 23 ms with `main` alone. Most of the cost follows `print_count`, a one-line callee: skipping it leaves 82 ms. The size is in `main` itself: **54,254 MIR lines**, of 59,238 for the whole module.

Two causes multiply:

1. **A resume state at every call that can raise.** `mir_call_may_suspend` is correct here: every local callee has `may_await = 0`. But each call to a raising `pn` has an error exit, and in an async procedure every error exit unwinds the task scope through `transpile_task_scope_unwind_to`. `lambda_task_scope_unwind` may suspend, so each such exit allocates its own park/resume state. `main` gets 12 states: 2 for `io.read` and 10 for scope unwinds after `extract_three`, `count_small_kmers`, two `print_frequency_table` calls and five `print_count` calls. `main` starts no task, so under S13.3.1 (a handle is owned by the nearest lexical block) its scope can hold no handle to join at any of those exits.
2. **Each state saves every register created so far, live or not.** `new_reg` calls `async_track_reg`, which adds every register an async procedure creates to `mt->async_spills`, and the list never shrinks. Each state's `async_save_spills` / `async_restore_spills` covers the whole prefix, as one `lambda_async_frame_set_word`/`get_word` call per register, each with its own root-slot reloads around it. The words saved per state grow 14, 28, 41, 58, 71, 109, 124, 139, 154, 169, 187, and the MIR between consecutive states grows from ~240 to ~12,000 lines, so size is quadratic in the number of states. `main` has 1,104 `set_word` and 1,104 `get_word` calls.

Confirmation: replacing `io.read(INPUT_PATH)^` with the synchronous `input(INPUT_PATH, "text")^` leaves `main` non-async. The module drops from 59,238 to 5,502 MIR lines with no async states, and eager JIT wall falls from 891 to 121 ms (minimum of 3 at load ~59; read the ratio, not the absolute times). The effect is not specific to this benchmark: any `pn` that awaits once and then makes many calls pays it.

Possible fixes, independent and combinable:

- **(A) Save only what is live across each state.** Restrict `async_save_spills` / `async_restore_spills` to registers live at the suspension point, from a liveness pass over the async function or from the tracked set pruned at scope exits. Cost becomes linear in the number of states, with no semantic change. This is the larger codegen change.
- **(B) Emit no suspendable unwind where the scope can own no handle.** Under S13.3.1 a block owns only the handles started in it, so a procedure (or block) with no `start` in its body can skip the park/resume state at its error exits and unwind synchronously. This removes 10 of `main`'s 12 states here. It depends on the task-scope rules: confirm that nothing else, such as `io.read`'s own task, can be registered in the caller's scope after its await completes. It needs a ruling (D8.3.1 / S13.3).

Repro: `LAMBDA_EXEC_BACKEND=jit ./lambda.exe run test/benchmark/beng/knucleotide.ls` on a debug build, then `wc -l temp/mir_dump.txt`, and count `lambda_async_frame_set_state` in `_main`. Analysis record: [`impl/Lambda_Impl_Interp_Tune2.md`](impl/Lambda_Impl_Interp_Tune2.md) §12.6.



<a id="lr07-53"></a>LR07-53 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-53>).


<a id="lr07-54"></a>LR07-54 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-54>).


<a id="lr07-55"></a>LR07-55 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-55>).


<a id="lr07-56"></a>LR07-56 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-56>).


<a id="lr07-57"></a>LR07-57 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-57>).


<a id="lr07-58"></a>LR07-58 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-58>).


<a id="lr07-59"></a>LR07-59 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-59>).

<a id="lr07-60"></a>LR07-60 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-60>).


<a id="lr07-61"></a>LR07-61 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-61>).


<a id="lr07-62"></a>LR07-62 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-62>).

<a id="lr07-63"></a>LR07-63 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-63>).

<a id="lr07-64"></a>LR07-64 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-64>).

<a id="lr07-65"></a>LR07-65 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-65>).


<a id="lr07-66"></a>LR07-66 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-66>).

<a id="lr07-67"></a>LR07-67 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-67>).

<a id="lr07-68"></a>LR07-68 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-68>).

<a id="lr07-69"></a>LR07-69 is [fixed and archived](<Lambda_Issue_Ledger (fixed).md#lr07-69>).

<a id="lr07-70"></a>LR07-70 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr07-70>).

<a id="lr07-71"></a>**LR07-71 · Eager MVP-Lmd code generation makes Hotwire cold execution costly under concurrent load · OPEN (2026-11-15)**

The recurring `Tiers/HotwireHttpTest.ClientAndServer/1` failure is the MIR
client's 30-second subprocess deadline. AST and AUTO pass. A pinned release
host (`43a9b014723201b7c7f46cd28a2c805bedacd2ed478d2d4a106f42163b889bac`)
running the unchanged 142,866-byte Hotwire bundle with the fixture server
preserves the exact HTTP golden. Initial serial MIR runs take
6.475/5.769/5.761 seconds with 5.63/5.71/5.74 seconds of CPU; AST takes
0.326 seconds and AUTO 0.669 seconds. Each MIR process peaks near 1 GB RSS.

Existing `js-mvp-phases` logging attributes one 6.014-second run to 0.008
seconds parsing, 0.124 seconds planning, 0.998 seconds emission and 4.294
seconds finalization/link/code generation. `lower_pass` in
`lambda/js/mir/js_mir_mir.cpp` eagerly generates all 1,528 functions,
then retrieves every native address with `MIR_gen`. Its largest function is
46,138 instructions and the existing shared policy already selects O1.
The ordinary `JS_TRANSPILE_TIMING` MIR record is zero because the formal
MVP-Lmd entry bypasses the legacy record publication; use the phase log for
this diagnosis.

Four concurrent copies of that same release workload take 16.520–16.659
seconds each; eight take 16.214–16.700 seconds, and a serial run afterward
takes 6.104 seconds. Every run returns the exact golden. Thus contention
increases cold compilation latency, but these experiments do not reproduce
the original 30-second deadline or establish the exact cause of that run.
Evidence and executable provenance are in `temp/hotwire-perf/`, including
`mir-phases.log`, `experiments.json`, `concurrency8.json` and per-run output.

An interleaved same-binary default/O0/O0/default comparison takes
8.705/5.965/5.475/10.930 seconds, with exact golden equality in all four
samples (`opt-paired.json`). O0 reduces compilation cost but still compiles
every function and peaks near 1 GB. This experiment does not qualify a
production optimization-policy change or its steady-execution tradeoff.

The general optimization target is generating native bodies on first use
while retaining their MIR/module ownership, as opposed to compiling dormant
library methods eagerly. Keep explicit MIR selection and the common JS
semantic contract (D8.4.2/D8.4.4); retained closures and cached code must keep
the module alive (D6.3). MIR's lazy interface exists, but the existing Lambda
opt-in is experimental because of previously observed module lifetime gaps;
that flag is not evidence that enabling lazy generation for JS is qualified.
The performance investigation changed no timeout, golden, runtime tier policy
or vendor source. The subsequent test-workflow change moves the nine logical
AST/MIR/AUTO contracts into `test-js-parity` (`SUITE=targeted`). The normal
Lambda baseline selects AUTO for its eight affected contracts; the ninth is
a Radiant view contract. This separates parity coverage from the concurrent
baseline but does not repair the eager code-generation cost.

The first `make test-js-parity SUITE=targeted` stopped in the pre-existing
`build-test` prerequisite at `test-premake-generator`: its image-source
self-test rejected all WebP demux providers, although Input's resolved
LI-030 first-frame decoder now calls `WebPDemux` (D10.1.7/D9.1.1v4).
`utils/test_premake_generator.py` now requires that demux source while
retaining the unused animation, mux and tool exclusions. The generator
self-tests pass (`temp/js-parity-work/generator-after.log`). Independently
built focused parity passes 27/27 runs, and selected AUTO passes 9/9
(`three-mode-report.json` and `auto-report.json` in the same evidence folder).
The next full Make attempt reaches the separate Radiant native-test linker
blocker [RI-091](Radiant_Issue_Ledger.md#ri-091): state-store
and custom-layout test stubs collide with real archive providers. Full Make
qualification remains blocked there. The Lambda aggregate completed
7,492/7,529 with 151/151 server tests and only `ClientAndServer/auto` selected.
Its 35 optimization-trace failures pass in a 122/122 isolated rerun with the
retained profiling executable; the shared host had become a release binary
during the aggregate. The separate signal-137 MIR child and DOM fixture also
pass isolated reruns. These focused reruns do not turn that aggregate into a
clean pass (`lambda-baseline.log`, `opt-baseline-rerun.log`, `mir-rerun.log`,
`js-rerun.log`).


## 8. Memory management & GC (LR08)


<a id="lr08-2"></a>**LR08-2 · Execution-side-stack capacity is reserved up front · OPEN**
Root and raw-number regions have fixed virtual limits. Checked prologues fail
deterministically instead of corrupting adjacent memory, but workloads that
genuinely exceed those reservations cannot grow them dynamically.

<a id="lr08-7"></a>**LR08-7 · Deep recursion consumes root and number watermarks as well as C stack · OPEN**
Frames no longer allocate heap root blocks, but recursion accumulates each
function's statically reserved slots until the epilogue restores them. The
side-stack bound check or the C-stack guard terminates pathological depth,
whichever fires first.

<a id="lr08-9"></a>**LR08-9 · Re-entrant allocation during GC silently skips collection · OPEN**
`gc_collect` guards with `gc->collecting` (`gc_heap.c:1106`) and the allocation
paths check it before triggering (`:628`, `:846`), so an allocation made *during*
tracing or a finalize callback simply skips collecting rather than asserting.
Acceptable, but unguarded against pathological growth inside a callback.

<a id="lr08-10"></a>**LR08-10 · Fixed compile-time sizes · OPEN**
Object size classes are now 16/32/48/64/96/128/256/384 B
(`gc_object_zone.h:16`, `GC_NUM_SIZE_CLASSES 8` at `:43`) with a `malloc`
large-object path above; data-zone blocks 4 MB; bump blocks 4 MB→64 MB;
root/number side-stack reservations and the adaptive-threshold cap are fixed
profiles rather than runtime configuration.


---


## 9. Runtime builtins (LR09)

<a id="lr09-1"></a>**LR09-1 · Commented-out replace-in-file procedures (key collision) · OPEN**
`pn_replace_file3` / `pn_replace_file4` are still commented out in the registry
table (`lambda/runtime/sys_func_registry.c:1432`, `:1434`, re-resolved 2026-10-23) because their
`("replace", 3)` key collides with the existing `SYSFUNC_REPLACE` row; the
composite `(name, arg_count)` map in `build_ast.cpp` cannot disambiguate them.
Enabling them requires `first_param_type`-based disambiguation (one is
`LMD_TYPE_PATH`) in `get_sys_func_info`, which does not exist.
*Design status (noted 2026-10-23):* the file form `pn replace(path, …)` was proposed on 2026-02-28 and never ruled. GRP32 (2026-10-05) names `input()` → `replace()` → `output()` as the way to change file text, so whether the dedicated form is still wanted needs a user ruling before the registry work. Record: [Lambda_Design_String_Pattern.md §7.4](Lambda_Design_String_Pattern.md#74-file-replacepath---proposed-not-built).

<a id="lr09-3"></a>**LR09-3 · Ordered comparison is deliberately partial · OPEN**
The scalar comparators enumerate numeric/datetime/string cases and return
`BOOL_ERROR` for other types, bool and null included
(`lambda/runtime/lambda-eval.cpp:1650`, `:1811`) — cross-family `<` is an error
while cross-family `==` is `false`, the Python-style split. The former
strict-equality and VMap key-domain residue is resolved in
[OI-1-R1](<Lambda_Issue_Ledger (fixed).md#oi1-r1>); the conversion-failure case
is retained as [LR04-4](<Lambda_Issue_Ledger (fixed).md#lr04-4>).

<a id="lr09-5"></a>**LR09-5 · `NULL`-pointer and unimplemented registry rows · OPEN**
`number` is still marked `// unimplemented`
(`sys_func_registry.c:315`–`316`); the VMap rows are `NULL` by design because
they are lowered inline. A `NULL` that *should* have been a real pointer would
surface only as a JIT import-resolution miss (`mir.c` logs
`failed to resolve native fn`), not as a build error.

<a id="lr09-31"></a>LR09-31 (HTML/XML) is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr09-31>).
The JSX and native LaTeX fixes are [archived under LI-114](<Lib_Input_Issue_Ledger (fixed).md#li-114>).

<a id="lr09-34"></a>**LR09-34 · File-based `find(path, pattern, options?)` is designed but not built; it waits on a proposal that does not exist yet · OPEN (logged 2026-10-23, string doc consolidation)**
GRP27 (USER, 2026-10-04) keeps file-based `find` an `fn` running on `lib/grep`, with the uniform `{value, index}` shape, `file` for a directory or wildcard, and opt-in `line` / `byte_offset` fields. Its determinism is to come from session caching, which a separate proposal is to design together with `input()`, `exists()` and `path#`; that proposal has not been written, so phase G5B of [Lib_Grep.md](lib/Lib_Grep.md) is blocked. Today `find` takes a string or symbol only (`SYSFUNC_FIND`, `SYSFUNC_FIND3` in `lambda/runtime/sys_func_registry.c`), and `io.grep` (a `pn`) is the only file search. Record: [Lambda_Design_String_Pattern.md §7.3](Lambda_Design_String_Pattern.md#73-file-based-findpath---designed-not-built).

## 10. Error handling (LR10)


<a id="lr10-12"></a>**LR10-12 · A proviso answers null for an error operand when its predicate touches `~` (S10.1.5v3, S7.9) · OPEN (found 2026-09-25, waiting on a ruling)**
`x that p` binds `~` to `x` whatever it is. With `let e = error("boom")`, `e that true` is the error, but `e that ~ > 3` is `null`: the comparison propagates the error (S7.9.3), an error is falsy, so the proviso fails. S10.1.5v3 rules a failed proviso absence and says nothing of an error operand. S7.9 asks whether a result can be mistaken for a successful computation, and a null proviso can. Both tiers agree.



## 11. Mark data API (LR11)

<a id="lr11-1"></a>**LR11-1 · Reader traversal is stubbed · OPEN**
`MarkReader::ElementIterator`'s destructor leaks `state_`
(`lambda/core/mark_reader.cpp:50`, `// TODO: Free traversal state`), and
`next()` only linear-scans *direct* children (`:57`, `// TODO: Implement proper
tree traversal for nested elements`). There is no real descendant or CSS-like
matching, so any caller expecting deep selection gets silently wrong results.


<a id="lr11-8"></a>**LR11-8 · `push` / `splice` are not in the Mark editor · OPEN (note)**
They are runtime builtins in `lambda/runtime/collection_runtime.cpp` (registered
as `SYSPROC_PUSH` / `SYSPROC_SPLICE`) and belong to
[§12](#12-procedural-runtime-lr_12), not the editor surface.


---


## 12. Procedural runtime (LR12)

<a id="lr12-54"></a>LR12-54 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-54>).

<a id="lr12-53"></a>LR12-53 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-53>).

<a id="lr12-52"></a>LR12-52 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-52>).

<a id="lr12-51"></a>LR12-51 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-51>).

<a id="lr12-1"></a>**LR12-1 · `fetch_response_to_item` returns a bare String · OPEN**
`// TODO: Implement proper map structure when the complex type system is
working` (`lambda/runtime/lambda-proc.cpp:513`–`514`) — `pn_fetch` hands back
only the response body as a String; status, headers, and metadata are dropped
(`:510`, consumed `:663`). A proper `{status, headers, body}` map is pending
type-system work.

<a id="lr12-4"></a>**LR12-4 · `push` is generic-`Array`-only · OPEN**
`pn_push` rejects `ArrayNum` (`collection_runtime.cpp:213`), so there is no
in-place append for typed numeric arrays; growing a typed array still requires a
rebuild.

<a id="lr12-5"></a>**LR12-5 · `splice` cannot touch views or N-D arrays · OPEN**
The `is_view` / `is_ndim` guard
(`collection_runtime.cpp:243`–`245`, "copy()/ravel() first") is correct but a
usability cap: in-place removal on a strided or shared typed buffer requires an
explicit copy.



<a id="lr12-24"></a>**LR12-24 · TE-15 defect containment — declaration and reassignment boundaries FIXED 2026-09-18; TE-17 I3 and the remaining origination classes FIXED 2026-09-27; residue OPEN**
S7.1.3v2, S7.4.2, S7.4.3, TE-15, TE-18. Four entries were filed separately as
JIT defects — [LR12-15](<Lambda_Issue_Ledger (fixed).md#lr12-15>), [LR12-16](<Lambda_Issue_Ledger (fixed).md#lr12-16>), [LR12-18](<Lambda_Issue_Ledger (fixed).md#lr12-18>)
and [LR12-22](<Lambda_Issue_Ledger (fixed).md#lr12-22>). They are one missing feature, not four bugs, and this
entry supersedes them.

**The ruling.** TE-15 (`vibe/Lambda_Design_Type_Enforcement.md`, decided
2026-08-01), as narrowed by TE-18 (2026-08-06), governs a failed deferred type
check — exactly the E201 all four symptoms raise. Skip is a
**declaration-boundary** mechanism: the error skips to the end of the block
that *declares* the binding whose establishment (case 1) or assignment (case 7)
failed, and that block evaluates to the error. `while`, `if`, plain blocks and
`for` contribute no region of their own. The fn body is the outermost block, so
an uncontained defect **becomes the function's result and crosses a plain `T`
return on the unenumerated system channel** — inference must never widen a
signature. The cross-function ABI is named in the ruling: boxed-returning calls
carry the error in the result Item; **native-returning calls check an error
lane — "one load-and-branch after the call, the Swift-`throws` shape"**, an
emission-time effect bit that is *transitive in the implementation, invisible
in types*.

**What was wrong.** The JIT lost the defect entirely when the return lane was a
native scalar: `emit_function_error_return` fell through to
`emit_function_return`, republishing the error Item's bits through the value
lane — `inf` from an int lane, `nan` from a float one. TE-15 anticipated
exactly this: value-propagation through unboxed lanes was rejected because
"today's accidental out-of-band i64 *is* [an in-band sentinel], and its
consumer-dependent meaning is the measured divergence".

**Correction to this entry's earlier text: T0 does not over-contain.** Measured
2026-09-18 with `temp/lr1224/probe2.ls`: T0 binds the error to the caller's
unannotated `let` (an acceptor per TE-15), answers `r is error` = true and
`type(r)` = `error`, and runs the rest of the caller's block. The earlier claim
that "`print("s=" ++ straight(a, 5))` emits nothing" is real but is a *different*
question — `print` of an error-valued `++` chain renders nothing on **both**
tiers — not a containment failure. Recorded as [LR12-25](<Lambda_Issue_Ledger (fixed).md#lr12-25>), together
with the more serious finding beside it: `string(<contained error>)` re-raises
it as a top-level fault and terminates the script, on both tiers.

**Fixed (2026-09-18) — TE-18 cases 1 and 7.** The mechanism the ruling asks for
already existed for `T^E` bodies: `RETURN_SHAPE_NATIVE_ERROR` (shape 4) returns
`[native, error]`, and the call site merges lane 2 into a boxed value-or-error
join. It was gated on `TypeFunc::can_raise` alone. Three changes:
1. `function_body_may_originate_defect` (`transpile-mir.cpp`) walks the whole
   body — not just its top-level statements, which is all
   `function_body_may_check_boundary` ever scanned, and which is blind for a
   `pn` whose body is a BLOCK rather than a LIST — and reports every
   declaration (case 1) and reassignment (case 7) boundary that emits a check.
2. `lambda_body_return_lane` and `analyze_lambda_mir_variants` select the error
   lane on `can_raise || may_originate_defect`, from **one** shared
   `carries_error_lane` fact so the body and its forward-declared contract
   cannot disagree (RV2). `em_return_shape`'s parameter was renamed off
   `can_raise` for the same reason.
3. The call site reads `call_variant->result.shape == RETURN_SHAPE_NATIVE_ERROR`
   from the callee's descriptor instead of re-deriving the rule from the
   signature (RV10: read the transport, never recreate it).

The scan asks the emitter's own gates — `mir_boundary_is_redundant` and the
newly extracted `mir_assignment_boundary_applies`, which `transpile_assign` now
also calls so the two cannot drift. Asking a looser AST-level question instead
cost real code: `declaration_may_check_boundary` answers "may check" for
`var total: int = 0` (a literal carries its own `is_literal` Type), which gave
every counted loop a lane — and with it the number-frame scratch slot the
shape-4 epilogue spills its native result into.

Pinned by `test/lambda/proc/defect_native_return_lane.{ls,txt}` — both classes
and both native lanes (`int_acc`/`float_acc` for case 7, `read_sum` for case 1),
plus the happy path and a clean call after the defect, identical on both tiers
— and by `test/mir/lambda/tune26_terminal_oob_boundary.mir-check`, whose
`expect_seq` previously required `lambda_type_check` to be followed immediately
by `it2d` — **the sidecar was pinning the NaN republication itself**. It now
forbids `it2d` on that arm outright.

**Cost.** Static: `lambda_corpus_deltablue` module_insns 8773 → 8998 (+225,
+2.6%), `_constraint_choose_method_#` 1701 → 1744 (+43); no other ratchet probe
moved. Runtime: **within noise** — A/B from one release binary with the
predicate behind a temporary switch, median of 7, nine rows between −0.6% and
+0.3% (deltablue +0.1%/+0.2%, nbody −0.1%, richards −0.5%, splay −0.2%). The
hot path gains one compare-and-branch per native call to a defect-capable
callee, which is what TE-15 budgeted for. TE-15 still names the `may_defect`
call-graph fixed point (D7.1.3) as what removes it, and says it "must be built
before, not after, the routing work".

Verified after the fix: baseline 5631/5634 (Lambda runtime 3527/3530), MIR
emission 156/156, ratchet 20/20, forced-GC stress 203/203, Lambda runtime suite
941/941. The three remaining failures are JS (`tune12_array_access`,
`dynamic_call_invoke_entry`, `regex_bt_legacy_octal_assertion`); they are red at
HEAD — no JS source is modified here, and the unpulled upstream commits touch
only Radiant, CSS and the build.

**Still OPEN — the other origination classes.** `emit_return_if_item_error` has
~40 call sites; this fix covers two. Parameter admission, element and field
stores (TE-18 **S1**, which also requires a *report* that this fix does not
emit), and literal construction still reach a native return lane and still
republish raw bits. An assertion placed there during this work fired on 75 of
156 emission fixtures, which is the honest measure of the remainder;
`fn twice(tree: Tree) int => total(tree) + total(tree)` is a minimal example.
The residue now logs `mir-defect-residue` at each such emission, so
`grep mir-defect-residue log.txt` enumerates it over any corpus instead of it
being silent.

Two further blockers for the remainder, both already ruled on:
- **TE-17 I3 lane eligibility.** A defect-capable call's result is
  `T | error` and therefore *not lane-eligible*, so `f(x) + 1` must be computed
  boxed. The emitter does not know this yet: forcing a lane onto
  `tune14_native_return`'s accumulator produced
  `mir-value: unavailable representation transition 1 -> 2` — an Item the
  consumer demanded as an int lane. Until I3 lands, the lane can only be given
  to bodies whose callers can still consume the merged join.
- **TE-18 S1's report.** A failed element store leaves an aliased container
  partially mutated; scope exit cannot undo it, so the ruling requires a
  runtime report using case 7's three tiers. Neither tier emits one.

Repros: `temp/t29/packed_probe.ls`, `temp/t29/oob_int.ls` (`param_oob` still
diverges: T0 true, JIT false — the S1 store class), `temp/t30/h/err_prop.ls`,
`temp/t30/h/tier_divergence_probe.ls`, `temp/lr1224/oob_read.ls` (now agrees).

**Where the rest of the work belongs.** The design tracks it in
`vibe/impl/Lambda_Impl_Type_Enforce.md`, but the file on disk is
`Lambda_Impl_Type_Enforce (done).md`, so the tracking pointer is stale and the
remaining round-2 work reads as finished.

*2026-09-27 — TE-17 I3 and the D7.1.3 fixed point landed; the other origination classes are fixed.*
- **The fixed point.** `mir_solve_may_defect` (`transpile-mir.cpp`) runs once per compile, before any variant is registered. It first records each function's own origination sites, each judged by the emitter's own gate: declaration and reassignment boundaries, element and field stores, CRUD, `open`, `start`, handler statements, deferred object fields, computed-key maps, call admissions and array boundaries, the system rows that can fail, and the return boundary. It then takes the least fixed point over the call edges. An import reads build_ast's conservative fact (`TypeFunc::defect_known`/`may_defect`, `ast_note_function_defect`); anything else fails closed.
- **Lane gating (I3).** A call whose value may be an error it does not declare is a boxed join to every planner: the carrier oracle, the lane witness, the lane proof and boundary redundancy. That covers a defect-capable callee, a call through a function-type contract ([LR03-13](#lr03-13)), and a system function that rejects (S11.4.3) or passes through (S7.9.3) an operand that may be one. So are a member or element of such a value and arithmetic over it. `type()` is exempt, since it observes an error (S7.9.1).
- **Keeping the cost down, within the rulings.** `==`/`!=` of an `int | error` join against an in-band int compares Item words (S5.1.2). Integer arithmetic over joins tests for the first error and runs on the int lanes (S7.9.3), and `int()` of a join is the join itself. A destination whose contract the join's success already satisfies (the callee's own return proved it) tests only the error arm: declarations, reassignments, returns, arguments and the typed-array witness. A record literal built in its contract counts no return boundary in the solve, and a record binding's fields stay on their typed path (its record call has already returned any error).
- **Literal slots.** build_ast lays literal slots out before either tier runs, so it boxes a slot fed by a value that may be a defect (`build_map_shape_entry`, `resolve_array`), using its own conservative fact, which over-approximates the solve. `{v: f(x)}` had stored the error's pointer bits and `[f(x), 2]` a 0.
- **Also fixed on the way.** The JIT returned an error from a function through `let x: any | error = raising()`: the let and assign sites now skip only when the contract excludes error. T0 bound a value-carried error into a declared binding that excludes it (S7.7.2), and a type or function value in an `any` map slot read back as an error.

Fixture `test/lambda/proc/defect_value_flow.ls`, pinned on every tier; the base build fails it (T0 prints pointer bits and `0` for errors, and the JIT crashes). `make test-lambda-baseline` 5974/5974 with the emission budgets re-baselined for four probes (tune4 +14, cube3d +82, deltablue +217, prettier_ast +53 module instructions; reasons in `test/mir/mir_budgets.json`). Runtime: release builds, paired A/B against the base, 15 pairs over 27 typed rows (`run_paired_benchmarks.py`, artifacts `temp/errc/ab*.json`). 20 rows are within ±2% and three are faster (prettier_ast −3.8%). Slower: deltablue +2.4%, fast_diff +4.8%, hashmap +8.4% (between −4.5% and +15.6% across four runs), and queens +12% on a 70 µs run. Before the join lowerings, storage and queens had been +22% and cube3d +8%.

**Correctness follow-up (2026-10-31), S7.7.2–S7.7.6 / D7.1.3.**
Residues 1–4 are fixed: deferred declaration and reassignment failures end their
declaring block (including iteration-local and comma-separated bindings), fresh
parameter admission failures become the call's value, checked assignment/store
failures report the skipped tail and retained/partial state, and inferred record
bindings preserve an error without abandoning the caller's later effects. Inline
activations retain the same local regions and reports. Call-site admission facts
remain separate from the callee-body effect fixed point, preserving recursive
native proofs. Fixtures: `proc/ledger_containment.ls`,
`ledger_parameter_result_site.ls`, and the native runtime diagnostic test.

**Residue (open):**
5. build_ast's fact over-approximates the solve. It can box literal slots and
   joins needlessly. An unannotated defect-capable record call currently uses
   the boxed ABI: the success-only scalar-record destination cannot represent
   its error arm. Improving the proof or adding that carrier remains tuning.
6. Join arithmetic into a declared accumulator still boxes the native result,
   tests/unboxes/adds it and re-tests at assignment. Keeping native and error
   lanes through pure arithmetic remains an independent optimization.

The complete S7.7 static diagnostic tiers and the unparsed `for x: T in e`
surface are not claimed complete by this bounded runtime-correctness pass.
Implementation, compatibility changes, emission review and qualification:
[containment follow-up](<impl/Lambda_Impl_Ledger_Containment_Followup (done).md>).

<a id="lr12-7"></a>**LR12-7 · The procedural surface is thin and ad hoc · OPEN**
IO procedures are a hand-curated set in one file with bespoke validation per
procedure; there is no general effect/capability system, so adding a
network-write or process-spawn procedure means another bespoke `pn_*` plus a
registry row.

---


<a id="lr12-27"></a>LR12-27 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr12-27>).


## 13. Schema validator (LR13)


<a id="lr13-2"></a>**LR13-2 · Inconsistent `max_depth` defaults · OPEN**
`SchemaValidator::create()` sets 1024 (`doc_validator.cpp:139`),
`default_options()` sets 100 (`:779`), and the CLI sets 100
(`ast_validate.cpp:444`, `:464`, `:626`) — three ceilings for one bound.

<a id="lr13-3"></a>LR13-3 is [fixed and archived](<Lambda_Issue_Ledger (fixed).md#lr13-3>).

<a id="lr13-4"></a>LR13-4 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr13-4>).


<a id="lr13-5"></a>**LR13-5 · Unenforced options · OPEN**
`strict_mode`, `allow_unknown_fields` / `--allow-unknown`, and
`allow_empty_elements` are parsed and printed
(`ast_validate.cpp:198`, `:201`, `:442`–`457`, `:593`) but largely not acted on;
the fixed-length array check is commented out; warning merging exists
(`doc_validator.cpp:474`) but no code path ever emits a warning.

<a id="lr13-6"></a>**LR13-6 · Placeholder helpers · OPEN**
`extract_type_from_ast_node` is "Phase 1, basic type extraction"
(`doc_validator.cpp:266`–`271`); `is_item_compatible_with_type` is a bare
`item.type_id() == type->type_id` (`:431`–`436`); `format_type_name` returns the
literal `"unknown"` (`error_reporting.cpp:341`–`344`).

<a id="lr13-8"></a>LR13-8 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr13-8>).


<a id="lr13-7"></a>LR13-7 is [resolved and archived](<Lambda_Issue_Ledger (fixed).md#lr13-7>).


<a id="lr13-9"></a>**LR13-9 · Validator baseline coverage · PARTIAL (found 2026-09-03)**

**2026-12-23 (D9.1.1v4, D9.4.6).** The ordinary Lambda baseline now
includes the three validator baseline suites. A focused run passed 103
cases with six skipped. The legacy target has 87 disabled cases.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).
Filed as LR12-1, an ID the `fetch_response_to_item` record already held; renumbered 2026-09-25 into the validator family.

**2026-11-12 closure recheck (D9.1.1v4, D9.4.6):** current validator hosts are statically linked. The generator omitted Lambda's Radiant adapter from their dependency closure; that archive is now included, with a generator regression. Registered validator checks complete (102 passed, six skipped), and additional native features/input checks pass 61/61 and 14/14. The legacy target also retains 87 disabled cases, and the validator was still outside the ordinary baseline at that milestone. [Qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

The hosted `lambda-runtime-full` DSO resolves `ItemNull` and `g_lambda_home`
from its executable host. Every test target that links that DSO now compiles
retained references to both globals, so static-archive extraction supplies them.
All ten current validator executables load and enumerate their GTests. The
post-startup SIGSEGV was a second link-closure defect: the direct AST reducer
calls `parse_type_pattern_text_span`, but `lambda-runtime-full` omitted
`runtime/parse_type_pattern.cpp`; macOS dynamic lookup therefore supplied a
null reduction target. Including that translation unit restores the call, and
the enabled `test_validator_gtest` cases complete without a crash.

**2026-10-15 recheck (PDF P2):** `make build-test` succeeds, but
`test_validator_gtest.exe` and `test_validator_input_gtest.exe` now abort at
startup with `dyld: symbol not found in flat namespace '_LIT_BOOL'`.
The validation DSO imports `LIT_BOOL` and other private compiler globals;
the host contains them as local symbols after the **D9.4.6** export allowlist
is applied. Both the import in `build_ast.cpp` and that export policy are
present in HEAD `5fd9e797e`, before the P2 changes. P2's schema helper imports
also require a valid internal link boundary. This run obtains no verdicts
from either standalone suite. The earlier statement that all validator
executables load is historical; the current DSO/host closure remains open.
The ordinary statically linked Lambda host exercises schema validation in
the P2 native and interpreter/MIR regression tests.

The selected-root lookup is also repaired. The loader still expected a retired
`AST_NODE_ASSIGN`, while the direct parser canonically emits an
`AST_NODE_VARIABLE_DECLARATOR` marked `is_type_definition`; it now registers
that form (and named patterns) after shared `TypeType` unwrapping. The shipped
`validate` invocation reaches genuine validation rather than `REFERENCE_ERROR`.
It currently reports its independent `element`-versus-`map` mismatch. Root
selection was tracked separately as [LR13-3](#lr13-3).

**Original coverage gap:** the validator gate ran only from `test-lambda-full`.

Not attributed. The `elmt code clean up` commit (2cdcc1ea1) touches none of the files involved — not `build_lambda_config.json`, not `lambda-data.cpp`, not `runner.cpp`, not any validator or test source. The two remaining candidates are the object-redesign commit (da7a97b13), which reshaped `lambda.h`/`lambda-data.cpp` heavily, and the merged upstream `DOM: seven linkage lies and a dead local` (dbe7b7dba). Confirming which needs a from-scratch build of an older tree; a worktree attempt stalled on re-fetching vendored `re2`.

**Consequence for the specs:** the D3.1.1 content-arity claim can only be read from the code, not run. `validate_against_element_type` does enforce `content_length`, and an element-kinded nominal type reaches that arm by tag, so the old "not implemented" note is wrong — but "conformant" cannot be asserted until this is fixed. Both conformance rows now say exactly that.






## 13.1 Ledger hygiene observations (not issues)

These records are retained for provenance but are excluded from the counts
above. The absence of source markers is not evidence that a structural defect
is absent; active rows must be found by behavior and ownership analysis.

<a id="lr03-7"></a>**LR03-7 · Latent, not annotated · OBSERVATION**
The core value-model files carry no `TODO`/`FIXME`/`HACK`/`XXX` markers; the
issues above are structural and will not surface in a tag grep.

<a id="lr04-8"></a>**LR04-8 · No literal `TODO`/`FIXME` markers · OBSERVATION**
The number and datetime concerns are expressed only as "for now" /
"far more than needed" comments.

<a id="lr05-8"></a>**LR05-8 · No `TODO`/`FIXME` markers · OBSERVATION**
The string and vector concerns have no source-level marker.

<a id="lr09-7"></a>**LR09-7 · No tags in source · OBSERVATION**
The registry caveats carry no `TODO`/`FIXME`/`HACK`; they are discoverable only
by reading the commented-out block, the "transpiler special case" notes, and
the `NULL` pointers.

<a id="lr10-6"></a>**LR10-6 · No source-level markers · OBSERVATION**
The error-handling concerns have no source-level marker.

---


## 14. Sibling vibe ledgers (TS, Issues8)

> Issues raised in the sibling `vibe/Lambda_Issue*.md` docs rather than in an
> `LR*` Known-Issues section. **IDs are kept as their owning doc assigns them**
> (rule 17: no new ID series); those docs stay the detail record and this section
> is the index. Verified 2026-08-25 unless noted.

<a id="ts-3"></a>**TS-3 · `int[]`/`float[]` on a *local* is a 3–5x regression · OPEN (needs re-measurement)**
`impl/Lambda_Issue_Type_Support (retired).md`. The cited cause has moved — the
`var_tid = LMD_TYPE_ANY` assignment and its *"treat as ANY"* comment are gone
from `transpile-mir.cpp` — but the regression itself was not re-measured, which
needs a release build and the typed benchmark column.

<a id="ts-6"></a>**TS-6 · Binding a map literal to a local kills region allocation · OPEN**
`impl/Lambda_Issue_Type_Support (retired).md`. Structurally unchanged, only relocated:
`mir_region_producer_candidate` is now `transpile-mir.cpp:888` and delegates to
`mir_region_producer_node`, whose switch handles only CONTENT/LIST/BLOCK,
IF_EXPR, RETURN_STAM and MAP — with no `AST_NODE_VAR`/`AST_NODE_LET` case, a
`var`/`let` in the body still falls to `default:` and disqualifies the function.


<a id="i8-genafterlet"></a>**Issues8 · A comprehension generator may not follow a `let` clause · OPEN (design question, not a defect)**
*Update 2026-10-20:* the clause tail is now ruled and enforced — S14.1.2v2
puts `let`/`where` before `group by` and `order by`/`limit`/`offset` after
it, each at most once (E239). That is the phase-ordered tail both options
below keep; only the generator/`let` prefix question remains open
([Expr_For_Clauses §4.4](Lambda_Expr_For_Clauses.md#44-the-clause-pipeline)).

Clause order is fixed: **all generators, then all `let`s**. Measured
2026-08-25:

| Form | |
|---|---|
| `for (v in vs, let k = v)` | accepted |
| `for (v in vs, w in vs, let k = v)` | accepted |
| `for (v in vs, let k = v, let j = k)` | accepted — lets chain, each sees the previous |
| `for (v in vs, let k = v, w in vs)` | `error[E100]: expected let clause` |
| `for (let k = 1, v in vs)` | `error[E100]: expected a for binding name` |

**This is documented and deliberate**, contrary to this entry's first draft,
which called it unruled after checking only S14.1 (group-by and joins).
`doc/Lambda_Expr_Stam.md:726` gives the grammar —
`for (<bindings> [, let <name> = <expr>, ...] [where <cond>] [order by <spec>]
[limit <n>] [offset <n>]) <body>` — and states the model: *"Clauses are
processed in logical order: bindings → let → where → order by → offset → limit
→ body."* The parser enforces exactly that pipeline.

**What remains open.** The fixed order cannot express one shape: compute a key
from the current item, then iterate what that key yields —
`[for (v in vs, let k = f(v), e in entries(v, k)) e]`. The workaround is a helper
(`entries_for(v)`) that exists only to satisfy clause order. Two answers are
coherent; the choice is a design call, not a bug fix.

---

**Option A — Keep it.** The fixed phases are the feature. `bindings → let →
where → order by → offset → limit` is a pipeline, and each stage having a single
well-defined input is what makes `where`, `order by` and `limit` compose
predictably: `where` filters *after* every binding exists, `order by` sorts a
settled row set, `limit` counts settled rows. Interleaving generators with `let`s
makes "what does `where` see?" depend on clause position rather than clause kind,
and the logical order stops being statable in one line. The cost is a helper
function in the one dependent-iteration case — real, but small and local.

*If chosen:* promote the reference-doc prose to an `S#` ruling so the order is
normative rather than descriptive, and extend the diagnostic from
`expected let clause` to name the rule and the repair — the shape the element
and map-key diagnostics now use (see [i8-semidiag](<Lambda_Issue_Ledger (fixed).md#i8-semidiag>),
[i8-dqdiag](<Lambda_Issue_Ledger (fixed).md#i8-dqdiag>)).

**Option B — Relax it.** Allow a generator to follow a `let`. The dependency
direction is already strictly left-to-right *within* the pipeline — `let j = k`
proves a clause may read an earlier one — so a generator reading an earlier `let`
introduces no new kind of dependency, only a new position for an existing one.
On that reading the restriction is a grammar artefact rather than a semantic
boundary, and the helper function it forces is pure ceremony. The logical order
would be restated per-clause ("each clause sees every clause to its left")
instead of per-phase, which is arguably simpler, not more complex.

*If chosen:* the `where`/`order by`/`limit` tail must stay phase-ordered — only
the `bindings`/`let` prefix interleaves — or the composability argument in
Option A genuinely breaks. Rule that boundary explicitly; do not let it be
inferred from the parser.

---

**Either way**, two things are owed: there is currently **no `S#` ruling** for
clause ordering (only `doc/Lambda_Expr_Stam.md` prose), and the diagnostic
reports *what* but not *why*. Option A makes both a small documentation and
message change; Option B makes them a grammar change plus the same ruling.

**Half already fixed:** the diagnostic used to point at the *first* generator
(`Unexpected syntax` at `value in values`); it now names the expected clause kind
and points at the generator that actually conflicts.

## 15. Design gaps inherited from the retired Outstanding rollup (OI)

> `vibe/Lambda_Issues_Outstanding.md` was **retired on 2026-08-25** and archived
> as `vibe/impl/Lambda_Issues_Outstanding (retired).md`. Its §3 (Lambda core,
> `LR01–13`) was verified fully subsumed by §1–§13 above — every MAJOR item it
> bolded resolves to a ledger entry, and the ledger carries more per section than
> the rollup listed. Its §2 (JO1–JO13) and §4 (JS01–16) were pointer indexes
> into docs that still own them: `vibe/Lambda_Design_Stack_Frame_JS.md` (18 JO
> references) and the JS known-issue sections, now in
> `vibe/jube/JS_Issue_Ledger.md`. What had **no other home** were the OI design gaps and the cross-cutting
> themes, indexed below; the archived file remains the full argument for each.
>
> **IDs keep their `OI-n` spelling** (rule 17). These are design gaps needing an
> ADR before code, not point defects — none was re-verified in the 2026-08-25
> pass unless noted.

- **OI-2 · JS object model: internal metadata + GC lifetime.** (a) The
  marker→shape-flag migration is half-done — class identity, accessors,
  iterators and Promise branding still ride `__class_name__`/`__ctor__`/`__arr__`
  string keys beside the typed `JsClass`/`ShapeEntry` scheme; (b) pools are never
  GC-reclaimed (JsFunction wrappers, generator pool with index collision on
  churn, promise pool with reactions capped at 8), and WeakMap/WeakSet/WeakRef
  have no weak semantics. Rider: map-field tombstones and sparse-array holes are
  two conventions over one concept — unify when the representation work happens.
- **OI-3 · ESM correctness.** Named-import live bindings are snapshot-only;
  circular ESM sees placeholder `undefined` instead of a TDZ ReferenceError; TLA
  is first-await-only; `js_await_sync` busy-drains. The Lambda side has the same
  gap from the other direction — cross-language import skips `pub` vars
  ([LR01-11](#lr01-11)). One cross-language design.
- **OI-6 · Codegen quality cluster (JS).** Destination-passing lowering
  (66–88% of emitted MIR is MOVs); shape-based polymorphic inline caching;
  de-pointered relocatable MIR (~59 baked realm pointers) blocking artifact
  caching. The **PIC design record** is the substantive part and survives in the
  archive: the single-tier/no-patching/no-deopt constraints force a *data-driven*
  side-table cache (`{TypeMap* shape, void* target, uint32_t guard_version}` × 2
  ways, module-owned so it is realm-scoped by construction — the flaw in the
  reverted process-global prototype cache). Open decision: invalidation
  granularity, per-realm version (cheap, thrashes under test262 prototype
  mutation) vs per-shape counters (+8 B per TypeMap; recommended). Companion:
  re-key duplicate-class-name deopt by constructor/`TypeMap` identity rather than
  class-name strings.
- **OI-7 · Node compatibility gaps · RE-SCOPED 2026-09-14.** `vm` is
  intentionally absent: `require('vm')` / `require('node:vm')` return
  `MODULE_NOT_FOUND`, after the non-isolating implementation was retired. It is
  therefore not an outstanding sandboxing defect. The remaining compatibility
  work is that callback-style `fs` operations can run synchronously and invoke
  callbacks inline; stream internals remain partial (K27 shared stream core is
  the settled fix); and crypto lacks asymmetric primitives and complete
  Node-style error behavior. See JS14 in `vibe/jube/JS_Issue_Ledger.md`.
- **OI-8 · DOM fidelity.** No on-read layout flush, so mutate-then-read
  `offsetWidth` sees stale pixels; framework-blocking API gaps fail as silent
  `undefined`; O(n) listener/wrapper storage degrades quadratically; no text
  segmentation or Bidi.
- **OI-9 · Unboxed scalar storage in maps and arrays · DEFERRED by decision.**
  Shaped slots and array elements as a guaranteed, inline-addressable raw
  representation. Two rulings were **decided 2026-07-16 and must not be
  relitigated casually**: (1) **no in-band tombstones in unboxed scalar storage,
  for any type** — absence is always out-of-band, delete/uninitialized forces a
  transition back to boxed, holey arrays stay boxed; (2) **adopt the ArrayNum
  raw-storage discipline** (element-width-aware compaction, data buffers never
  scanned as Items) rather than inventing new rules. Open: transition policy on a
  non-conforming write, write-path blast radius, GC/shape coherence during
  transition, and whether scope is fields-only or fields + elements-kind.

### 15.1 Cross-cutting hygiene themes

One policy each, not per-site fixes.

- **Silent fixed caps with inconsistent failure modes** — closure captures 16, generator states 63, promise reactions 8, TypeMap hash 32, union types 32, module vars 2048/1024, regex groups 256, and more. One grow-or-error doctrine retires the class. Ledger instances: [LR01-5](<Lambda_Issue_Ledger (fixed).md#lr01-5>), [LR13-5](#lr13-5); [LR11-4](<Lambda_Issue_Ledger (fixed).md#lr11-4>), the Mark data API's four, was closed on 2026-09-26 with every one of its caps failing visibly.
- **Layout-coupled raw offsets** — resolved for module binding by removing the
  unreachable `init_module_import` walk ([LR01-8](<Lambda_Issue_Ledger (fixed).md#lr01-8>)); GC
  trace/compaction is resolved by [LR08-5](<Lambda_Issue_Ledger (fixed).md#lr08-5>).
- **Masked memory-safety bugs** — none remain. The event-loop SIGSEGV band-aid was removed on 2026-07-31 (ER-S6 in `impl/Lambda_Impl_Type_Enforce (done).md`): a memory fault in a timer callback now terminates the process, as S7.11.4 requires, and a callback re-enters only its owning context (`timer_runtime_enter`, an owner check since 2026-07-29), which closes JO12's re-entry audit. Verified 2026-09-26: `test/js/timer_callback_gc_stress.js` and its document twin `dom_timer_callback_gc_stress.js` drive allocating callbacks, nested scheduling, clears and promise jobs through the drain, and run in the forced-GC lane (`make test-gc-rooting-core`) with freed memory poisoned. The `sys://` map-walk segfault workaround was replaced by the shape-aware traversal in [LR01-R3](<Lambda_Issue_Ledger (fixed).md#lr01-r3>).
- **`SysFuncInfo` registry expressiveness** — data-driven argument/return
  conventions would delete inline special-casing ([LR09-1](#lr09-1),
  [LR09-2](<Lambda_Issue_Ledger (fixed).md#lr09-2>)).

### 15.2 Settled designs awaiting implementation

No new decisions needed; each has an owning design doc.

| Work | Design doc | Unblocks |
|---|---|---|
| Unified AST Phases 0–5 | `Lambda_Design_Unified_AST.md` (U1–U26) | shared emitter/inference and guest ports; Lambda MIR Direct OI-5 is resolved |
| K27 shared stream core | `Lambda_Design_Concurrency.md` §11 | OI-7 streams, fs/event-loop integration |
| De-pointered MIR P1–P5 | `Lambda_Design_MIR_Cache.md` (MC1–MC8) | OI-6 artifact caching |
| JS threading P1–P3 | `Lambda_Js_Thread.md` (JT1–JT7) | worker isolation/watchdog; feeds `vm` realm isolation |
| Concurrency Stage A/B | concurrency v3 (K11–K18) | real suspension; actor/mailbox K20 |
| Stack-frame Python port | `Lambda_Design_Stack_Frame_Python.md` (PS1–PS10) | PO1–PO6 |

### 15.3 Radiant SVG support residue

<a id="rad14-svg-support"></a>**RAD14 SVG support · PARTIAL · 2026-10-03.**
The [SVG support matrix](../doc/HTML_CSS_SVG_Support.md#15-svg) is mapped to
reproducers and implementation phases in the
[SVG implementation plan](impl/Lambda_Impl_SVG_Support.md#3-coverage-map).
The P7 stroke/marker oracle review and P10 F1–F4 coordinate/resource audit pass,
including resource font units, mutation recovery and output survival after
scratch/program teardown. macOS SVG/PDF exports and the complete Radiant gate
pass. P12's clock dependency/default/fragment/detach audits and initial-time export
contract are implemented. The plan's §7.16 closes access-key/wallclock timing,
local/external/nested use event state, qualified broadcasts, clone timing events
and animation DOM queries/TimeEvents. N1 is implemented; the broad SMIL row stays
partial for motion/discard, general SVG DOM expansion and unavailable renderer
features. Linux/Windows P13 runtime smoke remains open. Broader SVG2 vector effects
(`non-scaling-size`, `non-rotation`, `fixed-position`, combinations and explicit
viewport/screen selectors), filter component transfer/convolution and the larger
SVG document/cache architecture remain explicit limits rather than full support
claims. These are SVG behavior gaps; no Lambda ruling changed. Retained resources
follow **D5.2.2–D5.2.5/D5.5.1** (pin, gen-check, copy-as-value).
The plan separates implemented cases, historical checkpoints and open gates.

2026-10-29: numeric Lambda attributes now reach the DOM text boundary and SVG
presentation fallback through the shared number formatter and document-owned
attribute store (**D5.5.1/D5.5.2**). Numeric opacity/stroke/focus and exact
string parity pass the focused native replay on all three tiers with forced
poisoning GC. Required Radiant qualification and the exact old-host CSS failure
comparison are recorded separately; no clean aggregate claim is made.
[Repair record](impl/Lambda_Impl_Eden_Engine_Repairs.md#numeric-dom-and-svg-presentation-attributes).

---


### 15.4 Reactive presentation gaps

<a id="ui-2"></a>**UI-2 · Uncontrolled native select loses its selection after a parent presentation update · OPEN (found 2026-10-10)**

On `047a15f6f` with the working UI packages, `test/ui/bold/controls.json`
records **20/21** assertions passing on `interp`, `auto` and `jit`. Choose
Twenty with Down then Enter: the package emits integer `20`, the parent
updates its request display, and the native control returns to authored
default `10`. Replacing the package and logical tags with dtna in
`temp/ui_bold/_dtna_controls.ls` reproduces the same failure independently of
bold's presentation. The failing assertion remains in the committed fixture.

`rebuild_lambda_doc_incremental` replaces DOM wrappers and migrates ViewState
through `view_state_preserve_subtree_identity`. The migration does not copy the
option's native selectedness/dirty bits; the fresh option wrappers retain
authored `selected` defaults. `dom_option_is_selected` and native form-data
queries then read those defaults instead of the chosen value. Preserve native
control state in the general presentation lifecycle, respecting changed authored
defaults; do not add a second selection owner inside a theme (**D10.2.1;
S12.1.3**).

<a id="ui-3"></a>**UI-3 · Native overflow clips retain earlier flex dimensions · OPEN (found 2026-10-10)**

`./lambda.exe render test/ui/bold_gallery.ls -vw 1100 -vh 1900 -o
temp/ui_bold/gallery_render.png` reproduces a clipped progress track in the
right-hand card. The layout tree gives the track a 24px border-box height;
the raster trace pushes a rounded inner clip only 8px high. Card clips also
retain a smaller height than the final flex box. `layout_block_overflow_clip`
reads `ScrollProp::clip`, populated during block layout, while later flex
sizing changes the box dimensions. The resize/clip publication paths need a
focused engine regression and a shared lifecycle fix. The native viewer also
shows a mispositioned block-button label after its initial relayout; that
observation still needs isolation from the clipping defect. No compensating
padding, fixed heights or theme-specific layout branches are added. The
package exercises ordinary CSS through the existing engine (**D9.3.4;
S12.1.3**).

# Appendix B — Cross-cutting clusters

Several ledger entries are one defect wearing different masks. Fix them
together, not individually.

| Cluster | Entries | Root |
|---|---|---|
| **TCO safety proof residue** | LR07-13 | The former root-classification faces LR07-7/LR08-3 are resolved and archived. The surviving TCO face is the unused `is_tco_function_safe` proof, now tracked independently under LR07-13. |
| **Representation ↔ semantics coupling** | LR07-14 | Remaining container and result-domain cases. Lambda expression lowering carries `MirValue`; see resolved [LR07-1](<Lambda_Issue_Ledger (fixed).md#lr07-1>). |
| **Silent-truncation caps** | LR01-6, LR03-2, LR05-6, LR07-11, LR08-10, LR13-4 | Every one of these fails by quietly dropping data rather than erroring. The truncate-vs-error inconsistency was stated most plainly by LR11-4, closed on 2026-09-26 with LR08-6 (archived). |
| **Surface syntax (S16) residue** | i8-genafterlet, SO36, O3, §7.17, LR02-27 | S16.1–S16.6.7 are conformant on the harness (140/140 C, 135/135 Tree-sitter); S16.6.8/S16.6.9 (procedural blocks are not expressions; branch homogeneity) were ratified AND implemented 2026-08-24 in build_ast (E312); harness now 152/152 C, 135/135 Tree-sitter. SO36 (pn calls in expressions) is deliberately open. What remains is not the line-delimiter design but the type sublanguage and the paired `for`: forms that parse and then behave wrongly or inconsistently by position. See [Design_Syntax §6–§7](Lambda_Design_Syntax.md). The historical LR02-24–LR02-27 (2026-09-25) reports describe four type-sublanguage splits between the front ends: a range after `is`, a chained count, a line-start `?`, and signature parameters without `: T`. That historical harness snapshot was C 343/343 and reference 330/330 at `293b7a175`. LR02-24 and LR02-26 are archived; LR02-25 closed 2026-10-29 with mirrored tight-count cases (C 442/442, reference 428/428). LR02-27 remains open. |

---

# Appendix C — Maintaining this ledger

1. **This file is the working list; `LR*` sections stay as design record.**
   When an `LR*` "Known Issues" section changes, mirror the change here with
   the same `LRnn-k` ID. IDs are stable — a resolved issue keeps its number and
   moves to the fixed archive with an `-R` suffix rather than being renumbered.
2. **Re-verify before acting.** Every `file:line` in this document was resolved
   against the dated verification passes above and will drift. Grep the quoted identifier,
   not the line number.
3. **Cite rulings by formal-spec ID** (CLAUDE.md rule 17): `S#` from
   `doc/Lambda_Formal_Semantics.md`, `D#` from `doc/Lambda_Formal_Design.md`;
   vibe ledger IDs (OI-#, TE-#, RG-#, RC-#, TIG#) only where no formal ruling
   covers the point.
4. **Do not close an issue from a doc edit alone.** A resolution needs a
   verified source anchor, as every fixed-archive entry has.

## Member access on a `file` binding — 2026-11-11

**Status:** OPEN — semantics and cause unconfirmed. **Observed:** macOS debug
`lambda.exe`, interpreter and JIT. **TeX-port blocker:** no; the script uses a
different local name.

A script containing `let file = {x: 1}; file.x` prints `file.x`, while
`let keyword = {x: 1}; keyword.x` prints `1`; evaluating `file` itself prints
the map. In the TeX prototype this caused a later map spread to fail when it
used `file.state`. Reproduce with these two expressions through `lambda.exe`
under each `LAMBDA_EXEC_BACKEND`. Determine whether `file.x` is intentionally
a different syntactic form and whether accepting the binding requires a
diagnostic or a member-access resolution change.

**Reproduced 2026-11-25:** In both tiers,
`let file = {issue: null}; [file, file.issue]` returns the map and `error`.
Renaming the binding makes member access return `null`. Evidence:
`temp/latex-parity/file-binding-repro.ls`. The cause remains unconfirmed;
normal member access is ruled by **S8.2.3** and **S12.3.3v2**.

## Workspace-sync observation of member access on a `file` binding — 2026-11-11

**Status:** OPEN — semantics and cause unconfirmed. This is independent evidence
for the `file`-binding finding, not a separate confirmed runtime defect.

Workspace-sync evidence: `temp/sync-workspace/_lex_probe.ls`
compares `{id:42}` bound to `file` with records bound to `json` and
`member_record`. The archived debug AUTO output in
`temp/sync-workspace/lex.log` is
`[file.id, 43, 44, {entry:file.id}, {entry:43}, {entry:44}]`.
This observation predates the workspace task's native rebuild; it is not a
recheck of the final qualified executable. No common parser/resolver cause or
intended syntax has been established, and this evidence does not close the issue.


## JIT rejects dynamic stream map in TeX package loader — 2026-11-11

**Status:** OPEN — cause unconfirmed. **Observed:** macOS debug `lambda.exe`,
interpreter succeeds but JIT compilation reports E501, `unsupported
representation conversion in mvp_*_start_package: any (0) from 1 to 8`.
**TeX-port blocker:** no; the loader explicitly validates its dynamic stream
value with `is map` before calling `stream.configure`. LR07-58 reports a
similar conversion diagnostic, but a common cause is not established.

To reproduce the failing case, copy `lmd/package/doc/latex/tex_engine/` to
a temporary directory, and in `expansion.ls` replace the guarded
`let configured = if (source_input is map) stream.configure(source_input,`
call and its `else null` with the unguarded
`let configured = stream.configure(source_input, ...)^;`, keeping its two
remaining arguments unchanged. Import that copied expansion module and run
`expansion.expand(stream.from_reader(reader.reader("x")), 100)^` with
`LAMBDA_EXEC_BACKEND=jit`; compilation rejects the module before execution.
The same module and input execute under `LAMBDA_EXEC_BACKEND=interp`. The
guard validates the runtime boundary and remains in the shipped prototype;
the unguarded case must remain visible until the compiler defect or the
reason for rejecting it is established.


## Computed element names needed by the script LaTeX digester — 2026-11-11

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#computed-element-names>).

## Decimal `trunc` narrowed through binary floating point — 2026-11-11

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#decimal-trunc-precision>).

## Map spread loses lookup for an embedded-NUL key — 2026-11-11

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#vmap-embedded-nul>).

## CLI result output truncates at embedded NUL — 2026-11-11

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#cli-result-embedded-nul>).
**Status:** FIXED 2026-11-24 under S2.5.9v2. The top-level and procedural
print paths write the stored byte count. `test/test_nul_text.py` checks
the full stdout byte sequence on the interpreter and JIT.

Run a script containing `"before"; "a" ++ chr(0) ++ "b"; "after"` in either
interpreter or JIT. The process exits successfully but stdout contains only
`"beforea`, with the remaining result missing. A separate numeric inspection
confirms the string has length 3, character codes 0 and 98 at its last two
positions, and compares equal to itself. The CLI result path in
`lambda/main.cpp` prints the length-bearing result buffer using `printf("%s", ...)`,
which truncates at a NUL; whether the item formatter should escape that NUL in
the textual representation also needs verification. Evidence:
`../lambda-input/temp/expl3-script/nul-print-interp.out`, `nul-print-jit.out`,
and `nul-print-check.out`. This is independent of the TeX engine.



## DOM text APIs truncate at embedded NUL — 2026-11-24

**Status:** FIXED 2026-11-24 for Text nodes. Creation, CharacterData
getters and setters, text content, and the observer's old text retain the
stored length. A Radiant HTML page script using `"BEFORE\u0000AFTER"`
reports a JavaScript string length of 12. DOM `textContent` reads back only
`BEFORE` after `document.createTextNode`, assignment to an element's
`textContent`, or assignment to a text node's `data`. The resulting text
runs also contain only `BEFORE`.

`lambda/dom/dom_core.cpp` measures new text nodes with `strlen`.
`lambda/dom/dom.cpp` passes C strings through text content replacement and
measures CharacterData replacements with `strlen`. The DOM boundary needs to
preserve the full string under S2.5.9v2 and D9.5.6v2. This blocks faithful DOM
text transfer for strings containing NUL. Layout has a separate length loss
in [RI-228](Radiant_Issue_Ledger.md#ri-228).

Evidence: `./lambda.exe layout temp/radiant-nul-1n3w59gr/probe.html` on
checkout `0a8291edba`. The layout tree in `temp/radiant-nul-1n3w59gr/view.json`
records `lengths 12/6/6/6`.

## DOM comments and attributes truncate at embedded NUL — 2026-11-24

**Status:** FIXED 2026-11-24 under S2.5.9v2 and D9.5.6v2.
`document.createComment("a\u0000b").data.length` and the length of
`getAttribute("data-nul")` after setting that string both returned 1.
Comment creation narrowed to a C string before MarkBuilder, and the
attribute bridge did the same before native storage. The adapters now
pass byte spans through creation, reads, writes, cloning, and mutation
records. Node properties still report lengths in UTF-16 code units where
required. Reflected form properties and option selection also keep the
full value through the native and JavaScript adapters. DOM HTML serialization
and the JavaScript `XMLSerializer`
DOMString also preserve the bytes. Lambda's XML formatter applies the
S2.5.9v2 format error ruling.

`test/test_nul_text.py` verifies the Lambda and JavaScript boundaries.
Control evidence is in `temp/nul-support/dom-boundaries.json`. See the
[native attribute storage fix](<Lib_Input_Issue_Ledger (fixed).md#li-110>) and
[generated content fix](<Radiant_Issue_Ledger (fixed).md#ri-229>).

## Error messages truncate at embedded NUL — 2026-11-24

**Status:** FIXED under S2.5.9v2 and S7.4.4. An error constructed with
`error("before\u0000after")` read back only `"before"` via `.message`.
The owned error record and its runtime copy now carry the message length.
The plain diagnostic formatter displays the zero byte as `\0` and the
JSON diagnostic formatter emits `\u0000`. The embedded NUL golden
checks direct and chained messages on both execution tiers.


## Cloud-sync isolated-host baseline qualification — 2026-11-12

**Status:** OPEN qualification residue; this report establishes no new shared
root cause. The cloud phase changes only Lambda Script, tests, deployment plumbing
and docs. Its isolated worktree starts at `dc186e3d52`; native execution uses the
unchanged copied main-checkout host. D6.3.3 / D11.1.2 remain applicable.

The broad script golden gate is **2,279/2,284**, with five failures:
`binary_js_bridge`, `image_io_formats`, `input_markdown_emoji`,
`vmap_embedded_nul` and `latex_test_tex_script_expl3`. Rechecking those same five
from the main checkout with the identical executable passes the first three;
the VMap embedded-NUL and TeX package-echo mismatches reproduce there. The first
three therefore depend on the isolated checkout's resources/runtime environment;
the exact resource differences remain unconfirmed. No affected engine, input
source, golden or test harness was modified to mask these results. The VMap and
TeX findings have their earlier reports; this is evidence for the existing host,
not a requalification of their later source fixes.

The selected sync scope separately passes **51/51** fixtures on interpreter,
AUTO and JIT, plus **9/9** focused every-allocation GC/poison cases per tier.
The additional combined cloud/peer process-exit stall was reported separately as
input **LI-016**. Its 2026-11-12 owner fix removes quadratic context-list unlinking;
the rebuilt host passes the full 17-case gate on interpreter, AUTO and JIT with
that case mandatory and the original deadline unchanged. Original failed receipts
remain available. Existing LI-015 still limits concurrent administrative writes.

Fresh native follow-up (2026-11-12): `make test-lambda-baseline` completes all forty
suites at **7,493/7,494**. Only the existing TeX/expl3 package golden mismatch
remains; the VMap case passes with the rebuilt host. This does not attribute the
earlier VMap source fix to the context-list change. Current identities and
qualification are in the [completed cloud implementation record](<impl/Lambda_Impl_Sync_Cloud (done).md>).

Evidence in the Lambda checkout:
`temp/sync-cloud/worktree/temp/sync-cloud/script-baseline.log`,
`baseline-failure-excerpts.log`, `main-recheck.log`, `sync-normal-*.log` and
`focused-stress-*.log`. Native host SHA and script input identities are preserved
in the cloud implementation record. Main-checkout merge state was left untouched.

<a id="lr02-38"></a>

## Failed AST-dump cleanup after a rejected view initializer

[Fixed and archived](<Lambda_Issue_Ledger (fixed).md#lr02-38>).


## Online canvas WebGL1 context profile — 2026-11-13

<a id="dom-canvas-webgl1"></a>

**Status:** OPEN feature gap; no new graphics profile implemented in the online
bug-fix milestone. **Online task blocker:** no for the repaired Stripe text,
image and card geometry. DOM/provider ownership follows **D9.1.1v4 /
D9.1.3v2**; capture virtual time remains **D10.1.7**.

Stripe's blog retains a missing gradient after RI-058/RI-059 repair its hero.
Its authored `v1-Gradient-FMG6JXXX.js` imports `v1-chunk-U27CH7XD.js`, whose
constructor requests `canvas.getContext("webgl", {antialias:true})` before
creating shaders and buffers. `lambda/dom/dom_canvas.cpp` currently admits
`webgl2` and `2d`; a `webgl` identifier returns null. The selected native
WebGL2 profile and default null-host export's context absence are already
documented in `test/webgl/README.md` and the HTML/CSS support matrix.

This establishes an incompatible requested context profile. It does not prove
that this is the only live startup/capture cause of the absent gradient.
Providing a WebGL1 context requires its actual interface, branding, capabilities
and graphics lifecycle; aliasing its request to WebGL2 or substituting a painted
gradient would hide the gap. Neither is done. The original browser reference,
capture host configuration and selected virtual time remain unchanged.

Evidence: `temp/online-visual-round14/stripe-gradient-controller.js` contains the
bounded controller source, `stripe-gradient.js` its import, and
`stripe-live-grid-after.png` the remaining difference. The same round's frozen
HTML/CSS and fourteen independent browser/PNG controls isolate the two native
grid repairs separately from this graphics limitation.

## Online DOM collection iterators — 2026-11-13

<a id="dom-collection-iterators"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#dom-collection-iterators>).
[Online reference frame timing](#online-capture-frame-timing) tracks the Lattice comparison gap.

## Online reference frame timing — 2026-11-13

<a id="online-capture-frame-timing"></a>

**Status:** OPEN comparison-qualification gap; no engine timing policy change.
**Task blocker:** no for the repaired iterator; Lattice customers/blog remain
major visual candidates. **D10.1.7** keeps export at its selected virtual frame.

After fixing the collection iterator, both Lattice pages load without the
Qualified startup exception but still capture blank. Their authored stylesheet
hides `.anti-flicker` and descendants; their inline script removes the class
with a 4000ms timer. `radiant/render_output.cpp` configures a zero-initialized
virtual clock for one-shot export. An added observation-only animation-frame
callback in the saved customers document reports `w-mod-js anti-flicker`,
`visibility:hidden`, `opacity:0` at the selected frame. The reduced authored
probe reports the same. Chromium also hides the reduced initial frame and only
reveals it after the authored timer fires. The preserved online Chromium image
is from a later visible state.

This isolates a timing mismatch for these two comparisons, not a failure to
load their CSS or a reason to change their author styles. It does not assign
this cause to other blank pages. No later image is substituted, no clock is
advanced to obtain a match, and no browser reference or deadline changes. A
future comparison profile needs explicit equivalent frame selection rather
than an engine workaround. Evidence: `temp/online-visual-round15/` contains
`lattice-final-state.html`, its output/PNG, `authored-timer.html`, and the
independent `timer-browser.json` plus initial/later screenshots.

**2026-11-24 qualification follow-up:** the shared capture profile now has a
1000ms post-load window, but Chromium's playback-rate pause freezes only
CSS/Web Animations while its JavaScript clocks continue during loading.
Family's current browser frame can also retain faint copy and hidden actions;
its initial fade is timing-sensitive, not a confirmed missing `Element.animate`
implementation (the actual page makes zero such calls). A CDP virtual-time
probe freezes Date/performance and timers, but screenshotting still advances
rAF timestamps independently. Full begin-frame control is rejected by the
bundled macOS headless shell: `BeginFrameControl is not supported on MacOS yet`.
The partial protocol approach is not installed; browser references and native
**D10.1.7** frame semantics remain unchanged. This limits clock-equivalence
qualification, not independent engine repairs. Evidence:
`temp/online-visual-round203/{animation-probe.js,virtual-budget-probe.cjs,controlled-frame-probe.log}`;
[CDP virtual-time policy](https://chromedevtools.github.io/devtools-protocol/tot/Emulation/#method-setVirtualTimePolicy).

The 2026-11-13 resumed review also reduces WebKit blog's missing article cards
to only its authored `fade-in` keyframes (opacity0 to1) and `.tile` animation
lasting0.4s. Removing footer shadows, hidden SVG definitions and overflow did
not restore the cards; removing the animation does. The native selected frame
has opacity0. This is another timing-qualified comparison, not a flex layout
or paint-dispatch repair. The original image and virtual clock are retained.
Independent Chromium at0ms is also transparent and at400ms is opaque.
Reduction evidence: `temp/online-visual-round17/minimal.css`, `delta-*`, and
`frame-browser.json`.


## Reduced media fixture initialization — 2026-11-13

<a id="online-reduced-media-initialization"></a>

**Status:** OPEN observation, cause unconfirmed. **Task blocker:** no for
RI-063/RI-064; the complete online pages and native decoded-frame controls work.
The host boundary remains **D9.1.3v2**; no clock is advanced under **D10.1.7**.

Several small valid HTML video probes under temp/online-visual-round19/ fail
to start playback, including explicit querySelector/getElementById lookup and
load/rAF initialization, with the round18 qualified host. Some report
NotSupportedError: Media backend is unavailable; a later layout-read variant
reports AbortError and JUBE_RADIANT_MEDIA_INFO: expected DOM node wrapper.
The native provider subsequently opens the existing local test media file.
The loopback HTTP reproducer is repro-video.cjs with video-order-document.html;
logs and PNGs are retained. These red foreground PNGs are not successful
video-order controls because playback never started. Initial backend/adapter
registration versus wrapper conversion/lifetime is unisolated; no GC or native
renderer root cause is asserted. A separate real decoded-frame native test
establishes and verifies RI-063, while Bizzabo's complete saved page plays.

## Online source growth beyond snapshot admission — 2026-11-13

**2026-11-21 recheck:** About still loads and captures a solid teal frame.
Its current blocking vendor bundle `vendor-836a3e5ff50c378a30ba.js` contains
6,044,673 bytes, above the unchanged 5,242,880-byte per-source limit. The
home-page bundle is 995,726 bytes. This reproduces the previously recorded
admission barrier; it is not reported as a new layout regression or a fix.
Source sizes, current document and native capture are retained under
`temp/online-visual-round123/`. Both existing high-severity rows are preserved.

<a id="online-northstar-source-admission"></a>

**2026-12-22 resolution.** The default browser AST profile admits external
source within the existing 20 MiB document allowance. Sources over the
legacy 5 MiB threshold also check tracked process memory at parser and
binding checkpoints. Explicit per-source configuration and the legacy
static profile keep their existing admission limits (**D8.4.4 / D9.1.3v2 /
D9.5.6v2**). The generated large-script regression fails with the legacy
default and passes on the release with the browser AST admission path.
Both Northstar pages clear major review after RI-330 and RI-331 restore
the consent controls (**D10.1.7**). See [Round 240](../test/online/comparison/repairs.html#round-240).

**2026-11-28 recheck.** Both current documents point to
`vendor-5a236b3c01c7f31efa58.js`, which decodes to **6,044,673 bytes**. The
configured per-source limit is **5,242,880 bytes**. Both standard Chromium
captures return HTTP 200 and show the full page. Radiant completes with a
blank viewport on About and home, at **75.11%** and **74.30%** mean error
(**D9.1.3v2 / D10.1.7**). The prior controlled admission evidence below
still applies. Current documents, the bundle and both pairs are under
`temp/online-visual-goal-6026/northstar-recheck/`.

The identical-source controls below isolated the historical admission limit
from the earlier RI-073 sizing repair (**D9.1.1v4 / D9.1.3v2 / D10.1.7**).

Both Northstar 637 (`/about_us`, now redirecting to `/about`) and 638 (home)
previously rendered content. Round24's preserved log admits
`vendor-e865e1a1ee738a8bc4b7.js`. The current page instead requests
`vendor-8540100a9f2747df8bef.js`, whose 6,043,094 bytes exceed the unchanged
5,242,880-byte `JS_EXTERNAL_SCRIPT_BUDGET_BYTES` in
[script_runner.cpp](../lambda/module/radiant/script_runner.cpp). Both pages
finish 44 resources but remain a solid background without the bootstrap.

The same saved home document gives byte-identical blank PNGs in the prior
round24 and current round25 hosts, with scripts intact or removed. The prior
qualified host also gives exactly that PNG at both original live URLs.
Independent Chromium renders the scripted saved document, while its script-free
capture matches the blank native image. The changing external bundle and
existing admission limit explain the new visual candidates; no RI-073
regression is assigned. No page exception, bundle rewriting, URL removal,
readiness delay or budget increase is adopted. Broader large-bundle execution
and its memory/CPU qualification remain outside this repair milestone.

Evidence: `temp/online-visual-round25/northstar-*`, `northstar-evidence.json`,
current 637/638 native logs, and the earlier admitted-script log under
`temp/online-visual-round24/first-qualified-pass/`. This is recorded as a
profile limit, not a newly implemented graphics/DOM feature or a fixed page.


## Online callback initialization repairs — 2026-11-14

<a id="online-console-group-bindings"></a>

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#online-console-group-bindings>).

<a id="midtown-jit-building-styles"></a>

## JIT tier picks different Midtown building styles

[Fixed and archived](<Lambda_Issue_Ledger (fixed).md#midtown-jit-building-styles>).

## Repeated parse retains Input arenas during long-running sync — 2026-11-17

**Status:** PARTIAL — explicit JSON/Mark runtime parsing fixed; automatic and other-format Input lifetimes remain separate. Authority: **D5.2.5** (Input pool ownership), **D11.1.2**
(host IO). `fn_parse2` returns an Input-owned tree from InputManager; the
manager reuses a per-thread pool and registers each Input until cleanup.
Sync codec decode repeatedly invokes JSON/Mark parse and canonical re-encoding,
including repeated reads of immutable index pages. Unreachable script results
therefore do not imply reclamation of these parser allocations by script GC.

Release minimal reproducer: `temp/wasabi-integration/_parse_retention.ls` parses
the same 78,892-byte JSON array once or 100 times. Peak RSS is 29,212,672 or
52,822,016 bytes respectively. This is a demonstrated retention path, not an
attribution of all multi-GiB sync memory. Sync batch index updates reduce repeated
page decoding; parser lifetime and bounded decoding remain unresolved. Do not
free the Input while its returned Item can remain reachable. Details and further
profiling targets: [sync performance investigation](impl/Lambda_Impl_Sync_Wasabi_Demo.md#file-count-versus-byte-count-investigation--2026-11-17).

Further release attribution shows this is one component, not the main explanation
for the full peak: both AUTO and interpreter publication runs retain 86.2 MiB in
the parser-heavy `system` category before InputManager cleanup. MIR compiler
state and missing binary GC pressure account for substantial additional memory.
See [release memory diagnosis](impl/Lambda_Impl_Sync_Memory_Diagnosis.md).

The detailed follow-up counts **12,578 Mark versus 610 JSON parses** at 80 MiB
publication. After warmup, an unchanged verification/cloud round adds about 4.77 MiB Mark
arenas and 4.21 MiB formatter allocations. Scoped parsing must release Input
bookkeeping and names as well as arenas, after transferring every escaping
result owner. [Evidence and proposed P5](impl/Lambda_Impl_Sync_Memory_Tuning.md#p5--bound-parser-ownership-and-reduce-redundant-codec-validation).

**Implementation follow-up (2026-11-17):** Implemented P5: explicit JSON/Mark parses use a scoped Input, transfer escaping values/names/shapes/scalar owners into runtime ownership, and destroy the parser owner. Native owner-count and Unicode/NUL key regressions pass. Five versus twenty-five unchanged rounds retain identical Input arena counts/bytes. Other formats and automatic dispatch retain their previous ownership. See [implementation qualification](impl/Lambda_Impl_Sync_Memory_Tuning.md#implementation-and-qualification--2026-11-17).

**Viewer replay (2026-11-27).** The mixed-document release replay retains
about 1.6 MiB per round in `parse://inline/` arenas after garbage collection.
The same documents visited in View mode retain about 0.1 MiB per round in
that group. The mixed replay adds source scrolling, rich and source editing,
and CSV saves. The Markdown editor reparses individual blocks for its round-trip
checks, retaining hundreds of `Input` arenas per reopen. Explicit `parse` of
Markdown now uses a scoped Input and transfers the returned tree to runtime
ownership (D5.2.5, D6.3.3). Other formats have separate ownership. The layout
storage measured in the same test is tracked in
[RI-261](Radiant_Issue_Ledger.md#ri-261).

## Abandoned template models retain editor subtrees — 2026-11-27

**Fixed.** The session template-state table rooted its model keys and state
values unconditionally. Opening and discarding a rich Markdown editor left two
obsolete editor trees pinned by state that still referred to their DOM wrappers.
The table now traces each value through its model key. A reachable model keeps
all of its template states across redraws and template switches, and an
unreachable model can release its state and wrappers (S12.1.3v6, D6.3.3,
Reactive UI §5.2 Q2). A narrow edit replay reduced live view-property growth
from about 4 MiB per reopen to about 5 KiB. A GC regression checks that both
presentations keep their state while their shared model is live.

## Occurrence checks retain unused validation reports — 2026-11-27

**Fixed.** The viewer replay traced repeated
40-byte allocations in the script pool to single-item occurrence
validation (S11.1.6v2, D5.2.5). A run of one delegates to the operand
validator, so allocating a result first leaked a report that was never
returned. Predicate callers now use the existing verdicts for the zero
and rejected branches, and reporting callers build a report only when
that branch returns it.

## Large workspace capture fails during a SQLite statement — 2026-11-17

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#sync-capture-sqlite-staging>).

## Promoted MIR images retain large compiler working state — 2026-11-17

**Status:** PARTIAL — eager compiler scratch and generated IR released; remaining context accounting is separate. Authority: **D8.3.3–D8.3.4** (promoted image ownership),
**D5.2.4** (diagnostic tracking).

After an isolated release 80 MiB / 128-file cloud publication, AUTO has 541.1 MiB
of live native allocations in 4,859,872 blocks; strict interpreter has 178.4 MiB
in 247,215 blocks. A separate allocation-stack run attributes 4,607,961 live
blocks to MIR. Its bytes include stack-logging overhead and are not a production
RSS figure. The retained working state includes register-allocation bitmaps,
live ranges, SSA/definition tables and instruction/register/string data.
`mvp_compile_function_image()` retains a private MIR context with each image;
the existing generated-IR cleanup is absent on that path, and generator scratch
is finished only by image destruction. Audit eager sealing/lazy thunks before
shortening compiler scratch lifetime. No vendor modification is needed or made.
Evidence and exact limits: [memory diagnosis](impl/Lambda_Impl_Sync_Memory_Diagnosis.md).

A public-allocator diagnostic now separates 173.35 MiB generator scratch,
68.33 MiB generated IR, and 78.98 MiB remaining context data released at teardown
for the 8 MiB publication. Early eager-image sealing remains unimplemented and
needs lazy-mode, publication, cancellation and teardown qualification. A small
0.11 MiB post-finish accounting residue also needs reconciliation; it is not the
large peak's cause. [Proposed P3](impl/Lambda_Impl_Sync_Memory_Tuning.md#p3--seal-eager-mir-images-and-retire-compilation-scratch).

**Implementation follow-up (2026-11-17):** Implemented P3: eagerly generated images release generated IR and generator scratch before publication; executable context/code remain owned by the image. Lazy, interpreter and keep-IR paths retain their required IR. Publication/lifetime/cancellation and 368 MIR/GC stress checks pass. The earlier small post-finish accounting residue is not claimed resolved. See [implementation qualification](impl/Lambda_Impl_Sync_Memory_Tuning.md#implementation-and-qualification--2026-11-17).






## Empty text conversion exposes a zero-length binary — 2026-11-17

Fixed and archived. See the [resolution and verification](<Lambda_Issue_Ledger (fixed).md#empty-binary-results>).

<a id="batch-compiler-timing-analysis-field"></a>

**Batch compiler timing reader rejects the emitted analysis field: FIXED.** See the [resolution](<Lambda_Issue_Ledger (fixed).md#batch-compiler-timing-analysis-field>).

<a id="duplicate-document-resource-base"></a>

**Duplicate document resource-base resolver blocks release LTO: FIXED.** See the [resolution](<Lambda_Issue_Ledger (fixed).md#duplicate-document-resource-base>).


<a id="outdoor-default-home-admission"></a>

## Outdoor demo default argument is rejected as an unhandled error — 2026-11-17

**Status:** OPEN; found in the broader sync-fix qualification, outside sync's
implementation. **Authority:** S7.5.5, S7.6.3v3, S12.1.1v3 (error reporting/propagation and procedures).

`Scene3dTest.OutdoorGardenFogWindWaterAndCascades` fails before opening its scene:
`test/demo/scene3d/outdoors_module.ls:38` reports E228 on `lens=home()`, although
`home` declares a `map` return. Importing `.mod_outdoors` subsequently reports
E217. The isolated renderer rerun reproduces the compile error. A tiny import-only
probe succeeds on preserved release `130e5cb5…` and fails on current release
`2c072951…`; this narrows a separate engine/default-effect regression, without
attributing it to the sync library (which the demo does not import). Whether the
missing engagement belongs in this default expression or the compiler's default-
argument effect analysis needs a separate contract investigation; no rendering,
compiler or golden change was made to hide the failure.

Observed with unchanged demo/compiler sources on Lambda `ae76dbf6d` plus the sync
fixes. Evidence: `temp/sync-test-performance-impl/radiant-rerun.log` and the full
`radiant-baseline.log`. The remaining 201 document resolver tests and 329 UI
automation tests pass. This failure is separate from the Input LI-076 constrained
error contract failure and is not a sync performance acceptance case.


## Online form baseline failures — FIXED

<a id="online-form-baseline-20261121"></a>

Fresh Chromium captures and the repaired DOM methods qualify both fixtures.
See the [fixed record](<Lambda_Issue_Ledger (fixed).md#online-form-baseline-20261121>).


<a id="acro-mysql-transaction-gap-20261125"></a>

## Native MySQL needs a writable scoped transaction surface for Acro

**Open, 2026-11-25.** `lambda.io.rdb.database` opens a read-only session;
the MySQL driver sets the server session transaction to read-only. The Acro
ORM requires prepared writes, generated keys, explicit commits and rollback,
including a separate audit commit. The isolated MariaDB fixture
`../erp/acro-lmd/test/legacy_mysql_integer_mariadb_test.py` grants its test
account write privileges and verifies that direct and procedure writes are
still rejected. This is the intended boundary of the existing read API, not
a request to weaken it. A separately authorized writable scope must preserve
the host IO gate, cancellation and cleanup; byte-parameter capability is
tracked in LI-119. This blocks full native MySQL write integration for Acro
(S12.4.1v3–S12.4.4v4, D11.1.2).


<a id="acro-mysql-tinyint-value-20261125"></a>

## Native MySQL TINYINT(1) loses values needed by JDBC consumers

**Open, 2026-11-25.** The MySQL driver exposes signed `TINYINT(1)` as a
Boolean, so distinct values such as -2 and -1 become the same result.
Connector/J exposes them as false and true, respectively. Acro's adapter
therefore rejects signed `TINYINT(1)` rather than returning a wrong value.
The isolated MariaDB and Connector/J comparison in
`../erp/acro-lmd/test/legacy_mysql_integer_mariadb_test.py` reproduces this
with both values. A generic lossless result representation or capability is
needed without changing the existing Boolean contract. This blocks full
JDBC result compatibility (D9.4.3, D11.1.2).

**Update, 2026-11-25:** The MySQL URI option `tinyint-as-integer=true` now
returns physical integer values and descriptors while retaining the existing
Boolean behavior by default (RDB6). The Acro adapter applies Connector/J's
conversion to these integers. Its isolated MariaDB/Java comparison covers
signed and unsigned boundaries, negative values, nulls, entity results and
raw maps. `test/rdb/fixture/mysql_tinyint_option.ls` checks the default and
lossless modes and rejects invalid option values. The lossless path resolves
the JDBC consumer gap when the option is enabled.


<a id="mysql-readonly-mode-can-be-overridden-20261125"></a>

## MySQL read-only RDB sessions can be switched to read-write

**2026-12-23 (D11.1.2).** The documented boundary for remote connections
is a database principal with read-only privileges. Stronger runtime
enforcement needs a ruling on the connection or SQL contract.

**Open, 2026-11-25.** `lambda.io.rdb.database` opens a MySQL connection with
`SET SESSION TRANSACTION READ ONLY`, but `rdb.execute` accepts
`SET SESSION TRANSACTION READ WRITE`. On a disposable MariaDB instance where
the test account has INSERT privilege, a following INSERT succeeds. The
normal read-only test only verifies that direct writes and a writing procedure
are rejected before this mode change. Reproduce with
`ACRO_TEST_READONLY_OVERRIDE=1 python3 ../erp/acro-lmd/test/legacy_mysql_integer_mariadb_test.py`;
the fixture fails when the persistent write succeeds. This is a runtime/driver
read-only enforcement gap, and it blocks treating that session as a reliable
write boundary with write-capable credentials. A fix must also assess stored
procedures, transaction/session settings, and other indirect mode changes,
while preserving resource cleanup and the host IO policy (RDB11, S12.4.2,
S12.4.3, D11.1.2). Use a database principal without write privileges until
the full boundary is qualified.


<a id="mysql-readonly-procedure-followup-20261125"></a>

**MySQL read-only follow-up, 2026-11-25.** A disposable MariaDB procedure
that runs `SET SESSION TRANSACTION READ WRITE` and then INSERT succeeds in a
single `CALL` on the initially read-only RDB session. Reproduce with
`ACRO_TEST_READONLY_PROCEDURE=1 python3 ../erp/acro-lmd/test/legacy_mysql_integer_mariadb_test.py`.
Filtering only direct `SET` statements is insufficient. This confirms the
indirect mode-change case in
[the read-only enforcement issue](#mysql-readonly-mode-can-be-overridden-20261125)
(RDB11, D11.1.2). Use credentials without write privileges until the boundary
is qualified.


<a id="acro-mysql-unsigned-bigint-overflow-20261125"></a>

## MySQL unsigned BIGINT results saturate at the signed maximum

**Open, 2026-11-25.** The MySQL driver's integer result conversion uses
`strtoll`, while the RDB integer representation is signed 64-bit. An unsigned
BIGINT at or above 9223372036854775807 is therefore indistinguishable from a
saturated larger value; Connector/J returns a lossless BigInteger. The Acro
adapter currently rejects the ambiguous boundary and larger results rather
than silently returning the wrong value. The synthetic MariaDB fixture
`../erp/acro-lmd/test/legacy_mysql_integer_mariadb_test.py` covers the
boundary and the unsigned maximum. A lossless representation or explicit
overflow error needs to preserve the existing RDB ABI and consumer behavior
(RDB6, D9.4.3).

**Update, 2026-11-25:** The optional MySQL URI setting
`unsigned-bigint-as-decimal=true` exposes the original unsigned BIGINT text
with a decimal descriptor, preserving existing default behavior and the ABI
(RDB6). The Acro adapter converts it to its JDBC-compatible BigInteger
representation. Its isolated MariaDB/Connector-J comparison covers the
signed boundary and unsigned maximum in entity and raw-map results;
`test/rdb/fixture/mysql_unsigned_bigint_option.ls` checks the driver option
and invalid values. Consumers must explicitly enable the lossless mode.

## A `fn` between a `view` and its `on` handler breaks the document's parse

**Open, 2026-12-07.** In a template document, a top-level `fn` declared
after a `view` and before an `on` handler makes the C parser reject the
document's final expression: `<html ...>` on the last line reports E100
("this token cannot continue the previous line"). The same `fn` placed before
the `view`, or the handler placed directly after the `view`, parses. Minimal
reproduction:

```lambda
view <p> () any^ state st: {s:"a"} {
 <body <div id:"x",st.s>>
}
fn f(a) any^ => a
on click(evt) {
 st={s:f("b")^}
 return 'handled'
}
<html <body apply(<p>)>>
```

No S#/D# ruling states where handlers may appear relative to their view.
Found while writing Homer's `serenity/tests/canyon-sound.ls`, which keeps its
helper above the view.

## Scene imports emit a module registry error for load — 2026-12-29

While checking Homer Fluid with the Dec 27 Lambda viewer, opening a page
that imports lambda.scene (Homer's fluid/dress.ls, headless with
LAMBDA_HEADLESS_GLFW_WINDOW=1) reports "[ERR!] module_registry: pub fn
'load' shadows system function". The shipped scene package exports load.
lambda/runtime/module_registry.cpp logs this as an error even though
registration continues. The example uses qualified scene imports, does
not call load and renders successfully. Workaround for the replay is to
check scene projection diagnostics and actual assertions independently.

## GLB vector accessor quota reports a layout error and leaks on rejected input — 2026-12-29

The Dec 27 Lambda viewer rejected the Homer TRELLIS sculpture draft with
1,075,896 float VEC3 positions and matching normals. The headless GLB
viewer reported "invalid accessor layout or normalization", followed by
invalid mesh positions and scene root. The accessors are aligned and
unnormalized. The count exceeds the 1,048,576 vector limit in
lambda-input/lambda/input/input-scene3d-gltf.cpp:124. Report the quota
separately so users can identify the failing count. On this failure path
memtrack also reports 18 live layout allocations (1,067 bytes) at shutdown.
Reproduction in Homer uses LAMBDA_HEADLESS_GLFW_WINDOW=1 and Lambda view
on asset/models/homer-world/trellis/drafts/flowing-bust-solid.glb with
--headless and --event-file world/.trellis/bust/review.json (local files).
The workaround uses three primitives with separate accessors in one mesh.
Every indexed position and normal was checked against the original, and
the headless renders pass without reducing geometry.

## Local portrait GLB rejected at 64 MiB — 2026-12-29

Fixed in lambda-input, [LI-162](<Lib_Input_Issue_Ledger (fixed).md#li-162>).
The headless viewer reproduced the large local mesh case with Homer's
`portrait-poc.glb` and rendered three views after the loader change.
The original file is unchanged. This does not resolve the separate
rejected-input leak described above.

## AST allocations retained after rejecting the PARC fixture — 2026-12-29

With Lambda checkout cd3dd6f2f on macOS, a rejected Homer Human script
reports six live AST allocations (8,192 bytes) at shutdown. From the Homer
human directory, copy tests/parc.ls to temp/parc-rejected.ls with the local
name final_key replaced by the reserved word last. Run the copy with the
sibling lambda.exe --no-log run command and memory tracking enabled. E201
is expected. The subsequent memtrack leak report also appeared on E228
when the dynamically typed record.times length lacked error propagation.
The valid fixture passes without a leak report. The workaround is to fix
the validation errors and continue with the original script.

## Large skinned portraits still hit the 64 MiB buffer limit — 2026-12-30

On macOS at fa228e02d, loading Homer's local
`asset/models/homer-human/hsr0040.lod0.glb` (81,246,108 bytes) through
`lambda.scene.asset.load` reports error 407, “buffer byteLength must be no
greater than 64 MiB”. The LI-160 streaming path excludes skins and animation.
This portrait has one skinned draw with 902,249 vertices, an idle clip and a
5,056 × 4,608 base colour atlas. The other HSRD-100 scan portraits have the
same limitation. Homer Human works around it by partitioning the triangles
into smaller animated draws with cropped texture tiles, then binding them
to the first part's skeleton. All four pass headless playback and level
switching via `./homer_human.sh hsr0040 test` and the other three scan IDs.
