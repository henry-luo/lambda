# Radiant Scene3D gaming implementation

**Started:** 2026-10-28. **Status:** M0 relocated with focused passing evidence;
M1 coordination and M2 discrete geometry/resources, exact queries/casts and the
first single-sphere CCD profile are implemented, with focused passing evidence
and recorded qualification limits. M3 joints, sampled-world capsule movement,
physical bone bindings and live ragdoll handoff/recovery/replay are implemented
with focused passing evidence. Broader M2 CCD, remaining M3/M4 profiles and
M5 wider native plans/pose profiles, remaining M6–M12 mechanisms and deferred M13 Lambda
packages are outstanding. Bounded M5 masks/reference poses, transactional
reconciliation with semantic track mapping, timing snapshots, marker/completion
provenance, translation/quaternion roots, fixed-up capsule consumption, copied
playback batches and authored cue replay are implemented, with qualification
recorded below. Bounded local/world-space CPU/GPU mesh emitters, mesh-surface births and CPU
sampled-world scene collision/contact batches, analytic GPU planes/spheres, bounded seeded temporal noise, color/opacity with per-emitter depth ordering, texture sheets, velocity curves, billboard presentation and bounded CPU/GPU ribbon trails and copied spawn commands provide partial M6 profiles; their qualification
and remaining scope are recorded in the current components below. The M7 shared
decoded-PCM output/lifetime/clock foundation, scene spatialization and bus/DSP
graphs and native sample cue queues are implemented and qualified with recorded
limits. Explicit offline render jobs are implemented and qualified with recorded
limits below. MIDI/speech named-route adapters are implemented with focused
evidence; aggregate reruns after the shared-core merge remain outstanding. Provider export, shared video-track output and
ratified capture remain subsequent native M7 work.
Native graph/grid shortest paths, Scene3D asset ownership and point-agent
surface corridors/grounded waypoints, clearance cells/polygon regions and
source-bake jobs are implemented. Explicit links are implemented with focused passing evidence and recorded
aggregate limits. Bounded baked-surface capsule agents now include native ramp
and step following, bounded neighbor avoidance and atomic controller-target
batches. Bounded dirty-tile rebakes now reuse raw clearance/source snapshots
and publish through the existing generation checks; qualification is recorded
below. Broader profiles and the recorded qualification limits remain open;
the full native gaming roadmap is not delivered.

Design: [Radiant_Design_Scene3D.md](../radiant/Radiant_Design_Scene3D.md).
The user authorized implementation of the native M0–M12 scope. On 2026-10-29,
the user removed all editor/authoring UI from the proposal. Delivery now covers
runtime features, script APIs, validation/serialization and inspection data;
visual editors, preview panels, scrubbers, overlays and dedicated authoring
tools are excluded. Earlier editor references below are historical and no
longer define outstanding work. The four Lambda Script gameplay algorithm
scopes in design §13 remain KIV, with inspection records rather than new UI.

The user then separated delivery into core C/C++ services (M0–M12) and one
later Lambda Script package phase (M13; design §11.2). Logical animation graphs
and blend weights, navigation/movement policy, particle presets/composition,
audio orchestration, lighting/bake helpers and deformable factories now belong
to M13. Earlier phases provide native kernels, safety checks, snapshots and
minimal host bindings/fixtures; no interim C++ implementation of that policy
is requested. Existing packages and implemented behavior remain supported.
This roadmap supersedes earlier phase allocations in the historical entries.

Preserve **S12.1.1v3 / S12.1.5v2**, **D10.1.7**, **D5.5.1–D5.5.3**,
**D6.3.3**, **D9.1.1–D9.1.3**, **D9.4.4–D9.4.5** and **D9.5.6–D11.3.1**
in the [formal semantics](../../doc/Lambda_Formal_Semantics.md) and
[formal design](../../doc/Lambda_Formal_Design.md). This implementation record
does not revise those contracts.

## Delivery sequence

| Stage | Outcome | Status |
|---|---|---|
| M0 | Existing Scene3D sources live under `radiant/scene3d/`, with corrected consumers/build discovery and unchanged behavior. | Implemented; current aggregate qualification recorded below |
| M1 | One native scene coordinator, fixed tick phases, reconciliation, capabilities/counters and the later package command/snapshot boundary. | Coordinator and copied generation/target-tick animation batches implemented; other command consumers and whole-tick transactions pending; current aggregate qualification recorded below |
| M2 | Capsule/convex/mesh queries and bounded CCD. | Discrete geometry/resources, exact overlaps, translation casts, all-hit queries and single-sphere CCD implemented; current aggregate qualification recorded below; broader CCD remains open |
| M3 | Joints/motors, character movement and ragdoll integration. | Joints, sampled-world capsule movement, physical bone bindings and live ragdoll modes/replay implemented; focused checks pass, current aggregate qualification recorded below; animated batch sampling, pushing/future-motion and wider CCD coupling pending |
| M4 | Navigation assets, A*, agent movement and avoidance. | Graph/grid A*, Scene3D assets, point-agent surfaces, clearance bakes/source jobs, explicit links and bounded capsule agents with terrain following, priority-aware local avoidance and atomic target batches implemented; focused/current aggregate gates pass with recorded profile limits; bounded dirty tiles implemented; broader profiles and performance qualification remain pending |
| M5 | Native clip/layer sampling/blending, masks, timing/root motion, crossfade commands and snapshots. | Masks/reference poses, semantic track reconciliation, timing snapshots, marker/completion provenance, translation/quaternion root extraction and capsule consumption implemented; copied playback/transition batches and authored cue replay implemented; wider plans/pose profiles and qualification pending; logical graphs/blend-space weights moved to M13 |
| M6 | Native CPU/GPU emitter/update/collision/curve kernels, trails and bounded spawn queues. | Bounded local/world-space CPU/GPU emitters, area-weighted mesh-surface births, rotation/velocity curves and CPU sampled-world sphere collision/contact batches implemented; qualification recorded below; analytic GPU plane/sphere collision, bounded seeded CPU/GPU noise, color/opacity with per-emitter depth ordering, texture sheets, billboard presentation and bounded CPU/GPU ribbon trails and copied spawn commands implemented and qualified with the recorded limits; depth collision awaits M9; presets/effect/sub-emitter rules moved to M13 |
| M7 | Native spatial audio, bus/DSP execution, sample scheduling and microphone acquisition. | Shared decoded/video output, scene clips/sources/listeners, spatialization/Doppler, named bus/send/solo graphs and ordered DSP, tail-aware lifetime, sample-time cues, MIDI/speech/video routes and explicit PCM/WAV jobs with prepared provider snapshots are implemented and qualified with recorded limits. USER ratified capture as D11.3.2; its macOS core acquisition, bounded reads, lifecycle and dry/named bus monitor routing are qualified below. Other OS capture backends and physical/release/integration qualification remain open; music/voice/occlusion policy and factories remain M13 |
| M8 | Genuine 2D physics/controller/navigation integration. | Pending |
| M9 | Shared depth/normal passes, SSAO, SSR and DOF. | Pending |
| M10 | Lightmap/probe baking and explicit bake jobs. | Pending |
| M11 | Budgeted dynamic indirect lighting and volumetric fog. | Pending |
| M12 | Surface soft-body kernels and combined native-service qualification. | Pending; topology/pin/material factories moved to M13 |
| M13 | Dedicated Lambda packages for graph control, policy, factories/presets, orchestration, serialization and deterministic decision replay. | Deferred until M0–M12 native acceptance; active requested scope, not KIV. Particle emitter/control builders and validation landed early on request (2026-11-26) |

## M0: source relocation

**Outcome:** preserve current native rendering, scene physics, shared animation,
WebGL and export behavior while giving Scene3D one owned source directory.

**Owner and cause:** the existing Radiant build source pattern only discovers
top-level `.cpp` files. Moving the sources without updating discovery, relative
includes and explicit consumers would omit their definitions or reuse orphaned
archive members. Developer Guide §7.3 describes the archive hazard.

**Scope:** move the twelve files in design Appendix A, correct source/header
references and source links, and keep reusable graphics, animation, physics and
audio providers in their existing layers. Source behavior changes wait for M1.

**Acceptance:** the native host and Scene3D test targets build from the moved
sources; current numerical/render/ownership/lifecycle cases pass; old source
paths have no live consumers; source/header counts do not grow; the applicable
Radiant aggregate and module-boundary gate run without weakened assertions.

**Verification budget:** capture the existing focused native result, perform
the move/build, run Scene3D/shared-animation/WebGL consumers, then qualify the
Radiant milestone aggregate once. Check includes, generated build discovery,
header relocation accounting and diff whitespace. Additional checks require a
new failure or code change that warrants them. Artifacts live under
`temp/scene3d-gaming/`.

**Pre-existing limit:** before edits, the coherent-header lint reports 70
Radiant headers against its 24-header cap, with no newly introduced violations.
Retain that failure and cap; relocating existing headers must not conceal the
debt or add new header exceptions.

### M0 evidence

- All twelve files moved; a content comparison against HEAD verifies that the
  relocation itself changed only includes. Shared providers stayed in place.
- Updated both monolithic `source_dirs` and static-library `source_patterns` in
  `build_lambda_config.json`. Purged orphaned objects, dependency files and the
  old Scene3D-bearing archive before rebuilding. No generated Lua was edited.
- Before relocation, native Scene3D passes **81/81**. After relocation,
  `make test-scene3d` passes **104/104** integration/contract cases and **81/81**
  native cases. Build, relocation-content, whitespace and four header-ratchet
  regression checks pass.
- The broader Radiant run returned nonzero. Its UI run records
  `diff_repository` at 12/14 assertions; a later separate result for that fixture
  records 14/14. Shared layout reports changed during inspection, so the run's
  fallback 0/3294 layout summary is not a usable layout qualification receipt.
  The later layout report records 3152 full passes, 136 partials and six
  failures. Neither result is a green aggregate. Use an isolated output root
  for the next qualification, rather than interpreting replaced shared files.
- The header ratchet still reports **70/24**, with no newly introduced header
  violations. Its cap and existing-debt reporting were preserved. The checker
  now enumerates individual untracked headers and recognizes unambiguous
  same-name moves of deleted tracked headers; copies/new headers still fail.

Artifacts: `temp/scene3d-gaming/m0-before.json`, `m0-scene3d.log`,
`m0-radiant-baseline.log`, `m0-relocation-check.txt` and `m0-build.log`.

## M1: scene coordinator

**Outcome:** one document-owned coordinator and scheduler entry per scene,
reusing existing physics, mixer, event queue, native ownership and precise roots.

**Owner and cause:** physics and animation previously registered independent
clock drivers. Frame sampling and service lifetime had no shared scene boundary.
The new `scene3d_runtime.cpp` owns phase order, fixed-tick pacing, pause/step,
time scale, debt/error counters and scheduler lifetime. The renderer retains
that runtime across camera edits, compatible regeneration and context recovery.

**Compatibility:** active physics uses bounded fixed ticks. Animation-only
views sample the selected virtual frame directly (**D10.1.7**); their fractional
sample is accounted for when physics joins at the next fixed boundary. The
existing `NativeClipUsesDocumentSchedulerAndParksAfterClampedFinish` fixture
remains unchanged. A paused or idle service does not leave a second driver.

**Public surface:** `lambda.scene.runtime` supplies procedural `play`, `pause`,
`step`, `seek`, `reset`, `snapshot`, `time_scale` and `capabilities` through the
existing `radiant-dom` module (**S12.1.1v3 / D9.5.6**). Seek/reset rebuild
physics from authored input, suppress replay cues and stop at a fixed-tick
boundary within 100000 ticks; they do not restore live command history.
Snapshots and capability reports do not advance state. Unsupported later-stage
features report false instead of acquiring placeholder implementations.

**Rooting:** commands remain rooted while service preparation or event creation
can allocate (**D6.3.3**). State results are built with `RootedValueBuilder` and
returned directly; its VMaps are not fed into an authored-Map command reader.

**Acceptance:** exact shared animation/body motion; one driver; bounded catch-up
with retained debt; no extra tick on repeated reads/timestamps; pause/manual
step/time scale; fractional visual-to-physics handoff; authored-state seek/reset;
camera/context preservation; detached-scene cleanup; live Lambda/JS host calls;
and collecting/poisoning GC at the native boundary.

**Verification budget:** focused native runtime/physics/animation/GC checks,
then the complete existing Scene3D/View controls. Follow with required core and
Radiant qualification under isolated artifact roots and the module-boundary
check. Rebuild before consumers; never replace a host while a gate uses it.

**Focused evidence:** the complete Scene3D group passes **106/106** View/contract
cases and **84/84** native cases. The runtime command fixture also passes all
**22 assertions** with collection forced on every allocation and freed memory
poisoned. The unchanged legacy timing fixture passes. A subsequent live
`max-substeps` reconciliation fix is covered by the retained-debt native case
and the M1 aggregate below.

The first core baseline passes **6272/6273**. Its one failure is the Greetings
popup undo/redo fixture still calling removed model-local history helpers. The
application and the fixture's earlier checks use the shared document package.
Updating those three calls to the shared API restores the existing golden;
the focused test passes. The fresh `make test-lambda-baseline` passes
**6273/6273** runtime checks and **8385/8385** including input checks. Its native
script runner passes **1894/1894**. Artifacts are isolated under
`temp/scene3d-gaming/m1-core-results-final/`; the gate log is
`temp/scene3d-gaming/m1-core-gate-final.log`.

The module-boundary gate builds its validation DSOs, then rejects six existing
deferred imports in DOM selection, repaint and media-source integration. Their
call sites precede this change; no allowlist is expanded. The gate remains
nonzero (**140 imports / 165 baseline**, including the six unlisted symbols).
See `temp/scene3d-gaming/m1-module-boundary.log`. Required lint, whitespace and
the four header-ratchet regression checks pass; the pre-existing header-count
failure remains as recorded under M0.

The isolated Radiant aggregate finishes with **6476 passes, 140 partials, six
failures and two skips**. Native Scene3D passes **84/84**, UI automation
**743/743**, and View **246 passed / one skipped**. The six layout failures
repeat the earlier text/inline/sizing result: **3152 full passes, 136 partials,
six failures**. No Scene3D failure is reported. This is a qualification limit,
not a green Radiant baseline. Artifacts:
`temp/scene3d-gaming/m1-radiant-results/` and `m1-radiant-gate.log`.

## M2 first delivery: capsule collision profile

**Outcome:** authored capsules participate in the existing native solver and
queries, providing the collision primitive needed by the later character
controller. This is a bounded first delivery within M2, not completion of the
convex, mesh/heightfield and CCD profiles.

**Owner and scope:** extend `lib/physics/` geometry, mass properties and narrow
phase, then admit the descriptor through the existing shared scene compiler.
Keep both batch Lambda physics and live Scene3D on that provider (**D9.4.4**).
Use local-Y capsules with radius and a cylindrical `height` (zero admits a
sphere); rotations and compound offsets retain their existing meanings.

**Acceptance:** capsule mass/inertia and offset impulses; vertical and horizontal
floor contacts; sphere/capsule and rotated capsule pairs; exact point/ray tests
including end caps and inside starts; sensor/filter behavior; invalid dimensions
rejected atomically; live descriptor edits preserve simulated body state.

**Verification budget:** focused C solver regressions, batch-script goldens and
one live Scene3D case, followed by the required aggregate gates after this
delivery stabilizes. General convex recovery, environment BVHs, exact swept
queries and CCD remain subsequent M2 work; none is reported available early.

**Implemented:** `PHYSICS_CAPSULE` shares the native round-shape geometry with
spheres. Segment/segment and piecewise-quadratic segment/box distance feed the
existing contacts and sensors; intersecting box segments use separating-face
normals. Horizontal capsule/box support retains endpoint contacts. Cylinder
and hemisphere masses/inertias combine in the existing compound-body frame.
Point/ray queries test the cylinder and hemispheres in collider-local space.
The shared scene compiler admits `height`, including metadata authoring.
Existing sphere/box mass arithmetic is retained. Runtime capabilities add
`rigid_capsule:true`, with CCD/navigation/graphs still false.

**Focused evidence:** **24/24** native physics tests, **85/85** native Scene3D
tests and **106/106** Scene3D View/contract tests pass. The new batch capsule
golden returns `[]` on interpreter and JIT, also with forced collection and
freed-memory poisoning. The authored-DOM case verifies height edits preserve
tick, body pose/velocity and the scene runtime. Integer-cast lint, whitespace
and header-ratchet regression checks pass. A final mass-arithmetic preservation
edit is included in the following aggregate qualification; focused receipts
precede that edit. The final core/Radiant receipts below use M2 artifact roots
because the shared physics descriptor/provider changed.

**Final core receipt:** `make test-lambda-baseline` passes **6274/6274** runtime
checks and **8386/8386** including input, with **1895/1895** in the native script
runner. The new capsule golden is included. The final native physics build
passes **24/24** after the arithmetic preservation edit. The live runtime
fixture passes **23 events / 22 assertions** with forced/poisoned GC on the
final host. See `m2-core-gate.log`, `m2-core-results/`, `m2-physics-final.json`
and `m2-runtime-forced-gc.json` under `temp/scene3d-gaming/`.

**Final Radiant receipt:** the required aggregate exits nonzero with **6270
passes, 136 partials, seven failures and one skip**. Six failures reproduce the
same layout result (**3152 full passes / 136 partials / six failures**). The
remaining failure is a render-adapter idle timeout after its log prints the
passing baseline verdict. Native Scene3D passes **85/85**, UI automation
**743/743**, and View **246 passed / one skipped**.

The render adapter then passes both a direct isolated run and an isolated
selection through the original shared harness: **207 passes, four expected
partials, one skip, zero failures**. Its stall is not reproduced and the cause
is unconfirmed; no timeout, assertion, baseline or harness code is changed.
Keep the failed full-run receipt under `m2-radiant-results/`, with separate
`m2-render-isolated.json` and `m2-render-harness-results/` receipts. Neither
those reruns nor the standing header/module-boundary debt make the aggregate
green. No Scene3D or physics regression is observed in the selected checks.

The capsule delivery is complete within its stated discrete-contact/point/ray
profile. Continue M2 with general convex collision, environment meshes and
heightfields, exact overlaps/casts and bounded CCD; M3–M12 and the KIV boundary
remain as listed above.

## M2 next delivery: convex hulls and closest-point queries

**Outcome:** admit bounded 3D convex point clouds for static, dynamic and
kinematic bodies through the same C provider and Mark/DOM compiler
(**D9.1.1–D9.1.3 / D9.4.4**). Preserve pure batch calls and procedural live
ownership (**S12.1.1v3 / S12.1.5v2**).

**Scope:** cook a closed convex hull from 4–64 finite local vertices, with
coplanar face merging, exact uniform-density volume/centre/full inertia,
polytope contact manifolds, primitive/hull contacts, point/ray tests and bounded
GJK closest-point queries between named colliders. World creation and compatible
configuration edits copy geometry; rejection keeps existing geometry and simulated state.
Inline authored vertices are admitted first; referenced resources, concave
environments, shape casts and CCD remain later M2 work.

**Acceptance:** tetrahedron mass and off-diagonal inertia; a point-cloud cube
matches analytic box physics; rotated hull/box/hull contacts and stable floor
rest; sphere/capsule versus hulls; separation versus AABB false positives;
closest-point witnesses versus analytic primitive oracles; duplicate/interior
points and invalid lower-dimensional clouds; source-buffer ownership and
atomic geometry edits; live DOM edits retain world/runtime and repeated
reads do not recook unchanged geometry. Explicit errors cover quotas,
degeneracy and exhausted distance iteration budgets.

**Verification budget:** focused native geometry/solver tests, interpreter/JIT
goldens and a live Scene3D regression, with forced/poisoned GC at the authoring
boundary. Then required core and Radiant aggregates once, using isolated
`temp/scene3d-convex/` artifacts. Preserve failing receipts and isolate only
failed components; do not weaken existing gates or unrelated baselines.

Background references: [Oxford's GJK research page](https://www.cs.ox.ac.uk/stephen.cameron/distances/)
and [Mirtich's polyhedral mass-properties work](https://people.eecs.berkeley.edu/~jfc/mirtich/massProps.html).
The implementation is Lambda-owned; no third-party source is copied or patched.

**Implemented:** `physics_geometry.c/.h` owns cooking, polygon faces/edges,
polyhedral integrals, support mappings, SAT/clipped manifolds, segment/triangle
witnesses and bounded GJK. Analytic primitive fast paths remain in the shared
solver. Its collider arrays stage freshly owned hulls before replacing old
geometry, and rollback restores body state and prior hull ownership. Shared
clipping/segment helpers were promoted, not copied into a second provider.
The scene compiler admits nested/flat arrays and numeric text, binds pointers
after its point buffer has finished growing, and compares content rather than
pointer addresses during reconciliation. Rejected compatible edits have a
distinct refresh result, preserving the old live world instead of destroying
it through the structural-replacement path (**S12.1.5v2**).

**Focused receipts:** all **36** native physics, **86** native Scene3D and
**107** View/contract cases pass. The new live case passes all **17 assertions**
under forced/poisoned GC. The convex batch golden passes interpreter and JIT
with the same GC stress. Integer-cast lint, diff whitespace and the four header
ratchet regressions pass. The boundary gate builds its DSOs and retains exactly
the six previously recorded deferred imports (**140 / 165**); no new allowlist
is added.

**Sanitizer coverage:** all **36** native physics cases pass with the solver,
geometry and test sources instrumented by AddressSanitizer; object symbols
confirm instrumented memory accesses. The ASan host also passes the batch
golden on both tiers with forced/poisoned GC after linking those native objects.
Native test instrumentation uses `debug_asan_native` with explicit
`CFLAGS/CXXFLAGS/LDFLAGS=-fsanitize=address`; normal test executables are
restored afterward. Leak and container-overflow checks are disabled; this is
address/lifetime coverage, not a leak qualification. Live async ASan aborts in
`fiber_stack_prime` and reproduces in the existing non-convex runtime fixture;
see [LR12-43](<../Lambda_Issue_Ledger (fixed).md#lr12-43>). The cause is not confirmed and
the failure is retained; no async fixture or sanitizer stack check is weakened.

**Initial core receipt:** the required gate records **8390/8391** including input,
with **6278/6279** runtime checks. All **1896/1896** Lambda script cases pass,
including the new convex golden. Its one failure is
`Tiers/HotwireHttpTest.ClientAndServer/1`: output stops after the initial frame
load rather than reaching the remaining HTTP/navigation assertions. That exact
test passes in isolation with its unchanged golden. Retain the nonzero
aggregate and the isolated pass; do not infer a green full gate from them.
Artifacts: `core-gate.log`, `core-results/`, `serve-isolated.json` under
`temp/scene3d-convex/`.

**Radiant receipt:** the required aggregate completes with **6479 passes,
140 partials, six failures and two skips**. Its native Scene3D group passes
**86/86**, UI automation **743/743**, and View **247 passed / one skipped**.
Render comparison passes **207 cases**, with four expected partials and one
skip. All six failures are the previously recorded text/inline/sizing layout
cases (**3152 full passes / 136 partials / six failures**). The failed receipt
is retained under `radiant-results/` with `radiant-gate.log`; the render-adapter
timeout from the earlier capsule aggregate is not reproduced in this run.

**Final core receipt:** the unchanged required rerun passes **8391/8391**:
**2112/2112** input and **6279/6279** runtime checks, including the HTTP suite
at **152/152** and the native script runner at **1896/1896**. No assertion,
concurrency setting or expected output is changed. Keep the initial failure
and `core-final-results/` / `core-final-gate.log` separately.

Final acceptance review added one positive rotated-overlap case, complementing
the earlier rotated-separation case. All **36/36** physics cases pass both
normally and with the solver/geometry/test sources instrumented by ASan; the
engine is unchanged from the aggregates. Final focused receipts are
`native-final.json` and `asan-native-final.json`. The ordinary test executable
is restored after sanitizer qualification. Header lint still records **70/24**
with zero new Radiant header violations; the new header is the shared lower
geometry provider. These standing limits and LR12-43 prevent a claim that all
qualification gates are green.

This delivery remains part of M2; mesh/heightfield
environments, geometry references, general shape overlaps/casts and CCD are
still pending.

## M2 third delivery: mesh and heightfield environments

**Outcome and scope:** admit indexed triangle meshes and triangulated XZ
heightfields for fixed/kinematic environment bodies, colliding with the existing
sphere, capsule, box and convex profiles. Share owned geometry, BVH traversal,
triangle features, queries and staged replacement in `lib/physics/` beneath
Mark and live Scene3D (**D9.1.1–D9.1.3 / D9.4.4**). Preserve procedural live
ownership and pure batch calls (**S12.1.1v3 / S12.1.5v2 / D6.3.3**).

The first profile includes finite inline indexed data, numeric height samples,
front/two-sided surfaces, exact-position welding, edge/vertex adjacency and
coplanar seam filtering, bounded contact manifolds, ray/surface-point queries
and convex-to-surface closest-point queries. Dynamic concave bodies and
mesh/mesh distance queries reject explicitly. Mesh resource references,
arbitrary shape overlaps/casts and CCD remain later M2 work.

**Acceptance:** primitive/convex rest on indexed floors; concave gaps do not
become solid hulls; winding/backfaces, rotated surfaces and moving platforms;
capsules/boxes cross coplanar triangulation seams; height samples and normals
match their declared tessellation; ray/BVH results match an independent flat
triangle oracle; sparse queries prune distant triangles; bad indices,
degenerate/nonmanifold geometry and exhausted work quotas return errors;
source buffers are owned; compatible edits/rejection preserve live state.

**Verification budget:** focused native geometry/solver regressions, paired
Lambda goldens on interpreter and JIT, and a live fixture under forced/poisoned
GC. Qualify native geometry with ASan, retaining the known LR12-43 live-async
limit. Then required core/Radiant gates once with isolated
`temp/scene3d-mesh/` receipts; investigate failures without weakening gates.

BVH background: [PBRT's bounding-volume hierarchy chapter](https://pbr-book.org/4ed/Primitives_and_Intersection_Acceleration/Bounding_Volume_Hierarchies).
The implementation extends Lambda-owned geometry; vendor code stays unchanged.

### Implemented environment profile

`lib/physics/physics_mesh.c` owns the cooked surface provider, below
`lambda/core/physics_scene.*` and the Radiant adapter (**D9.1.1–D9.1.3**).
Indexed CCW meshes and XZ heightfields admit fixed/kinematic owners, density
zero, rigid local poses and inline numeric data through Mark, metadata and HTML.
Heightfields use row-major samples, positive X/Z cell spacing and an explicit
upward diagonal tessellation; they are triangle surfaces rather than bilinear
patches or enclosed solids. Source buffers, including height samples, are copied.

Cooking welds exact positions, rejects degenerate/duplicate faces, invalid
indices, inconsistent winding and nonmanifold edges, builds edge adjacency and
bounded vertex fans, then constructs an immutable median-split BVH with four
triangles per leaf. Source vertices are charged before welding, preventing
repeated points from bypassing the world's owned-storage quota. Native limits:
65536 source points per world, 131072 triangles per surface, 262144 per world,
128 incident triangles per welded vertex and 8192 triangle tests per query or
contact pair. Exhaustion is an error, not a successful miss.

Triangle convex views reuse support maps, SAT/clipping, round/segment witnesses
and GJK without inventing volume/mass. Flat internal edge/vertex normals are
filtered, and coplanar constraints merge into at most 32 four-point patches.
Sharp creases retain actual triangle features; general crease-fan smoothing is
still partial. One-sided contacts admit a front-side convex centre (mass centre
for hulls); two-sided contacts orient the face toward it. Rays honor winding;
point queries test the surface, and closest-distance queries ignore sidedness.
Mesh/mesh contact or distance operations and dynamic concave owners reject.
AABB queries keep their previous broad-phase meaning.

The gap acceptance exposed a reversed barycentric inequality in the existing
triangle-closest helper. Correcting its BC edge test prevents exterior points
from being classified as interior face points. The shared helper also normalizes
edge lengths before forming fourth-order barycentric products; meshes and the
existing convex/round paths use the same repair.

The compiler binds vertex/index/height spans after buffer growth and compares
contents rather than addresses. Compatible live edits stage the owned cook and
retain ticks, poses and velocities; rejected edits retain the old world, and
unrelated edits do not wake sleeping bodies (**S12.1.5v2 / D6.3.3**).
Capabilities now expose `mesh_environment` and `heightfield_environment`; CCD
remains false. Collision resource references, exact general overlaps, shape
casts and CCD remain later M2 deliveries; M3 is not started.

### Environment acceptance and qualification

Normal native physics: **53/53**, including four convex profiles at rest,
seam crossing, concave gaps, sidedness, point/distance witnesses, rotated and
moving platforms, heightfield normals/tessellation, deep ownership and rejected
replacement, topology/work/storage quotas and mesh/mesh rejection. A seeded
independent Moller–Trumbore oracle checks 96 rays against an 8192-triangle grid;
each query tests fewer than 64 triangles. A dense 2048-triangle floor keeps at
most four resting constraints. Rotation/scale queries cover 1e-6 through 1e6.
Receipt: `temp/scene3d-mesh/native-qualified.json`.

Full native Scene3D: **87/87**. The new retained-state case checks camera edits,
invalid indices, compatible vertices and height changes, including sleeping
state and tick preservation. Receipt: `scene-native.json`.

`test/lambda/physics/mesh.ls` and its golden pass on interpreter and JIT under
`LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`, as does the existing convex
golden. The registered live fixture passes all **17 events** under those same
GC settings, checking actual Lambda/JS calls, mesh and height edits, retained
motion, refreshed query witnesses, a capture and capability reporting.
Receipt: `live-forced-gc.json` (before the final numerical/quota hardening;
the milestone aggregate supplies the final bridge regression).

Integer-cast lint and local document-link/event-inventory checks pass.
Sanitizer and required aggregate receipts follow below when completed.

**Sanitizer receipt:** all **53/53** native physics checks pass with the solver,
convex geometry, new mesh provider and GTest source instrumented (verified
`__asan_report_*`/`__asan_mem*` references in their objects). The supported ASan
host also passes the mesh golden on interpreter and JIT with forced/poisoned
GC. `detect_leaks=0:detect_container_overflow=0` is recorded; no claim of leak
qualification is made. Receipts: `asan-native.json`, `asan-mesh-*.out/.err`.
The ordinary native executable is restored after this run.

The live ASan fixture reproduces **LR12-43**, aborting in
`fiber_stack_prime` (`lib/fiber.c:187`, stack-use-after-scope during async
activation), before completing its events. Receipt: `asan-live.log`.
No fiber code, stack-use checking or precise roots are weakened; the cause
remains unconfirmed and live sanitizer qualification remains open.

**Boundary/header audits:** the header ratchet still fails at **70/24**, with
zero newly violating Radiant headers (50 non-allow-listed / 33 mirrors).
The new geometry implementation and APIs belong to the shared lower provider.
No cap or import allow-list is raised.

**Core milestone receipt:** the required `make test-lambda-baseline` passes
**8393/8393** with isolated `temp/scene3d-mesh/core-results/` and
`core-gate.log`. No retry or changed expected output is needed. The workspace
also contains concurrent plant-package work, which is left untouched; this
receipt describes the tested workspace rather than attributing every added
case to Scene3D.

`make check-module-boundary` rebuilds/validates strict DSOs, then rejects the
same six previously recorded deferred imports (140 imports, baseline 165):
`view_get_client_matrix`, `doc_state_request_repaint`,
`view_geometry_block_viewport_origin`,
`editing_geometry_text_control_for_each_selection_rect`,
`_dom_boundary_from_source_pos` and `_radiant_dom_m4b_src_get`.
Receipt: `module-boundary.log`; the allowance remains unchanged.

**Radiant milestone receipt:** required `make test-radiant-baseline` completes
with **8078 passed / 140 partial / 413 failed / two skipped** (8633 checks).
Native Scene3D passes **87/87**, UI automation **743/743**, View **248 passed /
one skipped**, and render comparison **207 passed / four expected partials /
one skipped**. The new live mesh/heightfield fixture passes in the aggregate.
Artifacts: `temp/scene3d-mesh/radiant-gate.log` and `radiant-results/`.

The current base (`16bae996b`, including writing-mode support `081ec0588`)
adds `wpt-css-writing-modes` to the required layout selection. That suite has
**1573 passes / 407 failures**, and was absent from the previous convex
receipt. Every layout category shared with that receipt has unchanged counts:
**3152 full passes / 136 partial / six failures**. Combined layout receipt:
**4725 full passes / 136 partial / 413 failures**. Preserve the expanded failed
gate; do not infer that it passes from the focused geometry evidence or remove
the added suite. No layout source or gate configuration is changed here.

This delivery finishes the bounded environment profile, with the documented
sharp-crease limit, LR12-43 and standing layout/boundary/header limits still
open. M2 remains partial until resource references, general shape
queries/casts and admitted CCD are delivered; M3–M12 remain pending.

The final qualified binary also passes the new live fixture again under forced
and poisoned GC: **17/17 events**, with all assertions passing. Receipt:
`temp/scene3d-mesh/live-final-forced-gc.json` and its `.log`. Document links,
event inventory and `git diff --check` pass. No engine changes follow the
aggregate receipts.

## M2 fourth delivery: referenced collision geometry

**Implemented, 2026-10-29; qualification below.** Deliver the resource-backed geometry portion of M2.
The compiler previously rejected every collider `geometry` reference despite
already sharing geometry ingestion between Mark, metadata and live DOM. Extend
that same compiler below Radiant (**D9.1.1–D9.1.3 / D9.4.4**) and keep source data
owned across calls (**D5.5.1 / D6.3.3**). Constructors/batch validation remain
pure; live edits follow **S12.1.1v3 / S12.1.5v2**.

**Finite profile:** colliders may name same-scene static `geometry type:buffer`
resources for convex points/indexed or unindexed triangle meshes. Physics-only
`collision-geometry` resources, version 1, supply the existing convex, mesh and
heightfield data; constructors live in `lambda.physics`. They are definitions
inside `resources`, without graphics allocation. Collider transforms, materials
and surface sidedness remain per collider. Shape references cannot alias other
resources or combine with inline geometry. Skinned/morphed buffer resources and
primitive visual geometry are outside this collision-resource profile.

**Acceptance:** forward references and shared shape data; equivalent inline
and referenced trajectories/mass/ray/distance results; Mark/metadata/HTML
parity; missing/duplicate/wrong-kind/wrong-shape/version errors; no silent
inline fallback; owned data and unchanged geometry quotas; live shared-resource
updates preserve ticks/poses/velocity and unchanged edits preserve sleep; failed
updates preserve the previous world and compatible recovery works. Test both
physics-only resources and existing render buffers, including unindexed meshes.

**Verification budget:** paired interpreter/JIT goldens with forced/poisoned
GC, focused native compiler/retained-world cases, a registered live reference
fixture, then the complete Scene3D group and required core/Radiant aggregates
once the code settles. Use isolated `temp/scene3d-resources/` receipts. Target
ownership checks with the supported ASan host; retain LR12-43's established
live-async limit. Existing layout/header/module-audit failures remain separate.
Shape casts, exact general overlaps and CCD remain the next M2 increments.


**Implemented profile and focused receipts:**

The compiler indexes the existing bounded scene ID namespace before compiling
bodies, admitting forward references without depending on renderer state. A
shared source reader serves Mark/DOM and geometry ingestion is extracted once
for inline, render-buffer and physics-only definitions. Numeric spans are copied
and bound after buffer growth, then copied into the native world. Each instance
retains the existing storage/cooking charge; this adds no deduplicated native
cook cache and does not change quotas. Unused physics definitions receive
envelope validation; geometry ingestion/cooking occurs for referenced instances.
Empty render index streams follow the
renderer's unindexed-triangle meaning. Only version-1 physics definitions inside
`resources` are admitted; aliases/transforms and mixed inline data reject.

Compatible shared-resource edits use existing staged configuration and content
comparison, preserving ticks/poses/velocity and avoiding wakes for unchanged
geometry. The capability is `collision_resources`; `ccd` remains false.

- New resources, existing mesh and convex goldens: **6/6** interpreter/JIT runs
  with collection every allocation and freed-memory poisoning. The resource
  fixture checks exact inline/reference trajectory, mass and query equality,
  metadata and pure scene admission, missing/duplicate/mismatched resources,
  versions, animated buffers, aliasing and inline/reference exclusion.
- New native retained-world/resource-quota cases: **2/2 pass**. Shared hull
  edits update both bodies, unchanged buffers keep sleep, missing/version/bad
  geometry rejection keeps the old world, and three shared heightfields still
  hit the existing per-world owned-storage bound. `native-resources.json`.
- Registered Lambda/JS live replay: **19 events / 19 assertions pass**, with
  forced/poisoned GC. It edits render-buffer mesh, heightfield and shared convex
  definitions, checks motion/mass/distance/ray updates and capability reporting,
  captures actual rendering and steps again without resetting the clock.
  `live-forced-gc.json` and `.log`.
- Supported `make build-debug-asan` host: new resource golden passes both tiers
  with forced/poisoned GC. `asan-resources-*.out/.err`. The compiler object has
  ASan instrumented accesses (`asan-compiler-symbols.txt`). Leak and container
  overflow detection are disabled as in the previous M2 receipts.
- Live ASan reproduces **LR12-43**, stack-use-after-scope at
  `fiber_stack_prime`, `lib/fiber.c:187`, before completing the async fixture.
  `asan-live.log` retains the report; live sanitizer qualification stays open.
  No fiber or rooting behavior, sanitizer check or fixture is weakened.
- `doc/Lambda_Physics.md` code-block gate passes all **4** units, including the
  new resource example. Event registration, golden pairing and whitespace
  checks pass. Required aggregate receipts follow after completion.


**Core milestone receipt:** required `make test-lambda-baseline` passes
**8405/8405**: 2112 input and 6293 runtime checks, including the new resource
golden. Artifacts: `temp/scene3d-resources/core-gate.log` and `core-results/`.
The tested workspace includes the preceding merged ledger fixes; the total
increase is not attributed solely to this resource profile. No expected
result, timeout, concurrency setting or gate is changed.


**Radiant milestone receipt:** required `make test-radiant-baseline` completes
with **7874 passed / 136 partial / 414 failed / one skipped** (8425 checks).
Native Scene3D passes **89/89**, UI automation **743/743**, View **249 passed /
one skipped**, and page snapshots **51/51**. The registered resource fixture
passes in the View aggregate. `radiant-gate.log` and `radiant-results/` retain
the full failed run.

The layout receipt is unchanged from the preceding mesh milestone:
**4725 full passes / 136 partial / 413 failures**, including 407 writing-mode
failures and the same six text/inline/sizing cases. No layout source, image
tolerance, timeout, test selection or gate is changed for this feature.

The additional failure is render-adapter startup: it reports `lambda.exe`
missing at 07:31:15 SGT; the executable is present afterward with modification
time 07:31:18. The shared build log was also updated during that interval.
This is evidence of executable replacement during qualification, without
identifying which process initiated it. All implementation source hashes stay
unchanged (`qualified-source-hashes.json`). Preserve the startup failure.
The exact original render adapter rerun passes **207 cases / four expected
partials / one skipped / zero failures** (`render-isolated.json` and `.log`).
This isolated result does not turn the failed aggregate into a green full run.

After replacement, the current executable also passes the new resource golden
on interpreter/JIT with forced/poisoned GC, and the new live fixture again:
**19 events / 19 assertions pass** (`resources-final-*.out/.err`,
`live-final-forced-gc.json` and `.log`). Its fingerprint is stable across the
isolated checks: SHA-256 `0c0bdca95370b702f3fa27bbcdf1b7927d2318a5d779081b998fe5f6e33f104b`.

**Completion:** the bounded referenced-collision-geometry profile is implemented
and its numerical, native/live, ownership, rejection and unchanged-quota cases
pass. Pure constructors and source/world ownership continue to follow
**S12.1.1v3 / S12.1.5v2 / D5.5.1–D5.5.3 / D6.3.3**. Standing live-ASan and
layout limits remain open; unchanged module/header audits were not rerun because
this delivery adds no lower-layer exports, module imports or header ownership
changes. M2 remains partial: exact general overlaps, shape casts and admitted
CCD are next; M3–M12 and the Lambda gameplay KIV scopes remain pending.


## Persistent implementation goal — 2026-10-29

The user requested all outstanding native M0–M12 work as an active goal. Finish
M2 queries/casts/CCD, then deliver M3–M12 in dependency order with bounded
acceptance and milestone gates. The four gameplay-algorithm families in design
§13 remain Lambda Script KIV. Preserve all prior uncommitted resource work and
its qualification. Known unrelated layout failures remain separately recorded;
new native ownership or algorithm failures must be investigated at their owner.

## M2 next delivery: exact overlaps, shape casts and all-hit queries

**Active scope:** reuse the existing named collider geometry for exact shape
overlap and translation-only casts, with an optional world translation offset.
Support spheres, capsules, boxes and cooked hulls against those shapes and
fixed/kinematic mesh/heightfield environments. Target poses are sampled, not
advanced. AABB retains its broad-phase meaning. Add sorted all-hit output to
existing queries, bounded by explicit result capacity and overall script output
limits. Querying does not advance or mutate simulation (**S12.1.1v3 / D10.1.7**).

**Owner:** reuse GJK closest witnesses and immutable mesh BVHs in the C provider
(**D9.1.1–D9.1.3**); expose them through the same pure/live query conversion.
Conservative advancement uses separating-distance witnesses and bounded
iterations; mesh casts visit swept-volume BVH candidates instead of assuming
the nearest triangle at the initial pose is the only possible hit. Initial
overlap is an explicit zero-distance result. Numeric/stall/work/output budget
exhaustion is an error. Source-body colliders are excluded from shape queries.

**Acceptance:** analytical sphere/box sweeps, capsule/hull pairs, rotated
geometry, near-parallel paths, gaps/backfaces/heightfields, offset queries,
initial overlaps, deterministic all-hit ordering and filters, read-only ticks,
invalid source/parameters/capacity and exhausted iterations. Compare seeded
convex sweeps with independent box/slab oracles and mesh sweeps with a flat
triangle oracle; stress resource/query conversion on both tiers and live DOM.

**Verification budget:** focused C/provider tests and paired script/live checks
during this increment, then finish CCD before the next full M2 core/Radiant
qualification. Shared query code and helpers must be extracted rather than
copied. Retain prior ASan live-async limits until their cause is repaired.

Algorithm background: [Box2D collision documentation](https://box2d.org/documentation/md_collision.html)
and [Catto, Continuous Collision (GDC 2013)](https://box2d.org/files/ErinCatto_ContinuousCollision_GDC2013.pdf).
These describe algorithm families; Lambda owns the implementation and its
independent numeric acceptance, without modifying or copying vendored code.


**Current query/geometry evidence:** native tests **59/59 pass**, including
128 seeded rotated box/slab oracles, rotated capsule/plane support controls,
and 128 sphere casts against mesh/heightfield data checked by an independent
face/edge/vertex quadratic oracle.
Thin-wall, offset, initial-overlap, all-hit sorting/capacity, AABB false-positive
and mesh sidedness checks pass. The new paired script checks all query modes,
filtering, retained source state and explicit errors. Receipts are under
`temp/scene3d-casts/`. Cast/resource/mesh/convex/capsule goldens pass on interpreter,
JIT and automatic execution with forced collection every allocation and poisoned
freed storage (**15/15**). The registered live bridge fixture passes all **17/17**
events under the same GC settings, and the native Scene3D suite passes **89/89**.

The initial independent capsule/plane and thin-wall script checks exposed GJK
nonconvergence. `gjk-trace.log` records a simplex whose true tiny separation was
contaminated by cancelling weighted coordinates on long edges; that spurious
transverse residual repeatedly selected the same ineffective support feature.
Gram normal equations also squared skinny-simplex conditioning. GJK now uses
reorthogonalized QR for admissible barycentrics and geometric edge/face
projections for the search direction and distance normal. Iteration budgets
and overlap tolerance are unchanged; temporary trace code was removed.
The earlier failed receipts (`native-qr.*`, `oracles-first.*`, `golden-qr.*`)
remain separate from `native-feature-projection.*`. No miss or tolerance was
changed to hide a solver failure.

CCD acceptance additionally exposed an edge/face norm tie: a face projection
was closer in exact arithmetic, but the norm rounded to the same value as a
diagonal edge projection. Repeated support selection then cycled at a residual
just above convergence. The reducer now prefers the admissible higher-dimensional
feature within arithmetic roundoff and recomputes projections after zero-weight
reduction. Separated polyhedral witnesses now resolve support gaps to arithmetic
precision rather than accepting an avoidable angular residual at the spatial
overlap tolerance; the overlap threshold and iteration limit remain unchanged.
`native-ccd-trace.log` preserves the reduced input and repeated direction;
`ClosestFaceWinsRoundoffTiesNearItsTriangulationDiagonal` retains the regression.
Sphere casts also sample the centre-to-target normal at TOI, because the prior
advancement plane's small angular error measurably deflected high-speed impulses.
Rotated rounded/polyhedral controls also showed that smooth support could
converge too slowly near contact. Sphere/capsule distances now reuse the existing
contact kernel's exact segment/face/edge witnesses; round/round pairs reuse the
existing closest-segment helper. Overlap witnesses retain a common intersection
point. This changes the shared geometry algorithm for the full shape families,
without raising the GJK budget or converting nonconvergence to a miss.

## M2 CCD first delivery: single-sphere projectiles

**Outcome and scope:** a dynamic body with one solid sphere can opt into `ccd`.
Its geometry is invariant under spin, including an offset body origin. Eligible
pairs are sphere/sphere dynamics and sphere against fixed or translating
kinematic primitive, hull, mesh or heightfield environments. Rotating nonsphere
targets and dynamic nonsphere targets in the swept candidate set reject with an
explicit error. Sensors retain discrete sampling. Compound/capsule/hull CCD and
rotating nonsphere coverage remain outstanding; this is a bounded first CCD
profile, not completion of the full M2 collision family.

**Owner:** the existing C provider applies forces/damping once per whole tick,
finds the earliest relative-motion cast, advances all bodies to that time,
solves the impact and integrates the remaining time. Discrete and swept pairs
publish one ordered event diff at the tick boundary. Precise snapshots retain
the last completed tick after a fault (**D10.1.7 / D5.5.3**). No script/native
handle or evaluator ownership changes (**S12.1.1v3 / D9.1.1–D9.1.3**).

**Acceptance:** thin-wall stop, restitution/remainder, relative sphere motion,
translating wall, gravity/resting contact, spin invariance, mesh/heightfield,
atomic enable/disable/invalid edit, pair/filter behavior, independent replay,
explicit impact/work exhaustion and faulted-read snapshot. Add pure tier/GC and
live pause/step/reconfigure cases. Initial touching/separating contacts must not
consume the impact budget forever; forces must not multiply with substeps.

**Budgets and verification:** 32 impacts, 65536 candidate pair casts and 8192
triangle tests per tick, with each cast bounded by 128 iterations. Exhaustion
faults the step instead of silently missing. Run the focused provider suite and
new paired/live fixtures in the edit loop, supported ASan for ownership paths,
then one core/Radiant aggregate for the completed query/CCD increment. Carry
standing aggregate/ASan limits separately from new results. Broader nonsphere
CCD remains part of the active all-scopes goal.

**Focused result:** native physics **70/70**, native Scene3D **89/89**, and
the six affected live cases **6/6** pass. The new CCD live fixture checks all
**15/15** events, including in-place CCD enable/disable with ticks preserved.
CCD/casts/invalid/resources/mesh/convex/capsule goldens pass across interpreter,
JIT and automatic execution with GC every allocation and freed-memory poisoning
(**21/21**). Independent reflection checks cover 64 rotated box/hull impacts;
analytical controls cover 128 rotated slab casts and 128 mesh/heightfield sphere
casts. Final receipts use `qualified-*` and `native-ccd-final.*` under
`temp/scene3d-casts/`. A concurrent external rebuild removed `lambda.exe` midway
through the earlier tier sweep; the final focused sweep and View run use the
frozen `lambda-qualified.exe` and `source-hashes.json` records that boundary.
The sanitizer/aggregate results and subsequent contact-capacity repair are
recorded below; their limits remain open.

**Sanitizer / boundary result:** `make build-debug-asan` succeeds. CCD, cast,
resource and mesh goldens pass on interpreter and JIT with forced/poisoned GC
(**8/8**). `asan-instrumentation.json` confirms ASan references in the provider,
geometry/BVH, scene compiler, runtime query bridge and live-physics objects.
The live CCD fixture reproduces **LR12-43** at `fiber_stack_prime` line 187
before gameplay assertions; retain that qualification failure without suppressing
stack-use-after-scope. Leak checks remain disabled as in the standing supported
host qualification. Physics documentation blocks pass **4/4**.
`module-boundary.log` retains the same six deferred Class-F imports already
recorded for M0; no new imports were added by the query/CCD work.

**Core aggregate:** the required command finishes **8289/8409** (input
**2112/2112**, runtime **6177/6297**). Its 120 failures comprise missing profiling
output (**118** JS optimization cases), the debug-only GC verifier (**1**) and
the MIR ratchet selecting its release/default budget (**1**). The shared host
changed from the frozen debug binary to a smaller nonprofiling binary during
qualification; no engine source fingerprint changed. Replaying the affected
suites with the frozen debug host passes **121/121**, **55/55** and **20/20**,
respectively. The MIR rerun uses the existing isolated-workspace helper, with
unchanged budgets. Preserve the raw failed aggregate and separate profile-correct
receipts; this is combined evidence, not a single green aggregate run. See
`core-results/`, `profile-*` and `source-hashes.json` under the receipt directory.

**Final quota repair:** after the aggregate's executable was frozen, a new
provider regression confirmed that CCD's initial-contact normal probe appended
temporary contacts into the persistent contact buffer. A resting sphere could
therefore exhaust `contact_limit:1` while owning just one contact. Contact
generation now accepts a bounded writer; the same manifold code writes either
tick contacts or independent stack scratch. No quota is raised and no manifold
algorithm is duplicated. `native-ccd-capacity-before.*` records the failure;
`native-contact-writer.*` passes **71/71**. The updated provider also passes
native Scene3D **89/89**, both affected live fixtures (**2/2**, 32 events), and
CCD/cast/mesh goldens on interpreter/JIT with forced/poisoned GC (**6/6**).
`writer-*`, `lambda-final.exe` and `writer-hashes.json` identify this subsequent
small provider change separately from the aggregate's frozen executable.
The supported ASan profile is rebuilt for this repair; the same CCD/cast/mesh
tier matrix passes **6/6** with forced/poisoned GC (`asan-writer-*`).

**Radiant aggregate:** the required command finishes **8083 passed / 140
partial / 413 failed / 2 skipped** across **8638** checks. All failures belong
to layout: text **1**, inline **1**, sizing **4**, writing modes **407**. The
layout totals and affected-category counts match the preceding resource
increment (**4725 passed / 136 partial / 413 failed**). UI automation passes
**743/743**, native Scene3D **89/89**, View **251 passed / 1 skipped**, page
snapshots **51/51**, and render **207 passed / 4 expected partial / 1 skipped**.
This run uses the pre-quota-repair frozen host; the provider-only repair has
the separate focused/native/tier/ASan checks immediately above. No broad check
is reported green and no layout threshold was changed. Receipts are
`radiant-gate.log` and `radiant-results/` under `temp/scene3d-casts/`.

**Current checkpoint (2026-10-29):** the exact-query and first CCD increment is
implemented with the final provider qualification above. Core's raw build-profile
failure, the standing layout counts, six boundary imports and **LR12-43** remain
qualification limits. All engine source fingerprint changes since the aggregate
snapshot are confined to the documented contact-writer repair and its regression;
documentation was updated separately. The all-native-gaming goal stays active.
M3 implementation starts with the plan below; M3–M12 and the wider CCD matrix
are not delivered. The four gameplay-policy scopes remain Lambda Script KIV.

## Next playable delivery: M3 constraints and character movement

The admitted single-sphere CCD profile satisfies the M2 thin-wall core case;
the wider nonsphere/rotation matrix stays in the active full-scope backlog.
Prioritize articulated movement next, then retain the rest of M2 for combined
qualification. This follows the design's bounded milestone rule rather than
treating all collision combinations as a prerequisite for every game feature.

**First M3 slice:** shared native constraint rows and owned joint descriptions,
starting with distance/spring and point constraints. Authoring remains pure;
live edits preserve the world and invalidate only affected impulses
(**S12.1.1v3 / S12.1.5v2 / D9.1.1–D9.1.3**). Subsequent slices add fixed, hinge,
prismatic and cone/twist limits/motors, breaking, character motion and ragdolls.
Do not advertise the complete joint/controller capability before its admitted
pure/live path works. Gameplay AI policy remains KIV.

**Acceptance and budget:** analytical anchor/length controls, pendulum and
spring decay, a constrained chain with bounded drift, collision filtering for
connected bodies, singular/budget/error cases and deterministic replay. Then
exercise constructors, metadata/DOM edits and pause/step/reset through the
shared scene compiler. Focused provider tests precede paired tier/GC and live
checks; qualify the completed M3 slice once, preserving the standing layout,
boundary and live-ASan limits. Reuse contact impulse/inertia machinery and
coordinated stepping; do not copy the solver for each joint kind.

Design references for the next slice: [PhysX joint frames, distance constraints
and implicit spring rows](https://nvidia-omniverse.github.io/PhysX/physx/5.4.1/docs/Joints.html)
and [Box2D distance-joint authoring](https://box2d.org/documentation/group__distance__joint.html).
Use body-origin local anchors so collider/mass edits do not reinterpret authored
attachments. Specify physical stiffness/damping units and test an implicit
spring update against an independent oscillator, rather than inventing arbitrary
per-frame spring gains. These are algorithm/authoring references, not a change
of native engine or authorization to copy vendor code.

## M3 joint delivery — 2026-10-29 (qualification in progress)

The native provider now owns distance/spring, spherical, fixed, hinge,
prismatic and circular cone/twist descriptions. Local frames, bounded motors,
limits, net-wrench breaking, reaction snapshots, connected-body collision policy,
and shared dynamic sleep/wake islands use the existing world. The pure
`physics.joint` constructor and shared scene compiler support forward ordinary
and metadata body references. Live motor/frame/enabled edits preserve ticks and
motion; unchanged broken joints remain broken. Body/joint sample storage is
charged together. Character movement/ragdolls and joint/CCD TOI coupling remain
open; this slice does not complete M3 or the full goal.

Ownership/effects remain **S12.1.1v3 / S12.1.5v2**, **D10.1.7**,
**D5.5.3**, **D6.3.3** and **D9.1.1–D9.1.3**. Joint values/snapshots are copied
through the existing precise-root builders; no raw live-world handles or
native gameplay-policy framework are added.

**Solver evidence and root repairs:**

- Contact and joint rows share impulse, inertia and effective-mass operations.
  Independent spring Euler recurrence, motor torque and parallel-axis inertia
  controls substantiate the solver rather than mirroring its implementation.
- The first cone test exposed second-order drift after velocity constraints.
  Bounded position correction reuses joint rows and contact manifolds without
  changing velocity impulses or increasing the requested iteration count.
- The default-budget live offset hinge exposed slow sequential convergence
  between anchor locks and the limit/motor. A normalized Cholesky block resolves
  bilateral rows, and a Schur complement projects bounded effort through that
  block, using attachment-constrained inertia. The reduced native failure is
  `native-offset-default-before.*`; `OffsetMotorResponseMatchesParallelAxisInertia`
  passes at one velocity iteration. No drift assertion was relaxed.
- Geometry validation includes inactive/broken exported frames before body
  snapshots commit. Descriptor and authored command changes use one staging
  transaction, including body/joint snapshot arrays, gravity, forces and contact
  cache metadata. A rejected combined edit retains old published views and a
  usable world. Unchanged descriptors and unrelated contact/joint warm starts
  survive; only affected bodies/caches are invalidated.

**Current checks:** the final native provider passes **91/91**, including rigid
transform invariance. Both native joint-edit cases pass. The final
joint/CCD/cast/resource/mesh/convex/capsule/invalid golden matrix passes **24/24**
on interpreter/JIT/AUTO with forced collection and freed-memory poisoning.
Five live joint/CCD/cast/resource/coordinator replays pass with those GC controls;
the joint replay includes **12/12** events. The supported ASan host passes
**8/8** joint/CCD/cast/resource goldens across interpreter/JIT (`detect_leaks=0`);
the native GTest harness itself is not sanitizer-instrumented. Live ASan still
aborts in the existing **LR12-43** `fiber_stack_prime` startup path, before the
fixture completes. No suppression or conservative scanning was added.

The earlier broader native Scene3D run aborted in
`GltfAndGlbRoundTripsKeepIndependentMapPixels`. The isolated debugger traced the
concurrent numeric-attribute getter constructing `MarkBuilder` from the
fixture's empty document `Input`. The concurrent DOM owner repair subsequently
removed that abort: the final frozen native Scene3D selection passes **91/91**
in the character qualification below. The joint module-boundary gate reports
the same six Class-F imports as the preceding M2 checkpoint; new character
exports still need their boundary build. Receipts live under
`temp/scene3d-joints/` and `temp/scene3d-character/`.

A reentrant authored edit is rejected before configuration or structural
replacement during coordinator sampling. The shared read-only
`scene3d_runtime_can_configure` guard prevents a rejected refresh from changing a
motor or invalidating published spans before the coordinator rejects its pacing
change. `ReentrantJointEditRejectsBeforeAnyWorldOrSnapshotMutation` checks the
subsequent motor direction. Native limits and remaining CCD/character/ragdoll
restrictions are documented in [Lambda Physics](../../doc/Lambda_Physics.md#joints).


## M3 next slice: capsule character movement

**Outcome and boundary:** script-requested capsule displacement yields achieved
motion, grounding and copied contacts, through the shared C geometry provider.
Scene-specific commands/publication remain in `radiant/scene3d/`; pure batch
requests retain **S12.1.1v3 / D9.1.1–D9.1.3**, and controller-owned transforms
retain **S12.1.5v2 / D5.5.3**. Gameplay perception and action selection stay KIV.

**First acceptance:** unobstructed displacement; thin-wall sweeps and oblique
slide; floor/ceiling and slope classification; bounded initial-overlap recovery;
step-up/down and low-ceiling rejection; translating-platform carry with explicit
support identity; unchanged query worlds and rejected/budget-exhausted movement.
Then connect paired pure/tier/GC and live pause/step/edit checks. Ragdoll pose
handoff follows character movement. Rotation/deformation/CCD coupling limits
remain explicit until their later full-scope delivery.

**Owner/hypothesis:** current casts already provide capsule-to-convex/environment
TOI but no displacement resolution or grounding policy. Reuse those casts and
existing contact generation rather than build another collision engine. A
bounded sweep/slide loop, contact skin, slope test and alternative up/forward/down
step path own the movement result; application gravity/jump policy remains script.
Results identify the achieved target for the existing kinematic-body command.

**Verification budget:** focused numerical controls first, then existing physics
neighbors, paired scripts and one causal live replay. Qualify once after the
native/pure/live slice is stable; retain the standing aggregate and ASan limits.
Algorithm references: [PhysX capsule controllers, skin, stepping and slopes](https://nvidia-omniverse.github.io/PhysX/physx/5.4.1/docs/CharacterControllers.html),
[Godot requested/achieved motion and moving-platform contracts](https://docs.godotengine.org/en/stable/classes/class_characterbody3d.html).
These references do not authorize vendor edits or introduce autonomous game AI.


## M3 capsule movement delivery — 2026-10-29 (qualification in progress)

The C provider exposes a query-only, bounded capsule controller. It reuses
owned geometry, shared cast pruning and every existing contact manifold path.
A private two-collider world view supplies recovery contacts without writing
live collider caches. Floor snapping, slope/ceiling classification, corner
clipping, stair alternatives and previous-support pose carry return copied
motion/contact data. Triangle work is charged across recovery and casts.

`physics.move` and mixed `{type:"move",...}` queries expose the pure path.
`lambda.physics.scene.move` computes and queues a kinematic target in one host
operation, preserving **S12.1.1v3 / S12.1.5v2 / D5.5.3 / D6.3.3 /
D9.1.1–D9.1.3**. The next existing physics tick owns pose publication. It adds no
independent scheduler, renderer or gameplay-policy framework. Dynamic pushing,
predicted moving-obstacle collision, ragdolls and wider CCD remain open.

Focused native provider evidence passes **107/107**, including 16 movement
cases (`temp/scene3d-character/native-final.*`). The walk-off-stair case exposed
roundoff between discrete contact and cast shells: recovery now uses a slightly
larger shell than casting, including nearly exact skin contact. This fixes the
cause without skipping a touching mesh or relaxing its movement assertion.
The tall-stair control also requires actual upward progress before selecting
an alternate path as a successful step. A shared mesh-work counter prevents
recovery plus subsequent casts from each consuming a separate triangle quota.

The pure/neighboring matrix passes **27/27** on interpreter/JIT/AUTO with forced
collection and freed-memory poisoning. The new live character replay and the
existing joint replay pass **24/24** events on the preceding frozen live build;
final aggregate/sanitizer qualification follows the last recovery/work-budget
repair. Limits and actual defaults are published in
[Lambda Physics](../../doc/Lambda_Physics.md#capsule-character-movement).

**Qualification setup:** the first required core run completed its input gate
**2112/2112**, then reported **3208/5378** runtime checks. Its receipts show both
an incorrectly retained nonprofiling host for profile probes and the shared
`lambda.exe` disappearing mid-run (exit 127 / missing file). The smaller runtime
count is not a valid coverage floor. A unique-target debug link now supplies a
frozen profiling host. The next aggregate uses the existing runner in an
isolated workspace and immutable native copies; source directories remain
readable for structural tests. The first launches of three copied native
runners exposed their relative node-core dylib path; restoring the matching
`modules` link fixes that setup. Preserve those raw failures and recheck the
failed components separately; do not change tests, budgets or thresholds.

## M3 next slice: ragdoll pose handoff

**Outcome:** a declared skeletal bone/body mapping can move from animation to
physical fall, then recover continuously, through the existing body world and
skin palette. Activation transfers sampled linear/angular velocity. Physical
bones own final poses while animation keeps a separate recovery destination
(**S12.1.5v2 / D5.5.3**).

**Prerequisites and owners:** the provider currently treats a motion-role edit
as structural, and the scene adapter rejects transform tracks on every physical
binding. Implement an atomic compatible role/constraint transition, then fixed
tick animation-to-kinematic sampling and explicit bone bind offsets. Share
`scene3d_world`, physics pose publication and existing quaternion interpolation;
do not duplicate skinning or create post-animation competing pose writers.
Animated/recovery collision and connected-body filtering need explicit profiles.

**Acceptance and budget:** role changes retain world/tick and reject invalid
whole transitions; activation preserves pose and transfers velocities; a limited
articulated fall meets anchor/swing bounds; recovery starts at the physical pose
and ends at the current animation pose without a one-frame jump; compatible
edits, pause/reset/seek and teardown preserve their owners. Numeric provider and
native palette checks precede paired scripts and one causal live fall/recovery
replay. Run required aggregate and boundary checks once at the completed slice;
retain the existing live-ASan and unrelated layout/DOM qualification limits.


### Capsule movement qualification checkpoint

The final provider passes **107/107** (`native-final.*`); frozen native
Scene3D passes **91/91** (`radiant-results/test_scene3d_unit_gtest_results.json`).
The final interpreter/JIT/AUTO forced/poisoned-GC matrix passes **27/27**
(`goldens-*.json`), and the documented capsule example executes successfully.
The final full script corpus passes **1914/1914**. Owned source hashes, the
profiling CLI hash and 61 native executable snapshots are recorded once in
`qualification.json`; `qualified-source/` preserves the exact owned source
boundary for the next slice. Artifacts are under `temp/scene3d-character/`.

The isolated core aggregate records **5394/5400**, including three synthetic
loader failures before the native module dependency link was restored, and
three file-utility failures because this workspace lacked its expected
`Makefile`. The three native suites subsequently pass **902/902** with the
same immutable executables/host; the exact three file-utility cases pass
**3/3** after supplying that source file. Profile checks pass **121/121** and
**55/55**, MIR budgets **20/20**, GC stress **350/350**, TypeScript **20/20**;
input remains **2112/2112**. Raw aggregate receipts are preserved rather than
rewritten as a green run. The earlier custom isolated recheck stopped at a
runner alias mistaken for an executable; the registered aggregate subsequently
runs that alias normally without changing its Test262 harness.

The Radiant aggregate is still running. Its CSS-memory budget fails in the
frozen isolated workspace. A repository-root comparison passes, but source
inspection shows that harness hardcodes `./lambda.exe` and ignores the viewer
override; the comparison used a different host hash and is **not** frozen-host
qualification. Keep that failure open; no budget or expectation was changed.
Final character ASan and new-export boundary checks remain pending until the
aggregate finishes. Full M3 (pushing/future-motion coupling and ragdolls), wider
M2 CCD and M4–M12 remain outstanding. The all-scope goal is active.


### Final character receipts and M3 role-transition prerequisite

The frozen character ASan host passes **10/10** character/joint/CCD/cast/resource
goldens across interpreter/JIT with forced collection and freed-memory poisoning
(`detect_leaks=0`). The character-export boundary build reports the same six
Class-F imports (**140 total vs. 165 baseline**) as the preceding checkpoint;
no new character import violation appears. Header inventory is unchanged.

The Radiant aggregate returned **8084 passes / 140 partials / 417 failures /
2 skips** across 8643 checks. Layout retains the previous **4725 passes /
136 partials / 413 failures**. UI records **742/744**, failing `blade_components`
and `doc_editor_readme_svg`; View records **252 passes / 1 failure / 1 skip**,
with the typed-text material diagnostic control failing. The CSS-memory failure
is the other non-layout failure. Native Scene3D is **91/91**, rendering records
all 211 admitted baseline cases, and page snapshots pass **51/51**.

Current-source investigation finds that the concurrent DOM numeric getter had
widened Scene3D's strict text lane. Its owner subsequently restored the typed
string/symbol guard in `scene3d_text`; the current role-capable host passes that
unchanged diagnostic fixture together with character and joint replays
(**3/3**, forced/poisoned GC). The two UI cases also pass on that host against
current fixtures; the Blade expectation was concurrently corrected by its
separate owner. These later receipts do not rewrite the frozen aggregate.

The next prerequisite now permits compatible body-role transitions through the
native **full-description** transaction and retained scene reconciliation.
Activation retains achieved poses/measured velocities; old targets and effort
are discarded on role changes, fixed roles stop, and role/geometry/constraint
validation shares the same candidate. Disabled joints may connect non-dynamic
bodies. The legacy geometry/property configuration API keeps its old role
restriction. Invalid fixed velocity commands reject the whole staged change.
**S12.1.5v2 / D5.5.3 / D9.1.1–D9.1.3** still govern the owners/effects.

Six reduced prerequisite cases first reported **1/6**; after the repair the
provider passes **114/114**, including the additional fixed-command rollback
case. Retained scene role edits and both existing joint-edit guards pass
**3/3**. The role/inactive-joint/FBX/character/joint matrix passes **15/15**
across interpreter/JIT/AUTO with forced/poisoned GC. The shared rotation
conversion was promoted from the existing FBX helper to `lib/math_utils.h`
before adding a bone-pose consumer; no third copy is added. Half-turn/composed
rotation and scene controls pass **4/4**, and native FBX checks pass **4/4**.
Ragdoll bone mapping/fall/recovery itself is still pending. These receipts live
under `temp/scene3d-ragdoll/`; shared-pose-sampler qualification is next.

## M3 physical bone and ragdoll delivery — 2026-10-29 (qualification in progress)

**S12.1.1v3 / S12.1.5v2 / D10.1.7 / D5.5.1–D5.5.3 /
D6.3.3 / D9.1.1–D9.1.3 / D9.4.4–D9.4.5** continue to govern effects,
scene authority, precise roots, ownership and ticking. No formal ruling changes.
The shared compiler now validates explicit bone/body bind frames, forward
references, unique bindings, quotas and rigid authored ancestry. Native physics
publishes `body_world * inverse(body_in_bone)` through the existing skeleton
palette; it does not duplicate skinning. Optional copied `bones` snapshots and
trace quotas include these bindings. Disabled bindings expose null poses while
body simulation continues. Animation transforms remain an independent recovery
destination while the physical owner supplies the complete final rigid pose.

The live `ragdoll` description admits 16 controllers with 1–64 bound bones
apiece. Animated mode uses kinematic targets, zero collider masks and suspended
touching constraints. Physical activation restores authored dynamics, filters
and constraints while retaining achieved poses and measured velocities.
Recovery blends captured physical world poses toward the moving animation
sample, using the existing shortest-arc quaternion interpolation, then resumes
animation following. Compatible edits retain the world/tick. Enable toggles
now retain broken joints; only a changed constraint definition repairs them.
This removes the implicit fracture repair that mode suspension would otherwise
cause. The native API exposes upcoming kinematic targets in copied body states,
so a parent target is sampled for the same tick rather than one tick late.

Scene seek stages an independent native mixer/world and samples authored input
through the shared animation-before-physics coordinator. Controller transitions
still run in the staged mixer, while DOM animation/contact/joint cues and
staged repaint requests are suppressed. Success transfers the animation service
and world after the complete replay. Failed later samples preserve both old
owners and their published poses. Replay reconstructs the current authored
mode, not past script commands. Explicit live physics batches with controllers
also use that coordinator and retain copied events across completed ticks.

Review found that position-kinematic velocity was measured at the body origin,
although contact/integration velocity uses the mass centre. The provider now
measures target centre displacement, so an offset collider rotating under a
target transfers the correct velocity into dynamics. Velocity-kinematic parent
prediction shares the provider's mass-centre/origin integration helper. The
independent quarter-turn/linear-centre oracle and rotating-parent orbit case
cover this repair.

The first physical-bone milestone passed **96/96** native Scene3D cases,
**33/33** interpreter/JIT/AUTO physics goldens with forced/poisoned GC, and
**3 live fixtures / 44 events**. A subsequent pose-ownership test initially
sampled a repeating clip exactly at its wrap boundary; the corrected interior
sample verifies the intended animation scale while the physical frame remains
rigid. The first mode/replay milestone passed **100/100** native cases and
**51/51** physics goldens across all three tiers. Its first live run passed
three of four fixtures: the new fixture inspected GPU counts immediately after
an invalid projection, before repairing/reprojecting its surface. An explicit
repaired surface capture now precedes that unchanged equality check; no engine
resource budget was weakened. Final replay/COM qualification follows below.

The earlier physical-bone ASan host passes **10/10** paired script cases across
interpreter/JIT with forced/poisoned GC (`detect_leaks=0`); that receipt predates
the new controller/replay code. Its export boundary reports the same six
standing Class-F imports, **140 total vs. 165 baseline**. The final controller
ASan and boundary checks are separate. Native graphics GTests are not sanitizer
instrumented. The existing live-fibre ASan startup limitation remains open.

The [admitted public profile](../../doc/Lambda_Physics.md#physical-bones-and-ragdoll-modes)
records rigid destinations, physical-ancestor restrictions, immediate animated
snap versus recovery, physical-only batch simulation and replay semantics.
Animated batch sampling, dynamic/cross-controller physical ancestry, character
pushing/future-motion collision and joint/CCD TOI coupling remain outstanding.
M4–M12 and wider M2 CCD also remain open. The four gameplay-algorithm scopes stay
Lambda Script KIV. The all-scope goal remains active. Artifacts are under
`temp/scene3d-ragdoll/`; preserve earlier raw aggregate receipts separately.

### Ragdoll mode/replay qualification checkpoint

The final source boundary passes **115/115** native provider cases and
**104/104** native Scene3D cases. All 17 physics goldens pass across
interpreter/JIT/AUTO with forced collection and freed-memory poisoning
(**51/51**); the final instrumented ASan host passes those same scripts on
interpreter/JIT (**34/34**, `detect_leaks=0`). These are script/host sanitizer
receipts, not instrumentation of the native graphics test executable.

The corrected live fixtures pass **5/5** on the frozen current host with
forced/poisoned GC: ragdoll modes/replay, physical bone bindings, capsule
movement, joints and shared runtime controls. The ragdoll replay alone executes
39 events, verifying activation pose/velocity, copied mode inspection,
collision mask restoration/suspension, no-jump recovery, actual changed skin
pixels, retained edits, reset, authored physical seek and a loop-crossing seek
that emits no gameplay cue. The Radiant dimension-cast lint passes. Final
boundary and aggregate qualification are still running; the all-scope goal
remains active.

The final export-boundary run reports the same six standing Class-F imports
(**140 total vs. 165 baseline**), with no added ragdoll import violation. The
final live-ASan attempt again aborts before the fixture at
`lib/fiber.c:187 fiber_stack_prime` with `stack-use-after-scope` (LR12-43).
Keep that qualification limit open; no sanitizer suppression or native-stack
GC scanning was added. The normal-host five-fixture receipt is **106 events**
(39 ragdoll, 20 physical-bone, 12 character, 12 joint, 23 runtime).

The frozen Lambda baseline completes **6307/6307**, including **1921/1921**
Lambda tests, **350/350** MIR GC-stress cases, **847/847** JS MVP/LMD cases and
**121/121 + 55/55** optimization checks. The broader registered input selection
records **4562/4589**: three modular-wiki cases, seven wiki-format cases, five
PDF/RTL visual cases and twelve script-format round trips fail. One modular-wiki
case also fails from the repository root using the same immutable executable;
its native formatter reports that MediaWiki output needs the runtime/package
API. Other wiki conversion failures report an `input_type` option error;
round-trip failures include AsciiDoc/Man document differences. These are raw
failed qualification receipts, not a green input aggregate. No related source,
expectation or test harness was modified for this gaming delivery.

The normal-host Radiant aggregate is still progressing through its UI inventory.
The source boundary and immutable host/native hashes are recorded in
`temp/scene3d-ragdoll/qualification.json`; matching source copies live under
`qualified-source/`. The initial sandboxed input pilot was stopped and its raw
partial artifacts retained; qualification uses the separate host-enabled run
with loopback access. Later targeted checks do not rewrite raw aggregate data.

### Next bounded delivery: M4 graph/grid shortest paths

After the ragdoll qualification checkpoint, deliver native graph/grid A* before
navmesh baking, crowd motion and authoring. Keep constructors and bounded path
queries pure (**S12.1.1v3 / D9.1.1–D9.1.3 / D9.3.4**); scene services later
reuse the same context-free provider through the existing host boundary.
Accept stable node IDs, finite nonnegative costs, filters and explicit search
budgets. Use an admissible metric or a zero heuristic. Distinguish complete,
partial, unreachable and budget-exhausted results, with copied paths and work
counters. Acceptance compares weighted routes to an independent shortest-path
oracle, verifies deterministic ties/filters and separate budget outcomes, and
checks 2D/3D grids including blocked-corner traversal. Pair native provider
checks with interpreter/JIT/AUTO goldens and applicable ownership/effect gates.
Navmeshes, clearance baking, generation-checked rebakes, agents and avoidance
remain separately tracked M4 work; no graph-only capability claims those.

### Final ragdoll aggregate receipts

The frozen Radiant aggregate completes **8102 passes / 140 partials /
414 failures / 2 skips** across 8658 checks. Native Scene3D passes **104/104**,
UI **744/744**, View **255 passes / 1 skip**, page load **111/111**, DOM
**165/165**, and page snapshots **51/51**. Render baseline records **207 passes /
4 partials / 1 skip**. Layout retains the preceding **4725 passes /
136 partials / 413 failures**. The remaining failure is the same CSS-memory
budget lane: `bschool` initial/recascade CSS-role live bytes are **739712**
against **731361** admitted bytes. That harness ran from the isolated workspace
whose `./lambda.exe` resolves to the frozen qualified host; this is a same-host
failure, unlike the older comparison involving the shared root executable.
No layout expectation or memory budget was changed.

The ragdoll core slice is implemented and its focused acceptance is qualified,
with the aggregate and live-ASan limits above retained. The full gaming goal
remains active; M4 graph/grid shortest paths is the next bounded delivery.
Outstanding M2/M3 profiles remain in the delivery table rather than being
silently counted complete. All 25 recorded source/header/test hashes still
match the frozen boundary after qualification. Raw pilot, input, Lambda and
Radiant receipts remain separate under `temp/scene3d-ragdoll/`.

After qualification, a root-cause comment was added at the tested mass-centre
velocity calculation. It changes no executable behavior; the manifest retains
the compiled source hash/copy and records the annotated source separately.

## M4 graph/grid pathfinding delivery — 2026-10-29

The native immutable graph provider and `lambda.navigation` constructors,
validation and bounded path queries now implement the first M4 slice
(**S12.1.1v3 / D6.3.3 / D9.1.1–D9.1.3 / D9.3.4**). It owns copied node,
edge and guard data, uses stable IDs and weighted admissible A*, and returns
separate complete, partial, unreachable and budget-exhausted outcomes. The
metric uses a global lower bound on cost per world distance; zero-cost edges
safely reduce it to zero. Both 2D and 3D grids honor costs, group filters and
all intermediate cells of a diagonal, including 3D face/edge clearance cells.
Search, graph size and output ownership have explicit bounded contracts; see
[Navigation](../../doc/Lambda_Navigation.md).

The existing priority queue gained custom comparison, relocation notifications
and indexed key updates, preserving its integer-priority API. This reuses its
heap operations instead of introducing another heap or quantizing costs.
The former four queue tests lived in an unregistered legacy network file; they
were moved into a registered standalone queue suite alongside two new indexed
ordering cases. Native navigation tests use independent Bellman–Ford across
seeded weighted graphs, source-order/ownership controls, fractional decrease
keys, filter/guard budgets and analytic grid geometry. The compiler lives in
LowerCore and its runtime result adapter roots all arguments/builders; no pure
package imports Radiant internals or creates graphics/audio resources.

Focused qualification passes **12/12** native navigation cases and **6/6** queue
cases. Navigation and physics paired goldens pass **57/57** across
interpreter/JIT/AUTO and **38/38** through the instrumented ASan host on
interpreter/JIT (`detect_leaks=0`). Navigation uses forced collection on every
allocation plus freed-memory poisoning, including longer result retention and
Unicode IDs. Physics retains its preceding forced/poisoned controls. Neighbor
checks pass **104/104** native Scene3D cases and **10/10** network scheduling
cases. The final module-boundary check still reports the same six standing
Class-F imports (**140 total vs. 165 baseline**), with no new navigation import
violation.

The first static-library gate found that the new compiler was absent from the
explicit lambda-data/Core source lists. Those two inventories were corrected
in `build_lambda_config.json` and regenerated; gate builds then succeeded.
The raw core aggregate records **6305/6307**, with two HTTP self-spawn cases
failing after the shared `test/test_serve_gtest.exe` disappeared. The isolated
test overlay now supplies every immutable native executable, including files
missing from the shared tree. The exact three HTTP tiers then pass **3/3** on
the same frozen host/binary. This corrects environment setup without altering
a test expectation or HTTP implementation; raw failures remain preserved.

The navigation directory was subsequently added to the explicit Lambda golden
discovery inventory. Exact registered navigation checks are separate from the
raw aggregate above. An initial broad name filter also matched an unrelated
Word navigation fixture under forced-GC settings; that receipt is not used as
navigation qualification. The exact navigation prefix is now used. Release
build/export checks pass, both new goldens pass on the installed root release
host, and the packaged `release/lambda` passes the path fixture from its own
working directory using the packaged navigation module. Artifacts and source
hashes are under `temp/scene3d-navigation/`.

This delivers graph/grid shortest paths only. Scene3D asset reconciliation,
navmesh clearance/baking, generation-checked publication, fair agent jobs,
links/corridors/funnel smoothing and obstacle avoidance remain M4 work.
The broad live `navigation` capability stays false. Outstanding M2/M3 profiles,
M5–M12 and the four Lambda Script KIV scopes remain as previously recorded;
the all-scope goal is active.

The exact registered navigation prefix passes **2/2** on each of interpreter,
JIT and AUTO with forced collection on every allocation and freed-memory
poisoning (**6/6**). This is the new-directory registration receipt; it does not
rewrite the preceding raw aggregate or the overly broad name-filter attempt.
The latter is retained as diagnostic-only data. All raw failed HTTP cases have
successful exact rechecks after fixing the isolated executable tree.

The next M4 slice integrates versioned graph/grid assets with the existing scene
host boundary. Stage a fresh immutable compiler owner for each asset edit;
publish only valid candidates, preserve unaffected paths/clock on unrelated
camera edits, and invalidate jobs by asset generation before releasing their
old graph. Then add the 2D/3D surface/clearance bake, corridor/link/funnel and
agent work from design §5. Native source placement follows §14: reusable
context-free providers stay below runtime/Radiant; Scene3D integration and bake
services live under `radiant/scene3d/`. General gameplay policies remain KIV.

## M4 Scene3D graph/grid asset ownership — implemented, 2026-10-29

**Outcome:** reuse the pure immutable provider through the existing live
`radiant.scene` boundary without acquiring a physics world or a GPU context
(**S12.1.1v3 / D5.5.2 / D6.3.3 / D9.1.3 / D9.5.6**). Scene resources own
versioned graph/grid assets. Queries return asset generations; stale requests
reject, and explicit current-generation checks detect invalid authored edits.

**Owner and implementation:** `Scene3dEntry` owns navigation separately from
its disposable graphics projection. Direct scene resources accept typed graph/
grid attributes or a `data` map/JSON object. A call-local JSON Input is destroyed
with its pool; the compiler retains copied native data only. Reconciliation
stages all changed assets before retiring old owners. Equivalent compiled data
keeps its generation; explicit revision, identity replacement, removal/re-add or
changed graph data publishes a new generation. A malformed candidate preserves
the whole previous cache and reports rejection. Tick-sampling rejection remains
retryable after the tick, rather than poisoning that authored epoch.

**Acceptance:** graph/grid live package queries match pure-provider results;
repeated queries reuse their compiled owners; camera changes do not recompile
assets; navigation-only edits do not reproject graphics; context loss preserves
CPU graph/generation; template rebuilds retain equivalent graphs; multi-asset
edits commit together or retain the whole prior cache; malformed data, placement,
transform/schema errors and stale generations reject; revision/removal/re-add
invalidates old paths; cache reconciliation leaves the scene clock intact;
reentrant authored edits reject before publication and retry after sampling.

**Verification budget:** focused cache and live-package native cases first;
then the complete native Scene3D suite, graph/queue neighbors, pure navigation
and physics tier/GC controls, source/header/boundary lint, and required Lambda/
Radiant baseline gates on frozen binaries and isolated outputs. Preserve raw
failures and distinguish standing/environmental failures from successful exact
rechecks. Artifacts live under `temp/scene3d-navigation-assets/`.

This milestone does not implement navmesh clearance/baking, surface corridors,
links, asynchronous publication, agents or avoidance. The broad navigation
capability remains false, and the all-scope goal stays active.

The lifecycle review reproduced generation reuse after viewport release: both
the recreated cache and another cache in the same document initially published
generation 1. The regression fails before the repair. Generation allocation now
belongs to the document registry, which survives viewport retirement; staged
candidate publication advances that shared sequence only on commit
(**D5.5.2 / D9.5.6**). Focused and final receipts below distinguish this repair
from the earlier frozen aggregate executables.

### Asset milestone qualification

The final lifecycle repair and shared acquisition helper pass **111/111** native
Scene3D cases and all **7/7** navigation cases with every-allocation GC and
freed-memory poisoning. Pure navigation/physics and the new typed template
paired golden pass **60/60** across interpreter/JIT/AUTO and **40/40** through
the instrumented ASan host across interpreter/JIT (`detect_leaks=0`). The
optimized release host passes **20/20**, and its host-export check passes
**284** listed exports. Native graph and queue neighbors pass **12/12** and
**6/6**. The new live package handles JSON and typed assets, stored route
invalidation, template redraws and queries without graphics/physics acquisition.

The frozen broad checkpoint passes Lambda core **6309/6309**. Its required
input companion remains **4562/4589**, with the same 27 failing cases in modular
wiki/markup, script-format round trips and PDF/visual behavior recorded at the
preceding checkpoint. The full Radiant result is **8108 passed, 140 partial,
414 failed, 2 skipped** out of 8664: native Scene3D **110/110** at that checkpoint,
UI **744/744**, viewer **255 passed / 1 skipped**, DOM **165/165**, page loads
**111/111**, snapshots **51/51**, render **207 passed / 4 partial / 1 skipped**.
Layout records **4725 passed / 136 partial / 413 failed**; the remaining failure
is the standing CSS-memory case. These are not green aggregate gates. The
final document-sequence repair is qualified separately by the failing-before
regression, final native **111/111**, forced-GC **7/7**, and current-host checks;
the earlier raw checkpoint is preserved rather than rewritten.

The final strict Radiant boundary DSO rebuild links. The boundary checker still
fails for the same six standing Class-F imports (**140 total vs. 165 baseline**),
with no added navigation import. Dimension lint and diff whitespace checks pass.
Navigation declarations live in the existing `scene3d.hpp`; the header checker
reports no new violation, while its standing **70/24** count remains open. The
previously recorded live-ASan fiber limitation **LR12-43** is not suppressed.

Artifacts: `temp/scene3d-navigation-assets/qualification-lifecycle-final.json`,
`qualified-lifecycle-source/`, `generation-before.json`, final native/GC and
focused receipts, and separate `lambda-results/`, `input-results/` and
`radiant-results/` raw reports. The final release executable is
`temp/scene3d-navigation-assets/lambda-release-final.exe`; the workspace
executable was in use and was not replaced. No test expectation, boundary
allow-list or header cap was weakened.

The next M4 milestone is surface navigation: a shared, normalized closest-point
primitive; immutable triangulated 2D/3D surfaces with slope/area filtering;
polygon corridors and grounded funnel waypoints; genuine radius/clearance
baking; links and generation-checked jobs; then controller-backed agents and
bounded local avoidance. Do not represent portal shortening alone as radius
clearance, or centroid-graph cost as globally optimal Euclidean travel. Reuse the
existing provider, precise result builders and source/pose readers. Gameplay
perception, decision-making, coordination and inspection remain Lambda Script
KIV. All broader M2/M3 profiles and M5–M12 remain in the active all-scope goal.

## M4 point-agent surface component — implemented, 2026-10-29

**Outcome:** supply native walkable-surface connectivity and grounded paths as
prerequisites for clearance baking and controller-backed agents. Preserve the
full M4 acceptance in design §5; a triangulated point-agent profile is an
intermediate component, not completion of clearance/agents or of the goal.

**Owner and approach:** promote the existing normalized triangle closest-point
algorithm into shared numeric helpers, retaining the physics API as a wrapper.
An immutable lower provider owns 2D/3D triangulated surfaces and uses the existing
weighted A* graph for corridors. Native result conversion and Scene3D assets
reuse their existing adapters (**S12.1.1v3 / D6.3.3 / D9.1.1–D9.1.3 /
D9.3.4 / D9.5.6**). For 3D walking, use an explicit Y-up projection, slope
filtering and height interpolation at crossed portals. Surface-path cost must
identify the centroid graph metric separately from actual waypoint length.

**Acceptance:** analytic planar/turned corridors; a hole and disconnected
islands; sloped/filtered/disabled areas; nearest-surface endpoint projection;
3D height changes retained along straight horizontal segments; weighted route
selection; exact welded adjacency; source ownership, malformed/nonmanifold
geometry and numerical limits; bounded projection/search/funnel work; copied
results and generation checks through pure and live APIs. Positive radius must
ultimately use genuine domain erosion/clearance baking, not portal shortening.
Follow this component with radius/height/step-aware baking, links/jobs and agents.

**Verification budget:** focused native geometry/provider cases and independent
analytic controls while editing; neighboring physics/native navigation cases
for the shared primitive; paired Lambda fixtures across interpreter/JIT/AUTO,
every-allocation GC/poisoning and ASan; focused Scene3D lifecycle integration.
Run required broad gates at a coherent milestone boundary and preserve the
standing aggregate limits. Temporary artifacts remain under
`temp/scene3d-navigation-surfaces/`.

The corridor/straight-path split and clearance-erosion requirements also match
[Detour's query contract](https://recastnav.com/classdtNavMeshQuery.html) and
[Recast's radius/height settings](https://recastnav.com/structrcConfig.html).
These references inform the geometry contract; no vendored implementation is
modified or copied into the repository.

### Surface component implementation and focused evidence

`lib/navigation_mesh.c` now owns welded triangulated 2D/3D surfaces, manifold
adjacency, per-face costs/groups/disabled flags, Y-up slope admission, bounded
nearest-face projection, weighted A* corridors and grounded funnel paths. It
retains height changes at crossed portals and reports actual polyline length
and area-weighted travel cost separately from centroid-graph cost. Partial
paths retain the requested goal projection separately from the reached end.
Search/projection/assembly exhaustion never publishes an unverified movement
path. This is the point-agent surface component; it does not satisfy positive
radius/height/step clearance, links, jobs or agents.

The old physics triangle closest-point implementation moved into
`lib/math_utils.h`; the physics API delegates to that shared primitive. Native
navigation now shares its vector predicates/distance helpers rather than
copying them. The compiler uses one graph/grid/mesh kind table, and the existing
pure/live result adapter handles all three kinds with precise roots
(**D6.3.3 / D9.1.1–D9.1.3 / D9.3.4**). Surface assets use the existing atomic
scene cache and document-wide generations; equality includes surface geometry
and area costs even when centroids/graphs are identical. A combined scene
surface-vertex quota bounds retained geometry.

A seeded maze found a real lifting failure: normalized endpoint projection
moved an on-edge point by one ulp, and near-parallel determinant division
amplified that error. The repair classifies parallel/collinear cases with an
arithmetic roundoff bound before division. The failing receipt and diagnostic
are preserved under `temp/scene3d-navigation-surfaces/`; no centroid fallback,
fixture-specific offset or relaxed expected path was added. The independent
grid-connectivity/domain oracle now passes all 40 seeded mazes, with additional
collinear controls at scales `1e-100`, `1` and `1e100`. An explicit maximum-slope/vertical-face control also passes with the existing
admission rule.

Focused current checks pass **27/27** native graph/surface/geometry cases,
**115/115** physics cases, **9/9** live/native navigation cases both normally
and under every-allocation GC/poisoning, and **63/63** paired navigation/physics/
typed-template checks on interpreter/JIT/AUTO. The instrumented ASan host passes
**42/42** on interpreter/JIT (`detect_leaks=0`). The typed template golden was
extended only with its newly authored mesh asset. Broad gates and release
receipts follow after completion; source/binary hashes and isolated raw outputs
are under `temp/scene3d-navigation-surfaces/qualification.json`.

For the next clearance/bake component, the existing CPU geometry reader is
currently coupled to `Scene3dBuild`/the projection pool. Extract a real CPU
reader/collector with caller-owned storage and located diagnostics; do not
construct a fake render entry or require a GPU projection to acquire geometry.
Collect explicitly selected world-transformed raw geometry, including obstacles
and ceilings, rather than assuming admitted point-mesh faces alone prove
clearance. Use the existing `lib/thread_pool.h` submission API for immutable
worker inputs, document-owned cancellation, and generation-checked publication
on the owner thread. Empty bakes must be valid empty domains, not fabricated
disabled triangles. Clearance erosion must cover radius, headroom and step
constraints; source/profile hashes and grid precision belong in the saved bake
metadata. Off-mesh links, dirty jobs, controller-backed agents, avoidance and
the remaining native gaming roadmap stay active.

### Surface component aggregate checkpoint

The same frozen source checkpoint passes Lambda runtime **6310/6310**. The
input companion remains **4562/4589** with the recorded 27 markup/round-trip/
PDF failures. Full Radiant records **8111 passed, 140 partial, 414 failed,
2 skipped** out of 8667: native Scene3D **113/113**, UI **744/744**, viewer
**255 passed / 1 skipped**, DOM **165/165**, page loads **111/111**, snapshots
**51/51**, render **207 passed / 4 partial / 1 skipped**. Layout remains
**4725 passed / 136 partial / 413 failed**, plus the standing CSS-memory failure.
These broad input/Radiant gates remain non-green; raw reports are preserved.
The optimized standalone release passes **21/21** focused goldens and **284**
listed host exports. It is available at
`temp/scene3d-navigation-surfaces/lambda-surface-release.exe`; the workspace
binary was not replaced.

The strict lib/Core/IO/Radiant boundary images build. The module checker retains
the same six standing Class-F failures (**140 imports vs. 165 baseline**), with
no added navigation import. Dimension lint and diff whitespace pass. No new
Radiant header was added; the header checker still reports its standing
**70/24** count. Live-ASan qualification retains the previously recorded
**LR12-43** fiber limitation; the passing 42-case ASan matrix does not claim
coverage beyond it. No expectation, allow-list or cap was weakened.

This closes the point-agent surface/corridor component only. Positive-radius
clearance, headroom/step baking, source collection, links, jobs, agents and
avoidance remain M4 requirements. The broad `navigation` capability remains
false; `navigation_surface` reports this implemented component. The all-scope
goal, broader M2/M3 profiles and M5–M12 remain active, and the four gameplay
policy/inspection scopes remain Lambda Script KIV.

## M4 clearance baking and publication — active milestone, 2026-10-29

The preceding turn delivered the surface component and verified it; it was
progress. This milestone now implements the actual producer for radius/height/
step-compatible navigation, with explicit source selection and immutable bake
inputs (**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.5.6**). The all-scope goal and
remaining M4/M5–M12 requirements are unchanged.

First extract the existing geometry decoder into a real CPU source interface,
then collect explicitly selected, world-transformed source meshes with copied
provenance. Build a bounded raster/spans representation with conservative floor
coverage and obstruction/headroom tests, erode the navigable domain for the
agent footprint, validate steps, and emit ordinary surface connectivity with
bake metadata. Empty bakes publish valid empty domains. Source/profile identity
and document generation checks must prevent stale job publication.

Acceptance includes a floor with a hole, narrow/wide passages at positive
radius, low/high ceilings, traversable/blocked steps and stacked levels; source
transforms/reference reuse, source edits during a job, cancellation, empty
results and metadata/reopen. Repeated camera edits must not bake again. Native
geometry/kernel controls and focused pure/live ownership tests run while
editing; required broad gates run at the milestone boundary. Artifacts use
`temp/scene3d-navigation-bake/`; existing unrelated aggregate limits remain
visible rather than being masked.


### Clearance producer/component checkpoint — 2026-10-29

Implemented the CPU geometry interface and conservative cell producer inside the
active bake/publication milestone. This is progress, not closure of M4 or of the
all-scope goal (**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.3.4 / D9.5.6**).

- The renderer now uses the extracted CPU geometry decoder. Explicit static
  mesh selections copy referenced/inline geometry in authored world coordinates,
  with a combined unique-vertex/triangle budget and canonical SHA256 source hash.
  Collection does not acquire a Scene3D runtime, projection or GPU resources.
  Instanced/skinned/morphed source poses require a later explicit snapshot
  profile; unsupported inputs reject without replacing the caller's snapshot.
- `lib/navigation_bake.cpp` clips triangles into bounded columns, merges vertical
  spans, verifies full supporting-floor union with an edge-event sweep, checks
  quantized headroom/steps and erodes full output cells for the horizontal disk.
  Nonwalkable geometry participates in obstruction, closed props include their
  bottom faces, and stacked floors remain separate. The radius neighborhood
  reads immutable candidates, so updated masks/costs cannot cascade by iteration
  order. Empty inputs/eroded results are real empty domains.
- `lambda.navigation.bake` describes this pure CPU producer. The existing path
  provider returns compatible-profile cell routes, projection/assembly budgets,
  partial endpoints and the baked coordinate/profile metadata. Scene3D
  `navigation-bake` resources cache native owners, retain camera-independent
  generations, version profile changes and retain prior owners on invalid edits.
  The separate point-agent mesh also now accepts explicitly empty paired arrays.
- The first representation deliberately retains four-neighbor cells and quantized
  floor levels. It is conservative and can need finer resolution for passages;
  it does not claim polygonized/funnel paths on the original geometry. Physics
  still resolves actual support and motion. The public capability is
  `navigation_bake_cells`; broad `navigation` stays false.

Focused evidence under `temp/scene3d-navigation-bake/`: the native provider's
41 cases include a seeded independent whole-rectangle clearance oracle (32 maps,
four radii), tiny interior holes/duplicate overlaps, ceilings, physical risers,
stacked levels, profile admission, empty domains and work/cancellation failure.
All 117 native Scene3D cases and 115 physics cases pass after decoder extraction.
Four navigation goldens pass in all three tiers under every-allocation GC and
poisoning (12/12); the ASan host passes interpreter/JIT (8/8). A separate native
ASan/UBSan harness instruments the navigation/mesh/bake/queue algorithms and
runs the same 41 cases; utility allocation/logging helpers and GTest remain
uninstrumented. Leak detection is unavailable on this macOS platform and is
explicitly disabled. These are correctness/lifetime checks, not benchmarks.

The final metadata, empty-cache and rendered/context-recovery checks also pass.
The frozen focused checkpoint is `temp/scene3d-navigation-bake/qualification-focus.json`
with the matching source/binary hashes and logs. Export validation passes for
284 host symbols, dimension lint and whitespace checks pass, and no new Radiant
header is introduced. Header lint retains the standing 70/24 inventory failure.
Strict boundary images build; the checker retains exactly the same six standing
Class-F imports (140 versus baseline 165), with no exception changes. Required
aggregate qualification remains due at the full bake/publication milestone
boundary. The previous surface milestone's raw aggregate failures remain
recorded above; no new aggregate result is claimed.

Next work remains the immutable background-job/publication adapter over selected
scene sources, settings/source hashes in saved compiled assets, stale/cancelled
job rejection, polygonization/links, then agents and avoidance. Main-thread
source collection exists internally but is not yet exposed as a background bake
operation. M2/M3 wider profiles and M5–M12 are still outstanding. All four
script-policy/inspection scopes remain KIV.

### Background bake publication — active implementation, 2026-10-29

The preceding goal turn was progress: it delivered and focused-qualified the
clearance cell producer. This turn adds source-descriptor assets and native
background jobs with copied geometry/settings, cooperative cancellation,
main-owner generation/provenance validation and explicit publication
(**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.5.6**). The finite acceptance cases
are start/poll/publish against a paused viewport, source/settings edits before
publication, superseding jobs, cancellation, empty results, template/context
lifetime and saved metadata/reopen. Workers receive no DOM/Item/reader pointers.
Source fingerprint checks exclude the camera; SHA256 snapshots and source
references are checked again before publication. Artifacts use
`temp/scene3d-navigation-jobs/`. Required aggregate qualification follows this
bake/publication boundary; M4 polygonization/links/agents and all later stages
remain part of the active goal.


### Background source jobs and saved cells — implementation checkpoint, 2026-10-29

Source-selected `navigation-bake` descriptors now support explicit native
start/poll/publish/cancel/release/export operations through
`lambda.navigation.scene`. This completes the immutable job/publication and
saved-cell part of the active clearance milestone; polygonization, links,
agents and avoidance remain M4 work (**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 /
D9.3.4 / D9.5.6**).

- Each viewport lazily owns one worker. At most eight retained jobs and the
  combined selected-triangle quota bound copied inputs. Worker state contains
  native geometry/settings/results only; progress uses atomics and result
  publication uses release/acquire. Cancellation and joining precede teardown.
  Export/release keep immutable asset ownership independent from the job.
- Publication runs on the main owner outside tick sampling. It verifies the
  actual root, target generation, latest request, settings hash, fresh source
  hash and selected node identities before swapping one compiled owner. Source
  edits, supersession and actual root replacement reject old unpublished work.
  Camera edits/context recovery preserve navigation. Equivalent typed redraws
  retain pending work and previously published generations.
- Version-1 compiled-cell maps preserve Y-up coordinates, source/settings
  SHA256, complete clearance settings and exact slope radians. Loading checks
  canonical cell order, bounds, headroom, masks, costs and budgets, then uses
  the shared graph builder. Empty arrays remain empty domains. Settings hashes
  normalize signed zero for JSON round trips. Stored artifacts retain source
  provenance; they do not sample a newly edited render scene.
- Transport DTOs now use the existing ordinary-map builder, exposed through
  `RootedValueBuilder::DATA_MAP`. The previous VMap output was unreadable by
  LowerCore's MarkReader and serialized an empty bake as `{}` at the JS
  membrane. The correction shares rooted map construction rather than adding
  another reader representation (**S12.1.1v3 / D10.1.7 / D6.3.3**).
- Typed fixture imports exposed a native-export loader defect: a resident T0
  module had no complete MIR export image, and an existing hot satellite was
  mistaken for one. Export compilation now addresses the initialized T0 slab,
  appends this image's property-key suffix and retains any published satellite
  as a private Script-owned image. It neither reruns the initializer nor
  promotes this execution-local image into the shared cache. Cold exports,
  retained old native callbacks, T0 callbacks and repeat imports are covered
  (**D8.3.2 / D8.3.5 / D9.3.2**).

Frozen milestone evidence is under `temp/scene3d-navigation-jobs/`, with source,
host and 132 runner hashes in `qualification-gates.json`. All 124 native Scene3D
cases, 115 physics cases, 42 navigation provider cases and nine digest cases
pass. Seven live job cases also pass every-allocation GC/poisoning; native
resident-export regressions pass repeated fresh runtimes and forced GC. The
42-script matrix passes debug interpreter/JIT/AUTO, full-ASan interpreter/JIT
and optimized AUTO, all with allocation-GC/poisoning. These are correctness
checks, not performance evidence.

A selective ASan/UBSan build instruments the navigation algorithms, canonical
digest fields, LowerCore adapter, runtime navigation adapter, Scene3D source/job
owners and native harness. Its 11 bake/source/publication/teardown cases pass;
the independently instrumented provider also passes all 42 cases. Other runtime,
rendering and utility archive objects remain uninstrumented in this selective
lane. Leak detection is unavailable on this macOS platform and disabled. The
previous whole-live-host LR12-43 fiber sanitizer limit is not claimed resolved.

The full Lambda baseline passes 6,317/6,317. Input remains 4,562/4,589 with exactly
the same 27 named failures as the preceding checkpoint. The completed Radiant
aggregate records 8,122 pass / 140 partial / 414 fail / 2 skip (8,678 total),
with the same reported failure names and totals as the previous surface checkpoint.
Scene3D passes 124/124 inside the aggregate, and UI automation passes 744/744.
The 413 layout failures and one CSS-cascade-memory failure remain qualification
limits; no assertions, masks or goldens were relaxed. Host exports pass
284 symbols; dimension lint and whitespace pass. No new Radiant header is
introduced; header lint retains its standing 70/24 inventory failure. Strict
boundary images build after declaring the core image's crypto link dependency
for compiled-bake fingerprints; the checker still reports the same six standing
Class-F imports (140 versus baseline 165), with no ratchet exception changes.

The full goal remains active. Remaining clearance work is polygonized surface
connectivity/grounded funnel routes and links, followed by native agent movement
and bounded avoidance. Wider M2 CCD/M3 movement profiles and M5–M12 remain
outstanding; all four gameplay-policy/inspection scopes remain Lambda Script
KIV.


### Polygonized bake regions — active implementation, 2026-10-29

The previous turn was progress: background publication, saved cells and resident
native-export lifetimes are implemented, with focused and Lambda gates passing;
the Radiant aggregate subsequently completed with unchanged named failures
(recorded above). Its frozen runners and source receipt remain under `temp/scene3d-navigation-jobs/` while this independent
M4 delivery starts (**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.5.6**).

Add an explicit `representation:"polygons"` bake profile. Partition the admitted
cell domain into deterministic convex rectangles with matching floor/ceiling,
area cost and groups; derive shared portals including partial boundaries, and
route across the resulting region graph. Reuse the existing numerical funnel
and grounded-waypoint assembly. Step portals retain departure/arrival heights;
filters, layered surfaces, partial endpoints and projection/search/assembly
budgets remain explicit. Saved cells reconstruct the same selected profile.
The existing cell profile keeps its wire fingerprint and semantics.

Acceptance: an open floor merges to one region and routes directly; an L-shaped
floor and hole route remain inside the eroded domain; T-junction portals join
unequal rectangles; area/filter boundaries remain distinct; stacks stay separate
and admitted steps retain both heights. Independent sampled-domain controls,
profile/empty/import equivalence, cancellation and live/save/reopen checks
challenge the implementation. Focused native and pure/live checks run while
editing; qualification follows the finite region/portal milestone. Links,
agents/avoidance, remaining M2/M3 profiles and M5–M12 retain their full scope.
Artifacts use `temp/scene3d-navigation-regions/`.


### Convex-region producer and portal routes — focused checkpoint, 2026-10-29

The explicit `representation:"polygons"` profile is implemented over the same
conservative clearance cells. This is progress toward M4, not closure of M4 or
of the full goal (**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.3.4 /
D9.5.6**).

- A deterministic rectangle partition preserves floor, ceiling, cost and group
  boundaries. Directed shared intervals join unequal region edges; stacked
  floors remain separate, and the original step/headroom admission still owns
  connectivity. The selected profile builds one primary graph, so scene graph
  quotas count region nodes rather than backing cell records.
- The triangle-mesh funnel/grounded assembler is now shared by both producers.
  Region portals provide separate departure/arrival heights, preserving explicit
  vertical steps. Portal lookup and funnel/crossing work share the assembly
  budget; partial endpoints and failure/exhaustion remain distinct. Graph metric
  and weighted grounded travel remain separate quantities. The chosen centroid
  corridor does not promise globally minimum weighted geometric travel.
- Pure/live profile maps, result domain/region IDs, saved-cell reconstruction,
  generation changes and `navigation_bake_polygons` expose the feature. The cell
  profile remains available and retains its wire hash; a frozen previous host
  and the new validated host produce the same legacy-profile fingerprint.
  Background jobs retain the original immutable inputs/provenance checks.
- A new invalid-tag control exposed a C++ enum-load violation under UBSan before
  the native validation check could reject it. The descriptor now stores a
  `uint32_t` tag until validation. The invalid value is still tested and rejected;
  no sanitizer check was suppressed. A live test also initially used the wrong
  polling global; it now follows the existing fixture's `jobToken` contract.

The frozen validated hosts/runners, source hashes and copied source receipt are
in `temp/scene3d-navigation-regions/qualification-gates.json` and
`qualified-sources/`. All 126 native Scene3D cases and all 51 provider cases pass,
as do 115 physics controls and nine digest controls. Nine live cell/polygon job
cases pass every-allocation GC/poisoning. The 48-script matrix passes debug
interpreter/JIT/AUTO, full-ASan interpreter/JIT and optimized AUTO, with forced
GC/poisoning. Numeric/domain controls include concavity, holes, partial-edge
portals, headroom/area separation, zero costs, explicit steps and stacks,
source reordering and scales from `1e-100` to `1e100`. Forty-eight seeded domains
agree with an independent four-neighbor reachability oracle and sampled route
containment. These are correctness checks, not benchmarks.

Selective ASan/UBSan instruments the provider and shared funnel, and passes all
51 cases, including invalid-tag rejection and late work-budget failure. The
instrumented source/runtime/job-owner lane passes 13 publication, reload,
recovery and teardown cases under forced GC. Other ordinary runtime/rendering
archive objects remain uninstrumented in that lane; leak detection is disabled
because it is unavailable on this macOS platform. The standing whole-live-host
fiber sanitizer limit is unchanged.

Input qualification remains 4,562/4,589, with exactly the same 27 named failures
as the completed background-job checkpoint. The rebuilt Lambda and Radiant
aggregate gates are running sequentially. Host exports pass 284 symbols,
dimension lint and whitespace pass, and strict boundary images build. The
checker still reports the same six standing Class-F imports (140 versus
baseline 165), without exception changes. No new Radiant header was introduced;
the standing header inventory limit remains unrelated debt.

Next M4 work remains explicit links, dirty-tile updates, agent/controller motion,
bounded avoidance and navigation authoring/inspection overlays. Wider M2/M3
profiles and M5–M12 remain outstanding. The four gameplay-policy/inspection
scopes remain Lambda Script KIV; the full goal stays active.


#### Region storage accounting correction — 2026-10-29

A review control showed that counting only merged region nodes let three
32,768-cell bakes enter a cache whose prior combined storage limit was 65,536.
The new regression failed before the repair. Scene statistics now retain actual
graph nodes separately from `storage_nodes`: bake cells contribute their backing
count, and other assets contribute graph nodes. One shared admission helper
checks graph, vertex and storage limits in both staged reconciliation and
background publication (**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3**).

The corrected cases retain the old cache/generations after overflow, reject a
ready job whose backing cells exceed the combined limit, and allow that same
immutable job to publish after another asset is removed. Four live/cache
polygon cases pass. The shared test owner is extracted from the existing native
navigation owners rather than duplicated for the third case.

The earlier validated-host aggregates completed before this correction:
Lambda 6,318/6,318; Radiant 8,228 pass / 429 partial / 21 fail / 2 skip
(8,680 total). The reported failure categories are a subset of the earlier
checkpoint, but the large layout status change is not attributed to navigation;
the shared worktree changed between checkpoints. Raw results are retained in
`qualification-validated.json` and the `*-validated-results/` folders. The final
quota-corrected source is being rebuilt and requalified; those previous results
are not presented as proof for the corrected binary. Provider algorithms and
wire formats are unchanged. The full goal and all remaining scopes stay active.


#### Final quota-corrected focused receipt — 2026-10-29

`qualification-gates.json` now selects the unique `lambda-regions-*-quota`
hosts and `aggregate-quota-bin/` runners; `quota-sources/` preserves the checked
source, with additional workspace hashes for concurrent edits. The current
baseline inventory was re-read: 72 input, 31 Lambda and 29 Radiant runner entries,
with no additions or removals from the frozen selection.

All 128 native Scene3D cases, 51 navigation provider cases, 115 physics controls
and nine digest controls pass. Eleven live cell/polygon cases pass forced GC;
the 48-script debug/ASan/optimized matrix passes again. The instrumented
source/job-owner lane now passes all 15 cases, including backing-storage
admission and publication retry. Provider source hashes are unchanged from the
51-case ASan/UBSan receipt; `provider-source-comparison.json` records the check.
Host exports (284), dimension lint and whitespace pass; strict boundary images
build and the checker retains the same six standing deferred imports. Header
inventory remains 70/24 with no new Radiant header.

The final input/Lambda/Radiant gates run sequentially against these artifacts;
`aggregate-quota-run.json` accumulates their exits and the `*-results/` folders
contain the current receipts. Final aggregate results still need collection.
The feature's focused acceptance is complete; broader qualification and the
remaining M4/M2/M3/M5–M12 scope are still part of the active full goal.


## M4 explicit surface links — active implementation, 2026-10-29

The preceding goal turn was progress: polygon regions, grounded portal routes
and backing-storage admission were implemented and focused-qualified. Its final
aggregate pipeline remains a separately frozen process. This delivery adds
explicit links to immutable 2D/3D surface assets and baked domains, preserving
owned native inputs and generation-checked scene publication
(**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.3.4 / D9.5.6**).

Reuse one native surface view for projection, clearance admission and grounded
subcorridor assembly. Link marker nodes distinguish parallel authored actions
without duplicating the surface/funnel algorithms. Markers cannot become
partial route endpoints. Traversals retain IDs, projected endpoints, direction,
cost, clearance and opaque action/duration metadata; ordinary travel stays
on the surface. The path service describes a traversal; agent execution follows
in the next delivery and arbitrary gameplay callbacks remain outside native
traversal/solving.

Acceptance includes disconnected rooms and 2D floors, one-way/reverse and
parallel links, filters/disabled states, width/height admission, endpoint snap
limits, link projection/search/assembly budgets, retained owner teardown,
partial endpoints, zero-length/zero-cost actions, save/reopen, and live edits
that update link connectivity without rebaking unchanged geometry. Native
controls and pure/live goldens run while editing; required gates qualify the
finite link milestone. Existing processes/fixtures stay frozen until their
qualification completes. Artifacts use `temp/scene3d-navigation-links/`.


#### Previous polygon aggregate receipt collected

The frozen quota-corrected pipeline completed: input 4,562/4,589 (27 failures),
Lambda 6,316/6,319 (three failures), and Radiant 8,230 pass / 429 partial /
21 fail / two skip. Radiant failures remain the cascade-memory case and
20 writing-mode cases. The three Lambda failures are the two validator fixtures
`element_content_pattern` and `ledger_literal_contracts`, with the latter also
repeated by `Tune27FixturesHonorTierSupport`. A fresh control host built with the
concurrent validator ownership fix passes both fixtures in interpreter/JIT/auto
(six executions); that control does not replace a full aggregate receipt.
Evidence is in `temp/scene3d-navigation-regions/qualification-gates.json` and
`temp/scene3d-navigation-links/literal-validation-control.json`. No fixture
expectation was weakened. The current link milestone rebuilds all selected
runners and reruns the required gates against its own frozen host.


#### Explicit links: focused receipt and shared ownership repair

The native provider now joins disconnected mesh/cell/region surfaces through
owned, bounded explicit links. Live link-only edits reuse published geometry;
invalid attachments preserve the working generation, changed action metadata
stales pending jobs, and exports retain the job's captured definitions.
`navigation_links` is advertised independently of the still-incomplete broad
`navigation` capability. The public API/clearance/work contracts are documented
in [Navigation](../../doc/Lambda_Navigation.md).

The typed cell-bake control exposed a missing segment entry-area ID in the
shared route assembler. It is now supplied from the borrowed corridor, and the
native clearance control covers both cell and polygon representations. A
zero-snap mesh control also preserves exactly on-surface points without
accepting its one-ulp off-plane neighbor.

Forced GC exposed a shared JSON ownership defect: `JSON.parse` returned
Input-arena containers that did not trace later GC-owned replacement properties
or elements. It now uses the existing `fn_mutable_value` deep owner conversion
(**D6.3.3**), preserving branded shapes and arrays. The AST regression failed
before this change; both AST/MIR now pass with collection/poisoning on every
allocation. An independent full-host debug/ASan/optimized matrix passes all six
executions. The regression installs its own collection schedule. A format
round-trip harness also now honors the shared runner's executable override
instead of reaching the missing checkout executable. Assertions/fixtures stay
unchanged.

Focused qualification: 134 native Scene3D cases and 61 navigation provider
cases pass; all 54 pure navigation/typed-fixture executions pass across
interpreter/JIT/auto and debug/ASan/optimized hosts. The provider ASan/UBSan
lane passes all 61. The selective
instrumented native/provider/LowerCore/runtime/JSON/source/job-owner lane
passes all 28 navigation cases with forced GC. Other ordinary runtime and
rendering archive objects remain uninstrumented in that lane; the separate
full ASan host covers the shared JSON owner conversion. Leak detection is
disabled on this macOS platform. Host exports pass 284 symbols; dimension lint
and whitespace pass. Strict boundary images build; the checker retains the
same six standing deferred Class-F imports (140 versus baseline 165).

`temp/scene3d-navigation-links/qualification-json-gates.json` freezes the
post-repair hosts, source hashes and 132 native runners. Required aggregate
qualification is still pending for this final generation. Earlier pre-repair
receipts and diagnostics remain separate; they are not transferred to this
binary. The full native gaming goal remains active.

### Next bounded M4 delivery: native agents and actual movement

Add one scene-owned agent service before animation and physics, following
design §3.2. Reuse the
compiled surface/link query provider and the existing sampled capsule
controller; navigation requests desired motion and physics reports achieved
motion. Agent state owns its target, copied corridor/waypoints, asset/path
generations, speed/acceleration limits and repath policy. Fair scheduling shares
a per-tick search budget. No script callback runs inside navigation or solving
(**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.5.6**).

Acceptance: a capsule follows a route around a hole; incompatible clearance
rejects attachment; changed/deleted assets invalidate paths before another
movement command; target changes, cancellation, pause/step, equivalent
templates and context recovery preserve the declared owners. Traversal links
produce an explicit action state/event and cannot silently teleport a body.
Controller contacts/achieved displacement feed bounded stuck/repath behavior.
Add deterministic local disc-neighbor avoidance through a reusable spatial
index, with explicit work/neighbor limits, crossing-agent and narrow-passage
yield controls. Yield does not claim deadlock-free crowd planning; gameplay
task/formation/reservation policy remains Lambda Script KIV.

Use native numeric/oracle and collision controls while editing, then one live
owner/GC lane and required aggregate gates after the finite acceptance cases
pass. Dirty tiles and authoring overlays remain subsequent M4 work; the wider
M2/M3 profiles and M5–M12 stay on the active full-goal checklist.


#### Final link qualification checkpoint

The pre-JSON-repair aggregate completed: Radiant 8,236 pass / 429 partial /
21 fail / two skip, with the same cascade-memory/writing-mode failure
categories. Its Lambda result is 6,318/6,320, failing the concurrently changing
chart dashboard/startup-geometry fixtures; the earlier validator fixture
failures are absent. Input is 4,533/4,591, including format round-trip process
failures caused by the missing checkout executable. These receipts are kept
under `*-results/`; they are not final post-repair qualification.

The final sequential input/Lambda/Radiant pipeline now uses
`qualification-json-gates.json`, `aggregate-json-bin/`, the unique
`lambda-links-*-json-final` hosts and `*-json-results/`. Its progress/results
are `aggregate-json-progress.log` / `aggregate-json-run.json`. The 54-script
post-repair matrix, 28-case instrumented owner lane, six-execution full-host
JSON matrix and 284-symbol optimized export check all pass. Final aggregate
results still need collection before the next implementation milestone.


## M4 agent movement: active implementation

The previous goal turn changed authoritative state: explicit links and native
ownership tests were added, and the JSON parser owner conversion was repaired.
The final link aggregate remains a verified live process while this delivery
implements its next dependency. Begin with a reusable native route follower:
copy verified route/action data; use actual achieved positions for progress;
bound steering/waypoint work; stop on stale generations, off-path motion and
stalled progress; require a generation-checked physical-arrival acknowledgement
for a link. Then bind scene-owned targets and capsule movement through the
fixed-stage coordinator. No autonomous gameplay action/goal selection is added
(**D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.5.6**). Artifacts use
`temp/scene3d-navigation-agents/`. The existing finite acceptance and remaining
M2–M12 checklist are unchanged.


#### Explicit links: final aggregate collected

The post-repair frozen generation completed all required aggregate runs:
Lambda **6,321/6,321**; input **4,564/4,591** (27 failures); Radiant **8,236
pass / 429 partial / 21 fail / two skip** (8,688 total). The input failures
are the wiki formatter/modular cases, five PDF/render cases and twelve
AsciiDoc/man/Typst round-trip cases. The round-trip runner now uses its frozen
host, so its remaining failures show document differences instead of missing
process errors; mail/calendar/card routes run successfully. Radiant retains
the cascade-memory case and 20 writing-mode failures. No assertion or baseline
expectation was weakened. The navigation/JSON-focused lanes remain passing.

Evidence: `temp/scene3d-navigation-links/aggregate-json-run.json`,
`qualification-json-gates.json`, `*-json-results/test_summary.json` and
`final-json-goldens.json`. This closes the explicit-link delivery with those
aggregate qualification limits. Agent/controller work uses a later source
generation; these receipts are not evidence for its new code. The full goal
and remaining native gaming scopes remain active.


### Agent/controller foundations checkpoint

`lib/navigation_agent.cpp` now owns copied verified waypoint/action routes and
tracks progress only from achieved foot positions. Steering has speed/ramp
limits, explicit arrival/deviation thresholds, a per-update waypoint budget,
cumulative progress timeout and generation invalidation. Partial routes end
without claiming target arrival. Link actions stop and require a matching
path generation/ID plus an achieved arrival position before continuing; even
adjacent zero-length actions remain separate. Ten native follower cases and
all 71 provider cases pass, including the selective provider ASan/UBSan lane.

Pure script queries and the upcoming scene agent service now share LowerCore
query parsing and native mesh/bake/link dispatch. All 21 navigation golden
executions pass across interpreter/JIT/auto with forced GC. The shared capsule
profile reader uses the controller's existing source admission; it reports
achieved body/collider frames without consuming queued targets. The native
scene adapter reuses the promoted movement parser and ordinary target commit
without allocating script values in a tick (**D9.1.1–D9.1.3 / D9.3.4**).
All 117 physics controls and the new scene adapter case pass.

The coordinator now has a navigation phase before animation/physics. Its two
new ordering/fixed-step cases and three existing runtime controls pass. Two
further regressions exposed missing source admission: a direct fixed step
ignored changed authored velocity, and a bad collider edit still advanced the
clock/world. Both fail on the recorded predecessor. Main-owner source
preparation is being moved before tick sampling, with repairable rejection
and no callback into script (**S12.1.5v2 / D5.5.2 / D6.3.3**). This is a
prerequisite for stale-path safety, not a complete scene agent service.

Scene targets/fair query scheduling, controller-backed following, path events,
repath/lifecycle behavior and avoidance still need integration and qualification.
The `navigation_agents` capability is not advertised. The full goal remains
active; these focused foundations do not close M4.


### Agent foundations: verified source-admission checkpoint

The two failing fixed-tick regressions now pass. The scene entry binds a
main-owner admission callback, and both automatic advance and explicit step
prepare authored sources before sampling. Rejected edits leave the old
clock/world repairable. Scheduler changes during admission do not cancel the
callback's own driver. A coordinated physics batch also prevents admission
from deleting the owner whose public method is still active; a structural edit
can be admitted after that batch returns. This follows **S12.1.5v2 / D5.5.2 /
D6.3.3**, without revising a formal ruling.

Focused evidence: all **141** native Scene3D cases, **71** navigation provider
cases and **117** physics controls pass. Selective ASan/UBSan passes the 71
provider and 117 physics cases. The instrumented coordinator/scene/physics
owners, LowerCore queries, native kernels and harness pass **19** source,
controller, reentrant and ragdoll controls with forced GC. Other ordinary
runtime/rendering archive objects in that owner lane remain uninstrumented;
leak detection is disabled on this platform. The unique foundation host passes
**27** navigation/typed-fixture golden executions under interpreter/JIT/auto and
forced GC. Dimension lint, whitespace and the 284-symbol host export check pass.

Strict boundary images build; the checker still reports the same six standing
Class-F imports (140 versus baseline 165), with no exception changes. No new
Radiant header was introduced.

`temp/scene3d-navigation-agents/foundation-checkpoint.json` records source and
artifact hashes with a local source snapshot; logs referenced there contain the
receipts. This is an intermediate M4 dependency checkpoint. The preceding
link milestone's aggregate limits remain visible; the full agent acceptance
and its required aggregate gates have not been claimed complete.

Next implement scene-owned target/path state in the existing navigation owner,
using the new native follower and character adapter. Retain separate agent
command and asset/path generations, body node refs and a physics-world identity
across reset/replacement. The existing physics presentation generation changes
on every tick/command and cannot stand in for world identity. Derive the Y-up
foot anchor from the achieved capsule frame; clearance must cover collider
radius/height plus controller skin, slope and step ability. Constrain motion
to the navigable domain before issuing controller targets; preferred velocity
alone does not prove a step stays on a walkable surface. Add fair bounded path
work, link action state/events, lifecycle/repath behavior and then shared local
avoidance. Scene playback must respect authored paused physics and explicit
coordinator stepping. The gameplay policy/inspection scopes remain script KIV.


## M4 scene agents: surface motion and live targets — active

The previous goal turn was progress: native route following, capsule adapters
and pre-sampling source admission landed with focused evidence. This delivery
adds bounded connected-face motion before scene agents consume preferred
velocity. Reuse the surface view, graph admission and shared grounded waypoint
appender; walk ordinary polygon adjacency with a cached start face instead of
rebuilding an A* search every tick. Stop at disconnected/filtered boundaries,
report work exhaustion separately, preserve slope/floor-height changes, and
never turn an explicit link into an implicit body teleport. Vertex crossings
need a bounded face-fan search so an unlucky first neighbor cannot hide an
admitted continuation. Then integrate scene-owned targets, path versions,
controller feedback, events and fair query scheduling. Native ownership and
effect contracts remain **D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.3.4 /
D9.5.6**. The full native gaming scope and script KIV policy scopes remain
unchanged.


### Wrap-up checkpoint: bounded surface motion and world identity

The user requested wrapping up before complete scene-agent integration. Native
surface motion now follows connected convex faces using cached face hints,
shared graph admission and grounded waypoint assembly. It stops at holes,
disconnected/filtered boundaries and explicit work limits; it retains slope
and floor-height changes and never follows explicit links implicitly. The
vertex-fan traversal searches beyond an admitted dead end. All **79** provider
cases pass, including the instrumented ASan/UBSan lane and a seeded independent
rectangle-interval oracle.

Physics worlds now have document-owned monotonic identities independent of
presentation/tick generation. Ordinary ticks and controller targets retain
identity; discontinuous edits, reset/replacement and adopted ragdoll replay
change it. Rejected edits retain the working identity. Nine focused native
identity/coordinator/character controls pass. All **143** native Scene3D
cases pass; the final log is `motion-worlds-full-scene.log`. Whitespace
checks pass. The preceding milestone's aggregate and boundary limits remain
visible; these checks do not claim complete agent or full gaming qualification.

Current source/artifact hashes and receipts are recorded in
`temp/scene3d-navigation-agents/motion-world-identity-checkpoint.json`.
No scene-agent target service or avoidance capability is advertised yet.
Next resume scene-owned targets/path versions, body refs and world identities,
fair path scheduling, controller feedback and path/link events using these
verified native helpers. Retain the remaining M4 dirty-tile/authoring work,
wider M2/M3 profiles and M5–M12. The four gameplay-policy/inspection scopes
remain Lambda Script KIV. The full objective is unfinished. Work stops here
at the user's wrap-up request; the goal service reports no active goal for
this thread.

## M4 bounded baked-surface agents — implementation resumed

Deliver named, document-owned capsule agents through the existing navigation
command boundary, sharing the native follower, surface walker and character
controller. Preserve **S12.1.1v3 / S12.1.5v2 / D5.5.2 / D6.3.3 / D9.5.6**.
The admitted profile is a Y-up capsule on a clearance-baked 3D domain. Keep
script policy and explicit link execution outside the native solver.

Acceptance: explicit fixed ticks move a capsule toward a target and report
arrival from achieved positions; paused physics does not acquire an automatic
navigation clock; world/asset changes invalidate and repath safely; invalid
commands preserve the old target; duplicate body writers are rejected; path
work rotates fairly across agents; controller sliding/recovery cannot commit
outside the verified domain; links stop for a generation-checked arrival
acknowledgement. Release and document teardown retire all native ownership.

Bound the service to 32 agents, four searches per tick, per-query work ceilings
and copied route limits. Focused native bridge/lifecycle controls, neighboring
coordinator/physics tests, forced GC and selective owner sanitizers precede
the required aggregate and boundary gates. Store receipts under
`temp/scene3d-navigation-live-agents/`. Avoidance, dirty tiles, wider physics
profiles and M5–M12 remain subsequent milestones.


### Bounded planar agent profile: implementation and focused evidence

Named native agents now attach to copied capsule controller descriptions and
published clearance bakes through `lambda.navigation.scene`. Target, snapshot,
cancel, release and link-completion commands share the existing Radiant waist.
Commands, paths, assets and physics worlds have separate opaque identities.
The service retains native routes and body references, with no retained script
request values. One body admits one navigation writer. Queries rotate fairly
under the declared work/route quotas; incomplete searches remain distinguishable
from unreachable domains. The broad navigation capability is still incomplete.

Automatic movement respects playing physics. Explicit scene and physics batches
sample navigation before animation/physics. Actual completed foot positions
control progress, arrival and stall detection. Intended motion and computed
controller targets pass the shared surface walker before committing ordinary
kinematic targets. Links wait for script-owned traversal and matching path/action
acknowledgement at the achieved arrival endpoint; completing one selects its
retained arrival polygon. Events copy rooted details into the existing timing
queue, so handlers run after sampling and details survive agent release.

The delivered profile qualifies planar support floors and explicit links.
Automatic ramp/stair/down-step negotiation and wider terrain following remain
outstanding, along with local avoidance and dirty tiles.
M4 is partial; wider M2/M3 profiles and M5–M12 remain open. The four gameplay
policy/inspection scopes remain Lambda Script KIV.

Two new regressions identify shared prerequisites rather than fixture-specific
adjustments. A free controller move can end exactly on its cast skin without
reporting a cast hit; a following floor snap then began in unresolved overlap.
The controller now restores its existing recovery shell after that free move.
The independent repeated-diagonal native regression fails on the predecessor
and passes after the repair. Agent surface guards consume the controller's
reported length-scale precision, independently of caller skin, so an admitted
small skin does not reject the normal recovery separation.

A body-name reuse test verifies that agents cannot hijack a replacement body.
Explicit template reference reconciliation can transfer the attachment. That
case exposed a viewport-only rebuild notification: nested template replacements
were skipped. Retained viewports now notify their services for nested rebuilds;
physics walks the still-live detached old subtree to remap its native bindings.
Unrelated LOD references retain their identity. These changes preserve
**S12.1.5v2 / D5.5.2 / D6.3.3**, without revising a formal ruling.

Final focused checks pass: **156/156** native Scene3D cases, **118/118** physics
controls and **79/79** navigation provider cases. Selective ASan/UBSan passes
**17** scene agent/coordinator/owner controls with every-allocation GC and freed
memory poisoning; native physics ASan/UBSan passes all **118** cases. Other
ordinary runtime/render archive objects in the selective owner lane remain
uninstrumented; leak detection is disabled on this platform. The live agent
bridge passes AST/interpreter, MIR/JIT and AST/auto with forced GC. All **27**
existing navigation and typed-fixture golden executions pass on the final host
across interpreter/JIT/auto with forced GC. No existing golden was changed.

Artifacts are under `temp/scene3d-navigation-live-agents/`: `scene3d-final.log`,
`physics-precision.log`, `navigation-controls.log`,
`agents-final-sanitized-gc.log`, `physics-sanitized-final-tests.log`,
`bridge-final-matrix.json` and `navigation-final-goldens.json`.
The final aggregate qualification and its limits are recorded below.


### Final aggregate qualification and next delivery

The final frozen host/runners use the standard module profile. Input records
**4,567/4,594**, retaining 27 failures. The Lambda baseline selection records
**6,323/6,324**: the Word `proc__margins_export` fixture failed in the full run
and passed all three isolated reruns against the same host. The aggregate
failure remains recorded; those reruns do not make the complete gate green.

Radiant records **8,056 pass / 425 partial / 22 fail / 1 skip** (8,504 reported).
The failures comprise the standing cascade-memory gate and 20 writing-mode
cases, plus a render-runner timeout. Before that timeout, the visual renderer
printed **207 passed / 4 expected failures / 1 skipped** comparisons, then
produced no output for 180 seconds; process completion is unqualified. Native
Scene3D passes **156/156** inside this aggregate, and UI automation passes
**745/745**. No expected results, budgets or failure assertions were relaxed.

Strict module boundary images build. The checker still reports the same six
standing Class-F imports, **140 versus baseline 165**, with no exception
changes. The 284-symbol host export check across six modules, dimension lint
and whitespace checks pass. These results do not claim a green full aggregate
or completion of the gaming roadmap.

Earlier aggregate attempts exhausted disk space; their partial receipts are
not final qualification evidence. A copied test bundle also omitted the root
module profile, disabling Buffer; the final bundle includes it. Superseded
intermediate runner copies were pruned while retaining logs/manifests and the
latest link/agent qualification artifacts. Final metadata, implementation
hashes, copied source snapshots and receipt paths live in
`temp/scene3d-navigation-live-agents/final-checkpoint.json` and
`qualification-v2.json`. The qualified implementation sources remained
unchanged during the final run.

Next finish controller-backed terrain following for ramps and step-up/down,
then shared local avoidance. Preserve achieved physical vertical motion and
baked clearance/component identity rather than forcing a capsule onto a
conservative cell floor. Follow with dirty-tile work, wider M2/M3
profiles and M5–M12 native kernels. Finish/qualify the package-facing tick and
generation command/snapshot boundary before beginning M13's separate Lambda
package implementation. The native agent milestone is partial navigation
support; the complete outstanding gaming objective remains unfinished.

## M4 native terrain following — implemented; aggregate qualification limited

Separate achieved capsule foot positions from conservative baked navigation
heights. Reuse the controller for vertical motion and the surface walker for
bounded connected-domain motion. Bake support envelopes retain measured
per-cell raster spans and layer ceilings; do not use a caller skin or a
fixture-specific vertical tolerance to select a floor. Preserve **S12.1.5v2 /
D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**.

Acceptance: climb/descend an analytic ramp, cross an admitted step up/down,
retain stacked-floor identity/headroom, reject unsupported arrival and keep
existing wall/recovery, budget, link and lifecycle controls. Native support and
follower tests cover stored cell/polygon profiles and vertical seam steering.
Reproduce ramp/step failures against the predecessor, then focused native
controls, full Scene3D/navigation/physics controls, forced-GC bridge and required
aggregate gates once stable. Artifacts: `temp/scene3d-navigation-terrain/`.
This adds no M13 package policy; avoidance and the native roadmap remain open.

The predecessor fails both new ramp/step cases (`before-native.log`). The
implementation passes all 162 working-tree Scene3D cases, 81 native navigation
cases and 118 physics controls. Selective ASan/UBSan passes 19 agent/bridge
cases with every-allocation GC and freed-memory poisoning. Instrumented units
include navigation kernels, conversion, scene owners, physics and the harness;
other linked runtime/render objects remain ordinary builds, and leak detection
is disabled. These focused receipts do not claim a green aggregate.

Actual feet remain separate from copied `navigation_position`. Native ground
steering skips vertical raster seams, while explicit link completion verifies
the projected endpoint and grounded arrival layer. Ground checks precede
progress/arrival; controller settling commits a verified target first. Support
spans survive version-1 cell export/import as an optional field; missing spans
mean exact-floor support, and invalid spans reject. The default agent projection
budget accounts for support selection plus both endpoint passes under the same
4,096-test cap. Authored snap distance is preserved. This is static baked-domain
Y-up capsule terrain following, not arbitrary moving-domain/agent support.

Final review also updates `navigation_position` immediately after an accepted
link handoff. The refreshed executable passes all 162 Scene3D cases, the final
selective sanitizer/forced-GC lane passes all 19 cases, and the live bridge
passes interpreter/JIT/auto. The seven navigation goldens pass across all three
tiers with forced/poisoned GC (21 executions). These receipts are
`scene3d-link.log`, `agents-link-sanitized-gc.log`, `bridge-final-matrix.json`
and `navigation-matrix.json`.

The frozen aggregate checkpoint precedes that localized snapshot refresh.
Library passes **1,917/1,917**. Input records **4,567/4,594**, with the same 27
failure identities as the preceding checkpoint (`input-failure-comparison.json`).
Lambda records **6,293/6,326**: 32 failures share one killed MIR reference batch,
and one HTTP case also exits 137. The unmodified MIR stress suite passes all
350 cases when run alone; the HTTP case passes three isolated reruns against
the same frozen host. The termination cause remains unattributed and the
original aggregate remains failed. Radiant records **8,270 passed / 429 partial /
21 failed / 2 skipped**: the cascade-memory gate and 20 writing-mode cases fail.
Its Scene3D cases and UI automation pass (162 and 746 respectively), and the
render runner completes on this checkpoint. Full aggregates were not repeated
for the final link-position assignment; the affected full native suite, bridge
tiers and sanitizer lane were refreshed instead.

Strict boundary DSOs build; the checker still reports the same six standing
Class-F imports, 140 total versus baseline 165. No boundary exception was
changed. The 284-symbol/six-module host export check, dimension lint and
whitespace checks pass. Aggregate artifacts and the final source/binary
checkpoint are under `temp/scene3d-navigation-terrain/`. No performance claim is
made from these debug correctness runs.

Next native milestone: bounded neighbor lookup/local avoidance integrated with
the existing surface/controller checks. Follow with dirty-tile updates and the
remaining native M2–M12 profiles. Repath/yield policy, graph decisions and other
high-level packages remain deferred to M13; editor interfaces remain excluded.

## Live async sanitizer follow-up — 2026-10-29

The earlier convex/mesh receipts above retain their original failures.
**LR12-43 is now fixed** under **D6.1.1 / D6.3.3 / D6.3.6**: reused
stacks retained poison from a retired lifetime and activation switches lacked
ASan fiber bookkeeping. The original runtime and mesh event files now pass
**22/22** and **17/17** assertions with forced/poisoned GC and
`detect_stack_use_after_return=1`. A native cold-stack control retains genuine
use-after-scope detection.

See [implementation and qualification](<Lambda_Impl_Ledger_Error_Activation_Followup (done).md>)
and [LR12-43](<../Lambda_Issue_Ledger (fixed).md#lr12-43>). This closes that
specific live sanitizer blocker; the standing layout, boundary and header
qualification limits recorded above remain. No Radiant source changes.

## M4 native local avoidance — implemented with qualification limits (2026-10-30)

Deliver shared bounded neighbor lookup and reciprocal horizontal velocity
constraints for the existing 32-capsule scene profile. Compute all preferred
plans from one completed-physics snapshot, then check surface/controller results
before publishing targets. Preserve **S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 /
D9.5.6**. Explicit priority/stop inputs remain application decisions; no M13
retry/yield policy or editor UI is introduced.

Acceptance: analytic two-agent separation and explicit responsibility weights,
head-on/crossing arrival, stopped-agent avoidance, stacked-floor independence,
input-order invariance, invalid-data preservation and exhausted work budgets.
The shared solver has fixed participant/neighbor/constraint limits and reports
infeasible plans; controller/route clamps remain authoritative. Validate actual
simultaneous target sweeps so sampled controllers cannot independently publish
crossing targets. Dirty tiles and wider native profiles remain later work.

Verification budget: focused native kernel and agent controls in the edit loop;
then the complete navigation/Scene3D suites, forced-GC live bridge tiers,
selective sanitizer controls as ownership warrants, library and Radiant baseline
gates, and boundary/export/document checks for changed surfaces. Preserve
aggregate failures as qualification limits. Artifacts:
`temp/scene3d-navigation-avoidance/`.

Initial checkpoint: the native kernel has six passing controls for analytic reciprocal
constraints, crossing/head-on paths, stacked layers, deterministic ordering,
infeasible plans, swept verification and bounded work. The frozen predecessor
fails both new live head-on/crossing cases as expected. Scene/navigation native
test targets compile with the integrated source after a fixed vector-length
type error. Live avoidance, bridge and aggregate qualification had not yet run;
that checkpoint remained active and unqualified.

### Completed integration and qualification

Normal steering now advances through controller computation independently of
settling targets. The original integration incorrectly gated movement on an
already-computed target, so ordinary movers never advanced. Idle attachments
prescribe zero future velocity; completed physical velocity feeds only the next
follower plan. Each agent receives one bounded avoidance solve per tick. Failed
candidates stop, and the simultaneous-sweep guard checks the resulting stopped
or clamped motions before one atomic physics target batch. Native work does not
restart failed routes or implement M13 retry/yield policy.

Live controls cover head-on/crossing arrival, full movement-chord separation,
idle neighbors, explicit responsibility weights, one publication per batch,
invalid configuration preservation and explicit recovery from budget failure.
Priority weights govern the avoidance solver; collision-safe physical sliding
can still change achieved motion. `navigation_avoidance_baked` advertises this
bounded component; the broad `navigation` capability remains false.

Completed-velocity feedback exposed a shared controller defect at short steps
off a stair: the first downward cast met a steep rounded lip and missed a
reachable lower floor. Box and mesh regressions fail on the predecessor.
Floor snapping now reuses bounded contact-plane sliding, keeps the original
vertical drop limit and commits only on walkable physical support. Insufficient
snap distance retains the original requested movement. This preserves
**S12.1.5v2 / D5.5.3** and the existing geometry/slide quotas.

Native navigation passes **87/87**, and native physics passes **119/119**.
The live agent bridge passes all six JS AST/MIR × Lambda interpreter/JIT/auto
combinations with every-allocation GC and freed-memory poisoning. The library
runner reports **1,932 passing cases**, and the input baseline passes
**2,112/2,112**.

The Lambda baseline records **6,367/6,368**; its complete script/integration
runner passes **1,960/1,960**. The failure is
`PdfFileOutput.LambdaPdfOffsetsAndImageStreamsAreValidInBothTiers`: the phase-6
PDF image placement has width 91 versus golden width 90. It repeats in both
tiers in all three isolated controls against the same host. No PDF expectation
was changed; this remains a qualification limit.

The first Radiant native selection records **166/167** because the new
capability check used an authored-map reader on a runtime VMap. The test now
uses the rooted generic property accessor, preserving its true/false assertions.
The complete corrected native suite passes **167/167**, and all **23/23**
capsule-agent cases pass with every-allocation GC and freed-memory poisoning.
The corrected suite also passes **167/167** through the shared runner's isolated
case mode. The initial complete Radiant aggregate retains its receipt:
**8,462 pass / 317 partial / 6 fail / 2 skip** (8,787 reported). Its failures
are the corrected capability test plus one lists and four writing-mode layout
cases. UI automation passes **746/746**, View passes **255 with one skip**, and
the visual renderer reports **207 pass / 4 expected failures / 1 skip**. The
focused corrected run does not turn that earlier aggregate into a green gate.

Dimension lint and diff whitespace checks pass. These receipts qualify bounded
numeric/live behavior; frame-rate and peak-memory qualification remain pending.
No public native ABI or module boundary was added. Dirty-tile rebakes and wider
agent profiles are the remaining M4 mechanisms; M1 extensions, wider M2/M3
coupling, M5–M12 and the later M13 packages remain open.

Artifacts: `scene-complete.log`, `agents-complete-forced-gc.log`,
`native-corrected-results/test_summary.json`, `native-navigation-all.log`,
`physics-complete.log`, `bridge-*.log`, the library/core/Radiant result directories,
`pdf-isolated-controls.log`, `dimension-lint.log` and `source-receipt.json` under
`temp/scene3d-navigation-avoidance/`. No golden, tolerance, quota or failure
assertion was relaxed.


## M4 bounded dirty-tile rebakes — 2026-10-30

**Outcome:** reduce raster/whole-cell coverage work for local static-geometry
changes. Native `navigation_bake_update` diffs owned canonical source multisets,
marks full-height tiles for additions/removals/attribute changes, rerasterizes
only those tiles and reuses untouched pre-erosion clearance cells. Global
radius erosion and deterministic cell/region graph assembly retain `max_work`
and make tile-seam clearance independent of a truncated halo. No partial result
is queryable. This is a bounded incremental raster profile, not fully local
partition/graph rebuilding or a frame-time performance claim.

**Contracts:** preserve **S12.1.1v3 / S12.1.5v2 / D10.1.7 / D5.5.2 /
D6.3.3 / D9.1.1–D9.1.3 / D9.5.6**. Workers retain immutable native bases
without DOM or script borrows. The existing main-owner publication rechecks
root, source identities/fingerprints, settings, target generation and latest
job. Releasing the explicit published base token after start cannot free a
worker's retained snapshot. Stored-cell imports lack raw source data and are
not update bases. No language ruling changes.

**Scope:** extend the existing native start operation with `mode:"dirty"`,
`base`, `tile_size` and `max_dirty_tiles` through the existing thin Lambda
wrapper. Keep default full bakes. Invalid bases/options reject; exhausted tile
or work budgets report failure without a fallback full bake. Expose copied
raster/reuse/tile counters and `navigation_dirty_tiles`. Count retained raw
cells/source triangles independently of published cells so erosion/region
compression cannot bypass scene storage quotas. Automatic scheduling/retry,
new package algorithms and editor interfaces remain outside this milestone.

**Acceptance:** added/removed obstacles, cross-tile clearance, stacked layers,
attribute edits, duplicate/reordered sources, boundary walls, clipped tiles,
empty transitions and seeded edits agree with full bakes. Invalid settings,
imports, work/tile exhaustion and cancellation preserve earlier owners. Live
controls cover released-base lifetime, stale publication and empty-graph raw
storage admission. Existing bakes/agents/bridge behavior must retain its controls.

**Verification budget:** focused native and forced-GC live cases, complete
navigation/Scene3D suites, JS AST/MIR × Lambda interpreter/JIT/auto dirty-job
controls; required library and Radiant baseline gates, native API/module and
dimension checks. Run the Lambda baseline for the changed package wrapper.
Artifacts: `temp/scene3d-dirty-tiles/`. Qualification is recorded below.


### Dirty-tile qualification

Native navigation passes **95/95**, including eight dirty-tile controls.
The complete native navigation provider and native test sources also pass
**95/95** with AddressSanitizer and `detect_stack_use_after_return=1`.
That focused build links the existing uninstrumented utility archive; it is
not a live Radiant sanitizer qualification. Apple ASan rejects leak detection
on this platform, so the successful run uses `detect_leaks=0`.

All four live dirty-job cases pass with every-allocation GC and freed-memory
poisoning in all six JS AST/MIR × Lambda interpreter/JIT/auto combinations.
The library baseline passes **1,940/1,940**, including physics **119/119**;
the input baseline passes **2,112/2,112**. The changed C ABI parses as C11.
Dimension lint, local documentation links and diff whitespace checks pass.

The five module-boundary DSOs build. The boundary check retains the same six
standing deferred Class-F imports recorded at earlier milestones (**140 total
versus 165 baseline**); no exception or import baseline was changed. This
remains a failed required gate, independently of the passing native controls.
The complete Scene3D native selection passes **171/171** through the shared
runner's isolated case mode. The Lambda baseline records **6,367/6,368**,
including a passing **1,960/1,960** script/integration selection. Its one failure
is the same `PdfFileOutput.LambdaPdfOffsetsAndImageStreamsAreValidInBothTiers`
control recorded in the preceding checkpoint: phase-6 image placement width
91 versus golden width 90, in both tiers. No golden was changed. The complete
Radiant aggregate records **8,260 pass / 313 partial / 6 fail / 1 skip**
(**8,580** reported). Five failures are the same layout controls recorded in
the preceding checkpoint: one CSS lists and four writing-mode cases. The sixth
is a render-wrapper idle timeout after the log already printed all 212 visual
results and its successful baseline verdict. The normal registered render gate
passes on one isolated repeat: **207 pass / 4 expected failures / 1 skip**.
Its timeout cause remains unconfirmed; the repeat does not turn the original
aggregate into a green gate. No timeout setting or runner code was changed.

The complete UI automation selection passes **746/746**, page-load controls
**111/111**, page snapshots **51/51**, and View **255 with one skip**.
These receipts qualify the bounded kernel and live profile, with the aggregate
limits above. No golden, tolerance, quota or failure assertion was relaxed.
Frame-rate/peak-memory qualification, wider agent profiles, M1 batch extensions,
remaining M2/M3 coupling, M5–M12 and deferred M13 remain outstanding.

Receipts: `navigation-final.log`, `navigation-asan.log`, `bridge-*.log`,
`gate-status.json`, the library/core/Radiant result directories,
`render-isolated-results/test_summary.json`, `module-boundary.log`, `c-api.log`,
`dimension-lint.log`, `document-links.json` and `source-receipt.json` under
`temp/scene3d-dirty-tiles/`.


## M5 bounded masked/reference-pose layers — 2026-10-30

**Outcome:** extend the existing native mixer so an explicitly weighted clip can
mask individual target properties and add a pose relative to an authored
reference. This unlocks upper-body overlays without implementing M13 blend-tree,
state-machine or blend-space policy in C++.

**Contracts:** **S12.1.1v3 / S12.1.5v2 / D5.5.2 / D6.3.3 /
D9.1.1–D9.1.3 / D9.5.6** remain unchanged. Existing action weights, fades,
playheads, controllers and imported tracks retain their default behavior.
Native action admission copies bounded masks/reference values; no script
callback or borrowed GC value enters sampling.

**Acceptance:** fractional/zero masks combine with action weights; masked
normal layers retain base-pose contribution; additive numeric/vector/color
values subtract their reference and rotations use inverse-reference local
quaternion deltas. Copied inputs survive caller edits. Invalid/oversized
updates preserve prior settings/playback. Native Scene3D descriptions reach
rendered pixels, and source changes invalidate the decoded configuration.

**Scope:** per-track `weight` and optional numeric `reference` on existing
`keyframe-track` descriptions, plus an atomic native per-action configuration
operation. Existing default additive tracks remain precomputed deltas. General
plan reconciliation, root motion, marker provenance and copied playback
snapshots remain later M5 components. Declaration edits currently follow the
existing clip-rebuild semantics. No new package policy or editor interfaces.

**Verification budget:** focused numeric and live controls, complete Scene3D
native suite, existing interpolation/mixer oracles, forced-GC live controls,
required Radiant baseline, dimension lint and diff checks. Artifacts:
`temp/scene3d-animation-layers/`.

### Layer qualification

The complete Scene3D native suite passes **178/178** through the shared runner.
Focused numeric/render/capability and existing animation lifetime controls pass
**13/13** with every-allocation GC and freed-memory poisoning. The focused
standalone mixer/value build passes **8/8** with AddressSanitizer and
`detect_stack_use_after_return=1`; utility/GTest archives remain uninstrumented,
and Apple ASan leak detection is disabled because this platform does not
support it. This is native kernel coverage, not a live Radiant sanitizer run.
Dimension lint, local documentation links and diff whitespace checks pass.
The required Radiant aggregate records **8,474 pass / 317 partial / 5 fail /
2 skip** (**8,798** reported). Its five failures match the prior checkpoint:
one CSS lists and four writing-mode layout cases. UI automation passes
**746/746**, page-load controls **111/111**, page snapshots **51/51**, and View
**255 with one skip**. The visual renderer records **207 pass / 4 expected
failures / 1 skip**, with no wrapper timeout in this run. Existing animation
scheduler and CSS-animation suites pass **33/33** and **154/154**.

All five module-boundary DSOs build. The boundary check retains the same six
standing deferred Class-F imports (**140 total versus 165 baseline**) recorded
in the preceding M4 checkpoints. No exception, import baseline, golden,
tolerance or timeout was changed. These remain failed aggregate/boundary gates;
the focused and native controls do not turn them green.

This completes the bounded mask/reference-pose component. General plan
reconciliation, root motion, timestamped marker provenance, copied timing
snapshots and wider M5 integration remain outstanding. Frame-rate/peak-memory
qualification, earlier M1–M4 extensions, M6–M12 and deferred M13 remain open.
No performance claim or full-M5 completion is made.

Receipts: `focused-forced-gc.log`, `asan.log`, `radiant-results/test_summary.json`,
`radiant-gate.log`, `module-boundary.log`, `dimension-lint.log`,
`document-links.json` and `source-receipt.json` under
`temp/scene3d-animation-layers/`.


## M5 transactional declaration reconciliation and timing snapshots — 2026-10-30

**Outcome:** validate edited animation descriptions before replacing native
playback, retain compatible clip timing/fades and expose copied timing data
through the existing scene command boundary. The former owner destroyed its
mixer before validating an edit, resetting compatible playheads and discarding
working state on invalid input.

**Contracts:** **S12.1.1v3 / S12.1.5v2 / D5.5.2 / D5.5.3 / D6.3.3 / D10.1.7 /
D9.5.6**. Stage a quiet native candidate, preserve the scene/runtime owner,
and publish only after admission and a zero-time pose sample succeed. No
logical graph or state-selection policy is added; existing controllers retain
their requested-state precedence.

**Acceptance:** key/mask/reference edits with stable clip identities, duration,
targets and controller contracts retain playheads, action order, schedules,
fades/warps and pause/automatic modes. Changed authored masks override their
runtime settings; untouched masks retain native overrides. New or incompatible
clips start independently without restarting compatible peers. Invalid source
or pose sampling retains prior state and tick; repair resumes it. Controller
requests still win, automatic drivers resume after repair, and copied timing
snapshots survive GC without advancing.

**Scope:** bounded existing clip/controller profiles, transactional native
candidate lifetime, playback transfer and `animation_read`. Full root motion,
marker provenance, graph policy, arbitrary skeleton remapping, track-order
remapping and performance qualification remain outstanding.

**Verification budget:** focused failing-before controls, complete Scene3D and
existing mixer oracles, forced-GC timing/owner tests, required Radiant and
Lambda baselines, the six JS AST/MIR × Lambda
interpreter/JIT/auto timing-bridge controls, module-boundary and
dimension/diff/document checks. The existing runtime package adds only the
thin `animation_snapshot` binding; no new package algorithm.
Artifacts: `temp/scene3d-animation-reconcile/`.

### Reconciliation qualification

The original regression fails on the preceding implementation: editing a
compatible clip resets its playhead/fade and loses its active binding. The
final focused numerical, live, ownership and automatic-driver repair controls
pass **20/20** with every-allocation GC and freed-memory poisoning. The timing
bridge passes all six JS AST/MIR × Lambda interpreter/JIT/auto combinations
under the same GC controls. The complete Scene3D native suite passes **187/187**
through the shared runner.

The standalone mixer/value sources and nine extracted native controls pass
**9/9** with AddressSanitizer and `detect_stack_use_after_return=1`. Utility and
GTest archives remain uninstrumented; unsupported Apple leak detection is
disabled. This is focused native coverage, not a live Radiant sanitizer gate.
Dimension lint, local documentation links and diff whitespace checks pass.

The final Lambda baseline records **6,367/6,368**, including **1,960/1,960**
script/integration controls. Its sole failure is the same
`PdfFileOutput.LambdaPdfOffsetsAndImageStreamsAreValidInBothTiers` control as
earlier checkpoints. The input baseline passes **2,112/2,112**. A preceding
Lambda run before the final driver-resumption fix retains its separate raw
receipt; the totals above come from the completed final run. The PDF mismatch
is the existing phase-6 image width **91 versus 90**, in both interpreter and
JIT output; no golden was changed.

The final Radiant aggregate records **8,483 pass / 317 partial / 5 fail /
2 skip** (**8,807** reported). Its five failures match the preceding checkpoint:
one CSS lists and four writing-mode layout cases. UI automation passes
**746/746**, page-load controls **111/111**, page snapshots **51/51**, and View
**255 with one skip**. The visual renderer records **207 pass / 4 expected
failures / 1 skip**.

All five module-boundary DSOs build. The boundary check retains the same six
standing deferred Class-F imports (**140 total versus 165 baseline**). No
exception, import baseline, golden, tolerance or timeout was changed. The
aggregate and boundary gates remain failed; focused successes do not turn
those receipts green. The final timing-bridge matrix was rerun after the
scheduler repair and passes all six configurations.

This delivers bounded declaration reconciliation and copied timing data.
Snapshots are observational and scoped to the native animation owner;
explicit replay/reset can reconstruct that owner. Reconciliation temporarily
owns both descriptions and decodes edited controller requests; frame-rate and
peak-memory qualification remain outstanding. Root motion, marker/completion
provenance, wider native plans, earlier M1–M4 extensions, M6–M12 and deferred
M13 remain open.


Reconciliation receipts: `predecessor.log`, `final-focused-forced-gc.log`,
`final-bridge-status.json`, `asan.log`, `core-results/test_summary.json`,
`radiant-results/test_summary.json`, `module-boundary.log`, `gate-status.json`,
`dimension-lint.log`, `document-links.json` and `source-receipt.json` under
`temp/scene3d-animation-reconcile/`.

## M5 bounded animation markers and event provenance — 2026-10-30

**Outcome:** admit named clip markers, publish copied crossing/completion data
through the existing host event queue, and keep pose seeks silent. The former
mixer reports aggregate loop/finish callbacks without crossing provenance and
silently drops callbacks after its fixed queue fills.

**Contracts:** **S12.1.5v2 / D5.5.2 / D6.3.3 / D9.5.6**. Native sampling owns
playheads and event crossings; the host queues copied data after sampling.
Logical event selection and graph policy remain in deferred M13.

**Acceptance:** forward/reverse, repeat/ping-pong and multi-loop crossings use
half-open intervals, retain crossing time/direction/iteration, and do not repeat
on zero-time samples. Blended cues use an explicit contribution threshold.
Marker edits validate transactionally and retain compatible playback. Paused,
scheduled and seek paths preserve their contracts. Queue/work-budget rejection
occurs before advancing native clocks; callbacks may release their action or
mixer without borrowing marker storage. Live JS events survive forced GC.

**Scope:** bounded markers on existing typed clips and copied loop/completion
provenance; root motion, explicit event replay, arbitrary skeleton remapping,
logical graphs and performance qualification remain later work.

**Verification budget:** failing-before declaration admission; native numerical,
boundary, blending, queue and reentrant lifetime controls; focused live host
controls with forced GC, JS AST/MIR checks; complete Scene3D and required Radiant
baseline; module-boundary, dimension/diff/document checks. No package algorithm
or runtime-language change is planned. Artifacts:
`temp/scene3d-animation-events/`.

### Marker implementation and focused qualification

The declaration control fails on the preceding implementation because a marker
is treated as an invalid keyframe track. The new adapter separates tracks from
markers and hashes marker names, times and thresholds for staged source
admission. Compatible marker edits retain playback and event sequence.

The mixer stages action timing and bounded event traversal before committing
clocks or sampling bindings. Marker text is copied at admission and again into
each pending record. Records are ordered by crossing progress, with opaque
owner-scoped sequences and the adapter's plan revision. Host payload construction
roots the event and each allocated value; delivery uses the existing traced
queue. Legacy loop/finish callbacks retain their action-order controller role.
A silent seek still evaluates those internal transitions, while suppressing
host timing/state cues. Event-rate warps retain the existing endpoint-sampled
rate behavior.

Thresholds use normalized masked action contribution at each crossing,
including the fade at that time. Large and partitioned crossfade updates match
independent cue/weight oracles. Timestamp arithmetic adds elapsed motion to the
retained origin; subtracting from a rounded frame end lost exact boundary
precision in the live loop control. No epsilon or golden was introduced.

The final focused controls pass **23/23** with every-allocation GC and freed
memory poisoning. Live marker/completion delivery passes all six JS AST/MIR ×
Lambda interpreter/JIT/auto combinations under the same controls. The complete
Scene3D native selection passes **200/200** through the shared runner on the
repaired adapter.

The standalone mixer/value sources pass **18/18** extracted native controls
under AddressSanitizer with `detect_stack_use_after_return=1`, including action
release and deferred mixer destruction from callbacks. Utility/GTest archives
are uninstrumented, and unsupported Apple leak detection is disabled; this is
focused coverage, not a live Radiant sanitizer gate. Dimension lint, diff
whitespace and all **197** local document targets pass. No runtime-language,
package algorithm, formal ruling, golden, tolerance or timeout was changed.

Final review found that quiet runtime reconstruction still generated native
marker batches before discarding their host callbacks. A dense first replay
tick could therefore exhaust the cue queue and fault an otherwise valid seek.
The 320-marker regression fails before the repair; the adapter now suppresses
timeline generation during quiet coordinator ticks while retaining internal
controller completions. The final 23-control forced-GC selection includes this
case. The first aggregate run, before that repair, remains separately recorded
as `radiant-before-quiet-repair.log` and `radiant-before-quiet-repair-results/`:
**8,495 pass / 317 partial / 5 fail / 2 skip**, with the same five standing
layout failures. A fresh aggregate on the repaired adapter supplies the final
qualification below.

### Final marker aggregate

The final Radiant aggregate on the quiet-replay repair records **8,496 pass /
317 partial / 5 fail / 2 skip** (**8,820** reported), in **449.154 seconds**.
Scene3D native controls pass **200/200**, UI automation **746/746**, page loads
**111/111** and page snapshots **51/51**. Text queries, DOM UI and input-event
controls also pass. The five layout failures match the preceding checkpoint's
one CSS lists and four writing-mode failures. The required aggregate remains
failed; focused successes do not turn that receipt green.

This delivers bounded native marker admission, crossing/completion provenance
and silent replay. Root motion, explicit cue replay, wider native plan/target
profiles and performance/peak-memory qualification remain open within M5.
Earlier M1–M4 extensions, M6–M12 and deferred M13 retain their scope; gameplay
AI and its inspection algorithms remain KIV, and no editor UI is added.

View records **255 pass / 1 skip**; the visual-render aggregate records
**207 pass / 4 partial / 1 skip**. All five boundary-validation DSOs build, but
`make check-module-boundary` retains the same six standing deferred Class-F
imports (**140 total versus 165 baseline**): `view_get_client_matrix`,
`doc_state_request_repaint`, `view_geometry_block_viewport_origin`,
`editing_geometry_text_control_for_each_selection_rect`,
`dom_boundary_from_source_pos` and `radiant_dom_m4b_src_get`. No boundary
exception or import ratchet was changed. The boundary gate remains failed.

Receipts: `predecessor.log`, `quiet-predecessor.log`,
`final-focused-forced-gc.log`, `bridge-status.json`, `asan.log`,
`radiant-results/test_summary.json`, `module-boundary.log`, `gate-status.json`,
`final-dimension-lint.log`, `document-links.json` and `source-receipt.json` under
`temp/scene3d-animation-events/`. Native sanitizer coverage applies to the
unchanged mixer/value sources; the final replay repair is qualified by the
forced-GC control and fresh Radiant aggregate. The final backend matrix ran
on the rebuilt host after the repair. Changes remain uncommitted.

## Active goal: remaining Scene3D delivery — 2026-10-30

The user explicitly requested the remaining proposal as a goal. M0–M12 native
mechanisms precede deferred M13 packages. Editor UI stays excluded and gameplay
AI remains KIV. Preserve the uncommitted M5 marker work and its receipts.
Complete and qualify finite components in order; an implemented component does
not complete this goal or the broader phase.

### M5 root-translation extraction

**Outcome:** separate root locomotion from the in-place visual pose and expose
copied native translation deltas/totals for the subsequent character/kinematic
integration. The mixer currently applies every vector track directly as pose;
it has no root channel role or loop-aware displacement result. Establish this
shared kernel before wiring movement and replay against physical obstacles.

**Contracts:** **S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**. Root data
is native presentation state; snapshots copy it through the existing procedural
host boundary. No logical graph, stride policy or script callback enters pose
sampling.

**Acceptance:** explicit root position tracks leave their authored pose in
place. Native deltas include repeat wraps, reverse motion, ping-pong turns,
scheduling, pause and finite completion. Masks and normalized layer weights
apply to displacement. Pose seek emits zero displacement and changes the
root epoch; reads do not consume it. Compatible declarations preserve totals;
invalid roles/plans or work overflow reject without changing native clocks.
Copied snapshots retain numeric data under forced GC and queued JS access.

**Scope:** one nonadditive vector3 root-translation track per clip, bounded
existing interpolation and traversal profiles, and copied source-local deltas/
totals. Weights/rates retain the mixer's endpoint-sampled profile. Rotation
extraction, physical consumption/achieved-motion feedback, complete root-motion
replay, wider blend plans and performance qualification follow this component.

**Verification budget:** failing-before in-place pose control; native numerical
loop/weight/ownership oracles; focused live root declaration/snapshot controls
with forced GC and JS AST/MIR × Lambda interpreter/JIT/auto; complete Scene3D
and required Radiant aggregate, focused native ASan where applicable, boundary,
dimension/diff/document checks. Reuse existing interpolation, traversal and
rooted-value helpers. Artifacts: `temp/scene3d-root-motion/`.

Root-role admission also reaches the existing physics ownership check. That
check previously rejected an extracted body-position track as a direct pose
write. The added body-source control fails before the repair. Extracted
position tracks are read-only locomotion inputs; ordinary body position,
rotation and quaternion tracks retain their tick-sampling rejection. This
repair belongs to root admission and does not add physical consumption.

### Root-translation focused qualification

The original pose control fails before implementation: its root position moves
with the sampled keys. Native root channels now keep the authored base pose
and accumulate source-local displacement across the same interval walker used
by markers. Shared typed interpolation and numeric blend helpers supply the
samples and weighted arithmetic. Admission permits one nonadditive vector3 root
per clip and rejects mixed root/pose roles on a shared binding.

Native snapshots copy last delta, retained total, epoch and sample sequence.
Compatible root mappings preserve totals, including when another root source
changes the layout epoch. Pose seek resets totals and suppresses extraction
during controller-chain reconstruction. Quiet world replay retains the native
sampling path for subsequent physical integration. Invalid traversal or
arithmetic rejects before clock/binding changes. The additional physics guard
control confirms that a body-position track can be extracted without claiming
the solver-owned pose.

The focused controls pass **32/32** with every-allocation GC and freed-memory
poisoning. The real root snapshot bridge passes all six JS AST/MIR × Lambda
interpreter/JIT/auto combinations under those controls. Standalone mixer/value
sources pass **27/27** extracted native controls with AddressSanitizer and
`detect_stack_use_after_return=1`. Utility/GTest archives remain uninstrumented;
unsupported Apple leak detection is disabled. This is shared-kernel sanitizer
coverage, not a live Radiant sanitizer gate. Dimension lint, diff whitespace and
all **199** local document targets pass.

### Next goal component: physical root consumption

After extraction qualification, wire admitted source totals to the existing
character query/target boundary before physics. Acceptance includes a capsule
stopping/sliding at obstacles while clip time continues, one commit per fixed
tick, copied requested/achieved motion, retained compatible source changes,
paused/manual behavior, and quiet staged world replay. Convert source-local
motion using existing shared transform helpers; do not copy pose/math logic.
Keep ordinary physics pose authority and reject conflicting controller owners.
World/epoch changes must rebase the consumer instead of replaying stale totals;
blocked displacement must not accumulate as a later catch-up jump. Translation
extraction alone does not satisfy these physical-consumption cases or complete
M5. This follows **S12.1.5v2 / D10.1.7 / D5.5.2 / D9.5.6** and the proposal's
animation-before-physics phase order. Root rotation, wider plan profiles,
explicit cue replay and performance qualification remain later work.

The complete Scene3D native selection passes **213/213** through the shared
runner on the extraction and physics-admission repair. This delivers the
bounded extraction component; physical consumption and achieved-motion
feedback remain the next active-goal component, and M5 remains partial.

### Root-translation aggregate and goal checkpoint

The required Radiant aggregate records **8,509 pass / 317 partial / 5 fail /
2 skip** (**8,833** reported), in **438.931 seconds**. Scene3D passes
**213/213**, UI automation **746/746**, page loads **111/111** and page snapshots
**51/51**. View records **255 pass / 1 skip**; visual rendering records
**207 pass / 4 partial / 1 skip**. The five failures remain one CSS lists and
four writing-mode layout cases, matching the prior marker checkpoint.

All five boundary-validation DSOs build. Validation retains the same six
standing deferred Class-F imports (**140 total versus 165 baseline**):
`view_get_client_matrix`, `doc_state_request_repaint`,
`view_geometry_block_viewport_origin`,
`editing_geometry_text_control_for_each_selection_rect`,
`dom_boundary_from_source_pos` and `radiant_dom_m4b_src_get`. The aggregate and
boundary gates remain failed. No golden, tolerance, timeout, boundary exception
or import ratchet was changed.

This component is implemented with the qualification limits above. The full
remaining-scope goal stays active: continue with native physical root
consumption/feedback, then the outstanding core profiles before M13. No editor
or gameplay-AI KIV scope is added. All changes, including the prior marker
component, remain uncommitted.

Receipts under `temp/scene3d-root-motion/`: `starting-state.json`,
`predecessor.log`, `body-predecessor.log`, `final-focused-forced-gc.log`,
`bridge-status.json`, `asan.log`, `radiant-results/test_summary.json`,
`module-boundary.log`, `dimension-lint.log`, `document-links.json`,
`gate-status.json`, `qualified-code-hashes.json` and `source-receipt.json`.

## M5 physical root translation and achieved-motion feedback — 2026-10-30

**Outcome:** an admitted kinematic capsule consumes extracted root translation
through character queries and one target batch before physics. A blocked move
retains animation time, publishes achieved motion and discards blocked intent
instead of accumulating a later jump. This advances the active full-scope goal;
M5 rotation/wider profiles and subsequent phases retain their scope.

**Contracts:** **S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 /
D9.5.6**. Native controls own movement execution and feedback; package graph,
stride and navigation decisions remain deferred. Reuse shared transforms,
character parameter admission, geometry queries and target publication.

**Acceptance:** free travel, blocking/sliding and root loops match movement/
timing oracles. Root sources transform from their parent frame into world
motion. Each fixed tick publishes one target batch and copied completed-tick
feedback. Compatible edits retain playback and consumption; world/epoch/source
changes rebase. Paused/manual execution and animation/physics batch entry points
share the coordinator. Seek reconstructs a separate world/mixer quietly and
publishes only a successful replay. Invalid sources/profiles/parameters and
competing native writers reject before replacing working controller state.

**Scope:** bounded native controllers on admitted joint-free position-kinematic
capsules, existing sampled-world character profiles, source-local translation
and shared fixed ticks. Root rotation and future-motion/pushing extensions
remain later core work. No logical graph policy or editor UI is introduced.

**Verification budget:** failing-before wall/clock case, focused movement,
admission/retention/replay and precise-root feedback controls, JS AST/MIR ×
Lambda interpreter/JIT/auto bridge controls, physics native/library checks,
required Radiant and Lambda baselines if shared parameter-reader changes enter
the runtime, module boundary, dimension/diff/document checks. Artifacts:
`temp/scene3d-root-controllers/`.

### Physical-consumption implementation and focused evidence

`root-motion-source` binds each admitted position-kinematic capsule to an
extracted position source. Body attributes prefixed `root-motion-` reuse the
shared character option decoder; descriptor admission and live movement share
body/shape/joint role checks. Root controllers are bounded to 32 bodies and
65536 aggregate geometry tests per movement phase; preflight admission probes
retain each controller's configured query bound. Parent-space displacement uses the
renderer/physics world-pose helper, including physical parent orientation.
No parallel transform implementation or script-policy evaluator is added.

The animation phase samples cumulative translation. Physics computes each
capsule against the sampled world, admits one root target transaction and
publishes consumption/feedback after a completed solver tick. Blocking leaves
clip time running and spends that tick's intent. Native target commands,
character moves and navigation/ragdoll takeover reject on owned bodies.
`animation_snapshot().root_controllers` copies movement vectors, contact flags,
completed tick, source sample and world identity. Saved records retain their
values through later ticks/edits and replay under **D6.3.3**.

Compatible clip edits retain clock/consumption. World/source/epoch changes
rebase instead of replaying stale totals. Paused physics gates automatic coupled
animation, including staged clip replacement. Explicit scene/physics batches
use the coordinator; animation-only update/seek reject on a coupled scene.
World seek/reset reconstruct separate animation/physics owners quietly and
publish the selected tick only after success. Root-only scenes reuse the
existing ragdoll replay machinery. New capabilities are `root_motion_capsule`
and `root_motion_replay`.

The final forced/poisoned-GC selection passes **22/22**, including the existing
native extraction controls and **13** physical/bridge/controller cases. The
JS AST/MIR × Lambda interpreter/JIT/auto bridge matrix passes **6/6**. All
physics cases pass **120/120**. The ASan physics run passes the same **120/120**
with `detect_stack_use_after_return=1`; leaks are disabled, `physics.c` and the
native test source are instrumented, while archived utility/geometry dependencies
are not. This is kernel instrumentation, not full Radiant-adapter ASan coverage.

The initial wall case failed before physical consumption. A separate removal
control reproduced an abort (`arraylist_access_oob: index=0 count=0`) after the
last root controller disappeared. Publishing a new controller set now clears
the old tick scratch, so removal has no stale completion entry and reattachment
rebases cleanly. Review also corrected quiet reconstruction's scheduling rule
before live publication and replaced a repeated test-root reservation with a
single reusable precise root. Rendering, transformed axes, looped blocking,
wall sliding, one target transaction, pause/edit/resume, rejected definitions,
both navigation ownership orders and quiet replay have focused evidence.

The [user-facing physical profile](../../doc/Lambda_Packages.md#physical-root-translation)
and [live bridge fixture](../../test/scene3d/root-motion.html) document the bounded
behavior. Whole-scene atomic publication across simultaneous physical and
animation edits remains a wider M1 extension; source/profile rejection retains
committed root-controller feedback but is not a new cross-service transaction.
Future-motion obstacle/pushing coverage, root rotation, wider native plans and
explicit cue replay remain outstanding. Required aggregate/boundary results
are recorded below.

### Physical-consumption aggregate and goal checkpoint

The complete Scene3D selection passes **226/226**. The required Radiant
aggregate reports **8,522 pass / 317 partial / 5 fail / 2 skip**, **8,846**
reported, in **441.066 seconds**. UI automation passes **746/746**, page loads
**111/111** and page snapshots **51/51**. View reports **255 pass / 1 skip**;
visual rendering reports **207 pass / 4 partial / 1 skip**. The five layout
failures remain one CSS lists and four writing-mode cases, matching the prior
extraction checkpoint. No new Scene3D or aggregate failure is introduced.

The required Lambda gate reports **6,367/6,368** runtime checks plus
**2,112/2,112** input checks, **8,479/8,480** overall. Its sole failing case is
`PdfFileOutput.LambdaPdfOffsetsAndImageStreamsAreValidInBothTiers`: phase6 image
width remains 91 versus golden 90 in both interpreter and JIT, matching the
previously recorded failure. No PDF golden or tolerance is changed.

All five module-boundary DSOs build. Validation retains the same six standing
deferred Class-F imports, **140 total versus 165 baseline**:
`view_get_client_matrix`, `doc_state_request_repaint`,
`view_geometry_block_viewport_origin`,
`editing_geometry_text_control_for_each_selection_rect`,
`dom_boundary_from_source_pos` and `radiant_dom_m4b_src_get`. The aggregate and
boundary gates therefore remain failed; no import exception or ratchet is
changed. Dimension lint, diff checks and local documentation links pass. The
qualified source hashes remain unchanged throughout the aggregate runs.

This delivers the bounded physical-translation component with those
qualification limits. The full-scope goal remains active. Continue with native
root rotation and the remaining M5/core runtime profiles before later gaming
phases and M13. Whole-scene transaction, future-motion/pushing and broader body
profiles retain their recorded scope. No editor UI or gameplay-AI KIV work is
added, and no changes are committed.

Receipts under `temp/scene3d-root-controllers/`: `starting-state.json`,
`predecessor.log`, `removal-predecessor.log`, `focused-final.log`,
`physics-final.log`, `bridge-status.json`, `physics-asan.log`,
`lambda-results/`, `radiant-results/test_summary.json`,
`module-boundary-gate.log`, `dimension-lint.log`, `document-links.json`,
`gate-status.json`, `qualified-code-hashes.json` and `source-receipt.json`.

## M5 native root rotation and capsule turns — 2026-10-30

**Outcome:** extract full quaternion root orientation alongside translation;
consume admitted capsule turns through the existing fixed-tick target batch.
Preserve in-place visual poses, native interpolation/loop behavior, copied
feedback, retained compatible edits and quiet replay. This follows
**S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**.

**Acceptance:** nonidentity/multi-axis quaternion tracks yield parent-frame
interval rotations without repeat resets; reverse, ping-pong and finite endings
match orientation oracles. Masks/weights normalize, inactive/paused sources keep
identity motion, seeks rebase and compatible edits retain totals. A clip admits
one translation and one quaternion root. Reject additive/mixed roles, duplicate
root kinds and traversal exhaustion before clocks or writes. Physical capsule
turns update one combined target transaction, rotate subsequent translation,
keep visual motion single-applied, report copied orientation feedback and replay
at the selected tick. Rotation-only sources work. Invalid tilted/offset-pivot
capsule turns reject rather than silently moving through obstacles.

**Owner/scope:** reuse the native mixer traversal, quaternion interpolation and
composition helpers, shared parent-pose conversion, character movement and
staged physics replay. Full 3D rotation extraction is native. The capsule
consumer retains its existing fixed-up geometry contract: only turns about its
up axis, with capsule centre on that pivot axis and a proper uniformly scaled
source-parent frame. Arbitrary rotating-body sweeps and broader articulated
profiles remain the recorded M2/M3 extensions, not a claim of general CCD.
No new logical graph policy, editor UI or M13 package algorithm is added.

**Verification budget:** failing-before quaternion/turn controls; focused
native orientation/retention/ownership and forced/poisoned-GC feedback cases;
JS AST/MIR × Lambda interpreter/JIT/auto bridge checks; native animation-kernel
ASan; required Radiant aggregate, module boundary and dimension/diff/document
checks. Reuse existing physics-kernel evidence unless shared physics/runtime
code changes. Artifacts: `temp/scene3d-root-rotation/`.

### Root-rotation implementation and focused qualification

The existing root walker now admits one vector3 translation and one quaternion
rotation channel per nonadditive clip. Typed copied motion records retain three
or four components respectively. Rotation intervals extract
`end * inverse(start)` and compose on the left in the parent frame. Repeat reset
jumps remain excluded; reverse, ping-pong, finite ending, seek and work limits
share the existing traversal. Root quaternion deltas/totals initialize and reset
to identity; the visual binding retains its authored base orientation.

A normalized, alias-safe quaternion product is shared by additive pose mixing
and root composition. Native rotation contributions reuse incremental weighted
shortest-arc slerp, including masks, paused identity contributions and subunit
identity weighting. Totals represent orientation modulo full turns. Compatible
edits retain totals; source layout changes retain the existing shared root-epoch
contract. Two root kinds require bounded scratch/matching capacity for up to
512 properties across the existing 256-action limit.

The scene adapter reads both root kinds from the named source. The capsule
consumer converts parent-frame rotation to world rotation, admits only up-axis
turns and publishes the resulting body quaternion in the existing target batch.
Source-parent rotation conversion reuses the ragdoll rigid-pose helper with an
explicit positive-uniform-scale profile; strict ragdoll behavior is retained.
Axial pivots ensure the admitted turn preserves the collision volume. Translation
uses the pre-turn axes; for body-parented sources, achieved heading drives the
next tick. Tiny float
frame roundoff is removed only after twist admission. Sampled tilt faults the
runtime before target/feedback publication; corrected samples require explicit
reset/replay. This is not arbitrary rotating-body sweep support.

Copied controller feedback adds `requested_rotation`, `achieved_rotation` and
body `quaternion`. Rotation-only sources, including extracted body quaternion
tracks, retain physics ownership. Epoch/world/source changes rebase both motion
kinds. Replay reconstructs both quietly; source edits retain live heading while
replay selects current authored keys. Capabilities are
`animation_root_rotation` and `root_motion_capsule_turns`. The package contract
and proposal distinguish full 3D extraction from fixed-up physical consumption.

The two initial extraction/turn controls fail on the predecessor and pass after
implementation. The final forced/poisoned-GC selection passes **59/59**, including
**18** new rotation/composition/render/bridge/feedback controls and the existing
animation/translation consumers. The JS AST/MIR × Lambda interpreter/JIT/auto
matrix passes all **six configurations**, **two bridge cases per configuration**
(rotation and translation). Native ASan passes **34/34** on the current mixer,
value kernels and extracted native test source, with stack-use-after-return
checking and leaks disabled; archived utility/GTest dependencies remain
uninstrumented. Dimension lint, diff checks and local documentation links pass.
Required aggregate and module-boundary results are recorded below.

No shared physics-kernel/runtime source changed in this component, so the prior
**120/120** physics/ASan results and Lambda gate evidence remain scoped to their
unchanged sources. This component requires fresh Radiant/module qualification;
it does not claim to rerun or repair the prior Lambda PDF golden mismatch.

### Root-rotation aggregate and goal checkpoint

The full native Scene3D selection passes **244/244**. UI automation passes
**746/746**, page loads **111/111**, page snapshots **51/51**, and DOM UI
**165/165**. View records **255 pass / 1 skip**. The required Radiant aggregate
reports **8,333 pass / 313 partial / 6 fail / 1 skip**, **8,653** reported, in
**562.553 seconds**. Five failures remain one CSS lists and four writing-mode
layout cases, matching the preceding checkpoints. The sixth is a render adapter
idle timeout after its child log reported completed visual comparisons; the
shared runner records that component as one failed harness test rather than
its usual 212 results.

The render component then passes an isolated shared-runner invocation and
**three consecutive Make-based reruns**, preserving the original four workers,
verdicts and idle timeout. Each records **207 pass / 4 partial / 1 skip** from
**212** cases, with no render failures. The aggregate-only process-completion
timeout remains unreproduced and unresolved. No source, golden, threshold,
timeout, exit behavior or runner rule was changed to hide it; the original
aggregate remains failed. These isolated passes do not replace its raw result.

All five module-boundary DSOs build. Validation retains the same six standing
Class-F imports, **140 total versus 165 baseline**: `view_get_client_matrix`,
`doc_state_request_repaint`, `view_geometry_block_viewport_origin`,
`editing_geometry_text_control_for_each_selection_rect`,
`dom_boundary_from_source_pos` and `radiant_dom_m4b_src_get`. Boundary validation
remains failed; no exception or ratchet is changed. Qualified code hashes stayed
unchanged across the aggregate and isolated renderer checks. Hash comparisons
also confirm the reused physics-kernel/runtime/test sources match the prior
qualification exactly.

The root-rotation/capsule-turn component is implemented with these qualification
limits. M5 remains partial: bounded native animation command/plan admission,
explicit cue replay and wider binding/skeleton profiles remain outstanding.
The next core component should establish the generation-aware command boundary,
including the cache/eviction lifecycle of root sources, before M13 can drive
logical plans. Whole-scene transactions, general rotating-body sweeps and the
remaining M0–M12 mechanisms keep their original scope. The full-scope goal stays
active; no editor or gameplay-AI KIV work is added and changes stay uncommitted.

Receipts under `temp/scene3d-root-rotation/`: `starting-state.json`,
`predecessor.log`, `focused-final.log`, `bridge-status.json`, `asan.log`,
`radiant-results/test_summary.json`, `render-isolated-1/`, `render-make-{1,2,3}/`,
`render-recheck-status.json`, `module-boundary-gate.log`, `dimension-lint.log`,
`document-links.json`, `reused-source-evidence.json`, `gate-status.json`,
`qualified-code-hashes.json` and `source-receipt.json`.

## M1/M5 copied tick-targeted animation command batches — 2026-10-30

**Outcome:** accept bounded copied native command batches through the existing
scene host boundary, execute them before navigation/animation/physics at their
explicit fixed tick, and publish copied admission/application diagnostics.
Reject stale scene/service/world/source identities, duplicate sequences and
late/over-budget submissions. Native clip/weight/phase/mask/fade/warp/crossfade
operations stage playback and poses before publication. Logical plan decisions
remain in M13 (**S12.1.1v3 / S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 /
D9.5.6**).

**Acceptance:** queued data survives its caller and GC without retaining script
values. Commands take effect at the declared tick before consumers sample;
invalid batches preserve playback, bindings and root totals. Scene/service
replacement, authored plan changes and replay reject stale batches. Sequence
reuse and late submission reject; future queues remain bounded and release
payloads on application, rejection and teardown. Animation-only clocks retain
selected-frame sampling after pending fixed-tick commands drain. Paused/root
coupled scenes retain their clock ownership. Native compatibility-controller
clips reject a second command writer. Root-source cache eviction/recreation
changes its epoch before previous cumulative totals can be mistaken for live
motion.

**Owner/hypothesis:** the coordinator currently has no copied command queue, and
mixer action eviction can prune/recreate a root property without changing its
motion epoch. Use native owned payloads and generation counters at the existing
waist; reuse mixer clone/inherit, interpolation, blend controls and scene binding
admission. Stage only native playback/binding scratch, retaining immutable clip
storage rather than reparsing source key data for each command.

**Scope:** shared queue/ownership/generation mechanisms with animation as the
first script-visible consumer and thin wrappers in the existing runtime package.
Other service command kinds, explicit cue replay and wider native plan profiles
remain requested subsequent components. No graph evaluation, gameplay AI or
editor interface is added.

**Verification budget:** failing-before root-lifecycle control; focused native
queue/atomicity/timing/ownership cases; live JS AST/MIR × Lambda interpreter/JIT/
auto bridge with forced/poisoned GC; native animation-kernel ASan; relevant
package import controls, required Radiant aggregate, module boundary and
source/dimension/document checks. Artifacts: `temp/scene3d-command-batches/`.

**Implementation:** the coordinator owns at most 32 copied native batches,
ordered by an unsampled target tick and submission order within that tick.
Process/runtime session tokens, scene/service generations and monotonic accepted
sequences prevent reuse across documents, owner replacement and reset/replay.
Animation additionally checks source revision, clip identities and physics-world
identity at admission/delivery. Rejected immediate submissions retain caller
ownership; accepted payloads are released after application, invalidation or
teardown. No retained `Item` or script callback enters a native service step.

The first consumer supports play, stop/reset, weight/rate/pause/phase, channel
masks, fades, warps and crossfades. It forks native playback and binding scratch,
preserving captured base poses, copied marker caches, masks/reference poses and
root totals while borrowing the live owner's immutable key storage. It samples
the stage, admits the next tick's timing/root/cue work and checks the physical
root profile before publishing the mixer. Compatibility-controller clips reject
a second writer. Phase changes skip both root displacement and cues. Existing
native control/envelope kernels execute the commands; no graph policy is added.

Automatic pending batches use bounded fixed ticks, then return animation-only
views to exact fractional frame sampling. A partially sampled tick cannot
receive a late command. Explicitly playing inactive animation can wake for a
queued play; manually paused and root-coupled scenes retain their clock owner.
Copied snapshots expose acceptance, pending counts and the last application
receipt. Application precedes later simulation work; it does not claim that
physics completed or provide whole-tick rollback (**D10.1.7 / S12.1.5v2**).

Root-source eviction also now changes the motion epoch before a recreated
property can reuse previous totals. The predecessor control reproduced an
unchanged epoch after the last source was removed; the shared action/cache
lifecycle now invalidates that consumption identity without disturbing peers.
The thin `lambda.scene.runtime.animation_commands` binding uses the existing
host boundary (**S12.1.1v3 / D9.5.6**).

**Qualification:** the failing-before root eviction control now passes.
Focused command/mixer/root neighbors pass **77/77** under forced/poisoned GC;
the full native Scene3D selection passes **262/262**. The copied command bridge
and an existing root-rotation control pass in all six JS AST/MIR × Lambda
interpreter/JIT/auto configurations. Native animation ASan passes **39/39**,
with stack-use-after-return checks and leak detection disabled; the adapter and
archived utility dependencies are outside that instrumentation.

The required Radiant aggregate records **8558 passed, 317 partial, five failed
and two skipped from 8882**, in 443 seconds. The failures are the same one
CSS-list and four writing-mode cases recorded before this component. Rendering
completes normally: **207 passed, four partial and one skipped from 212**;
the earlier render-process completion timeout did not recur in this aggregate.
UI automation **746/746**, DOM **165/165**, page loads **111/111** and page
snapshots **51/51** pass. All five DSOs rebuild; module-boundary validation
still rejects the same six deferred Class-F symbols, with **140 total imports
against the existing 165 baseline**. The raw failures remain visible.

Dimension lint, document links and diff checks pass. Qualified code hashes are
unchanged through the gate. The physics kernel, its Lambda adapter and native
physics tests match their prior qualification hashes; this Radiant/thin-binding
component does not change the Lambda engine. The previous Lambda aggregate's
single PDF image-width failure remains recorded separately. No golden,
tolerance, timeout, quota or import baseline is weakened.

**Open / next:** this closes the bounded animation-command component with the
aggregate limits above; it does not complete M1 or M5. Explicit cue replay,
wider plan/binding/skeleton profiles, other native command consumers and
whole-tick cross-service transactions remain requested core work. Earlier
native extensions and M6–M12 retain their scope; M13's logical packages remain
deferred and the all-scope goal stays active. Editor UI remains excluded and
the four general gameplay-AI scopes remain KIV.

Current receipts under `temp/scene3d-command-batches/`: `predecessor.log`,
`qualification-build.log`, `focused-final.log`, `bridge-status.json`, `asan.log`,
`radiant-results/test_summary.json`, `module-boundary-gate.log`,
`dimension-lint.log`, `document-links.json`, `reused-source-evidence.json`,
`qualified-code-hashes.json`, `gate-status.json` and `source-receipt.json`.

## M5 explicit authored animation-cue replay — 2026-10-30

**Outcome:** reconstruct authored animation/physics privately, collect a bounded
half-open cue window at exact fixed-tick boundaries, and explicitly return or
queue copied marker/loop/completion records without changing live playback,
poses, root totals, physics, clock ownership or pending commands. Default seek
remains silent. Replay identity distinguishes these records from live cues
(**S12.1.1v3 / S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**).

**Acceptance:** authored repeat/ping-pong/one-shot windows and native controller
handoffs retain existing crossing/contribution rules. Quiet prefix sampling
excludes earlier cues. Copied names/provenance survive source replacement and
GC. Overflow, invalid boundaries or failed reconstruction publish no cue batch
and preserve live state. Explicit delivery enters one traced host job after
native reconstruction unwinds. Empty windows succeed without notifications.

**Owner/scope:** reuse the existing staged world replay and native mixer; extract
shared replay construction rather than duplicate it. Add bounded native capture
and atomic queue admission through the existing timing-event path. Replaying
application command history/logical decisions remains M13, separate from this
authored timeline mechanism. Wider native plan/body/service profiles remain
requested subsequent work; no editor UI or gameplay AI is added.

**Verification budget:** focused interval/controller/overflow/ownership controls;
JS AST/MIR × Lambda interpreter/JIT/auto with forced/poisoned GC; supported ASan
CLI when practical for the new adapter/queue lifetime; required Radiant aggregate,
module boundary and source/dimension/document checks. Receipts live under
`temp/scene3d-cue-replay/`.

**Provenance admission:** review exposed a missing generation on queued DOM
records: native-owner reset can restart a replay request counter before its old
notifications are delivered. The supported-ASan generation control reproduces
the missing metadata. Live/replay event builders now copy `sceneSession` and
`sceneGeneration`, retaining their emission domain through deferred delivery.
An explicit regression queues two request-1 batches across a synchronous owner
reset before either host job runs. The final qualification must include this
change; the earlier aggregate/ASan controls are predecessor evidence only.

**Implementation:** `replay_animation_events(node, from, to, deliver = true)`
uses the existing scene waist and a shared private replay constructor. A silent
prefix advances authored animation/physics to `from`, then a bounded native
collector copies `(from, to]` marker/loop/completion records. Native controller
handoffs, signed rates, ping-pong direction, contribution thresholds and root
sampling share the live kernels. No reconstructed world or mixer is adopted;
live clock/debt, poses, root totals, world identity, scheduling and pending
commands remain intact. Both boundaries use the same fixed-tick admission as
seek, with 100000 total replay ticks and at most 256 selected records.

Queries return owned records and source/request provenance. Delivery builds the
entire GC-owned payload before admitting one traced timing-event job; rejected
reconstruction or malformed builders schedule no prefix. Single live events
reuse the same queue. `delivery_requested` / `delivery_queued` describe intent
and admission rather than handler completion. Replayed events have a distinct
request/sequence domain; exact scene/action identity strings survive reset and
deferred delivery. Compatible source refresh retains the replay counter and
playback while advancing source generations; explicit owner reconstruction
starts a new counter domain. Application command history and logical decisions
remain M13.

**Qualification:** the final source passes **86/86** focused animation,
command/root/replay controls under forced/poisoned GC and **271/271** native
Scene3D tests. Four bridge cases pass in all six JS AST/MIR × Lambda
interpreter/JIT/auto combinations, including two queued request-1 batches across
an owner reset. The generation control fails before the fix and passes after it
in the supported ASan CLI: **seven assertions passed, zero failed**. Its replay,
delivery, silent-seek and later-private-failure paths run with forced/poisoned
GC and stack-use-after-return detection; leak detection is disabled. The four
relevant CLI objects have ASan instrumentation. This does not claim that the
native GTest executable or vendor dependencies are instrumented.

The required final Radiant aggregate records **8567 passed, 317 partial, five
failed and two skipped from 8891**, in 451 seconds. The failures remain the
previous one CSS-list and four writing-mode cases. Rendering completes with
**207 passed, four partial and one skipped from 212**; UI automation passes
**746/746**, DOM **165/165**, page loads **111/111**, and page snapshots
**51/51**. View passes **255 with one skip**. The five DSO targets build;
module-boundary validation still rejects the same six deferred Class-F imports,
with **140 total against the existing 165 baseline**. No baseline, golden,
tolerance, timeout or failure assertion is relaxed.

Dimension lint, document links and diff checks pass. Qualified code remains
unchanged through final qualification. Physics/Lambda-adapter and shared native
animation-kernel source hashes match their previous qualification. This
component changes no Lambda engine source; its prior single PDF image-width
gate failure remains recorded separately. The earlier aggregate and bridge/ASan controls remain
pre-generation evidence, not substitutes for the final checks. Qualification
uses the serial build after the earlier overlapping-build mistake.

**Open / next:** the bounded authored cue-replay component is implemented with
these aggregate limits. Native plan/binding compatibility and wider skeleton/
pose/root-consumer profiles remain in M5. Other M1 service-command consumers,
whole-tick transactions, remaining M2–M4 profiles and M6–M12 remain requested
core work before M13. Frame-rate/peak-memory qualification is still pending.
The all-scope goal stays active; editor UI remains excluded and general
gameplay AI remains KIV.

Current receipts under `temp/scene3d-cue-replay/`: `starting-state.json`,
`serial-build.log`, `generation-build.log`, `focused-generation-final.log`,
`bridge-status.json`, `generation-predecessor-result.json`,
`asan-generation-result.json`, `asan-generation.log`, `asan-instrumentation.json`,
`radiant-results/test_summary.json`, `module-boundary-gate.log`,
`dimension-lint-final.log`, `document-links.json`, `reused-source-evidence.json`,
`qualified-code-hashes.json`, `gate-status.json` and `source-receipt.json`.

## M5 semantic track mapping for compatible native plans — 2026-10-30

**Outcome:** equivalent target/property tracks may change declaration order
without restarting native playback, masks/reference overrides, marker sequence
or root totals. Reconcile typed semantic bindings, then provide a bounded
explicit channel permutation to the shared mixer. Existing ordered callers
retain their default contract (**S12.1.5v2 / D5.5.2 / D6.3.3 / D9.5.6**).

**Acceptance:** reordered numeric/quaternion/discrete targets and mixed root
translation/rotation retain action identity, timing/envelopes, overrides and
root consumption. Changed authored masks/references still supersede native
overrides. Native compatibility-controller groups retain their current state.
Invalid permutations reject before modifying playback; incompatible typed
targets retain the existing reset/admission behavior. Pending batches invalidate
on source revisions. Maps are bounded native scratch and are never retained.

**Owner/hypothesis:** both Scene3D compatibility and mixer inheritance currently
pair channels by array index. Binding IDs are also assigned by declaration
order. Build one semantic binding map, match channels by target/property and
their occurrence order for repeated targets, and carry that permutation through
mask/reference and root inheritance. Relative occurrence order remains semantic
for repeated targets; skeleton replacement/remapping is separate core work.

**Verification budget:** failing-before mixed-root reorder; focused native
permutation/mask/root admission controls and live controller/source changes;
JS AST/MIR × Lambda interpreter/JIT/auto under forced/poisoned GC; native mixer
ASan for borrowed-map lifetime; required Radiant aggregate/module boundary and
dimension/document/diff checks. Artifacts: `temp/scene3d-track-mapping/`.

**Implemented:** reconciliation builds one typed target/property binding map,
then matches each clip's channels by binding and relative occurrence order.
Borrowed native permutations carry masks/reference overrides and translation/
quaternion root totals through the shared mixer. Span, permutation, value-type
and root-role checks precede playback changes. Maps are scratch storage;
inherited overrides own their values. Compatible controller groups retain their
completed handoffs, action identities and timing; source revisions still retire
old channel commands. Changed authored masks/references supersede native
overrides under **S12.1.5v2**. `animation_track_mapping` reports this profile.

The bridge control exposed a separate index-admission defect: JS numeric channel
literals were passed to the opaque-counter reader, which rejects floats.
Bounded indices now additionally use the canonical exact-integer reader;
fractional, nonfinite, negative and out-of-range values reject. Opaque identity
counters retain their existing strict contract. A controller test also exposed
a fixture teardown lifetime error: cancel document timers while the fixture's
document is alive, matching production document teardown.

**Qualification:** the mixed-root reorder fails before the repair and passes
after it. Final checks pass **97/97** focused cases with forced/poisoned GC,
**282/282** native Scene3D cases and both bridge cases in all six JS AST/MIR ×
Lambda interpreter/JIT/auto combinations. The animation kernel passes **43/43**
ASan cases, including overwritten borrowed maps and destroyed source mixers;
leak detection is disabled and stack-use-after-return detection is enabled.
Only that native test slice, mixer and value implementation are instrumented;
this does not claim adapter or vendor instrumentation.

The required Radiant aggregate records **8578 passed, 317 partial, five failed
and two skipped from 8902**, in 447 seconds. Its retained failure files exactly
match the previous CSS-list bidi marker and four writing-mode table-progression
cases. UI automation passes **746/746**, DOM **165/165**, page loads **111/111**
and snapshots **51/51**. View passes **255 with one skip**; rendering records
**207 passed, four partial and one skipped**. All five boundary DSOs build;
validation still rejects the same six Class-F imports (**140 against baseline
165**). No golden, assertion, tolerance, timeout or ratchet is relaxed.

Qualified code hashes remain unchanged through the gates. Dimension lint,
document links and diff checks pass. Unchanged physics/Lambda-adapter sources
retain their earlier qualification and recorded PDF image-width failure; this
component changes no Lambda engine source. Current evidence is under
`temp/scene3d-track-mapping/`: `focused-final.log`, `asan.log`,
`bridge-inventory.json`, `radiant-results/test_summary.json`,
`layout-failure-comparison.json`, `module-boundary-gate.log`,
`qualification-receipt.json` and `source-receipt.json`.

**Open / next:** semantic track mapping is implemented with these aggregate
limits. Native pose overrides, skeleton remapping and wider root consumers
remain requested M5 work. The next core milestone is the missing M6 native
particle service, reusing the scene coordinator, keyed random helpers, typed
curve sampling and existing native drawing/simulation resources. M1–M4 wider
profiles, M7–M12 and performance qualification remain open before M13. Editor
UI remains excluded; general gameplay AI remains KIV. The user requested
wrap-up after this component; further implementation stops at this checkpoint.

## M6 bounded native CPU mesh emitters — 2026-10-31

**Outcome:** add the missing native particle owner and a useful CPU emission
profile before expanding animation's wider skeleton/root profiles. Reuse the
scene coordinator, keyed random helpers, typed curve sampler and instanced mesh
renderer (**S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**).

**Acceptance:** deterministic point/box/sphere/cone spawning keyed by seed and
spawn sequence; bounded lifetime/rate/burst/storage behavior; gravity/drag and
size-over-life sampling; compatible rate edits retain particles; invalid edits
retain the working owner; pause, exact fixed-tick step, authored replay, context
recovery and detached-emitter cleanup; visible instanced meshes with stable
native resources across ticks. CPU particles follow physics in the one scene
tick; an active emitter prevents animation-only fractional fast sampling.

**Scope / budget:** first local-space CPU mesh profile with explicit capacity
policies and bounded source/curve/spawn work. GPU simulation, world-space and
mesh-surface spawning, per-particle color/rotation, billboards, collision,
trails and child-spawn queues remain M6; presets/policy remain M13. Use focused
numerical, ownership and visible-pixel controls during implementation, then
required Scene3D/Radiant and module-boundary gates, scoped ASan/forced GC and
lint/document checks once the component is stable. Functional checks establish
bounded storage, not frame-rate parity; release frame/peak-memory qualification
remains open. Artifacts: `temp/scene3d-particles-cpu/`.

**Implemented:** `scene3d_particles.cpp` owns bounded descriptions, keyed births,
particle playback, two preallocated record buffers and a retained matrix array.
The coordinator shares one ordered phase table and runs particles after physics;
active emitters require fixed ticks, while animation-only views keep their
existing fractional sampling. Every emitter stages its result before the
particle service publishes a tick. Error-policy capacity, work, counter and
numeric failures preserve live particle state and expose copied diagnostics;
this does not extend atomicity to earlier physics phases.

The mesh path reuses geometry, materials, instance attributes, bounds and
context recovery. Bounded native buffer writes preserve allocations/VAOs and
refresh the indexed-draw validation copy. Snapshot generation invalidates changed
frames; unchanged reads reuse the cached image. Replay privately reconstructs
current authored emitter descriptions before scene seek publication; stale
native candidates reject. Equivalent template correspondence retains emitters,
and detached sources retire their native storage. The only package addition is
the existing host boundary's procedural `particle_snapshot` wrapper; presets and
composition remain M13. Native snapshot vectors reuse the shared rooted builder.

A lifecycle regression proved that an idle emitter could lose its finite
emission window merely because a peer was active. Per-emitter active admission
now parks that local clock independently. Its failing-before control is
`idle-predecessor.log`; the frozen source passes the control in the qualified
focused run. Initial CLI attempts without the full graphics host or comparing
unsigned counters with JS Numbers are diagnostic runs, not qualification.

**Qualification:** frozen source passes **45/45** focused particle/clock/root/
replay controls under forced/poisoned GC, including the idle-clock regression.
All **296/296** native Scene3D tests pass in the aggregate. The registered
16-event View fixture passes; the copied-snapshot/replay bridge passes in all
six JS AST/MIR × Lambda interpreter/JIT/auto combinations. Supported ASan CLI
coverage passes **27/27 assertions**, including a 16384-slot allocation,
4096-particle burst, bounded copied samples, private replay and emitter removal.
The particle, runtime, renderer and buffer CLI objects are instrumented; stack-
use-after-return detection is enabled and leak detection is disabled. Native
GTest/vendor instrumentation is not claimed.

The required Lambda baseline records **8489/8490** passes: input **2112/2112**,
runtime **6377/6378**. Its sole failure remains
`PdfFileOutput.LambdaPdfOffsetsAndImageStreamsAreValidInBothTiers`: the phase-6
PDF image width is 91 against golden 90 on interpreter and JIT.

The required Radiant aggregate records **8629 passed, 303 partial, one failed
and two skipped from 8935**, in 519 seconds. Native Scene3D passes **296/296**,
DOM **165/165**, text queries **438/438**, page loads **111/111** and snapshots
**51/51**. View records **256 passed / one skipped**; rendering **207 passed /
four partial / one skipped**. Layout records **4975 passed / 299 partial / zero
failed from 5274**. UI records **745/746**: `slide_spelling_blocks` fails one of
nine assertions. Three isolated unchanged-host runs pass twice and fail once;
its cause remains unresolved, and the aggregate is not treated as green.

All five boundary DSOs build; validation still rejects the six recorded Class-F
imports (**140 against baseline 165**). Dimension lint, local document links and
diff checks pass. Qualified source remains unchanged through the controls,
ASan, aggregate gates and isolated UI checks. No golden, assertion, tolerance,
timeout or baseline is relaxed.

**Open / next:** this bounded CPU mesh profile is implemented with the stated
qualification limits. Continue M6 with the native GPU emitter profile and the
remaining world/mesh-surface, presentation, collision, trail and child-spawn
mechanisms; reusable effect/preset policy stays M13. Wider M1–M5 native work,
M7–M12 and release frame/peak-memory qualification remain requested. The
all-scope goal stays active. Editor UI remains excluded; general gameplay AI
remains KIV.

Current evidence under `temp/scene3d-particles-cpu/`: `idle-predecessor.log`,
`qualified-build.log`, `control-status.json`, `control-inventory.json`,
`asan-result.json`, `asan-instrumentation.json`, `gate-status.json`,
`lambda-results/test_summary.json`, `radiant-results/test_summary.json`,
`ui-isolated-status.json`, `module-boundary-gate.log`, `dimension-lint.log`,
`document-links.json`, `qualification-receipt.json` and `source-receipt.json`.

## M6 native GPU mesh emitter kernels — 2026-10-31

**Outcome:** execute seeded spawning, motion and size sampling on float targets,
then fetch particle poses directly in the existing mesh/shadow vertex stages.
CPU metadata owns births, lifetimes, capacities and generations; ordinary ticks
retain no computed CPU motion shadow and perform no particle readback. Reuse
native fragment-pass/fullscreen facilities, the shared emitter description and
coordinator (**S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**).

**Acceptance:** direct `backend="gpu"` descriptions admit; actual device values
and visible pixels agree with independent motion/shape controls; CPU/GPU timing,
capacity and seed/channel contracts agree within documented float precision;
ordinary ticks preserve allocations and do not read particles back. Rate edits
retain particles. Motion edits checkpoint device poses once and preserve their
continuity. Private replay and context recovery reconstruct retained native
metadata/anchors without advancing the live clock. Stage all emitters before
publishing a tick, and retain working state on invalid descriptions or failures.

**Scope / verification budget:** local-space opaque basic meshes, shared size
curves and shape/timing controls, existing scene/shadow/culling integration,
explicit bounded readback queries, recovery and teardown. CPU-only motion,
script policy, extra schedulers and every-frame readback are not substitutes.
World/mesh-surface emission, color/rotation/billboards, collision/trails/child
queues remain subsequent M6 work. Run failing-before GPU admission; focused
numeric/device/resource/lifecycle and bridge controls; then supported ASan,
required Scene3D/Radiant/Lambda/module gates and cheap document/lint checks.
Functional bounds are separate from release frame/peak-memory qualification.
Artifacts: `temp/scene3d-particles-gpu/`.

**Implemented:** the shared description/lifetime/admission owner now supports
`backend="gpu"`. Device fragment kernels implement SplitMix64 keyed shape draws,
analytical gravity/drag and size curves on retained RGBA32F targets. Stable slot
attributes fetch device positions/scale in visible and shadow vertex stages.
CPU metadata supplies conservative motion bounds and exact sequences without
integrating a motion mirror. Two output pairs stage before whole-particle-phase
publication. Explicit bounded snapshots read selected rows; compatible motion
edits checkpoint active device rows once. Context recovery rebuilds committed
native birth descriptions/anchors without advancing the clock.

A graphics-owner registry covers live emitters and private replay candidates.
The initial context-loss path notified only the live particle service, leaving
private candidates with stale context pointers/handles. The isolated
`ParticlesGpuPrivateReplaysRecoverWithTheirGraphicsOwner` control fails against
that predecessor (`replay-owner-predecessor.log`). Registry invalidation now
releases every borrower before context destruction; scene-owner retirement also
clears callbacks/registry pointers so later candidate disposal remains safe.
No additional scheduler, gameplay policy or editor surface is introduced.

**Qualification:** frozen source passes **60/60** focused particle/clock/root/
replay/float-transfer controls under forced/poisoned GC. All **310/310** native
Scene3D tests pass in the required aggregate. Both registered particle View cases
pass, and both copied-snapshot bridge controls pass in all six JS AST/MIR ×
Lambda interpreter/JIT/auto combinations. The ownership regression now verifies
private-candidate recovery and safe disposal after scene-owner retirement.

The supported ASan CLI passes **38/38 assertions**, including a 16384-slot GPU
emitter, a 4096-particle burst, 64 copied samples, private authored replay,
motion-edit checkpoints, context recovery and removal. Instrumentation is
verified for the particle owner, GPU kernels' host code, runtime, renderer and
GL-transfer objects. Stack-use-after-return detection is enabled; leak detection
is disabled. Native GTest/vendor and device shader instrumentation are not
claimed.

The required Radiant gate passes with **8645 passed / 303 partial / zero failed /
two skipped from 8950**, in 519 seconds. This includes native Scene3D **310/310**,
DOM **165/165**, text **438/438**, UI **746/746**, page loads **111/111**, snapshots
**51/51**, View **257 passed / one skipped**, layout **4975 passed / 299 partial**
and rendering **207 passed / four partial / one skipped**. The previously
intermittent spelling UI case passes in this aggregate; that does not establish
its underlying cause.

The required Lambda gate records **8491/8492** passes: input **2112/2112** and
runtime **6379/6380**. Its sole failure remains
`PdfFileOutput.LambdaPdfOffsetsAndImageStreamsAreValidInBothTiers`: phase-6 PDF
image width 91 versus golden 90 on interpreter and JIT. All five boundary DSOs
build; validation still rejects the same six Class-F imports (**140 against
baseline 165**). These remain qualification limits. No assertions, goldens,
tolerances, timeouts or quotas are relaxed. Dimension lint, local document links
and diff checks pass. Qualified production/test source stays unchanged through
controls, supported ASan and aggregate gates.

**Open / next:** this bounded CPU/GPU mesh profile is implemented with the stated
limits. Continue M6 with world/mesh-surface emission, color/rotation/billboard
presentation, CPU/admitted GPU collision, ribbon trails and bounded child-spawn
mechanisms. Preset/effect composition stays M13. Wider M1–M5 native work, M7–M12
and release frame/peak-memory qualification remain requested. The all-scope goal
stays active; editor UI is excluded and general gameplay AI stays KIV.

Evidence: `temp/scene3d-particles-gpu/` contains `predecessor.log`,
`replay-owner-predecessor.log`, `qualified-code-hashes.json`,
`control-status.json`, `control-inventory.json`, `asan-result.json`,
`asan-instrumentation.json`, `gate-status.json`,
`lambda-results/test_summary.json`, `radiant-results/test_summary.json`,
`module-boundary-gate.log`, `dimension-lint.log`, `document-links.json`,
`qualification-receipt.json` and `source-receipt.json`.

## M6 native CPU scene collision and contact batches — 2026-10-31

**Outcome:** add finite-radius CPU particle sweeps against the admitted native
scene world, with bounce/slide/kill responses and copied bounded contact queues.
Use the shared physics geometry provider and coordinator; gameplay effect rules
remain M13 (**S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**).

**Acceptance:** direct collision descriptions produce visible sphere-swept
responses on primitives and environment meshes; filters, sensors, ancestor-body
exclusion and transformed emitters use the sampled post-physics world. Radius
and skin are world-space lengths. Bound impacts and shared query work; initial
overlap explicitly kills or errors rather than inventing a contact normal.
Retained contact batches reject overflow before publishing any particle step;
reads copy values, and generation-checked acknowledgement consumes only the
requested prefix. Compatible edits/template/context recovery retain state.
Private replay samples its own animation/physics timeline and never queries or
mutates the displayed world; ordinary seek remains silent for gameplay cues.

**Scope / verification budget:** CPU mesh particles, sampled-world fixed-tick
piecewise-linear sphere sweeps, response/settling kernels, native bounded queues
and thin read/ack host wrappers. Reuse inline sphere-query geometry and private
scene-replay machinery; do not manufacture physics bodies for particles. GPU
analytic collision, future-motion CCD, trails and child-spawn queues remain next
components. Confirm failing-before collision admission; focused geometry,
response/filter/transform/queue/replay controls; real View and JS/Lambda backend
bridges; supported ASan and required aggregate/boundary gates once stable.
Release performance remains separate qualification. Artifacts:
`temp/scene3d-particles-collision/`.

**Implemented:** CPU emitters accept an empty `particle-collision` descriptor.
The shared physics provider constructs inline sphere probes without world bodies;
nearest/all-hit casts retain native filtering, sidedness and geometry budgets.
The particle kernel transforms motion to the sampled world, integrates bounded
bounce/slide/kill responses and copies contact data into preallocated queues.
World radius/skin are independent of rendered scale. Native surface velocity
includes linear/angular motion; resting contacts remove inward acceleration for
the remainder of the fixed tick. Initial overlap explicitly kills or errors.

All emitter records, contact queues and query counters stage before publication.
The native event reader copies bounded rows, with exact unsigned identity/tick/
sequence fields and whole-tick contact fractions. Prefix acknowledgement checks
session/generation and retains newer entries; script policy remains M13.
Compatible source edits, equivalent template correspondence and graphics recovery
retain queued history. Legacy physics stepping/reset uses the shared coordinator
when collision particles depend on that world.

Collision replay binds cloned particles to the existing private quiet animation/
physics coordinator and samples each completed world. A regression showed that
particle-only adoption could combine those results with a subsequently changed
query world and discard live contact history (`stale-world-predecessor.log`).
Preflight now checks source epoch, runtime generation, physics generation/world
identity and animation generation. Collision candidates publish only through the
scene seek's coordinated handoff, after restoring the target clock/world; the
public particle-only adoption path rejects them. This does not claim a whole-
service transaction for failures after an earlier physics phase has committed.

**Qualification:** all **327/327** native Scene3D cases and **122/122** shared
physics cases pass. Frozen-source forced/poisoned GC passes **77/77** focused controls;
all three registered particle View cases and all three bridge controls pass in
six JS AST/MIR × Lambda interpreter/JIT/auto combinations. Supported ASan CLI
passes **35/35** collision and **38/38** GPU event checks, including 16384-slot allocations,
4096 live particles, copied contacts/samples, acknowledgements, quiet replay,
context recovery and removal. Ten changed/native provider/transfer objects are
verified instrumented. Stack-use-after-return checking is enabled; leak checking
is disabled. Native GTest, vendor and device shader instrumentation is not
claimed.

The required Radiant gate passes with **8663 passed / 303 partial / zero failed /
two skipped from 8968**, in 535 seconds. This includes native Scene3D **327/327**,
DOM **165/165**, text **438/438**, UI **746/746**, page loads **111/111**, snapshots
**51/51**, View **258 passed / one skipped**, layout **4975 passed / 299 partial**
and rendering **207 passed / four partial / one skipped**.

The required Lambda gate records **8490/8492** passes: input **2112/2112** and
runtime **6378/6380**. The recorded PDF failure remains: phase-6 image width 91
against golden 90 on interpreter and JIT. It also reports
`NegativeScriptTest.MutualRecursionOverflowIsE308`: the child outputs
`error[E0]: Success` instead of the expected E308 stack-overflow diagnostic.
Three subsequent isolated runs on unchanged code pass. Its cause remains
unresolved; those runs do not erase the aggregate failure.

All five boundary DSOs build; validation still rejects the same six Class-F
imports (**140 against baseline 165**). These remain qualification limits.
Dimension lint, local document file links and diff checks pass. All 21 qualified
production/test/fixture hashes remain unchanged through controls, supported
ASan, aggregate gates and the isolated diagnostic runs. No assertion, golden,
tolerance, timeout or baseline is relaxed.

**Remaining scope:** GPU analytic/depth collision, world/mesh-surface emission,
bounded noise, color/opacity, rotation/velocity curves, texture-sheet animation,
billboard presentation, ribbon trails and bounded child-spawn mechanisms remain
M6. Preset/effect policies remain M13. Wider M1–M5 work, M7–M12 and release frame/
peak-memory qualification remain requested; the full goal stays active.

Evidence under `temp/scene3d-particles-collision/`: `predecessor.log`,
`stale-world-predecessor.log`, `qualified-code-hashes.json`,
`control-status.json`, `control-inventory.json`, `asan-status.json`,
`asan-instrumentation.json`, `gate-status.json`,
`lambda-results/test_summary.json`, `radiant-results/test_summary.json`,
`isolated-recursion-status.json`, `module-boundary-gate.log`,
`dimension-lint.log`, `document-links.json`, `qualification-receipt.json`
and `source-receipt.json`.

## M6 native world-space CPU/GPU emission — 2026-10-31

**Outcome / owner:** retain the sampled emitter frame at each birth, then move
and render particles in world space. The predecessor description reader rejected
`space="world"`; the emitter owner, device birth atlas and mesh/shadow projection
must share this coordinate contract. This is a prerequisite for effects left
behind moving objects (**S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**).

**Acceptance:** CPU/GPU world births use the completed animation/physics frame;
later source movement affects new births only. Freeze the affine birth basis for
mesh presentation and local initial velocity/shape; gravity is in simulation
space. Visible pixels, conservative culling and shadows agree with the retained
world poses. Keep device randomness/motion native, with no ordinary-tick particle
readbacks. Compatible edits/context/template retention preserve state; changing
simulation space restarts an emitter. Private authored replay samples its own
world, cannot advance the display and rejects stale handoffs. Invalid frames
reject the particle phase before publication.

**Verification budget:** capture failing-before CPU/GPU world admission; focused
numeric/affine/render/collision/replay/recovery controls, real View/bridge cases,
supported ASan and the required serial aggregate/boundary gates once stable.
World/mesh-surface emission are distinct mechanisms: mesh-surface sampling,
GPU collision, wider curves/presentation, noise, trails and child queues retain
their requested M6 scope. Artifacts: `temp/scene3d-particles-world/`.

**Implemented:** the normalized emitter description admits local/world space.
Native particle records retain affine birth frames; device birth descriptions
carry three additional RGBA rows. Shape/initial velocity transforms happen once
at birth. World gravity and subsequent analytical motion do not inherit later
source movement. CPU instance matrices and the shared GPU visible/shadow vertex
stage apply the retained mesh basis; world-mode draw records use identity model
transforms. GPU bounds transform whole shape/speed envelopes and retain basis
scale. Device spawning and motion remain authoritative without an ordinary-tick
readback. Compatible edits retain frames; a space change replaces the emitter.

World-dependent replay reuses private animation/physics sampling and the existing
source/clock/world generation fence. A real bridge control exposed a prior
assumption in the coordinated handoff: scenes without physics bodies own no
solver, yet replay called `physics_step` on that absent solver. The original
CPU/GPU controls fail in `empty-world-predecessor.log`; finalization now clears
solver events only when a solver exists. No dummy body/world is manufactured.
Native source and host fixtures retain the same optional-solver ownership model.

**Profile limits:** one live emitter batch currently shares birth-frame winding;
fully mirrored batches work, while mixed handedness explicitly rejects before
publication. Frames must be admitted finite/invertible affine transforms and
retained geometry bases must remain finite after size sampling. Wider winding
presentation and release frame/peak-memory qualification remain open.

**Qualification:** the current source passes all **344/344** native
Scene3D and **122/122** shared physics controls, **94/94** forced/poisoned GC
controls and all five registered particle View cases. Five bridge controls pass
in each of six JS AST/MIR × Lambda interpreter/JIT/auto combinations. The test
commands all pass; the initial receipt guard detects unrelated concurrent edits
to the shared fixture registry. Its five particle rows remain unchanged, and a
current-runner View refresh passes **5/5** (`registry-refresh.json`).

The supported ASan CLI passes **35/35** world CPU, **35/35** world GPU,
**35/35** CPU collision and **38/38** existing GPU event checks. These include
16384-slot storage, 4096 live births, bounded copied samples, source/motion edits,
private replay of empty physics scenes, context recovery and removal. Ten native
provider/particle/transfer objects are verified instrumented. Stack-use-after-
return checking is enabled; leak checking is disabled. Native GTest, vendor and
device shader instrumentation is not claimed.

The required Radiant gate passes with **8684 passed / 303 partial / zero failed /
two skipped from 8989**, in 541 seconds. Native Scene3D passes **344/344**, DOM
**165/165**, text **438/438**, UI **746/746**, page loads **111/111**, snapshots
**51/51**, View **262 passed / one skipped**, layout **4975 passed / 299 partial**
and rendering **207 passed / four partial / one skipped**. The View inventory
includes independently added Skymaster/collection changes, preserved alongside
this component.

The required Lambda gate records **8492/8493** passes: input **2112/2112** and
runtime **6380/6381**. Its sole failure remains the phase-6 PDF image width 91
against golden 90 on interpreter and JIT. The earlier mutual-recursion diagnostic
failure does not recur in this aggregate; its underlying cause is not established.
All five boundary DSO targets build; validation still rejects the same six
Class-F imports (**140 against baseline 165**). No exception, assertion, golden,
tolerance or timeout is relaxed. Dimension lint, document file links and diff
checks pass. All 24 qualified source/fixture hashes remain unchanged after the
documented registry refresh through supported ASan and aggregate qualification.

The all-scope goal stays active; mesh-surface emission, GPU analytic/
depth collision, bounded noise, color/opacity/rotation/velocity curves, texture
sheets, billboards, trails and child queues remain M6. Wider native phases and
the deferred M13 packages retain their requested scope.

Evidence under `temp/scene3d-particles-world/`: `predecessor.log`,
`empty-world-predecessor.log`, `qualified-code-hashes.json`,
`control-status.json`, `control-inventory.json`, `registry-refresh.json`,
`view-registry-refresh.log`, `asan-status.json`, `asan-instrumentation.json`,
`gate-status.json`, `lambda-results/test_summary.json`,
`radiant-results/test_summary.json`, `module-boundary-gate.log`,
`dimension-lint.log`, `document-links.json`, `qualification-receipt.json`
and `source-receipt.json`.

## M6 native CPU/GPU mesh-surface emission — 2026-10-31

**Outcome / owner:** emit area-weighted points and local face-normal velocity
from existing static triangle geometry. Reuse the source geometry decoder and
bounded ID lookup; keep random selection and GPU births on the device. Native
surface tables own copied triangles, independently of DOM/input/temporary pools
(**S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.1.1–D9.1.3 / D9.5.6**).

**Acceptance:** indexed/nonindexed/built-in surfaces produce points inside their
triangles with area-weighted frequencies and explicit winding-derived normals.
CPU/GPU local/world profiles preserve seeded channels and conservative bounds.
Compatible surface edits affect new births, retaining older device birth
recipes through context loss; invalid/over-budget edits preserve live state.
Replay reconstructs current authored geometry privately. Bound table size,
retained versions, total scene triangles and uploads; no ordinary-tick readback
or per-birth native allocation. Direct descriptions/queries/real View bridges
must expose the mechanism without package presets or editor UI.

**Finite profile / verification budget:** `shape="mesh"`, a `surface` geometry
ID and signed `normal-speed`; static box/plane/buffer sources from the shared
decoder, at most 4096 input faces, eight retained versions per emitter and 65536
retained faces per scene. Decode bounded streams; reject deformation, empty or
unrepresentable area distributions. Capture failing-before CPU/GPU admission;
focused sampling/statistics, edits/versions, bounds/lifecycle/replay, real View
and backend matrices, supported ASan and required serial milestone gates once
stable. Other requested M6 mechanisms and release qualification remain open.
Artifacts: `temp/scene3d-particles-surface/`.

**Implemented:** direct `shape="mesh"` descriptions select static source geometry
by `surface` ID, independently of the drawn particle mesh. Shared decoding now
admits an explicit index budget, and the bounded ID walker is promoted rather
than copied. Owned packed tables contain triangle coordinates, normalized local
area prefixes and winding-derived flat normals. CPU sampling and GPU fragment
sampling use dedicated keyed channels; signed `normal-speed` joins the ordinary
local initial velocity before local/world birth-frame handling.

Per-emitter version slots retain recipes while live births reference them.
Compatible source changes stage table/reference/budget admission before updating
owners. Unreferenced slots retire after publication; graphics recovery uploads
retained tables into the same bounded atlas layout. Device bounds include the
whole referenced surface and normal-speed envelope. Source epochs fence static
geometry replays as well as the existing world dependencies. Equivalent template
correspondence and private-candidate disposal preserve table ownership.

The maximum-table control exposed an initial upload-count error: a multirow
region was supplied one row's element count. `maximum-table-predecessor.log`
records the failure; the call now supplies all owned table elements, and the
4096-face device control passes. Region validation is unchanged.

**Qualification:** all **361/361** native Scene3D, **122/122** shared physics, **111/111**
forced/poisoned GC controls and seven particle View cases pass. Seven bridge
controls pass in each of six JS AST/MIR × Lambda interpreter/JIT/auto combinations.
Qualified component source/fixtures remain unchanged. Supported ASan CLI passes
**49/49** CPU surface and **49/49** GPU surface checks, plus **35/35** world CPU,
**35/35** world GPU, **35/35** collision and **38/38** earlier GPU checks. Coverage
includes 16384-slot storage, 4096 live births, 4096-face tables, eight retained
versions, expiry/reuse, copied samples, replay, graphics recovery and removal.
Twelve provider/particle/geometry/transfer objects are verified instrumented.
Stack-use-after-return checking is enabled; leak checking is disabled. Native
GTest, vendor and device shader instrumentation is not claimed.

The required Radiant aggregate passes with **8703 passed / 303 partial / zero
failed / two skipped from 9008**, in 531 seconds. This includes native Scene3D
**361/361**, DOM **165/165**, text **438/438**, UI **746/746**, page loads
**111/111**, snapshots **51/51**, View **264 passed / one skipped**, layout
**4975 passed / 299 partial** and rendering **207 passed / four partial / one
skipped**. The required Lambda aggregate records **8492/8493**: input
**2112/2112**, runtime **6380/6381**. Its sole failure remains phase-6 PDF image
width 91 against golden 90 on interpreter and JIT. All five boundary DSO targets
build; validation still rejects the same six Class-F imports (**140 against
baseline 165**). No assertions, goldens, tolerances, timeouts or exceptions are
relaxed. Dimension lint, document file links and diff checks pass.

Production and fixtures remain unchanged through the controls, supported ASan
and aggregates. Independent first/second/cross moment assertions for uniform
in-triangle sampling were added afterward; the current full native suite and
forced-GC sampling controls are refreshed separately. The aggregate predates
only that assertion strengthening, not a production or fixture change. Both
source manifests and the targeted refresh are retained with the evidence.

Remaining native M6 GPU
collision, noise, color/opacity/rotation/velocity curves, texture sheets,
billboards, trails and child queues retain their scope; broader native phases,
release qualification and deferred M13 remain requested. The full goal is active.

Evidence under `temp/scene3d-particles-surface/`: `predecessor.log`,
`maximum-table-predecessor.log`, `qualified-code-hashes.json`,
`qualified-code-hashes-before-moments.json`, `control-status.json`,
`control-inventory.json`, `post-aggregate-assertion-refresh.json`,
`asan-status.json`, `asan-instrumentation.json`, `gate-status.json`,
`lambda-results/test_summary.json`, `radiant-results/test_summary.json`,
`module-boundary-gate.log`, `dimension-lint.log`, `document-links.json`,
`qualification-receipt.json` and `source-receipt.json`.

## M6 native CPU/GPU rotation curves — 2026-10-31

Delivered component: three-axis, piecewise-linear rotation over normalized lifetime,
in radians with the existing Euler XYZ (`Rx * Ry * Rz`) convention. Reuse the
native animation sampler and compile the same bounded keys for GPU evaluation.
CPU instance matrices and GPU vertex/shadow fetches apply rotation inside the
frozen birth basis. Device poses retain rotation without ordinary-tick readback
or a computed CPU orientation mirror. Conservative bounds must include rotation.

Acceptance: asymmetric meshes visibly turn; independent three-axis numeric
samples agree within float tolerance; live curve edits preserve sequence, age
and motion; replay, affine world frames, templates and context recovery retain
orientation; malformed/duplicate/over-budget curves fail before publication.
Keep size curves compatible. Check samples, rendering/shadows and retained
allocations with focused native controls, then the required Radiant milestone
gate. Use the supported ASan CLI for the changed atlas/readback lifetime path.
Ownership and copied snapshot rules remain **S12.1.5v2 / D10.1.7 / D5.5.2 /
D6.3.3 / D9.5.6**; script packages remain M13. Other M6 mechanisms and the
full native roadmap remain open. Artifacts: `temp/scene3d-particles-rotation/`.

CPU instance transforms and the shared GPU visible/shadow path now apply the
rotation curve. Shared native curve intake/sampling also preserves size curves.
GPU poses use adjacent position/size and rotation texels, keeping six targets
and no ordinary-tick particle readback; device storage is now **256 bytes per
padded slot**. Explicit samples copy device rotation. Bounds enclose rotated
offset geometry and retain the committed rotation state while compatible edits
await their next fixed tick, including context recovery.

Qualification passes **378/378** native Scene3D, **122/122** physics, **128/128**
forced/poisoned-GC controls, **9/9** registered particle pages and **9 bridge
controls in all six** JS AST/MIR × Lambda interpreter/JIT/AUTO configurations.
The supported ASan CLI passes **eight flows**, including 16384 live particles,
16-key curves, motion edits, mesh-surface retention, replay and context recovery.
Twelve native objects have verified ASan memory instrumentation; leak checking
is disabled, and GTest/vendor/device-shader instrumentation is not claimed.
An older temporary world-flow expectation was updated from 224 to 256 bytes
per slot; its failed attempt is retained as `asan-stale-layout-*`.

The required Radiant baseline exits 0: **8722 passed / 303 partial / 0 failed /
2 skipped**, total **9027**, including **266 passed / 1 skipped** View cases.
Code remained fixed throughout qualification. Final logs and source/binary
receipts are under `temp/scene3d-particles-rotation/`.

Next native M6 component: GPU analytic collision. GPU depth collision, bounded
noise, color/opacity and velocity curves, texture sheets, billboards, trails
and bounded child-spawn queues remain open. Wider native phases, release
frame/peak-memory qualification and deferred M13 packages retain their scope.

Wrap-up at user request: work stops at the qualified rotation milestone. GPU
analytic collision received read-only investigation; no implementation was
started. The 30 qualified code/fixture files and four binaries still match the
qualification receipt, and `git diff --check` passes. Changes remain uncommitted.
The full proposal remains unfinished; continue with GPU analytic collision when
work resumes.

## M6 GPU analytic particle collision — 2026-11-02

Delivered component: explicit simulation-space half-planes and sphere volumes, swept
sphere bounce/slide, device-owned motion and bounded context-loss replay.
Retain **S12.1.5v2 / D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**. CPU scene
queries/contact events retain their existing authoritative profile. GPU visual
particles report stopped overlap/impact-limit states in copied samples; they
do not emit gameplay contacts. No M13 policy or editor UI is added.

Acceptance: independent plane/sphere impact positions and velocities, oblique
sphere and thin-wall sweeps, friction/slide/drag, multiple impacts, explicit stopped
states, local/world frames, compatible edits, seeded seek, context recovery,
slot reuse, peer-stage failure and finite history exhaustion. Native ticks
retain device motion without particle readback. A bounded native timestamp
journal reconstructs only the currently retained births on graphics recovery;
motion edits checkpoint through the existing explicit-edit path.

Verification budget: failing-before admission, focused numeric/render and
forced-GC cases, complete Scene3D suite and existing particle View consumers,
supported ASan CLI where available, then the required Radiant baseline once
stable. Check dimensions, local document links and diff whitespace. Release
frame-time/peak-memory qualification remains open; no performance claim follows
from this component. Artifacts: `temp/scene3d-particles-analytic/`.


**Implementation:** native collision intake shares CPU material admission and
owns at most eight normalized planes/spheres. GPU fixed-step passes sweep the
particle sphere against explicit static volumes, handle remaining time and
retain position/velocity on the device. Overlap and exhausted impact work stop
the visual slot with a copied diagnostic state; expiry/reset retains native
capacity ownership. Conservative center bounds use a speed norm because
reflection redirects motion between axes.

A per-slot native birth/checkpoint timestamp and a bounded immutable tick journal
reconstruct surviving device trajectories after context loss. The journal keeps
actual tick partitions, retires obsolete births, preserves compatible edits via
the existing explicit checkpoint path, and rejects 4096-tick exhaustion before
publication. It stores no computed CPU pose/velocity mirror. Samples expose
`collision_status`; emitter snapshots expose `gpu_history_ticks` and existing
resource/work counters. New capabilities identify the analytic and recovery
profiles independently of broader particle collision support.

The peer-rejection pixel control exposed an existing shared GPU defect:
speculative birth-frame uploads could remain visible after a later emitter
rejected the tick. The control fails with atlas restoration removed
(`atlas-before.log`); discarded stages now restore committed birth recipes
before another draw/query. Pose buffers, journal and native playback retain
the last complete particle phase. No dummy scene body or alternate renderer is
introduced.

**Focused qualification:** complete registered Scene3D **391/391**, forced/
poisoned-GC GPU and analytic bridge selection **45/45**, and registered particle
View cases **10/10** pass. The analytic bridge passes all six JS AST/MIR × Lambda
interpreter/JIT/auto combinations under forced/poisoned GC. Controls include
16384 slots, eight volumes, oblique world-space reflection, variable tick
partitions, stopped states, 4096-tick exhaustion, reused slots, compatible edits,
seeded seek, retained draw resources and context recovery.

The supported ASan CLI passes the 20-event live fixture and a nine-event
16384-slot recovery/reset flow. Six native scene/particle/graphics objects have
verified ASan memory instrumentation. Stack-use-after-return checking is enabled;
unsupported Apple leak detection is disabled. GTest, vendor and device-shader
instrumentation is not claimed. The first sanitizer build found obsolete
pre-relocation dependency files; only those generated objects/dependencies were
removed before the supported build succeeded. Dimension lint, 51 Scene3D-related
local document links and diff whitespace checks pass.

**Aggregate qualification limit:** the required Radiant gate exits 2 with
**8724 passed / 305 partial / 11 failed / two skipped from 9042** in 346 seconds.
Scene3D passes **391/391**, View **267 with one skip**, DOM **165/165**, text
**438/438**, page loads **111/111**, snapshots **51/51**, layout **4973 passed /
301 partial** and rendering **207 passed / four partial / one skip**. UI records
**735/746**; its eleven slide-editor cases complete their event assertions but
exit 133/134 during cleanup. The gate remains failed under **D9.4.5**.

`slide_sidebar_resize` repeats the abnormal exit in all three isolated runs.
The supported ASan reproducer identifies an earlier background compilation
use-after-free: `script_compilation_unit_id` (`runner.cpp:719`) reads a Script
freed by the AST-prebuild worker through `runtime_free_script`; the reader is a
satellite compilation job. These runtime sources are unchanged by this
component. This is a separate cache/runtime lifetime investigation under
**D8.3.5**, not evidence of a passing aggregate. No assertion, golden, timeout,
quota, tolerance or runner behavior was relaxed. The ten qualified code/fixture
hashes remain unchanged through native controls, ASan and the aggregate.

Wider M6 depth collision, bounded noise, color/opacity/velocity curves, texture sheets,
billboards, trails and bounded child-spawn queues remain open, together with
later native phases, release timing/memory qualification and deferred M13.

Receipts under `temp/scene3d-particles-analytic/`: `atlas-before.log`,
`native-final.log`, `native-final-results/test_summary.json`, `control-status.json`,
`forced-gc.json`, `particle-view.json`, `bridge-*.log`, `asan-status.json`,
`asan-*-result.json`, `asan-instrumentation.json`, `qualified-code-hashes.json`,
`radiant-gate.log`, `radiant-results/test_summary.json`,
`slide-isolated-status.json`, `slide-isolated-*.log`, `slide-asan.log`,
`dimension-lint.log` and `document-links.json`.

## Active goal: remaining Scene3D proposal — 2026-11-02

The user requested continued implementation as a goal. Preserve the native
M0–M12 then scripted M13 order, editor exclusions and the outstanding scopes
above. First close the reproducible runtime lifetime defect preventing the
required Radiant gate; then continue the remaining M6 particle mechanisms and
subsequent native milestones. Completion requires behavior and acceptance at
the owning layer under **D9.4.5**, not merely parsed descriptions.

### Qualification prerequisite: retained import identity

Hypothesis: native parameter/key analysis visits imported function bodies whose
`AstImportNode` belongs to a dependency. The current overlay helper scans only
the caller's direct imports, then falls back to a retired prebuild-worker
Script. Resolve nodes through the receiving runtime's live import closure,
keeping immutable templates and execution shells separate (**D8.3.5**).
Keep the direct-owner fast path and fail closed for an unresolved retained
import; preserve uncached and cross-language paths.

Acceptance: imported-key inference still returns the independent numerical
oracle; the previously failing slide fixture exits normally under supported
ASan; all eleven failed UI cases and relevant cache/native controls pass.
Verification budget: focused cache/slide controls and supported ASan first,
then required Lambda and Radiant gates at the stable prerequisite boundary.
No runtime scheduling, test assertions or timeout policy will be relaxed.
Artifacts: `temp/scene3d-import-lifetime/`.


**Root causes and implementation:** native key/parameter analysis can ask about
an import node owned by a transitive dependency. The shared overlay resolver now
keeps the direct-owner fast path, then searches the live receiving import cone
with pointer deduplication; it never substitutes a retired worker shell for a
missing retained import. Three native ownership controls cover direct/transitive
bindings, an uncached caller with cached dependencies, missing nodes, shared/
cyclic closure traversal, cross-language imports and uncached construction.
The existing prebuilt-import numeric test now exercises a called subscript key
without changing its expected result (**D8.3.5**).

After that repair, supported ASan gets through all slide assertions and finds a
second independent use-after-free: View batch reset drops the MVP realm capsule
before `free_document` resumes/cancels document-owned tasks. The activation's
saved realm slot then points at freed storage. View cleanup now tears the
document down before the batch reset, retaining realm/capsule owners through
cancellation and join (**S13.3.1v2 / D6.4.2**). Separate timing counters retain
JS, document and input-manager cost attribution.

The existing iframe/task fixture now dispatches a document-owned parked task
from JS before close. With the old cleanup order, supported ASan reports the
realm-slot use-after-free (`task-before.log`); with the new order all seven
events/four assertions pass and the process exits normally. No test failure,
timeout or expected-result policy is changed. Cache controls pass **17/17** and
the GC/native ownership executable passes **99/99** in the initial focused run.
Final slide/sanitizer and aggregate qualification follows below.


The initial Radiant aggregate confirms all **746/746** UI controls, including
the eleven prior slide failures, and **391/391** Scene3D controls. It retains
one `html5_kitchen_sink` page-load crash (**8734 passed / 305 partial / one
failed / two skipped**). Three isolated kitchen-sink repeats exit normally;
the crash report identifies a document registry accessed by late listener-pin
release, so the aggregate is not classified as passing.

**Listener retirement:** document cleanup invalidated wrappers but could leave
native listener pins in a longer-lived realm. `dom_events_release_document`
now retires only that document's records through the existing target-release
helper before its arena/registry is destroyed (**D5.5.2 / D6.3.3**). The native
control verifies pin removal/idempotence and preserves another document's
callbacks. The supported ASan kitchen-sink load exits normally. Final source
qualification restarts at this ownership boundary; no budget, expected result
or failure assertion is relaxed.

The required Lambda gate records input **2112/2112** and runtime **6389/6390**.
The sole mismatch is `proc_mir_mvp_roots`: after assigning a new subnormal float
to `a`, immutable alias `b` compares incorrectly. It repeats in all three
interpreter/AUTO controls and passes all three JIT controls. This import-free
scalar-storage case remains a separate **D6.2.1 / D6.3.4** qualification limit;
its expected result is retained. The ASan task/realm fixture passes every JS
AST/MIR × Lambda interpreter/JIT/auto combination with every-allocation GC and
freed-memory poisoning. Updated receipts will record the final DOM-listener
source generation separately.


**Prerequisite completion:** the final Radiant aggregate for the saved
`qualified-final-hashes.json` source generation records **8736 passed / 305
partial / zero failed / two skipped**, including Scene3D **392/392**, UI
**746/746**, DOM **165/165**, and page loads **111/111**. Supported ASan exits
normally for the parked-task fixture (seven events/four assertions), slide
resize (68 events/31 assertions) and kitchen-sink load. The forced-GC slide
attempt did not produce a result within the 180-second direct-run budget;
normal-GC ASan passes. The separate six-way forced/poisoned-GC ASan task matrix
is retained as earlier evidence; the final task also passes forced GC.

The final Lambda aggregate records input **2112/2112** and runtime
**6384/6390**. Four HTTP failures explicitly report sandbox-denied loopback
binds and pass **4/4** with loopback access. The chart JIT control times out in
the aggregate but passes its unchanged isolated control. The reproducible
subnormal alias mismatch remains open. These focused recoveries do not rewrite
the failed aggregate as passing. Module-boundary qualification still reports
six deferred imports outside this delta, with actual **140** versus baseline
**165**; its allowlist is unchanged. Raw logs and all result generations remain
under `temp/scene3d-import-lifetime/`. No formal ruling changed.

## M6 bounded seeded particle noise — 2026-11-02

**Outcome:** add simulation-space, per-particle smooth temporal value-noise
acceleration to the native CPU/GPU emitter kernels. This completes the bounded
noise part of M6; spatial/curl fields are outside this component. Script presets
and effect policy remain M13. Fixed-step service ordering, native ownership and
explicit copied queries retain **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**.

**Mechanism:** one optional `particle-noise` child supplies nonnegative
three-axis `strength` (acceleration envelope) and `frequency` (lattice intervals
per particle-age second). Seed/spawn-sequence/interval/axis keys reuse the shared
SplitMix folding; cubic smoothstep interpolates two signed draws per axis.
Sample once at the start of each fixed update and hold that acceleration
through the existing analytical drag integral and collision remainder. Noise
uses the selected simulation axes, so world-space births do not rotate it with
later emitter movement. Bounds include the acceleration envelope.

**Admission and lifetime:** strength components are finite in [0,1000000];
frequency is finite in [0,1024], and frequency times every retained or newly
admitted maximum lifetime is at most 65535. Frequency zero gives a constant
per-particle draw. CPU/GPU noise draws use the same top 24 key bits; float age,
interpolation and integration differences remain documented. Compatible noise
edits preserve current motion and take effect on the next tick. GPU edits use
the existing explicit checkpoint path; ordinary updates perform no readback.
Noise-only GPU motion shares the bounded 4096-tick reconstruction journal used
by analytic collision; no second history or CPU motion mirror is introduced.

**Acceptance:** zero-frequency motion matches an independent constant-
acceleration/drag oracle; temporal noise stays within its per-axis envelope,
changes by sequence/seed and agrees between CPU/GPU within float tolerance.
Local/world motion, compatible add/edit/remove, seek, template correspondence,
context loss and analytic/scene collision preserve their contracts. Malformed
or duplicate fields and retained-lifetime domain overflow reject without
replacing live state. Noise-only history exhaustion preserves the last
complete tick; recycled/expired slots prune history. A live View fixture copies
samples/capabilities through the JS/Lambda bridge and survives context loss.

**Verification budget:** failing-before native admission control, focused
CPU/GPU numerical/lifecycle/renderer/bridge controls, relevant particle neighbors,
forced-GC bridge and supported ASan live control; then the required Radiant gate,
integer-cast lint and local document-link/diff checks. The earlier runtime/DOM
prerequisite retains its separate Lambda and boundary receipts. Artifacts:
`temp/scene3d-particles-noise/`.


**Implementation and focused evidence:** native descriptions now admit the
bounded noise child and validate both new and retained lifetimes before any
checkpoint/publication. CPU motion samples keyed acceleration through the
existing free/collision integrators. GPU noise uses the same keyed fold, float
fragment passes and existing birth/checkpoint/timestamp journal as analytic
collision; enabled noise selects incremental device integration even without
volumes. The renderer admits the control alongside geometry/material intake,
and conservative bounds include its acceleration envelope. Capability
`particles_noise` reports this finite profile (**D10.1.7 / D5.5.2 / D6.3.3**).

Both constant-acceleration controls fail on the prior implementation's emitter
admission (`before.log`) and pass after the kernel changes. The **22/22**
focused controls cover frozen constant/temporal numeric oracles, CPU/GPU
agreement through a second target row at maximum admitted frequency, variable
fixed-step recovery, local/world axes, continuous add/edit/remove, templates,
visible instances, scene/analytic collision and noise-only history exhaustion/
pruning. The prior analytic history controls share the same harness while
retaining their original parameters. No ordinary tick readback is observed.

The copied bridge passes all **six** JS AST/MIR × Lambda interpreter/JIT/AUTO
combinations under every-allocation GC and freed-memory poisoning. Supported
ASan also passes the new **13-event** live View fixture through copied-sample
mutation, graphics loss and authored seek, with forced/poisoned GC. Integer-cast
lint, all **246** local file links in the four updated documents and diff
whitespace checks pass. Source receipts are saved in
`temp/scene3d-particles-noise/qualified-code-hashes.json`; final required Radiant
aggregate results follow below. Release frame/peak-memory qualification and the
wider M6/M0–M12/M13 scopes remain open.


**Milestone qualification:** the required Radiant baseline for the saved noise
source generation exits successfully: **8756 passed / 305 partial / zero
failed / two skipped** across 9063 controls. Native Scene3D passes **411/411**,
UI **746/746**, DOM **165/165**, and live View **268 passed / one skipped**;
the new noise page case passes in that aggregate. Saved source hashes still
match after qualification. The bounded native noise component is complete;
this does not close M6 or the full active goal. The prerequisite's failed
Lambda/boundary receipts and isolated recoveries remain documented above;
they are not rewritten as green results.

**Continue the active goal:** next deliver native particle color/opacity
curves and their required presentation path, reusing shared curve sampling
and instance/shader data. The current particle path deliberately rejects
transparent meshes, while ordinary transparent instances split for global
back-to-front ordering; account for that renderer dependency before admitting
opacity. GPU poses must remain device-owned without an ordinary-tick sorting
readback. Velocity curves, texture sheets, billboards, ribbon trails and
bounded child-spawn queues remain M6; depth collision follows the shared native
depth contract. Retain the earlier M1–M5 extensions, M7–M12, release frame/
peak-memory qualification and deferred M13 package scope. Editor UI remains
excluded. No formal ruling or expected-result policy changed.


## M6 native particle color, opacity and depth ordering — 2026-11-02

**Outcome:** CPU/GPU color and opacity over-life curves reach copied samples,
visible meshes and alpha-tested shadows. Transparent particle meshes sort
back-to-front by their simulated centers inside each emitter, with stable slot
order at equal depth. GPU poses stay on-device. Cross-emitter/intersecting-mesh
ordering remains the renderer's existing draw-record ordering, an explicit
profile limit rather than a promise of per-fragment order independence.
Native kernels and storage retain **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**;
presets and effect policy remain M13.

**Owning paths:** extend the shared bounded curve reader/sampler for RGB
linear-light multipliers and scalar opacity in [0,1], defaulting to white/one.
GPU pose targets gain one RGBA color texel per slot. CPU simulation retains
real native matrices/colors, uploaded to a retained float palette for vertex
fetch. One shared GLSL bitonic index sorter reads either pose representation
and writes two bounded float targets, sorting only presentation indices.
Sort runs per visible transparent emitter/view without particle readback,
allocation per frame or changing simulation order. Opaque/masked/transparent
material semantics continue through the existing renderer; explicitly opaque
materials ignore opacity and mask materials use the shared cutoff path.

**Acceptance:** independent curve values and source-over pixel oracles agree
for CPU/GPU; two differently aged colored particles render in depth order and
change ordering with the camera. Opaque/masked paths, alpha-tested shadows,
local/world bases, motion continuity, pause, edits, templates, authored replay,
context loss, padded/second/maximum rows and resource bounds retain their
contracts. Malformed/duplicate/out-of-range keys reject without replacing live
state. Rejected particle phases cannot expose speculative colors. Copied bridge
samples/capabilities survive forced GC and live View recovery.

**Verification budget:** failing-before native admission first; focused
numerical/pixel/order/material/lifecycle/resource/bridge checks, particle and
shared renderer neighbors, supported ASan and forced-GC bridge; then required
Radiant baseline, integer-cast lint, local links and diff checks. Artifacts:
`temp/scene3d-particles-color/`. Broader release performance and the rest of the
active native/package goal remain requested work.


**Implementation:** one table now defines the four curve kinds' defaults,
components and domains; parsing, duplicate checks, comparison and GPU table
upload share that shape. CPU ticks sample native RGBA beside motion, and GPU
poses store a third RGBA texel. Copied `color` arrays own their values before
material factors. Opacity admission selects the existing transparent path,
while opaque/mask factors and shadow cutoffs retain their material contract.
Source-edit curves publish at the next successful tick without a motion
checkpoint (**D10.1.7 / D5.5.2 / D6.3.3**).

CPU rendering uploads a preallocated matrix/RGBA palette; GPU rendering borrows
the committed device pose. Both use a shared bitonic index network inside each
emitter. Each projection preallocates its two padded index targets and instance
index stream. A physical slot and draw ordinal share the reserved attribute,
so ordering does not require an extra vertex input; the initial
`gl_InstanceID` version exceeded this driver's sixteen-input mesh budget.
The built-in sorter belongs to the scene context and does not consume authored
shader quota or alter authored shader counters. Ordinary frame storage is
retained, and native `particle_sort_passes` exposes work. At capacity 16384,
the maximum control verifies 106 ordering passes per view and stable resource
counts/bytes across updates and recovery. GPU update targets now use **288**
bytes per padded slot; existing resource oracles use the shared layout-derived
constant. No ordinary particle readback or CPU GPU-motion mirror is added.

**Focused evidence:** both original color/opacity controls fail emitter
admission on the prior implementation (`before.log`). The final native controls
pass **25/25**: numerical samples, linear source-over/sRGB pixels, camera
reversal, padded rows, opaque and masked coverage, motionless masked-shadow
invalidation, continuous edits, templates/replay/recovery, malformed/duplicate
admission, maximum storage, copied bridges and rejected-stage color isolation.
The full sixteen-key second-row controls include RGB/opacity tables. Earlier
rotation/noise neighbors pass **36/36** before the final focused refresh.

Both copied bridge tests pass all **six** JS AST/MIR × Lambda interpreter/JIT/
AUTO configurations under every-allocation GC and freed-memory poisoning.
Supported ASan passes the **18-event** CPU/GPU live View flow and a separate
**10-event** maximum-capacity CPU-palette/GPU-pose/order flow, including context
loss, authored seek and truncated copied snapshots, with forced/poisoned GC.
The final native sorter-owner generation is rechecked separately in
`asan-final-status.json`. Integer-cast lint, diff checks and **248** local file
links in the four updated documents pass. Source hashes are retained under
`temp/scene3d-particles-color/qualified-code-hashes.json`. Final required
Radiant aggregate results follow; the earlier Lambda and module-boundary
qualification limits remain documented above.


**Milestone qualification:** the final required Radiant aggregate exits
successfully with **8779 passed / 305 partial / zero failed / two skipped**
across 9086 controls. Native Scene3D passes **433/433**, UI **746/746**, DOM
**165/165**, and live View **269 passed / one skipped**; the new combined
CPU/GPU color/opacity page passes in that aggregate. Final source hashes still
match. This bounded color/opacity and per-emitter depth-ordering component is
complete under **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**; M6 and the full goal
remain active. The inherited Lambda scalar-alias mismatch, sandbox/isolated
control receipts and six module-boundary imports remain qualification limits
of the larger goal; no failed gate is relabeled as passing.

**Next native M6 component:** texture-sheet presentation, then the remaining
velocity curves, billboards, trails and bounded child-spawn queues. Reuse the
existing material UV/texture handling, fixed particle age and explicit seed/
sequence ownership; preserve device-owned GPU state and ordinary-tick no-
readback behavior. GPU depth collision follows the shared M9 depth contract.
The earlier M1–M5 extensions, M7–M12, release frame/peak-memory qualification
and deferred M13 packages retain their requested scope. Editor UI remains
excluded. No formal ruling or expected-result policy changed.


## M6 native particle texture sheets — 2026-11-02

**Outcome:** CPU/GPU mesh particles select atlas frames from fixed particle age
without changing simulation order or reading device poses each tick. One
`particle-sheet` child supplies a top-left row-major grid (1–256 columns/rows,
at most 65536 cells), an admitted `first`/`count` range, `loop`, keyed
`random-start` and optional cell-relative `inset` in [0,.5). Default lifetime
mode uses `cycles` (default one); FPS mode uses `fps` (default ten). Modes and
rate attributes are explicit and mutually exclusive. Rates are finite in
[0,1024], with at most 16777215 float-domain frame advances per admitted or
retained lifetime. Zero rate holds the first/keyed frame. Random starts reuse
the seed/attempted-sequence/channel fold with top-24-bit draws on both backends.

**Owning paths:** add bounded native sheet admission and CPU/GPU frame sampling
to the existing particle pose kernels. GPU rotation's unused fourth component
holds the exact frame integer; CPU rendering packs it in a copied affine
matrix's unused bottom-row lane and restores that lane before transformation.
No pose texture grows. The common material UV helper applies atlas selection
after UV-set/material transformation for both visible and alpha-tested shadow
passes. An authored inset/gutter controls filtering bleed; automatic mip/tile
isolation and cross-frame blending are outside this component. Compatible edits
publish the new frame/grid on the next successful tick, without motion
checkpointing; replay, templates and context recovery preserve **D10.1.7 /
D5.5.2 / D6.3.3 / D9.5.6**.

**Acceptance:** an independent 2×2 color atlas visits its exact expected cells
on CPU/GPU; lifetime/FPS, subranges, clamp/loop and seeded offsets agree with
numeric controls. UV1/transforms, masked shadows, transparency ordering and
affine/world poses retain their contracts. Edits, detach/template/replay,
context loss and rejected phases preserve committed frame/grid and motion.
Duplicate/malformed ranges and retained-lifetime rate overflow reject before
publication. Copied samples expose numeric frame plus committed grid/inset;
second/maximum storage rows retain bounds and zero ordinary readback.

**Verification budget:** failing-before admission, focused numeric/pixel/
material/lifecycle/quota/bridge and relevant particle neighbors; forced-GC
bridge matrix and supported ASan live/maximum flow; then required Radiant
baseline, integer-cast lint, links and diff checks. Native texture sheets remain
separate from M13 presets/builders/effect policy. Artifacts:
`temp/scene3d-particles-sheet/`. All wider active goal scope stays intact.

**Implementation:** the native description admits one bounded sheet and checks
both authored and retained lifetimes before phase preparation. One shared
top-24-bit keyed draw supplies random offsets without depending on capacity
or dropped births. CPU frame sampling uses the GPU float phase domain; the
static/single-cell path preserves legacy CPU sub-float lifetimes. Copied native
samples expose integer `frame`, while emitter `sheet_grid` owns the committed
columns, rows and inset. Compatible edits are separate from motion checkpoints
and publish only after every emitter admits the tick (**D10.1.7 / D5.5.2 /
D6.3.3**).

CPU rendering reuses its five-texel matrix/color palette, carrying frame in a
spare affine component restored before vertex transformation. GPU poses carry
frame in rotation's fourth component, so the 288-byte padded-slot target cost
does not grow. Native CPU storage adds four bytes per capacity slot. Both
visible and masked-shadow fragments reuse material UV selection/transformation
before top-left atlas mapping. The shared particle define helper keeps both
shader paths consistent; committed grid and CPU frames enter shadow cache
identity so a stationary particle can change alpha coverage. Context recovery
uses committed controls, including after a rejected speculative phase
(**D5.5.2 / D9.5.6**).

**Focused evidence:** two original admission/pixel controls fail against the
preceding implementation (`before.log`). Final focused controls pass **27/27**,
including the existing rejected-peer control. Independent atlas pixels visit
red, green, blue and white on both backends. Numeric controls cover lifetime/
FPS rates, clamp/loop, subranges, fixed seed/sequence offsets and dropped/recycled
storage. UV1 and material-transform order, authored filtering inset, changing
masked-shadow coverage, transparent order, affine world births, equivalent
templates, source edits, replay and context loss retain their contracts.
Maximum frame 65535 and capacity 16384 controls include padded/second rows,
stable resources and zero ordinary particle readback. Invalid grids, rates,
mutually exclusive attributes, duplicate sheets and incompatible retained
lifetimes reject without publishing state.

Both copied bridge controls pass **six** JS AST/MIR × Lambda interpreter/JIT/
AUTO configurations under every-allocation GC and freed-memory poisoning
(`bridge-matrix-status.json`). Supported ASan passes the **24-event** CPU/GPU
live View atlas flow and the separate **10-event** maximum-capacity CPU/GPU
flow, including explicit samples, authored replay and graphics recovery, under
forced/poisoned GC (`asan-status.json`). Integer-cast lint passes. Source hashes
are recorded in `qualified-code-hashes.json`; the final Radiant milestone
receipt follows below. Earlier Lambda and module-boundary limits remain open.

**Milestone qualification:** the required Radiant aggregate exits successfully
with **8806 passed / 305 partial / zero failed / two skipped** across 9113
controls. Native Scene3D passes **459/459**, UI **746/746**, DOM **165/165**,
and live View **270 passed / one skipped**. The registered atlas flow passes
in that aggregate. Source hashes remain unchanged after the gate; integer-cast
lint, all **252** local document file links and diff checks pass. This bounded
texture-sheet component is complete under **D10.1.7 / D5.5.2 / D6.3.3 /
D9.5.6**; M6 and the full requested goal remain active.

**Next native component:** velocity-over-life curves using the existing shared
bounded tables and native integration/collision paths. Qualify the velocity
driver, motion continuity, world axes, drag/gravity/collision interaction,
curve edits, conservative bounds, replay/context reconstruction and copied
samples on CPU/GPU without ordinary device readback. Billboard presentation,
bounded trails and child-spawn queues follow; GPU depth collision depends on
the shared M9 depth contract. Earlier M1–M5 extensions, M7–M12, release
frame/peak-memory qualification and deferred M13 packages remain requested.
The inherited Lambda scalar-alias mismatch and six module-boundary imports
retain their recorded qualification limits. Editor UI remains excluded; no
formal ruling, golden or failure policy changed.

## M6 native particle velocity curves — 2026-11-02

**Outcome:** one optional `particle-velocity-curve` uses the existing 2–16-key
linear vector table, with simulation-space velocity offsets in [-1000000,
1000000] per axis and default zero. Native dynamic velocity continues under
gravity/noise and drag; each fixed update holds the curve's starting-age offset
through position integration and collision remainder. Copied velocity is the
dynamic velocity plus the committed current-age offset. World-space offsets
use world axes, independently of frozen birth bases. Compatible curve edits
apply on the next successful tick without changing existing dynamic motion.

**Owning paths:** extend the common curve table and native free/collision
integrator. Store dynamic velocity separately from authored transport so curves
do not accumulate or repeatedly override bounce impulses. GPU velocity targets
retain dynamic velocity; copied queries add the committed curve value. Nonzero
GPU transport uses the existing 4096-tick native history/recovery path; curve
edits checkpoint dynamic device motion once. No ordinary-tick device readback,
computed CPU GPU-motion mirror or target-size increase is admitted. Update
bounds include the offset envelope and collision redirection. Preserve
**D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**; M13 builders/policy stay deferred.

**Acceptance:** independent numeric and visible controls on both backends,
piecewise/rate-independent key sampling, drag/gravity/noise and bounce/slide
interaction, local/world axes, edits/removal, birth/template/replay/recovery,
retained state after rejected phases, malformed/duplicate tables, second/
maximum rows, copied bridge/capability and zero ordinary readback. Verify
finite native budgets and legacy zero-curve behavior.

**Verification budget:** failing-before admission, focused integration/pixel/
collision/lifecycle/bounds/bridge controls and relevant existing particle
neighbors; six forced-GC JS/Lambda bridge modes and supported ASan live/maximum
flows; then required Radiant aggregate, dimension lint, links and diff checks.
Artifacts: `temp/scene3d-particles-velocity/`. The full native/package goal
and its earlier qualification limits remain active.

**Implementation:** the fifth curve kind reuses bounded table admission,
duplicate checks, CPU linear sampling and GPU uniform upload. Native records
retain dynamic velocity independently of the committed combined sample. Free
motion integrates that dynamic velocity under gravity/noise/drag and adds the
fixed update's authored transport. CPU/GPU collision integration sees combined
velocity while preserving transport through post-impact substeps; resting
contacts project inward transport beside acceleration. Bounce/slide impulses
remain in dynamic velocity. Local/world offsets use simulation axes rather than
the affine birth basis (**D10.1.7 / D5.5.2 / D6.3.3**).

GPU velocity targets retain dynamic velocity, so explicit curve/gravity/noise
checkpoints preserve native motion without subtracting an authored offset.
Explicit copied queries combine committed curve samples through the shared
native sampler. Nonzero curves reuse bounded native history and reconstruct
the actual tick partition on graphics recovery; zero curves keep the existing
analytical path. The 288-byte padded-slot update target cost is unchanged.
Native record storage and history costs remain visible in `storage_bytes`.

**Bounds refinement:** a 4096-tick constant-transport View control admitted its
live particle and then failed the advertised high bound (three assertions
passed, one failed). The device accumulates float additions, whereas the native
envelope used a single-evaluation rounding allowance. Stateful transport now
uses a `gamma_n` allowance from the retained update count and the existing
per-update rounding budget. The curve envelope and total variation continue
to bound collision redirection. Both signs receive native long-run/recovery
controls. The earlier aggregate covers the pre-refinement generation; final
qualification must use the rebuilt source. This root-cause finding justifies
fresh focused/ASan/aggregate qualification for the changed source. The later
shared-predicate extension is justified by the independently failing noise
control below.

**Focused evidence:** both original gravity/drag controls fail admission on the
preceding implementation (`before.log`). Final focused checks pass **37/37**:
35 new velocity/shared-roundoff controls and two variable-tick recovery neighbors. Numeric
values include an independent analytical dynamic-velocity oracle and explicit
left-sampled piecewise transport totals. Pixels, local/world axes, compatible
edits/removal, replay/templates, retained bounce/slide impulses (including
sliding under drag), noise, copied snapshots, sixteen-key/second rows and
16384-slot rendering all pass. GPU history exhaustion rejects publication;
recycled slots prune history. Pending curve edits survive rejected peer stages
without publishing speculative motion or controls. Both signs of the long-run
roundoff case remain inside native bounds and recover identical device poses.

The final bridge passes **six** JS AST/MIR × Lambda interpreter/JIT/AUTO
configurations under every-allocation GC and freed-memory poisoning. Supported
ASan (`detect_leaks=0`, stack-use-after-return enabled) passes the **28-event**
CPU/GPU live flow, **10-event** maximum-capacity flow and **four-event**
long-run transport bound control and a separate **four-event** existing-noise
bound control under forced/poisoned GC (`asan-shared-status.json`).
Both long-run View controls change from three passing assertions/one failure
before the fix to **4/4** passing. Dimension lint, **256** local document links and diff
checks pass; final source hashes are retained in `qualified-code-hashes.json`.
The module-boundary check still rejects the same six standing Class-F imports
(actual 140, baseline 165); this component adds no such import and changes no
exception. The final required Radiant receipt follows below.

**Intermediate qualification:** the velocity-only refinement passes the required
aggregate with **8840 passed / 305 partial / zero failed / two skipped** across
9147 controls (native Scene3D **492/492**). Final review also reproduces the
same long-run defect in the existing noise backend (three assertions passed,
one failed). The common stateful-kernel predicate now owns the padding decision
for noise, analytic collision and transport; the original helper is promoted
rather than copied. Native controls cover all three paths. This broader shared
fix requires final source qualification below; the intermediate receipt is
retained separately.

**Milestone qualification:** the final shared implementation passes the required
Radiant aggregate with **8842 passed / 305 partial / zero failed / two skipped**
across 9149 controls. Native Scene3D passes **494/494**, UI **746/746**, DOM
**165/165**, and live View **271 passed / one skipped**, including the registered
velocity flow. Final focused controls pass **37/37**; all four supported ASan
flows and six forced-GC bridge configurations pass on this generation. Code/
fixture hashes remain unchanged after the aggregate, and dimension lint,
**256** local document file links and diff checks pass. This bounded native
velocity-curve component and shared stateful-bound repair are complete under
**D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**. Earlier intermediate receipts are
retained separately; the Lambda and module-boundary limits stay open.

**Next native M6 component:** billboard presentation, reusing existing camera/
sprite geometry, native particle poses and material UV/atlas handling. CPU/GPU
draws must fetch committed position, color and frame before any drawable shader
early return; preserve fixed simulation state while the camera changes.
Qualify orientation/roll, local/world scale, visible and masked coverage,
transparent ordering, bounds, edits/templates/replay and graphics recovery
without ordinary device readback. Bounded trails and child-spawn queues follow;
GPU depth collision depends on the shared M9 depth contract. The earlier M1–M5
extensions, M7–M12, release frame/peak-memory qualification and deferred M13
packages retain their requested scope. The inherited Lambda scalar-alias
mismatch and six module-boundary imports remain qualification limits. Editor
UI remains excluded. No formal ruling, golden or failure policy changed; the
full goal stays active.

## M6 native CPU/GPU billboard particles — 2026-11-02

**Outcome:** `presentation="billboard"` renders planar particle geometry in the
current camera plane on both backends; omitted/`mesh` preserves ordinary mesh
presentation. Native positions, ages, sequences, velocities and collision
radii do not change when the camera moves or presentation switches. Billboard
dimensions use unsigned inherited X/Y axis lengths and sampled particle size;
the committed rotation curve's Z component gives in-plane roll. X/Y rotations
remain observable simulation samples but do not tilt a billboard. Ordinary
UV0/UV1, atlas, color/opacity, opaque/mask/blend, sorting and fog remain shared.

**Owning paths:** admit the presentation flag natively, retain CPU scale/roll
beside matrix-order presentation data, and pack it into restored affine lanes
of the existing five-texel palette. GPU draws read the retained birth basis and
committed pose before drawable branching. Shared camera-basis code builds the
billboard world matrix without rewriting geometry or querying GPU motion.
Camera-independent spheres enclose rotated camera-facing geometry; masked
shadows use the viewing camera's orientation and invalidate when that camera
changes. Device update storage stays 288 bytes per padded slot. Preserve
**D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**; presets/policy remain M13.

**Acceptance:** CPU/GPU facing pixels with orthographic/perspective/rotated and
transformed cameras; roll and nonuniform/mirrored local/world scales; copied
presentation with untouched simulation; UV/atlas/color/opacity/order and
masked shadows; conservative off-axis bounds; compatible edits, templates,
replay/recovery, padded/maximum storage and malformed admission. No ordinary
particle readback, camera-triggered simulation step or per-frame resource
growth. Planar geometry is the billboard surface; volumetric mesh orientation
remains mesh presentation.

**Verification budget:** failing-before native pixel/admission controls,
focused renderer/material/bounds/lifecycle/storage and shared sprite neighbors,
six forced-GC bridge modes and supported ASan live/maximum flows; then required
Radiant aggregate, dimension lint, local links and diff checks. Artifacts:
`temp/scene3d-particles-billboard/`. Earlier native extensions, M7–M12, release
qualification and deferred M13 retain the full active goal scope and limits.

**Implementation:** native admission accepts `mesh`/`billboard` and keeps
presentation edits separate from restart and GPU checkpoint predicates. CPU
publication retains unrotated birth-axis lengths and committed Z roll beside
matrix-order color/frame data. The renderer packs scale/roll into the remaining
affine palette lanes and restores all four components before matrix use.
GPU draws compose their existing birth/rotation/size data into the same world-
matrix path before branching to drawable code. Camera-facing matrices replace
orientation with the shared view basis while preserving center, unsigned
dimensions, roll and all common material/UV code. Planar geometry validation
also runs during retained palette refresh (**D10.1.7 / D5.5.2 / D6.3.3**).

Camera-independent world spheres replace ordinary transformed-mesh boxes for
derived billboard bounds; they cover rolled nonuniform local scales and frozen
affine world births. The GPU bound derives its birth-scale enclosure from
retained native metadata, with no computed motion mirror or readback. CPU
native scale/roll storage adds **12 bytes per capacity slot**; the retained
five-texel rendering palette and 288-byte padded GPU update targets do not grow.

**Shadow cause and repair:** camera-only edits previously bypassed the shadow
stage unless directional cascades were active. Adding a camera-dependent cache
key alone could not refresh billboard casters. The caller now visits the
existing keyed shadow stage for camera-facing casters; that stage uses the
viewing camera's orientation and includes it in their key. Repeated unchanged
views retain their maps. CPU scale/roll also enters shadow cache identity.
Masked-shadow controls independently compare cached camera edits with fresh
context reconstruction (**D5.5.2 / D9.5.6**).

**Focused evidence:** the two original CPU/GPU controls fail facing pixels on
the preceding implementation (`before.log`). Final controls pass **74/74**:
30 new billboard/shared-camera cases and 44 renderer neighbors. Orthographic/
perspective facing, normalized transformed camera parents, local/world mirrored
and nonuniform scale, ignored X/Y tilt with preserved Z roll, off-axis frustum
edges, immediate paused switches retaining moving state, UV1/material atlas
mapping, transparent order, masked-shadow invalidation, template/replay/context
retention and malformed presentation/geometry all pass. The second-row control
keeps 129 earlier particles transparent and renders only the rolled atlas
particle in physical/palette row two. Maximum storage reaches 16384 particles
with retained sorting resources and zero ordinary particle readback.

Copied bridge controls pass all **six** JS AST/MIR × Lambda interpreter/JIT/
AUTO combinations with every-allocation GC and freed-memory poisoning.
Supported ASan (`detect_leaks=0`, stack-use-after-return enabled) passes the
**26-event** CPU/GPU live flow and **10-event** maximum-capacity atlas/order
flow under forced/poisoned GC (`asan-status.json`). Dimension lint and diff
checks pass. Code/fixture hashes are saved in `qualified-code-hashes.json`;
local-link and final required Radiant receipts follow. Earlier Lambda and
module-boundary qualification limits remain open.

**Milestone qualification:** the required Radiant aggregate passes with
**8873 passed / 305 partial / zero failed / two skipped** across 9180 controls.
Native Scene3D passes **524/524**, UI **746/746**, DOM **165/165**, and live
View **272 passed / one skipped**, including the registered billboard flow.
The 74 focused controls, both supported ASan flows and all six forced-GC bridge
configurations pass. Final code/fixture hashes remain unchanged after the gate;
dimension lint, **260** local document file links and diff checks pass.
Module-boundary validation still rejects the same six standing Class-F imports
(actual 140, baseline 165); the normal CLI remains unchanged by that check.
The inherited Lambda scalar-alias mismatch stays open. This bounded native
CPU/GPU billboard component is complete under **D10.1.7 / D5.5.2 / D6.3.3 /
D9.5.6**, with those wider qualification limits preserved.

**Next native M6 component:** bounded ribbon-trail storage, sampling and
rendering on CPU/GPU. Reuse emitter slots, fixed phase/age ownership, shared
ribbon/material/camera code and float-target kernels; make segment/work/memory
bounds explicit, preserve phase rejection and context/replay reconstruction,
and retain device-owned GPU poses without ordinary readback. Native bounded
child-spawn queues follow; sub-emitter rules/presets remain M13. GPU depth
collision follows the shared M9 depth contract. Earlier M1–M5 extensions,
M7–M12, release frame/peak-memory qualification and deferred M13 packages
retain the requested full scope. Editor UI stays excluded. No formal ruling,
golden or failure policy changed; the full goal remains active.

## M6 bounded native CPU/GPU ribbon trails — 2026-11-02

**Outcome:** one optional `particle-trail` retains a bounded position ring per
live particle and draws camera-facing ribbon segments on CPU/GPU. `segments`
is 1–63 (default 16), `lifetime` is a positive finite visible time window up to
1000000 seconds (default .5), `width` is positive simulation-space width up to
1000000 (default .05), and `fade` defaults true. Sampling occurs once after each
successful fixed update, including an age-zero birth sample. Relative sample
ages avoid a long-running global float clock. Tails end on death/recycling;
zero-size living heads can keep visible trails. Head physics remains unchanged.

**Owning paths:** stable physical slots share the existing ownership allocator.
CPU rings stage in native buffers; GPU rings update in fragment passes from
candidate device poses, then publish only with the whole particle phase.
Reuse the ribbon clip/width/UV expansion and material/atlas/color paths rather
than another line renderer. Trail draw order uses particle centers; arbitrary
segment intersections retain the existing transparency limitations. Trails are
visual ribbons without shadow casting; heads retain their material contract.

**Lifetime and budgets:** at most 64 samples per trail and 1048576 padded point
slots per scene. Segment-count changes reset only derived trail history;
width/window/fade edits retain it. GPU context recovery replays bounded native
tick partitions, keeping only the required ring window for analytical motion.
Explicit motion-edit checkpoints also copy trail anchors; ordinary updates and
rendering do no particle readback or computed CPU GPU-motion mirroring. New
`particle_trail` copies one particle's bounded history through the host boundary.
Preserve **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**. Effect/preset/retired-tail
composition remains M13; the full native roadmap stays requested.

**Acceptance:** independent straight/curved motion samples and ribbon pixels;
relative ages/time-window clipping, fade, local/world axes, zero-size heads,
drop/recycle/expiry, collisions, width/camera/material/atlas/order, source edits,
rejected phases, replay/templates and context loss; padded/maximum storage,
budget rejection, copied query ownership and zero ordinary GPU readback.

**Verification budget:** failing-before admission, focused native storage/
kernel/render/lifecycle/quota controls and relevant particle/ribbon neighbors;
six forced-GC JS/Lambda bridge modes and supported ASan live/maximum flows;
then required Radiant aggregate, applicable core/boundary gates, dimension lint,
local links and diff checks. Artifacts: `temp/scene3d-particles-trail/`.

### CPU trail path — implemented and qualified, 2026-11-02

This subsection records the CPU-only checkpoint before the GPU extension below.
It introduced bounded native point rings and camera-facing ribbons through shared
instanced templates. Current combined-code qualification is recorded in the GPU
subsection; the full gaming roadmap remains requested.

- `particle-trail` admits a leaf descriptor with segments 1–63 (default 16),
  positive float width/window at most 1000000 (defaults .05/.5) and optional
  endpoint fade. Stable physical slots now use the existing occupancy allocator
  on both backends. CPU collision-killed births release their reserved slot.
- Two native ring buffers stage post-collision positions with relative ages;
  whole-phase commit swaps them only after every CPU/GPU peer admits its step.
  Births start with one point, recycling invalidates the old owner, and expiry
  or kill removes the attached tail. Zero-size living heads still participate.
- Renderer templates reuse geometry upload, quad indexing, native instance IDs,
  float textures and the existing bitonic center-ordering program. Segment
  clipping/width/UV/color interpolation was extracted from the existing ribbon
  shader and shared, preserving the line renderer's behavior.
- Visible-window clipping is exact within the float profile; opacity fade uses
  sample age. Current committed head color/opacity/atlas styles apply to the
  entire ribbon, with both generated UV sets available to material transforms.
  Trails do not cast or receive shadows. Heads retain their existing contract.
- Local centers/width follow current emitter transforms; world centers and width
  stay in world units. Derived culling includes historical centers and a
  camera-independent width sphere, even when the head has left the frustum.
  Authored bounds preserve their explicit override.
- Width/window/fade edits preserve all retained points; changed segment counts
  clear derived history without resetting head motion, age or spawn sequence.
  Presentation edits do not publish pending head curves or atlas controls.
  Templates, coordinated authored seek and graphics loss preserve ownership.
- New `runtime.particle_trail(node, emitter, index=0)` is a thin host call that
  returns one bounded, caller-owned copy, newest first. It includes relative
  sample ages, sequence/space/configuration and generation metadata, including
  points currently outside the visible window. Whole JS numeric indices use
  the existing bounded integer reader; opaque counters retain strict handling.
- At most 1048576 padded point slots are admitted per scene. Capacity rounds to
  rows of at most 64 heads; each point ring has at most 64 samples. Native point
  buffers cost 32 bytes per padded point and the render image costs 16 bytes,
  besides bounded style/order/slot/template storage. Snapshots report native
  storage plus `trail_segments` and `trail_point_slots`.

Ownership and timing preserve **D10.1.7 / D5.5.2 / D6.3.3 / D9.5.6**;
authored replay preserves **S12.1.5v2**. No normative ruling changed.

The original admission control failed before implementation. Twenty focused
controls now pass (18 trail cases plus two shared line/ribbon neighbors),
including numeric gravity/variable-step histories, rejected GPU peers, local/
world pixels, atlas/committed styles, fade, lifecycle, templates, second texture
rows, padded quotas, 16384 live heads with maximum trail storage and copied host
queries. The registered live flow passes all 23 events under supported ASan with
forced/poisoned GC; the maximum-storage flow passes all 10. The copied query
passes all six JS AST/MIR × Lambda interp/JIT/auto forced-GC combinations.
The refreshed required Radiant gate passed: **8892 passed / 305 partial / 0
failed / 2 skipped** out of 9199. Native Scene3D is **542/542**, UI **746/746**,
DOM UI **165/165**, and view **273 passed / 1 skipped**. Twelve qualified source/
fixture paths remain unchanged after that gate. Dimension lint, all 262 local
file links in the four touched documentation files, and diff checks pass.
A duplicate manual view run was stopped intentionally after the required runner
started its complete view stage; the required runner's results are authoritative.

The refreshed module-boundary gate still fails on the same six deferred imports
(`view_get_client_matrix`, `doc_state_request_repaint`,
`view_geometry_block_viewport_origin`,
`editing_geometry_text_control_for_each_selection_rect`,
`_dom_boundary_from_source_pos`, `_radiant_dom_m4b_src_get`), actual 140 versus
baseline 165. Boundary builds left the normal CLI unchanged. No Lambda runtime
source changed for this component; the prior immutable-float-alias and chart/
network qualification findings remain open, with no new core-baseline claim.
No baseline, golden or failure policy changed.

Artifacts: `temp/scene3d-particles-trail/qualification.json`,
`qualified-code-hashes.json`, `source-verification.json`, `radiant-results/`,
`focused-final.log`, `bridge-matrix-status.json`, `asan-status.json`,
`module-boundary.log`, `cli-verification.json`, `doc-links.json` and
`dimension-lint.log`. Supported ASan checks are functional capacity/lifetime
controls, not release-performance or peak-memory measurements.

### GPU trail path — implemented and qualified, 2026-11-02

The GPU path now admits the same descriptor/scene quotas, owns two device point
images and appends candidate poses in a third fragment output. It shares the
existing transactional pose/velocity owner, birth metadata and fixed-step journal;
ordinary updates, draws and recovery have no particle readbacks or computed CPU
motion mirrors. Native point arrays are immutable explicit-checkpoint anchors.
The CPU/GPU/aggregate trail capabilities are enabled. This bounded native trail
component is qualified; the full goal remains active for the remaining roadmap.

- Actual tick records retain ring heads. Analytical motion keeps only the
  configured 2–64-point window rather than inheriting the 4096-tick limit;
  stateful noise, velocity offsets and analytic collisions retain their bounded
  motion history. Its exhaustion preserves committed points and faults the clock.
- Context recovery initializes both point images from native anchors and replays
  retained partitions after the trail's attachment/checkpoint time. Old motion
  partitions can reconstruct a newly attached trail's head without synthesizing
  samples before attachment. Birth/recycle flags clear the correct physical slot.
- Explicit motion edits read trail rows into candidate immutable anchors; only
  successful source admission publishes them. Segment edits replace derived
  history without checkpointing or resetting head motion. Removal releases device
  targets while retained motion continues normally.
- The renderer reuses the shared ribbon template/material/UV/atlas path and
  device poses for current head style. Ordering checks trail-head validity rather
  than particle size, preserving ribbons on zero-size living heads. Different
  metadata, pose and trail row widths remain explicit in addresses.
- Native bounds retain conservative per-tick center envelopes in the bounded ring;
  zero-size heads now contribute their trail centers. The first shared check
  exposed that the previous mesh-only bounds skipped them; the fix covers the
  owning collection point rather than overriding culling.
- GPU point targets cost 32 device bytes and their immutable native anchors cost
  32 native bytes per padded point. Shared quotas and copied query bounds remain
  unchanged. Queries read one contiguous point row; native style/position view
  pointers remain null for device-owned trails.

**D10.1.7 / D5.5.2 / D5.5.3 / D6.3.3 / D9.5.6** apply; no normative ruling
changed. The failing-before GPU admission case is preserved in
`temp/scene3d-particles-trail-gpu/failing-before.log`. Seventy-four focused trail,
GPU motion and shared line controls pass. Independent CPU comparisons cover all
64 samples across unequal rows; long analytical runs pass beyond 4096 ticks;
stateful exhaustion, rejected peers, checkpoint anchors, live attachment/removal,
noise/collision, templates, zero-size heads, visible windows, atlas/order and
maximum storage pass. Supported ASan with forced/poisoned GC passes the 23-event
live GPU flow and 10-event maximum-storage flow. Both copied-query cases pass
in all six JS AST/MIR × Lambda interp/JIT/auto combinations under forced/poisoned
GC. Functional maximum-storage checks make no release-performance or peak-memory
claim.

The refreshed required Radiant gate passes **8918 passed / 305 partial / 0
failed / 2 skipped** out of 9225: native Scene3D **567/567**, UI **746/746**,
DOM UI **165/165**, and view **274 passed / 1 skipped**. All 14 qualified source/
fixture hashes remain unchanged after the gate. Dimension lint, all 262 local
file links in the four updated documentation files and diff checks pass.

The refreshed module-boundary check still fails on the same six deferred Class-F
imports recorded in the CPU checkpoint, actual 140 versus baseline 165. It adds
no new imports and leaves the normal CLI unchanged. Lambda runtime sources did
not change for this component; prior immutable-float-alias and chart/network
qualification findings remain open, with no new full core-baseline claim. No
baseline, golden or failure policy changed. No normative ruling changed.

Artifacts: `temp/scene3d-particles-trail-gpu/qualification.json`,
`qualified-code-hashes.json`, `source-verification.json`, `radiant-results/`,
`focused-final.log`, `bridge-matrix-status.json`, `asan-status.json`,
`module-boundary.log`, `cli-verification.json`, `dimension-lint.log` and
`doc-links.json`.

After trails: bounded native child-spawn queues, depth collision after M9,
broader M1–M5 extensions and M7–M12 precede deferred M13 composition. Existing
Lambda/module-boundary qualification limits and release-performance/peak-memory
work remain open; this component changes no failure policy or baseline.

## M6 bounded native particle spawn commands — 2026-11-02

**Outcome:** CPU/GPU explicit child-spawn requests use the existing native
32-batch command queue and the existing `radiant-dom` host boundary. A batch
contains 1–128 `spawn` commands selecting emitter ID/native identity, count
1–4096, depth 0–8, optional simulation-space birth origin and added velocity.
Coordinates are finite floats in [-1000000,1000000]. Tickets use current
session/runtime/service generations, increasing sequence and an unsampled future
tick, matching the existing animation-command contract. Package event-to-effect
rules remain M13; no callback runs inside the particle phase.

**Owners:** promote the existing shared command-name reader; reuse runtime
admission/receipts/scheduling/cleanup. Stable native emitter identities survive
equivalent templates and graphics loss. Each due batch appends copied native
requests atomically. A shared emission planner checks combined authored/explicit
spawn work before publication; all due requests together admit at most 128
records and 4096 attempts. The ordinary CPU/GPU particle stage applies overrides
through retained birth recipes and commits/consumes requests only after every
peer succeeds. Existing drop/recycle/error policies, seeded attempt sequences,
collision work, trails and device recovery remain authoritative.

**Lifetime:** target-tick admission and particle completion are distinct,
matching existing command receipts. A later failed simulation phase may leave
admitted requests pending on a faulted clock; source changes or authored
seek/reset discard them. Future queued batches invalidate through existing
runtime generation rules. Snapshot request counts, native emitter identities and
birth depths expose the mechanism; copied contacts propagate depth for M13.
Explicit requests can spawn while authored `emitting` is false, but do not
unpause the shared clock. Native depth/count limits bound caller-supplied
requests; no automatic recursive rule evaluator is introduced.

Queue/timing behavior follows **Scene3D §3.2 / M6**; payload/lifecycle and host
contracts preserve **D5.5.2 / D6.3.3 / D9.5.6 / S12.1.5v2**. No normative
ruling changes are planned.

**Acceptance:** failing-before copied submission; future/paused/automatic idle
wake, ordered per-request origins/velocity/depth and seeded counts; owned caller
copies, stale/duplicate/malformed tickets, atomic batch and global work limits,
capacity policies, CPU contacts/GPU birth recipes, source/template/replay/context
lifetimes, failed peers and maximum storage. Focused controls precede six forced-
GC bridge modes, supported ASan live/maximum flows, required Radiant aggregate,
applicable boundary checks, dimension lint, local links and diff checks. Artifacts:
`temp/scene3d-particles-spawn/`.

**Qualified behavior:** 43 focused spawn/shared-command/animation-command/template
controls pass. Independent CPU/GPU local/world controls cover copied origins,
added velocity and depth; combined authored/request work, ordered records and
capacity policies; malformed/stale/duplicate/late/foreign tickets and queue
limits; paused/automatic wake; contact provenance, failed peers and unpublished
trails; equivalent templates, source invalidation, authored replay and graphics
recovery. Maximum-storage controls reach 16384 living particles through bounded
batches with 63-segment trails and retained depth. Functional storage checks make
no release-performance or peak-memory claim.

Both copied host cases pass all six JS AST/MIR × Lambda interp/JIT/auto modes
under forced/poisoned GC. Supported ASan with the same GC settings passes live
CPU/GPU flows (20 events each) and maximum-storage flows (14 events each).
The required Radiant rerun passes **8938 passed / 305 partial / 0 failed /
2 skipped** out of 9245: native Scene3D **585/585**, UI **746/746**, DOM UI
**165/165**, and view **276 passed / 1 skipped**. All 14 qualified source/fixture
hashes remain unchanged after the gates. Dimension lint, local documentation
file links and diff checks pass.

The initial aggregate had seven UI children exit 137 together; their configured
shell options had no timeout, and retained OS diagnostics do not establish the
killer. All seven subsequently pass serially, in three repetitions at the
original seven-worker setting, and in the complete aggregate rerun without a
concurrent build. Their cause remains undetermined; no UI expectations, engine
workaround or failure policy changed. Both aggregate receipts remain available.

The refreshed module-boundary check reports the same six deferred Class-F
imports, actual 140 versus baseline 165. It leaves the normal CLI unchanged;
no allowlist or baseline changed. No scalar runtime source changed for this
component. The prior immutable-float-alias mismatch and chart/network aggregate
findings remain open, without a new full Lambda-baseline claim. No normative
ruling changed. Broader M1–M5 profiles, M6 depth collision after M9, M7–M12,
release performance/peak memory and deferred M13 remain in the active goal.

Evidence: `temp/scene3d-particles-spawn/qualification.json`,
`qualification-initial.json`, `qualified-code-hashes.json`,
`source-verification.json`, `radiant-results/`, `radiant-rerun-results/`,
`focused-final.log`, `bridge-matrix-status.json`, `asan-status.json`,
`ui-isolated-1.log`, `ui-original-workers-status.json`, `ui-system-kill.log`,
`ui-kill-window.log`, `module-boundary.log`, `cli-verification.json`,
`dimension-lint.log` and `doc-links.json`.

## M6 per-spawn rotation and early M13 emitter builders — 2026-11-26

**Outcome:** a spawn command takes an optional `rotation` (Euler XYZ radians,
the rotation curve's convention) that turns that request's birth basis about its
origin. Shape offsets, authored velocity and the mesh turn with it on both
backends; the added velocity stays in simulation axes. Before this, every particle
of an emitter shared one orientation (the emitter's birth frame and the shared
over-life curve), so repeated shapes lined up. The fishing demo's ripples needed
this. At the user's request the M13 builder and validation slice for emitters
landed too: `s.particle_emitter`, `s.particle_curve`, `s.particle_noise`,
`s.particle_sheet`, `s.particle_trail`, `s.particle_collision`, `s.particle_plane`
and `s.particle_sphere`. `s.validate` now admits emitters and checks them against
the native limits; it used to reject any scene that had one. Presets,
normalization/serialization, effect sequences and sub-emitter rules remain M13.

**Owners:** the turn composes into `ParticleRecord::frame`, which both the CPU
matrices and the GPU birth recipe (`birth.frame`) already read for offsets,
velocity and orientation. A GPU recipe's added velocity undoes the turn, because
the device applies the frame to it. CPU local births transform by the frame once
turned. A turned record sets the emitter's `rotating` flag, so GPU bounds use the
rotation-safe sphere. The `radiant-dom` adapter parses `rotation` with the
position/velocity bounds; capabilities add `particles_spawn_rotation`. The package
checks live in `lmd/package/scene/particles.ls`. `model.ls` shares a mesh's
geometry/material checks with emitters through `parts` and `mesh_part`.

**Qualified behavior:** new CPU/GPU bridge controls show a quarter turn about Y
carrying authored +X velocity to −Z, with the added velocity unturned and the
rotation-safe bounds flag set. The existing validation control rejects an
out-of-range or NaN rotation. All 301 `*Particle*` unit controls pass, as do the
new `test/lambda/scene3d/particles.ls` golden (20 accept/reject cases, interpreter
and JIT identical) and the other 34 scene3d goldens, unchanged. The fishing golden
now validates its whole scene (7 emitters), and its three replays pass. The full
Radiant aggregate, the forced-GC bridge matrix and ASan were not rerun for this
component. Billboards keep facing the camera, so a spawn rotation turns only their
emission. No normative ruling changed: **D9.5.6** covers the host contract and
names no fields.

## M7 shared audio playback foundation — 2026-11-03

**Outcome:** decoded `RdtAudio` now renders owned PCM through `audio_bus` with
MIDI/speech in document-owned submixes, closing the separate-player gap required
by Scene3D §9.1 before scene spatialization/routing. The existing audible-output
gate (**D11.3.1**) and document-owned native resource retirement (**D5.5.2**)
remain authoritative.

**Owner/scope:** the native decoder/backend boundary and existing
`radiant/audio.*`, `audio_bus.*` and `rdt_audio.h` APIs prepare bounded owned PCM
away from the callback, render through existing submix voices, and retire voice
readers before freeing their sample state. Play/pause/restart/close and
MIDI/speech consumers retain their contracts. The callback allocates nothing,
fetches no resources and enters neither DOM/GC nor script. Codec availability
and unsupported input remain explicit.

**Acceptance/verification budget:** a failing-before offline decoded-PCM mix;
numeric channel/rate/overlap controls, caller-byte ownership, pause/restart/end,
local/network activation, simultaneous decoded/MIDI/speech output, stale handles,
document teardown and device-loss retirement. Use focused native/provider and
host cases during implementation, supported ASan/GC where relevant, then the
required aggregate gates and boundary checks once the profile is stable.

After this foundation, deliver native source/listener spatial parameters and
Doppler, sample-time cues and copied meters/offline PCM, then bounded bus/DSP
graphs. Microphone acquisition remains a separate M7 milestone: §9.3 explicitly
requires capture-policy ratification; **D11.3.1** grants audible output only.
Music/voice/occlusion policy and factories remain deferred M13 work.

### Shared playback implementation and qualification

`rdt_audio.cpp` now owns normalized stereo PCM, finite source/native budgets and
the callback cursor. The existing pinned miniaudio implementation supplies
portable memory decoding; a single shared configuration header keeps decoder
and device declarations consistent. macOS Core Audio callback-based memory
decoding preserves platform formats including AAC without temporary files or a
second player/device. No vendor source changed. `AudioToolbox` is an explicit
provider/build dependency; the decoded-player runner joins the Radiant baseline.

Existing DOM procedures retain their API and **D11.3.1** gate. Document audio
counts native clip storage and open clips, admits voices only on play, excludes
callback readers before pause/close, and polls end/loss without discarding
reusable PCM. The shared bus now factors its existing loss-retirement path for
both normal notifications and host reconfiguration. Mixed decoded/MIDI/speech
controls inspect one sample clock and independent retirement.

The live bridge exposed a shared clock defect: the first offline frame discarded
the interval since a new voice started. `document_clock.*` promotes the existing
realm-aware window clock reader into one native helper; idle-to-active submixes
anchor there before admission. Raw host uptime comes from the existing libuv
provider when another active realm is virtual, while an owner's selected frame
or virtual clock stays authoritative. Direct first-interval and cross-realm
controls accompany the live virtual-time flow. No Lambda/JS runtime source or
normative ruling changed.

Limits: 256 MiB encoded/PCM per clip, 512 MiB retained decoded-player storage and
128 decoded clips per document, sharing the existing 96 global bus voices.
Streaming lies outside this bounded owned-PCM profile. Scene source/listener/
spatial/Doppler/cue/DSP mechanisms, video-track routing, microphone ratification
and performance/peak-memory qualification remain outstanding. These providers
do not complete M7.

Qualification artifacts: `temp/scene3d-audio-shared/`. Initial evidence includes
the failing-before offline mix, decoder/host controls and live clock trace.
The new teardown test initially violated borrowed Input lifetime; its crash
summary identifies the fixture owner error, corrected before final checks.
ASan/native GTest builds also exposed shared CPP archive filenames across
profiles; selecting native again requires rearchiving the generated wrappers.
`archive-profile-finding.json` records the symbols/cleanup evidence; no profiling
symbol, baseline or failure policy is removed to make a link pass.

**Qualified:** all 10 decoder controls and 12 audio/activation/speech host
controls pass. The registered 19-event live flow passes all six configured JS
AST/MIR × Lambda interp/JIT/auto modes with forced/poisoned GC. Supported ASan
passes those 10 decoder and 12 host controls plus the same live flow under
forced/poisoned GC. PCM/MP3/FLAC and macOS AAC produce owned finite samples;
the AAC check requires access to the platform codec service. Device-loss checks
exercise the same retirement kernel offline; no physical hotplug claim is made.

The required Radiant gate passes **8959 passed / 305 partial / 0 failed /
2 skipped** out of 9266: decoded audio **10/10**, MIDI **13/13**, text-query
**448/448**, native Scene3D **585/585**, DOM UI **165/165**, UI **747/747**,
and view **276 passed / 1 skipped**. All 19 qualified source/fixture hashes
remain unchanged after the gates. Dimension lint, local documentation links
and diff checks pass. This is native macOS qualification; no Linux/Windows
execution, release-performance or peak-memory claim is made.

The module-boundary check retains the same six deferred Class-F imports,
actual 140 versus baseline 165. It leaves the normal CLI unchanged, as do ASan
builds, native archive restoration and the Radiant gate. No baseline or allowlist
changed. No Lambda/JS runtime source changed; the prior immutable-float-alias
mismatch and chart/network aggregate findings remain open, with no new full
Lambda-baseline claim. Broader M1–M5 profiles, M6 depth collision after M9,
remaining M7–M12 and deferred M13 remain in the active full-scope goal.

Evidence: `temp/scene3d-audio-shared/qualification.json`,
`qualified-code-hashes.json`, `source-verification.json`, `radiant-results/`,
`radiant-results/test_audio_player_gtest.log`, `host-final-controls.log`,
`bridge-matrix-status.json`, `asan-status.json`, `asan-player.log`,
`asan-host.log`, `asan-live-result.json`, `module-boundary.log`,
`cli-verification.json`, `archive-profile-finding.json`,
`dimension-lint.log` and `doc-links.json`.

## M7 scene-owned clips, sources and listeners — 2026-11-03

**Outcome:** give Scene3D direct native clip acquisition and source/listener
descriptions, nonpositional stereo plus 2D/3D equal-power spatial output,
distance/cone attenuation, Doppler and smoothed gain/pitch parameters. Reuse the
decoded PCM provider and document submix; keep source cursors, sample ownership
and bounded parameter/command exchange native. Routing factories, voice-stealing
policy and low-rate occlusion decisions remain M13. Bus/DSP graphs and explicit
buffer/file render jobs remain later native M7 components; microphone policy
still requires §9.3 ratification.

**Owners/dependencies:** `Scene3dEntry` is already document-registry-owned and
retires its coordinator/services before graphics. Add native audio ownership
there, using `scene3d_world_pose` with existing animation/physics overrides for
source/listener transforms. Keep compatible template identities and context-loss
independence. Decode acquired bytes away from the callback, retain immutable
clip storage until readers retire, stage native parameters before publication,
and reuse existing submix/device cleanup. Do not put DOM/GC references or script
callbacks in audio-thread state (**D5.5.2 / D6.3.3 / D9.5.6**).

**Acceptance/budget:** independent stereo/pan/distance/cone controls and known
Doppler velocity cases; camera-follow/explicit listener orientation, teleport
reset, source movement and physics/presentation-density independence; finite
storage/voice/command limits, copied identities and stale/rejected updates;
local/network output gating, pause/restart and owner teardown/device loss;
template/camera/context recovery and compatibility with selected animation
frames (**D10.1.7**). Start with direct native descriptions/host sequences and
numeric offline PCM, then supported ASan/GC, relevant shared audio/scene controls,
the required Radiant gate and boundary checks at the stable profile boundary.

**Selected ownership:** scene assets and source players reuse the document audio
token store. Players share an immutable native PCM owner while retaining separate
cursors, spatial gains, pitch/filter state and meters. Account shared PCM once
across document players; explicit source replacement prepares a new player before
publishing at the existing voice lock boundary. Document/scene removal retires
callback readers before releasing the final sample reference. Post-pose native
sampling must observe both fixed ticks and selected animation frames without
introducing a second scene clock or forcing animation-only views to fixed ticks.
Artifacts: `temp/scene3d-audio-spatial/`.


**Implemented profile:** the shared decoded
provider now retains immutable PCM owners independently of player cursors and
charges each owner once. Source replacement stages a clone before publishing;
replay at the full voice bound reuses the admitted voice, while new/exhausted
starts leave peers intact. Per-sample interpolation, pitch/loop controls,
exponential gain/pitch/filter smoothing and peak/RMS meters remain native.
Scene entries own 16 explicit acquired assets and 32 source descriptors; all
players share the existing document and global voice/storage bounds. Read and
transport/clip procedures are thin existing-host commands, guarded by exact
scene/session/source/asset identities. No native player or DOM handle escapes.
The [public contract](../../doc/Lambda_Packages.md#native-scene3d-clips-and-spatial-sources)
records ranges, coordinate axes, attenuation and Doppler formulas, pause/seek
behavior and remaining scope (**S4.9.1 / D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**).

**Sampling/lifetime:** the coordinator observes native post-pose state after its
four existing phases and on exact fractional animation samples; no extra scene
clock or script callback was added. The document frame poll refreshes native
audio descriptions even without a scene redraw. Shared bounded traversal and
camera target/up helpers preserve renderer pose/orientation rules. Source edits
stage all targets before publication; invalid descriptions retain the old audio
while explicit pause/stop/drop still release it. Successful seek stops source
players and resets estimates while retaining clip masters. Compatible template
references preserve source identities/cursors; graphics loss does not retire
audio. Source/scene/document removal and output loss exclude readers before
release. Selected animation timing remains **D10.1.7**; scene queue ordering
remains the proposal §3.2 contract.

**Focused evidence:** 14 native scene/audio cases pass (the initial
empty snapshot failed before implementation); 21 live UI events/19 assertions
pass in all six AST/MIR × interp/JIT/AUTO backend combinations with forced GC
and freed-memory poisoning. Supported ASan passes 15 scene/selected-frame,
15 shared-host and 14 decoder/control cases plus the same live UI flow under
forced GC. Snapshot results use the established scene VMap representation to
preserve u64/BigInt transport; the initial packed-data-map experiment normalized
small wide integers on JS reads. See `snapshot-representation-finding.json`;
no generic scalar-runtime fix or new core-baseline claim is made here.
Authoritative normal/ASan builds completed; shared generated CPP archives were
recreated when switching profiles as recorded by the preceding component.
The final native network case additionally verifies that zero spatial
attenuation cannot admit a positive authored-gain change before activation.

**Final qualification:** the complete Radiant baseline exits 0 with **8,982
passed / 305 partial / 0 failed / 2 skipped**, 9,289 cases. Its selected stages
include 599 Scene3D, 452 text/host, 165 DOM/UI, 748 UI replays, 14 decoder/control
and 13 MIDI cases; the complete late View stage passes 276 with one skip.
Dimension lint and 270 local documentation file links pass. All qualified
production/test source hashes remain unchanged after the aggregate. Module
boundary DSOs build, but the checker still exits nonzero for exactly the same
six existing imports (140 deferred imports against baseline 165); no allowlist
or baseline was changed.

**Remaining qualification/scope:** these are finite native output controls,
not the full M7 milestone. Physical hotplug, release callback deadlines/peak
memory and cross-platform execution are not newly qualified. Source transport
is immediate at its native voice boundary; stable-ID sample-time cue queues,
bus routing/DSP graphs and explicit buffer/file jobs remain ahead, along with
video-track integration and §9.3 capture-policy ratification. Generic packed
foreign-map small-wide-integer coercion remains separate runtime debt; this
component uses the established scene result contract. Previous core baseline
and boundary limitations remain recorded above; no new Lambda-engine baseline
claim or formal ruling change is made. Broader M1–M5 profiles, M6 depth collision
after M9, M8–M12 and deferred M13 remain in the active full-scope goal.

Evidence: `temp/scene3d-audio-spatial/qualification.json`,
`qualified-code-hashes.json`, `source-verification.json`, `radiant-gate.log`,
`radiant-results/`, `bridge-matrix-status.json`, `asan-status.json`,
`asan-{scene,host,player}.log`, `asan-live-result.json`,
`boundary-comparison.json`, `module-boundary.log`, `dimension-lint.log`,
`doc-links.json` and `snapshot-representation-finding.json`.

## M7 native bus routing and DSP graph — 2026-11-03

**Outcome:** route prepared native sources through named buses under the same
document submix, with validated acyclic sends, gain/mute/solo and meters, then
ordered bounded DSP inserts and retained tails. Keep graph/source/callback
ownership native; M13 retains bus factories, music transitions, voice stealing
and occlusion policy. Cue scheduling, explicit render jobs, video routing and
capture remain subsequent native components.

**Owners/hypothesis:** the existing fixed voice table renders every source into
the document's dry sum and optional shared reverb send. It has no named routing
plan or compiled graph. Extend that shared provider rather than creating a
second Scene3D mixer/device. Prepare topology, storage and DSP state on the main
owner, publish a bounded plan at the submix boundary, and retire displaced plans
after readers finish. Reuse `audio_reverb` and existing filter support; keep
allocation, resource IO, DOM/GC and script outside the callback. Preserve
**D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**.

**Finite acceptance/budget:** start with a failing named-route gain/PCM case;
verify parent/send summation, mute/solo and meter values, cycle/unknown-target/
quota rejection preserving the old graph, default MIDI/speech/decoded-source
compatibility, stale plans and teardown/device loss. Qualify ordered filters,
delay/reverb tails, EQ/compressor/limiter kernels in explicit bounded profiles,
including tail work after the final source ends. Use independent impulse/tone
PCM and callback-partition controls, focused host/UI/GC and supported ASan,
then the required Radiant and boundary gates at the stable profile boundary.
Release measurements are required before any deadline/performance claim.


**Selected native plan:** each scene reserves one of eight routing owners under
its document submix; 16 buses, four sends and four ordered inserts per bus use
an 8-MiB retained native storage bound. Source routes have non-reused identities;
compatible plan edits preserve matching insert histories, while stale prepared
plans cannot replace a newer owner/plan. Compile topology and filter coefficients
on the main owner; apply route and graph replacement together under the existing
submix exclusion. Native inserts include low/high-pass biquads, peaking EQ,
delay, reused Freeverb, feed-forward sidechain compression and a stereo-linked
ceiling limiter. MIDI/speech/default decoded voices retain their current dry/
reverb route. Track actual DSP work after voices end, and retire/reset tails on
explicit scene removal/reset or device loss. No preset/voice policy enters the
callback. Initial named-bus gain case fails before implementation; evidence:
`temp/scene3d-audio-graph/failing-before.log`.


**Implemented:** `audio_graph` compiles
scene-owned named buses beneath the existing document submix, preserving default
provider routes. Parent/send/sidechain dependencies share one validated DAG;
solo gates direct inputs and their reachable audio paths, and bus/send faders
smooth on the sample clock. Four ordered inserts per bus provide reused
miniaudio low/high-pass/peaking biquads, bounded stereo delay rings, existing
Freeverb, hard-knee peak/sidechain compression and a stereo-linked ceiling
limiter. Retained names have non-reused route IDs and prepared plans carry an
owner/base ticket. Matching insert positions/kinds retain state across parameter
edits (delay length changes reset that insert). Native snapshots copy parameters,
current send/fader gains, meters, bounds, activity and faults. The
[public contract](../../doc/Lambda_Packages.md#native-scene3d-bus-routing-and-dsp)
records ranges, ordering, quality limits and remaining scope.

**Related lifetime roots:** the last source could retire between its callback's
voice phase and its later graph/tail pass. Removal now excludes the whole submix
pass before freeing the source and deciding whether output work remains.
Callback metadata reads occur under the existing try-lock; atomic live-voice
counts distinguish lost handles from active work. Actual DSP state keeps online
and offline output alive until quiet; explicit reset/loss/removal retires its
history. The device kernel skips idle/unstarted submixes; explicit native offline
capture may still request silent intervals. The same native callback kernel is
exercised without a device in focused controls. No script callbacks, heap/GC
access, allocation or blocking enter that kernel (**D5.5.2 / D6.3.3**).

MIDI held ready/paused/ended voices indefinitely. That would keep the new
work-driven owner polling alive after transport stopped. Document MIDI now
prepares a retained synth without a voice, joins on play, preserves cursor/send
controls on pause and retires ended/lost readers, while its existing room tail
finishes. Muted MIDI starts and positive live volume changes now follow the same
**D11.3.1** authored-gain rule as decoded sources. Starting a source does not
re-anchor away an already active DSP-tail interval. MIDI/speech dry and room
routes remain compatible; additional named provider adapters remain native M7
work. No vendor or formal-spec change is involved.

**Focused evidence:** 29 decoder/DSP cases (15 graph controls), 19 native
scene/audio cases and 17 shared-host cases pass. The 21-event spatial and
24-event graph UI flows pass in all six AST/MIR × interp/JIT/AUTO combinations
with every-allocation GC and freed-memory poisoning. Supported ASan passes 29
decoder/DSP, 20 scene/selected-animation, 18 shared-host and 12 native MIDI/
Freeverb cases (one opt-in physical-device case skipped), plus the graph UI
flow under forced GC. Native normal and ASan builds completed; CPP wrapper
archives were regenerated across profile switches, preserving the normal CLI.
**Final qualification:** the complete Radiant baseline exits 0 with **9,006
passed / 305 partial / 0 failed / 2 skipped**, 9,313 cases. Selected stages pass
604 Scene3D, 455 text/host, 165 DOM/UI, 749 UI replays, 29 decoder/DSP and 13 MIDI
cases; the complete late View stage passes 276 with one skip. Dimension lint,
273 local documentation file links and diff whitespace pass. All 50 qualified
production/test/build source hashes remain unchanged after the gate. Module
boundary DSOs build, but its checker retains exactly the same six existing
unresolved imports (140 deferred against baseline 165); no allowlist or baseline
was changed.

**Limits and remaining work:** this is a bounded native routing/DSP mechanism,
not completion of the full M7 milestone. Callback deadlines, release peak memory,
physical graph/hotplug checks and cross-platform execution remain unqualified.
The native MIDI live-device clock case passes in the aggregate; the standalone
ASan run skips that opt-in device case. Instant peak limiting/hard-knee compression
and the documented quiet floors are the selected quality profile; no HRTF,
lookahead, oversampling or acoustic propagation claim is made. Additional
MIDI/speech route adapters, video-track shared output, sample-time cue queues,
explicit render jobs and ratified microphone acquisition remain native M7 work.
M13 retains factories/presets and policy. Earlier core-baseline and boundary
limits remain recorded; no new Lambda-engine baseline claim or formal ruling
change is made. Broader M1–M5 profiles, M6 depth collision after M9, M8–M12 and
deferred M13 remain in the active full-scope goal.

Evidence: `temp/scene3d-audio-graph/qualification.json`,
`qualified-code-hashes.json`, `source-verification.json`, `radiant-gate.log`,
`radiant-results/`, `bridge-matrix-status.json`, `asan-status.json`,
`asan-{player,scene,host,midi}.log`, `asan-live-result.json`,
`boundary-comparison.json`, `module-boundary.log`, `dimension-lint.log`,
`doc-links.json` and `failing-before.log`.

### M7 sample-time cue queues — 2026-11-03

**Outcome:** admit copied native cue plans with stable event identities, exact
document sample deadlines and explicit scene-clock linking. Dispatch starts/
stops/transport changes at the requested sample boundary without script or
allocation in the callback. Keep trigger selection, music transitions and voice
priority/stealing decisions in deferred M13. Follow the proposal §3.2/§9.2,
**D5.5.2 / D6.3.3 / D9.5.6 / D11.3.1**; retain **D10.1.7** selected animation
samples when reading a scene anchor.

**Owners/hypothesis:** source transport currently changes on the main owner at
a voice boundary; there is no sample-deadline queue or cue identity ledger.
Prepare PCM readers/commands before admission and share immutable PCM through
the existing bounded document store. Fixed native queues and retired-reader
records must avoid freeing/allocating samples in the callback. Publish against
the submix clock under its exclusion; distinguish admission from completed
delivery. Use bounded retry/dedup identity rules rather than an unbounded set.

**Finite acceptance/budget:** an impulse requested at sample 17 lands there
across different callback partitions; same-event retries/render attempts do not
replay it. Reject stale owner/source/asset/queue identities and invalid peer
commands without partial admission. Specify native late-command choices and
pause/time-scale/seek/reset behavior, including held scene cues and pending
work when no sound is playing. Physics slow motion may change cue rate while
leaving pitch unchanged unless explicitly selected. Verify finite queue/reader/
retirement capacity, activation for armed positive-gain sources, loss/teardown,
template continuity and copied receipts/events. Use independent PCM timing,
focused host/UI and forced-GC matrices plus supported ASan, then the required
Radiant and boundary gates at the stable profile boundary. Explicit offline
buffer/file jobs, provider/video adapters and capture remain subsequent native
M7 components.

**Implemented:** `audio_cues` owns 64 pending/retiring records, 32-source native
leases, 32-event batches and 256 copied completion records per scene. Prepared
readers share accounted document PCM; source leases reserve parked records in
the existing 96-voice bus. Submix drivers split callbacks at exact sample
deadlines, dispatch ties by event ID, and leave displaced reader cleanup to the
main owner. Contended voices produce an explicit drop receipt without blocking.
The last admitted canonical batch has bounded retry identity; a duplicate never
restarts completed or cancelled playback. Stale identities, changed retries,
invalid peers, late-reject deadlines and queue/reader/voice overflow reject
admission. Failed peer voice reservations restore prepared readers and retain
existing voices. No callback allocates, frees PCM, touches managed values/DOM or
invokes script (**D5.5.2 / D6.3.3**).

The source's native reader carries its copied clip identity, so scheduled PCM
replacement cannot leave a stale main-thread `playing_clip` cache. Asset edits/
drop retain admitted samples; spatial/gain/pitch edits reach armed source readers
before delivery. Whole-submix exclusion protects native metadata/readers as well
as the existing per-voice lock. Main-owner lease notifications cancel/detach raw
readers before generic transport/close, document destruction or device loss.
Source removal cancels future starts; template/context recovery preserves them.
Seek/reset increments a non-reused cue epoch and cancels pending work.

Audio-frame deadlines remain independent of scene pause/scale. Scene deadlines
use a sampled anchor and explicit pause/scale remapping; held queues neither
start device work nor consume a later idle interval. Scene-only cues wake the
existing coordinator without a fifth tick phase or another scene clock. Manual
paused step can release reached cues. Authored pitch remains independent of time
scale unless `pitch_follow` opts in, and selected animation sampling retains
**D10.1.7**. Existing **D11.3.1** activation applies to armed positive-gain starts
and muted-to-audible parameter changes. Thin `audio_schedule`/`audio_cues_cancel`
procedures reuse **D9.5.6**; copied result VMaps preserve exact wide frames/IDs
per **S4.9.1**. See the [public cue contract](../../doc/Lambda_Packages.md#native-scene3d-sample-time-cues).

**Focused evidence:** 32 decoder/graph/cue controls, 34 native scene/audio and
17 shared-host cases pass. All three live audio flows pass all six AST/MIR ×
interp/JIT/AUTO combinations with forced every-allocation GC and freed-memory
poisoning (18 replays); the new cue flow executes 24 events and 21 assertions.
Supported ASan passes the same 32/34/17 selected cases, 12 native MIDI/Freeverb
cases (one opt-in physical-device skip) and the cue UI flow under forced GC.
Dimension lint and diff whitespace pass. Boundary DSOs build; the checker
retains the same six actual unresolved imports, 140 deferred against baseline
165, with no baseline/allowlist change.

**Final qualification:** the complete Radiant baseline exits 0 with **9,025
passed / 305 partial / 0 failed / 2 skipped**, 9,332 cases. It includes 619
Scene3D, 455 text/host, 165 DOM/UI, 750 UI replays, 32 decoder/graph/cue and 13
MIDI cases; the complete late View stage passes 276 with one skip. All 53
qualified source/test/build hashes remain unchanged after the gate. The normal
CLI hash remains unchanged through ASan qualification and normal-profile test
restoration. Dimension lint, 277 local documentation file links and diff
whitespace pass. No broad Lambda-engine baseline claim is made by this native
component; earlier runtime/boundary qualification limits remain recorded.

**Limits:** explicit offline buffer/file jobs, provider/video adapters and
ratified microphone acquisition remain native M7 work. The queue implements a
bounded last-batch retry contract and overwriting completion history; no
unbounded dedup ledger or durable event-delivery claim is made. Release callback
deadlines/peak memory, physical-device/hotplug and cross-platform execution
remain M12 qualification. Wider M1–M5 work, M6 depth collision after M9,
M8–M12 and deferred M13 remain in the active full-scope goal. Earlier core/
boundary limits remain recorded; no normative ruling changes.

Evidence: `temp/scene3d-audio-cues/{failing-before,scene-stable,host-stable,
player-final-cases}.log`, `bridge-matrix-status.json`, `asan-status.json`,
`asan-{player,scene,host,midi,live}.log`, `boundary-comparison.json`,
`module-boundary.log`, `dimension-lint.log`, `qualified-code-hashes.json`,
`source-verification.json`, `qualification.json`, `radiant-gate.log`,
`radiant-results/`, `cli-verification.json`, `doc-links.json`.

### M7 explicit offline audio render jobs — 2026-11-03

**Outcome/authority:** render a bounded copied native clip/source/bus/cue plan
into device-free PCM/encoded output through the existing host/IO route.
**D11.3.1** explicitly exempts offline buffers/files from activation; the current
host-wide offline test backend still represents gated playback and must retain
that behavior. Preserve **D5.5.2 / D6.3.3 / D9.5.6** ownership and the proposal
§9.2 shared graph/sample-clock mechanism. Factories, cue selection and music/
voice policy remain deferred M13; this is not microphone acquisition.

**Owner/hypothesis:** the existing native submix kernel can render PCM only when
the global bus is offline, and there is no script-visible isolated render-job
owner. Add explicit virtual render ownership instead of toggling that global
mode. Reuse graph, decoded reader and cue execution; factor shared owner/lease
admission where needed. A job must neither join the device callback nor alter
live document clocks, source cursors, graph histories or cue delivery receipts.
Bound concurrent jobs, retained readers/output, per-step work and result copies;
retire all native leases on cancellation, rejection and document teardown.

**Finite acceptance/budget:** a network document without activation can render
a known stereo signal with exact cue deadlines, inserts and a finite tail into
owned output while audible start remains refused. Prove partition-independent
PCM, independent repeat jobs/live playback, invalid-peer/quota rejection,
copied output lifetime, cancellation and teardown. Verify encoding/output through
existing procedural IO without adding filesystem authority. Use focused native
and imported host/UI controls with forced GC, supported ASan, then Radiant and
boundary gates at the stable native profile boundary. Provider/video adapters
and ratified capture follow this component.

**Implemented:** `audio_render` owns document/session-scoped native jobs, copied
plans and bounded output. Explicit virtual submixes reuse the shared graph/cue/
reader kernel while staying outside device mixing, device-loss retirement and
ordinary document frame polling. The host-wide offline playback backend keeps
its existing audible gate. A job admits up to 32 sources and 64 cue commands,
advances in explicit steps of at most 4096 frames and retains at most 64 MiB of
stereo float PCM. Four handle slots and 128 MiB of output bound each document;
existing reader/PCM/voice/submix/graph limits also apply. Completion retires DSP
and readers; cancellation releases output too, and close releases the handle.
Source edits/removal leave copied job resources intact; scene removal and
document teardown close their jobs (**D5.5.2 / D6.3.3**).

Opening copies referenced authored audio controls, selected native source/
listener poses and bus descriptions without publishing live edits. This fixes
the coupling that would otherwise require activation for an output-free gain
edit while an unactivated live source remained muted (**D11.3.1**). Source/clip
identities are admitted before plan publication; later live edits, assets,
pause/reset, device mixing and device retirement cannot change private output.
Scene-domain cues and opt-in pitch use the job's virtual anchor/scale. Source
and listener parameters/poses remain frozen; future combined scene-motion
replay remains separate qualification work.

Shared `AudioCueOwner` plumbing promotes the existing scene lease notification,
reader registration and main-owner retirement shape. It removes the old scene
copy rather than adding another callback/lifetime implementation. Taking over
an owned reader retires its private voice/route before ordinary document play;
external close/transport invalidates the export owner safely. Exact bounded
work/range counts use the canonical integer reader for JS Numbers; opaque
session/job identities keep **S4.9.1** counter/BigInt behavior. Thin package
procedures reuse **D9.5.6**, and completed WAV output streams a 58-byte
IEEE-float header plus bounded PCM chunks through existing `output` write/
append authority (**S12.1.1v3**). No native job acquires a device or new file
authority. The [public contract](../../doc/Lambda_Packages.md#native-scene3d-offline-audio-render-jobs)
records API fields, limits and lifecycle behavior.

**Focused evidence:** 45 native scene/audio and 18 shared-host cases pass,
including sample-17/final-boundary delivery, partition-identical DSP tails,
float-WAV decode, reader/job/output quotas, cancellation/close, authored network
gain/routing isolation, live-device loss and virtual-scale pitch. All four audio
UI flows pass all six AST/MIR × interp/JIT/AUTO combinations with every-allocation
GC and freed-memory poisoning (24 replays). The new export flow executes 19
events and 17 assertions and writes a WAV via the imported procedural adapter.
Independent byte/sample checks verify its encoding, silent intervals and settled
source level; the UI's 24-kHz clip has its normal decoder resampling transient,
while native 48-kHz controls verify exact PCM. Supported ASan passes 45 scene,
18 host, 32 decoder/graph/cue and 12 native MIDI/Freeverb cases (one opt-in
physical-device skip), plus the export UI flow under forced GC. Normal-profile
CPP wrapper archives/test executables were rebuilt after sanitizer work.

Dimension lint and diff whitespace pass. Boundary DSOs build; the checker
retains the same six actual unresolved imports, 140 deferred against baseline
165, without an allowlist/baseline change.
One new package comment was corrected to current **S12.1.1v3** after the backend
matrix; its functional source is unchanged and subsequent ASan/aggregate UI
uses the corrected citation. No normative ruling changes or new Lambda-engine
baseline claim is made.

**Final qualification:** the complete Radiant baseline exits 0 with **9,038
passed / 305 partial / 0 failed / 2 skipped**, 9,345 cases. Selected stages
pass 630 Scene3D, 456 text/host, 165 DOM/UI, 751 UI replays, 32 decoder/graph/cue
and 13 MIDI cases. The complete late View stage passes 276 with one skip.
All 57 qualified production/test/build paths remain unchanged after the gate;
the normal CLI remains unchanged through sanitizer qualification and profile
restoration. Local documentation file links and diff whitespace pass.

**Limits/remaining:** additional MIDI/speech route adapters, shared video-track
output and ratified capture remain native M7 work. This selected render profile
has copied static spatial parameters and fresh DSP histories; it does not claim
future scene-motion replay, live-history continuation, physical callback/hotplug
or cross-platform qualification. Release callback deadlines/peak memory and
broader combined-scene qualification remain M12. Earlier core/boundary limits,
wider M1–M5 work, M6 depth collision after M9, M8–M12 and deferred M13 remain
in the active full-scope goal.

Evidence: `temp/scene3d-audio-render/failing-before.log`, `scene-stable.log`,
`host-isolation.log`, `bridge-matrix-status.json`, `asan-status.json`,
`asan-{scene,host,player,midi,live}.log`, `wav-verification.json`,
`boundary-comparison.json`, `module-boundary.log`, `dimension-lint.log`,
`qualified-code-hashes.json`, `citation-only-change.json`,
`cli-verification.json`, `doc-links.json`, `qualification.json`,
`source-verification.json`, `radiant-gate.log`, `radiant-results/`.

### M7 MIDI/speech named-route adapters — 2026-11-03

**Outcome/authority:** connect existing native MIDI and speech transports to
admitted scene bus routes under the shared document submix. Retain default dry/
room behavior, **D11.3.1** activation and **D5.5.2 / D6.3.3 / D9.5.6** ownership/
host boundaries. No music transitions, voice priorities/stealing, ambience or
occlusion policy enters this component; those remain deferred M13.

**Owner/hypothesis:** document MIDI slots already retain route metadata, while
speech owns a bus voice through its native session. Promote the necessary
generation-checked native route operations rather than adding mixers/providers.
Publish route changes with submix/voice exclusion, preserve them across paused/
pending transport admission, and define route-owner removal without dangling
readers or an implicit audible fallback. Removed referenced buses must not
silently leave provider state pointing at retired graph storage.

**Finite acceptance/budget:** independent MIDI/fake-speech PCM controls prove
gain/mute/solo/send/insert routing and existing default compatibility. Verify
paused/pending starts, live rewiring, stale/foreign provider and route tickets,
graph replacement/removal, activation, device loss and document teardown. Use
focused native/host/UI checks with forced GC, supported ASan, then Radiant and
boundary gates at the stable profile boundary. Shared video-track output,
ratified capture and remaining provider/export profiles remain native M7 work;
wider M0–M12 and deferred M13 retain the full goal scope.


**Implemented:** the existing document MIDI slots and speech utterances retain
fixed-capacity, generation-checked native route references. Atomic route/voice
publication uses the existing submix exclusion; no provider introduces another
mixer, clock or script callback. Ready/paused/replayable MIDI and queued/
rendering/paused speech retain references before they have voices. Graph
preflight rejects retained-bus removal before live source controls publish;
commit rechecks references admitted after preparation. Graph-owner removal
silences routed voices before destroying DSP and records explicit route loss,
including inactive providers. Detach/rebind releases references; terminal
speech releases them automatically, while replayable MIDI retains its bus.
The fixed submix reference table admits 128 references and never reuses their
opaque identities (**D5.5.2 / D6.3.3**).

Copied `audio_provider_read`/`audio_provider_route` packets use exact provider,
scene, bus and expected-route tickets through the existing procedural host
waist (**S4.9.1 / D9.5.6**). Provider-kind dispatch shares one table-driven
adapter shape. Active positive-gain rewires, default detach and play/resume
retain **D11.3.1**; inactive preparation and muted playback remain allowed.
Named MIDI input bypasses its old pre-graph room send so bus mute/gain cannot
leak through that send; default routing restores the retained legacy send.
The fake speech engine now applies its authored volume like the platform
engine. Native provider snapshots expose state, route validity, authored gain,
position and explicit route/device loss, without exposing callback pointers.
See the [public contract](../../doc/Lambda_Packages.md#native-scene3d-midi-and-speech-routes).

**Focused evidence:** 54 scene/audio cases, 36 decoder/graph/cue cases and 18
shared-host cases pass. Independent MIDI/fake-speech PCM references verify
bus mute/gain and live/paused rewiring, including the legacy-reverb bypass
regression. Coverage includes route pins before voice admission, graph
preflight/commit rejection, queued utterance route isolation, graph-owner loss
for active and inactive providers, stale tickets and network activation.
The imported provider UI replay passes 50 events/44 assertions under forced
GC. Its multi-await operations publish explicit completion before the next
transport assertion; this avoids advancing virtual audio while a bridge call
has not yet finished. No fixed sleeps or changed expected output were added.
Backend and sanitizer evidence is recorded below. Final aggregate reruns on
the merged checkout remain outstanding at the user-requested wrap-up.


**Qualification correction:** a late independent activation assertion exposed
that authored graph edits checked effect tails and decoded sources but omitted
dry MIDI/speech inputs. The failing regression changes a muted provider bus
after the requesting document loses local-origin admission. A shared native
graph-edit guard now checks all routed decoded/MIDI inputs and queued/live
speech before source controls publish, and the commit path rechecks it. The
regression checks the combined inputs, then speech alone, and permits the edit after both
providers pause (**D11.3.1**). The initial aggregate/backend/sanitizer evidence
predates this repair; final qualification below must use the corrected binary.


**Concurrent checkout update:** while final aggregate tests were running, an
external commit/pull advanced the checkout to `7ada4d131` (2026-11-03 06:23
local). Its function-local-state implementation and migrated fixtures changed
compiler/test inputs beneath pre-merge executables. The resulting Lambda/UI
failures are retained as stale-run diagnostics, not final qualification. All
63 frozen Scene3D component paths are unchanged; shared-core inputs still
require a fresh build and refreshed bridge/sanitizer/aggregate evidence.

**Wrap-up evidence — 2026-11-03:** on merged checkout `7ada4d131`, all five
audio UI flows pass all six AST/MIR × interpreter/JIT/AUTO combinations with
every-allocation GC and freed-memory poisoning (30 replays). The provider flow
passes 50 events/44 assertions. Supported ASan passes 54 scene/audio, 18 host,
36 decoder/graph/cue and 12 MIDI cases, with one opt-in physical-device skip,
plus the provider UI replay under forced GC. Normal wrappers and the four test
executables are restored after sanitizer work; the normal CLI stays unchanged.
All 63 frozen component paths and 25,850 compiler/test source inputs remain
unchanged through these checks. Dimension lint and diff whitespace pass; the
boundary checker still reports the same six imports (140 deferred against
baseline 165). No allowlist or baseline was changed.

**Paused acceptance boundary:** the user requested wrapping up and pausing
further goal execution. The first full Radiant gate passed before the late
authored activation repair. The later aggregate run crossed the concurrent
merge and is not final qualification. Required next acceptance work is a clean
rebuilt Lambda baseline and complete Radiant baseline against one stable merged
input set. The five representative core failures, including
`proc_mir_mvp_roots`, all pass on the fresh merged host; the earlier scalar
failure is historical until new evidence reproduces it. Provider export,
shared video-track output and ratified capture remain M7 work; wider native
M0–M12 acceptance and deferred M13 remain in scope. Video integration has not
started beyond the plan below.

Evidence: `temp/scene3d-audio-providers/{qualification,source-verification,
merged-input-verification,cli-verification,boundary-comparison,asan-status,
bridge-matrix-status,concurrent-merge}.json`, `scene-merged.log`,
`core-merged-smoke.log`, `authored-gate-before.log`, `asan-{scene,host,player,
midi,live}.log`, `build-normal-restored.log`, `dimension-lint.log`.
The `before-authored-fix/` and `before-concurrent-merge/` artifacts retain
superseded diagnostics; they are not evidence for the final merged binary.

### M7 shared video-track output — next

**Outcome/authority:** existing HTML media joins the document submix and its
single output owner, retaining **D11.3.1** audible admission and
**D5.5.2 / D6.3.3 / D9.5.6** ownership/host boundaries. Preserve native
play/pause/seek/loop, authored mute/volume, source fallback and retained DOM
lifetime. Routing/export policy remains outside the callback and M13 stays
deferred.

**Owner/root evidence:** `rdt_video_avf.mm` currently assigns audible volume to
an `AVPlayer`; its audio never reaches `audio_bus`. Muting a second player
output alone would not establish a shared native clock/provider. The existing
media preparation path already supplies a document-owned local/cache file and
retains transport state. Reuse that acquisition and ownership rather than
adding another network/file authority or viewport device. The macOS reader can
produce linear PCM through [AVAssetReaderTrackOutput](https://developer.apple.com/documentation/AVFoundation/AVAssetReaderTrackOutput);
this is an API basis, not evidence that integration is implemented.

**Finite acceptance/budget:** admit owned bounded PCM with source timestamps
outside the output callback; no file/codec/DOM work or unbounded allocation may
enter that callback. Verify independent audio controls, A/V time, seek/loop and
partition behavior, silent/muted media, admission failure/overflow, native
removal/device loss and document teardown. Preserve existing local/network
activation, metadata and video-frame fixtures before adding named routing.
Long media needs a bounded streaming path or an explicit diagnosed profile;
do not silently retain full-file audio or fall back to a second audible player.
Use focused provider/media/UI cases, then the aggregate gates at the stable
profile boundary. Capture remains contingent on the policy ratification in
proposal §9.3; other native work can continue independently.


## Current worktree checkpoint — 2026-11-03

Resumed in `temp/scene3d-native-goal`, branch
`codex/scene3d-native-goal-20261103`, from `29ecf0695`. Main-checkout Ruby edits
are outside this branch. Build outputs are private; dependency/corpus links
follow Developer Guide §7. No release target that cleans shared artifacts is
permitted in this worktree.

**Qualified component:** macOS video-track audio now joins the document submix
through bounded streaming PCM. The separate AVPlayer output was the integration
gap. The implementation reuses the existing miniaudio ring and preserves
**D11.3.1** admission and **D5.5.2 / D6.3.3 / D9.5.6** ownership. Preparation
stays outside the callback; consumed samples drive A/V time, starvation holds
position and transport/teardown retire readers before releasing storage.

**Acceptance/budget:** focused native controls cover exact stereo PCM, source
PTS gaps/overlaps, bounded partial writes, pause/gain/EOF, wraparound and stalled
producers. Then connect the platform reader and verify A/V transport, source
fallback, activation and actual shared-submix output with the existing native
media/UI fixtures. Use targeted ASan for lifetime/thread boundaries and run the
required aggregates at the stable end-to-end boundary, including the earlier
pending Lambda/Radiant reruns. Record physical-device, release-memory and
cross-platform limits separately. Named video routing and capture permission
ratification follow the shared-output core; do not start capture implicitly.


**Current implementation:** AVAssetReader prepares interleaved 48-kHz stereo
PCM on the control thread. The existing miniaudio SPSC ring retains at most two
seconds; one source packet is bounded to 65536 frames. Finite media up to 24
hours is admitted. Consumed frames drive video image selection and media time;
starvation holds the cursor. AVPlayer remains silent. Pause/seek/loop, live gain,
EOF and decoder/output errors use the shared voice lifecycle. Explicit native
binding reservations share the decoded service's 128-reader/512-MiB accounting;
nonreused reservation identities make stale release harmless. Bindings retire
before their document submix owner. Delayed AVFoundation callbacks retain a
retired observer rather than a freed native video pointer.

**Focused evidence:** all 23 native video controls pass with explicit offline
sample-clock advancement, as do 43 stream/audio controls, 21 document audio
controls and 54 Scene3D audio controls. The text-query runner deliberately uses
the video stub; actual platform decode is covered by the native video target
and CLI. Twelve forced/poisoned-GC CLI replays (two video fixtures across JS
AST/MIR × Lambda interpreter/JIT/AUTO) pass. A local HTTP-origin control passes
14 assertions on each JS backend: unactivated play/unmute/positive gain fail
visibly, muted/zero-gain transport works, and trusted activation enables sound
(**D11.3.1**). The same shared gain setter handles procedural controls and
authored muted changes. Native frame fixtures now consume the offline kernel
instead of waiting for wall time, preserving their existing pixel/PTS checks.
Initial seeks requested while loading or before first play now transfer into
the PCM reader; the regression originally played from zero instead of 0.5 s.
Silent videos preserve the platform clock without reserving PCM. Reservation
refusal and explicit output retirement cannot leave an audible peer or reader.
The 30-second hidden-video replay crosses two complete loops.

AddressSanitizer passes 140 focused native controls (22 video, 43 stream/audio,
21 document and 54 Scene3D). Sixteen ASan UI replays cover shared video,
30-second loops, source replacement/removal, iframe ownership and timeline
completion/lifetime on AST/MIR. Ten focused replays use forced/poisoned GC;
the six larger timeline replays use ordinary GC. Forced-every-allocation GC
made those application fixtures exceed 60 s; the captured stack is in script
allocation/GC, and each passes without that stress knob. Leak detection is
disabled; no LSan, TSAN, release deadline or physical-device claim is made.
Dimension lint, fixture JSON and `git diff --check` pass.
Evidence is under `temp/scene3d-video/`; no release performance is claimed.

**Aggregate evidence before boundary closure:** full Lambda/Input passes
8646/8646 (6534 runtime, 2112 input), including 353 forced-GC stress controls.
Full Radiant exits 0: 9093 passed, 304 configured partial and 2 skipped out of
9399, with zero failing cases. Scene3D is 639/639, text queries 478/478 and UI
754/754. The normal profile is restored. The module gate reproduces exactly the
six previously recorded raw DOM→Radiant imports (140 total versus baseline
165); the stream adds none. Its allowlist remains unchanged.

**Qualification closure:** those six callers bypassed the immutable native
host table (**D9.1.3 / D9.5.6 / D6.3.3**). Reuse the existing repaint entry;
publish borrowed frame/origin, source-boundary, text-control-rectangle and
parameterized URL-attribute queries through that same table. Promote the
existing static URL helper rather than copying it. Acceptance is unchanged
geometry/selection/source/URL behavior, engine-absent defaults and a clean
module gate without baseline edits. Use focused native checks before repeating
both required aggregate gates for this native-provider ABI change.

**Boundary result:** the original module gate now passes at 133 imports versus
baseline 165, with no baseline edit. Focused checks pass: 79 provider/range
controls (including absent-engine defaults, complete-table validation and
concurrent borrowed-query dispatch), 37 integrated geometry/source/scroll
controls and 165 DOM UI controls. The optional standalone source-position
executable cannot link its unchanged data-only dependency: security cache code
requires `heap_register_gc_root_for`, `heap_unregister_gc_root_for` and
`set_runtime_error`. No stub or linker relaxation was added; integrated
source-range cases provide the selected behavior check.

**ASan prerequisite fixed:** the broader instrumented DOM suite exposed
listener-list reallocation in Bootstrap modal dispatch. `fire_listeners` kept
an `EventListener*` across a callback and then read its IDL-handler flag after
`addEventListener` freed the array. The existing mutation repro also reproduces
the UAF. Snapshot scalar flags and root callback/signal values before script;
re-find by registration order after signal lookup, and retire once entries
before user-object lookup can reenter. This follows **D5.5.2 / D6.3.3** precise
ownership and the [DOM inner-invoke order](https://dom.spec.whatwg.org/#concept-event-listener-inner-invoke).
The existing repro is now registered as `dom/event_listener_growth.json`, with
functional, once-getter-reentry and IDL-cancellation controls. Both it and the
original Bootstrap modal pass ASan with forced/poisoned GC on AST/MIR. The full
DOM UI selection then passes 166/166 on each instrumented backend (ordinary GC,
poisoning enabled, leak detection disabled).

**Final qualification:** every stage in `aggregate-final-status.json` exits 0
on the frozen source recorded in `qualified-source-hashes.json`:

- Full Lambda/Input: **8646/8646**, with the documented worker cap of one.
  The default parallel attempt had one Hotwire MIR timeout (8645/8646); that
  exact case passes six isolated runs, including five with heavy-load mode.
- Full Radiant at ordinary settings: **9094 passed, 304 configured partial,
  2 skipped, zero failures** out of 9400. Scene3D is 639/639, text queries
  478/478, DOM UI 166/166 and baseline UI 754/754.
- Original module gate: **133 imports** versus baseline 165; no new imports or
  baseline edit. Dimension lint and `git diff --check` pass.

Normal binaries and archives are restored. No timeout, assertion, golden or
allowlist was weakened. Evidence remains in `temp/scene3d-video/`. The optional
standalone source-position link issue above remains separate and unresolved.

**Next selected native component:** expose exact document-owned video provider
tickets to the existing named-route table, reusing route references and atomic
publication from MIDI/speech. Cover loading/paused/live controls, stale and
foreign tickets, source replacement, route loss and teardown before provider
export. First check early unactivated network play with `preload=none`: inspect
the current error mapping and redundant property synchronization, then change
it only if a focused replay proves a fault. Capture still requires the policy
ratification in proposal §9.3; other native work proceeds independently.

Named video scene routes, provider export, ratified capture,
physical-device/hotplug qualification, deadline/peak-memory profiling and other
platform backends remain subsequent work. Broader M1–M5, M6 depth collision
after M9, M8–M12 and deferred M13 retain the outstanding scope recorded above;
this component does not close the full goal.


### M7 named video routes — qualified 2026-11-03

**Done behavior:** exact document-owned `video` tickets from
`dom.media_info(...).audio_token` reuse the MIDI/speech provider table and
atomic route-reference helper (**S4.9.1 / D5.5.2 / D6.3.3 / D9.5.6**).
Ready, paused and playing sources retain their named bus; rewiring preserves
the PCM cursor. Stale/foreign tickets and exhausted route reservations reject
without changing playback. Graph-owner removal faults the retained source with
`route_lost`, with no audible default fallback.

DOM removal follows the existing retained-media lifetime: it pauses the reader
but keeps its decoder/cursor/ticket while a wrapper retains the element.
Reattachment preserves them. Source reload/replacement, native disposal and
document teardown retire the ticket and route reference (**D5.5.2 / D6.3.3**).
The imported fixture checks hidden video, rendered child-document isolation,
source replacement, meters and these distinct retirement events. Hidden iframe
loading remains outside the tested host profile.

**Prerequisite fixes:** unchanged-property readiness polling no longer clears an
early network play refusal with `preload=none`; HTTP AST/MIR controls preserve
`NotAllowedError` (**D11.3.1**). Primitive constructors now reuse the existing
BigInt canonicalizer for native i64/u64 arguments and guest ToPrimitive results
(**S4.9.1 / D7.2.2**); signed/unsigned endpoint controls reproduce the original
TypeError and verify exact formatting/conversion.

The final review reproduced an omitted video graph-edit guard: after the host
withdrew autoplay permission, an active positive-gain video behind a muted dry
bus could publish an unmuting edit. Shared input eligibility now covers decoded,
MIDI, speech and video providers even when DSP history is silent (**D11.3.1**).
The macOS document test runner now links the actual AVFoundation backend; its
regression covers rejection, muted/paused eligibility and document activation.

**Verification:** focused native controls, video/MIDI-speech flows across all six
JS/Lambda backend combinations with forced/poisoned GC, and supported ASan native
ownership/UI controls pass. The final Radiant gate passes with 9,103 passed,
304 configured partial cases, two skips and zero failures. The Lambda/Input gate
passes all 8,647 cases; subsequent edits leave its engine source unchanged.
Boundary validation retains 133 deferred imports against baseline 165, without
an allowlist/baseline edit. Dimension lint and whitespace checks pass. Frozen
source hashes match the tested state; only checkpoint documentation follows.

**Open behavior / next action:** provider export is the next native M7 component;
§9.3 microphone policy still needs ratification. Physical-device/deadline,
release peak-memory and other video-backend qualification remain open. Earlier
M1–M6 extensions, M8–M12 and deferred M13 remain in the active full-scope goal.

Evidence: `temp/scene3d-video/{video-graph-gate-native-before.log,
gate-*-after.log,gate-ui-normal-status.json,gate-ui-asan-status.json,
routes-final-lambda.log,routes-closure-status.json,routes-closure-*.log,
routes-closed-source-hashes.json,routes-core-carry-forward.json,
provider-export-next.json,checkpoint.json}`.

### M7 provider export — qualified 2026-11-03

**Done behavior:** existing `audio_render` jobs admit document-scoped prepared
MIDI, speech and video tickets with a fresh position and copied bus selection.
A valid-session replay against the committed parser reproduces rejection at
its required clip-event array; the extended input now accepts providers, clip
events or both. One shared provider table serves read, routing and snapshot
admission (**S4.9.1 / D9.5.6 / D11.3.1**).

Each provider prepares one owned finite PCM interval before job publication.
MIDI reuses the synthesizer's immutable-font copy and fresh seek/controller
state; speech copies completed, normalized engine PCM; video reuses the existing
PTS gap/overlap, loop and gain kernel with an independent retained asset/reader.
The existing immutable PCM constructor/admission, sample-zero cue path, virtual
submix, graph and file IO perform the remaining work. Snapshots join the existing scheduler/mixer through owned PCM and release
provider transport pointers before publication. Live edits, close/reload,
removal and device retirement leave admitted output intact.

**Ownership/bounds:** quota ownership is registered before the job pool so
unfinished speech-only jobs retire before their newly created document audio
service (**D5.5.2 / D6.3.3**). Each input reserves a job-length stereo interval;
combined source/event, reader/PCM and output limits reject atomically. Partial
provider preparation closes its temporary assets. Completion/cancellation/scene
and document teardown reuse the existing reader retirement. Render steps remain
bounded; synchronous preparation and release peak-memory/deadline qualification
are recorded separately. The [public contract](../../doc/Lambda_Packages.md#native-scene3d-offline-audio-render-jobs)
defines fields, frozen state, preparation limits and private cue receipts.

**Verification:** independent synth/video ownership controls, copied bus gain,
mixed-input PCM, step partitions, source disposal, network isolation, stale/
foreign/unprepared/quota rejection and teardown pass. Four imported flows pass
all six JS/Lambda backend combinations with forced/poisoned GC; provider WAV
bytes match exactly across modes. Supported ASan passes 176 focused native
controls (one opt-in device skip) and both UI backends; the WAV also matches the
normal profile. The required Radiant gate passes with 9,119 passed, 304 configured
partial cases, two skips and zero failures. Boundary validation stays at 133
imports against baseline 165; dimension lint and whitespace pass. Lambda engine
and `.ls` package source are unchanged from the earlier 8,647-case core gate.

**Open behavior / next action:** USER ratified the capture policy on 2026-11-03
as **D11.3.2**; the approved draft and review record are in the evidence folder.
Starting synthesis within a job, live-history continuation, additional video backends,
physical input/output and release/combined-scene qualification are not claimed
by this prepared-provider profile. Remaining M1–M6 extensions, M8–M12 and
M13 retain the full goal scope. Capture implementation follows in the next
component below; M8 remains the next independent native milestone.

Evidence: `temp/scene3d-provider-export/{base-parser-status.json,
provider-admission-base-parser.log,native-final-*.log,stable-*.log,
ui-normal-status.json,ui-asan-status.json,provider-output-normal.wav,
provider-output-asan.wav,qualification-status.json,qualification-*.log,
frozen-source-hashes.json,lambda-engine-carry-forward.json,
capture-policy-proposal.patch,checkpoint.json}`.

### M7 explicit microphone capture — qualified 2026-11-03

**Authority/outcome:** USER ratified **D11.3.2** on 2026-11-03. Capture needs
explicit procedural acquisition plus OS and per-document host grants; monitoring
starts off and separately obeys **D11.3.1**. The policy approval does not authorize
access to the user's microphone. Preserve **D5.5.2 / D6.3.3 / D9.5.6** and the
existing IO/host waist; pure scene evaluation never opens an input device.

**Finite implementation:** timestamped bounded native PCM with separate SPSC
record/monitor readers, bounded producer work and explicit overrun diagnostics;
OS authorization and device callbacks; document-scoped host grant, explicit
open/status/read/monitor/stop operations; cleanup on stop, revocation, device
loss and document teardown. Host grants do not propagate to child documents or
navigation. Reuse the existing audio device library and output submix.

**Verification budget:** independent PCM/time/gap/wrap/overflow and concurrent
producer controls; deterministic host backend tests for denial/pending/revoked/
unavailable/loss and callback retirement; procedural UI across both JS and all
Lambda tiers with forced GC; supported ASan then required engine/boundary gates
at the stable profile boundary. Physical microphone tests remain opt-in and
separate from policy and simulated ownership qualification.

**Delivered behavior:** `audio_capture_pcm` carries exact sample stamps through
independent fixed record/monitor rings. The producer validates at most 4096
frames, never allocates/waits and drops excess/new overflow input with copied
counters. Host reads return one contiguous interval without synthesizing gaps.
The device adapter asks AVFoundation for consent only after its document grant,
then miniaudio supplies converted stereo 48-kHz f32 input. The OS completion
retains no document, queue or GC pointer (**D5.5.2**). Pending/active input keeps
host polling alive. Permission denial, cancellation and teardown cannot start a
device later; revocation and device loss retire input before freeing queues.

`dom.audio_capture(owner,request)` appends to the neutral catalog without moving
published slots. Exact ticket/count decoding and precisely rooted copied
records/binaries preserve **S4.9.1 / D6.3.3**. `view --microphone` grants only its
initial document, including transformed/paged views; it neither acquires input
nor grants output. The CLI embeds a purpose string through build configuration;
Foundation metadata lookup was verified without a permission request. Monitoring
starts off and uses the existing document submix, with separate recording reads.
Output loss disables the monitor while recording continues. The native quota
owner is registered before its capture borrower, so LIFO teardown remains safe.

**Qualified evidence:** six kernel and nine host/bridge cases pass, including
concurrent overflow/sample identity, malformed/oversized packets, exact counters
above 2^53, pending denial/stop/teardown, independent OS/document grants, input/
output loss, quota exhaustion and copied PCM after close. The normal imported
capture/shared-audio matrix passes 12 replays / 210 assertions across JS AST/MIR
and Lambda interpreter/JIT/AUTO with forced/poisoned GC. Supported ASan passes
146 native capture/audio/scene controls and four imported replays / 70 assertions;
leak detection is disabled. The fresh required gates pass: Lambda/Input
8,647/8,647; Radiant 9,135 passed, 304 configured partial cases, two skips and
zero failures (9,441 total). Module imports remain 133 against baseline 165;
dimension lint, whitespace and added document file links pass. All 28 frozen
source/config/fixture hashes are unchanged after qualification.

**Open behavior / next action:** this closes the selected macOS capture core,
not the full M7 or Scene3D goal. No physical microphone or OS consent dialog was
accessed. Named capture-bus routing follows in the qualified component below. Other OS
backends, physical permission/hotplug and release/combined-scene qualification
remain open, alongside the retained M1–M6 extensions, M8–M12 and deferred M13.

Evidence: `temp/scene3d-capture/{kernel-tests.log,capture-host-final.log,
focused-audio.log,ui-normal-status.json,ui-asan-status.json,
qualification-status.json,qualification-*.log,qualified-source-hashes.json,
document-checks.json,info-probe.mm,checkpoint.json}`.

### M7 named capture monitor routes — qualified 2026-11-03

**Finite outcome:** add capture to the shared provider route/read table under
**D11.3.2 / D11.3.1 / D5.5.2 / S4.9.1**. A pending/active explicitly acquired
capture can pin a generation-checked named bus; live rewiring preserves both
PCM readers. Input recording survives output/graph loss, while monitoring stops
and exposes copied loss/route validity. Stop/revocation/denial/teardown release
route references before the quota owner retires. Prepared export must reject
live capture explicitly; it must never consume recording data or open input.

**Acceptance/budget:** deterministic injected PCM through bus gain/mute/inserts,
live and unmonitored rewiring, stale/foreign/terminal tickets and route-reference
capacity, owner loss/recovery, network graph-edit/output activation fencing,
copied snapshots and atomic export rejection. Reuse one capture backend fixture
across native host/scene tests. Focused normal and ASan capture/provider cases,
both imported JS backends with forced GC, then the required Radiant and module
boundary gates at the stable boundary. Keep the qualified 8,647-case Lambda
gate when core/package source is unchanged. Physical acquisition remains opt-in.

**Delivered behavior:** capture now uses the shared provider route/read table;
it pins a bus while acquisition is pending/active and monitoring is off or on.
Live rewiring changes the existing voice destination at a buffer boundary,
without restarting input or advancing/resetting either PCM reader. Named gain,
mute and ordered delay produce independent numeric PCM controls while recording
returns the original samples. Stale/foreign/session/expected/terminal/reference-
quota rejection preserves the existing binding. Stop, pending denial, revocation
and input loss release the route; callback targets remain alive through the
producer close hook (**D5.5.2 / D6.3.3**).

Graph-owner loss disables the monitor and copies `route_lost`/invalid route
state while recording continues. Explicit rebind/default detach plus monitor
enable recovers. Output loss also keeps recording and its valid named binding;
monitor re-enable clears the copied loss. Dry capture inputs participate in the
existing graph-edit activation fence, so a muted graph cannot bypass **D11.3.1**
after host output activation is withdrawn. Route preparation never grants input
or output. The shared export adapter explicitly rejects live-only capture
snapshots before consuming input or retaining extra readers/output.

**Qualification:** nine native capture-route cases include an imported procedural
replay. The full focused capture/provider/audio set passes 155 cases normally
and under supported ASan with forced/poisoned GC; leak detection is disabled.
The injected imported replay passes JS AST/MIR × Lambda interpreter/JIT/AUTO
(six normal runs), plus both JS backends under ASan. The required Radiant gate
passes 9,144 cases, with 304 configured partial cases, two skips and zero
failures (9,450 total). Strict module-boundary validation remains 133 imports
against baseline 165; dimension lint and whitespace pass. All seven frozen
source/fixture hashes match after qualification. Lambda engine/package/build
source is unchanged from the qualified 8,647-case gate at `d4587e69d`.

**Remaining scope:** named capture bus routing is complete for this profile.
No physical microphone or permission dialog was accessed. Other OS backends,
physical permission/hotplug, hardware timing, release/combined-scene work and
the previously recorded broader Scene3D milestones remain outstanding.

Evidence: `temp/scene3d-capture-routes/{normal-status.json,normal-*.log,
ui-normal-status.json,ui-asan-status.json,qualification-status.json,
qualification-*.log,qualified-source-hashes.json,lambda-carry-forward.json,
document-checks.json,checkpoint.json}`. The earlier `unfinished.patch` is an
archived starting point, superseded by this qualified implementation.

### Remote master integration — qualified 2026-11-03

**Integrated contract:** combine component tip `7168800e8` with published master
`460cf22ea`, including its error-contract and Ruby layout changes. Retain the
explicit bridge, output gate and approved microphone policy under
**D9.5.6 / D11.3.1 / D11.3.2**. Formal Design is version 60.1.0 with a regenerated
index. The capture/routing scope and remaining milestones above are unchanged.

**Qualification:** the merged runtime passes 200 focused native audio/provider
cases, with one opt-in device skip, and 30 imported replays across JS AST/MIR
and Lambda interpreter/JIT/AUTO with forced/poisoned GC. After incorporating the
four published Ruby commits, the fresh Radiant gate passes 9,163 cases, with
305 configured partial cases, two skips and zero failures (9,470 total). All
six imported capture-routing combinations pass again on that final build.
Lambda/Input passes 8,707/8,707; the subsequent Ruby-only changes leave its
runtime/package/parser sources unchanged. Strict module-boundary validation
passes with 133 imports against baseline 165; dimension lint, formal-index and
whitespace checks pass. All 75 integration file hashes remain stable through
qualification before this documentation receipt.

**Build limit:** the all-target baseline build exposed a duplicate PDF fixture
reader; reusing `file_read_all` removes the conflicting symbol and all 33 PDF
tests pass. The broader all-target build still stops at the existing standalone
source-position fixture's missing GC-root/error-runtime linkage. Its fixture,
project entry and affected runtime files match published master; no no-op
rooting stubs or test suppressions were added. Required Lambda/Input and Radiant
gates run independently and pass as recorded above.

**Retention:** qualification logs, runners, source hashes, JSON reports and the
earlier component evidence are archived outside the retiring worktree under
`temp/scene3d-merge-20261103-7168800e8/{checks,reports,runners,evidence}`.
No physical microphone or permission dialog was accessed. The broader Scene3D
goal remains unfinished at the component boundaries recorded above.

## 2026-12-23 · Expanded Scene3D audio capacity

This update supersedes the earlier M7 live capacity figures. The existing
Lambda scene adapter remains the scripting boundary under **D9.5.6v2**.

| Resource | Earlier live limit | Updated live limit |
| --- | ---: | ---: |
| Clip assets per scene | 16 | 4,096 |
| Sources per scene | 32 | 256 |
| Buses per scene, including master | 16 | 64 |
| Pending or retiring events per scene | 64 | 4,096 |
| Shared mixer voices | 96 | 256 |

Scene initialization raises the document reader and reservation ceiling to
8,704. A full bank, an armed source per voice and a full queue of prepared
starts use 8,448 slots. Other document readers, streams and offline jobs
compete for this capacity and the retained PCM budget. The default is
512 MiB, adjustable by the native host. Documents without Scene3D start
with 128 readers and a 96-voice submix limit. Offline plans retain 32
sources and 64 events. Live requests retain the 32-command atomic batch
and 256-entry completion history.

Under **D5.5.2 / D6.3.3**, the control thread grows the clip table, prepares
readers and retires displaced samples. Shared PCM is charged once until
its last accounted reader is released. The callback takes the earliest
sample deadline from a bounded heap, breaking ties by event ID. Held scene
events reenter the heap when the clock permits. Native producers can feed
48 kHz stereo float rings and schedule their first sample on a document
frame through a bus. Audible starts retain **D11.3.1** activation checks.
The script adapter still takes encoded clip bytes. See the
[native producer contract](../../radiant/README.md#native-pcm-producer).

**Verification** used the debug build with offline audio. The 60 native
audio tests, 36 document audio and capture tests, eight UI audio fixtures
(222 assertions), physics/audio fixture (9 assertions) and native archive
closure passed. The Lambda script in `make test-scene3d-audio-capacity LAMBDA_ROOT=..`
passed 12 assertions at all four scene limits together, including overflow
rejection, 8,448 readers before cancellation and 4,351 after cancellation
and one asset drop. The script used short clips. Throughput of repeated
full snapshots, hardware latency and sustained release performance on a
normal PC remain unqualified.

The broader native gate hit [RI-300](../Radiant_Issue_Ledger.md#ri-300).
After supplying the missing executable link dependencies in
[RI-328](../Radiant_Issue_Ledger.md#ri-328), layout comparison passed 3,851
static cases and 630 script cases, with six skips and the recorded
`dom_view_role_nested` mismatch at 44.4% element agreement. No references
or tolerances changed.
