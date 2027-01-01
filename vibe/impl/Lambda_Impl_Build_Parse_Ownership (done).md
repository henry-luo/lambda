# Host build identity and parsed-value ownership

Authority: D9.1.5 (Make/Premake pipeline), D9.1.1v4 / D9.1.3v2
(project boundaries), D5.2.5 (Input pool cleanup), D3.4.3 (runtime shapes),
S8.2.2v6 (namespace identity), D9.5.5 (virtual structural containers).

## Completion record

- Updated: 2026-12-31; main checkout, `master`, base
  `c54f1bc203c6c2ea0de48e2f4db2264dc1f38f35`.
- Scope: incompatible host source/include selections must not reuse cached
  objects; ordinary and automatic `parse` results must have an explicit owner.
- Existing unrelated edits were present in runtime, DOM, JS, tests and ledgers.
  Their baseline diff is in `temp/build-input-lifetimes/preexisting.patch`.
- Implementation: generated host projects check their resolved configuration,
  canonical owner roots, variant, platform, architecture and selected profile
  before Make reads dependencies. A changed identity retires that project's
  objects and target. Per-target records also protect a fixed output when
  switching profiles. An unchanged identity preserves object timestamps.
- Radiant's standalone host now calls Lambda's shared `configure-host` target
  with its actual Input and Radiant roots before requesting runtime archives.
  Previously it only checked that generated Makefiles existed.
- General format dispatch now works with a caller-owned Input. Runtime parsing
  copies ordinary results before releasing the parser pool. HTML fragments
  use the same scope. Restricted resource builds keep their existing dispatch.
- Lazy archive nodes use GC-managed structural wrappers with a shared native
  pool owner. Child wrappers retain the owner independently of their parent.
  Returned ordinary values and diagnostics copy into runtime ownership.
- Archive member and nested-archive Inputs belong to the outer archive pool.
  Native cached values never refer to a runtime heap.
- XML tag/field/symbol namespaces copy into cached runtime-owned targets,
  including lexical prefix hints. The formal rules did not change.
- Verified: generator self-tests (compiled A → B → A and profile switches,
  no-op rebuild, and actual Radiant caller sequencing), 29 native Input tests,
  39 native ZIP tests, and all 16 runtime lifetime tests.
- Restricted Input and runtime resource paths pass C++17 syntax checks with
  the existing strict compiler flags. The full IME application
  and non-macOS native builds were not run.
- Final full GC suite: **123/124 pass**. The existing `GCHeapTest.MarkSingleObject`
  expects a leaf on the grey stack although leaf marking bypasses that stack.
  It fails in isolation too; this existing issue is recorded in the Lambda
  issue ledger. No GC implementation or assertion was changed for it.
- Final Lambda baseline with local networking enabled: **5,334 passed,
  0 failed, 6 skipped**. All 369 forced-GC MIR stress and 597 MIR emission
  cases pass. The earlier sandbox run's 17 socket/media failures all passed
  isolated network-enabled reruns too.
- Input aggregate: **5,248 passed, 9 local-socket failures, 1 skipped**, across
  5,258 tests in 103 binaries. All 14 loopback HTTP cases pass with networking
  enabled, including those 9 failures. This qualifies all non-skipped cases
  through the aggregate run plus that focused rerun.
- The normal standalone Radiant host build passes with current roots.
  `absolute_layout_within_border.html` exits 0 and writes its view tree; the
  optional missing `test_helper.js` is reported without a malloc/free trap.
  All 266 runtime and 35 adapter dependency files have zero `temp/tex-`
  snapshot references. No new browser geometry comparison is claimed.
- No release performance measurement is claimed.
- Evidence: `temp/build-input-lifetimes/`: `build-tests.log`,
  `final-lifetime-tests.log`, `final-gc-tests.log`, `final-lambda-baseline.log`,
  `input-baseline.log`, `input-network-enabled.log`, `ime-*-syntax.log`,
  `radiant-host-build.log`, `absolute-layout.log` and `absolute-layout-view.json`.
- Implementation and verification are complete; unrelated edits remain intact.

## Root causes and implementation

Premake's generated Makefiles do not treat changed include roots as changed
compiler inputs. A current runtime source file could therefore reuse an object
compiled with a benchmark snapshot's Input/Radiant headers. The new check runs
while Make reads each generated project, after its object and target paths are
known and before dependency files are included. Retirement avoids Make 3.81's
whole-second timestamp ambiguity and handles returning to an earlier root.
Radiant's former existence-only check could also use a stale generated source
selection while linking current native archives. The shared `configure-host`
target regenerates that selection with Radiant's current roots. Both normal
Lambda build paths use the same configuration target. The generator remains
the only writer of Lua build configuration (D9.1.5).
Shared generated Makefiles and output paths still require serialized builds.
The compiled regression covers returning to cached debug objects after a
release build overwrites the same executable path.

Previously, only explicit JSON, Mark and Markdown parses used a scoped Input.
Other formats and automatic detection registered Inputs in InputManager until
process cleanup. The dispatcher now accepts an existing Input, so runtime
parsing can choose an invocation pool without duplicating format selection,
flavor policy, byte admission, parser options or deferred Script handoff.

The existing value-copy traversal now preserves namespace targets, paths,
complex scalars, diagnostic storage and shared YAML aliases. Ordinary values survive the parser
scope through runtime storage and runtime-owned shapes (D3.4.3, D5.2.5).
Virtual archive values retain their parser owner through wrapper finalizers;
forwarded reads copy ordinary outputs or create another owning wrapper.
Archive snapshots reuse the existing byte-storage pressure accounting so
abandoned snapshots can prompt a collection.
The archive's native cache owns member Inputs in the same pool, so lazy reads
cannot accumulate process-owned Inputs after the archive becomes unreachable.
