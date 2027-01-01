# Static USD interchange and Scene3D

## Current checkpoint

- 2027-01-01, Lambda-opus master. Baselines `ec8734e8b` and lambda-input `a468d5e6`.
- [Proposal](../Lambda_Design_Scene_USD.md), [field mapping](../Lambda_Design_Scene_USD_Mapping.md), [package API](../../doc/Lambda_Packages.md#static-usd-interchange) and [physics](../../doc/Lambda_Physics.md#static-usd-physics).
- D10.1.11v2 makes Scene3D a format-independent authoring language. Retain the authored document for writeback. Author new geometry with direct fields. Give Radiant prepared buffers under D9.5.6v2.
- The static profile runs end to end. Further static work is listed below. The next animation phase owns evaluating time samples, tracks, playback, recording and baking.

## Capability matrix

“Preserve” means save from the retained source, including after an unrelated sparse edit. A fresh export starts from authored Scene3D. Flattening emits selected defaults and targets in a new layer. It discards composition structure and cannot replace the source for editing.

| Feature | Read | Preserve | Compose | Project | Write |
|---|---|---|---|---|---|
| USDA 1.0 text | Typed properties, metadata, declarations, blocks and source offsets | Original UTF-8 source and untouched value spans | Static defaults, property metadata and target lists | Mapped fields | Source, selected layer or canonical scene |
| Application attributes | Signed and unsigned widths, roles, tuples, typed arrays | Original declarations, empty arrays, unknown properties | Strongest authored value | Explicit `fields` profile into `data` | Same profile for new values and edits |
| Layers | Root, session and sublayers | Per-layer source | Ordered includes, local overrides, internal and relative references, explicit and default targets | Active defined objects | `<stage>`, `<layer>`, `<include>`, `src`, visibility and sidedness overrides |
| Selection and sharing | Classes, variants, payloads, inherits, specializes | Inactive alternatives retained | Basic selections, payload loading, path remapping, prepend, append, delete and add | Resolved placements | Retain existing arcs or flatten selected results |
| Geometry | Mesh, analytic curves and patches, common solid primitives | Polygon topology, analytic control nets, knots, weights and trims | Separate channel values, indices and interpolation | Triangulation, holes, winding, UV sets, normals, colors, material face subsets, native NURBS tessellation | Polygons, triangle buffers, boxes, analytic geometry and supported collider shapes |
| Placement | Ordered transform ops, pivots, inverses and reset | Original op stack | Ancestor matrices, Y or Z up and length scale | Metres, radians and affine transforms | TRS, matrix, pivot, camera aim |
| Appearance | Shader graphs, material bindings, cameras and lights | Source graphs | Direct, inherited and face subset bindings | Preview Surface, diffuse image, perspective and orthographic cameras, distant, sphere and dome lights | Basic standard material, UV texture, cameras and lights |
| Instancing | Point instancer arrays, prototype targets and invisible IDs | Original lists and masks | Resolve prototype paths | Bounded mesh batches with source indices and IDs | Mesh instances with decomposable transforms |
| USD Physics | Applied schemas, materials, scene and constraints | Original physics opinions | Shared target and unit map | Optional rigid bodies, compounds, density, friction, restitution, gravity, velocity, fixed, hinge, prismatic, spherical and distance joints | Compatible bodies, colliders, contacts, worlds and joints, explicit velocity edits |
| USDZ | Stored, aligned members, validated offsets and CRCs | Text sources and binary resources | Closed package lookup | Same text profile, local textures | Root first, deterministic tail, 64-byte alignment, validated relative dependencies |
| Crate | Opaque binary package members | Binary member bytes through the document codec | No | No | No USDC generation |
| Time samples | Retained dictionary text | Original source | No time evaluation | Static defaults only | Source retention only |

## Implementation and verification

1. Under D9.1.1v4 and D9.1.3v2 [lambda-input](../../lambda-input/lambda/input/input-usd.cpp) owns the native layer reader and archive codec. The standalone NURBS exchange path has its own flavor. [Native tests](../../lambda-input/test/test_input_model_gtest.cpp) exercise type widths, retained bytes, invalid values and archive reopening.
2. Under D9.3.4 [acquisition and composition](../../lmd/package/scene/usd_layer.ls), [immutable edits](../../lmd/package/scene/stage.ls) and [canonical export](../../lmd/package/scene/usd_write.ls) currently run in Lambda Script. Native clients can read and save source documents. The proposed standalone native composer remains open.
3. [Polygon preparation](../../lmd/package/scene/polygon.ls) shares the native triangulator with ordinary Scene3D. Input indices have explicit integer widths. The science bridge now accepts sized integral carriers. [Projection](../../lmd/package/scene/usd_view.ls) retains source paths separately from frame cameras and generated triangles.
4. [Physics conversion](../../lmd/package/physics/usd.ls) supplies ordinary descriptions for the existing engine. Simulation remains explicit under S12.1.1v5. The [import test](../../test/lambda/scene3d/usd_static.ls) checks a four-step simulation, referenced joint anchors, mass and angular units.
5. The [authoring test](../../test/lambda/scene3d/usd_authoring.ls) exercises the two canopies, sparse session overrides, typed custom fields, seam indices, a camera, textured batches and a compound body. Compare the [composition fixture](../../test/scene3d/assets/usd/advanced.usda) to `usdcat --flatten`. The inherited size wins over the variant and the relationship resolves to `/World/C` and `/World/A`.

## Verification record

2027-01-01 on macOS, debug build. Commands and fixture ownership follow D9.4.5v2.

- `make -C lambda-input -j6 test-input-baseline` passed 5,338 tests with loopback access. Both `ModelInputTest.Usd*` tests passed.
- The first `make test-lambda-baseline` run had 17 failures under sandbox restrictions. All passed in focused reruns. Repeating the full 31-suite baseline selection through `test/test_run.js` with host networking and media access passed 5,331 cases with 6 skips and zero failures.
- `./test/test_lambda_gtest.exe --gtest_filter='*scene3d_usd_*'` passed both golden cases. Both matched their expected output with `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`. Direct CLI conversion of `tile.usda` to USDZ and back matched the input bytes.
- `python3 test/scene3d/verify_usd.py` passed with `/usr/bin/usdcat` and `/usr/bin/usdchecker`. [The verifier](../../test/scene3d/verify_usd.py) checks archive contents, alignment, CRCs, source types and composed joint targets. The installed checker intermittently emits duplicate UsdShade behavior registration diagnostics alongside successful validation. This verifies these fixtures only.
- The [viewer replay](../../test/scene3d/events/UsdViewerControls.json) against `shot.usda` passed all four assertions. A headless render of the three-layer canopy package showed the west roof with the east roof hidden. The [test guide](../../test/README.md) lists the commands.
- `make check-formal-index` and `make check-package-structure` passed. The two repositories passed `git diff --check`.

## Remaining static work

- Qualify broader USDA syntax, nested variant interactions, composition strength across multiple interacting arcs, dictionary composition, relocates and instance proxies. The current reader retains dictionary source. Reorder operations and relocates are outside the composer. This is a subset of OpenUSD semantics.
- The codec eagerly reads archive members. Implement deferred resource reads, binary Crate decoding, nested packages and path rewriting for moving assets between directories. Current packaging requires relative dependencies within the supplied root. Preserve source layers when flattening could change a relative asset anchor.
- Extend schema validation, loss diagnostics and edit inverses. Current sparse edits replace whole values, including arrays, and reparse the changed layer. Projection rebuilds the selected view and assigns IDs within it. Persistent IDs across recompositions, incremental updates and general shared-source editing remain open.
- Render subdivision surfaces beyond an explicit control cage, arbitrary shader networks, complex light shaping, additional camera optics and general instance hierarchies. Preserve these declarations by saving source layers. Fresh export covers the fields in the table.
- General articulations, collision groups, drives, nonrigid bodies, explicit mass tensors and distinct friction coefficients cannot be mapped faithfully to the current engine. Unsupported physics remains available in the source document. Simulation has no automatic writeback.
