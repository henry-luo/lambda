# Static USD interchange and Scene3D

## Current checkpoint

- 2027-01-01, Lambda-opus master at `331531f2d`. Implemented the approved
  [binary output design](../Lambda_Design_Binary_Output.md) with static USDC
  as the first multi-section writer. Reuse S11.5.5 layouts and D4.4.1
  descriptors. Keep Crate and its Script schema in the Lambda runtime
  under D9.1.1v4. Preserve the original typed layer under D10.1.11v2.
- S11.5.6–S11.5.8 and D4.4.4 cover the [record encoder](../../lambda/runtime/binary_output.cpp),
  [byte grammar emitter](../../lambda/runtime/grammar_output.cpp) and named
  parts. [The Crate packer](../../lambda/runtime/usdc_write.cpp) uses the
  reader's wire types. [The Script module](../../lmd/package/scene/usdc.ls)
  places the header, value bytes, six sections and directory. It writes
  0.11.0 and supports opt-in binary USDZ layers. Animation remains deferred.
- Both execution tiers matched the four new goldens with normal collection
  and with forced collection every seven allocations and freed-memory poisoning.
  [The verifier](../../test/scene3d/verify_usd.py) compares 14 USDA inputs
  and their 14 OpenUSD-generated binary counterparts through the Lambda CLI,
  then reopens both forms in OpenUSD and Lambda. It also checks edited
  NURBS weights, standalone geometry, joint drives, three linked binary
  members, texture byte preservation and rejection of time samples before
  replacing an existing destination. Apple's local tools emitted their
  existing duplicate UsdShade registration diagnostics during verification.
- A separate stress run compared a layer with 400 linked prims and
  32,768 int64 values. Both input encodings produced identical 305,139-byte
  Crate files. Lambda and OpenUSD reopened both and preserved the values.
- Final `make test-lambda-baseline` passed with 5,369 passed and 3
  skipped. An earlier run overlapped a Script edit. The 22 affected
  imports passed separately and then in the full rerun. All 15 native
  binary schema and slice cases passed. The formal index and package
  structure checks passed.
- The writer uses the static reader's type and role mapping. It emits
  uncompressed array values and compressed structural tables. New Scene3D
  objects still use the existing USDA-based authoring adapter to construct
  the initial layer. Retained Crate layers and their structured edits
  reach the native packer directly.

- 2027-01-01, Lambda-opus master. Advanced static pass based on `f3b8737e6` and lambda-input `c79cc3e`.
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
| Selection and sharing | Classes, variants, payloads, inherits, specializes | Inactive alternatives retained | Nested selections, payload loading, reference path remapping, relocations, prepend, append, delete, add and reorder | Resolved placements | Retain existing arcs or flatten selected results |
| Metadata | Typed custom data and asset information | Nested values and scalar widths | Recursive dictionary composition on prims | `objects[path].metadata` | Flatten merged keys with their winning declarations |
| Subdivision | Scheme, boundary, holes, corners and crease chains | Original polygon cage | Selected values and indices | Catmull–Clark, Loop and bilinear refinement, limit samples and source face IDs | Cage with sharpness arrays, including sparse edits |
| Geometry | Mesh, analytic curves and patches, common solid primitives | Polygon topology, analytic control nets, knots, weights and trims | Separate channel values, indices and interpolation | Triangulation, holes, winding, UV sets, normals, colors, material face subsets, native NURBS tessellation | Polygons, triangle buffers, boxes, analytic geometry and supported collider shapes |
| Placement | Ordered transform ops, pivots, inverses and reset | Original op stack | Ancestor matrices, Y or Z up and length scale | Metres, radians and affine transforms | TRS, matrix, pivot, camera aim |
| Appearance | Shader graphs, material bindings, cameras and lights | Source graphs | Direct, inherited, purpose and face subset bindings, binding strength, graph interfaces | Preview Surface with connected texture slots, two UV sets and affine UV transforms, perspective and orthographic cameras, distant, sphere and dome lights | Standard and physical materials, connected texture and coordinate nodes, cameras and lights |
| Portable material graphs | Preview Surface and texture connections | Original shader declarations stay inert | Named dependencies and graph ports | PBR material factors and texture slots | Preview Surface, named textures and baked UV color in USDZ |
| Instancing | Point instancer arrays, prototype targets and invisible IDs | Original lists and masks | Resolve prototype paths | Bounded mesh batches with source indices and IDs | Mesh instances with decomposable transforms |
| USD Physics | Applied schemas, materials, scene and constraints | Original physics opinions | Shared target and unit map | Optional rigid bodies, compounds, density, friction, restitution, gravity, velocity, group and pair filters, fixed, hinge, prismatic, spherical, cone and distance joints, coupled six-axis constraints, drives and articulated branches with optional reduced dynamics | Bodies, colliders, contacts, worlds, specialized and six-axis joints, articulation roots, drives, break thresholds and velocity edits |
| USDZ | Stored, aligned members, validated offsets and CRCs | Text sources and binary resources | Closed package lookup | Static text and Crate layers, local textures | Root first, deterministic tail, 64-byte alignment, validated relative dependencies |
| Crate | Static USDC and binary USD in files, bytes and packages | Original binary package members and typed stage values | Same static composer | Same static projection | USDA, USDC 0.11.0 or USDZ with text or binary layers |
| Time samples | USDA retains dictionary text, Crate rejects sampled values | Original source | No time evaluation | Static defaults only | Source retention only |

## Implementation and verification

1. Under D9.1.1v4 and D9.1.3v2 [lambda-input](../../lambda-input/lambda/input/input-usd.cpp) owns the USDA layer reader and archive codec. The standalone NURBS exchange path has its own flavor. [Native tests](../../lambda-input/test/test_input_model_gtest.cpp) exercise type widths, retained bytes, invalid values and archive reopening.
2. Under D9.3.4 [acquisition and composition](../../lmd/package/scene/usd_layer.ls), [immutable edits](../../lmd/package/scene/stage.ls) and [canonical export](../../lmd/package/scene/usd_write.ls) currently run in Lambda Script. Native clients can read and save source documents. The proposed standalone native composer remains open.
3. [Polygon preparation](../../lmd/package/scene/polygon.ls) shares the native triangulator with ordinary Scene3D. Input indices have explicit integer widths. The science bridge now accepts sized integral carriers. [Projection](../../lmd/package/scene/usd_view.ls) retains source paths separately from frame cameras and generated triangles.
4. [Physics conversion](../../lmd/package/physics/usd.ls) supplies ordinary descriptions for the existing engine. Simulation remains explicit under S12.1.1v5. The [import test](../../test/lambda/scene3d/usd_static.ls) checks a four-step simulation, referenced joint anchors, mass and angular units.
5. The [authoring test](../../test/lambda/scene3d/usd_authoring.ls) exercises the two canopies, sparse session overrides, typed custom fields, seam indices, a camera, textured batches and a compound body. Compare the [composition fixture](../../test/scene3d/assets/usd/advanced.usda) to `usdcat --flatten`. The inherited size wins over the variant and the relationship resolves to `/World/C` and `/World/A`.

## Advanced static checkpoint

D10.1.11v2 keeps the authoring vocabulary independent of the codec. Under D9.1.1v4, D9.1.3v2 and D9.3.4, lambda-input owns the grammar and native solver. Lambda packages resolve the stage, prepare geometry and bind materials and constraints. Animation remains deferred.

- [Composition](../../test/lambda/scene3d/usd_composition.ls) places the referenced desk under a second root. A nested variant selects the gloss finish. Two moves retarget relationships. The stronger dictionary overrides one key and adds another. A session edit addresses the relocated path. Flattening rebases asset defaults to the root layer directory. Compare `parts` and `priority` in [the mounted scene](../../test/scene3d/assets/usd/mounted.usda) against the independent OpenUSD flatten.
- [Subdivision](../../lmd/package/scene/subdivision.ls) refines a shared edge table and propagates per-vertex values, linearly interpolated face-corner channels and source face IDs. Interpolate each edge and corner with its sharpness, decrement finite crease weights at each step, and compute draw normals from the refined topology. [Tests](../../test/lambda/scene3d/usd_subdivision.ls) cover corner positions, holes, seams, sharpness edits and invalid topology.
- [Material projection](../../lmd/package/scene/usd_shade.ls) traces graph interfaces and input connections, including UV readers and transform chains. It maps diffuse, opacity, normal, emission, occlusion, packed metallic and roughness, and clearcoat inputs. Strict projection rejects cyclic graphs. The viewer can substitute a material with a diagnostic. [Tests](../../test/lambda/scene3d/usd_shading.ls) include a packed USDZ and a cyclic graph.
- [Constraints](../../test/lambda/physics/usd_constraints.ls) cover driven hinges, group filtering, pair exclusions and a Z-up centimetre slider with a mass of 2 kg. The native implicit spring and damper use the constrained anchor's effective mass in acceleration mode. The body reached 0.14999999 m after 240 ticks for a target of 0.15 m. The [physics mapping](../Lambda_Pkg_Physics.md#91-usd-physics-ownership) records units and joint reduction rules.

## Verification record

2027-01-01 on macOS, debug build. Commands and fixture ownership follow D9.4.5v2.

Advanced static pass

- `make -C lambda-input -j6 test-input-baseline` passed 5,343 tests including the new parser and drive cases. The native physics executable passed 129 tests.
- `make test-lambda-baseline` passed 5,356 tests with 3 skips. The focused `*scene3d_*:*physics_*` filter passed all 89 cases. The six static USD scripts also matched their goldens with forced collection and freed-memory poisoning.
- `python3 test/scene3d/verify_usd.py` reopened the exported materials, refined cage declarations, driven joint and flattened namespace. The installed checker still emits duplicate UsdShade registration messages on successful validations. The viewer replay passed all four assertions. A headless Radiant render displayed the transformed checker texture on the imported panel.
- `make check-formal-index check-package-structure` passed.

Initial static pass

- `make -C lambda-input -j6 test-input-baseline` passed 5,338 tests with loopback access. Both `ModelInputTest.Usd*` tests passed.
- The first `make test-lambda-baseline` run had 17 failures under sandbox restrictions. All passed in focused reruns. Repeating the full 31-suite baseline selection through `test/test_run.js` with host networking and media access passed 5,331 cases with 6 skips and zero failures.
- `./test/test_lambda_gtest.exe --gtest_filter='*scene3d_usd_*'` passed both golden cases. Both matched their expected output with `LAMBDA_GC_FORCE_EVERY=1 LAMBDA_GC_POISON_FREED=1`. Direct CLI conversion of `tile.usda` to USDZ and back matched the input bytes.
- `python3 test/scene3d/verify_usd.py` passed with `/usr/bin/usdcat` and `/usr/bin/usdchecker`. [The verifier](../../test/scene3d/verify_usd.py) checks archive contents, alignment, CRCs, source types and composed joint targets. The installed checker intermittently emits duplicate UsdShade behavior registration diagnostics alongside successful validation. This verifies these fixtures only.
- The [viewer replay](../../test/scene3d/events/UsdViewerControls.json) against `shot.usda` passed all four assertions. A headless render of the three-layer canopy package showed the west roof with the east roof hidden. The [test guide](../../test/README.md) lists the commands.
- `make check-formal-index` and `make check-package-structure` passed. The two repositories passed `git diff --check`.

## Remaining static work

- Qualify additional composition strength interactions, instance proxies and broader USDA syntax. Relocations support nonoverlapping remote subtrees and a destination inside the mounted reference. Overlapping stacks, relocation chains and arbitrary namespace edits remain outside the tested profile.
- The codec eagerly reads archive members. Deferred resource reads, nested packages and moving an entire project to a different asset root remain open.
- Sparse edits replace whole values and reparse the changed layer. Projection rebuilds the selected view. Persistent IDs, incremental updates and general shared-source editing remain open.
- Draw meshes use uniform refinement at levels 1–5 with optional limit positions. Alternative face-varying smoothing modes and general nonmanifold cages remain outside this profile. Select `cage:true` to inspect the original control mesh.
- USD projection rejects executable shaders. Lambda Script applications retain legacy GLSL effects and simulations until a future retirement phase. Preview Surface conversion excludes separate metallic and roughness maps, displacement and specular workflow. Preserve the source document for graph editing.
- Asymmetric cones, merged collision groups, collection expressions, more than 32 collision classes, explicit mass tensors and unequal friction coefficients remain unsupported. Keep the source document for collision collections. Simulation has no automatic writeback.

## Execution and solver checkpoint

D10.1.11v2 and D9.5.6v2 keep shader authoring and limit queries independent of draw mesh density. Under D9.1.1v4 and D9.3.4 the native solver owns coupled constraints. The adapter resolves articulation membership and converts units.

- [Portable graph tests](../../test/lambda/scene3d/usd_program.ls) cover PBR lowering, baked USDZ textures and rejection of program execution. The former trust override and application source registry have been removed.
- [Limit queries](../../lmd/package/scene/subdivision.ls) isolate the requested face, propagate chart derivatives through child rotations, and interpolate a bicubic or triangular quartic on regular patches. The nodes are exact limit masks, independent of display tessellation. Closed extraordinary corners use the first Fourier modes for their tangent plane. Queries bound chart isolation to 64 steps. See the OpenSubdiv [Catmull–Clark masks](https://github.com/PixarAnimationStudios/OpenSubdiv/blob/release/opensubdiv/sdc/catmarkScheme.h) and [Loop masks](https://github.com/PixarAnimationStudios/OpenSubdiv/blob/release/opensubdiv/sdc/loopScheme.h).
- [Six-axis constraints](../../lambda-input/lib/physics/physics.c) use a rotating anchor frame and the inverse left Jacobian of the relative rotation logarithm. Each coordinate can contribute a drive and two stops. A local factorization eliminates locked directions. The articulation solve uses preconditioned conjugate gradients on the shared bilateral velocity system, applying the inverse mass through each link. The iteration count per sweep is bounded by the row count and 96. Bounded rows and contacts alternate with this solve. This retains full rigid-body state and the existing fracture and sleep behavior.
- [Native regressions](../../lambda-input/test/test_physics_gtest.cpp) drive all six off-centre coordinates with stops and recover a branched support reaction in one sweep. The [script suite](../../test/lambda/physics/usd_articulation.ls) covers USD component units, explicit exclusions and dynamic axis maps.

### Execution profile verification

2027-01-01 on macOS, debug build, D9.4.5v2.

- `make test-lambda-baseline` passed 5,358 tests with 3 skips. The direct scene root setting and final sharp-edge and floating-chain checks were completed during this run. After relinking, the final `*scene3d_*:*physics_*` selection passed 91 of 91. An earlier focused run compared a cached result with the newly extended floating-chain golden.
- `make -C lambda-input -j6 test-input-baseline` passed 5,346 tests. The physics executable passed 132 of 132. A floating chain of three equal masses redistributed velocities of 3, 0 and 0 m/s to 1 m/s each in one velocity sweep.
- All eight USD scripts matched their goldens under forced collection and freed-memory poisoning. The final edge and floating-chain cases also passed separately under those settings. The two sides of a permanent crease agreed along the edge and had different transverse derivatives.
- The previous source execution experiment was retired. Use the data-only checks below for the current profile.

### Checkpoint 2027-01-01 — portable materials and reduced trees

D10.1.11v2, D9.1.1v4 and D9.1.3v2. [Scene graphs](../../lmd/package/scene/graph.ls)
support ordered scalar, color, image, UV and parameter nodes. The package
lowers them to PBR attributes and baked texture assets. The independent USD verifier checks
foreground and background pixels, the legacy Lambda Script rendering path
and three source-denial diagnostics on HTML pages.

The [reduced solver](../Lambda_Pkg_Physics.md#92-reduced-trees-and-floating-roots)
uses ABA factors for dynamics, impulse response and joint controls.
RNEA and CRBA support analytic queries. The default solver retains its
maximal-coordinate behavior. Shape-free static anchors now export a disabled
rigid body schema so joint targets survive projection. Native tests cover
a pendulum, 18-coordinate floating branches, contact, friction, motor limits,
support reactions, rejected edits and cycles. The script fixtures cover
every count from 3 through 18 and a floating biped.


### Verification of portable graphs and reduced dynamics

2027-01-01, macOS, D9.4.5v2. The lambda-input baseline passed 5351 tests.
The subsequent independent double-pendulum check brought the focused
physics run to 138 passing tests. The focused Lambda Scene3D and physics
run passed 94 tests. Forced collection with freed-memory poisoning matched
the graph, USD material, reduced and biped goldens. Both documented code
examples executed. Package structure and formal index checks passed.

The independent USD verifier with `--gpu` passed archive inspection,
OpenUSD checks, pixel probes and rejection of three raw source paths.
A reduced-mode copy of the physics rerender replay passed 30 assertions.
The later compatibility checks below cover the legacy rendering fixtures.

The full Lambda baseline passed 5361 tests with three skips. The focused
94-case run includes the final inline polygon graph regression.

### Temporary legacy GLSL support, 2027-01-01

Under D9.5.6v2, Radiant uses the loader's `DOM_PAGE_KIND_LAMBDA_SCRIPT`
classification to admit legacy shader materials, postprocessing passes
and simulation programs. This is a page-wide permission. The common
material path supports both image effects and simulation output.
HTML, generated and unclassified documents cannot opt in. Under D10.1.11v2,
the portable graph evaluator and USD projection remain data-only.

The original image-effects replay failed four of six assertions under
the blanket block. After restoring compatibility, all six passed.
The gallery, material, structured DOM, simulation rewind, coupled simulation,
post target and animated postprocessing replays passed. Five focused native
tests and `verify_usd.py --gpu` passed, including all three HTML denials.
Retire the legacy paths together after migrating their consumers.

## USDC reading checkpoint (2027-01-01)

D9.1.1v4, D9.1.3v2 and D10.1.11v2 keep Crate decoding in the runtime.
The [Lambda schema module](../../lmd/package/scene/usdc.ls) uses S11.5.5
and D4.4.3 for the bootstrap, directory, inline section records, byte
fields and table counts. It checks the section bounds, names and overlap
before slicing the six structural tables. The [native runtime module](../../lambda/runtime/usdc_module.cpp)
handles LZ4 blocks, signed deltas, path jumps, field sets, ValueReps,
numeric compression, dictionaries, list operations and spec order.
The native decoder constructs the typed layer directly with `SceneAsset`.
The CLI builds in the destination Input. Lambda adopts the graph and retains
eligible immutable numeric views before releasing the temporary Input.
Both paths release scratch tables after construction.

The reader admits Crate 0.4 through 0.15 for the supported static encodings.
Only 0.8 and 0.11 have independent fixture coverage. Limits include 64
sections, eight million entries per table, 256 MiB of scratch table storage,
a 32-million-unit work budget and 64 MiB per numeric payload. Time
samples, splines, array edits, custom data on reference arcs and unsupported
value encodings fail. Version admission alone does not imply complete support.
Reading requires no text layer or OpenUSD installation.

The archive codec keeps original binary resources for raw package writeback.
The [structured writer](../../lambda/runtime/usd_layer.cpp) emits USDA on export with a 64 MiB output limit. Text-layer USDZ export renames Crate members,
updates the affected asset literals in layer arcs and rejects name collisions.
The [integration test](../../test/lambda/scene3d/usdc.ls) uses `tile.usdc`
from `usdcat tile.usda -o tile.usdc` and `crate.usdz` from
`usdzip crate.usdz tile.usdc`. For `hybrid.usdz`, convert `scene.usda`
with usdcat, change the reference in a copy of `shot.usda` to
`./scene.usdc`, then run `usdzip hybrid.usdz hybrid.usda scene.usdc`.

### Verification on macOS

- Both interpreter and JIT matched the binary array and USDC golden tests.
  The native schema and byte-slice filter passed 15 tests, including GC
  lifetime after discarding a nested byte slice and copy-on-write isolation.
  The focused Lambda schema, scene USD and physics USD filter passed 11 tests.
- [The verifier](../../test/scene3d/verify_usd.py) compared 14 fresh Crate
  layers against usdcat, rejected six malformed files, reopened each scene
  fixture with usdchecker and compared the flattened mixed package before
  and after text export. A three-layer binary reference chain also passed
  flattening, package member renaming and unrelated string preservation.
  The NURBS case checks a weight edit, retained knots, runtime mesh
  projection and analytic export. The script and CLI both round-trip
  compressed arrays, quaternions, matrices and the maximum uint64.
  The system USD tools emitted duplicate shader behavior registration
  diagnostics while returning success.
- The full Lambda baseline passed 5,365 tests with three skips after
  restricting shared view adoption to parser-owned copies. Ordinary
  copy-on-write detachment requires a writable snapshot.
- The CLI constructs the layer in its destination Input. The separate
  [LI-163](../Lib_Input_Issue_Ledger.md#li-163) issue in recursive Mark
  copies does not affect this path.

### Direct layer construction checkpoint

Implemented under D10.1.11v2. The same structured values feed composition,
projection, physics, edits and flattening. Crate layers have no text source
or offsets. An authored block and an empty array both remain opinions.
The stage edits a mounted prim by its source path. New session layers
and flattened layers are structured. Original USDA retains source spans.
The raw archive still supports passthrough. The current checkpoint adds binary output. Animation remains deferred.
