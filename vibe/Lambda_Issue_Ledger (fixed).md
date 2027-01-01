# Lambda Core Runtime — Fixed Issue Ledger

> Area labels such as `LR07` or `JS09 §2` name sections of design sets that were
> retired on 2026-11-06; those sections survive only in git history.
>
> **Archive of fixed, resolved, ruled-not-a-defect, closed, and obsolete records**
> moved from the [central issue ledger](Lambda_Issue_Ledger.md).
>
> The central ledger is the only active issue ledger. Add new issues to
> [Lambda_Issue_Ledger.md](Lambda_Issue_Ledger.md), not here. This archive
> preserves the original IDs, resolution evidence, and historical verification
> notes; it is not a working issue list.
>
> **Audience:** engine developers. **Status:** historical fixed-issue archive
> (vibe/), not normative. **Split from the central ledger:** 2026-09-08.
> Semantic and design rulings remain cited by S# / D#; where no formal ruling
> covers a point, the original vibe ledger ID is retained.

## Result56 Prettier copies during AUTO warm-up — 2027-01-02

Fixed under D8.3.2–D8.3.4, D5.4.6, D6.3.3 and S10.6.1v3. The original
profiles showed 187–203 MB copied versus 4.86 MB with synchronous
publication. T0 sent each append to the generic join, copying the entire
prefix. The interpreter now uses the rooted string builder for proven
append-only outputs, including direct recursive reborrows. The optimized
formatter copied 20,978 bytes per interpreted document, down from
7,600,379. Five paired AUTO profiles put median copying at 4.90 MB versus
162.61 MB. See the [release comparison](impl/Lambda_Benchmark_Result56_Prettier_P10.md#auto-string-copying-during-warm-up).

## Borrowed string snapshots and repeated Unicode appends — 2027-01-02

Fixed under S9.1.1, S9.1.2, S9.1.3v4, S9.3.1 and D5.4.6. MIR missed
ownership acquired through a borrowed home when the caller never directly
appended to it. A later borrow changed a saved 261-character string to
269 characters. Tracked bindings now freeze ordinary reads and untracked
projected writes freeze before publication. The character builder also
passed an append expression to the twice-evaluated tagging macro, yielding
`Aλλλλ` for two Unicode appends. It now stages the result before tagging.
The [fixture](../test/lambda/mvp/mir_mvp_string_outputs.ls) covers both
failures in T0, eager JIT and AUTO, including promotion within a borrow.

## Result56 promoted self-tail calls miss the source definition — 2027-01-01

**Resolved 2027-01-02** under D8.3.3, D8.3.4 and S9.1.2. The MIR satellite
copies the function header while source calls keep the original pointer.
Both tail conversion and the sibling-edge exclusion now compare planned
identities via `mvp_function`. In `mir_mvp_text_queries.ls` the promoted
private `roll` loop enters once and allocates one record for ten steps.
The sibling read in `lag` still requires ten records, and `remember` preserves
the aliased value across a second edge. The [P11–P15 report](impl/Lambda_Benchmark_Result56_Prettier_P10.md#p11p15-implementation)
records the tier, GC and performance checks.

<a id="js-cjs-partial-exports-20261225"></a>

## Failed CommonJS evaluation exposes partial exports in AST

**Resolved 2026-12-31.** Under D8.4.4 and D8.4.6, `js_require` in
`lambda/js/js_execution.cpp` propagates the first failure and keeps its throw
value on the rooted registry descriptor. Both spellings of a cached request
consult the completion before reading exports. MIR can read the active wrapper
during a cycle before the ES namespace exists. A failed parse cannot pop the
requiring module. The original replay and
`test/js/regression_cjs_failed_exports.js` passed on AST, AUTO and MIR. The
regression also passed with forced collection and poisoning. One execution exposed
`ready=false` to the cycle, then both callers caught the same exception.

### Original report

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

<a id="phase6-jit-diagnostics"></a>

## JIT diagnostics during phase 6 PDF generation — 2026-12-26

**Resolved 2026-12-31.** Under D5.2.1 the last link on a thread retained the names
copied by `register_dynamic_import` in `lambda/runtime/mir.c`. The next module
used to clear them. `MirImportScope` in `mir_driver.cpp` now frees the table when
an ordinary or satellite compilation exits. Independently, `load_script` in
`runner.cpp` attempted to record cache edges for a bypassed producer whose local
imports had no template. Only a build claim owner publishes edges or artifacts
under D8.5.1.

The debug JIT passed all 14 phase 6 assertions with the MIR cache enabled and
disabled. Both PDFs matched `output_phase6.golden.pdf` byte for byte. DEBUG
memtrack reported zero live allocations. The enabled run recorded five edges. The
disabled run retained no MIR artifacts and issued no dependency errors.
`LambdaTierParityTests.JitImportGraphReleasesLinkState` covers both modes. Six
focused import and cache tests passed. The same scene transform fixture left
41 allocations (852 bytes) live on the December 30 static host and none on
the rebuilt debug host. The Lambda baseline with local server and media
access passed 5,331 tests with six validator skips.

### Original report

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

<a id="scene-load-shadow-warning"></a>

## Scene imports emit a module registry error for load — 2026-12-29

**Resolved 2026-12-31.** S12.3.7 permits explicit exports of shadowing
definitions. `push_name_with_spelling` in `lambda/runtime/build_ast.cpp` already
warns at the declaration. `module_build_lambda_namespace` in `module_registry.cpp`
now registers the export without a second error. A JS import of
`lmd/package/scene.ls` logged the warning and registered `load` with arity two.
The JIT scene transform golden passed with caching enabled and disabled.

### Original report

While checking Homer Fluid with the Dec 27 Lambda viewer, opening a page
that imports lambda.scene (Homer's fluid/dress.ls, headless with
LAMBDA_HEADLESS_GLFW_WINDOW=1) reports "[ERR!] module_registry: pub fn
'load' shadows system function". The shipped scene package exports load.
lambda/runtime/module_registry.cpp logs this as an error even though
registration continues. The example uses qualified scene imports, does
not call load and renders successfully. Workaround for the replay is to
check scene projection diagnostics and actual assertions independently.

<a id="editing-gate-split-roots"></a>

## Lambda editing gate has stale source and library references — 2026-12-23

**Resolved 2026-12-31.** The Chromium target in `build_lambda_config.json` already
declares `lambda-lib`. Under D9.1.3v2 and D10.2.1,
`test/editing/audit_contenteditable_ownership.mjs` now searches the engine beneath
the selected Radiant checkout. It distinguishes font and glyph data from edit
commands. The default and explicit root audits passed. A temporary native editing
source containing the bold command failed the audit as expected. The four Chromium
and three WPT editing tests passed.

### Original report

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

<a id="radiant-duplicate-check-tile-replay"></a>

## Radiant duplicate check still expects the old tile replay switch — 2026-12-28

**Resolved 2026-12-31.** Under D9.1.1v4 and D9.1.3v2, `test/dedup/exclude.json`
drops the retired tile switch. The flex container exclusion now ends before
`should_skip_flex_item`. All 12 checker tests passed. With Lizard on PATH,
`make check-radiant-dup` reported 71 substantive blocks in 52 families.
Radiant has no duplicate count threshold.

### Original report

**Open, Lambda tooling (D9.1.1v4 / D9.1.3v2).** On Lambda `2348c5d0b`
and Radiant `76b7ed3`, `make check-radiant-dup` exits 2 before scanning.
The start marker for the `radiant/tile_pool.cpp` switch at
[`test/dedup/exclude.json`](../test/dedup/exclude.json#L110) is absent
from the committed file. The tile worker calls `dl_replay_tile` in
`display_list_replay.cpp`. Review the obsolete exclusion separately.
This blocks the duplicate check only. See `temp/ri-five/dup-radiant.log`.

<a id="lr07-72"></a>

## LR07-72 — GC effect audit conflates unrelated function names

**Resolved 2026-12-31.** The lexical effect checker and persistent registration
checks pass at c54f1bc20 under D6.3.2 and D6.3.3. The effect audit verified 72
NO_GC imports and 230 call graph nodes. The root hazard audit checked 18,046
native functions without findings. See `utils/check_gc_effects.py` and
`utils/check_gc_root_hazards.py`.

**Requalified 2027-01-01 at `ac641a08a`.** Both scripts pass under D6.3.2
and D6.3.3: `python3 utils/check_gc_effects.py` verifies 72 `NO_GC` imports
and 230 project call-graph nodes; `python3 utils/check_gc_root_hazards.py`
checks 18,059 migrated native functions without findings.

### Original report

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

<a id="background-lambda-promotion"></a>

## Background Lambda promotion builds single-definition images — 2026-11-19

**Resolved 2026-12-31.** Under D8.3.3 and D8.3.4 the evaluator in
`lambda/runtime/interp.cpp` selects bounded members before queuing the job. The
worker passes these to `lambda_mvp_compile_function_snapshot` in `mir_driver.cpp`,
which can retry the target alone. Peers stay private, and
`interp_satellite_publish_image` retains the image before publishing the target.
Three InterpPromotion tests and two LambdaTierParityTests satellite publication
tests passed. See [cluster measurements](impl/Lambda_Impl_Auto_Performance.md).

### Original report

**Status:** OPEN. D8.3.3 specifies bounded direct-callee clusters. The
production queue calls `lambda_mvp_compile_function_snapshot`, whose snapshot
branch assembles only the target. The cluster collector still serves the
synchronous harness path for retaining a satellite across a LambdaJS native
export request. Collect the cluster on the evaluator and give the worker its
chosen definitions as frozen input under D8.3.4. Check publication when a
member also has a pending promotion, and retain the image before installing
the first entry. See the
[retirement audit](impl/Lambda_Impl_Interpreter_MIR_Unification.md#remaining-candidates-from-the-second-pass).

<a id="http-header-map-after-sync"></a>

## HTTP header map allocation fails after large sync capture — 2026-11-17

**Resolved 2026-12-31.** The fetch header builder in
`lambda/runtime/lambda-proc.cpp` uses `runtime_result_shape` with copied names.
Its private fallback in `re2_wrapper.cpp` owns temporary keys under D3.4.3 and
D6.3. The [original sync replay](impl/Lambda_Impl_Sync_Wasabi_Demo.md) passed. A
new local probe built 512 distinct single-key maps before fetching HTML. It
recorded 258 declined transitions and still returned status 200 and content type
`text/html`. The `proc/fetch_local.ls` golden also passed.

### Original report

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

<a id="acro-mysql-tinyint-value-20261125"></a>

## Native MySQL TINYINT(1) loses values needed by JDBC consumers

**Resolved 2026-12-31.** Under D9.4.3 and RDB6, `lambda/module/rdb/rdb_mysql.cpp`
supports opt-in integer conversion. A direct driver probe verified Boolean
defaults, distinct −2 and −1 results and invalid-option rejection. The live server
comparison below is historical.

### Original report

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

<a id="acro-mysql-unsigned-bigint-overflow-20261125"></a>

## MySQL unsigned BIGINT results saturate at the signed maximum

**Resolved 2026-12-31.** Under D9.4.3 and RDB6 the driver exposes the lossless
opt-in path. A direct probe of `mysql_parse_uri`, `mysql_type_for_field` and
`mysql_column_value` in `lambda/module/rdb/rdb_mysql.cpp` verified the default
integer descriptor, opt-in decimal descriptor, exact text 18446744073709551615 and
invalid-option rejection. The live server comparison below is historical.

### Original report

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

<a id="viewer-mir-retention"></a>

## Published worker images retain complete MIR contexts — 2026-12-30

**Fixed, 2026-12-30.** Reproduce [RI-265](<Radiant_Issue_Ledger (fixed).md#ri-265>) with
`make test-viewer-navigation-memory`. With the viewer ownership changes
alone, the release process added 157.2 MiB between the two windows, with
a 64 MiB budget. In a separate diagnostic replay, allocator callbacks on
MIR contexts measured 464.1 MiB of live heap at round 5 and 568.4 MiB at
round 23, excluding executable mappings. The number of private snapshots
grew from 1,355 to 1,658 in the same interval. This accounts for live heap
allocations independently of the process footprint measurement.

Eager worker images released the generator and IR and kept the whole
context for code and loaded sections. Under D8.3.3–D8.3.4 the callable
entries, module state and property metadata must survive publication.

**Resolution (D8.3.3–D8.3.4).** The evaluator now retires the compiler
after binding each sealed worker image. The script keeps its executable
mappings, loaded sections and reserved literals. See the
[ownership and regression evidence](impl/Lambda_Impl_Sync_Memory_Tuning.md#worker-image-lifetime).
The unchanged viewer gate passed all 24 rounds in two fresh processes
with about 36 MiB and 45 MiB of growth.
The native image test passes under allocator scribbling and keep-IR mode.
All 104 concurrency tests pass with GoogleTest's thread-safe death tests.

<a id="rebuild-target-validation"></a>

## Event targets repeat the ownership walk on template rebuild — 2026-12-30

**Fixed (D5.5.1 / D9.1.3v2).** In the release
[viewer replay](../test/viewer_navigation_memory.py), CPU sampling showed
the rebuild hook walking the document once for each uncached target.
The [Lambda adapter](../lambda/module/radiant/radiant_module.cpp) now uses one
`DomNodeValidationScope` across the event hooks. It preserves registration
and retirement checks and the existing order for frame, capture, focus,
navigation and popover targets. The input test
`BulkWeakValidationRejectsRetirementDuringThePass` checks invalidation.

## CLI package lookup from another working directory — 2026-12-25

**Fixed (D9.3.4).** Running `../lambda/lambda.exe view model.glb` from
a project without `./lmd` failed to open `./lmd/package/scene/document.ls`.
The CLI now looks beside the executable when neither a nonempty
`LAMBDA_HOME` nor a working-directory `lmd` exists. It leaves the user
file base and embedded hosts unchanged. A headless GLB render from Homer
passed with both absolute and relative input paths. The split host snapshot
test covers the fallback and the two existing overrides.

<a id="pdf-column-fragments"></a>

## PDF export fills the gutter between column fragments — 2026-12-29

**Fixed (D9.1.3v2 / D10.1.10).** The [PDF walker](../lambda/module/radiant/radiant_pdf_walk.cpp)
painted the enclosing rectangle of a block split across columns. In the
first [M50](impl/Radiant_Impl_CSS_Ruby_WPT.md#m50) control the PDF
covered 11,520 pixels with cyan. Chromium, PNG and SVG covered 8,800.
The direct rectangle path now handles at most one fragment. For several
fragments, the walker uses Radiant's shared vector paint operations.
The same PDF now covers 8,800 pixels and leaves the gutter clear.

The [export test](../test/test_pdf_render_visual_gtest.cpp)
`ColumnFragmentBackgroundLeavesGutterAndUnusedSpaceClear` checks both
plain and bordered blocks at two pixel densities. The corresponding
[Radiant change](<Radiant_Issue_Ledger (fixed).md#ri-382>) slices the
visible borders. This defect affected output independently of the
[RI-367](Radiant_Issue_Ledger.md#ri-367) geometry comparisons.

<a id="layout-wpt-setup"></a>

## Local layout scripts stop on WPT setup — 2026-12-28

**Fixed (D9.5.6v2 / D10.1.7).** Both layout executables returned a tree
after `ReferenceError: setup` in `wpt-css-ruby/css-ruby/line-spacing.html`.
The [local host](../lambda/module/radiant/script_runner.cpp) now runs
setup callbacks and waits for explicit completion and pending steps within
the existing readiness bound. The fixture creates all 12 blocks and matches
fresh Chromium geometry. All five `LocalWptSetup*` regressions and both
`ExplicitSnapshotReadiness*` controls pass. See
[M37](impl/Radiant_Impl_CSS_Ruby_WPT.md#m37) for the 18 sizing pages that
reach later script states and the independent browser comparisons.

<a id="dom-adoption-journal"></a>

## Source mutation records outlive the provisional iframe document — 2026-12-28

**Fixed (D5.5.1 / D5.5.3 / D9.5.6v2).** The standalone
`ruby-dynamic-removal-004-crash` test crashed intermittently in
`dom_node_release_live`. The script host released a provisional iframe
document before the source journal released its pins on the adopted nodes.
The main document now retains a cache-owned destination through its existing
document resources. The [host regression](../test/test_radiant_document_gtest.cpp)
checks two moves into one destination. It failed before the repair and
passes now. All 100 consecutive standalone loads completed. The remaining
geometry difference is tracked in [RI-367](Radiant_Issue_Ledger.md#ri-367).
See [M36](impl/Radiant_Impl_CSS_Ruby_WPT.md#m36).

<a id="radiant-duplicate-check-split-roots"></a>

## Radiant duplicate check uses pre-split source paths — 2026-12-23

**Fixed.** `make check-radiant-dup` exited with status 2 on Lambda `acc506381`
and Radiant `34f89ffef` because it tried to read `radiant/event.hpp` before
starting Lizard. The checker now maps the logical modules to their configured
owner roots and uses the same normalized paths for file patterns, block
regions, and Lizard locations. It refreshes active markers and retires
exclusions for code that moved out of the selected scan or was removed
(**D9.1.1v4**, **D9.1.3v2**).

The 12 checker tests and both the Radiant and Lambda scans passed with Lizard
1.26.2. The Lambda scan used its existing ratchet. The before and after
Radiant reports are under `temp/radiant-codebase-cleanup/`.
[Implementation](impl/Radiant_Impl_Codebase_Cleanup.md#phase-0--establish-the-implementation-baseline)

<a id="lr01-25"></a>

## LR01-25 · macOS ASan host omits sanitizer linkage

**Fixed 2026-12-23 (D9.1.5).** The split host generator now emits the
workspace ASan profile’s compile and link options. The generator
regression passes and the split host links the ASan runtime on macOS.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

On `e5d5e848e`, `make build-debug-asan` builds the instrumented sibling archives
then fails linking `lambda-debug-asan.exe` with unresolved `___asan_*` symbols.
The generated host compile/link flags omit `-fsanitize=address` while its input
and Radiant archives require the sanitizer runtime (D9.1.3v2). The flag omission
is confirmed; the generator/configuration cause remains **unconfirmed**.
Evidence: `temp/failed-radiant-tests/asan-build.log`. This blocks sanitizer
qualification of LR12-54; the normal debug host and forced-GC/poison UI replay
pass. No sibling source or build workaround was applied.

</details>

<a id="lr01-24"></a>

## LR01-24 · Forced GC batch timeout crashed during cleanup

**Resolved on recheck, 2026-12-23 (D6.3.6, D6.4.3, S12.4.4v4).**
The 60-second every-allocation GC replay of `sync_laws.ls` emitted one
timeout marker and exited 124. A replay interrupted inside a SQLite
transaction also exited 124. The neighboring scripts completed in
fresh workers. The 300-second forced-GC throughput scenario still
has its separate qualification budget.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report and follow-ups</summary>

**LR01-24 · Forced-GC batch timeout can crash during cleanup · OPEN (2026-11-11)**

On `21fdc7cf6` plus the document-protocol changes and logical-join fix,
the interpreter's `sync_laws.ls` reaches the standard batch harness's 60-second
limit under `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`. The process
prints `BATCH_END 124`, then the shell reports segmentation fault 11 before the
next fixture. Normal interpreter/AUTO/JIT runs complete successfully. No CRDT
assertion fails before the stress timeout.

Reproduction: run `test/test_lambda_gtest.exe` with
`LAMBDA_EXEC_BACKEND=interp`, both GC variables above, and
`--gtest_filter='AutoDiscovered/LambdaScriptTest.ExecuteAndCompare/sync_*'`.
Evidence: `temp/sync-protocol/interp-forced-gc.log`, especially the timeout and
subsequent teardown crash. `lambda/main.cpp:4920` uses `sigsetjmp`/alarm around
script evaluation and continues into `runtime_reset_heap` at `:4984`. A signal
jump bypassing precise-root/owner cleanup is a candidate cause, not confirmed
(D6.3.3, D6.4.3). Do not restore conservative stack scanning or mask the crash
in the harness. This needs a separate cancellation/cleanup investigation.

The CRDT qualification reruns the unchanged stress fixtures with the existing
`test-batch --timeout=300` option and checks process exit, complete markers and
goldens. That distinguishes the stress budget from protocol correctness; it
does not fix or close this timeout-path issue. Progress:
[CRDT protocol implementation](<impl/Lambda_Impl_Sync_Protocol (done).md>).

2026-11-12 document integration follow-up: the unchanged normal baseline passes
7,507/7,507, but every-allocation GC makes `sync_document_admission.ls` exceed
the ordinary 60-second batch budget. The following four fixtures then fail with
`nested open transactions are not supported`. A smaller normal-GC reproduction
opens SQLite, loops until a one-second batch alarm, then runs a new SQLite-open
fixture: statuses are **124, 1**; the control fixture alone returns **0**.
This confirms that the interrupted SQLite scope remains observable after this
abandon path. It does not establish the cause of the earlier segmentation fault
or a complete safe cancellation fix. Native `test-batch` still jumps over normal
scope exits; `io_sqlite.cpp::current_scope` reads task attachments, and
`write_set.cpp::fn_open_begin` rejects the surviving scope.

Evidence: `temp/sync-documents/initial-60s-final-stress-auto.log`,
`_timeout_cpu_scope.ls`, `_scope_control.ls`, `timeout-sqlite.{stdout,stderr}`,
`scope-control.stdout`. No harness, ordinary deadline or native runtime code was
changed. The document qualification uses the existing 300-second stress budget
above, with unchanged fixture goldens, complete batch markers and process-exit
checks in `test/sync_documents/test_stress.py`; the ordinary 60-second suite
remains a separate gate. LR01-24 stays **OPEN**. S12.4.4v4 and D6.4.3 apply.

The admission workflow also exceeds the existing 300-second forced-GC budget;
`large-300s-admission.{stdout,stderr}` preserves its 124 marker and cleanup
diagnostics. The brief `admission-gc.sample.txt` shows collection/mark-stack work,
not evidence that the protocol failed to converge. The exact cost/retention cause
is unconfirmed. The full workflow stress profile is **unqualified**, available
as `test_stress.py --full`; focused persistence/export GC cases and the unchanged
full normal workflow gates are reported separately. No failure is reclassified
as a passing stress result.

2026-11-16 TeX-port follow-up: a two-worker LaTeX run recorded three ordinary
60-second timeouts and two subsequent batch-worker crashes. A smaller batch
reproduces a timeout followed by a second timeout on `1 + 1`; the second script
passes alone. A symbolized sample shows the second script blocked at the MIR
code-generation mutex: the alarm jump bypassed the first compilation's C++ lock
destructor. The `test-batch` timeout now writes its failed result with
signal-safe operations and exits that worker without entering cleanup or another
script; the existing runner retries unstarted records in fresh workers. This
preserves the timeout as a failure and does not change `js-test-batch`. Focused
loop and interrupted-compilation regression tests pass, and eight short-timeout
reproductions emit one 124 result and exit 124 without running the next script.
An end-to-end GTest probe retained an intentional 60-second timeout as a
failure and passed its unstarted neighbor in retry batch 100001; its temporary
probe scripts were removed after the run. A two-second forced-GC `sync_laws`
probe also emitted one 124 and exited without running the next script.
Evidence: `temp/tex-script-f/batch-timeout-debug2-sample-stack.txt`,
`timeout-fix-gtest.log`, `batch-timeout-root-fixed-debug.log` and
`timeout-gtest-retry.log`. D6.3.6 and
D6.4.3 govern recovery and reset ownership. **LR01-24 remains OPEN** until the
original forced-GC scenarios and broader runtime gates are requalified; the
three LaTeX timeouts also remain failures to investigate.

</details>

<a id="lr02-36"></a>

## LR02-36 · Aliasless quoted import was silently ignored

**Fixed 2026-12-23 (S16.9.8, D9.3.5).** The production parser rejects
a quoted root without an alias as E100. The reference grammar accepts
the same alias-bearing forms. Both S16 conformance suites pass.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

`import './circular_import.ls'` at the top of a script neither imports nor errors: the quoted-module branch at `lambda/runtime/build_ast.cpp:13179` only acts when `node->alias` is set, so the script runs as if the line were absent (it printed `42`). S16.9.8 gives the relative form `import .circular_import`, which does detect the cycle (E217, now asserted by `NegativeScriptTest.SelfImportIsCircularE217`). The unaliased quoted form should be rejected or resolved, not dropped.

</details>

<a id="lr07-69"></a>

## LR07-69 · Builtin references have no boxed dynamic call

**Fixed 2026-12-23 (D7.2.1, D7.3.1).** Boxed builtin references carry
registry metadata and invoke the same native ABI adapter as direct
interpreter calls. The three tiers pass the fixed-arity and raw-result
checks. The print fixture exercises the registered variadic adapter.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

`let f = crypto.open; f(key, ciphertext, context)` reports E229
`fn_call_into: function does not publish a Core boxed dynamic-call entry`.
Direct `crypto.open(...)` calls work. This is the existing general builtin
reference boundary, not an AES-GCM defect: `to_sys_fn_named` in
`lambda/runtime/lambda-eval.cpp` deliberately marks heterogeneous native
function pointers as `FN_ENTRY_ABI_FOREIGN` and identity/name-only;
`lambda_dynamic_call` rejects that ABI before invocation. The interpreter and
MVP both construct those same reference values. D7.2.1/D7.3 describe the boxed
dynamic-call target; a general builtin adapter remains missing.

Evidence: `temp/sync-local/native-first-class.ls` and
`temp/sync-local/native-first-class-jit.log` from the standalone native probe. The two dynamic-reference assertions are excluded from the direct
API fixture's qualification scope, and the failure is retained here rather than
adding a per-crypto ABI exception. The sync implementation calls native APIs
directly and does not depend on this missing general adapter. No runtime fix,
golden reinterpretation or formal-spec change is claimed for LR07-69.

</details>

<a id="lr13-3"></a>

## LR13-3 · Fragile schema root selection

**Fixed 2026-12-23 (D8.1.1, S11.4.6v4).** Root selection uses
declarations from the current schema AST. An explicit name wins,
followed by `Document` and then the last declared type. The shipped
HTML schema declares its root and the CLI uses dynamically sized paths.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

The schema root type is chosen by raw text-scanning of the schema source plus a
hard-coded filename map, with fixed `char cwd_path[1024]`-class path buffers
that truncate (`ast_validate.cpp:324`ff).

</details>

<a id="lr02-38"></a>

## LR02-38 · Failed AST dump leaked diagnostics

**Fixed 2026-12-23 (D5.2.5, S7.4.4).** The AST dump now initializes
and releases the compiler’s diagnostic list. Allocation tracking
confirmed a clean shutdown for both rejected view and import inputs.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

## Failed AST-dump cleanup after a rejected view initializer — 2026-11-12

<a id="lr02-38"></a>**LR02-38 · Failed `--emit-ast-dump` retains native system allocations · OPEN**

**Observed:** on Lambda `3ffe3477a` plus the sync demo, this standalone fixture
under `temp/sync-demo/invalid-view.ls` reproduces the shutdown report:

```lambda
fn failing() any^ => raise error("invalid initializer")
view <sample_app> state st:failing()^, worker:null { <body> }
apply(<sample_app>)
```

Run `./lambda.exe --no-log --emit-ast-dump temp/sync-demo/invalid-view.ls`.
AST construction correctly fails, but memtrack then reports **four system
allocations / 441 bytes** still live. The original imported sync-window variant
reported four allocations / 543 bytes. Ordinary script execution diagnoses
E208/E228; the AST-dump path only prints the generic construction failure before
the leak report. Expected: release inspection/diagnostic resources on failure.

Production front end: **D8.1.1**. The allocation owner and cause are
**unconfirmed**. This does not block valid sync demo execution or qualification;
no compiler workaround or diagnostic suppression was added. Evidence:
`temp/sync-demo/invalid-view.log`, `invalid-view-run.log`, `ui-ast.log`.

**Rechecked 2026-11-13:** `e5d5e848e` plus the LAN event work also leaks on
a rejected imported module without a view. `_invalid_module.ls` contains
`pub pn invalid() { if (true) return 1 }`; `_invalid_import.ls` imports it.
Running `./lambda.exe --no-log --emit-ast-dump temp/sync-lan-events/_invalid_import.ls`
correctly rejects the unbraced return with E100, then reports **two system
allocations / 262 bytes**. Evidence: `temp/sync-lan-events/invalid-ast-cleanup.log`.
This broadens the reproduction; allocation ownership/cause remain unconfirmed.
Valid LAN execution and qualification are not blocked.

</details>

<a id="http-url-diagnostics"></a>

## HTTP diagnostics exposed signed URL queries

**Fixed 2026-12-23 (D11.1.2).** The Input resolver, HTTP provider,
cache, and Lambda callers use the shared redacted URL label. A failed
local fetch retained the host and path in its diagnostic and omitted
the dummy query marker from the error and debug log.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

## HTTP debug/error logs can expose signed URL queries — 2026-11-17

**Status:** Open; the trusted local S3 integration avoids capability URLs in
HTTP requests. Remote-function clients still pass presigned URLs to `io.fetch`.
The input target logger's `rdb_redact_uri` masks password fields but not arbitrary
query credentials, and `fetch_error` can include the full URL. Signed S3 query
parameters can therefore appear in debug/error logs. Fix requires a shared URL
redaction policy across the Lambda and lambda-input owners; it is not resolved
by changing the logging configuration (D11.1.2). Never copy credentials or
signed URLs into issue evidence.

</details>

<a id="midtown-jit-building-styles"></a>

## JIT tier picked different Midtown building styles

**Fixed 2026-12-23 (S1.6, SI3v2, D6.2.3).** Compact code now keeps
a captured value’s original register live. Later scalar results can
no longer overwrite an earlier argument or field’s payload. The
original Midtown golden passes on interpreter, AUTO, and eager JIT.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

## JIT tier picks different Midtown building styles — 2026-11-16

<a id="midtown-jit-building-styles"></a>

**Status:** OPEN, found while extending the Midtown golden. Tier agreement
**SI3v2** (type inference: tiers agree) and **D8.3.1** (tiered execution).

`test/lambda/scene3d/midtown.ls` prints `styles: [18, 20, 30, 45]` under the
default runner and `[15, 18, 41, 39]` with `LAMBDA_EXEC_BACKEND=jit`; every
other value in the golden, including building count and the tallest tower,
agrees. The committed city module (base `315915449`) shows the same split, so
this predates the open-road work. Isolated probes agree across tiers:
`rng.key`/`derive`/`unit`/`below`/`between`, a copy of `mod_city.pick_style`,
`rng.derive(k, [i, j])` with indices from a two-binding comprehension, and a
u64 key passed through a function with a default parameter. The divergence
therefore sits in the city's composition of these (`block_buildings` →
`parcel` → `building` → `pick_style`), not in the primitives. Repro:
`temp/openroad/style_jit.ls` prints the first twelve buildings' styles.

</details>

<a id="tex-imported-record-type"></a>

## Imported type bindings in record fields

**Closed after recheck on 2026-12-23 (S11.1.6v3, S11.4.8v2).**
The original reader import and record declaration compile on both
tiers. A separate probe also constructs and reads the declared field.
[Implementation and verification](impl/Lambda_Impl_Ledger_Followup_2026-12-23.md).

<details>
<summary>Original report</summary>

### Imported type bindings in record fields — OPEN compiler issue

<a id="tex-imported-record-type"></a>

**Found 2026-11-17, extending the TeX reader refactor.** An imported type
bound locally works in a function annotation but fails as a record field type:

```lambda
import reader: lambda.doc.latex.tex_engine.reader
let Reader = reader.Reader;
type Box = {source: Reader}
```

The host reports E204 `unknown type 'Reader'` at the field. This prevents a
stream contract from directly embedding the exported reader type, despite the
local binding convention documented by `doc/Lambda_Modules.md`. Type
annotations should resolve the same visible type binding (S11.1.6v3,
S11.4.8v2); the intended reader return contract remains S11.4.2v3. No new
semantics ruling is proposed. Diagnose the record-field type-pattern resolver
before extending package types further; do not copy the Reader schema into
other modules. The installed stream uses a map at this particular module
boundary and admits it through the existing reader API, disclosing the
possible validation error in the source-read result. Its own stream, trace,
argument, and read results have named contracts.

Reproduction and diagnostics: `temp/tex-structured/_imported_record_type.ls`
and `imported-record.err`; release host SHA256
`7702e32d4e435af9faa60eaa6ad6d8eefb29efb93a07891d28c73f8b55ead626`.

</details>

<a id="lr09-35"></a>

## LR09-35 — Disk watch can miss the first creation in the Lambda baseline

**Fixed 2026-12-23.** On macOS, `uv_fs_event_start` queues registration on a
separate thread. The stream starts at the current event ID when the queued
registration runs, leaving a gap after `disk.watch` returns. The watch now
starts a per-root FSEvents stream before publishing its handle. Bounded
relative path hints wake the scheduler on its own loop. Coverage loss requests
anchored reconciliation, and closing a watch drains native callbacks before
closing the async handle (S13.3.1v2, D9.3.4, D11.1.2).
[libuv 1.51.0 source](https://github.com/libuv/libuv/blob/v1.51.0/src/unix/fsevents.c).

The original host missed the first creation in 4 of 48 independent runs of
`proc_sync_disk_watch`, matching the failure reported in two 2026-11-18
macOS baseline runs. The fixed host passed 64 Auto, 12 JIT, and 12 interpreter
runs of the same fixture. The overlapping-watch probe passed all 32 runs with
exact child paths before and after closing a second watch. See
`temp/lambda-mir-disk-watch/`.

## PDF roundtrip discovery includes an archive sentinel — 2026-11-12

<a id="lr12-50"></a>

**Fixed 2026-12-12.** The PDF harness registers explicit malformed-input
controls through a sibling `.pdf.reject` diagnostic file (D9.1.1v4 /
D9.1.3v2). Both the archive sentinel and existing LaTeX fixture run through
independent reader rejection and exporter rejection. Each case checks a
missing destination and then preservation of an existing destination. The
archive download fixture and PDF reference bytes retain their hashes.

**Original failure.** `PdfOutputRoundtrip.LoadAndWriteAllPages` recursively admits
`test/lambda/archive/site/docs/tide-table.pdf`, but that file is an intentional
archive/media test sentinel, not a renderable PDF. Its generator
`test/lambda/archive/site/make_media.py:218` writes the literal comment
`fixture: a file, not rendered` and filler bytes. The independent reference
reader returns zero pages before Lambda rendering begins. Preserve this archive
fixture and the rejection coverage for actual malformed PDF input; the discovery
contract needs an owner-side distinction between render corpora and test doubles.
Ownership: **D9.1.1v4 / D9.1.3v2**. This does not block native fragmentation,
but it blocks a fully passing PDF/P7 aggregate. The same failure reproduces with
the original `340ad59` pagination object, with all other objects and flags held
constant. Evidence: `temp/paged-p7-integration/pdf.log`, `pdf-control.xml`,
`pdf-summary.json` and `control/receipt.json`. No fixture, baseline or tolerance
was changed for qualification.

## Scene inner-paint writes skip scene mutation coverage

**Fixed 2026-12-02.** Lambda's DOM-to-Radiant adapter (D9.1.1v4 / D9.1.3v2)
now publishes the scene source epoch along with the viewport-local layer stamp.
The previous release rebuilt the projection on each direct material `color`
write. The retained material replay now verifies that two tint changes update
one consumer each, preserve the projection and GPU bytes, and restore the
original pixels. Repeating an attribute value preserves epoch coverage for the
next write. The SVG referenced-path repaint replay also passed.
[Host adapter](../lambda/module/radiant/event.cpp#L6523) ·
[Scene update design](radiant/Radiant_Design_Scene3D_Update.md)

## GLB format result has an incorrect static type

**Fixed 2026-12-02.** The two-argument `format` registry declared every
successful result as `string`, although GLB formatting returns binary. The
compiler now derives the result from known source and selector types, retaining
a union when the selector is dynamic (**S11.4.9**, **D7.1.3**). The editor's
dynamic markup boundary checks for text. Focused tests pass in all three tiers;
the loopback-enabled Lambda baseline passes 5,231/5,231 and Test262 passes
40,261/40,261. Evidence: `temp/glb-vrm/lambda-baseline-loopback.log` and
`temp/glb-vrm/test262-baseline.log`.

## Exclusive test suites omit progress updates

**Fixed 2026-11-25.** `test_lambda_gtest` took over six minutes to report
all 2,514 cases in the baseline. Its workers kept writing results while the
console showed only the start line. The runner gave the regular pool a
heartbeat and ran exclusive suites in a separate loop without one.

The same scheduler now runs each exclusive suite in a phase of its own.
Heartbeats show elapsed time and the number of cases reported by completed
batches. The runner contract suite passes 90/90. A native run showed the
reported count advance from 0 to 148, 296, and 444 cases. Evidence is under
`temp/lambda-errors-regression/`.

## Carrier conversion death test stalls on Darwin

**Fixed 2026-11-25.** D2.3.5 requires an unsupported carrier conversion to
fail closed. The carrier transition death test reached `abort()` and then
stalled in Darwin's fatal-signal handling. A standalone C `abort()` reproduced
the stall. The test now verifies `SIGABRT` delivery in the Darwin child and
exits from its signal handler. It passes in both GoogleTest death-test modes.

The suite runner also waited for pipe closure after its watchdog killed the
test group. A surviving descendant could keep the pipes open indefinitely.
The timeout now closes the runner's read ends and completes the failed result.
The new contract case reproduced the stall and passes with the fix. All 89
runner contract checks and all 344 runtime cases pass. Evidence is under
`temp/lambda-errors-regression/`.

## Checked store diagnostics lose their message

**Fixed 2026-11-25.** Under **S7.7.6v2**, a rejected checked store reports its
skipped tail and partial-state boundary. `ledger_containment.ls` retained the
expected control flow and emitted a bare `error[E201]`. The shell qualification
reproduced the diagnostic on unmodified `cb10b30bab`; evidence is in
`temp/shell-pipeline/baseline.log`.

The length-aware formatter introduced in `dfd081189f` read zero bytes because
`lambda_report_boundary_failure` supplied the borrowed message without its
length. The producer now supplies both fields. The existing containment case
verifies the complete message in `interp`, `jit`, and `auto`.

<a id="lr09-37"></a>
## LR09-37 — Hot typed error handlers linked an unavailable predicate

**Fixed 2026-11-25.** A hot `^reader.CaptureError` handler was admitted to a
satellite even though its imported constrained-type predicate had no generated
entry in the interpreted dependency. Linking failed with `m46._that_b_1023`
while the TeX verbatim parser ran. The handler must evaluate the predicate in
its declaring module (**S11.4.11**).

The satellite eligibility scan now applies the existing constrained-`is`
restriction to typed handler filters as well (**D8.3.1**). The reader's hot
handler regression passes in auto, interpreter and JIT modes, and the math
rich-text golden that reproduced the link failure passes in auto and interpreter.

<a id="lr09-36"></a>
## LR09-36 — Generic string concatenation changed an existing operand

**Fixed 2026-11-25.** A generic `fn_join` converted operands to strings and
called the ownership-consuming append helper before clearing the result's
buffer flag. If the first operand was a previously published buffer, the
append mutated it. A Script-parsed math command named `sum` became `sum∑`
after rendering on JIT, while the interpreter retained `sum`; the changed
name also broke large-operator layout. The operands must retain their values
under **S10.6.1v3** and **S9.1.2**.

Generic concatenation now uses the shared copy-join with ownership disabled;
the separately proven MIR owner path remains available. A native unit test
checks an existing buffer and the resulting concatenation, and
`test/lambda/math/test_math_script_string_ownership.ls` passes in both tiers.
The JIT regression previously returned `[false, false, false, true]`; after
the fix it returns four true values. The AMS environment golden that exposed the
corruption also passes. Evidence: `temp/latex-retirement/ownership-before-jit.out`,
`temp/latex-retirement/ownership-after-jit.out` and
`temp/latex-retirement/string-native-test.log`.

<a id="interpreter-task-drain-stalls-a-returned-shell-pipeline"></a>
## Interpreter task drain stalls a returned shell pipeline

**Fixed in the working tree, 2026-11-25.** The interpreter drained tasks
before reading the shell stream returned by `main`. Once the final child
filled its stdout pipe, the stdin feeder could no longer finish. The
five-second idle watchdog eventually released the task drain. The
interpreter now consumes the returned stream before draining other
tasks on the same execution thread, matching the MIR completion order
(**S14.3.3–S14.3.6v2**, **D7.5.1**, **D8.3.1v3**).

The 100 MiB mixed chain now takes 0.96 s in auto on the release host,
down from 5.94 s. All three backend settings produced identical output
before the three-second deadline that previously expired in auto. The
shell regression also passed with forced GC. [Benchmark and results](../test/shell/pipe/README.md) · [Implementation checkpoint](impl/Lambda_Impl_Shell_Piping.md#qualification)

<a id="lr12-72"></a>
## LR12-72 — DOM and document-preview seams blocked the split build

**Fixed in the working tree, 2026-11-24.** Lambda's DOM caller requires the
seven-argument mutation interface paired with Radiant `b0a225b`; its document
preview adapter also requires the later Radiant `ad7fdc8`, which contains that
interface. The pinned `f0b739b` had neither. The clean Radiant checkout is now
at `ad7fdc8` and its gitlink remains unstaged. This retains the paired
relational-style invalidation and preview behavior (D9.1.3v2).

The debug and release split builds pass. The unrestricted Lambda baseline
passes 6,128/6,128 tests; its sandboxed run failed on 17 local-service cases,
which all passed in exact unrestricted reruns. Evidence is in
`temp/latex-port-resume/{lambda-baseline-paired,lambda-baseline-unsandboxed,release-build-paired}.log`.

<a id="lr12-70"></a>
## LR12-70 — The JIT declaration optimizer crashes on decomposition

**Fixed 2026-11-24.** Under S16.8.7 and D8.2.6, the adjacent-declaration
optimization applies only to single-binding declarators. A comma decomposition
can occupy the same statement slot. The optimizer read its arity as a
`NameEntry*`, crashing in `mvp_binding` during compilation. Both declaration
kinds are now checked before reading their entries, so decomposition uses
ordinary lowering.

`Tune27FixturesHonorTierSupport` and
`FunctionLocalStateSurvivesCollectionAndPromotion` both pass across all
three tiers. The initial failures are recorded in
`temp/radiant-ten-under-five/lambda-controls/`, and the trace and passing
rerun are in `temp/fix-reported-tests/{gc-backtrace-full,tier-after}.log`.

<a id="lr12-69"></a>
## LR12-69 — Parser-head arrivals trigger an extra load-time cascade

**Fixed 2026-11-21.** Script-to-layout notification follows D9.5.6v2.
`SkipsGlobalCascadeForLoadTimeInlineStyleWrites` reported an incremental cascade
for two inline writes. Resuming the staged parser head added a layout mutation
for nodes the initial cascade had already seen. The host now publishes those
arrivals through the existing mutation-observer hook. Author mutations still
enter the cascade ledger.

The inline-write, class-subtree and no-op class load tests pass. Thirteen
parser preparation replays also pass, including staged observer delivery.
Evidence is in `temp/radiant-test-fixes/inline-style-before.log`,
`inline-style-after.log` and `script-preparation.log`.

<a id="lr12-68"></a>
## LR12-68 — Radiant integration fixtures relied on retired behavior

**Fixed 2026-11-21.** Host integration follows **D9.1.3v2 / D9.5.6v2**.
The document metadata fixture used a bare link to exercise stylesheet
invalidation. After `5c326894b` narrowed this check to stylesheet owners, the
fixture now loads a local stylesheet and checks the preload metadata path as
well. All 201 document tests pass.

The project render fixture `line_clamp_01` now uses `line-clamp` and
`display: flow-root` under **DV6.5**. It passes against the existing image at
1.36% different pixels. The six WPT `baseline-source` cases and
`text-wrap-balance-line-clamp-001` still exercised the retired WebKit CSS and
retained their failing verdicts in this run. D10.1.9 later normalized the syntax
and cleared those failures under [LI-097](<Lib_Input_Issue_Ledger (fixed).md#li-097>).
Evidence is in
`temp/radiant-baseline-build-fix/verified-baseline.log` and `verified-results/`.

<a id="lr12-67"></a>
## LR12-67 — Animation fixture held dead mock elements during teardown

**Fixed 2026-11-21.** Target storage follows **D5.5.1** and the host
test uses the Radiant scheduler through **D9.1.3v2**. On Lambda `0078dd571`,
`AnimationTickTest.CssRestylePreservesImplicitOpacityEndpoint` crashed in
`css_animation_restore_underlying_transform` from the scheduler's fixture
teardown. Its target and style slots belonged to a test-body local that had
already expired. The mock now uses a typed element and retires its effects
while the target and borrowed properties are live. All 187 CSS animation
tests pass. See `temp/radiant-baseline-build-fix/animation-crash.ips` and
`runtime-focused.log`.

<a id="online-form-baseline-20261121"></a>
## Online form layout captures and DOM fixture behavior

**Fixed 2026-11-21.** Declared scripting interfaces follow **D9.5.4 /
D9.5.6v2**, replacement roots follow **D6.3.3**, and capture follows **D10.1.7**.
Round136 and the prior renderer both disagreed with the saved
`option-text-setter` and `input-type-button` frames. Fresh Chromium captures
of the same WPT files through the ordinary extractor give a 22px select in
place of the saved 42px and a hidden button container in place of the saved
63px box. The native layout matches both fresh captures at full agreement.
The form baseline now has 368 passes, 10 accepted partials and zero failures.

Running the original WPT assertions independently also exposed two DOM
errors. `HTMLElement.click()` returned the dispatch boolean, and setting
`option.text` to the empty string left an empty Text child. Click now returns
undefined after dispatch, and the option setter uses the shared text
replacement path for backing storage and child-list changes. The original
fixtures pass all six assertions. The click activation and text-content
goldens pass on AST and MIR. See `forms-browser.log`,
`forms-fresh-comparison.log`, `forms-assertions-verified.log` and
`dom-js-{ast,mir}.log` under `temp/radiant-baseline-build-fix/`.

<a id="lr12-66"></a>
## LR12-66 — Host tests used retired containment and geometry fields

**Status:** FIXED, 2026-11-21. Provider ownership follows **D9.1.3v2** and
fixture storage follows **D5.5.1**. The animation, vector, document and DOM
range tests still used fields moved into `BlockContainmentProp` and optional
`DomFragmentGeometry`. They now attach fixture-owned containment where writes
are needed and use the current read accessors, preserving the assertions.

`make test-radiant-baseline` built all selected executables and entered the
test phase; 19 focused cases passed, including the separately built DOM-range
case. The full run did not pass: LI-095 and LR12-67 caused independent
teardown crashes, layout reported failures, and GUI cases timed out in the
current window-service environment. Evidence: `temp/radiant-baseline-fix.log`.

<a id="lr12-64"></a>
## LR12-64 — Captured Node content accessors and detached CharacterData writes

**Status:** FIXED, 2026-11-19. Prototype publication belongs to
Lambda under **D9.5.4 / D9.5.6v2**; native owners follow **D9.1.1v4 /
D9.1.3v2**, and mutation storage follows **D5.5.1**.

The archived production consent bootstrap probes Node.prototype.nodeValue;
that descriptor is absent, as is textContent. Instance operations alone do
not support libraries capturing the native getters/setters. Publish both
through the existing Jube native-property path, sharing Attr's accessors.
Central dispatch answers null/inert operations for container nodeValue and
Document/DocumentType textContent, without re-entering its prototype getter.

A focused reduction also confirms disconnected Text writes are dropped:
native replacement obtains its allocation document only from ancestors.
The shared DOM caller now passes the registered owner into native replacement
(RI-145), including foreign documents. An owned copy preserves observer
oldValue when the prior generated string is reclaimed. Observer registration
also reuses the same shared document-owner resolver; its previous fallback
pinned a detached foreign Text in the current document and silently rejected
the observation. Comment setters reuse
Input's backing mutation with its registered owner (LI-083). Container
textContent reuses the existing replaceChildren aggregate operation so one
childList record describes removal and insertion.

Four AST/MIR rendering checks fail on the saved current release. Chromium
confirms all38 captured-accessor assertions and both main/foreign detached
writes with their observer oldValues. All21 focused native controls pass, including the four new AST/MIR cases;
two existing DOM CLI fixtures retain their before/after goldens.
No capture frame, script admission, page-specific condition or vendor change.
Evidence: temp/online-visual-round90/. Coda's current live response is an
application /api/initLoad403; no production-page clearance is attributed to
this repair without a successful page comparison.

Two Monese pages clear the major inventory as requalifications of the earlier
inline-script lifecycle repair and current integrated source. This is not
attributed to this new API repair. Browser references and the1000ms request
remain unchanged; inventory125high. No broad baseline is repeated.

The older `dom_text_content_coercion` fixture still expected the pre-fix
behavior from the D9.5.4 Node accessors. The revised fixture checks that
`textContent` and `nodeValue` clear a Text node when assigned `null`, and
that `data` stores the string `"null"`. Both AST and MIR pass.
[DOM Standard](https://dom.spec.whatwg.org/#dom-node-textcontent)


<a id="lr12-62"></a>
## LR12-62 — Interpreter object methods bypassed callable effect bounds

**Status:** FIXED, 2026-11-19. S12.1.6v3 and D7.1.1v4 require effect
admission before dispatch. The interpreter's specialized object-method path
skipped the ordinary call guard. It now uses the same guard as MIR Direct on
the bound method and evaluated arguments before executing the body.

The regression runs a permitted `@clock` method and refuses an `@print`
method from the same clock-only procedure. Interpreter, MIR Direct and AUTO
all returned the expected result without printing under forced GC with heap
poisoning. [Regression](../test/lambda/effect_method_bounds.ls)

<a id="durable-scratch-spool-amplification"></a>
## Scratch spools durably create and unlink transient files — 2026-11-18

**Status:** FIXED, 2026-11-18; guarded scratch creation no longer forces durability before publication. **Owners:**
Lambda's `lambda/runtime/io_disk.cpp::spool_open` adapter and Input's guarded
file API (D9.1.1v4, D9.1.3v2, D11.1.2). No durability ruling changes.

`spool_open` uses `file_anchor_create_regular`, which durably syncs the new empty
file and parent directory, then `file_anchor_remove` syncs its unlink. The spool
is anonymous while being filled; `pn_io_disk_spool_publish` later copies and
durably commits its final pack separately. The durable create API also serves
lock/lease streams, so weakening it globally would be incorrect. The repair adds a
dedicated guarded anonymous scratch-stream API while preserving final publication,
scope ownership, cancellation and filesystem authority checks.

Release sync traces observe 72 spool publications and 639 full-sync calls in
`sync_peer_burst`, and 38 publications / 437 full-sync calls in
`sync_retention_repository`. The source-derived scratch budget is three barriers
per opened spool, not a measured repair speedup. No barrier was bypassed; all
traced tests retain expected output. See the
[diagnosis and acceptance plan](impl/Lambda_Impl_Sync_Test_Performance.md#native-scratch-spool-avoid-durability-before-publication);
evidence: `temp/sync-test-phase2/`.

The guarded scratch API now creates and unlinks transient names without forcing
them to storage. Final pack publication retains its durable barriers. Recovery
cleans only canonical empty scratch names under the SQLite writer lock;
collision, denial, process-kill windows and concurrent-writer cases pass.
The final sync cases and local S3 interrupted-upload recovery also pass.

## Archive index

This archive contains **378 anchored records**, preserving fixed, resolved,
closed and obsolete entries. Records closed by consolidation point to
[LR12-24](Lambda_Issue_Ledger.md#lr12-24). LR03-11, LR07-16, LR07-17 and LR10-7, from the
wrong-value group, were fixed on 2026-09-25 (see the central ledger's
"Wrong-value fix pass — 2026-09-25"), and LR07-21, which that pass found, later the same day.
LR01-17, LR04-9, LR07-41, LR10-13, LR10-18, LR12-10 and LR12-14 moved here on
2026-11-03 after implementation and requalification; their live-ledger notes
retain any separate unresolved residues.
LR07-23 to LR07-27 were found and fixed together by the JIT golden sweep of the same day. LR03-22, LR03-23, LR07-31 and LR13-11 were found and fixed together by the constrained type and `~key` fix pass of the same day. LR03-24 and LR03-25, found by that pass, were fixed on 2026-09-26 by the predicate evaluation pass (S11.4.11). LR07-32 to LR07-36 were found by the subscript probe pass of 2026-09-25/26 and fixed on 2026-09-26 with the S8.2.4v3 implementation; LR07-37, found by the same pass, was ruled and fixed the same day (S10.1.1v2). LR03-30, found by the empty type pass (S11.1.7), was fixed the same day, and so were LR03-31, LR07-38 and LR13-12, found by that fix and by the audit of the day's rulings. LR03-15, LR03-16, LR03-19, LR03-21, LR03-26, LR03-29 and LR07-19 were closed later that day by the type-value fix pass; LR13-12 and LR03-30 had already removed the causes of LR03-15 and LR03-16. LR03-27, LR03-28, LR08-6 and LR11-2 to LR11-4 were closed the same day by the hazard and recursion pass. Also on 2026-09-25, twenty records closed between 2026-09-17 and 2026-09-24 that had stayed in the central ledger were moved here: LR01-14 to LR01-16, LR02-18, LR02-19, LR12-11 to LR12-13, LR12-15 to LR12-23, LR12-26, LR12-29 and LR12-30. §12 was added for them, and LR12-28 moved into it from the end of §11. LR02-20, LR02-24 and LR02-26, C parser gaps, were fixed and moved here the same day. LR02-28, filed and resolved by the S10.1.7 implicit-field ruling the same day, followed. LR03-14 and LR03-18, two symptoms of one range-type defect, followed later that day. LR03-20, which that fix found, was fixed the same day. LR13-10, the element-content check, was fixed by P0 of [the element type plan](<impl/Lambda_Impl_Element_Type_Sharing.md>) the same day. LR05-14 and LR05-15, filed by the string function tuning survey, were fixed by P0 of [its implementation](<impl/Lambda_Impl_String_Func_Tuning.md>) on 2026-09-24. LR10-8, LR10-9, LR10-10 and LR12-25 were fixed by the error containment pass of 2026-09-27 (see the central ledger); LR10-8 by the user's S7.4.6 ruling of the same day. LR12-36, which that pass found, was fixed later the same day. LR09-33, found by the LaTeX Phase IV PGFPlots work, was filed and fixed on 2026-10-07. LR07-47, found by the LaTeX Phase V M8 math test on the JIT tier, was filed and fixed on 2026-10-13. LR01-19 and LR01-20, T0 closure defects found by the M3 work, were filed and fixed the same day. The list/array kind records closed
by [Lambda_List_Fixes (done)](<impl/Lambda_List_Fixes (done).md>) on
2026-09-23 — LR03-12, LR05-9, LR05-10, LR05-11, LR05-12, LR05-13 and LR12-28 — were moved
here with their original IDs, as every central-ledger move is. Duplicate and split records remain separate so their
provenance is not lost. The first sections contain records formerly
interleaved with live entries; §15 preserves the 44 records from the former
resolved/obsolete appendix. LR08-14 moved here from the active ledger on
2026-11-03 after its 2026-10-29 fix and qualification; its original resolution
summary and implementation record are retained below. LR02-35 moved here on
2026-11-03 after S16.10.4 was ruled and implemented.

## Nullable pointer admission lost its scalar tag — 2026-11-17

<a id="tex-nullable-pointer-union-fixed"></a>

**Status: FIXED.** D2.3.5 requires a scalar pointer to regain its scalar tag
when crossing into Item transport. S11.4.6v4 preserves normal admission into
an error/normal union. A present nullable binary pointer passed into
`string | binary` instead crossed as an untagged pointer. Its first byte
could be interpreted as another value kind: `binary(...)` in the callee saw
bool instead of binary. Interpreter execution was correct; forced JIT failed
with or without forced GC. This was exposed by preserving binary input in
the typed MD5/PDF byte contracts.

In `mvp_mir.cpp`'s native-nullable admission shortcut, the emitter replaced
the source contract with the destination before boxing. A heterogeneous union
has no single scalar tag. The present pointer now retains its proven source
base while converting to the destination representation; the joined result
still carries the destination contract. Absence follows the existing checked
boundary path. No runtime check or error receiver was weakened.

`test/lambda/nullable_pointer_union_admission.{ls,txt}` checks binary and
string producers, rejection/recovery of null, and binary conversion through
the union. It passes forced JIT with every-allocation poisoned GC. The
structured TeX contract regression, including binary MD5/escaping, passes
interpreter/JIT/AUTO with default and forced GC. Broader qualification is in
[the structured-contract checkpoint](impl/Lambda_Impl_Tex_Structured_Contracts.md).

## Open record admission erased overwritten extra fields — 2026-11-17

<a id="tex-open-record-extra-storage-fixed"></a>

**Status: FIXED.** Under S11.4.6v4, open record admission must preserve extra
fields; D3.4.6 makes the physical lane descriptor authoritative and D4.2.5
requires correct record reification. With `type Core = {core:int}`, returning
`{*:value,extra:"same"}` as Core when `value.extra` was initially null instead
returned `extra:null`, on interpreter and JIT. The source map retained its
updated field until it crossed the named boundary. This broke TeX sequence
comparator results when `step` gained its structured State return contract.

Admission relayout decoded the live Item correctly but stored it through
`map_field_store(..., LMD_TYPE_NULL)`, which writes null. Constructor null
recipes deliberately use an Item lane that can retain later values. The
runtime now shares a descriptor-based field writer between relayout and
mutable deep-copy storage: native nullable lanes use their lane writer,
`LANE_STORAGE_ITEM` copies the complete Item, and other lanes use the ordinary
field store. Shaped error stores also preserve the complete error Item,
including its message payload (S7.4.4), instead of writing a null word.
No TeX-specific field exception or schema padding was retained.

`test/lambda/open_record_extra_overwrite.{ls,txt}` checks string, integer, error-payload and
nested-map extras and preservation of the original snapshot. It and the new
TeX structured-contract golden pass interpreter/JIT/AUTO with default and
every-allocation poisoned GC (12 checks). The reduced sequence sort returns
`a,b,c` with the State contract enabled. Broader qualification is recorded in
[the structured-contract checkpoint](impl/Lambda_Impl_Tex_Structured_Contracts.md).

## Constrained error unions rejected by `raise` — 2026-11-17

<a id="reader-constrained-error-return-fixed"></a>

**Status:** FIXED; input and Test262 baselines pass, Lambda baseline has
unrelated remaining failures described below.

A function returning `int | CaptureError`, where `CaptureError` was a
constrained `error`, incorrectly raised E312. The shared core's
`lambda_type_accepts_error` did not follow constrained bases; the compiler's
static boundary also unwrapped only one constraint layer. The core walk now
recurses through constrained bases and compiler admission unwraps every layer.
The reader again declares its capture error constraint.

A constrained error arm also prevented `float | CaptureError` from selecting
the normal float admission: an int success retained its int tag. Subtype
analysis now proves a constrained source is contained by its base, so normal
admission removes the error arm and preserves float conversion (S11.4.6v4).
For a constrained `error | null` base, normal-arm extraction also follows the
base and retains null rather than retaining the error alternative.
The MIR planner now includes the emitter's possible normal-arm check in
return effects, avoiding E501 for both implicit and explicit nullable
constrained-error returns (D8.3.1, D6.3.2).

A filtered handler followed by propagation also produced an `error & error`
outcome that static return admission rejected. Under S10.1.1v5, an
intersection is contained by either arm; admission now uses an arm that
already proves the complete target, without inventing proof for other cases.

S11.4.2v3 permits particular error unions. S11.4.6v4 currently enforces only
constrained bases at admission: both matching and non-matching error values
cross the return boundary, while a filtered handler checks its predicate.
This is the existing formal rule, not full predicate enforcement at return.
The reader's boundary handler therefore still handles the broad error channel.

The paired `constrained_error_return` golden covers a direct return, relay,
nested alias, normal and nullable float conversion, nullable return relays,
typed filtered propagation and matching/non-matching filtered handlers in
interpreter, JIT and AUTO, including forced/poisoned GC on every allocation.
Core metadata checks, six reader contract/GC runs, 18 adjacent focused checks
and all 285 LaTeX compile checks pass. The input baseline passes 5,312 tests
in 109 suites with three skipped cases. The Lambda baseline reports 7,236/7,239: the PDF native suite
aborted and is counted as one failed suite, while the editor assertion and
unavailable WebRTC account for the other two failures. Its script suite is
2,445/2,446, MIR emission 595/595 and MIR GC stress 368/368. Test262 passes
40,261/40,261. Nine focused release checks pass across interpreter, JIT and
AUTO, including forced/poisoned GC; the pinned release SHA256 is
7702e32d4e435af9faa60eaa6ad6d8eefb29efb93a07891d28c73f8b55ead626.
Evidence is in `temp/capture-error/`. The shared-core fix belongs
to lambda-input under D9.1.1v4 and D9.1.3v2.

## Online DOM collection iterators — 2026-11-13

<a id="dom-collection-iterators"></a>

**Status:** FIXED. The shared JavaScript operation contract is **D8.4.4**;
callable identity and virtual carriers follow **D7.2.2 / D9.5.5**.

Lattice customers and blog called `qualified.docking.init` from their authored
inline scripts. Both had zero large-script admission skips but threw
`TypeError: object is not iterable`. The saved docking bundle enumerates
`Array.from(element.style)`. A reduced for-of over CSSStyleDeclaration reached
`js_get_iterator_impl` with carrier type VMAP21, which its property fallback
did not admit. DOM interface setup installed a callback that called GetIterator
on the receiver again. VARRAY's fast path masked this for direct collections;
a proxy re-entered the same factory until a RangeError.

Chromium confirms that HTMLCollection, NodeList, NamedNodeMap, DOMTokenList,
StyleSheetList, CSSRuleList and CSSStyleDeclaration all expose the identical
`Array.prototype.values` function as their value iterator. Lambda now installs
that existing realm intrinsic. It already supports generic deferred/live
LengthOfArrayLike and indexed reads, so no second iterator algorithm or new
array conversion path is added. Window may not have published Array yet when
AST binds DOM interfaces; the existing intrinsic-prototype helper supplies the
canonical identity at that point. Precise roots retain the method and prototype
through installation. No source-pattern, page-specific or timing fix is used.

`test/ui/dom/collection_iterators` improves from 0/10 to 10/10 assertions in
AUTO, AST and MIR: canonical identity, generic receiver, inline/rule style
iteration, live mutation, permanent exhaustion and proxy branded TypeError.
`test/js/array_iterator_generic.js` adds 27 controls for the existing shared
array implementation, including abrupt length/index reads and deferral. These
array controls already pass before the repair; they verify reuse, not a new
array fix. Independent Chromium agrees on all 37 controls. The unchanged saved
Qualified bundle/init throws before and prints QUALIFIED_INIT_COMPLETE after.
Both live Lattice captures load within the unchanged 150s budget with the
iterator exception absent. Their major visual difference is retained.

Qualification: 575 AST baseline cases, 120 focused MVP iterator/array/collection
cases, 69 CLI rendering/comparison cases, 13 DOM UI fixtures/103 assertions,
630 recorded JavaScript layout cases and 16 static layout suites (4,979 passes,
295 recorded partials, zero regressions). The host pin and source evidence are
under `temp/online-visual-round15/`. Capture virtual time, browser references,
URL admission and failure deadlines remain unchanged (**D10.1.7**). A first
Window.Array lookup candidate failed AST setup and was corrected before this
qualification; invalid helper/category invocations are labeled in the checkpoint.

## 1. Compilation pipeline, CLI & REPL (LR01)

<a id="lr01-17"></a>**LR01-17 · The interpreter tier rejected task handles (S13.3.1v2, D8.3.2) · RESOLVED 2026-11-03 (found 2026-09-22)**

**Resolution:** The October runtime-async implementation superseded this report. Requalification
covered all 35 executable concurrency/async regressions on interp, AUTO and JIT,
plain and forced/poisoned GC: **210/210 passed**, including the three procedural
async fixtures named below. No new async ruling or tier fallback was introduced.
[Qualification](<impl/Lambda_Impl_Place_Borrow_Views (done).md>).

<details><summary>Original report and investigation (historical)</summary>

Thirteen `test/lambda/conc/*` scripts and three `proc/*` async scripts
(`proc_async_partial_item_gc`, `proc_local_error_destructure_async`,
`wide_scalar_across_await`) pass with `LAMBDA_EXEC_BACKEND=jit`. They fail with
`LAMBDA_EXEC_BACKEND=interp` and under `auto`, which starts them in the interpreter.
`conc/start_wait` reports `error[E312]: invalid task handle`. This is
pre-existing: the pre-P1 binary fails identically on `interp` and `auto`.
Either the interpreter must run S13 tasks, or `auto` must not admit a script
that starts one.

</details>

<a id="lr01-7"></a>**LR01-7 · Stateless REPL re-execution is O(n²) · FIXED 2026-10-06**
The whole `repl_history` StrBuf (`main.cpp:785`) is re-transpiled and re-run
every turn, with error rollback implemented as a raw byte-truncate
(`main.cpp:882`–`893`). Any non-idempotent side effect repeats each turn.

Fixed 2026-10-06 (D8.3.6, S16.7.4): the REPL is one persistent T0 session that executes only the new entry and rolls back a failed one; see `vibe/Lambda_Design_Repl_Interp.md` §8 and `LambdaReplSessionTests`.

<a id="lr01-18"></a>**LR01-18 · The REPL echoes `null` after a declaration-only entry · FIXED 2026-10-06 (found 2026-09-30, site snippet pass)**
Piped into `lambda`, the entries `let x = 1` then `x` print `null` then `1`, and `1 + 2`, `let x = 1`, `x` print `3`, `null`, `1`. A script holding only declarations prints `null`, since its root is `null` (S2.5.4v2), but the script `1 + 2; let x = 1` prints only `3`, so the second echo is the REPL's own. `run_repl` (`lambda/main.cpp:1094`) re-runs the whole history each turn and prints the part of the root's output that is new (`:1235`–`:1266`); the path that turns an output that did not grow into `null` is not traced yet. No S# or D# ruling says what a REPL entry echoes; S16.2.3v3 covers only how entries are separated. The website's quickstart REPL sample avoids a `let` for this reason.
Fixed 2026-10-06 by S16.7.4: an entry whose top-level items are all declarations or statements echoes nothing; any other entry echoes its value, `null` included. `declaration_only_entry_echoes_nothing` covers it.

<a id="lr01-r12"></a>**LR01-R12 · `g_template_registry` was a process-global registry · RESOLVED 2026-09-13**
The runtime-globals migration in `46a2c9ee72` moved the registry into
`EvalContext::template_registry`. `template_registry_current_slot()` now resolves
the active TLS-bound context slot, while `g_template_registry` is only the
compatibility macro `(*template_registry_current_slot())`; destruction clears
the active context slot. This removes cross-isolate template visibility and
collision.

Current source confirms there is no process-global registry pointer. The focused
concurrency coverage is present, but its module-state test currently stops at a
separate `module-key-link: name allocation failed for property key 4` in
`chart/vega.ls`; that failure does not restore a global registry and remains an
independent open issue.

<a id="lr01-8"></a>**LR01-8 · `init_module_import` pointer-walk is layout-coupled · RESOLVED 2026-09-05**
`init_module_import` was unreachable legacy C2MIR glue: no MIR Direct path
called it, while the live importer links individual symbols and immutable module
layout records. Removing the dead `uint8_t*` field walk removes its unguarded
`Mod` layout contract outright, consistent with the single MIR Direct pipeline
in **D8.2.5**. Existing paired-loop and module fixtures still pass after the
removal.

<a id="lr01-14"></a>**LR01-14 · A rebuilt `lang-python` module bound `_map_read_field` by its C name · FIXED 2026-09-22**
`py_runtime.h` included `lambda-data.hpp` inside its own `extern "C"` block,
so that header's C++ declarations took C linkage in the Python module alone.
Once 22911fb88 (2026-09-18) declared `_map_read_field` there, a freshly built
`lang-python.dylib` imported `__map_read_field`, which `lambda.exe` does not
export (`-undefined dynamic_lookup` bound it to null), and the first class
definition crashed (`test_py_gtest` 13 of 43 at SIGSEGV; the dylib in use had
been built before that commit, which hid it). The header now includes
`lambda-data.hpp` first, outside the block, and the rebuilt module imports
the C++ name: `test_py_gtest` 39 of 43. The remaining four fail identically
on a clean build of upstream HEAD `bb3909e36` with the same header fix:
`test_py_advanced_oop` prints `[]` for its plugin registry
("py-call-into: unsupported MIR public function dispatch"), and
`test_py_import`, `test_py_packages`, `test_py_pkg_simple` crash on import.

<a id="lr01-15"></a>**LR01-15 · `test-batch` reset the heap under an in-flight satellite compile · FIXED 2026-09-22**
After each script, `test-batch` calls `runtime_reset_heap` and only then
`runtime_teardown_batch_scripts`, which is where a script's satellite queue
was retired and awaited. A worker still lowering the finished script
(`interp_satellite_compile_job`) read types the reset had freed and crashed in
`find_shape_field_by_name` (SIGSEGV at 0x7), killing every later script in
that batch. `run mutation_limits.ls` followed by `nesting_limits.ls` crashed
3 of 10 runs on the pre-rebase HEAD, 0 of 10 on `bb3909e36`, and 7 of 10 with
P1 of the list fixes (timing), taking out 41 of 105 `test_lambda_std_gtest`
cases. `runtime_reset_heap` now quiesces satellite workers first, as
`runtime_cleanup` already did (see [LR01-13](Lambda_Issue_Ledger.md#lr01-13)): 0 of 10, and the std
suite passes 105 of 105 in three runs.

<a id="lr01-16"></a>**LR01-16 · The `auto` tier's output changed from run to run · FIXED 2026-09-22**
Seventeen `test-lambda-baseline` scripts passed with `LAMBDA_TIER=jit` and with
`LAMBDA_TIER=interp`, three runs each, but failed nondeterministically under the
default `auto` tier. `editor/commands_basic` differed from its golden by 58, 15
and 51 lines in three runs, and `graphviz/parser` sometimes passed. The
affected scripts:
- `dom_edit_protocol`;
- eight `editor/*` scripts (`commands_basic`, `dom_adapter`,
  `drawing_block_integration`, `editor_api_basic`, `input_intent_basic`,
  `list_autoformat`, `multi_node_delete`, `paste_basic`);
- six `graph/*` scripts (`graphviz/formatter`, `ordering_groups`, `parser`,
  `route_classes`, `suite`, `structurizr/reference_semantics`);
- two `pdf/*` scripts (`phase1_multipage`, `phase8_invoice_fixtures`).

Other symptoms had the same cause:
- The MathLive markup gate passed 279–485 of 921 cases under `auto`.
- `graph/mermaid/scene_render` lost an edge in some runs.
- `gc_shape_any_lane.ls` reported `nodes: 2` under forced GC, where forced GC
  only shifted the timing.

The pre-P1 binary already failed this way.

**Root cause.** A satellite image reads member names through its own suffix of
the module slab's property-key table: `lambda_module_name_id_at(state, base +
i)`. The base was an immediate taken while compiling,
`lambda_module_state_property_key_count()` on the pool worker. That
thread-local read saw no runtime and returned 0. Publication
(`lambda_module_state_prepare_layout`) then treated any count other than the
base as "suffix already linked" and appended nothing. So the first image to
publish owned the table, and every later image resolved its names through the
first one's keys. In the reduced repro, `ensure` read `st.nodes` as `st.id`
(`null`) and rebuilt the list. An image that did not use any other image's
keys stayed correct, which is why publication timing picked the failures.
Each tier alone was correct because only `auto` publishes worker images.

**Fix** (D8.3.4, D8.3.5):
- The base is placed at publication and recorded in the layout's new
  `property_key_base` cell.
- Generated satellite code loads it from its own `_sat_N_layout`, so the
  worker reads no receiving-runtime state.
- Publication links by content: a slab that already holds the image's key IDs
  at the recorded base keeps them; otherwise the suffix is appended and its
  base recorded.

**Results.** All 17 scripts and mermaid pass 3 of 3 under `auto`. MathLive
passes 921/921 on `auto` in three runs, and its `baseline.txt` is raised from
206 to 921 cases. A new test hook, `LAMBDA_SATELLITE_SYNC=1`, publishes at the
promoting call. With it, `test/lambda/satellite_property_keys.ls` and
`gc_shape_any_lane.ls` fail deterministically on the old code and pass on the
fix, at `LAMBDA_JIT_THRESHOLD` 1 and 5
(`LambdaTierParityTests.SatellitePublicationKeepsPropertyKeys`). After the fix, `test-lambda-baseline` keeps
only failures that predate it, the UI baseline suite passes 119/119, and the
UI DOM suite passes 127/127. That includes `codemirror_type`,
`pkg_context_menu`, `pkg_focus_policy` and `pkg_keyboard_activation`, which
failed in the earlier colour-work run and had been filed as pre-existing.

<a id="lr01-19"></a>**LR01-19 · T0: a closure made in a module-level comprehension read the loop variable's module slot, not its snapshot (D7.2.3) · FIXED 2026-10-13 (found the same day, by the LaTeX Phase V M3 soul settings)**
`let fs = [for (k in ["a", "b", "c"]) (x) => k ++ x]` called as `fs[0]("1")` answered `"c1"` on T0 and `"a1"` on the JIT. Inside a function both tiers were right. A module-level comprehension's variable has a module slot, and `interp_read_binding_at_capture_slot` tried module storage before the closure's capture slots, so the body read the live slot, which holds the loop's last value. `lambda.latex`'s package tables are module-level comprehensions of closures, so every soul color setting was recorded under the last key. **Fix:** a capture of the current function reads its snapshot first. Captures never name a true module global, because `is_global_entry` excludes them from capture analysis. Covered by `test/lambda/closure_capture_comprehension.ls`, pinned on interp, jit and auto in `kTune27TierParity`.

<a id="lr01-20"></a>**LR01-20 · T0: a let-list whose value is a function literal answered null · FIXED 2026-10-13 (found the same day, while narrowing LR01-19)**
`(let a = 1, (x) => x + a)` was `null` on T0 and the function on the JIT. `eval_list` set every `is_declaration_node` item apart, and that predicate includes `AST_NODE_FUNC_EXPR`. A let-list keeps its declarations in `declare`, so each item is a value, as `emit_list_value` treats them. **Fix:** only a plain list sets declaration items apart. Covered by the same fixture.


## 2. Parsing & AST construction (LR02)

<a id="lr02-35"></a>**LR02-35 · An unknown name compiled and evaluated to a bare `error` (S16.10.4) · FIXED 2026-11-03 (found 2026-10-07, std test triage)**

**Original report:** `nosuchname` and calls to retired names compiled, then
evaluated to `error` (code 318, message "Error", no detail) with status 0 under
`test-batch`; the JIT reported E212 instead. `build_identifier_syntax` typed
unresolved identifiers `any`, and no later step rejected them. Undefined-name
tests were parked while their policy was unruled.

**Resolution:** S16.10.4 requires compile-time rejection. After resolution
and deferred binding, unknown value reads report E202 and bare calls E203,
including under `--static-warning`. The parked tests now run as negative
fixtures; batch status, REPL rollback, builtin pipes, imports, path schemes,
implicit fields and join bindings are covered. The Lambda/input baseline
passed 8,704/8,712 in the sandbox; all eight denied listener cases passed with
loopback access. [Implementation and qualification](<impl/Lambda_Impl_Unresolved_Names (done).md>).

<a id="lr02-32"></a>**LR02-32 · An inline element pattern in a subscript is built as an element value, so `e[<p>]` is `null` (S8.2.4v3) · FIXED 2026-10-29 (found 2026-09-30, site snippet pass)**

**Original report (retained):**

S8.2.4v3 gives `doc[<title>]` as the lone-match idiom of the type-key subscript. With `let x = <div <p "x"> <span "y">>`, `x[<p>]` and `x[<span>]` are `null` on both tiers, while `x?<p>`, `x[element]`, and `type P = <p>` then `x[P]` all answer `<p "x">`. The query forms read their operand as a type: `?` and `.?` call `parse_primary_type_slot` (`lambda/runtime/parser/lambda_parser.c:928`, used at `:1943`). A subscript parses its items as expressions (`parser_parse_postfix_delimited_into`, `:1848`), so `<p>` is an element literal and the key never reaches `fn_child_query` (`lambda/runtime/lambda-eval.cpp:4627`), which handles elements correctly. The ruling's XPath example `html[table][tr][td]` spells its keys as bare names, and `x[p]` is `null` as well because `p` is an unbound name; whether a bare tag name is a key needs a ruling. The website's query samples use `?` meanwhile (`html?<div>?<a>`).
Parked test: `test/std/boundary/_query_depth.ls` (2026-10-07).

**Fixed 2026-10-29 (S8.2.4v3).** Subscript items starting with `<` use the existing primary-type-slot parser. Inline element keys now reach the same child-query path as named types. `ledger_inline_element_query.ls` passes on interp, auto and jit, including forced/poisoned GC. Bare unbound tag-name policy still needs its separate ruling.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr02-33"></a>**LR02-33 · A system function called with an arity it lacks compiles, then fails or answers wrongly at run time · FIXED 2026-10-29 (found 2026-09-30, site snippet pass)**

**Original report (retained):**

`range(0, 10)` fails on T0 with "interp: call target is not a function (type 24)" and on the JIT with E212 "fn_call2: cannot call non-function value", since `range` has only a three-argument row. `sort(1, 2, 3)` is E212 on the JIT after "mir: undefined variable 'sort'", and `len(1, 2)` answers `0` on both tiers. `--dry-run` diagnoses none of them, while a user function called with too many arguments is E206 at compile time. `get_sys_func_info` (`lambda/runtime/build_ast.cpp:459`) returns `NULL` when no `(name, arity)` row matches, and `resolve_call_body` (`:9573`) then lowers a generic call of whatever the name binds: the base type `range`, or nothing. S12.3.6 makes the registry's `(name, arity)` keying a dispatch optimization, never a language rule, and S12.3.4 reserves run-time arity checks for `call(f, args)`. No ruling names the diagnostic for a direct builtin call; E206, the user-function precedent, is the natural one.

**Fixed 2026-10-29 (S12.3.4 / S12.3.6).** Known builtin names without a matching arity are rejected as E206 during AST construction, including pre-resolved singleton rows, qualified exports and pipe injection. User/module shadows and the existing S10.1.1v4 set-operand fold remain valid. Five negative fixtures and `ledger_builtin_shadow.ls` cover the rejection and positive controls. No new builtin overload is added.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr02-34"></a>**LR02-34 · An arrow written as a statement in a block or list is dropped, so `{ let c = 1; (x) => c }` is `null` (S2.5.3, S2.5.4v2, S16.6.7v2) · FIXED 2026-10-28 (found 2026-10-07, std test triage)**
An arrow is an expression (S16.6.7v2), so it is the value of a block or a list item like any other expression. `is_declaration_node()` (`lambda/runtime/ast.hpp:973`) lists `AST_NODE_FUNC_EXPR` beside the declaration forms, and the block-value scan at `lambda/runtime/ast.hpp:1026` skips declarations, so the arrow is dropped on both tiers: `let f = { let c = 10; (x) => c + x }` binds `null`, and `(1, (x) => x)` prints `1`. Binding the arrow with `let` and ending the block with that name works. Parked test: `test/std/core/statements/_closures.ls`.

**Resolution (2026-10-28).** S2.5.3; S2.5.4v2; S16.6.7v2: anonymous arrows are values, while named definitions remain declarations. The std closures fixture is active. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr02-29"></a>**LR02-29 · A `~`-free non-callable `|>` body is not a type error, and the tiers disagree at run time (S10.1.2v4) · FIXED 2026-10-28 (found 2026-09-25)**
S10.1.2v4 reads a `|>` body with no free `~` as whole-value application, and says "a `~`-free non-callable body is a type error." Neither front end checks it. At run time the tiers disagree: T0 fails the script with "interp: pipe target is not callable", while the JIT returns the body's value and drops the piped operand.
- `[1, 2] |> 50` fails on T0 and is `50` on the JIT.
- `[1, 2] |> match (5) { case int: ~ * 10 default: 0 }` fails on T0 and is `50` on the JIT. Until S10.1.7v2 (2026-09-25) this was a mapping, `[50, 50]`, because [LR02-5](<Lambda_Issue_Ledger (fixed).md#lr02-5>) counted an arm's `~` as free in the pipe body. It no longer does: the arm binds that `~`.

The check belongs in `resolve_binary` (`build_ast.cpp`), which already inspects a `~`-free body for `direct_promote_bare_pipe_sysfunc`: a body whose static type cannot be called is the S10.1.2v4 type error. An `any` body stays a run-time check, and there the JIT should fail as T0 does rather than return the body.

**Resolution (2026-10-28).** S10.1.2v4: a statically non-callable target is E312; an unknown target receives the same rich E212 on both tiers. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr02-30"></a>**LR02-30 · The type-pattern parser takes only int, float, string, symbol and bool literals (S11.1.1v3, S10.1.1v2) · FIXED 2026-10-28 (found 2026-09-26, auditing S10.1.1v2)**
A datetime (`t'2025-01-01'`), binary (`b'\xDEAD'`), decimal (`1.5m`), suffixed (`5u8`, `9n`) or negative (`-3`) literal in type position is E103 "invalid type pattern" (or E100 for `-3`), on both tiers. S11.1.1v3 lets a type position hold any value, and since S10.1.1v2 the expression form means the same type: `let t = t'2025-01-01' | 1` is a type admitting that date or 1, while `type T = t'2025-01-01' | 1` does not parse. The expression side builds these literal types at run time (`type_op_literal_type`); the type-pattern parser (`parse_type_pattern.cpp`) lexes literals itself and knows only the five kinds. A fix reads a literal token in type position with the same decoders the value builder uses (`build_lit_*_from_span`). A decimal literal type also needs its payload tracked like the script's other decimal constants.

**Resolution (2026-10-28).** S11.1.1v3: type positions use shared production literal decoders and retain datetime, binary, decimal, suffixed and signed singleton payloads. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr02-31"></a>**LR02-31 · `T^` does not parse in a value position · FIXED 2026-10-28 (found 2026-09-27)**
**S7.4.2** rules `T^` ≡ `T | error` in value positions, and `doc/Lambda_Error_Handling.md` "Error Forms in Parameters and Let Bindings" shows `let result: int^ = may_fail(x)` and `fn process(input: int^) int`. The C parser rejects both: `let x: int^ = r()` is E100 "expected '=' after let binding" and `fn f(a: int^, b: int)` is E100 "expected ')' after parameters". Only a function's return annotation accepts the caret. The E228 migration therefore spelled such bindings `any | error`.

**Resolution (2026-10-28).** S7.4.2: binding/parameter carets build a value-error union while return carets retain their enforcing meaning. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr02-4"></a>**LR02-4 · `AstLoopNode` / `AstNamedNode` layout divergence · RESOLVED 2026-09-05**
`AstLoopNode` deliberately retains its own layout. Its secondary `(key, value)`
binding now uses `AST_NODE_FOR_INDEX`, a named-node-only kind, and the primary
loop binding registers its explicit spelling without an `AstNamedNode` cast.
Capture analysis traverses `AstLoopNode` directly, including join edges. This
keeps the canonical binding identity required by **D8.2.4** typed rather than
depending on coincidental field offsets. `for_at_pairs.ls` and
`for_join_s3b_test.ls` pass on MIR Direct, including forced-GC mode.


<a id="lr02-5"></a>**LR02-5 · `match`-arm `~` references were missed · RESOLVED 2026-08-25**
`has_current_item_ref` (`build_ast.cpp`) walked a match node's scrutinee and
then iterated the arm list with an **empty loop body**, falling through to
`false`. The loop was provably dead code.

**Observable failure:** a pipe never established the current-item context an arm
needed, so

```lambda
xs |> match (1) { case int: (~) * 10
                  default: 0 }        // was: error   now: [10, 10, 10]
```

evaluated to `error`. Only this shape broke — an arm whose enclosing `match`
carries no `~` in its *scrutinee*. `xs |> match (~) { … }` always worked,
because the scrutinee walk detected the reference.

**The arm PATTERN is deliberately not walked.** `doc/Lambda_Expr_Stam.md:961`
rules that `~` inside an arm body is the **matched value**, and a `that`
constraint's `~` is the match subject as well — both rebind, so neither can
consume an enclosing pipe's item. This mirrors the `HANDLER_EXPR` case directly
above, which already models exactly that shadowing.

*Worth recording for the next reader:* the correct result of the repro is
`[10, 10, 10]`, not `[10, 20, 30]`. The scrutinee is the constant `1`, so the
arm's `~` is `1` for every piped item. Reading `~` as the pipe item is the
natural first guess and it is wrong; the docs settle it.

Covered by `test/lambda/match_arm_current_item.ls` on both tiers — five shapes
including the constraint and no-pipe controls, and verified to fail
(`subject_is_const: error`) when the walk is emptied again.

*Reversed 2026-09-25 by S10.1.7v2:* the ruling scopes the current item to its
body, so an arm's `~`, spelled or a bare field name read as `~.name`, is never
free in an enclosing pipe body. A handler's value arm was already treated that
way. `has_current_item_ref` now walks only a match's scrutinee, so
`xs |> match (1) { case int: (~) * 10 }` is whole-value application of a
non-callable value ([LR02-29](<Lambda_Issue_Ledger (fixed).md#lr02-29>)). Counting arm
bodies would also have let an implicit read flip the pipe's mode by binding
state, which S10.1.7v2 forbids. In the fixture, `subject_is_const` became
`outer_restored`, `xs |> (match (1) { … }) + ~`, which maps to `[11, 12, 13]`.
See [LR02-28](#lr02-28).


<a id="lr02-9"></a>**LR02-9 · Binary `&` / `!` type operators rejected in annotation position · RESOLVED 2026-08-25**
Intersection and exclusion evaluated correctly as patterns but were rejected by
a declaration or parameter annotation, with a diagnostic that named the binding
rather than the contract. Both halves are fixed.

**Three defects, not one.** The chain broke in three places, and each had to be
found from the one before:
1. `static_boundary_relation` (`build_ast.cpp`) recognised a binary **target**
   only for `OPERATOR_UNION`; `&`/`!` fell through to the generic tail and were
   rejected outright. This was the actual capability gap.
2. The type-pattern parser lowered a type-level `&` to **`OPERATOR_OR`**
   (`parse_type_pattern.cpp`, with a comment calling it "odd" but reproducing
   it), so even after (1) the annotation carried an operator the boundary
   checker does not treat as a set operation. Normalised to
   `OPERATOR_INTERSECT`, matching expression space and the sibling site in the
   same file; consumers accept `OPERATOR_OR` as the historical spelling.
3. `lambda_type_format_name` rendered only `|`, so an `int & string` contract
   printed as the bare word `type` — the diagnostic half of this entry.

Also widened `promote_type_union_expr` so a type-set operator between two type
values builds a first-class binary type in expression position too.

**Semantics are unchanged and now agree across positions** — `1` is admitted by
`number & int` and by `int ! string`, and rejected by `int & string`, exactly as
`is` reports. The rejection of `let a: int & string = 1` is *correct*: nothing
satisfies that intersection. Diagnostics now read
`cannot initialize 'a' of type int & string with int` and
`argument 1 expected int & string, got int`.

Covered by `test/lambda/type_set_operators.ls` (pattern, alias, inline
annotation and parameter positions, both tiers) and
`test/lambda/negative/semantic/type_set_operator_mismatch.ls` +
`NegativeScriptTest.TypeSetOperatorContractIsNamed`. Closes the implementation
half of **SO9** and the `&`/`!`-unimplemented warning in the string-pattern
design record.


<a id="lr02-14"></a>**LR02-14 · Keyword-as-name handling is a patchwork; S16.10 rules it · RESOLVED 2026-08-27**
Ruled 2026-08-27 as **S16.10** (spec v16.0.0; deliberation and probe table in
`Lambda_Design_Syntax.md` §7.24): keywords never name bindings — the whole
lexer keyword table, E201 at the declaration site, no quoted escape — while
map keys, element tags, attribute names, and `.`-member steps admit keywords.
Divergences to fix:

1. `import edit: …` parses and **every use** fails (`expected a type
   pattern` — the `edit` declaration keyword captures the statement);
   `import 'edit': …` parses and creates an **unreachable binding**
   (`'edit'.x` is silently null). Both must become E201 at the import line.
2. `let if = 1` parses; every use fails (`expected an expression`).
3. **`let type = 1` parses and `type` then silently reads the base type** —
   a silent wrong answer, the priority defect of the cluster.
4. `<if a:1, "x">` is rejected (`expected an element tag`) but is legal
   under S16.10.2 — the tag position must accept keyword words.
5. E201 covers only `last` and must extend to the whole table, in the C
   parser and the Tree-sitter reference grammar alike.

Migration: ~55 keyword-named bindings in `test/` + `lambda/` (offset 12,
group 9, state 8, to 5, by 4, …; breakdown in §7.24); 0 keyword import
aliases.

*Reference-grammar half, 2026-09-24.* Item 5 had landed in C only. The grammar
still took any keyword wherever its parse state had no action for it, so
`let if = 1` and `let a = let b = 2` (as `let a = let`) parsed, and it refused
a data name whose keyword could also start a statement (`{while: 1}`,
`<div if: 1>`). It now declares a tree-sitter `reserved` set (CLI 0.25.10,
ABI 15) holding every capture-real word of Appendix K.1. A reserved word lexes
as its keyword wherever an identifier is expected, so a binding position
rejects it, and `_keyword_name` admits it back in the data-name positions C's
`token_is_key` reads. That retired three per-keyword patches: `_misplaced_let`
with its never-emitted `let_outside_list` external, `_tier3_kw`, and the
S16.6.6 `_expr_body_start` guard (LR02-R8). Corpus differential over 1934
files: 7 files newly rejected, all negative tests. C rejects five of them
(three with E201, two keyword import aliases at parse time). The other two
are runtime tests built on the unnamed `fn (x) { … }`, which C misparses into
a runtime error (LR02-21). 2 files are newly accepted (`keyword_data_names.ls`,
`validator/schema_xml_basic.ls`). The trees of every file both grammars accept
change only in node names, plus comments the retired guard used to swallow. The
work surfaced LR02-21 to LR02-23.


<a id="lr02-15"></a>**LR02-15 · Sys-func shadowing; S12.3.7 rules it user-first · RESOLVED 2026-08-27**
Probes 2026-08-27 (debug build): `fn sum(a) => 99` then `sum([1,2,3])`
compiles, executes on the interpreter tier, prints **no result**, and dies at
teardown (ASan dealloc failure); `fn len` / `fn min` shadows likewise;
unshadowed `sum(x) + len(x)` is fine. Ruled 2026-08-27 as **S12.3.7** (spec
v16.1.0; deliberation in `Lambda_Design_Syntax.md` §7.25): user-first,
module-lexical shadowing with a mandatory compile warning; `pub` export
extends to importers through the explicit import only; a non-callable shadow
is the not-callable error, never builtin fallback; keywords/base-type words
stay un-shadowable (S16.10.1). Implementation: one resolution point in
`build_ast` covering both tiers ("is this name module-bound?" before builtin
registry lookup), the shadow warning, and a regression test for the
crash shape.


<a id="lr02-16"></a>**LR02-16 · `lambda.*` namespace not implemented · RESOLVED 2026-09-08**
Ruled 2026-08-27 as **S17.2.1/S17.2.2** (semantics v16.2.0) and **D9.3.4**
(design v1.38.0); deliberation in `vibe/Lambda_Package.md` §5. Implemented
the complete namespace migration:

1. `lambda.sys.*` resolves directly to the existing system-function registry,
   including the S12.3.7 shadow escape; `lambda.math` and `lambda.io` use the
   same built-in module rows as their bare aliases.
2. `lambda` is barred from binding declarations by the direct lexer’s
   reservation check, yielding E201 while member/data-name positions remain
   available.
3. Shipped packages moved from `lmd/package/` to their `lambda/` roots,
   with typesetting moved specifically to `lambda/doc/math/`; all live imports,
   bridge scripts, tests, and release packaging now use the canonical paths.
4. Regression coverage is in `test/lambda/lambda_namespace.ls` and
   `test/lambda/negative/semantic/lambda_namespace_root.ls`; focused probes
   cover the registry, built-in alias, document package, and reserved-root
   paths. The affected DOM package regressions pass 5/5; `test_lambda_gtest`
   passes 837/837, input passes 2104/2104, MathLive passes 921/921, and
   `make test-lambda-baseline` passes 5075/5075. The previously failing
   `test_js_gtest` case `dom_3d_transform_inline_rect` now passes; additionally,
   `make test262-baseline` passes 40261/40261 with zero regressions.

<a id="lr02-18"></a>**LR02-18 · The Tree-sitter reference grammar has no list literal (S2.5.1v2, S2.5.5v2) · FIXED 2026-09-24**
`grammar.js` `_parenthesized_expr` admits one expression, optionally after
`let` bindings, so `(1, 2)` parses as `ERROR` in the `lambda-cst` verifier's
grammar (checked with `tree-sitter parse`, 2026-09-22); `()` is rejected with
it. The C parser accepts both (`()` since P1 of
[List Fixes](<impl/Lambda_List_Fixes (done).md>)). Neither conformance script
(`test/ts_s16_conformance.sh`, `test/c_s16_conformance.sh`) has a list case,
so the divergence is unguarded. Fix belongs with the grammar work of P5
(`make generate-grammar`), with accept cases for `()`, `(a, b)` and
`(let x = 1, x, 2)` in both scripts.
*Fixed 2026-09-24 (grammar side; C unchanged):* a `list` node takes `()` and
two or more items, each a `let` or an expression in any order; `(x)` stays
the item. An arrow head is now a parameter list only (a GLR fork against the
group, as C's `arrow_head_candidate`), and the scanner no longer starts a
statement at a return type closed by `=>`, since `()` and `(a, b)` share the
arrow's state. That also fixed `(x) int => x` and `(x, y: int) int => x`
(rejected before) and `(1, 2) => 3` (accepted before). Pinned in both scripts'
"list literals (LR02-18)" and "arrow heads are parameter lists" sections.

<a id="lr02-19"></a>**LR02-19 · A let-group kept only its last item; a lone declaration was a value (S2.5.4, S2.5.5v2) · FIXED 2026-09-22**
`direct_let_group` (`build_ast.cpp`) kept one non-declaration item — the
last — so `(let x = 1, x, 2)` was `2` and `(1, let x = 2, x)` was `2`, on
both tiers and on HEAD; both evaluators already build a list from
declarations plus several items, so only the builder was wrong. A group
with a single declaration skipped the let-group path and evaluated the
declarator itself (`(let x = 5)` was `5`), and a block holding a single
declaration took that declaration's type, so `[{ let x = 5 }, 9]` took the
compact int lane and was `[0, 9]` on the interpreter. All three now follow
the ruling: every non-declaration item stays, a declaration-only group or
block is `null` and splices nothing in an item position. No script or
package in the corpus used a multi-item let-group or a lone-declaration
group (instrumented scan, 2026-09-22). Fixture:
`test/lambda/list_declarations.ls`.

<a id="lr02-20"></a>**LR02-20 · The C parser caps list literals, elements, calls and decompositions at 64 items (S2.5.1v2, S2.5.5v2, D8.1.1) · FIXED 2026-09-25 (found 2026-09-24)**
`lambda_parser.c` gathers the children of a flat reduction in fixed
proof-of-concept stack buffers, so it rejects valid source the reference
grammar accepts. `parse_group_or_arrow` (`children[64]`, :1127) fails a
65-item list literal `(0, 1, …, 64)` with E100 "too many grouped expressions
in parser POC"; `parse_element` (`children[64]`, :943) caps attributes plus
the content child (:970, :1010); `parser_parse_postfix_delimited`
(`children[65]`, :1625) caps call arguments and index dimensions (:1631); and
`parse_assignment_clause` (`LambdaToken names[64]`, :1467) caps decomposition
names (:1484). A 65-item array parses, because `parse_array` builds its items
as a `parser_list_append` chain. S2.5 sets no item limit, so under D8.1.1
the C side is wrong; `lambda-cst` reports such a list as `missing` (grammar
accepts, RD rejects). It surfaced once LR02-18 gave the grammar list
literals. Recorded rather than fixed (USER, 2026-09-24). Sibling, unruled:
`parse_crud_statement` caps comma-joined `put`/`del` edits at
`LAMBDA_CRUD_MAX_CLAUSES = 32` (:2207), and no PTH60v3 text sets a limit —
confirm it is unintended before lifting it.
*Fix notes (2026-09-24 survey).* Consumers are unbounded: a reduction passes
`children` by pointer and count to a synchronous sink, `syntax_sink_reduce`
(`build_ast.cpp`), whose GROUP/ELEMENT/POSTFIX/LET handlers walk
`child_count` (the reduction tape that copied them is retired, LC3.9).
A call over 16 arguments still meets the semantic `ERR_FUNCTION_ARGUMENT_LIMIT`
(rest parameters exempt), whose `binder_env`/`resolved` arrays are
bounds-checked. A growable buffer with inline storage keeps every reduction
byte-identical; switching to `parser_list_append` chains would change the
GROUP/ELEMENT/CALL shapes that `build_ast` and the `child_count` assertions in
`test/test_lambda_parser_poc_gtest.cpp` rely on. The parser links only libc
(`lambda-cst` and the parser POC gtest build the parser sources alone), and a
heap buffer must not be shared with a `parser_probe` copy. `parse_postfix`'s
`children[65]` (:1674) only ever uses slot 0. Pin the fix with mirrored accept
cases (a 65-item list literal, 65 call arguments) in both S16 conformance
scripts.

*Fixed 2026-09-25:* the four fixed buffers are now `ParserGrowBuffer`s (`lambda_parser.c`). Each has 64 (or 65) inline slots and spills to the heap past them, so every reduction keeps the same children in the same order and the sink sees any count. A buffer is a local of one parse call, released by a thin wrapper around the old body (`parse_element_into`, `parse_group_or_arrow_into`, `parse_assignment_clause_into`, `parser_parse_postfix_delimited_into`), so no early return leaks it and no `parser_probe` copy shares it. The parser links only libc, so the spill uses `malloc`/`realloc`/`free` under `RAWALLOC_OK`. The "in parser POC" limit diagnostics and "too many decomposition names" are gone; a failed spill reports "out of memory while parsing". `parse_postfix` keeps its own buffer, sized to the three children its member, query and handler forms use rather than 65. A call over 16 arguments still meets the source-argument limit after parsing (E230, D7.2.2). The `put`/`del` cap of 32 (`LAMBDA_CRUD_MAX_CLAUSES`) is unchanged, since no PTH60v3 text rules on it. Fixtures: `test/lambda/parser_item_limits.ls` (70 list items, attributes and decomposition names, all tiers), `LambdaRdParserPoc.ReducesMoreThanSixtyFourChildren`, and mirrored accept cases in both S16 scripts (a 65-item list, 65 call arguments, 70 attributes, 70 names; 350/350 C, 337/337 Tree-sitter).

<a id="lr02-24"></a>**LR02-24 · The C parser reads `x is 1 to 5` as `(x is 1) to 5` (S11.1.3, S11.1.6v2) · FIXED 2026-09-25 (found 2026-09-24)**
Both front ends accept `let r = x is 1 to 5`, but they read it differently.
- **Reference grammar:** `is` takes a `_type_pattern` on its right (`grammar.js:144`), which reads `1 to 5` as a `range_type` (`:1351`). So `r` is a membership test.
- **C:** builds `(x is 1) to 5`, a range whose start is a bool. The script compiles with no diagnostic and fails at run time ("Script execution failed"; in an array literal the item is `[error]`).

The cause is the `is` arm of the Pratt loop, which reads its right side with the bare `parse_type_slot` (`lambda_parser.c:1848`). `parse_type_slot_mode` has no `to` case, so the slot ends after `1`. `to` binds tighter than `is` (`LAMBDA_BP_SET` 50 against `LAMBDA_BP_MEMBERSHIP` 40), so the loop then folds it over the finished `is` node.

Annotations already handle the range. `parse_annotation_type_slot_value_mode` reads a trailing `to` into `LAMBDA_REDUCTION_FLAG_ANNOTATION_RANGE` (:796). So `type R = 1 to 5`, `let y: 1 to 5 = 3` and `case 1 to 5:` all work. `x is (1 to 5)` is `true`, and `x in 1 to 5` is unaffected.

The rulings put C in the wrong. S11.1.6v2 makes `is` a boundary-type position, and S11.1.3 applies the range type's membership rule there. The user precedence table (`doc/Lambda_Expr_Stam.md`, "Operator Precedence") also binds `to` (10) tighter than `is` (11). An S16 accept case cannot pin the fix, since C already accepts the text. It needs a `test/lambda` golden instead: `3 is 1 to 5` is `true`, and `9 is 1 to 5` is `false`.

*Fixed 2026-09-25:* `parse_type_slot_mode` now reads two literals joined by `to` as one atom, as the grammar makes `range_type` a `primary_type`. A literal here is a non-null one (`LAMBDA_TOK_INTEGER` through `LAMBDA_TOK_NAMED_VALUE`, the grammar's `_non_null_literal`). So `x is 1 to 5` tests membership, `x is 1 to 5 and y` stops at `and`, and a union of ranges stays one type. `to` continues across a line break (S16.2.2v2). A bound that is not a literal (`x is 1 to n`) makes no range type in either parser, so that form still reads `(x is 1) to n`. Literal ranges in annotations and match arms now take the same atom instead of the annotation path's `to` arm; an AST dump of all 1,952 tracked `.ls` files changed only one census line (`match_expr.ls`). Fixture `test/lambda/is_range_type.ls` (all tiers). Found on the way: [LR03-18](#lr03-18), where `is` never matches a range inside a union.

<a id="lr02-26"></a>**LR02-26 · The C parser ends a type at a line-start `?` (S16.2.2v2, S16.2.1) · FIXED 2026-09-25 (found 2026-09-24)**
S16.2.2v2 puts `?` in the continue-only set, so after a complete expression a line-start `?` continues it. The reference grammar applies this in types: its scanner never opens a statement at `?` (`classify_start`, `scanner.c:296`). So `type T = int` ⏎ `?` is `type T = int?`.

C rejects every such form:

| Source | C diagnostic |
|---|---|
| `type T = int` ⏎ `?` | E100 "expected an expression" at the `?` |
| `let x: int` ⏎ `? = null` | "expected '=' after let binding" |
| `fn f(a: int` ⏎ `?) { a }` | "expected ')' after parameters" |

The last rejection also breaks S16.2.1, which binds the next line inside an unclosed bracket.

The cause is in `parse_type_slot_mode` (`lambda_parser.c:683`), which continues across a line break only for `| & !`. Its `nesting` counter counts only brackets opened inside the slot, not an enclosing parameter list. Inside a type's own brackets, C does continue (both accept `type T = [int` ⏎ `?]`). The ruling puts C in the wrong. Neither S16 script has a line-start `?` in a type; add mirrored accept cases for the three forms.

*Fixed 2026-09-25:* the type slot's line-break rule now continues at `?` as well as at `| & !`, the continue-only tokens a type can take (S16.2.2v2), so all three forms parse. The parameter-list form no longer depends on the slot's own bracket count. A line-start `+`, `*` or `[` still ends the type, since each can begin a statement (S16.2.3v3); the reference grammar likewise rejects a line-start dual-role token inside a bracket, as in `(1` ⏎ `+ 2)`. Fixture `test/lambda/type_line_start_optional.ls` (all tiers), and mirrored accept cases for the three forms in both S16 scripts.

<a id="lr02-28"></a>**LR02-28 · An implicit read under a nested `~` binder read that binder's `~`, not the body's subject (S10.1.7v2) · RESOLVED 2026-09-25 by ruling (found 2026-09-25)**
`resolve_identifier` (`build_ast.cpp`) lowers an implicit field read to `~.name`, so it reads whichever `~` is innermost at run time. Three constructs rebind `~` inside a `that` body: a `match` arm (S11.2.1), a handler's value arm `e ^ { … } ~ { … }` (S7.6.1v4), and a constrained arm `case T that (…)`. Under one of them a bare name read that binder's value, so `{status: "open", total: 5} that (match status { case "open": total > 0 default: true })` read `"open".total` and was `null`. Methods were unaffected, because their declared fields bind to the receiver, not to `~`.

S10.1.7, as first written, said such a body reads "a field of that subject", which pointed at the proviso's subject. It also glossed the rule as "reads `~.age`", which pointed at the innermost `~`. The entry asked which reading holds.

*Ruled 2026-09-25 (USER):* the three binders align with the proviso. `~` binds the current item and may be omitted or spelled. The current item is scoped to the body, and outside the body the outer binding is back. So the innermost current item wins, which is what the lowering already did under a nested binder, and the example above is `null` by design. What changed is that these bodies now read implicit fields everywhere, not only inside a `that`: `match {age: 20} { case map: age > 18 }` reads `~.age`. S10.1.7 had already reached master, so the extension is S10.1.7v2 (spec 40.0.0), which also closed SO49 (a type constraint reads implicit fields in any position).

*Implemented 2026-09-25:*
- **Implicit reads on:** the resolver turns them on for a match arm body, a handler's value arm and every `T that cond` body.
- **Implicit reads off:** a match pattern, and a write target (`x = …`, `put`/`del`). Without the write-target rule, `nope = 5` in an arm stored into the matched value instead of reporting that `nope` has no binding.
- **Resolution order:** an `import math` constant resolves before the implicit read, and so does a module or namespace prefix spelled as a member's object. Without the prefix rule, `m.sqrt(~)` in an arm (`import m: math`) became a call on `~.m`.
- **Free-`~` test:** `has_current_item_ref` stops at match arms and at a nested `|>`/`|:`/`that` body. This reverses [LR02-5](#lr02-5), and see [LR02-29](<Lambda_Issue_Ledger (fixed).md#lr02-29>).

Fixture `test/lambda/implicit_current_item.ls` (both tiers, and the T0 subset).

<a id="lr03-12"></a>**LR03-12 · Occurrence/array type families not implemented (S11.1.1v3, S11.1.6v2, S16.8.6v3) · FIXED 2026-09-23**
The parser reads `T[n]`, `T[n+]`, `T[n, m]` as occurrence counts
(`parse_type_pattern.cpp` `apply_occurrence`, `grammar.js` `occurrence_count`)
where S11.1.1v3 makes `T[n]` an array of exactly n and S11.1.6v2 spells counts
`T{n}`/`T{n,m}`/`T{n,}` (string islands included: `\(d{3})`); `T{n,m}` does
not parse. Boundary semantics: `null is int*` is false (ruled true),
`[] is int?` is true (ruled false), `[1,2] is [int*]` trips the bare-`[T]`
lint. Migration: every `[n]`/`[n+]`/`[n, m]` occurrence in the tree and
`doc/Lambda_Type.md` §Type Occurrences. Design record:
[`Lambda_Type_Pattern.md` §1.3](Lambda_Type_Pattern.md).
*Fixed 2026-09-23 (P5):* the families are split by bracket in the C parser,
the reference grammar and the islands; an occurrence admits what a run is at a
boundary and is a run of the sequence's items in a slot (matched by
backtracking over the counts it can take); the array family admits only
arrays and checks a counted length; `<:` relates the two, and `list`/`range`
are the specialized array kinds. The retired spellings are rejected with a
diagnostic naming their replacement. Two implementation notes: a `{` count
binds tight and never applies to a return type (a spaced or return-position
brace is a body), and the old `max_count != 0` "was it set" sentinel had to
go, since `int[0]` is a legitimate zero-length array. Record:
[plan §14](<impl/Lambda_List_Fixes (done).md>).

<a id="lr03-11"></a>**LR03-11 · Sized-int and literal-union contracts admit wrong values · FIXED 2026-09-25**
`fn f(x: u8) { x }; f(-1)` returns `255` and `fn g(x: 1 | 2) { x }; g(3)`
returns `3`, on both tiers. `let x: i8 = 300` is `44` on the interpreter; the
JIT rejects it, but with the internal name `expected num_sized, got int 300`.
A sized boundary wraps where **S11.4.5** requires value-aware admission and
**S11.4.1v3** forbids a wrong value (see also **S4.2.4**); an integer
literal-union contract is not checked at all (a string literal union such as
`"a" | "b"` is).

*Fixed 2026-09-25:* three causes, all ruled by S11.4.5, S11.4.1v3 and S11.2.1.
- **Sized ints.** T0's `interp_coerce_declared_numeric` sent every `i8`…`u32` and `u64` binding contract through the wrapping conversion (`coerce_num_sized`, `coerce_uint64`). Binding boundaries now take `lambda_type_check`'s value-aware admission, as the JIT already did (D7.3.5: admission is not a cast); only an explicit `u8(v)` wraps. The JIT's native `u32` boundary rejected with a bare `ITEM_ERROR`; its cold arm now runs the shared check, so the rejection carries its E201.
- **Literal types.** A numeric literal contract was admitted by its carrier, and the static relation proved any literal contract by TypeId, so the JIT also dropped the check on `x: "a"`. `lambda_literal_contract_value` (`transpile_shared.cpp`) recovers a literal contract's value (never from the shared `LIT_*` markers). Admission, `lambda_type_matches` (by `==`, as a literal match arm is), the validator's primitive branch and `static_boundary_relation` (deferred, never proven by TypeId) use it.
- **Diagnostics.** `type_numeric_contract_name` names sized types (`expected u8`, not `num_sized`) in contract and validator messages, and `lambda_type_format_contract_name` prints a literal contract's value on the expected side (`expected 1 | 2`, `expected "a"`).

Fixtures: `negative/runtime/sized_admission_{param,declaration,u32_lane,u64}.ls` and `literal_admission_{union,string_param}.ls` (`ExpectRejectedOnEveryTier`); `sized_admission_values.ls` and `type_literal_admission.ls` in `kTune27TierParity`. `tune21_u32_decl_lane.mir-check` now counts the one cold-arm call instead of forbidding it. Found on the way: [LR03-15](#lr03-15), [LR03-16](#lr03-16).

<a id="lr03-14"></a>**LR03-14 · A range-typed parameter rejects every integer, and the tiers split on a range argument (S11.1.3, S1.6) · FIXED 2026-09-25**
A parameter declared with a range type, such as `fn f(x: 1 to 5) { x }`, is wrong on both tiers. An alias (`type R = 1 to 5`, `fn f(x: R)`) behaves the same:

| Call | Interpreter (and the default `auto` tier) | JIT |
|---|---|---|
| `f(3)` | rejected at compile time: `error[E207]: argument 1 expected range, got int` | same |
| `f(1 to 5)` | passes the static check, then fails at run time: "type check at argument 1 of _f_0 failed: expected range, got range" | admitted: `f` returns the range, and `[type(r), r is error]` is `[range, false]` |

S11.1.3 applies the range type's membership rule "in annotations, match arms, and value expressions". Under it, `f(3)` must be admitted and `f(1 to 5)` rejected, since a range is not an integer member. Every other boundary follows the rule: `let y: 1 to 5 = 3` is admitted and `= 9` is rejected, on both tiers; `3 is R` is `true`; and `case 1 to 5:` matches. The parameter boundary is the only one that doesn't. The static check treats the parameter as the `range` container kind, and so does the JIT's argument check. The interpreter's run-time check does reject the range argument, but it never sees an integer, because the static check has already refused it. So no call succeeds on the interpreter, and on the JIT only the wrong one does.

The static rejection comes from `lambda_ast_validate_call_arguments` (`build_ast.cpp`), whose `lambda_static_boundary_relation` (`build_ast.cpp:1708`) rejects `int` against the parameter's range type. The root cause of that, and of the JIT's admission of a range, is not yet located.

The diagnostics add confusion. Each one names the membership type `range`, the same word as the container kind, so even the correct `let` failure reads "expected range, got int 9". No test or package declares a range-typed parameter.

*Fixed 2026-09-25, with [LR03-18](#lr03-18), which has the cause:* a range type wore the range value's tag. On every tier, `f(3)` and `f(3.0)` are now admitted, `f(9)` fails at run time with "expected 1 to 5, got int 9", and `f(1 to 5)` is a compile error ("argument 1 expected 1 to 5, got range"). The static relation now treats a range contract as it treats a literal one (S11.2.1): an argument whose carrier fits the range's domain is left to the run-time check, and any other is rejected. Diagnostics name a range by its bounds: `expected 1 to 5`, `expected "a" to "e"`.

<a id="lr03-15"></a>**LR03-15 · `5u8 is (u8 | string)` is false (S11.1) · FIXED 2026-09-26 (found 2026-09-25)**
`validate_against_base_type` (`lambda/validator/validate.cpp`) reads a type's `kind` without checking that its TypeId is `LMD_TYPE_TYPE`. A sized type keeps its `NumSizedType` in `kind`, and `NUM_INT16`, `NUM_INT32` and `NUM_UINT8` share values with the unary, binary and pattern kinds, so a sized arm of a union is read as a larger struct than the 2-byte global it is. `5u8 is (u8 | string)` and `5i16 is (i16 | string)` are `false` on both tiers, while `5u8 is u8` is `true`. Reported by the LR03-11 investigation, reproduced 2026-09-25.
*Fixed 2026-09-26, by [LR13-12](#lr13-12), which had the cause:* the validator's base-type walk read `kind` before it tested the tag, so a sized type's `NumSizedType` read as a type construct. `5u8 is (u8 | string)` and `5i16 is (i16 | string)` are `true` on every tier. Fixtures `type_set_operators_expr.ls` and `type_repr_equality.ls` (LR03-15 section).

<a id="lr03-16"></a>**LR03-16 · A literal type alias used as a value prints a pointer · FIXED 2026-09-26 (found 2026-09-25)**
`type One = 1` then `[One]` prints a large integer on both tiers (`[4403549872]` on T0): the alias's `Type` pointer read as an int. The investigation also saw `type F = 1.5` print `2.1e-314`. A type alias is a first-class type value (S11); printing or comparing it must not expose its address. Reported by the LR03-11 investigation, reproduced 2026-09-25.
*Also found 2026-09-25, while fixing [LR03-18](<Lambda_Issue_Ledger (fixed).md#lr03-18>):* the alias is not usable as a type either. With `type Three = 3`, `3 is Three` is `false`, `Three <: int` is an error and `type(Three)` is `int`, on both tiers. A string literal alias works (`type A = "a"`, `A <: string` is `true`): `direct_finalize_type_alias` (`build_ast.cpp`) wraps only string and symbol literal aliases as type values.
*Fixed 2026-09-26, by [LR03-30](#lr03-30), which had the cause:* every bare literal payload is wrapped as a type value. With `type Three = 3`, `3 is Three` and `Three <: int` are `true` and `type(Three)` is `type`, and `[One]` no longer prints an address. Fixtures `type_literal_alias.ls` and `type_repr_equality.ls` (LR03-16 section).

<a id="lr03-18"></a>**LR03-18 · `is` never matches a range inside a union type (S11.1.3) · FIXED 2026-09-25**
```
type R = 1 to 5 | 10
let a = [3 is R, 10 is R, 7 is R]    // [false, true, false]
let b = 3 is 1 to 5 | 10 to 20       // false
```
`3 is R` should be `true`: S11.1.3 applies a range type's membership rule in annotations, match arms and value expressions alike. The other two positions agree with it. `let v: R = 3` is admitted, and `match 3 { case 1 to 5 | 10: … }` takes the arm, because a match arm splits a union and tests each member. A range alone is right too: `3 is 1 to 5` is `true`. So the fault is in `is` against the union type, where the range member never matches. Both tiers give the same result, and so did the binary from before LR02-24's fix, through a type alias.

*Fixed 2026-09-25.* The fault was not in `is` or in unions. `parse_type_pattern.cpp` built a range type with `LMD_TYPE_RANGE`, the tag of a range value, where D4.1.1 puts it under the shared `LMD_TYPE_TYPE` tag, told apart by its kind. Six sites special-cased the pair (`fn_is`, `lambda_type_matches`, the `let` static exemption, alias wrapping, a declared `let`'s AST type, the JIT's `let` carrier). Everything that dispatched on the tag read "an int between the bounds" as "a range", on both tiers:
- **Schema validator.** It had no range case ("Unsupported type for validation: 16"), so `is` failed whenever the range sat inside a union, map or array type (`{a: 3} is {a: 1 to 5}` and `[3, 4] is (1 to 5)[]` were `false`), and `lambda.exe validate` rejected range-typed fields.
- **Map layout.** A range-typed field was laid out as a pointer to a range. Passing `{a: 3}` to `fn f(p: {a: 1 to 5})` segfaulted: admission rebuilt the map in the contract's layout, and the validator read the int 3 as a `Container*` (`map_field_to_item`). `let p: {a: 1 to 5} = {a: 3}` was a static E201, and a nominal `type Gauge { level: 1 to 5 }` read `null`.
- **Static checks and the JIT's argument lane.** Both read a range-typed parameter as a range ([LR03-14](#lr03-14)); a `(1 to 5)[]` parameter rejected `[3, 3]`.
- **Subtyping.** `<:` compared tags, so `R <: int` was `false` and every range was below every other (`(1 to 9) <: (1 to 5)` was `true`).

The fix builds the range type with `alloc_type_kind(…, TYPE_KIND_RANGE, …)`. Two helpers in `lambda-data.hpp` (`lambda_type_is_range`, `lambda_range_type_domain`) and one membership test in `lambda-eval.cpp` (`lambda_range_type_contains`, over `lambda_range_type_bounds`) serve every consumer:
- `fn_is` and `lambda_type_matches` test the kind.
- The validator has a range case (`validate_against_range_type`). The retag makes it mandatory, since the TypeType fallback would read the lower bound as a nested `Type*`.
- `static_boundary_relation` treats a range contract as it treats a literal one (S11.2.1). A range source is never PROVEN, since its members keep their own carriers.
- `<:` relates ranges by their members (S11.1.4v2), and `contract_semantics_equal` compares bounds; the tag alone equated `1 to 9` with `1 to 5` and would have let a map shape skip admission.
- The contract formatter names a range by its bounds.

A member keeps its own carrier: `3.0 is 1 to 5` is `true`. So a range contract has no native lane. Fields and parameters hold the boxed Item, as unions do; `lambda_canonical_rep` returns the Item rep, where the new tag would have claimed a Type pointer; a `let` keeps its initializer's carrier, as before. The `let`-only static exemption is gone, and the other special cases test the kind.

Fixtures: `range_type_membership.ls`, pinned in `kTune27TierParity`; `negative/runtime/range_admission_{param,range_value,field,char}.ls` (`ExpectRejectedOnEveryTier`) and `negative/semantic/range_argument_static.ls`. All 971 goldens pass with `LAMBDA_TIER=jit` and with `interp`, and compiling all 1,955 tracked `.ls` files reports the same errors before and after.

*Residue:* `<:` tries each arm of a union whole, so `1 to 5 <: (1 to 3 | 4 to 5)` is `false` ([LR03-21](#lr03-21)). Found on the way, all older than this fix: [LR03-19](#lr03-19), [LR03-20](#lr03-20), [LR07-30](<Lambda_Issue_Ledger (fixed).md#lr07-30>), and two more symptoms of [LR03-16](#lr03-16).

<a id="lr03-19"></a>**LR03-19 · In a nominal object type, a union- or range-typed field that is not last reads back a wrong value (S1.6) · FIXED 2026-09-26 (found 2026-09-25, while fixing LR03-18)**
```
type Obj { a: int | string, b: string }
let o = <Obj a: 3, b: "b">
let r = [o.a, o]    // [inf, <Obj a: inf, b: "b">] on both tiers
```
The same happens to a range-typed field, since the [LR03-18](<Lambda_Issue_Ledger (fixed).md#lr03-18>) fix gave it the union's boxed slot: `{ a: 1 to 5, b: string }` reads `-inf`, and `{ a: 1 to 5, b: int }` reads `0` (before that fix, a range field read `null` in every position). The value is right when the boxed field is last (`{ b: string, a: int | string }`), and a map-type alias is right in every position, whether built with `{…}` or with `<P …>` (`type P = {a: int | string, b: string}`). So the object type's layout and its construction disagree about a boxed field followed by another field. The union case reproduces on the binary from before the LR03-18 fix.
*Traced 2026-09-25, while fixing [LR03-20](<Lambda_Issue_Ledger (fixed).md#lr03-20>):* an object type lays its fields out on a flat 8-byte stride (`r->object_byte_offset += sizeof(void*)` in `resolve_object_field` and `resolver_object_copy_base`, `build_ast.cpp`), but a boxed field's slot is a 9-byte TypedItem, so the next field starts one byte inside it. Map types had the same fault and stride by `lambda_lane_storage_size` since G3 (`resolve_field_shape`, `parse_type_pattern.cpp`).
*Fixed 2026-09-26.* `resolve_object_field` and `resolver_object_copy_base` (`build_ast.cpp`) stride by the field's storage size (`shape_entry_storage_size`), as `resolve_field_shape` does for map types, so a union-, range-, `number`- or `integer`-typed field keeps its 9-byte slot and `byte_size` counts it. Reads, writes, inherited fields and printing are right on every tier. Fixtures `object_boxed_field_layout.ls` and `proc/object_boxed_field_write.ls`, pinned in `kTune27TierParity`.

<a id="lr03-20"></a>**LR03-20 · Object construction does not check its field contracts (S11.4.10) · FIXED 2026-09-25 (found 2026-09-25, while fixing LR03-18)**
`type Obj { a: int }` then `<Obj a: "x">` is admitted on both tiers and prints `<Obj a: 4317266544>`, the string's pointer read from the int field. A literal or range field admits any value: `type Obj { a: 1 | 2 }` and `type Obj { a: 1 to 5 }` both accept `<Obj a: 9>`. S11.4.10 verifies a declared type when the value crosses it, and lists the nominal binding of an element among the crossings. A map-type alias checks its fields: with `type P = {a: 1 to 5}`, `let p: P = {a: 9}` fails with E201. Reproduces on the binary from before the [LR03-18](#lr03-18) fix.

*Fixed 2026-09-25.* Construction wrote each value straight into its field's lane, on both tiers: `set_field_value` trusts its input, and `build_ast` typed the literal without looking at its fields. Each field now meets its contract under the three outcomes of S11.4.1v3:
- **Statically rejected:** a compile error. `<Obj a: "x">` reads "field 'a' of object 'Obj' expects int, but got string", and so does `null` in a required field. A required field with neither a value nor a default is E205, "object 'Obj' is missing required field 'a'" (`check_object_literal_fields`, `build_ast.cpp`).
- **Proven:** no check. An int still widens into a float field.
- **Deferred:** marked in the literal's `deferred_fields` and admitted at construction by `object_literal_admit_fields` (`lambda-data-runtime.cpp`) through `lambda_type_check`, before the value reaches the fill. `<Obj a: 9>` against `1 to 5` fails with "type check at field 'a' of Obj failed: expected 1 to 5, got int 9", and an exactly integral `3.0` becomes int 3 (S11.4.5). A spread's fields are always deferred. The interpreter admits before it allocates the object; the JIT calls `object_fill_checked`, which roots the values first.

S11.4.10 has a failure surface as an error value at the binding site. That is S7.7's contagion, which the spec's status table still lists as pending, and the JIT raises instead of it at every boundary. Typing the literal `T | error` instead would put E208 on every function that builds an object from an unproven value, which a call with a deferred parameter check does not. So a failure leaves as a failed declaration does today: the enclosing function returns the error, through the edge a failed map spread takes (`emit_return_if_item_error`, `interp_signal`), and its caller sees an error value (`make_grade(9) is error` is `true` in the fixture). An object that is constructed is therefore always admitted, and typed readers may trust its layout (D4.2.6).

Found on the way: a derived object type dropped its base fields' defaults (`resolver_object_copy_base`), so with `type Dog : Animal { … }`, `<Dog name: "Rex">` stored null in an inherited `legs: int = 4` on both tiers. The copy now keeps the default. Tracing the fixture also found [LR03-19](#lr03-19)'s cause.

Fixtures: `object_field_admission.ls`, pinned in `kTune27TierParity`; `negative/runtime/object_field_{range,dynamic,spread}.ls` (`ExpectRejectedOnEveryTier`) and `negative/semantic/object_field_{static,missing}.ls`. All 974 goldens pass with `LAMBDA_TIER=jit` and with `interp`, and compiling every tracked `.ls` file raises the new diagnostics nowhere else.

<a id="lr03-21"></a>**LR03-21 · `<:` does not split a range across union arms (S11.1.4v2) · FIXED 2026-09-26 (found 2026-09-25, residue of LR03-18)**
With `type R = 1 to 2` and `type OneTwo = 1 | 2`, `R <: OneTwo` is `false`. Every member of `1 to 2` is admitted by `1 | 2`, so S11.1.4v2 ("`A <: B` holds exactly when every value admitted by `A` is admitted by `B`") makes it `true`. The same holds for `1 to 5` against `(1 to 3) | (4 to 5)`. `contract_type_is_subtype` (`type_contract.cpp`) tries each arm of an expected union whole, and since the LR03-18 fix a range is below an arm only if that arm alone admits all its members. Deciding the split case means covering the range with the arms' members. The reverse direction is right: `OneTwo <: R` is `true`. Before the fix, `<:` compared a range type's tag, so every range was below every other (`(1 to 9) <: (1 to 5)` was `true`); the second example gave `true` then only by that accident.
*Fixed 2026-09-26.* When no arm of an expected union holds a range whole, `contract_type_is_subtype` (`type_contract.cpp`) asks whether the arms cover it together (`contract_range_split_covered`): a same-domain range arm covers its overlap, a literal its one member (`lambda_range_type_position`, which `lambda_range_type_contains` now shares), and a type admitting the range's whole domain all of it; any other arm covers nothing. `R <: OneTwo` and `1 to 5 <: (1 to 3) | (4 to 5)` are `true`, and `1 to 5 <: (1 to 2) | (4 to 5)` stays `false`. The S11.1.7 reduction uses the same cover, from range and literal arms only, so `(1 to 3) ! (1 | 2 | 3)` is `none`, one of that ruling's residue items. Fixture `range_subtype_union.ls`, pinned in `kTune27TierParity`.

<a id="lr03-22"></a>**LR03-22 · A constrained type's base was tested by its TypeId, or not at all (S11.2.1, S11.3.1v2) · FIXED 2026-09-25 (found 2026-09-25)**
`x is T` for a named `T = B that p`, and a `case B that p:` arm, compared the value's TypeId with the base's, on both tiers. A union, occurrence or array base carries the shared type tag, so it refused every value: with `type U = int | string that true`, `5 is U` was `false`, and `int?`, `int[]`, `any` and `number` bases did the same, as did a `float` base for `5`. A map, element or nominal base took any container of its kind, so `{a: "x"}` passed `{a: int} that true` and a plain map passed a `Point` base. The generic `fn_is`, reached by a first-class type value and a named match arm, returned `true` for a union, occurrence or array base without testing anything, and compared TypeIds otherwise.

*Fixed 2026-09-25.* The base admits as `x is <base>` does, through `fn_is` on the constrained type's own value. `fn_is` peels every `that` layer (`lambda_constrained_type_base`) and rebuilds the operand `x is <base>` receives (`is_operand_type_value`): the published singleton for a base-type word, the type itself for an extended kind, and a TypeType around a structural type. The JIT's `emit_constrained_type_test` and T0's `interp_constrained_type_matches` call it before the predicates, one helper per tier for `is` and match arms alike, where each tier had kept two copies of the TypeId check. The generic path stays base-only, as S11.4.6 has it. Fixture `constrained_type_base.ls` §1–§5 and §7, pinned in `kTune27TierParity`.

<a id="lr03-23"></a>**LR03-23 · A match arm naming a constrained type skipped its predicate, and an alias chain lost its inner ones (S11.2.1) · FIXED 2026-09-25 (found 2026-09-25)**
With `type Pos = int that ~ > 0`, `-5 is Pos` was `false` but `match -5 { case Pos: … }` took the arm: only an inline `case int that …` ran its predicate, and a named arm reached the generic `fn_is`. With `type U = int | string that false`, `case U:` matched `true`, `5` and `[1]`. `type P2 = Pos` lost the predicate under `is` as well, since only a declaration whose initializer was itself a constrained node resolved, and `type Small = Pos that ~ < 10` was always `false`, its base being a constrained type, whose TypeId is the type tag.

*Fixed 2026-09-25.* `ast_constrained_type` (`ast.hpp`) resolves the constrained type a position names statically, inline or through any alias, and `ast_constrained_type_predicates` lists the predicates on its alias chain, innermost first. `is` and both tiers' match arms use them, so `case Pos:` tests exactly as `x is Pos` does. T0's frame plan costs a named arm as it costs the inline form (`plan_constrained_type_need`); with one slot the frame overflowed. Fixture `constrained_type_base.ls` §6.

<a id="lr03-24"></a>**LR03-24 · T0 answered a constraint predicate outside its allow-list with `false`, where the JIT evaluated it (S11.4.11, S1.6) · FIXED 2026-09-26 (found 2026-09-25)**
T0 ran a `that` body only when `interp_predicate_supported` (`interp_plan.cpp`) admitted every node in it: literals, `~` and `~key`, a set of operators, and an allow-list of 22 pure system functions, within a 1,024-step budget. A predicate that read a `let` binding, called a user function, built a container or used a pipe failed without an error. The JIT compiled the same body in full. With `let lim = 3; type Big = int that ~ > lim`, `5 is Big` was `false` on T0 and `true` on the JIT. Under `auto`, `fn check(x) => x is Big` called twelve times answered `false` four times, then `true` once promoted. Separately, nothing checked a constraint body's colour: `type Bad = int that eff(~) > 3`, with `eff` a `pn`, compiled; the JIT ran the effect inside `5 is Bad`, and T0 answered `false`.

*Fixed 2026-09-26, by the user's ruling S11.4.11 (TE-20).* A predicate is an `fn` body over the scope it is written in, evaluated in full on every tier:
- **Colour.** The colour walk enters every constraint body, as `fn` context wherever it is written, a `pn` body included: each constrained type this module resolved, from the type list, and each object type's own constraints (`colour_walk_constrained_types`, `build_ast.cpp`). A statically `pn` callee is E224 and a dynamic one gets colour-guard bits.
- **T0.** `interp_eval_constrained_predicate` evaluates the body as the proviso's is. `EvalMode::PREDICATE`, its allow-list, its guard and the `LAMBDA_PREDICATE_FUEL` budget are gone (AI17v2).
- **Scope.** Once T0 evaluated such bodies, three places read the wrong names, and the JIT was wrong in the first. (1) A closure naming a local constrained type did not capture what the predicate reads: the JIT logged "undefined variable" and failed the test. Capture analysis now counts those reads (`capture_constraint_reads`). (2) An imported predicate must read its own module, which is [LR03-25](#lr03-25). (3) The names a predicate binds itself (a `for` variable, a group `let`) took slots of the declaring frame, out of the window in a closure's. They now take `BINDING_STORAGE_PREDICATE` slots of a window that each evaluation reserves in the evaluating frame (`plan_predicate_windows`, `interp_plan.cpp`), so a call that re-enters the predicate gets its own. Module-slab slots, tried first, broke on re-entry.

Fixtures: `constrained_type_predicate.ls`, pinned in `kTune27TierParity`, and `negative/semantic/predicate_calls_pn.ls` (`SemanticError_PredicateIsFnContext`). `make test-lambda-baseline` 5928/5929; every golden 981/982 with `LAMBDA_TIER=jit` and with `interp`; compiling all 2,027 tracked `.ls` files gives the same first errors before and after. The one failure in each run, `proc_markup_mutation`, fails identically on the binary from before the fix when run from a worktree.

*Residue:* the JIT read an imported predicate's names in the importer ([LR03-27](#lr03-27)); a predicate that named its own type crashed compilation on both tiers ([LR03-28](#lr03-28)). Both were fixed later the same day, by compiling each predicate as a function; that also retired the predicate windows described above.

<a id="lr03-25"></a>**LR03-25 · T0 read an imported constrained type's predicate constants from the importing module (S11.4.11, S1.6) · FIXED 2026-09-26 (found 2026-09-25)**
A predicate's AST belongs to the module that declares the type, but `eval_literal` resolved a literal's `const_index` against the running frame's module (`interp_const_at(f->module, …)`). With `pub type Named = string that ~ != "admin"` imported by a module whose first constant is `"bob"`, T0 answered `["admin" is Named, "bob" is Named]` as `[true, false]` and the JIT as `[false, true]`.

*Fixed 2026-09-26 with [LR03-24](#lr03-24).* `TypeConstrained::module` records the module that resolved each layer, and T0 switches the frame to that module's execution instance for the layer's evaluation (`interp_constrained_module`, `interp.cpp`), so constants, bindings and functions all resolve in the declaring module. A cache template maps to this Runtime's instance. A same-frame fault recovery point restores the switched module (`interp_eval_local_fault_operand`). Fixture `constrained_type_predicate.ls` §8, with the helper module `mod_constrained_types.ls`.

<a id="lr03-26"></a>**LR03-26 · An inline pattern island never compiles as a constrained base · FIXED 2026-09-26 (found 2026-09-25)**
An island compiles at its first evaluation (`compile_runtime_pattern`), and a constrained type's base is never evaluated, so the base of `type Digits = \(d+) that len(~) > 2` has no regex and admits nothing: `"1234" is Digits` is `false` on both tiers. A named pattern base works (`type D = \(d+); type Digits = D that len(~) > 2`). Before [LR03-22](<Lambda_Issue_Ledger (fixed).md#lr03-22>) the base's TypeId was compared, with the same answer.
*Fixed 2026-09-26.* `resolve_type_pattern` (`parse_type_pattern.cpp`) compiles an island where it resolves (`compile_runtime_pattern`), so an island in any type position has its regex: a constrained base, a union arm, a map field or an array element (`"1234" is Digits` is `true`). A pattern it names has resolved by then, and a failure to compile is left to the evaluation that reports it. Found on the way and fixed: the JIT tested a `case \(d+):` arm with `==`, because `mir_is_type_value_node` did not list the island, so the arm never matched while T0's did (S1.6); and `fn_is` raised an error for a non-text value against a pattern, where S11.1.2v2's domain check makes `5 is D` `false`. Fixture `pattern_island_type.ls`, pinned in `kTune27TierParity`. Found and filed: [LR03-34](#lr03-34).

<a id="lr03-27"></a>**LR03-27 · The JIT read an imported constrained type's predicate names in the importer (S11.4.11, S1.6) · FIXED 2026-09-26 (found 2026-09-26, while fixing LR03-24)**
Both tiers expanded a predicate where `is` named its type. T0 switched to the declaring module for the evaluation; the JIT emitted the body into the importer's MIR function, where the declaring module's names are not bound. With `let lim = 3` and `pub type Eq = int that ~ == lim` imported, `3 is Eq` was `true` on T0 and `false` on the JIT, which logged "mir: undefined variable 'lim'". A predicate calling one of the declaring module's private functions (`pub type Dbl = int that dbl(~) > 6`) left the importer unlinkable ("Import of undefined item _dbl_…").

*Fixed 2026-09-26 with [LR03-28](#lr03-28).* The predicate is compiled once, as a function of its declaring module, and the importer calls it. The declaring module exports each layer's `_that_b_<offset>` entry beside its `pub` functions, whatever the type's own visibility (`register_module_pub_fns`), and the importer reaches it under that module's unit prefix through the `fn_call_boxed_1_into` trampoline, as an imported function call does (`emit_constrained_predicate_call`, `transpile-mir.cpp`; `runtime_script_instance` maps a cached template to the running instance for both tiers). The body reads its own module's names and links its private functions on the JIT as on T0. Fixture `constrained_type_predicate.ls` §10 with the helper `mod_constrained_types.ls`; on the tree before the fix the JIT did not link the fixture.

<a id="lr03-28"></a>**LR03-28 · A constrained type whose predicate names the type itself crashed compilation (S11.4.11) · FIXED 2026-09-26 (found 2026-09-26, while fixing LR03-24)**
`type Rec = int that (~ <= 0 or (~ - 1) is Rec)` segfaulted on both tiers before anything ran. Both expanded a named constrained type's predicate where `is` named it: T0's frame plan sized the scratch of `is Rec` by the predicate (`plan_constrained_type_need` into `plan_need`) and the JIT inlined it (`emit_constrained_type_test`), so a self-reference recursed without bound. No bound would have helped: a recursion whose depth depends on the value cannot fit one frame's planned scratch or one inline expansion.

*Fixed 2026-09-26, by the mechanism TE-20 named (S11.4.11 unchanged; AI17v3).* A `that` body is an `fn` body, so it is compiled as one. The resolver opens a function of its own around the body, `that(~)` (`resolver_predicate_begin`, `build_ast.cpp`), whose one parameter is the candidate, whose locals are the names the body binds and whose captures are the outer locals it reads. The function sits in the tree under its constrained type, so both tiers plan, index and emit it as any function, and it binds its parameter as `~` at entry (`AstFuncNode::is_that_predicate`). Its return contract admits an error, since an error answer fails the test; the implicit `fn` contract would reject a body whose value may be an error, such as `int that checked(~)`, as E208 (fixture `constrained_type_predicate.ls` §11). `is` and a match arm call it once per layer: T0 through a closure made where the type is named (`interp_eval_constrained_predicate`), the JIT through the function's boxed `_b` entry with its captures read there (`emit_constrained_predicate_call`). Each level is an activation of its own, so the recursion is as deep as an `fn`'s: 5,000 levels on both tiers, and deeper overflows with E308 as a recursive `fn` does. Gone with the inline expansion: T0's predicate windows (`BINDING_STORAGE_PREDICATE`, `plan_predicate_windows`, `InterpFrame::predicate_window`) and the frame-module switch that fault recovery had to undo. A satellite does not carry the predicate function, so a function with a constrained `is` stays on T0, as one with a constrained match arm already did. The candidate now starts a fresh context, `~~` null and the root the candidate itself, where the inline body had read the enclosing context of the `is` site; no fixture or package read either. Fixture `constrained_type_recursive.ls` (self, alias chain and match arm, a local type from a closure, recursion over structure, an error at one level, `~~`), identical on all three tiers.

<a id="lr03-29"></a>**LR03-29 · Type equality compares a compound type's payload tag only (S5.5.2) · FIXED 2026-09-26 (found 2026-09-26, while implementing S11.1.7)**
`==` on two type values (`fn_eq_depth`, `lambda-eval.cpp`) compares the TypeId of each value's payload. Every union, intersection, exclusion, occurrence and literal type shares one tag, so all of them compare equal: `(1 | 2) == (3 | 4)`, `(int | string) == (int | bool)` and `(int & 5) == (string ! "a")` are `true` on both tiers. S5.5.2 makes type equality representational — normalized forms compare, so `int|string == string|int` holds and these do not. The S11.1.7 change made the compact meta types (`type`, `number`, `integer`, `none`) compare by identity, which fixed `number == integer`, and a reduced operation now is its result, so `(1 & 2) == none` holds for the right reason. A fix compares normalized forms structurally: literals by value, a union as the set of its arms; hashing must follow (S5.6.2).
*Fixed 2026-09-26.* `lambda_type_repr_equal` (`type_contract.cpp`) compares normalized forms. Wrappers, parameters and binders are peeled; a literal compares by value (`1 == 1.0` as types, S11.2.1); `|` and `&` compare as the sets of their flattened arms, with `none` no arm of a union (S11.1.7); an occurrence by operand and bounds (`int? == int{0,1}`, `int* == int{0+}`), an array type by operand and length, and `!` by its ordered operands; a range by domain and bounds; a pattern by its compiled regex; a constrained type by base and predicate site (S5.5.1); a nominal type by record; and the kinds that share a TypeId by what they are (the sized kind, `date`/`time`/`datetime`, `list`/`array`, `object`/`map`, the any-tops). `lambda_type_repr_hash` agrees with it, and `lambda_item_hash` and `lambda_item_compare` use both, so grouping and map keys see equal types as one (S5.6.2). S5.5.2 names only `|`; reading `&` as a set too is the normalization this fix chose. `type(x)` now wraps the kind singleton for an array, a map without a named shape and a function, where a bare prefix with that tag had been read as the extended struct; `fn_is` knows `list` and `array` by their payload, so `[1, 2] is type((3, 4))` no longer crashes. One answer changed: `type()` names `datetime` for a date value, so `type(t'2025-01-01') == date` is `false` (it was `true` by tag). Residue: [LR03-33](Lambda_Issue_Ledger.md#lr03-33). Fixtures `type_repr_equality.ls` and `type_of_kind_is.ls`, pinned in `kTune27TierParity`.

<a id="lr03-30"></a>**LR03-30 · A one-literal type alias was not a type value: `type T = 1` printed an address (S11.2.1, S10.1.1v2) · FIXED 2026-09-26 (found 2026-09-26, while implementing S11.1.7)**
With `type T = 1`, `[T, type(T), 1 is T, 2 is T]` was `[4404907056, int, false, false]` on both tiers, and `type F = 2.5` printed `2.122001866e-314`, a pointer's bits read as a number. `direct_finalize_type_alias` (`build_ast.cpp`) makes a literal alias a type value by wrapping its payload in a TypeType registered in the type list, but it did so only for string and symbol literals. A numeric alias kept the bare literal Type as its value type, so both tiers published that Type's pointer in the int or float lane. A symbol alias was a type value but admitted nothing (`'sym' is Y` was `false`): its literal payload is a `Symbol` (`parse_type_pattern.cpp`), and `literal_type_matches_item` (`lambda-eval.cpp`) read it as a `String`, whose chars sit at another offset. A literal union (`type P = 1 | 2`) was never affected, since the union is registered as a type and the validator matches its arms.

*Fixed 2026-09-26.* Every bare literal payload is wrapped (`definition->is_literal && definition->type_id != LMD_TYPE_TYPE`; the TypeType singletons carry `is_literal` too and are already type values), and `literal_type_matches_item` reads a text literal through the Item that `lambda_literal_contract_value` builds, so a Symbol payload is read as a Symbol. Found and fixed with it: `type(x)` of a type value built a fresh compact prefix tagged `type` rather than returning the shared `TYPE_TYPE`, so once S11.1.7 made the compact meta types compare by identity, `type(int) == type` was `false`; the fresh prefix was also unsafe for any unwrapper, which would read it as a TypeType. `fn_type` now returns `TYPE_TYPE`, as it returns `list` and `integer`. Fixture `test/lambda/type_literal_alias.ls`, on all three tiers (`kTune27TierParity`); baseline 5948/5948. Found on the way and still open: a bool literal in type position carries no value ([LR03-31](#lr03-31)).

<a id="lr03-31"></a>**LR03-31 · A bool literal in type position carried no value: `false is (true | 1)` was `true` (S11.2.1) · FIXED 2026-09-26 (found 2026-09-26, while fixing LR03-30)**
The type-pattern parser gave `true` and `false` the shared marker `&LIT_BOOL`, which has no payload: the value emitter re-read the node's source span, which in a type pattern is the whole type slot's. `lambda_literal_contract_value` found no value in the marker, so `is` and the validator fell back to the bool tag and a bool literal type admitted both bools: with `type B = true`, `false is B` was `true`, and `false is (true | 1)` was `true` on both tiers. Inside a larger pattern the emitted value drifted too: `case [true, false]` read both slots from the span's first byte, `[`.

*Fixed 2026-09-26.* Two value-carrying literal types, `LIT_BOOL_TRUE` and `LIT_BOOL_FALSE` (`lambda-data.cpp`), are what `true` and `false` are in type position; `static_literal_item_from_type` and `lambda_literal_contract_value` read their value, `literal_type_matches_item` admits a non-numeric, non-text literal by its own value, and the JIT emits a bool literal from its type rather than its span. They are also the runtime literal types of bool operands (S10.1.1v2). A rejected bool or float literal contract now names its value (`expected true, got bool false`). Found on the way: [LR07-38](#lr07-38). Fixtures `test/lambda/type_literal_alias.ls` (LR03-31 section, three tiers) and `negative/runtime/literal_admission_bool_declaration.ls`.

<a id="lr03-32"></a>**LR03-32 · The `none` reduction asked only a literal's own value, so `1 ! int` was `none` though `1.0 is 1` (S11.1.7, S11.2.1) · FIXED 2026-09-26 (found 2026-09-26, extending S11.1.7 to container literals)**
A literal type admits every value `==` to it (S11.2.1): `1.0 is 1` and `match 1.0 { case 1: ... }` both hold. The reduction asked the other operand about the literal's own value alone, so a kind that holds only some of those values read as holding all of them: `1 ! int` and `(1 | 2) ! int` reduced to `none`, while `1.0` is a `1` and no `int`. Datetimes have the same shape across precisions, since `t'2025-01-01' == t'2025-01-01T00:00:00'`: `t'2025-01-01' ! date` was `none`, though the midnight datetime is in it.

*Fixed 2026-09-26.* A numeric literal against a numeric kind other than `number` answers *unknown*, unless the kind is an integer kind and the literal has a fraction (`1.5 & int` is still `none`); a datetime literal against `date` or `time` answers *unknown*. The answer against a literal, a range or `number` stays exact. Fixture `type_none.ls` ("a literal admits every value == to it"), three tiers.

<a id="lr03-37"></a>**LR03-37 · A typed record's `any` field rebuilds the whole shape whenever a write changes its value's kind (D4.2.5) · FIXED 2026-10-05 (found the same day, while writing the jq benchmark VM)**
With `type R = {a: int, path: array?, vat: any?, w: any, b: int}` held in `var r: R`, every write that stores a different kind into `vat` or `w` (int, then array, then null; or int, then string) runs `map_rebuild_for_type_change`, twice per write. That allocates a new `TypeMap` and entry chain from the context pool, which is never reclaimed. 3,000 such writes did 6,002 rebuilds. 1.2 million writes on a 4-field record took about 38 µs each on the debug build and reached 1.3 GB RSS. An `array?` field does not rebuild (3 rebuilds over 3,000 writes alternating `null` and arrays). The jq VM's 39-field `Vm` record hit this on every path step (`vm.vat`, `vm.err`), so `jq_tree` and the path filters in `jq_mix` grew past 10 GB and were killed. D4.2.5 has a value that adopts a named contract at construction carry the contract's physical layout. Under that layout an `any` field is an Item lane that every value fits, so no admitted write should change the layout. The record instead lays the field out by the kind of value it currently holds. A fix gives a declared `any`/`any?` field an Item lane in the contract layout and keeps the layout-changing rebuild for open, undeclared fields.
**Fix:** `fn_map_set` stores a write into a field whose lane is the `any` TypedItem lane in place (`map_field_store(..., LMD_TYPE_ANY)`) and keeps the field's declared contract; it no longer compares the wrapper's TypeId with the value's. A record's reified shape therefore stays storage-compatible with its contract, so later admissions hit the cached relation instead of walking every field. 3,000 kind-changing writes now do no rebuilds (the three left are the declaration's reification); the jq VM's `b_try_catch` at 256 iterations went from 519 ms to 6 ms (debug). Fixture `test/lambda/proc/map_runtime_shape_tree.ls` covers retyping alongside LR03-38.

<a id="lr03-38"></a>**LR03-38 · Each new key on a runtime-grown map copies the whole shape, so building an n-key map costs O(n²) never-reclaimed pool memory (D3.4.3) · FIXED 2026-10-05 (found the same day, while writing the jq benchmark VM)**
`var r = {}` followed by `r[k] = v` for n distinct computed keys goes through `fn_map_set`'s miss path into `map_extend_open_shape`. That copies all n existing `ShapeEntry`s plus the new one into `context->pool` and copies the data buffer. Lookups walk the chain linearly. Building a 512-key map 512 times takes 9.8 s and 11.9 GB RSS in release; 256 keys take 1.0 s. jq objects are Lambda maps, so the VM's `obj_with`/`obj_without` and `with_entries` exhausted memory (`jq_mix`'s `b_kv_update` passed 11 GB). Small maps leak too, because each rebuilt map mints fresh entries: `jq_bf`'s five-key state object, rebuilt on every step, helped push that row past 4 GB in 10 s. D3.4.3 says only a private type grows in place, and that a map grown at runtime keeps a type of its own. But nothing records that a runtime type is private: a COW clone copies the `type` pointer (`clone_mutable_map`), so copying on every growth is the only safe policy today. A fix needs a ruling on the mechanism: either an ownership mark that every type-pointer copy clears, so a private type can append its entry in place with amortised data growth, or growing runtime maps through a transition tree as `Input` maps already do (D3.4.3 currently exempts them).
**Fix (user ruling 2026-10-05: the transition tree; D3.4.3, Formal Design 24.0.0):** runtime-grown plain maps share through a per-context runtime tree. `map_extend_open_shape` first tries `map_extend_via_runtime_tree`: an add to an empty plain map starts at the tree's root, and an add to a map whose type is a node of that tree follows its edge (`type_tree_add_map_field`, membership by `type_tree_owns`); data grows by doubling. The tree's `Input` is a context capsule extension with a 65,536-type budget. `fn_map_set` also answers a plain string key from the type's hash table, hit or miss, instead of walking every field. 64 builds of a 1,024-key map now take 11 ms with a 43 MB peak (debug), and the jq VM's `b_kv_update` stays near 180 MB. Fixture `test/lambda/proc/map_runtime_shape_tree.ls`, in the forced-collection sweep. **Residue:** an add to a literal's, contract's, nominal, parsed `Input`'s or detached private type still copies the shape (Shape_Transitions §8). **Residue closed 2026-10-06 (D3.4.3, Formal Design 27.0.0):** every such type is an external parent of the runtime tree -- its edges kept in the tree's own table, keyed by structure, the parent never written -- and type-changing writes take shared retype edges; from a literal, a parsed object or a spread, 16 builds of a 1,024-key map peak at 33–34 MB instead of 1.43 GB (debug). Plan and record: [Impl_Map_Transition_Coverage](impl/Lambda_Impl_Map_Transition_Coverage.md); fixtures `proc/map_symbol_key_tree.ls` and `proc/map_external_parent.ls`, GTests `TransitionTreeKeyIdentityTest`, `TransitionTreeExternalParentTest`, `TransitionTreeRetypeTest`. Still private: declined adds, JavaScript shapes, spread link slots, qualified keys (LR03-40).

<a id="lr03-39"></a>**LR03-39 · The runtime shape tree's `Input` lived in the heap's pool, so a heap reset between evaluations freed it under its CONTEXT-lifetime capsule (D5.2.5) · FIXED 2026-10-06 (found the same day, while tracing the tree's lifetime; introduced by LR03-38 on 2026-10-05)**
`runtime_shape_tree` created the tree's `Input` with `Input::create(context->pool, …)`. That pool is the heap's (`ctx->pool = ctx->heap->pool`), and `Input::create` registers `input_pool_cleanup` on it. The capsule extension holding the tree has `CONTEXT_CAPSULE_LIFETIME_CONTEXT`: it survives heap replacement and is destroyed only with the `EvalContext`, which is the Runtime's canonical, retained context (`runtime_get_eval_context`). `runtime_reset_heap` — run between every script of `lambda.exe test-batch`, the mode the Lambda gtest harness uses — destroyed the heap pool, which ran the Input's cleanup and freed its struct while the capsule still pointed at it; later scripts in the batch grew maps through the freed tree, and `runtime_cleanup` released it a second time through `context_capsule_destroy_all`, crashing in `name_pool_release` (SIGSEGV, deterministic, even with one script in the batch). The baseline stayed green because the crash came after the last `BATCH_END` marker and the harness discarded `pclose`'s status. **Fix:** the tree owns a pool of its own (`mem_pool_create`, as `InputManager::global_pool` does) and its destroy hook is `mem_pool_destroy(tree->pool)`, whose cleanup releases the Input once; the tree outlived heap replacement — unsound, because its entries carry the runtime name pool's NameIds; since LR03-43 it ends with its heap generation. The harness now charges an abnormal exit after the last marker to the last completed script, so a teardown crash fails the run (`test_lambda_helpers.hpp`, the batch chunk runner). Repro: `printf 'run a.ls\n' | ./lambda.exe test-batch --no-log` with any script that grows a plain map, exit 139 before, 0 after, also under `MallocScribble=1`.


<a id="lr03-41"></a>**LR03-41 · A null written over a container field of a shared shape read back as the raw word 0, so `== null` was false on the JIT (S3.1, D3.4.5) · FIXED 2026-10-06 (found the same day, when D3.4.4 moved spread literals onto the runtime tree; latent since LR03-38)**
`var r = {}; r["marks"] = ['z']; r["marks"] = null; r.marks == null` was `false` on the JIT and `true` on T0, while `type(r.marks)` said `null`; after Impl_Map_Transition_Coverage P0 the same hit `{*:m, marks: null}`, which failed `editor_api_basic` and `dom_adapter` under the JIT sweep. A write of null into a container slot of a shared tree type stores a zero word and keeps the slot's container tag, because downgrading a shared entry's tag would change it for sibling maps (`shape_entry_retag_is_safe`). The decoder `map_field_to_item` (lambda-data.cpp) then returned the zero pointer as the Item, which every runtime comparison normalizes but the JIT's `== null` compares by its bits against `ITEM_NULL`. A private shape had hidden it: there the write retags the entry to `null`. **Fix:** the decoder reads a zero word in a container or virtual-carrier slot as the canonical `ItemNull`, as the `complex` case already did. Covered by `test/lambda/proc/map_symbol_key_tree.ls` ("null over list"), on JIT and auto.

<a id="lr03-42"></a>**LR03-42 · A rebuild or growth of an element carrying a plain map type read element fields past the end of that type (D3.1.1) · FIXED 2026-10-06 (found the same day, when Impl_Map_Transition_Coverage P2 read the copied tag)**
`map_rebuild_for_type_change` (D3.4.5) and `map_extend_open_shape`'s private path build a `TypeElmt` for an element container and copied `name`, `name_id`, `content_list` and `ns` from the old type cast to `TypeElmt`. When the container carries a plain `TypeMap` -- `test_item_repr_gtest`'s `ObjectShapeMutationRebuildsPackedFields` builds such an object, and nothing ruled it out -- that read ran past the allocation and gave the new type a garbage tag. Nothing dereferenced the tag until P2's structural fingerprint did, which crashed. **Fix:** both sites copy element fields only from a type whose own `type_id` is element (`typemap_has_element_layout`), and the tree paths (`map_extend_via_runtime_tree`, the P2 retype) require the container's kind to match its type's, so a tree node never installs a map type on an element or the reverse.
### LR03-46 — Online JavaScript shape memory — 2026-11-11

<a id="lr03-46"></a>

**LR03-46 — RESOLVED, 2026-11-11:** online captures expose
quadratic metadata retention in two LambdaJS construction paths. Authority:
**D3.4.3** (bounded sharing/private ownership), **D6.3** (precise GC),
**S9.1.2** (preserved Lambda copy semantics). Sibling edits were explicitly
authorized by the user.

Azure's String boxing defined and reflagged every UTF16 character index,
copying the full shape prefix each time. Its allocation snapshot contained
1.77GB and 30M allocations in the transition arena. The wrapper now builds
one complete unpublished index/length shape before storing characters;
subclass identity, lone/pair surrogate units and immutable descriptors remain.
Azure's post-script allocator reservation fell from 1,925,873,344 to
160,050,837 bytes and its documentation PNG exports.

Ko-fi separately exhausted the shape graph and entered the runtime's private
fallback, which copied the entire shape into pool storage on each new field.
A native pool allocation stack identifies `map_extend_open_shape` beneath
MVP DefineOwnProperty and interpreter assignments; the process was repeatedly
killed before capture. The MVP writer now uses the existing shared map-growth
helper for genuinely absent fields on single-receiver, unverified private JS
shapes. Generic Lambda COW map extension is unchanged. Input's helper prepares
an unlinked descriptor and grows GC data before publishing the field, so a
collecting growth callback sees a complete old shape. Ko-fi now loads/exports
with about 349MB physical footprint at final cascade; its post-script allocator
snapshot reserves 282,172,342 bytes. Its browser request remains HTTP403.

`JsMvpLmd.LongStringWrappersDoNotRetainQuadraticShapePrefixes` verifies String
semantics and bounded retained arena memory. The new
`JsFormalMir.PrivateObjectGrowthAfterShapeBudgetDeclinesStaysLinear` exhausts
the graph, grows 768 fields plus Symbol/non-enumerable keys, forces collections,
and checks contents, sibling isolation, prototype identity and pool allocations.
The final Lambda baseline passes 7,415/7,415, including all 859 JavaScript
native cases, 368 MIR GC stress cases and 47 representation cases. The private
growth regression verifies forced collections actually occurred before resetting
the stress schedule. The final Radiant gate passes 8,164 with 299 partial /
20 skipped of 8,483. References, deadlines, TLS verification and memory budgets
remain unchanged; Relume's longer capture uses the existing explicit parent
budget override and records it in the manifest.

Evidence: `temp/online-recovery/azure-arena-trace-output.log`,
`kofi-pool-trace-output.log`, `kofi-native-sample.txt`,
`kofi-private-fixed-memory.json`, and the canonical online capture logs/PNGs.
Temporary allocator instrumentation was removed.


## 4. Numbers, decimal & datetime (LR04)

<a id="lr03-43"></a>**LR03-43 · The runtime shape tree outlived the runtime name pool, so a later batch script matched a stale edge by a recycled NameId and gave a group the wrong key (D3.4.3, D5.6.2) · FIXED 2026-10-06 (found and fixed the same day; exposed by Impl_Map_Transition_Coverage P3, which put group-by groups on the tree)**
The runtime tree's capsule had CONTEXT lifetime, so it survived `runtime_reset_heap`, which `lambda.exe test-batch` runs between scripts. That reset releases the runtime name pool after `heap_destroy`, but a tree entry and its edge keep the NameId the key had when the edge was minted. D5.6.2 never lets a dynamic id outlive its pool, and the next pool hands the same ids out again. In the next script, a different name interned at the same position got an equal id, and edge lookup takes equal ids as proof of identity (D3.4.4). So `region` followed the previous script's `r` edge: the batch printed `<group r: "west", …>`, and `for_group_test` read `g.region` as null after `element_content_axes` in the same chunk. Each script passed alone. Pre-P3 plain maps did not reproduce it with static member names, whose catalog ids are stable. **Fix:** the tree ends with its heap generation. `runtime_shape_tree_release` drops the capsule extension after `heap_destroy` and before `name_pool_release`, in both `runtime_reset_heap` and `runtime_cleanup`, and the next growth builds a fresh tree. The capsule is now REALM lifetime. Every map on a tree node lives on that heap, so nothing outlives its type. The final cleanup also frees the tree of a Lambda-only run, which never reached `context_capsule_destroy_all`. Repro: a test-batch of `let rows = [{r: "a", n: 1}]; [for (x in rows group by x.r into g) g]` and then the same with `region` in place of `r`. The second printed key was `r` before, `region` after. With the fix the Lambda baseline is 6,233/6,234; the one failure is the environmental `pdf_svg_page_resources`.

<a id="lr03-34"></a>**LR03-34 · A pattern type as a parameter or declaration annotation is rejected statically (S11.1.2v2, S11.4.1v3) · FIXED 2026-09-27 (found 2026-09-26, while fixing LR03-26)**
With `type D = \(d+)`, `fn f(x: D) => x` then `f("12")` is E207 ("argument 1 expected type, got string"), and `let y: D = "12"` is E201 ("cannot initialize 'y' of type type with string"), on both tiers. An inline `x: \(d+)` fails the same way. The static relation reads the pattern's `LMD_TYPE_TYPE` tag as the `type` kind. `is`, match arms and fields test the same pattern correctly.
*Fixed 2026-09-27* by the string-pattern compatibility audit (its defect #9): a pattern contract now proves only its domain (`string` or `symbol`) statically and leaves membership to the run-time check, as a range contract does, so named and inline pattern annotations work on `let` bindings and parameters, a non-matching string fails at run time, and an `int` or a symbol is rejected at compile time. Fixture `test/lambda/pattern_annotation.ls`. The entry stayed OPEN by oversight until the 2026-10-23 re-check, which found it passing. Record: [Lambda_Design_String_Pattern.md A.2](Lambda_Design_String_Pattern.md#a2-the-2026-09-27-audit-defects).

<a id="lr04-1"></a>**LR04-1 · "Unlimited" decimal is a 200-digit cap · RESOLVED 2026-08-28**
Literal, string, and arena ingestion now parse coefficients exactly, and
decimal `+`, `-`, and `*` use a local maximum-precision context so exact
results can grow beyond 200 digits. `g_unlimited_ctx.prec = 200`
(`lambda/core/lambda-decimal.cpp:46`) remains only the extended context for
documented inexact operations such as division and power; it is no longer used
to cap source literals or exact arithmetic under **S4.6.1**/S4.6.2. Regression:
`decimal_tiers` covers a 350-digit literal and a 53-digit fixed-tier product;
the decimal baseline passes.


<a id="lr04-3"></a>**LR04-3 · Trapping `mpd_get_ssize` can SIGFPE · RESOLVED 2026-09-05**
Decimal narrowing now uses `mpd_qget_ssize` and maps an invalid conversion to
the existing `INT64_ERROR` sentinel. Thus an out-of-range decimal cannot enter
libmpdec's trapping path; the native boundary remains total as required by
**S4.1.2**. Regression:
`LambdaDecimal.QuietInt64ExtractionRejectsOverflowAndInvalidComparison` covers
`9223372036854775808` without a signal.


<a id="lr04-4"></a>**LR04-4 · `decimal_cmp` swallows conversion failure as equality · RESOLVED 2026-09-05**
`decimal_cmp_items` now returns success separately from its order result. A
failed operand conversion is invalid ordering (and false for JS strict
equality), never equality; validator pattern matching also rejects it. This
preserves the poison/non-equality rule in **S4.2.3**. Regression:
`LambdaDecimal.QuietInt64ExtractionRejectsOverflowAndInvalidComparison` covers
an invalid Decimal operand.


## 5. Strings, symbols & vectors (LR05)

<a id="lr05-16"></a>**LR05-16 · Axis `sum`/`avg` of a ubyte array wrap modulo 256 · VERIFIED RESOLVED 2026-10-29**

**Original report (retained):**

Found 2026-10-20 while building the photo album demo's placeholder colours.
For a decoded `(H,W,4)` ubyte image, `sum(img, 0)` returns per-lane sums
reduced modulo 256: a 42-row column of alpha 255 sums to 214 (10710 mod 256),
and `avg(img, 0)` divides that wrapped sum, giving alpha 5.1 instead of 255.
The plain 1-D case `avg([[1,2],[3,4]], 0)` is correct, and `as_float(img)`
first gives correct results. The axis path is `array_num_reduce_axis`
(`lambda-vector.cpp:3974`); the result kind comes from
`reduce_result_decision`, which appears to keep the ubyte element type for
the collapsed lanes. Repro: load any JPEG with `load({data:..., thumbnail:64})`
and compare `sum(img, 0)[0]` with the column sum computed after `as_float`.

**Verified resolved 2026-10-29 (S10.2.4).** The preserved pre-change executable and current implementation already widen sized-integer axis sums and floating averages. `ledger_verified_semantics.ls` checks a ubyte image-shaped array's sums and averages on interp, auto and jit. No reduction source change is attributed to this pass.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr05-1"></a>**LR05-1 · `ndim` cap of 32 is unchecked in the helpers · RESOLVED (D1.9)**
`LAMBDA_ARRAY_NUM_MAX_NDIM` is the single rank cap. Construction, GC promotion,
and equality use it; `lambda/runtime/lambda-vector.cpp` now validates descriptor
rank at the shared shape/stride decode boundary before writing a caller's
fixed-rank buffer. Every vector, structural, reduction, mask, and image caller
converts a rejected descriptor to `ItemError`; direct native reduction returns
`NaN` after logging because its ABI is `double`. The regression injects an
out-of-range descriptor and verifies shape and matrix operations fail without
decoding it. This implements D1.9's malformed-input fail-closed rule.


<a id="lr05-2"></a>**LR05-2 · Not full UCA collation · RESOLVED (not a defect; ruled by S6.2.2)**
The former expectation was wrong: Lambda's normative total order is bytewise
UTF-8, with no locale collation or accent ordering. The utf8proc casefold path
is used only for markup tag/attribute matching. The stale comment at
`lambda/core/utf_string.cpp:57` should be corrected, but implementing UCA would
contradict **S6.2.2** rather than fix Lambda's operators.


<a id="lr05-5"></a>**LR05-5 · `fn_label` bypasses the runtime allocator with raw `malloc`/`free` · RESOLVED 2026-08-28**
The flood-fill stack was allocated with raw `malloc` and released with `free`,
so the operation bypassed the checked `memtrack` allocation contract and its
failure-injection path. The success path was leak-free, but the temporary
workspace was outside the runtime's ownership and failure accounting.

The stack now uses the existing `mem_alloc`/`mem_free` pair with
`MEM_CAT_TEMP`. This implements **D5.2.1** and lets allocation failure return
through the existing `ItemError` path, as required by **D5.2.2**. No new
data structure or design ruling was added.

Regression: `RuntimeShapeTransition.LabelStackAllocationFailureReturnsError`
arms `memtrack_fault_inject(0)` and verifies that `fn_label` reports the
workspace allocation failure. The complete representation suite passes 29/29;
`make test-lambda-baseline` passes 3977/3977.


<a id="lr05-9"></a>**LR05-9 · `++` on numeric arrays of different element types reinterprets bits · FIXED 2026-09-23**
`[1,2] ++ [3.5]` is `[1, 2, inf]`, `[1.5] ++ [2]` is `[1.5, 1e-323]`, and
`[1i8,2i8] ++ [300]` is `[1, 2, 44]`, on both tiers. `fn_join`'s same-type
shortcut (`lambda-eval.cpp:527`) tests only that both sides are
`LMD_TYPE_ARRAY_NUM`, then builds the result with the **left** element type
and copies the right payload's bytes under it. Contradicts **S5.3.1** (a
numeric array is representation only); the `++` operand table itself has no
ruling.
*Fixed 2026-09-23 (P4):* the shortcut now also requires both lanes to have the
same element type; a mixed pair falls through to the generic item path, so
`[1, 2] ++ [3.5]` is `[1, 2, 3.5]` and `[1i8, 2i8] ++ [300]` is `[1, 2, 300]`.
Record: [plan §13](<impl/Lambda_List_Fixes (done).md>).

<a id="lr05-10"></a>**LR05-10 · Sequence kind (list vs array) is not preserved anywhere (S2.5.6, S2.5.7, D3.3.1) · OPEN (found 2026-09-22)**
A 562-probe survey (`temp/spec_survey/listarray/`, both tiers) found the
result kind of every sequence operation decided by how the input was built,
not by its kind. Root causes: two list flags — `is_content` set by `list_end`
and by take/drop/slice/zip/reverse/`split`/`find`/the vector ops,
`is_spreadable` set by `array_spreadable` (`for`), `item_spread`, the child
queries, and `unique` (`lambda/lambda.h:1015`); the consumers disagree
(`array_push`/`list_push` splice only `is_content`, `array_push_spread` both,
`array_push_spread_all` every array — `collection_runtime.cpp:190`, `:385`,
`:486`; `lambda-data-runtime.cpp:1815`, `:1824`); array literals decide
spreading from **syntax** — a for-style list spreads only when a sibling is
written as `for` or `*` (`transpile-mir.cpp:20509`, `interp.cpp:2239`) — so
`let r = for (x in [1,2]) x; [r, 9]` is `[[1,2],9]`; and each function picks
its own result flag: `sort` → array (`lambda-vector.cpp:101`), `reverse`
keys on `!is_spreadable` (`:2409`), `unique` copies `is_spreadable` (`:2696`),
take/drop/slice/`[i to j]` make a **list** of a plain array or range
(`:2761`–`:2911`), `zip` always a list (`:4963`), `fn_join` (`++`) always an
array (`lambda-eval.cpp:441`), pipes always an array
(`transpile-mir.cpp:30053`, `interp.cpp:2896`), `order by` an array
(`fn_sort_by_keys` `:2494`, but an empty ordered result stays a list), typed
`int[]` admission rebuilds the value and drops the flag
(`lambda-eval.cpp:9918`), `x is list` is hard-coded false (`:2198`).
For-expressions never collapse (empty is a hidden non-null empty container,
one item is `[v]`); `(for …)[int]` and `(1 to 3)[int]` return `[]`
(`child_query_collect` `:3773`). Design: one kind flag, one result-kind
helper (`array_transform_copy_cert` is the nearest hook, `lambda-vector.cpp:165`),
value-decided spreading, collapse at every list-producing site.
Implementation plan: [`vibe/impl/Lambda_List_Fixes (done).md`](<impl/Lambda_List_Fixes (done).md>)
(also covers LR05-11, LR05-12, LR12-28, LR03-12, LR05-9 and the S2.6 content gaps).
*Partially resolved 2026-09-22 (P1):* one kind bit, value-decided spreading,
position-decided finish (void vs null), for-expression collapse, no list
normalization, `()`, `type()`/`is list`; the per-function result kinds (P2)
remain. Making `array_push` splice every list (it had spliced only
`is_content` lists) exposed the positional sites that had relied on for-lists
not splicing: a for-expression passed as one argument was spliced into the
rest list (`count_args(for (x in [1, 2]) x)` was 2, the LR09-9 invariant).
Every positional site — rest and argument lists (JIT, dynamic-call adapter,
JS timer packs, concurrency args), group/join/order keys and rows, path keys,
query matches, clones, set operators, element-copying transforms, `zip`,
index-addressed vector results, and the hosted-Python list operations — now
uses the verbatim append `array_push_verbatim` (D3.3.1).
*P2 landed 2026-09-22:* every sequence operation keeps its input's kind
through one finish (`seq_finish_kind`, `seq_operands_are_lists`,
`lambda-data-runtime.cpp`): sort/reverse/unique/take/drop/slice, element-wise
arithmetic, masks, and unary functions, `zip`, the set operators, `fill`, the
mapping pipe and `that` (`pipe_end`, both tiers), and for-expression windows
(`for_window`, in place ahead of the one collapse); `split`/`find` build
arrays; typed admission keeps the bit. What remains of the umbrella is the
slot-store image ([LR12-28](#lr12-28), P3) and text ([LR05-11](#lr05-11), P4).
Record: [plan §11](<impl/Lambda_List_Fixes (done).md>).
*P3 landed 2026-09-23:* slot stores take the array image
([LR12-28](#lr12-28) fixed) and insertions splice a list (`a[i] = list`,
`push`, typed arrays included).
*P4 landed 2026-09-23:* text walks as a sequence and rebuilds its own kind,
`++` follows S10.6.1's table, and `*` no longer marks its operand
([LR05-11](#lr05-11), [LR05-12](#lr05-12), [LR05-9](#lr05-9) fixed). The
umbrella's remaining part is the type families of P5
([LR03-12](#lr03-12)).

<a id="lr05-11"></a>**LR05-11 · Text sequence operations, `that`/pipe on scalars, and `++` do not follow S2.5.8, S10.1.2v2, S10.1.5v2, S10.6.1 · FIXED 2026-09-23**
`reverse`/`sort`/`unique` return a string unchanged (`lambda-vector.cpp:2396`,
`:2429`, "strings are singular"); `in` on strings is a substring test
(`lambda-eval.cpp:3814`, `strstr`) where S8.1.1/S2.5.8 rule character
membership; `that` and the mapping pipe over a string yield characters as a
spreading list rather than a string; `"s"[-1]` is `""` (S7.2.1 says `null`).
`5 that ~ > 3` is `[5]` (ruled `5`); `[1,2] that ~ > 9` is `null` (ruled
`[]`). `++`: `"a" ++ [1]` stringifies to `"a[1]"` and `[1,2] ++ 3` is an
error, where S10.6.1 rules `["a", 1]` and `[1,2,3]`; `null` is already the
identity. `keys`/`values`/`names` are not built in (S8.4.1v2 — deliberate).
*Partially resolved 2026-09-22 (P2):* `that` and the mapping pipe follow
S10.1.2v2/S10.1.5v2 for list, array, range, map, element, scalar, and null
sources (`5 that ~ > 3` is `5`, `[1,2] that ~ > 9` is `[]`, a list filtered
to nothing is `null`). The text operations, `in`, `"s"[-1]`, and `++` remain
(P4).
*Fixed 2026-09-23 (P4):* a string or symbol is walked by code point and a
binary by byte, so `reverse`/`sort`/`unique`/`take`/`drop`/`slice` rebuild the
source's kind from its characters; a filter over text always gives that kind
(`""` when empty) and a mapping gives it only when every result item belongs to
it (`"abc" |> upper(~)` is `"ABC"`, `"abc" |> ord(~)` is `[97, 98, 99]`) — the
checker types those results accordingly, without which the JIT folded
`("abc" that p) == ""` to false while the interpreter answered true. `in` is
code-point membership and `contains` keeps the substring test; an out-of-range
text subscript is `null` (S7.2.1). `++` follows S10.6.1's table: a sequence
operand decides the result before any text arm (`[1] ++ "ab"` is `[1, "ab"]`,
`[1, 2] ++ 3` is `[1, 2, 3]`), kind by S2.5.7, `null` the identity, maps and
elements rejected. `keys`/`values`/`names` stay out of scope (S8.4.1v2 —
deliberate). Record: [plan §13](<impl/Lambda_List_Fixes (done).md>).

<a id="lr05-12"></a>**LR05-12 · `*` spread mutates its operand and skips ranges (S12.3.5v2) · FIXED 2026-09-23**
`item_spread` (`lambda-data-runtime.cpp:2397`) sets the spread flag on its
operand, so `[*a, 3]` permanently turns `a` into a list; on the JIT the operand
may be a pooled constant literal (`transpile-mir.cpp:8148`), so
`fn g() => [1, "y"]` returns a list on every later call — JIT gives 3 items
where the interpreter gives 2 (repro
`temp/spec_survey/listarray/t/repro_spread_const.ls`). `[*(1 to 3), 9]` does
not spread the range; `[*null, 1]` keeps the null where `*null` splices
nothing. S1.6 violation on the JIT half.
*Fixed 2026-09-23 (P4):* `item_spread` is deleted. `*x` builds the list of x's
items — a sequence's items with a range materialized, nothing for null, any
other value (text included) as one item — and finishes by position like every
other list producer, so it splices where it lands, collapses at one item or
none, and `[*xs]` packages any value as an array. The operand is untouched.
Record: [plan §13](<impl/Lambda_List_Fixes (done).md>).

<a id="lr05-13"></a>**LR05-13 · Query results are lists of any length (S2.5.5v2; kind unruled) · FIXED 2026-09-23**
`fn_query` and `fn_child_query` (`lambda-eval.cpp:3728`, `:3822`) return a
container with the list bit set whatever it holds, so `e[element]` with one
match is a one-item list (`len` 1, spreads as an item) and with none an empty
list, where S2.5.5v2 says a list has at least two items. No ruling names the
kind of `e[T]` / `e?T`: read as a selection (S2.5.7) the result follows its
source — an array for an element, map, array, or range, a collapsing list for
a list — but query results placed in element content would then land as one
array item instead of splicing. Needs a ruling before the query functions
change. Repro `temp/p2/probe_query.ls`. Both tiers.
*Ruled and fixed 2026-09-23:* S8.2.4 — a type subscript is an accessor, so
`e[T]` and `e?T` yield the run `T*`: `null`, the match itself, or a list.
`fn_query`/`fn_child_query` finish through the list collapse and the checker
types the result open. The content-splicing worry above is answered by the
run: two or more matches splice by their kind bit, one lands as itself, none
as `null`, and `*e?T` packages any of them. Argument in
[Expr_Query §4.1](Lambda_Expr_Query.md). Fixture `test/lambda/query_kind.ls`.

<a id="lr05-14"></a>**LR05-14 · `str_rfind_byte` can return a position past the real last match · FIXED 2026-09-24**
`str_rfind_byte` (`lib/str.c:266`) scans backwards eight bytes at a time and returns the highest byte flagged by `_swar_has_byte` (`:279`).
- **Cause:** through borrow propagation, that test can also flag the byte just above a real match when that byte equals `c ^ 0x01`. The caveat is already noted in `str_count_byte` (`:404`). So a backward search can return the position just after the true last match.
- **Forward search is unaffected:** `str_find_byte` takes the lowest flagged byte, which is always a real match.
- **Callers:** every one-byte reverse search reaches it through `str_rfind` (`:321`):
  - Lambda `last_index_of` (`lambda/runtime/lambda-eval.cpp:6524`);
  - LambdaJS `String.prototype.lastIndexOf` (`js_string_find_position` in `lambda/js/js_runtime.cpp`);
  - Node-compatible `Buffer.lastIndexOf` (`lambda/module/node_core/node_buffer.cpp:1584`).
- **Reproduced 2026-09-24 on both tiers:** `last_index_of("dir/.hidden", "/")` is 4 and `last_index_of("abcdefgh", "b")` is 2, where 3 and 1 are right. LambdaJS `lastIndexOf` gives the same 4 and 2; Node gives 3 and 1.
- **Why tests missed it:** in `test/lib/test_str_gtest.cpp:218`–`221`, every match checked falls in the scalar tail.
- **Fix:** use an exact zero-byte mask for the backward scan, `~(((x & 0x7F…) + 0x7F…) | x | 0x7F…)`, and add both reproducers as tests.

*Fixed 2026-09-24 (string tuning P0):* the backward scan reads the highest flag, so `str_rfind_byte` now uses `_swar_has_byte_exact` (`lib/str.c`); each byte's sum stays below 0x100 and cannot flag a neighbour. Forward scans keep `_swar_has_byte`. Tests: `RFindByteSwarNeighbour` and `RFindByteMatchesNaive` (2,000 random buffers of every length 0–39 over an alphabet built around `c` and `c ^ 1`) in `test/lib/test_str_gtest.cpp`; golden cases 65–66 in `test/lambda/string_funcs.ls`; two lines in `test/js/string_methods.js`. Record: [string tuning P0](<impl/Lambda_Impl_String_Func_Tuning.md>).

<a id="lr05-15"></a>**LR05-15 · Indexing a non-ASCII symbol splits a character · FIXED 2026-09-24**
S2.5.8 has indexing and every sequence operation see a symbol as its code points.
- **Cause:** `item_at` (`lambda/runtime/lambda-data-runtime.cpp`, the `LMD_TYPE_STRING`/`LMD_TYPE_SYMBOL` case) starts from `is_ascii = true` and corrects it only for strings, which carry the flag. A symbol therefore always takes the byte-indexed fast path.
- **Reproduced 2026-09-24 on both tiers:** `'café'[3]` is the one-byte symbol `'\xC3'`, where `'é'` is right. By contrast, `len('café')` is 4 and `"café"[3]` is `"é"`.
- **Knock-on:** `reverse`, `sort` and the other text sequence operations read characters through `item_at` (via `vector_text_items`, `lambda/runtime/lambda-vector.cpp:304`). So `reverse('café')` is `'\xC3fac'` and `sort('bé')` is `'b\xC3'`: the byte `0xA9` is lost, and neither result is valid UTF-8.
- **Fix:** the UTF-8 path below the fast path already handles symbols correctly. Establish ASCII-ness for a symbol before choosing the path, either with `str_is_ascii` over its bytes or with an `is_ascii` bit on `Symbol`.

*Fixed 2026-09-24 (string tuning P0):* `item_at` decides a symbol's ASCII-ness from its bytes (`str_is_ascii`) instead of assuming it, so a non-ASCII symbol takes the UTF-8 path. On both tiers `'café'[3]` is `'é'`, `reverse('café')` is `'éfac'` and `sort('bé')` is `'bé'`. Golden case in the S2.5.8 fixture `test/lambda/text_sequence.ls`. Record: [string tuning P0](<impl/Lambda_Impl_String_Func_Tuning.md>).

## 6. C transpiler — legacy C2MIR (LR06)

**All nine issues are archived below as [LR06-R1…R9](#lr06-r1r9).** The C2MIR backend no longer exists in the tree.

## 7. MIR Direct transpiler & JIT (LR07)

<a id="lr07-59"></a>**LR07-59 · Three execution-profile tests retain Full MIR emission expectations · FIXED (2026-11-10)**

`LambdaOptProfile.ExecutedCallsAreCountedOnlyWhenEnabled`,
`ExecutedCallsCanBeAttributedToCaller`, and `CowBindingDoesNotReloadLiveOwner`
fail on both the helper-retirement release (SHA256
`0e17c8c569764b0619088296bdb93fc5bfadc2f6cfde2f433b4fa55ea536ee75`)
and the COW-site-attribution candidate. Semantic output, diagnostic TSV emission
and overflow checks pass. The failures require retired `_accept_u32_`,
`_shaped__raw0_`/`_shaped__raw1_`, `_main_`/`_capture_dynamic_` names, a
`fn_len_l` call, or two `cow_bind_var` calls. Current MVP uses `mvp_*` entries,
inlines the scalar/capture bodies and uses checked length helpers for these
fixtures. The ordinary non-profiled native capture also bypasses a COW helper.

The structural/counter oracles need an MVP audit that preserves their intent:
opt-in diagnostics, executed-call attribution, and no spurious GC roots or
safepoints (D6.3.1–D6.3.4, D7.3.1). Do not restore Full variants or add runtime
calls solely to satisfy old counter shapes. Assertions remain unchanged.

Reproduce with `LAMBDA_JS_OPT_EXE=<candidate> ./temp/mvp_regions_profile/test-opt.exe --gtest_filter='LambdaOptProfile.ExecutedCalls*:LambdaOptProfile.CowBindingDoesNotReloadLiveOwner'`.
Evidence: `temp/mvp_regions_profile/profile-units-control.log`,
`profile-units-candidate.log`, and the current TSVs under
`temp/lambda_opt_contract/`. The separate COW census regression was caused by
missing MVP site-wrapper selection and is fixed; it passes on the candidate.
This issue does not block the allocator assessment or COW-site fix.


Migration update (2026-11-10): the two executed-call tests now identify MVP
entries, inlining and the canonical checked length helper. The COW test is now
`CowBindingMarksInlineBeforeObservation`: it requires the native share-mark,
observed COW mutation and unchanged values, rather than Full's helper count and
retired physical caller. All three pass on the rebuilt release identified in
the [migration checkpoint](impl/Lambda_Impl_MVP_Optimization_Tests.md).
The separate diagnostic parity unit preserves roots, memory operations and
safepoints, including COW site attribution (D6.3.2–D6.3.3). No Full helper or
profiling event is restored.

<a id="lr07-62"></a>**LR07-62 · Native MVP immutable-array consumer fixture segfaults · RESOLVED (2026-11-10; private release unit qualification)**

On the exact installed debug CLI identified in LR07-60,
`LAMBDA_EXEC_BACKEND=jit LAMBDA_MIR_COMPILER=mvp LAMBDA_DISABLE_MIR_CACHE=1
./lambda.exe run test/lambda/proc/tune23_array_consumer.ls --no-log` terminates
with signal 11 on **3/3 isolated runs**. `interp` succeeds 3/3. The fixture reads
a split-produced string array through a typed consumer, then checks that a
later open alias mutation preserves its source. The optimization GTest
`LambdaOptAdmission.ImmutableArrayConsumerAdmitsOnce` expects
`[93, "one", 2, 42]` and bounded admission work. Array contracts, snapshots and
precise ownership must hold (D4.3.3, D6.3, S9.1.2). Root cause and regression
provenance are unconfirmed. Evidence:
`temp/mvp_optimization_coverage/isolated-exit-rechecks.json` and
`opt-results.json`; no fixture, golden or assertion is altered.

Release follow-up (2026-11-10): `ImmutableArrayConsumerAdmitsOnce` still exits
139 on the private host qualified in LR07-60. It already failed in the preceding
release report, so this remains a separate outstanding defect. Evidence:
`temp/mvp_remaining49/complete-opt.json`; root cause remains unconfirmed.

Resolution (2026-11-10, base `b3463551a` plus qualified diff): producer-domain
seeding omitted the preserved element domain from its builtin mutation audit.
After `alias.push(42)`, MVP still treated the alias as `string[]`; indexing
masked the integer payload and added the string tag. LLDB observed a string
Item with pointer 0x2a in formatting. The compiler now revokes that observation
for widening builtin writes (D4.3.3, S12.2.1v3). No formatter or sibling source
was changed. The unchanged consumer unit returns `[93, "one", 2, 42]`, with
zero mutable-value conversions, under normal and both poison-GC modes.
Qualified release SHA256:
`104fdc33ddc9cdefd42b39bb52b37b9c118903b417ed001913fd5e921eba9e83`.
The complete optimization gate passes 56/56 and emission passes 588/588;
all 288 semantic goldens pass both poison-GC modes. The installed debug
executable was not rebuilt; these results qualify the private release.
See [implementation/qualification](impl/Lambda_Impl_MVP_Optimization_Tests.md#final-five-optimization-units-2026-11-10)
and `temp/mvp_opt_remaining5/qualified-*.json`.


<a id="lr07-64"></a>**LR07-64 · MVP string-tail fixture misses its copy-work contract · RESOLVED (2026-11-10; private release unit qualification)**

`LambdaOptStrings.TailAccumulatorCopiesLinearBytes` at
`test/test_lambda_opt_gtest.cpp:322` runs
`test/mir/lambda/string_builder_tail.ls` on the LR07-60 installed debug CLI.
Its semantic-output checks pass, but the profile reports **0 in-place appends**
against a minimum of 120 and **8,435 copied bytes** against a ceiling below
1,024. The fixture includes a 128-iteration final string accumulator plus
snapshot, later-argument observation and error controls. Preserve those value
semantics while investigating the missing copy-work improvement (S9.1.2,
D8.6.1). `TypedHyphenUsesStringSpansAndOneTableAdmission` also exceeds its
append-call ceiling: 19,275 against a limit below 15,000. The observations are
allocation/call counters, not wall-clock benchmark regressions. Whether the
cause is absent MVP tuning, changed admission or accounting is unconfirmed;
do not relax the ceilings without tracing the actual work. Evidence:
`temp/mvp_optimization_coverage/opt-results.json` and the profile TSVs under
`temp/lambda_opt_contract/` (the latter may be overwritten by later unit runs).

Release follow-up (2026-11-10): safe final-owner string append and self-tail
reuse now pass the unchanged tail-copy contract: **125 in-place appends,
370 copied bytes and four freezes**. Snapshot, later-argument observation and
error goldens pass, including both poison-GC modes (S9.1.2–S9.1.3).
`TypedHyphenUsesStringSpansAndOneTableAdmission` remains red at 19,275 append
calls; its ceiling stays unchanged. Evidence:
`temp/mvp_remaining49/complete-opt.json` and archived profiles under
`temp/mvp_remaining49/complete-profiles/`. At that checkpoint the issue
remained partial pending hyphen/debug qualification.

Resolution (2026-11-10, base `b3463551a` plus qualified diff): the remaining
hyphen gap came from MVP discarding slice's registry result relation as `any`.
String/Null/Error producer facts now enable span concatenation fusion while
classifying Error before pointer conversion and preserving absent/fractional
bounds (S7.1.2, S7.9.3). The unchanged hyphen script records 11,091 appends,
below its original 15,000 ceiling, and one table admission. The earlier string
self-tail fix also remains green. All five repaired optimization units pass
normal, forced/poisoned and seeded/poisoned modes; cost ceilings are unchanged.
Qualified release SHA256:
`104fdc33ddc9cdefd42b39bb52b37b9c118903b417ed001913fd5e921eba9e83`.
The complete optimization gate passes 56/56 and emission passes 588/588;
all 288 semantic goldens pass both poison-GC modes. The installed debug
executable was not rebuilt; these results qualify the private release.
See [implementation/qualification](impl/Lambda_Impl_MVP_Optimization_Tests.md#final-five-optimization-units-2026-11-10)
and `temp/mvp_opt_remaining5/qualified-*.json`.


<a id="lr07-63"></a>**LR07-63 · MVP rejects the recursive array-witness emission fixture · RESOLVED (2026-11-10; private release unit qualification)**

During the LR07-60 unit audit,
`LAMBDA_EXEC_BACKEND=jit ./lambda.exe run
test/mir/lambda/tune31_recursive_array_witness.ls` exits 1 with E501 at line 4:
`Lambda MIR MVP: inlined error effect was not planned`. The emission fixture
expects successful compilation/execution. Planner and inlining effects must
agree before publication (D8.2.5, D6.3.2). The failing compiler diagnostic is
confirmed on the identified installed binary; the underlying proof/plan defect
is not diagnosed. Evidence:
`temp/mvp_optimization_coverage/emission-results.json`. Do not treat this as an
obsolete sidecar selector or weaken effect verification to accept it.

Resolution: MVP classified recursive array parameters using only their declared
contract. An inferred array was treated as scalar and lost its recursive extent
proof; a checked store then appeared inside an inlined frame planned infallible.
`function_has_arrays` now reads the current MVP binding contract, with declared
fallback for imported formals that have no local binding. The effect verifier
remains enforced (D6.3.2). The guarded body emits its native scaled store and
recursive call; the checked sibling retains both COW setters. The golden `10 4`
passes native JIT, MIR interpreter and forced/seeded poison-GC modes. Final
release SHA256: `cb1fac1e77f2b7ac74163f3be0c0b1734446c9289148deca629a738af11ee8ef`.
See [implementation and qualification](impl/Lambda_Impl_MVP_Optimization_Tests.md#remaining-fixture-follow-up-2026-11-10)
and `temp/mvp_fixture_followup/record-backend-parity.json`.

<a id="lr07-20"></a>**LR07-20 · JIT: an imported function's default arguments are not applied · VERIFIED RESOLVED 2026-10-29 (found 2026-09-25)**

**Original report (retained):**

A module with `pub fn h(a, b = 42) => [a, b]`, imported with `import .mod.dm`: `h(1)` is `[1, 42]` on T0 and `[1, null]` on the JIT (S1.6). Reported by the LR07-17 investigation, reproduced 2026-09-25.

**Verified resolved 2026-10-29 (S1.6).** Imported `h(1)` now yields `[1, 42]` on interp, auto and jit, including the preserved pre-change executable. Permanent coverage: `mod_ledger_defaults.ls` and `ledger_verified_semantics.ls`. No default-argument implementation change in this pass.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr07-39"></a>**LR07-39 · JIT: a default that names an earlier parameter is evaluated in the caller (S1.6) · VERIFIED RESOLVED 2026-10-29 (found 2026-09-26, while fixing LR07-19)**

**Original report (retained):**

Take `fn h(a, b = a, c = 0) => [a, b, c]`. `h(2)` is `[2, 2, 0]` on T0 and an error on the JIT, which logs "mir: undefined variable 'a'". `h(1, c: 5)` is `[1, 1, 5]` on T0 and `[1, error, 5]` on the JIT. The JIT's direct-call lowering fills a missing argument by transpiling the parameter's default in the calling function, where the callee's parameters are not bound. `doc/Lambda_Func.md` documents the form (`fn make_rect(width: int, height = width)`). The dynamic path is right, since the callee's wrapper evaluates the default (`emit_optional_argument_value`): a method with `fn r(a, b = a)` gives `t.r(2)` as `[2, 2, ...]` on both tiers.

**Verified resolved 2026-10-29 (S1.6).** Earlier-parameter defaults, both positional and with a later named argument, already evaluate in the callee on the preserved pre-change executable and all current tiers. `ledger_verified_semantics.ls` retains both cases. No default-argument implementation change in this pass.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr07-48"></a>**LR07-48 · A pattern type named from another module resolves against the importer's type list (S11.1.2v4) · VERIFIED RESOLVED 2026-10-29 (found 2026-10-21, while porting Readability.js)**

**Original report (retained):**

With `pub type ws = \("\s" | "\u00A0")` in `pat.ls`, an importer's `"\u00A0" is ws` is `false` and logs `const_pattern: invalid index 2` on both tiers; `find(s, ws)` and passing `ws` as a value fail the same way. A pattern reference compiles to `const_pattern_with_tl(pattern_index, <current module's type_list>)` (`transpile-mir.cpp:10539`; T0 `interp.cpp:5777`, `:6337`), but an imported definition's `pattern_index` indexes its own module's list. Composing the name inside a local island (`\(ws+)`) works, because the island recompiles the regex in the importer. `ensure_pattern_compiled` also appends an imported, not-yet-compiled definition to the importer's list, so the index's meaning depends on compile order. A qualified name is not accepted inside an island (`\(p.ws+)` is a parse error). Fix: resolve an imported pattern through its defining module (its type list, or the stable `TypePattern*` itself). Workaround in use: `lmd/package/doc/readability/text.ls` ([Lambda_Pkg_Readability.md](Lambda_Pkg_Readability.md) RD-O2).

**Verified resolved 2026-10-29 (S11.1.2v4).** Imported patterns now resolve through their declaration-owned `TypePattern`, rather than an importer-relative index. The preserved executable already passes the imported-pattern probe. `ledger_verified_semantics.ls` covers imported matching and `find` on interp, auto and jit. This does not add qualified-name syntax inside pattern islands; package source is unchanged.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr07-52"></a>**LR07-52 · Structural map grouping fragments equal surface bindings (S5.6.1v2 / S5.6.2) · FIXED (2026-10-29; full Lambda baseline 8,395/8,395)**

Map grouping hashed and compared allocation identity, despite recursive `==`.
Eden's expanded summer view emitted 2,253 meshes and exhausted the unchanged
4,096 graphics-resource quota. Map keys now hash sorted fields recursively and
compare through value equality; materialized numeric/boxed arrays share their
value hash. Precise roots retain allocating reads and sorted key storage.
Paired grouping and Procart batching fixtures reproduce the defect on the
preserved executable. The wider collection comparison-error boundary remains
SO50. Full Lambda baseline passes 8,395/8,395; the expanded Eden yearly replay passes 42/42. [Repair record](impl/Lambda_Impl_Eden_Engine_Repairs.md#structural-map-grouping--lr07-52).

<a id="lr07-50"></a>**LR07-50 · Seeded foliage replay changes after JIT execution (S1.6 / S12.1.1v3) · FIXED (2026-10-28; qualified with inherited baseline residue)**

A wide numeric argument in `lambda_dynamic_call` could point into the temporary
argument List's owned scalar tail. Copying its Item into precise roots did not
stabilize that interior payload when the List's data compacted (**D5.3.1**).
A four-argument callback reproduced a live u64 seed changing to reused storage
while allocating; direct calls retained the same seed. The dynamic ABI now
snapshots wide payloads into the caller's number extent before adaptation or
invocation (**D6.2.3 / D6.3.3**), with checked stack exhaustion. No Procart
algorithm, golden or tier override changed. The new paired scalar-ownership
fixture fails the preserved pre-fix executable and passes interp/AUTO/JIT with
forced GC, including a JIT collection-every-allocation poison run. The unchanged
full foliage gate passes. [Repair and qualification record](impl/Lambda_Impl_Eden_Engine_Repairs.md).

<a id="lr07-51"></a>**LR07-51 · Raising procedure float assignment emits an Item tag shift on a double (D2.3.4–D2.3.5) · FIXED (2026-10-28; qualified with inherited baseline residue)**

Eden's audio module failed forced-JIT compilation with `ursh` operand 2 typed
as double. A native float assignment published an Item descriptor, and the
procedural side-effect consumer inspected that register's supposed tag. The
assignment producer now reuses the stored binding's actual carrier descriptor;
error-tag guards consume only boxed Item results. The paired numerical-filter
regression fails on the preserved pre-fix executable and passes on fixed
interp/AUTO/JIT. The original animal-life/audio-import fixture also passes the
model worker's 28 checks on forced JIT. No vendor or audio algorithm changes.
[Repair and qualification record](impl/Lambda_Impl_Eden_Engine_Repairs.md).

<a id="lr07-22"></a>**LR07-22 · JIT: a list spliced into a float array is read back as raw bits · FIXED 2026-10-28 (found 2026-09-25)**
`var d = [1.5, 2.5]; d[0] = (7, 8)` splices the list (S2.5.6) on both tiers, but `[d[0], d[1], len(d)]` is then `[7, 8, 3]` on T0 and `[1.344974619049454e-284, 1.3449746190494543e-284, 3]` on the JIT, which keeps reading the old float lane. The investigation points at `mir_store_may_change_elem_type`, which misses a list right-hand side. S1.6. Reported by the LR12-27 investigation, reproduced 2026-09-25.

**Resolution (2026-10-28).** S1.6; D4.3.3: representation-changing list stores invalidate the old float element witness. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr07-28"></a>**LR07-28 · JIT: an untyped array keeps its initializer's element lane after a store widens it · FIXED 2026-10-28 (found 2026-09-25)**
```
fn get(flags, i) => flags[i]
fn dyn(v) => v
pn main() {
    var m = fill(3, true)
    m[2] = "x"
    print(get(m, 2))              // T0 "x"; JIT false
    for (b in m) { print(b) }     // T0 true true x; JIT true true true
    var nums = [1, 2, 3]
    nums[2] = "x"
    for (k in nums) { print(k) }  // T0 1 2 x; JIT 1 2 0
    var n = fill(3, 1)
    n[2] = dyn("y")
    print(n[2])                   // T0 "y"; JIT inf (a float fill reads raw bits)
}
```
A store may widen an unannotated `var` array (S9.1.6), but the array's inferred element type stays its initializer's, and three JIT consumers still trust it:
- the for-in binder unboxes each element by that type;
- a call to an inferred `T[]` specialization skips the argument's admission on the static type (`mir_boundary_is_redundant`), and the specialized body reads the packed lane unguarded;
- `fill(n, v)`'s unguarded element witness (P4-3.1) survives a store whose value type is unknown, because `mir_store_may_change_elem_type` admits unknown values for int and float (it rejects them only for bool).

Inference must not change a result (D4.3.1), and an inferred narrowing belongs to its binding only while no store can retag the lane (D4.3.3). The fix is a design choice between widening the binding's type at such a store and guarding these reads, which costs the numeric loops the "provably converts" rule protects. Pre-existing on HEAD. [LR07-24](<Lambda_Issue_Ledger (fixed).md#lr07-24>) fixed the bool index read, which had the same flaw.

**Resolution (2026-10-28).** S1.6; D4.3.3: mixed stores invalidate bool specialization and iterator element witnesses; numeric call edges retain carrier guards. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr07-30"></a>**LR07-30 · A range-typed `var` changes its member's representation on the JIT (S1.6) · FIXED 2026-10-28 (found 2026-09-25, while fixing LR03-18)**
```
pn main() {
    var v: 1 to 5 = 3
    v = 4.0
    print([v, type(v)])    // interpreter [4, float], JIT [4, int]
}
```
A range admits `4.0` as a member (S11.1.3), and a member keeps its own carrier. The JIT's `let`/`var` lowering binds a range-typed declaration on its initializer's carrier (`declared_range_contract` in `transpile_let_stam`), so the later float is stored into the int lane. A union `var` had the same fault and is boxed for it (G6, `union_contract_boxed`). Reproduces on the binary from before the [LR03-18](<Lambda_Issue_Ledger (fixed).md#lr03-18>) fix, which kept this carrier choice unchanged.

**Resolution (2026-10-28).** S1.6; S11.1.3: range-annotated mutable members retain a boxed carrier and their own value kind. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr07-43"></a>**LR07-43 · JIT: an `any` value assigned to an int-inferred `var` is truncated to the int lane (S12.2.1) · FIXED 2026-10-28 (found 2026-10-05, while writing the jq benchmark translations)**
`let data = parse("[1.5, 2.25]", 'json')^; var t = 0; ... t = t + data[j]` ends with `t` = 3 on the JIT and 3.75 on T0. The JSON orders' `total = total + qty * price` lost every fraction the same way. The declaration-time widening (`transpile_let_stam`'s `mir_nested_control_writes_binding` scan) boxes the binding only when an assignment's carrier is predicted `float`. An `any` right-hand side keeps the int lane, and each assigned value is coerced into it. S12.2.1 lets an unannotated `var` change type and forbids silent corruption, so an `any` assignment must either widen the binding or keep it int only behind a runtime proof. Boxing every such binding at the declaration costs untyped loops their int lanes, so it needs a performance decision before it is fixed. The jq translations sidestep it by starting float sums at `0.0`, which is faithful because jq numbers are doubles.

**Resolution (2026-10-28).** S12.2.1; D2.3.4-D2.3.5: unknown writes widen inferred bindings before loop emission; closed native and enforced scalar-return proofs retain their lanes. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr07-1"></a>**LR07-1 · Numeric semantic result and physical representation were coupled · RESOLVED 2026-09-14**
Every Lambda AST family now enters `transpile_expr_value()` and publishes a
`MirValue` carrying the full `Type*` contract and its actual `ValueRep`. The
legacy raw-register expression shim is absent. Consumers request their needed
carrier through `em_require_rep()` and read a lowered value's carrier only
through `mir_value_carrier_type(MirValue)`; they do not recreate it from the
AST or from `MIR_reg_type()`.

The final audit replaced post-lowering carrier re-derivations in machine-count,
loop binding/filter/condition, multidimensional-index, bitwise, pipe, path, declarator,
and edit-index lowering. `mir_expr_carrier_type()` remains a pre-lowering
planner only, using AST/lowering facts to select an emission path; it never
observes an emitted MIR register. This enforces the four-authority split in
**D2.3.4–D2.3.5**: semantics in `Type*`, planned representation in lowering,
emitted representation/provenance in `MirValue`, and physical register class
only in named physical helpers.

Regression evidence: `ValueRepresentationTest` covers canonical contracts and
fail-closed carrier transitions; `index_value_rep.ls`,
`bitwise_lane_preservation.ls`, `proc_assignment_error_carrier.ls`, and
`proc_var_type_widen.ls` pass under eager JIT. The compiler audit finds no
`transpile_expr_reg_legacy` or `legacy_expr_value` symbol and no semantic
`MIR_reg_type()` query in Lambda expression lowering.

<a id="lr07-4"></a>**LR07-4 · Type widening is truncate-or-box · RESOLVED 2026-09-14**
`transpile_assign_stam` now preserves both the declared destination contract
and the producer's physical carrier. A FLOAT assigned to a declared `int`
crosses `emit_checked_boundary` before any lane conversion, so a non-integral
value returns E201 instead of reaching an incompatible move or a lossy cast.
An inferred `var` that is written with a wider scalar in a control region is
pre-widened at its declaration, ensuring every path observes one boxed carrier.

The remaining boxed-to-native assignment arm now tests `ItemError` before
unboxing. An `any` producer that yields an error therefore exits on the error
channel; it can never be decoded as `0`, `0.0`, or `false` in a native local.
This implements the destination-admission rule in **S7.8.1** and keeps the
carrier/value distinction required by **D2.3.4–D2.3.5**. The old division-zero
example was stale: **S4.5.1–S4.5.3** define computed zero divisors as numeric
poison, not `ItemError`.

`MIR_D2I` remains only in the guarded float-index normalization path; an
out-of-domain magnitude maps to a non-indexable value that every bounds path
rejects, so it is not an assignment-widening conversion.

Regression: `test/lambda/proc/proc_assignment_error_carrier.ls` covers an
`any`-returned `ItemError` assigned to an inferred native `var value = 7`, an inferred loop
widening to `1.5`, and rejection of `1.5` at a declared `int` assignment.
It produces `[true, 1.5, true]` under both `LAMBDA_TIER=jit` and the default
tier. `proc_var_type_widen.ls` also passes under eager JIT.

<a id="lr07-5"></a>**LR07-5 · AST “effective type” carrier guessing · RESOLVED 2026-09-14**
The Lambda MIR Direct `get_effective_type` helper and its cited source anchor
are gone; the former line now belongs to unrelated import-prototype emission.
Every emitted expression instead publishes a `MirValue` with its semantic
contract and actual `ValueRep`, and consumers convert only through
`em_require_rep()` under **D2.3.4–D2.3.5**. This removes the original failure
mode: interpreting a boxed `Item` as a native scalar merely because the AST
retained a precise type.

`mir_expr_carrier_type` remains solely a pre-lowering planning oracle. Its
unproven, fallible, control-flow, and mixed-representation cases fail closed to
the boxed Item carrier, while emitted values preserve the exact producer fact.
The audit found no reproducible non-identifier stale-type boxing failure. Any
future planner coverage gap belongs to the broader LR07-14 representation audit,
not this retired helper defect.

<a id="lr07-10"></a>**LR07-10 · Out-of-bounds index semantics differed by type · RESOLVED 2026-09-14**
`MIR_INDEX_OOB_FLOAT_ZERO` is removed. `emit_checked_index_load` now emits the
reserved nullable-float lane for every native-double out-of-bounds path, even
if a future policy accidentally omits the explicit float-null classification.
The Item boundary translates that lane to `null`; `0.0` is no longer an OOB
fallback. This implements total invalid reads under **S7.1.1v3** while retaining
the semantic/carrier split of **D2.3.4–D2.3.5**.

Regression: `proc_nullable_float_lane_read.ls` and
`proc_nullable_lane_comparisons.ls` pass under eager JIT, alongside the
general OOB-read coverage in `oob_read_null.ls`.

<a id="lr07-r13"></a>**LR07-R13 · Nested `for` sources ignored their axis on the JIT tier · RESOLVED 2026-10-12**
The nested-source emitter in `transpile-mir.cpp` walked every second and later
source with `item_at` and a machine length, whatever axis it was written with.
`[for (z in [0], k at m) k]` gave `[null, null]`, `in` over a map or element
missed its names and attributes, and `of` bound values instead of positions;
the T0 interpreter was right throughout, so goldens on the `auto` tier never saw
it (**S8.1.1v2–S8.1.3v2**, **D8.3.1** tier agreement). Every MIR loop emitter
now opens its sources through one protocol, `mir_open_loop_source`, and binds
through `mir_bind_loop_member`. A nested source's key list lives in a slot zeroed
before the outer loop and released at both its own end and the outer end, so a
`break` cannot leak its exact GC roots (**D6.4.2**). Verified by the nested-axis
cases on both tiers and the Lambda baseline.

<a id="lr07-r7"></a>**LR07-R7 · Precise-root classification trusted dishonest static types · RESOLVED 2026-09-13**
The producer and consumer halves now share the value-side TypeId
classification: `mir_value_type_id` handles the overloaded `LMD_TYPE_TYPE`,
and `lambda_gc_value_class` fails closed when the semantic contract is
unresolved. This preserves the precise RootFrame/Rooted ownership required by
**D2.3.4–D2.3.5** and **D6.4.2** without restoring conservative native-stack
scanning.

`LAMBDA_ROOT_WITNESS=2` covers named locals and expression temporaries across
may-GC calls. The current whole-corpus sweep reports zero violations, while the
negative control reproduces the pre-fix violations; focused fixtures also pass
with forced GC and freed-object poisoning. The collector-side duplicate is
archived as [LR08-R3](#lr08-r3).

<a id="lr07-15"></a>**LR07-15 · Object methods read the receiver as zero on the eager JIT tier · RESOLVED 2026-09-03**
An SI3v2 tier-divergence: the same script yields different results under
`LAMBDA_TIER=jit` than under `interp`/`auto`. Implicit receiver-field reads
inside an object method body evaluate to 0 on the eager whole-module MIR path.
Probe (commit `ababcb674`, **before** any 2026-09-03 change — verified by
stashing): `test/lambda/object.ls` with `type Counter { value: int, fn
double() => value * 2, fn add(n: int) => value + n }` and `let c = <Counter
value: 5>` gives `c.double()` = **10** and `c.add(3)` = **8** on `interp`, but
**0** and **3** on `jit` — the `3` shows `value` itself reading 0, not the
multiply failing.

Companion symptom, same root: a `pn` method's mutation is lost. `pn bump() {
value = value + 1 }` on `<Counter value: 5>` leaves `c.value` = 5 under `jit`
and 6 under `interp` (`temp/probe_pn_call.ls`).

Why it was not caught: the baseline runs the default AUTO selector, which routes
these scripts to T0, so `object.ls` passed at 4079/4079 while the JIT path was
wrong. Any corpus tier-parity sweep must set `LAMBDA_TIER` explicitly.

**Root cause — one missing back-pointer.** `binding_node_set_entry`
(`build_ast.cpp:2180`) wrote the `NameEntry` back onto its declaring node for
`AST_NODE_VARIABLE_DECLARATOR` and `AST_NODE_PARAM` only. An object type's field
scope-helper is an `AST_NODE_KEY_EXPR` (`direct_object_add_field` and the
base-inheritance copy at `:6910`/`:6986`), so `field_ref->entry` stayed NULL and
the `shape->binding = field_ref->entry` beside it stored NULL — even though
`ShapeEntry::binding`'s own comment (`lambda-data.hpp:316`) says object-method
field lowering depends on it.

That NULL was invisible to T0, which resolves an object-field read by *name*
against `method_self` (`interp_read_binding`), and fatal to MIR, which matches
variables by *binding identity, not spelling* (`mir_var_for_ident`,
`transpile-mir.cpp:2209`). The method prologue loaded each field from `self` and
called `publish_var_binding(mt, field_name, se->binding)` with NULL, so the
locals were registered under no binding; every implicit read then fell through
`transpile_ident_value` to its "undefined variable" arm. The write half failed
the same way: the epilogue's write-back (`:25701`) looks the local up with
`mir_var_for_binding(field->binding)` and found nothing, so a `pn` method's
mutation was dropped.

**Fix:** admit `AST_NODE_KEY_EXPR` in `binding_node_set_entry`. One arm, both
halves — reads and the `pn` write-back — on both tiers. Fixtures:
`test/lambda/object_method_receiver.ls` (read, inherited fields, float
unboxing) and `test/lambda/proc/object_method_write.ls` (write-back); both are
byte-identical under `LAMBDA_TIER=interp` and `=jit`, as is `object.ls`.
Baseline 4082/4082.

*Measurement note:* the tier selector is the `LAMBDA_TIER` environment
variable. `./lambda.exe jit run f.ls` is **not** tier selection — `jit` consumes
`run` as the script name and the file never executes (`nodes=0`, prints
`null`). Two wrong conclusions in this investigation came from that form.


<a id="lr09-8"></a>**LR09-8 · `len(element)` violated the S8.3.1 length law · RESOLVED 2026-09-03 (USER ruling)**

S8.3.1v2 states the law — `len(x)` is the number of iterations `for (i in x)` performs — and gives `len(<e a:1, b:2, "t">)` = **3** as its own example. The element arm of `fn_len` returned the child count alone, so that expression answered **1** while `[for (x in e) x]` yielded three members. Ruled closed by the user: element length is attribute count plus content-item count, for structural and nominal elements alike.

Fixed in the ELEMENT arm of `fn_len` and in `fn_len_e`, the JIT's specialization for a statically-element argument — both now `map_attr_count((Map*)elmt) + elmt->length`, so the two tiers cannot drift apart. `len_iter_law.ls` no longer records a divergence; it pins the law. The verified walk order is attribute VALUES first, then content items: `for (x in <div id:"a", cls:"b", <p "x"> <q "y">>)` yields `["a", "b", <p "x">, <q "y">]` and `len` is 4.

The fallout is real and is tracked separately as [LR09-9](#lr09-9): the change moves 44 corpus goldens, of which only 6 are the bare length number.


<a id="lr09-9"></a>**LR09-9 · The `len(e)`-bound child walk, and the `content(e)` accessor that replaces it · RESOLVED 2026-09-04 (USER ruling)**

Closing LR09-8 removed the accident that made `for (i in 0 to len(e) - 1) e[i]` a correct child walk. An IntKey subscript reaches only children (S8.2.1v4) while `len` now also counts attributes, so the loop overran and `e[i]` read `null` past the last child. It was **not** merely inefficient: the phantom nulls are indistinguishable from real children, and three shapes of silent corruption showed up — a schema validator reporting each null as *"Scalar content is not permitted directly under \<graph>"*, a rebuilt content list gaining trailing nulls, and a `group by` aggregate turning `total: 15` into `null`.

**Ruled: `content(e)`**, a system function returning the element's content sequence. `len(content(e))` is the child count and `content(e)[i]` the child index walk, so the arithmetic disappears rather than being re-spelled. Rejected alternatives: `e.content` (dot resolves the key domain first under S8.2.2v2, so it would silently return a user attribute named `content` — and `content` is a live child/attr name across the graph schema) and `size(e)` (a second length-ish name, reintroducing exactly the confusion LR09-8 removed, and no way to index).

**It is a read-only VIEW, not a copy** (USER): the returned Array shadow-copies the element's content meta fields — items pointer and length — and never copies the item slots, so a per-node walk stays allocation-free. Borrowing reuses the container view contract ArrayNum already had: `is_view` set, `is_mutable_view` clear, and `extra` holding an `ArrayNumShape` whose `base` is the owning element. Write-through is deliberately deferred; `fn_array_set` refuses a read-only view.

**Three defects the view surfaced, each worth remembering.** (1) The view must be **rooted across the descriptor allocation** — that allocation can collect, and with conservative stack scanning retired a view held only in the C frame is invisible, so it was reclaimed mid-construction and its slot handed to the next array; `content(e)` then returned an unrelated later array. (2) The descriptor is nursery data and must be **promoted** in the compact pass, or `extra` dangles after the zone reset. (3) An element's items buffer **moves**, so the view is excluded from owned-data compaction and instead rebound from its base — forcing the base's promotion first, since the sweep order is arbitrary. All three only appear under `LAMBDA_GC_FORCE_EVERY`.

**Four runtime consumers were real bugs, not migrations** — every place that pairs a count with an IntKey read, since an IntKey reaches content only (S8.2.1v4) while `len` now also counts attributes. Found by test failure: the **mapping pipe**, which sized its traversal with `fn_len`, so `g |> ~["amount"]` gained a null row per attribute and poisoned `sum` — its own comment already said elements pipe over content. Found afterwards by audit, with NO test covering them: **`last`** (`e[last]` read `null` instead of the final child, on both tiers) and the **set operators** `fn_union`/`fn_intersect`/`fn_exclude` plus the mixed-type array concat (`e | f` leaked a trailing `null`).

All five now call one shared `extern "C" int64_t fn_seq_count(Item)` — the count of positions a positional traversal visits, which is content length for an element and `fn_len` otherwise — so the rule has exactly one definition and cannot drift between the tiers. `slice`/`drop`/`take_last` need no change: `vector_length` returns -1 for an element, so those refused elements before this ruling and still do.

*The audit is the lesson.* The pipe surfaced as a golden diff; `last` and the set operators did not, because no fixture exercised them on an element. Grepping for `fn_len` callers that feed an index was what found them, and that is the check to repeat if the length law ever moves again.

That gap is now closed by `test/lambda/element_content_axes.ls`, which pins both axes together — `len` as attributes-plus-content equal to the iteration count, `content()` as the child sequence, an IntKey reading `null` past the last child, `last`, the mapping pipe, the three set operators, the degenerate shapes (bare, attributes-only, content-only), a nominal element, and a `group by` element where the key attribute is counted by `len` but not by `len(content(g))`. It was verified to FAIL, not merely to pass: reverting `fn_seq_count` to `fn_len` makes `e[last]` collapse to null and the pipe grow two phantom rows, which is exactly the silent breakage that shipped unnoticed.

**Migrated call sites** (`content()` everywhere): `graph/model.ls` `element_children`/`child_items`, `graph/transform/content.ls`, `graph/transform/html.ls`, `editor/mod_edit_schema.ls` `children_array`, and `math/optimize.ls` — where `can_merge` tested `len(a) != 1` meaning *exactly one child*, so a single class attribute silently disabled all span merging. Fixtures using the idiom to express a child walk were migrated the same way rather than re-baselined; only 6 goldens changed, all bare length numbers.

**Resolved 2026-10-20 by FC1-B / S14.1.1v2** ([Expr_For_Clauses §6.1](Lambda_Expr_For_Clauses.md#61-keys-are-bindings-the-group-is-an-array-fc1-b)): `into g` now binds an array of the group's rows and each key is bound by name, so `len(g)` is the row count. The note below records the wart as it stood. **Was still open, and worth a ruling of its own:** a `group by … into g` binds an element whose attributes are the group key, so `len(g)` now counts the key alongside the members and member count must be spelled `len(content(g))`. That is correct under S8.3.1v2 but is an ergonomic wart on the group-by surface.

<a id="lr07-16"></a>**LR07-16 · Dynamic calls ignore argument names · FIXED 2026-09-25**
`fn f(a, b) => a - b; let g = f` then `g(b: 1, a: 5)` returns `-4` on both
tiers where the direct call `f(b: 1, a: 5)` returns `4`: a call through a value
binds named arguments positionally, silently. `ast_resolve_call_args` needs the
callee's declaration, which a dynamic call does not have. Either reject named
arguments on a dynamic callee or resolve them against the runtime signature
(`Function::fn_type`).

*Fixed 2026-09-25:* S12.3.2 and D7.2.2 already rule it: a dynamic call with named arguments is rejected. `resolve_call_body` (`build_ast.cpp`) now reports E212 at the first named argument when the callee is neither a system function, a resolved object method, a direct function (`ast_direct_call_function`) nor a type conversion. Every shape that had bound positionally — a `let`-bound function, an arrow, a `fn` parameter, a map-field function, an immediately invoked arrow — is rejected on both tiers; direct and module-aliased calls still bind by name. A compile scan of all 1,934 tracked `.ls` files found no caller relying on the old binding, and `doc/Lambda_Func.md` now states the rule. Fixture `test/lambda/negative/semantic/named_arg_dynamic_call.ls` (`NegativeScriptTest.NamedArgumentsNeedStaticallyKnownCallee`). A statically resolved object method still binds named arguments by position: [LR07-19](#lr07-19).

<a id="lr07-17"></a>**LR07-17 · JIT: an imported `pub let` holding an int literal reads `0` · FIXED 2026-09-25**
A module with `pub let A = 10` and `pub let B = 1 + 2`, imported with
`import .m`, gives `[A, B]` = `[0, 3]` on the JIT and `[10, 3]` on the
interpreter. Computed values, floats, strings, and arrays import correctly, and
`A` reads correctly inside the module's own functions. Probable site:
`load_module_var_slots` (`transpile-mir.cpp:7733`) — the literal never reaches
its slot. The survey also reports, unverified here, that a module whose
annotated init fails is still importable on the JIT (reads `0`, exit 0) while
the interpreter aborts, contradicting **D9.3.2**. Violates **S1.6**.

*Fixed 2026-09-25:* the fault was the importer's const-fold pass, not `load_module_var_slots`. An imported name points at the provider's own declaration, and `interp_const_binding_decl` (`interp.cpp`) accepted it, so `interp_const_init_value` read the provider's literal span out of the *importer's* source text (a comment line added above the import changed the value read) or looked its fold handle up in the importer's constant pool; a large module could read past the importer's buffer. Int, negative, hex, bool and `x: int = 5` literals were affected; floats, strings and computed values were not. An imported name is now never a const binding, so the read goes through the module slot, as `B` already did. The secondary claim reproduced as a separate defect: `run_script_mir` (`transpile-mir.cpp`) discarded each imported module's init result, so a module whose init ended in an ordinary error (`pub let C: int = g("s")`) still ran its importer on the JIT, exit 0. It now publishes the error and stops, as T0's `interp_execute` does (D9.3.2). The existing `test/lambda/import_vars.ls` had been wrong on the JIT all along (`version` read 0); goldens run on `auto`, which starts in T0. Fixtures: `import_const_exports.ls` (with `mod_const_exports.ls`) and `import_vars.ls` in `kTune27TierParity`; `negative/import_init_error_driver.ls` (`NegativeScriptTest.ImportInitErrorBlocksExecution`, all three tiers). Found on the way: [LR07-20](<Lambda_Issue_Ledger (fixed).md#lr07-20>).

<a id="lr07-19"></a>**LR07-19 · Named arguments to an object method bind by position · FIXED 2026-09-26 (found 2026-09-25)**
`type T { k: int, fn m(a, b) => a - b + k }` with `let t = <T k: 100>`: `t.m(b: 1, a: 5)` is `96`, not `104`, on both tiers. T0 refuses a method call with named arguments at plan time (`interp_plan.cpp`), so the script runs on the JIT, which lowers the call through a bound closure (`fn_member`) with a positional argument list. The method is statically resolved (`TypeMethod::ast_def`), so S12.3.2's rejection of dynamic calls does not apply; it should bind by name, as a direct call does (`doc/Lambda_Func.md`). A build-time reorder against `ast_def` works when the named arguments leave no gap; skipping an optional parameter by name needs a ruling on whether an absent optional equals an explicit `null`. Found while fixing LR07-16.
*Fixed 2026-09-26.* A statically resolved method's named arguments are put in parameter order at build time, against `TypeMethod::ast_def` (`order_method_named_arguments`, `build_ast.cpp`), so the bound-member call both tiers make receives them by name, and T0 runs the call instead of refusing it. The ruling this record asked for was already implied by direct calls, which give a skipped optional parameter its default, or null, and keep an explicit `null` (`f(1, c: 3)` is `[1, 42, 3]`, `f(1, null, 3)` is `[1, null, 3]`); the call ABI's absent-argument marker (`ITEM_MISSING_ARGUMENT`) already carries that for a trailing omission. A skipped optional parameter's position now holds a placeholder (`ast_is_omitted_argument`) that both tiers pass as the marker (T0's method path, the JIT's `mir_box_call_argument`), so `t.n(1, c: 3)` is `[1, 42, 3, 100]`. A skipped required parameter is E206 on a method call and a direct call alike (`report_missing_named_parameter`); on a direct call it had split the tiers, T0 failing the parameter's `null` and the JIT binding `0`. Found on the way and fixed: `lambda_ast_validate_call_arguments` compared a direct call's named arguments by position, so `fn g(a: int, b: string)` rejected `g(b: "x", a: 1)` with two E207s; it now reads each parameter's argument by name. Found and filed: [LR07-39](<Lambda_Issue_Ledger (fixed).md#lr07-39>), [LR07-40](Lambda_Issue_Ledger.md#lr07-40). Fixtures `object_method_named_args.ls` (`kTune27TierParity`), `negative/semantic/named_arg_skips_required.ls` and `named_arg_method_skips_required.ls` (`NegativeScriptTest.NamedArgumentsCannotSkipRequiredParameter`).

<a id="lr07-21"></a>**LR07-21 · JIT: a `for` over `[true, false]` takes the true branch for `false` · FIXED 2026-09-25**
```
pn main() {
  var hits = []
  for (b in [true, false]) {
    if (b) { push(hits, "t") } else { push(hits, "f") }
  }
  print(hits)
}
```
T0 prints `["t", "f"]`; the JIT prints `["t", "t"]`: a wrong value with no error (S1.6). Reported by the LR12-14 investigation, reproduced 2026-09-25; root cause not located.

*Fixed 2026-09-25:* the loop variable was declared `bool` while its register still held the boxed element. `iter_val_at` returns an Item, and the for-in binder (`transpile-mir.cpp`) unboxed only int, int64, uint64, float and string. A variable's reads take their carrier from its TypeId (`mir_value_from_var_entry`), so a `bool` variable was read as bool's 0/1 lane, and `bf` tested the whole tagged word, which is nonzero for `false`. S3.1 puts `false` in the falsy set. `if`, `not`, `where`, group-by keys, join sources (both sides, left joins included), indexed pairs and nested loops all read every element as true; the index read `xs[1]` was right. Boxing consumers (`print(b)`, `b and x`) escaped because the bool boxer keeps only the low byte, and pointer-typed elements escaped because their consumers accept a tagged or a raw pointer. The same hand-kept list was duplicated in the join, group-by and `open` alias binder, which also read the raw `type_id` instead of `mir_value_type_id`, so an occurrence contract (`T?`) there was bound as the meta-type (the LR07-7 hazard). Both copies are now one binder, `mir_bind_item_var`. It unboxes every type in `is_native_param_type_id`, the parameter binder's set with bool included, into the carrier `lambda_canonical_rep_for_type_id` names. A JIT-tier sweep of the 999 goldened fixtures against the pre-fix binary found none that passed before and fails now. Fixture: `test/lambda/proc/for_in_bool_truthiness.ls`, pinned in `kTune27TierParity`; it fails on the pre-fix JIT and passes on `auto`, which starts in T0 and hid the defect.

<a id="lr07-23"></a>**LR07-23 · JIT: a method's `_b` wrapper re-boxed its Item result · FIXED 2026-09-25 (found the same day)**
`type Counter { value: int, fn double() => value * 2 }` with `<Counter value: 5>.double()` is `10` on T0 and `inf` on the JIT. Six goldens segfaulted on the JIT (`object_method_receiver`, `proc/map_object_robustness`, `proc/object_direct_access`, `proc/object_method_write`, `proc/object_mutation`, `proc/proc_object_counter`) and six returned wrong values (`object_method_value`, `object_nominal`, `import_pub_types`, `proc/object_open_instance`, `proc/proc_keyword_object_members`, `proc/typed_param_direct_access`). Found by running every golden with `LAMBDA_TIER=jit`; goldens run on `auto`, which starts in T0.

*Fixed 2026-09-25:* the forward-declare prepass pre-registered native call facts with `is_method = false` ("in prepass, method_owner is not set"), so a method whose return type infers as a scalar got a native-return NativeFuncInfo. `transpile_func_def` never gives a method a native body, because methods dispatch through their `_b` entry. The body therefore returned a checked Item, while `emit_boxed_abi_wrapper`, built from the stale NativeFuncInfo, read that Item as a raw int lane and tagged it again. The forward-declare walk now sets `mt->method_owner` for object methods, as the define walk already did (both through `mir_object_type_owner`), and pre-registration asks `mt->method_owner != nullptr`, as final lowering does (S1.6). `object_method_receiver.ls`, whose header says tier parity is its point, had been identical on both tiers when LR07-15 was fixed and regressed unseen; it is now pinned in `kTune27TierParity`. The skip-listed `object`, `object_inherit`, `object_update` and `map_object_robustness` now pass on all three tiers as well.

<a id="lr07-24"></a>**LR07-24 · JIT: a widened bool array's read folded the new value to `false` · FIXED 2026-09-25 (found the same day)**
`var mixed = fill(3, true); mixed[2] = "mixed"; mixed[2]` is `"mixed"` on T0 and `false` on the JIT (`proc/proc_fill.ls`, `proc/proc_fill_bool_lane.ls`).

*Fixed 2026-09-25:* the index read of an array whose inferred element type is bool (`nested_bool` in `emit_generic_array_index_value`) guards the packed ELEM_BOOL layout and falls back to `item_at`. T21-1c made that read publish a native bool, folding the slow arm's Item to its low bit; the store had already turned the array into a generic one, so the slow arm held the string. The read is now a native bool only when every arm yields one (`mir_array_bool_elements_proven`): a declared rank-one bool lane, or a binding witness, which is installed only when no store can retag the lane (for bool, `mir_store_may_change_elem_type` rejects every value not proven bool). Otherwise it uses `MIR_INDEX_RESULT_BOXED_BOOL`: the fast arm's byte is boxed, and the slow arm's Item is kept. Inference must never change a result (D4.3.1, D4.3.3). The declared `bool[]` fast paths that T21-1c's gates measured (`sieve2`, `primes2`) are unchanged. The same flaw in other consumers is [LR07-28](<Lambda_Issue_Ledger (fixed).md#lr07-28>).

<a id="lr07-25"></a>**LR07-25 · JIT: a repeated literal key read its first entry · FIXED 2026-09-25 (found the same day)**
`{a: 1, a: 2, b: 3}.a` is `2` on T0 and `1` on the JIT (`map_duplicate_key_lookup.ls`, four rows).

*Fixed 2026-09-25:* a literal shape keeps a repeated key's entries in source order. The runtime reader (`_map_get_keyed`) and the checker's member oracle take the last entry, but the JIT's static field planner used `find_shape_field_by_name`, which returns the first. `find_shape_read_field_by_name` (`transpile_shared.cpp`) now returns the entry a read resolves, and `mir_plan_static_field` uses it (S1.6). `find_shape_field_by_name` still returns the entry `fn_map_set` writes, because the guarded store's fast arm must write the slot its `fn_map_set` fallback writes. LambdaJS shares the planner, but its literals deduplicate keys, so its output is unchanged. The write side's own inconsistency, on both tiers, is [LR03-17](Lambda_Issue_Ledger.md#lr03-17).

<a id="lr07-26"></a>**LR07-26 · JIT: a string-pattern `case` compared with `==` · FIXED 2026-09-25 (found the same day)**
With `type digits = \(d+)`, `match "123" { case digits: "number" default: "other" }` is `"number"` on T0 and `"other"` on the JIT (`match_string_pattern.ls`, seven rows; `symbol_pattern.ls`, two).

*Fixed 2026-09-25:* `emit_single_pattern_test` uses `fn_is` for a type-valued pattern and `fn_eq` otherwise. `mir_is_type_value_node` counted a name as a type only when it named a type declaration or an object type, so a pattern name's carrier fell through to its string lane, and the arm compared the string with the pattern. T0 decides by the pattern's runtime value. The rule for which definitions denote a type (a `type` statement, an object type, a type-definition declarator, a string or symbol pattern) is now `ast_definition_denotes_type` in `ast-core.hpp`, shared by the checker's `ast_is_explicit_type_value` and by `mir_is_type_value_node` (S1.6, rule 13).

<a id="lr07-27"></a>**LR07-27 · JIT: a direct store wrote a raw int64 over an `i64?` field · FIXED 2026-09-25 (found the same day)**
With `type Row = {value: i64?}`, `var t: Row = {value: 7i64}; t.value = null; t.value = 8i64; t.value` is `8` on T0 and `error` on the JIT (`proc/proc_nullable_native_i64_map.ls`).

*Fixed 2026-09-25:* a persistent `i64?` field is a TypedItem, the wide-optional layout (D2.4.2, D2.6.2), but `shape_entry_storage_type_id` reports its value domain, int64. The typed-record direct store in member assignment wrote `it2l(null)`, then a raw 8, over the TypedItem, and the next read found an invalid tag. The typed direct read already refused such lanes. `mir_direct_field_lane_supported` now states the one rule both directions follow: a nullable native lane is accessed directly only for containers (null is the zero pointer) and `int` (`INT_LANE_NULL`). `bool?`, `float?`, `i64?` and `u64?` stores take the checked setter. Representation follows the full contract, never the TypeId (D2.4.1).

<a id="lr07-31"></a>**LR07-31 · `~key` in a single-subject body read a stale register, and a value arm hid a nested pipe's `~` (S10.1.3, S1.6) · FIXED 2026-09-25 (found 2026-09-25)**
A match arm, a constraint predicate, a handler's value arm and a method bind `~` to one subject, so `~key` is null there; T0 had it so for arms and constraints. The JIT left `pipe_index_reg` as it found it (`mir_bind_subject`, `transpile_match`, the method prologue). Inside a pipe, `~key` read the pipe's index, so `[5, 6] |> match ~ { case int: ~key }` was `[0, 1]`. Outside any pipe the function did not compile ("undeclared reg 0"), for `match 5 { case int: ~key }` and for a method reading `~key`. In a handler's value arm the JIT read the pipe's index or `0`, and T0 dereferenced the arm context's missing key slot and segfaulted. With no walk at all (top level, a view's model) the JIT read `0` where T0 read null. The JIT also bound the value arm's `~` with a flag that outranked the pipe context, so a pipe nested in the arm read the handled value as its own `~`: `[1, 2] ^ {0} ~ { ~ |> ~ * 10 }` was `[[10, 20], [10, 20]]`.

*Fixed 2026-09-25.* Each of those JIT bindings sets `~key` to null, and so does `~key` outside any binding. The value arm binds its `~` through the pipe context, saved and restored around the arm, and the `in_handler_value` flag is gone. T0 reads a missing key slot as null, and its value arm now roots at the operand, as the JIT's does, so a proviso nested in the arm agrees on its root. Fixture `current_key_subject.ls`, pinned in `kTune27TierParity`.


<a id="lr07-32"></a>**LR07-32 · JIT: an `any`-typed subscript key took the typed-array int fast path · FIXED 2026-09-26 (found 2026-09-25)**
With `a = [10, 20, 30, 40, 50]`, a key whose static type is `any` was decoded as an int whatever it held: `let r = 1 to 3; a[r]` and `fn at(x) => a[x]; at(1 to 3)` read `10`, `at("k")` read `10`, a mask held in a variable read `0`, and `at(1.5)` read `20` once an int call to `at` existed. The interpreter dispatches on the key's value and was right in every case.

*Fixed 2026-09-26:* `emit_index_result_value` (`transpile-mir.cpp`) sends every key whose carrier is not an integer to `fn_index`, and the string path no longer admits `any`; the fast paths it guarded (`FAST PATH 1d`, `FAST PATH 3`, the `any` branch of `emit_array_num_index_load`, the `|| idx_tid == LMD_TYPE_ANY` arms) became unreachable and were deleted. The carrier oracle `mir_expr_carrier_type` must route exactly as the emitter does, so its INDEX_EXPR arm claims the element lane only for a position key (`idx_is_position`: an int carrier, a native int expression, or a semantic integer); a range key's slice had been published under the element's carrier and unboxed as `0` (`fn g(x: int[]) => x[1 to 2]`). Semantics: S8.2.1v4, S7.1.1v3, S8.2.4v3. Fixture `test/lambda/subscript_selection.ls` (LR07-32 line), pinned on all three tiers in `kTune27TierParity` and in the forced-GC sweep.

<a id="lr07-33"></a>**LR07-33 · The checker typed a slice or multi-key read as the element or row, so a map field stored `0` or `null` · FIXED 2026-09-26 (found 2026-09-25; both tiers)**
`{k: a[r]}` with `r` a bound range stored `0` on the interpreter, and `{v: m[1, 2]}` stored `null` on both tiers ("value type int does not fit nullable native map lane").

*Fixed 2026-09-26:* `direct_field_result_type` (`build_ast.cpp`) types an index read as the element only when every key names a position (`ast_index_key_is_position`: a number, or a nullable one) and steps one nested array type per key, so `m[i, j]` is the element and a partial `t[i, j]` the row; any other key is `any`. `declared_compound_destination_type` returns no contract for a subscript statically known to select (`ast_index_keys_select`: several keys, a range, an array, a type), and the read site uses a declared contract only for a position key. Pitfall met on the way: `unwrap_primary_node` returns NULL for a literal key (a PRIMARY that carries its value), which silently dropped `v[3]`'s declared `float?` and boxed the out-of-range sentinel as `nan`; the classifiers use `ast_unwrap_primary_to_leaf`. SI14, S8.2.4v3. Fixture: the LR07-33 line of `subscript_selection.ls`.

<a id="lr07-34"></a>**LR07-34 · `fn_int64_index` was emitted by the N-D subscript lowering but not registered · FIXED 2026-09-26 (found 2026-09-25)**
Any N-D subscript with a non-native key — `m[1, j]` with `j = 1.0`, `fn f(i) => m[1, i]`, `m[0 to 1, 1]` — failed to link the module ("import of undefined item fn_int64_index").

*Fixed 2026-09-26:* the helper is in `sys_func_registry.c`. Two neighbours of the same path were fixed with it. The interpreter decoded each N-D key with `it2l`, so a range or `1.5` named some position; `interp_eval_ndim_indices` now uses `fn_int64_index`, whose `INT64_MIN` reads as absent. And the JIT passed an unboxed non-array payload to `array_num_at_nd`, which reads the N-D flag from byte 2 of the Container header — for a `String`, the third byte of its length, so a string of 64 KiB or more would be walked as an N-D array; both tiers now call the checked `fn_index_nd` (`lambda-eval.cpp`), which is `null` unless the target is a typed array (the interpreter had returned an error, where S7.1.1v3 requires `null`). Fixture: the LR07-34 line of `subscript_selection.ls` (`m[1, j]`, `m[1, 1.5]`, `m[0 to 1, 1]`, an untyped key, `"abc"[0, 1]`).

<a id="lr07-35"></a>**LR07-35 · A partial N-D subscript returned `null` where the design record says a leading-axis view · FIXED 2026-09-26 (found 2026-09-25; both tiers)**
`t[1, 3]` on a 2×4×6 array was `null`; `t[1][3]` was the row.

*Fixed 2026-09-26* per [`Lambda_Typed_Array.md`](Lambda_Typed_Array.md) §5 (then `Lambda_Typed_Array2.md`, consolidated 2026-10-21), the normative record where no `S#` covers the point (Doc_Convention §2): `array_num_at_nd` steps one leading axis per key with `array_num_get` when there are fewer keys than axes, so `t[1, 3]` equals `t[1][3]`; more keys than axes, or an out-of-range key, stay `null`, and the full-rank read stays allocation-free. The forced-GC sweep caught the first version: the JIT passes the keys in a `heap_data_calloc` buffer, which the first view allocation collected before the next key was read, so the keys are now copied to the stack on entry. Fixture: the LR07-35 line of `subscript_selection.ls`, in the forced-GC sweep.

<a id="lr07-36"></a>**LR07-36 · JIT: `last` in a nested subscript resolved against the outer container, and a computed container was evaluated twice · FIXED 2026-09-26 (found 2026-09-26)**
`a[1 to 3][last]` was `null` on the JIT (40 on the interpreter); `src()[last]` called `src` twice; and `a[last] = v` failed to compile ("`last` used outside subscript") unless a read of `a` had been lowered before it, whose container it then borrowed.

*Fixed 2026-09-26:* `mt->last_index_object` is scoped by `MirLastIndexScope`, the JIT's counterpart of `InterpLastIndexGuard`, in `emit_index_result_value` and in the index-assignment lowering (S7.2.2). A container is evaluated once and handed to `last` through `mt->last_index_item_reg`: the multi-key path now evaluates its container before its keys, as the interpreter does, and a single key that uses `last` (`mir_keys_use_own_last`, which skips a nested subscript's own key) on a container that is not a plain name reads through `fn_index` with the container evaluated first. Fixtures: the LR07-36 line of `subscript_selection.ls`; `test/lambda/proc/subscript_last_scope.ls` (writes, `m[last, 0]`, single evaluation), both on all three tiers and in the forced-GC sweep.

<a id="lr07-37"></a>**LR07-37 · An inline `T | null` in expression position was a set union, so `e[(int | null)]` selected nothing · FIXED 2026-09-26 (found the same day)**
`[1, null, 2][(int | null)]` was `null` on the interpreter and `1` on the JIT (the JIT half was LR07-32), because `int | null` evaluated to `[]`: `promote_type_union_expr` makes a static type only of two explicit types, so the operation fell to `fn_union`, whose walk over a scalar's content finds nothing (S8.3.1v3). `1 | 2` and `1 | 1` were `[]` for the same reason, `[1] | 2` was `[1]`, and `int?` cannot be spelled in an expression, where `?` is the query operator.

*Fixed 2026-09-26 by S10.1.1v2 (USER):* `|`, `&` and `!` are type operators only — `fn_union`/`fn_intersect`/`fn_exclude` (`lambda-eval.cpp`) always build a type, a scalar operand reading as its literal type, and never collapse (`1 | 1` is a type, `1 & 2` the empty type). Set algebra on containers moved to `unique(a, b, ...)`, `intersect(a, b, ...)` and `except(a, b)` (`lambda-vector.cpp`). `[1, null, 2][(int | null)]` is `(1, 2)` on both tiers. Fixture `test/lambda/type_set_operators_expr.ls`, all three tiers. A same-day first version that collapsed decided type operations and kept container set operations was replaced before release; its argument is in [Formal2 C6.4](Lambda_Semantics_Formal2.md).
<a id="lr07-38"></a>**LR07-38 · JIT: a one-value numeric literal contract took its native lane as proof, so `let m: 1 = 2` bound 2 (S11.2.1, S11.4.1v3) · FIXED 2026-09-26 (found 2026-09-26, while fixing LR03-31)**
The interpreter rejected `let m: 1 = 2`, `let f: 2.5 = 1.5` and `g(2)` against `fn g(x: 1)`; the JIT bound 2, 1.5 and 2. Two shortcuts treated a contract on the int or float carrier as proved by a native lane without asking whether it was a literal: `mir_boundary_is_redundant` (arguments, returns, and declarations it answers for) and the `native_scalar_declaration` path of a `let`, whose lane check tests the carrier only. A union of literals (`1 | 2`), a string literal and a bool literal were enforced on both tiers, since none of them has a native numeric lane.

*Fixed 2026-09-26.* Both shortcuts exclude a literal or const contract, which then takes the general boundary and its value check (the neighbouring `optional_int_lane_declaration` already excluded literals). Fixtures `negative/runtime/literal_admission_int_declaration.ls`, `literal_admission_float_declaration.ls` and `literal_admission_int_param.ls`, each rejected on every tier (`ExpectRejectedOnEveryTier`).

<a id="lr07-44"></a>**LR07-44 · JIT: a statically typed record passed to a `var` parameter is re-admitted at every call, and a nested write re-validates the whole root (D4.2.5) · FIXED 2026-10-05 (found the same day, while writing the jq benchmark VM)**
In `test/benchmark/jq_vm.ls`, `vm_run` holds `var vm: Vm = {...}` and calls helpers such as `pn st_push(var vm: Vm, v)`. Every call runs `lambda_type_check` on the argument (boundary "parameter 'vm' of _st_push"), and every nested write like `vm.fk_kind[i] = x` runs another check of the whole record ("typed nested map assignment"). Each check walks all 39 fields through `validate_against_map_type`, comparing names with `strcmp`, and walks `int[]` fields whose certificate a push has cleared. In a release sample of the VM, validation and its `strcmp` were the top symbolized costs on the main thread. A micro-benchmark with a 3-field record measured a `var` record call about 10× a write to a local array. D4.2.5 lets a boundary be elided when the source provably carries the contract's layout, which a `var vm: Vm` binding does by construction. The checks belong only where that proof is missing (the user's rule: run-time checks only at unresolved sites).
**Root cause:** the checks were the intended O(1) design, but they always missed. The inline guard at a typed boundary (`emit_checked_boundary`) and the direct typed store (`mir_emit_typed_path_store`) both test that the record's `TypeMap` IS the trusted contract. Admission reified the `Vm` literal field by field into a private, storage-compatible `TypeMap` and kept it, so both guards missed on every call and write. LR03-37 then rebuilt that private type on each `any`-field write, which also defeated the cached relation and forced the 39-field walk. **Fix:** with LR03-37 fixed, admission adopts the contract's own `TypeMap` when reification ends storage-compatible with no open extra fields (`runtime_type_admit_map_env`, D4.2.5: adopting the contract). The parameter boundary is then an inline pointer compare, and a nested write takes the proven-root runtime path. Plain `map_get` reads on a trusted contract or tree node also answer from the hash table instead of walking every field. In a release sample of the jq VM, `lambda_type_check` fell to 2.5% of the main thread. The rest of the nested-write cost is the copy-on-write store itself. `jq_bf` V1 went from 163 s to 133 s.

<a id="lr07-45"></a>**LR07-45 · JIT: a name-key index write on an `any` object was lowered as a positional array write · FIXED 2026-10-05 (found the same day, while writing the jq benchmark VM)**
`pn make() { {a: 1} }; var c = make(); c["a"] = "x"` left `c` unchanged and logged `fn_array_set: index 0 out of bounds` on the JIT; so did `var r = o; r[k] = v` with `o` an untyped parameter. The index-assign lowering routed a map or element object to the member setter, but an object typed `any` with a `string` key matched neither that route nor the generic-key route, fell to the positional path, unboxed the key to index 0 and called `fn_array_set` on the map. **Fix:** a name key on an `any` object takes the member route (`route_member` in the `AST_NODE_INDEX_ASSIGN_STAM` lowering). Covered by `test/lambda/proc/param_alias_write.ls` (`by_index`).

<a id="lr07-46"></a>**LR07-46 · JIT: a map filter loop rewound the root-stack top beneath the map's key list, so `test/lambda/pipe_filter.ls` crashed in `item_attr` (D6.3.3) · FIXED 2026-10-06 (found 2026-10-05, in the JIT golden sweep; reproduced on the master build)**
`LAMBDA_EXEC_BACKEND=jit ./lambda.exe test/lambda/pipe_filter.ls` exited with SIGSEGV in `strlen` under `item_attr`; the auto tier runs the script in T0, so the baseline never saw it. The first record blamed an interaction between statements. In fact `{a: 1, b: 2, c: 3} |: ~ != 2` alone crashes; a lone filter ending in `;` had been rejected by the parser before it could run. `{a: "x", b: "y", c: "z"} |: ~ != "y"` does not crash but silently returns `["x", null, null]`.
**Root cause:** the side-root publication frontier (`em_compute_root_publication_frontier`, shared by the Lambda and JS emitters). A frame publishes `side_root_top = root_end` lazily, at the first may-GC call on each path. A frontier that some path has already published must instead use the non-rewinding guard, because a native `RootFrame` may sit above `root_end` by then. `item_keys` is such a frame: it keeps a map's key `Symbol`s in side-stack chunks until `symbol_key_list_free`. The analysis got both properties wrong:
- It iterated "every incoming path has published" up from zero, which is the least fixpoint. A loop with one call-free path through its body (the inline fast path of `~ != 2`) never proved its header published.
- It then chose the guard only when an *immediate* predecessor was proven published.

So the filter loop re-stored `root_end` before `pipe_map_val` on every pass, and the callee's own frames overwrote the key chunk. `symbol_key_list_at` then returned an int Item as a `Symbol*`.
**Fix:** "all paths published" is now the greatest fixpoint over the blocks reachable from the entry, so such loops need no publication code at all. A separate any-path analysis (least fixpoint) decides between store and guard: a block stores outright only if no path into it has published.
- The filter's loop now has no stores.
- Emission elsewhere grows where stores became guards (deltablue +243 instructions, prettier_ast +194, js_tune6 +387). Budgets were lifted with notes in the same commit (D8.6.1).

Covered by fixture `test/mir/lambda/root_publication_map_keys.ls`, checked on all three tiers by `LambdaRootPublicationTests.MapKeyLoopAgreesOnEveryTier`, by the forced-GC sweep, and by its `.mir-check`, which forbids any store into the runtime context between `item_keys` and `symbol_key_list_free`.

<a id="lr07-47"></a>**LR07-47 · JIT: a self call inside a `for` comprehension became a TCO jump, so the function returned one item's value instead of the comprehension · FIXED 2026-10-13 (found the same day, by the LaTeX Phase V M8 math test on the JIT tier)**
`fn f(n) { if (n is array) [for (item in n) f(item)] else if (n < 0) f(0 - n) else n * 10 }` returned `10` for `f([1, -2])` on the JIT and `[10, 20]` on T0. The shape is common in recursive tree scans: `lambda.doc.math`'s `unmapped_commands` gained a `chemistry` branch that recurses in tail position, and then lost every command after an item that yielded nothing. The auto tier runs such scripts in T0, so the baseline passed.
**Root cause:** a function with a real self tail call gets a TCO label, and a call is rewritten as a jump whenever `in_tail_position` is set. A comprehension in tail position (an `if` arm, a function's result) passed that flag through `emit_for_result` into its sources and body, so the per-item self call jumped back to the start with the item as its argument. **Fix:** `emit_for_result`, the one entry for every `for` body, clears `in_tail_position` for the whole loop and restores it after (`MirTailPositionOff`). Covered by `test/lambda/tail_call_in_comprehension.ls`, pinned on interp, jit and auto in `kTune27TierParity`.

<a id="lr07-49"></a>**LR07-49 · JIT: `string()` of a wide integer returned by a `pn` with an annotated `i64`/`u64` local reached its consumer as a bare `String*` (D2.3.4) · FIXED 2026-10-21 (found the same day, while moving `wide_int_native_lane` to an in-range constant for S4.1.5)**
`pn f() { var acc: i64 = 0i64; acc = acc + 7i64; return acc }` then `let r = f(); print(string(r))` printed `null` on the JIT (`fn_string unhandled type: raw_pointer`) and `7` on T0; a large value segfaulted. It predated the day's sized-integer work (reproduced with all of it reverted). `test/mir/lambda/wide_int_native_lane.ls` had passed only because its overflowing constant produced the same wrong output on every run, and neither harness read its values.
**Root cause:** the wide integer was never the problem — the pending-pair return resolved correctly. `string()` returns a raw `String*` (`C_RET_STRING`). The call's carrier was the boxed `any` lane because `mir_call_may_defect` saw a defect-capable operand (f's typed `var` store), so `mir_call_value_from_result` published the register as an Item; but no rejected join was built (`rejected_error_flows` was false), so nothing boxed the raw pointer, and `print` received it untagged. **Fix:** `POST_PROCESS_CARRIER` at the three generic system-call return points boxes a raw C return (`String*`, `Symbol*`, int64, double) with `emit_box` whenever the call's carrier is `any`; `bool` and DateTime returns were already boxed by their post-processing. The two predicates still answer differently (MIR defect facts vs the AST's rejected-flow flag); only the representation mismatch is fixed. **Tests:** `test/mir/lambda/wide_int_native_lane.txt` plus `LambdaTypedPathTests.WideIntNativeLaneValues` / `…Jit` now pin the fixture's values.

<a id="lr07-66"></a>**LR07-66 · JIT logical joins choose a native Boolean lane before joining actual outcomes · RESOLVED (2026-11-11; found during document CRDT implementation)**

**Observed:** eager JIT rejected `false or not natural(record.total)^ or false`
with `any from VALUE_REP_ITEM(1) to VALUE_REP_I64(5)`, while interpreter/AUTO
executed it. The permanent reduction is
`test/lambda/logical_not_closed_call.ls/.txt`; `natural` checks an integer's
range. It also covers comprehension/`all`, Error propagation, null and skipped
operands. S3.4 requires encountered errors and selected values to survive
logical evaluation; D4.3.1 forbids inference from changing correct results.

**Confirmed cause and fix:** `lambda/runtime/mvp/mvp_mir.cpp` selected the
logical result's Boolean representation from the planned normal domain,
although the actual right producer retained a tagged Item/Error carrier.
The logical value arm now joins actual operand outcomes as Items, preserves
their semantic and successful domains, and narrows only a clean Bool result.
The initial unary-not-only experiment was removed; the shared logical join
is the repair. No semantics, test oracle or harness was weakened.

**Qualification:** all 21 affected fixtures passed on interpreter, AUTO and
JIT, normally and with every-allocation GC/freed-memory poisoning in isolated
300-second batches. Lambda baseline **7,423/7,423**, including runtime
**2,312/2,312** and native MIR GC **368/368**. Evidence:
`temp/sync-protocol/{interp,auto,jit}.log`, per-tier stress summaries,
`baseline.log`, `qualified-inputs.json` and `jit-backtrace.log`.
[Implementation and qualification](<impl/Lambda_Impl_Sync_Protocol (done).md#compiler-investigation>).
The default-timeout cleanup crash remains separately open as
[LR01-24](Lambda_Issue_Ledger.md#lr01-24).

<a id="lr07-67"></a>**LR07-67 · JIT loses an imported procedure caller's success domain after caret propagation · RESOLVED (2026-11-11; found during workspace/ZIP CRDT implementation)**

**Observed:** `let saved = z.save(...)^` in the ZIP-save fixture triggered
`E501: unsupported representation conversion in mvp_*_main: any (0) from 1 to 8`
(Item to raw GC pointer). Interpreter/AUTO succeeded. The permanent reduction
is `test/lambda/proc/propagated_import_record.ls/.txt`, with helper
`test/lambda/mod_propagated_import_record.ls`: a procedure builds a map after
propagating an erased `any^` call; its importer checks both the returned map
and recovered error. The golden is `[true, "test", "unexpected"]`.

**Confirmed cause and fix:** LLDB traced the rejected conversion to the
`saved` binding in `store_binding`. The caller inferred a map, but
`direct_call` passed a null source AST to `propagated_value` after the erased
body ABI returned an Item. That discarded the caller's narrower successful
domain after checking Error. `lambda/runtime/mvp/mvp_mir.cpp` now supplies
the actual call AST to the existing helper. The fix preserves inference
equivalence (D4.3.1) and binding outcomes (S7.7.2v2); it adds no receiving
contract, forced binding type or new conversion path.

**Qualification:** 32 focused fixtures passed on each of interpreter, AUTO
and JIT, normally and in the full isolated GC/poison sweep. Following the
baseline rebuild, all 32 normal fixtures and six relevant stress fixtures
were rechecked on every tier. Lambda baseline **7,437/7,437**, runtime
**2,326/2,326**, native MIR GC **368/368**. Final debug executable SHA256:
`e5860fd168129a1c2a82989b15412311512d5cd7859f20a61633215021e6cabf`.
Evidence: `temp/sync-workspace/jit-binding.log`, `jit-backtrace.log`,
`*-rebuilt-normal.log`, `*-rebuilt-stress-summary.log`, `baseline.log` and
`qualification-inputs.json`.
[Implementation and qualification](<impl/Lambda_Impl_Sync_Workspace (done).md>).
The later current-source qualifications for LR07-58 and the
[TeX dynamic stream-map report](#tex-dynamic-stream-map) do not establish a
shared historical cause.

<a id="lr07-68"></a>**LR07-68 · Binary conversion promises a non-null result to JIT joins · RESOLVED (2026-11-11)**

**Resolution:** The registry now declares an optional successful result for `binary()`, enforcing S2.2.2v2 / D4.3.1. The shared optional-result relation feeds direct calls and builtin value types. `binary_nullable_join.ls/.txt` retains null through concatenation and loop accumulators on every tier; no script workaround or admission weakening is used.

**Qualification:** final Lambda baseline **7,458/7,458**, runtime **2,347/2,347**,
native MIR GC **368/368**. Normal coverage is **44/44** on interpreter, AUTO and
JIT. Selected GC/poison runs passed **7/7** on JIT and **4/4** on interpreter/AUTO;
the rebuilt host repeated four focused normal and four stress fixtures per tier.
Evidence: `temp/sync-local/baseline.log`, `normal-coverage.json`, per-tier stress
summaries, `*-post-build-*-summary.log` and `qualification-inputs.json`.
[Implementation and qualification](<impl/Lambda_Impl_Sync_Local_Repository (done).md>).

<details><summary>Original report and investigation before qualification</summary>

`binary([])^ ++ binary([1,2])^`, including a loop accumulator initialized
with `binary([])^`, succeeds on the interpreter and reports E309
`fn_join: failed to concatenate binary operands` under eager JIT. The repository
reconstruction fixture exposed it; the reduced regression is
`test/lambda/binary_nullable_join.ls/.txt`.

Confirmed cause: the system-function registry declares successful `binary()`
results as clean `binary`, although the empty-array conversion returns null
under S2.2.2v2. The JIT therefore boxes a nonexistent binary pointer instead
of preserving the null identity operand (D4.3.1). The patch adds a registry-owned
optional result relation, used by direct calls and first-class builtin types.
No fixture/harness weakening or script workaround is used. Initial evidence:
`temp/_sync_binary_join.ls`, `temp/sync-local-repository-jit.log`.
Qualification is tracked in
[the local repository plan](<impl/Lambda_Impl_Sync_Local_Repository (done).md>).

</details>

## 8. Memory management & GC (LR08)

<a id="lr08-14"></a>**LR08-14 · UI attribute retyping misclassifies arena buffers as pool migrations (D3.4.5 / D5.5.1–D5.5.2) · FIXED 2026-10-29 (Lambda baseline 8,410/8,410 and native replay qualified)**

An element's int→text retype migrated attribute data to the runtime pool and
set its migration flag. A following shape extension installed arena data but
kept the flag; the next retype attempted a pool free of that arena pointer.
UI extension and retyping now share document-arena ownership, and only actual
pool migrations set the flag. The native allocator-owner regression passes;
the four-spread page and Eden landscape replay no longer emit the warning.
The related numeric DOM/SVG repair also handles typeless layout nodes and
standalone document storage. Required Radiant qualification retains 413 exact
old-host CSS failures; isolated follow-ups pass the affected native/DOM/UI
paths. [Repair record](impl/Lambda_Impl_Eden_Engine_Repairs.md#ui-attribute-buffer-ownership--lr08-14).

<a id="lr08-13"></a>**LR08-13 · An abandoned interpreted generator or async body leaves `JsInterpEnvRoot` roots registered · FIXED 2026-10-29 (found 2026-10-04, worktree `runtime-async`, uncommitted; Runtime_Async RA-O2)**

**Original report (retained):**

```js
function* g() {
    { let big = new Array(1e6).fill(0); yield 1; }   // a block env is live at the yield
}
let it = g(); it.next(); it = null;                  // generator dropped while parked
```
Abandonment frees a parked activation's stack and runs no code on it (RA7). The interpreter roots its scope environments through `JsInterpEnvRoot` (`lambda/js/js_interp.cpp:151`), which registers each `JsInterpEnv` as a global GC object root (`heap_try_register_gc_object_root`) and unregisters it only in its destructor. About 20 sites open one: function, class, block, `catch` and per-iteration loop scopes.
- **Effect.** When an interpreted generator or async body parks inside such a scope and is then abandoned (its carrier collected, `js_generator_map_heap_destroy` / `js_async_frame_map_heap_destroy`), the destructor never runs. The root stays registered for the rest of the heap's life, and so does everything that environment reaches. The example above keeps the million-element array alive.
- **Worse while parked.** The registration is a strong global root, not an edge from the carrier. A parked body whose environment holds a reference back to its own generator or promise therefore keeps itself reachable and is never collected, even when nothing else refers to it.
- **Scope.** The AST tier only. MIR bodies keep their locals in the generator env, traced through the carrier, and their frame roots live in the activation's root segment, which abandonment releases. The general audit RA-O2 calls for (native frames that own heap memory across a possible suspension, in both interpreters and in runtime helpers that call back into script) has not been done; this is the one case found so far.
- **Fix direction.** Hold the environment in the activation's root segment (an exact slot the carrier's trace already marks, D6.1.1, RA3), not in the global root registry, so that parking keeps it only through the carrier and abandonment releases it with the segment. A `JsInterpEnv` is a GC object, not an Item, so the slot needs an object-pointer form or an Item wrapper. Record: `vibe/Lambda_Design_Runtime_Async.md` §10.1 (P2) and the RA-O2 open item.
- **Gate for the fix.** The example above, under `LAMBDA_GC_FORCE_EVERY=1`, must leave the global root count unchanged after `it = null` and a collection, in both the generator and the async (`await` in a block) forms.

**Fixed 2026-10-29 (D6.1.1 / D6.3.3).** `JsInterpEnvRoot` now owns an exact object-pointer side-root slot in its activation segment. Abandonment releases the segment without requiring a destructor; a parked environment cannot globally root its own carrier. Realm-persistent globals retain explicit registration before ownership transfer. `JsInterpreter.AbandonedParkedScopesDoNotRegisterGlobalRoots` covers generator and async cycles with unchanged global root counts. The broader RA-O2 native-owner inventory remains open.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr08-r3"></a>**LR08-R3 · JIT rooting hinged on dishonest static types · RESOLVED 2026-09-13**
The collector-side face is resolved with the same fail-closed
`lambda_gc_value_class` classification and the runtime root witness archived as
[LR07-R7](#lr07-r7). Level-2 witness coverage checks both candidate bindings and
non-candidate expression temporaries against actual GC-managed pointer lanes;
the current corpus sweep reports zero violations. The implementation remains
precise `RootFrame`/`Rooted` ownership, as required by **D2.3.4–D2.3.5** and
**D6.4.2**, never conservative stack scanning.

<a id="lr08-4"></a>**LR08-4 · Wide scalar ownership at Lambda escaping stores · RESOLVED 2026-09-14**
The Lambda-core audit is complete: native Arrays and packed Map/Shape fields
now use their destination-owned layouts; generic containers, closure
environments, VMap, module storage, concurrency/task state, and async paths
route escaping scalar Items through their owning store/rehome helpers. Concat
rebases through `array_set`, and a wide intermediate held across `wait` remains
correct under forced collection. This satisfies **D2.4.2**, **D3.2.1**,
**D2.6.2**, and **D6.2.2** for the Lambda runtime.

The audit found two JavaScript-native carrier defects after the Lambda-core
paths were closed: Error standard own fields and JS collection entry storage.
They are tracked separately as [JS03-L1](jube/JS_Issue_Ledger.md#js03-l1); they do
not leave a remaining Lambda-core runtime path under this record.

<a id="lr08-r12"></a>**LR08-R12 · Generator/async suspension states capped at 64 · RESOLVED (2026-09-08)**
`JsMirTranspiler::gen_state_labels` was `MIR_label_t[64]`, and two clamps
matched it — `if (yield_count > 63) yield_count = 63;` and the identical line
for `await_count`. Both truncated silently: a 100-yield generator summed only
its first 62 values (1891 instead of 4950), and a 150-await async function was
wrong the same way. Fixed by exact-sizing the label array from the pre-counted
state count, checking that capacity in `jm_next_resume_state` instead of a
literal 64, and deleting both clamps. Same sweep produced LR09-30 above.


<a id="lr08-r11"></a>**LR08-R11 · Native realm construction is not GC-safe · RESOLVED (2026-09-08)**
The JS realm's native module builders were written against an implicit
"no collection happens here" assumption. Under
`LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1` this fails in three distinct
ways, all violating **D6.4.2** (a value under construction is live and needs an
exact root); D2.1.6 pins the heap as non-moving, so these are liveness bugs, not
address-stability bugs.

1. **Root ranges registered one Item too high.** Five `JsNamespaceState`-derived
   caches (`stream`, `http`, `https`, `net`, `fs`) registered their precise root
   range at the first *derived* field rather than the inherited
   `namespace_object`, which the base lays out first. Each range therefore left
   its namespace object unrooted *and* scanned one Item past the end of the
   struct. `require("stream")` returned a namespace with **zero** properties
   under forced GC. Fixed 2026-09-08 in `js_runtime_state.cpp`; the catalog now
   starts every such range at `namespace_object`, and a one-time runtime check
   (`js-root-range:` in the log) pins the start/count pair for all seven
   namespace states. These states are not standard-layout, so `offsetof` on them
   is ill-formed and the guard cannot be a `static_assert`.

2. **Factories that build an object on a bare C local.** `js_new_object()`
   followed by a run of allocating property installs, with the only reference in
   a C automatic. The object is reachable from nowhere until the last store, so
   a collection mid-construction reclaims it and the finished object comes back
   missing methods, or a later store writes into reclaimed memory and crashes.
   Fixed: the four `node_crypto` factories, both `node_path` parse factories and
   `path.win32` (this one crashed `require("path")` outright), `node_os`
   `networkInterfaces`/`userInfo`, the `stream` base constructor and its
   prototype, and `http.STATUS_CODES`.

3. **Two allocating arguments in one store.** `set(obj, make_string(k),
   make_string(v))` — argument evaluation order is unspecified, so whichever
   operand is built first is an unrooted temporary while its sibling allocates.
   The canonical rooted publisher `js_install_native_*`
   (`js_runtime_function.cpp`) already carries this rule as a comment citing
   D6.2/D7.2.2, but hand-rolled `*_set_method` clones bypassed it. Fixed:
   `stream_set_method`, `assert_set_method`/`assert_set_fresh_method`/
   `assert_set_method_item`, `js_path_set_method`, `dns_set_constant`,
   `js_message_port_data_clone_error`, and the `js_net` address-property and
   `node_events` unhandled-error stores. The 15 Jube-module `*_set_method`
   clones were already correct.

**Second pass (2026-09-08) closed it.** All 26 built-in modules now report
byte-identical key sets with and without
`LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`, and
`make test-jube-node-core-dynamic` — whose forced-GC arm produced 7 of 35
registry lines on pristine `HEAD` and 11 after the first pass — passes.

A fourth shape appeared in this pass, and it is the most dangerous of the four:

4. **A cache slot published before its root exists, or with no root at all.**
   `js_get_internal_stream_state_namespace` assigned the fresh object into a
   `JsStreamState` slot without first calling `stream_ensure_roots()`, so the
   range backing that slot was not yet registered. The object was reclaimed and
   its storage reused by the two native functions installed immediately after,
   which is why the module registry reported this namespace as a **function**
   rather than an object. `js_get_internal_stream_add_abort_signal_namespace`
   was worse: it cached into a function-local `static Item`, which a precise
   collector never scans at all. That namespace now has a real slot in
   `JsStreamState` (range 44 → 45, guard's last field updated accordingly), and
   both getters plus `js_get_internal_stream_end_of_stream_namespace` register
   the range before publishing. The other 13 function-local `static Item`
   namespace caches in `js_runtime.cpp` were audited and all call
   `heap_register_gc_root`, so this was the only unrooted one.

Also fixed in this pass: `tls` rootCertificates key (freed across the
certificate-bundle build) and the bundled-pem push; `http` `METHODS` array and
`globalAgent` (both unreachable across their own construction); the three `dns`
server-array builders (`dns_load_system_servers`, `dns_array_copy`,
`dns_validated_servers_copy`, whose arrays were bare locals across push loops —
this is why `dns.__dns_servers__` was absent while `getServers()` still worked);
and `zlib` `constants`, which was created and then left unrooted while the
sibling `codes` object allocated, so its root slot received a reclaimed pointer.

**Rule of thumb the four shapes reduce to:** publish into a registered root
*before* the next allocation, never between two of them. The ~194-site shape
scan of `lambda/{js,module,dom}` remains a starting point for future audits, not
a defect list — most entries are reachable through an already-rooted owner.


<a id="lr08-1"></a>**LR08-1 · Decimal `mpd_t` leak (in-code TODO) · RESOLVED 2026-09-05**
Per **D5.3.2**, the GC delegates out-of-zone cleanup to the C++
`heap_gc_destroy_external_payload` bridge. For `LMD_TYPE_DECIMAL`, it calls
`decimal_payload_release`, which runs `mpd_del(&dec_val)` and clears the
embedded payload before sweep reclaims the wrapper. Teardown uses the same
bridge, so it has one idempotent ownership path rather than a Decimal-specific
second free.
`GCHeapTest.DecimalPayloadFinalizerReleasesMpdDuringSweep` verifies that a
dead Decimal's real `mpd_t` payload is released during collection, not only at
context teardown.


<a id="lr08-5"></a>**LR08-5 · Hard-coded struct byte offsets in tracing and compaction · RESOLVED 2026-09-05**
D3.1.1/D3.4.1: the C collector now consumes `LAMBDA_GC_OFF_*` constants
derived by `offsetof` from one canonical C ABI layout. Assertions bind that
layout to the C and C++ definitions of the container chain, `TypeMap`,
`ShapeEntry`, `TypedItem`, `ArrayNumShape`, `Function`, and `VMap`; trace,
compaction, and GC test fixtures no longer embed their own byte positions.
The retained separate `item_to_ptr` high-byte-zero platform assumption is not
an offset-layout issue.

<a id="lr08-6"></a>**LR08-6 · `SHAPE_POOL_MAX_CHAIN_LENGTH` = 64 returned a NULL shape · RESOLVED 2026-09-25 (verified 2026-09-26)**
A map or element with more than 64 fields got no pooled shape (`shape_pool.cpp`), with only a `log_warn` and a possible NULL dereference downstream. The shape pool was retired on 2026-09-25 (`c7aa73eb4`, D3.4.3): maps, parsed elements and MarkEditor rebuilds share whole types through the per-Input transition tree, which has no chain cap, and a declined tree gives the container a private chain of its own (`rebuild_private_chain`). A rebuild that cannot describe or lay out its fields returns `ItemError`. Verified 2026-09-26 when the entry was found still open: `MarkEditorTest.RebuildLaysOutManyFields` (201 fields) and `LaneStorageResolverTests.ShapeBuilderHasNoFieldLimit` (200), and a 10,001-key JSON map reads back whole; it also prints since [LR11-4](#lr11-4).


## 9. Runtime builtins (LR09)

<a id="lr09-31"></a>**LR09-31 · `format()` silently drops large text in HTML/XML output · FIXED (2026-11-24)**

HTML/XML formerly skipped escaped text above 1 MiB and attribute values above
32 MiB. Interpreter and JIT both reproduced the omission at exactly 1 MiB plus
one byte, with later paragraphs intact. Native writer ownership follows
**D9.1.1v4**. The owner removed both cutoffs from the shared escape helper.
[LI-108](<Lib_Input_Issue_Ledger (fixed).md#li-108>) records the fix and evidence.

**User decision, 2026-11-24:** Handle memory pressure and invalid storage
through overall memory management (D5.2.1). String length alone does not
establish storage validity. The HTML/XML formatter must not impose a fixed
size cutoff that discards valid content.

The JSX and native LaTeX cutoffs were removed in
[LI-109](<Lib_Input_Issue_Ledger (fixed).md#li-109>).

<a id="lr09-2"></a>**LR09-2 · `SysFuncInfo` lacked a data-driven native-argument convention · RESOLVED 2026-09-14**
The coarse call-wide `c_arg_conv` flag is retired. A fixed-arity registry row
may now provide a `SysFuncArgDesc` array, one required `ValueRep` per ABI
parameter; a null array explicitly retains the historical all-`Item` ABI.
`band`, `bor`, `bxor`, and `bnot` declare their compact integer-lane slots in
the table.

Generic fixed-arity direct-call lowering now evaluates each argument to a
`MirValue` and requests that row's carrier through `em_require_rep()` before
forming the MIR call prototype. Thus the producer's contract and representation
stay explicit until the ABI boundary, as required by **D2.3.4–D2.3.5**. The
bitwise code retains only semantic dispatch: dynamic/full-width cases use the
boxed classifier, while proven compact-int cases use the descriptor-selected
native carrier. Interpreter planning and dispatch read the same descriptors.

`SysFuncRegistry.NativeBitwiseArgumentsUsePerSlotDescriptors` covers the
native rows, a mixed Item/F64 descriptor, and the null-array Item default;
item-representation tests (33/33) and the focused JIT bitwise corpus (4/4)
pass. The full Lambda baseline completed 3315/3321: its six remaining failures
are two MIR budget ratchets and four benchmark cases, including two shift-only
cases that use the untouched all-`Item` ABI.

<a id="lr09-r30"></a>**LR09-R30 · Regex capture groups silently truncate at 256 · RESOLVED (2026-09-08)**
A regular expression with more than 255 capture groups reports the wrong result
and gives no diagnostic. Repro:

```js
const n = 300;
const re = new RegExp('(a)'.repeat(n));
const m = 'a'.repeat(n).match(re);
console.log(m.length - 1, m[n]);   // Lambda: 255 undefined   Node: 300 a
```

`$300` in a `replace` pattern likewise resolves to nothing. The cause is
`JS_REGEX_MAX_GROUPS` (256, `js_regex_wrapper.h:25`) with clamps of the form
`if (ngroups > JS_REGEX_MAX_GROUPS) ngroups = JS_REGEX_MAX_GROUPS;` at seven
sites across `js_runtime.cpp` and `js_regex_wrapper.cpp`. The constant sizes
about a dozen **stack** arrays (`re2::StringPiece matches[...]`,
`int starts[...]/ends[...]`, `RegexGroupInfo groups[...]`), so removing it means
either heap-allocating on the match path or sizing from the compiled pattern's
group count. ECMAScript sets no such limit and V8 allows 32,767.

**Fixed 2026-09-08.** `JS_REGEX_MAX_GROUPS` is gone. Match scratch is sized
from the compiled pattern's own group count through one `JsRegexScratch<T>`
helper (`js_regex_wrapper.h`) that keeps `JS_REGEX_INLINE_GROUPS` (32) slots
inline and heap-allocates only above that, so an ordinary pattern still
allocates nothing on the match path. Every clamp is deleted.

**There were three caps, not one, and the first fix only moved the boundary.**
After the match-scratch conversion a 300-group pattern matched correctly but a
*lookahead* over 128 groups still failed. Two more fixed limits stood behind it:

- `erased_original_group[256]` in the wrapper's assertion-rewrite pass, whose
  guards silently stopped the erased-group remap partway, producing a wrong
  rewritten pattern. Now sized from `original_group_count`.
- The backtracking matcher (`js_bt_regex.cpp`), which had `int cap_start[256]`,
  `cap_end[256]`, per-iteration `saved_s/saved_e[256]` and per-lookaround
  `sv_s/sv_e[256]`, plus an explicit `if (ng + 1 > 256) return 0; // fall back`.
  That return is reported to the caller as **no match**, so it was not a
  fallback at all — a large lookahead pattern silently failed. All four arrays
  are sized from the pattern and the refusal is deleted.

Verified against Node on match, `exec`, high-numbered `$n` replacement and
lookahead at 128/150/200/300 groups: byte-identical output. Regression test
`test/js/regex_many_capture_groups.{js,txt}` covers all six cases; JS gtest is
371 tests, up from 370.

No performance cost: the ordinary-pattern match path got *faster* in a
debug-build A/B (813 ms vs 1017 ms over 600k matches), which is consistent with
no longer placing 4 KB of `re2::StringPiece[256]` and 2 KB of `int[256]` on the
stack per match. Per rule 10 that debug figure is directional only; the point is
that it is not a regression.

Gates: test262 40261/40261 with 0 regressions, JS gtest 371/371, script gtest,
rooting core, MIR GC stress, lambda baseline 5078/5078 (the memtrack gate), node
slice identical to pristine.


<a id="lr09-6"></a>**LR09-6 · `set_runtime_error` message buffer cap · RESOLVED 2026-08-28**
`set_runtime_error` and `err_createf` formatted into fixed 1024-byte stack
buffers, silently truncating rich diagnostics. The common formatting path now
measures the required length and allocates the complete message through the
existing `memtrack` allocator before creating the error. This satisfies the
message-bearing error contract in **S7.4.4** and removes the duplicated
formatting path; no new data structure or design ruling was added.

The shared 64-frame native stack-trace default is recorded in
[LR10-R4](#lr10-r4).

Regression: `ErrorCreationTest.CreateFormattedErrorPreservesLongMessage`
verifies the full 1514-byte formatted message. The focused error suite passes
121/121 and `make test-lambda-baseline` passes 3978/3978.

---


<a id="lr09-33"></a>**LR09-33 · `++` and spread walked an N-D array's leaves, not its rows · FIXED 2026-10-07**
An array of numeric arrays is packed as an N-D `ArrayNum`. Its items are its leading-axis rows (**S11.1.1v3**), and `len`, indexing, `for` and slicing all treat it that way. Two paths walked the flat `length` instead:

- **`++` (S10.6.1).**
  - `fn_join_sequences` (`lambda-eval.cpp`) took the same-lane `ArrayNum` memcpy path for two packed operands, so it copied the leaves into a 1-D array. `[[0.0, 1.0], [2.0, 3.0]] ++ [[0.0, 1.0]]` was `[0, 1, 2, 3, 0, 1]`, on both tiers.
  - `[9.0] ++ m` flattened too.
  - The fix: an operand of rank above 1 now takes the generic row-wise path. That path also stops holding its result and operands unrooted across `item_at`, which allocates a row view.
- **Spread (S12.3.5v2).** `array_push_spread_array_num_items` (`lambda-data-runtime.cpp`) and `list_push_spread` (`collection_runtime.cpp`) counted leaves but read rows, so `[*m]` padded the rows with one `null` per remaining leaf. Both now count with `array_num_iter_count` and capture each row (S9.3.1).
- **Set functions.** `unique`, `intersect` and `except` are built on `++`, so they now walk N-D rows as S10.1.1v3 states.

Fixture: `test/lambda/array_ndim_join_spread.ls`, which agrees on T0, interp and JIT and passes under `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`. Found by the LaTeX Phase IV PGFPlots work, whose point lists lost their rows.

*Residue:*
- A joined or spread row is a view of its source, as `m[i]` and `[for (r in m) r]` already were. A nested write through the copy therefore reaches the source: after `var s = [*m]`, `s[0][0] = 7` changes `m`. This is the open view write-through ruling (CW32v2) and [LR12-34](<Lambda_Issue_Ledger (fixed).md#lr12-34>), not a new path.
- `try_promote_to_ndim` refuses view rows, so a join of matrices stays an array of row views rather than repacking.

## 10. Error handling (LR10)

<a id="lr10-13"></a>**LR10-13 · A value-producing handler over a `pn` call yielded `null` · FIXED 2026-11-02; VERIFIED 2026-11-03 (found 2026-09-26)**

**Original report (retained; cited ruling versions are historical):**

```
pn p(x: int) int^ { if (x < 0) { raise error("negative") } return x + 1 }
pn main() {
    let a = p(1) ^ { -1 }
    let b = p(-5) ^ { -1 }
    print([a, b])      // [null, null] on both tiers
}
```
S7.6.7v4 (and v3 before it) says `pn` handlers are statement-only, so a value-producing postfix handler over a `pn` call is a compile error (the ruling names the possibly-suspending case). Both tiers instead compile it and bind `null`, on success as on failure: a wrong value with no error. Over an `fn` the same handler gives `2` and `-1`, `p(1)^` gives `2`, and the statement form `p(-5) ^ { … }` runs its body. Found while probing the procedure arrow (S16.6.7v2), which behaves the same way.

**Resolution (S7.6.1v9 / S7.6.7v5).** M1 of the type/error-handling implementation preserves procedure-handler results, including suspension. The old statement-only ruling is superseded. Rechecked at `09f81fdfb`: the original example yields `[2, -1]` on interpreter, JIT and auto. The `proc/handler_results` golden now also covers string/map result carriers and is pinned in the tier-parity table. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Handler_Write_Followup (done).md>).

<a id="lr10-18"></a>**LR10-18 · A one-arm handler bound from a non-suspending `pn ... T^` call lost its success value · FIXED 2026-11-02; VERIFIED 2026-11-03 (found 2026-10-05)**

**Original report (retained; cited ruling versions are historical):**

`pn p_str(x) string^ { if (x < 0) { raise error("neg") }; return "ab" }` then `let d = p_str(1) ^ { "ERR" }` binds `""` on both tiers. With `int^` and `map^` returns it binds `null`. S7.6.1v4 says a non-error operand passes through unchanged and that the binding's static type is never a lie. Propagation (`p_str(1)^`) and `fn ... T^` with a one-arm handler both give `"ab"`. S7.6.7v4 forbids value-producing handlers only over *possibly-suspending* `pn` calls. `doc/Lambda_Error_Handling.md` says more broadly that "a `pn` handler cannot be used in a binding or another value context". Whichever ruling governs, the form must either be rejected statically or yield the value. Today it compiles and silently binds a stand-in. Needs a ruling on whether non-suspending `pn` calls take value-producing handlers.

**Resolution (S7.6.1v9 / S7.6.7v5).** Procedure handlers yield normal and recovery values for synchronous and suspending calls. M1 already implements that ruling; no further ruling is needed. String success is `"ab"`, map success preserves its fields, and the existing integer/suspension cases retain their values on all tiers and under forced/poisoned GC. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Handler_Write_Followup (done).md>).

<a id="lr10-14"></a>**LR10-14 · A payload-less `ItemError` reads a stale `last_error` for its members · FIXED 2026-10-29 (found 2026-09-27)**

**Original report (retained):**

Residue of [LR10-10](<Lambda_Issue_Ledger (fixed).md#lr10-10>). About 800 producers still return the bare `ItemError` sentinel, and `fn_member` answers `.message`, `.code` and the location members of a sentinel from `context->last_error`, which the latest failure anywhere set: after `error("outer")`, `int("abc").message` is `"outer"`. Both tiers. The fix is a payload per producer (`runtime_error_item`, `lambda-eval.cpp`, is the one-call form); the sentinel read stays only as a fallback.

**Fixed 2026-10-29 (S7.4.4).** `fn_member` reads an error's own payload and never borrows ambient `last_error`. Compatibility sentinels have stable generic members. Integer conversion and seventy adjacent formatted diagnostic producers now return owned payloads, including parse cleanup, glTF formatting and virtual writes. Array COW wrappers propagate the actual error-tagged completion and root detached owners across allocations. `ledger_error_payload.ls` and a native sentinel regression cover independence from unrelated errors. Operation-specific metadata for every remaining legacy sentinel is not claimed; S7.4.4 remains partial.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr10-15"></a>**LR10-15 · A boundary error carries no source location · FIXED 2026-10-29 (found 2026-09-27)**

**Original report (retained):**

S7.4.4 gives every error a source location. `error()` calls are stamped with their call site (T0 `eval_call`, the JIT's `lambda_error_stamp_site`), but a failed check (`E201`, "type check at declaration 'n' failed") is built by `lambda_type_check` with no site, so its `.line` and `.column` read `null` on both tiers. The emitter knows the site at every `emit_checked_boundary`; passing it through the checker is the fix.

**Fixed 2026-10-29 (S7.4.4 / S11.4.1v3).** Lazy boundary descriptors retain source, file and byte offset; the failed admission resolves and stamps the owned error. T0 declarations and caller-owned parameter admission and MIR scalar/structural/binder/native-u32/terminal-null paths share this contract. `ledger_boundary_location.ls` checks members; `negative/runtime/ledger_parameter_site.ls` checks the caller at line 3, column 14 on all tiers. Successful admission fast paths and MIR instruction budgets are unchanged.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr10-17"></a>**LR10-17 · A native overflow of an activation stack can escape containment as a raw SIGBUS · VERIFIED RESOLVED 2026-10-29 (found 2026-10-05, worktree `runtime-async`, uncommitted)**

**Original report (retained):**

```c
__attribute__((noinline)) static int64_t probe(int64_t depth) {
    volatile char pad[1024];
    pad[depth & 1023] = 1;
    if (depth <= 0) return 0;
    int64_t below = probe(depth - 1);
    return below + pad[depth & 1023];   // keeps every frame live
}
// entry of an activation: probe(3 * 1024) — about 3 MB on a 2 MB stack
```
A stack overflow is a fault that lands on its boundary (S7.11.1v2, S7.11.2v2), and an activation owns an execution boundary at its root so the fault lands on its own stack (D6.3.6). Run as the entry of an activation (`activation_create` + `activation_resume`, in a `test_lambda_concurrency_gtest` case), the recursion above does not fault: the process dies with exit 138, an uncaught SIGBUS. The existing `ActivationCore.StackOverflowLandsOnTheActivationsOwnBoundary`, which recurses without bound through 512-byte frames, is contained. So containment depends on the shape of the overflowing frames.
- **What is known.** The handler (`stack_overflow_signal_handler`, `lambda/runtime/lambda-stack.cpp`) re-raises on one of two paths: `is_stack_overflow_fault` rejects the fault address, or no signal-armed boundary is found. Which one fires was not distinguished; a debugger could not be attached in the session.
- **Likely place to look.** `is_stack_overflow_fault` recognizes only addresses within 64 KB of a stack bottom it derives from the TLS bounds and the recoverable limit (`lambda_stack_bounds_for`, `lambda_stack_recoverable_limit_for`). An activation's guard page sits below its own `low`, which need not fall in that window, and macOS reports the guard hit as SIGBUS.
- **Not caused by RA6.** The same recursion reproduces with RA6's `activation_call_on_base` uninvolved, so this is a P0 gap. Through `activation_call_on_base` the same depth completes, because the work runs on the base stack.
- **Script reachability.** Generated Lambda and JS code checks the recoverable stack limit at frame entry and faults softly, so a script overflow is not known to reach the guard page. Native recursion is the exposure: runtime C helpers, parsers, and hosted-module code running on an activation.
- **Gate for the fix.** The probe above, run directly on an activation, must complete with `activation_fault()` set and the process alive. Record: `vibe/Lambda_Design_Runtime_Async.md` §10.1 (RA6 entry).

**Verified resolved 2026-10-29 (S7.11.1v2 / S7.11.2v2 / D6.3.6).** On the current macOS checkout, the original finite 3,072-frame native recursion is contained on the activation's own execution boundary. `ActivationCore.FiniteNativeOverflowLandsOnTheActivationsOwnBoundary` retains the direct probe alongside the existing unbounded case. No signal-handler change or fault suppression is made. This receipt is macOS qualification, not a claim of new cross-platform coverage.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr10-19"></a>**LR10-19 · `raise` in a `T | error` function compiles, against S7.4.2 · FIXED 2026-10-28 (found 2026-10-07, std test triage)**
S7.4.2 licenses `raise` only in `T^` / `T^E` functions and makes `raise` in a `T | error` function a compile error. `fn g(n: int) int | error { if (n > 0) { raise error("x") } else { n } }` compiles and `g(0)` prints `0`. In a plain `int` function the script is rejected, but by E208 about the `error()` call (`may return error from call to 'error'`) rather than by the raise rule. Parked test: `test/std/negative/_raise_in_pure_fn.ls`.

**Resolution (2026-10-28).** S7.4.2: function completion explicitly rejects unlicensed raise before return-contract validation; existing affected library uses were migrated. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr10-16"></a>**LR10-16 · E228 never credits a named argument's parameter · FIXED 2026-10-28 (found 2026-09-27)**
An error-admitting parameter acknowledges a raising argument (S7.5.1), and the E228 walk (`validate_enforcing_calls_in_expression`, `build_ast.cpp`) credits it for a positional argument only. With `fn g(a: int, b: int | error)`, `g(2, risky(1))` is accepted while `g(b: risky(1), a: 2)` is E228. The walk pairs `call->argument` with `signature->param` by position, yet position alone does not explain it: with `fn f(a: int | error, b: int)`, `f(b: risky(1), a: 2)` pairs the raising argument with the error-admitting `a` and is E228 as well, so the named-argument node itself loses the credit. The direct-call path resolves names with `ast_resolve_call_args`; the walk should do the same. Compile time, so both tiers.

**Resolution (2026-10-28).** S7.5.1v2: error acknowledgement follows the resolved receiving parameter, preserving credit through named-argument nodes. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr10-2"></a>**LR10-2 · Hard-coded 64 KB last-function span · RESOLVED 2026-09-05**
`build_debug_info_table` now gets MIR's actual next allocation address for the
final function's exclusive end, instead of inventing a 64 KiB bound. A missing
frontier falls back to an empty range rather than labeling unrelated native
code. Regression:
`LambdaJitDebugInfo.FinalFunctionRangeUsesJitAllocationFrontier` emits a final
function larger than 64 KiB and resolves an address beyond the old boundary.

<a id="lr10-7"></a>**LR10-7 · Error values do not own their `code` / `message` · FIXED 2026-09-25**
`let a = error("A"); let b = error("B"); [a.message, b.message]` is
`["B", "B"]` on both tiers: the `.code` and `.message` members read
`context->last_error`, not the value (`lambda-eval.cpp:5617`–`5630`), so every
error reports whichever error was constructed last. Contradicts **S7.4.4**
(an error carries its code, message, and source location). The survey also
found `error({code: 42, message: "m"})` reading back as `318` / `"Error"`.

*Fixed 2026-09-25:* an error Item already points at a GC-traced `LambdaError` payload; `fn_member`'s error branch (`lambda-eval.cpp`) read `context->last_error` instead. It now reads `it2err(item)` and falls back to `last_error` only for the payload-less `ItemError` sentinel. `fn_error` gained the parameter-map branch, `error({code, message})` (S7.4.4, `doc/Lambda_Error_Handling.md`); a field that is absent or of the wrong type keeps its default (318, `"Error"`). Three goldens had pinned the stale read: `conc/cancel_parked`, `cancel_before_run` and `cancel_nested_cleanup` printed `Error` for a cancelled task's `"task cancelled"`. Fixture `test/lambda/error_value_payload.ls` (both tiers and forced GC). The other S7.4.4 gaps found on the way are [LR10-10](#lr10-10).

---


<a id="lr10-8"></a>**LR10-8 · JIT: `raise` of a non-error value escaped the declared return type · FIXED 2026-09-27 (ruled S7.4.6)**
`fn f(x) int^ { if (x < 0) raise "s" else x }; let v = f(-1) ^ { 0 }` bound
`v = "s"` on the JIT, a binding declared `int` holding a string (SI14, S1.6),
while T0 handed the value to the return path, failed the success contract
with E201, and the handler yielded `0`. What `raise` may accept was unruled.
*Ruled 2026-09-27 (user), S7.4.6 / TE-21:* `raise v` with a non-error `v` is shorthand for `raise error(v)`. The constructor decides the code and message, and the error is stamped where `v` is written; an error operand is raised unchanged. *Fixed, both tiers:* `raise` calls `lambda_raise_operand` (`lambda-eval.cpp`) with the operand's site (`AstRaiseNode::site_line`/`site_column`). `raise "s"` raises code 318 with message `"s"` on every tier, `raise {code: 404, message: "missing"}` raises 404, and `raise 7` raises `error(7)`, whose message is `"Error"`. An interim fix of the same day had made the JIT return the value through the success contract, as T0 did; the ruling replaced both. `error_from_fields` now roots its operands across the heap allocation, since a raised message may be a fresh string no frame roots. Fixture `test/lambda/raise_non_error.ls`, pinned on every tier.

<a id="lr10-9"></a>**LR10-9 · E228 was checked only in top-level expression statements · FIXED 2026-09-27**
S7.5.1 requires a call with a `^` channel to be engaged at the immediate
expression everywhere, and S7.5.2 says a bare `let x = a()` never acknowledges.
The E228 walk (`validate_enforcing_calls_in_expression`, `build_ast.cpp`) was
entered once per top-level item, had no case for `let`/`var`/`pub` or `for`,
and returned at every `fn`/`pn` node, so `let x = risky()`,
`for i in xs { risky() }`, `io.mkdir("out")` in `pn main()` and
`let a = risky(); 5` inside an `fn` all compiled with no diagnostic.
*Fixed 2026-09-27:* the walk reaches every position. Its default arm recurses through `interp_visit_children`, so a node kind it has no case for is walked, not skipped. `let`/`var`/`pub` declarators are walked; `raise` and `start` acknowledge their operand; an error-admitting assignment target acknowledges its value; `if`, `match` and handler arms inherit the acknowledgment of their position. `validate_function_enforcing_calls` walks each function body once: its tail is acknowledged when the function can raise or declares an error-admitting return, and so is a `that` predicate's tail (its return admits error, S11.4.11). The arm and `that` rules are implementation choices pending a ruling; S7.5.1 names only the immediate expression. Migrated with the fix: about 140 corpus sites (the input tests, `conc`/`proc` sleep and io, graphviz, and the `edit/session`, `graph/scene` and `openapi` packages) and 85 sites in nine docs, with `^`, or an `any | error` binding for a `pn` call because of [LR10-13](#lr10-13). `check_doc_blocks.py` reports no E228. Fixture `negative/semantic/unhandled_error_positions.ls` (`SemanticError_EnforcingCallInEveryPosition`). Residue: [LR10-16](<Lambda_Issue_Ledger (fixed).md#lr10-16>).

<a id="lr10-10"></a>**LR10-10 · S7.4.4's other error members and the two-argument constructor were missing · FIXED 2026-09-27**
Found while fixing LR10-7, both tiers: `error(msg, source)` was not
registered; `.source`, `.file`, `.line` and `.column` returned the error
itself; a payload-less sentinel read `context->last_error`; and
`context->last_error` was not a GC root, although it can hold a GC-heap error.
*Fixed 2026-09-27, both tiers:* `error(msg, source)` is `SYSFUNC_ERROR2` (`fn_error2`), and the parameter map takes `source` too; a non-error source wraps nothing. `.source` is the wrapped error; `.file`, `.line` and `.column` are the constructing call's site, stamped by T0's `eval_call` and by the JIT's `lambda_error_stamp_site` from the call node's `site_line`/`site_column`; an absent member reads `null`. The three copies of "raise, then box a heap error with the file and a trace" became one helper, `runtime_error_item`. `last_error` is rooted through `Heap::last_error_root`, and every writer goes through `eval_context_set_last_error` (`runner.cpp`), which keeps the root in step. A map field or typed slot now keeps a stored error's whole Item word (`lambda-data.cpp`); it had kept the tag only, so the error lost its payload. Fixture `test/lambda/error_members.ls` (every tier, and under forced GC with poisoning); the `std` fixture `boundary/error_chain_depth` was rewritten to the documented forms. Residues: [LR10-14](<Lambda_Issue_Ledger (fixed).md#lr10-14>), [LR10-15](<Lambda_Issue_Ledger (fixed).md#lr10-15>).

## 11. Mark data API (LR11)

<a id="lr11-7"></a>**LR11-7 · `createSymbol` pooling-comment divergence · FIXED 2026-10-28**
The header comment still claims symbols ≤32 chars are pooled
(`lambda/io/mark_builder.cpp:12`), but `createSymbol` (`:126`–`:134`) is
**unconditional `arena_alloc`** — no pooling branch exists. Anyone relying on
symbol pointer-identity for short symbols will be surprised.
*User-doc drift (noted 2026-10-23):* `doc/Lambda_Data.md` §Symbol Literals tells users that symbols are interned, that only one copy exists, and that comparison is O(1) pointer equality. D5.6.1 rules that pointer equality is not a Lambda textual-symbol comparison, and interning is an implementation strategy that S1.6 makes invisible. The doc should state symbol identity as the `NameKey` (S8.2.2v6) instead.

**Resolution (2026-10-28).** S8.2.2v6; D5.6.1: allocator comments and symbol docs now state arena allocation and NameKey identity without pointer-identity promises. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr11-9"></a>**LR11-9 · An input parser's informational notes are logged at error level · FIXED 2026-10-28 (found 2026-09-30, site snippet pass)**
Every CSV read logs `[ERR!] Parse errors (0 errors):` followed by "CSV has 2 columns with headers" and "CSV parsed: 3 rows, 2 columns". The CSV parser adds both as notes (`lambda/input/input-csv.cpp:152`, `:255`), and `InputContext::logErrors` (`lambda/input/input-context.cpp:175`) calls `log_error` whenever the list holds any entry. It already copies the text into `parse_error_message` only when `hasErrors()`; the log needs the same severity test, with notes at debug level. As it stands, every script that reads a CSV file shows a false error on the console, and a real failure is harder to find in `log.txt`.

**Resolution (2026-10-28).** InputContext logs errors, warnings and informational notes at their actual severity; CSV notes no longer print a false error. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr11-5"></a>**LR11-5 · `deep_copy` of `PATH` is shallow · RESOLVED 2026-09-05**
`path_clone` replays the immutable path spine into the destination pool, giving
every copied non-`sys` path independent names and links. Resolution and metadata
caches are deliberately not copied, so no source-owned payload survives. This
keeps the ownership chain precise under **D5.4.3**. Regression:
`MarkBuilderDeepCopyTest.CopyPathRehomesSpineAndDropsSourceCaches` destroys the
source pool before reading the copied path.

<a id="lr11-2"></a>**LR11-2 · `render_map` iterated while it mutated · FIXED 2026-09-26**
The retransform loop re-executed each dirty template inside `hashmap_iter`, and a re-executed body reaches `apply()` → `render_map_record()` → `hashmap_set()`. The map is Robin Hood hashed, so an insert can resize it or shift a bucket, and a dirty entry displaced behind the iterator was skipped: its view kept its stale result. Over fresh maps holding 2 to 120 dirty entries, each re-execution recording one or sixteen children, the old loop missed an entry in about one case in ten. Which case varies from run to run, since the key hashes an interned pointer.

*Fixed 2026-09-26.* `render_map_retransform_with_results` takes the dirty keys first, then looks each entry up afresh before re-executing it, so no iteration spans a re-execution. `render_map_retransform` is that function without results, where it had been a second copy of the loop. Regression `RenderMapRetransform.EveryDirtyEntryRunsOnceDespiteInserts` (`test_source_pos_bridge_gtest`) sweeps those cases: it failed in each of five runs before the fix and passed in eight after.

<a id="lr11-3"></a>**LR11-3 · MarkEditor decided a buffer's owner from `ui_mode_`, not from the buffer · FIXED 2026-09-26**
Inline `container_rebuild_with_new_shape` freed the old data buffer through the editor's pool unless `ui_mode_` was set, on the premise that a ui_mode buffer came from the JIT's result arena. Since the pool rewrite `pool_free` refuses a pointer it does not own, so a wrong flag no longer corrupts the heap as the entry feared, but the flag stayed a guess at provenance: a pool buffer edited in ui_mode was never freed. Child-buffer growth in `elmt_insert_child`, `elmt_insert_children` and `array_insert` guessed the same way: a buffer not in the editor's arena was assumed to be malloc's and `raw_realloc`ed, yet nothing mallocs item buffers — they belong to an Input's arena or pool, a result arena, or the GC heap — so an insert that grew such a buffer aborted in malloc. Those copy loops also ignored the owned wide-scalar tail at the end of the capacity (`list_relocate_owned_tail`): an insert could land on an int64 or float payload.

*Fixed 2026-09-26.* The owner decides. The old data buffer is freed exactly when the editor's pool owns it (`pool_owns`, new in `lib/mempool`). Children grow through `MarkEditor::reserve_children`, which counts the owned tail and calls the io layer's `list_grow_io`, promoted from `collection_io.cpp`'s `expand_list_io`: a fresh buffer from the editor's arena, the tail moved with the items that point into it, the old buffer left to its owner. Regressions in `test_mark_editor_gtest`, each failing before the fix: `InlineGrowthLeavesForeignItemsBuffer` (aborted in `raw_realloc`), `InlineInsertKeepsOwnedScalarTail` (read three corrupted int64 values) and `InlineRebuildFreesOnlyPoolOwnedData` (the ui_mode pool buffer stayed live).

<a id="lr11-4"></a>**LR11-4 · Hard-coded caps with mixed failure modes · FIXED 2026-09-26**
Four caps in one subsystem failed four ways, silent truncation among them. `SHAPE_BUILDER_MAX_FIELDS` (64) had gone with SCU10, which grows the drafts from the caller's arena, but a draft that failed to grow still left `shape_builder_import_shape` with a partial field list, and every caller ignored both its result and `shape_builder_add_field`'s, so an edit could rebuild a container without some of its fields. The printer bailed on any map over `MAX_FIELD_COUNT` (10,000) fields and printed the whole map as `{[invalid map_type length]}`: a 10,001-key JSON input read back whole and printed as that marker.

*Fixed 2026-09-26.* No cap fails silently. `shape_builder_import_shape` returns `false` when its drafts cannot grow, and a MarkEditor edit returns `ItemError` on that or a failed add. The printer's field-count cap is gone; a negative length is still refused as corrupt. The remaining caps fail visibly, as the §15.1 grow-or-error doctrine asks: `MAX_BATCH_UPDATES` (64) returns `ItemError`, `EDIT_SOURCE_PATH_MAX` (32) fails with "source path too deep", and `MAX_DEPTH` (2000) prints `[MAX_DEPTH_REACHED]` where it stops. Regressions `MarkEditorTest.ShapeBuilderImportReportsDraftFailure` and `test/lambda/wide_map_print.ls`.


## 12. Procedural runtime (LR12)

<a id="lr12-54"></a>**LR12-54 · Window frames collection loses its precise root · RESOLVED (2026-11-13)**

At `e5d5e848e`, `./test/test_ui_automation_gtest.exe --suite dom --test
dom_iframe_retire` crashed during parent JS realm initialization with forced
GC and freed-memory poisoning. The frames array was a native local while child
window wrappers allocated, so GC could collect it before global publication.
The native crash trace reached `shape_entry_set_type` through
`dom_install_window_frames_global` and `js_set_key_cstr`.

Precise `RootFrame` / `Rooted<Item>` ownership now covers construction and
publication (D6.3.3, D5.5.2). The original regression passes on AUTO and forced
JIT; all six selected iframe/realm neighbors pass. The final debug host's
`make test-radiant-baseline` exits 0: 8,165 passed, 299 recorded partial,
20 skipped, zero failures, including the 329/329 selected UI tests.
The extra Lambda sweep remains incomplete after its independent missing-WebRTC
failure; ASan host linkage is separately tracked by LR01-25.
[Implementation and evidence](impl/Lambda_Impl_Radiant_Baseline_Repairs.md).

<a id="lr12-53"></a>**LR12-53 · Draft peer credential updates can restore revoked membership · RESOLVED (2026-11-11)**

**Resolution:** Device initialization is create-only. Credential mutations read,
validate and replace the encrypted row in the same SQLite scope; invite/revoke
callbacks derive from that current row. They cannot silently overwrite current
membership with the draft's obsolete file snapshot (D11.2.3, S12.4.4v4).
Contended cross-process admission is a separate unqualified capability, recorded
as input **LI-015**; no successful concurrent-writer guarantee is made.

**Qualification:** six focused peer/native fixtures pass on interpreter/AUTO/JIT,
normally and under every-allocation GC/poison; the rebuilt host repeated six stress
cases per tier. Twelve independent-process acceptance cases pass on every tier,
including active-session and later-session revocation; the rebuilt AUTO host
repeats all twelve. The optional contention gate retains its acquisition/uncertain
commit failure. Broader Lambda baseline is **7,475/7,476**; the single isolated
TeX/expl3 golden mismatch is recorded separately and was left unchanged.
Evidence: `temp/sync-peer/{qualified-*,accepted-process-*,rebuilt-*,baseline.log}`,
`credential-stale-before.log`, `final-process-*.log` and `qualification-inputs.json`.
[Peer implementation record](<impl/Lambda_Impl_Sync_Peer (done).md>).

<details><summary>Original report and investigation</summary>

The first uncommitted peer adapter loaded an encrypted membership file, derived
an update, then re-read only its current filesystem token before overwriting it.
Another administrative operation could change membership between load and save;
the later stale snapshot would silently restore a revoked peer. This was a new
script-host integration defect, not an existing SQLite or file-anchor defect.
`temp/sync-peer/_credential_stale.ls` reproduced the old API by loading a member,
revoking it, then saving the obsolete value: the member was present again.
Evidence: `temp/sync-peer/credential-stale-before.log` ends in `true`.

The patch makes credential creation create-only and stores the encrypted row in
`device.sqlite`. Mutations read current credentials and write the replacement in
the same existing SQLite scope; agent invite/revoke callbacks update that current
value. This prevents obsolete file overwrites, but does not promise successful
contended writer admission. That additional gate is blocked on input LI-015;
`test_peer.py --contention` retains its failure without retries or owner-side edits. This preserves host-controlled grants (D11.2.3, D11.1.2),
without claiming rollback protection against an administrator restoring old data.
`sync_peer_identity.ls` checks duplicate creation rejection and retained revocation;
the independent-process peer gate concurrently invites one device and revokes
another. Focused normal/GC goldens pass on all tiers; the final process gate and
Lambda baseline are tracked in [the peer plan](<impl/Lambda_Impl_Sync_Peer (done).md>).

</details>


<a id="lr12-14"></a>**LR12-14 · A matrix-row value aliased its source both ways · FIXED 2026-11-03 (S9.1.2, S9.2.2v2)**

**Resolution:** Qualification: **8,718/8,718** Lambda/input baseline. Ordinary numeric-row reads materialize independent values. Public subview,
reshape, transpose and ravel constructors use private source snapshots;
internal path writers retain write-through row descriptors. Cloning a view
materializes owned storage with exact lanes and dimensions. The user lifted
CW32v2 item 6's deferral; constructor/capture/argument/return/reassignment
boundaries and explicit row borrows pass across tiers and forced GC. The
newly exposed vector/matrix packing mismatch is repaired as part of this fix.
[Implementation and qualification](<impl/Lambda_Impl_Place_Borrow_Views (done).md>).

<details><summary>Original report and investigation (historical)</summary>

S9.1.2 / D5.4.5. Found while testing T29-5; present on the post-T29-3 binary,
both tiers, for a loop-built and a packed matrix alike:
```
var m = [fill(3, 1), fill(3, 1), fill(3, 1)]
var row = m[0]
m[0][1] = 9      // row[1] reads 9
row[2] = 4       // m[0][2] reads 4
```
The place-copy rule should mark `row` because its place is written while the
copy is alive, but both writes are visible through the other name. Repro:
`temp/t29/packed_probe.ls` (`row_copy_loop`, expected 9110, prints 9944).

*Investigated 2026-09-25:* only a packed matrix leaks. `[fill(3, 1), …]` is promoted to a 2-D ArrayNum, and `m[0]` returns a mutable view onto its buffer (`make_leading_axis_view`, `is_mutable_view = 1`). The place-copy facts are right and both tiers mark the bind, but a view owns no storage: `clone_mutable_array_num` hands back the view itself, so the detach writes the base. A push-built matrix, a generic array of rows and a map of arrays are correct; `row_copy_loop`'s expected value is 9141, not 9110. The fix direction, copying a view into an owned array at a place-copy bind (S9.2.2), is the eager view-alias clone CW32v2 item 6 lists, but item 6 leaves mutable views OPEN/TODO by designer ruling, so it waits on that ruling. The other value boundaries (capture, push, parameter snapshot, call result, reassignment) leak the same view. Record: `temp/wv/LR12-14/`.

</details>

<a id="lr12-10"></a>**LR12-10 · Copies of var parameters and place borrows saw later writes · FIXED 2026-11-03 (S9.1.2, S9.1.3v3, D5.4.6)**

**Resolution:** Qualification: **8,718/8,718** Lambda/input baseline. Place arguments now transport caller-owned precisely rooted Item homes and
evaluated path keys. Both tiers publish scalar/container rebinds and COW
replacements through the original place, including partial writes on errors.
Plain ancestor arguments retain snapshots; unchanged unique leaves keep the
existing in-place fast path. Packed scalar lanes, nullable records, imports,
key evaluation, moving-data GC and AUTO promotion are covered. CW33v2 replaces
the interior-pointer mechanism. [Implementation and qualification](<impl/Lambda_Impl_Place_Borrow_Views (done).md>).

<details><summary>Original report and investigation (historical)</summary>

S9.1.2 / S9.1.3. `pn f(var b: Box) { var saved = b; b.cells[0].k = 8; ... }`
left `saved.cells[0].k == 8` on both tiers (and on the Result46 binary): the
callee's own copy observed the borrow's write. The same held for a root stored
into a container, a copy returned after the write, a reassigned alias, a typed
array, and a copy followed by a `var` re-borrow that writes. Three defects
combined:
1. An alias bind marked its source only when the source was `cow_owned`, and
   a `var` parameter never is (T0 declaration bind,
   `mir_expr_is_owned_binding_alias`). T0's plain reassignment `s = b` marked
   nothing even for owned locals -- a T0-only divergence (`s = b; b.x = v`
   showed `v` through `s`).
2. Stores through a `var` parameter write the root in place (CW33: the
   chain-root prologue leaves it unique), so a root shared *after* entry was
   mutated under its other holder.
3. T0 re-borrowed a `var` parameter without the prepare MIR's call site emits
   for a `cow_marked` root.

**Fix.** (1) both tiers mark an alias of a `var` parameter, and T0 reassignment
marks like MIR's `cow_binding`. (2) `lambda_ast_note_var_root_sharing`
(script finalize, shared by both tiers) decides per `var` parameter whether the
body may share its root -- a bind, return, container element, or a call
argument the callee can keep (a plain parameter whose root it retains, CW29
bare scan `cow_param_root_retained`; a `var` parameter that itself may share,
iterated to a fixpoint); comparisons and truth tests are reads -- and flags each
store a sharing use may precede (`AstAssignNode::var_root_unshare`,
flow-sensitive like MIR's `cow_marked`; an `if` arm that exits contributes
nothing, a loop counts as a whole). A flagged store detaches a shared root and
republishes the binding (`interp_read_store_owner`,
`mir_emit_var_root_unshare`, also used by the T29-1 writing bind); the CW33
epilogue publishes it, and such parameters are marked publishable so callers
transport the home. (3) a T0 activation that marked a `var` parameter prepares
it before re-borrowing (`InterpFrame::var_marked_mask`). Size cost: jetstream
deltablue2 unchanged, awfy deltablue2 +4 instructions, splay2 +53 (its
rotations really do share their roots). Regression
`test/lambda/proc/var_param_snapshot.ls` (identical on interp, jit, auto and
default; forced-GC clean). Two goldens pinned the defect and were corrected:
`proc/interp_typed_var_param.txt` (`let keep = x` then writes through `x`) and
`proc/cow_rmw_borrow.txt` (`shared_root`: `snap.xs[2]` is 0, not 3).

**Residue (OPEN):** the detach is gated on a publish channel. A place borrow
argument (`f(b.other)` into `var c: Cell`, CW25) transports no home on either
tier, so `var s = c; c.k = 50` still shows 50 through `s`: detaching would lose
the caller's write instead. Needs the place-borrow home of CW33 cost item 2
(`vibe/Lambda_Design_Runtime_COW.md` §11.10). Repro: `cell_alias` in
`temp/varparam_more.ls` (expected 550, prints 5050).

*Scoped 2026-09-25:* the residue is broader than `cell_alias`. Seven place-borrow shapes fail in three ways — a copy sees the write (a record, `int[]` on T0), a rebind is lost (`c = {…}`, `int[]`), or the caller loses the write (`int[]` on the JIT, untyped and `Cell?` parameters) — and a scalar place (`inc(b.size)`) is skipped on T0 and errors on the JIT. CW33 item 2's mechanism cannot be built as written: `&parent->items[i]` is not a stable home under D5.3.1 (array items and map field buffers move) or CW37/D5.4.4 (data-zone pointers are never facts), and record fields are packed typed lanes, not Item words. It needs a designer amendment (CW33 item 2 v2: a caller-owned rooted Item home, with a reinstall after the call) and a ruling on scalar places. Record: `temp/wv/LR12-10/`. Found on the way: [LR12-32](<Lambda_Issue_Ledger (fixed).md#lr12-32>), [LR12-33](<Lambda_Issue_Ledger (fixed).md#lr12-33>).

</details>

<a id="lr12-43"></a>**LR12-43 · ASan live async startup reports stack-use-after-scope in fiber priming · FIXED 2026-10-29 (reproduced 2026-10-28)**

**Original report (retained):**


The current `make build-debug-asan` host, with forced/poisoned GC, aborts in
`fiber_stack_prime` (`lib/fiber.c`, its initial frame `memset`) while
`activation_create` starts a JS async call. The report is a 160-byte write
into ASan-poisoned stack shadow. Both the new convex fixture and the existing
`test/scene3d/runtime.html` reproduce it; this observation does not establish
whether the report denotes an application lifetime defect or missing sanitizer
bookkeeping for reusable native stacks. No baseline-build comparison was made.
Preserve activation/precise-root ownership (**D6.1.1 / D6.3.3 / D6.3.6**);
do not restore native-stack scanning or suppress stack-use-after-scope to make
the gate pass.

Reproducer (create `temp/scene3d-convex/tmp/` first):
`ASAN_OPTIONS=detect_leaks=0:detect_container_overflow=0
LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1
LAMBDA_HEADLESS_GLFW_WINDOW=1 TMPDIR="$PWD/temp/scene3d-convex/tmp" ./lambda-debug-asan.exe view
test/scene3d/runtime.html --headless --event-file
test/scene3d/events/RuntimeCommandsCoordinateNativeServices.json`.
Logs: `temp/scene3d-convex/asan-live.log` and
`temp/scene3d-convex/asan-runtime-existing.log`. Pure convex batch calls pass
on both tiers, and all 36 instrumented native geometry/solver cases pass;
neither result closes live async sanitizer coverage.

The mesh/heightfield delivery on the same date reproduces this report with
`test/scene3d/mesh.html` and its registered event file; the stack still ends in
`fiber_stack_prime` at line 187. Receipt: `temp/scene3d-mesh/asan-live.log`.
Its 53 instrumented native physics cases and forced/poisoned-GC mesh goldens
on both ASan tiers pass; live async sanitizer coverage remains open.

**Fixed 2026-10-29 (D6.1.1 / D6.3.3 / D6.3.6).** A fresh pre-fix ASan host reproduces the 160-byte priming write. Reused mappings retained a retired stack lifetime's poison, and activation switches lacked ASan fiber ownership notifications. Priming now begins a new idle-stack lifetime; normal, nested, terminal and base-stack switches notify ASan. Cold native-stack serialization copies inactive physical bytes without changing application shadow. Four AST/MIR JS stress runs and the original Scene3D runtime/mesh event files pass, with 22/22 and 17/17 assertions. Forced/poisoned GC and stack-use-after-return checking remain enabled. A live-local cold-stack control passes; an actual expired C++ scoped local still reports stack-use-after-scope. No native-stack GC scanning or vendor change.

See [implementation and qualification](<impl/Lambda_Impl_Ledger_Error_Activation_Followup (done).md>).

<a id="lr12-31"></a>**LR12-31 · A row assignment into a packed matrix flattens it · FIXED 2026-10-31 (found 2026-09-25)**
`var q = [[1, 2], [3, 4]]; q[0] = [9, 9]` leaves `q` as `[[9, 9], 2, 3, 4]` on both tiers, where `[[9, 9], [3, 4]]` is right: the literal is packed into a 2-D ArrayNum, and the write widens it through `convert_specialized_to_generic`, which flattens N-D storage. Reported by the LR12-27 investigation, reproduced 2026-09-25.

**Resolution/verification (2026-10-31), S1.6 / S9.1.2 / D8.3.2.** The shared
runtime setter already preserves leading-axis rows and widens to owned rows;
the remaining strict-T0 failure was its obsolete shape-based admission guard.
T0 now uses that same row-aware COW setter. `proc/ledger_matrix_rows.ls` covers
same-size and different-size rank-2 rows and rank-3 replacement on interp, auto
and jit, with forced/poisoned GC. This does not choose LR12-14's mutable view
alias policy. Implementation and qualification:
[containment follow-up](<impl/Lambda_Impl_Ledger_Containment_Followup (done).md>).

<a id="lr12-32"></a>**LR12-32 · T0 corrupts the caller on a tail place borrow (S9.1.3) · FIXED 2026-10-29 (found 2026-09-25)**
`pn walk(var n, d: int) { if (d > 0) { n.k = d; walk(n.next, d - 1) } }`: `walk(x, 2)` on a three-node chain gives `x.k=2 x.next.k=1 x.next.next.k=0` on the JIT, while T0 replaces `x` with the deepest node (`x.k=0`, the rest empty). A bare tail re-borrow is fine. The LR12-10 scoping suggests `plan_mark_tail_calls` (`interp_plan.cpp`) must not mark a self-call that passes a place at a `var` position. S1.6. Probe `temp/wv/LR12-10/p_tco.ls`.

**Resolution/verification (2026-10-29).** S9.1.3 / S1.6: T0 reuses a recursive frame only when every var argument keeps the same parameter home. Place borrows and permuted bindings retain ordinary call write-back. Member/index places, named argument order, permuted homes and 10,000 same-home iterations are covered by `proc/ledger_tail_place_borrow.ls`. Full implementation and gates: [ownership follow-up](<impl/Lambda_Impl_Ledger_Ownership_Followup (done).md>).


<a id="lr12-34"></a>**LR12-34 · Reassigning from a place aliases it; the JIT does not capture a place stored into a field · FIXED 2026-10-29 (found 2026-09-25)**
- `var row = [0]; row = m[0]; m[0][1] = 9` shows the 9 through `row` on both tiers, even for a push-built (generic) matrix. D5.4.5's place-copy rule covers declarations only, and both tiers mark reassignments from plain names only, so the fix needs the rule extended to reassignment (S9.1.2).
- `r.x = m[0]; m[0][1] = 9` shows the 9 through `r.x` on the JIT only: T0 captures the row (`ast_expr_insertion_needs_capture`), while `mir_emit_value_capture` returns early unless the value is a plain name (S9.3.1, S1.6).
Reported by the LR12-14 investigation, reproduced 2026-09-25.

**Resolution/verification (2026-10-29).** S9.1.2 / S9.3.1: the reassignment half already passes after the preceding alias pass. MIR now captures the selected borrowed RHS at the existing expression producer boundary and records shared children on the destination as well as the source. Member/index insertion, branches, operand-returning expressions, both mutation directions and an index evaluated once are covered by `proc/ledger_place_insertion.ls`. Full implementation and gates: [ownership follow-up](<impl/Lambda_Impl_Ledger_Ownership_Followup (done).md>).


<a id="lr12-41"></a>**LR12-41 · An index write on a copy of a parsed element is lost (S9.1.6) · VERIFIED RESOLVED 2026-10-29 (found 2026-10-06, while writing the D3.4.3 fixture; reproduces on the master build)**
`let x = parse("<r><i k=\"1\"/></r>", 'xml')^; var e = x[0]; e["z"] = "4"` reads `e.z` back as `null` on JIT and auto, while `e.z = "4"` keeps it, and an index write on an element literal (`var e = <div k: "1">; e["z"] = "4"`) keeps it too. LR12-39's `is_immortal` fix does not change it. The index-assign lowering for an element-typed `var` seen through a parsed document's content does not republish, or does not reach, the copy the write makes; it needs the MIR of the write traced as LR12-39's was.

**Resolution/verification (2026-10-29).** S9.1.2 / S9.1.6: the original case already passes on the preserved pre-change executable on interp, jit and auto. `proc/ledger_parsed_element_index.ls` now pins repeated constant-key writes, a variable-key overwrite, existing child attributes and source independence. This is closure of a stale record, not a new implementation credited to this pass. Full implementation and gates: [ownership follow-up](<impl/Lambda_Impl_Ledger_Ownership_Followup (done).md>).


<a id="lr12-33"></a>**LR12-33 · A plain parameter sees a `var` write through the same argument (S9.1.3) · FIXED 2026-10-28 (found 2026-09-25)**
`pn h(var x: Box, p: Box) { x.size = 50; print(p.size) }` called as `h(b, b)` prints `50` on both tiers. A plain parameter is a snapshot taken before any borrow's mutation, so it should print `5`. Reported by the LR12-10 scoping, reproduced 2026-09-25.

**Resolution (2026-10-28).** S9.1.3: plain parameters snapshot before sibling var-borrow writes; detached numeric roots refresh their cached layout. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr12-35"></a>**LR12-35 · A binding from an expression that returns its operand aliases it (S9.1.2) · FIXED 2026-10-28 (found 2026-09-25)**
`var xs = [1, 2, 3]; var y = xs or null; y[0] = 99` leaves `xs[0] == 99` on both tiers; so do `if (true) xs else null`, `match (1) { case 1: xs default: null }`, and the S10.1.5v3 proviso `xs that true`. A plain `var y = xs` marks its source and detaches on the write. The alias-bind test (`mir_expr_is_owned_binding_alias`, and T0's declaration bind) recognises only a bare name, so an operand returned through `or`, a branch, an arm, or a proviso is never marked. The same root as LR12-34's reassignment half. Found while implementing `|:` (S10.1.6), reproduced 2026-09-25.

**Resolution (2026-10-28).** S9.1.2: operand-returning expressions cross the alias boundary and all possible source roots record sharing for later stores. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr12-40"></a>**LR12-40 · A `var` bound to a container member read aliases it, so an index write through the `var` changes the source (S9.1.2) · FIXED 2026-10-28 (found 2026-10-06, while writing the D3.4.3 fixture; reproduces on the master build)**
`let lit = {arr: [1, 2]}; var b = lit.arr; b[0] = 10` leaves `lit.arr == [10, 2]` on JIT and auto; the same holds for a parsed document (`let d = parse("{\"arr\": [1, 2]}", 'json')^; var a = d.arr; a[0] = 10` changes `d.arr`). A `let` binding's value, and a parsed document, are changed in place, which S9.1.2's value semantics forbid. LR12-38 fixed the parameter form (`var r = o` with `o` a parameter); this is the member-read form, where the declaration binds a child container of another value without marking it shared, and the index write takes the unique in-place path.

**Resolution (2026-10-28).** S9.1.2: a retained container member/index value crosses the same COW boundary as a bare alias. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr12-42"></a>**LR12-42 · T0 cannot execute `m["key"] = v` with a constant key on a `var` map · FIXED 2026-10-28 (found 2026-10-05, while writing the jq benchmark translations; first logged as a second LR12-36, renumbered 2026-10-06)**
`pn main() { var c = {}; c["a"] = 1 }` under `LAMBDA_EXEC_BACKEND=interp` stops with E501 "cannot execute AST_NODE_INDEX_ASSIGN_STAM; MIR fallback is disabled". The same assignment works with a variable key (`c[k] = 1`) and with `c.a = 1`. AUTO hides the gap by falling back to MIR. `test/benchmark/text/jq_records.ls` therefore runs on AUTO and JIT only.

**Resolution (2026-10-28).** S1.6; S8.2.1v4: T0 admits constant string/symbol assignment keys through its existing COW setter. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr12-11"></a>**LR12-11 · A callee that returns its parameter aliased the argument · FIXED 2026-09-17**
S9.1.2 / S9.1.3. `pn keep(p: Box) Box { return p }` then
`var r = keep(b); b.size = 9` printed `r.size == 9` on both tiers (found while
fixing LR12-10; present on the Result46 binary). The same held for a write
through `r`, for `fn` callees, for a returned child (`return h.items[0]`), a
conditional or `let`-aliased return, a forwarding wrapper, and a returned `var`
parameter. Every call result was treated as a fresh owner
(`ast_expr_produces_owned_container`), and `return` was the one retention site
inside a callee that set no share bit.

**Fix.** The AST pass decides, per parameter, whether the function result may
be the parameter or a part of it (`ast_function_result_may_alias_entry`). The
result may be:
- the parameter itself, or a member or index path from it (an element of a
  scalar array excepted);
- either arm of an `if` or `match`, or a block's last value;
- a local whose initializer or rebinding may alias the parameter (a loop or
  pattern variable counts conservatively);
- a call argument in a position the callee itself may return.

FUNCTION_END seeds `NameEntry::cow_param_returned`, and script finalize
completes it as a fixpoint (`lambda_ast_note_returned_params`), so forward and
recursive callees resolve. Both tiers then share-mark the result after a direct
call to such a callee (`ast_call_may_return_argument`; T0 in `eval_call`, MIR at
the end of `transpile_call`), for plain and `var` parameters alike. MIR also:
- keeps the share test on the argument roots and their children;
- keeps it on a binding of such a call result;
- skips the mark for a scalar result, and for a call in tail position, whose
  caller marks instead (the mark would also split RV6 pair forwarding).

An entry mark on the parameter (the CW29 placement) was tried first and
rejected: it shared whole containers whose getters return one element
(havlak2: +36k array copies, +38% time).

**Cost.** Code that re-binds a getter result and writes it back now copies the
element, because the element carries its sticky insertion mark. Before, MIR
wrote through the shared object in place, which is the defect itself.
havlak2 pays +34k small map copies. The outputs of all 157 benchmark scripts
are unchanged. Release timing against the post-T29-1 build, which also
predates LR12-10: havlak2 61.0 to 63.3 ms (+4%), splay2 +3%, cd2 +1%;
deltablue2, richards2 and prettier_ast2 are flat.

Regression `test/lambda/proc/call_result_alias.ls` (18 shapes; identical on
interp, jit, auto and default; forced-GC clean).

**Residue (OPEN):** a dynamic callee (a function value) is not analysed, so
`var r = f(b)` with `f = keep` still aliases.

<a id="lr12-12"></a>**LR12-12 · `push` did not capture the pushed value · FIXED 2026-09-17**
S9.3.1 names `push`/`splice` as insertion points that capture by value. On both
tiers (and the Result46 binary) `var x: Box = ...; push(bag, x); x.size = 5`
left `bag[0].size == 5`, for a local root and for a `var` parameter alike
(found while fixing LR12-10).

**Fix.** `push` now captures a value that already has an observer, by the same
rule as a literal element (`ast_expr_insertion_needs_capture`): MIR
`mir_emit_insertion_capture` in the bound-owner and place arms, T0 in the push
binding and place arms. A `var` parameter source is noted as marked so a later
re-borrow detaches it (`interp_note_var_param_marked`). A fresh local whose
only use in the function is one later push or compound store in its own
statement list is moved instead (`NameEntry::insertion_moves_value`,
`lambda_ast_note_insertion_moves`). Without that, deltablue2's constructors
(`var c = {...}; push(w.cons, c)`) left a sticky mark that copied every element
on its next write (+12k map copies, about +11% time). Regression
`test/lambda/proc/push_insertion_capture.ls` (identical on interp, jit, auto and
default; forced-GC clean).

**Residue (OPEN):** `push(f(), x)` into a temporary owner does not capture.
That only matters when `f` returns an argument through a dynamic callee (see
LR12-11).

<a id="lr12-13"></a>**LR12-13 · Index-then-field stores under a declared record array · FIXED 2026-09-17**
D4.2.5. Found while testing LR12-12, present on the Result46 binary.
`var bag: Box[] = [...]; bag[0].size = 6` failed on T0 with "typed nested
array assignment index is out of bounds": `lambda_array_path_set_checked`
walked only index keys. The JIT took the raw COW path store and admitted
nothing, so `bag[0].size = v` with `v = "x"` stored the string into the int
lane and read back a garbage integer.

**Fix.** The checked map path setters' contract-generic body is shared
(`runtime_container_path_set_checked[_inplace]`). The array setter delegates
any path with a non-index key to it, and its leaf-only admission accepts a
certified array root as well as a record (`runtime_value_rep_proves_contract`).
An `any` step is an open leaf, like `array`. MIR routes array-rooted member
paths through the same checked setter (`mir_emit_typed_array_path_store`, also
used by the index-only arm). Covered by the LR12-12 regression (including a
rejected dynamic value).

<a id="lr12-15"></a>**LR12-15 · An out-of-range nested store is logged, not raised · CLOSED 2026-09-18 — consolidated into [LR12-24](Lambda_Issue_Ledger.md#lr12-24)**
S7.1.3v2. `var m = [fill(2, 0), fill(2, 0)]; m[2][0] = 1; return 5` returns 5
on both tiers. The store logs its failure: on JIT, a `fn_array_set` null-pointer
message; on T0, "cow path mutation encountered a non-container child". The
procedure continues as if nothing happened. Same for a packed matrix. Repro:
`temp/t29/packed_probe.ls` (`oob_loop`, `oob_packed`).

Closed as a symptom: the four entries are one missing feature — TE-15's
containment and the defect system channel — recorded as [LR12-24](Lambda_Issue_Ledger.md#lr12-24).

<a id="lr12-16"></a>**LR12-16 · JIT drops a store error in a plain-parameter callee · CLOSED 2026-09-18 — consolidated into [LR12-24](Lambda_Issue_Ledger.md#lr12-24)**
S7.1.3v2, SI3v2. `pn store(a: int[], i: int, v: int) int { a[i] = v; return a[0] }`
called with an out-of-range `i` returns an error value on T0. On the JIT it
returns `a[0]`, after logging the same `fn_array_set` bounds error. The same
store in a callee with a local root raises on both tiers. Present on the
post-T29-3 binary. Repro: `temp/t29/oob_int.ls` (JIT prints `param_oob=false`,
T0 `true`).

Closed as a symptom: the four entries are one missing feature — TE-15's
containment and the defect system channel — recorded as [LR12-24](Lambda_Issue_Ledger.md#lr12-24).

<a id="lr12-17"></a>**LR12-17 · JIT COW facts ignored control flow; writes leaked into shared values · FIXED 2026-09-17**
S9.1.2 / D5.4.1. Found in Tune29 §20.3, present on the Result46 binary. MIR
Direct chooses a raw or a share-checked store from per-binding "may be
shared" facts, and updated them in emission order only. A detach or rebind in
one `if`/`match` arm cleared the fact for the path that skipped the arm. A
share made late in a loop body (`var d = c; push(snaps, d)`) did not reach
the store emitted earlier in the body. Eight shapes wrote into a value that
another binding still held; T0 was correct. One of them is havlak2's
`arr_set`.

**Fix.** `MirCowJoin` joins the facts at `if`/`match` merges, starting each
arm from the entry facts. A generalized loop pre-scan marks every outer
binding the body may share at loop entry, and `MirCowLoopJoin` joins the
facts at loop exits. Regressions: `test/lambda/proc/cow_flow_join.ls` and
`test/mir/lambda/tune29_handle_alias.ls` (identical on interp, jit and auto;
forced-GC clean).

<a id="lr12-18"></a>**LR12-18 · A native float return drops a raised boundary error · CLOSED 2026-09-18 — consolidated into [LR12-24](Lambda_Issue_Ledger.md#lr12-24)**
S7.1.3v2, SI3v2. `pn f(a: float[], i: int) float { var s: float = 1.0; s = s + a[i]; return s }`
with an out-of-range `i` returns an error on T0 (the program aborts with E201).
The JIT logs the same E201 and returns `nan`: the native float return lane has
no transport for the error the assignment boundary raised. Present on v46.
Same family as LR12-16. Repro: `temp/t30/h/err_prop.ls`. A boxed (`any`)
return propagates correctly.

Closed as a symptom: the four entries are one missing feature — TE-15's
containment and the defect system channel — recorded as [LR12-24](Lambda_Issue_Ledger.md#lr12-24).

<a id="lr12-19"></a>**LR12-19 · Literal-bounded dense loops read past a short array · FIXED 2026-09-18**
S7.1.3v2, D5.3.1. Found in Tune30 T30-1; present on v46. For
`while (i < 5) { … a[i] … }`, `mir_dense_loop_scan` never copied the literal
bound into its result, so the dense guard compared each array's length with
`-1`, which is always true. Every proven read then loaded past the end of a
shorter array instead of yielding null: `count_lit([1, 2])` counted 0 nulls
where T0 counts 2. Fixed by copying the literal. Once fixed, a second defect
made the guard always false: for a literal bound it emitted
`mulo 5, 5; bo`, MIR folds the product into a move, and the `bo` read a
stale flag. The square is now computed at compile time. Regression
`test/lambda/proc/dense_loop_short_array.ls`.

<a id="lr12-20"></a>**LR12-20 · A dense-guard proof leaked into its fallback arm · FIXED 2026-09-18**
S7.1.3v2. `mir_expr_may_be_null` treated a read that is provable under the
dense guard as never null, even outside the guard-true arm. A versioned
tree's merged result (or a guarded load) can still be the null a short array
yields, so `s = s + a[i]` in a loop skipped the declared binding's rejection
and produced `nan` where T0 raises E201. The proof is now used only while the
arm assumes the guard. Regression: same fixture.

<a id="lr12-21"></a>**LR12-21 · Index arithmetic over lane sentinels wrapped into a valid index · FIXED 2026-09-18**
S7.1.3v2, S4.1.2. `mir_emit_native_index_expr` gave a leaf no validity check,
so a sentinel lane value (`INT_LANE_INF` = `INT64_MAX`, `INT_LANE_NEG_INF` =
`INT64_MIN+1`, `INT_LANE_NAN`, the null lane) entered the index sum as a plain
integer: `a[x + y]` with `x = inf, y = -inf` wrapped to `a[0]` and
`-inf + -inf` to `a[2]`, where T0 yields null. The band test sat only on the
result, which a wrap satisfies. Each leaf that `mir_int_lane_operand_proven_in_band`
does not prove now carries the exact three-instruction test
`(v >> 53) + 1 <=u 1`; a sum of in-band leaves cannot wrap, so the result's
band test is gone and the poison is `(value | mask) >>u shift` (`INT64_MAX`,
which every bounds check rejects, including one holding a nonnegative index
proof that skips its `< 0` test). Present since v46. Regression:
`test/lambda/proc/index_sentinel_sum.ls`.

<a id="lr12-22"></a>**LR12-22 · A raised E201 inside a JIT function yields a value instead of propagating · CLOSED 2026-09-18 — consolidated into [LR12-24](Lambda_Issue_Ledger.md#lr12-24)**
S4.1.2, S7.1.3v2. `pn f(data: int[], n: int, stride: int) int` whose body does
`acc = acc + data[i] + j` with `i` out of range raises E201 on both tiers, but
T0 abandons the caller's statement while the JIT returns `inf` and the caller
prints it. Same family as [LR12-18](#lr12-18) (a native return lane has no
error channel), seen here on a declared int lane. Probe:
`temp/t30/h/tier_divergence_probe.ls` (`wide=` and `sentinel=` lines print on
the JIT only). Pre-existing: reproduces on the Tune29 binary.

Closed as a symptom: the four entries are one missing feature — TE-15's
containment and the defect system channel — recorded as [LR12-24](Lambda_Issue_Ledger.md#lr12-24).

<a id="lr12-23"></a>**LR12-23 · The interpreter's compact-int loop re-ran a partially applied iteration · FIXED 2026-09-18**
S4.1.2. Reported as a saturation disagreement — `steps = steps + m` with `m`
doubling gave `9007199254740991` on the JIT (the exact sum `2^53 - 1`, a legal
int) and `inf` on T0 — but the cause was worse than saturation.
`interp_fast_int_exec` commits each assignment as it executes it, and a value
that leaves the compact band abandons the fast path *mid-body*; the ordinary
evaluator then re-ran the whole iteration, so every statement that had already
committed ran a second time. `while (i < n) { c = c + 1; m = m * K; i = i + 1 }`
returned **4** for `n = 3`: a wrong answer with no saturation in sight. One
iteration is now atomic — `interp_fast_int_collect_targets` records the
register slots the body can write and a bail restores them, so the ordinary
evaluator resumes from the state the iteration started with. Regression:
`test/lambda/proc/loop_fast_path_bail.ls` (pre-fix T0: `bail=4`, `double=inf`,
`guarded=25`).

The second instance noted against this entry — `int(r * (r + 1) div 2)` with a
saturating `r`, where T0 abandons the statement and the JIT prints `inf` — is
*not* this bug. It is the error-propagation family of
[LR12-22](#lr12-22)/[LR12-18](#lr12-18) and stays open there.

<a id="lr12-26"></a>**LR12-26 · An `fn` may call a statically-known `pn` · RESOLVED 2026-09-18 (S12.1.1v2, C20.7)**
Resolved by the designer's ruling that a script's top level is functional: the check now
runs in every `fn` context, and the three reliance sites below were migrated.
Original entry:
S12.1.1 says `fn` cannot call `pn`, and the ruling is unmarked, but no check
exists for a direct call: `fn bad(x) => logsq(x)` with `pn logsq` compiles and
runs on both tiers. Only `call()` (`validate_effect_polymorphic_call`) and pn
object methods were checked. The dynamic half (a `pn` reached through a value)
was closed 2026-09-18 with S12.1.4v3(6), and the static rule now holds inside
`function` bodies (C20-3) via the colour walk in `lambda_ast_finalize_script`
(`colour_walk_call`, `build_ast.cpp`). Extending that one check to every `fn`
context breaks three reliance sites: `lmd/package/dom/edit_history.ls`
(`fn clear_history`/`fn replay_retained` call `pn session.set_history*`),
`test/lambda/proc/type_binder_proc_raw.ls` (module-level calls to `pn`s), and
`test/mir/lambda/tune26_nested_tco_native_result`. Blocked on a ruling for the
module top level's colour, which no S#/D# point states (see C20.6).

<a id="lr12-27"></a>**LR12-27 · `push` and direct-write failures repaired; caller must acknowledge rejected-store outcomes · FIXED 2026-11-24 (found 2026-09-21; push fixed 2026-09-25; direct writes fixed 2026-11-03)**

**Original report (retained):**
In a `pn`, `var a = [1, 2, 3]; push(a, 4)` leaves `a` as `[1, 2, 3]` on both
tiers: the literal is an uncertified `ArrayNum` and `push` returns a soft error
that nothing surfaces (`collection_runtime.cpp:240`, "an uncertified ArrayNum
has no append contract"). `int[]`, string, and mixed arrays append correctly.
Likewise `var b = [1]; b[5] = 2` only logs "index 5 out of bounds"
(`lambda-eval.cpp:8200`) and the procedure continues with exit 0. Both
contradict **S7.1.3v2** (writes are checked and raise through the `T^`
channel).

*Fixed 2026-09-25 (push):* S9.1.1 makes `push(b, v)` mean `b' = b ++ [v]`, and index writes already keep an open packed array's lane or widen it in place. `array_num_push_open` (`lambda-eval.cpp`) does the same for push: it appends in the lane when every item fits and otherwise converts to a generic Array, then spreads a list (D3.3.1); a view or an N-D array refuses, as splice does. `pn_push_cow` no longer checks an open binding against a past admission's certificate (SI3v2): after `pn g(x: int[])` had admitted `u`, `push(u, "s")` had failed. `proc/jit_tail_if_push_error` now fails its push on a matrix, and `proc-ext/list_var_mutation`, green at last, moved to the baseline. Fixture `test/lambda/proc/push_open_packed.ls`.
*Fixed 2026-11-03 (direct writes, S7.1.3v3 / S7.7.6v2):* the setter already returned a rich E302, but both tiers could discard it in a procedure without a declared error return. T0 now establishes the store boundary for unannotated roots as well. MIR's raw positional fallback arms route the setter's error through that boundary before statement-result discard. The original `pn main() { var b = [1]; b[5] = 2; print("unreachable") }` reports E302, exits one and never prints the marker on interp/jit/auto. Native-result transport no longer blocks this fix (D7.1.3). `proc/ledger_index_write_error` checks recovery, native int/float results, unchanged snapshots, skipped tails and inner-block containment; the original main is a negative regression. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Handler_Write_Followup (done).md>).

*Ruled 2026-11-24 (USER, S7.5.5v2):* when a rejected store can reach the
caller as an error outcome, the caller must acknowledge it under S7.5,
including when the `pn` has no declared return type. Statically reject an
unacknowledged call outcome that would be overwritten. The originating
store's containment and the existing acknowledgement forms still apply.
*Implemented 2026-11-24:* the completed AST publishes possible rejected-store
outcomes from the owning block into the existing procedural result inference
and acknowledgement check. Calls can be rejected at the caller even when
the declaration is forward or the result has no explicit error annotation.
A failure consumed inside the procedure creates a caller obligation only if
its value reaches the call result. A directly proved in-bounds literal
store creates no failure outcome. Known clean-call propagation diagnostics
now run after the outcome solve, so a forward or inferred writer can use
postfix `^` without a stale warning.

The original caller ran its following statement and exited zero with a
failed store on interp/JIT/auto. The forward-call regression
`negative/semantic/store_error_overwritten.ls` rejects it with E228 on all
three tiers. `proc/ledger_index_write_error.ls` checks capture, recovery,
propagation, inner containment and a proved clean write. Caller migrations
retain expected failures as values in fixtures that inspect partial state.
Other affected callers propagate errors. The array-region emission budget
records one shared extra root slot and three stores for the observed writer
outcomes (D6.3.3), with unchanged safepoints and number homes.

Qualification: **12/12** focused executions across interp/JIT/auto with
normal and forced/poisoned GC. MIR emission **595/595**, forced GC **368/368**,
ratchet **25/25**, diagnostics **343/343**, and MVP emission units **66/66**.
The final Lambda baseline passed **6,103/6,125**. Loopback and isolated reruns
passed 16 of its 22 failures. The remaining six are DOM/Hotwire and
tier-parity cases covered by LR12-63 and LR12-70. Logs:
`temp/lr12-27/lambda-baseline-final.log`, `scripts-loopback.log`,
`serve-loopback.log`, and `mvp-errors-isolated.log` in `temp/lr12-27/`.
The pinned release host passed Test262 **40,261/40,261** with zero
regressions and matched the focused procedural golden on all three tiers.
See `temp/lr12-27/test262-baseline.log` and `test262-release.sha256`.

<a id="lr12-28"></a>**LR12-28 · A list stored in a field or `fill` keeps its list-ness (S2.5.6, S2.5.7) · FIXED 2026-09-23**
`<e a: (1, 2)>` stores the attribute as a list, so reading `e.a` into an array
literal spreads it (`[…, e.a]` gains two items); S2.5.6 rules that a
single-value slot of a persistent container stores the array image `[1, 2]`.
`fill(2, (1, 2))` stores the list as one element twice (`len` 2) where S2.5.7
rules the list `(1, 2, 1, 2)` (`len` 4). Both tiers.
*Partially resolved 2026-09-22 (P2):* `fill` follows its item —
`fill(2, (1, 2))` is `(1, 2, 1, 2)` and `fill(0, (1, 2))` is `null`.
*Fixed 2026-09-23 (P3):* every single-value slot stores the array image — map,
element, and object literals, member writes (`fn_map_set`, the checked and
COW setters, `vmap_set`), and the MIR's direct field stores, which convert
through `slot_image` whenever the value's static type may hold a list — and
the source list keeps its kind. Record: [plan §12](<impl/Lambda_List_Fixes (done).md>).

<a id="lr12-29"></a>**LR12-29 · The interpreter ran `on` handler bodies as functional blocks (S12.1.3, S2.5.3) · FIXED 2026-09-22**
An `on` handler is a `pn` (S12.1.3), so its body yields its last value
(S2.5.3). MIR compiles every handler with `in_proc` set, but the interpreter
ran handler bodies in a frame with no `fn` node, so `eval_content` built the
body as a list. That was invisible while blocks normalized like content. Once
P1 of the list fixes made blocks keep `null`, the `<input>` keydown handler
in `dom/form.ls` returned `(null, verdict)` — its `if (…) { return … }`
without an `else` contributed the `null` — and the truthy list read as
"handled", so the document-level paste shortcut never ran (paste into a text
field was a no-op; `rsc_scale_context_menu_matrix`, `dom_pkg_paste_ime`).
Handler frames now carry `proc_handler`, which `eval_content` treats like a
`pn` frame.

<a id="lr12-30"></a>**LR12-30 · An `fn` can call a built-in procedure (S12.1.1v2) · FIXED 2026-09-22**
`fn f() => print("x")`, `output(…)`, `cmd(…)` and `today()` all compiled and
ran from `fn` context, including the module top level. The colour walk
(`colour_walk_call`, `build_ast.cpp`) skipped every system function, although
these rows are `is_proc` in `sys_func_defs`. The walk now reads `is_proc` for
every system-function callee, built-in rows and host-module `pn(...)` Jube
rows (D7.1.1, ES48) alike, and reports E224. A name with both colours
(`call`) has already resolved to its `fn` row by then. Reliance sites migrated
with the fix:

| Reliance on built-in procedures in `fn` context | Sites | Migration |
|---|---|---|
| Documentation examples (`check_doc_blocks.py`), mostly top-level `print` | 21 | effects moved into a `pn` (`pn main()`, or a named `pn`); three functional showcase scripts in `Lambda_Reference.md` now end with their value instead of printing it |
| Test scripts (`input_md_simple`, `input_rst`, `datetime_funcs`), none gated | 19 | rewritten as `pn main()` |

A compile-only scan of every tracked `.ls` outside `negative/` (1,708 files,
the 168 package modules through import drivers) finds no remaining site.
Still open around the fix: `now` and `today` are unimplemented (`func_ptr`
NULL; any call fails with "import of undefined item pn_today"), while the
0-argument `datetime()` and `justnow()` read the same clock but are registered
`fn`, and the `log_*` family is `fn` although it writes the log. Which of these
are effects is unruled.

<a id="lr12-25"></a>**LR12-25 · A contained error was invisible to `print` and escaped containment through `string()` · FIXED 2026-09-27**
S7.4.2, TE-18 case 5, identical on both tiers: `print(r)` of a contained
error printed an empty line, `print("x " ++ r)` printed nothing, and
`string(r)` re-raised the error as a top-level E201 that ended the script.
*Fixed 2026-09-27, both tiers:* `print` renders an error as `error` (`pn_print`, `lambda-proc.cpp`): it inspects the value rather than propagating it (S7.9.3). `string(err)` no longer escapes. S11.4.3 makes a rejected error operand the call's value, and a system function that rejects errors (`len`, `count`, `index_of`, `last_index_of`, `ord`, `string`, `symbol`, `name`, `normalize`, `split`) now hands the error on as its result wherever an operand may be one: `AstCallNode::rejected_error_flows`, set by build_ast and read by T0's `eval_sys_call` and by the JIT, whose own solve narrows it where every operand is proven clean (an operand whose type admits error keeps it). A declared binding of that result skips (S7.7.2); an unannotated one holds it. Fixtures `proc/print_error_value.ls` and `proc/rejected_error_value_flow.ls`. Residue: [LR12-36](#lr12-36), since fixed.

<a id="lr12-36"></a>**LR12-36 · An error in an `any`-typed operand still returned from the enclosing function at a reject-error system function (S11.4.3, S7.7.1) · FIXED 2026-09-27**
```
fn g(m: any) { let n = len(m); [n, "reached"] }
g(error("y"))      // error on both tiers; S11.4.3 wants [error, "reached"]
```
Found by the error containment pass. [LR12-25](#lr12-25) made the rejected error the call's value only where an operand declared error or might carry a defect; an operand typed `any` admits an error without declaring one, so both tiers kept the old early return for it, which S7.7.1 and S7.7.3 forbid.
*Fixed 2026-09-27, both tiers, at the user's request to make value flow the only path:* the early return is gone. T0's `eval_sys_call` always returns the rejected error as the call's value, and the JIT no longer tests an unflagged call's operands. `rejected_error_flows` now counts every operand whose type admits error: explicit `any`, and a member or element read typed `any`, since an Item-lane container keeps errors (S7.8.2). An unannotated parameter or return is `any \ error` and adds no test. Three JIT paths had bypassed the flag. The `|>` form (`m |> len`, `m |> split(",")`) handed the piped error to the C helper, and `fn_len` read it as 0; build_ast now sets the flag over the piped operand, and the pipe lowering builds the same join. Every JIT planner that reads a call's join reads such a pipe the same way (`mir_value_call`): the carrier oracle, the argument error guard, boundary redundancy, the native-return lane proof, return deferral and the bitwise lane fallback. Until they did, a piped join passed to an `int` parameter, declared `int` or returned from an `int` function read the error as 0. A typed-array argument returned an error argument from the caller; it now takes the call's error join, as the other argument paths do (S7.7.3). `split(m, ",")^` joins and then propagates. Fixture `proc/rejected_error_any_operand.ls`, pinned on every tier; the base build fails it on both. `make test-lambda-baseline` 5975/5975, with two emission pins re-baselined for the join: `tune26_optional_int_boundary` (`ord(value: any)`) and prettier_ast (+160 module instructions; reasons in `test/mir/mir_budgets.json`).
Runtime cost: release builds, paired A/B against the tree before this fix, 11 pairs over 54 rows (`temp/errc/ab_lr1236*.json`). The flag moved `cd`'s `while (i < len(keys))` (`keys` read from an untyped map) onto `fn_lt` (untyped 1.31×), so an ordering over an int join now compares the lanes inline, the same TE-17 I3 lowering as join arithmetic, and a condition tests the resulting bool Item against `true` in one compare. After that, cd is at 1.02×, and prettier_ast (typed) runs 0.88×, because its comparisons over defect-capable `flat_length` joins no longer call `fn_le`/`fn_ge`. Still slower: log_pipeline (typed) 1.16× and crypto_sha1 (untyped) 1.07×. Both run `ord(s[i])` over a string, whose positional index is typed `any` although it can only be a one-character string or null, so the call joins. Typing that read `string?` would remove the join; it is not done here.


<a id="lr12-37"></a>**LR12-37 · An index write to a map binding that had been copied was lost (S9.1.2) · FIXED 2026-10-05 (found the same day, while fixing LR03-38)**
`var g = {k0: 0}; var h = g; g["k0"] = 99` left `g` unchanged on the JIT, with a constant or a variable key; `g.k0 = 99` worked. The member route of the index-assign lowering called `member_set_cow`, which detaches a shared owner and returns the private copy, and dropped the copy: unlike the positional route it neither relinked a nested place through its COW spine nor republished a marked bare binding. **Fix:** the member route does both, through the same `mir_emit_cow_path_set` and the helper `mir_emit_marked_root_member_set`, now shared with the positional route. Fixture `test/lambda/proc/map_index_write_after_copy.ls` (constant key, variable key, nested place).

<a id="lr12-38"></a>**LR12-38 · `var r = o` with `o` a plain parameter aliased the caller's container, so a write through `r` changed the caller's value (S9.1.2) · FIXED 2026-10-05 (found the same day, while writing the jq benchmark VM)**
`pn f(o) { var r = o; r.x = 7; r }` called with a `let a = {x: 1}` left `a.x == 7` on all three tiers, with member or index syntax, and `r = o` by reassignment did the same. An alias is an ownership boundary only when its source is an owned binding or a `var` parameter (`mir_expr_is_owned_binding_alias`; T0's declaration and reassignment binds), and a plain parameter is neither, so neither binding was marked. CW29's snapshot covers only writes through the parameter itself. **Fix:** `build_ast` flags each binding aliased from a plain parameter that the body writes through (`NameEntry::param_alias_written`, from the same `ast_body_may_write_entry` walk CW29 uses), and both tiers mark such an alias (`ast_parameter_alias_marks`), so its first write detaches. A read-only alias or rebind stays a borrow and keeps its typed lane: marking every parameter alias boxed `tune14_rebind`'s `int[]` locals. Fixture `test/lambda/proc/param_alias_write.ls`.


<a id="lr12-39"></a>**LR12-39 · A copy-on-write copy of a parsed container inherited `is_immortal`, so every later write copied it again and an un-republished write was lost (S9.1.2) · FIXED 2026-10-06 (found the same day, while writing the D3.4.3 external-parent fixture)**
`let doc = parse("{\"a\": 1}", 'json')^; var p = doc; p.c = 3; p["d"] = "four"` ended with no `d`, on both tiers; so did `p["c"] = 3; p["d"] = "four"`. A first index write alone, a member write, and a literal source all kept it. `clone_mutable_container_flags` (lambda-eval.cpp) copies the source's flag byte and clears `is_static` and `is_data_migrated`, but kept `is_immortal`, which `map_pooled` sets on every parsed map. `cow_prepare_write` treats an immortal container as shared, so each write to the copy copied it again and returned a new object; the compiler republishes the result of the write that detaches a marked alias, but rightly treats the copy as unique afterwards, so the second write's new object was dropped. The copy's data is written in the mutable encoding, so keeping the bit also made immortal-owner reads (`map_read_field_for_owner`, `container_scalar_read`) misread its wide scalars. **Fix:** a COW copy clears `is_immortal`. Covered by `test/lambda/proc/map_external_parent.ls` (the parsed section), on JIT and auto and in the forced-GC sweep. Found alongside, still open: [LR12-40](<Lambda_Issue_Ledger (fixed).md#lr12-40>) and [LR12-41](<Lambda_Issue_Ledger (fixed).md#lr12-41>).
<a id="lr12-51"></a>**LR12-51 · New disk API dereferences an immediate limit as a wide integer · RESOLVED (2026-11-11)**

**Resolution:** The new disk bridge decodes an immediate `LMD_TYPE_INT` with `it2i()` instead of dereferencing a wide scalar home (D2.3.4). Root enumeration uses the held root anchor, and empty-file publication supplies the shared writer's required non-null zero-length buffer. Capture, enumeration, empty content and stale tokens are covered by the native integration fixture.

**Qualification:** final Lambda baseline **7,458/7,458**, runtime **2,347/2,347**,
native MIR GC **368/368**. Normal coverage is **44/44** on interpreter, AUTO and
JIT. Selected GC/poison runs passed **7/7** on JIT and **4/4** on interpreter/AUTO;
the rebuilt host repeated four focused normal and four stress fixtures per tier.
Evidence: `temp/sync-local/baseline.log`, `normal-coverage.json`, per-tier stress
summaries, `*-post-build-*-summary.log` and `qualification-inputs.json`.
[Implementation and qualification](<impl/Lambda_Impl_Sync_Local_Repository (done).md>).

<details><summary>Original report and investigation before qualification</summary>

The first uncommitted `lambda.io.disk.capture(root,"a.bin",100)` implementation
crashed at address `0x64`. LLDB identified `Item::get_int64()` in the shared
limit decoder: it checked for an immediate `LMD_TYPE_INT` but then used the
pointer-backed wide scalar accessor (D2.3.4). This was introduced during the
local-repository work, not reproduced on the starting runtime without that API.
The patch uses `it2i()` after the tag check; it changes no integer semantics.
The native integration regression checks bounded capture/enumeration and
stale-token rejection. Evidence: `temp/sync-local-native-backtrace.log`;
fixture `test/lambda/proc/sync_local_native.ls/.txt`.
Final tier and forced-GC qualification is pending in
[the local repository plan](<impl/Lambda_Impl_Sync_Local_Repository (done).md>).

</details>

<a id="lr12-52"></a>**LR12-52 · `io.delete` rejects dangling symlinks before the physical remover runs · RESOLVED (2026-11-11)**

**Resolution:** The Lambda wrapper delegates directly to the existing physical remover, which uses `lstat` and never follows a link into its target. The redundant following existence check is removed. Invalid/deletion failures now return a current rich error, preserving S12.4.4v4 / D11.1.2 behavior and avoiding a stale prior message. No sibling source changed.

**Qualification:** final Lambda baseline **7,458/7,458**, runtime **2,347/2,347**,
native MIR GC **368/368**. Normal coverage is **44/44** on interpreter, AUTO and
JIT. Selected GC/poison runs passed **7/7** on JIT and **4/4** on interpreter/AUTO;
the rebuilt host repeated four focused normal and four stress fixtures per tier.
Evidence: `temp/sync-local/baseline.log`, `normal-coverage.json`, per-tier stress
summaries, `*-post-build-*-summary.log` and `qualification-inputs.json`.
[Implementation and qualification](<impl/Lambda_Impl_Sync_Local_Repository (done).md>).

<details><summary>Original report and investigation before qualification</summary>

The external-sync test correctly rejects a symlink during a complete scan,
but cleanup with `io.delete` fails if the link target does not exist. The
Lambda wrapper in `lambda/runtime/lambda-proc.cpp` first calls `file_exists`,
which follows the link. The existing shared `file_delete_recursive` already
uses `lstat` and physical traversal and can remove that directory entry safely.
The wrapper's bare ItemError also allowed an older caught error's message to
appear as the failure, obscuring the cause. No sibling source defect is involved.

The patch removes the redundant following check and returns a rich, current
error for invalid targets/deletion failure (D11.1.2, S12.4.4v4).
Regression: `test/lambda/proc/io_delete_symlink.ls/.txt` checks a dangling link,
a link to a directory, preserved target bytes, and the missing-path diagnostic.
Evidence: `temp/sync-local-external-probe.log`, the temporary stage trace and
`temp/sync-local/external-interp.log`. Final qualification is pending in
[the local repository plan](<impl/Lambda_Impl_Sync_Local_Repository (done).md>).

</details>

## 13. Schema validator (LR13)

<a id="lr13-17"></a>**LR13-17 · CLI schema imports dereference a null runtime · FIXED 2026-10-29 (verified 2026-10-28)**

Passing an implementation module with imports to `lambda validate -s` crashes
while loading its schema, before data validation. The schema compiler has no
`Runtime`; the import path reaches `lambda_script_cache_request` in
`runtime/runner.cpp:1359` and dereferences `runtime->static_warning` with
`runtime == nullptr` (LLDB confirmed). This prevents safely composing imported
schema definitions through that CLI path; contract checking is the concern of
**S11.4.1v3**. The Meadow deliverable has a standalone type-only schema, which
validates successfully; importing the application resolver is not its schema
entry point. A general fix needs proper compiler/runtime ownership for schema
imports, rather than suppressing the fault. Evidence:
`temp/procart-meadow/schema-backtrace.log`, working tree based on `7c7ebfc81`.

**Resolution/verification (2026-10-29).** S11.4.1v3 / S16.9.8 / D5.2.5: schema loading uses the normal AST-only loader with an owned Runtime and the schema source directory. Imported type owners outlive the registry through the result pool; CLI result destruction releases them before the shared input cache. The old C loader entry is retained alongside a source-path-aware entry. Relative valid/invalid schema inputs and post-registry reporting have native regression coverage. Full implementation and gates: [ownership follow-up](<impl/Lambda_Impl_Ledger_Ownership_Followup (done).md>).


<a id="lr13-14"></a>**LR13-14 · The empty bracket pattern `[]` admits every array (S11.1.6v3) · FIXED 2026-10-28 (found 2026-09-26, extending S11.1.7 to container literals)**
`[1, 2] is []` and `[[1]] is [[]]` are `true` on both tiers. S11.1.6v3 reads `int[0]` as `[]`, the empty array. A zero-slot pattern has no `item_patterns` (`fill_sequence_pattern_slots`), and `validate_against_array_type` reads that as "no per-slot pattern", then finds no `nested` type and admits the array. A fix gives a bracket pattern its length check even with no slots, keeping the homogeneous carriers (a `TypeArray` with only `nested`) apart. Until then the S11.1.7 reduction decides `[]` by its kind only.

**Resolution (2026-10-28).** S11.1.6v3: a zero-slot bracket pattern enforces zero length. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr13-15"></a>**LR13-15 · A present `null` map field is admitted only by a run type: `{a: null} is {a: null}` is `false` (S11.1.6v3) · FIXED 2026-10-28 (found 2026-09-26, extending S11.1.7 to container literals)**
A map keeps a `null` field (`len({a: null})` is 1), and the validator admits it only when the field's type is a run with a zero minimum (`type_admits_null_value`, `validator_internal.hpp`). So `{a: null} is {a: int?}` is `true`, while `{a: null} is {a: int | null}` and `{a: null} is {a: null}` are `false` on both tiers, though S11.1.6v3 makes `T?` the same type as `T | null`. A fix asks the field's type whether it admits `null` (`lambda_type_matches`) and leaves absence to `f?:`. The S11.1.7 reduction does not decide on a field that may be `null`, so it is not affected.

**Resolution (2026-10-28).** S11.1.6v3: present null uses null/union admission, retaining zero-minimum run behavior and separate field-absence checks. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr13-16"></a>**LR13-16 · A literal-type mismatch names the literal's kind: "Expected type 'string', but got 'string'" · FIXED 2026-10-28 (found 2026-09-30, site snippet pass)**
With `type LogLevel = "debug" | "info" | "warn" | "error"` as a field type, `log_level: verbose` in YAML fails validation correctly, but the first error reads `[TYPE_MISMATCH] Expected type 'string', but got 'string' at .log_level|1`. `add_type_mismatch_error_ex` (`lambda/validator/validate_helpers.cpp:60`) names the expected type with `type_to_string`, which gives a literal type's kind. A range contract already gets its own name from `lambda_type_format_contract_name` (`:74`); a literal arm needs the same, so the message can read `Expected "debug", got "verbose"`. The union summary that follows it is right.

**Resolution (2026-10-28).** Literal mismatch diagnostics use the existing contract-name formatter and display the expected singleton. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr13-1"></a>**LR13-1 · Suggestions are built but never surfaced · RESOLVED 2026-09-05**
Validation now populates the existing correction generator before errors are
reported when `show_suggestions` is enabled; errors constructed outside a
`SchemaValidator` lazily take the same reporting path. Missing/unexpected
schema-field errors can now call the existing field-ranking helper when the
containing map type is available. The option explicitly suppresses both
population and reporting. Regression:
`LambdaValidator.TypeMismatchSuggestionsAreAttachedAndReported` verifies the
hint appears and that disabling the option omits it.


<a id="lr13-10"></a>**LR13-10 · Element content is checked by pattern-item count, never matched against the pattern · FIXED 2026-09-25 (found 2026-09-25)**
`validate_against_element_type` checks an element's content only by comparing its child count with the type's `TypeElmt::content_length` (`validate.cpp:826` in the fast verdict, `:871` on the reporting path). For a type pattern that field counts the items of the content pattern (`parse_type_pattern.cpp:1510`), so an occurrence stands for exactly one child. The children themselves are never validated: neither their types nor their own content patterns are checked. `is` reaches the same check through `fn_is` → `schema_validator_validate_type` (`lambda-eval.cpp:2248`). Reproduced on both tiers with a build of `293b7a175`; none of the code involved has changed since.
- With `a = <ul <li "a"> <li "b"> <li "c">>`, `a is <ul; <li>*>` is `false`, but `a is <ul; <p>, <p>, <p>>` is `true`.
- `<ul> is <ul; <li>?>` is `false`: an empty run still needs one child.
- `validate` of an XML file holding three `<li>` fails against `<document; <li>*>` and `<document; <li>+>` ("Element content length mismatch: expected 1, got 3"), while a file holding three `<p>` passes `<document; <li>, <li>, <li>>`. XML input wraps its top-level elements in `document`.
- The [Validator Guide](../doc/Lambda_Validator.md)'s own `Page` schema relies on runs (`<meta …>*`, `<h1>+`, `<p>*`). Under this check a run counts as one child, and the nested patterns are never reached.

**Why it went unnoticed:** the validator GTests build `TypeElmt`s by hand with `content_length` set to the exact child count they want (`test_validator_features_gtest.cpp`, `test_ast_validator_gtest.cpp`); no Lambda test puts an occurrence inside element content; and the validator targets run outside the baseline (the validator's [LR13-9](Lambda_Issue_Ledger.md#lr13-9), filed as LR12-1). The S2.1.3 and D3.1.1 implementation footnotes (Appendix A of each formal spec) and that LR13-9 entry all record the count check as implemented, without this caveat.

*Fixed 2026-09-25 ([Impl_Element_Type_Sharing P0](<impl/Lambda_Impl_Element_Type_Sharing.md>)):* S11.1.6v3 ruled element content a sequence-pattern slot. The content section now resolves to `TypeElmt::content_list`, a typed `TypeList` filled as a bracket pattern is, and `validate_against_element_type` matches the children with `array_pattern_runs_match` in the fast verdict and with the shared `validate_sequence_pattern` on the reporting path. A second defect under the same symptom: the per-slot shortcut `array_pattern_simple_type_matches` reduced a structural slot (`<p>`, `{y: int}`, `[int, int]`) to a TypeId test, so `[<li>]` matched `[<p>]` as well; only bare kinds take it now. Every reproducer above now answers correctly on both tiers. Tests: `test/lambda/element_content_pattern.ls`; the validator GTests use content patterns instead of counts.

<a id="lr13-11"></a>**LR13-11 · The validator refused every element of a constrained element type (S11.4.6) · FIXED 2026-09-25 (found 2026-09-25)**
The validator enforces a constrained type's base, TE-10's interim. Reached directly, a `TypeConstrained` is read as a TypeType, whose `type` field its `base` overlays. Wrapped in a TypeType, as an element of `Pos[]` or a field of `{v: Pos[]}` is, it stayed a constrained type after `unwrap_type`, and a TypeId compare refused every element: `[1, 2] is Pos[]` was `false` while `let xs: Pos[] = [1, 2]` was admitted.

*Fixed 2026-09-25.* `unwrap_type` (`validator_internal.hpp`) peels constrained layers to the base. The predicate is still not evaluated there (SO9), so `[-1] is Pos[]` is `true`. Fixture `constrained_type_base.ls` §8.

<a id="lr13-12"></a>**LR13-12 · The validator refused a bare datetime, binary or decimal type, read a sized type's size as a type kind, and let `date` admit any datetime (S10.1.1v2, S11.1.1v3) · FIXED 2026-09-26 (found 2026-09-26, auditing S10.1.1v2)**
An expression builds a union's arms bare (`int | datetime` in an expression holds the bare `TYPE_DTIME`), where type syntax wraps them, and `validate_against_type` dispatched only seven bare scalar kinds; the rest fell into "Unsupported type for validation" and admitted nothing, so `t'2025-01-01' is (int | datetime)` built in an expression was `false`, and so were a date against `date | 1` and a decimal against `decimal | 1`. Separately, a sized numeric type stores its size in `kind`, and the base-type walk tested `kind` before the tag, so `i16` read as an occurrence and `i32` as a union: `5i16 is (i16 | string)` and `7i32 is (i32 | string)` were `false` in type syntax too. And the base-type walk matched `date` and `time` by tag, so `t'10:30' is (date | int)` was `true`.

*Fixed 2026-09-26.* A base type's admission once its wrapper is off is one function, `validate_against_base_payload`, which the wrapped path and every bare scalar kind share (a bare literal still compares its value); its construct tests read `kind` only on `LMD_TYPE_TYPE`; `date` and `time` test the value's precision as `fn_is` does. Fixture `type_set_operators_expr.ls` ("a type arm admits as it does in type syntax").

<a id="lr13-13"></a>**LR13-13 · A literal union member tested the TypeId before the value, so `1.0 is (1 | 2)` was `false` while `1.0 is 1` was `true` (S11.2.1) · FIXED 2026-09-26 (found 2026-09-26, with LR03-32)**
`validate_against_primitive_type` compared a literal's value only when the item's TypeId equalled the literal's. A lone literal is admitted by `==` in `lambda_type_matches` (LR03-11), so `1.0 is 1` held, but a union's members go through the validator, where the float failed the int tag: `1.0 is (1 | 2)` was `false`, as was `[1.0] is [1 | 2]`.

*Fixed 2026-09-26.* The validator tests a literal type by `array_pattern_literal_matches` before any TypeId, the one literal equality the sequence-pattern slots already used, now declared in `validator.hpp`; the S11.1.7 reduction uses it too. Every primitive failure now carries its error, since a caller may judge a merged result by its error count. Fixture `type_literal_admission.ls` (`across`).

## 13.1 Verification-pass records (LR03 and ledger hygiene)

<a id="lr03-36"></a>**LR03-36 · A widened `var`'s earlier reads keep the initializer's lane in derived types (S12.2.1) · FIXED 2026-10-28 (found 2026-10-05, while writing the jq benchmark translations)**
`build_ast` sets `type_widened` when it builds the first assignment that changes an unannotated `var`'s type, and identifier reads typed after that point read as `any`. Reads typed before it keep the initializer's type. That includes the right-hand side of the widening assignment itself and anything above it in a loop body, which the back edge reaches with the new value. Both tiers trust some types derived from those stale reads. **Fixed (T0, direct case):** `interp_array_kind` no longer builds a compact numeric literal around a widened identifier, as MIR already did (`w = [w, w]` stored the array as 0 on T0; fixture `proc/interp_widened_var_literal.ls`). **Still open:**
- On T0, `var t = 0; ... let c = t; t = [c, c]` still gives `[0, 0]`. `c` is a `let` whose type was copied from the stale read. MIR is correct here.
- On both tiers, `var w = 0; ... w = [[w, w]]` and `var z = 0; ... z = [z + 1]` raise "array_num_set_item: non-numeric value rejected by numeric lane". `detect_ndim_literal`, which both tiers share, and expression types inherit the stale lane.

A sound fix types the reads before the widening assignment: either a declaration-time scan, as MIR's `mir_nested_control_writes_binding` does, or re-resolving the scope once an entry widens.

**Resolution (2026-10-28).** S12.2.1; D4.3.3: compact and N-D literals reject stale widened dependencies, including immutable aliases and nested arithmetic. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr03-44"></a>**LR03-44 · A numeric or bool literal type admits any value of its kind as an array item or a bracket-pattern slot (S11.2.1, S10.1.1v4, S11.1.1v3) · FIXED 2026-10-28 (found 2026-10-21, while implementing S11.4.12)**
```
type Lit = 1
type F = 1.5
type B = true
let a = [3]
[a is 1[], [2] is Lit[], [2] is Lit[1], [2.5] is F[], [false] is B[]]   // all true on both tiers
[[1, 2] is [1, Lit], [2] is [Lit]]                                      // true, true
[2 is Lit, {a: 2} is {a: Lit}, ["b"] is "a"[], [3] is (1 | 2)[]]        // false, as expected
```
S11.2.1 and S10.1.1v4 make a scalar's literal type the singleton of its value, but as the item type of `T[]` or `T[n]`, or as a type slot of a bracket pattern, a numeric or bool literal type admits every value of its kind. The same type is correct on its own (`2 is Lit`), as a map field, as a string or symbol literal, inside a literal union and as a range; declaration order makes no difference (the alias and the inline `1[]` agree), and both tiers answer the same. Every failing case is a packed `ArrayNum` (an int, float or bool lane), while text arrays, which are boxed, are checked value by value, so a lane-tag shortcut that skips the value test is the likely cause; it is not yet located. The validator path carries a guard for exactly this case: `element_contract_is_plain` (`lambda/validator/validate_pattern.cpp`) keeps a literal element contract off the tag-only path and cites `[3] is 1[]`, added in `a20e59b4f1` (2026-09-23), yet `is` still answers `true` there, so `is` reaches a different shortcut, or the guard regressed. No fixture pins the case.

**Resolution (2026-10-28).** S11.1.1v3; S11.2.1: packed kind-only shortcuts reject literal contracts and run full value membership. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr03-45"></a>**LR03-45 · `let u: type = int` is rejected statically: E201 "cannot initialize 'u' of type type with int" · FIXED 2026-10-28 (found 2026-09-27 during the string-pattern audit fixes; filed 2026-10-23)**
A `type`-annotated binding cannot hold a base type value. The static check strips the type-value wrapper from the initializer and so compares `int` with `type`. A range or pattern initializer already defers to the run-time check (`let t: type = \("\d"+)` and `let w: type = R` for a range alias work since 2026-09-27); a base type does not. Re-checked 2026-10-23 on the debug build. The cause lies outside patterns, in the static boundary relation (`static_boundary_relation`, `lambda/runtime/build_ast.cpp`). Record: [Lambda_Design_String_Pattern.md A.2](Lambda_Design_String_Pattern.md#a2-the-2026-09-27-audit-defects) (defect #9).

**Resolution (2026-10-28).** S11.1.1v3: static checking preserves the initializer as a type value before its boundary is checked. Implementation, regression fixtures and qualification: [ruled ledger fixes](<impl/Lambda_Impl_Ledger_Ruled_Fixes (done).md>).


<a id="lr03-3"></a>**LR03-3 · MIR-JIT workarounds embedded in the value model · RESOLVED 2026-09-14**
The obsolete `_store_i64`, `_store_f64`, and `push_d_safe` helpers and their JIT
registry imports are deleted. `_barg` is also deleted: it formerly accepted raw
words, fractional floats, null, errors, and arbitrary tagged values as bitwise
integers. The interpreter now always uses the Item-aware bitwise helpers, which
reject noninteger operands. MIR emits a raw word instruction only when both the
numeric classifier and `MirValue` carrier prove a native `int`; guarded or boxed
results route through the shared Item helper instead. This preserves **S4.1.2**
and the representation authority split in **D2.3.4–D2.3.5**.

Regression: `bitwise_invalid_operands.ls` verifies that fractional operands
produce `error()` under eager JIT; `transpile_bitwise.ls`,
`bitwise_lane_preservation.ls`, `sized_numeric_bitwise_go.ls`,
`sized_numeric_ushr.ls`, and `proc_bitwise_int64.ls` preserve valid compact,
sized, and wide-lane behavior.

<a id="lr03-6"></a>**LR03-6 · JS accessor-pair tag overloading · RESOLVED 2026-09-14**
`JsAccessorPair` no longer occupies a fake `LMD_TYPE_FUNC` value lane.
`JsAccessorCell` has the distinct `GC_TYPE_JS_ACCESSOR` collector tag, and an
accessor `ShapeEntry` is a map-private virtual descriptor with
`byte_offset == -1` and a direct cell pointer. The collector follows the
`Map → TypeMap → ShapeEntry → cell` edge; producers use an exact temporary
object root only until that edge is published. Generic Map readers never
decode the cell as an `Item`. Descriptor conversion materializes a fresh
physical lane before accessor→data, and abandons a former data lane for
data→accessor, as required by **D3.4.7**.

Regression: `JsInterpreter.KeepsAccessorCellsVirtualAndAliveAcrossCollection`
forces a collection after accessor installation, and
`JsInterpreter.ConvertsAccessorDescriptorsBetweenVirtualAndDataStorage`
verifies both conversion directions and the `byte_offset` invariant.

<a id="lr03-10"></a>**LR03-10 · A type with no TypeId of its own resolves to the wrong singleton · RESOLVED 2026-09-03**
`lambda_type_node_singleton` (`runtime/ast.hpp`) turns a type-annotation AST
node into the runtime type value both tiers compare against. It arms a short
list of types that need a specific singleton, then falls back to
`base_type(node->type->type_id)` — a lookup keyed on the TAG. The arms exist
precisely because a few types have no tag of their own: `date`/`time` share
`LMD_TYPE_DTIME`, `list`/`number`/`integer` have no runtime tag at all, and the
sized numerics all share `LMD_TYPE_NUM_SIZED`.

Removing `LMD_TYPE_OBJECT` put `object` in exactly that class without adding
its arm. `TYPE_OBJECT` wears the map tag to route through the container
switches, so the fallback handed back the `map` singleton, and `{x: 1} is
object` answered **true** on both tiers while a nominal element answered false.
The helper is shared by T0 and MIR, so the two tiers agreed — with each other,
and not with the ruling. Fixed by adding the `object` arm alongside the others,
and by matching `&TYPE_OBJECT` by pointer identity in `fn_is` ahead of any tag
comparison.

Two things are worth carrying forward. The tag fallback is a **silent** wrong
answer, not a failure: a type that stops having its own tag needs its arm added
in the same change, and the existing arms are the checklist. And the diagnosis
cost more than the fix, because the natural suspicion was the lookup table —
`lookup_base_type_name` was returning the right singleton all along, and the
rewrite happened one layer later, at evaluation. Printing what `fn_is` actually
received, rather than what the table returned, is what closed it.


<a id="lr03-9"></a>**LR03-9 · The C mirror in `lambda.h` never matched `struct Container` · RESOLVED 2026-09-03**
`lambda.h` carries a C mirror of the container structs "for direct field access
optimization", with the comment *"Layout must match the C++ structs in
lambda.hpp exactly"*. It did not, and nothing checked it. The real `Container`
uses eight single-byte fields (`type_id`, `flags`, `array_flags`, `map_kind`,
`cow_state`, two ctor-mask bytes, `reserved_state`), each pinned by its own
`LAMBDA_STATIC_ASSERT`. Every mirror struct instead declared `uint16_t flags`
followed by padding, so alignment put `flags` at offset 2 and the first pointer
field at 16 rather than 8 — a divergence on every one of `Map`, `List`,
`ArrayNum` and `Element`.

It was invisible because nothing in C actually read those members: `gc_heap.c`,
the one C consumer, reaches fields by raw byte offset, and every other consumer
is C++ and sees `lambda.hpp`. So the mirror was dead weight that would have
produced wrong offsets the moment any C code used it by name.

Found by the D3.1.1 phase-1 work: adding the first-ever layout assertions to
the mirror failed the build immediately. Fixed by giving all four mirror structs
the exact eight-byte header, and the assertions now stand as the guard. The
general lesson is worth keeping: a hand-written mirror without an assertion is
only accidentally correct, and this one had been wrong for its whole life.


<a id="lr03-8"></a>**LR03-8 · A shape transition on an object drops its nominal record · RESOLVED 2026-09-03**
The shape-transition rebuild in `lambda-eval.cpp` (the `fn_map_set` path,
near the `LMD_TYPE_ELEMENT` branch that allocates a fresh `TypeElmt` and
carries `name`/`content_length`/`ns` across) has no object arm: an object
falls into the plain-`TypeMap` else-branch, which builds a shape with no
`type_name`, no `base`, and no method table. Found by the 2026-09-03 layout
survey as latent — no corpus script extends an object with a new field.

Under S2.1.4 it is a **defect, not an error path**: Lambda objects are open by
default (OB15 part 3), extension is an ordinary member addition, and every
shape reached from a declared shape must share the one nominal record (OB16),
so the value stays an instance of its type and its methods keep resolving.
**Resolved with D3.1.1 phase 2.** The nominal record is now a `TypeMap`
field, and both shape-rebuild sites copy it forward: the generic transition in
`fn_map_set`'s rebuild path, and `map_extend_open_shape`, which is the one that
actually produces a grown shape. The second mattered more than expected — until
open-instance extension landed the same day, no code path could reach a grown
nominal shape at all, so the defect was unobservable rather than absent.
Fixture `test/lambda/proc/object_open_instance.ls` pins exactly the check this
entry asked for: extend `<P x: 5>` with `p.z = 9` through a `var`, then confirm
`p is P`, `p.dbl()`, `len(p)`, round-trip printing, and that a grown instance
does NOT equal an ungrown one (S5.4.2v3 compares the full key set). Verified on
both tiers and under forced GC.


## 14. Sibling vibe ledgers (TS, Issues8)

<a id="ts-4"></a>**TS-4 · A named map type on a *local* is a COW value root, not a borrow · RESOLVED 2026-09-14**
The historical report predates the current COW model. A local map binding is a
snapshot by default, not an unconstrained alias; this is the required semantic
behaviour under **D5.4.1–D5.4.2**. The narrowly proven read-modify-write place
case receives a runtime-guarded borrow only when it satisfies **D5.4.4**;
otherwise the snapshot remains required.

The old correctness repro no longer reproduces: release `splay2` completes
with `splay: PASS (nodes=8000)`. Its rotations now rebuild and store back
subtrees rather than relying on mutable cursor aliases. The retained release
`raytrace3d2` also passes (`pixels=7200`, 11.98 ms internal timing). A
release-only one-million-iteration A/B probe of
`var tri: Triangle = scene.triangles[...]` measured typed reads at 18.8 ms and
17.2 ms, versus 40.8 ms and 46.7 ms untyped, with equal results. Thus the
reported 120 s versus 80 ms regression is absent on the current tree.

<a id="ts-8"></a>**TS-8 · No arity overloading for user definitions · RESOLVED (not a defect — ruled S12.3.6)**
`impl/Lambda_Issue_Type_Support (retired).md`. `pn f(a)` plus `pn f(a, b)` in
one scope gives `error[E209]: duplicate definition of 'f' in the same scope`.
**Ruled 2026-08-25 as intended behaviour** (`Lambda_Formal_Semantics.md`
S12.3.6, spec v15.2.0): a name binds to exactly one function, following
ECMAScript per S1.11.

The entry framed this as an asymmetry against the builtin registry, which *is*
keyed on `(name, arity)`. That keying is a **dispatch optimization** — it lets
an intrinsic select a specialized row without a runtime arity branch — not a
language rule, so builtins are not overloadable in source either and the
asymmetry is only apparent.

Nor is expressiveness lost: Lambda already covers the intent with **optional
parameters**. Verified — `pn f(a, b?)` accepts `f(1)` → `[1]` and `f(1, 2)` →
`[1, 2]`, the `fn` form behaves the same, and `g(1, 2, 3)` past the declared
slots is rejected. `pn f(a)` and `pn f(a, b)` are one `pn f(a, b?)`.

*Adjacent nit, since fixed 2026-08-25:* the over-arity diagnostic counted only
required parameters — `fn g(a, b?)` with three arguments reported "expects **1**
argument, got 3". It now reports the range, which matters more once S12.3.6
makes optional parameters the sanctioned alternative to overloading:

| Signature | Call | Message |
|---|---|---|
| `fn g(a, b?)` | `g(1,2,3)` | expects **1 to 2** arguments, got 3 |
| `fn g(a, b, c?)` | `g(1)` | expects **2 to 3** arguments, got 1 |
| `fn add(a, b)` | `add(1)` | expects 2 arguments, got 1 *(unchanged)* |
| `fn h(a)` | `h(1,2)` | expects 1 argument, got 2 *(unchanged)* |
| `fn v(a, ...)` | `v()` | expects 1 or more arguments, got 0 *(unchanged)* |

`build_ast.cpp` `lambda_ast_validate_call_arguments`; covered by
`test/lambda/negative/semantic/wrong_arg_count_optional.ls` +
`NegativeScriptTest.OptionalParamArityReportsARange`.


<a id="i8-mapkey"></a>**Issues8 · Double-quoted map keys rejected · RESOLVED (not a defect — doc was wrong)**
Every double-quoted map key fails: `{"key": 1}` gives
`error[E100]: expected an expression` at the `:`, while `{'key': 1}` and
`{key: 1}` both work. Ruled 2026-08-25: **the parser is correct** — a map key is
a *symbol*, written bare when it is a name and single-quoted otherwise; a
double-quoted string is not a key form. The Issues8 entry framed this as a
hyphen problem, but hyphens were never the issue: `{'other-key': 2}` already
works. The real defect was the documentation — `doc/Lambda_Data.md` presented
`{"string_key": 1, symbol_key: 2}` as a valid "mixed key types" example, and
that line did not parse. It now reads
`{'symbol-quoted': 1, name_key: 2}` under the comment *"Keys are symbols: quote
one when it is not a bare name"*, which does parse. The two `"..."` key hits
elsewhere in `doc/` are inside ```json fences and are correct as JSON.


<a id="i8-dqdiag"></a>**Issues8 · Double-quoted map key gives a generic diagnostic · RESOLVED 2026-08-25**
`{"key": 1}` reported `expected an expression` at the `:`. It now says:

> `a map key is a symbol, not a string: write a bare name like {key: 1}, or
> single-quote it when it is not a name like {'data-node-id': 1}`

**Why it was generic.** The brace resolver decides by interior (S16.4.1v2), and
a string is not a key — so `{"k": 1}` was read as a **block**, parsed `"k"` as
an expression statement, and failed on the following `:`. No amount of work in
`parse_map` could have helped, because control never reached it.

**Fix.** `braced_expression_is_map` now also routes `{ STRING : … }` to the map
parser, which rejects the key with the message above. That changes no accepted
program — `{"k": …}` has no valid reading as either a map or a block — and one
message covers every brace position, since `control_body_brace_is_map`
delegates to the same probe. Verified unchanged: `{key: 1}`, `{'a-b': 2}`,
`{a: 1, b: 2}`, `{}`, and the block forms `{ let x = 1; x }`,
`{ "just a string" }` → `"just a string"`, `{ 1 + 2 }` → `3`. Covered by
`test/lambda/negative/syntax/map_key_double_quoted.ls` +
`NegativeScriptTest.DoubleQuotedMapKeyNamesTheRule`.


<a id="issues0-9"></a>**Issues0 #9 · ShapePool keys on a hash without comparing field names · RESOLVED 2026-08-27**
`vibe/impl/Lambda_Issues0 (fixed).md` #9 — deferred there, and the archive's
`(fixed)` name hides it. `shape_pool.cpp:22` builds the pool key with
`HASHMAP_DEFINE_FIELD3_KEY(shape_entry, ShapePoolEntry, signature.hash,
signature.length, signature.byte_size)`. Two different shapes that collide on
hash **and** match on field count and byte size are treated as identical, so one
map's shape is reused for another and fields are read from the wrong offsets —
silent data corruption. Low probability, high blast radius.

The fix keeps the signature as a fast routing key and wires the existing
`shape_pool_shapes_equal` comparison into the hashmap identity check. Lookup
uses a stack-only probe, so repeated lookups do not consume arena storage; the
element name is retained as existing cache metadata so element signatures are
confirmed as well. This implements the structural identity required by
**D3.4.2** and exact name identity in **D3.4.4**.

Regression: `NamespaceTest.ShapePoolCollisionDoesNotAliasDifferentFieldNames`
uses the supported `NULL`-name normalization collision and verifies that
different shapes remain distinct while identical shapes are still reused.


<a id="lint-e1"></a>**Lint E1 · Unchecked allocation dereference in `build_ast.cpp`, now invisible to cppcheck · RESOLVED 2026-08-27**
`impl/Lambda_Issues4_Lint (retired).md` E1. The root cause was seven literal
source-copy sites treating the custom `mem_alloc` contract as non-fallible:
the four manual copies listed by the retired lint entry plus three
`strview_to_cstr` callers. `mem_alloc` returns NULL under the
`memtrack_fault_should_fail()` injection hook and on a failed `malloc`, so
each unchecked copy was reachable rather than theoretical.

The sites now share `ast_copy_source_text`, which checks the allocation,
records `ERR_OUT_OF_MEMORY` (`E309`) against the literal span, and returns
`TYPE_ERROR`/a failed static-literal probe before the buffer is read. This
follows the checked allocation contract in **D5.2.1** and the allocation
failure handoff in **D5.2.2**. The consolidation removes the duplicated
copy-and-terminate code; no new data structure or design ruling was added.

Worth recording separately: the migration from `malloc` to `mem_alloc`
**silenced the static analyser without fixing the code**. cppcheck originally
flagged this as `nullPointerArithmeticOutOfMemory`; a 2026-08-25 re-run reports
nothing here, because it does not model the custom allocator. The report's own
suggested remedy — use an allocator that cannot return NULL — was only half
applied.

Regression: `AstBuildAllocationTest.SizedLiteralCopyFailureDoesNotCrash`
arms `memtrack_fault_inject(0)` and verifies direct AST construction reports
the allocation error without crashing. The focused error suite passes 120/120
and `make test-lambda-baseline` passes 3976/3976.


<a id="i8-consoleesc"></a>**Issues8 · Console formatter does not escape quotes or backslashes inside collections · RESOLVED 2026-08-27**
Printing a collection rendered member strings through raw `%s`/`%.*s` paths in
`lambda/core/print.cpp`. That omitted the Lambda escapes for quotes,
backslashes, and control characters, producing ambiguous output such as
`["init: {"flowchart": …}", "back\slash"]`.

The fix consolidates the Item and legacy TypedItem string/symbol paths on one
length-based `print_quoted_text` helper. It emits `\"`, `\\`, `\n`, `\r`,
`\t`, `\b`, and `\f` for collection members while preserving the existing
standalone-string display contract, so a serialized string is not escaped a
second time. No new data structure or design ruling was added; the supported
escape forms follow the Lambda string grammar; the common forms are documented
in `doc/Lambda_Data.md`.

Regression: `NamespaceTest.PrintCollectionEscapesStringContents` verifies quote
and backslash escaping directly through `print_item`. The 42 affected golden
outputs were regenerated from the corrected printer. Focused namespace tests,
the direct Lambda suite (784/784), and `make test-lambda-baseline` pass
3976/3976.


<a id="i8-markcomp"></a>**Issues8 · One-line Mark child comprehensions fail at the closing delimiter · RESOLVED (not a defect — wrong spelling)**
The entry reported `<diagnostics; for (v in vs) v>` failing with `E100` where
"the valid multiline constructor" parsed, concluding that whitespace changes the
grammar. **Both halves of that are wrong.** `;` was never an element separator,
and the multiline form it presents as valid fails identically — verified
2026-08-25.

**S16.9.3** settles the spelling: `;` has exactly one role language-wide,
statement separation; `,` takes over inside elements, and the attribute/content
boundary comma is a **biconditional** — present exactly when the element has
both. `diagnostics` here is the *tag*, not an attribute, so the element is
content-only and takes no separator:

```lambda
<diagnostics for (v in vs) v>                 // correct — parses, <diagnostics 1 2>
<diagnostics kind: "x", for (v in vs) v>      // correct — both present, comma required
<diagnostics; for (v in vs) v>                // E100 — `;` is not an element separator
<diagnostics, for (v in vs) v>                // E100 — no attributes, so no comma
<diagnostics kind: "x" for (v in vs) v>       // E100 — both present, comma missing
```

Whitespace is irrelevant; the spelling was wrong in both layouts. The author most
likely carried `;` over from statement separation — the confusion S16.9.3 exists
to retire. Residue filed separately as [i8-semidiag](#i8-semidiag).


<a id="i8-semidiag"></a>**Issues8 · `;` inside an element gives a generic diagnostic · RESOLVED 2026-08-25**
`<diagnostics; for (v in vs) v>` reported only `expected an expression`, while
the two comma mistakes already named their rule. It now says:

> `';' cannot open element content; a tag is followed directly by its content,
> and ';' only separates one content item from the next`

**Scoped by what is actually legal.** `;` *is* valid between content items —
`<div "a"; "b">` and `<div k: 1, "a"; "b">` both parse — so the check fires only
at the content-start position, where no preceding item exists. The
attribute-bearing form `<div k: 1; "a">` was already covered by the
boundary-comma check and is untouched. `lambda_parser.c` `parse_element`;
covered by `test/lambda/negative/syntax/element_semicolon_opens_content.ls` +
`NegativeScriptTest.ElementSemicolonCannotOpenContent`.


<a id="i8-dynspread"></a>**Issues8 · Spreading a dynamically-constructed map yields a null-key nested map · RESOLVED 2026-09-05**
Any spread-bearing map now retains its keyed AST items for runtime construction;
the builder enumerates both shaped maps and VMaps in source order. VMap symbols
are re-entered through the name lookup seam, matching their String-key backing
store, rather than inserting null values. This follows **S16.8.9**'s runtime
shape rule and later-entry-wins ordering. Regression:
`test/lambda/map_spread_len.ls` spreads `map(["shape", "box"])` and produces
`["box", "a", 2]`.


<a id="i8-attrspread"></a>**Issues8 / Issues5 §23 · Element attribute spread lands the map as a child · RESOLVED 2026-09-05**
Elements use the same runtime keyed-literal path for attribute spreads, so a
dynamic map's fields are installed as attributes and its ordinary content stays
on the content face. This is the same **S16.8.9** source-order construction as
map spread. Regression: `test/lambda/map_spread_len.ls` produces
`["box", "a", ["new"]]` for the dynamic attribute-spread element.

---


## 15. Historical resolved and obsolete records
Kept for provenance: each of these appeared in an `LR*` "Known Issues" section
and was verified fixed or removed on the date recorded below. Do not re-open
without re-verifying against current source.

### A.1 Compilation pipeline (LR01)

<a id="lr01-r1"></a>**LR01-R1 · Parallel-compile CPU cap is advisory only · RESOLVED (removed)**
The parallel import-level compile path is gone: no `pthread_create`, `ncpus`, or
`cpu_cap` remains in `lambda/runtime/runner.cpp`, and `PROFILE_MAX_IMPORT_LEVELS`
went with it. The over-subscription hazard and the hardcoded 8 MB worker stack no
longer exist. (Per-script profiling caps survive — see
[LR01-5](#lr01-5).)

<a id="lr01-r2"></a>**LR01-R2 · Precompile reversal coupling · RESOLVED (removed)**
`precompile_imports` no longer exists anywhere in `lambda/`. The fragile contract
between its slice reversal / index renumbering and `run_script_mir`'s
reverse-order import init is gone with it.

<a id="lr01-r3"></a>**LR01-R3 · `sys://` paths in maps/elements are never resolved · RESOLVED 2026-08-26**
`resolve_sys_paths_recursive` (`lambda/runtime/runner.cpp`) now walks map and
object fields through `map_shape_field_to_item`, and walks both element
attributes and children. This preserves the packed-shape ABI described by
`D3.4.1`; the old raw map-data walk was the source of the csv-related crash
that had suppressed this traversal. Resolved paths and their nested results
are recursively visited under the `S2.4.1v2` path contract. A nested map/element
probe now returns resolved values, and `make test-lambda-baseline` passes
3914/3914.

<a id="lr01-r4"></a>**LR01-R4 · Unescaped LaTeX bridge filename · RESOLVED 2026-08-26**
The LaTeX-to-HTML bridge now uses `lambda_string_literal_escape` and sizes its
script buffer from the escaped input instead of interpolating into a fixed
4096-byte array. This keeps source paths data rather than Lambda source, as
required by `S1.8`, and matches the PDF bridge's ownership and sizing pattern.
The normal smoke reaches the existing LaTeX package import-resolution failure;
the bridge construction itself is now source-safe and dynamically sized.

<a id="lr01-r5"></a>**LR01-R5 · `target_equal` compares hash-only · RESOLVED 2026-08-26**
`target_equal` retains the hash as a fast rejection, then compares target type,
scheme, and canonical URL/path content. Hashes are therefore not identity;
this follows `S2.4.2v4`. `Target_HashCollisionIsNotEqual` forces equal hashes
for two different URLs and passes in the namespace suite (38/38).

### A.2 Parsing & AST construction (LR02)

<a id="lr02-r1"></a>**LR02-R1 · Unknown binary operator defaults to `OPERATOR_ADD` · RESOLVED**
`lambda_binary_operator_from_spelling` (`build_ast.cpp:3683`) now `return
false` on an unrecognized spelling (`:3717`), and the caller records a real
diagnostic — `record_semantic_error_span(tp, span, ERR_INVALID_OPERATION,
"unknown binary operator '%.*s'")` — and sets `node->type = &TYPE_ERROR`
(`:7382`–`7388`). Grammar/builder drift now fails loudly instead of silently
compiling as `+`.

<a id="lr02-r2"></a>**LR02-R2 · Numeric promotion relies on enum order · RESOLVED**
`std::max(left_type, right_type)` is gone from `build_ast.cpp` entirely.
Promotion now runs through the shared classifier in
`lambda/runtime/lambda-number.hpp` — `lambda_numeric_classify(family, kind_l,
kind_r)` over an explicit `LambdaNumericKind` enum
(`INT`, `INTEGER`, `FLOAT`, `DECIMAL`, `I8`…`U64`, `F16`, `F32`) — so reordering
`TypeId` no longer changes arithmetic results, and `float ∥ integer` and sized
lanes are representable.

<a id="lr02-r3"></a>**LR02-R3 · Decimal / `integer` result inference is incomplete · RESOLVED**
Superseded by the same classifier: `lambda_numeric_kind_from_type(Type*)` reads
the full `Type*` rather than reducing to `TypeId`, and `LAMBDA_NUM_INTEGER` and
`LAMBDA_NUM_DECIMAL` are distinct kinds
(`lambda-number.hpp:12`, `:14`). Arbitrary-precision integer results are no
longer conflated with ordinary decimal results.

<a id="lr02-r4"></a>**LR02-R4 · `raise` is not scope-checked · RESOLVED**
The `// TODO: Also allow in pure functions with error return type` is gone.
`build_raise_node_from_parts` (`build_ast.cpp:8011`) is scope-agnostic by
design; correctness is now enforced by the error-type machinery —
`TypeFunc::can_raise` (`:4633`), divergence classification (`:4099`–`4100`),
`validate_function_return_contract` (`:5166`, called `:8468`) and
`validate_explicit_return_boundaries`. This is the TE-16 `T^E` / `expr ^ { … }`
work landing; see [Type support enforcement design].

<a id="lr02-r5"></a>**LR02-R5 · `list` expressions forced to `&TYPE_ANY` · RESOLVED**
`direct_list_node` (`build_ast.cpp:7038`) now propagates a single item's own
type and only falls back to `set_type_any(tp, ANY_LIST)` for the general case
(`:7046`–`7047`). The adjacent `// Fix scope restoration` marker is gone;
declaration-bearing blocks take a separate, explicitly scoped path (`:7205`ff).

<a id="lr02-r6"></a>**LR02-R6 · Line-start fluent `.method(` rejected when the member name is a type keyword · RESOLVED 2026-08-24**
*Was LR02-11, found during the doc sweep; fixed the same day.*

**Symptom.** A fluent chain broken across lines was rejected whenever the member
name was a type keyword — `.map(`, `.int(`, `.string(`, `.float(`, `.array(`,
`.element(`, `.symbol(` — while `.len(`, `.sum(`, `.sort(`, `.filter(` and the
rest were accepted. The same expression on one line always worked.

**Root cause.** Two predicates that must agree had drifted apart. The member-name
parser `parse_path_segment` (`lambda/runtime/parser/lambda_parser.c`) accepts
`token_is_key(...)`, which includes `LAMBDA_TOK_BASE_TYPE`; the S16.2.4 line-start
carve-out in `parse_postfix` tested `parser->next.kind == LAMBDA_TOK_IDENTIFIER`
alone. A type keyword lexes as `LAMBDA_TOK_BASE_TYPE`, so the guard rejected
exactly the chains the member parser would have accepted.

**Fix.** The carve-out now calls `token_is_key(parser->next.kind)` — the same
shared set — so the guard admits precisely what the member parser admits.
`INTEGER`, `SLASH`, `PARENT` and `STAR_STAR` stay out because each keeps a
non-member reading at line start; `.5` therefore remains dual-role. A comment at
the fix point records the invariant so the two cannot silently desync again.

**Front-end divergence closed.** The Tree-sitter reference grammar already
accepted all these forms, so this was a C-parser-only defect and the two front
ends disagreed, against §4.4. They now agree.

**Verified.** Three ratcheting cases added to *both* harnesses
(`test/c_s16_conformance.sh`, `test/ts_s16_conformance.sh`): C 123→**126/126**,
Tree-sitter 118→**121/121**. Reverting the one-line fix fails exactly those three
and nothing else, so the ratchet bites. `make test-lambda-baseline`:
**3867/3867**.


<a id="lr02-r7"></a>**LR02-R7 · `pn ... =>` accepted by the C parser only; arrow-body errors rewritten into the element-ambiguity message · RESOLVED 2026-08-24**
Two defects closed by the S16.6.6/S16.6.7 ratification. (1) `parse_function_declaration` accepted `pn p() => expr` and `pn p() => { ... }` while the Tree-sitter reference grammar rejected both — a §4.4 front-end divergence with the C parser as the outlier; now rejected with `a procedure body is a statement block — write 'pn name() { ... }'`. Corpus cost: 1 doc site (`doc/Lambda_Procedural.md`), 0 tests. (2) The `runner.cpp` relation walk-back matched the `>` of `=>`, rewriting every arrow-body diagnostic into `'<' and '>' are ambiguous with element syntax` — `(x) => return x` produced that message instead of the parser's own; the walk-back now skips `=>` and `|>`. Harness: C 138/138, TS 128/128.

<a id="lr02-r8"></a>**LR02-R8 · Reference grammar lexed `return`/`break`/`continue` as identifiers in expression position · RESOLVED 2026-08-24**
*Was LR02-12, opened the same day while implementing S16.6.6 and closed the same day.*

**Symptom.** `if (c) return -1` parsed in the Tree-sitter reference grammar as a
**subtraction from a variable named `return`** — a silent misparse, strictly
worse than acceptance, and invisible to the compare lane because production
rejected it.

**Root cause.** Tree-sitter's lexer is context-aware and `word: $ => $.identifier`
enables keyword extraction: a keyword token is emitted only where it is
syntactically valid, otherwise the word falls back to `identifier`. In an
expression position `return_stam` is not valid but `identifier` is, so the
fallback fired. No grammar-only fix exists for this in tree-sitter 0.24 —
per-position reserved words arrived in 0.25's `reserved` sets, and the repo
pins 0.24.7.

**Fix.** A zero-width external `_expr_body_start`, withheld by the scanner when
the word at the cursor is `return`/`break`/`continue`, required at the four
S16.6.6 body positions (paren-form `if`/`for` body, `else` body, `case T:` arm,
`=>` arrow body — eight grammar sites). Withholding the token kills the
expression-body alternative, which is exactly the rejection required. The guard
is **scoped to those positions rather than to every identifier**, keeping the
§7.17 scanner blast radius small, and is **stateless** — a pure function of the
lookahead — so it carries none of that note's stale-carry hazard. The helper is
`inline:`d: as a real nonterminal it forced a reduce conflict against a trailing
binary operator (`=> x > y`).

**Verified.** C 140/140 and Tree-sitter 135/135 on identical case sets (the five
divergence cases moved back into the TS suite, plus controls for a
keyword-prefixed identifier `returnValue` and an arrow body with a binary tail).
Full 700-file `.ls` corpus cross-check: **zero movement** — the same 76
pre-existing failures before and after, measured by regenerating both ways.
`make test-lambda-baseline` 3868/3868.

*Superseded 2026-09-24.* The grammar moved to tree-sitter 0.25's `reserved`
sets (see LR02-14), which reserve `return`, `break` and `continue` everywhere
an identifier is expected. They have no action in an expression, so the four
body positions reject them without a guard, and `_expr_body_start` retired.
The guard had also swallowed any comment in front of an unbraced body into its
padding, so those comments now appear in the tree.

<a id="lr02-r9"></a>**LR02-R9 · `for (k, v at c)` bound both names to the key · RESOLVED 2026-08-24**
*Was LR02-8, found during the verification pass; closed once S8.1.3 settled what the form means.*

**Symptom.** `for (k, v at {a: 1, b: 2}) k ++ v` yielded `['aa', 'bb']` — the value
name aliased the key. A **silent wrong answer**: the shape was right, only the
binding wrong. The `where` variant was worse still — `where v > 2` compared the
key against a number, so the filter silently returned `[]`.

**Root cause.** `AstLoopNode.name` holds the LAST binding and `index_name` the
first, so in the paired form `name` is the value slot and `index_name` the key
slot. `at` set `key_only`, which redirects `name` to the key — correct for the
single-name `for (k at c)`, but in the paired form it overwrote the value slot
while `index_name` was independently getting the key.

**Fix.** Gate `key_only` on the absence of `index_name` (`build_ast.cpp`).
`key_filter` is deliberately untouched: that is what restricts the **member set**
to name keys, so the axis still means something — paired `at` on an element
yields attribute pairs only, and on an array yields nothing (an `IntKey` is not
a name, S8.2.2v2). Both execution tiers read the same flag, so one fix covers
MIR Direct and the interpreter.

**Ruling first, then fix.** The form was unspecified — S8.1.1 paired `at` with a
single name, S8.2.1v2 specified the paired form only for `in`, and SO12 recorded
the question as open. **S8.1.3** now rules axis and arity independent: the axis
picks which members are walked, the arity picks the projection. SO12 is closed.

**Verified.** The three worked examples in `doc/Lambda_Expr_Stam.md` had never
been run and all three were wrong; they now match. Regression test
`test/lambda/for_at_pairs.ls` + `.txt` pins all six shapes (paired/single `at`,
`where`, element attrs-vs-children, empty array). Baseline 3868/3868.

<a id="lr02-r10"></a>**LR02-R10 · Spread does not expand into a call's argument list · CLOSED 2026-08-25 (won't fix; `call()` supersedes)**
*Was LR02-10.* Ruled **container-only** as S12.3.5 rather than implemented.

**Why not.** Expansion needs call-site syntax and semantics of its own, costs
the static arity check S12.3.1 relies on (a spread's length is unknown until run
time), and silently diverts calls to the dynamic ABI — a same-source-shape perf
cliff. Demand was thin: 7 variadic functions and 24 `varg()` sites in the whole
test corpus, **0** in `lambda/` packages. And `varg()` returns an *array*, so
forwarding already worked for any callee taking a collection; the only shape
with no workaround was forwarding to a callee that is itself variadic.

**What replaced it.** `call(f, args)` (S12.3.4) — one registry row over the
existing `fn_call_into` dynamic ABI, versus three sites that would have had to
agree forever. Honestly dynamic, so no static guarantee is silently lost, and
strictly more general: it forwards to fixed-arity and variadic callees alike.
`fn outer(...) => call(inner, varg())` is the motivating case and works on both
tiers. S12.1.4 admits `call` as Lambda's first effect-polymorphic function,
the first partial answer to SO28.

**Follow-through.** Docs corrected in `Lambda_Expr_Stam.md` (the "not yet
implemented" spread note became the container-only ruling), `Lambda_Func.md`,
and `Lambda_Sys_Func.md` (new Dynamic Application section).
`test/std/core/functions/variadic_args.ls` — which never parsed, using a third
spelling `values...` — is repaired and now covers the forwarding case.
Regression test `test/lambda/call_dynamic_apply.ls` + `.txt`. Residue was tracked
as LR02-13 and is now resolved in [LR02-R13](#lr02-r13).

<a id="lr02-r13"></a>**LR02-R13 · `call()`'s runtime colour check selected the wrong registry row · RESOLVED 2026-08-26**
The `call` registry contains both `SYSFUNC_CALL` and `SYSPROC_CALL` with the
same name and arity. Lookup could return the procedure row even in a function
scope, while the effect-row resolver only corrected the function row; a
dynamically selected `pn` could then run from `fn`. The resolver now normalizes
either row to the enclosing `fn`/`pn` colour. This implements `S12.1.4` and
`S12.3.4` without changing closure construction. The tracked dynamic-procedure
regression passes, as does the full baseline.

<a id="lr02-r18"></a>**LR02-R18 · Bare `pn` method reference · RESOLVED 2026-09-05**
`AstFieldNode::is_proc_method_reference` marks a resolved dotted `pn` member;
the call builder clears that mark only when it consumes the member as the direct
callee. The shared final AST pass rejects every remaining mark with E224 before
either T0 or MIR lowering. This implements **S12.3.3v2** and **D3.1.4** without
changing the runtime member lane that valid `pn` calls need. Regression:
`NegativeScriptTest.SemanticError_ProcMethodCannotBeTakenAsValue`; the retained
positive member-value fixture passes on both JIT and T0.

### A.3 Value & type model (LR03)

<a id="lr03-r4"></a><a id="lr10-5"></a>**LR03-R4 · `INT64_ERROR == INT64_MAX` collision · RESOLVED 2026-09-09**
`INT64_ERROR` is removed. `item_try_to_int64` and decimal `*_try_to_int64`
report success separately, so `9223372036854775807i64` remains a finite `i64`
while failed conversion returns `ItemError`. `fn_int64` now has a boxed `Item`
ABI, and MIR preserves that result until the existing error boundary; `it2l`
remains a legacy `IntLane` accessor and never represents a conversion failure.
This follows **S7.10.3**, **D2.3.5**, and the private-lane rule in **D2.2.2**.
Regression coverage: `test/lambda/int64.ls`, `ItemRepresentation.Int64AlwaysUsesPointerBackedPayload`,
`LambdaDecimal.QuietInt64ExtractionRejectsOverflowAndInvalidComparison`, and
`scalar_home_donation.mir-check`; `make test-lambda-baseline` passes 5087/5087.

<a id="lr03-r1"></a>**LR03-R1 · Two parallel type vocabularies · RESOLVED**
The `TypeSchema`/`SchemaTypeId` vocabulary in `schema_ast.hpp` was dead code and
has been removed, leaving `Type*` as the runtime's single type vocabulary. See
[LR13-R1](#lr13-r1).

<a id="lr03-r2"></a>**LR03-R2 · `vmap_from_array` dead branch · RESOLVED**
The duplicated `type_id != LMD_TYPE_ARRAY && type_id != LMD_TYPE_ARRAY` guard is
gone. `lambda/runtime/vmap.cpp:330` is now a single
`if (type_id != LMD_TYPE_ARRAY)`, with a comment (`:327`–`329`) explaining that
lists are `LMD_TYPE_ARRAY` at runtime and that `LMD_TYPE_ARRAY_NUM` is
*intentionally* rejected because its packed layout is unsuitable — so the second
clause was not a missing `ARRAY_NUM` case after all.

<a id="oi1-r1"></a><a id="lr03-r1-oi1"></a>**OI-1-R1 / LR03-R1 · value equality, strict structural equality, and VMap keys · RESOLVED 2026-09-08**
**S5.2.1v2** now makes Lambda numeric equality exact mathematical-value equality
across numeric ranks and makes decimal scale non-semantic. **S8.2.1v4** narrows
the public VMap key domain to `NameKey` and `IntKey`: string/symbol spellings
share a name key, while a finite exactly integral float or decimal canonicalizes
with integer ranks (`1`, `1.0`, `1n`, `1.0m`, and `1.00m` are one key).
Fractional or poison numeric keys fail checked construction/writes and have a
total `null` read; host raw backing stores retain their interop key relation.

`fn_eq_strict` now serves `item_deep_equal` for Radiant no-op elision. It keeps
numeric ranks and sequence families distinct and returns unequal at its depth
cap without publishing a runtime error. Public VMap insertion validates and
canonicalizes keys before mutation; the MIR Direct COW path preserves the prior
binding if a rejected write is handled. Regressions cover all admitted numeric
ranks and decimal scales, name-key normalization, invalid-key recovery, and
strict no-promotion equality. Verified by `make test-lambda-baseline`:
5,083/5,083 combined tests and 2,979/2,979 Lambda runtime tests; and by
`make test262-baseline`: 40,261/40,261 baseline tests with zero regressions.

### A.4 Strings, symbols & vectors (LR05)

<a id="lr05-r1"></a>**LR05-R1 · `ArrayNum ==` is representation-sensitive · RESOLVED**
`array_num_eq` (`lambda/runtime/lambda-eval.cpp:1852`, called `:2220`) checks
N-D shape as structure, value-compares element-wise across differing element
types (avoiding double-promotion precision loss on high int64/uint64 bits),
compares float arrays element-wise (NaN-correct), and memcmps same-type compact
arrays with the per-type element width from `ELEM_TYPE_SIZE`. The historical
`sum(abs(a-b)) == 0` workaround is no longer needed.
⚠ Related caution from [Typed Array 4 implementation]: `ArrayNum ==` remains
*representation-sensitive at the benchmark level* — keep goldens in step.

<a id="lr05-r2"></a>**LR05-R2 · Two string orderings coexist · RESOLVED (stale at the operator level)**
Every language comparison is raw byte order and mutually consistent: `==`
(`fn_eq`), ordered `<`/`>` (`fn_lt_scalar`/`fn_gt_scalar` — `memcmp` plus length
tiebreak), and the sort-facing total order (`total_byte_cmp`). The utf8proc
casefold comparators are used only by the markup parser for case-insensitive
tag/attribute matching; the dead Item-level wrappers were removed in
[LR05-R3](#lr05-r3).

<a id="lr05-r3"></a>**LR05-R3 · Dead `*_comp_unicode` Item wrappers · RESOLVED 2026-09-05**
The five unused Item-level Unicode comparison wrappers and their declarations
are deleted. String-level casefold helpers remain markup-only, so Lambda's core
equality and order continue to follow **S6.2.2v3** bytewise UTF-8 semantics.

<a id="lr05-r4"></a>**LR05-R4 · `index_to_item` truncates int64 → int · RESOLVED 2026-08-26**
`index_to_item` now passes its `int64_t` index directly to the 64-bit `i2it`
lane, so the `~#` value emitted by mapping pipes is not narrowed through a C
`int`. This preserves the index carrier required by `S10.1.2`; the baseline
passes 3914/3914.

<a id="lr05-r5"></a>**LR05-R5 · `fn_label` flood-fill workspace bypassed the runtime allocator · RESOLVED 2026-08-28**
The flood-fill workspace now uses the existing checked `mem_alloc`/`mem_free`
path with `MEM_CAT_TEMP` instead of raw `malloc`/`free`. This keeps temporary
allocation failure and ownership tracking aligned with **D5.2.1** and
**D5.2.2**. Regression: `RuntimeShapeTransition.LabelStackAllocationFailureReturnsError`;
the representation suite passes 29/29 and the Lambda baseline passes
3977/3977.

### A.5 C transpiler — legacy C2MIR (LR06)

<a id="lr06-r1"></a><a id="lr06-r1r9"></a>**LR06-R1 … LR06-R9 · All nine issues · RESOLVED (backend deleted)**
`lambda/transpile.cpp`, `transpile-call.cpp`, `lambda-embed.h`, and the
`jit_compile_to_mir` entry in `mir.c` have been removed from the tree. No core
or Jube build defines `LAMBDA_C2MIR`; `lambda/main.cpp` does not parse a
`--c2mir` flag; no test target builds it. The only surviving `c2mir` references
are in the vendored MIR archive build rules (`Makefile:219`–`222`, `:380`,
`:396`, `:402`), which Lambda does not invoke. Per CLAUDE.md rule 14 the path is
frozen; per this verification it is absent. Retired with it:

1. `#ifdef LAMBDA_C2MIR`-gated stale-by-default backend.
2. GROUP BY not implemented in `transpile_for`.
3. Typed-array support diverges from MIR Direct in C2MIR's favour — *note:* the
   underlying MIR Direct gap survives independently as
   [LR07-3](<Lambda_Issue_Ledger.md#lr07-3>), but there is no longer
   a more-complete backend to port from.
4. `_store_i64`/`_store_f64` SSA-reorder workaround with `MAX_LOOP_ASSIGN` cap —
   its runtime-side helper residue was subsequently removed as
   [LR03-3](#lr03-3).
5. `is_idiv_expr` boxed-result / INT-static-type mismatch.
6. `MAX_INFER_PROCS 32` / `MAX_INFER_CALL_SITES 64` silent inference truncation.
7. TCO iteration ceiling — *note:* survives on the MIR Direct side as
   [LR07-13](<Lambda_Issue_Ledger.md#lr07-13>).
8. Documentation-vs-code divergence on `fn_band`/`fn_bor` calling convention.
9. Two compile stages, two failure surfaces (`temp/_transpiled*.c` as the
   diagnostic of record).

### A.6 MIR Direct transpiler & JIT (LR07)

<a id="lr07-r1"></a>**LR07-R1 · Indirect calls cap at 3 arguments · RESOLVED**
The `mir: calls with >3 args not yet fully supported` log and its wrong-value
return are gone. `transpile_call`'s dynamic path
(`transpile-mir.cpp:18132`ff) now dispatches
`fn_call0_into` / `fn_call1_into` / `fn_call2_into` / `fn_call3_into` for
0–3 args and **`fn_call_into` for any higher arity** (`:18152`), with each
argument boxed and rooted through `create_gc_root_slot` before the call.

<a id="lr07-r2"></a>**LR07-R2 · Parallel inference metadata tables · RESOLVED**
The `param_types[16]`, `param_mir[16]`, fixed alias-name table, and copied
32-entry parameter-name table are retired (no occurrences remain). Per-parameter
inference lives on the AST / function-analysis records. Core source arity is
capped only by the intentional `LAMBDA_MAX_FUNCTION_ARGS` language limit;
LambdaJS source formals stay dynamically represented. Remaining fixed
source-name staging buffers are tracked in
`vibe/Lambda_Design_Function_Arg.md`.

<a id="lr07-r12"></a>**LR07-R12 · Magic JIT layout offsets · RESOLVED 2026-09-05**
The JIT's `EvalContext.heap` and `Heap.gc` hops now derive from `offsetof` once,
with layout assertions; the remaining equivalent `64`-byte runtime-state load
uses the same named offset. Generated MIR no longer inherits these struct
positions as literals.

### A.7 Memory management & GC (LR08)

<a id="lr08-r8"></a>**LR08-R8 · Dead free/frame stubs · RESOLVED 2026-09-05**
The unreferenced `free_item`, `free_container`, `frame_start`, and `frame_end`
no-ops and the lone public declaration are removed. Current ownership is the
precise GC and root-frame model required by **D1.5**; no compatibility caller
remained in the tree.

### A.8 Error handling (LR10)

<a id="lr10-r1"></a>**LR10-R1 · Error code / table drift · RESOLVED**
`ERR_RETURN_OUTSIDE_FUNCTION` (227) and `ERR_UNHANDLED_ERROR` (228) now have
rows in `error_code_table[]`
(`lambda/runtime/lambda-error.cpp:128`–`129`), matching the enum
(`lambda-error.h:98`–`99`). `err_code_name`/`err_code_message` resolve them
instead of returning `"UNKNOWN_ERROR"`. There is still no compile-time check
that enum and table agree, so the two-places rule stands as a maintenance note.

<a id="lr10-r2"></a>**LR10-R2 · `err_free_stack_trace` leaks strdup'd native frame names · RESOLVED**
`err_free_stack_trace` (`lambda-error.cpp:1178`–`1188`) now frees the duplicated
name for native frames before freeing the node:

```c
// native frame names are duplicated during capture; Lambda frame names are debug-table owned.
if (trace->is_native && trace->function_name) mem_free((void*)trace->function_name);
```

Lambda-JIT frames still point at table-owned names, so the ownership split is
now explicit and correct.

<a id="lr10-r3"></a>**LR10-R3 · Release stack-trace frame counter · RESOLVED 2026-09-05**
`total_frames_found` and both increments are now ordinary code rather than
depending on release logging macro elision. The diagnostic path is build-mode
independent, preserving the error information expected by **S7.4.4**.

<a id="lr10-r4"></a>**LR10-R4 · Mismatched stack-trace depths · RESOLVED 2026-09-05**
All ordinary Lambda error paths use
`LAMBDA_ERROR_STACK_TRACE_DEFAULT_MAX_FRAMES` (64), the same default used by
raw and materialized capture. `set_runtime_error_no_trace` remains the explicit
low-stack escape hatch. Regression:
`StackTraceTest.RawStackTraceUsesSharedDefaultDepth`.

### A.9 Mark data API (LR11)

<a id="lr11-r1"></a>**LR11-R1 · Stale `.bak` in tree · RESOLVED (for Lambda sources)**
`lambda/mark_editor.cpp.bak` is gone, as are the sibling Lambda-side `.bak`
files. The only remaining `.bak` files are inside the **vendored**
`lambda/tree-sitter-typescript/` import
(`define-grammar.js.bak`, `src/grammar.json.bak`, `src/parser.c.bak`), which
CLAUDE.md rule 16 puts off limits for in-place edits — they are upstream
artefacts, not Lambda drift.

<a id="lr11-r6"></a>**LR11-R6 · Conservative safety analysis (adjacent) · RESOLVED 2026-09-10 (record was never live)**
The entry claimed `function_needs_stack_check` was hard-`true` and
`function_is_tail_recursive` hard-`false`, so TCO existed but was switched off
at the gate. **Both functions were dead code when the claim was written.** At
the ledger's own verification commit `c568f0f93`, `git grep function_needs_stack_check`
matched only two design docs plus the definition itself — no
call site anywhere in the tree — while the live eligibility test `should_use_tco`
was already wired into both lowering paths (`transpile-mir.cpp:24580`,
`interp_plan.cpp:1676`). The doc sweep read a vestigial function and inferred a
gate that no code consulted.

Commit `8d44a6ca3` (2026-09-01) deleted the whole vestige — `SafetyAnalyzer`,
`analyze_function_safety`, `function_needs_stack_check`,
`function_is_tail_recursive` — leaving `safety_analyzer.cpp` as pure tail-call
analysis. TCO is live on both tiers today: `transpile-mir.cpp:27906` wraps an
eligible body in the TCO loop, and `interp_plan.cpp:1693` marks tail calls for
T0. C-stack overflow is caught by the guard-page/signal handler in
`lambda-stack.cpp`, not by a per-function emitted check, so "every user function
pays for a stack check" was never true either.

**Live residue, re-filed rather than closed:** `is_tco_function_safe` is still
defined and declared but has **no caller** — the "all recursion is tail
recursion, so this frame cannot grow" conclusion is computed and discarded. That
is the surviving half, tracked as [LR07-13](Lambda_Issue_Ledger.md#lr07-13)
alongside the `LAMBDA_TCO_MAX_ITERATIONS` ceiling it would justify removing.

### A.10 Schema validator (LR13)

<a id="lr13-r1"></a><a id="a8-schema-validator-lr_13"></a>**LR13-R1 · The dead unified-schema model · RESOLVED**
`schema_builder.cpp` (which could not compile — it referenced an undefined
`VariableMemPool` and was excluded from every build target) and `schema_ast.hpp`
were deleted, along with their three stale `exclude_source_files` entries and
`schema_builder.cpp.bak`. The two surviving structs (`TypeDefinition`,
`TypeRegistryEntry`) moved to `validator/validator.hpp`. This retires the "two
parallel type vocabularies" hazard ([LR03-R1](#a3-value--type-model-lr_03)); the
`TODO` it carried (map fields → runtime shape) went with it.

### A.11 Runtime builtins (LR09)

<a id="lr09-r1"></a>**LR09-R1 · String-comparison inconsistency · RESOLVED (stale)**
`fn_eq`, `fn_lt_scalar`/`fn_gt_scalar`, and the sort total order all compare
strings by raw bytes and are mutually consistent. The utf8proc casefold
comparators are markup-parser-only and their Item-level wrappers have no callers
([LR05-R3](#lr05-r3)). Any future
collation support must be an explicit opt-in governing equality and ordering
together, not an operator change.

<a id="lr09-r2"></a>**LR09-R2 · `split` does not split on a pattern delimiter · RESOLVED**
Not a missing implementation: `pattern_split` (`re2_wrapper.cpp:1124`) computed
the right segments all along, and `list_push` then merged them back together.
`list_push` concatenates a pushed string onto the previous element unless
the eval context suspends it (`collection_io.cpp:90` — the condition does not
consult `is_content`, so it applies to every string push; the suspension flag
has since been retired, see below). `fn_split`'s
**string** path suspends merging around its own loop (`lambda-eval.cpp:5553`),
but the **pattern** path returns before reaching it (`:5530`, and `fn_split3` at
`:5677`), so every pattern split collapsed into one element. The keep-delimiters
form was the proof: segments *and* delimiters were all produced correctly, then
concatenated back into the input verbatim.

`pattern_split` now owns the suspension via an RAII guard, covering both callers
and restoring the flag on all of its early-return paths.

Fixing that exposed a second, independent defect in the same loop: one `pos`
cursor served as both the start of the pending segment and the resume point for
the next search, so a zero-length match's `pos++` stepped the *segment start*
over a character that then appeared in no segment at all —
`split("ab", \(d*))` returned `["", "", ""]`, losing `a` and `b`. The cursor is
now split into `seg_start` and `search`, and a zero-width advance steps a whole
codepoint so slices stay on character boundaries.

With the segments correct, the zero-width edge was still under-determined —
Python emits leading/trailing empties there, ECMAScript does not. Ratified as
**S17.1.1 / S1.11 (spec v15.1.0, decision record C18): `split` follows
ECMAScript.** The argument was internal rather than comparative: Lambda's own
empty-*string* delimiter already behaved like JS (`split("ab", "")` =
`["a", "b"]`), so following Python would have made the pattern path contradict
its sibling in the same function — the very inconsistency this fix set out to
remove. `pattern_split` now implements ECMAScript's `e == p` rule (a match
ending on the segment start contributes no segment, only advancing the search),
its loop bound is `search < len` rather than `<= len`, and both paths return
`[]` for an empty subject whose delimiter matches empty and `[""]` otherwise.

All 14 edge cases — leading, trailing, no-match, empty subject, empty
delimiter, zero-width, and UTF-8 zero-width — now match Node byte-for-byte, and
the six examples in `doc/Lambda_Sys_Func.md:463`–`468` hold. Covered by
`test/lambda/split_pattern.ls` across both tiers; `doc/Lambda_Sys_Func.md` gains
an edge-case table and the `doc/Lambda_Cheatsheet.md` defect note is removed.
Note the original ledger table's expected value for `split("a1b22c3", \(d+))`
was internally inconsistent — it omitted the trailing empty segment that the
spec and the sibling `\(d)` row require.

Follow-up: `pattern_split` and `fn_split`/`fn_split3` were later converted from
`list_push` + a merging suspension to plain `array_push` (D3.3.1), removing the
RAII guard, both flag set-sites and all six restore points — net −18 lines, and
`split` no longer touches the global flag at all. Output is byte-identical.

<a id="lr09-r3"></a>**LR09-R3 · `varg()` applies content normalization to the argument list · RESOLVED**
A variadic call collected its rest arguments with `list_push`, which applies
S16.7's content rules: `null` is dropped outright (`collection_runtime.cpp:286`)
and a string is concatenated onto the previous element unless the eval context
suspends merging. An argument list is neither the script top level nor a
container, so neither rule had a ruling behind it — and both destroy arity:
`n("a","b")` arrived as `["ab"]`, `n(1,null,2)` as `[1,2]`, and
`n("x",null,"y")` as `["xy"]`, three arguments collapsed into one. Numeric
arguments are unaffected, which is why it survived: every variadic example in
the docs and tests summed numbers, and `len(varg())` was the only quick tell.

Both builders now append with `array_push`, which writes the item verbatim:
`emit_variadic_args` (`transpile-mir.cpp`) for the MIR tier, and the
dynamic-call adapter (`lambda-eval.cpp:1231`) for T0 and `call()`. `array_push`
keeps the same content-list flattening as `list_push`, so the change removes
exactly the normalization this list never wanted and nothing else — an argument
that *is* a content list still arrives as one value
(`n(for (x in [1,2]) x)` → `[[1, 2]]`).

Verified on both tiers, including `varg(i)` indexing, a fixed-plus-rest
signature, an all-`null` argument list, and `call()` (S12.3.4), which shares the
adapter. `test/std/core/functions/variadic_args.ls` loses the note that kept it
to numeric arguments and now covers the string/`null` cases directly.

**Generalized to D3.3.1** (Formal Design v1.27.0): the append API *is* the
choice of content normalization — `list_push` for element and script top-level
content, `array_push` for every other collection — and a builder must never
re-express the choice as ambient state — the process-wide suppression flag that
used to exist for exactly that purpose has been retired.

A sweep of all 152 `list_push` call sites followed. The ~120 in
`lambda/input/markup/**` are correct: they build genuine element content. Of the
rest, **19 more sites had the same defect** and were converted: 17 in
`lambda-vector.cpp` (`reverse`, `take`, `drop`, `zip`, `array_split`, `shape`,
`math_random`, pipe-collect, vector ops), the JS→Lambda `start()` argument list
(`concurrency_js.cpp:169`), and `call()`'s packed-array widening
(`lambda-eval.cpp:1284`). `reverse(["a","b","c"])` returned `["cba"]` and
`take(["a","b","c"], 2)` returned `["ab"]`; `reverse([1,null,2])` returned
`[2,1]`. Reviewed and deliberately left on `list_push`: the markup parsers,
`collection_runtime.cpp` (that *is* the content recursion), `pattern_find`/
`fn_find` (push maps), `input-mark.cpp` (pushes into an element), and `path.c`.

`test/std/core/functions/collection_reverse.expected` had **encoded both bugs as
expected output** (`["cba"]`, `[false, true]`) — the suite was ratifying the
defect. Regenerated. The neighbouring tests could not have caught it either:
`take_drop.ls` used only numbers and `zip.ls` only ever paired a number with a
string, so two adjacent strings never met; both now cover strings and `null`.

Note the merge half is ambient-dependent — string merging is gated on an active
input context while null-stripping is unconditional (Design Appendix A, D3.3.1),
which is why the same function could merge in one call path and not another.

The `disable_string_merging` flag turned out to be **vestigial**: its sole
assignment set it to `false` (`input.cpp:1061`) and nothing anywhere set it
`true`, so no input format selected normalization through it. It has now been
retired — removed from `EvalContext` and `InputAllocationContext`, from
`list_push_with_owner`'s signature and both of its callers, and from the merge
gate — with output byte-identical before and after. Per-format policy
lives in the *builder* instead — MarkBuilder formats (latex, json, xml, yaml,
toml, csv, pdf, …) append with `array_append` and never normalize, which is why
LaTeX may hold consecutive strings, while the markup family (markdown, asciidoc,
textile, wiki) calls `list_push` and merges them. `input-ics.cpp` and
`input-mark.cpp` use both and so mix the two policies — worth reconciling, along
with retiring the dead flag.

<a id="lr09-r4-index"></a>**LR09-R4-index · `fn_index` invalid reads return `null` · RESOLVED 2026-09-13 (not a defect — ruled by S7.1.1v3 and S8.2.1v4)**
The former LR09-4 entry misclassified the implementation as swallowing errors.
The formal semantics explicitly require every invalid member/index **read** to
yield `null`, including fractional or negative sequence positions, out-of-range
positions, and keys outside a container's domain. Invalid **writes** remain hard
errors under S7.1.3v2, which is what `proc_invalid_member_access.ls` verifies.
`oob_read_null.ls` covers out-of-range, negative, and chained reads. The
former type-dependent JIT float-OOB residue is resolved as
[LR07-10](#lr07-10). The `-index` archive suffix
disambiguates this original LR09-4 record from an unrelated legacy LR09-R4
anchor already present in this archive.

<a id="lr09-r4"></a><a id="lr10-3"></a>**LR09-R4 · `set_runtime_error` message buffer cap · RESOLVED 2026-08-28**
`err_createf` and `set_runtime_error` now share the exact-size variadic
formatter backed by `mem_alloc`, so long diagnostics are not silently
truncated at 1023 bytes. The shared 64-frame trace default is recorded in
[LR10-R4](#lr10-r4). This also closes the duplicate LR10-3 index entry; its stable anchor
is retained here. Regression: `ErrorCreationTest.CreateFormattedErrorPreservesLongMessage`;
the error suite passes 121/121 and the Lambda baseline passes 3978/3978.

### A.12 Procedural runtime (LR12)

<a id="lr12-r2"></a>**LR12-R2 · Mutation builtins swallow type errors · RESOLVED 2026-08-26**
`pn_push` and `pn_splice` now return `ItemError` for invalid owners, indices,
counts, views, and N-D arrays instead of returning the unchanged input. Their
registry rows publish `may_return_error`, so `or` recovery can observe the
failure. The successful owner-returning convention remains unchanged; only
the unresolved choice between updated-owner and unit conventions in
`S7.10.6` remains open. Targeted invalid-mutation probes and the full baseline
pass.

<a id="lr12-r3"></a>**LR12-R3 · Safety gate hard-coded, TCO disabled despite being implemented · RESOLVED 2026-09-10 (record was never live)**
The procedural-runtime face of the same mistaken reading recorded in
[LR11-R6](#lr11-r6). `function_needs_stack_check` / `function_is_tail_recursive`
were never called by any code; `should_use_tco` was and is the real gate, and it
was already wired at the commit the ledger verified against. The vestigial
functions were deleted in `8d44a6ca3` (2026-09-01). No behaviour changed when
they went, which is itself the proof they gated nothing.

<a id="lr12-r8"></a>**LR12-R8 · `push`/`splice` mutate a module-level `let` in place, falsifying `fn` purity · RESOLVED 2026-08-26**
The COW selector only found local `MirVarEntry` bindings, so a module-level
binding fell through to the raw in-place mutator. The fix applies the existing
E211 immutable-root validation to the builtin's owner argument during AST
construction, rather than silently copying in the COW path. This enforces
`S9.1.1` and `S9.1.6`: mutation through a module-level `let` is rejected, while
the caller must use an allowed mutable owner. A targeted module-let probe now
raises E211 and the full baseline passes 3914/3914.

<a id="lr12-r9"></a>**LR12-R9 · Construction/insertion aliases instead of capturing by value · RESOLVED 2026-09-13**
The **S9.1.2/S9.1.3/S9.3.1** COW implementation is now unconditional. Commit
`b588f3f191` flipped capture on by default, and `9600c94d94` retired the
`LAMBDA_COW_CAPTURE` escape hatch; current runtime code no longer consults it.
Insertion capture and plain-parameter snapshot coverage pass on both tiers,
including the two-node-cycle and nested-update probes. The dedicated COW
fixtures pass under JIT with forced collection and freed-object poisoning, with
the ruled value preserved.

---

### A.13 Sibling vibe ledgers

<a id="issues0-r9"></a>**Issues0 #9-R · ShapePool hash collision reused a different shape · RESOLVED 2026-08-27**
The hashmap now confirms the existing structural shape comparison after the
signature routing key, and retains element names as cache identity metadata.
This prevents a colliding signature from reusing a shape with different field
names, types, offsets, flags, or element identity. The focused regression is
`NamespaceTest.ShapePoolCollisionDoesNotAliasDifferentFieldNames`; the full
namespace suite passes 39/39 and `make test-lambda-baseline` passes 3976/3976.

<a id="i8-consoleesc-r"></a>**Issues8 · Console formatter does not escape quotes or backslashes inside collections · RESOLVED 2026-08-27**
The collection printer's Item and legacy TypedItem string/symbol branches used
raw buffer interpolation, so quotes, backslashes, and control characters made
collection output ambiguous. The shared length-based `print_quoted_text` helper
now emits the grammar-supported Lambda escapes for collection members. Standalone
strings retain their existing display behavior to avoid double-escaping an
already serialized string; no new data structure or design ruling was needed.

Regression: `NamespaceTest.PrintCollectionEscapesStringContents` covers quote
and backslash members. The 42 affected golden outputs were regenerated from
the fixed printer, and `make test-lambda-baseline` passes 3976/3976.

<a id="lint-e1-r"></a>**Lint E1 · Unchecked allocation dereference in `build_ast.cpp` · RESOLVED 2026-08-27**
The custom `mem_alloc` calls and `strview_to_cstr` literal copies were
fallible, but their callers read the returned buffers before checking them.
`ast_copy_source_text` now centralizes the seven literal source-copy sites,
reports `E309`, and returns the existing `TYPE_ERROR` recovery value. This
keeps the literal path aligned with **D5.2.1** and **D5.2.2** without
introducing a new data structure or design rule.

Regression: `AstBuildAllocationTest.SizedLiteralCopyFailureDoesNotCrash`.
The focused error suite passes 120/120 and `make test-lambda-baseline` passes
3976/3976.

### A.14 Design-gap closures

<a id="oi-5"></a>**OI-5 · MIR value-representation contract (MIR Direct) · RESOLVED 2026-09-14.**
The canonical boundary is `MirValue`: it carries the full `Type*` contract and
actual `ValueRep`; consumers request a carrier through `em_require_rep()`.
Lambda expression lowering has no semantic `MIR_reg_type()` probe or raw-register
expression shim. The historical truncation, boxed-result, and error-unboxing
failures are resolved by the implementation records, including
[LR07-1](<Lambda_Issue_Ledger (fixed).md#lr07-1>) and
[LR07-4](<Lambda_Issue_Ledger (fixed).md#lr07-4>), under **D2.3.4–D2.3.5**.

<a id="oi-4"></a>**OI-4 · RegExp semantics · RESOLVED 2026-09-15**
The runtime now uses selective structural-equivalence routing rather than the
former token-presence heuristic. `js_regex_scanner_analyze` reduces
`nullable`, `has_capture`, and `may_skip_capture` facts through a depth-bounded
open-group stack, with no routing AST. It selects `js_bt_regex` for
backreferences, assertions, multiline anchors, optional nullable iterations,
and repeated bodies that may skip a capture; ordinary exact repetition shapes
remain on RE2.

`js_create_regex` now treats a required backtracker compilation failure as an
explicit error instead of falling through to RE2. `JsBtExecResult` also
separates no-match from budget exhaustion and allocation failure; shared
RegExp/String consumers propagate the latter outcomes without no-match state
updates. This fulfils the guest-semantics and explicit-failure requirements of
**D1.3**, **D1.4**, and **D7.4.3**.

Focused evidence: `test_js_regex_router_poc_gtest` passes its 4,260-case route
audit, 13-pattern × 765-subject Node differential (zero divergent digests),
and explicit resource-error probe. `test_js_bt_regex_gtest` passes all 50
matcher tests, including all three anti-DoS budget tests.

---

### A.15 UI package engine regressions

<a id="ui-7-r"></a>**UI-7-R · Grid intrinsic-width approximation collapsed description fields · FIXED 2026-10-10**

The gallery's “Target: Radiant” value overlapped “Theme: Default light”.
Intrinsic grid measurement counted the unresolved `var()` template as one
column. Its separate per-column approximation also ignored item spans and
fractional-track sizing. The resulting 150.9px grid gave the first value a
zero-width box even though final layout used three fractional columns.

`measure_grid_intrinsic_widths` now activates a block view for computed style
resolution and uses the existing grid placement and track-sizing pipeline for
both intrinsic constraints. `LayoutMeasureScope` restores provisional geometry;
`GridLayoutScope` owns the scratch state. This follows CSS Grid §12.1/§12.7
without widget CSS changes or new formal rulings.
The shared pass preserves the existing item minimum-contribution helper.
Transferred minimum heights floor an image's natural width instead of replacing
it with a provisional zero; the 776-case sizing baseline passes.

All 40 reduced geometry assertions agree with Chromium and pass on native
interpreter and MIR Direct (**D8.3.6**). They cover variable/direct templates,
fractional/weighted/auto/fixed tracks, spans, named lines, hidden items and
resizing. Six control/image assertions and four real-gallery spacing assertions
also pass on both tiers. Evidence
is under `temp/ui_dtna/description_overlap/`; aggregate results are recorded in
the dtna implementation record.

<a id="ui-6-r"></a>**UI-6-R · Flex-item buttons skipped native label centering · FIXED 2026-10-10**

Pagination numbers in `test/ui/dtna_gallery.ls` sat above the vertical center
of their 32px buttons. Flex-item content layout bypasses block finalization,
which contained the existing native button text-centering step.

The shared `layout_center_button_text` helper now runs from both block
finalization and flex-item content layout after its used height settles.
Authored flex/grid alignment, vertical writing and text-box trimming retain
their existing paths. Package CSS needs no changes; no formal ruling changes.

The independent `button_text_alignment_contracts` fixture passes all 16
assertions on interpreter and MIR Direct (**D8.3.6**), checking flow, row,
column, small/tall and stretched buttons, authored flex/grid alignment and
viewport resizing. Chromium agrees with all 16 assertions. Evidence is under
`temp/ui_dtna/pagination_alignment/`; aggregate validation is recorded in the
dtna implementation record.

<a id="ui-5-r"></a>**UI-5-R · Nested flex wrappers ignored native-control CSS size constraints · FIXED 2026-10-10**

In `test/ui/dtna_gallery.ls`, Select laid out at its 120px CSS minimum while
its Space wrapper contributed only 57px. The next checkbox therefore started
55px inside the dropdown. The nested-flex measurement path used raw native
control metrics instead of the existing constrained outer contribution.

`radiant/layout_flex_measurement.cpp` now measures controls through the shared
intrinsic-width path. Native flex clamping also uses the shared border-box
min/max helper, preserving content-box decorations and capping automatic
minimums by the CSS maximum (CSS Flexbox §4.5 and §9.9.3). Package CSS and
component spacing need no changes; no formal ruling changes.

The independent `flex_control_intrinsic_contracts` fixture passes all 18
assertions on interpreter and MIR Direct (**D8.3.6**), covering Select,
Input and Textarea, content/border boxes, minima, maxima and sibling gaps.
Chromium agrees with all 18 oracles. The actual gallery fixture passes both
spacing and native checkbox-click assertions on each tier. Evidence is under
`temp/ui_dtna/select_overlap/`; aggregate validation is recorded in the dtna
implementation record.

<a id="ui-4-r"></a>**UI-4-R · Native form activation used retired nodes after author redraws · FIXED 2026-10-10**

Clicking a nested Button label dispatched the author handler, which regenerated
its containing form before physical submit/reset dispatch. The author-only seam
did not propagate the replacement target. Nested reset dispatch could also
regenerate the form before the outer UA procedure's reset continuation finished.

`radiant/event.cpp` now carries the rebuilt target, including a null target for
removal, into physical click defaults. Author-only settling uses the same target
resolution helper as the behavior seam. Retransformation defers while an outer
procedural handler context remains active, so its native continuation completes
before retirement. Existing dispatch ordering is **ES25/ES26**; presentation
remains functional under **S12.1.3**. No formal ruling changes.

The independent `test/ui/dtna/form_activation_rebind.json` improves from 4/8 to
8/8 assertions on both execution tiers (**D8.3.6**), covering nested text hits,
author click/form redraws, submit cancellation, retained edits and actual reset.
Button's fixture passes all 64 assertions per tier. Logs are under
`temp/ui_dtna/button_increment/`; aggregate results are recorded separately.

<a id="ui-3-r"></a>**UI-3-R · Active recascade erased borrowed generated styles and live pseudo reads retained vanished rules · FIXED 2026-10-10**

An unrelated `:active` rule made a Spin idle-content click fail: pseudo-state
recascade cleared `::after`'s borrowed declaration tree and matched the generated
box as authored DOM. Its `pointer-events:none` disappeared between native down/
up, so the transparent veil intercepted the click. Removing that unrelated rule
made the same complete-stylesheet probe pass; no widget rule needed changing.

`radiant/css_cascade.cpp` now excludes generated boxes from authored stylesheet
matching and preserves their borrowed snapshots during clear traversal;
`cmd_layout.cpp` follows the same rule. Layout rebinds to the host's replacement
pseudo tree. Per-element CSSOM recascade replaces the host pseudo trees as well,
discarding branches that no longer match while retained generated boxes keep
their retired borrow until layout (**D5.5.1**). The property table exposes
`pointer-events` through its shared inherited-declaration serializer.

`test/ui/dtna/pointer_events_cssom_contracts.json` passes ten assertions, including
live ancestor-class swaps and synchronous pseudo values. The complete-stylesheet
probe improves from 0/2 to 2/2 clicks; Spin passes 41 assertions on each execution
tier (**D8.3.6**). Evidence is in `temp/ui_dtna/spin_increment/`; full aggregate
reruns remain separate gates. No formal semantics or design ruling changes.

<a id="ui-1"></a>**UI-1 · Repeated ordinary markup moves its embedded native node between presentation slots · FIXED 2026-10-11 (found 2026-10-10)**

`let image = <svg ...>; <div image><div image>` produced one native SVG rather
than two occurrences. The Segmented fixture found one SVG in eighteen icon
slots, passing 41/42 assertions. `build_dom_tree_from_element` reused the
ordinary Element's embedded DomElement, and `dom_detach_rebuilt_child` moved
it out of the earlier parent. This was independent of the component package;
`fn_apply1` correctly passed unmatched ordinary markup through unchanged.

The user settled the pending ordinary-markup presentation contract as
**D5.5.3**: MarkBuilder recursively copies Elements and their content at
UI/view-mode DOM construction, even for already-owned values. Normal Lambda
evaluation keeps ownership-based sharing. The DOM copies retain original
source/result keys; full rebuilds migrate native state/frame owners, and SVG
paint reads live DOM backing. Rooted callables/native handles keep identity.
Stateful repeated-template and durable-addressing questions remain open.

Segmented now passes **44/44 assertions**, including SVG and rectangle counts
after native interactions. MarkBuilder and DOM unit regressions cover the
UI-only copy gate, nested/repeated content, independent attributes/text/links,
and replacement lookup lifetime. See the 2026-10-11 record in
[Lambda_Impl_UI_Dtna](impl/Lambda_Impl_UI_Dtna.md).
The full UI automation gate passes **503/503**; Lambda baseline **6647/6647**
and the complete Radiant baseline both pass. Segmented and Spin also pass
under interpreter and JIT.

<a id="ui-2-r"></a>**UI-2-R · Non-stretch column flex height measurement subtracted decorations twice · FIXED 2026-10-10**

The intrinsic width query had already converted max-content width to content
width. The non-stretch column branch then passed it through a shared
border-box clamp/subtraction, removing horizontal padding/borders a second
time. Text wrapped during height measurement, while final layout placed one
line and retained the larger measured height.

`radiant/layout_flex_measurement.cpp` now restores a border-box budget with
`layout_border_size_from_content_box` before that shared conversion. The
unchanged `test/ui/dtna/flex_strut_contracts.json` passes all 8 assertions,
including both small-font items at both viewport widths. The saved original
binary passed 2/8, the parent-font correction passed 4/8, and the sizing fix
passes 8/8. Independent Chromium/source/font evidence remains under
`temp/ui_dtna/tag_increment/browser_strut.json`; verification is in
`temp/ui_dtna/rate_increment/strut_interp.log`. No Lambda semantics/design
ruling changes.

## Parser, admission and formatting follow-up — 2026-10-29

<a id="lr02-21"></a>**LR02-21 · The C parser reads the barred words `fn`, `view`, `edit`, `state` and `apply` as values (S16.10.1v2) · FIXED 2026-10-29 (found 2026-09-24; `fn` fixed 2026-09-26)**

*Original report and prior history:*
`token_is_identifier_like` (`lambda_parser.c:429`) has counted `state`,
`apply`, `view` and `edit` as identifiers since the parser's first version
(2026-08-20), a week before S16.10.1v2 barred all four as binding names, and
`parse_prefix` (:1579) reduces `fn` as an atom. So `let a = view`,
`let a = state`, `let a = apply` and `let a = fn` parse and compile, although
no binding of those names can exist, so the read can never resolve. The
reference grammar rejects all of them since it reserves its keywords
(`test/ts_s16_conformance.sh`, "no fn as a value" and its three siblings); the
C script omits those four cases until this is fixed. Fixing it means moving
the four words from `token_is_identifier_like` into `token_is_name_word`
explicitly, since they stay data names (S16.10.2), and keeping `apply(...)`
callable through `token_is_literal`.
The `fn` atom also hides an unruled form. `doc/Lambda_Func.md` documents an
unnamed `fn (x: int, y: int) { x + y }`, which no `S#` covers and the
reference grammar has no rule for. C parses it as the `fn` atom, a call with
named arguments and a juxtaposed block, and it fails at run time with
`fn_call2: cannot call non-function value`. The negative runtime fixtures
`test_closure_call_stack.ls` and `negative/test_stack_deep.ls` get their
`error` lines from that misparse, and `test/std/core/statements/higher_order.ls`
passes the arrow-bodied variant `fn(x) => x * 2`. Both forms need a ruling
(legal, or dropped from `Lambda_Func.md`) before either parser changes.
*Ruled 2026-09-26 (USER; S16.6.7v2, spec 48.0.0):* neither form is legal.
`fn` never begins an anonymous function, and the rejection names the repair,
`(x) => e`. The same ruling adds the procedure arrow `pn (x) => { … }`, so a
procedure no longer needs a name to be a value
([Design_Syntax §7.30](Lambda_Design_Syntax.md)).
*Fixed 2026-09-26 (the `fn` half):* `parse_prefix` no longer reduces `fn` as
an atom. `fn` in value position is E100 naming the repair `(x) => e`, and a
line-start `fn (` reaches that diagnostic instead of "expected a function
name". `pn (` in value position is the procedure arrow
(`parse_procedure_arrow`): it takes no `var` parameter, requires a braced
body, and admits no postfix; the reference grammar's `proc_expr` is a closed
tail. The C script now mirrors "no fn as a value". The `fn(x) => …` sites in
`test/std/core/statements/` and both negative fixtures were migrated to
arrows, so `test_closure_call_stack.ls` now fails as written, calling `42`
through five closures.
*Residue:* `view`, `edit`, `state` and `apply` (first paragraph).

**Fixed 2026-10-29 (S16.10.1v3 / S16.10.2):** reserved tokens no longer enter ordinary value-name or literal parsing. Data names remain legal; `apply(...)` keeps its call path. Production/reference S16 harnesses pass 442/442 and 428/428, with value-rejection and data-name controls; runtime diagnostics are checked on every tier.

Implementation and final qualification: [parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).

<a id="lr02-22"></a>**LR02-22 · The reference grammar never reads a force-step fragment (PTH33) · FIXED 2026-10-29 (found 2026-09-24)**

*Original report and prior history:*
`force_expr` takes an optional fragment after `#`, but the operand-only form
can also end the statement there, so `_stmt_boundary` is valid, and the
scanner emits it before any start word. `p#name` therefore parses as the force
`p#` plus a juxtaposed statement `name`, a silent misparse, and `p#if` is an
error. The rule's comment still says `token(seq(...))` keeps the fragment
tight to the `#`, but the rule no longer does. C reads the fragment exactly
when it abuts the `#` (`lambda_parser.c:1750`). It predates the reserved-word
change: the 0.24.7 grammar parses `p#name` the same way. The fix is a scanner
rule that withholds the boundary when a name abuts the `#`, with mirrored
cases (`p#name`, `p#if`, `p# name`) in both S16 scripts.

**Fixed 2026-10-29 (PTH33):** force-fragment/start-end scanner guards distinguish tight and spaced fragments before statement-boundary emission. The reference harness checks fragment tree structure for ordinary names, keywords, integer and quoted-symbol fragments, plus the spaced control. Both full S16 harnesses pass.

Implementation and final qualification: [parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).

<a id="lr02-25"></a>**LR02-25 · The reference grammar reads a tight count after a suffix as a new block (S11.1.6v2, SO45) · FIXED 2026-10-29 (found 2026-09-24)**

*Original report and prior history:*
The two front ends split on `type T = int?{2}`:
- **C** reads it as a count chained onto `?` and rejects it with E103 "invalid type pattern", per the no-chaining rule (Type_Pattern §1.3).
- **The reference grammar** parses `type T = int?` followed by a separate block statement `{2}`. This is a silent misparse.

A 2026-09-25 sweep of `type T = int<suffix>{2}` over eleven suffixes (`? + * [] [2] {2} {2,3} {2+} []? ?[] [2][3]`) gives the same split every time: type plus block in the grammar, E103 in C. Only a bare name takes a count (`int{2}` is accepted by both). The split also shows in two other places:
- **In a condition:** `if x is int?{1}` takes `{1}` as the grammar's `if` body.
- **On a function type:** C rejects `type F = fn (){2}` with SO45's "a function type takes no suffix", while the grammar reads a type plus a block. SO45 had said "both front ends reject the direct suffix", which holds for `?`, `+`, `*` and `[…]` but not for an exact count. Its wording was corrected in spec 36.0.2 (2026-09-25).

The cause is in the scanner. It emits the zero-width `OCCURRENCE_LBRACE` only when the grammar can take a count (`valid_symbols[OCCURRENCE_LBRACE]`, `scanner.c:539`). No chain in `suffix_chain` (`grammar.js:195`) takes a count after a suffix, so the tight brace falls through to a statement start.

The rulings put the grammar in the wrong. S11.1.6v2's spelling note says a `{` count binds tight, and that "a spaced brace opens a body or a block". C's `parser_at_counted_run` (`lambda_parser.c:641`) accordingly reads a tight integer brace after any type as a count. The fix must make a tight integer brace after a suffixed type a syntax error, not a statement boundary. Neither S16 script has a chained-count case; pin the fix with mirrored reject cases (`int?{2}`, `int[]{2}`, `fn (){2}`) in both.

**Fixed 2026-10-29 (S11.1.6v3; SO45 remains open):** complete-type end guards reject a tight integer brace when no count continuation exists, instead of starting a block. Mirrored cases reject `int?{2}`, `int[]{2}` and `fn (){2}`, while the spaced-body control and existing declaration/signature cases pass. This enforces the existing interim rejection without deciding function-type suffix semantics.

Implementation and final qualification: [parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).

<a id="lr09-32"></a>**LR09-32 · `format(x, {type: 'json', compact: true})` is documented but ignored · FIXED 2026-10-29 (found 2026-10-05, while writing the jq benchmark translations)**

*Original report and prior history:*
`doc/Lambda_Sys_Func.md` gives `format(data, {type: 'json', compact: true})` as compact JSON. `lambda/format/format-json.cpp` has no compact path, so the output is indented exactly as with `indent: 2`. `indent: 0` is ignored as well. Either implement the option or drop it from the reference.

**Fixed 2026-10-29:** JSON options reach the shared writer context for arrays, maps, virtual maps, elements and nominal records. `compact: true` and `indent: 0` suppress insignificant whitespace; positive `indent` sets spaces per level. Defaults remain unchanged. Invalid option values return formatting errors; the broader unknown-option policy remains S17.8.1 debt. The chart dashboard golden changes only four base64 paint IDs and their references: decoded JSON payloads and every other HTML byte are identical.

Implementation and final qualification: [parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).

<a id="lr10-11"></a>**LR10-11 · T0 binds a stack overflow into a `let` instead of faulting · FIXED 2026-10-29 (found 2026-09-25)**

*Original report and prior history:*
```
fn f(n) => n + f(n + 1)
pn main() {
    let x = f(0)
    print("after ")
    print(type(x))
}
```
T0 prints `after error` and exits 0; the JIT stops with `error[E308]: Stack overflow` and exits 1. A stack overflow is a fault, never a call result (S7.11.1v2), and faults pass through `fn` frames to their boundary (S7.11.2). T0 instead turns it into an ordinary error value, so an unused binding hides it: `negative/runtime/stack_overflow.ls` (`let x = f(0)` at top level) exits 0 on T0. `RuntimeError_StackOverflow` checks only that the script does not crash; `RuntimeError_StackOverflowJit` pins the JIT.

**Fixed 2026-10-29 (S7.11.1v2 / S7.11.2v2):** ordinary interpreter depth exhaustion now routes through the existing pre-reserved stack fault helper, as the TCO/generated guards do. An unused recursive call stops its boundary with E308 and exit 1 on interpreter, JIT and AUTO; it cannot print the later statement or bind an ordinary error.

Implementation and final qualification: [parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).

<a id="lr10-20"></a>**LR10-20 · Unsupported TikZ dimensions can fault while propagating their error · FIXED 2026-10-29 (reproduced 2026-10-16 on acf4924f7 plus local automatic-layout changes)**

*Original report and prior history:*

While migrating the generated-paint clipping fixture to the automatic TikZ
layout path (**D9.5.6**), a named node with
`[fill=blue,minimum width=200px,minimum height=200px]` reports runtime error 318
(`unsupported TikZ dimension: 200px`) and then exits 139 on the auto tier.
TikZ accepts TeX dimensions, so rejection is expected; a process fault during
ordinary propagation is not (**S7.6.2v2 / S7.11.1v2**). The owning failure stage
has not been isolated. Preserved reproducer and verification workspace:
`temp/automatic-layouts/unsupported-tikz-px.ls` and
`temp/automatic-layouts/isolated/lambda.exe`; diagnostics:
`temp/automatic-layouts/generated-clip-debug.err` and the isolated `log.txt`.
The clipping fixture uses supported `6cm` dimensions and retains all three
pixel assertions; unsupported-dimension propagation remains separate debt.

**Fixed 2026-10-29 (S7.6.2v2 / S7.11.1v2):** LLDB traced the fault from `eval_map` through packed-field filling to `Item::get_double`. A propagated field had set a control signal, but the loop kept filling native float slots with placeholder values. Map construction now stops immediately on that signal. The original `fill=blue`/`200px` TikZ case returns its diagnostic on every tier and under forced/poisoned GC and ASan. A reduced packed-map fixture also preserves ordinary error-as-data behavior.

Implementation and final qualification: [parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).


## Names, presence and run-configuration follow-up — 2026-10-29

<a id="lr01-5"></a>**LR01-5 · Profiling has fixed caps · FIXED 2026-10-29**

*Original report and prior partial-fix history:*

`PROFILE_MAX_SCRIPTS` 64 (`runner.cpp:213`) and `PROFILE_PATH_MAX` 512 (`:214`)
still silently drop rows and truncate paths (`:281`, `:291`).
*Residue only:* `PROFILE_MAX_IMPORT_LEVELS` is gone along with the parallel
import-level batching (see [LR01-R1](<Lambda_Issue_Ledger (fixed).md#lr01-r1>)).

**Final resolution:** The fixed 64-row and 512-byte-path buffers are replaced by growable, owned profile records. All 71 rows of a 70-import script survive with complete paths over 512 bytes; allocation failure is explicit, report access is serialized, and teardown releases the records before memory accounting. No new language ruling was required.

Implementation and qualification: [names, presence and run-configuration follow-up](<impl/Lambda_Impl_Ledger_Names_Presence_Followup (done).md>).

<a id="lr12-6"></a>**LR12-6 · `g_dry_run` is a process-global · FIXED 2026-10-29**

*Original report and prior partial-fix history:*

Declared `extern bool g_dry_run` (`lambda/lambda.h:63`), set once from the CLI
(`lambda/main.cpp:4920`), read from IO paths (`lambda/core/path.c:769`). A
single non-thread-local flag: concurrent compilation/execution that wants
per-run dry-run semantics has no per-context override. Cross-link: RG1–RG14 in
[Runtime globals audit].

**Final resolution:** **D6.4.1–D6.4.4 / RG12:** the process-global flag is removed. Native I/O reads the active canonical owner's `Runtime::dry_run`, including the C filesystem path and CLI compile-time resource reads. Independent threaded owners retain distinct configuration; the native owner test alternates both modes without cross-talk.

Implementation and qualification: [names, presence and run-configuration follow-up](<impl/Lambda_Impl_Ledger_Names_Presence_Followup (done).md>).

<a id="s16-9-5-gap"></a>**S16.9.5 · `a?: T` optional-field marker · FIXED 2026-10-29**

*Original report and prior partial-fix history:*

Found while trying to write a schema for the Issues8 explicit-null attribute
entry. S16.9.5 says the marker "applies in every type-field position", and the
spec shipped it **unmarked** on a 2026-08-22 spot-check — but two of the three
named positions did not parse:

```
fn f(a: int, b?: int)     parameter        OK
type R = {a?: int}        map-type field   error[E103]  <- now fixed
type E = <e a?: int>      element attr     error[E103]  <- now fixed
```

**Fixed:** both field sites now read the marker through one shared helper in
`parse_type_pattern.cpp`, and the validator honours it — the fixture
`test/validator_test_data/maps.ls`, which contains `optional?: int`, no longer
reports an invalid-type-pattern error against itself. Covered by
`test/lambda/optional_field_marker.ls` on both tiers. Note the subtlety that
made the first attempt silently useless: `is_type_optional()` reads `type->op`
on the `TypeUnary`, not the AST node's `op`; a wrapper that sets only the AST
side parses but is invisible to every consumer.

**Map/pattern slice fixed 2026-10-29 (S16.9.5 / D4.2.5):**
`ShapeEntry::is_optional` distinguishes missing-field permission from the value
contract. Map and attribute patterns carry it; declaration checks, full/fast
validation and runtime map admission agree. `let v: Rec = {name: "a"}` now
passes for `{name: string, opt?: int}` without adding an `opt` key. A present
null still fails `opt?: int` and passes `opt?: int?`; `opt: int?` requires a
stored field. Optional reads include null, writes enforce the underlying value
contract, and JIT access checks names rather than assuming absent physical
slots. Type-pattern reductions preserve optional presence when proving required
fields. Legacy schema fixtures now spell absence with `?:` explicitly.

**Remaining residue:** nominal object constructors still discard the field's
optional marker and build their fixed declared shape. This record stays
PARTIAL for that separate type-field position and the element validator's
legacy permission for every missing attribute (including required-nullable
ones). The selected map/record E205 and map/pattern field-versus-value
conflation are fixed. The earlier report's
explicit-null attribute example described the old conflated implementation;
`a?: T` alone no longer grants null membership in T.

Implementation and final qualification:
[parser, admission and formatting follow-up](<impl/Lambda_Impl_Ledger_Parser_Admission_Followup (done).md>).

**Final resolution:** **S16.9.5 / D4.2.5:** the remaining nominal constructors and required element attributes now preserve field presence independently of nullability. Optional constructors retain sparse fields, defaults, spreads, inheritance and nominal identity on both tiers. Read-only methods and untaken assignments do not add absent keys; a taken nullable assignment stores a present null. Full and fast element validation reject missing required attributes, including nullable ones. The earlier map/pattern slice remains covered.

Implementation and qualification: [names, presence and run-configuration follow-up](<impl/Lambda_Impl_Ledger_Names_Presence_Followup (done).md>).

## Numeric conversion and recursive type follow-up — 2026-11-03

<a id="lr04-9"></a>**LR04-9 · int() conversion kind and tier parity · FIXED 2026-11-03**

**S4.1.6 / S1.6:** the user selected sign-preserving saturation. All numeric
conversions truncate toward zero, saturate outside int53 and return int
closure points for poison. Text accepts signed ASCII decimal integers
with surrounding ASCII whitespace; malformed/fractional/exponent text
returns an error. The runtime no longer returns float, decimal or i64
fallbacks, and the registry exposes int success. Nullable sources retain
the checked path; boxed conversion joins explicitly preserve operand errors.
Focused qualification passed 102/102 tier/GC/strictness runs; affected MIR,
profile and benchmark fixtures pass. [Implementation and full qualification](<impl/Lambda_Impl_Ledger_Tier_Fixes (done).md>).

<details>
<summary>Original report and earlier qualification</summary>

`int("3000000000")` is `-1294967296` and `int("9007199254740991")` is `-1`:
the string arm parses into an `int32_t` (`lambda-eval-num.cpp:1525`, in
`fn_int` at `:1465`). `int("3.7")` returns a `decimal` (the unparsed tail
falls back to `decimal_from_string`). Out-of-band floats diverge by tier —
`int(1e20)` is `inf` on the JIT and `9223372036854776000` on the interpreter,
`int(nan)` is `nan` versus `0`, and `type(int(1e10))` is `int` versus
`float`. Contradicts **S4.1.1** (in-band values are exact), the S4 ingress
rule (a failed cast reports `error()`), and **S1.6**. The result type,
rounding, and accepted string grammar of `int()` are themselves unruled.

*Fixed 2026-09-25 (the ruled part):* `fn_int` (`lambda-eval-num.cpp`) still had the pre-v5 int32 bound. Every branch now keeps an in-band value exact (S4.1.1): `int("3000000000")` is `3000000000`, `int("9007199254740991")` is 2⁵³ − 1, and `type(int(1e10))` is `int` on T0. `inf`, `-inf` and `nan` pass through, since they are int values (S4.1.1, S4.2.2), so T0's `int(nan)` is no longer `0`; the float branch no longer casts a double of 2⁶³ or more to `int64_t` (undefined behaviour, the source of `9223372036854776000`). Fixture `test/lambda/int_conversion_band.ls` (tier parity).
*Residue, unruled:* an out-of-band finite value — `int(1e20)` is `1e20` (float) on T0 and `inf` on the JIT; an out-of-band string keeps the decimal fallback — and the rounding and accepted string grammar (`int("3.7")` is a decimal).

</details>

<a id="lr07-41"></a>**LR07-41 · Invalid recursive type values cannot reach execution · FIXED 2026-11-03**

**S11.4.12v2 / S1.6:** E240 rejects compilation in every mode, including
`--static-warning`. The common diagnostic policy no longer downgrades
a type cycle into an executable warning. Strict and relaxed checks cover
union-value, alias, occurrence, function-signature and pattern cycles on
interp/auto/jit with normal and forced poisoned GC. Valid structural
recursive types remain usable as values. [Implementation and qualification](<impl/Lambda_Impl_Ledger_Tier_Fixes (done).md>).

<details>
<summary>Original report and earlier qualification</summary>

**Current:** strict mode rejects `type U = U | int; let result = [U]; result`
with E240 on interp, auto and jit under S11.4.12. With `--static-warning`,
`record_as_static_warning` downgrades E240 and permits the invalid cycle to
reach execution; all three tiers segfault, with normal and forced poisoned
GC. Valid structural recursive type values pass on all tiers. The remaining
decision is whether E240 stays fatal in relaxed mode or that mode must
produce a runtime error. Reproductions and qualification:
[tier-fix investigation](<impl/Lambda_Impl_Ledger_Tier_Fixes (done).md>).

*Original report (2026-09-26):* `type U = U | int` then `[U]` segfaults on
the JIT; T0 prints it, and `5 is U` is `true` on both tiers. Emitting the
alias's value recursed through its own arm; type equality was not involved.

</details>

## Radiant integration layout-host selection — 2026-11-11

<a id="lr12-44"></a>

**LR12-44 — Lambda layout/snapshot adapters omit their explicit executable · RESOLVED, 2026-11-11.**
Authority: **D9.1.1v4 / D9.1.3v2**. Lambda owns these integration adapters;
the shared native layout harness may default to Radiant's standalone host.

The reported Layout Page Suite Snapshot (51/52) and Layout Baseline Tests
(20/5,936) fail because `test/run_radiant_checks.js` and
`test/run_layout_baseline.js` launch the default `radiant.exe` inside temporary
workspaces that provision only `lambda.exe`. The captured errors are `spawn
.../radiant.exe ENOENT`; no layout comparison runs for those batches. The
input-events category uses its own executable and retains 20 passes / 12 skips.

The concrete two-site fix explicitly selects the existing workspace Lambda host.
Its review patch and full isolated qualification are at
`../radiant/temp/radiant-failed-20261111/lambda-runner-fix.patch` and
`impl/Radiant_Impl_Failed_Test_Repairs.md`. The page snapshot passes
51/51; the combined layout inventory executes all 5,936 cases with 5,621 passing,
293 partial, 10 failing and 12 skipped. The ten residual comparisons are recorded
in Radiant RI-010; no reference, threshold or case selection was changed.

**Blocks:** the Lambda-owned layout/snapshot gates. **Pending:** user approval
to apply the two-file patch, because this task began in Radiant under its
explicit prohibition on editing Lambda implementation/tests/build files.
Only this owner issue record is added before approval. Native replay-summary
output is independently repaired and passes the exact UI/view inventories.

**Resolution:** the user explicitly approved the scoped two-file repair. Both adapters now select the existing workspace Lambda host. The normal page snapshot passes 51/51 and all 5,936 combined layout cases execute; the same ten remaining comparisons are tracked as Radiant RI-010. The required native/static/dynamic owner gate and reported UI/view inventories pass with their existing skips. No reference, baseline score, tolerance or fixture selection was changed. The implementation and pinned receipt are in `impl/Radiant_Impl_Failed_Test_Repairs.md` and `../radiant/temp/radiant-failed-20261111/verification-summary.json`. The pending-approval paragraph above records the original stopping condition; authorization has now been received and the source repair is applied.

## Place borrows and the watercolor timeout — 2026-11-11

<a id="lr12-45"></a>

**LR12-45 — A member place passed to a Lambda `pn` beside container parameters is snapshotted, so every write copies · RESOLVED, 2026-11-11.**
Authority: **S9.1.2, S9.1.3, D7.6.3, D7.6.4**. Performance only; no semantics changed.

*Defect.* A `var` argument that is a member or index place (`f(s.layer, table)`) was borrowed in place only in a narrow shape. MVP required pure arguments, exactly one `var` parameter and no other parameter whose contract may hold a container (`exclusive_place`). T0 snapshotted the home whenever the callee had any plain container or untyped parameter (`ast_call_has_plain_container_parameter`). Outside that shape the leaf was captured, so the callee's first write copied it on every call. A related JIT residue: a bare binding passed to a plain call was captured after a native `var` call had borrowed it, or when the callee was a forwarding wrapper in another module.

*Fix.*
- `var_alias_capture_mask` (`build_ast.cpp`) is now computed by one helper for every call with `var` arguments, native or Lambda. A plain slot is flagged when it reads a borrowed root or calls a definition that might return part of one; `var_alias_proven` records that the scan ran. MVP borrows a place in place when the arguments are pure and the mask is empty. T0 snapshots the home only when the mask is not empty or was not computed. The coarse helper is deleted.
- MVP's open-contract borrow query (`binding_var_borrow_scan` with `open_only`) skips native `var` positions. A native never changes the owner's kind or stores an error (D7.6.4 step 5), so an untyped binding no longer widens to `any`, and its later plain calls no longer capture it. Storage-proof queries still count native borrows.
- The parameter retention scan (`cow_param_retention_scan_node`) consults a callee's own facts when its module has finished building (`AstFuncNode::cow_param_effects_final`, set in `lambda_ast_decide_cow_borrows`). An argument is kept only where the callee's parameter is retained, is `var`, or has no parameter of its own. A returned parameter is not kept, because the callee marks what it returns (LR12-11). A forwarding wrapper such as a package facade therefore no longer makes its parameter look retained to every caller.

*Evidence.* Probes run `radiant.paint_stroke` batches between calls that pass `s.layer` to a module `pn` beside a container argument, `s.layer` of a `var` parameter, or a binding through a facade, a direct import or a local `fn`. Each now copies the touched tile once and writes it in place on the next three batches, on interp, JIT and auto. Before, each batch copied (on all tiers for the place cases, on JIT for the binding cases). Disabling the retention refinement alone brings back the copies through the facade on JIT.
- New goldens: `test/lambda/proc/var_place_alias.ls` (aliasing plain arguments stay snapshots: a root read, the whole root, a binding holding the leaf, repeated batches, two places, a list place) and `test/lambda/proc/var_retained_import.ls` (kept and returned values through a wrapper stay snapshots; read-only arguments are written in place). Both agree on all three tiers, also under `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1` with `LAMBDA_FUNC_JIT_THRESHOLD=2`.
- Gates: `test_lambda_gtest` 2,303/2,303. The JIT pass and the T0 differential fail only their pre-existing 8 and 10 cases. `test_lambda_runtime_gtest` 332/332, the paint UI suite 6/6 and the paint demo replay 46/46.

<a id="lr12-46"></a>

**LR12-46 — `proc_procart_watercolor_sim` times out in the Lambda baseline · RESOLVED, 2026-11-11.**
Authority: **D8.3.1**. Another session recorded this as LR12-45 the same day, with the cause unconfirmed; it was renumbered because LR12-45 was already assigned in this checkout.

*Cause.* Admitting calls to `var` procedures with default parameters on T0 (`ast_direct_call_var_parameter_entries`) moved the watercolor module from whole-module MIR onto AUTO's T0-first path, where it took 244 s against 2 s on JIT. A promoted function is compiled alone and sees each sibling as `imported`, and `mvp_index_key` refused imported callees. So `c[row + imin(w - 1, x + r)]` in `box_blur` marked `c` shared before each read, and the next store cloned the whole cells array: 3.3 million clones and 2.7 TB copied in one run.

*Fix* (in `852ae67ed`). `mvp_index_key` excludes only JS exports: its purity test reads AST facts, which a sibling shares, and a Lambda `fn` cannot write the receiver wherever it is compiled (S12.1.1v3). AUTO now runs the script in 3 s, and `test_lambda_gtest` passes the fixture. Record: `vibe/impl/Lambda_Impl_Paint.md`, 2026-11-11.

## System-function results alias their arguments — 2026-11-11

<a id="lr12-47"></a>

**LR12-47 — A system function's or `++`'s result shares its argument's items, so a write through either one reaches the other · FIXED, 2026-11-11.**
Authority: **S9.1.2, S9.3.1**. A semantics defect on both tiers.

*Defect.* Natives that build their result from an argument's items stored those Items without capturing them. A write through the argument after the call reached the result, and a write through the result reached the argument; the second direction changed even a `let` binding (`var j = d ++ e; j[1].n = 7` changed `e`). The entry was filed as T0-only: MVP captures every container argument to a native, which hid the argument direction, but the result direction failed on both tiers. Affected: `take`, `drop`, `slice`, `reverse` (also as a method), `a[i to j]`, `sort` (plain and by key), `unique`, `except` and `intersect`, `zip`, `fill`, `reduce`, and every arm of `++`, including the consuming `acc = acc ++ e` and `null ++ a`.

*Fix.* The kernels apply S9.3.1 where they store, as literal, comprehension and spread insertion already did:
- `array_push_verbatim_capture` and `array_capture_items` (`lambda-data-runtime.cpp`) capture an item, or a bulk-copied range, as it is placed. Pointer and Item lanes are read through their lane; other lanes hold no container.
- `lambda-vector.cpp`: `vector_select_items` (take, drop, slice, reverse, `[i to j]`), `vector_to_plain_array` (sort), `fn_unique`, `vector_keep_by_membership`, `fn_zip`, `fn_fill` and `fn_reduce`. `reduce` captures its result, which can be an item or whatever the callback returned of its parameters.
- `lambda-eval.cpp`, the `++` arms: the native-lane, same-kind and mixed-kind joins and a sequence beside a scalar capture every item. The consuming join captures only the appended items, so `acc = acc ++ e` stays linear. `left ++ [item]` captures the left items; MVP captures a named literal item where it compiles the literal. The null identity captures the operand it returns.

Share-marking at the call site was rejected: capturing the arguments and marking the result, as LR12-11 does for Lambda callees. It cannot cover the consuming join without marking the accumulator, which would force a copy on every iteration. `array_push` and `array_copy_owned_items` stay policy-free: LambdaJS and the host bridges build containers with them under reference semantics, and the second belongs to lambda-input.

*Evidence.* `test/lambda/proc/native_result_alias.ls` writes through the argument and through the result for each kernel. It agrees on interp, JIT and auto, also with `LAMBDA_FUNC_JIT_THRESHOLD=2` under `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`. 40 goldens that call the changed kernels pass on interp and JIT under forced GC. Gates: `test_lambda_gtest` 2,304/2,304; the JIT pass and the T0 differential (`test_interp_gtest`) fail only their pre-existing 8 and 10 cases; `test_lambda_runtime_gtest` 332/332. The paint UI replays (`canvas_rect` 20/20, `pen_input` 11/11) pass, and the paint demo replay passes 46/46 with its tile counts unchanged (38 written in place, 19 copied, on T0 and AUTO).

*Left as is.* `content(e)` returns a read-only view of the element's storage, which is a view question, not an insertion. MVP still captures container arguments to every native without `JUBE_FN_READS_ARGS` (D7.6.5). For the built-ins that capture is now redundant, and removing it would need a revised ruling. Release-build performance was not measured.

## MVP handler lanes — 2026-11-12

<a id="lr12-48"></a>

**LR12-48 — A handler over a comparison of an untyped read fails MVP admission in a `pn` · FIXED, 2026-11-12.**
Authority: **S7.6.1v9** (a handler's pass-through arm), **D8.3.1** (the planner and the emitter make one static decision).

*Defect.* `let p = (string(doc.format) == "pigment") ^ { false }` inside a `pn` whose `doc` is untyped stopped MVP with "unsupported representation conversion in …: any (0) from 1 to 5", so its module fell off the JIT; on AUTO it also failed promotion. Found while writing `lmd/package/paint/painting.ls` for paint M2, where it took the whole `lambda.paint` package off the JIT tier.

*Cause.* The planner types a handler from its operand's static contract (`mvp_value_contract` of the operand node: `bool | error`, so the pass arm is `bool`) and gives the binding the bool lane. The emitter typed the same arm from the lowered operand value (`operand.semantic_contract`), and the generic `==` lowering for a `string | error` operand reports `any`. The handled value was therefore an `any` Item, and `convert` has no path from an unknown Item to the bool lane.

*Fix.* The emitter's handler takes the pass arm from the operand's static contract, which it already computed for the protected outcome (`mvp_mir.cpp`, `AST_NODE_HANDLER_EXPR`), so its value agrees with the lane the planner chose. A static contract is sound for the value it describes, so this only removes the disagreement.

*Evidence.* `test/lambda/proc/handler_static_contract.ls` (string and length comparisons under handlers in a `pn` over element reads) agrees on interp, JIT and auto. Before the fix the same shape failed admission (`temp/mvp_repro2.ls`, `temp/mvp_repro4.ls`); after it the paint goldens pass on all three tiers and under forced GC. Gates are listed in `vibe/impl/Lambda_Impl_Paint.md`, 2026-11-12.

## MVP propagated call contracts — 2026-11-12

<a id="lr12-49"></a>

**LR12-49 — The paint presenter's `sync` refuses JIT compilation · FIXED, 2026-11-12.**
Authority: **S7.6.3v3** (propagation yields the error-free success type),
**D2.3.4–D2.3.5** (semantic contracts, provenance and carrier conversion),
**D8.3.1** (AUTO promotion).

*Defect.* On AUTO and JIT, `test/demo/paint/present.ls` failed MVP admission
with "unsupported representation conversion in _sync_b_…: any (0) from 1 to 8"
at byte 0. The demo continued on T0, with only a speed cost. It predates paint
M2 and LR12-48. Reproduction: `RADIANT_DAMAGE_VERIFY=1 ./lambda.exe view
test/demo/paint/paint.ls --headless --event-file test/ui/paint/demo.json`.

*Cause.* The trigger is `let color = model.hex(st.color)^`. The planner uses
the call AST's inferred string success type and gives `color` a native pointer
lane. The emitter's `direct_call` propagation path passed NULL to
`propagated_value`, which therefore had only the untyped callee's generic Item
contract. After error discharge it produced an unknown boxed value, and the
binding's pointer conversion correctly failed closed. Passing NULL also lost
the source location. A local untyped `fn` followed by an inferred `let` and a
defensive caret reproduces this without imports or DOM calls.

*Fix.* `direct_call` passes the retained call AST to the existing propagation
helper. That helper uses the inferred success contract and source provenance,
as ordinary expression propagation already does. No conversion rule, demo
code, fallback policy or formal ruling changes.

*Evidence.* The new `proc/propagated_inferred_call.ls` golden fails eager JIT
with the original executable and passes on interp, AUTO and JIT after the fix,
also with every-allocation GC and poisoning. It covers string, float and array
results, allocation lifetime, and an argument error skipping later writes.
The eager MVP emission gate includes it under normal, seeded and
every-allocation GC. Four focused emission methods pass. The original
presenter imports under eager JIT, and the demo replay passes 64/64 assertions
on AUTO and JIT with damage verification. AUTO logs confirm `sync`'s satellite
is compiled and published. Aggregate qualification is recorded in
`vibe/impl/Lambda_Impl_Paint.md`; raw evidence is under `temp/lr12-49/`.



## 16. Existing-ruling follow-up — 2026-11-12

The records below were repaired or requalified under existing rulings. Historical
failures stay visible; current acceptance and executable identities are in the
[implementation record](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

<a id="lr01-21"></a>**LR01-21 · Disabling MIR reuse can recurse on a retained AST hit · FIXED 2026-11-12**

**Resolution:** MIR loads now claim the MIR artifact kind independently of reuse policy, and disabled reuse bypasses artifact claims. This prevents a retained AST READY claim from recursively retrying the eager load (D8.3.1, D8.5.1). The new AST/private-MIR/AST native regression and all ten terminal cases with MIR reuse disabled pass. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
Reproduced on the error-handling branch over `f7ce32b36`: running the complete
`test_io_terminal_gtest.exe` with `LAMBDA_DISABLE_MIR_CACHE=1` exhausts the
native stack in `load_script`; normal caching passes all ten cases. An earlier
interpreter import leaves an AST artifact. A later forced-JIT import skips
AST lookup (`lambda/runtime/runner.cpp:2224`) but selects an AST build claim
because MIR reuse is disabled (`:2266`). The READY claim retries the same
lookup (`:2291`) indefinitely. These selection conditions are unchanged from
the pre-rework `0452aaabc` source. The claim and hit paths must agree on the
artifact kind without changing the requested execution tier (D8.3.2,
D8.5.1). This is separate from error-union admission. Bounded LLDB trace and
source comparison: `temp/error-handling/m8-terminal-no-cache-stack.log` and
`m8-cache-retry-root-review.json`; qualification record:
[type/error implementation](<impl/Lambda_Impl_Type_Error_Handling (done).md>).

<a id="lr01-23"></a>**LR01-23 · AUTO fallback cache test expects a MIR import image · RESOLVED 2026-11-12**

**Resolution:** The original views/edits fixture is supported by T0 under D8.3.1/D8.3.5. AUTO correctly retains AST images rather than falling back. The test still verifies an earlier eager MIR run, then requires supported AUTO execution, no native image, AST ownership reuse and AST hits on both runs. Both cache regressions pass; no runtime policy was changed to restore the stale MIR-hit expectation. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
`LambdaScriptCache.AutoFallbackCachesMirImportConeAndViews` computes the expected
42 but fails its `cache_mir_artifact` and MIR-hit assertions: the dependency has
an AST image and the second run adds no MIR cache hit. This reproduces both on
the helper-retirement candidate and with all six changed runtime implementation
objects restored from `fd07a893f`, under identical current headers, sibling
archives and test code. It predates these helper deletions. Whether the defect
is a stale tier-specific expectation or missing native-image reuse is not yet
established; preserve the assertions pending that investigation (D8.3.1,
D8.3.5, D8.5.1). It does not block the dead-helper audit.

Reproduce from the Lambda checkout with
`DYLD_LIBRARY_PATH="$PWD/modules/node-core" ./temp/mvp_helper_retirement/test-runtime.exe --gtest_filter=LambdaScriptCache.AutoFallbackCachesMirImportConeAndViews`.
The private-path loader override is only needed for this temporary executable.
Evidence: `temp/mvp_helper_retirement/cache-current.log`,
`control/cache-test.log`, `control/summary.json`; the causal control retains the
pre-cleanup helpers, and neither test oracle nor cache policy was changed.

<a id="lr02-2"></a>**LR02-2 · No-`else` `if` still widens mixed joins to `ANY` · FIXED 2026-11-12**

**Resolution:** Different nonnumeric branch domains now retain a normalized union, including null from a missing else; numeric joins keep their existing classification (D2.3.4, D4.3.1). Outcome refresh recomputes evaluated branch outcomes so errors retained inside map/element data do not become outer errors (S7.5.2v4). Metadata, recursive-union, chart, EPS and complete baseline controls pass. The two newly visible source admission errors are corrected by explicit error retention/propagation, as D4.3.1 requires. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
`infer_if_result_type` (`build_ast.cpp:4124`) now contributes `TYPE_NULL` for a
missing else arm, runs numeric joins through `lambda_numeric_classify`, and
builds a real `TYPE_KIND_BINARY` union when one arm diverges.
*Residue:* plain mixed non-numeric joins still fall to `set_type_any(tp,
ANY_JOIN)` (`:4146`), with an in-code comment saying they "remain open until
recursive return inference and boxed-carrier handling are resolved together."

<a id="lr02-3"></a>**LR02-3 · Undeclared global function returns stay `TYPE_ANY` · RESOLVED 2026-11-12**

**Resolution:** The public ANY result is the stable forward-call ABI, not a lost inference fact (D2.3.4, D7.4.3). Completed-body precision remains in inferred_return and current ordinary call consumers use function_success_result_type. The new metadata regression requires precise string/bool and string/null results while keeping returned == TYPE_ANY. No concrete remaining returned-only consumer was found in this review. This closes the stale carrier allegation, without claiming a new recursive fixed-point inference solver. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
`function_type->returned = &TYPE_ANY` is still forced for undeclared returns
(`build_ast.cpp:8398`, `:8466`).
*Residue reframed:* this is now a deliberate stable forward-ABI carrier —
`function_type->inferred_return` *does* narrow from the completed body
(`:8393`–`:8395`) and MIR consumes it. The remaining gap is that the public
carrier stays `ANY`, so any consumer reading `returned` rather than
`inferred_return` loses the precision. Cross-link: TIG1 in
[Type-infer impl progress](Lambda_Design_Type_Infer.md) — "consumers reading `node->type` instead of the
representation oracle" is the same defect class.

<a id="lr02-37"></a>**LR02-37 · The C expression parser gave `|`, `&`, `!` and `to` one binding power · RESOLVED 2026-11-12**

**Resolution:** The original type/value and range-precedence reproducers now agree with S10.1.1v5 on interp, AUTO and JIT, under normal, forced/poisoned and seeded/poisoned GC. No parser source change was needed in this pass. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
`infix_bp` previously mapped all four operators to `LAMBDA_BP_SET`, left-associative (`lambda/runtime/parser/lambda_parser.c`). That made `type T = "a" | "b" & "c"` admit `"a"`, while the same expression in `let x = ...` denoted `none`; `let r = 5 | 1 to 3` also failed at run time. **S10.1.1v5** adopts the reference grammar and type-pattern order, `to` > `&` > `!` > `|`, left-associative. The C parser now has separate binding powers, so both contexts group the first example as `"a" | ("b" & "c")`, and the range expression as `5 | (1 to 3)`. The previous reproducers have not yet been rerun.

<a id="lr03-17"></a>**LR03-17 · A repeated key in a map literal keeps both entries; a write updates the first, a read takes the last · RESOLVED 2026-11-12**

**Resolution:** S2.3.1v2 / S16.8.9v2 already resolve the policy and the implementation is present: repeated explicit names report E242; computed/spread collisions keep one field, last value and first insertion position. The existing negative duplicate-name and positive collision fixtures pass in the complete baseline. The original program is now rejected before its divergent read/write behavior can arise. No duplicate-key policy changes in this pass. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
```
pn main() {
    var d = {a: 1, a: 2, b: 3}
    d.a = 5
    print([d.a, len(d)])   // [2, 3] on both tiers
    print(d)               // {a: 5, a: 2, b: 3}
}
```
Reads resolve a repeated key to its last entry (`_map_get_keyed`, the checker's member oracle, fixture `map_duplicate_key_lookup.ls`), but `fn_map_set` updates the first matching entry, so a write is invisible to the next read. `len`, printing and iteration all count both entries. The runtime comment beside the spread walk assumes map keys are unique except through a spread. No S# ruling covers a repeated literal key: collapsing it at construction (one key, first position, last value) and rejecting it are both open. The tiers agree since [LR07-25](<Lambda_Issue_Ledger (fixed).md#lr07-25>).

<a id="lr07-29"></a>**LR07-29 · Negative fixtures report different diagnostics per tier · FIXED 2026-11-12**

**Resolution:** S7.4.4 diagnostics now share source-level parameter names and rich non-callable errors. Failed optimized record construction reuses evaluated operands for the complete declaration boundary and validator field path; a side-effect counter proves producers run once. Speculative imported parsing defers printing to the importing execution. All ten current original cases have identical diagnostic lines and exits on interp/AUTO/JIT; new native controls exercise the runtime paths that some old fixtures now fail to reach because of earlier frontend checks. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
Of the 159 negative fixtures, 11 fail differently on the two tiers. All of them fail on both tiers except `stack_overflow.ls` ([LR10-11](<Lambda_Issue_Ledger (fixed).md#lr10-11>)).
- **Different boundary names for the same E201.** "argument 1 of _takes3_317" (T0) against "typed array call argument" (JIT) in `array_count_resized_binding`; "typed array element assignment" against "typed array representation fallback" in `nullable_array_reject_null` and `type_enforcement_array_write`; "argument 1 of" against "parameter 'value' of" in `type_enforce_static_float_to_int_parameter`; a declaration-level check (`validator at .cells`) against a field-level one in `typed_literal_required_array_null` and `typed_literal_required_dynamic_null`.
- **Calling a non-function.** T0 prints only "Error: Script execution failed"; the JIT prints `error[E212]: fn_call2: cannot call non-function value` (`test_call_nonfunc`, `test_deep_call_stack`, `sysfunc_shadow_not_callable`).
- **An imported module's parse error is printed twice by T0** (`import_parse_error_driver`).

Both tiers also leak internal names: `_takes3_317`, `fn_call2`, "representation fallback". The negative gtests check only an exit status and a substring, and no harness compares these fixtures' `.txt` files, which have drifted (`Error[E201]` against `error[E201]`).

<a id="lr07-57"></a>**LR07-57 · MVP MIR-shape assertions disagree with current emission · RESOLVED 2026-11-12**

**Resolution:** Current MVP emission checks pass with their assertions intact. The registered Python emission selection and complete GTest emission controller are green, alongside semantic goldens and GC controls (D8.6.1, D6.3). No assertion or cost budget was weakened in this pass; the historical failures predate already-landed MVP repairs. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
`test_implicit_tail_and_split_observations` expects `lambda_map_set_checked` in
`updated_box`; `test_guarded_recursive_arrays` expects generic `fn_index` and
checked-array-store calls in the guarded `place_queen` fallback. The selected
calls do not appear in current MIR. Both assertions fail identically on the
saved pre-cleanup executable (SHA256
`21884b40fcb5392a1747838d91e27628064afb1599a9c1a998f3d95308ff903b`) and the
helper-retirement release. The expected helpers remain implemented/registered;
these are not unresolved deleted imports. Whether each oracle should follow
newer lowering or exposes an optimization defect remains unconfirmed
(D4.3.1, D7.3.1–D7.3.3). Do not weaken the assertions without tracing the
relevant guarded path and checking its semantic fallback.

Reproduce with `LAMBDA_TEST_EXE=<candidate> python3 -m unittest test_lambda_mir_mvp.LambdaMirMvpTests.test_implicit_tail_and_split_observations test_lambda_mir_mvp.LambdaMirMvpTests.test_guarded_recursive_arrays`
from `test/benchmark`. Evidence: `temp/mvp_helper_retirement/tco-final-units.log`
and `tco-oracle-control-2.log`; the saved pre-cleanup executable is
`previous-root.exe` in that directory. This does not block dead-helper removal.

The optimization-coverage audit at `cf0caf5c7` runs all 56 Python methods that
inspect MVP MIR against the installed debug CLI (identity below, LR07-60).
**47 pass and nine fail.** Besides the two original methods, failures are
`test_immutable_indirect_keys`, `test_propagation_outcomes`,
`test_batch_record_and_decimal_paths`, `test_fallible_inline_and_bool_count`,
`test_nullable_numeric_cast_emission`, `test_modular_array_update` and
`test_single_use_string_constructor`. These fail structural assertions; where
semantic/GC checks precede the assertion, they complete successfully. Later
assertions in the failed method are not qualified. Whether each mismatch is
a stale oracle or a missed optimization remains unconfirmed. Source lines,
assertions and raw MIR are preserved in
`temp/mvp_optimization_coverage/python-emission.log`; the complete review is
`coverage-report.md` there. No assertion is changed or skipped.

<a id="lr07-58"></a>**LR07-58 · MVP rejects the u32 regression fixture during representation conversion · RESOLVED 2026-11-12**

**Resolution:** The unchanged u32 fixture matches its golden on interp/AUTO/JIT and under normal, forced/poisoned and seeded/poisoned GC (D4.3.1). It was already repaired on the starting checkout; this pass qualifies and reconciles the stale entry rather than changing its workload or expected output. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
`test/lambda/mvp/mir_mvp_u32.ls:10:23` fails with E501:
`unsupported representation conversion in mvp_6_main: any (0) from 1 to 8`.
The failure reproduces on the helper-retirement release and the saved
pre-cleanup executable (SHA256
`21884b40fcb5392a1747838d91e27628064afb1599a9c1a998f3d95308ff903b`), under
normal, forced/poisoned and seeded GC, for both default and explicit MVP.
This is a compiler admission/lowering failure, not a missing runtime import;
its cause is not established. Retain the fixture and golden (D4.3.1, D8.2.5).

Reproduce with `LAMBDA_EXEC_BACKEND=jit ./lambda.exe run test/lambda/mvp/mir_mvp_u32.ls`.
Evidence: `temp/mvp_helper_retirement/affected-goldens.log` and
`affected-goldens-control.log`. This predates and does not block dead-helper
retirement. The encompassing `test_benchmark_expansion_semantics` reports eight
subcase failures from this single fixture.

<a id="lr07-60"></a>**LR07-60 · MIR optimization gates are not fully migrated to MVP · RESOLVED 2026-11-12**

**Resolution:** Current registered MVP emission, optimization, size/frame and GC gates pass without oracle or budget relaxation (D8.6.1, D6.3). The implementation record separates the registered selection from the complete Python aggregate and debug from release qualification; the older failed configurations remain historical evidence rather than current failures. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
At clean `cf0caf5c7`, private test controllers built from current source run
against the installed debug `lambda.exe`, SHA256
`c6f6766f9e28aacec482d5762b90a4b22be885c21f2ee1eddf37b053a385a3aa`.
The engine is not rebuilt for this read-only audit. Lambda emission fixtures
pass **2/279**, Lambda size ratchets **0/12**, optimization contracts **31/55**
(mixed T0/JS/JIT population), and selected MVP Python emission methods **47/56**.
Authority: D8.6.1 (optimization regression checks), D6.3 (precise-root safety).

Of 277 emission failures, 270 first fail because the sidecar selects a retired
`_<name>_#` function, while the artifact contains `mvp_<id>_<name>`; the matcher
in `test/test_mir_check_helpers.hpp:984` substitutes digits only. Five fail
instruction assertions and two fail execution/compilation (LR07-61/LR07-63).
Twenty-three sidecars positively require retired helpers. All 12 Lambda size
probes retain old selectors or budgets: seven selector failures, four budget
failures and the LR07-61 crash. These are not useful MVP regression gates until
their native/fallback intent and costs are reviewed, not merely renamed.

There is also a false-green optimization assertion:
`LambdaOptProfile.MultiSourceParameterAvoidsWrongShapeGuard` passes at
`test/test_lambda_opt_gtest.cpp:903`, although its TSV contains no
`field_attempt` rows. `exec_profile_sum_prefix` returns zero when the retired
`_print_node_`/`_expression_precedence_` prefixes do not exist, satisfying both
ceilings. Require an active instrumentation/body control before crediting zero.
The planned-effect rejection test at line 250 sets
`LAMBDA_TEST_GC_PLAN_CLAIM`, but no MVP/runtime source reads that knob; it exits
0 rather than exercising rejection. MVP still verifies emitted effects at
`mvp_mir.cpp:8725`; the test no longer injects a contradictory plan.

The current 142-method `test/benchmark/test_lambda_mir_mvp.py` is not invoked by
the build configuration, Makefile, `.github` workflows or `utils`. Its benchmark
golden method executes typed `*2.ls` variants only; the manifest verifies both
variants' files exist, not that every untyped kernel is executed. Existing
erased/untyped kernels give selective coverage. Register a bounded MVP unit
selection and review typed/untyped mirror and cost-budget coverage. Do not mask
the failed checks or weaken their semantic controls (S9.1.2–S9.1.3).

Reproduction, exact selectors, raw JSON/logs, passed-family map and controller
hashes: `temp/mvp_optimization_coverage/coverage-report.md` and
`final-summary.json`. No baseline, complete GC sweep or timing campaign ran.
LR07-57/LR07-59 retain the earlier assertion findings; naming failures do not
explain all counter failures or the implementation defects below.


Migration update (2026-11-10): explicit MVP selectors, exact callee checks
independent of ABI prototype suffixes, current helper paths, profiler controls
and new region fixtures are implemented. The missing-counter false pass now
requires real emitted bodies and executed member calls. The planned-effect
claim reaches MVP's verifier and rejects, with successful empty/unmatched-name
controls (D6.3.2). The 57-method Python selection is registered in the normal
Lambda gate and correctly reports failures.

On private release SHA256
`15b99367361d4a2f7482c7ded6f2966cf4958721348afc4a5f70c5f55efd1ac1`,
new fixture/matcher/ABI/parity checks pass 10/10, all 17 Lambda size/frame probes
pass (plus config), optimization contracts pass 46/56, and selected Python
methods pass 54/57. The full emission controller passes 97/294: 87/284 fixture
cases, including all five new fixtures, and 10 other checks. The older 279
fixtures now pass 82 instead of two; 197 contracts still need further MVP path
review or missing-optimization work. These failures are retained, not skipped.
The seven JS budget probe objects remain unchanged; seven selected JS matcher
regressions pass. MVP cost budgets are a reviewed compiler baseline migration,
not a claim that Full emission size was preserved (D8.6.1).

The remaining ten optimization contracts cover the immutable consumer crash,
numeric borrowed-store work, recursive union admission/cache work, string tail
copying/hyphen appends, checked-tail frame reuse, read-only length roots,
nullable packed construction and redundant stable-length loads. Three Python
checks retain missed propagation boxing, conditional modular and string-fusion
contracts. See the checkpoint above and `temp/mvp_emission_test_update/` for
exact reports, reviewed budget deltas, source/binary identities and the remaining
fixture inventory. No baseline or benchmark timing campaign was run.

Follow-up qualification (2026-11-10, base `c2f1d2426` plus the recorded working
diff): 148 of those 197 emission failures are resolved. The final private
release controller passes **530/579**, comprising **235/284** MIR contracts,
**284/284** semantic goldens and 11 other checks. The goldens are now mandatory;
12 formerly absent files are supplied. All 284 also pass under each forced and
seeded poison-GC mode. Named-register sequence matching retries ambiguous
prefixes without leaking bindings or relaxing adjacency. Eight shared JS
capture controls pass. Lambda size/frame ratchets remain 18/18 with unchanged
budgets; optimization contracts remain 46/56 with the same ten failures.
No new whole emission fixture fails. Remaining 49 MIR contracts stay red.

The nullable-scalar conversion, wide-result publication, recursive-array effect
classification and stale nullable/nested/borrowed record proofs are fixed by
root cause. Unannotated record mutation succeeds, snapshots remain unchanged,
and later typed crossings reject invalid data (D3.4.5, S11.4.10). The new record
controls fail on the preceding host and pass on the fixed host. Current release
SHA256 is `cb1fac1e77f2b7ac74163f3be0c0b1734446c9289148deca629a738af11ee8ef`.
See [the follow-up implementation/qualification](impl/Lambda_Impl_MVP_Optimization_Tests.md#remaining-fixture-follow-up-2026-11-10)
and `temp/mvp_fixture_followup/record-identities.json`. The shared executable and
sibling/vendor source remain unchanged; no baseline or timing campaign ran.

Remaining-49 qualification (2026-11-10, base `dced21367`): all 49 retained
emission failures are resolved. Private release SHA256
`6bd984ed27c89b1971094c0878fabfdf0c0074857c932f8a22d0208ff16e860c`
passes **582/582** controller checks: **285/285** emission contracts,
**285/285** semantic goldens and 12 other checks. Both forced/poisoned and
seeded/poisoned GC modes pass all 285 goldens. Lambda size/frame checks pass
18/18 after three reviewed zero-slack budget updates (D8.6.1); shared JS
capture controls pass 8/8. Native lanes, bounds/record proofs, nullable packed
construction, scalarization, private builders and safe self-tail reuse are
implemented rather than accepting generic paths as native witnesses.

Optimization contracts improve to **51/56**, with no new failures. Retained
failures are LR07-62, one checked borrowed numeric store, 213 recursive union
admissions (ceiling below 40), 198 open-union cache hits (required above 200)
and 19,275 hyphen appends (LR07-64). Their assertions remain intact. The current
release implementation and receipts are in
[the remaining-49 checkpoint](impl/Lambda_Impl_MVP_Optimization_Tests.md#remaining-49-contracts-2026-11-10)
and `temp/mvp_remaining49/complete-*.json`. Python aggregate checks were not
rerun; this is unit-only qualification, with no baseline or timing campaign.
The shared executable and sibling/vendor source remain unchanged.

Final-five GTest qualification (2026-11-10, base `b3463551a` plus qualified
diff): optimization contracts now pass **56/56** and the complete emission
controller passes **588/588** (288 emission contracts, 288 goldens, 12 other
checks). Both poison-GC modes pass all 288 goldens and all five repaired
optimization units. The original 582 cases remain present and pass. Lambda
emission/frame ratchets pass 18/18 after one reviewed zero-slack budget update
(D8.6.1). LR07-62 and LR07-64 are resolved on private release SHA256
`104fdc33ddc9cdefd42b39bb52b37b9c118903b417ed001913fd5e921eba9e83`.
The remaining cache unit used an impossible Full-era hit lower bound; it now
pins exact valid-crossing accounting, a 201-admission cap and the existing
four-miss/no-map-cache/malformed-child controls. Other optimization ceilings
remain unchanged. See [implementation/qualification](impl/Lambda_Impl_MVP_Optimization_Tests.md#final-five-optimization-units-2026-11-10)
and `temp/mvp_opt_remaining5/qualified-*.json`. Keep LR07-60 partial for the
unrerun Python aggregate and other unqualified configurations; the GTest
emission/optimization gates are green. No baseline or timing campaign ran.

<a id="lr07-61"></a>**LR07-61 · Native MVP wide-scalar tail-forward fixture traps · RESOLVED 2026-11-12**

**Resolution:** The unchanged wide-scalar tail-forward golden is 5 on the rebuilt debug interpreter and JIT, AUTO, and both poison-GC modes (D6.2.1, D7.4.2). The current emission and size/frame probes pass. This closes the previously unqualified rebuilt-debug residue without changing the already-landed publication repair. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
On the exact installed debug CLI identified in LR07-60,
`LAMBDA_EXEC_BACKEND=jit LAMBDA_MIR_COMPILER=mvp LAMBDA_DISABLE_MIR_CACHE=1
./lambda.exe test/mir/lambda/scalar_home_tail_forward.ls --no-log` terminates
with signal 5 on **3/3 isolated runs**. The same script under `interp` succeeds
3/3. It recursively adds `1i64` and forwards the scalar companion through a tail
edge. It must return normally while respecting result/home lifetime
(D6.2.1, D7.4.2). Both the emission and ratchet probes are blocked. No cause,
owning code defect or regression-introducing commit is established. No vendor
change or workaround is made. Evidence:
`temp/mvp_optimization_coverage/isolated-exit-rechecks.json` and the emission/
ratchet JSON/logs in the same directory. The engine was not rebuilt in this audit.


Qualification correction (2026-11-10): the earlier release check credited
exit zero and a passing size probe, but its value output was malformed.
`runtime_publish_result` retained a transient pending wide Item without resolving
its companion. It now resolves that pair before publication (D6.2.1). The
fixture's new golden requires `5`; native JIT, MIR interpreter and both poison-GC
modes pass on the release identified above. The size/frame ratchet still passes.
The unchanged installed debug executable is not evidence about this fix;
a rebuilt debug host is not qualified here. Keep that residue explicit.
See [implementation/receipts](impl/Lambda_Impl_MVP_Optimization_Tests.md#remaining-fixture-follow-up-2026-11-10)
and `temp/mvp_fixture_followup/record-backend-parity.json`.

<a id="lr07-65"></a>**LR07-65 · T0 snapshots a plain argument after a later argument mutates its owner · FIXED 2026-11-12**

**Resolution:** T0 now captures a plain actual immediately after evaluating it, before later actuals can mutate the owner (S9.1.2, S9.1.3v4). Borrowed words also refresh from their current homes after all actuals, so a later reborrow cannot leave an earlier value stale. The original [3, 9] golden and the new nested-borrow [[7, 3], 2] regression pass on all three tiers and both poison-GC modes. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
The new `test/mir/lambda/mvp_call_ownership.ls` calls
`observe(values, change(values))` with `values = [3]`; `change` writes `9`.
S9.1.3v3 requires the plain argument's snapshot before a later borrow mutation.
The correct final line is `[3, 9]`. The rebuilt release JIT matches that golden
under normal, forced/poisoned and seeded GC; its interpreter prints `[9, 9]`.
The installed debug interpreter has the same mismatch. Both tiers exit zero,
so exit status alone would hide it. The other four new fixture goldens match
the release interpreter. Cause and regression provenance are unconfirmed.

Reproduce: `LAMBDA_EXEC_BACKEND=interp <host> run test/mir/lambda/mvp_call_ownership.ls --no-log`.
Evidence: `temp/mvp_emission_test_update/new-t0-controls.json`,
`new-fixture-probes.json` and `final-python.json`. The release identity is in
the LR07-60 migration update. Keep the expected result and report the T0 defect;
it does not block MVP JIT emission tests (S9.1.2–S9.1.3v3).

<a id="lr07-70"></a>**LR07-70 · Existing JIT/T0 differences block interpreter census refresh · RESOLVED 2026-11-12**

**Resolution:** The five stable JIT differences are repaired by owner-local causes: boxed inline error transport, optional structural-record absence/layout proofs, collecting match tests excluded from closed numeric regions, error-free unary truth classification, and refreshing array witnesses after foreign JS mutation (S1.6, D8.3.1, D2.3.4, D6.3). Unchanged goldens pass on all tiers and GC modes. The final full-corpus census and generated partition receipts are recorded in the implementation record; the concurrent handler case is retained and checked rather than excluded. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
The checked-subscript repair passes all 2,216 interpreter goldens, but
`make interp-sweep ARGS='--jobs 3 --timeout 30'` reports 1,543 matches and six
differences in its 1,549-row corpus. It refuses list regeneration. Five
differences reproduce unchanged on the saved original host present at starting
checkout `8b4fbd521`
(SHA256 `ee2abf8ce1b8d11639ca210a7618b75d89255546d65200666f7a35ecc40b01fe`):

| Fixture under `test/lambda/` | Interpreter | Eager JIT |
|---|---|---|
| `js_array_props_tail_bridge.ls` | golden, final boolean `true` | final boolean `false` |
| `last_defect_receiver.ls` | golden | compile exit 1 |
| `ledger_optional_fields.ls` | golden | signal 11 |
| `proc/interp_var_writeback.ls` | golden | compile exit 1 |
| `proc/proc_fill_bool_inferred_read.ls` | golden | compile exit 1 |

The sixth row, `conc/proc_handler_fault_after_wait.ls`, differs in the bounded
sweep but matches in the subsequent isolated before/after probe; its cause is
unconfirmed. Both probe tiers print `error308` and exit zero in isolation.

Reproduce each stable row with `LAMBDA_EXEC_BACKEND=jit ./lambda.exe <path>`;
use `run <path>` for `proc/` rows. Repeat with `interp`. Evidence:
`temp/sweep_full.tsv`, `temp/interp-e501/sweep.log`, and
`temp/interp-e501/sweep-divergences.json`. Source causes and introducing commits
remain unconfirmed. These differences violate tier parity (S1.6, D8.3.1),
block census regeneration, and do not block the interpreter E501 repair.
The failing oracles and all three generated coverage lists are preserved.

<a id="lr13-4"></a>**LR13-4 · Hard-coded caps with silent truncation · FIXED 2026-11-12**

**Resolution:** Reporting validation traverses all union arms with a growing iterative worklist and formats the entire diagnostic path through one shared growing implementation. The two type-name sites use get_type_name instead of a magic 32 bound. Native regressions cover 65 union arms in reporting/fast modes and 160 path components; actual current TypeIds were already below 32. No arm or root segment is silently dropped (S10.1.1v5, S7.4.4). See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
`MAX_UNION_TYPES = 32` silently drops members of larger unions
(`validate_pattern.cpp:478`–`482`); the reporting path array is `[100]`
(`error_reporting.cpp`); `type_info[]` is assumed size 32 so any `TypeId ≥ 32`
renders `"unknown"` (`validate_helpers.cpp`).

<a id="lr13-7"></a>**LR13-7 · `printf`/emoji output in production paths · RESOLVED 2026-11-12**

**Resolution:** CLI progress/debug output now uses log_debug with a validator-cli prefix; requested reports, usage and actionable CLI errors remain visible. The no-log regression retains the report and suppresses debug progress. Canonical present-null and zero actuals already differed from absent actual metadata, so both are covered without an unnecessary representation change (S7.4.4). The original count of printf calls conflated user-facing output with debugging. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
Contrary to CLAUDE.md rule 4, `ast_validate.cpp` has 59 direct `printf` calls
and `error_reporting.cpp` 6, writing to stdout with emoji rather than through
`log_*`. Also `error->actual.item` truthiness treats a `0`/null actual as
"absent", which can misreport a legitimately-null value.

<a id="lr13-8"></a>**LR13-8 · Repeated successful validation of an unproven union member · FIXED 2026-11-12**

**Resolution:** The bounded per-heap cache now records failed representation proofs and, after successful deep validation, can retain a separate semantic certificate for an immutable shared shape whose complete scalar-field domains fit a trusted union arm (D4.2.3-D4.2.6, S11.4.1v5, S11.4.10). It never sets a physical verified_contract or claims member offsets. Retagging transitions to another shape; private, nominal, JS-meta, nested-erased and value-dependent cases keep real validation. The new stable foreign-map control records 39 semantic reuse hits and five deep checks, and rejects both a scalar-kind mutation and a same-kind literal-predicate mutation while preserving the old snapshot. This closes the stated stable-shape/negative-proof residue, not a claim that every dynamic schema check can be elided. See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
*Resolved portion:* Tune27 removed the measured hot-path regression. A plain
unary `T[]` crossing now certifies its admitted carrier instead of re-walking
the whole array; a map whose trusted layout proves a union arm returns through
`runtime_union_map_rep_proves_cached` (`lambda-eval.cpp:10693`–`:10728`). The
current release evidence reports 6,615,034 cache hits from 6,615,040
`prettier_ast` union admissions, and the accepted-path validator cost is gone
from the former hot rows. `tune27_array_contract_union.ls` passes on interpreter,
auto, and eager JIT.

*Residue:* the memo records `MAP_CONTRACT_UNION_MEMBER_PROVEN` only. When a
dynamic/foreign map has no physical-layout proof but the schema validator still
accepts it, `runtime_union_map_rep_proves_cached` returns false without
recording that result; `runtime_type_admit_value` then reaches
`lambda_type_matches` (`:10842`), which invokes
`runtime_validate_value_against_type` (`:1665`). The first deep validation is
required by **D4.2.3**; subsequent crossings of that unchanged accepted value
still revalidate it. **S11.4.1v3** permits reuse, and **D4.2.5** defines the
physical-proof condition. The remaining work is a sound negative-proof or
post-validation certificate for stable untrusted shapes, with invalidation on
shape transition. [Tune27 M1/T27-1](impl/Lambda_Impl_Tune27 (done).md) records
why this residue was not measurable on the frozen benchmark rows.

<a id="lr07-53"></a>**LR07-53 · Full MIR loses a nonnumeric recursive array replacement · OBSOLETE 2026-11-12**

**Resolution:** Full MIR is retired and its production selector is rejected; current eager JIT uses MVP. These reports describe the removed emitter. Their original failures and provenance are preserved below; no Full correctness claim is made. Current immutable goldens remain active for the supported T1 compiler and pass the aggregate emission/GC gates (S1.6, D8.3.1). See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
Reproduced 2026-11-09 at `14f48f209` plus the MVP parity changes, using
the frozen release `temp/mvp_untyped_tuning_20261109/starting-release.exe`
(SHA256 `e45cec36fef54f4ebb1d2833fbde9d99dbc79f4c8b6be926630025f5cfb5ad70`).
`LAMBDA_EXEC_BACKEND=jit LAMBDA_MIR_COMPILER=production <exe> run
test/lambda/mvp/mir_mvp_untyped_snapshots.ls --no-log` prints `[0, [99]]`
for the recursive string replacement; **S9.1.2 / S12.2.1v3 / D4.3.1** require
`["changed", [99]]`. MVP returns the required result. Full fails identically
under normal, forced and seeded GC; the input array snapshot stays unchanged.
`mir_param_scalar_snapshot` / `mir_confined_scalar_snapshot` are relevant
source anchors; the exact Full codegen cause is not yet confirmed. This does
not block MVP tuning or its benchmark comparisons. The permanent golden is
unchanged to keep the Full failure visible. Evidence:
`temp/mvp_untyped_tuning_20261109/p6-focused-units.log`; implementation context:
[MVP tuning checkpoint](impl/Lambda_Impl_MIR_MVP_Language_Parity_and_Untyped.md#1091-untyped-release-tuning-2026-11-09).

Additional reproduction, 2026-11-09 at `84f18b39b`: an inferred local
`var values = fill(2, 0)` passed to `pn replace_owner(var values) {
values = ["changed"] }` remains `[0, 0]` in Full MIR; MVP publishes
`["changed"]` as required by **S9.1.3v2 / S12.2.1v3 / D4.3.1**. This case is
nonrecursive, so the defect is broader than the original recursive example;
whether the internal cause is identical remains unconfirmed. The permanent
fixture/golden is `test/lambda/mvp/mir_mvp_inferred_primitive_loops.ls`.
Frozen P26 release SHA256
`39edeb116459fadca1ed71b97461c96a86ef4714a8ea331bdb4227d8d0d19ef7`
reproduces the difference before this continuation's changes, and P29 Full
has the same result. Evidence: `temp/mvp_untyped_tuning_p27/` files
`mir_mvp_inferred_primitive_loops-p26-production.log` and the corresponding
MVP/P29 logs. The expected result remains unchanged. This does not block MVP
tuning or benchmark comparison.

<a id="lr07-54"></a>**LR07-54 · Full MIR accepts a projected string as a writable map · OBSOLETE 2026-11-12**

**Resolution:** Full MIR is retired and its production selector is rejected; current eager JIT uses MVP. These reports describe the removed emitter. Their original failures and provenance are preserved below; no Full correctness claim is made. Current immutable goldens remain active for the supported T1 compiler and pass the aggregate emission/GC gates (S1.6, D8.3.1). See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
Reproduced 2026-11-09 at `84f18b39b`, on both frozen P26 Full (SHA256
`39edeb116459fadca1ed71b97461c96a86ef4714a8ea331bdb4227d8d0d19ef7`)
and current P81 Full. Run `LAMBDA_EXEC_BACKEND=jit
LAMBDA_MIR_COMPILER=production <exe> run
test/lambda/mvp/mir_mvp_inferred_record_paths.ls --no-log`. For
`{children: ["0123456789abcdefg"]}`, `owner.children[0].value = 3`
returns a normal result, so the fifth printed line is `false` instead of
the golden's `true`. Invalid writes must return Error (**S7.1.3v3 /
D4.3.1**). P81 Full fails under normal, forced and seeded GC; MVP passes
all three modes. A lost Item tag in the inferred projection path is a
suspected cause, not yet confirmed in Full. Evidence:
`temp/mvp_untyped_tuning_goal/p81-fixture-full-control.json` and
`p81-corrected-fixture-units-2.log`. This does not block MVP tuning. The
MVP fixture and its Error oracle are retained unchanged; Full correctness
is not claimed for this case.

Additional reproduction, 2026-11-10 on frozen P26 and P86 Full:
`test/lambda/mvp/mir_mvp_nested_primitive_stores.ls` preserves the rows on
negative/NaN/fractional keys and a non-container child, but reports normal
results instead of Errors on its last two lines. MVP passes the unchanged
golden under normal/forced/seeded GC. Evidence:
`temp/mvp_untyped_tuning_goal/p86-nested-full-control.log` and
`p86-focused-units-2.log`. Whether the rejected indexed-store outcome has
the same cause as the original projected-map defect is unconfirmed
(**S7.1.3v3 / S7.7.3**).

<a id="lr07-55"></a>**LR07-55 · Full MIR replaces the outer borrowed owner on a different-owner recursive edge · OBSOLETE 2026-11-12**

**Resolution:** Full MIR is retired and its production selector is rejected; current eager JIT uses MVP. These reports describe the removed emitter. Their original failures and provenance are preserved below; no Full correctness claim is made. Current immutable goldens remain active for the supported T1 compiler and pass the aggregate emission/GC gates (S1.6, D8.3.1). See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
The same P26/P81 Full controls reproduce this with
`test/lambda/mvp/mir_mvp_borrowed_tail.ls`: `child_tail(tree, 2)` returns 17,
but the unchanged `tree.child.child.value` then reads null. Full prints
`[17, null]`; the required golden is `[17, 17]` (**D5.4.6 / S9.1.3v2 /
S12.2.1v3**). MVP retains the outer tree under normal, forced and seeded GC;
Full fails all three. The recursive call passes a local `child` var rather
than the enclosing var parameter. Incorrect borrow-home forwarding or
publication is suspected; an identical cause to LR07-53 is unconfirmed.
Evidence and frozen P26 SHA are as in LR07-54. This does not block MVP
tuning. The immutable golden remains the MVP acceptance oracle, and Full's
observed failure remains recorded separately.

<a id="lr07-56"></a>**LR07-56 · Full MIR plain argument observes a later argument's write · OBSOLETE 2026-11-12**

**Resolution:** Full MIR is retired and its production selector is rejected; current eager JIT uses MVP. These reports describe the removed emitter. Their original failures and provenance are preserved below; no Full correctness claim is made. Current immutable goldens remain active for the supported T1 compiler and pass the aggregate emission/GC gates (S1.6, D8.3.1). See [implementation and qualification](<impl/Lambda_Impl_Ledger_Ruled_Followup (done).md>).

**Original report and earlier qualification (retained):**
Reproduced 2026-11-10 on frozen P26 Full (SHA256
`39edeb116459fadca1ed71b97461c96a86ef4714a8ea331bdb4227d8d0d19ef7`)
and current P92 Full. Run `LAMBDA_EXEC_BACKEND=jit
LAMBDA_MIR_COMPILER=production <exe> run
test/lambda/mvp/mir_mvp_projection_call_snapshots.ls --no-log`. The last
call, `earlier(owner, change(owner))`, must keep the first plain argument's
40-valued snapshot while the second argument writes 60 to the caller's
owner (**S9.1.2 / S9.1.3v3**). Full prints `[60, 60]`; the unchanged golden
requires `[40, 60]`. The first four projection/whole-root/local-write/alias
cases pass both compilers. P92 MVP passes all five under normal, forced and
seeded GC. The Full call-site capture/evaluation-order interaction is a
suspected cause, not yet confirmed. Evidence:
`temp/mvp_untyped_tuning_goal/p92-projection-full-control.log` and
`p92-focused-units-2.log`. This does not block MVP tuning. The permanent
MVP oracle is retained; no Full correctness pass is claimed.

## Bonjour resolution can starve enrolled peer discovery — 2026-11-13


<a id="lr02-39"></a>**LR02-39 · Unrelated unresolved Bonjour entries consume the finite discovery window · RESOLVED 2026-11-13**

**Observed:** `e5d5e848e` plus LAN event work registered two new peer services
successfully, but `lambda.io.discovery.browse(1000)` repeatedly returned no
resolved rows. The OS `dns-sd -B _lambda-sync._tcp local.` diagnostic listed
both peers and two unrelated instances. Resolving the first unrelated instance
with `dns-sd -L` did not complete; it must not prevent discovering the peers.
The independent-process gate timed out at initial inventory exchange.

**Cause:** `pn_io_discovery_browse` resolves an unfiltered service list in order,
giving each candidate the entire remaining deadline. One stale/unresolvable
instance can consume the resolution half of every browse attempt. Script-side
member filtering happens after resolution, too late to avoid starvation.

**Resolution:** filter expected names or pairing prefixes before native
resolution and share the remaining time among matching candidates. Preserve
the overall finite budget, bounded native rows and authenticated peer checks
(D9.3.4, D11.1.2). Evidence: `temp/sync-lan-events/final-lan-auto.log`,
`discovery-raw.log`; implementation: [LAN event plan](<impl/Lambda_Impl_Sync_LAN_Events (done).md>).

**Verification:** the six-assertion `sync_discovery_filter` fixture passes on
AUTO/interpreter/JIT. Exact-name discovery finds enrolled peers in the original
stale-service environment; initial exchange and three-peer fan-out pass. No
unrelated service registration was removed. See the linked implementation record
for final source/binary identities and the native qualification scope.


## Binary ByteStorage bytes are invisible to GC allocation pressure — 2026-11-17

<a id="sync-binary-pressure"></a>

**Status:** FIXED (2026-11-17). Authority:
**D5.1.3**, **D5.2.1**, **D5.3.1** (allocation ownership and collection).

`heap_binary_from_bytes()` allocates a native `ByteStorage` body, but
`heap_binary_from_storage()` only adds the small descriptor to the GC heap.
These paths do not charge backing bytes to external allocation pressure.
Finalization frees the body, but dead binaries can accumulate without triggering
a collection. Repeatedly concatenate a retained 1 MiB binary with itself and
hash each result, retaining only the last digest: 1 versus 128 iterations takes
31.7 versus 289.8 MiB peak RSS, with **zero GC collections in both runs** and
`external_peak=0`. The container allocation peak rises to 256.1 MiB. Large-file
streaming therefore does not bound pending dead-buffer memory. Account each
physical backing allocation once, with precisely rooted preflight and correct
shared-view release; do not charge each alias independently.
Evidence: `temp/sync-memory-diagnosis/{_binary_pressure.ls,binary-pressure.json}`;
[full diagnosis](impl/Lambda_Impl_Sync_Memory_Diagnosis.md).

Follow-up closes the finalization question: OS heap inspection falls from
271,170,000 to 4,848,208 allocated bytes after an explicit collection, but
252 MiB remains resident in empty malloc regions. Finalizers release the dead
storage; early pressure is needed to prevent the burst and cached high water.
[Detailed evidence](impl/Lambda_Impl_Sync_Memory_Diagnosis.md#5-reclamation-and-os-residency-are-separate).

**Resolution:** Physical backing leases now charge each heap admission once, before allocation at precisely rooted collection boundaries; aliases share the charge. Cross-thread release and heap teardown disarm the lease safely. The 128- and 1,024-body 2 MiB release reproducers both peak near 33.5 MiB, versus 288.4 MiB for the former before the fix. See [implementation and qualification](impl/Lambda_Impl_Sync_Memory_Tuning.md#implementation-and-qualification--2026-11-17).


## Release build calls undeclared DOM document URL resolver — 2026-11-17

<a id="sync-release-resolver"></a>

**Status:** FIXED (2026-11-17). Authority:
**D9.1.1v4** (owner build boundary).

`make build-release-compile` reaches `lambda/dom/dom.cpp`, then fails at the two
calls to undeclared `dom_document_resolve_url` (lines 1769 and 6140 in this tree).
The second call also produces an `Item` to `Url*` conversion diagnostic from the
suggested alternative name. No DOM source or sibling source was changed in the
investigation. The existing release host is preserved. Build evidence:
`temp/sync-memory-diagnosis/build.log`, `temp/build_split-runtime.log`.

**Resolution:** Input exports the missing resource-base resolver and preserves the document URL carrier. Lambda uses the extracted source-identity API for inert templates. Normal and CLI release builds pass; 24 Input native cases pass. Input owner record: LI-072. The independent Radiant loader URL mutation is RI-107. See [implementation and qualification](impl/Lambda_Impl_Sync_Memory_Tuning.md#implementation-and-qualification--2026-11-17).


## Runtime format result accumulates in the heap-lifetime pool — 2026-11-17

<a id="sync-format-owner"></a>

**Status:** FIXED (2026-11-17). Authority: **D5.1.5**
(destination lifetime), **D5.2.5** (owner cleanup).

`fn_format2()` calls `format_data_with_json_options()` with
`context->heap->pool`, then copies its returned String into the GC heap. The
pool copy and builder allocation remain until runtime teardown. Repeatedly
formatting and discarding 64 one-MiB ASCII JSON strings retains **80 MiB of live
pool allocations** inside **160.75 MiB reserved capacity**, despite eight
automatic collections and a subsequent explicit collection. The hash result
still matches an independent quoted-source expectation. In 80 MiB cloud
publication, formatter counters account for **53.91 of 56.11 MiB** live runtime
pool bytes; unchanged sync continues to add formatted results.
Use the existing scoped formatter owner at the native return boundary, preserving
rooted source/options and the lifetime through the GC copy. Do not free only the
published GC string or change per-format wire semantics.
[Evidence](impl/Lambda_Impl_Sync_Memory_Diagnosis.md#1-formatting-retains-a-second-result-outside-the-gc),
[proposed P1](impl/Lambda_Impl_Sync_Memory_Tuning.md#p1--release-formatter-output-ownership-promptly).

**Resolution:** The result formatter uses a scoped temporary pool held through the rooted GC copy. Sixty-four discarded 1 MiB formatted results add zero retained runtime-pool bytes; normal release peak falls from 110 MiB to about 45.7 MiB. See [implementation and qualification](impl/Lambda_Impl_Sync_Memory_Tuning.md#implementation-and-qualification--2026-11-17).


## GC capacity telemetry omits retained regions — 2026-11-17

<a id="sync-gc-capacity"></a>

**Status:** FIXED (2026-11-17). Authority:
**D5.2.1**, **D5.2.4**, **D5.3.1** (attribution and non-moving regions).

`mem_factory_rt.cpp::heap_stat_fn()` assigns `gc->total_allocated` to both
reserved and used bytes. This does not describe the committed object bump/slab
regions or either data zone. A precise-root collection after repeated 80 MiB
sync leaves about **2.28 MiB occupied** in **192.8 MiB committed GC regions**;
context telemetry reports only the object allocation counter. Object regions
and nursery overflow capacity remain retained. Correct attribution first, then
reclaim wholly empty regions with free-list/range/page-index cleanup while
preserving live object addresses. The collector capacity policy and report must
not confuse OS reservation, commitment, occupancy and native external storage.
[Evidence and proposal](impl/Lambda_Impl_Sync_Memory_Tuning.md).

**Resolution:** Telemetry now distinguishes reserved, committed and used bytes. Collections release dead object regions and surplus data capacity, repairing free lists/ranges/caches first and preserving live object addresses. Fresh zero-backed VM regions avoid whole-extent prefaulting clears. The retained-host 5/25-round gate holds committed GC capacity at 16.23 MiB; overall OS footprint budgets are qualified separately. See [implementation and qualification](impl/Lambda_Impl_Sync_Memory_Tuning.md#implementation-and-qualification--2026-11-17).


## Runtime-only CLI markup sources fail the current declaration boundary — 2026-11-17

<a id="sync-cli-owner-build"></a>

**Status:** FIXED (2026-11-17). Authority:
**D9.1.1v4** (Input owner/build boundary).

`make build-cli` fails while compiling Input-owned markup block sources,
including `block_asciidoc.cpp` and `block_document.cpp`: `list_push` is undeclared
and the compiler suggests `list_push_io`. The CLI manifest/API declaration
boundary needs root-cause repair through the relevant owner. No macro alias,
sibling source patch or masked build success was added. Evidence:
`temp/sync-memory-detail/build-cli.log`, `temp/build_lambda-cli.log`.

**Resolution:** CLI file rules select the existing static-value contract for Input-owned sources only; the generator preserves scoped variant rules. Shared core directory resolution includes the Input implementation rather than only Lambda compatibility headers. Clean CLI release and parser/codec smoke checks pass; generator regressions pass. See [implementation and qualification](impl/Lambda_Impl_Sync_Memory_Tuning.md#implementation-and-qualification--2026-11-17).


<a id="batch-compiler-timing-analysis-field"></a>

## Batch compiler timing reader rejects the emitted analysis field — 2026-11-17

**Status:** FIXED 2026-11-17; found during sync-test latency attribution on `e1b1ac324`.
**Authority:** D5.2.4 (diagnostic attribution).

`test/test_lambda_helpers.hpp::parse_lambda_timing_line` expects `mir_lower_us`
immediately after `index_us`, but `lambda/main.cpp` emits `analysis_us` between
them. Its `sscanf` matches only six fields and returns false because ten are
required. With compiler timing enabled, valid records are therefore omitted from
the test's compiler timing metadata. The ordinary per-script elapsed measurements
remain valid; this does not explain the 20-second burst test.

A direct libc `sscanf` reproduction against a real release-emitted record is in
`temp/sync-test-latency/timing-parser-repro.json`. Repair the parser against the
current record, retain intentional compatibility with older schema-1 fields,
and cover the actual emitted spelling with a focused regression. Sync profiling
uses the independent phase TSV and native samples; it does not treat the missing
helper record as zero compiler work. See [analysis](impl/Lambda_Impl_Sync_Test_Performance.md).

**Resolution:** named-field schema-1 parsing accepts current/legacy records and optional columns, and rejects missing, duplicate, malformed and overflowing fields without partial publication. Both native regressions pass; the actual batch harness captures nonzero analysis columns from three passing sync cases. See `temp/sync-test-performance-impl/{timing-reader.log,timing-capture.tsv,baseline-reruns.log}`.



<a id="duplicate-document-resource-base"></a>

## Duplicate document resource-base resolver blocks release LTO — 2026-11-17

**Status:** FIXED 2026-11-17 in the pending sync-test performance changes. **Authority:**
D9.1.1v4 (Input ownership boundary), D9.1.3v2 (document clients).

On `ae76dbf6d` with the current Input checkout, the full release link reports
`dom_document_resolve_url(DomDocument*)` multiply defined by Lambda's `dom.o`
and Input's `dom_element.cpp.o`. Lambda retained a selector-based duplicate of
the extracted Input API. The Lambda definition/forward declaration are removed;
base-URI and XHR callers share Input's template/namespace-aware resolver. No
sibling/vendor source changes were needed. Fresh full release linking succeeds.
See [implementation and qualification](impl/Lambda_Impl_Sync_Test_Performance.md#implementation--2026-11-17).

**Verification:** full release link passes; all 201 Radiant document cases pass in the full baseline. No sibling implementation or vendor code was edited.

# Resolved runtime and integration findings

<a id="lr12-71"></a>

## LR12-71 — The viewer image prepass enters an uninitialized JavaScript realm

**Fixed 2026-11-23.** On `3b23b87dc`, the load pass for documents without
executable JavaScript called the scripted image completion queue. Nine
replays exited 139 when that queue tried to allocate a callback without a
JavaScript Input. The prepass also cached GIF and Lottie surfaces before
their scheduler existed and held live local navigation until a remote image
finished downloading (D6.4.1 / D9.5.6v2).

Live script-free documents leave image completion to the viewer. Static
captures wait for the selected eager network images through native resource
discovery, and layout registers image animations with the presentation
scheduler (D9.1.3v2 / D10.1.7). The 11 affected replays and the Radiant
baseline pass. All 48 focused loading and animation controls pass, as do
two local static capture probes for delayed eager and lazy images.
Evidence is in `temp/view-test-regressions/`.

<a id="cssom-style-notification-lifetime"></a>

## CSSOM style notification lifetime — fixed 2026-11-23

[JS13-L64](jube/JS_Issue_Ledger.md#js13-l64) retains old style bytes while
CSSOM replaces synthetic attribute storage and then notifies selector and
observer consumers (**D5.5.1 / D8.4.4 / D9.5.6v2**). It reuses the existing
attribute snapshot helper. All 32 focused style/relational controls pass;
the three new controls also passed before the source-proven lifetime repair.
No page clearance or baseline rerun is claimed for this independent fix.

<a id="normal-document-startup-admission"></a>

## Normal document startup admission — fixed 2026-11-23

Further review on the same qualified release clears **Agiloft and Overflow**:
the startup cover disappears and the previously absent navigation returns.
Current Chromium checks support both; Agiloft still takes 100.8 seconds to
capture. Inventory is **100 high, zero critical, 967 low**. Aircall's empty
application DOM is directly confirmed, but its cause remains unisolated.
No new production patch or baseline repetition is claimed for this extension.

[JS13-L63](jube/JS_Issue_Ledger.md#js13-l63) scopes the default 128 KiB
async/defer limit to the existing static-view profile (**D8.4.4 / D9.5.6v2**).
Normal loads retain the existing 5 MiB external/20 MiB aggregate limits;
explicit overrides still apply to both profiles. Payload's document and
WeTransfer's main content return. Aircall's consent panel returns, but its
empty application root keeps it high. Dayos still retains its loading cover.
All 89 focused controls and the 630-case dynamic layout baseline pass. The
1000ms capture frame is unchanged (**D10.1.7**). This is an admission-profile
fix, with remaining runtime compatibility unqualified for other large pages.

<a id="class-mutation-invalidation-lifetime"></a>

## Class mutation invalidation and old-value lifetime — fixed 2026-11-23

[JS13-L61](jube/JS_Issue_Ledger.md#js13-l61) retains local cascade when actual
relational class/attribute matches stay unchanged, reusing input/native
matching and preserving history and shadow guards (**D8.4.4 / D9.5.6v2 /
D9.1.1v4 / D9.1.3v2**). [JS13-L62](jube/JS_Issue_Ledger.md#js13-l62) retains
replaced class bytes through mutation notification and restores observer old
values (**D5.5.1**). All 29 focused render checks and the input class-cache
projection unit pass. The three reduced class/observer controls fail on the
prior release. Swag still times out on the first candidate; no canonical page
is cleared. Baselines are not repeated for this focused repair.

<a id="css-dependency-overinvalidation"></a>

## CSS dependency overinvalidation — fixed 2026-11-23

[JS13-L59](jube/JS_Issue_Ledger.md#js13-l59) compares style-attribute predicate
results before forcing global cascade, reusing input/native helpers
(**D9.1.1v4 / D9.1.3v2**). [JS13-L60](jube/JS_Issue_Ledger.md#js13-l60)
preserves the inserted-subtree proof after earlier detached setup; connected
and later edits and removal history remain guarded (**D8.4.4 / D9.5.6v2 /
D5.5.1**). All 39 focused render controls, six input tests and 630 dynamic
layout baseline cases pass. Swag still times out; capture timing and budgets
remain unchanged (**D10.1.7**).

<a id="nested-browser-timer-scheduling"></a>

## Nested browser timer scheduling — fixed 2026-11-23

[JS13-L58](jube/JS_Issue_Ledger.md#js13-l58) adds the missing HTML task-nesting
delay to browser timeouts, intervals and mixed chains (**D8.4.4 / D9.5.6v2**).
Focused tests cover the 4ms threshold, cancellation, microtask boundaries,
Node behavior and runtime isolation. Capture timing remains unchanged
(**D10.1.7**); online impact requires a separate page capture.

<a id="script-free-document-image-completion"></a>

## Script-free document image completion — fixed 2026-11-23

[JS13-L57](jube/JS_Issue_Ledger.md#js13-l57) reuses the ordinary load boundary
for pages without executable scripts, including declined document budgets.
Native eager/lazy request records no longer depend on a JS realm. The wait
uses the native load-blocker predicate and retains existing deadlines and
virtual time (**D8.4.4 / D9.5.6v2 / D10.1.7**). Seven focused PNG controls
and 17 existing load-boundary cases pass. Azure's body is close in the current
diagnostic, but its client-created navigation remains absent; no high review
is cleared by that partial result.

<a id="computed-custom-property-serialization-lifetime"></a>

## Computed custom-property serialization lifetime — fixed 2026-11-23

[JS13-L56](jube/JS_Issue_Ledger.md#js13-l56) fixes temporary formatter
allocations retained by each computed custom-property read. Both property
branches now release their serialization pool after copying the JS value
(**D5.5.1 / D8.4.4**). Two focused runtime/native-provider tests pass, including
zero document-pool growth and forced-GC value checks. This is an allocation
repair; the 106 high-severity online reviews remain unchanged.

<a id="isolated-radiant-replay-costs"></a>

## Isolated Radiant replay costs in Lambda — 2026-11-19

Every-allocation GC in the View resource and module tests amplified the work
of queueing scalar leaf objects. The marker now marks leaves directly and
validates alignment before consulting the exact object index (D5.3.1). The
View tests still force collection on each allocation and poison freed memory.
The JS watchdog also wakes at native layout boundaries without waiting for
the next sampling interval (D7.4.3).

The LaTeX replay exposed a quadratic `unique` scan over packed integers.
Homogeneous packed-int inputs now use a membership table with the original
first-occurrence order. Mixed values keep the comparison path (S5.6.1v2).
The interpreter also rules out ineligible compact array literals before
walking their widening dependencies (D8.3.1v3).

<a id="lr12-61"></a>
## LR12-61 — Identical CSS-dependent metadata forces layout again

**Status:** FIXED, 2026-11-18. Shared DOM/host invalidation belongs to Lambda
under **D9.5.6v2**. Attribute text retains its document ownership (**D5.5.1**).

The dependency-aware metadata path rejected any attribute referenced by CSS,
even when a data/aria value was identical to its stored value. Both setAttribute
and dataset therefore dirtied native styles on repeated state publication. Ten
unchanged writes interleaved with geometry reads cause eleven layouts, while
an otherwise identical no-write control needs one.

The helper now checks value identity before asking whether a CSS dependency
requires ordinary invalidation. Namespaced and case-sensitive paths retain their
existing guards. Changed CSS-dependent values still use normal invalidation.
Observer and custom-element delivery is preserved: callbacks can still change
style, and pending reflow prevents metadata publication from consuming that work.
There is no new cache, property exception or timing/admission-budget change.

Five metadata tests and four existing observer startup controls pass. The saved
round85 renderer fails the new identity reduction. Controls retain all ten
MutationObserver old values, changed selector-dependent widths and paint. A
custom-element callback changes width on each identical metadata write; all ten
callbacks and the measured 110–200px widths remain observable through both APIs.
The online qualification is recorded separately; reduced layout counts do not
establish a reliable live-page capture-time improvement.

Evidence: test/online/render_dataset_metadata.test.cjs and
[round86 repair record](../test/online/comparison/repairs.html#round-86).

<a id="lr12-60"></a>
## LR12-60 — Dataset metadata writes force avoidable geometry layouts

**Status:** FIXED, 2026-11-18. The shared DOM/host adapter remains Lambda-owned
under **D9.5.6v2**; metadata and retained attribute text use the existing document
ownership under **D5.5.1**.

The dataset setter wrote directly through the general attribute path, bypassing
`dom_set_non_style_metadata`, which `setAttribute` already uses. Unrelated
application metadata consequently dirtied native styles and forced layout on
following geometry reads. Ten identical or changed writes cause eleven layouts
through dataset, compared with one through setAttribute. Both APIs still queue
ten MutationObserver records, including correct old values.

The dataset setter now uses the same dependency-aware helper. It retains normal
invalidation when selectors or computed values depend on the data attribute,
and retains observer/custom-element delivery for metadata. There is no new
cache heuristic, selector exception, source budget or timing change.

Three focused comparisons cover repeated identical metadata, changed metadata
and CSS-dependent values. Each checks observer names/old values, live widths,
paint and actual layout-profile counts against setAttribute. The saved renderer
fails both metadata cases; all three pass after repair. Four existing observer
startup controls also pass. The Dock capture result and bounded qualification
are recorded in the online round85 repair report; this issue does not claim
that every Dock timeout was caused by dataset writes.

Evidence: test/online/render_dataset_metadata.test.cjs and
[round85 repair record](../test/online/comparison/repairs.html#round-85).

<a id="lr12-59"></a>
## LR12-59 — Event dispatch continues after host execution termination

**Status:** FIXED, 2026-11-18. **D7.4.3** requires cooperative interruption and
ordinary frame unwinding; a host CPU-budget termination is not an isolated
application exception. The document binding remains Lambda-owned under
**D9.5.6v2**.

Squarespace's selected-window capture exceeds the parent deadline after logging
roughly 22 MB of repeated load-listener timeout errors. Dispatch correctly
isolates ordinary listener throws, but applied that policy to the sticky host
execution interrupt too. A reduction with one looping load listener and 500
followers logs 501 timeout exceptions before the fix.

Listener invocation and propagation now stop when the existing host interrupt
is pending. Dispatch restores passive/position/path state and returns the
cooperative error after cleanup; a later dispatch immediately returns that same
termination status. Ordinary exceptions still report and allow the next
listener. The reduced timeout and ordinary-exception controls pass on the
release host; the latter paints the following listener's green update. No CPU
or wall-time budget is increased. Squarespace now writes a complete PNG within
the existing parent deadline; its admitted script still reaches the existing
CPU budget and the page remains high. Evidence: temp/online-visual-round83/.

<a id="lr12-58"></a>
## LR12-58 — Selected CSS frames lose effects at loader layout checkpoints

**Status:** FIXED, 2026-11-18. Lambda owns the document/runtime binding at the
native layout seam (**D9.1.1v4 / D9.5.6v2**). Snapshot selection precedes encoding
under **D10.1.7**.

A document with an 80 ms CSS animation and an otherwise idle script still paints
its initial frame after an explicit 250 ms settling window. Width and opacity
reductions fail too. Script-free selection, default initial frames and no-fill
restoration provide controls. Two lifecycle omissions combine: without a script
geometry read, no first layout establishes the CSS timeline before settlement;
subsequent loader checkpoints pass a document argument without temporarily
binding it to the UI context. Native CSS sampling reads that context, so a
finish-triggered reflow restores authored values without the retained effect.
An instrumented release run confirmed that virtual time reached 266.667 ms and
the effect finished at 83.333 ms; lack of clock advancement was not the cause.

Explicit positive-window exports now establish geometry before their ordinary
drain. Initial and pending geometry layouts share one temporary document-binding
helper, restoring the previous UI document after the native call. Existing zero
and unspecified native export frames are preserved. No timer budget or encoding
clock change is introduced. Twenty selected-frame checks, with Chromium pixel
controls, and sixteen capture/comparison checks pass. The saved renderer fails
all three color/width/opacity regressions. Evidence: temp/online-visual-round83/.

<a id="lr12-56"></a>
## LR12-56 — Web Animations excludes a supported shorthand before native parsing

**Status:** FIXED, 2026-11-18. The Lambda DOM adapter owns property admission
(**D9.1.1v4 / D9.5.6v2**); native interpolation belongs to Radiant.

The enumerable-key filter examined the background shorthand's animation type
before invoking the native parser. That type is NONE even when its color
component maps to an implemented track. The adapter now queries the shared
native target normalizer used by RI-128, retaining the authored name/value for
normal dictionary conversion and shorthand parsing. No second property table
or page exception is added. Explicit shorthand and longhand seeks both paint
the Chromium-matched endpoint in the focused loopback tests.

Automatic Web Animations playback is still incomplete, as recorded in the HTML
support matrix. A longhand control reproduces the same unadvanced sample;
the shorthand test therefore uses the supported explicit currentTime seek.
No automatic-playback fix is claimed. The aggregate focused run passes 29
checks; logs are under temp/online-visual-round79/.

<a id="lr12-55"></a>
## LR12-55 — TreeWalker discards NodeFilter and lets cleanup delete all text

**Status:** FIXED, 2026-11-17; the final append-only API, focused regressions,
live capture and curated Radiant milestone are qualified. **Affected owner:** Lambda `lambda/dom/` and its
`radiant-dom` binding (**D9.1.1v4 / D9.5.6v2**), not native Radiant paint.

Wispr's current HTTP source contains its heading text, but the loaded native
DOM has an empty heading with visible styles. The page's quote-cleanup script
creates a SHOW_TEXT walker whose object filter rejects ordinary content. The
binding forwarded only root and mask, and traversal never invoked a filter.
The cleanup therefore received every text node and removed the entire page's
text. A two-node reduction deletes both before the fix instead of preserving
ordinary text and removing only the quote.

The shared constructor now retains function/object filters. A new three-argument
catalog operation is appended; all **461 published catalog rows**, including
the legacy two-argument constructor, keep their order and signature (**D9.5.4**).
The old constructor delegates with a null filter. The document binding forwards
the optional filter and keeps SHOW_ALL as the omitted/undefined mask default.
The readonly filter getter preserves identity. Traversal applies the mask before
calling the filter, distinguishes rejection/pruning from skipping/descending,
and keeps first-child/sibling traversal within the visible boundary. Callback
getters, invocation, return conversion and reentrancy errors use one active-flag
scope, cleared on exceptions. `RootFrame` / `Rooted` retain the callback, walker
and candidate wrappers across script allocations (**D6.3.3**). This follows
[DOM §6 Traversal](https://dom.spec.whatwg.org/#traversal).

Three new native tests cover destructive cleanup, function/object filters,
masking and receiver identity, reject/skip behavior, readonly filter identity,
traversal bounds, callback getter exceptions, reentrancy and result conversion.
Those tests and the existing unfiltered template walker control pass on the
final release binary, including strict function-filter receiver semantics;
Chromium confirms the three new scripts. The fast Radiant baseline deliberately
selects 201 named document cases, so these focused regressions run separately
without changing that inventory. The final curated milestone passes **8,169
of 8,488**, with 299 partial, 20 skipped and no failures. Final live Wispr text
returns with **0.85%** error against the preserved browser reference, clearing
its temporary manual high annotation. The sorted inventory becomes **150 high,
1 critical, 916 low**. Other rows, prior annotations and browser references remain
unchanged. The final capture's metrics exactly match the earlier comparison
row and are checked directly, avoiding another whole-catalog image recomputation.
Evidence: `temp/online-visual-round74/`; report destination:
`test/online/comparison/repairs.html#round-74`. Capture budgets and clocks stay
unchanged (**D10.1.7**); no page-specific exception is introduced.

## Online resource-timing interface branding — 2026-11-17

<a id="online-resource-timing-brand"></a>

**Status:** FIXED for the existing fetch/XHR resource-timing profile.
Host interfaces follow **D8.4.4 / D7.2.2** and precise record ownership
**D6.3.3 / D6.4.1**; capture clocks remain unchanged (**D10.1.7**).

Clay's consent bootstrap reads PerformanceResourceTiming and captures its
prototype getters. The existing network path records real resource timings,
but returned plain objects and never published the interface. The captured
bootstrap consequently throws ReferenceError before initialization. This is an
incomplete binding for an implemented data path, rather than missing network
measurement infrastructure. The [Resource Timing interface](https://www.w3.org/TR/resource-timing/#performanceresourcetiming)
extends [PerformanceEntry](https://www.w3.org/TR/performance-timeline/#the-performanceentry-interface).

The existing timing-record/accessor helpers now accept native resource entries.
A realm-rooted illegal constructor and prototype inherit from PerformanceEntry;
readonly getters expose the recorded name, type, start, duration, initiator,
fetch start and response end. Private metadata also drives filtering, ordering
and JSON serialization when public properties are shadowed. The same producer
continues feeding the existing observer and overflow buffers. No timing values,
missing network phases or transfer-size fields are fabricated. Detailed timing
phases and size metadata remain unsupported.

Six focused native tests pass, covering branding, illegal construction, getter
receivers, JSON, GC, public metadata shadowing, constructor replacement and the
adjacent Window/StorageEvent controls. The actual local HTTP fetch/XHR fixture
fails before the fix with ReferenceError and passes afterward in both AST and
MIR with forced GC and zero retained allocations. The same updated fixture
passes Chromium headless shell. The captured Clay bootstrap now reaches
airgap.initialized true. No broad baseline is repeated after the green round51
milestone. Live-page visual qualification is recorded in round55's checkpoint
and the online comparison report; exception removal alone is not clearance.

Artifacts: temp/online-visual-round55/ retains the before/after bootstrap,
focused unit and HTTP logs, browser control, source hashes and release pin.

## Online Window.document accessor binding — 2026-11-17

<a id="online-window-document-accessor"></a>

**Status:** FIXED for the owning Window's unforgeable accessor and captured
getter invocation. Shared host behavior follows **D8.4.4 / D7.2.2**, and realm
ownership **D6.4.1**. No capture time or admission change (**D10.1.7**).

After the StorageEvent repair, the Coda/Superhuman consent bootstrap still
throws TypeError. Function/declaration traces reduce this to a captured getter:
it reads Object.getOwnPropertyDescriptor(window,"document").get, then invokes
it during protection setup. The selection installer had published document as
a writable, configurable data property, so the captured getter was undefined.
The [HTML Window interface](https://html.spec.whatwg.org/multipage/nav-history-apis.html#the-window-object)
requires a readonly LegacyUnforgeable document attribute.

The Window interface now installs its own non-configurable native getter,
returning the same stable proxy as bare document. The selection installer no
longer replaces it with a data property. Window/document/closed getters share
receiver validation; null/undefined receivers use their realm global as in
WebIDL, while unrelated objects are rejected. There are no URL conditions.

The focused descriptor/identity/readonly/receiver/GC case passes in Chromium
headless shell and native MIR. All **six** selected native tests pass, including
the previous StorageEvent and dispatch controls. Its initial standalone fixture
had omitted production DOM interface setup and failed ReferenceError; installing
the same collection/selection interfaces fixes the fixture without stubbing
Document or weakening expectations. The captured 140,490-byte bootstrap changes
from TypeError with airgap.initialized false to airgap.initialized true under the
same script URL. Both selected live pages load with their bootstrap exceptions
gone. Their PNGs are byte-identical to round52; neither page is cleared.
The inventory remains **159 high, one critical and 907 low**. No broad baseline
is repeated after the green round51 milestone. Evidence:
`temp/online-visual-round53/`; qualified release pin
`1e1b4b6069dbca539c6ebfb24b4afac7bd0e1ddf8018965bb422c133e8294b0f`.

## Online foreign-document adoption retirement — 2026-11-21

<a id="online-foreign-document-retirement"></a>

**Foreign-document adoption teardown — FIXED, 2026-11-21.** A document created
by `createHTMLDocument()` can own an adopted node whose rare extension is
allocated from the main document's pool. Window retirement destroyed that pool
before deferred runtime cleanup released the foreign-document cache;
`dom_retire_begin_destroy()` then read freed node storage while unlinking slots.
The main document's bound host now releases that cache before native pool
destruction, using the existing foreign-document cleanup path. Deferred runtime
retirement and precise ownership stay intact (**D5.5.1 / D6.3.3 / D6.4.1**).
Both an adopted prepared script and a non-executable data script crashed before
repair and now terminate normally; Chromium controls pass. The standalone data
adoption reduction also reproduced `LOAD_OK` followed by SIGSEGV on round151.
Evidence: round152 `adoption-storage-before/after` logs and JSON,
`tests-retirement.log`, archived crash reports and the
[focused qualification](Lambda_Issue_Ledger.md#online-dynamic-script-preparation).
No vendor changes or native-stack GC scanning.

## Online observer zero-area intersections — 2026-11-17

<a id="online-observer-zero-area"></a>

**Status:** FIXED in focused rendering controls. The shared DOM operation
contract follows **D8.4.4**, owner boundary **D9.1.3v2**, and observer/callback
state **D6.4.1**. **D10.1.7** capture time and script admission are unchanged.

The online review's observer audit found that geometry sampling required both
intersection dimensions to be positive. Connected, rendered zero-height or
zero-width targets therefore never became intersecting; edge-adjacent boxes
also remained false. A deferred panel waiting on its empty container's first
intersection callback stayed completely absent. A collapsed CSS transform
reproduces the same notification failure.

The sampler now distinguishes principal-box existence from intersection area,
accepts edge contact, and uses ratio one for an intersecting zero-area target.
Disconnected nodes, display:none targets/ancestors, display:contents targets and
skipped content remain ineligible. Existing target/record rooting and scheduling
are retained. No observer is forced visible or dispatched synchronously.

The [Intersection Observer update algorithm](https://w3c.github.io/IntersectionObserver/#update-intersection-observations-algo)
and its entry definitions distinguish zero-area intersection from absence.
All twelve fixture expectations pass in bundled Chromium headless shell.
Seven new states fail before the repair, including the empty-to-populated 300px
panel. After repair all **16** focused observer rendering controls pass: twelve
new geometry/deferred-content cases and four existing sampling/resize/disconnect
controls. Hidden, detached, offscreen and transparent-box controls are retained.

A separate percentage root-margin hypothesis was **rejected and reverted**:
Chromium's entries match the old axis-based calculation, despite the draft's
width wording. No percentage-margin change is included. Saved-page diagnosis
also identified initial opacity animations, non-serialized consent UI and an
invalid serialized p/div replay; those observations are not native fixes.
The three selected live pages load and capture successfully. Calendly's main
heading, copy and signup actions are restored; an old-pin control gives the
same PNG, so this clearance predates the current observer repair. Its stale
manual-major annotation is removed. Sanity's current light-theme hero differs
from its original dark-theme reference, and Primer remains major; neither is
cleared. The severity inventory is 159 high, one critical and 907 low.
No broad baseline is repeated after the round47 milestone. Evidence:
`temp/online-visual-round50`; qualified release pin
`c4820dc947adc9c460968a46f86aad343a1428682900eb50d91f038b7f496b50`.

## Online console inspection bindings — 2026-11-17

<a id="online-console-inspection"></a>

**Status:** FIXED for the missing isolated-host bindings. D8.4.4 requires the
shared JavaScript operation contract; D6.4.1 retains context-owned host state.
No semantic ruling, capture clock or source-admission policy changes.

Squarespace's admitted about-company script calls `console.table(data)` during
its initial analytics setup. The call was undefined and aborted initialization.
The native console already exposes table and dir through single-value logging,
but the isolated MVP host's binding list omitted both. The existing host output
adapter now has a shared first-value specialization for those methods, with
arity one and the same undefined return. Embedder output routing is preserved.
This exposes the existing inspection subset; tabular column selection and rich
formatting are not newly implemented.

Three focused document-render controls pass: existing console groups, table and
dir. Both new cases fail on the previous pin. They cover an object, valid options,
detached/no-argument calls, method length, window alias identity and completion
pixels. The current live Squarespace exception disappears. Its hero remains
visually absent at the selected frame, so no page clearance is claimed. Diagnostic
observer callbacks set the reveal attributes to true and computed target styles
are visible; the page also authors delayed 0.7s child transitions. Those observations
do not by themselves prove the remaining painted-frame cause. D10.1.7 time is
unchanged. Evidence: `temp/online-visual-round48` and its comparison repair report.
The round47 baseline milestone was not repeated for this small binding repair.

## Online DOM comment anchors — 2026-11-17

<a id="online-dom-comment-anchors"></a>

**Status:** FIXED in focused rendering controls. Shared JS operations follow
D8.4.4; destination ownership and callback scopes follow D5.5.1 / D6.4.1.
Input/Radiant ownership remains D9.1.1v4 / D9.1.3v2.

Deep clone/import copied elements and text but silently dropped comments.
Fragment roots passed through an element-only builder, losing top-level
comments before cloning. Svelte uses those nodes as insertion anchors and
subsequently called Node.firstChild with null. The shared clone now preserves
comment backing in the destination document, reuses the backed child-insertion
path and serves every Node kind through the catalog. The adapter's separate
non-element cloning path is removed. Fragment construction shares one node
factory across markup insertion, fragment parsing and iframe srcdoc.

Six focused PNG tests cover clone/import/foreign-import, template/element HTML
and insertAdjacentHTML; they verify comment order, identity, mutation isolation,
destination ownership, shallow clones and standalone CharacterData. Four more
mixed-fragment tests reproduce and qualify Input
[LI-070](<Lib_Input_Issue_Ledger (fixed).md#li-070>).
The network completion dependency is
[RI-102](<Radiant_Issue_Ledger (fixed).md#ri-102>).
All twenty combined HTTP/DOM rendering tests pass. Four document/iframe,
three Input and one observer controls pass during implementation. The milestone
release baseline reports 8,140 passed, 10 failed, 299 partial and 8 skipped.
Its failures expose borrowed fragment text after the factory refactor; text
occurrences now retain independent owned storage, matching the old insertion
contract. All nine persistent failures pass focused rechecks, including eight
layout fixtures at 100% element/text matches. The initial jQuery failure also
passes directly. No clean repeated full baseline is claimed.
Crates.io now renders its primary content; image error falls from 54.2222%
to about 2.7368%, clearing one major candidate. Icons and API/loading-state
differences remain. The severity inventory is 160 high / 1 critical / 906 low;
the round47 online report records the final capture and qualification.
Evidence: `temp/online-visual-round47`. No site condition, vendor edit, admission
budget or D10.1.7 capture-clock change is used. The clone requirement is the
[DOM cloning algorithm](https://dom.spec.whatwg.org/#concept-node-clone).

<a id="select-invalid-timeout"></a>

## Invalid select timeout silently disables the deadline — 2026-11-17

**Status:** FIXED in the working tree; AUTO/interpreter/JIT regression checks pass.
The full Lambda baseline passes 7,566/7,566. Timeout observation follows
S13.3.2; invalid timeout arguments must follow ordinary error admission
(S7.4.1v2, S11.4.1v5). `pn_select` ignored failure of
`task_read_milliseconds`, leaving its zero-initialized timeout unbounded for a
float or string. `wait` already rejects those inputs. This surfaced when sync
passed a floating-point monotonic deadline difference to `select`. Sync now
rounds remaining durations up to integer milliseconds; the runtime also rejects
invalid/negative select timeouts. Regression: `proc/select_invalid_timeout`.

<a id="propagated-operator-refresh"></a>

## Refreshing propagated recursive calls invents operator errors — 2026-11-16

**Status:** FIXED in the working tree; focused AUTO/interpreter/JIT checks and
the full Lambda baseline (7,560/7,560) pass. This blocked the sync validation-cache
optimization. S7.5.1v6,
S7.6.1v9 and S3.4 require `not (f(...)^)` to consume the successful value after
propagation, while preserving actual unhandled errors.

The current release (`672531532`) rejects the recursive array comparator in
`temp/sync-warm-latency/tune2/minimal.ls` with E228 on
`if (not (compare(a[i],b[i])^))`. The call has an explicit `bool^` return and
propagates with `^`. The refresh pass in `build_ast.cpp` updates a completed
recursive call signature, then unconditionally adds `error` to enclosing unary
and binary nodes when any child changed. That change can remove an error from
a propagated call's normal outcome; it is not evidence of a new operator error.
The refresh pass now recomputes operator outcomes using their existing resolvers.
`propagated_operator_refresh` covers recursive/forward unary, logical and numeric
operations, including actual propagated failures. The negative
`operator_refresh_unhandled` case still reports E228 on all three tiers; its
native error-harness registration retains that rejection as a baseline check.
Focused loop-admission fixtures pass as well. Evidence:
`temp/sync-warm-latency/tune2/verification.log` and matching tier outputs.
The aggregate result is in `tune2/lambda-baseline.log` under the same directory.

<a id="standalone-dom-media-playback"></a>

## Standalone DOM media playback stalls with offline audio

**Fixed 2026-11-24** for standalone JS with offline audio. The CLI drained
decoder polling timers while the shared document submix stayed at time zero.
The native drain now runs the existing document frame tick between libuv turns
so the submix advances on the document's monotonic clock (D8.4.4, D9.5.6v2,
D11.3.1). The real media regression passes with offline output and macOS
decoder services available. Evidence is in
`temp/fix-reported-tests/{media-native-runtime,media-after}.log`.

The earlier editor baseline printed the first ten assertions before stalling
at the first sourced `await media.play()`. An isolated run reproduced the
stall with either a relative or an absolute corpus link. The following
baseline passed with the original link (`temp/edit-viewer/columns-lambda.log`).
Earlier evidence is in `temp/edit-viewer/ini-control-
{lambda,recheck-test_js_gtest,media-recheck,media-absolute}.log`.

<a id="node-keyobject-native-gc-ownership"></a>

## Node KeyObject native GC ownership — 2026-11-13

**Status:** FIXED and verified, 2026-11-13. **D6.3.3**
requires slot-backed roots for native temporaries; conservative stack scanning
remains retired. `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1 ./lambda.exe js
test/js/crypto_mbed_only.js --no-log` loses native P-256 KeyObject material and
reports an invalid `key` object after the digest checks. Ordinary mode passes.
The KeyObject factories leave the new typed-array bytes and wrapper in unrooted
C++ locals while constructor linking, property allocation and RSA details can
collect. RSA pair construction also leaves the private wrapper unrooted during
public-wrapper creation. These native lifetime paths predate OpenSSL removal;
no old fallback or vendor modification is needed to reproduce the ownership gap.

The fix roots backing bytes, wrappers, details, method keys, one-shot operation
objects and key-pair results through `RootFrame` / `Rooted`. Signature results
also stay rooted while stream-context cleanup allocates. Final verification:
576/576 JS tests; both crypto fixtures under forced GC/poison; three ordinary
and three forced-GC direct profile runs. Evidence and final qualification are tracked in
[the migration plan](<impl/Lambda_Impl_MbedCrypto_Only (done).md>) and
`temp/mbedcrypto-only/node-mbed-only-gc.out/.err`. No test limits or goldens are
changed to hide the failure.

## Recovery/scale integration findings — 2026-11-12

<a id="sync-recovery-scale-safety"></a>

**Status:** FIXED for the named script integration defects; qualification residue
is retained below. The [implementation record](<impl/Lambda_Impl_Sync_Recovery_Scale (done).md>)
records the selected bounded profile (S12.1.1v3, S12.4.4v4, D11.1.2).

The new reuse protocol initially chose a cancelled maintenance job's physical
storage generation again. Its uploaded keys remained in the registry: an open
publication could reference those future keys, or the next deletion job could
stop because a candidate used its current generation. Reproduction:
`sync_reuse_fencing.ls` aborts generation 1 after upload, starts a new cut, and
replays old requests. Allocation now advances `next_epoch` even on abort;
publication rejects abandoned generations. The next cut skips to generation 2
and can reclaim the abandoned keys. Later cuts/reapers cannot affect retained
old copies or newly uploaded paths. This is a new script integration fix;
the committed legacy profile already filtered future keys from its old-key list.

The existing scheduled client could also treat an aborted job as a committed
cut, then repeatedly try to prune it. It now returns to selection after seeing
its job's explicit abort. The real-S3 recovery gate covers this transition on
AUTO, interpreter and JIT with unchanged deadlines. No lease-based
cancellation or automatic release of another writer's pending uploads is added.

A release 16 MiB capture/external-edit/restore workflow exposed excessive typed
codec allocation: about 5.88 GB maximum RSS / 10.34 GB peak footprint before the
fix. Native hash streaming alone used about 59.8 MB maximum RSS, and incremental
script chunking about 76.8 MB. Per-scalar Mark parsing and text-encoded chunk
payloads repeatedly created Input-owned values; D5.1.1–D5.1.3 deliberately keep
those outside GC. Batch scalar validation preserves canonical wire bytes, and
new streamed `chunk_raw` objects use raw plaintext and raw domain contexts.
The revised JIT workflow passed exact restores with about 489 MB peak footprint;
interpreter passed with about 298 MB. Final source/binary identities and all-tier
qualification are recorded in the implementation record. This is a confirmed package hot
path fix; the cause of the earlier concurrent JIT document SIGKILL remains
unconfirmed. No native/vendor lifetime change or general SIGKILL fix is claimed.

The large interpreter peer test also exposed a pre-existing scheduling problem:
initial server capture ran after handshake, consuming a peer's fixed deadline.
The agent now captures before advertising readiness; subsequent scans reuse only
exact unchanged inode/revision observations. Deadlines are unchanged.

Aggregate verification returned 7,573/7,574. `eps_fonts`
(`test/lambda/eps/fonts.ls`) returned script status 1 in its baseline batch;
three isolated GTest retries passed with unchanged fixture, golden and deadline.
Cause is unconfirmed; no EPS/input/runtime fix or complete aggregate pass is
claimed. This observation does not block the sync milestone. Evidence:
`temp/sync-recovery-scale/baseline.log`, `eps-fonts-retry*.log` and final
source/binary identities. All 70 sync goldens and five focused GC/poison cases
pass on every tier; real-S3 recovery and retention/cache/crash gates also pass.

## Retention integration findings — 2026-11-12

<a id="sync-retention-safety"></a>

**Status:** FIXED in the script integration; no new native-runtime defect is
claimed. Specification boundaries remain S12.1.1v3, S12.4.4v4 and D11.1.2.
The [retention implementation record](<impl/Lambda_Impl_Sync_Retention (done).md>) carries
qualification and bounded scope. Findings and reproductions:

- A partial workspace checkpoint after retirement still held the old replica.
  Rechecking its dependencies against the new retired set rejected offline return.
  Validate changed accepted replicas, retaining partial-frame progress. The
  four-device retention process gate merges unsaved edits after base purge.
- Equal-frontier concurrent saves could bind different timestamps to one saved
  ID. New IDs bind timestamp and unique persisted intent (`lambda-save-2`);
  history tests require distinct valid endpoints and complete ancestry heads.
- Opening a deferred SQLite scope did not acquire writer ownership before file
  deletion. A real pending head write now acquires the lock before effects;
  cursor commit follows deletion. The process gate pauses after one removal,
  rejects another writer, kills the first process and resumes the exact plan.
- Unindexed recovery state and rolled-back cache eviction could lose dependency
  provenance. Reachability now traverses each recovery state's own retention
  context; locator rebuild quarantines orphans; verified durable cache intent
  reconstructs missing-chunk availability. Offline/repository/process fixtures
  cover orphan snapshots, resumed pruning and cache recovery.
- Missing publication catalogs could otherwise recreate epoch zero. A durable
  protocol marker and signed bootstrap profile now fail closed. Immutable
  catalog backups allow explicit owner recovery with dependency validation;
  destructive maintenance remains audit-blocked. `sync_retention_cloud.ls`
  removes the catalog, requires rejection, restores its known backup, and
  requires the audit barrier. No automatic disaster audit is claimed.

Qualification residue: the concurrent aggregate baseline passed 7,542/7,543;
`latex_test_tex_script_digest` returned status 124 at its 60-second deadline.
Its focused default-deadline retry passed in 58.7 seconds. Concurrent LaTeX
sources are outside this sync change; no timeout/golden/source was adjusted.
A final JIT document peer exchange also exited by SIGKILL (`82-sync`, no native
diagnostic) during that aggregate run. Kernel diagnostics did not identify a
Lambda memory kill; resource contention is only a hypothesis. The isolated
process retry passed all 18 checks without code/deadline changes. Its late-stage
observed process-tree peak was about 5.2 GiB; that does not establish the original
kill cause. Evidence and exact identities remain in
`temp/sync-retention/final/`; preserve the failed run as qualification residue,
not a fixed runtime bug or a claim of production workload capacity.

Existing [LR01-24](Lambda_Issue_Ledger.md#lr01-24) and sibling LI-015 remain open and separate.
No owner source or native test timeout was changed to pass these checks.

## Durable document integration findings — 2026-11-12

<a id="sync-document-coverage"></a>

**Status:** FIXED in the new script host; no new core-runtime defect is claimed.
During integration, using the protocol's causal-clock status as whole-document
durability would report an empty Text document as covered before its root was
published. A newly saved version can also change shared metadata without changing
the live edit clock. The protocol status is a causal-frontier predicate; the host
must supply publication evidence (D11.1.2, S12.1.1v3).

`document_state.coverage` therefore requires a receipt for the current immutable
document root in addition to the causal frontier. Local persistence records the
root before reply; peer ACK and verified cloud publication retain their separate
root receipts. An empty-document regression in `sync_document_repository.ls`
requires local coverage and rejects premature peer/cloud coverage.
Agent-level status also combines workspace and document receipts;
`sync_document_coverage.ls` supplies workspace-only evidence, requires the overall
flag to remain false, then admits the document root and verifies that a later live
edit invalidates it. Configured cloud status checks its selected provider. Existing
same-epoch CRDT semantics are unchanged. The
[document implementation record](<impl/Lambda_Impl_Sync_Documents (done).md>) holds final
verification, source identities and remaining scope. The first sandboxed sync
sweep's listener failures were environmental (`cannot bind the listener`);
the loopback-enabled sweep passed without changing fixtures or the runtime.

<a id="computed-element-names"></a>

## Computed element names needed by the script LaTeX digester — 2026-11-11

**Status:** FIXED — the user selected `<[tag] ...>` and S16.8.10 now rules
computed element tags. Both parser conformance suites and interpreter/JIT
regression tests pass, including forced precise garbage collection. The script
LaTeX digester can now construct arbitrary named nodes. **Dependent task
blocked:** no for element construction; full LaTeX parity remains unfinished.

The native LaTeX digester builds an element whose tag is the input command or
environment name (for example `\\custom` produces `<custom ...>`). The script
prototype can construct only its explicitly named literal tags and reports an
unknown command as unsupported. Reproduce the missing general construction by
running `let tag = "custom"; <[tag]>`: the current parser rejects it with E100,
`expected an element tag` before the fix. S16.8.9v2 covers computed *attribute keys*, not tags;
`vibe/Lambda_Pkg_Readability.md` RD-O1 records computed tags as needing a user
ruling at the time. The user's requested full script TeX/LaTeX port needs a general
construction operation that preserves element value, attribute, content and
precise-rooting semantics. A computed-tag literal and a runtime constructor are
possible designs; S16.8.10 adopts the computed-tag literal.

<a id="decimal-trunc-precision"></a>

## Decimal `trunc` narrowed through binary floating point — 2026-11-11

**Status:** FIXED. **TeX-port blocker:** no after the fix; this defect blocked
accurate 16-significant-digit expl3 floating-point evaluation.

On interpreter and JIT, `let x = decimal("9999999999999999.9")^;
[string(trunc(x)), type(trunc(x))]` returned `["1e+16", float]` instead of
`["9999999999999999", decimal]`. Similarly, truncating decimal
`-0.999999999999999999` returned `-1` instead of `-0`. The scalar `trunc`
implementation converted its argument through binary double, losing decimal
precision and sometimes rounding across an integer boundary.

The fix uses the shared numeric rounding implementation and `decimal_trunc`,
preserving decimal values and supporting vectors through the shared numeric
vector path. `test/lambda/trunc_decimal_precision.ls` covers precision, signs,
null, vectors and dynamic types; it passes on both backends with forced precise
garbage collection and freed-memory poisoning. The existing `numeric_sys_func`,
`vector_sys_func` and `typed_array_vectorized_math` goldens also pass on both
backends. S7.1.1v3 covers null propagation and S7.10.5v3 covers sequence input
and array output.

<a id="vmap-embedded-nul"></a>

## Map spread loses lookup for an embedded-NUL key — 2026-11-11

**Status:** FIXED in Lambda runtime source and verified with an isolated debug
executable. The existing shared executable was not overwritten.

Previously `k = chr(0)`, `m = map([k, 12])`, `n = {*:m}` gave `m[k] == 12`
but `n[k] == null`; `for (k, v in m)` also yielded null for that value. VMap
iteration and spread reified a length-bearing key as a symbol and then called
`vmap_get_by_str`, which derives the length with `strlen`. The shared
`vmap_get_by_symbol` now preserves embedded-NUL keys through length-aware
lookup while retaining the existing synthetic numeric-key path for ordinary
names (S8.3.1, S2.3.1). Installed `test/lambda/vmap_embedded_nul` covers leading and internal
NUL, iteration, direct and nested spreads, ordinary keys and numeric-key
projections. It passes interpreter and JIT with forced GC and freed-memory
poisoning; seven existing VMap/map suites pass both backends. The isolated
reconstruction prototype also now matches native on the NUL diagnostic cases.
Evidence: `../lambda-input/temp/expl3-script/nul-map-fix/`.

## Online callback initialization repairs — 2026-11-14

<a id="online-console-group-bindings"></a>

**Status:** FIXED for the selected console group methods. Host-native operation
ownership **D9.5.6**, complete argument spans **D7.2.2**, realm ownership
**D6.3**. Native Canvas matrix operations are separately recorded as
[RI-075](Radiant_Issue_Ledger.md#ri-075).

Maven's slider initialization throws on `console.group`, before breakpoint
setup. The console group implementation already exists, but the MVP host
namespace installs only five stream methods and count/timer labels. Its
canonical namespace therefore omits group/groupEnd; the fallback native
console object cannot restore properties on that existing namespace.
The host now publishes group, groupCollapsed and groupEnd, sharing existing
context-owned group state. Both host and native group functions preserve the
full argument span through their existing output paths. No inert shim,
exception suppression, page script edit or renderer visibility change is added.
Existing textual group formatting remains limited; full Console UI is not claimed.

The new document-initialization PNG control fails before and passes after.
Eight new/existing console goldens pass across AST and MIR: groups, log, label
registry and document console/performance. Maven's unchanged saved callback
now reaches its breakpoint check without the previous exception. The main
hero has independent visibility/timing gaps, so no page clearance is claimed.
Canvas and console focused render suites pass 11 cases together. Broad
baseline and catalog recapture are deferred under the user's instruction.

Evidence: `temp/online-visual-round27/console-before.log`,
`batch-focused.log`, `console-goldens.json`, Maven callback before/after logs;
`test/js/console_groups.js` and its golden, and
`test/online/render_console_groups.test.cjs`.

<a id="sync-capture-sqlite-staging"></a>

## Large workspace capture fails during a SQLite statement — 2026-11-17

**Status:** FIXED by descriptor-only SQL staging and scoped file spools. The
release 80 MiB / 128-file publication completes in 8.328 s and restores exactly;
see [streaming packs](impl/Lambda_Impl_Sync_Streaming_Packs.md). Original failure:
a release capture of 128 random files totaling 80 MiB fails
before cloud publication. A separately copied and instrumented package confirms
that `pack_store.flush` requests 17,066,092 ciphertext bytes plus 3,091 ID and
kind bytes in one query, exceeding the SQLite result's 16,777,216-byte aggregate
limit. Its 16 MiB pack threshold is checked after staging an object. The earlier
attribution to the 64 MiB create/clone image limit was incorrect: capture uses
an existing file-backed transaction (D11.1.2). The 1.17 s failure provides no
sync timing. Fix the batching and preserve recovery; diagnostic output:
`temp/sync-80-diagnosis/run2/err`.

## Online StorageEvent bootstrap interface — 2026-11-17

<a id="online-storage-event"></a>

**Status:** FIXED for synthetic StorageEvent construction and payload access.
Shared constructor behavior follows **D8.4.4 / D7.2.2** and traced event state
**D6.3.3**. No capture-clock or script-admission change (**D10.1.7**).

Coda and Superhuman's admitted classic Transcend bootstrap reads
StorageEvent.prototype while collecting native property descriptors. The
constructor was absent from the intrinsic catalog, causing an immediate
ReferenceError before consent setup. The event now uses the existing typed
Event host, with branded readonly payload getters, nullable DOMString members,
USVString URL conversion, validated Storage identity and legacy initialization.
Common payload validation, EventInit flags, tags and constructor wrappers are
shared with the existing MessageEvent/CSP machinery. This follows the
[HTML StorageEvent interface](https://html.spec.whatwg.org/multipage/webstorage.html#the-storageevent-interface);
it does not add automatic cross-window storage broadcasting.

Three new focused JsFormalMir cases cover defaults, dictionary order, coercion,
invalid receivers/areas, readonly payloads, GC and initialization during dispatch.
The identical three cases pass in Chromium headless shell; all **five** selected
native cases, including two existing dispatch/message controls, pass. A startup
reduction that previously threw ReferenceError now reveals its green panel.
No baseline is repeated after the green round51 milestone.

Both selected live captures load successfully. The StorageEvent error is gone,
but the bootstrap now reaches a later TypeError. Coda's PNG is unchanged and
Superhuman changes slightly; both remain high severity. The report remains
159 high, one critical and 907 low. Evidence: `temp/online-visual-round52/`,
qualified release pin
`9ddf7cfb1c20d01f80e58d5affb1215b2e918ad60440882f164d68246f480c31`.
The later exception is reproduced by the captured bootstrap in a minimal HTML
host after retaining its script URL; its root cause remains unconfirmed.

**2026-11-20 recheck:** the exact retained consent bootstrap with its original
script URL now completes with `airgap.initialized === true` on the installed
renderer. The former later TypeError is no longer reproducible in that reduction;
it is not an outstanding diagnosis target. Coda's retained native page instead
shows an API 403 response. This recheck does not establish the cause of that
response or clear its visual comparison. Evidence:
`temp/online-visual-round113/airgap-state.log` (**D8.4.4 / D9.1.3v2**).

<a id="lr12-65"></a>

## LR12-65 — Form validity scan blocks the Lambda host build

**Fixed 2026-11-21.** Reproduced the same day at Lambda `017c686351` with Input
`3b18322` and Radiant `4871cce` (D9.5.6v2). Compiling `lambda-rt-cpp` in
`release_native` fails in `dom_form_user_validity_visit` because the callback
calls `form_storage()` on `DomFormUserValidityScan`. The scan stores its target
element in the `form` member. The original sources and the extension rename
both fail at the same line. The mismatch blocked linking the host for verification.
[Form validity scan](../lambda/dom/dom.cpp#L9688)

The merged `DomFormUserValidityScan` is a local scan record with a `form`
pointer. A mechanical accessor rename changed its comparison to the nonexistent
`scan->form_storage()` method. Restoring the pointer access fixes compilation;
the existing `ValiditySelectorsUseInitialAndLiveConstraints` render control
passes against the rebuilt host. Input's missing geometry-structure brace is
recorded separately as LI-082. Stale generated makefiles also omitted the new
server backend; regenerating them from the JSON source manifest and applying
the documented sibling-archive generator restores linking. Ownership/build
boundaries remain **D9.1.1v4 / D9.1.3v2 / D9.1.5**. No generated build files or
vendor source were hand-edited. Evidence: `temp/online-visual-round120/`.

<a id="reader-record-admission"></a>

## Reader record admission repair — 2026-11-17

**Admission repair: IMPLEMENTED; focused qualification passed.**
The typed TeX reader exposed false ordinary-error effects under S7.7.2v2 /
S11.4.1v5. A function returning a record assembled from a completed typed call
or a known record spread acquired a deferred-return error: the checker read
the literal's conservative storage recipe instead of its final field values.
An annotated spread literal also reported required fields missing because
its runtime-built shape has no static slots. The checker now proves return
membership from field expressions and ordered spreads, and recognizes the
dynamic shape when checking missing fields. Unknown keys, open sources and
optional overwrites retain runtime admission; storage compatibility stays
separate (D3.4.6, D7.1.3). Failed direct and nested spreads retain their error
completion even when later fields satisfy the target shape.
`record_return_boundary` covers accepted records and rejected dynamic data;
paired negative fixtures require E208 at a clean relay of a failed builder.

Explicit any fields admit contained errors under S11.4.3. Return proofs now
retain that top-type membership. The interpreter also repeated a validator
walk after successfully admitting every field, and that second walk rejected
valid error data in any. Plain records now retain the completed field proof;
nominal, binary, namespace and JavaScript-specific contracts keep additional
validation, and conversion/layout checks remain. Positive interpreter/JIT/AUTO
cases cover both nested map data and contained errors. IME, paint and sketch
helpers with clean map returns now require map spread sources instead of
concealing possible failures from untyped sources.

The final release host passes 782 reader differential comparisons, 23 focused
checks including scheduled GC, all 285 LaTeX compile checks, and the six
negative interpreter/JIT/AUTO cases. Test262 is 40,261/40,261 fully passing.
The Lambda aggregate remains non-green: exposed caller contracts pass focused
rechecks, while a native PDF allocation abort, an editor assertion and the
unavailable WebRTC dependency remain recorded qualification limits. Full
corpus/recheck provenance is in the
[reader implementation record](impl/Lambda_Impl_Latex_Script_Engine.md#reader-records-and-error-boundaries--2026-11-17).

<a id="total-query-input-handling"></a>

## Total query input handling — 2026-11-17

The user ratified total query input handling under S7.1.2v2 / S7.10.7. The
original 66 audit observations agree between the interpreter and JIT on the
pre-migration host. The migration covers the six query functions' input rejection
paths, nullable result metadata and error effects. It passes 60 focused
interpreter/JIT/GC runs. See the
[numerical/query convention audit](impl/Lambda_Impl_Numerical_Query_Conventions.md).

<a id="numerical-domain-outcomes"></a>

## Numerical domain outcomes and integer power overflow

**Fixed 2026-11-24.** Under S4.2.5, decimal rounding preserves NaN, signed
infinity and already-integral wide decimal values. Norm and the statistical
reductions treat NaN as a numerical value. Unary vector math, sign and clip
use checked real-number admission. Incompatible types and unsupported
reduction sources now report an ordinary error. Sign uses the int lane's
NaN encoding and the function retains the vector shape (S7.10.5v3).

The int53 power kernel computes integral powers exactly in band and saturates
overflow to signed integer infinity under S4.1.2. Both the vector operator and
`math.pow` use the same boxed power dispatch.

Before the fix, `sign(nan)` returned zero, and `9007199254740991 ** 2`
returned a finite float. The new
[domain regression](../test/lambda/numeric_domain_outcomes.ls) covers those
cases, integer rounding, reduction NaN, and wrong-type rejection on both
tiers. See the [numerical audit](impl/Lambda_Impl_Numerical_Query_Conventions.md#numerical-findings).

<a id="cli-result-embedded-nul"></a>

## CLI result output truncates at embedded NUL

**Fixed 2026-11-24.** Running `"before"; "a" ++ chr(0) ++ "b"; "after"`
previously exited successfully with stdout ending at `"beforea`. The
script and procedure CLI paths now write the formatted buffer by byte count.
The interactive result echo also writes by byte count under S16.7.4. The fix
preserves the formatter's original bytes, including the NUL and the suffix.

The release probes match the exact bytes on interpreter and JIT with normal
and forced garbage collection. The
[REPL test](../test/test_lambda_repl_gtest.cpp) checks the NUL and its suffix.
See `temp/ruling-free-audit/focused.log`.

<a id="empty-binary-results"></a>

## Zero-length binary payloads escaped into Lambda values

**Fixed 2026-11-24.** S2.2.2v2 requires `null` when a binary result would
have zero bytes. Previously, `binary("")` produced an observable length-zero
Binary. Conversions, binary slices, boxed native bytes and the arena builder
now apply the solid type contract. Empty SQLite and RDB BLOBs remain BLOBs
in the database and become null when materialized as Lambda rows. Empty text
remains a genuine string. UTF-8 and indexed line readers handle zero-byte
inputs and results, and spelling and IME preserve empty-key lookups.
The package staging bridge checks the presence of the byte field and sends
a zero-length payload for null (D11.2.4).

The [binary regression](../test/lambda/binary_empty_result.ls) covers empty
text, symbol and array conversions, slices and filtering. The SQLite and RDB
session/spool tests exercise real zero-byte BLOBs alongside nonempty binary
data and empty text. The focused debug and release replays each pass 72/72
on interpreter and JIT, including forced GC. The Lambda runtime unit suite
passes 343/343, and the confined package stage passes 53/53. The Input baseline reports
5,363 passed, 3 skipped, and the same three failures recorded for LI-109.
See `temp/ruling-free-audit/{focused-debug-final,focused-release-final,binary-schema,package-stage-final,input-baseline}.log`.

The three repairs pass the full Lambda baseline at 6,128/6,128. The Test262
repeat on the pinned release records 40,258/40,261 fully passing and zero
regressions. Three RegExp cases exceeded the batch-time threshold and passed
on isolated retry. See
`temp/ruling-free-audit/{lambda-baseline-final,test262-final}.log`.


## TeX dynamic stream-map JIT qualification

<a id="tex-dynamic-stream-map"></a>

**Status:** RESOLVED 2026-12-31 on the current checkout, under S1.6 and
D4.3.2. The ledger's unguarded copied-module reproducer compiles and runs
with eager JIT; its stdout is byte-identical to interpreter output before
and after this task's native rebuild. No new compiler change is needed.
The historical E501 cause and its relationship to LR07-58 remain unconfirmed.
The shipped loader's explicit runtime validation is retained.

The permanent `test/mir/lambda/dynamic_stream_map.ls/.txt/.mir-check`
regression covers dynamic stream projection, typed record admission,
propagated calls, inferred result bindings, rejected input and precise GC.
Its eager-emission and golden checks pass, as does the forced/seeded GC gate.
The Lambda-owned baseline rerun passes **5,231/5,231** checks.
See [implementation and qualification](<impl/Lambda_Impl_Stream_Map_DOM_Replacement (done).md>).

**Original report (retained):**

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


## DOM replacement of nested-array children

<a id="dom-nested-array-replacement"></a>

**Status:** FIXED 2026-12-31 under S2.6.4 and D5.5.1–2.
A host JavaScript regression reproduced stale nested backing and a stale
replacement-source slot for all four element/text replacement combinations.
`dom_replace_child_bridge` required a direct parent index in three duplicated
branches. Nested children fell through to DOM-only insertion and removal.

Replacement now uses the existing backing-aware insertion/removal helpers.
They update the source backing, copy nested array paths into document-owned
storage, and preserve old array snapshots. The common replacement path
retains native node identity and one observer replacement record.

`RadiantDocumentTest.ReplaceChildPreservesNestedBackingAndSnapshots` covers
all four combinations, backing serialization, DOM reconstruction, snapshot
retention, detached nodes, observer records and explicit collection. The
429 headless document integration cases and separate native-window case
pass. Existing WPT replacement skips match the unchanged control binary.
See [implementation and qualification](<impl/Lambda_Impl_Stream_Map_DOM_Replacement (done).md>).

**Original report (retained):**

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


<a id="shared-host-artifacts-source-identity"></a>

## Shared host artifacts retain benchmark snapshot headers — 2026-11-16

**Fixed 2026-12-31 (D9.1.5, D9.1.1v4, D9.1.3v2).** Generated host projects
check their resolved source/include selection, canonical owner roots, variant,
platform, architecture and profile before Make reads dependency files.
A changed identity retires incompatible objects and the linked target. A
separate target record handles switching profiles through the same executable
path. Unchanged selections preserve object timestamps.

Radiant's standalone host now regenerates the Lambda configuration with the
Input and Radiant roots used by its native archives. It previously only checked
that generated Makefiles existed. Both ordinary Lambda build paths reuse the
same `configure-host` target. No generated Lua or vendor code was edited.

Compiled tests cover A → B → A root switches, profile switches and no-op
rebuilds. A caller regression verifies Radiant configures the correct roots
before building either provider. The ordinary standalone host build passes;
`absolute_layout_within_border.html` exits 0 and writes its view tree while
reporting the unavailable optional helper. All 266 runtime and 35 adapter
dependency files contain zero benchmark snapshot references. The original
invalid-free mechanism remains unconfirmed; the incompatible build-selection
hazard is fixed. Shared generated outputs still require serialized builds.

[Implementation and complete qualification](<impl/Lambda_Impl_Build_Parse_Ownership (done).md>).

### Original investigation

**Original status:** OPEN build-configuration hazard; the CSS Shapes qualification uses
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


<a id="parse-input-arena-retention"></a>

## Repeated parse retains Input arenas during long-running sync — 2026-11-17

**Fixed 2026-12-31 (D5.2.5, D3.4.3, S8.2.2v6, D9.5.5).** Automatic and
explicit value parsing now share format dispatch into a caller-owned Input.
Ordinary results and diagnostics transfer to runtime ownership before the
invocation pool is released. HTML fragments use the same lifetime. Namespace
targets, lexical prefixes and YAML alias sharing survive the transfer.

Lazy archive nodes retain a shared native pool through GC-managed structural
wrappers. Descendant wrappers keep that pool independently of their parent;
ordinary values returned by lazy reads are copied. Member and nested-archive
Inputs belong to the archive's pool. Snapshot bytes use the existing external
pressure accounting. Dropping the final wrapper releases every parser owner.
Acquired `input()` documents retain their explicit document ownership.

Sixteen runtime lifetime tests pass, including repeated automatic and
other-format parses, forced collection, XML flavors/namespaces/diagnostics,
HTML fragments, YAML sharing and lazy archive descendants. Parser arena counts
and bytes return to their warmed baseline. Native Input/ZIP checks pass.
The final Lambda baseline passes 5,334 cases with 6 skips and no failures;
the Input aggregate's local-socket failures pass its exact HTTP rerun with
networking enabled. The independent, previously recorded GC grey-stack
assertion remains visible.

[Implementation and complete qualification](<impl/Lambda_Impl_Build_Parse_Ownership (done).md>).

### Original investigation

**Original status:** PARTIAL — explicit JSON/Mark runtime parsing fixed; automatic and other-format Input lifetimes remain separate. Authority: **D5.2.5** (Input pool ownership), **D11.1.2**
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


<a id="lr07-42"></a>
## LR07-42 — Retired async spill state machine, requalified 2026-12-31

**Resolved under D6.1.1v3, D6.3.1–4 and D8.3.1.** The active MVP
compiler suspends through stackful activations. `async_track_reg`,
`async_save_spills`, `async_restore_spills` and the async frame word/state
helpers no longer exist. A fresh explicit-path `knucleotide` dump has
12,827 lines and zero frame word/state calls. No liveness pass was added
to the retired emitter, and no task-scope semantic ruling was changed.
[Qualification](impl/Lambda_Impl_Ledger_Performance_2026-12-31.md).

The following is the historical pre-stackful diagnosis; its implementation
anchors and timing samples do not describe the current compiler.

**LR07-42 · An async procedure's state machine grows quadratically with its calls: ~300 ms to compile `beng/knucleotide` (D8.3.1) · OPEN (found 2026-10-03, by the AUTO benchmark sweep)**
`test/benchmark/beng/knucleotide.ls` (rewritten in `c839925ca`) runs a 2–3 ms workload, but AUTO takes ~318 ms end to end and eager JIT ~236 ms (quiet machine, release). The v50 binary shows the same cost on the new script, so this is a codegen cost, not a recent regression. `main` reads its input with `io.read(INPUT_PATH)^`. That makes it an async procedure (the concurrency planner logs "pn main suspends because it calls io_read"), and an async procedure must run as a resumable MIR state machine. T0 therefore compiles it synchronously at first entry, together with its 8 direct callees (`interp_make_closure` → `compile_ast_function_satellite`). Under `LAMBDA_SATELLITE_CLUSTER_SKIP`, the image costs 315 ms with every member and 23 ms with `main` alone. Most of the cost follows `print_count`, a one-line callee: skipping it leaves 82 ms. The size is in `main` itself: **54,254 MIR lines**, of 59,238 for the whole module.

Two causes multiply:

1. **A resume state at every call that can raise.** `mir_call_may_suspend` is correct here: every local callee has `may_await = 0`. But each call to a raising `pn` has an error exit, and in an async procedure every error exit unwinds the task scope through `transpile_task_scope_unwind_to`. `lambda_task_scope_unwind` may suspend, so each such exit allocates its own park/resume state. `main` gets 12 states: 2 for `io.read` and 10 for scope unwinds after `extract_three`, `count_small_kmers`, two `print_frequency_table` calls and five `print_count` calls. `main` starts no task, so under S13.3.1 (a handle is owned by the nearest lexical block) its scope can hold no handle to join at any of those exits.
2. **Each state saves every register created so far, live or not.** `new_reg` calls `async_track_reg`, which adds every register an async procedure creates to `mt->async_spills`, and the list never shrinks. Each state's `async_save_spills` / `async_restore_spills` covers the whole prefix, as one `lambda_async_frame_set_word`/`get_word` call per register, each with its own root-slot reloads around it. The words saved per state grow 14, 28, 41, 58, 71, 109, 124, 139, 154, 169, 187, and the MIR between consecutive states grows from ~240 to ~12,000 lines, so size is quadratic in the number of states. `main` has 1,104 `set_word` and 1,104 `get_word` calls.

Confirmation: replacing `io.read(INPUT_PATH)^` with the synchronous `input(INPUT_PATH, "text")^` leaves `main` non-async. The module drops from 59,238 to 5,502 MIR lines with no async states, and eager JIT wall falls from 891 to 121 ms (minimum of 3 at load ~59; read the ratio, not the absolute times). The effect is not specific to this benchmark: any `pn` that awaits once and then makes many calls pays it.

Possible fixes, independent and combinable:

- **(A) Save only what is live across each state.** Restrict `async_save_spills` / `async_restore_spills` to registers live at the suspension point, from a liveness pass over the async function or from the tracked set pruned at scope exits. Cost becomes linear in the number of states, with no semantic change. This is the larger codegen change.
- **(B) Emit no suspendable unwind where the scope can own no handle.** Under S13.3.1 a block owns only the handles started in it, so a procedure (or block) with no `start` in its body can skip the park/resume state at its error exits and unwind synchronously. This removes 10 of `main`'s 12 states here. It depends on the task-scope rules: confirm that nothing else, such as `io.read`'s own task, can be registered in the caller's scope after its await completes. It needs a ruling (D8.3.1 / S13.3).

Repro: `LAMBDA_EXEC_BACKEND=jit ./lambda.exe run test/benchmark/beng/knucleotide.ls` on a debug build, then `wc -l temp/mir_dump.txt`, and count `lambda_async_frame_set_state` in `_main`. Analysis record: [`impl/Lambda_Impl_Interp_Tune2.md`](impl/Lambda_Impl_Interp_Tune2.md) §12.6.


<a id="jit-tail-open-map-state"></a>
## JIT tail recursion with open map state — fixed 2026-12-31

**Resolved under D6.3.1–4 and D8.2.6.** MVP now admits self-tail
replacement of open boxed Item parameters through their existing admission
contract and canonical root registers. Arguments are evaluated before any
parameter replacement. The original 300,000-step map-state shape completes
on JIT without a diagnostic stack increase. New MIR checks exclude self calls
and verify argument swapping and preservation of the original map; the
forced-GC corpus passes 371/371.
[Implementation and qualification](impl/Lambda_Impl_Ledger_Performance_2026-12-31.md#boxed-map-tail-recursion--d6314-d826).
This is an optimization, not an unbounded-recursion language guarantee.

Historical report:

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


<a id="ts-3"></a>
## TS-3 — Local typed-array regression not reproduced, 2026-12-31

**Requalified on current MVP under D4.3.1–2 and D8.2.6.** Controlled
release probes differ only in the local annotation. Median inferred/typed
execution is 0.149/0.148 ms for `int[]` and 0.136/0.133 ms for `float[]`
(nine alternating-order runs, exact checksum 78,225,024). The typed column
also passes for sieve, AWFY nbody and matmul. The retired ANY-downgrade
cause is absent, and the historical 3–5× regression is not reproduced.
This is a bounded requalification, not a zero-cost-annotation guarantee.
[Source identity, measurements and limits](impl/Lambda_Impl_Ledger_Performance_2026-12-31.md#final-release-measurements--d4312-d713-d826).

<a id="ts-6"></a>
## TS-6 — Retired local-map region gate, requalified 2026-12-31

**Requalified on current MVP under D4.3.1–2 and D8.2.6.** The old
`mir_region_producer_node` gate is absent. Direct and locally bound map
producers both use one `map_alloc_for_type` call in their producer and
inlined loop bodies. Median execution is 2.872/2.940 ms, with exact
checksum 40,000,000,000. The local binding is 2.4% slower in this campaign;
there is no measured allocation-path loss. No allocation improvement is
claimed from this investigation.
[Implementation and raw evidence](impl/Lambda_Impl_Ledger_Performance_2026-12-31.md#final-release-measurements--d4312-d713-d826).

Historical entries before MVP requalification:

**TS-3 · `int[]`/`float[]` on a *local* is a 3–5x regression · OPEN (needs re-measurement)**
`impl/Lambda_Issue_Type_Support (retired).md`. The cited cause has moved — the
`var_tid = LMD_TYPE_ANY` assignment and its *"treat as ANY"* comment are gone
from `transpile-mir.cpp` — but the regression itself was not re-measured, which
needs a release build and the typed benchmark column.

**TS-6 · Binding a map literal to a local kills region allocation · OPEN**
`impl/Lambda_Issue_Type_Support (retired).md`. Structurally unchanged, only relocated:
`mir_region_producer_candidate` is now `transpile-mir.cpp:888` and delegates to
`mir_region_producer_node`, whose switch handles only CONTENT/LIST/BLOCK,
IF_EXPR, RETURN_STAM and MAP — with no `AST_NODE_VAR`/`AST_NODE_LET` case, a
`var`/`let` in the body still falls to `default:` and disqualifies the function.
