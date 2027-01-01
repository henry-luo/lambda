# Native NURBS modeling and mesh runtime for Lambda Scene3D

**Design direction confirmed by the user · 2027-01-01.** Native NURBS for modeling and polygon meshes for runtime rendering and interaction. The [package reference](../../doc/Lambda_Packages.md#nurbs-modeling) lists the implemented subset. The sections below also cover planned capabilities. Implementation is tracked in the [Scene3D NURBS plan](../impl/Radiant_Impl_Scene3D_NURBS.md). This design adds no formal language ruling.

**Scope.** Scene3D curves and surfaces, analytic input and output, UI editing, model LODs, picking and collision. [USD scene composition](../Lambda_Design_Scene_USD.md) is one client. An ordinary [Lambda scene](../Lambda_Pkg_Scene.md) can author a patch without opening a stage.

**Spec linkage.** [Formal semantics](../../doc/Lambda_Formal_Semantics.md) and [formal design](../../doc/Lambda_Formal_Design.md) govern these boundaries.

| Sections | Rulings | Constraint |
|---|---|---|
| 1–3 | S9.1.2, S12.1.1v5, D9.3.4 | Model snapshots have value semantics. Construction, evaluation and mesh generation are pure. |
| 4–5 | S12.1.3v6, S12.1.5v2, D5.5.2, D5.5.3, D9.5.6v2, D10.1.7 | The editor owns edits, Radiant retains presentation data and a frame observes one published revision. |
| 6–7 | S7.4.5v4, S12.4.1v3, S14.3.1v3, D9.1.1v4, D9.1.2v2, D9.1.3v2, D9.1.4v2, D11.1.2 | Acquire resources through the input service. Keep shared geometry, native codecs, package code and rendering with their owners. |
| 6 | D10.1.1, D10.1.2, D10.1.3 | Ordinary Mark values use the Mark route. A future domain file format needs its own name and extension. |

## 1. One editable model, several derived meshes

A non-uniform rational B-spline (NURBS) stays editable as control points, weights, basis orders, knots and parameter ranges. Sampling is a consumer operation. The same object should work in a small Lambda scene, a referenced asset and an exported USD layer.

```mermaid
flowchart TD
    IO[Native scene or USD layer] <--> M[Editable NURBS geometry]
    UI[Lambda modeling UI] <--> M
    M --> T[CPU tessellation]
    T --> V[Visual meshes L0 / L1 / L2]
    T --> C[Collision mesh or simpler proxy]
    T --> E[Explicit mesh export]
    V --> R[Radiant rendering and shadows]
    V --> P[Runtime picking]
    C --> F[Physics and collision queries]
    P -->|source ID and parameters| UI
```

Keep the control net authoritative. Generate the meshes offline, on first use or after a relevant edit. A packaged runtime can ship only the meshes and the mappings it needs. Opening such a mesh-only asset provides polygon editing. Recovering the original NURBS requires the saved source.

This choice lets a rigid model move through a scene without reevaluating its basis or rebuilding its collider. It also introduces approximation error, build time and memory for each resident mesh. A continuously deforming model may justify a different way to update vertices after measurement. Direct GPU patch rendering is outside this design. Runtime consumers always receive conventional geometry.

## 2. Scene values and exchange fields

### Example — a rational quarter circle

```lambda
let arc = <geometry type: 'nurbs-curves', id: "rim",
    curveVertexCounts: [3], order: [3],
    knots: [0.0, 0.0, 0.0, 1.0, 1.0, 1.0], ranges: [[0.0, 1.0]],
    points: [[1, 0, 0], [1, 1, 0], [0, 1, 0]],
    pointWeights: [1.0, sqrt(0.5), 1.0]>
```

At parameter 0.5 the point is `(√0.5, √0.5, 0)`. A line preview approximates the circle. Writing the authored geometry as `NurbsCurves` preserves the rational curve. For a canopy, use `type: 'nurbs-patch'` with the two directional bases below. Both spellings share the same schema adapter as the corresponding imported prim.

| USD schema | Contract in Lambda |
|---|---|
| [NurbsCurves](https://openusd.org/release/api/class_usd_geom_nurbs_curves.html) | One or more curves. Keep `curveVertexCounts`, `order`, concatenated `knots`, `ranges`, `points`, optional `pointWeights`, widths, normals and interpolation metadata. Never join adjacent curve slices. |
| [NurbsPatch](https://openusd.org/release/api/class_usd_geom_nurbs_patch.html) | Preserve `uVertexCount`, `vVertexCount`, each axis's order, knots, range and form, and the complete net. Store U rows and V columns with index `u * vVertexCount + v`. Use an asymmetric fixture to catch transposition. |
| Patch trims | Preserve `trimCurve:counts`, `orders`, `vertexCounts`, `knots`, `ranges` and homogeneous `points` under the same namespace. These points describe curves in parameter space. Keep loop boundaries, orientation, holes and weights. |

**Admission.** Evaluate complete composed geometry. Use order = degree + 1. For each curve or axis with N controls and order K, require N + K finite, nondecreasing knots. Check order, multiplicities, nonempty spans, range limits, array arity, checked products and optional weights. Preserve repeated knots. Begin evaluation with positive finite weights, implicit ones when absent, and ranges within the active basis interval `[knots[K−1], knots[N]]` using zero-based indexing. Preserve otherwise valid data outside this evaluator profile. Validate closed and periodic seam constraints against the authored controls and knot spacing. Never invent missing control points.

[The canopy example](../Lambda_Design_Scene_USD.md#example--a-shared-canopy-and-a-local-edit) shows a 3 × 2 patch. Use the same geometry inline in a drawable or under `<resources>` with an ID. A patch supplies a mesh. A curve set supplies separate polylines or a requested ribbon or tube mesh. A curve has no implicit collision thickness.

A model may carry an explicit seam table linking two patch edges and their parameter directions. Record whether an edge is smooth or creased. Imported surfaces without this information remain independent unless the author joins them. Mere spatial proximity does not establish shared topology.

### Lambda surface

| Operation | Result and guarantees |
|---|---|
| `nurbs.curves(fields)`, `nurbs.patch(fields)` | Validated analytic `<geometry>` elements using the same fields as markup. |
| `nurbs.evaluate(g, parameters)` | Curve index and t, or patch u and v, yield object-space position, first derivatives and a normal where defined. Surface evaluation reports trim membership. |
| `nurbs.update(g, change)` | Replacement geometry. Invalid edits leave the prior value usable. Affected spans and control-index remaps remain planned. |
| `nurbs.tessellate(g, options)` | Buffer geometry, source correspondence and sampled quality statistics. Errors propagate to the caller. Separate bounds are planned. |
| `scene.prepare(authored, options)` | Ordinary Scene3D scene plus mappings. Build visual levels with `nurbs.levels` and a fixed collision resource with `nurbs.collision`. |
| `scene.normalize(authored)` | Same prepared scene with default settings. Existing polygon scenes keep their current path. |

The source document is a caller-owned value. Preparation never overwrites it. An edit changes the revision of that geometry. Object placement, material and camera changes have separate identities. A shared geometry ID names a resource in the scene. In a USD stage, the layer and prim path identify the source of an edit even when several composed paths use that resource.

**First implementation.** The kernel supports orders 2 through 16 and positive weights. It refines all nonempty spans on a patch to the same dyadic depth, subject to work and vertex budgets. Error estimates come from samples. Trim polygons use an even–odd fill rule. The editor caches requested LODs for one active revision. Runtime scenes can retain prebuilt LOD groups and a separate fixed collider. Joining adjacent patches, editing arbitrary trim loops in a UV view, and live replacement of a running physics shape remain design targets.

**Exchange boundary.** A shared field table in [lambda-input](../../lambda-input/lambda/input/input-nurbs-usd.cpp) handles a standalone static prim and one-layer USDZ packages. It is deliberately limited to geometry. Unsupported authored fields fail the USD export. General layers, composition, time samples, primvars, widths and normals for curves remain in the [USD proposal](../Lambda_Design_Scene_USD.md).

## 3. From basis functions to buffers

**Evaluation.** Evaluate the rational basis in homogeneous double precision, including first derivatives and one-sided limits at discontinuities. Reject singular denominators. Derive surface normals from the partial derivatives with orientation accounted for. Handle degenerate poles through well-defined limits or return a diagnostic. Preserve authored precision separately from GPU precision.

**Tessellation.** Split at nonempty knot spans, refine against explicit chord and normal tolerances and synchronize shared edge subdivisions. Retain parameter coordinates for UV generation and picking. Respect discontinuities and avoid cracks, including across explicitly matched patch boundaries. Trim in parameter space with constrained boundaries before lifting triangles to the surface. An unsupported trim must fail accurate projection. A preview of the control net must be explicitly requested and labelled. A filled hole is a geometry error.

**Consumers.** Emit separate line strips or indexed segments for curve previews and indexed buffers with normals for surfaces. A requested solid tube can use [`scene.mesh.sweep`](../../lmd/package/scene/mesh.ls) with stated radius and caps. Preserve width semantics or report an approximation. Share tessellation across instances with the same geometry, sampled values and quality settings. Cache by those inputs, including trims and orientation. Bound evaluation work, subdivision depth, vertices, indices and memory. Fail before publishing an over-budget result. Physics and export use fixed object-space tolerances independent of the viewer camera.

**Quality contract.** Give every recipe an object-space distance tolerance, a normal-angle tolerance in radians for smooth spans, and work and output caps. Measure boundary error as well as interior error. An instance scaled by a factor of ten magnifies local distance error by the same factor. For a requested world bound, use a conservative bound on the transform's largest stretch and select a sufficiently fine recipe. Preserve sharp edges by splitting normals. Reuse identical boundary positions at seams even when UVs or normals require separate vertices.

Report whether deviation is sampled or conservatively bounded. A few midpoint samples cannot certify a maximum error. A consumer requiring a certified bound must reject an estimate. If the requested quality exceeds limits, report the offending geometry, span, requested tolerance and exhausted budget. Keep the previous valid derivative. Reduce quality only through an explicit preview recipe.

**Correspondence.** Store source geometry and revision, patch or curve index, primitive index and the parameter values of the primitive's corners. Store these separately from material UVs. Retain per-instance identity outside the shared mesh. For a triangle hit, interpolate the corner parameters with its barycentric weights. This gives a starting point for editor refinement. A runtime hit is still the hit on the displayed mesh.

**Precision picking.** Under S12.1.1v5 and D9.1.1v4, `nurbs.snap` submits the patch, displayed mesh, parameter pairs and object-space ray in one native call. The host mesh kernel retains the nearest triangle's weights. The shared NURBS kernel interpolates the initial parameters and solves `S(u,v) = origin + t * direction` using the patch derivatives. It prepares axes and trim boundaries once, checks the initial residual and allows up to ten Newton updates. It preserves the original direction scale. A miss, out-of-domain step, failed convergence, negative ray parameter or trimmed result yields null. The caller must supply a mesh from the same revision. Ordinary `nurbs.hit` stays mesh-only.

## 4. Editing in the Lambda UI

The editable source is a Scene3D NURBS geometry value, usable without a USD stage. Retain its identity, basis, control net, weights, ranges, trims and LOD settings across save, reopen and undo. USDA and USDZ use the analytic schemas for geometry. Keep Lambda-specific LOD recipes in namespaced metadata when requested. Exporting a mesh for another tool leaves the source intact.

The Lambda editor shows the control net and trim curves over a tessellated preview. Select handles by geometry identity and control index within a revision. Support dragging points, editing weights and knot values, shape-preserving knot insertion and editing trim loops. Topology edits must remap selections or clear invalid ones. A shared asset edit updates its users. A local edit requires an explicit override or separate geometry value.

During a drag, update a coarse preview of affected knot spans and their shared boundaries. Commit one validated edit on release and rebuild affected derivatives. Cancel restores the prior snapshot. Discard stale asynchronous results by revision. Keep the UI interaction state separate from saved geometry under S9.1.2 and S12.1.5v2.

Control handles, hull lines and trim loops are presentation overlays. Keep them out of exports, physics and shadow passes. Highlight the active source and indicate when an edit affects multiple instances. Editing one control in a USD layer follows the [array replacement rule](../Lambda_Design_Scene_USD.md#example--a-shared-canopy-and-a-local-edit). Undo restores the prior authored opinion, including its absence.

The editor can request surface coordinates for a precise snap or measurement. Refine against the source only in this modeling operation. Ordinary hover, click, game raycasts and collision remain mesh or proxy queries. During a drag, label the preview and keep simulation on the previous committed revision. If an edit requires a replacement collider, stage the new visual and physics data together and activate them at a safe tick boundary. Failed preparation leaves the committed pair usable.

## 5. Model LODs and runtime interaction

| Consumer | Derived representation | Update policy |
|---|---|---|
| Visual LODs | Generate L0, L1 and L2 directly from the same analytic source using progressively looser chord and normal tolerances. Preserve trims, shared edges, silhouettes and material boundaries. | Store the recipe per model. Preview each level and report triangle count and deviation. Switching levels never changes the source. |
| Object selection | Intersect a ray with the displayed mesh. Retain patch identity and per-corner surface parameters independently of texture UVs. | Use the selected instance transform and current mesh revision. |
| Precision editing | Interpolate a candidate parameter from the triangle hit and refine against the analytic patch. Check trim inclusion and residual. | For snapping or measurement, use conservative patch bounds to find candidates the coarse mesh can miss. Report failure when the required accuracy cannot be met. |
| Fixed or kinematic collision | Use a simple collider where possible, otherwise a dedicated triangle mesh with a bounding volume hierarchy (BVH). | Choose tolerance from required contact accuracy and clearances. Keep openings passable. Rebuild on relevant shape edits and publish at a physics tick boundary. |
| Dynamic rigid bodies | Use spheres, boxes, capsules or convex hulls, with multiple colliders for concavity. | Keep the body and collider identities independent of the display LOD. |

Keep physics outside [Scene3D LOD groups](../../doc/Lambda_Packages.md#visibility-and-object-lod). A camera move must never change contact geometry. All declared levels currently remain resident, so reducing memory requires separate loading or eviction. Reuse [collision geometry resources](../../doc/Lambda_Physics.md#referenced-collision-geometry) and [camera ray and triangle queries](../../lmd/package/scene/camera.ls#L38). A render buffer may also supply collision only if it meets the fixed collision contract independently of visual selection.

### Illustrative canopy recipe

For an asset authored in metres these are starting values to inspect visually. They are neither global defaults nor measured guarantees.

| Output | Chord tolerance | Purpose |
|---|---:|---|
| L0 | 0.0005 m | Close inspection |
| L1 | 0.005 m | Ordinary viewing |
| L2 | 0.05 m | Distant silhouette |
| Collision | 0.01 m | Independent contact surface, subject to clearance checks |

Generate every level from the analytic source. A distance threshold selects a level, while a geometric tolerance controls its construction. Keep adjacent edges compatible across levels by switching a joined assembly together or sharing a common edge subdivision. In the current renderer, shadow draws use L0. Budget its cost independently of the visible level.

A doorway through a trimmed wall must stay open at every level and in collision. If a coarse proxy would seal it, refine that boundary or supply an explicit proxy. The [physics profile](../../doc/Lambda_Physics.md#referenced-collision-geometry) admits zero-density triangle surfaces on fixed and kinematic bodies. Dynamic bodies use primitive or convex colliders. Rigid transforms update the body placement. A scale change that alters the physical dimensions requires a compatible recook.

## 6. Saving and loading

| Destination | Data written | Reopening |
|---|---|---|
| Ordinary Lambda elements serialized as Mark | Analytic resources, object references, material bindings, seam links and per-model LOD recipes as data values | Restore editable geometry without a camera or graphics host. Round-trip numeric fields and token types explicitly. |
| USDA / USDZ | `NurbsCurves`, `NurbsPatch`, their typed properties, trims, metadata and any preserved samples via the [USD document path](../Lambda_Design_Scene_USD.md#4-usda-and-usdz-input-and-output) | Restore supported source values. Report unsupported edits and precision changes. Lambda-only recipes and seams require namespaced metadata or a declared omission. |
| GLB or mesh-only runtime | An explicitly selected tessellation, materials and supported hierarchy. For multiple GLB levels, export individual assets and maintain their association in the application. | Restore polygonal geometry. No analytic reconstruction is implied. |

Use ordinary Mark value round trips before USD support is available. Keep imported USD layers for non-destructive writes. Never serialize prepared triangles in place of a NURBS prim unless the caller requests a bake. A document with unsupported analytic features may remain preservable even if it cannot be edited or drawn. Reject an unsupported projection explicitly.

## 7. Ownership and alternatives

**lambda-input** owns the shared CPU geometry kernel, schema adapters for native formats, Mark access and native USD codecs. Keep numerical operations independent of the runtime, filesystem and graphics context. **Lambda** owns the native call adapters, `lambda.scene.nurbs`, scene preparation, the model document mapping, UI commands and revision policy. **Radiant** retains the resulting buffers, draw records and live physics state through the existing host contracts. Use the same preparation path for normal scenes and stage projections.

A renderer-specific NURBS primitive would put modeling behavior behind a graphics context and require another evaluator for headless tools. Converting to triangles at import would lose the editable source. Keeping the source alongside reusable meshes solves both problems. The earlier [gaming scope](Radiant_Design_Scene3D.md) excludes editor UI from its own milestones. This separate modeling project includes the UI explicitly.

## 8. Completion scenario

Edit a trimmed canopy through the UI, undo and redo the edit, then save and reopen both USDA and USDZ. Compare control data and trim loops, inspect the opening at every LOD and pick the same patch on either side of a switch. Move the camera across thresholds while a body rests on the canopy. Require unchanged collider identity and no collision rebuild due to camera motion. Compare build time, memory, frame cost and contact error before claiming a performance improvement.
