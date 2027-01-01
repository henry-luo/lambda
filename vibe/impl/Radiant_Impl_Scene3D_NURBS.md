# Scene3D NURBS implementation plan

**In progress · 2027-01-01.** [Design and API contract](../radiant/Radiant_Design_Scene3D_NURBS.md) · [USD composition and codecs](../Lambda_Design_Scene_USD.md) · [Formal semantics](../../doc/Lambda_Formal_Semantics.md) · [Formal design](../../doc/Lambda_Formal_Design.md)

## Current checkpoint

- **Goal.** Deliver native Scene3D NURBS modeling, input, output, UI editing and model LODs. Render and interact with cached polygon meshes.
- **Baseline.** 2027-01-01, Lambda-opus master `4355bb870`, lambda-input `008299f95`, Radiant `ad86017d9`. Changes span the parent checkout and the separate lambda-input worktree. Radiant consumes ordinary Scene3D values.
- **Settled by the user.** The analytic model survives every preview, LOD change and mesh export. Runtime display and interaction use polygonal derivatives. The analytic model remains usable without USD.
- **Profile.** See [NURBS modeling](../../doc/Lambda_Packages.md#nurbs-modeling) for current names, limits and units. The native adapter uses precise roots under D6.3.3. Geometry processing and script edits are pure under S12.1.1v5.
- **Ownership.** D9.1.1v4, D9.1.2v2, D9.1.3v2 and D9.5.6v2 govern the shared kernel, codecs and renderer. S9.1.2 and S12.1.5v2 govern editable snapshots and presentation state.
- **Status.** First working path in place. The new [native evaluator](../../lambda-input/lib/nurbs.cpp) and [USD codec](../../lambda-input/lambda/input/input-nurbs-usd.cpp) feed [lambda.scene.nurbs](../../lmd/package/scene/nurbs.ls), [scene preparation](../../lmd/package/scene/model.ls) and a [Lambda editor](../../lmd/package/scene/nurbs_editor.ls). The numbered milestones remain the target scope. See below for outstanding work.
- **Evidence inspected.** Scene constructors and validation, modeling adapters, polygon and ray helpers, DOM mounting, physics and LOD contracts, OpenUSD schema references. See the integration map below.
- **Evidence.** Native debug `make build` succeeded. Radiant rendered the [canopy example](../../test/demo/scene3d/nurbs.ls) at 512 triangles on L1. A local authoring workflow inserted a U knot, changed a weight, cut a hole, saved and reopened Mark → USDA → USDZ and produced a GLB. The reopened USDZ rendered with the opening and 2,116 L1 triangles. The workflow generated a normalized scene with three resident levels and a separate fixed mesh resource. A surface pick refined to an object-space residual of 5.6e-10. A rational arc exported to USDA and loaded as line segments. No external USD reader, baseline suite or performance gate has qualified these changes.
- **Native snap checkpoint.** `make build` passed. The saved canopy pick from `[1.4,5,0]` along `[0,-1,0]` matched the previous script result in every field. Doubling the direction halved the distance parameter. Rays through the opening and beyond the mesh returned null. These results were identical with `LAMBDA_GC_FORCE_EVERY=1` and `LAMBDA_GC_POISON_FREED=1` (D6.3.3). The nearest-triangle search remains linear.
- **Next action.** Qualify the numerical and editing paths below, including a rational quarter circle and an asymmetric patch in an independent USD reader.
- **On resumption.** Record owner revisions, files changed, last completed gate, failure evidence and next action here. Keep detailed results beside their milestone.

### Delivery status

A checked item below indicates implemented functionality. Partial milestones stay open until the full item and its exit evidence are complete.

| Milestone | Implemented | Remaining |
|---|---|---|
| 1 | Native double basis and derivatives, validation, scalar evaluation, Mark save/reopen | Public batched evaluation and independent numerical qualification |
| 2 | Dyadic refinement, one-sided crease normals, UV and parameter arrays, ID and inline preparation | Local adaptive cells, explicit mesh bounds and cross-scene cache |
| 3 | `update`, homogeneous `insert_knot`, editor drag and numeric fields, undo/redo, triangle `hit` and fully native local `snap` | Control remaps, shared versus local edit commands, automated event replay |
| 4 | Closed and periodic net checks, rational trim flattening, strip triangulation with holes, rectangular opening UI | Cross-patch adjacency and seam schedules, trim orientation policy, arbitrary UV trim editor |
| 5 | Recipe presets, editor cache, resident LODs and fixed mesh collision resource | Atomic collider replacement in a live world, contact replay and release measurements |
| 6 | Static single-prim USDA, one stored USDA layer in USDZ, CLI conversion and viewing, explicit GLB bake | Independent OpenUSD interoperability, composed stages and namespaced recipes |
| 7 | Gallery tile, rendered examples, [package guide](../../doc/Lambda_Packages.md#nurbs-modeling) | Focused and aggregate suite qualification and performance data |

## Integration map

Paths in this table exist at the baseline. New paths in the milestones are proposed. Each owner registers its own build inputs and tests.

| Owner and entry point | Change |
|---|---|
| lambda-input [polygon tessellation](../../lambda-input/lib/polygon_tessellation.hpp), [predicates](../../lambda-input/lib/procgen/predicates.h), [Delaunay](../../lambda-input/lib/procgen/delaunay.h) | Share numerical helpers with a new CPU kernel. The simple polygon and unconstrained Delaunay APIs alone do not enforce trim edges and holes. |
| Lambda [science adapters](../../lambda/runtime/lambda-eval-science.cpp), [registry](../../lambda/runtime/sys_func_registry.c), [declarations](../../lambda/lambda.hpp) | Follow the existing mesh batch calls for checked numeric input and rooted result construction. Keep the NURBS evaluator in one provider. |
| [Scene constructors](../../lmd/package/scene.ls), [validation](../../lmd/package/scene/model.ls), [asset rewriting](../../lmd/package/scene/asset.ls), [DOM mounting](../../lmd/package/scene/dom.ls) | Add authored geometry support and a shared preparation path. Mount only prepared drawables. |
| [Radiant Scene3D](../../radiant/radiant/scene3d/scene3d.cpp), [LOD contract](../../doc/Lambda_Packages.md#visibility-and-object-lod), [physics](../../doc/Lambda_Physics.md#referenced-collision-geometry) | Reuse retained meshes and cooked colliders. Add backend changes only for demonstrated gaps in update, selection or publication. |
| [Scene GLB](../../lmd/package/scene/glb.ls), [native formatter](../../lambda-input/lambda/format/format-gltf.cpp), [input model cases](../../lambda-input/test/test_input_model_gtest.cpp) | Route explicit polygon bakes to the existing exporter. Connect analytic I/O to the USD codecs as they become available. |

## Delivery order

Start with a headless patch, draw it as a mesh, then add editing and collision. The first useful delivery is an editable open patch with one visual mesh and a native value round trip. Trimmed surfaces, UI operations, model LODs, collision and analytic USD exchange remain part of the full objective.

| Milestone | Depends on | Evidence required to close |
|---|---|---|
| 1. Values and evaluation | Existing math and input services | Independent curve and patch results, errors and value round trips |
| 2. Mesh preparation | 1 | Headless and Radiant views of the same generated buffers |
| 3. Editing and selection | 2 | Interactive edit, cancel, undo, save and reopen replay |
| 4. Seams and trims | 2, then 3 for editing | Closed and periodic cases, joined patches and an editable cutout |
| 5. LOD and physics | 2, then 4 for trimmed cases | Model derivatives, resident cost, stable contacts and correct openings |
| 6. Interchange | 1 plus USD codecs, 2 for GLB, 4 for trims | Independent USDA and USDZ reopen and explicit GLB bake |
| 7. Integration | 1–6 | End-to-end canopy, regression results and release measurements |

## 1. Values and evaluation

- [x] Add `lmd/package/scene/nurbs.ls` with curve-set and patch constructors, field validation, evaluation and edit operations. Keep it independent of the top-level scene module to avoid an import cycle. Validate standalone geometry without a camera. Preserve absence of optional fields across serialization.
- [ ] Add the shared numerical provider under `lambda-input/lib/` with read-only buffer views, checked counts and caller-owned results. Use a single curve basis evaluator for curves, patch directions and rational trims. Validate knot slices, multiplicities, active domains, finite coordinates, weight bounds and all index products before allocation. Bound order, total controls, samples, scratch space and output bytes. Expose explicit errors with the failing field, curve, axis or span.
- [x] Implement span lookup, repeated knots, the final endpoint, double-precision basis values and derivatives, homogeneous accumulation and rational division. Evaluate a tensor product with V advancing fastest. Separate left and right derivatives at breaks. Detect singular weights and normals. Document accepted orders and forms before release.
- [ ] Expose batch evaluation through the existing native math adapter pattern. Keep per-sample loops in the kernel. Use precise `RootFrame` and `Rooted` handles during allocating conversions under D6.3.3. No retained runtime pointers or direct Radiant calls. Register new sources in the owning build configuration.
- [ ] Exercise ordinary Mark formatting and parsing of complete geometry values. Compare types, control order, weights, knots and ranges including omitted weights. Keep Mark syntax and USD type conversion separate under D10.1.1–D10.1.3.

**Exit evidence.** Compare the quadratic rational arc against the unit circle and its exact midpoint. For the [asymmetric canopy](../Lambda_Design_Scene_USD.md#example--a-shared-canopy-and-a-local-edit), verify the independent polynomial `(4u, 2 + 4u(1−u), 2−2v)`, its derivatives and the midpoint `(2,3,1)`. Cover multiple curves of different orders, clamped endpoints, invalid counts, decreasing knots, nonfinite values and unsupported weights. Declare scale-aware tolerances before comparison. Run both Lambda execution tiers and forced GC on the same fixtures.

## 2. Mesh preparation

- [ ] Add a tessellator beside the shared evaluator. Begin with a deterministic grid per nonempty knot span, then implement adaptive subdivision with an agreed edge split schedule. Emit disjoint curve segments, indexed patch triangles, normals, UVs, bounds and optional per-corner source parameters. Keep seams and discontinuities distinct. Reuse [sweep](../../lmd/package/scene/mesh.ls) for explicitly requested solid tubes.
- [ ] Expose `nurbs.tessellate` and `scene.prepare` per the design. Resolve forward resource references before lowering. Deduplicate by source identity, revision, sampled state and recipe. Cache outside pure model values. Preserve IDs for one-to-one replacements and return mappings for split draws. Validate expanded counts before committing resources. Keep existing scene buffer, topology and camera checks intact.
- [x] Factor preparation, validation and default expansion so `validate`, `normalize` and `prepare` share the same decisions without recursive normalization or repeated tessellation. Update the loader's explicit tag and reference rewriting where needed. Preserve nested trim data through rewriting. Ensure no analytical child passes through an unknown-tag fallback.
- [ ] Use `scene.dom.create_markup` for prepared typed buffers. Exercise the ordinary scene projection, material, culling, shadow and context recovery paths. Exclude correspondence arrays from the DOM. Keep old buffers available until the replacement succeeds under D5.5.2 and D5.5.3.

**Exit evidence.** Compare a prepared canopy to a directly supplied buffer using the same camera and material. Check winding, bounds, normal direction, index ranges, triangle area and coverage. Verify transforms and repeated instances share geometry, rotation alone causes zero retessellations, and a failed replacement leaves the visible mesh intact. Include an unchanged polygon-only scene.

## 3. Editing and selection

- [ ] Add value-based edit operations under `lambda.scene.nurbs` and a Lambda Script editor component under `lmd/package/scene/`. Provide a runnable modeling view with camera orbit, control net and knot displays, point selection, constrained drag, numeric coordinates and weight edits, insert-knot controls, undo/redo, save and reopen. Isolate UI overlays from the saved model. Use existing DOM events and scene camera controls under S12.1.3v6 and D9.5.6v2.
- [ ] Implement knot insertion in homogeneous coordinates. For patches, insert along every affected row or column. Return new control indices or clear ambiguous selections. Separate shape-preserving insertion from edits that change the shape. Use the selected control's basis support to invalidate spans and propagate changed edge splits to neighbors.
- [ ] Use [camera rays and barycentric weights](../../lmd/package/scene/camera.ls#L38). Reuse the [mesh ray path](../../lmd/package/scene/blender.ls#L854) where its packed input applies. The native result identifies the triangle and distance. Recover weights for that triangle with `camera.triangle_hit`. Keep the distance parameter under inverse instance transforms. Use [point and segment picking](../../lmd/package/scene/picking.ls#L51) for handles and hull lines. Resolve hits through the current displayed mesh and reject stale mappings.
- [x] For precision tools only, retain the native triangle weights, interpolate the patch parameters, refine against the source and check trim membership and convergence in one call. The [host adapter](../../lambda/runtime/lambda-eval-science.cpp) copies only the winning triangle's parameter pairs into a numerical seed under D6.3.3. The [kernel](../../lambda-input/lib/nurbs.cpp) has no host dependency under D9.1.1v4. A runtime pick requires no surface evaluation.
- [ ] Consider other candidate spans using conservative bounds. During a drag stage a preview, commit one validated change on release, and discard late results on cancel, undo or revision mismatch.

**Exit evidence.** Replay shared and local edits on two instances, including nonuniform transforms. Check point identity, unchanged curves after knot insertion, saved control data, undo/redo and cancel. Confirm rejected edits preserve the prior state and runtime selection performs zero analytic evaluations.

## 4. Seams, closed forms and trims

- [ ] Implement closed and periodic profiles with control, weight and knot checks. Add explicit edge adjacency and direction, synchronize boundary samples and preserve creased normals. Establish a deterministic rule for shared edge positions. Reject incompatible joins beyond tolerance.
- [ ] Validate trim array slices, homogeneous coordinates, ordered loop connectivity and orientation. Subdivide rational trim curves in parameter space while checking error after lifting to the surface. Split at crossings with span boundaries. Define the accepted nesting and touching cases. Reject ambiguous loops and report their indices.
- [ ] Add a constrained triangulation path that retains trim boundaries and classifies holes. Reuse existing predicates and simple-region tessellation where admissible. Verify the final boundary and remove exterior regions before emitting surface triangles. Never fall back to a filled untrimmed mesh. Handle boundary singularities with validated limits or diagnostics.
- [ ] Expose trim creation, point and weight editing, loop closure and removal in the editor. Show a parameter-space view beside the 3D preview. Invalidate affected spans and offer undo for each committed loop change.

**Exit evidence.** Exercise a periodic cylindrical surface, opposing seam directions, a sharp join, a rational hole crossing spans, nested loops, collapsed edges and invalid crossings. Compare boundary coordinates and coverage against analytic fixtures. Probe both sides of each cutout with rays and inspect matched captures. Require no cracks or stray triangles through a hole.

## 5. Model LODs, caching and physics

- [ ] Add model recipes for L0, L1, L2 and a separate collision tolerance. Generate each from the analytic source. Include quality settings, trim revision, seam dependencies, evaluator version and units in persisted cache identity. Keep source revision and instance transforms separate. Track retained bytes and evict only unused derivatives. Measure sampled errors independently of the refinement points.
- [ ] Build existing `scene.lod` groups with stable source mapping, increasing thresholds and hysteresis. Keep joined edges compatible. Provide an editor level selector with error, triangle and memory statistics. Account for all resident levels and L0 shadows. Resolve active geometry for picking with the same view and hysteresis state as drawing. If the selected level is unavailable through the host, expose a copied selection record via the established adapter.
- [ ] Create a dedicated `physics.geometry` resource outside the LOD groups. Use fixed or kinematic mesh colliders with zero density, or lightweight proxies. For dynamic objects select primitives or convex parts. Validate mesh orientation, welding, contact budgets, openings and authored sidedness. Keep cooked data across camera and material changes.
- [ ] Stage a shape edit with its recooked collider and publish compatible revisions at a tick boundary. Reuse existing update and failure handling where possible. If coordinated replacement is unavailable, add it in the owning runtime before enabling edits during active simulation. Prevent partial publication on failed cooking.

**Exit evidence.** Cross each distance boundary in both directions, including jitter. Record visual selection, geometry reuse, pick identity, collider generation and contact traces. Require zero camera-triggered recooks. With the same fixed steps, compare a resting body's trajectory to a fixed-camera control. Pass a probe through the trimmed opening and collide with its rim. Repeat after a successful edit and a failed recook.

## 6. Analytic interchange and polygon export

- [ ] Map authored values through the shared USD layer representation. Keep `NurbsCurves`, `NurbsPatch`, weights, knot vectors, forms, trim data and time samples at their declared precision. Preserve metadata and unresolved field opinions. Validate complete geometry after composition. Explicitly report unavailable features or conversion loss.
- [ ] Start with a single USDA layer, then references and the two-canopy sample. For USDZ use the [package profile](../Lambda_Design_Scene_USD.md#usdz-package-profile) and its dependency resolver. Track binary Crate coverage separately. Keep unimplemented codec gates open even when in-memory mapping passes.
- [ ] Save layer edits from the source revision, bypassing preview meshes. Support model-level recipes as optional namespaced metadata. For mesh export select a level or explicit tolerance, prepare the requested polygon data, resolve LOD groups to that selection and call `scene.glb.encode`. Keep document-level GLB operations unchanged. Omit editor overlays and physics-only data from visual bakes.

**Exit evidence.** Reopen both authored formats with a pinned OpenUSD build and in Lambda. Compare schema, order, net layout, weights, trims, typed values, references and layer changes. Reopen GLB independently and compare geometry, bounds and material assignment to the selected bake. Saving at different preview levels must give semantically identical analytic layers. Report each codec and operation separately.

## 7. Integration and qualification

- [ ] Run the [completion scenario](../radiant/Radiant_Design_Scene3D_NURBS.md#8-completion-scenario) through the modeling UI and from a headless Lambda script. Exercise undo, cancellation, context recovery, reload, shared instances, stale completions and failed publication. Confirm no source or history references survive document disposal unintentionally.
- [ ] Register focused native kernel and codec cases in lambda-input, script fixtures with matching `.txt` goldens in [the discovered Scene3D directory](../../test/test_lambda_gtest.cpp#L69), and graphics replays in [cases.inc](../../test/scene3d/cases.inc). Include negative admission cases and forced-GC coverage. Record offline and graphics-backed results separately.
- [ ] Run the owner checks and relevant focused suites below, then the Lambda and Radiant baselines at the milestone. Record existing failures independently. Document supported profiles, limits and examples in the package reference only after qualification.
- [ ] Compare release builds on the same hardware, camera path, viewport, materials, shadows and scene population. Measure cold preparation, warm reuse, drag-to-preview and release-to-commit latency, p50/p95 frame times, triangle counts, uploads, recooks, CPU and GPU peak and resident bytes. Compare prebuilt equivalent buffers with the prepared path and repeat with many shared instances. Record sample counts, tolerances, captures and any misses. Establish a baseline before setting speed or memory targets.

### Planned checks and evidence

Read [Developer Guide §7](../../doc/dev/Developer_Guide.md#7-worktrees-and-agent-gotchas) before building. Use a release build in the main checkout for performance. Keep artifacts in `temp/scene3d-nurbs/`. Follow [the test map](../../test/README.md) for fixture discovery and corpus setup.

| Check | Scope |
|---|---|
| `make check-module-boundary` | Provider and ownership boundaries |
| `./test/test_input_model_gtest.exe` after building the input runner | Native model input and interchange cases |
| `./test/test_lambda_gtest.exe` with the registered NURBS case filter | Package values and errors in interpreter, JIT and forced-GC configurations |
| `make test-scene3d` | Scene3D and event replays plus native Scene3D unit tests |
| `make test-lambda-baseline` and `make test-radiant-baseline` | Aggregate regressions reported separately from focused cases |

Close each milestone with tested owner revisions, build mode, commands, results, supporting artifacts and remaining limitations. Keep a matrix for stand-alone authoring, evaluation, UI editing, each visual level, collision, analytic I/O and mesh export. A successful parse alone cannot close any rendering or editing milestone.
