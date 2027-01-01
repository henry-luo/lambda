# Lambda ledger implementation and performance follow-up

Scope: LR07-42 option A, LR07-71, LR12-24 tuning, boxed-map tail recursion,
context-owned libuv integration, LR13-9 qualification, and TS-3/TS-6 measurement.
This pass implements existing rulings. It does not change the formal specifications.

## Current checkpoint

- Updated: 2026-12-31, user-approved MIR follow-up. Main checkout `master`,
  starting commit `c54f1bc203c6c2ea0de48e2f4db2264dc1f38f35`; prior dirty
  changes and the earlier numeric/tail/validator fixes are preserved.
- User approved `mir-aarch64-lazy-wrapper-branch.patch` in the conversation.
  It is applied to MIR and recorded in `patches/` and `lambda/mir/VENDOR.md`.
  No additional approval is required for this repair (AGENTS.md rule 16).
- Private JS units again use first-call native generation. Relocatable shared
  images remain eager because their generator state is thread-confined
  (D8.4.2, D8.4.4, D6.3). The retained-closure/GC regression is restored.
- Added `JsMirBackend.LazyWrapperReachesNearAndDistantEpilogues`: sparse
  1 MiB/256 MiB code-holder spacing, branch preflight and execution with
  integer and float arguments. The isolated permanent-test extraction passes.
- `make verify-mir-patches` passes: vendor sources equal pinned upstream plus
  the complete recorded patch series, including the approved repair.
- Release candidate is built and archived with SHA256/source identity.
  The rebuilt native JS suite passes 876/876, including near/far wrappers,
  retained closure/GC and shared-code cache tests. MIR emission passes
  36/36; Hotwire AST/MIR/AUTO plus server contracts pass 5/5.
- Explicit-MIR JS file baseline passes 585/585 with local media/socket access.
  Test262 preflight passes 1/1 (five AST runner-contract fixtures); the full
  40,288-entry Test262 baseline has not been run in this follow-up.
- Evidence: `temp/ledger-performance/approved-mir/`. Its eager release
  control retains the final numeric/tail changes; `control-identity.json`
  records executable SHA256 and source selection.
- Earlier independent qualification: release MVP units 66/66, numeric/tail
  emission 4/4 and interpreter/JIT normal/forced/seeded GC 12/12; native
  concurrency 104/104. Broader debug MIR GC corpus 371/371; all 17 ordinary
  baseline sandbox failures passed outside the sandbox, with three skips.
- LR07-42 and TS-3/TS-6 are requalified and archived. LR12-24 and LR13-9
  retain the documented optimization/validator coverage residue. Full
  JS/document libuv host migration retains its separate Input/Radiant handoff.
- Performance qualification passes: five alternating Hotwire pairs improve
  median startup by 32.3%; four concurrent clients improve by 34.4% in one
  group per build. All exact goldens pass. Four warmed JS kernels remain
  within 1.1% across seven alternating pairs each. LR07-71 is refreshed.
- The ordinary Lambda baseline passes with local socket/media access:
  5,350 passed, three documented validator skips, zero failures. It includes
  601 MIR emission cases, 371 forced-GC cases and 66 MVP ownership units.
  The approved patch follow-up is complete; the residual scopes above remain.

## Implemented changes

### Boxed-map tail recursion — D6.3.1–4, D8.2.6

The active MVP tail-call gate rejected every open Item parameter, even when
its next argument satisfied the same open admission contract. It now admits
replacement Items without a capture home. Existing exclusions for captures,
cleanup, task scopes, shared homes, dependent/optional parameters and variadics
remain. All new arguments are evaluated before any parameter register changes.
The emitter's existing root liveness sees those canonical-register writes at
the loop edge. No native-stack scanning or new root protocol is introduced.
The fixture checks replacement maps, simultaneous argument swapping and an
unchanged original map. The manual depth probe checks 300,000 replacements.

### Private JavaScript native generation — D8.4.2, D8.4.4, D6.3

Restored after the user-approved MIR repair. The near/far native regression,
retained closure and shared-code cache checks pass; see the follow-up below.

`lower_pass` linked every private function eagerly and then requested each
native address again. Private units now link through MIR's existing lazy
interface and publish stable entry thunks. Their retained execution owns both
the MIR body and generator until teardown, including deferred first calls.
Relocatable shared images finish generation before publication: their MIR
contexts can be read by concurrent evaluators, so lazy mutation there would
require a separately qualified ownership/concurrency design. Explicit MIR
still executes MIR; no source is replayed through AST.

### Numeric admission — D7.1.3, S7.9.3

The numeric outcome join already computed a native successful result, but a
proved scalar admission decoded its boxed join again. `MirValue` now carries
that native register as a success witness. Only the accepted admission edge
can consume it. The original Error Item and ordered operand evaluation remain. When an
already boxed successful domain exactly matches the receiving contract,
admission also reuses that Item without decoding or reboxing. A pre-emitted
nullable-admission join must finish normally; it cannot use the early-return
optimization. The expanded fixture covers nullable success, absence and Error.
The first candidate faults on that new nullable probe; the final gate excludes
its pending join (`numeric-nullable-first-candidate.log`).
The reduced integer probe drops from 40 to 32 integer unboxing calls, from
36 to 32 boxing calls, and from 1,262 to 1,174 tab-prefixed MIR records. The
integer fixture pins its boxing-call reduction from 15 to 13. These counts
are structural diagnostics; release measurements are reported separately. General literal-slot proof precision and
keeping native/error pairs throughout arithmetic remain separate residue.

### Validator requalification — S16.9.5, S11.1.1v3, D9.4.6

All original 87 disabled cases were run independently before and after path
repair. Fifty-eight unambiguous stale fixture references were repaired. The
old JSON profile schema used nullable fields for optional presence, repeated
one-item arrays for homogeneous runs, and omitted its documented integer
status arm. The fixture now expresses its documented data under the current
rules. Its full and minimal JSON cases pass; their invalid neighbors retain
negative assertions. Eight passing disabled cases are restored.

CLI validation also bypassed the existing format-aware validator helper. It
now reuses that helper so an XML parser envelope is not compared with the
user's document-element type. This shares `unwrap_xml_document` rather than
copying its logic.

The cookbook case no longer crashes but its schema still models child
elements as attributes and omits namespace identity (S8.2.2v6, S11.1.6v3).
Its real test body remains runnable with `--gtest_also_run_disabled_tests`.
Three other old skips have no input or assertions. Separate probes show that
the default XML input accepts mismatched tags, duplicate namespace declarations
and invalid UTF-8. This pass does not invent a strict-XML policy for those empty
legacy cases. Their skip reasons now describe the observed limitation.

## Hotwire lazy-generation qualification failure

Historical initial failure, repaired by the user-approved patch below.

The explicit-MIR Hotwire parity arm faults with SIGBUS before its first output.
AST and AUTO pass. The crash PC is in non-executable malloc storage, while
registers already contain the lazy wrapper's MIR context, function and hook.
MIR's ARM64 `_MIR_get_wrapper` emits only an immediate branch to its shared
wrapper epilogue, masking the displacement to 26 bits after an assertion.
That branch cannot reach an epilogue more than 128 MiB away. The independent branch-encoding probe below confirms the range defect;
vendor source was unchanged at that milestone. The prepared range-checked
absolute-branch patch was then approved by the user and is now applied and
recorded in `patches/` under rule 16.

The standalone range probe confirms that defect without executing guest code:
with the two code holders 256 MiB apart, its wrapper at `0x1144e0000`
branches back to `0x1144e0000` instead of the shared epilogue at `0x1044e0000`.
The probe and proposed patch do not modify vendor source. LLDB could not launch
the CLI within its diagnostic deadlines; the independent allocator/encoding
probe supplies the concrete range evidence instead.

## Remaining provider handoff — D7.5.1–2, D9.1.1v4

The full native concurrency gate passes 104/104, including the original
20-second shared chart/PDF phase and private-slab teardown. This requalifies
the already implemented independent scheduler providers; it does not migrate
JS/document hosts. Remaining consumers include `js_event_loop.cpp`,
`dom_fetch.cpp`, `jube_registry.cpp`, the Radiant module event bridge, and
Radiant's render-export host leases.

The Input instance API provides loop ownership, run/checkpoint/drain and
busy-refusing destruction. Generation-safe cross-thread async sends, leases,
abandonment and active host selection remain process-global. A complete host
migration must provide those capabilities for each owner and make nested
host/evaluator attachment explicit. It must preserve microtask-before-Lambda
macrotask ordering and cannot serialize all contexts behind the global loop.
Input's owner instructions require a handoff for sibling blockers. The
remaining migration is left open rather than replacing only loop pointers.

## Release control identity

`make release` completed with the three compiler files at their original HEAD
versions. All unrelated dirty changes and the validator repairs remain. The
archived executable is `temp/ledger-performance/release-control.exe`; its
SHA256 and exact source selection are in `release-control-identity.json`.
The release debug-marker count is zero. The first local-array measurement was
discarded because default float formatting rounded its checksum. The probe now
prints an exact integer checksum outside its timed interval. No measurements
from debug hosts are used as performance evidence.


## Final release measurements — D4.3.1–2, D7.1.3, D8.2.6

These measurements qualify the earlier numeric/tail phase; the approved MIR
follow-up below supersedes its eager-JS policy. Both binaries include the
pre-existing dirty tree and validator repairs.
The control uses original HEAD compiler files. The final candidate adds open
Item tail admission and numeric outcome/transport reuse; JS remains eager.
Both use the release split/LTO profile. Exact host and source identities are
in `temp/ledger-performance/release-{control,candidate}-identity.json`.

Nine alternating control/candidate pairs verify every non-timing output
against its golden or exact independent checksum. The longer numeric kernel
runs two million iterations; its final medians are 30.979 and 29.954 ms, a
3.3% improvement. Across the selected standard rows, changes range from
−1.5% to +0.7%, apart from the 21–24 μs sieve samples where timer granularity
makes percentages unhelpful. AUTO `knucleotide` varies by about 3% in its
short execution interval; process wall is 16.092/16.408 ms. No systematic
cold-compilation improvement from the numeric/tail changes is claimed.

The final candidate's within-binary local/type comparisons are:

| Probe | Inferred/direct (ms) | Typed/local-bound (ms) |
|---|---:|---:|
| Local `int[]` updates | 0.149 | 0.148 |
| Local `float[]` updates | 0.136 | 0.133 |
| Map producer | 2.872 | 2.940 |
| Standard sieve | 0.023 | 0.021 |
| Standard AWFY nbody | 2.145 | 1.388 |
| Standard matmul | 3.957 | 3.965 |

The annotation probes differ only in the local annotation and check the
exact checksum 78,225,024. The map probes check 40,000,000,000. Both map
producer bodies and both inlined loop bodies contain one `map_alloc_for_type`
call; neither uses the retired region-producer gate. The local binding adds
16 tab-prefixed MIR records in the main body and measures 2.4% slower in this
campaign, far below the historical allocation-path claim. These are bounded
requalifications, not a guarantee that every annotation or local is free.

Artifacts: `release-paired.json` (162 golden-checked runs),
`candidate-local-measurements.json` (54 checksum-checked runs),
`typed-release-control.json` (`run_benchmarks.py --typed`, seven runs), and
`map-emission.json`. MIR dumps are written with an explicit path and logging
available; `--no-log` suppresses dump instrumentation.

The eager Hotwire release control preserves the exact golden in three runs:
median wall 6.213 seconds, about 1 GB RSS. The final eager candidate also
preserves it (`candidate-eager-hotwire.json`). At that milestone, the unsafe lazy proposal was neither timed nor enabled.
The user-approved repair and subsequent lazy qualification are recorded below.

## Approved MIR repair and release qualification

The user approved the vendor repair on 2026-12-31. The applied patch is
`patches/mir-aarch64-lazy-wrapper-branch.patch`, documented in MIR's vendor
manifest. `_MIR_get_wrapper` retains ARM64's immediate branch when its signed
displacement fits; otherwise it loads the full epilogue address into x9 and
branches indirectly. The existing publication retry accounts for the longer
wrapper. The root cause is address-range truncation, not a JS semantic rule.
Private JS units can therefore use MIR's existing lazy interface while their
retained owner keeps the MIR body and generator alive (D8.4.2, D8.4.4, D6.3).
Shared relocatable images retain eager generation before publication.

`make verify-mir-patches` passes against pinned upstream plus every recorded
patch. The permanent native regression reserves sparse code holders 1 MiB
and 256 MiB apart, checks the branch before executing it, and verifies integer
and floating argument preservation. The native suite passes 876/876, MIR
emission 36/36, explicit-MIR JS file baseline 585/585, and Hotwire
AST/MIR/AUTO plus server checks 5/5. Test262 preflight passes 1/1, covering
five AST runner-contract fixtures; the full Test262 baseline was not run.

Release control and candidate both include the final numeric/tail changes
and the prior dirty tree. Only the wrapper repair and private-unit generation
policy differ. Executable SHA256 values are:

- Eager control: `14ba38cad47edfeefdf5d5e1da88847f5226d05c5bd088a86f20f23df61a9a2c`.
- Lazy candidate: `22a45dd020dfd9667b525f6b8db3b9f1161bbdef1bc8a3150b77d38b38b3206c`.

Both are archived under `temp/ledger-performance/approved-mir/`, with source
hashes and profile identity in `control-identity.json` and
`candidate-identity.json`. No debug timings are used. Five alternating release
pairs check the exact Hotwire golden on every run:

| Probe | Eager control | Lazy candidate |
|---|---:|---:|
| Serial startup median | 6.347 s | 4.294 s |
| Serial peak RSS median | 997,326,848 B | 1,001,406,464 B |
| Four concurrent clients, per-client median | 9.733 s | 6.383 s |

Serial startup improves 32.3%. The concurrent comparison improves 34.4% in
one four-process group per build (eager first); it is a bounded load probe,
not evidence that the original sporadic 30-second deadline is eliminated.
Peak RSS remains near 1 GB; no memory reduction is claimed. Concurrent runs
also preserve the exact golden. Evidence: `hotwire-paired.json`,
`approved-concurrent-eager.json`, `approved-concurrent-lazy.json`.

Four canonical JS kernels are copied under `temp/` with one warmup inserted
before their existing timed interval. Seven alternating release pairs per
kernel preserve all non-timing output, pinned to explicit MIR:

| Warmed execution median | Eager (ms) | Lazy (ms) |
|---|---:|---:|
| NBody | 109.908 | 110.832 |
| Richards | 182.463 | 180.854 |
| DeltaBlue | 78.658 | 77.825 |
| Fib | 0.675 | 0.680 |

All warmed medians remain within 1.1%; these selected probes do not establish
a universal steady-execution bound. Evidence: `js-warm-paired.json` and
`measure-js-warm.py`. The ordinary debug baseline runs after these release
measurements; it must not supply performance samples.

The final `make test-lambda-baseline` completes successfully outside the
sandbox with local fixture access: **5,350 passed, three skipped, zero
failed** out of 5,353 tests. The skips are the documented empty XML validator
cases. Included gates pass 601/601 MIR emission cases, 371/371 forced-GC
cases, 66/66 MVP emission/ownership units, 2,512/2,512 Lambda cases and
585/585 JS cases. Evidence: `approved-mir/lambda-baseline.log`. This target
leaves `lambda.exe` as a debug host; release evidence remains in the archived
binaries above. `git diff --check` and release source/executable identity
verification pass after qualification.
